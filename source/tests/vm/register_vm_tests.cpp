#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/core/script_class.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>

#include <bit>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// Function bodies in register form (engine_access::register_vm) against the same program on the VM and the interpreter. A body the
// translator refuses runs its stack form and would prove nothing, so each test names the functions it needs translated.
class register_vm_tests : public suite {
public:
	register_vm_tests() : suite("Register VM") {}

	void forge_tests() override {
		// a == b; as a statement: the result is dropped, the script's operator still runs
		test("a_discarded_compare_runs_its_operator", [this]() {
			check_registers("run", R"(
				int hits = 0;
				class P {
					int v = 0;
					P(int a) { v = a; }
					bool operator==(const P& o) { hits++; return v == o.v; }
					bool operator<(const P& o) { hits += 10; return v < o.v; }
				}
				int run() { P a = P(1); P b = P(2); a == b; a < b; return hits; }
				`${run()}`;
			)", "11");
		});

		// The instruction after a loop's back edge writes a local in place of its temporary. The back edge's offset is any number, the
		// instructions' own included, so every length over one byte of offsets is tried
		test("a_write_after_a_loop_of_any_length_lands_in_its_local", [this]() {
			for (int length = 20; length < 290; ++length) {
				std::string body;
				for (int i = 0; i < length; ++i) { body += "a = a + 1; "; }
				check_registers("run", "int run(int j) { int a = 0; int i = 0; int m = 0; while (i < 3) { " + body +
								"i = i + 1; } m = i * j; return a * 1000 + m * 10 + j; }\n`${run(7)}`;",
								std::to_string(length * 3 * 1000 + 217));
			}
		});

		// ?:, && and || join a jump with the path that falls into it: both arrive with the value where the join reads it
		test("a_path_that_falls_into_a_join_brings_its_value", [this]() {
			check_registers("run", R"(
				int run(int a, int b) {
					int m = a < b ? a : b;
					bool both = a > 0 && b > 0;
					bool any = a > 5 || b > 5;
					int k = a < 9 ? 3 : 5;
					return m * 1000 + (both ? 100 : 0) + (any ? 10 : 0) + k;
				}
				`${run(3, 9)} ${run(-1, 2)} ${run(12, 11)}`;
			)", "3113 -997 11115");
		});

		// A literal on a compare's left: the result as a value, a condition and an argument, over an operand computed in place
		test("a_literal_compared_with_a_computed_value_reads_both", [this]() {
			check_registers("run", R"(
				string run(int a) {
					bool one = 5 == (a << 4);
					bool two = 5 != a * 3;
					string s = `${one} ${two} ${100 > a + 1} ${100 < a + 1} ${-70000 <= a * 2}`;
					if (5 == (a << 4)) { s += " taken"; }
					return s;
				}
				run(1);
			)", "false true true false true");
		});

		// A local or a bare field written in place when the value is its own kind, through the store's conversion or error when it is not
		test("a_store_in_place_keeps_the_stores_conversions_and_errors", [this]() {
			check_registers("step", R"(
				enum E { A, B, C }
				class Base { int shared = 10; }
				class K : Base {
					int n = 0; float f = 1.5; bool b = false; char c = 'a'; string s = "s"; var v = 1; E e = E::A;
					int step() { n++; ++n; n--; int x = n++; int y = ++n; return x * 100 + y * 10 + n; }
					float fl() { f++; f += 2; f *= 0.5; f -= n; f = 3; float g = f; f = g + 1; return f; }
					string mix() { v = 5; v += 2; v = "text"; v += "!"; e = E::C; b = n > 2; c = 'z'; s += "t"; s = s + c; shared += 5; shared = shared * 2; return `${v} ${e} ${b} ${c} ${s} ${shared}`; }
					int chain() { int q = (n = 7); int r = (n += 3); n = r - (n -= 4); return q * 1000 + r * 10 + n; }
				}
				var any(int k) { if (k == 0) { return 3; } if (k == 1) { return 2.5; } return true; }
				string locals() {
					int i = any(0); i += i; i -= 1; i *= 3; float g = any(0); g = any(1); g += i; g *= 2; bool t = any(2); int k = 3; k -= k * 2;
					return `${i} ${g} ${t} ${k}`;
				}
				K k = K();
				`${k.step()} ${k.fl()} ${k.mix()} ${k.chain()} ${locals()}`;
			)", "133 4.0 text! C true z stz 30 7104 15 35.0 true -3");
			for (const auto& [body, text] : std::vector<std::pair<std::string, std::string>>{
						{"int z = BIG; z += x; return z;", "Integer overflow in '+='"}, {"int z = BIG; z *= 3 * x; return z;", "Integer overflow in '*='"},
						{"int z = -BIG; z -= 5 * x; return z;", "Integer overflow in '-='"}, {"int z = BIG; z++; return z + x;", "Integer overflow in '++'"},
						{"int z = BIG; int y = z + x; return y;", "Integer overflow in '+'"}}) {
				check_registers("over", "const int BIG = 9223372036854775807; int over(int x) { " + body + " } string r = \"\"; try { r = `${over(1)}`; } catch (e) { r = `${e}`; } r;", text);
			}
		});

		// A char beside a number is its code, 0 to 255, in every operator
		test("a_char_operand_is_its_code_in_arithmetic", [this]() {
			const std::string source = R"(
				var any(int k) { if (k == 0) { return 'a'; } if (k == 1) { return cast<char>(200); } if (k == 2) { return 7; } return 2.5; }
				string run(int a, int b) {
					var x = any(a); var y = any(b);
					string s = `${x + y} ${x - y} ${x * y} ${x / y}`;
					if (b < 3 && a < 3) { s += ` ${x % y} ${x & y} ${x | y} ${x ^ y} ${x >> 2} ${y << 3}`; }
					return s;
				}
				string out = "";
				for (int i = 0; i < 4; i++) { for (int j = 0; j < 4; j++) { out += run(i, j) + ";"; } }
				out;
			)";
			auto plain = make_default_engine();
			plain->set_backend(backend_type::vm);
			check_registers("run", source, plain->execute(source).as_string());
		});

		// An argument bound by reference: an element, a local, a field, a parameter passed on; a class element and a typed buffer's, const and
		// not, through a free function, a method and a sibling, and a bind that fails after another argument is bound
		test("a_reference_argument_binds_what_it_names", [this]() {
			check_registers("run", R"(
				class Entry { int f = 0; string tag = "t"; Entry(int a) { f = a; } }
				bool before(const Entry& a, const Entry& b) { if (a.f != b.f) { return a.f < b.f; } return a.tag < b.tag; }
				void swap_entries(Entry& a, Entry& b) { Entry t = a; a = b; b = t; }
				void bump(int& n, int by) { n += by; }
				void twice(int& n) { bump(n, 1); bump(n, n); }
				void note(string& s, const string& t) { s += t; }
				class Heap {
					array<Entry> data; int count = 0;
					bool lower(const Entry& a, int limit) { return a.f < limit; }
					int least() { int best = 0; for (int i = 1; i < data.size(); i++) { if (before(data[i], data[best])) { best = i; } if (lower(data[i], 3)) { count++; } } return best; }
				}
				string run(int k) {
					Heap h = Heap(); for (int i = 0; i < 5; i++) { h.data.push(Entry((i * 3 + k) % 7)); }
					int best = h.least();
					swap_entries(h.data[0], h.data[best]);
					array<int> raw = [1, 2, 3]; int local = 4; string s = "a"; array<string> texts = ["x", "y"];
					for (int i = 0; i < 3; i++) { bump(raw[i], i); bump(local, raw[i]); twice(raw[i]); note(s, texts[i % 2]); }
					note(texts[0], s);
					bump(h.count, 10);
					return `${best} ${h.data[0].f} ${h.data[best].f} ${h.count} ${raw} ${local} ${s} ${texts[0]}`;
				}
				int past(Heap& h, int at) { swap_entries(h.data[0], h.data[at]); return h.data.size(); }
				string guarded(int at) { Heap h = Heap(); h.data.push(Entry(1)); h.data.push(Entry(2)); try { return `${past(h, at)} ${h.data[0].f}`; } catch (e) { return `${e} ${h.data[0].f}`; } }
				`${run(4)} ${guarded(1)} ${guarded(9)}`;
			)", "1 0 4 12 [4, 8, 12] 13 axyx xaxyx 2 2 Array index 9 out of bounds for array of size 2 1");
		});

		// a[i] = v over every buffer kind, by a value of the buffer's kind, of another it converts from and of none; as a statement and as a
		// value, through a reference, with operands that write what they read, and an index past the end
		test("an_indexed_store_lands_what_the_stack_form_lands", [this]() {
			check_registers("run", R"(
				class Cell { int n = 0; string s = "c"; Cell(int a) { n = a; } }
				class Wide : Cell { int w = 7; Wide(int a) : super(a) { } }
				enum Color { Red, Green, Blue }
				int calls = 0;
				int bump() { calls++; return calls; }
				string run(int k) {
					array<int> is = [1, 2, 3, 4]; array<float> fs = [1.5, 2.5, 3.5]; array<bool> bs = [false, false, true]; array<string> ss = ["a", "b"];
					array<var> vs = [1, "x", 2.5]; array<Cell> cs = [Cell(1), Cell(2), Cell(3)]; array<array<int>> ns = [[1], [2]]; array<Color> es = [Color::Red];
					var loose = 9; map<string, int> m; int i = 0;
					is[1] = k; is[2] = loose; is[k - k] = is[3] = 40; int kept = (is[1] = 11);
					fs[0] = 2; fs[1] = loose; fs[2] = 0.5; bs[0] = k > 1; bs[1] = !bs[0];
					ss[0] = ss[1]; ss[1] = ss[0] + "z"; vs[0] = "text"; vs[1] = cs[0]; vs[2] = k; es[0] = Color::Blue;
					Cell held = cs[2]; cs[2] = cs[0]; cs[0] = held; cs[1] = Cell(77); cs[0].n = 5; held.n = 1000;
					ns[0] = ns[1]; ns[1] = [8, 9]; ns[0].push(3); m["a"] = k; m["b"] = m["a"] = 6;
					array<int>& alias = is; alias[3] = 33; is[i++] = i; is[bump()] = bump();
					return `${is} ${kept} ${fs} ${bs} ${ss} ${vs[0]} ${vs[2]} ${cs[0].n} ${cs[1].n} ${cs[2].n} ${held.n} ${ns} ${es[0]} ${m} ${i} ${calls}`;
				}
				int past(array<int>& a, int at) { a[at] = 1; return a.size(); }
				string tried(int at) { array<int> a = [0, 0]; try { return `${past(a, at)} ${a}`; } catch (e) { return `${e} ${a}`; } }
				string over(var v) { array<int> a = [0]; try { a[0] = v; } catch (e) { return `${e}`; } return `${a}`; }
				`${run(3)} ${tried(1)} ${tried(2)} ${tried(-1)} ${over(4)} ${over("s")}`;
			)", "");
		});

		// A range-for's step decides its own branch: over a string by every spelling of the variable, over arrays by value and by reference, left
		// early, nested, over text and arrays the body changes, with the variable kept by a closure
		test("a_range_for_steps_as_the_stack_form_does", [this]() {
			check_registers("run", R"(
				class Item { int n = 0; Item(int a) { n = a; } }
				int total(const string& s) { int t = 7; for (auto c : s) { t = (t * 131 + c) % 1000003; } return t; }
				string run(string s, int stop) {
					string out = ""; int n = 0;
					for (auto c : s) { if (c == 'c') { continue; } out += c; n++; if (n == stop) { break; } }
					for (char c : s) { out += c; } for (var c : s) { out += c; c = 1; out += `${c}`; }
					for (auto a : "ab") { for (auto b : s) { if (b == a) { out += "="; } } }
					string shrinking = "abcdef"; for (auto c : shrinking) { out += c; if (shrinking.size() > 3) { shrinking = shrinking.substr(0, shrinking.size() - 1); } }
					for (auto c : "") { out += "never"; }
					array<function<int()>> kept; for (auto c : "xy") { kept.push([=]() -> int { return cast<int>(c); }); } for (auto& f : kept) { out += `${f()},`; }
					array<int> is = [1, 2, 3]; for (auto i : is) { out += `${i}`; } for (auto& i : is) { i *= 2; } for (float f : is) { out += `${f / 4}`; }
					array<Item> items = [Item(1), Item(2)]; for (auto& i : items) { i.n += 5; } for (auto i : items) { i.n = 0; } for (const auto& i : items) { out += `${i.n}`; }
					array<int> growing = [1]; for (auto i : growing) { if (growing.size() < 4) { growing.push(i + 1); } out += `${i}`; }
					array<var> mixed = [1, "t", 2.5, null]; for (auto m : mixed) { out += `${m}`; } map<string, int> m = {"a": 1, "b": 2}; for (auto [k, v] : m) { out += `${k}${v}`; }
					return `${out} ${n} ${total(s)} ${is}`;
				}
				`${run("abcab", 3)} ${run("", 1)} ${run("z", 0)}`;
			)", "");
		});

		// T x = v over a local registers keep whole: each declared type by a value it holds as it is and by one it converts or copies
		test("a_managed_declaration_takes_its_value_as_the_stack_form_does", [this]() {
			check_registers("run", R"(
				enum Color { Red, Green } class P { int n = 1; P(int a) { n = a; } }
				var any(int k) { if (k == 0) { return 5; } if (k == 1) { return 2.5; } if (k == 2) { return "s"; } if (k == 3) { return 'c'; } if (k == 4) { return Color::Green; } if (k == 5) { return null; } return true; }
				string run(int n) {
					string out = "";
					for (int k = 0; k < n; k++) {
						var v = any(k); auto a = any(k); var w = v; out += `${v}${a}${w};`;
						v = k; string s = `${k}`; string t = s; t += "!"; char c = 'q'; var d = c; out += `${s}${t}${c}${d}${v}`;
					}
					P p = P(3); P q = p; q.n = 9; shared_ptr<P> h = make_shared<P>(4); shared_ptr<P> g = h; g.n = 6; array<int> xs = [1, 2]; array<int> ys = xs; ys.push(3);
					var held = p; held.n = 50; map<string, int> m = {"a": 1}; map<string, int> m2 = m; m2["b"] = 2;
					return `${out} ${p.n} ${q.n} ${h.n} ${xs} ${ys} ${m.size()} ${m2.size()}`;
				}
				run(7);
			)", "");
		});

		// An enum's value and a char keep their types as constants, plain numbers in a loop stay plain
		test("a_constant_keeps_its_type", [this]() {
			check_registers("run", R"(
				enum Color { Red, Green, Blue }
				string run() {
					char c = 'x';
					var v = Color::Blue;
					string s = "";
					for (int i = 0; i < 2; i++) { s += c; s += 'y'; s += `${v}`; v = Color::Red; }
					return s + `${100000 * 3}`;
				}
				run();
			)", "xyBluexyRed300000");
		});

		// A condition the language refuses, its value read by instructions that record no line of their own: the error names the condition's
		test("an_error_names_its_own_line", [this]() {
			for (const char* condition : {"if (v[0]) { a = 3; }", "while (a > 0 && v[0]) { a = 3; }", "bool c = a > 0 && v[0]; a = c ? 1 : 2;"}) {
				check_registers("run", "int run(array<string> v, int n) {\n\tint a = n;\n\ta = a + 2;\n\t" + std::string(condition) +
				                "\n\ta = a + 1;\n\treturn a;\n}\n`${run([\"x\"], 4)}`;", "", true);
			}
		});

		// A frame that called out rests at the word after its call: a leaf inlined right there has not been entered, and no trace names it
		test("a_trace_names_no_leaf_inlined_after_the_call_that_raised", [this]() {
			const std::string setup = "int leaf() { return 3; }\nint bad(int n) { array<int> a = [1]; return a[n]; }\nclass C { int v = 2; int get() { return v; } }\n";
			check_registers("run", setup + "int run(int n) { int t = bad(n) + leaf(); return t; }\nrun(0); run(0);\nrun(5);", "", true);
			check_registers("run", setup + "int run(C& c, int n) {\n\tint t = bad(n);\n\tt += c.get();\n\treturn t;\n}\nC c; run(c, 0); run(c, 0);\nrun(c, 5);", "", true);
			check_registers("run", setup + "int run(int n) { int t = 0; try { t = bad(n) + leaf(); } catch (e) { t = e.line * 100 + leaf(); } return t; }\n`${run(0)} ${run(4)}`;", "4 203");
		});

		// A reference whose element is gone raises where it is read: the statement before it (the last one that named its instruction) is not it
		test("a_dead_reference_raises_at_the_statement_that_reads_it", [this]() {
			const std::string setup = R"(
				class P { int v = 0; }
				array<array<int>> R; array<P> B; array<string> S;
				void fill() { R = [[1, 2], [3, 4], [5, 6]]; S = ["a", "b", "c"]; B = []; for (int i = 1; i <= 3; ++i) { P p; p.v = i; B.push(p); } }
			)";
			check_registers("lines", setup + R"(
				string lines() {
					string out; int t = 0;
					for (int k = 0; k < 10; ++k) {
						fill();
						array<int>& q = R[2];
						P& b = B[2];
						string& s = S[2];
						R.pop(); B.pop(); S.pop();
						try {
							if (k == 0) {
								t += q[0];
							} else if (k == 1) {
								q[0] = 5;
							} else if (k == 2) {
								q[1] += 2;
							} else if (k == 3) {
								t += q.size();
							} else if (k == 4) {
								b.v += 1;
							} else if (k == 5) {
								for (int x : q) { t += x; }
							} else if (k == 6) {
								array<int> c = q; t += c.size();
							} else if (k == 7) {
								b.v++;
							} else if (k == 8) {
								q.push(4);
							} else {
								t += s.size();
							}
						} catch (e) { out += `${e.line} `; }
					}
					return out + `${t}`;
				}
				lines();
			)", "");
			for (const char* use : {"t += q[0];", "q[1] += 2;", "t += q.size();", "b.v += 1;", "array<int> c = q; t += c.size();"}) {
				check_registers("run", setup + "int run() {\n\tfill();\n\tint t = 0;\n\tarray<int>& q = R[2];\n\tP& b = B[2];\n\tR.pop(); B.pop();\n\t" +
				                std::string(use) + "\n\treturn t;\n}\nrun();", "", true);
			}
		});

		// T x = a[i] and a[i] = a[j] over an array that holds its objects inline: each is a copy, whatever changes the array or x after it
		test("a_class_copied_out_of_an_array_is_its_own_object", [this]() {
			check_registers("run", R"(
				class E { int f = 0; float g = 0.5; bool b = false; char c = 'x'; E() {} E(int a) { f = a; g = a * 1.5; b = a > 2; } }
				class Row { array<E> data; }
				string run(int n) {
					Row w; string out; array<E> other;
					for (int i = 0; i < n; i++) { w.data.push(E(i)); other.push(E(i * 10)); }
					for (int i = 0; i < n; i++) {
						E tmp = w.data[i]; tmp.f += 100; w.data[i] = w.data[n - 1 - i]; w.data[n - 1 - i] = tmp; tmp.g = 9.0; w.data[i] = w.data[i]; other[i] = w.data[i];
					}
					array<shared_ptr<E>> keep;
					for (int i = 0; i < n; i++) {
						E t = w.data[i]; auto u = w.data[i]; var v = w.data[i]; const E k = w.data[i]; u.f = 1; v.f = 2; keep.push(make_shared<E>(t)); t.f += 1000;
						out += `${t.f}:${t.g}:${t.b}:${t.c}:${u.f}:${v.f}:${k.f}:${w.data[i].f}:${other[i].f} `;
					}
					E last = w.data.pop(); E first = w.data[0]; E again = first; again.f = 7; w.data.clear(); w.data.push(E(5));
					return out + `${last.f} ${first.f} ${again.f} ${w.data.size()} ${w.data[0].f} ${keep[0].f} ${keep[n - 1].f}`;
				}
				run(5);
			)", "");
		});

		// A throw lands in its handler with the loop's constants and the locals it wrote before it, and leaves by every way out of a catch
		test("a_throw_lands_in_its_handler", [this]() {
			check_registers("run", R"(
				string log;
				class Err { int code = 0; Err(int c) { code = c; } }
				class D { int n; D(int a) { n = a; } ~D() { log += `~${n} `; } }
				int risky(int i) { if (i % 3 == 0) { throw Err(i); } if (i % 3 == 1) { throw "text"; } array<int> xs = [1]; return xs[i]; }
				string run(int n) {
					string out; int total = 0; float half = 0.5;
					for (int i = 0; i < n; i++) {
						int before = total * 2 + 100000;
						try {
							D d = D(i); total += 1; int x = risky(i) + total; total += x * 1000;
						} catch (Err e) { out += `E${e.code}`; total += 10; continue; }
						catch (string s) { out += `S${s}`; if (i > 5) { break; } }
						catch (e) { out += `O${e}`; half += 1.5; }
						out += `|${before}:${total}:${half};`;
					}
					try { try { throw "inner"; } catch (e) { out += e; throw; } } catch (e) { out += `outer ${e}`; }
					try { int z = 0; out += `${total / z}`; } catch (e) { out += `${e} ${total}`; }
					return out + log;
				}
				run(9);
			)", "");
		});

		// A coroutine suspends with its locals, its loop's constants and a try open, beside others of its own body, and may be dropped there
		test("a_coroutine_resumes_where_it_yielded", [this]() {
			check_registers("count", R"(
				string log;
				class D { int n; D(int a) { n = a; } ~D() { log += `~${n} `; } }
				coroutine int count(int n, string tag) {
					int sum = 0; D d = D(n); float f = 0.25;
					for (int i = 0; i < n; i++) {
						sum += i * 100000; f += 1.5; yield sum + 70000; log += `${tag}${i}:${f} `;
						if (i == 2) { try { yield -1; throw "in"; } catch (e) { log += `caught ${e} `; yield -2; } }
					}
					return sum;
				}
				coroutine int nested(int n) { if (n > 0) { for (int v : nested(n - 1)) { yield v * 10 + n; } } yield n; }
				auto a = count(4, "a"); auto b = count(2, "b");
				while (!a.done()) { log += `${a.next()} `; if (!b.done()) { log += `${b.next()} `; } }
				{ auto c = count(5, "c"); c.next(); c.next(); log += "dropped "; }
				for (int v : nested(3)) { log += `${v} `; }
				log;
			)", "");
		});

		// A constructor's bases, field initializers and body, a lambda's captures and a null-guarded chain
		test("constructors_lambdas_and_guards_run_in_registers", [this]() {
			const std::string source = R"(
				int made = 0;
				class Base { int b = 3; string name; Base(string n) { name = n; made++; } int twice() { return b * 2; } }
				class Part : Base { array<int> xs = [1, 2]; int sum; float f = 1; Part(int a, string n) : Base(n + "!") { for (int x : xs) { sum += x * a; } f += a; b += sum; } Part() : Part(5, "d") { sum++; } }
				class N { shared_ptr<N> next; int v = 4; int get() { return v; } }
				string guards(shared_ptr<N> a) { var x = a?.next; var y = a?.next?.v; var z = a?.next?.get(); return `${x == null} ${y} ${z}`; }
				string run(int n) {
					string out; int total = 10; array<function<int(int)>> fs;
					for (int i = 0; i < n; i++) { int k = i * 7; fs.push([k, &total](int x) { total += x; return k + x + total; }); fs.push([](int x) -> int { return x * 2; }); }
					for (int i = 0; i < fs.size(); i++) { out += `${fs[i](i + 1)} `; }
					Part p = Part(n, "p"); Part q = Part(); out += `${p.name}${p.sum} ${p.f} ${p.b} ${p.twice()} ${q.name}${q.sum} ${q.f} ${made} ${total}`;
					shared_ptr<N> a = make_shared<N>(); out += guards(a); a.next = make_shared<N>(); return out + guards(a) + guards(null);
				}
				run(4);
			)";
			for (const char* body : {"run", "Part", "Base", "<lambda>", "guards"}) { check_registers(body, source, ""); }
		});

		// Locals that leave a scope die there, last first, and one another holder still has lives on
		// array<int>& over a var's array types no element: each read through it holds its element to int
		test("a_typed_reference_over_an_untyped_array_checks_the_element_it_reads", [this]() {
			check_registers("first", R"(
				int first(array<int>& xs) { return xs[0]; }
				int second(const array<int>& xs) { int i = 1; return xs[i]; }
				int count(const array<int>& xs) { return xs.size(); }
				int last(const array<int>& xs) { return xs.back(); }
				int take(array<int>& xs) { return xs.pop(); }
				int total(const array<int>& xs) { int t = 0; for (int i = 0; i < xs.size(); ++i) { t += xs[i]; } return t; }
				int each(const array<int>& xs) { int t = 0; for (auto x : xs) { t += x; } return t; }
				void put(array<int>& xs, int v) { xs[0] = v; }
				int look(const map<string, int>& m) { return m["k"]; }
				string run() {
					string out = "";
					var a = ["str", 2];
					try { out += `${first(a)}`; } catch (e) { out += `${e}`; }
					out += "|" + `${second(a)}` + "|" + `${count(a)}` + "|" + `${last(a)}`;
					try { out += "|" + `${total(a)}`; } catch (e) { out += "|" + `${e}`; }
					try { out += "|" + `${each(a)}`; } catch (e) { out += "|" + `${e}`; }
					put(a, 9);
					out += "|" + `${total(a)}` + "|" + `${take(a)}`;
					a.push("end");
					try { out += "|" + `${take(a)}`; } catch (e) { out += "|" + `${e}`; }
					try { out += "|" + `${last(a)}`; } catch (e) { out += "|" + `${e}`; }
					array<var> b = [1.5, 2];
					try { out += "|" + `${first(b)}`; } catch (e) { out += "|" + `${e}`; }
					var m = {"k": "v"};
					try { out += "|" + `${look(m)}`; } catch (e) { out += "|" + `${e}`; }
					array<int> c = [7, 8];
					return out + "|" + `${first(c) + second(c) + count(c) + last(c) + each(c)}`;
				}
				run();
			)", "", false, true);
		});

		// a member read through a reference parameter reads what the parameter names at that moment, and raises as its load does
		test("a_member_read_through_a_reference_reads_what_it_names", [this]() {
			check_registers("weigh", R"(
				class Crate { int weight = 3; string label = "c"; array<int> parts = [1, 2]; }
				class Heavy : Crate { int extra = 40; }
				int weigh(const Crate& a, const Crate& b) { return a.weight * 10 + b.weight; }
				string name_of(const Crate& a) { return a.label + `${a.parts.size()}`; }
				int swap_weigh(Crate& a, Crate& b) { int before = a.weight; a = b; return before * 100 + a.weight; }
				int through_var(var& v) { return v.weight; }
				string run() {
					string out = "";
					Crate one; one.weight = 5;
					Heavy two; two.weight = 7; two.label = "h";
					array<Crate> row = [one, two];
					out += `${weigh(one, two)}` + "|" + `${weigh(row[1], row[0])}` + "|" + name_of(two) + "|" + name_of(row[0]);
					out += "|" + `${swap_weigh(row[0], row[1])}` + "|" + `${row[0].weight}`;
					var loose = one;
					out += "|" + `${through_var(loose)}`;
					loose = 12;
					try { out += "|" + `${through_var(loose)}`; } catch (e) { out += "|" + `${e}`; }
					map<string, Crate> shelf = {"a": one};
					out += "|" + `${weigh(shelf["a"], two)}`;
					return out;
				}
				run();
			)", "");
		});

		// this.field[i] and (*slot)[i] read the element where the array lives: every buffer kind, a copy out, a bound reference, a field that
		// holds no array, an index past the end
		test("an_element_read_over_a_field_or_a_reference_reads_where_the_array_lives", [this]() {
			check_registers("sum_ints", R"(
				class Cell { int v = 0; int w = 1; }
				class Tagged { int v = 0; string tag = "t"; }
				class Box {
					array<int> ints = [10, 20, 30];
					array<float> floats = [1.5, 2.5];
					array<var> mixed = [1, "two", 3.0];
					array<Cell> cells;
					array<Tagged> tagged;
					array<string> words = ["alpha", "beta"];
					string name = "boxed";
					map<string, int> table = {"k": 7};
					var loose = [4, 5, 6];
					int cursor = 1;
					var loose_cursor = 2;

					void fill() {
						for (int i = 0; i < 3; ++i) { Cell c; c.v = i * 2; c.w = i; cells.push(c); Tagged t; t.v = i; t.tag = "t" + `${i}`; tagged.push(t); }
					}
					int sum_ints() { int t = 0; for (int i = 0; i < ints.size(); ++i) { t += ints[i]; } return t; }
					float sum_floats() { float t = 0.0; for (int i = 0; i < floats.size(); ++i) { t += floats[i]; } return t; }
					string show_mixed() { string out = ""; for (int i = 0; i < 3; ++i) { out += `${mixed[i]}` + ","; } return out; }
					int cell_fields() { int t = 0; for (int i = 0; i < cells.size(); ++i) { t += cells[i].v * 10 + cells[i].w; } return t; }
					string tags() { string out = ""; for (int i = 0; i < tagged.size(); ++i) { out += tagged[i].tag; } return out; }
					int copy_out(int i) { Cell c = cells[i]; c.v = 99; return cells[i].v + c.v; }
					int by_ref(int i) { Cell& c = cells[i]; c.v += 5; return cells[i].v; }
					int tagged_ref(int i) { Tagged& t = tagged[i]; t.v += 3; return tagged[i].v; }
					string word(int i) { return words[i]; }
					char letter(int i) { return name[i]; }
					int looked(string k) { return table[k]; }
					int loose_at(int i) { return loose[i]; }
					int constant() { return ints[1] + ints[0]; }
					int swap_ends() { int n = ints.size() - 1; int tmp = ints[0]; ints[0] = ints[n]; ints[n] = tmp; return ints[0] * 100 + ints[n]; }
					int bad(int i) { return ints[i]; }
					int at_cursor() { return ints[cursor]; }
					char name_at_cursor() { return name[cursor]; }
					int cell_at_cursor() { return cells[cursor].v; }
					int at_loose_cursor() { return ints[loose_cursor]; }
					int weigh(const Cell& a, const Cell& b) { return a.v * 100 + b.v; }
					int pair(int i, int j) { return weigh(cells[i], cells[j]); }
				}
				char nth(const string& text, int i) { return text[i]; }
				int total(const array<int>& xs) { int t = 0; for (int i = 0; i < xs.size(); ++i) { t += xs[i]; } return t; }
				int first_of(array<int>& xs) { return xs[0]; }
				float mid(const array<float>& xs) { int i = 1; return xs[i]; }
				int field_of(const array<Cell>& cs, int i) { return cs[i].v; }
				string run() {
					Box b;
					b.fill();
					string out = `${b.sum_ints()}` + "|" + `${b.sum_floats()}` + "|" + b.show_mixed() + "|" + `${b.cell_fields()}` + "|" + b.tags();
					out += "|" + `${b.copy_out(1)}` + "|" + `${b.by_ref(1)}` + "|" + `${b.tagged_ref(2)}` + "|" + b.word(1) + "|" + `${b.letter(2)}`;
					out += "|" + `${b.looked("k")}` + "|" + `${b.loose_at(2)}` + "|" + `${b.constant()}` + "|" + `${b.swap_ends()}` + "|" + `${b.pair(2, 0)}`;
					try { out += "|" + `${b.bad(7)}`; } catch (e) { out += "|" + `${e}`; }
					try { out += "|" + `${b.bad(-1)}`; } catch (e) { out += "|" + `${e}`; }
					b.loose = "text";
					try { out += "|" + `${b.loose_at(1)}`; } catch (e) { out += "|" + `${e}`; }
					b.loose = {"a": 1};
					try { out += "|" + `${b.loose_at(1)}`; } catch (e) { out += "|" + `${e}`; }
					array<int> xs = [3, 4, 5];
					array<float> fs = [0.5, 0.25];
					out += "|" + `${total(xs)}` + "|" + `${first_of(xs)}` + "|" + `${mid(fs)}` + "|" + `${field_of(b.cells, 2)}`;
					out += `|${b.at_cursor()}|${b.name_at_cursor()}|${b.cell_at_cursor()}|${b.at_loose_cursor()}|${nth("hello", 4)}`;
					b.cursor = 5;
					try { out += `|${b.at_cursor()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${b.name_at_cursor()}`; } catch (e) { out += `|${e}`; }
					b.loose_cursor = "k";
					try { out += `|${b.at_loose_cursor()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${nth("hi", 2)}`; } catch (e) { out += `|${e}`; }
					var untyped = [1, "x"];
					try { out += "|" + `${total(untyped)}`; } catch (e) { out += "|" + `${e}`; }
					return out;
				}
				run();
			)", "");
			check_registers("broken", R"(
				int broken(const array<int>& xs) {
					int i = 9;
					return xs[i];
				}
				array<int> two = [1, 2];
				broken(two);
			)", "", true);
		});

		// this.field.m(...) and (*slot).m(...) call the builtin on the receiver where it lives: each kind of receiver, a literal argument, an
		// empty one, a null and an int
		test("a_builtin_call_on_a_field_or_through_a_reference_reads_its_receiver_in_place", [this]() {
			check_registers("sizes", R"(
				class Cell { int v = 0; }
				class Deck {
					array<int> ints = [1, 2, 3];
					array<float> floats = [0.5];
					array<string> words = ["a"];
					array<Cell> cells;
					array<var> mixed = [1, "x"];
					string name = "deck";
					map<string, int> table = {"k": 1};
					var loose = [7, 8];
					var none = null;
					int bump = 4;

					int sizes() { return ints.size() * 1000 + floats.size() * 100 + words.size() * 10 + name.size() + table.size() + mixed.size() + cells.size() + loose.size(); }
					void grow() { ints.push(-1); ints.push(bump); floats.push(2); floats.push(1.5); words.push("b"); mixed.push(2.5); Cell c; c.v = 9; cells.push(c); loose.push("z"); }
					int shrink() { int a = ints.pop(); float f = floats.pop(); string w = words.pop(); return a * 10 + ints.back() + words.size() + (f > 1.0 ? 100 : 0) + w.size(); }
					bool has(int x) { return ints.contains(x); }
					bool keyed(string k) { return table.contains(k); }
					bool empties() { return ints.empty() || words.empty() || name.empty(); }
					string parts() { return name.substr(1, 2) + name.substr(0, 1); }
					int last_cell() { return cells.back().v + cells.size(); }
					void wipe() { ints.clear(); mixed.clear(); }
					int through_none() { return none.size(); }
					var count_like = 3;
					int on_int() { return count_like.size(); }
					int take_all() { int t = 0; while (!ints.empty()) { t += ints.pop(); } return t; }
					int pop_empty() { return ints.pop(); }
					int back_empty() { return ints.back(); }
				}
				int count(const array<int>& xs) { return xs.size(); }
				void add(array<int>& xs, int v) { xs.push(v); xs.push(-2); }
				int drain(array<int>& xs) { int t = 0; while (xs.size() > 0) { t += xs.pop(); } return t; }
				int letters(const string& s) { return s.size() + s.substr(1, 1).size(); }
				bool holds(const map<string, int>& m, const string& k) { return m.contains(k); }
				string run() {
					Deck d;
					string out = `${d.sizes()}`;
					d.grow();
					out += `|${d.sizes()}|${d.shrink()}|${d.has(2)}|${d.has(99)}|${d.keyed("k")}|${d.keyed("z")}|${d.empties()}|${d.parts()}|${d.last_cell()}`;
					try { out += `|${d.through_none()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${d.on_int()}`; } catch (e) { out += `|${e}`; }
					out += `|${d.take_all()}`;
					try { out += `|${d.pop_empty()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${d.back_empty()}`; } catch (e) { out += `|${e}`; }
					d.wipe();
					d.loose = 5;
					try { out += `|${d.sizes()}`; } catch (e) { out += `|${e}`; }
					array<int> xs = [1, 2];
					add(xs, 3);
					out += `|${count(xs)}|${drain(xs)}|${count(xs)}|${letters("abc")}`;
					map<string, int> m = {"a": 1};
					out += `|${holds(m, "a")}|${holds(m, "b")}`;
					var untyped = [1, "x"];
					try { out += `|${drain(untyped)}`; } catch (e) { out += `|${e}`; }
					return out;
				}
				run();
			)", "");
		});

		// + - * / over fields, vars and literals: ints, floats, a mix, a char, an enum, text, null, a class operator, an overflow, a zero divisor
		test("an_operator_over_values_of_no_proven_kind_is_the_sources", [this]() {
			check_registers("ints", R"(
				enum Tone { low, mid, high }
				class Vec {
					int x = 0;
					Vec operator+(const Vec& o) { Vec r; r.x = x + o.x; return r; }
					Vec operator-(int k) { Vec r; r.x = x - k * 10; return r; }
					Vec operator*(int k) { Vec r; r.x = x * k; return r; }
					Vec operator/(int k) { Vec r; r.x = x / k; return r; }
				}
				class Acc {
					int i = 7;
					float f = 2.5;
					var v = 3;
					string s = "ab";
					char c = 'a';
					Tone tone = Tone::mid;
					int ints() { return i + i - 3 * i / 2; }
					float floats() { return f + f - f * f / 2.0; }
					var mixed() { return i + f; }
					var mixed2() { return f - i; }
					var mixed3() { return i * f; }
					var mixed4() { return i / f; }
					int plus_k() { return i + 1; }
					int minus_k() { return i - 1; }
					float fplus_k() { return f + 2; }
					float fminus_k() { return f - 2; }
					var vplus_k() { return v + 5; }
					var vminus_k() { return v - 5; }
					var k_minus_v() { return 5 - v; }
					string text() { return s + s; }
					var loose_text = "ab";
					var text_k() { return loose_text + 1; }
					var chars() { return c + 1; }
					var chars2() { return c - 'a'; }
					var tones() { return tone + 1; }
					var tones2() { return tone - Tone::low; }
					var div_int(int d) { return i / d; }
					var div_var() { return v / v; }
				}
				string show(var x) { return `${x}`; }
				string run() {
					Acc a;
					string out = `${a.ints()}|${a.floats()}|${a.mixed()}|${a.mixed2()}|${a.mixed3()}|${a.mixed4()}|${a.plus_k()}|${a.minus_k()}|${a.fplus_k()}|${a.fminus_k()}`;
					out += `|${a.vplus_k()}|${a.vminus_k()}|${a.k_minus_v()}|${a.text()}|${a.chars()}|${a.chars2()}|${a.tones()}|${a.tones2()}|${a.div_int(2)}|${a.div_int(-2)}|${a.div_var()}`;
					try { out += `|${a.text_k()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${a.div_int(0)}`; } catch (e) { out += `|${e}`; }
					a.i = 9223372036854775807;
					try { out += `|${a.plus_k()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${a.ints()}`; } catch (e) { out += `|${e}`; }
					a.i = -9223372036854775807 - 1;
					try { out += `|${a.minus_k()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${a.div_int(-1)}`; } catch (e) { out += `|${e}`; }
					a.v = "text";
					try { out += `|${a.vplus_k()}`; } catch (e) { out += `|${e}`; }
					try { out += `|${a.vminus_k()}`; } catch (e) { out += `|${e}`; }
					a.v = 2.5;
					out += `|${a.vplus_k()}|${a.vminus_k()}|${a.k_minus_v()}|${a.div_var()}`;
					a.v = null;
					try { out += `|${a.vplus_k()}`; } catch (e) { out += `|${e}`; }
					a.f = 0.0;
					out += `|${a.fminus_k()}|${show(a.f * -1.0 - 0)}|${show(a.f * -1.0 + 0)}|${a.i / 3}`;
					try { out += `|${show(1.5 / a.f)}`; } catch (e) { out += `|${e}`; }
					var p = Vec(); p.x = 4;
					var q = Vec(); q.x = 6;
					var r = p + q;
					var d = q - 1;
					var m = q * 3;
					var h = q / 2;
					out += `|${r.x}|${d.x}|${m.x}|${h.x}`;
					var big = 9223372036854775807;
					try { out += `|${big * 2}`; } catch (e) { out += `|${e}`; }
					try { out += `|${big - (0 - 5)}`; } catch (e) { out += `|${e}`; }
					return out;
				}
				run();
			)", "");
		});

		// each comparison as a branch over ints, floats, a NaN, text, chars, bools, enums, null, a class operator and operands with no order
		test("a_compare_and_branch_over_values_of_no_proven_kind_is_the_sources", [this]() {
			check_registers("ints", R"(
				enum Tone { low, mid, high }
				class Ord { int k = 0; bool operator<(const Ord& o) { return k < o.k; } bool operator==(const Ord& o) { return k == o.k; } }
				class Box {
					int i = 3; int j = 5; float f = 1.5; float g = 1.5; var v = 3; var w = "b"; string s = "a"; string t = "b"; char c = 'x'; bool b = true; Tone tone = Tone::mid; var none = null;
					string ints() { string o = ""; if (i < j) { o += "a"; } if (i <= j) { o += "b"; } if (i == j) { o += "c"; } if (i != j) { o += "d"; } if (i > j) { o += "e"; } if (i >= j) { o += "f"; } if (j >= j) { o += "g"; } if (j > j) { o += "h"; } return o; }
					string floats() { string o = ""; if (f < g) { o += "a"; } if (f <= g) { o += "b"; } if (f == g) { o += "c"; } if (f != g) { o += "d"; } if (f > i) { o += "e"; } if (i >= f) { o += "f"; } return o; }
					string mixed() { string o = ""; if (v < j) { o += "a"; } if (v == i) { o += "b"; } if (s < t) { o += "c"; } if (s == t) { o += "d"; } if (w == t) { o += "e"; } if (c == 'x') { o += "f"; } if (b == true) { o += "g"; } if (tone == Tone::mid) { o += "h"; } if (tone != Tone::low) { o += "i"; } if (none == null) { o += "j"; } if (v != null) { o += "k"; } return o; }
					int count_to(int n) { int k = 0; while (k < i * n) { k = k + j; } return k; }
					string nan() { float z = 0.0; var q = z / z; string o = ""; if (q < f) { o += "a"; } if (q >= f) { o += "b"; } if (q != q) { o += "c"; } if (q == q) { o += "d"; } if (!(q < f)) { o += "e"; } return o; }
					var bad() { if (v < w) { return 1; } return 0; }
				}
				string run() {
					Box x;
					string out = `${x.ints()}|${x.floats()}|${x.mixed()}|${x.count_to(4)}|${x.nan()}`;
					try { out += `|${x.bad()}`; } catch (e) { out += `|${e}`; }
					var p = Ord(); p.k = 1;
					var q = Ord(); q.k = 2;
					out += `|${p < q}|${q < p}|${p == q}`;
					if (p < q) { out += "|lt"; }
					if (p == p) { out += "|eq"; }
					x.v = 2.5;
					out += `|${x.mixed()}`;
					return out;
				}
				run();
			)", "");
		});

		// a store into a local of an enum, a char, text or a var, as a statement and as a value, and a constructor's field initialisers of each kind
		test("a_store_into_a_managed_local_and_a_field_initialiser_are_the_sources", [this]() {
			check_registers("kinds", R"(
				enum Tone { low, mid, high }
				enum Mark { none, star }
				class Cell { int v = 0; }
				class Seed {
					int count = 3;
					float ratio = 0.5;
					bool on = true;
					string name = "seed";
					char tag = 'q';
					Tone tone = Tone::mid;
					var loose = 7;
					array<int> ints = [1, 2];
					map<string, int> table = {"a": 1};
					Cell cell;
					float widened = 2;
					Seed(int n) { count = count + n; name = name + `${n}`; }
				}
				Tone pick(int n) { Tone t = Tone::low; if (n > 1) { t = Tone::high; } else if (n == 1) { t = Tone::mid; } return t; }
				char shift(char c, int n) { char out = c; if (n > 0) { out = 'z'; } return out; }
				string kinds(int n) {
					Tone t = Tone::low;
					char c = 'a';
					string s = "x";
					var v = 1;
					Mark m = Mark::none;
					float f = 1.0;
					for (int i = 0; i < n; ++i) {
						t = pick(i);
						c = shift(c, i);
						s = s + "y";
						v = i;
						m = Mark::star;
						f = i;
					}
					v = "text";
					v = t;
					Tone kept = t = Tone::mid;
					return `${t}|${c}|${s}|${v}|${m}|${f}|${kept}`;
				}
				Tone fresh(int n) { Tone t; if (n > 0) { t = Tone::high; } return t; }
				string each_turn(int n) { string out = ""; for (int i = 0; i < n; ++i) { Tone t; Mark m; if (i == 1) { t = Tone::mid; m = Mark::star; } else { t = Tone::high; } out += `${t}${m},`; } return out; }
				Tone from_var(var v) { Tone t = Tone::low; t = v; return t; }
				string run() {
					Seed a = Seed(4);
					string out = `${a.count}|${a.ratio}|${a.on}|${a.name}|${a.tag}|${a.tone}|${a.loose}|${a.ints}|${a.table.size()}|${a.cell.v}|${a.widened}`;
					out += "|" + kinds(3) + "|" + kinds(0);
					out += `|${fresh(1)}|${fresh(0)}|${each_turn(3)}|${from_var(Tone::high)}`;
					try { out += `|${from_var(2)}`; } catch (e) { out += `|${e}`; }
					try { out += `|${from_var(Mark::star)}`; } catch (e) { out += `|${e}`; }
					var w = Tone::low;
					try { w = 5; out += `|${w}`; } catch (e) { out += `|${e}`; }
					return out;
				}
				run();
			)", "");
		});

		// o.f op= v, o.f++ and a chained store keep their receiver and their value: ints, floats, text, a var, a class operator, a nested member,
		// an element, a wrong kind and an overflow
		test("a_compound_member_store_keeps_its_receiver", [this]() {
			check_registers("bump", R"(
				class Money { int cents = 0; Money operator+(const Money& o) { Money r; r.cents = cents + o.cents; return r; } }
				class Inner { int n = 1; float f = 0.5; string s = "a"; Money m; var v = 2; array<int> xs = [1]; }
				class Outer { Inner in; int total = 0; }
				void bump(Inner& i, int by) { i.n += by; i.f += by; i.s += "b"; i.v += by; i.n -= 1; i.n *= 2; }
				void pay(Inner& i, const Money& more) { i.m += more; }
				int post(Inner& i) { int old = i.n++; i.n--; ++i.n; return old * 100 + i.n; }
				string run() {
					Inner a;
					bump(a, 3);
					Money extra; extra.cents = 250;
					pay(a, extra);
					pay(a, extra);
					Outer o;
					o.in.n += 5;
					o.in.s += "z";
					o.total += o.in.n;
					string out = `${a.n}|${a.f}|${a.s}|${a.v}|${a.m.cents}|${o.in.n}|${o.in.s}|${o.total}|${post(a)}`;
					int x = 0; int y = 0;
					x = y = 4;
					a.xs[0] += 6;
					out += `|${x + y}|${a.xs[0]}`;
					a.v = "text";
					try { bump(a, 1); } catch (e) { out += `|${e}`; }
					a.n = 9223372036854775807;
					try { bump(a, 1); } catch (e) { out += `|${e}`; }
					return out;
				}
				run();
			)", "");
		});

		// o.f op= v on a plain int or float field is a register op that computes in the field; what it declines (a var or text field, an
		// accessor, another kind on the right, a fault) is the source's
		test("a_compound_member_store_computes_in_its_field", [this]() {
			const std::string source = R"(
				class Item { int supply = 10; int traded = 0; float weight = 1.5; var loose = 3; string tag = "i"; }
				class Heavy : Item { int extra = 7; }
				class Watched { int n = 0; int _get_n() { return n; } void _set_n(int v) { n = v * 2; } }
				class Box { Item item; array<Item> items; int count = 0; }
				int through(Item& it, int q) { it.supply -= q; it.traded += q; it.weight *= 2; it.supply++; return it.supply; }
				int held(shared_ptr<Item> it, int q) { it.supply += q; it.traded -= q; return it.supply * 100 + it.traded; }
				string run() {
					string out = "";
					Item a; Heavy h; Box box; box.items.push(a); box.items.push(h);
					for (int k = 0; k < 4; k++) {
						a.supply += k; a.traded -= 1; a.weight += 0.25; a.weight /= 2; a.supply *= 2; a.supply %= 7; a.supply <<= 1; a.supply |= 1;
						h.supply += 3; h.extra -= k; h.extra++;
						out += `${a.supply},${a.traded},${a.weight},${h.supply},${h.extra};`;
						out += `${through(a, k)},${through(h, 1)},${through(box.items[k % 2], 2)};`;
						box.item.supply += 5; box.items[k % 2].traded += k; box.count += box.item.supply;
						int got = (a.supply += 2) + (a.traded++) + (++a.traded);
						out += `${got},${a.supply},${a.traded},${box.count},${box.items[0].traded};`;
						a.loose += 4; a.tag += "x"; a.weight += 1;
						out += `${a.loose},${a.tag},${a.weight};`;
					}
					shared_ptr<Item> sp = make_shared<Item>();
					out += `${held(sp, 4)},${held(sp, 1)};`;
					Watched w; w.n += 3; w.n += 3; out += `${w.n};`;
					a.supply = 9223372036854775807;
					try { a.supply += 1; } catch (e) { out += `[${e}]`; }
					try { a.traded /= 0; } catch (e) { out += `[${e}]`; }
					try { a.traded++; a.supply++; } catch (e) { out += `[${e}]`; }
					return out + `${a.supply},${a.traded}`;
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("[Integer overflow in '+='][Division by zero]") != std::string::npos, "the program ran: " + expected);
			check_registers("through", source, expected);
			const std::string listing = register_listing("through", source);
			check_true(listing.find("\tMEMBER_COMPOUND ") != std::string::npos, "through's compound stores are register ops: " + listing);
			check_true(listing.find("stack MEMBER_COMPOUND") == std::string::npos, "none starts outside the loop: " + listing);
		});

		// A scalar into a var's or an untagged local, and a scalar or text into a field of this under the stamp the field holds, are register ops;
		// text is shared, so what either side appends afterwards is its own
		test("a_store_under_the_stamp_its_holder_keeps_is_a_register_op", [this]() {
			const std::string source = R"(
				enum Kind { num, plus, minus }
				class Token { Kind kind = Kind::num; string text = ""; int value = 0; char mark = 'x'; float weight = 0.0; bool ok = false; var loose = 1; string note = "n";
					Token(Kind k, string t, int v) { kind = k; text = t; value = v; }
					void retag(Kind k, string t) { kind = k; text = t; mark = 'y'; weight = 2.5; ok = true; }
					string swap_text(string t) { string old = text; text = t; return old; }
					void self() { text = text; note = text; text = note + "!"; }
					void into_var(int i) { loose = i; loose = "s"; loose = 2.5; loose = Kind::plus; loose = i; }
					string show() { return `${kind}/${text}/${value}/${mark}/${weight}/${ok}/${loose}/${note}`; }
				}
				string vars(int n) {
					var t = 0; var u = 1.5; var s = "a"; var k = Kind::num; var c = 'q'; var b = false;
					string out = "";
					for (int i = 0; i < n; i++) {
						t = t + 1; u = u + 0.5; t = i; b = !b; c = 'r';
						if (i == 2) { t = 2.5; out += `${t};`; t = i; }
						if (i == 3) { t = "text"; out += `${t};`; t = i; k = Kind::minus; }
						if (i == 4) { u = 7; out += `${u};`; u = 0.5; }
					}
					int typed = 0; float f = 0.0; char ch = 'a'; bool flag = false; Kind kind = Kind::num;
					for (int i = 0; i < n; i++) { typed = i; f = i; ch = 'b'; flag = i > 1; kind = Kind::plus; }
					return out + `${t},${u},${s},${k},${c},${b},${typed},${f},${ch},${flag},${kind}`;
				}
				string run() {
					string out = "";
					string name = "abc";
					Token tok(Kind::plus, name, 7);
					name += "d";
					out += tok.show() + "|" + name + "|";
					for (int i = 0; i < 4; i++) {
						tok.retag(i % 2 == 0 ? Kind::minus : Kind::num, name + `${i}`);
						string old = tok.swap_text("t" + `${i}`);
						old += "z";
						tok.self();
						tok.into_var(i);
						out += tok.show() + "|" + old + "|";
					}
					Token other(Kind::num, tok.text, 1);
					other.text += "?";
					return out + tok.text + "|" + other.text + "|" + vars(6);
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("plus/abc/7/x") != std::string::npos && expected.find("|t3!|t3!?|") != std::string::npos, "the program ran: " + expected);
			check_registers("vars", source, expected);
			const std::string vars = register_listing("vars", source);
			check_true(vars.find("\tSTORE_V ") != std::string::npos && vars.find("stack STORE") == std::string::npos, "a var local's stores are register ops: " + vars);
			const std::string retag = register_listing("retag", source);
			check_true(retag.find("\tTHIS_SET_V ") != std::string::npos && retag.find("stack STORE") == std::string::npos, "a field's stores are register ops: " + retag);
		});

		// + - * / over a var's numbers are the plain ones; every other pairing a var can hold is the source's operator and its error
		test("an_operator_over_a_vars_numbers_is_the_plain_ones", [this]() {
			const std::string source = R"(
				enum Kind { num, plus, minus }
				class Money { int cents = 0; Money(int c) { cents = c; } Money operator+(const Money& o) { return Money(cents + o.cents); } Money operator+(int o) { return Money(cents + o); } }
				string mix(var a, var b) {
					string out = "";
					try { out += `${a + b},`; } catch (e) { out += `[${e}],`; }
					try { out += `${a - b},`; } catch (e) { out += `[${e}],`; }
					try { out += `${a * b},`; } catch (e) { out += `[${e}],`; }
					try { out += `${a / b},`; } catch (e) { out += `[${e}],`; }
					try { out += `${a + 1},${a - 1}`; } catch (e) { out += `[${e}]`; }
					return out + ";";
				}
				string loops(int n) {
					var t = 0; var u = 0.5; var one = 1; var half = 0.25; var big = 9223372036854775800;
					string out = "";
					for (int i = 0; i < n; i++) { t = t + one; t = t * 2 - one; u = u + half; u = u * 2.0 / 3.0; t = t - 3; }
					out += `${t},${u},`;
					try { for (int i = 0; i < 20; i++) { big = big + one; } out += "no overflow"; } catch (e) { out += `[${e}]`; }
					var k = Kind::plus; var j = Kind::minus;
					try { var s = k + one; out += `,${s}`; } catch (e) { out += `,[${e}]`; }
					try { var s = k + j; out += `,${s}`; } catch (e) { out += `,[${e}]`; }
					var d = 7; var z = 0;
					try { var q = d / z; out += `,${q}`; } catch (e) { out += `,[${e}]`; }
					var m = Money(5);
					var m2 = m + Money(7); var m3 = m + 3;
					return out + `,${m2.cents},${m3.cents}`;
				}
				string run() {
					return mix(7, 2) + mix(7.5, 2) + mix(7, 2.5) + mix(1.5, 0.5) + mix("a", "b") + mix("a", 1) + mix(true, 2) + mix('c', 1) + mix(Kind::plus, 1) + mix(7, 0) + mix(null, 1) + loops(6);
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("9,5,14,3,8,6;9.5,5.5,15.0,3.75,8.5,6.5;") == 0 && expected.find("[Division by zero]") != std::string::npos, "the program ran: " + expected);
			check_registers("loops", source, expected);
		});

		// a field read finds its object behind every kind of reference, and what a reference no longer names raises as its dereference does
		test("a_field_is_read_through_every_reference", [this]() {
			const std::string source = R"(
				class P { int x = 1; float f = 0.5; string s = "s"; array<int> xs = [1, 2]; P(int a) { x = a; s = `p${a}`; xs.push(a); } int kind() { return 1; } }
				class D : P { int y = 5; D(int a) : P(a) { y = a * 2; } int kind() override { return 2; } }
				class Box { P inner = P(7); array<P> ps; map<string, P> named; }
				int rd(P& p) { return p.x; }
				int twice(P& p) { return rd(p) + rd(p) + p.x; }
				int vx(var& v) { return v.x; }
				string reads(int n) {
					string out = "";
					P a = P(3);
					array<P> arr; arr.push(P(10)); arr.push(P(11)); arr.push(P(12));
					array<P> mixed; mixed.push(P(20)); mixed.push(D(21)); mixed.push(P(22));
					array<var> vs; vs.push(P(30)); vs.push(D(31));
					map<string, P> m; m["a"] = P(40); m["b"] = D(41);
					Box b; b.ps.push(P(50)); b.named["k"] = P(51);
					shared_ptr<P> sp = make_shared<P>(60); shared_ptr<P> sd = make_shared<D>(61);
					P& e = arr[1]; P& m1 = mixed[1]; var& v1 = vs[1]; P& ma = m["a"]; P& mb = m["b"]; P& bi = b.inner; P& bp = b.ps[0]; P& bn = b.named["k"]; P& vr = sp;
					int t = 0;
					for (int i = 0; i < n; i++) {
						t += a.x + rd(a) + twice(a) + vx(a);
						t += e.x + rd(e) + rd(arr[i % 3]) + twice(arr[2]) + e.xs.size();
						t += m1.x + rd(m1) + rd(mixed[i % 3]) + m1.kind() + vx(m1);
						t += v1.x + vx(v1) + vx(vs[i % 2]);
						t += ma.x + rd(mb) + mb.kind() + rd(m["a"]);
						t += bi.x + bp.x + bn.x + rd(b.inner) + rd(b.ps[0]) + rd(b.named["k"]);
						t += vr.x + rd(sp) + rd(sd) + sd.kind() + twice(sp);
					}
					out += `${t} ${e.s}${m1.s}${v1.s}${mb.s}${bi.s}${bp.s}${bn.s}${vr.s} ${e.f + m1.f + ma.f}`;
					P& last = arr[2];
					arr.pop(); out += " ";
					try { out += `${last.x}`; } catch (e1) { out += `[${e1}]`; }
					try { out += last.s; } catch (e2) { out += `[${e2}]`; }
					try { out += `${rd(last)}`; } catch (e3) { out += `[${e3}]`; }
					arr.insert(0, P(9)); try { out += `${e.x}`; } catch (e4) { out += `[${e4}]`; }
					vs.pop(); try { out += `${v1.x}`; } catch (e5) { out += `[${e5}]`; }
					m.erase("a"); try { out += `${ma.x}`; } catch (e6) { out += `[${e6}]`; }
					m["a"] = P(8); try { out += `${ma.x}`; } catch (e7) { out += `[${e7}]`; }
					sp = null; try { out += `${vr.x}`; } catch (e8) { out += `[${e8}]`; }
					try { out += `${twice(vr)}`; } catch (e9) { out += `[${e9}]`; }
					return out;
				}
				reads(12);
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("p11p21p31p41p7p50p51p60 1.5 [Reference to a removed array element][Reference to a removed array element][Reference to a removed array element]11") != std::string::npos &&
						expected.find("[Reference to a removed map entry]") != std::string::npos && expected.find("[Reference to a destroyed object]") != std::string::npos, "the program ran: " + expected);
			check_registers("reads", source, expected);
			check_registers("rd", source, expected);
		});

		// (*slot)[i] and (*slot).m() over a reference that names no slot: a typed array's element, an array of arrays' row, a map's entry, a
		// field. Each reads the text or the array where the reference finds it, sees what the element holds now, and raises as its load does
		test("a_reference_to_an_element_an_entry_or_a_field_is_indexed_and_called_where_it_is_kept", [this]() {
			const std::string source = R"(
				class Bag { string name = "bagged"; array<int> ints = [7, 8, 9]; array<float> floats = [0.5, 1.5]; array<string> words = ["w0", "w1"]; }
				char nth(const string& text, int i) { return text[i]; }
				int chars(const string& text) { int t = 0; for (int i = 0; i < text.size(); ++i) { t += text[i] - 'a'; } return t; }
				int total(const array<int>& xs) { int t = 0; for (int i = 0; i < xs.size(); ++i) { t += xs[i]; } return t; }
				float ftotal(const array<float>& xs) { float t = 0.0; for (int i = 0; i < xs.size(); ++i) { t += xs[i]; } return t; }
				string joined(const array<string>& ws) { string out = ""; for (int i = 0; i < ws.size(); ++i) { out += ws[i]; } return out; }
				int grow(array<int>& xs, int v) { xs.push(v); return xs.back() * 10 + xs.size(); }
				int shrink(array<int>& xs) { return xs.pop(); }
				bool none(const array<int>& xs) { return xs.empty(); }
				string cut(const string& text) { return text.substr(1, 2); }
				int loosely(var& v, int i) { return v[i]; }
				string reads() {
					array<string> names = ["alpha", "beta", "gamma"];
					array<array<int>> grid = [[1, 2, 3], [4, 5, 6]];
					array<array<float>> fgrid = [[0.5, 1.5], [2.5]];
					array<array<string>> wgrid = [["a", "b"], ["c"]];
					map<string, string> titles = {"k": "kappa"};
					map<string, array<int>> lists = {"k": [10, 20]};
					array<var> loose = [[3, 4], "vee", 5];
					Bag bag; array<Bag> bags; bags.push(Bag());
					string out = "";
					for (const auto& n : names) { out += nth(n, 1); out += `${chars(n)}` + cut(n); out += n[0]; out += `${n.size()}`; }
					for (auto& row : grid) { out += `${total(row)}|${grow(row, 1)}|${none(row)}|${row[1]}|${row.size()}|`; }
					for (auto& row : fgrid) { out += `${ftotal(row)}|${row[0]}|`; }
					for (auto& row : wgrid) { out += joined(row) + row[0]; }
					for (auto& [k, v] : titles) { out += nth(v, 2); out += `${chars(v)}`; out += v[1]; }
					for (auto& [k, v] : lists) { out += `${total(v)}|${grow(v, 5)}|${shrink(v)}|${v[1]}|`; }
					for (auto& v : loose) { try { out += `${loosely(v, 1)}${v[0]}|`; } catch (e) { out += `[${e}]`; } }
					out += nth(bag.name, 3); out += `${total(bag.ints)}|${ftotal(bag.floats)}|` + joined(bag.words);
					out += nth(bags[0].name, 0); out += `${total(bags[0].ints)}|`;
					string& s = names[2]; array<int>& r = grid[1]; string& t = titles["k"]; array<int>& l = lists["k"]; array<float>& f = fgrid[0];
					out += s[0]; out += `${s.size()}${r[0]}${r.size()}`; out += t[4]; out += `${l[0]}${f[1]}|`;
					names[2] = "delta"; grid[1] = [9]; titles["k"] = "omega"; lists["k"] = [1]; fgrid[0] = [4.5];
					out += s[0]; out += `${s.size()}${r[0]}${r.size()}`; out += t[4]; out += `${l[0]}${f[0]}|`;
					names.insert(0, "zeta"); grid.insert(0, [8, 8]);
					out += s[0]; out += `${r[0]}|`;
					try { out += s[9]; } catch (e) { out += `[${e}]`; }
					try { out += `${r[4]}`; } catch (e) { out += `[${e}]`; }
					try { out += `${f[-1]}`; } catch (e) { out += `[${e}]`; }
					return out;
				}
				reads();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("l33lpa5e24etb4a30amg56|14|false|2|4|15|14|false|5|4|2.0|0.5|2.5|2.5|abaccp40a30|53|5|20|") == 0 &&
			           expected.find("g544a101.5|d591a14.5|d9|[String index 9 out of bounds for string of size 5][Array index 4 out of bounds for array of size 1]") != std::string::npos, "the program ran: " + expected);
			for (const char* body : {"reads", "nth", "chars", "total", "ftotal", "joined", "grow", "none"}) { check_registers(body, source, expected); }
			check_registers("gone", R"(
				string gone() {
					string out = "";
					for (int k = 0; k < 8; ++k) {
						array<string> names = ["alpha", "beta"]; array<array<int>> grid = [[1, 2], [3, 4]]; array<array<float>> fgrid = [[0.5], [1.5]];
						map<string, string> titles = {"k": "kappa"}; map<string, array<int>> lists = {"k": [10, 20]};
						string& s = names[1]; array<int>& r = grid[1]; array<float>& f = fgrid[1]; string& t = titles["k"]; array<int>& l = lists["k"];
						names.pop(); grid.pop(); fgrid.pop(); titles.erase("k"); lists.erase("k");
						try {
							if (k == 0) {
								out += s[0];
							} else if (k == 1) {
								out += `${s.size()}`;
							} else if (k == 2) {
								out += `${r[0]}`;
							} else if (k == 3) {
								out += `${r.size()}`;
							} else if (k == 4) {
								out += `${f[0]}`;
							} else if (k == 5) {
								out += t[0];
							} else if (k == 6) {
								out += `${l[1]}`;
							} else {
								out += `${l.empty()}`;
							}
						} catch (e) { out += `[${e} ${e.line}]`; }
					}
					return out;
				}
				gone();
			)", "");
			for (const char* use : {"out += s[0];", "t += r[0];", "t += r.size();", "t += f[0] > 0.0 ? 1 : 0;"}) {
				check_registers("run", "string run() {\n\tarray<string> names = [\"a\", \"b\"]; array<array<int>> grid = [[1], [2]]; array<array<float>> fgrid = [[0.5], [1.5]];\n\tstring& s = names[1]; array<int>& r = grid[1]; array<float>& f = fgrid[1];\n\tstring out = \"\"; int t = 0;\n\tnames.pop(); grid.pop(); fgrid.pop();\n\t" +
				                std::string(use) + "\n\treturn out + `${t}`;\n}\nrun();", "", true);
			}
		});

		// a[i].field over an array that holds its objects by handle (class values that are not kept inline, shared_ptr elements, a var array):
		// the field is read through the element where the array keeps it, whatever spells the array and the index. An element of another class
		// than the read met last, a null, a number, an index past the end, an element replaced and a temporary array answer as the general read
		test("a_field_of_an_arrays_element_is_read_where_the_element_keeps_it", [this]() {
			const std::string source = R"(
				enum Kind { num, word, mark }
				string log = "";
				class Tok {
					Kind kind; string text; int value = 0; float w = 0.5; bool on = true; var any = 3; array<int> xs = [1, 2];
					Tok(Kind k, string t, int v) { kind = k; text = t; value = v; w = v * 0.5; on = v % 2 == 0; any = t; xs.push(v); }
					~Tok() { log += `~${value}`; }
				}
				class Wide : Tok { int extra = 5; Wide(int v) : Tok(Kind::mark, "wide", v) { extra = v + 1; } }
				class Other { int pad = 9; int value = 77; string text = "other"; }
				class Lexer {
					array<Tok> toks; int pos = 0; var loose = 2;
					Kind peek() { return toks[pos].kind; }
					string text() { return toks[pos].text; }
					int value() { return this.toks[pos].value; }
					float weight(int i) { return toks[i].w; }
					bool on(int i) { return toks[i + 0].on; }
					string any(int i) { return `${toks[i * 1].any}`; }
					int part(int i) { return toks[i].xs[1] + toks[i].xs.size(); }
					int at_loose() { return toks[loose].value; }
					int sum() { int t = 0; for (int i = 0; i < toks.size(); ++i) { t += toks[i].value; if (toks[toks.size() - 1 - i].kind == Kind::word) { t += 100; } } return t; }
				}
				class Shelf {
					array<shared_ptr<Tok>> held; array<var> mixed; int pos = 0;
					int held_value() { return held[pos].value; }
					string held_text() { return held[pos].text; }
					Kind held_kind() { return held[pos].kind; }
					int mixed_value() { return mixed[pos].value; }
					string mixed_text() { return mixed[pos].text; }
				}
				int through(Lexer& p, int i) { return p.toks[i + 0].value; }
				int of_param(const array<Tok>& xs, int i) { return xs[i * 1].value; }
				int of_value(array<Tok> xs, int i) { return xs[i - 0].value; }
				int nested(array<array<Tok>>& g, int i, int j) { return g[i][j + 0].value; }
				array<Tok> made(int n) { array<Tok> xs; for (int i = 0; i < n; ++i) { xs.push(Tok(Kind::num, "m", 70 + i)); } return xs; }
				array<shared_ptr<Tok>> shared(int n) { array<shared_ptr<Tok>> xs; for (int i = 0; i < n; ++i) { xs.push(make_shared<Tok>(Kind::num, "s", 80 + i)); } return xs; }
				array<var> vars(int n) { array<var> xs; for (int i = 0; i < n; ++i) { xs.push(make_shared<Tok>(Kind::num, "v", 90 + i)); } return xs; }
				string run() {
					Lexer lx; Shelf sh; string out = "";
					lx.toks.push(Tok(Kind::num, "one", 1)); lx.toks.push(Tok(Kind::word, "two", 2)); lx.toks.push(Wide(3));
					array<Tok> local; local.push(Tok(Kind::word, "loc", 10)); local.push(Wide(11));
					array<array<Tok>> grid; grid.push(local); grid.push(lx.toks);
					sh.held.push(make_shared<Tok>(Kind::num, "h0", 21)); sh.held.push(make_shared<Wide>(22)); sh.held.push(null);
					sh.mixed.push(Tok(Kind::word, "l0", 23)); sh.mixed.push(Other()); sh.mixed.push(make_shared<Wide>(24)); sh.mixed.push(5); sh.mixed.push(null);
					for (int round = 0; round < 3; ++round) {
						for (int r = 0; r < 3; ++r) {
							lx.pos = r;
							out += `${lx.peek()}:${lx.text()}:${lx.value()}:${lx.weight(r)}:${lx.on(r)}:${lx.any(r)}:${lx.part(r)} `;
							out += `${through(lx, r)}${of_param(lx.toks, r)}${of_value(lx.toks, r)}${local[r % 2].value}${local[r % 2].kind}${nested(grid, r % 2, 1)} `;
						}
						for (int i = 0; i < 5; ++i) {
							sh.pos = i;
							try { out += `${sh.held_value()}${sh.held_text()}${sh.held_kind()} `; } catch (e) { out += `[${e}]`; }
							try { out += `${sh.mixed_value()}${sh.mixed_text()} `; } catch (e) { out += `[${e}]`; }
						}
						lx.toks[0].any = round; lx.toks[1] = Tok(Kind::num, "swapped", 8 + round);
						out += "/";
					}
					out += `${lx.sum()} ${lx.at_loose()} `;
					int t = 0;
					for (int i = 0; i < 6; ++i) { t += local[i % 2].value + lx.toks[i % 3].value; }
					out += `${t} `;
					lx.pos = 3; try { out += `${lx.peek()}`; } catch (e) { out += `[${e}]`; }
					lx.pos = -1; try { out += `${lx.value()}`; } catch (e) { out += `[${e}]`; }
					lx.loose = "x"; try { out += `${lx.at_loose()}`; } catch (e) { out += `[${e}]`; }
					lx.toks.pop(); lx.pos = 2; try { out += `${lx.text()}`; } catch (e) { out += `[${e}]`; }
					lx.toks[0] = Wide(40); lx.pos = 0; out += ` ${lx.peek()}:${lx.text()}:${lx.value()} `;
					int i = 2;
					log = ""; out += `${made(3)[i - 1].value}`; out += log + " ";
					log = ""; out += `${shared(3)[i - 1].value}`; out += log + " ";
					log = ""; out += `${vars(3)[i - 1].value}`; out += log + " ";
					log = ""; out += made(3)[i - 1].text; out += log + " ";
					log = ""; out += shared(3)[i - 1].text; out += log + " ";
					log = ""; out += vars(3)[i - 1].text; out += log + " ";
					log = ""; int kept = made(3)[i - 1].value; out += `${kept}` + log;
					return out;
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("num:one:1:0.5:false:one:5 11110word11 word:two:2:1.0:true:two:5 22211mark2 mark:wide:3:1.5:false:wide:5 33310word11 21h0num 23l0 22widemark 77other [Cannot access 'value' on null]24wide ") == 0 &&
			           expected.find("[int has no member 'value']") != std::string::npos && expected.find("[Array index 3 out of bounds for array of size 3][Array index -1 out of bounds for array of size 3][Array index must be an integer][Array index 2 out of bounds for array of size 2] mark:wide:40 ") != std::string::npos &&
			           expected.find("81~82~81~80 91~92~91~90 ") != std::string::npos, "the program ran: " + expected);
			for (const char* body : {"run", "peek", "text", "value", "on", "any", "part", "at_loose", "sum", "held_value", "held_text", "held_kind", "mixed_value", "mixed_text", "through", "of_param", "of_value", "nested"}) {
				check_registers(body, source, expected);
			}
		});

		// One field read that meets objects of several classes (a base's handles over its subclasses, a var array of unrelated classes with a
		// member of the same name at another slot): each class is read at its own slot, more classes than a site keeps rows for included, and a
		// class whose member is private, a method or missing answers as the general read every time
		test("a_field_read_over_objects_of_several_classes_reads_each_at_its_own_slot", [this]() {
			const std::string source = R"(
				class Base { int id = 1; string name = "base"; bool alive = true; float w = 0.5; }
				class A : Base { int a = 10; A(int i) { id = i; name = `a${i}`; } }
				class B : Base { float pad = 0.25; int b = 20; B(int i) { id = i; name = `b${i}`; alive = i % 2 == 0; } }
				class C : B { string c = "c"; C(int i) : B(i) { name = `c${i}`; w = i * 1.5; } }
				class D : Base { D(int i) { id = i; name = `d${i}`; } }
				class E : Base { int e = 1; E(int i) { id = i; name = `e${i}`; } }
				class F : Base { int f = 1; F(int i) { id = i; name = `f${i}`; } }
				class G : Base { int g = 1; G(int i) { id = i; name = `g${i}`; } }
				class Other { string name = "other"; float w = 9.5; int id = 99; bool alive = false; }
				class Shy { int id = 7; private: string name = "shy"; public: bool alive = true; float w = 1.0; }
				class Method { int id = 8; bool alive = true; float w = 2.0; string name() { return "called"; } }
				int ids(array<shared_ptr<Base>>& xs) { int t = 0; for (auto& e : xs) { t = t * 3 + e.id; if (e.alive) { t += 1; } } return t % 1000003; }
				string names(array<var>& xs) { string out = ""; for (auto& e : xs) { try { out += `${e.name}:${e.id}:${e.w} `; } catch (err) { out += `[${err}] `; } } return out; }
				int one(Base& b) { return b.id; }
				float weigh(const Base& b) { return b.w; }
				int at(array<shared_ptr<Base>>& xs, int i) { return xs[i].id; }
				int of_var(var v) { return v.id; }
				string run() {
					array<shared_ptr<Base>> xs; array<var> vs;
					for (int i = 0; i < 24; ++i) {
						int pick = (i * 7 + i / 3) % 8;
						if (pick == 0) { xs.push(make_shared<A>(i)); } else if (pick == 1) { xs.push(make_shared<B>(i)); } else if (pick == 2) { xs.push(make_shared<C>(i)); }
						else if (pick == 3) { xs.push(make_shared<D>(i)); } else if (pick == 4) { xs.push(make_shared<E>(i)); } else if (pick == 5) { xs.push(make_shared<F>(i)); }
						else if (pick == 6) { xs.push(make_shared<G>(i)); } else { xs.push(make_shared<Base>()); }
					}
					vs.push(A(1)); vs.push(Other()); vs.push(B(2)); vs.push(Shy()); vs.push(C(3)); vs.push(Other()); vs.push(Method()); vs.push(A(4)); vs.push(5); vs.push(null); vs.push(make_shared<D>(6));
					string out = "";
					for (int round = 0; round < 3; ++round) {
						out += `${ids(xs)} ` + names(vs);
						int t = 0; float f = 0.0;
						for (int i = 0; i < xs.size(); ++i) { t += at(xs, (i * 5) % xs.size()); }
						A a = A(30); B b = B(31); C c = C(32); Base plain;
						t += one(a) + one(b) + one(c) + one(plain) + one(b) + one(a);
						f += weigh(a) + weigh(c) + weigh(b) + weigh(c);
						for (auto& v : vs) { try { t += of_var(v); } catch (err) { out += "!"; } }
						out += `${t} ${f} / `;
					}
					return out;
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("25334 a1:1:0.5 other:99:9.5 b2:2:0.5 [Cannot access private member 'name' of class 'Shy'] c3:3:4.5 other:99:9.5 ['name' is a method of Method; call it with e.name() or bind it with reflect::bind(e, \"name\")] a4:4:0.5 [int has no member 'name'] ") == 0 &&
			           expected.find("d6:6:0.5 !!648 97.0 / 25334 ") != std::string::npos, "the program ran: " + expected);
			for (const char* body : {"run", "ids", "names", "one", "weigh", "at", "of_var"}) { check_registers(body, source, expected); }
		});

		// A field read and a load through a loop's reference or a declared one that names an untyped array's element, an array of objects'
		// element or a map's entry: the object is found where the container keeps it, an element or an entry replaced is the one read next, and
		// a null, a number, a removed element and an erased entry answer as the dereference does
		test("a_reference_into_a_container_reads_its_object_where_the_container_keeps_it", [this]() {
			const std::string source = R"(
				string log = "";
				class Item { string name = "i"; int price = 1; int supply = 0; Item(string n, int p) { name = n; price = p; } ~Item() { log += "~" + name; } }
				class Gem : Item { int cut = 3; Gem(string n, int p) : Item(n, p) { cut = p + 1; } }
				class Crate { int price = 500; string name = "crate"; }
				int worth(Item it) { return it.price * 2; }
				int worth_of(shared_ptr<Item> it) { return it.price * 3; }
				string label(var v) { return `${v.name}`; }
				int add_all(array<shared_ptr<Item>>& xs) { int t = 0; for (auto& e : xs) { t += e.price + e.supply; e.supply += 1; t += worth_of(e); } return t; }
				int add_values(array<Item>& xs) { int t = 0; for (auto& e : xs) { t += e.price; e.supply += 2; t += worth(e) + e.supply; } return t; }
				int add_entries(map<string, Item>& m) { int t = 0; for (auto& [name, it] : m) { t += it.price + name.size(); it.supply += 3; t += worth(it) + it.supply; } return t; }
				string names(array<var>& xs) { string out = ""; for (auto& e : xs) { try { out += `${e.name}/${e.price} ` + label(e); } catch (err) { out += `[${err}] `; } } return out; }
				string run() {
					array<shared_ptr<Item>> held; held.push(make_shared<Item>("a", 2)); held.push(make_shared<Gem>("g", 5)); held.push(make_shared<Item>("b", 7));
					array<Item> owned; owned.push(Item("o1", 11)); owned.push(Gem("o2", 13));
					map<string, Item> shelf; shelf["k1"] = Item("s1", 17); shelf["k2"] = Gem("s2", 19);
					array<var> mixed; mixed.push(Item("m1", 23)); mixed.push(Crate()); mixed.push(make_shared<Gem>("m3", 29)); mixed.push(null); mixed.push(7);
					string out = "";
					for (int round = 0; round < 3; ++round) { out += `${add_all(held)} ${add_values(owned)} ${add_entries(shelf)} ` + names(mixed) + "| "; }
					shared_ptr<Item>& h = held[1]; Item& o = owned[1]; Item& s = shelf["k2"]; var& m = mixed[2];
					out += `${h.price}${o.price}${s.price}${m.price} ${worth_of(h)}${worth(o)}${worth(s)}` + label(m) + " ";
					held[1] = make_shared<Item>("h2", 31); owned[1] = Item("o3", 37); shelf["k2"] = Item("s3", 41); mixed[2] = Crate();
					out += `${h.price}${o.price}${s.price}${m.price} ${worth_of(h)}${worth(o)}${worth(s)}` + label(m) + " ";
					held.insert(0, make_shared<Item>("h0", 43)); owned.insert(0, Item("o0", 47)); mixed.insert(0, 1);
					out += `${h.price}${o.price}${m.price} `;
					held[2] = null; try { out += `${h.price}`; } catch (e) { out += `[${e}]`; }
					try { out += `${worth_of(h)}`; } catch (e) { out += `[${e}]`; }
					held.clear(); try { out += `${h.price}`; } catch (e) { out += `[${e}]`; }
					owned.pop(); owned.pop(); try { out += `${o.price}`; } catch (e) { out += `[${e}]`; }
					try { out += `${worth(o)}`; } catch (e) { out += `[${e}]`; }
					shelf.erase("k2"); try { out += `${s.price}`; } catch (e) { out += `[${e}]`; }
					try { out += `${worth(s)}`; } catch (e) { out += `[${e}]`; }
					shelf["k2"] = Item("s4", 53); try { out += `${s.price}${worth(s)} `; } catch (e) { out += `[${e}]`; }
					mixed.clear(); try { out += `${m.price}`; } catch (e) { out += `[${e}]`; }
					try { out += label(m); } catch (e) { out += `[${e}]`; }
					return out + " " + log;
				}
				run();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("56 76 118 m1/23 m1crate/500 cratem3/29 m3[Cannot access 'name' on null ('e' is null)] [int has no member 'name'] | 59 80 124 ") == 0 &&
			           expected.find("| 5131929 152638m3 313741500 937482crate 3137500 [Cannot access 'price' on null ('h' is null)]") != std::string::npos &&
			           expected.find("[Reference to a removed map entry][Reference to a removed map entry][Reference to a removed map entry][Reference to ") != std::string::npos && expected.find("] ~o1~o2~m1") != std::string::npos, "the program ran: " + expected);
			for (const char* body : {"run", "add_all", "add_values", "add_entries", "names"}) { check_registers(body, source, expected); }
		});

		// a.b.c reads each link where the object before it keeps it: no object on the way is copied (a copy constructor would count it), under a
		// local, a var, a handle, a reference, a loop variable, an element's or an entry's reference, a receiver's field and a temporary; through an
		// inherited field, a var field and a handle field; a var field that takes an object of another class is read at that class's slot
		test("a_field_path_reads_each_link_where_its_object_keeps_it", [this]() {
			const std::string source = R"(
				enum Tone { low, high }
				int copies = 0;
				string log = "";
				class V {
					float x = 0.5; int n = 3; bool on = true; char c = 'v'; Tone tone = Tone::high; string s = "v"; array<int> xs = [1, 2];
					V() {}
					V(float a, int b) { x = a; n = b; s = `v${b}`; xs.push(b); }
					V(const V& o) { x = o.x; n = o.n; on = o.on; c = o.c; tone = o.tone; s = o.s; xs = o.xs; copies++; }
				}
				class W { int pad = 0; string s = "w"; int n = 70; }
				class Mid { V pos = V(1.5, 4); V vel = V(2.5, 5); var any = V(3.5, 6); shared_ptr<V> sp = make_shared<V>(4.5, 7); }
				class Deep : Mid { int extra = 9; }
				class Top {
					Mid in = Mid(); Deep deep = Deep(); int pad = 1;
					~Top() { log += "~"; }
					float mine() { return in.pos.x + this.deep.vel.x + deep.pos.n; }
				}
				Top make(int n) { Top t = Top(); t.in.pos.n = n; return t; }
				float fx(Top& r) { return r.in.pos.x + r.deep.vel.x; }
				int ni(const Top& r) { return r.in.vel.n + r.deep.pos.n; }
				string reads(int rounds) {
					Top t = Top();
					var held = Top();
					shared_ptr<Top> shared = make_shared<Top>();
					array<Top> tops; tops.push(Top()); tops.push(Top());
					array<Mid> mids; mids.push(Mid()); mids.push(Deep());
					map<string, Top> named; named["a"] = Top();
					Top& element = tops[1]; Top& entry = named["a"];
					float f = 0.0; int n = 0; int hits = 0; string text = "";
					int before = copies;
					for (int i = 0; i < rounds; i++) {
						f += t.in.pos.x + t.in.vel.x + t.deep.pos.x;
						n += t.in.pos.n + t.deep.vel.n;
						if (t.in.pos.on) { hits++; }
						if (t.in.vel.c == 'v' && t.deep.pos.tone == Tone::high) { hits++; }
						text = t.in.pos.s + t.deep.vel.s;
						n += t.in.pos.xs[1] + t.in.pos.xs.size();
						f += fx(t) + held.in.pos.x + shared.in.vel.x + t.mine();
						n += ni(t) + held.deep.pos.n + shared.deep.vel.n;
						n += t.in.any.n + t.in.sp.n + element.in.pos.n + entry.deep.vel.n;
						for (auto& e : tops) { f += e.in.pos.x; n += e.deep.vel.n; }
						for (auto& m : mids) { f += m.pos.x; n += m.vel.n; }
						if (i == 1) { t.in.any = W(); held.in.any = W(); }
						text += t.in.any.s + held.in.any.s;
					}
					int copied = copies - before;
					n += make(40).in.pos.n + make(2).deep.vel.xs[0];
					return `${f} ${n} ${hits} ${text} copied ${copied} ${log}`;
				}
				reads(4);
			)";
			check_registers("reads", source, "110.0 465 8 v4v5ww copied 0 ~~~~");
			for (const char* body : {"fx", "ni", "mine"}) { check_registers(body, source, "110.0 465 8 v4v5ww copied 0 ~~~~"); }
			const std::string reads = register_listing("reads", source), mine = register_listing("mine", source);
			check_true(reads.find("FIELD_PATH") != std::string::npos && reads.find("GET_MEMBER_PATH") == std::string::npos, "every path of reads is a register op: " + reads);
			check_true(reads.find(" = s1.in.pos.x kind 2") != std::string::npos && reads.find(" = s1.in.pos.n kind 1") != std::string::npos, "a path over a local reads its slot and lands its predicted kind: " + reads);
			check_true(mine.find("FIELD_PATH") != std::string::npos && mine.find("GET_MEMBER_PATH") == std::string::npos, "every path of mine is a register op: " + mine);
		});

		// A link that holds null, a number or text, a class without the member, and a root that is null or a number: the general read's answer
		// and text, at the round the link changes under a path that had its rows, and at every round after
		test("a_field_path_over_a_link_that_names_no_object_is_the_general_read", [this]() {
			const std::string source = R"(
				class V { float x = 0.5; int n = 3; string s = "v"; }
				class W { int pad = 0; string s = "w"; int n = 70; }
				class Mid { V pos = V(); var any = V(); shared_ptr<V> sp = make_shared<V>(); }
				class Top { Mid in = Mid(); }
				string broken() {
					Top t = Top();
					string out = "";
					for (int i = 0; i < 4; i++) {
						if (i == 1) { t.in.sp = null; t.in.any = 5; }
						if (i == 2) { t.in.any = "text"; }
						try { out += `${t.in.sp.n}`; } catch (e) { out += `[${e}]`; }
						try { out += `${t.in.any.n}`; } catch (e) { out += `[${e}]`; }
						try { out += `${t.in.any.s}`; } catch (e) { out += `[${e}]`; }
						try { out += `${t.in.any.x}`; } catch (e) { out += `[${e}]`; }
						if (i == 2) { t.in.any = W(); }
						try { out += `${t.in.any.x}`; } catch (e) { out += `[${e}]`; }
						if (i == 3) { t.in.sp = make_shared<V>(); t.in.any = V(); }
						out += `${t.in.pos.n}|`;
					}
					out += `${t.in.sp.n}${t.in.any.s}${t.in.any.x}`;
					shared_ptr<Top> none = null;
					try { out += `${none.in.pos.n}`; } catch (e) { out += `[${e}]`; }
					var loose = 3;
					try { out += `${loose.in.pos.n}`; } catch (e) { out += `[${e}]`; }
					return out;
				}
				broken();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("[Cannot access 'n' on null ('sp' is null)][int has no member 'n']") != std::string::npos && expected.find("[string has no member 's']") != std::string::npos &&
						expected.find("[W has no member 'x']") != std::string::npos && expected.find("3v0.5[Cannot access 'in' on null ('none' is null)][int has no member 'in']") != std::string::npos,
						"the program ran: " + expected);
			check_registers("broken", source, expected);
			check_true(register_listing("broken", source).find("FIELD_PATH") != std::string::npos, "the paths of broken are register ops");
			// uncaught: the error names the path's own line
			check_registers("deep", R"(
				class V { int n = 3; }
				class Mid { shared_ptr<V> sp = make_shared<V>(); }
				class Top { Mid in = Mid(); }
				int deep(Top& t, int rounds) {
					int total = 0;
					for (int i = 0; i < rounds; i++) {
						if (i == 2) { t.in.sp = null; }
						total += t.in.sp.n;
					}
					return total;
				}
				Top top = Top();
				deep(top, 4);
			)", "", true);
		});

		// A path's last field retyped by a reload under the kind its reads were translated for: the value lands at the read's own position and the
		// activation goes on in the general form
		test("a_field_path_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class V { int n = 5; float w = 1.5; bool ok = true; }
					class M { V v = V(); }
					M m = M();
					function show(M x) -> string {
						int k = x.v.n; float g = x.v.w; string t = "";
						if (x.v.ok) { t = "T"; }
						return to_string(x.v.n) + "," + to_string(k) + "," + to_string(x.v.w + g) + t;
					}
					show(m);)",
				R"(class V { string n = "s"; float w = 2.5; bool ok = false; } var r = ""; try { r = show(m); } catch (e) { r = to_string(e); } r + " " + to_string(m.v.n);)",
				R"(class V { float n = 9.5; int w = 4; bool ok = true; } var r = ""; try { r = show(m); } catch (e) { r = to_string(e); } r;)",
				R"(class V { int n = 6; float w = 0.5; bool ok = true; } show(m) + " " + show(M());)"});
			check_true(exits > 0, "the paths over the retyped fields left the register form");
		});

		// a.b[i].c reads the element where its array keeps it: an inline array's and a boxed array's field with the member after the subscript, an
		// untyped array's and a handle array's element by its cell, a row of rows; the index a local, a literal, a field's slot; under a receiver,
		// a reference to the array and a temporary. No element is copied or viewed (a copy constructor or a destructor would show)
		test("a_path_through_an_arrays_element_reads_it_where_the_array_keeps_it", [this]() {
			const std::string source = R"(
				int copies = 0;
				string log = "";
				class P { float x = 0.5; int n = 3; string s = "p"; P(float a, int b) { x = a; n = b; s = `p${b}`; } }
				class Q { int n = 9; float x = 9.5; string s = "q"; Q(int b) { n = b; } Q(const Q& o) { n = o.n; x = o.x; s = o.s; copies++; } ~Q() { log += "~"; } }
				class Cell { P at = P(1.5, 1); Q owner = Q(2); int cost = 4; }
				class World {
					array<P> points; array<Q> owners; var loose = []; array<array<Cell>> grid; array<shared_ptr<P>> shared; map<string, P> named;
					array<int> ints = [5, 6, 7]; var mixed = [];
					World() {
						for (int i = 0; i < 4; i++) {
							points.push(P(i + 0.5, i)); owners.push(Q(i * 10)); loose.push(P(i + 0.25, i * 2)); shared.push(make_shared<P>(i + 0.75, i * 3));
							array<Cell> row;
							for (int j = 0; j < 3; j++) { Cell c = Cell(); c.cost = i * 10 + j; c.at.n = i + j; row.push(c); }
							grid.push(row);
						}
						mixed.push(P(7.5, 70)); mixed.push(Q(80)); mixed.push(null); mixed.push(12);
					}
					float own(int i) { return points[i].x + grid[i][1].at.x + this.loose[i].x; }
				}
				float through(World& w, int i) { return w.points[i].x + w.grid[i][0].at.x; }
				int counted(array<P>& ps, const array<Q>& qs, int i) { return ps[i].n + qs[i].n; }
				string reads(int rounds) {
					World w = World();
					var held = w;
					array<P> local; local.push(P(8.5, 80)); local.push(P(9.5, 90));
					var rows = [[P(1.0, 1), P(2.0, 2)], [P(3.0, 3), P(4.0, 4)]];
					float f = 0.0; int n = 0; string text = "";
					int before = copies; string before_log = log;
					for (int i = 0; i < rounds; i++) {
						int k = i % 4; int j = i % 3;
						f += w.points[k].x + w.loose[k].x + w.shared[k].x + w.grid[k][j].at.x + w.owners[k].x;
						n += w.points[k].n + w.loose[k].n + w.shared[k].n + w.grid[k][j].cost + w.grid[k][j].at.n + w.grid[k][j].owner.n + w.owners[k].n;
						text = w.points[k].s + w.owners[k].s + w.grid[k][2].owner.s;
						f += local[i % 2].x + rows[i % 2][1].x + held.points[k].x + held.grid[1][j].at.x;
						n += local[1].n + rows[0][i % 2].n + w.points[0].n + w.grid[3][2].cost;
						f += through(w, k) + w.own(k);
						n += counted(w.points, w.owners, k) + counted(local, w.owners, i % 2);
						if (w.mixed[i % 2].n > 75) { n += w.mixed[1].n; }
					}
					return `${f} ${n} ${text} copied ${copies - before} ${log == before_log}`;
				}
				reads(7);
			)";
			check_registers("reads", source, "276.75 2092 p2qq copied 0 true");
			for (const char* body : {"through", "counted", "own"}) { check_registers(body, source, "276.75 2092 p2qq copied 0 true"); }
			const std::string reads = register_listing("reads", source), own = register_listing("own", source);
			check_true(reads.find("FIELD_PATH") != std::string::npos && reads.find("GET_MEMBER_PATH") == std::string::npos, "every path of reads is a register op: " + reads);
			check_true(reads.find(".points[s") != std::string::npos && reads.find(".grid[3][2].cost kind 1") != std::string::npos, "a subscript link reads its index from a slot or holds a literal: " + reads);
			check_true(own.find("FIELD_PATH") != std::string::npos && own.find("GET_MEMBER_PATH") == std::string::npos, "every path of own is a register op: " + own);
		});

		// An index out of range or negative, an element that is null, a number or text, an element of a class without the member, a handle's
		// element set to null and a map where the array stood: the general read's answer and text, under a path that had its rows
		test("a_path_through_an_element_that_is_not_there_is_the_general_read", [this]() {
			const std::string source = R"(
				class P { float x = 0.5; int n = 3; string s = "p"; P(float a, int b) { x = a; n = b; s = `p${b}`; } }
				class Q { int n = 9; string s = "q"; Q(int b) { n = b; } }
				class Cell { P at = P(1.5, 1); int cost = 4; }
				class World {
					array<P> points; var loose = []; array<array<Cell>> grid; array<shared_ptr<P>> shared; map<string, P> named; var mixed = []; var either = [];
					World() {
						for (int i = 0; i < 4; i++) {
							points.push(P(i + 0.5, i)); loose.push(P(i + 0.25, i * 2)); shared.push(make_shared<P>(i + 0.75, i * 3)); either.push(P(i + 0.5, i * 5));
							array<Cell> row;
							for (int j = 0; j < 3; j++) { Cell c = Cell(); c.cost = i * 10 + j; row.push(c); }
							grid.push(row);
						}
						mixed.push(P(7.5, 70)); mixed.push(Q(80)); mixed.push(null); mixed.push(12);
					}
				}
				string broken() {
					World w = World();
					string out = "";
					for (int i = 0; i < 6; i++) {
						try { out += `${w.points[i].n},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.loose[i - 1].n},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.mixed[i].n},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.mixed[i % 2].x},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.grid[i][i].cost},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.shared[i].s},`; } catch (e) { out += `[${e}]`; }
						try { out += `${w.either[1].n},`; } catch (e) { out += `[${e}]`; }
						if (i == 1) { w.shared[2] = null; w.loose[2] = "text"; }
						if (i == 2) { w.either = {"k": 4}; }
						if (i == 3) { w.either = "text"; }
						if (i == 4) { w.either = [Q(1), Q(2)]; }
					}
					var where = "k";
					try { out += `${w.named[where].n}`; } catch (e) { out += `[${e}]`; }
					w.named["k"] = P(6.5, 60);
					out += `${w.named[where].n}`;
					return out;
				}
				broken();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("[Array index -1 out of bounds for array of size 4]") != std::string::npos && expected.find("[Cannot access 'n' on null]") != std::string::npos &&
						expected.find("[string has no member 'n']") != std::string::npos && expected.find("[Q has no member 'x']") != std::string::npos &&
						expected.find("[Array index 3 out of bounds for array of size 3]") != std::string::npos && expected.find("[Key \"k\" not found in map]60") != std::string::npos,
						"the program ran: " + expected);
			check_registers("broken", source, expected);
			check_true(register_listing("broken", source).find("FIELD_PATH") != std::string::npos, "the paths of broken are register ops");
		});

		// o.f = v into a field declared var: a number, a bool or a char lands as it is where the field holds no object, reference or text (the
		// store row's var row); text, null, an object and a field that holds one are the source op's, as is a typed field
		test("a_store_into_a_var_field_lands_a_scalar_as_it_is", [this]() {
			const std::string source = R"(
				enum Tone { low, mid, high }
				int copies = 0;
				class Inner { int n = 1; Inner() {} Inner(const Inner& o) { n = o.n; copies++; } }
				class V { var x = 0.5; var n = 3; var on = true; var c = 'c'; var s = "s"; var any = null; var obj = Inner(); var tone = Tone::low; float typed = 1.5; }
				class D : V { var extra = 1; }
				class Holder { V v = V(); D d = D(); }
				var number(int i) { if (i % 3 == 0) { return i; } if (i % 3 == 1) { return i + 0.5; } return i % 2 == 0; }
				string run(int rounds) {
					V v = V(); D d = D(); Holder h = Holder();
					var held = V(); shared_ptr<V> sp = make_shared<V>();
					array<V> vs; vs.push(V()); vs.push(D());
					V& r = vs[1];
					string out = "";
					for (int i = 0; i < rounds; i++) {
						v.x = v.x + 1.5; v.n = v.n + i; v.on = !v.on; v.c = 'd';
						v.x = i; v.n = i * 0.5; v.any = i; v.any = i + 0.25; v.tone = Tone::high; v.tone = i;
						d.x = d.x * 2; d.extra = d.extra + i; d.n = number(i);
						h.v.x = h.v.x + i; h.d.n = h.d.n - 1; held.x = held.x + 0.5; sp.n = sp.n + 2;
						r.x = r.x + 1; for (auto& e : vs) { e.n = e.n + i; e.any = number(i); }
						v.typed = v.typed + 1;
						out += `${v.x} ${v.n} ${v.on} ${v.c} ${v.any} ${v.tone} ${d.x} ${d.extra} ${d.n} ${h.v.x} ${h.d.n} ${held.x} ${sp.n} ${r.x} ${vs[0].n} ${vs[1].any} ${v.typed};`;
					}
					return out;
				}
				string odd() {
					V v = V();
					string out = "";
					int before = copies;
					for (int i = 0; i < 5; i++) {
						v.s = i;                     // text gives way to a number, then holds text again
						out += `${v.s},`;
						v.s = `t${i}`;
						v.obj = i < 2 ? Inner() : i;  // an object in the field decides its own store while it is there
						out += `${v.obj},`;
						v.any = i == 3 ? null : i;
						out += `${v.any},`;
						v.x = i == 4 ? "text" : i * 1.5;
						out += `${v.x};`;
					}
					return out + `${copies - before}`;
				}
				run(6) + "#" + odd();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("0 0.0 false d 0.25 0 1.0 1 0 0.5 2 1.0 5 1.5 3 0 2.5;") == 0 && expected.find("#0,Inner{n: 1},0,0.0;1,Inner{n: 1},1,1.5;2,2,2,3.0;3,3,null,4.5;4,4,4,text;0") != std::string::npos,
						"the program ran: " + expected);
			check_registers("run", source, expected);
			check_registers("odd", source, expected);
		});

		// f().x = v: a handle a call returned and a reference a call returned take the store where the field lives; a class value no storage
		// holds raises as the source op raises it, and null and a var are the source op's
		test("a_store_into_a_member_of_a_calls_result_stores_through_a_handle_or_a_reference", [this]() {
			const std::string source = R"(
				string log = "";
				class V { int n = 1; float f = 0.5; var any = 2; bool on = false; ~V() { log += "~"; } }
				class Host {
					shared_ptr<V> held = make_shared<V>(); V inner = V(); array<V> many;
					shared_ptr<V> handle() { return held; }
					V& named() { return inner; }
					V copy() { return inner; }
					var loose(int i) { if (i % 2 == 0) { return held; } return inner; }
					shared_ptr<V> fresh() { return make_shared<V>(); }
					shared_ptr<V> none() { return null; }
				}
				string run(int rounds) {
					Host h = Host();
					string out = "";
					for (int i = 0; i < rounds; i++) {
						h.handle().n = i; h.handle().f = i * 0.5; h.handle().any = i; h.handle().on = i % 2 == 0;
						h.named().n = i * 2; h.named().f = i + 0.25; h.named().any = `t${i}`;
						h.fresh().n = 7;
						try { h.copy().n = 5; out += "stored,"; } catch (e) { out += `[${e}]`; }
						try { h.loose(i).n = 9; out += "loose,"; } catch (e) { out += `[${e}]`; }
						try { h.none().n = 3; out += "none,"; } catch (e) { out += `[${e}]`; }
						out += `${h.held.n} ${h.held.f} ${h.held.any} ${h.held.on} ${h.inner.n} ${h.inner.f} ${h.inner.any};`;
					}
					return out;
				}
				run(4) + log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("[Cannot assign to a member of a temporary: store the value in a variable first]loose,[Cannot assign to 'n' on null ('none(...)' returned null)]9 0.0 0 true 0 0.25 t0;") == 0 &&
						expected.find("3 1.5 3 false 6 3.25 t3;~~~~") != std::string::npos, "the program ran: " + expected);
			check_registers("run", source, expected);
			const std::string run = register_listing("run", source);
			check_true(run.find("SET_MEMBER") == std::string::npos && run.find("FIELD_SET_S") != std::string::npos, "every member store of run is a register op: " + run);
		});

		// a[i] op= v computes in an int or a float buffer where the element lives: a float buffer takes a float or an int, an int buffer an int;
		// through a reference to the array and a field's array, as a statement and where its value is read; ++ and -- step by one. An untyped
		// array, a var array, text, the operators outside + - * and a postfix step's old value where it is read are the source op's
		test("a_compound_element_store_computes_where_the_element_lives", [this]() {
			const std::string source = R"(
				class Box { array<float> fs = [1.5, 2.5, 3.5]; array<int> ns = [1, 2, 3]; var loose = [1, 2.5]; }
				string run(int rounds) {
					array<float> fs = [0.5, 1.5, 2.5, 3.5];
					array<int> ns = [10, 20, 30, 40];
					var vs = [1, 2.5, 3];
					array<var> av = [1, 2.5];
					map<string, int> m; m["a"] = 5;
					array<string> ss = ["a", "b"];
					Box b = Box();
					array<float>& rf = fs; var& rv = ns;
					float total = 0.0; int count = 0; float step = 0.25; int two = 2;
					for (int i = 0; i < rounds; i++) {
						int k = i % 4;
						fs[k] += 1.5; fs[k] -= step * i; fs[(k + 1) % 4] *= 1.5; fs[k] += i;
						ns[k] += i; ns[k] -= two; ns[(k + 2) % 4] *= two; ns[k]++; --ns[k]; ns[3 - k]--;
						rf[k] += 0.5; rv[k] += 1;
						b.fs[i % 3] += 1.0; b.ns[i % 3] += i; b.loose[i % 2] += 1;
						vs[0] += 1; vs[1] += 0.5; av[0] += 2; av[1] *= 2.0;
						m["a"] += i; ss[i % 2] += "x";
						total += (fs[k] += 0.5);
						count += (ns[k] += 1) + ns[k]++;
						fs[k] /= 2.0; ns[k] %= 7; ns[k] |= 8; fs[0]++;
					}
					return `${fs} ${ns} ${vs} ${av} ${m["a"]} ${ss} ${b.fs} ${b.ns} ${b.loose} ${total} ${count}`;
				}
				run(9);
			)";
			check_registers("run", source, "[12.96875, 7.78125, 6.40625, 7.625] [11, 16, 28, 11] [10, 7.0, 3] [19, 1280.0] 41 [\"axxxxx\", \"bxxxx\"] [4.5, 5.5, 6.5] [10, 14, 18] [6, 6.5] 101.875 616");
			const std::string run = register_listing("run", source);
			check_true(run.find("ARR_COMPOUND") != std::string::npos && run.find("] += ") != std::string::npos && run.find("] *= ") != std::string::npos, "the compound stores of run are register ops: " + run);
		});

		// An overflow, an index out of range, a float into an int buffer, text into a float buffer, and a var that held an array and holds text
		// or null: the source op's result and text, at the round the store first meets it under a site that computed in place before
		test("a_compound_element_store_that_cannot_compute_in_place_is_the_source_op", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				string broken() {
					array<float> fs = [0.5, 1.5];
					array<int> ns = [10, 20];
					var held = ns;
					string out = "";
					for (int i = 0; i < 5; i++) {
						try { ns[i % 2] += i == 3 ? BIG : 1; out += `${ns[i % 2]},`; } catch (e) { out += `[${e}]`; }
						try { ns[1] *= i == 4 ? BIG : 2; out += `${ns[1]},`; } catch (e) { out += `[${e}]`; }
						try { fs[i - 1] += 1.0; out += `${fs},`; } catch (e) { out += `[${e}]`; }
						try { ns[i] -= 1; out += `${ns},`; } catch (e) { out += `[${e}]`; }
						var part = 1; if (i >= 2) { part = 0.5; } var more = 1.0; if (i >= 3) { more = "s"; }
						try { held[0] += part; out += `${held},`; } catch (e) { out += `[${e}]`; }
						try { fs[0] += more; out += `${fs[0]},`; } catch (e) { out += `[${e}]`; }
						if (i == 2) { held = "text"; }
						if (i == 3) { held = null; }
					}
					return out;
				}
				broken();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("[Integer overflow in '+=']") != std::string::npos && expected.find("[Integer overflow in '*=']") != std::string::npos &&
						expected.find("[Array index -1 out of bounds for array of size 2]") != std::string::npos && expected.find("[Cannot assign 'float' to element of type 'int']") != std::string::npos &&
						expected.find("[Cannot apply '+=' to float and string]") != std::string::npos, "the program ran: " + expected);
			check_registers("broken", source, expected);
			check_true(register_listing("broken", source).find("ARR_COMPOUND") != std::string::npos, "the compound stores of broken are register ops");
			// uncaught: the overflow names the store's own line
			check_registers("over", R"(
				const int BIG = 9223372036854775807;
				int over(array<int>& ns, int rounds) {
					for (int i = 0; i < rounds; i++) {
						ns[0] += i == 2 ? BIG : 1;
					}
					return ns[0];
				}
				array<int> ns = [5];
				over(ns, 4);
			)", "", true);
		});

		// m[k] op= v computes in the map's entry: every key the plain store takes, an int entry with an int and a float entry with either, the map in
		// a local, a field, a global, another container or behind a reference, a text key made for the store, as a statement and where its value is
		// read. A reference to the entry sees it
		test("a_compound_store_in_a_map_computes_in_its_entry", [this]() {
			const std::string source = R"(
				map<string, int> program = {"a": 1};
				class K {
					map<string, int> m = {"a": 1}; array<map<int, float>> rows = [{0: 0.5}, {0: 1.5}];
					string step(int i, string k) {
						m["a"] += i; this.m[k] *= 2; m["a"]--; ++m[k]; rows[i % 2][0] += i; rows[1][0] -= 0.25;
						return `${m} ${rows}`;
					}
				}
				void through(map<string, int>& m, const string& k, int i) { m[k] += i; m["a"]++; }
				string run(int rounds) {
					map<int, int> ns = {0: 1, 1: 2}; map<string, float> fs = {"a": 0.5}; map<float, int> xs = {0.5: 3};
					map<bool, int> bs = {true: 1, false: 2}; map<char, int> cs = {'a': 1}; map<string, var> vs; vs["n"] = 1; vs["f"] = 0.5;
					map<string, map<string, int>> deep = {"x": {"a": 1}}; map<string, int> made = {"a": 0, "k0": 0, "k1": 0};
					var loose = {"a": 1}; array<string> words = ["a", "b", "a"]; map<string, int> seen = {"a": 0, "b": 0};
					K o; float half = 0.5; char c = 'a'; int total = 0; float sum = 0.0;
					int& kept = ns[1];
					for (int i = 0; i < rounds; ++i) {
						ns[i % 2] += i; ns[1] -= 2; ns[1] *= 3; ns[0]++; --ns[0]; ++ns[0]; ns[1]--;
						fs["a"] += 1; fs["a"] -= half; fs["a"] *= 1.5; fs["a"]++; --fs["a"];
						xs[half] += i; bs[i % 2 == 0] += 1; cs[c] += 2; seen[c] += 1;
						vs["n"] += i; vs["f"] *= 2; vs["f"] += i; loose["a"] += 1;
						deep["x"]["a"] += i; made[`k${i % 2}`] += i; program["a"] += i;
						for (const string& w : words) { seen[w] += 1; }
						for (string w : words) { seen[w]++; }
						through(made, "k0", 1);
						total += (ns[0] += 1) + ns[0]++; sum += (fs["a"] -= 0.5);
						var step = i; ns[0] += step; var by = 0.25; fs["a"] += by;
						kept += 1;
						total += o.step(i, "a").size();
					}
					return `${ns} ${fs} ${xs} ${bs} ${cs} ${vs} ${deep} ${made} ${loose} ${seen} ${program} ${o.m} ${o.rows} ${kept} ${total} ${sum}`;
				}
				map<string, int> first = {"a": 1};
				through(first, "a", 4);
				run(9);
			)";
			check_registers("run", source, "");
			check_true(register_listing("run", source).find("ARR_COMPOUND") != std::string::npos, "the compound stores of run are register ops");
			check_registers("step", source, "");
			check_registers("through", source, "");
		});

		// A missing key, a key the map's type refuses, a class key, an entry or a right side that is no plain number, a result of another kind and an
		// overflow: the source op's result and text, at the round the store first meets it under a site that computed in place before
		test("a_compound_store_a_map_does_not_compute_in_place_is_the_source_op", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				enum Tone { low, mid }
				class Key { int v = 0; Key(int a) { v = a; } bool operator<(const Key& o) { return v < o.v; } }
				string broken() {
					map<string, int> m = {"a": 1, "b": 1, "c": 1, "d": 1}; map<string, var> vs; vs["a"] = 1; vs["b"] = 1; vs["c"] = 1;
					map<Tone, int> ts = {Tone::low: 1}; map<Key, int> ks; ks[Key(0)] = 1; ks[Key(1)] = 1; map<int, float> fs = {0: 0.5};
					map<string, string> ss = {"a": "x"};
					string out = "";
					for (int i = 0; i < 4; i++) {
						string far = i == 2 ? "gone" : "a"; var value = 1; if (i == 1) { value = 0.5; } var key = 0; if (i == 3) { key = 0.5; } var more = 1; if (i == 2) { more = "s"; }
						try { m[far] += 1; out += `${m["a"]},`; } catch (e) { out += `[${e}]`; }
						try { m["b"] += i == 2 ? BIG : 1; out += `${m["b"]},`; } catch (e) { out += `[${e}]`; }
						try { m["b"] *= i == 3 ? BIG : 2; out += `${m["b"]},`; } catch (e) { out += `[${e}]`; }
						try { m["c"] -= i == 0 ? 0 : BIG; out += `${m["c"]},`; } catch (e) { out += `[${e}]`; }
						m["d"] = i == 1 ? BIG : i == 2 ? -BIG - 1 : 5;
						try { ++m["d"]; out += `${m["d"]},`; } catch (e) { out += `[${e}]`; }
						try { m["d"]--; --m["d"]; out += `${m["d"]},`; } catch (e) { out += `[${e}]`; }
						try { m["a"] += value; out += `${m["a"]},`; } catch (e) { out += `[${e}]`; }
						try { vs["a"] += value; out += `${vs["a"]},`; } catch (e) { out += `[${e}]`; }
						try { vs["b"] += more; out += `${vs["b"]},`; } catch (e) { out += `[${e}]`; }
						if (i == 1) { vs["c"] = Tone::mid; }
						if (i == 3) { vs["c"] = "text"; }
						try { vs["c"] += 1; out += `${vs["c"]},`; } catch (e) { out += `[${e}]`; }
						try { fs[key] += 1; out += `${fs[0]},`; } catch (e) { out += `[${e}]`; }
						try { ts[Tone::low] += Tone::mid; ts[key] += 1; out += `${ts[Tone::low]},`; } catch (e) { out += `[${e}]`; }
						try { ks[Key(i)] += i; out += `${ks[Key(i)]},`; } catch (e) { out += `[${e}]`; }
						ss["a"] += "y"; out += `${ss["a"]};`;
					}
					return out;
				}
				broken();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			for (const char* text : { "[Key \"gone\" not found in map]", "[Integer overflow in '+=']", "[Integer overflow in '*=']", "[Integer overflow in '-=']", "[Integer overflow in '++']",
			                          "[Integer overflow in '--']", "[Cannot assign 'float' to element of type 'int']", "[Cannot apply '+=' to int and string]", "[Cannot use 'float' as a key of type 'int']",
			                          "[Cannot use 'int' as a key of type 'Tone']" }) {
				check_true(expected.find(text) != std::string::npos, std::string("the program raised ") + text + ": " + expected);
			}
			check_registers("broken", source, expected);
			check_true(register_listing("broken", source).find("ARR_COMPOUND") != std::string::npos, "the compound stores of broken are register ops");
			// uncaught: the missing key names the store's own line
			check_registers("over", R"(
				int over(map<string, int>& m, int rounds) {
					for (int i = 0; i < rounds; i++) {
						m[i == 2 ? "b" : "a"] += 1;
					}
					return m["a"];
				}
				map<string, int> m = {"a": 5};
				over(m, 4);
			)", "", true);
		});

		// The right side runs before the map and the key are read: it may take the key out, empty the map, put another in its place or make it grow.
		// A map only the store holds dies behind it, its owner's destructor once
		test("a_compound_store_in_a_map_reads_it_after_its_right_side", [this]() {
			check_registers("run", R"(
				string log = "";
				map<string, int> g = {"a": 1, "b": 2};
				int erases(string k) { log += "r"; g.erase(k); return 5; }
				int clears() { log += "c"; g.clear(); return 5; }
				int swaps() { log += "s"; g = {"a": 100}; return 5; }
				int grows() { for (int i = 0; i < 40; ++i) { g[`n${i}`] = i; } return 5; }
				string key(string k) { log += "k"; return k; }
				map<string, int>& where() { log += "w"; return g; }
				class Dies { map<string, int> m = {"a": 1}; ~Dies() { log += "~"; } }
				string run(int rounds) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						g = {"a": 1, "b": 2};
						try { g["a"] += erases("a"); out += `${g["a"]},`; } catch (e) { out += `[${e}]`; }
						g = {"a": 1, "b": 2};
						try { g["a"] += erases("b"); out += `${g},`; } catch (e) { out += `[${e}]`; }
						try { g["a"] *= clears(); out += `${g["a"]},`; } catch (e) { out += `[${e}]`; }
						try { g["a"] -= swaps(); out += `${g["a"]},`; } catch (e) { out += `[${e}]`; }
						g["a"] += grows(); out += `${g["a"]},${g.size()},`;
						where()[key("a")] += erases("n1"); out += `${g["a"]},`;
						map<string, int> m = {"a": 1};
						try { m["a"] += [&]() { m.erase("a"); return 5; }(); out += `${m["a"]},`; } catch (e) { out += `[${e}]`; }
						m = {"a": 1};
						m["a"] += [&]() { m = {"a": 70}; return 5; }(); out += `${m["a"]},`;
						int& kept = m["a"]; m["a"] += 1; m["a"] *= 2; kept += 1; out += `${kept} ${m["a"]},`;
						make_shared<Dies>().m["a"] += 1; out += log + ";"; log = "";
						array<map<string, int>> rows = [{"a": 1}, {"a": 2}];
						rows[1]["a"] += [&]() { rows.pop(); rows.push({"a": 9}); return 5; }(); out += `${rows},`;
					}
					return out;
				}
				run(3);
			)", "");
		});

		// a[k]++; is ++a[k]; its old value is dropped, so the step is a register op over an array and a map alike. One whose old value is read, or that
		// another path joins behind, and an overflow are the source op's
		test("a_postfix_step_whose_old_value_is_dropped_is_a_register_op", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				string run(int rounds) {
					array<int> ns = [1, 2]; array<float> fs = [0.5]; map<string, int> m = {"a": 1, "b": BIG - 3}; map<int, float> mf = {0: 0.5}; string out = "";
					for (int i = 0; i < rounds; ++i) {
						ns[i % 2]++; ns[0]--; fs[0]++; m["a"]++; mf[0]--;
						try { m["b"]++; } catch (e) { out += `[${e}]`; }
					}
					return `${ns} ${fs} ${m} ${mf} ${out}`;
				}
				string reads() {
					array<int> ns = [1, 2]; map<string, int> m = {"a": 1}; string out = "";
					for (int i = 0; i < 4; ++i) { int a = ns[1]++; int b = m["a"]--; out += `${a} ${b} ${ns[0]++} ${m["a"]++};`; i % 3 == 0 ? ns[1]++ : m["a"]--; }
					return out;
				}
				run(5) + reads();
			)";
			check_registers("run", source, "");
			check_registers("reads", source, "");
			const std::string run = register_listing("run", source);
			check_true(run.find("ARR_COMPOUND") != std::string::npos && run.find("INDEX_COMPOUND_FUSED") == std::string::npos, "every step of run is a register op: " + run);
			check_true(register_listing("reads", source).find("INDEX_COMPOUND_FUSED") != std::string::npos, "a step whose old value is read is the source op");
		});

		// A const map refuses the store as the program loads, on every backend with one text
		test("a_compound_store_in_a_const_map_is_refused", [this]() {
			for (const char* store : { "m[\"a\"] += 1;", "m[\"a\"]++;", "--m[\"a\"];" }) {
				const std::string source = std::string("int run(const map<string, int>& m) { ") + store + " return m[\"a\"]; }\nmap<string, int> z = {\"a\": 1}; run(z);";
				for (int form = 0; form < 3; ++form) {
					auto eng = make_default_engine();
					eng->set_backend(form == 0 ? backend_type::interpreter : backend_type::vm);
					if (form == 2) { in_registers(*eng); }
					std::string refused;
					try { eng->execute(source); } catch (const std::exception& error) { refused = error.what(); }
					check_true(refused.find("cannot assign to 'm[...]': 'm' is const") != std::string::npos, std::string(store) + " is refused: " + refused);
				}
			}
		});

		// x op= v where the loop's own int and float forms do not apply: a var's number in a plain local or a bare field computes in place by
		// the compound kernel's scalar rows, and a float local's /= is a typed op; / % and the bitwise operators on any other number, a zero
		// divisor, a shift out of range, an overflow, text and a result of another kind than the slot holds are the source op's
		test("a_compound_store_on_a_vars_number_computes_by_the_kernels_rows", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				enum Tone { low, mid, high }
				class K {
					int n = 7; float f = 8.0; var v = 3; var w = 1.5; Tone tone = Tone::mid; string s = "k";
					string step(int i) {
						n /= 2; n %= 5; n |= 8; n ^= 3; n <<= 1; n >>= 1; n &= 31;
						f /= 2.0; f %= 3.0; f /= 2;
						v += i; v *= 2; v -= 1; v /= 2; v %= 9; w += 0.5; w *= 2; w -= i; w /= 4;
						return `${n} ${f} ${v} ${w}`;
					}
				}
				string run(int rounds) {
					int n = 100; float f = 64.0; var v = 5; var w = 2.5; var t = "t"; Tone tone = Tone::low;
					string out = "";
					for (int i = 1; i <= rounds; i++) {
						n /= 2; n %= 17; n |= 16; n ^= 5; n <<= 2; n >>= 1; n &= 127;
						f /= 2.0; f /= 2; f %= 5.0;
						v += i; v *= 3; v -= 2; v /= 2; v %= 11; v |= 4;
						w += 1.5; w *= 2; w -= i; w /= 4;
						t += "x";
						out += `${n} ${f} ${v} ${w};`;
					}
					K k = K();
					return out + k.step(1) + "|" + k.step(2) + t;
				}
				var half(int i) { if (i == 3) { return 0.5; } return 1; }
				string broken() {
					string out = "";
					int n = 9; float f = 4.5; var v = 6; var w = 2.5;
					for (int i = 0; i < 4; i++) {
						int d = 2 - i;
						try { n /= d; out += `${n},`; } catch (e) { out += `[${e}]`; }
						try { n %= d; out += `${n},`; } catch (e) { out += `[${e}]`; }
						try { v /= d; out += `${v},`; } catch (e) { out += `[${e}]`; }
						try { v += i == 3 ? BIG : 1; out += `${v},`; } catch (e) { out += `[${e}]`; }
						try { n <<= 70 * i; out += `${n},`; } catch (e) { out += `[${e}]`; }
						try { f /= d; out += `${f},`; } catch (e) { out += `[${e}]`; }
						var more = 1; if (i == 2) { more = "s"; }
						try { w += more; out += `${w},`; } catch (e) { out += `[${e}]`; }
						try { v += i == 1 ? 0.5 : 1; out += `${v},`; } catch (e) { out += `[${e}]`; }
						try { n /= half(i); out += `${n},`; } catch (e) { out += `[${e}]`; }
						n = 9 + i; v = 6 + i;
					}
					return out;
				}
				run(5) + "#" + broken();
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("42 1.0 12 1.75;34 0.25 13 1.125;") == 0 && expected.find("|15 0.125 4 0.125txxxxx#4,0,3,4,0,2.25,3.5,5.0,0,") != std::string::npos &&
						expected.find("[Division by zero][Modulo by zero][Division by zero]") != std::string::npos && expected.find("[Shift amount must be between 0 and 63]") != std::string::npos &&
						expected.find("[Cannot assign float to 'n' (declared int)]") != std::string::npos, "the program ran: " + expected);
			check_registers("run", source, expected);
			for (const char* body : {"broken", "step"}) { check_registers(body, source, expected); }
			const std::string run = register_listing("run", source), step = register_listing("step", source);
			check_true(run.find("SLOT_COMPOUND") != std::string::npos && run.find("DIV_FF") != std::string::npos, "a var's compound is SLOT_COMPOUND and a float local's /= a typed op: " + run);
			check_true(step.find("THIS_COMPOUND") != std::string::npos, "a bare field's compound is THIS_COMPOUND: " + step);
		});

		// r = v; through a reference local, a handle into a bare field and into a handle local, as statements: the store's own rows take the
		// value where it stands. A handle of a subclass, null, a class value (its copy constructor runs once), text, an array and a var are
		// stored as the source op stores them, and what each store lets go dies where the source op's would
		test("a_statement_store_through_a_reference_or_of_a_handle_takes_the_value_where_it_stands", [this]() {
			const std::string source = R"(
				string log = "";
				int copies = 0;
				class Node { int x = 0; shared_ptr<Node> next = null; Node(int a) { x = a; } ~Node() { log += `~${x}`; } }
				class Leaf : Node { Leaf(int a) : super(a) {} }
				class Val { int v = 1; Val(int a) { v = a; } Val(const Val& o) { v = o.v; copies++; } }
				class Owner {
					shared_ptr<Node> head = null; shared_ptr<Node> tail = null; var loose = null; int count = 0; string name = "o"; Val held = Val(1);
					void link(shared_ptr<Node> n) { n.next = head; head = n; if (tail == null) { tail = n; } count = count + 1; loose = n; }
					void drop() { head = head.next; loose = null; }
					void swap_ends() { shared_ptr<Node> t = head; head = tail; tail = t; }
					void take(shared_ptr<Leaf> l) { head = l; }
					void keep(Val v) { held = v; }
				}
				void set_ptr(shared_ptr<Node>& out, shared_ptr<Node> n) { out = n; }
				void set_null(shared_ptr<Node>& out) { out = null; }
				void set_int(int& out, int v) { out = v; }
				void set_float(float& out, int v) { out = v; }
				void set_var(var& out, var v) { out = v; }
				void set_text(string& out, string v) { out = v; }
				void set_val(Val& out, Val v) { out = v; }
				void set_arr(array<int>& out, int n) { out = [n, n + 1]; }
				string run(int rounds) {
					Owner o = Owner();
					shared_ptr<Node> a = null; shared_ptr<Node> b = null; shared_ptr<Node> c = null;
					int n = 0; float f = 0.0; var v = 1; string s = ""; Val val = Val(5); array<int> xs = [0];
					array<shared_ptr<Node>> slots = [null, null]; map<string, int> m; m["k"] = 0;
					string out = "";
					for (int i = 0; i < rounds; i++) {
						a = make_shared<Node>(i); b = a; c = make_shared<Leaf>(100 + i);
						set_ptr(b, c); set_ptr(o.tail, a); set_ptr(slots[i % 2], a);
						o.link(make_shared<Node>(10 + i)); if (i % 3 == 2) { o.drop(); o.swap_ends(); }
						if (i == 3) { o.take(make_shared<Leaf>(900)); }
						set_int(n, i * 2); set_int(m["k"], i); set_int(o.count, o.count + 1); set_float(f, i);
						set_var(v, i); set_var(v, `t${i}`); set_var(v, a); set_text(s, `s${i}`); set_text(o.name, s);
						set_val(val, Val(i)); o.keep(val); set_arr(xs, i);
						if (i == 4) { set_null(a); set_null(o.tail); }
						out += `${b.x} ${o.head.x} ${o.count} ${n} ${f} ${m["k"]} ${v.x} ${s} ${o.name} ${val.v} ${o.held.v} ${xs} ${a == null};`;
					}
					return out + ` copies ${copies} `;
				}
				run(6) + log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("100 10 2 0 0.0 0 0 s0 s0 0 0 [0, 1] false;") == 0 && expected.find(" copies 6 ~100~101~0~12~102") != std::string::npos, "the program ran: " + expected);
			check_registers("run", source, expected);
			for (const char* body : {"set_ptr", "set_null", "set_int", "set_float", "set_var", "set_text", "set_val", "set_arr", "link", "drop", "swap_ends", "take", "keep"}) { check_registers(body, source, expected); }
		});

		// A range-for's ITER_INIT and ITER_POP run the source op's own work from the loop: over an array by value and by reference, an untyped
		// array, a map by its halves, text, rows of rows, a temporary whose elements die at the loop's end, a coroutine; a break, a
		// continue, a return and a throw leave the loop as the stack form leaves it; what cannot be iterated raises the source op's text
		test("a_range_for_is_made_and_let_go_by_the_source_ops_own_work", [this]() {
			const std::string source = R"(
				string log = "";
				class Tag { int v = 0; Tag(int a) { v = a; } ~Tag() { log += `~${v}`; } }
				array<Tag> made(int n) { array<Tag> out; for (int i = 0; i < n; i++) { out.push(Tag(i)); } return out; }
				coroutine int counted(int n) { for (int i = 0; i < n; i++) { yield i; } }
				string walk(int rounds) {
					array<int> ints = [1, 2, 3]; array<float> floats = [0.5, 1.5]; var loose = [1, "two", 3.5]; map<string, int> ages; ages["a"] = 1; ages["b"] = 2;
					string text = "héy"; array<array<int>> grid = [[1, 2], [3, 4]];
					string out = "";
					for (int r = 0; r < rounds; r++) {
						for (int i : ints) { out += `${i}`; }
						for (auto& f : floats) { f += 1.0; }
						for (var v : loose) { out += `${v}`; }
						for (auto [k, v] : ages) { out += `${k}${v}`; }
						for (char c : "ab") { out += `${c}`; }
						for (auto row : grid) { for (int cell : row) { if (cell == 3) { break; } out += `${cell}`; } }
						for (auto& t : made(2)) { out += `${t.v}`; if (r == 1) { break; } }
						for (int n : counted(3)) { out += `${n}`; }
						for (int i : ints) { if (i == 2) { continue; } out += `<${i}>`; }
						out += ";";
					}
					return `${out} ${floats} ${log}`;
				}
				int first_over(array<int>& xs, int limit) { for (int x : xs) { if (x > limit) { return x; } } return -1; }
				string broken(int k) {
					var things = [[1, 2], "text", 5, null];
					string out = "";
					try { for (var x : things[k]) { out += `${x}`; } } catch (e) { out += `[${e}]`; }
					try { for (auto& c : "ab") { out += `${c}`; } } catch (e) { out += `[${e}]`; }
					try { for (int x : [1, 2, 3]) { if (x == 2) { throw "stop"; } out += `${x}`; } } catch (e) { out += `[${e}]`; }
					return out;
				}
				array<int> xs = [4, 9, 2];
				walk(3) + `|${first_over(xs, 5)}${first_over(xs, 50)}|` + broken(0) + broken(1) + broken(2) + broken(3);
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("1231two3.5a1b2ab1201012<1><3>;") == 0 && expected.find("|9-1|12[Cannot iterate a string by reference") != std::string::npos &&
						expected.find("[Cannot iterate int: not an array, map, string or coroutine]") != std::string::npos && expected.find("[Cannot iterate null: not an array, map, string or coroutine]") != std::string::npos,
						"the program ran: " + expected);
			check_registers("walk", source, expected);
			for (const char* body : {"first_over", "broken", "made"}) { check_registers(body, source, expected); }
			const std::string walk = register_listing("walk", source);
			check_true(walk.find("iter_init") != std::string::npos && walk.find("iter_pop") != std::string::npos && walk.find("iter_entry") != std::string::npos &&
						walk.find("stack ITER_INIT") == std::string::npos && walk.find("stack ITER_POP") == std::string::npos && walk.find("stack ITER_ENTRY") == std::string::npos,
						"the loops of walk are made, bound and let go from the loop: " + walk);
		});

		// A template string's pieces join by the source's BINARY from BIN_VV's general form: two numbers side by side are their texts, never their sum
		test("a_template_strings_join_is_the_sources_binary", [this]() {
			const std::string source = R"(
				enum Tone { low, high }
				class P { int x = 1; string to_string() { return `P(${x})`; } }
				string joins(int n) {
					int a = 1; int b = 2; float f = 2.5; bool on = true; char c = 'c'; string s = "s"; var v = null; var w = 7; P p = P(); Tone t = Tone::high; array<int> xs = [1, 2];
					string out = "";
					for (int i = 0; i < n; i++) {
						out += `${a}${b}`;
						out += `${a + b}${f}${on}${c}`;
						out += `[${s}|${v}|${w}|${p.x}|${t}|${xs}]`;
						out += `${i:>3}${f:.2f}${s:<4}|`;
						out += `${a}` + `${b}` + s;
						w = `${w}${i}`;
					}
					return out + `${w}`;
				}
				joins(3);
			)";
			check_registers("joins", source, "1232.5truec[s|null|7|1|high|[1, 2]]  02.50s   |12s1232.5truec[s|null|70|1|high|[1, 2]]  12.50s   |12s1232.5truec[s|null|701|1|high|[1, 2]]  22.50s   |12s7012");
			const std::string joins = register_listing("joins", source);
			check_true(joins.find(" join ") != std::string::npos && joins.find("stack BINARY") == std::string::npos, "the joins of joins are register ops: " + joins);
		});

		// A path whose rows never answer goes on as the general read: a class with a member that is not public (its row holds no slot), a map and
		// text under a subscript, and a var field whose object changes class between a class the path walks and one it does not
		test("a_field_path_whose_rows_never_answer_is_the_general_read", [this]() {
			const std::string source = R"(
				class Shy { int open = 3; float w = 1.5; int peek() { return hidden; } private: int hidden = 9; }
				class Plain { int open = 4; float w = 2.5; }
				class Top { Shy shy = Shy(); Plain plain = Plain(); map<string, Plain> table; array<Shy> shys; var either = Plain(); string text = "abc"; }
				string reads(int rounds) {
					Top t = Top();
					t.table["k"] = Plain(); t.shys.push(Shy()); t.shys.push(Shy());
					string key = "k"; int n = 0; float f = 0.0; string out = "";
					for (int i = 0; i < rounds; i++) {
						n += t.shy.open + t.plain.open + t.table[key].open + t.shys[i % 2].open + t.either.open;
						f += t.shy.w + t.plain.w + t.table["k"].w + t.shys[0].w + t.either.w;
						if (i == 2) { t.either = Shy(); }
						if (i == 4) { t.either = Plain(); }
						try { out += `${t.either.hidden}`; } catch (e) { out += `[${e}]`; }
						try { out += `${t.text[i % 3].open}`; } catch (e) { out += `[${e}]`; }
					}
					return `${n} ${f} ${t.shy.peek()} ${out}`;
				}
				reads(7);
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("124 71.5 9 [Plain has no member 'hidden'][char has no member 'open']") == 0 && expected.find("[Cannot access private member 'hidden' of class 'Shy']") != std::string::npos,
						"the program ran: " + expected);
			check_registers("reads", source, expected);
			check_true(register_listing("reads", source).find("FIELD_PATH") != std::string::npos, "the paths of reads are register ops");
		});

		// a LOAD through a reference copies the value from where it is kept: a field, a map's entry, an array's value or typed element
		test("a_reference_is_read_by_value_where_its_value_is_kept", [this]() {
			const std::string source = R"(
				class P { int x = 1; string s = "s"; P(int a) { x = a; s = `p${a}`; } }
				class Box { P inner = P(7); string name = "box"; array<string> tags = ["t0", "t1"]; map<string, string> notes; float w = 1.5; bool on = true; }
				string cat(string a, string b) { return a + b; }
				string values(int n) {
					array<string> names = ["alpha", "beta", "gamma"];
					array<float> fs = [1.5, 2.5]; array<bool> bs = [true, false]; array<int> xs = [4, 5, 6];
					array<var> vs; vs.push("text"); vs.push(3); vs.push(2.5);
					map<string, array<int>> lists; lists["a"] = [1, 2, 3];
					map<string, int> counts; counts["k"] = 3;
					array<shared_ptr<P>> hs; hs.push(make_shared<P>(5)); hs.push(make_shared<P>(6));
					Box b; b.notes["k"] = "note";
					string& nm = b.name; string& tg = b.tags[1]; string& nt = b.notes["k"]; float& w = b.w; bool& on = b.on; P& inner = b.inner;
					array<int>& la = lists["a"]; int& c = counts["k"]; shared_ptr<P>& h = hs[1];
					string acc = ""; int t = 0; float ft = 0.0;
					for (int i = 0; i < n; i++) {
						string& s = names[i % 3]; string copy = s; acc = cat(copy, s); t += s.size();
						float& f = fs[i % 2]; bool& bv = bs[i % 2]; int& x = xs[i % 3]; float fv = f; bool on2 = bv; int xv = x; ft += fv; if (on2) { t += xv; }
						var& v = vs[i % 3]; var vc = v; acc += `${vc}`;
						string a1 = nm; string a2 = tg; string a3 = nt; float a4 = w; bool a5 = on; P a6 = inner; acc += a1 + a2 + a3; ft += a4; if (a5) { t += a6.x; }
						array<int> lc = la; t += lc.size() + la[i % 3]; la.push(i);
						int cv = c; t += cv; shared_ptr<P> keep = h; t += keep.x + h.use_count();
					}
					string out = `${acc} ${t} ${ft} ${lists["a"].size()} ${h.use_count()}`;
					counts.erase("k"); try { int y = c; out += ` ${y}`; } catch (e) { out += ` [${e}]`; }
					string& third = names[2]; names.pop(); try { string again = third; out += again; } catch (e) { out += `[${e}]`; }
					int& xr = xs[2]; xs.pop(); try { int y = xr; out += `${y}`; } catch (e) { out += `[${e}]`; }
					return out;
				}
				values(9);
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("gammagamma2.5boxt1note") == 0 && expected.find(" [Reference to a removed map entry][Reference to a removed array element][Reference to a removed array element]") != std::string::npos,
						"the program ran: " + expected);
			check_registers("values", source, expected);
		});

		// a map entry's reference finds its entry by its memo while nothing was inserted or erased, a loop's cursor carries the memo of the
		// entry it moved to, and an erased key's reference raises
		test("a_map_entrys_reference_names_its_own_entry_as_the_map_changes", [this]() {
			const std::string source = R"(
				class P { int x = 1; P(int a) { x = a; } }
				string entries(int n) {
					map<string, P> m; m["a"] = P(1); m["b"] = P(2); m["c"] = P(3);
					string out = "";
					for (auto& [k, v] : m) { v.x += 10; out += `${k}${v.x} `; }
					for (auto& [k, v] : m) { int a = v.x; v.x = a * 2; out += `${k}${v.x} `; }
					for (auto& [k, v] : m) { if (k == "b") { m["z"] = P(26); } out += `${k}${v.x} `; }
					P& rb = m["b"];
					int t = 0;
					for (int i = 0; i < n; i++) { t += rb.x; if (i == 5) { m["d"] = P(4); } if (i == 10) { m.erase("a"); } rb.x += 1; }
					out += `${t} ${m["b"].x} ${m.size()}`;
					map<int, int> counts; counts[1] = 10; counts[2] = 20;
					for (auto& [k, v] : counts) { v += k; }
					int& c2 = counts[2];
					for (int i = 0; i < n; i++) { c2 += 1; counts[100 + i] = i; int seen = c2; t += seen; }
					out += ` ${counts[1]} ${counts[2]} ${counts.size()} ${t}`;
					map<string, string> names; names["k"] = "v";
					string& nv = names["k"];
					for (int i = 0; i < n; i++) { string copy = nv; nv = copy + "!"; if (i == 3) { names["other"] = "o"; } }
					names.erase("k");
					try { string gone = nv; out += gone; } catch (e) { out += ` [${e}]`; }
					return out + ` ${names.size()}`;
				}
				entries(20);
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_eq(std::string("a11 b12 c13 a22 b24 c26 a22 b24 c26 z26 670 44 4 11 42 22 1320 [Reference to a removed map entry] 1"), expected);
			check_registers("entries", source, expected);
		});

		// insert() into a typed array moves the new element down within the buffer: every kind's order, the views it moves, and
		// reflect::instances' order are what element-by-element stores left
		test("an_insert_into_a_typed_array_shifts_its_elements_in_place", [this]() {
			const std::string source = R"(
				string log;
				class Event { int time; int seq; function<void()> action; }
				class Plain { int id = 0; Plain(int a) { id = a; } }
				string ids(string cls) { string out = ""; for (auto e : reflect::instances(cls)) { if (cls == "Event") { out += `${e.seq} `; } else { out += `${e.id} `; } } return out; }
				void run() {
					array<Event> queue;
					int fired = 0;
					for (int i = 0; i < 5; i++) { Event e{i * 10, i, [&fired]() { fired += 1; }}; queue.insert(0, e); }
					log += `events ${ids("Event")}| ${queue[0].seq} ${queue[4].seq} ${queue.size()}`; log += "|";
					Event mid{25, 9, [&fired]() { fired += 10; }};
					queue.insert(2, mid);
					log += `events ${ids("Event")}| ${queue[2].seq}`; log += "|";
					Event taken = queue.pop();
					log += `events ${ids("Event")}| ${taken.seq}`; log += "|";
					queue.insert(queue.size(), taken);
					log += `events ${ids("Event")}`; log += "|";
					Event& r = queue[1];
					queue.insert(1, mid);
					try { log += `ref ${r.seq}`; log += "|"; } catch (e) { log += `[${e}]`; log += "|"; }
					array<Plain> ps; ps.push(Plain(1)); ps.push(Plain(2)); ps.push(Plain(3));
					ps.insert(0, Plain(4)); ps.insert(2, Plain(5));
					log += `plain ${ids("Plain")}| ${ps[0].id}${ps[1].id}${ps[2].id}${ps[3].id}${ps[4].id}`; log += "|";
					shared_ptr<Plain> keep = make_shared<Plain>(7);
					array<shared_ptr<Plain>> hs; hs.push(keep); hs.push(make_shared<Plain>(8)); hs.insert(0, make_shared<Plain>(9)); hs.insert(1, keep);
					log += `handles ${ids("Plain")}| ${hs[0].id}${hs[1].id}${hs[2].id}${hs[3].id} ${keep.use_count()}`; log += "|";
					array<string> names = ["a", "b", "c"]; names.insert(1, "x"); names.insert(0, "y"); names.insert(names.size(), "z");
					array<int> xs = [1, 2, 3]; xs.insert(0, 9); xs.insert(4, 8); xs.insert(2, 7);
					array<float> fs = [1.5]; fs.insert(0, 0.5); fs.insert(2, 2.5);
					array<bool> bs = [true]; bs.insert(0, false); bs.insert(1, true);
					string joined = ""; for (auto n : names) { joined += n; }
					log += `${joined} ${xs[0]}${xs[1]}${xs[2]}${xs[3]}${xs[4]}${xs[5]} ${fs[0]}${fs[1]}${fs[2]} ${bs[0]}${bs[1]}${bs[2]}`; log += "|";
					try { xs.insert(9, 1); } catch (e) { log += `[${e}]`; log += "|"; }
					for (int i = 0; i < 3; i++) { queue[i].action(); }
					log += `fired ${fired}`; log += "|";
				}
				run();
				log;
			)";
			auto answer = [&source](backend_type backend, bool registers) {   // reflect:: is the library's
				auto eng = make_default_engine();
				eng->set_backend(backend);
				if (registers) { in_registers(*eng); }
				jai::stdlib::register_all(eng);
				return eng->execute(source).as_string();
			};
			const std::string expected = answer(backend_type::interpreter, false);
			check_eq(std::string("events 4 3 2 1 0 | 4 0 5|events 9 4 3 9 2 1 0 | 9|events 9 0 4 3 9 2 1 | 0|events 9 0 4 3 9 2 1 0 |ref 3|"
									"plain 4 1 5 2 3 | 41523|handles 7 8 9 4 1 5 2 3 | 9778 3|yaxbcz 917238 0.51.52.5 falsetruetrue|[Cannot insert at index 9 of an array of size 6]|fired 12|"), expected);
			check_eq(expected, answer(backend_type::vm, false));
			check_eq(expected, answer(backend_type::vm, true));
		});

		// a loop over a string's chars lands each one under the header its first took, and a variable the body gave something else takes
		// the next char as its declaration would
		test("a_loop_over_a_strings_chars_lands_each_under_the_first_ones_header", [this]() {
			const std::string source = R"(
				string log;
				int hash_text(const string& s, int seed) { int result = seed; for (auto c : s) { result = (result * 131 + c) % 1000000007; } return result; }
				int count(string s, char want) { int n = 0; for (char c : s) { if (c == want) { n += 1; } } return n; }
				string upper(string s) { string out = ""; for (var c : s) { if (c >= 'a' && c <= 'z') { out += `${c}`; } else { out += "_"; } } return out; }
				string mixed(string& s) { string out = ""; for (var c : s) { var keep = c; if (c == 'b') { c = "bee"; } out += `${c}`; if (keep == 'd') { s = "xy"; } } return out + "/" + s; }
				string nested(string a, string b) { string out = ""; for (auto x : a) { for (auto y : b) { out += `${x}${y}`; if (y == '2') { break; } } if (x == 'c') { continue; } out += "."; } return out; }
				string high(string s) { int t = 0; for (auto c : s) { t = t * 3 + c; } return `${t}`; }
				void run() {
					log += `${hash_text("hello world", 7)} ${hash_text("", 3)} ${hash_text("a", 1)}`; log += "|";
					log += `${count("banana", 'a')} ${count("", 'a')} ${upper("aBc dE")}`; log += "|";
					string text = "abcdefgh";
					log += `${mixed(text)} ${text} ${nested("abc", "123")} ${high("az~")}`; log += "|";
					int total = 0;
					for (int i = 0; i < 50; i++) { total += hash_text("the quick brown fox", i); }
					log += `${total}`; log += "|";
					map<char, int> seen;
					for (auto c : "mississippi") { if (seen.contains(c)) { seen[c] += 1; } else { seen[c] = 1; } }
					log += `${seen['s']} ${seen['i']} ${seen['m']}`; log += "|";
				}
				run();
				log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_eq(std::string("215617646 3 228|3 0 a_c_d_|abeecdefgh/xy xy a1a2.b1b2.c1c2 1365|26623478079|4 4 1|"), expected);
			check_registers("hash_text", source, expected);
			check_registers("mixed", source, expected);
		});

		// a comparison over a var's numbers is the plain one (an enum's value, a bool against an int and text keep the operator's rules),
		// and a bool array's element is read as its byte
		test("a_comparison_over_a_vars_numbers_and_a_bool_arrays_element_are_plain", [this]() {
			const std::string source = R"(
				string log;
				enum Color { red, green, blue }
				class Box { array<bool> flags; array<bool> small = [true, false, true]; bool at(int i) { return flags[i]; } int count() { int n = 0; for (int i = 0; i < flags.size(); i++) { if (flags[i]) { n += 1; } } return n; } }
				string cmp(var a, var b) {
					string out = "";
					try { out += `${a < b}`; } catch (e) { out += `[${e}]`; }
					try { out += `${a <= b}`; } catch (e) { out += `[${e}]`; }
					try { out += `${a > b}`; } catch (e) { out += `[${e}]`; }
					try { out += `${a >= b}`; } catch (e) { out += `[${e}]`; }
					try { out += `${a == b}`; } catch (e) { out += `[${e}]`; }
					try { out += `${a != b}`; } catch (e) { out += `[${e}]`; }
					return out + ";";
				}
				int branch(var a, var b) { int t = 0; if (a < b) { t += 1; } if (a == b) { t += 10; } if (a >= b) { t += 100; } while (a < b) { a = a + 1; t += 1000; } return t; }
				int count_neg(array<int> xs) { int n = 0; xs.remove_if(x => x < 0); for (auto x : xs) { if (x > 2) { n += 1; } } return n + xs.size() * 10; }
				int flags_sum(array<bool>& fs, int n) { int t = 0; for (int i = 0; i < n; i++) { if (fs[i % fs.size()]) { t += i; } bool b = fs[i % fs.size()]; if (!b) { t -= 1; } } return t; }
				void run() {
					log += cmp(1, 2) + cmp(2, 1) + cmp(3, 3) + cmp(1, 2.5) + cmp(2.5, 1) + cmp(2.0, 2) + cmp(1.5, 2.5); log += "|";
					log += cmp("a", "b") + cmp('a', 'b') + cmp('a', "a") + cmp(true, false) + cmp(true, 1) + cmp(0, false); log += "|";
					log += cmp(Color::red, Color::blue) + cmp(Color::green, 1) + cmp(1, Color::green) + cmp(null, 1) + cmp(null, null) + cmp("1", 1); log += "|";
					var big = 9223372036854775807; var neg = -9223372036854775807;
					log += cmp(big, neg) + cmp(big, 1.0) + cmp(0.0, -0.0); log += "|";
					log += `${branch(1, 4)} ${branch(4, 4)} ${branch(5, 4)} ${branch(1.5, 3)} ${branch(2, 3.5)} ${count_neg([3, -1, 4, -5, 9, 2])}`; log += "|";
					var i = 0; var limit = 50; int total = 0;
					while (i < limit) { if (i != 7 && i >= 3) { total += i; } i = i + 1; }
					var f = 0.5; var steps = 0;
					while (f < 10) { f = f * 2; steps = steps + 1; }
					log += `${total} ${steps} ${f}`; log += "|";
					Box b; for (int k = 0; k < 20; k++) { b.flags.push(k % 3 == 0); }
					array<bool> local = [true, false, false, true];
					log += `${b.count()} ${b.at(0)} ${b.at(1)} ${flags_sum(b.flags, 100)} ${flags_sum(local, 40)} ${b.small[2]} ${local[3] == b.small[0]}`; log += "|";
					try { log += `${b.at(20)}`; log += "|"; } catch (e) { log += `[${e}]`; log += "|"; }
					try { log += `${local[-1]}`; log += "|"; } catch (e) { log += `[${e}]`; log += "|"; }
					bool& r = local[1]; r = true; local[2] = local[0] && local[1];
					log += `${local[1]} ${local[2]} ${local[0] == local[3]} ${local[1] != false}`; log += "|";
				}
				run();
				log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("truetruefalsefalsefalsetrue;falsefalsetruetruefalsetrue;") == 0 && expected.find("[Invalid operands for < operator]") != std::string::npos &&
						expected.find("|3001 110 100 2001 2001 43|1215 5 16.0|7 true false 1650 370 true true|[Array index 20 out of bounds for array of size 20]|") != std::string::npos,
						"the program ran: " + expected);
			check_registers("cmp", source, expected);
			check_registers("branch", source, expected);
			check_registers("flags_sum", source, expected);
		});

		// a caller's local given to a T& parameter is named where it stands (the plan row's remembered place): a write through it, a local of a
		// subclass, the same parameter given an element, a var's value and a place passed on all read as the general bind leaves them
		test("a_local_given_to_a_reference_parameter_is_named_where_it_stands", [this]() {
			const std::string source = R"(
				string log;
				class Agg { int f; int g; int cell; }
				class Base { int id = 1; int who() { return 10 + id; } }
				class Derived : Base { int extra = 7; int who() override { return 20 + extra; } }
				class Res { string name; Res(string n) { name = n; log += `+${name} `; } ~Res() { log += `-${name} `; } }
				bool before(const Agg& a, const Agg& b) { return a.f < b.f || (a.f == b.f && a.g < b.g); }
				void bump(Agg& a, int by) { a.f += by; a.g = a.f * 2; }
				void replace(Agg& a, const Agg& with) { a = with; }
				void swap_aggs(Agg& a, Agg& b) { Agg t = a; a = b; b = t; }
				int through_base(const Base& b) { return b.who() + b.id; }
				void inc(int& x) { x += 1; }
				void grow(array<int>& xs, int v) { xs.push(v); }
				void shout(string& s) { s += "!"; }
				int depth_sum(const Agg& a, int n) { if (n == 0) { return a.f; } return a.g + depth_sum(a, n - 1); }
				int pass_on(Agg& a, int n) { if (n == 0) { bump(a, 1); return a.f; } return pass_on(a, n - 1) + 1; }
				int twice(const Agg& a, const Agg& b) { return a.f * 100 + b.f; }
				int mutate_then_read(Agg& a) { a.f = 99; return a.f; }
				int both(const Agg& a, int v) { return a.f * 1000 + v; }
				function<int()> capture_it(const Agg& a) { return [a]() { return a.f + a.g; }; }
				int name_len(const Res& r) { return r.name.size(); }
				int may_throw(const Agg& a, bool t) { if (t) { throw `refused ${a.f}`; } return a.g; }
				int deep(const Agg& a, int n) { if (n == 0) { return a.cell; } Agg mine{n, n, n}; return deep(mine, n - 1) + a.f; }
				void run(int round) {
					Agg d{4, 4, 4};
					Agg e{3, 3, 3};
					array<Agg> held = [Agg{1, 1, 1}, Agg{5, 5, 5}];
					int t = 0;
					for (int i = 0; i < 6; i++) { if (before(d, e)) { t += 1; } if (before(e, d)) { t += 10; } if (before(held[i & 1], d)) { t += 100; } if (before(d, held[i & 1])) { t += 1000; } }
					log += `${t} `;
					bump(d, 5); log += `${d.f} ${d.g} ${d.cell} `;
					replace(d, e); log += `${d.f} ${d.g} `;
					d.f = 8; swap_aggs(d, e); log += `${d.f} ${e.f} `;
					bump(held[0], 2); swap_aggs(held[1], d); log += `${held[0].f} ${held[1].f} ${d.f} `;
					log += `${twice(d, d)} ${twice(d, e)} ${twice(e, d)} ${mutate_then_read(d)} ${d.f} ${both(d, mutate_then_read(e))} ${e.f} `;
					Base b; Derived dv; Base as_base = dv;
					log += `${through_base(b)} ${through_base(dv)} ${through_base(as_base)} `;
					for (int i = 0; i < 4; i++) { t += through_base(i % 2 == 0 ? b : as_base); }
					int n = 5; inc(n); inc(n);
					array<int> xs = [1, 2]; grow(xs, 3); grow(xs, 4);
					string s = "hey"; shout(s); shout(s);
					log += `${t} ${n} ${xs.size()} ${xs[3]} ${s} ${depth_sum(d, 12)} ${pass_on(d, 9)} ${d.f} `;
					auto cap = capture_it(d); d.f = 1; log += `${cap()} ${d.f} `;
					Res r = Res(`r${round}`); log += `${name_len(r)} `;
					try { log += `${may_throw(d, false)} `; log += `${may_throw(d, true)} `; } catch (thrown) { log += `[${thrown}] `; }
					var loose = Agg{6, 6, 6}; log += `${twice(loose, d)} `;
					loose = Agg{7, 7, 7}; log += `${twice(loose, loose)} ${deep(d, 30)}|`;
				}
				for (int round = 0; round < 3; round++) { run(round); }
				log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("3360 9 18 4 3 3 3 8 ") == 0 && expected.find("[refused 1] 601 707 ") != std::string::npos && expected.find("-r2 ") != std::string::npos,
						"the program ran: " + expected);
			check_registers("before", source, expected);
			check_registers("swap_aggs", source, expected);
			check_registers("run", source, expected);
		});
		test("a_call_returns_every_kind_of_result_to_its_caller", [this]() {
			const std::string source = R"(
				string log;
				enum Kind { num, plus, star }
				class Res { string name; Res(string n) { name = n; log += `+${name} `; } ~Res() { log += `-${name} `; } }
				class Bomb { int id = 0; Bomb(int i) { id = i; } ~Bomb() { if (id == 7) { throw `bomb ${id}`; } } }
				class Tok { Kind k; string text; int v = 0; Tok(Kind kk, string t, int vv) { k = kk; text = t; v = vv; } }
				class Acc {
					int total = 0;
					array<int> seen;
					int add(int x) { total += x; return total; }
					float half() { return total / 2; }
					string label() { return `acc${total}`; }
					Kind kind() { return total % 2 == 0 ? Kind::plus : Kind::star; }
					void note(int x) { seen.push(x); }
					int chain(int n) { if (n == 0) { return total; } return add(1) + chain(n - 1); }
					Tok token() { return Tok(kind(), label(), total); }
					array<int> copy_seen() { return seen; }
				}
				int plain(int a) { return a + 1; }
				float widen(int a) { return a; }
				string text_of(int a) { return `t${a}`; }
				Tok make_tok(int a) { return Tok(Kind::num, `n${a}`, a); }
				Kind kind_of(int a) { if (a == 0) { return Kind::num; } return a % 2 == 0 ? Kind::plus : Kind::star; }
				array<int> list_of(int a) { return [a, a + 1]; }
				var loose(int a) { if (a % 3 == 0) { return a; } if (a % 3 == 1) { return `s${a}`; } return a * 0.5; }
				void nothing(int a) { if (a > 2) { return; } log += `n${a} `; }
				int falls(int a) { Res r = Res(`f${a}`); return a * 2; }
				string keeps(int a) { Res r = Res(`k${a}`); string s = r.name + "!"; return s; }
				int blows(int a) { Bomb b = Bomb(a); return a; }
				string blows_text(int a) { Bomb b = Bomb(a); return `text${a}`; }
				int guarded(int a) { try { return blows(a); } catch (e) { log += `[${e}] `; return -1; } }
				int in_try(int a) { try { if (a > 1) { return a; } throw "low"; } catch (e) { return 0; } }
				int in_loop(array<int>& xs) { for (auto x : xs) { if (x > 2) { return x; } } return -1; }
				int deep(int n) { if (n == 0) { return 0; } return 1 + deep(n - 1); }
				int two(int a, int b) { Res r = Res(`w${a}`); array<int> tmp = [a, b]; string held = `h${b}`; return tmp[0] + tmp[1] + held.size(); }
				void run(int round) {
					Acc acc;
					int t = 0;
					for (int i = 0; i < 5; i++) { t += plain(i); acc.add(i); acc.note(i); nothing(i); }
					log += `${t} ${acc.total} ${acc.seen.size()} ${acc.half()} ${acc.label()} ${acc.kind() == Kind::plus} ${acc.chain(6)} `;
					float w = widen(3); log += `${w} `;
					string s = "start"; log += s; s = text_of(4); log += s; s = text_of(5); log += `${s} `;
					Tok k = make_tok(1); log += k.text; k = make_tok(2); log += `${k.text} ${k.v} `;
					Tok from = acc.token(); log += `${from.text} ${from.v} `;
					array<int> xs = list_of(1); log += `${xs[1]} `; xs = list_of(7); log += `${xs[0]} ${xs.size()} ${acc.copy_seen().size()} `;
					text_of(9); make_tok(9); list_of(9); plain(9); loose(4); acc.label(); acc.token(); acc.copy_seen();
					log += `${kind_of(0) == Kind::num} ${kind_of(2) == Kind::plus} ${kind_of(3) == Kind::star} `;
					for (int i = 0; i < 6; i++) { var v = loose(i); log += `${v} `; }
					log += `${falls(3)} ${keeps(4)} ${two(1, 22)} `;
					log += `${guarded(1)} ${guarded(7)} `;
					try { string bt = blows_text(7); log += bt; } catch (e) { log += `[${e}] `; }
					try { blows_text(7); } catch (e) { log += `[${e}] `; }
					try { log += `${blows_text(2)} `; } catch (e) { log += `[${e}] `; }
					log += `${in_try(1)} ${in_try(5)} ${in_loop(xs)} ${deep(30)}|`;
				}
				for (int round = 0; round < 3; round++) { run(round); }
				log;
			)";
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			const std::string expected = spelled->execute(source).as_string();
			check_true(expected.find("n0 n1 n2 15 10 5 5.0 acc10 true 97 3.0 startt4t5 n1n2 2 acc16 16 2 7 2 5 ") == 0 &&
						expected.find("+f3 -f3 +k4 -k4 +w1 -w1 6 k4! 26 [bomb 7] 1 -1 [bomb 7] [bomb 7] text2 0 5 7 30|") != std::string::npos,
						"the program ran: " + expected);
			check_registers("plain", source, expected);
			check_registers("text_of", source, expected);
			check_registers("blows_text", source, expected);
			check_registers("run", source, expected);
		});

		// a temporary whose destructor throws as an op releases it: the op that read it does not land its result, and the next handler runs
		test("a_destructor_that_throws_as_its_temporary_is_released_unwinds_there", [this]() {
			check_registers("run", R"(
				string log;
				class T { int v = 0; string s = "t"; array<int> xs = [1, 2, 3]; bool flag = true; T(int a) { v = a; }
					~T() { log += `~${v} `; if (v == 13) { throw "dtor threw"; } } }
				T make(int a) { return T(a); }
				int id(int a) { return a; }
				string run(int n) {
					for (int i = 0; i < n; i++) {
						try { int z = make(1).v; log += `field ${z} `; } catch (e) { log += `[${e}] `; }
						try { int z = make(13).v; log += `field ${z} `; } catch (e) { log += `[${e}] `; }
						try { string z = make(13).s; log += `string ${z} `; } catch (e) { log += `[${e}] `; }
						try { int z = make(13).xs[1]; log += `elem ${z} `; } catch (e) { log += `[${e}] `; }
						try { if (make(13).flag) { log += "flag "; } } catch (e) { log += `[${e}] `; }
						try { int z = make(13).v + make(2).v; log += `sum ${z} `; } catch (e) { log += `[${e}] `; }
						try { bool z = make(13).v < make(3).v; log += `cmp ${z} `; } catch (e) { log += `[${e}] `; }
						try { int z = id(make(13).v); log += `arg ${z} `; } catch (e) { log += `[${e}] `; }
						try { int z = make(13).xs.size(); log += `size ${z} `; } catch (e) { log += `[${e}] `; }
					}
					int total = 0;
					for (int i = 10; i < 16; i++) { try { total += make(i).v; } catch (e) { log += `[${e} at ${i}] `; } }
					array<T> held; held.push(T(20)); held.push(T(21));
					try { held[0] = T(13); log += "stored "; held[0] = T(22); log += "stored again "; } catch (e) { log += `[${e}] `; }
					held[0].v = 23;
					return `${log}${total} ${held[0].v} ${held[1].v}`;
				}
				run(2);
			)", "");
		});

		test("a_scope_releases_its_locals_in_order", [this]() {
			check_registers("run", R"(
				string log;
				class D { int n = 0; D(int a) { n = a; } ~D() { log += `~${n} `; } }
				class V { int n = 0; V(int a) { n = a; } }
				string run(int n) {
					array<shared_ptr<D>> keep; array<V> values;
					for (int i = 0; i < n; i++) {
						D a = D(i * 10 + 1); int plain = i; shared_ptr<D> b = make_shared<D>(i * 10 + 2); D c = D(i * 10 + 3); V v = V(i); string s = `s${i}`;
						if (i == 1) { keep.push(b); log += "skip "; continue; }
						values.push(v); v.n = 50; log += s; log += plain > 1 ? "! " : "? ";
					}
					log += "end ";
					return `${log}${keep[0].n} ${values[0].n} ${values[values.size() - 1].n}`;
				}
				run(4);
			)", "");
		});

		// Counted inline array-element places: callee mutations (push/realloc, pop, erase, insert, clear, sort, assign-through)
		test("element_ref_callee_mutations", [this]() {
			check_registers("run", R"(
				class E { int f = 0; int g = 0; E(int a, int b) { f = a; g = b; } }
				array<E> data;
				string touch_grow(E& a) {
					int before = a.f;
					for (int k = 0; k < 40; k++) { data.push(E(100 + k, k)); }
					a.f = 77;
					return `${before}:${a.f}:${data[0].f}`;
				}
				string touch_pop(const E& a) {
					data.pop();
					try { return `bad:${a.f}`; } catch (e) { return `pop:${e}`; }
				}
				string touch_erase(const E& a, const E& b) {
					data.erase(0);
					string r = "";
					try { r += `a=${a.f}`; } catch (e) { r += `a:${e}`; }
					try { r += `|b=${b.f}`; } catch (e) { r += `|b:${e}`; }
					return r;
				}
				string touch_insert(const E& a) {
					data.insert(0, E(999, 9));
					try { return `bad:${a.f}`; } catch (e) { return `ins:${e}`; }
				}
				string touch_clear(const E& a) {
					data.clear();
					try { return `bad:${a.f}`; } catch (e) { return `clr:${e}`; }
				}
				string touch_assign(E& a) {
					a = E(55, 66);
					return `${a.f}:${a.g}`;
				}
				string run() {
					data = [E(1, 2), E(3, 4), E(5, 6)];
					string s1 = touch_grow(data[0]);
					string s2 = touch_pop(data[data.size() - 1]);
					data = [E(10, 1), E(20, 2), E(30, 3)];
					string s3 = touch_erase(data[0], data[1]);
					data = [E(10, 1), E(20, 2)];
					string s4 = touch_insert(data[0]);
					string s5 = touch_clear(data[0]);
					data = [E(1, 2)];
					string s6 = touch_assign(data[0]);
					return `${s1}|${s2}|${s3}|${s4}|${s5}|${s6}:${data[0].f}:${data[0].g}`;
				}
				run();
			)", "");
		});

		// Temporary array element refs, argument side-effect rebinding/mutation between args, and balanced release timing
		test("element_ref_temporary_and_arg_side_effects", [this]() {
			check_registers("run", R"(
				string log;
				class E { int f = 0; int g = 0; E(int a, int b) { f = a; g = b; } }
				class W { int id = 0; W(int i) { id = i; } ~W() { log += `~${id} `; } }
				array<E> make_arr(int v) { return [E(v, v + 1), E(v + 2, v + 3)]; }
				int read_one(const E& a) { return a.f * 10 + a.g; }
				int read_two(const E& a, int b) { return a.f + b; }
				int read_cleared(const E& a, int b) { return a.f + b; }
				string try_cleared(array<E>& xs) {
					try { return `v:${read_cleared(xs[0], clear_all(xs))}`; } catch (e) { return `err:${e}`; }
				}
				string try_erased(array<E>& xs) {
					try { return `v:${read_two(xs[0], erase0(xs))}`; } catch (e) { return `err:${e}`; }
				}
				string try_reassigned(array<E>& xs) {
					try { return `v:${read_two(xs[0], reassign(xs))}`; } catch (e) { return `err:${e}`; }
				}
				int reassign(array<E>& xs) { xs = [E(99, 99)]; return 1; }
				int erase0(array<E>& xs) { xs.erase(0); return 2; }
				int clear_all(array<E>& xs) { xs.clear(); return 3; }
				string run() {
					int t1 = read_one(make_arr(5)[0]);
					int t2 = read_one(make_arr(8)[1]);
					array<E> xs = [E(11, 1), E(22, 2)];
					string t3 = try_reassigned(xs);
					xs = [E(33, 3), E(44, 4)];
					string t4 = try_erased(xs);
					xs = [E(55, 5)];
					string t5 = try_cleared(xs);
					{
						array<E> scoped = [E(7, 8)];
						W guard = W(1);
						t1 += read_one(scoped[0]);
					}
					log += "after ";
					return `${t1}:${t2}:${t3}:${t4}:${t5}:${log}`;
				}
				run();
			)", "134:111:err:Reference to a removed array element:err:Reference to a removed array element:err:Reference to a removed array element:~1 after ");
		});

		// Escaping element places: lambda capture (ref & value), reference return, local alias, nested pass-on + mutation
		test("element_ref_escapes_and_nested_pass", [this]() {
			check_registers("run", R"(
				class E { int f = 0; int g = 0; E(int a, int b) { f = a; g = b; } }
				array<E> arr;
				E& pick_second(const E& a, E& b) { return b; }
				function<int()> cap_val(const E& a) { return [a]() { return a.f * 10 + a.g; }; }
				function<int()> cap_ref(const E& a) { return [&a]() { return a.f * 10 + a.g; }; }
				int leaf_mut(const E& a, const E& b) {
					int sum = a.f + b.f;
					arr.erase(0);
					return sum;
				}
				string mid_pass(const E& a, const E& b) {
					const E& alias = a;
					int s = leaf_mut(b, a);
					string res = `${s}:`;
					try { res += `a=${alias.f}`; } catch (e) { res += `a:${e}`; }
					try { res += `|b=${b.f}`; } catch (e) { res += `|b:${e}`; }
					return res;
				}
				string run() {
					arr = [E(1, 2), E(3, 4), E(5, 6)];
					E& r = pick_second(arr[0], arr[1]);
					r.f = 33;
					auto fv = cap_val(arr[0]);
					auto fr = cap_ref(arr[2]);
					arr[0].f = 9;
					arr[2].f = 8;
					int v1 = fv();
					int v2 = fr();
					arr = [E(10, 1), E(20, 2), E(30, 3)];
					string nested = mid_pass(arr[0], arr[1]);
					return `${arr[1].f}:${v1}:${v2}:${nested}`;
				}
				run();
			)", "");
		});

		// Throwing between args, inside callee, out-of-bounds arg 1, and try/catch inside loop (balanced counts)
		test("element_ref_throws_and_unwinding", [this]() {
			check_registers("take_pair", R"(
				class E { int f = 0; int g = 0; E(int a, int b) { f = a; g = b; } }
				int boom(int k) { if (k % 2 == 0) { throw "boom"; } return k; }
				int take_pair(const E& a, const E& b) {
					if (a.f + b.f == 5) { throw "inside"; }
					return a.f + b.g;
				}
				int take_mix(const E& a, int x) { return a.f + x; }
				string run() {
					array<E> data = [E(1, 2), E(4, 5), E(6, 7)];
					int caught_between = 0;
					int caught_inside = 0;
					int caught_oob = 0;
					int ok_sum = 0;
					for (int i = 0; i < 30; i++) {
						try {
							ok_sum += take_mix(data[i % 3], boom(i));
						} catch (e) {
							caught_between++;
						}
						try {
							ok_sum += take_pair(data[i % 2], data[(i + 1) % 2]);
						} catch (e) {
							caught_inside++;
						}
						try {
							ok_sum += take_pair(data[0], data[99]);
						} catch (e) {
							caught_oob++;
						}
					}
					data.push(E(8, 9));
					return `${ok_sum}:${caught_between}:${caught_inside}:${caught_oob}:${data.size()}:${data[3].f}`;
				}
				run();
			)", "");
		});

		// Coroutine yielding while holding / between element-place evaluations, plus abandoned suspended coroutine
		test("element_ref_coroutine_yield", [this]() {
			check_registers("drive_yield", R"(
				class E { int f = 0; int g = 0; E(int a, int b) { f = a; g = b; } }
				array<E> data;
				int sum2(const E& a, int y) { return a.f + y; }
				coroutine int gen() {
					const E& r = data[0];
					yield sum2(data[0], 5);
					yield sum2(data[1], r.f);
				}
				int drive_yield() {
					int total = 0;
					for (int k = 0; k < 3; k++) { total += sum2(data[k], k); }
					return total;
				}
				string run() {
					data = [E(10, 1), E(20, 2), E(30, 3)];
					auto c1 = gen();
					int y1 = 0;
					int y2 = 0;
					c1.advance(y1);
					data[0].f = 100;
					data.push(E(40, 4));
					c1.advance(y2);
					auto c2 = gen();
					int z1 = 0;
					c2.advance(z1);
					return `${y1}:${y2}:${z1}:${drive_yield()}`;
				}
				run();
			)", "");
		});

		// Inline demotion mid-call, Base& binding to Derived element, boxed class array (Event-like), wrong-type refusal, and mixed element + local places
		test("element_ref_demotion_and_inheritance", [this]() {
			check_registers("work", R"(
				class Base { int f = 0; Base(int a) { f = a; } }
				class Sub : Base { int h = 0; Sub(int a, int b) : super(a) { h = b; } }
				class Other { int z = 0; Other(int a) { z = a; } }
				class BoxedEv { int time = 0; int seq = 0; string label = ""; BoxedEv(int t, int s, string l) { time = t; seq = s; label = l; } }
				array<Base> bases;
				int read_base_and_demote(const Base& a, const Base& b) {
					int pre = a.f + b.f;
					bases.push(Sub(9, 99)); // demotes inline array<Base> to boxed objs!
					return pre * 100 + a.f + b.f + bases[bases.size() - 1].f;
				}
				int read_sub_as_base(const Base& a, const Base& b) { return a.f + b.f; }
				bool later_ev(const BoxedEv& a, const BoxedEv& b) { return a.time > b.time || (a.time == b.time && a.seq > b.seq); }
				int need_other(const Other& o) { return o.z; }
				string try_wrong(var subs) {
					try { return `bad:${need_other(subs[0])}`; } catch (e) { return `refused:${e}`; }
				}
				string work() {
					bases = [Base(1), Base(2)];
					int r1 = read_base_and_demote(bases[0], bases[1]);
					int r2 = read_base_and_demote(bases[0], bases[1]); // already demoted
					array<Sub> subs = [Sub(10, 1), Sub(20, 2)];
					Sub local_s = Sub(30, 3);
					int r3 = read_sub_as_base(subs[0], subs[1]);
					int r4 = read_sub_as_base(subs[1], local_s);
					array<BoxedEv> q = [BoxedEv(10, 1, "a"), BoxedEv(5, 2, "b"), BoxedEv(5, 1, "c")];
					BoxedEv probe = BoxedEv(5, 1, "p");
					int wins = 0;
					for (int i = 0; i < q.size(); i++) { if (later_ev(q[i], probe)) { wins++; } }
					string r5 = try_wrong(subs);
					return `${r1}:${r2}:${r3}:${r4}:${wins}:${r5}`;
				}
				work();
			)", "");
		});

		// Hot heap-compare and binary-search patterns (astar before(data[i], data[parent]) & eventsim later(queue[mid], e))
		test("element_ref_heap_and_binary_search", [this]() {
			check_registers("run", R"(
				class Entry { int f = 0; int g = 0; int cell = 0; Entry(int a, int b, int c) { f = a; g = b; cell = c; } }
				class Heap {
					array<Entry> data;
					bool before(const Entry& a, const Entry& b) {
						if (a.f != b.f) { return a.f < b.f; }
						if (a.g != b.g) { return a.g > b.g; }
						return a.cell < b.cell;
					}
					void push_entry(Entry e) {
						data.push(e);
						int i = data.size() - 1;
						while (i > 0) {
							int p = (i - 1) / 2;
							if (!before(data[i], data[p])) { break; }
							Entry tmp = data[i]; data[i] = data[p]; data[p] = tmp;
							i = p;
						}
					}
					int search(const Entry& target) {
						int lo = 0; int hi = data.size();
						while (lo < hi) {
							int mid = (lo + hi) / 2;
							if (before(data[mid], target)) { lo = mid + 1; } else { hi = mid; }
						}
						return lo;
					}
				}
				string run() {
					Heap h;
					for (int i = 20; i >= 1; i--) { h.push_entry(Entry(i % 7, i % 3, i)); }
					Entry probe = Entry(3, 1, 10);
					int pos = h.search(probe);
					return `${h.data[0].f}:${h.data[0].g}:${h.data[0].cell}:${pos}:${h.data.size()}`;
				}
				run();
			)", "");
		});

		// Bound element place held across coroutine resume flip (call outside try)
		test("element_ref_coroutine_resume_flip", [this]() {
			check_registers("inner", R"(
				class P { int v = 0; P(int a) { v = a; } }
				array<P> G;
				var C;
				void fill() { G = array<P>(); G.push(P(10)); G.push(P(20)); G.push(P(30)); }
				coroutine int eraser() { G.erase(0); yield 1; G.clear(); yield 2; }
				coroutine int inserter() { G.insert(0, P(7)); yield 1; }
				void step() { int y = 0; C.advance(y); }
				int held(const P& p) { step(); return p.v; }
				int inner(int idx) { return held(G[idx]); }
				int once(int which, int idx) {
					fill();
					if (which == 0) { C = eraser(); } else { C = inserter(); }
					int r = -1;
					try { r = inner(idx); } catch (e) { r = -2; }
					return r;
				}
				string run() {
					string out = "";
					for (int k = 0; k < 8; k++) {
						out += `${k}:${once(0, 0)},${once(0, 1)},${once(1, 0)},${once(1, 2)};`;
					}
					return out;
				}
				run();
			)", "");
		});

		// Unbound element place minted on IC miss / polymorphic read must release array before scope exit
		test("element_ref_unbound_mint_destructor_timing", [this]() {
			check_registers("shape_poly", R"(
				string LOG = "";
				class In { int x = 0; }
				class D { int id = 0; array<int> hist; In inner; D(int i) { id = i; } ~D() { LOG += `~${id} `; } }
				class E : D { int extra = 1; E(int i) : D(i) { extra = i; } }
				array<D> make(int n, int base) {
					array<D> out;
					for (int i = 0; i < n; i++) {
						if (i % 2 == 0) { out.push(D(base + i)); } else { out.push(E(base + i)); }
					}
					return out;
				}
				void mark(string s) { LOG += s; }
				void shape_push(int k) {
					{ array<D> a = make(2, k * 10); LOG = ""; a[0].hist.push(1); }
					mark("s1 ");
				}
				void shape_nested_store(int k) {
					{ array<D> a = make(2, k * 10); LOG = ""; a[1].inner.x = 5; }
					mark("s2 ");
				}
				void shape_elem_of_member(int k) {
					{ array<D> a = make(2, k * 10); a[0].hist.push(4); LOG = ""; a[0].hist[0] = 3; }
					mark("s3 ");
				}
				void shape_poly(int k) {
					{ array<D> a = make(2, k * 10); LOG = ""; a[k % 2].hist.push(1); a[(k + 1) % 2].hist.push(2); }
					mark("s4 ");
				}
				void shape_size(int k) {
					int n = 0;
					{ array<D> a = make(2, k * 10); LOG = ""; n = a[0].hist.size() + a[1].hist.size(); }
					int m = n + 1;
					mark(`s6 ${m} `);
				}
				string run() {
					string out = "";
					for (int k = 1; k <= 4; k++) {
						shape_push(k); out += `push ${LOG}|`;
						shape_nested_store(k); out += `nested ${LOG}|`;
						shape_elem_of_member(k); out += `elem ${LOG}|`;
						shape_poly(k); out += `poly ${LOG}|`;
						shape_size(k); out += `size ${LOG}|`;
					}
					return out;
				}
				run();
			)", "");
		});

		// Register constructors: value, shared_ptr, frameless, enum default, literal-default, and plain aggregate (with closure & copy)
		test("ctor_value_shared_enum_and_aggregate", [this]() {
			check_registers("run", R"(
				enum Kind { Zero = 0, Num = 1, Ident = 2 }
				class Tok {
					Kind kind = Kind{};
					string text = "";
					int val = 0;
					Tok(Kind k, string t, int v) { kind = k; text = t; val = v; }
				}
				class Pt {
					int x = 0;
					int y = 0;
					Pt(int a, int b) { x = a; y = b; }
				}
				class Entry { int f = 0; int g = 0; int cell = 7; }
				class Ev { int t = 0; int seq = 0; function<int(int)> cb; }
				class Box {
					int v = 0;
					Box(int x) { v = x; }
					shared_ptr<Box> self() { return shared_from_this(); }
				}
				string mk(int n) { return `s${n}`; }
				string run() {
					int sum = 0;
					string last = "";
					for (int i = 0; i < 12; i++) {
						Kind dk = Kind{};
						Tok t1 = Tok(Kind::Num, mk(i), i * 3);
						Tok t2 = Tok(dk, "lit", i);
						Pt p = Pt(i, i + 1);
						Entry e1 = Entry{i * 2, i, i + 5};
						Entry e2 = Entry{i}; // partial aggregate: cell stays 7
						Entry e3 = Entry(e1); // copy construction of aggregate
						e3.f += 100;
						Entry e0 = Entry{}; // literal-default
						int captured = i;
						Ev ev = Ev{i, i + 10, [captured](int x) -> int { return x + captured; }};
						shared_ptr<Box> b = shared_ptr<Box>(i + 1);
						shared_ptr<Box> b2 = b.self();
						b2.v += 10;
						sum += t1.val + t2.val + p.x + p.y + e1.f + e2.cell + e3.f + e0.cell + ev.cb(2) + b.v;
						last = t1.text;
					}
					return `${sum}:${last}`;
				}
				run();
			)", "");
		});

		// Constructor inheritance (super), early return (r_ret_void), fall-off (r_halt), and discarded temporary destructors
		test("ctor_inheritance_super_and_early_return", [this]() {
			check_registers("run", R"(
				int dtor_log = 0;
				class Base {
					int a = 1;
					int during = 0;
					int tag() { return 10; }
					Base(int x) { a = x; during = tag(); }
					~Base() { dtor_log += a; }
				}
				class Sub : Base {
					int b = 2;
					int tag() override { return 20; }
					Sub(int x, int y) : super(x) {
						if (y < 0) { b = -1; return; }
						b = y;
					}
				}
				class Early {
					int v = 5;
					Early(int x) {
						if (x == 0) { return; }
						v = x * 2;
					}
					~Early() { dtor_log += v * 100; }
				}
				string run() {
					int sum = 0;
					for (int i = 0; i < 8; i++) {
						shared_ptr<Sub> s = shared_ptr<Sub>(i + 1, i % 2 == 0 ? i : -1);
						sum += s.a + s.b + s.during + s.tag();
						Early e = Early(i % 3);
						sum += e.v;
						Early(i + 1); // discarded statement ctor: destructor runs immediately
					}
					return `${sum}:${dtor_log}`;
				}
				run();
			)", "");
		});

		// Throwing mid-constructor, partial base destruction, throwing in args after probe, and throwing in discarded temp dtor
		test("ctor_throws_and_unwinding", [this]() {
			check_registers("run", R"(
				int base_dtors = 0;
				int sub_dtors = 0;
				int boom_dtors = 0;
				class B {
					int x = 0;
					B(int v) { x = v; }
					~B() { base_dtors += x; }
				}
				class D : B {
					int y = 0;
					D(int v, bool fail) : super(v) {
						if (fail) { throw "d_fail"; }
						y = v * 10;
					}
					~D() { sub_dtors += y; }
				}
				class Bomb {
					int k = 0;
					Bomb(int v) { k = v; }
					~Bomb() { boom_dtors += k; if (k % 2 == 1) { throw "dtor_boom"; } }
				}
				int bad_arg(int i) { if (i % 2 == 0) { throw "arg_fail"; } return i; }
				string run() {
					int caught_d = 0;
					int caught_arg = 0;
					int caught_dtor = 0;
					int ok = 0;
					for (int i = 1; i <= 10; i++) {
						try {
							D d = D(i, i % 2 == 0);
							ok += d.y;
						} catch (e) {
							caught_d++;
						}
						try {
							D d2 = D(bad_arg(i), false);
							ok += d2.x;
						} catch (e) {
							caught_arg++;
						}
						try {
							Bomb(i);
						} catch (e) {
							caught_dtor++;
						}
					}
					return `${ok}:${caught_d}:${caught_arg}:${caught_dtor}:${base_dtors}:${sub_dtors}:${boom_dtors}`;
				}
				run();
			)", "");
		});

		// Overloaded ctors (same & different arity), copy-ctor 1-object-arg rule, private/abstract refusal, and T& ctor params with element places
		test("ctor_overloads_copy_private_and_abstract", [this]() {
			check_registers("run", R"(
				class Ov {
					int n = 0;
					string s = "";
					Ov(int a) { n = a; s = "int"; }
					Ov(string b) { n = b.size(); s = b; }
					Ov(int a, int b) { n = a + b; s = "two"; }
				}
				class One {
					int v = 0;
					One(var x) { v = x; }
				}
				class Secret {
					int v = 1;
				private:
					Secret(int x) { v = x; }
				}
				class Abs {
					int f() = 0;
				}
				class Item { int v = 0; Item(int x) { v = x; } }
				class Mutator {
					int took = 0;
					Mutator(Item& it) { it.v += 5; took = it.v; }
				}
				string run() {
					int sum = 0;
					for (int i = 0; i < 6; i++) {
						var a = i % 2 == 0 ? i : "abcd";
						Ov o1 = Ov(a);
						Ov o2 = Ov(i, 10);
						One x1 = One(i);
						One x2 = One(x1); // single object arg: copy ctor, NOT One(var)
						x2.v += 100;
						sum += o1.n + o2.n + x1.v + x2.v;
					}
					array<Item> arr = [Item(1), Item(2)];
					Mutator m = Mutator(arr[1]);
					int priv_err = 0;
					var sec_maker = Secret;
					try { var sc = sec_maker(5); } catch (e) { priv_err = 1; }
					int abs_err = 0;
					var abs_maker = Abs;
					try { var ab = abs_maker(); } catch (e) { abs_err = 1; }
					return `${sum}:${m.took}:${arr[1].v}:${priv_err}:${abs_err}`;
				}
				run();
			)", "");
		});

		// Class redefinition / becoming abstract invalidates cached register constructors
		test("ctor_hot_reload_and_redefinition", [this]() {
			auto run_seq = [](backend_type bt, bool regvm) -> std::string {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (regvm) { in_registers(*eng); }
				eng->execute(R"(
					class Box { int v = 0; Box(int x) { v = x + 1; } }
					class Agg { int a = 0; int b = 0; }
					int make_both(int x) {
						Box b = Box(x);
						Agg g = Agg{x, x + 2};
						return b.v + g.a + g.b;
					}
				)");
				std::string out;
				out += std::to_string(eng->execute("make_both(10);").as_int()) + ":";
				out += std::to_string(eng->execute("make_both(10);").as_int()) + ":";
				// Redefine Box constructor and Agg field layout
				eng->execute(R"(
					class Box { int v = 0; Box(int x) { v = x * 10; } }
					class Agg { int a = 0; int b = 0; int c = 5; }
				)");
				out += std::to_string(eng->execute("make_both(10);").as_int()) + ":";
				// Make Box abstract
				eng->execute(R"(
					class Box { int v = 0; Box(int x) { v = x; } int pure_fn() = 0; }
				)");
				try {
					(void)eng->execute("make_both(10);");
					out += "unexpected_ok";
				} catch (const std::exception&) {
					out += "abstract_rejected";
				}
				return out;
			};
			const std::string interp_res = run_seq(backend_type::interpreter, false);
			const std::string vm_res = run_seq(backend_type::vm, false);
			const std::string reg_res = run_seq(backend_type::vm, true);
			check_eq(interp_res, vm_res);
			check_eq(interp_res, reg_res);
		});

		// Indirect calls (r_call_val): map of lambdas, converted closures, T& params, throws, non-callable, functor operator()
		test("call_val_indirect_map_and_closures", [this]() {
			check_registers("run", R"(
				class Acc {
					int base = 10;
					int operator()(int x) { base += x; return base; }
				}
				class Box { int v = 0; Box(int x) { v = x; } }
				string run() {
					map<string, function<int(array<int>)>> ops;
					ops["add"] = [](array<int> a) -> int { return a[0] + a[1]; };
					ops["mul"] = [](array<int> a) -> int { return a[0] * a[1]; };
					ops["boom"] = [](array<int> a) -> int { throw `err_${a[0]}`; };
					int acc_sum = 0;
					int captured_hits = 0;
					function<int(int)> bump = [&acc_sum, &captured_hits](int d) -> int {
						captured_hits++;
						acc_sum += d;
						return acc_sum;
					};
					function<void(Box&)> inc_box = [](Box& b) { b.v += 7; };
					array<Box> boxes = [Box(1), Box(2)];
					Acc ftor;
					int sum = 0;
					int caught = 0;
					for (int i = 0; i < 8; i++) {
						array<int> a = [i + 1, i + 2];
						string k = i % 2 == 0 ? "add" : "mul";
						sum += ops[k](a);
						sum += bump(i);
						inc_box(boxes[i % 2]);
						sum += ftor(i);
						if (i == 3) {
							try { ops["boom"](a); } catch (e) { caught++; }
						}
					}
					int bad = 0;
					var not_fn = 42;
					try { not_fn(1); } catch (e) { bad = 1; }
					return `${sum}:${acc_sum}:${captured_hits}:${boxes[0].v}:${boxes[1].v}:${caught}:${bad}`;
				}
				run();
			)", "");
		});

		// Callable-field method calls (r_call_method rt.kind == 5): e.action() with lambdas, [&], [this], temp dtor timing, swap, error
		test("call_method_callable_field_and_dtor_order", [this]() {
			check_registers("run", R"(
				string LOG = "";
				class Ev {
					int tag = 0;
					function<int(int)> action;
				}
				class TempHolder {
					int id = 0;
					function<void()> cb;
					TempHolder(int i, function<void()> f) { id = i; cb = f; }
					~TempHolder() { LOG += `~${id} `; }
				}
				class Worker {
					int total = 0;
					void add(int v) { total += v; }
					function<int(int)> make_cb(int scale) {
						return [this, scale](int x) -> int {
							add(x * scale);
							return total;
						};
					}
				}
				TempHolder make_temp(int id) {
					return TempHolder(id, [id]() { LOG += `run${id} `; });
				}
				string run() {
					Worker w;
					int ref_acc = 0;
					array<Ev> q;
					for (int i = 1; i <= 6; i++) {
						if (i % 3 == 0) {
							q.push(Ev{i, [&ref_acc, i](int x) -> int { ref_acc += x + i; return ref_acc; }});
						} else if (i % 3 == 1) {
							q.push(Ev{i, w.make_cb(i)});
						} else {
							q.push(Ev{i, [](int x) -> int { return x * 5; }});
						}
					}
					int sum = 0;
					for (int i = 0; i < q.size(); i++) {
						Ev e = q[i];
						sum += e.action(i + 1);
					}
					// Swap field at runtime and verify non-callable error
					Ev e0 = q[0];
					e0.action = [](int x) -> int { return x + 1000; };
					sum += e0.action(7);
					// Temporary receiver with destructor must destroy at exact interpreter timing
					make_temp(1).cb();
					make_temp(2).cb();
					int null_err = 0;
					Ev empty_ev;
					try { empty_ev.action(1); } catch (e) { null_err = 1; }
					return `${sum}:${w.total}:${ref_acc}:${null_err}:${LOG}`;
				}
				run();
			)", "");
		});

		// Cross-env register calls: closures calling methods and global functions (returns & throws restore closure env)
		test("cross_env_closure_method_and_free_calls", [this]() {
			check_registers("run", R"(
				int global_scale = 3;
				int free_helper(int x, bool fail) {
					if (fail) { throw "free_boom"; }
					return x * global_scale;
				}
				class Inner {
					int acc = 0;
					int bump(int x, bool fail) {
						if (fail) { throw "method_boom"; }
						acc += x;
						return acc;
					}
				}
				class Outer {
					Inner in_obj;
					int bias = 2;
					int step(int x, bool fail) {
						return in_obj.bump(x + bias, fail);
					}
				}
				string run() {
					auto out = make_shared<Outer>();
					int local_state = 10;
					int caught = 0;
					function<int(int, bool)> drive = [&local_state, &caught, out](int n, bool fail) -> int {
						local_state++;
						int r = 0;
						try {
							r += out.step(n, fail);
							r += free_helper(n, false);
						} catch (e) {
							caught++;
						}
						try {
							r += free_helper(n, fail);
						} catch (e) {
							caught++;
						}
						return r + local_state;
					};
					int sum = 0;
					for (int i = 1; i <= 10; i++) {
						sum += drive(i, i % 4 == 0);
					}
					return `${sum}:${local_state}:${out.in_obj.acc}:${caught}`;
				}
				run();
			)", "");
		});

		// r_capture_arg fast no-op on scalars vs live capture when sibling mutates
		test("capture_arg_fast_noop_and_live_capture", [this]() {
			check_registers("run", R"(
				enum Kind { A = 1, B = 2 }
				class Pair {
					Kind k = Kind::A;
					int v = 0;
					Pair(Kind kk, int vv) { k = kk; v = vv; }
				}
				int take2(int a, int b) { return a * 100 + b; }
				string run() {
					int x = 5;
					auto bump = [&x]() -> int { x += 10; return x; };
					int sum = 0;
					for (int i = 0; i < 6; i++) {
						Pair p = Pair(i % 2 == 0 ? Kind::A : Kind::B, bump());
						sum += take2(x, bump()) + p.v;
					}
					return `${sum}:${x}`;
				}
				run();
			)", "");
		});

		// Converted closures with large constant prologues (r_call_val + callable field) and register-session callback door (remove_if/filter/map/throw)
		test("converted_closure_constants_and_reg_callback_door", [this]() {
			check_registers("run", R"(
				class Critter {
					int energy = 0;
					bool alive = true;
					Critter(int e, bool a) { energy = e; alive = a; }
				}
				class Job { function<int(int)> fn; }
				string run() {
					int acc = 5;
					function<int(int)> big_const = [&acc](int x) -> int {
						acc += x + 100000;
						return acc + 200000;
					};
					Job j = Job{big_const};
					int csum = 0;
					for (int i = 0; i < 4; i++) {
						csum += big_const(i) + j.fn(i + 1);
					}
					array<Critter> critters;
					for (int i = 0; i < 12; i++) {
						critters.push(Critter(i * 10, i % 3 != 0));
					}
					critters.remove_if([](Critter c) -> bool { return !c.alive; });
					array<int> nums = [1, 2, 3, 4, 5, 6];
					auto big = array::filter(nums, [](int x) -> bool { return x * 100000 > 250000; });
					int caught = 0;
					try {
						auto ignored = array::filter(nums, [](int x) -> bool {
							if (x == 4) { throw "cb_boom"; }
							return x % 2 == 0;
						});
					} catch (e) {
						caught = 1;
					}
					int inner_caught = 0;
					auto safe = array::filter(nums, [&inner_caught](int x) -> bool {
						try {
							if (x == 3) { throw "inner"; }
							return x > 2;
						} catch (e) {
							inner_caught++;
							return false;
						}
					});
					return `${csum}:${acc}:${critters.size()}:${big.size()}:${caught}:${inner_caught}:${safe.size()}`;
				}
				run();
			)", "");
		});

		// Enum-field instance plans (default enum, E::v, E.v, enum_flags, ns::E::v), constructor op_ctor_literals skip with large constants, and enum hot reload
		test("enum_field_instance_plan_and_reload", [this]() {
			const std::string prog = R"(
				enum TokKind { number = 5, ident = 12, plus = 20 }
				enum_flags Perm { read, write, exec }
				namespace ns {
					enum Mode { off = 3, on = 9 }
				}
				class DefEnum {
					TokKind k;
					int v = 7;
				}
				class ConstEnum {
					TokKind a = TokKind::ident;
					TokKind b = TokKind.plus;
					Perm p;
					Perm q = Perm::write;
					ns::Mode m = ns::Mode::on;
				}
				class Token {
					TokKind kind;
					string text;
					int value = 0;
					Token(TokKind k, string t, int v) {
						kind = k;
						text = t;
						value = v + 100000;
					}
				}
				string run() {
					int sum = 0;
					for (int i = 0; i < 8; i++) {
						DefEnum d;
						ConstEnum c;
						Token tok = Token(TokKind::plus, "ok", i);
						sum += cast<int>(d.k) + d.v + cast<int>(c.a) + cast<int>(c.b) + cast<int>(c.p) + cast<int>(c.q) + cast<int>(c.m) + cast<int>(tok.kind) + tok.value + tok.text.size();
					}
					return `${sum}`;
				}
				run();
			)";
			check_registers("run", prog, "");

			// Pin that enum-field classes actually get a dense instance plan (fails without the fix)
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			in_registers(*eng);
			eng->execute(prog);
			for (const char* name : {"DefEnum", "ConstEnum", "Token"}) {
				auto cls = jai::detail::engine_access::get_class_definition(*eng, std::string(name));
				check_true(cls != nullptr && cls->is_script_class(), std::string("found class ") + name);
				auto sc = std::static_pointer_cast<script_class_definition>(cls);
				check_true(sc->chain_initializers_all_literal(), std::string(name) + " chain_initializers_all_literal");
				check_true(!sc->instance_plan().empty(), std::string(name) + " instance_plan non-empty");
			}

			// Enum hot-reload redefinition updates default/constant plans and invalidates removed members
			auto reload_seq = [](backend_type bt, bool regvm) -> std::string {
				auto e = make_default_engine();
				e->set_backend(bt);
				if (regvm) { in_registers(*e); }
				e->execute(R"(
					enum Kind { first = 2, second = 5 }
					class Holder {
						Kind a;
						Kind b = Kind::second;
					}
					string sample() {
						Holder h;
						return `${cast<int>(h.a)},${cast<int>(h.b)}`;
					}
				)");
				std::string out = e->execute("sample();").as_string();
				e->execute("enum Kind { first = 40, second = 90 }");
				out += "|" + e->execute("sample();").as_string();
				e->execute("enum Kind { fresh = 77, first = 40 }");
				try {
					out += "|" + e->execute("sample();").as_string();
				} catch (const std::exception&) {
					out += "|missing_err";
				}
				return out;
			};
			const std::string expected = reload_seq(backend_type::interpreter, false);
			check_eq(expected, reload_seq(backend_type::vm, false));
			check_eq(expected, reload_seq(backend_type::vm, true));
		});

		// Aggregate constructors (Entry/Event shapes) warm and stay hot across closures & scope churn, plus partial init & copy
		test("aggregate_ctor_warming_across_scopes_and_closures", [this]() {
			check_registers("run", R"(
				enum Tag { lo = 1, hi = 9 }
				class Entry {
					int f;
					int g;
					int cell;
				}
				class Event {
					int time;
					int seq;
					function<void()> action;
				}
				class Partial {
					int a;
					Tag t = Tag::hi;
					int b = 42;
				}
				class Sched {
					array<Event> q;
					int seq = 0;
					void at(int t, function<void()> fn) {
						Event e{t, seq, fn};
						seq++;
						q.push(e);
					}
				}
				string run() {
					Sched s;
					int total = 0;
					for (int i = 0; i < 10; i++) {
						Entry e{i * 3, i, i + 10};
						Entry copy_e{e};
						copy_e.f += 1;
						Partial p{i};
						int captured = i * 2 + e.f + copy_e.f + cast<int>(p.t) + p.b;
						s.at(i, [captured, &total]() { total += captured; });
					}
					for (int i = 0; i < s.q.size(); i++) {
						s.q[i].action();
					}
					return `${total}:${s.seq}:${s.q[9].time}:${s.q[9].seq}`;
				}
				run();
			)", "");
		});

		test("closure_surgical_slot_tainting", [this]() {
			const std::string src = R"(
				int run_val() {
					int t = 0;
					int scale = 3;
					for (int i = 0; i < 20; i++) {
						auto f = [scale](int y) -> int {
							int z = y + 1;
							return z * scale;
						};
						t += f(i);
					}
					return t;
				}
				int run_ref() {
					int acc = 0;
					auto bump = [&acc](int d) { acc += d; };
					for (int j = 0; j < 10; j++) {
						bump(j);
					}
					return acc;
				}
				`${run_val()}:${run_ref()}`;
			)";
			check_registers("run_val", src, "630:45");
			const std::string listing = register_listing("run_val", src);
			check_true(listing.find("CLOSURE") != std::string::npos, "run_val emits native CLOSURE: " + listing);
			check_true(listing.find("ADD_IK") != std::string::npos, "run_val keeps loop counter raw (ADD_IK): " + listing);
		});

		test("closure_inline_and_overflow_captures", [this]() {
			check_registers("run", R"(
				string run() {
					int a = 1; int b = 2; int c = 3; int d = 4; int e = 5; int f = 6;
					int total = 0;
					for (int i = 0; i < 12; i++) {
						auto c1 = [a](int x) -> int { return a + x; };
						auto c4 = [a, b, c, d](int x) -> int { return a + b + c + d + x; };
						auto c6 = [a, b, c, d, e, f](int x) -> int { return a + b + c + d + e + f + x; };
						auto mut = [a](int x) -> int { a += x; return a; };
						total += c1(i) + c4(i) + c6(i) + mut(2) + mut(3);
						auto fn = c1;
						if (i % 2 == 1) { fn = c6; }
						total += fn(i);
					}
					auto chain = [a](int x) -> int { return x + a; };
					for (int k = 0; k < 40; k++) {
						auto prev = chain;
						int step = k & 3;
						chain = [prev, step](int x) -> int { return prev(x) + step; };
					}
					int ch = chain(10);
					// Deep converted-closure chain dropped without calling (tests iterative ~script_defined_function)
					auto deep = [a](int x) -> int { return x + a; };
					for (int k = 0; k < 500; k++) {
						auto prev = deep;
						deep = [prev, k](int x) -> int { return prev(x) + k; };
					}
					return `${total}:${ch}`;
				}
				run();
			)", "");
		});

		test("this_given_to_a_reference_parameter_is_the_object", [this]() {
			check_registers("each", R"(
				string log;
				class Base {
					int ticks = 0;
					string name = "b";
					Base() {}
					Base(string n) { name = n; }
					~Base() { log += `~${name}`; }
					void poke() { ticks += 1; }
					string who() { return "Base"; }
				}
				class Derived : Base {
					int extra = 5;
					Derived(string n) : Base(n) {}
					string who() override { return "Derived"; }
				}
				void free_bump(Base& w) { w.ticks += 10; }
				void free_read(const Base& w) { log += `r${w.ticks}`; }
				int free_value(Base w) { w.ticks += 1000; return w.ticks; }
				void free_assign(Base& w, Base& from) { w = from; }
				void free_assign_host(Host& w, Host& from) { w = from; }
				string free_who(Base& w) { return w.who(); }
				void free_derived(Derived& d) { d.extra += 1; }
				class Stepper {
					int steps = 0;
					void step(Base& w) = 0;
				}
				class Fast : Stepper {
					void step(Base& w) override { w.ticks += 1; steps += 1; }
				}
				class Slow : Stepper {
					void step(Base& w) override { w.ticks += 100; steps += 1; }
				}
				class Host : Derived {
					array<shared_ptr<Stepper>> steppers;
					Fast one;
					Host(string n) : Derived(n) {}
					void bump_ref(Base& w) { w.ticks += 3; }
					void direct() { one.step(this); }
					void sibling() { bump_ref(this); }
					void free_fn() { free_bump(this); free_read(this); }
					void each() { for (auto& s : steppers) { s.step(this); } }
					void indexed() { for (int i = 0; i < steppers.size(); i++) { steppers[i].step(this); } }
					void under_if(int n) { for (auto& s : steppers) { if (s.steps < n) { s.step(this); } } }
					void by_value() { log += `v${free_value(this)}`; }
					void who_am_i() { log += free_who(this); }
					void as_derived() { free_derived(this); }
					void in_lambda() { auto f = [this]() { one.step(this); free_bump(this); }; f(); f(); }
					void assigned(Base& from) { free_assign(this, from); }
					void assigned_host(Host& from) { free_assign_host(this, from); }
					Base copy_of() { return this; }
					void into(array<Base>& xs) { xs.push(this); }
					int nested(int n) { if (n == 0) { return ticks; } free_bump(this); return nested(n - 1); }
				}
				class Ctor : Base {
					Ctor(string n) : Base(n) { free_bump(this); free_read(this); }
					~Ctor() { free_read(this); }
				}
				string run(int round) {
					Host h = Host(`h${round}`);
					h.steppers.push(make_shared<Fast>());
					h.steppers.push(make_shared<Slow>());
					h.steppers.push(make_shared<Fast>());
					for (int i = 0; i < 4; i++) { h.direct(); h.sibling(); h.free_fn(); h.each(); h.indexed(); h.under_if(6); }
					log += ` t${h.ticks} `;
					h.by_value(); h.who_am_i(); h.as_derived(); h.in_lambda();
					log += ` t${h.ticks} e${h.extra} `;
					Base other = Base("other"); other.ticks = 7;
					try { h.assigned(other); } catch (e) { log += ` E:${e} `; }
					Host twin = Host("twin"); twin.ticks = 42;
					h.assigned_host(twin);
					log += ` a${h.ticks}${h.name} `;
					{ Base c = h.copy_of(); c.ticks += 1; log += ` c${c.ticks}/${h.ticks} `; }
					{ array<Base> xs; h.into(xs); h.into(xs); xs[0].ticks = 99; log += ` x${xs.size()}/${xs[0].ticks}/${h.ticks} `; }
					log += ` n${h.nested(5)} `;
					auto sh = make_shared<Host>(`s${round}`);
					sh.steppers.push(make_shared<Slow>());
					sh.direct(); sh.sibling(); sh.free_fn(); sh.each(); sh.who_am_i();
					log += ` s${sh.ticks} `;
					{ Ctor c = Ctor(`k${round}`); log += ` k${c.ticks} `; }
					return log;
				}
				for (int round = 0; round < 3; round++) { run(round); log += "|\n"; }
				log;
			)", "");
		});

		// A coroutine rebuilt at a yield opened its tries in the stack form; its register form keeps loop constants above the slots
		test("a_coroutine_loaded_at_any_yield_runs_on_as_the_one_it_was_saved_from", [this]() {
			const std::string source = R"(
				coroutine var body(int n) {
					for (int i = 0; i < n; ++i) {
						switch (i) {
							case 0: yield "zero"; break;
							case 1: yield "one"; fallthrough;
							case 2: yield "two"; break;
							default: yield "many";
						}
						switch (i * 2 + 1) {
							case 1: { int t = i; yield `t${t}`; } break;
							case 3: yield "three"; fallthrough;
							default: yield "rest";
						}
					}
					try { yield 1; throw "boom"; } catch (e) { }
					for (int i = 0; i < 2; ++i) { try { yield 10 + i; if (i == 1) { throw "x"; } yield 20 + i; } catch (e) { } }
					try { try { yield "deep"; throw "in"; } catch (e) { throw e + "out"; } } catch (e2) { }
					int total = 0;
					for (int i = 0; i < 3; ++i) { try { total += 100; yield total + i; if (i == 2) { throw "late"; } } catch (e) { total += 7; } }
					yield total * 2;
				}
				function steps_of(h) {
					string out = "";
					while (!h.done()) { var v = h.next(); out += `${h.done() ? "=" : ""}${v},`; }
					return out;
				}
				function at_step(int k) { var h = body(4); for (int i = 0; i < k; ++i) { h.next(); } return h; }
				string all = "";
				for (int k = 0; k < 20; ++k) { all += steps_of(at_step(k)) + "/" + steps_of(from_binary(to_binary(at_step(k)))) + "|"; }
				all;
			)";
			std::string listed;
			auto answer = [&source, &listed](backend_type backend, bool registers) {   // to_binary and from_binary are the library's
				auto eng = make_default_engine();
				eng->set_backend(backend);
				if (registers) {
					in_registers(*eng);
					eng->disassembly_sink([&listed](const std::string& listing, const std::string&) { listed += listing.substr(0, listing.find('\n')) + "; "; });
				}
				jai::stdlib::register_all(eng);
				return eng->execute(source).as_string();
			};
			const std::string expected = answer(backend_type::interpreter, false);
			check_true(expected.rfind("zero,t0,one,two,three,rest,two,rest,many,rest,1,10,20,11,deep,100,201,302,614,=null,/zero,t0,", 0) == 0, "the oracle ran the sweep: " + expected.substr(0, 120));
			check_eq(expected, answer(backend_type::vm, false));
			check_eq(expected, answer(backend_type::vm, true));
			check_true(listed.find("== reg body (") != std::string::npos, "body runs in register form, of " + listed);
		});

		test("a_closure_gives_up_its_captures_last_first", [this]() {
			check_registers("run", R"(
				string log;
				class T { int id = 0; T(int a) { id = a; } ~T() { log += `~${id}`; } }
				class Holder {
					int tag = 7;
					~Holder() { log += "~H"; }
					auto make() { T a(1); T b(2); return [this, a, b]() { return tag + a.id + b.id; }; }
					auto make_wide() {
						T a(1); T b(2); T c(3); T d(4); T e(5); T f(6);
						return [this, a, b, c, d, e, f]() { return tag + a.id + b.id + c.id + d.id + e.id + f.id; };
					}
				}
				auto three() { T a(1); T b(2); T c(3); return [a, b, c]() { return a.id + b.id + c.id; }; }
				auto six() { T a(1); T b(2); T c(3); T d(4); T e(5); T f(6); return [a, b, c, d, e, f]() { return a.id + b.id + c.id + d.id + e.id + f.id; }; }
				auto nested() {
					T a(1); T b(2); T c(3); T d(4); T e(5);
					auto inner = [a, b]() { return a.id + b.id; };
					return [inner, c, d, e]() { return inner() + c.id + d.id + e.id; };
				}
				string run() {
					for (int i = 0; i < 3; i++) {
						{ auto f = three(); log += ` three=${f()} `; }
						{ auto f = six(); log += ` six=${f()} `; }
						{ auto f = nested(); log += ` nested=${f()} `; }
						{ auto h = make_shared<Holder>(); auto f = h.make(); log += ` m=${f()} `; }
						{ auto h = make_shared<Holder>(); auto f = h.make_wide(); log += ` mw=${f()} `; }
						log += "|";
					}
					return log;
				}
				run();
			)", "");
		});

		test("closure_this_converted_and_rebind", [this]() {
			check_registers("run", R"(
				class Ev {
					int t;
					function<void()> fn;
				}
				class Base {
					int count = 0;
					string tag = "B";
					array<Ev> q;
					function<int()> saved;
					int weight(int id) { return id + 1; }
					void schedule(int id, string s) {
						auto cb = [this, id, s]() {
							count += weight(id) + s.length();
							tag = s;
						};
						q.push(Ev{id, cb});
					}
					void arm_saved(int k) {
						saved = [this, k]() -> int { return count + k; };
					}
					void drain() {
						for (int i = 0; i < q.size(); i++) {
							q[i].fn();
						}
					}
				}
				class Derived : Base {
					int weight(int id) override { return id * 2 + 10; }
				}
				string run() {
					Derived d;
					for (int i = 0; i < 15; i++) {
						d.schedule(i, `s${i}`);
					}
					d.drain();
					d.arm_saved(7);
					Derived copy_d = d;
					copy_d.count = 1000;
					int r1 = d.saved();
					int r2 = copy_d.saved();
					return `${d.count}:${d.tag}:${r1}:${r2}`;
				}
				run();
			)", "");
		});

		test("callback_door_shared_ptr_and_converted_closure", [this]() {
			check_registers("run", R"(
				class Ent {
					int hp;
					bool alive;
					Ent(int h, bool a) { hp = h; alive = a; }
				}
				string run() {
					array<shared_ptr<Ent>> es;
					for (int i = 0; i < 40; i++) {
						es.push(new Ent(i * 3, (i % 3) != 0));
					}
					es.remove_if([](shared_ptr<Ent> e) -> bool { return !e.alive; });
					int cutoff = 30;
					auto big = array::filter(es, [cutoff](shared_ptr<Ent> e) -> bool { return e.hp >= cutoff; });
					int bonus = 5;
					auto scores = array::map(big, [bonus](shared_ptr<Ent> e) -> int { return e.hp + bonus; });
					int sum = 0;
					for (int i = 0; i < scores.size(); i++) { sum += scores[i]; }
					return `${es.size()}:${big.size()}:${sum}`;
				}
				run();
			)", "");
		});

		// What a T& call hands back for a number is a reference: where the number alone is read it lands as the number, and the caller goes on in its registers
		test("a_called_t_ref_to_a_number_leaves_no_caller_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class Place { float high = 0.0; int n = 1; }
					class Field {
						array<Place> places; array<float> numbers = [1.5, 2.5]; map<string, float> named = {"a": 0.5}; float one = 0.25; bool on = true; int calls = 0;
						Field() { places.resize(8); for (int i = 0; i < 8; ++i) { places[i].high = i * 0.5; } }
						float& high(int i) { return places[i].high; } float& listed(int i) { return numbers[i & 1]; } float& kept(int i) { float& r = places[i].high; return r; }
						float& entry(string k) { return named[k]; } float& own() { return one; } bool& lit() { return on; } int& count(int i) { calls += 1; return places[i].n; }
						float all() {
							float s = 0.0;
							for (int i = 0; i < 200; ++i) {
								s += high(i & 7); s = s + listed(i) * 2.0 - kept(i & 7); if (lit()) { s += own(); } if (count(i & 7) == 1) { s += entry("a"); }
								float x = high(i & 7); int n = count(i & 7); s += x * n; high(i & 7) += 0.5; count(i & 7) = 1;
							}
							return s;
						}
					}
					float& outside(Field& f, int i) { return f.places[i].high; }
					function sum(Field& f) -> float { float s = 0.0; for (int i = 0; i < 200; ++i) { s += outside(f, i & 7) + f.high(i & 7) + f.kept(i & 7); } return s; }
					Field f = Field();
					to_string(f.all()) + " " + to_string(sum(f)) + " " + to_string(f.calls);)"});
			check_eq(0ull, exits, "no caller left its registers over what a call returned");
		});

		// A getter read by value where its call stood, reloaded: another element, another field's type, a result by value, then the first body again
		test("a_t_ref_getter_read_by_value_follows_its_reload", [this]() {
			const std::string head = "class Town { array<Place> places = [Place(), Place()]; array<float> f = [3.5, 4.5]; float one = 2.5; float two = 5.0; ";
			const std::string drive = R"(function drive() -> string { float s = 0.0; for (int i = 0; i < 100; ++i) { s += t.place(0).high + t.own() + t.real(0) + t.at(0.5).high; } return to_string(s); } drive();)";
			const std::string first = "Place& place(int i) { return places[i]; } Place& at(float x) { return place(cast<int>(x)); } float& own() { return one; } float& real(int i) { return f[i]; } }";
			kind_exits_over({
				"class Place { float high = 1.5; int n = 2; } " + head + first + " Town t = Town(); t.places[1].high = 9.0; " + drive,
				head + "Place& place(int i) { return places[i + 1]; } Place& at(float x) { return place(cast<int>(x)); } float& own() { return two; } float& real(int i) { return f[i + 1]; } } drive();",
				head + "Place& place(int i) { return places[i + 5]; } Place& at(float x) { return place(cast<int>(x)); } float& own() { return two; } float& real(int i) { return f[i]; } } drive();",
				head + "Place place(int i) { return places[i]; } Place at(float x) { return places[1]; } float own() { return 9.0; } float real(int i) { return f[i] * 2.0; } } drive();",
				"class Place { int high = 4; int n = 2; } " + head + first + " t = Town(); drive();",
				"class Place { string high = \"s\"; int n = 2; } t = Town(); drive();",
				"class Place { float high = 1.5; int n = 2; } t = Town(); drive();"});
		});

		// Every kind of number behind a T& return, read by value (arithmetic, a condition, a declaration, an argument) and as a place (a store, a T&, an alias)
		test("a_t_ref_to_a_number_gives_what_its_taker_asks_for", [this]() {
			kind_exits_over({R"JAI(
				enum Mode { off, slow, fast }
				class Row {
					public:
					array<float> f = [0.5, 1.5, 2.5]; array<int> n = [1, 2, 3]; array<bool> b = [true, false, true]; array<char> c = ['a', 'b', 'c']; array<Mode> m = [Mode::off, Mode::slow, Mode::fast]; array<var> v = [1, 2.5, "s"];
					map<string, float> named = {"a": 1.25}; float one = 0.25; int count = 0;
					float& real(int i) { return f[i]; } float& shown(int i) { return f[i]; } int& whole(int i) { return n[i]; } bool& bit(int i) { return b[i]; } char& mark(int i) { return c[i]; } Mode& mode(int i) { return m[i]; } var& any(int i) { return v[i]; }
					float& entry(string k) { return named[k]; } float& own() { return one; } float& picked(int i) { if (i == 0) { return one; } return f[i]; } float& armed(int i) { return i == 0 ? one : f[i]; }
					float& stepped(int i) { count += 1; f[i] += 0.5; return f[i]; } float& far(int i) { return real(i); } var& loose(int i) { return f[i]; }
				}
				float& outside(Row& r, int i) { return r.f[i]; }
				string values(Row& r, int i) {
					string s = `${r.real(i) * 2.0 + r.shown(i)} ${r.whole(i) + 1} ${-r.whole(i)} ${!r.bit(i)} ${r.bit(i) ? "y" : "n"} ${r.mark(i) == 'b'} ${r.mode(i) == Mode::slow} ${r.any(i)} ${r.entry("a") + 1.0} ${r.own() < r.real(i)} ${r.picked(i)} ${r.armed(i) + 0.0} ${outside(r, i) - 1.0} ${math::sqrt(r.far(i) + 6.0) > 2.0} ${r.loose(i) + 1.0}`;
					if (r.bit(i)) { s += "+"; } while (r.whole(i) > 90) { break; } float x = r.real(i); int k = r.whole(i); x += r.stepped(i); x *= r.far(i); float y = cast<float>(r.whole(i)) + cast<int>(r.real(i)); array<float> both = [r.real(i), r.own()]; r.f[2] = r.real(i); switch (r.whole(i)) { case 2: s += "two"; break; default: s += "-"; }
					return `${s} ${x} ${k} ${y} ${both} ${r.f} ${r.count}`;
				}
				string places(Row& r, int i) {
					r.real(i) = 4.0; r.real(i) += 0.5; ++r.whole(i); r.whole(i)--; r.own() -= 0.25; float& e = r.far(i); e += 1.0; const float& q = r.real(i); r.f[i] += 1.0; auto& w = r.whole(i); w *= 3; r.bit(i) = !r.bit(i); r.mode(i) = Mode::fast; r.mark(i) = 'z'; r.any(i) = "t"; r.entry("a") *= 2.0; r.armed(i) += 1.0; r.loose(i) = 7.5; auto copy = r.real(i); copy += 100.0; var held = r.whole(i); held += 1;
					return `${e} ${q} ${w} ${copy} ${held} ${r.f} ${r.n} ${r.b} ${r.c} ${r.m} ${r.v} ${r.named} ${r.one}`;
				}
				Row r; string out = "";
				for (int k = 0; k < 150; ++k) { int i = k % 3; if (k % 30 == 0) { r = Row(); } string a = values(r, i); string b = places(r, i); if (k > 146) { out += a + "\n" + b + "\n"; } }
				out;
			)JAI"});
		});

		// What runs behind a T& call may write the place it named: a value taken at the call stays, a reference held sees the write, as on the interpreter
		test("a_t_ref_read_by_value_is_read_when_the_call_ran", [this]() {
			kind_exits_over({R"JAI(
				class Place { public: float high = 0.0; int n = 1; int twice() { return n * 2; } }
				class Rows {
					public:
					array<float> f = [1.0, 2.0]; array<Place> p; float own = 1.0; int count = 1; Rows() { p.resize(2); }
					float& at(int i) { return f[i]; } float& mine() { return own; } Place& place(int i) { return p[i]; }
					float bump(int i) { f[i] += 1.0; own += 1.0; p[i].n += 1; p[i].high += 1.0; return 10.0; }
					int more(int i) { p.push(Place()); p[i].n += 5; return i; } int& num() { return count; } int drop() { f.clear(); return 1; }
				}
				float sum(float a, float b) { return a + b; }
				float sum_const(const float& a, float b) { return a + b; }
				float sum_ref(float& a, float b) { return a + b; }
				string once(Rows& r, int i) {
					float x = 0.0; float y = r.at(i) + r.bump(i); float z = r.bump(i) + r.at(i); float u = sum(r.at(i), r.bump(i)); float v = sum_const(r.at(i), r.bump(i)); float w = sum_ref(r.at(i), r.bump(i));
					x += r.at(i) * r.bump(i); x = x + r.mine() - r.bump(i) + r.mine(); float a = r.place(i).high + r.bump(i) + r.place(i).high; float b = r.place(i).n + r.place(r.more(i)).n + r.place(i).twice(); bool c = r.at(i) == r.at(i) + r.bump(i) - 10.0; float d = r.at(i) + (r.bump(i) > 5.0 ? r.at(i) : r.mine());
					array<float> e = [r.at(i), r.bump(i), r.at(i)]; r.at(i) += r.bump(i) + r.at(i); float g = r.at(cast<int>(r.bump(i)) - 10 + i); int h = r.num() + (r.num() += 7) + r.num(); Rows gone; float j = gone.at(1) + gone.drop();
					return `${x} ${y} ${z} ${u} ${v} ${w} ${a} ${b} ${c} ${d} ${e} ${g} ${h} ${j} ${gone.f.size()} ${r.f} ${r.own} ${r.p.size()} ${r.p[i].n}`;
				}
				string out = ""; Rows r; for (int k = 0; k < 120; ++k) { if (k % 8 == 0) { r = Rows(); } string s = once(r, k % 2); if (k > 117) { out += s + "\n"; } }
				out;
			)JAI"});
		});

		// An object, a handle or a var behind a T& return: a member, a method and an operator copy none, `T x = at(i)` copies once, and an override is found by the receiver's class
		test("a_t_ref_to_an_object_read_by_value_copies_nothing", [this]() {
			kind_exits_over({R"JAI(
				int copies = 0; string ends = "";
				class Ink { public: float r = 0.5; float g = 0.25; }
				class Place { public: float high = 0.5; int n = 0; Ink light; array<int> kids = [1, 2]; string name = "p"; Place() {} Place(const Place& o) { high = o.high; n = o.n; kids = o.kids; name = o.name; ++copies; }
					float top() { return high + 1.0; } void raise(float by) { high += by; } bool operator==(const Place& o) { return n == o.n; } string label() { return `${name}${n}`; } }
				class Tower : Place { public: int more = 100; float top() override { return high + 50.0; } string label() override { return `tower ${n}`; } }
				class Plain { public: int n = 1; float x = 0.5; int twice() { return n * 2; } }
				class Ring { public: array<Plain> plains; Ring() { plains.resize(3); } }
				class Town {
					public:
					array<Place> places; array<Plain> plains; array<Ring> rings; array<shared_ptr<Place>> held; array<var> loose;
					Town() { places.resize(3); plains.resize(3); rings.resize(2); for (int i = 0; i < 3; ++i) { places[i].n = i; plains[i].n = i; held.push(make_shared<Place>()); held[i].n = i + 10; loose.push(i == 0 ? make_shared<Place>() : make_shared<Tower>()); for (int k = 0; k < 2; ++k) { rings[k].plains[i].n = k * 10 + i; } } }
					Place& place(int i) { return places[i]; } Place& seen(int i) { return places[i]; } Plain& plain(int i) { return plains[i]; } Plain& out(int k, int i) { return rings[k].plains[i]; } shared_ptr<Place>& handle(int i) { return held[i]; } var& any(int i) { return loose[i]; }
					Place& at(float x) { return place(cast<int>(x)); } Place& far(float x) { return at(x + 0.25); } Plain& plain_at(float x) { return plain(cast<int>(x)); } Place& either(int i) { if (i == 1) { return places[0]; } return place(i); }
					float own_reads(int i) { return place(i).high + at(0.5 + i).top() + plain(i).x + plain_at(i + 0.5).twice(); } void own_writes(int i) { place(i).high += 0.5; at(0.5 + i).n += 3; at(0.5 + i).n -= 3; plain(i).x += 0.25; plain_at(0.5 + i).n += 1; plain_at(0.5 + i).n -= 1; }
				}
				class Mirror : Town { public: Place& place(int i) override { return places[2 - i]; } Plain& plain(int i) override { return plains[2 - i]; } }
				Place& outside(Town& t, int i) { return t.places[i]; }
				string reads(Town& t, int i) { return `${t.place(i).high} ${t.place(i).n} ${t.place(i).light.g} ${t.place(i).kids.size()} ${t.place(i).kids[1]} ${t.place(i).name} ${t.place(i).top()} ${t.place(i).label()} ${t.seen(i).n} ${t.at(0.5 + i).n} ${t.far(0.5 + i).top()} ${t.either(i).n} ${t.plain(i).n} ${t.plain(i).twice()} ${t.plain_at(i + 0.5).x} ${t.out(1, i).n} ${t.out(0, i).twice()} ${t.handle(i).n} ${t.handle(i).label()} ${t.any(i).label()} ${outside(t, i).n} ${outside(t, i).top()} ${t.own_reads(i)}`; }
				string uses(Town& t, int i) {
					int before = copies; t.place(i).high += 1.0; t.at(0.5 + i).raise(1.0); t.place(i).light.r = 0.75; t.place(i).kids[0] += 1; t.plain(i).x *= 2.0; t.plain_at(0.5 + i).x -= 0.5; t.handle(i).n += 1; t.any(i).n += 1; t.own_writes(i); int none = copies - before;
					Place p = t.place(i); p.n = 50; Place q = t.at(0.25 + i); int two = copies - before; bool same = t.place(i) == t.at(0.5 + i); bool other = t.place(0) == t.place(1); const Place& c = t.far(0.5 + i); Place& w = t.either(i); w.high += 2.0; Plain k = t.plain(i); k.n = 70; t.place(i).kids.push(3); t.place(i).kids.pop();
					return `${none} ${two} ${copies - before} ${same} ${other} ${c.high} ${w.high} ${p.n} ${q.n} ${k.n} ${t.places[i].n} ${t.places[2 - i].high} ${t.plains[i].x} ${t.places[i].kids}`;
				}
				string out = "";
				for (int pass = 0; pass < 3; ++pass) { Town t; Mirror m; if (pass > 0) { t.places[1] = Tower(); m.places[2] = Tower(); } if (pass > 1) { t.places.push(Place()); } for (int k = 0; k < 90; ++k) { int i = k % 3; string s = reads(t, i) + "\n" + reads(m, i) + "\n" + uses(t, i) + "\n" + uses(m, i) + "\n"; if (k > 86) { out += s; } } }
				out;
			)JAI"});
		});

		// The index out of range, the null handle, the element gone behind the call or under a reference held
		test("a_t_ref_to_an_element_raises_as_its_call_does", [this]() {
			kind_exits_over({R"JAI(
				class Place { public: float high = 0.5; int n = 1; float top() { return high + 1.0; } }
				class Town {
					public:
					array<Place> places; array<float> f = [1.0, 2.0]; array<shared_ptr<Place>> held; Town() { places.resize(2); held.push(make_shared<Place>()); held.push(make_shared<Place>()); }
					Place& place(int i) { return places[i]; } float& real(int i) { return f[i]; } Place& at(float x) { return place(cast<int>(x)); } shared_ptr<Place>& handle(int i) { return held[i]; }
					int grow(int i) { places.push(Place()); places[i].n += 5; return i; } int shrink(int i) { places.pop(); return i; } int empty(int i) { places.clear(); return i; }
				}
				float work(Town& t, int k, int i) {
					switch (k) { case 0: return t.place(i).high; case 1: return t.place(i).top(); case 2: return t.real(i) * 2.0; case 3: return t.at(0.5 + i).high; case 4: return t.at(0.5 + i).top(); case 5: return t.handle(i).high; case 6: return t.handle(i).top();
						case 7: return t.place(i).n + t.grow(i) + t.place(i).n; case 8: return t.place(t.grow(i)).n; case 9: { Place& p = t.at(0.5 + i); return p.n; } case 10: t.place(i).high = 3.0; return t.places[i].high; case 11: t.real(i) += 1.0; return t.f[i]; default: return 0.0; }
				}
				string said(function<float()> f) { try { return to_string(f()); } catch (e) { return to_string(e); } }
				Town t; float s = 0.0; for (int n = 0; n < 1200; ++n) { s += work(t, n % 12, n & 1); if (t.places.size() > 20) { t.places.resize(2); } }
				string out = `${s} ${t.places.size()} ${t.places[0].n}\n`;
				for (int k = 0; k < 12; ++k) { for (int i : [77, -1]) { out += said([&]() { return work(t, k, i); }) + "\n"; } }
				t.held[1] = nullptr; out += said([&]() { return work(t, 5, 1); }) + "\n" + said([&]() { return work(t, 6, 1); }) + "\n";
				out += said([&]() { t.places.resize(1); return t.place(t.shrink(0)).high; }) + "\n" + said([&]() { t.places.resize(2); return t.place(1).n + t.empty(0) + t.place(1).n; }) + "\n" + said([&]() { t.places.resize(2); Place& p = t.at(1.5); t.places.pop(); return p.high; }) + "\n" + said([&]() { t.places.resize(2); Place& p = t.at(1.5); t.grow(0); p.high = 9.0; return t.places[1].high; });
				out;
			)JAI"});
		});

		// The method of an element reached by a T& return grows, clears or replaces the array it stands in
		test("a_method_called_on_a_t_ref_keeps_its_element", [this]() {
			kind_exits_over({R"JAI(
				string log = "";
				class Cell { public: int n = 0; Cell() {} Cell(int v) { n = v; } ~Cell() { if (n > 900) { log += `~${n} `; } } int size() { return n; }
					int spawn(array<Cell>& all) { all.push(Cell(n + 1)); all.push(Cell(n + 2)); n += 1; return n; } int spread(array<Cell>& all) { for (int i = 0; i < 40; ++i) { all.push(Cell(i)); } n += 1; return n; } int wipe(array<Cell>& all) { int k = n; all.clear(); return k; } int swap_out(array<Cell>& all, int i) { all[i] = Cell(5); n += 1; return n; } }
				class Big : Cell { public: int pad = 0; Big(int v) : Cell(v) {} int size() override { return n + 1000; } }
				class Grid { public: array<Cell> cells; Grid() { for (int i = 0; i < 4; ++i) { cells.push(Cell(i)); } } Cell& cell(int i) { return cells[i]; } Cell& at(float x) { return cell(cast<int>(x)); } }
				string go(bool boxed, int k) {
					Grid g; if (boxed) { g.cells[1] = Big(7); } int a = g.cell(1).spawn(g.cells); int b = g.at(1.5).spread(g.cells); int c = g.cell(1).size(); int d = g.at(2.5).swap_out(g.cells, 2); int e = g.cells[1].n; int f = g.cells[2].n; int count = g.cells.size(); g.cells[3].n = 901; int h = g.cell(3).wipe(g.cells); return `${a} ${b} ${c} ${d} ${e} ${f} ${count} ${h} ${g.cells.size()}`;
				}
				string out = ""; for (int k = 0; k < 90; ++k) { log = ""; string s = go(k % 2 == 0, k); if (k > 87) { out += `${s} ${log}\n`; } }
				out;
			)JAI"});
		});

		// A T& return inside a parallel_for, over an object of the lane and over one the region captures
		test("a_t_ref_return_in_a_parallel_region_reads_in_place", [this]() {
			kind_exits_over({R"JAI(
				class Place { public: float high = 0.5; int n = 1; float top() { return high + 1.0; } }
				class Town { public: array<Place> places; array<float> f = [1.0, 2.0, 3.0]; float one = 0.5; Town() { places.resize(3); for (int i = 0; i < 3; ++i) { places[i].n = i; } } Place& place(int i) { return places[i]; } float& real(int i) { return f[i]; } float& own() { return one; } Place& at(float x) { return place(cast<int>(x)); } }
				float work(int i) { Town t; float s = 0.0; for (int k = 0; k < 70; ++k) { int j = (i + k) % 3; t.real(j) += 0.5; t.at(0.5 + j).high += 1.0; s += t.real(j) * 2.0 + t.place(j).high + t.at(0.5 + j).top() + t.place(j).n + t.own(); } return s; }
				array<float> out; out.resize(96); for (int turn = 0; turn < 3; ++turn) { parallel_for (int i = 0; i < 96; ++i) { out[i] += work(i); } }
				Town shared; float seen(int i) { float s = 0.0; for (int k = 0; k < 70; ++k) { int j = (i + k) % 3; s += shared.real(j) + shared.place(j).high + shared.at(0.5 + j).top() + shared.places[j].n + shared.own(); } return s; }
				array<float> also; also.resize(96); for (int turn = 0; turn < 3; ++turn) { parallel_for (int i = 0; i < 96; ++i) { also[i] += seen(i); float s = 0.0; for (int k = 0; k < 70; ++k) { int j = (i + k) % 3; s += shared.real(j) * shared.place(j).high; } also[i] += s; } }
				float all = 0.0; for (float x : also) { all += x; } for (float x : out) { all += x; } bool same = true; for (int i = 0; i < 96; ++i) { same = same && out[i] == work(i) * 3.0; }
				`${all} ${same}`
			)JAI"});
		});

		// A read whose word names the kind the checker predicts leaves the register form where it finds another: the activation goes on in the
		// general form with the interpreter's answer, and nothing is raised for the prediction. Each step runs in one engine, so the code of
		// an earlier step meets what a later one declared
		test("a_field_read_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class C { int v = 5; float w = 1.5; bool ok = true; array<int> xs = [4, 5]; }
					C c = C();
					function show(C x) -> string {
						var a = x.v; int k = 7; string t = "";
						if (x.ok) { t = "T"; }
						return to_string(x.v) + "," + to_string(a) + "," + to_string(x.w) + "," + to_string(k) + to_string(x.xs[1]) + t;
					}
					show(c);)",
				R"(class C { string v = "s"; float w = 2.5; bool ok = false; array<float> xs = [0.5, 1.5]; } show(c) + " " + show(C());)",
				R"(class C { float v = 9.5; int w = 4; bool ok = true; array<bool> xs = [true, false]; } show(c) + " " + show(C());)",
				R"(class C { int v = 6; float w = 0.5; bool ok = true; array<int> xs = [1, 2]; } show(c) + " " + show(C());)"});
			check_true(exits > 0, "the reads of the retyped fields left the register form");
		});

		test("a_bare_field_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class B { int bv = 1; float fw = 0.5; bool on = true; array<int> xs = [4, 5]; int at = 1; }
					class D : B {
						int dv = 2;
						string show() {
							var t = bv; string u = "";
							if (on) { u = "T"; }
							int n = 0;
							for (int i = 0; i < dv; i++) { n += i; }
							return to_string(bv) + ":" + to_string(t) + ":" + to_string(fw) + ":" + to_string(dv + n) + ":" + to_string(xs[at]) + ":" + to_string(xs[0]) + u;
						}
					}
					D d = D();
					d.show();)",
				R"(class B { string bv = "s"; int fw = 3; bool on = false; array<float> xs = [0.5, 1.5]; int at = 0; } d.show() + " " + D().show();)",
				R"(class B { float bv = 2.5; float fw = 3.5; bool on = true; array<int> xs = [7, 8]; float at = 1.0; } var r = ""; try { r = d.show(); } catch (e) { r = to_string(e); } r;)",
				R"(class B { int bv = 3; float fw = 0.25; bool on = true; array<int> xs = [9, 10]; int at = 1; } d.show() + " " + D().show();)"});
			check_true(exits > 0, "the reads of the base's retyped fields left the register form");
		});

		// A reload declares the names a live frame reads with other types: its reads after that meet another kind
		test("a_name_retyped_under_a_live_frame_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(string M = "live.jai"; int turns = 0; void again() { if (turns++ == 0) { replace_file(M, "retyped.jai"); import(M); } } import(M); read(1) + " " + read(2);)"},
				{{"live.jai", R"(int g = 1; float h = 2.5; bool on = true; char sep = ';';
					function tail() -> string { return to_string(g) + to_string(h) + to_string(on); }
					function count(string s) -> int { int n = 0; for (int i = 0; i < s.size(); i++) { if (s[i] == sep) { n++; } if (',' == s[i]) { n += 10; } } return n; }
					function read(int n) -> string {
						string out = ""; int k = n * 2; var a = g;
						if (on) { out += "T"; }
						if (sep == ';') { out += "S"; }
						out += to_string(a + k) + "," + to_string(h) + ";";
						again();
						var b = g; var t = on;
						if (sep == ',') { out += "C"; }
						if ('a' < sep) { out += "L"; }
						out += to_string(k) + to_string(b) + "," + to_string(h) + to_string(t) + ";";
						return out + tail() + to_string(count("a;b,c;"));
					})"},
				 {"retyped.jai", R"(string g = "seven"; int h = 4; string on = "yes"; string sep = ",";
					function tail() -> string { return g + on; } function count(string s) -> int { return s.size(); } function read(int n) -> string { return "new" + g; })"}});
			check_true(exits > 0, "the reads after the reload left the register form");
		});

		// A unit loaded under a live loop brings a subclass that declares the fields again with other types: the loop's own reads, the
		// operands still unwritten at them, a callee already probed and the loop head's copy at its back edge all hand over where they stand
		test("a_later_subclass_under_a_live_loop_goes_on_in_the_general_form", [this]() {
			const std::vector<std::pair<std::string, std::string>> files{
				{"later.jai", R"(class Sub : Base { string v = "sub"; float n = 3.5; bool ok = false; array<float> xs = [0.5, 1.5]; } make = [](int i) -> Base { return Sub(); };)"}};
			unsigned long long exits = kind_exits_over({
				R"(class Base { int v = 1; int n = 2; bool ok = true; array<int> xs = [4, 5]; var twice() { return n * 2; } string mark() { if (ok) { return "y"; } return "n"; } }
					var make = [](int i) -> Base { return Base(); };
					string pair(var a, var b) { return to_string(a) + to_string(b); }
					function run(int n) -> string {
						string out = ""; int k = 7;
						for (int i = 0; i < n; i++) {
							Base b = make(i);
							var x = b.v;
							out += to_string(k + i) + to_string(x) + pair(k * 1000, b.v) + pair(b.xs[1], k);
							int c = 0;
							for (int j = 0; j < b.n; j++) { c++; }
							out += to_string(c) + to_string(b.twice()) + b.mark() + ";";
							if (i == 1) { import "later.jai"; }
						}
						return out;
					}
					run(4) + " " + run(2);)"}, files);
			check_true(exits > 0, "the loop's reads of the subclass's fields left the register form");
			exits = kind_exits_over({
				R"(class Base { int v = 1; int n = 4; array<int> xs = [4, 5]; }
					var make = [](int i) -> Base { return Base(); };
					function run() -> string {
						string out = ""; Base b = make(0); int c = 0;
						for (int j = 0; j < b.n; j++) {
							c++;
							out += to_string(b.xs[j % 2]);
							if (j == 1) { import "later.jai"; b = make(1); }
						}
						return out + to_string(c);
					}
					run() + " " + run();)"}, files);
			check_true(exits > 0, "the loop head's copy at the back edge left the register form");
		});

		// A typed read written straight into a local leaves the local alone when the value is of another kind: the general store converts it or raises
		test("a_read_into_a_local_of_another_kind_leaves_the_local_to_the_store", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class C { int v = 5; bool ok = true; float w = 1.5; }
					C c = C();
					function f(C x) -> string {
						string out = ""; int a = 3; bool b = false; float w = 0.5;
						try { a = x.v; b = x.ok; w = x.w; } catch (e) { out += "E:" + to_string(e) + ";"; }
						int a2 = 0;
						try { int a3 = x.v; a2 = a3; } catch (e) { out += "E2;"; }
						return out + to_string(a) + to_string(b) + to_string(w) + to_string(a2);
					}
					function g(const C& x, shared_ptr<C> p) -> string {
						string out = ""; int a = 3; float w = 0.5; int pa = 4;
						try { a = x.v; } catch (e) { out += "E;"; }
						try { w = x.w; } catch (e) { out += "F;"; }
						try { pa = p.v; } catch (e) { out += "G;"; }
						return out + to_string(a) + to_string(w) + to_string(pa);
					}
					shared_ptr<C> p = make_shared<C>(c);
					f(c) + " " + g(c, p);)",
				R"(class C { string v = "s"; bool ok = false; float w = 2.5; } f(c) + " " + f(C()) + " " + g(c, p) + " " + g(C(), p);)",
				R"(class C { float v = 2.5; int ok = 3; string w = "w"; } f(c) + " " + f(C()) + " " + g(c, p) + " " + g(C(), p);)",
				R"(class C { int v = 8; float ok = 1.0; int w = 2; } f(c) + " " + f(C()) + " " + g(c, p) + " " + g(C(), p);)"});
			check_true(exits > 0, "the reads of the retyped fields left the register form");
		});

		// The activation that left its register form returns to a caller still in it: as a value, as a statement, into a temporary, from a
		// loop and from a coroutine that goes on yielding
		test("a_frame_that_left_its_register_form_returns_to_a_register_caller", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(int drops = 0;
					class C { int v = 5; }
					class W { var held; W(var a) { held = a; } ~W() { drops++; } string text() { return to_string(held); } }
					C c = C();
					var get(C x) { return x.v; }
					W wrap(C x) { return W(x.v); }
					coroutine var gen(C x, int n) { for (int i = 0; i < n; i++) { var seen = x.v; yield i * 10; yield seen; } }
					function use(C x) -> string {
						string out = "";
						var r = get(x);
						get(x);
						out += to_string(r) + to_string(get(x)) + wrap(x).text();
						int n = 0;
						for (int i = 0; i < 3; i++) { get(x); n += i; }
						auto h = gen(x, 2);
						for (int i = 0; i < 4; i++) { out += to_string(h.next()) + ","; }
						return out + to_string(n);
					}
					use(c) + to_string(drops);)",
				R"(class C { string v = "s"; } use(c) + " " + use(C()) + to_string(drops);)",
				R"(class C { float v = 0.5; } use(c) + " " + use(C()) + to_string(drops);)"});
			check_true(exits > 0, "the callees' reads of the retyped field left the register form");
		});

		// An element read predicted an int or a float finds another buffer: the read's own word, the one fused under a field fetch, and the
		// one written straight into a local
		test("an_element_read_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class C { array<int> xs = [4, 5, 6]; array<float> fs = [0.5, 1.5]; }
					class D : C {
						int n = 2;
						var mine(int i) { var a = xs[i]; return a + xs[0] + fs[1]; }
						var kept(int i) { int v = xs[i]; float f = fs[0]; return v + f; }
					}
					function first(C x) -> var { return x.xs[0] + 1; }
					function into(C x) -> string {
						int v = 7; float f = 0.5;
						try { v = x.xs[1]; f = x.fs[1]; } catch (e) { return "E" + to_string(v) + to_string(f); }
						return to_string(v) + to_string(f);
					}
					C c = C(); D d = D();
					to_string(first(c)) + " " + into(c) + " " + to_string(d.mine(1)) + " " + to_string(d.kept(2));)",
				R"(class C { array<float> xs = [0.25, 0.75, 1.25]; array<int> fs = [8, 9]; }
					var r = "";
					try { r += to_string(first(C())) + " " + into(C()) + " "; } catch (e) { r += "E1 "; }
					try { r += to_string(D().mine(1)) + " "; } catch (e) { r += "E2 "; }
					try { r += to_string(D().kept(2)); } catch (e) { r += "E3"; }
					r;)",
				R"(class C { array<string> xs = ["a", "b", "c"]; array<bool> fs = [true, false]; }
					var r2 = "";
					try { r2 += to_string(first(C())); } catch (e) { r2 += "E1 "; }
					try { r2 += into(C()) + " "; } catch (e) { r2 += "E1b "; }
					try { r2 += to_string(D().mine(1)) + " "; } catch (e) { r2 += "E2 "; }
					try { r2 += to_string(D().kept(2)); } catch (e) { r2 += "E3"; }
					r2;)"});
			check_true(exits > 0, "the element reads over the retyped arrays left the register form");
		});

		// A compare of a value predicted a char against a char literal tests the value first: a string or an int there is the general compare's
		test("a_char_compare_over_another_kind_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class T { char c = 'a'; char d = '5'; }
					function probe(T x) -> string { string out = ""; if (x.c == 'a') { out += "a"; } if ('b' > x.c) { out += "<b"; } return out; }
					function digit(T x) -> bool { return x.d >= '0' && x.d <= '9'; }
					function local(T x) -> string { var k = x.d; if (k == '5') { return "five"; } return "other"; }
					T t = T();
					probe(t) + to_string(digit(t)) + local(t);)",
				R"(class T { string c = "a"; int d = 53; } probe(t) + to_string(digit(t)) + local(t) + " " + probe(T()) + to_string(digit(T())) + local(T());)",
				R"(class T { int c = 97; string d = "5"; }
					var r = "";
					try { r = probe(T()); } catch (e) { r = "E1"; }
					try { r += to_string(digit(T())); } catch (e) { r += "E2"; }
					try { r += local(T()); } catch (e) { r += "E3"; }
					r;)"});
			check_true(exits > 0, "the compares over the retyped fields left the register form");
		});

		// A field read done under the element fetch ahead of it (arr[i].f, a reference to an element) is the typed read's own where the
		// field holds another kind
		test("a_field_read_under_its_element_fetch_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class Node { int g = 2; float h = 0.5; bool open = true; }
					function tally(array<Node>& ns) -> string {
						int t = 0; string out = "";
						for (int i = 0; i < ns.size(); i++) {
							try { t = t + ns[i].g; } catch (e) { out += "E1"; }
							try { if (ns[i].open) { out += "o"; } } catch (e) { out += "E2"; }
							Node& n = ns[i];
							try { t = t + n.g * 2; } catch (e) { out += "E3"; }
							try { if (n.open) { out += "p"; } } catch (e) { out += "E4"; }
							int c = 0; try { c = ns[i].g; } catch (e) { out += "E5"; }
							var a = ns[i].g; var b = n.h;
							out += to_string(a) + to_string(b) + to_string(c) + ";";
						}
						return out + to_string(t);
					}
					array<Node> ns; ns.push(Node()); ns.push(Node()); ns[1].g = 7;
					tally(ns);)",
				R"(class Node { string g = "s"; float h = 1.5; int open = 1; } ns.push(Node()); tally(ns) + " " + tally(ns);)",
				R"(class Node { float g = 2.5; int h = 3; string open = "yes"; } ns.push(Node()); tally(ns) + " " + tally(ns);)",
				R"(class Node { int g = 4; float h = 0.25; bool open = false; } ns.push(Node()); tally(ns) + " " + tally(ns);)"});
			check_true(exits > 0, "the reads of the retyped fields left the register form");
		});

		// A constructor's frame and a builtin's callback hand over the same way
		test("a_constructor_and_a_callback_leave_their_register_form_where_they_stand", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class B { int bv = 2; }
					class D : B {
						var seen; int twice = 0;
						D() { seen = bv; twice = seen == 2 ? 4 : -1; }
						D(int k) : D() { var again = bv; seen = to_string(again) + to_string(k); }
						string text() { return to_string(seen) + ":" + to_string(twice); }
					}
					class C { int v = 5; }
					function all(array<C> cs) -> string {
						auto vs = array::map(cs, [](C c) -> var { return c.v; });
						string out = "";
						for (int i = 0; i < vs.size(); i++) { out += to_string(vs[i]) + ","; }
						cs.sort([](C a, C b) -> bool { return to_string(a.v) < to_string(b.v); });
						return out + to_string(cs[0].v);
					}
					array<C> cs; cs.push(C()); cs.push(C()); cs[1].v = 3;
					D().text() + " " + D(7).text() + " " + all(cs);)",
				R"(class B { string bv = "b"; } class C { string v = "z"; } cs.push(C()); D().text() + " " + D(7).text() + " " + all(cs);)",
				R"(class B { float bv = 2.0; } class C { float v = 0.5; } cs.push(C()); D().text() + " " + D(7).text() + " " + all(cs);)"});
			check_true(exits > 0, "the constructors' and the callbacks' reads of the retyped fields left the register form");
		});

		// A call that predicts its result's kind tests the result where it lands in the caller, and the caller goes on in the general form after
		// the call where it is of another kind. Each activation that meets such a result leaves once, so the counts are exact. Here the callees
		// are functions declared again: their frames come and go by the general form, whose return leaves the result on the caller's operands
		// (resume_reg_frame). In a loop, under a conditional, in tail position, inside a try and after its catch, and a name that became a class
		test("a_call_result_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(int f(int a) { return a + 1; }
					bool even(int a) { return a % 2 == 0; }
					int inner(int n) { return n + 1; }
					int outer(int n) { return inner(n); }
					int risky(int n) { if (n > 2) { throw "big"; } return n; }
					function sums(int n) -> string { string s = ""; for (int i = 0; i < n; i++) { var x = f(i) + f(i); s = s + to_string(x) + to_string(f(i) * 2) + ";"; } return s; }
					function marks(int n) -> string { string s = ""; for (int i = 0; i < n; i++) { if (even(i)) { s += "e"; } else { s += "o"; } } return s; }
					function tails(int n) -> string { var a = outer(n) + 1; return to_string(a); }
					function tries(int n) -> string { var c = 0; try { c = risky(n) + 10; } catch (e) { c = -1; } var d = risky(1) + c; return to_string(c) + "," + to_string(d); }
					function all(int n) -> string {
						string s = "";
						try { s += sums(n) + " "; } catch (e) { s += "E1:" + to_string(e) + " "; }
						try { s += marks(n) + " "; } catch (e) { s += "E2:" + to_string(e) + " "; }
						try { s += tails(n) + " "; } catch (e) { s += "E3:" + to_string(e) + " "; }
						try { s += tries(n); } catch (e) { s += "E4:" + to_string(e); }
						return s;
					}
					all(2) + " | " + all(4);)",
				R"(float f(int a) { return a * 0.5; } all(2) + " | " + all(4);)",
				R"(int f(int a) { return a + 1; } int even(int a) { return a % 2; } float inner(int n) { return n + 0.5; } all(2) + " | " + all(4);)",
				R"(bool even(int a) { return a % 2 == 0; } int inner(int n) { return n + 1; } float risky(int n) { if (n > 2) { throw "big"; } return n * 0.5; } all(2) + " | " + all(4);)",
				R"(int risky(int n) { if (n > 2) { throw "big"; } return n; } string f(int a) { return "x"; } all(2) + " | " + all(4);)",
				R"(class f { int v = 0; f(int a) { v = a; } } all(2) + " | " + all(4);)"});
			check_eq(12ull, exits, "each activation that met a result of another kind left once");
		});

		// The loop's own returns: a method entered in the loop lands its result by the plain return (L_plain_return), one that opened loop
		// state by the general register return (reg_pop_to_caller), and the first call after the reload by the general form. A class's own
		// calls of its methods (a kept derived method over a reloaded base) land the same ways. The last step declares the first types
		// again: nothing leaves
		test("a_method_result_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class K { int n = 3; float w = 1.5; bool on = true; array<int> xs = [1, 2, 3];
						int size() { return n; } float weight() { return w; } bool ready() { return on; }
						int total() { int s = 0; for (int x : xs) { s += x; } return s; }
						bool any() { for (int x : xs) { if (x > 2) { return true; } } return false; } }
					class D : K { var twice() { return size() + size(); } var both() { return total() + total(); } }
					function count(K k) -> var { return k.size() + 1; }
					function heavy(K k) -> var { return k.weight() * 2.0; }
					function mark(K k) -> string { if (k.ready()) { return "R"; } return "n"; }
					function sum(K k) -> var { return k.total() + 1; }
					function has(K k) -> string { if (k.any()) { return "A"; } return "n"; }
					function all(K k, D d) -> string {
						return to_string(count(k)) + "," + to_string(heavy(k)) + "," + mark(k) + "," + to_string(sum(k)) + "," + has(k) + "," + to_string(d.twice()) + "," + to_string(d.both());
					}
					K k = K(); D d = D();
					all(k, d) + " " + all(k, d);)",
				R"(class K { float n = 3.5; int w = 2; int on = 1; array<int> xs = [1, 2, 3];
						float size() { return n; } int weight() { return w; } int ready() { return on; }
						float total() { float s = 0.5; for (int x : xs) { s += x; } return s; }
						int any() { for (int x : xs) { if (x > 2) { return 7; } } return 0; } }
					all(K(), D()) + " " + all(K(), D()) + " " + all(K(), D());)",
				R"(class K { int n = 4; float w = 2.5; bool on = false; array<int> xs = [1, 2];
						int size() { return n; } float weight() { return w; } bool ready() { return on; }
						int total() { int s = 0; for (int x : xs) { s += x; } return s; }
						bool any() { for (int x : xs) { if (x > 2) { return true; } } return false; } }
					all(K(), D()) + " " + all(K(), D()) + " " + all(K(), D());)"});
			check_eq(21ull, exits, "seven functions, three activations each over the retyped methods: all's own copy of twice stands behind its class's guard, which the reload fails, so all calls it");
		});

		// A builtin's result where the general form's call leaves it (reg_result_landed): the registry's first(), the tiers' back() and front(),
		// the loop's own pop(), which takes only the array its site predicts, and a method call whose receiver became an array
		test("a_builtin_result_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class K { float w = 1.5; float back() { return w; } bool empty() { return false; } }
					class Bag { array<int> xs = [3, 1, 2]; string name = "bag"; K item = K(); }
					function a1(Bag b) -> var { return b.xs.first() + 1; }
					function a2(Bag b) -> var { return b.xs.back() + 1; }
					function a3(Bag b) -> var { return b.xs.front() + 1; }
					function a4(Bag b) -> var { return b.xs.pop() + 1; }
					function a5(Bag b) -> var { return b.xs.index_of(2) + b.xs.size() + b.name.size(); }
					function a6(Bag b) -> var { return b.item.back() + 1.0; }
					function a7(Bag b) -> string { if (b.item.empty()) { return "E"; } return "n"; }
					function all(Bag b) -> string {
						string s = "";
						try { s += to_string(a1(b)); } catch (e) { s += "e1"; } try { s += to_string(a2(b)); } catch (e) { s += "e2"; } try { s += to_string(a3(b)); } catch (e) { s += "e3"; }
						try { s += to_string(a4(b)); } catch (e) { s += "e4"; } try { s += to_string(a5(b)); } catch (e) { s += "e5"; } try { s += to_string(a6(b)); } catch (e) { s += "e6"; }
						try { s += a7(b); } catch (e) { s += "e7"; }
						return s;
					}
					all(Bag()) + " " + all(Bag());)",
				R"(class Bag { array<float> xs = [3.5, 1.5, 2.5]; string name = "bag"; array<int> item = [7, 8]; } all(Bag()) + " " + all(Bag());)",
				R"(class Bag { array<bool> xs = [true, false, true]; string name = "x"; string item = ""; } all(Bag()) + " " + all(Bag());)",
				R"(class Bag { array<int> xs = [9, 8, 7]; string name = "bag"; K item = K(); } all(Bag()) + " " + all(Bag());)"});
			check_eq(18ull, exits, "five callers over the float array and the array receiver, four over the bool array, two activations each");
		});

		// A call that returns in place (reg_land_returned_call) asks its result's kind only of a frame that kept its registers. The second
		// step's index_of runs an operator== whose const V& binds the caller's v, which boxes it: the frame leaves inside the call, comes back
		// behind it and is asked there (resume_reg_frame), so it meets the int once, as the third step's does, whose operator== takes its V
		// by value and which keeps its registers. The call runs once
		test("a_result_is_asked_once_where_its_frame_left_the_registers_inside_the_call", [this]() {
			const std::string by_reference = "class V { public: int x = 0; V(int a) { x = a; } bool operator==(const V& o) { compares++; return x == o.x; } }";
			const std::string held_arrays = R"(class Bag { array<V> item = [V(3), V(1)]; } both(Bag(), V(1)) + " " + both(Bag(), V(1)) + " " + both(Bag(), V(7));)";
			unsigned long long exits = kind_exits_over({
				"int compares = 0; " + by_reference + R"(
					class K { float w = 1.5; float index_of(V v) { return w + v.x; } bool contains(V v) { return v.x > 0; } }
					class Bag { K item = K(); }
					function at(Bag b, V v) -> string { var a = b.item.index_of(v) + 1; return to_string(a); }
					function has(Bag b, V v) -> string { if (b.item.contains(v)) { return "y"; } return "n"; }
					function both(Bag b, V v) -> string { return at(b, v) + has(b, v) + to_string(compares); }
					both(Bag(), V(1)) + " " + both(Bag(), V(1));)",
				held_arrays});
			check_eq(3ull, exits, "at's three activations over the array came back behind the call and met an int");
			exits = kind_exits_over({
				"int compares = 0; " + by_reference + R"(
					class K { float w = 1.5; float index_of(V v) { return w + v.x; } bool contains(V v) { return v.x > 0; } }
					class Bag { K item = K(); }
					function at(Bag b, V v) -> string { var a = b.item.index_of(v) + 1; return to_string(a); }
					function has(Bag b, V v) -> string { if (b.item.contains(v)) { return "y"; } return "n"; }
					function both(Bag b, V v) -> string { return at(b, v) + has(b, v) + to_string(compares); }
					both(Bag(), V(1)) + " " + both(Bag(), V(1));)",
				"class V { public: int x = 0; V(int a) { x = a; } bool operator==(V o) { compares++; return x == o.x; } } " + held_arrays,
				R"(class Bag { K item = K(); } both(Bag(), V(1)) + " " + both(Bag(), V(1));)"});
			check_eq(3ull, exits, "at's three activations over the array kept their registers and met an int");
		});

		// A chain of self tail calls lands nothing at its own site: the frame it reuses keeps the landing its first caller wrote, so the
		// chain's last return is tested against that caller's prediction. 300,000 calls deep, which only a reused frame reaches; the
		// interpreter makes no tail call, so the VM is the oracle
		test("a_tail_chains_result_is_tested_where_its_first_caller_predicted", [this]() {
			const std::string whole = "int down(int n, int acc) { if (n == 0) { return acc; } return down(n - 1, acc + 1); } ";
			const unsigned long long exits = kind_exits_over({
				whole + R"(
					function falls(int n) -> string { var a = down(n, 0) + 1; return to_string(a); }
					function many(int n) -> string { string s = ""; for (int i = 0; i < 3; i++) { s += falls(n + i) + ","; } return s; }
					many(300000);)",
				"many(300000);",
				"float down(int n, int acc) { if (n == 0) { return acc + 0.5; } return down(n - 1, acc + 1); } many(300000);",
				whole + "many(300000);"}, {}, backend_type::vm);
			check_eq(3ull, exits, "falls' three activations over the float chain");
		});

		// Every landing's test holds in a program whose calls return what they declare: results of functions, methods, a class's own calls, a
		// recursion, a tail call, a call under a try whose callee raises, builtins and a callback's host. A coroutine's next() predicts no kind
		test("a_plain_typed_program_tests_its_call_results_and_takes_no_kind_exit", [this]() {
			const std::string source = R"(
				int add1(int x) { return x + 1; }
				float half(float x) { return x / 2.0; }
				bool even(int x) { return x % 2 == 0; }
				int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
				int tail(int n, int acc) { if (n == 0) { return acc; } return tail(n - 1, acc + n); }
				int risky(int x) { if (x > 3) { throw "big"; } return x * 2; }
				class K {
					int n = 3; float w = 1.5; array<int> xs = [4, 5, 6]; map<string, int> m;
					int size() { return n; }
					float weight() { return w * 2.0; }
					bool big() { return n > 2; }
					int twice() { return size() + size(); }
					int sum() { int s = 0; for (int x : xs) { s += x + twice(); } return s; }
					bool any() { return big() && size() > 0; }
				}
				coroutine int gen(int n) { for (int i = 0; i < n; i++) { yield i * 3; } }
				function run(int n) -> string {
					K k = K(); int t = 0; float f = 0.0; string s = "";
					k.m["a"] = 7;
					for (int i = 0; i < n; i++) {
						t = t + add1(i) + fib(i % 6) + tail(i, 0) + k.size() + k.twice() + k.sum();
						f = f + half(f + 1.0) + k.weight();
						if (even(i)) { s += "e"; }
						if (k.big() && k.any()) { t++; }
						if (!even(add1(i))) { s += "o"; }
						try { t += risky(i) + 1; } catch (e) { s += "!"; }
						int local = add1(t) * 2; float lf = half(3.0) + 0.25; bool lb = even(local);
						t += local % 7; f += lf; if (lb) { s += "b"; }
						array<int> st = [1, 2, 3];
						t += st.pop() + st.back() + st.size() + st.first() + st.index_of(2);
						array<float> sf = [1.5, 2.5];
						f += sf.pop() + sf.back();
						if (st.empty() || st.contains(9)) { s += "?"; }
						if (k.m.has("a")) { t += k.m.get("a", 0); }
						string text = "abc";
						t += text.size() + text.find("c");
						if (text.contains("b") && text.starts_with("a")) { t++; }
						if (text.empty() || k.m.empty() || sf.empty()) { s += "#"; }
					}
					auto doubled = array::map(k.xs, [](int x) -> int { return add1(x) * 2; });
					auto h = gen(3);
					var a = h.next(); var b = h.next();
					return `${t} ${f} ${s} ${doubled.size()} ${a} ${b}`;
				}
				run(6) + " | " + run(3);
			)";
			check_registers("run", source, "");
			check_eq(0ull, kind_exits_over({source}), "no call returned another kind than predicted");
			const std::string run = register_listing("run", source), sum = register_listing("sum", source), fib = register_listing("fib", source);
			for (const char* typed : {"= add1(", "= fib(", "= tail(", "= risky(", "= size(", "= twice(", "= sum(", ".pop()", ".first()", ".index_of(", ".find("}) {
				check_true(line_with(run, typed).find(" kind 1") != std::string::npos, std::string("an int result is tested where it lands: ") + typed + " in " + run);
			}
			for (const char* typed : {"= half(", "= weight("}) { check_true(line_with(run, typed).find(" kind 2") != std::string::npos, std::string("a float result: ") + typed + " in " + run); }
			for (const char* typed : {"= even(", "= big(", "= any(", ".empty() kind", ".contains(", ".has(", ".starts_with("}) {
				check_true(line_with(run, typed).find(" kind 5") != std::string::npos, std::string("a bool result: ") + typed + " in " + run);
			}
			check_true(line_with(run, "= next(").find(" kind ") == std::string::npos, "a coroutine's next() predicts no kind: " + run);
			check_true(run.find("ADD_II") != std::string::npos && run.find("ADD_FF") != std::string::npos && run.find("JFALSE_B") != std::string::npos, "typed ops read the results: " + run);
			check_true(line_with(sum, "= twice(").find(" kind 1") != std::string::npos, "a class's own call: " + sum);
			check_true(fib.find("RET_S") != std::string::npos, "a sum of two results returns as a scalar: " + fib);
		});

		// array<int>& over an array that holds floats: the typed element read finds no int buffer, and the general read answers
		test("a_typed_element_read_through_a_reference_reads_what_the_array_holds", [this]() {
			check_registers("sum", R"(
				function sum(array<int>& a) -> string { var s = 0; for (int i = 0; i < a.size(); i++) { s = s + a[i]; } int first = a[0]; return `${s},${first}`; }
				var v = [1.5, 2.5, 4.0];
				array<int> w = [1, 2, 3];
				var out = sum(w) + " ";
				try { out += sum(v); } catch (e) { out += `${e}`; }
				out;
			)", "");
			check_registers("pick", R"(
				function pick(var a, int i) -> string { array<int>& r = a; int x = r[i]; return `${x + 1}`; }
				var out = pick([1, 2, 3], 1) + " ";
				try { out += pick([1.5, 2.5], 1); } catch (e) { out += `${e}`; }
				try { out += pick([true, false], 0); } catch (e) { out += `${e}`; }
				out;
			)", "");
		});

		// What a ?. link reaches is null where its receiver is null, and a temporary read through a typed field dies at its statement
		test("a_null_safe_read_and_a_temporarys_field_take_the_general_answer", [this]() {
			check_registers("depth", R"(
				class N { int v = 1; shared_ptr<N> next; }
				function depth(shared_ptr<N> a) -> string { var x = a?.next?.v; var y = a?.v; int z = a?.next?.v ?? 9; return `${x}${y}${z}`; }
				shared_ptr<N> one = new N(); shared_ptr<N> two = new N(); two.v = 2; one.next = two;
				shared_ptr<N> none;
				depth(one) + depth(two) + depth(none);
			)", "");
			check_registers("run", R"(
				string log = "";
				class Cell { int cell = 0; Cell(int c) { cell = c; } ~Cell() { log += `~${cell}`; } }
				class Store { Cell peek(int i) { return Cell(i); } }
				function run(Store s) -> string { for (int i = 0; i < 3; i++) { int c = s.peek(i).cell; log += `${c}`; } return log; }
				run(Store());
			)", "");
		});

		// A call that returns in place while what it ran boxes one of its frame's locals (a pushed value's copy constructor, an element's
		// operator==: their const T& parameter binds the argument where the call names it) runs once, and the frame goes on after it
		test("a_call_whose_frame_leaves_the_registers_inside_it_runs_once", [this]() {
			const std::string value_class = R"(
				int copies = 0; int compares = 0;
				class V {
					public: int x = 0;
					V(int a) { x = a; }
					V(const V& o) { copies++; x = o.x + 1000; }
					bool operator==(const V& o) { compares++; return x == o.x; }
				}
			)";
			check_registers("f", value_class + R"(
				function f(V v) -> string { var out = []; out.push(v); return `${out[0].x} ${out.size()} ${copies}`; }
				f(V(1));
			)", "1001 1 1");
			check_registers("f", value_class + R"(
				function f(V v) -> string { array<V> out = []; out.push(v); return `${out[0].x} ${out.size()} ${copies}`; }
				f(V(1));
			)", "1001 1 1");
			check_registers("f", value_class + R"(
				function f(V v) -> string { array<V> out = [V(3), V(1)]; int at = out.index_of(v); bool has = out.contains(v); return `${at} ${has} ${compares}`; }
				f(V(1));
			)", "1 true 4");
			check_registers("f", value_class + R"(
				function f(V v) -> string { var out = []; int n = 7; for (int i = 0; i < 3; i++) { out.push(v); n = n + out.size(); } return `${n} ${out.size()} ${out[2].x} ${copies}`; }
				f(V(1));
			)", "13 3 1001 3");
			check_registers("f", R"(
				function bump(int a) -> int { return a + 1000; }
				class V { public: int x = 0; V() {} V(int a) { x = a; } V(const V& o) { x = bump(o.x); } }
				function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
				array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];
				`${parallel_transform(xs, f)}`;
			)", "[2001, 2002, 2003, 2004, 2005, 2006, 2007, 2008]");
		});

		// A bare self tail call reuses its frame (docs/site/embedding/05-safety-rails.html "Tail calls"): 300,000 of them pass the cap of
		// 250,000 active calls, and a throw at the bottom of a tail recursion lists its function once
		test("a_bare_self_tail_call_reuses_its_frame", [this]() {
			check_tail_calls("descend", "int descend(int n) { if (n == 0) { return 0; } return descend(n - 1); } `${descend(300000)}`;", "0");
			check_tail_calls("sum", "int sum(int n, int acc) { if (n == 0) { return acc; } return sum(n - 1, acc + n); } `${sum(300000, 0)}`;", "45000150000");
			check_tail_calls("walk", "function walk(var n, var acc) { if (n == 0) { return acc; } return walk(n - 1, acc + 0.5); } `${walk(300000, 0.0)}`;", "150000.0");
			check_tail_calls("count", "int count(int n, int& hits) { hits++; if (n == 0) { return hits; } return count(n - 1, hits); } int h = 0; `${count(300000, h)} ${h}`;", "300001 300001");
			check_tail_calls("pad", "string pad(int n, string s) { if (n == 0) { return s; } return pad(n - 1, n % 50000 == 0 ? s + \"x\" : s); } pad(300000, \"\");", "xxxxxx");
			check_tail_calls("spin", "int total = 0; void spin(int n) { total += 1; if (n == 0) { return; } return spin(n - 1); } spin(300000); `${total}`;", "300001");
			check_tail_calls("<lambda>", "var down = function(int n) -> int { if (n == 0) { return 3; } return down(n - 1); }; `${down(300000)}`;", "3");
			check_tail_calls("down", "int down(int n) { if (n == 0) { throw \"bottom\"; } return down(n - 1); }\ndown(5);", "");
		});

		// A plain typed program takes no exit: every prediction its reads test holds
		test("a_plain_typed_program_takes_no_kind_exit", [this]() {
			const std::string source = R"(
				enum Kind { small, large }
				const int LIMIT = 40; float SCALE = 0.5; bool ON = true;
				class P {
					int x = 3; float w = 1.5; bool ok = true; char tag = 'p'; Kind kind = Kind::small; array<int> xs = [1, 2, 3]; array<float> fs = [0.5, 1.5]; array<bool> bs = [true, false];
					int sum(int n) { int s = 0; for (int i = 0; i < n; i++) { s += x * i + xs[i % 3]; if (bs[i % 2] && ok) { s++; } } return s; }
					float scaled(float k) { return w * k + x + fs[1]; }
					bool is(char c) { return tag == c || c == 'q'; }
				}
				function total(P p, int n) -> string {
					int t = p.x; float f = p.w * SCALE;
					if (p.ok && ON) { t = t + n; }
					for (int i = 0; i < p.xs.size(); i++) { t += p.xs[i]; f += p.fs[i % 2]; }
					string s = "";
					if (p.tag == 'p') { s += "p"; }
					if (p.kind == Kind::small && t < LIMIT) { s += "s"; }
					return `${t}${f}${s}`;
				}
				P p = P();
				`${p.sum(10)} ${p.scaled(2.0)} ${p.is('p')} ${p.is('z')} ${total(p, 4)}`;
			)";
			check_registers("total", source, "");
			check_eq(0ull, kind_exits_over({source}), "no read found another kind than predicted");
			const std::string total = register_listing("total", source), sum = register_listing("sum", source);
			check_true(total.find("s0.xs[s4] kind 1") != std::string::npos && total.find("ARR_GET_SF") != std::string::npos && total.find("CMP_JMP_CK") != std::string::npos, "the typed reads of total: " + total);
			check_true(sum.find("THIS_GET_K") != std::string::npos && sum.find("ARR_GET_SI") != std::string::npos && sum.find("kind exits:") != std::string::npos, "the typed reads of sum: " + sum);
		});

		// An enum-typed member read, call result or builtin result is predicted an int under a stamp: its storage is tested where it lands, it
		// is moved as its two words, and no typed op reads its payload. A field or a result that becomes a string or a float sends its reader
		// on in the general form; one that becomes another enum's value or a plain int, or whose enum is declared again with other
		// numbers, is still an int under a stamp, and nothing leaves
		test("an_enum_read_of_another_kind_than_predicted_goes_on_in_the_general_form", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(enum Kind { number, ident, plus }
					enum_flags Perm { read, write, exec }
					class Tok { Kind kind = Kind::ident; int value = 3; Perm perm = Perm::write; }
					class Ins { Kind op = Kind::plus; int a = 2; }
					Kind pick(int i) { if (i % 3 == 0) { return Kind::number; } if (i % 3 == 1) { return Kind::ident; } return Kind::plus; }
					string sw2(Kind k) { switch (k) { case Kind::number: return "n"; case Kind::ident: return "i"; default: return "p"; } }
					function sw(Ins ins) -> string { switch (ins.op) { case Kind::number: return "n"; case Kind::ident: return "i"; case Kind::plus: return "p"; } return "?"; }
					function cmp(Tok t) -> string { string s = ""; if (t.kind == Kind::ident) { s += "I"; } if (t.kind != Kind::plus) { s += "!"; } if (t.kind < Kind::plus) { s += "<"; } return s; }
					function arith(Tok t) -> string { var a = t.kind + 1; var b = t.kind * 2; var c = t.value + t.kind; var d = t.perm | Perm::exec; var e = -t.kind; var f = !t.kind; return `${a},${b},${c},${d},${e},${f}`; }
					function held(Tok t) -> string { Kind k = t.kind; var v = t.kind; int n = t.kind; string s = `${k},${v},${n}`; if (k == v) { s += "="; } return s; }
					function calls(int i) -> string { var k = pick(i); string s = `${pick(i)}`; if (pick(i) == Kind::ident) { s += "I"; } switch (pick(i + 1)) { case Kind::plus: s += "p"; default: s += "d"; } return s + `${k}`; }
					function passes(Tok t) -> string { return sw2(t.kind) + to_string(t.kind) + to_string(t.perm); }
					function all(Tok t, Ins ins, int i) -> string {
						string s = "";
						try { s += sw(ins) + " "; } catch (e) { s += "E1 "; } try { s += cmp(t) + " "; } catch (e) { s += "E2 "; } try { s += arith(t) + " "; } catch (e) { s += "E3:" + to_string(e) + " "; }
						try { s += held(t) + " "; } catch (e) { s += "E4:" + to_string(e) + " "; } try { s += calls(i) + " "; } catch (e) { s += "E5:" + to_string(e) + " "; } try { s += passes(t); } catch (e) { s += "E6:" + to_string(e); }
						return s;
					}
					all(Tok(), Ins(), 0) + " | " + all(Tok(), Ins(), 1);)",
				R"(enum Other { a = 10, b = 1, c = 20 }
					class Tok { Other kind = Other::b; int value = 3; int perm = 2; }
					class Ins { int op = 2; int a = 2; }
					all(Tok(), Ins(), 0) + " | " + all(Tok(), Ins(), 1);)",
				R"(class Tok { string kind = "ident"; int value = 3; float perm = 2.5; }
					class Ins { float op = 2.0; int a = 2; }
					string pick(int i) { return "s"; }
					all(Tok(), Ins(), 0) + " | " + all(Tok(), Ins(), 1);)",
				R"(class Tok { Kind kind = Kind::plus; int value = 4; Perm perm = Perm::read; }
					class Ins { Kind op = Kind::number; int a = 2; }
					Kind pick(int i) { return Kind::plus; }
					all(Tok(), Ins(), 0) + " | " + all(Tok(), Ins(), 1);)",
				R"(enum Kind { plus, number, ident, extra }
					class Tok { Kind kind = Kind::ident; int value = 5; Perm perm = Perm::exec; }
					class Ins { Kind op = Kind::extra; int a = 2; }
					Kind pick(int i) { if (i % 2 == 0) { return Kind::extra; } return Kind::ident; }
					all(Tok(), Ins(), 0) + " | " + all(Tok(), Ins(), 1);)"});
			check_eq(12ull, exits, "six readers, two activations each over the string and float values; none over another enum's, a plain int's or the enum declared again");
		});

		// What a predicted enum's value buys and what it leaves alone: a switch subject is moved as two words, a compare and arithmetic stay the
		// general forms' (arithmetic on an enum's value is a plain int, an enum_flags' | its own type), and nothing leaves
		test("a_plain_enum_program_moves_its_values_as_words_and_takes_no_kind_exit", [this]() {
			const std::string source = R"(
				enum Op { push, pop, add, halt }
				enum_flags Perm { read, write, exec }
				class Ins { Op op = Op::push; int a = 0; Perm perm = Perm::read; Ins(Op o, int v) { op = o; a = v; } }
				Op next(Op o) { if (o == Op::push) { return Op::add; } return Op::halt; }
				function run(array<Ins> code) -> string {
					int pc = 0; int acc = 0; string trace = "";
					while (pc < code.size()) {
						const Ins& ins = code[pc];
						pc++;
						switch (ins.op) {
							case Op::push: acc += ins.a;
							case Op::pop: acc -= 1;
							case Op::add: acc += acc;
							default: trace += "h";
						}
						if (ins.op == Op::add || next(ins.op) == Op::halt) { trace += "+"; }
						var n = ins.op + 1; var m = next(ins.op) * 2; var p = ins.perm | Perm::exec;
						trace += `${n}${m}${p}${ins.op};`;
					}
					return `${acc} ${trace}`;
				}
				array<Ins> code = [Ins(Op::push, 3), Ins(Op::add, 0), Ins(Op::pop, 0), Ins(Op::halt, 0)];
				run(code) + " | " + run(code);
			)";
			check_registers("run", source, "");
			check_eq(0ull, kind_exits_over({source}), "no enum read found another kind than predicted");
			const std::string run = register_listing("run", source);
			check_true(line_with(run, ".op").find(" kind 6") != std::string::npos, "an enum field's read tests its storage: " + run);
			check_true(line_with(run, "= next(").find(" kind 6") != std::string::npos, "an enum result is tested where it lands: " + run);
			check_true(run.find("MOV_T") != std::string::npos, "the switch subject is moved as its two words: " + run);
			check_true(run.find("ADD_VK") != std::string::npos && run.find("MUL_VV") != std::string::npos, "arithmetic on an enum's value is the general form's: " + run);
		});

		// math:: over operands of proven kinds stays in the loop, and its result is of the kind the kernel gives those operands, so what reads
		// it is typed too: every float row, abs on an int, the truncations, the scalar pairs over one kind and over an int beside a float
		test("a_math_call_over_proven_numbers_is_typed_and_so_is_what_reads_it", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				string floats(float x, float y) {
					float a = math::sqrt(x); float b = math::floor(x); float c = math::ceil(x); float d = math::abs(x); float e = math::trunc(x);
					float s = math::sin(x) + math::cos(x) + math::tan(y); float t = math::exp(y) + math::log(d + 1.0) + math::cbrt(x);
					float u = math::radians_to_degrees(x) + math::degrees_to_radians(y) + math::saturate(x) + math::exp2(y) + math::log2(d + 1.0) + math::log10(d + 1.0);
					float v = math::asin(math::saturate(y)) + math::acos(math::saturate(y)) + math::atan(x) + math::sinh(y) + math::cosh(y) + math::tanh(x);
					return `${a} ${b} ${c} ${d} ${e} ${s} ${t} ${u} ${v} ${math::sqrt(x * x + y * y)}`;
				}
				string ints(int n, int m) {
					int a = math::abs(n); int b = math::abs(n - m); float r = math::sqrt(n); float f = math::floor(n); int t = math::itrunc(n); int g = math::ifloor(m);
					float q = math::sin(n) + math::abs(-2.5) + math::abs(n * 1.5);
					return `${a} ${b} ${r} ${f} ${t} ${g} ${q} ${math::abs(a - b) + math::abs(m)} ${math::abs(BIG)} ${math::abs(-BIG)}`;
				}
				string truncs(float x) {
					int a = math::itrunc(x); int b = math::ifloor(x); float c = math::itrunc(x); int d = math::itrunc(x * 2.0) + math::ifloor(x - 0.5);
					return `${a} ${b} ${c} ${d} ${math::itrunc(x) * 2} ${math::ifloor(-x)}`;
				}
				string pairs(int a, int b, float x, float y) {
					int lo = math::min(a, b); int hi = math::max(a, b); float fl = math::min(x, y); float fh = math::max(x, y);
					float p = math::pow(x, y); float pi = math::pow(a, b); float pm = math::pow(x, b); float at = math::atan2(y, x); float ai = math::atan2(a, b);
					float fm = math::fmod(x, y); float fi = math::fmod(a, b); float hy = math::hypot(x, y); float hi2 = math::hypot(a, y);
					int wa = math::wrap_add(a, BIG); int ws = math::wrap_sub(-a - 2, BIG); int wm = math::wrap_mul(b, BIG);
					var mix1 = math::min(a, x); var mix2 = math::max(y, b);
					return `${lo} ${hi} ${fl} ${fh} ${p} ${pi} ${pm} ${at} ${ai} ${fm} ${fi} ${hy} ${hi2} ${wa} ${ws} ${wm} ${mix1} ${mix2} ${math::min(a, b) + math::max(a, 3)}`;
				}
				string loops(int n) {
					float s = 0.0; int k = 0;
					for (int i = 0; i < n; ++i) { float x = i * 0.25; s = s + math::sqrt(x) * 0.5 - x * x * 0.001; k += math::itrunc(x) + math::abs(i - 7) + math::min(i, 5); }
					int j = 0;
					while (math::abs(j - 3) < 5 && math::itrunc(s) > -100) { j = j + 1; }
					return `${s} ${k} ${j}`;
				}
				string edge(float z) {
					float nan = math::sqrt(-1.0 + z); float inf = 1.0 / z; float nz = -0.0 + z * -1.0;
					string s = `${math::floor(nz)} ${math::abs(nz)} ${math::sqrt(nz)} ${math::min(nan, 1.0)} ${math::min(1.0, nan)} ${math::max(nan, 1.0)} ${math::max(1.0, nan)} ${math::min(0.0, nz)} ${math::max(nz, 0.0)}`;
					s += ` ${math::abs(inf)} ${math::floor(-inf)} ${math::sqrt(inf)} ${math::pow(nan, 0.0)} ${math::hypot(inf, nan)} ${math::fmod(5.5, inf)} ${math::atan2(nz, -1.0)}`;
					return s + ` ${math::itrunc(-9223372036854775808.0 + z)} ${math::ifloor(-0.5 + z)} ${math::itrunc(nz)}`;
				}
				floats(2.25, 0.5) + "|" + floats(0.0, -0.75) + "|" + ints(-7, 3) + "|" + ints(12, -5) + "|" + truncs(2.7) + "|" + truncs(-2.7) + "|" + truncs(1.0e15 + 0.5) + "|" +
					pairs(3, -4, 2.5, 0.75) + "|" + pairs(-9, 2, -1.5, 3.0) + "|" + loops(40) + "|" + edge(0.0);
			)";
			for (const char* body : {"floats", "ints", "truncs", "pairs", "loops", "edge"}) { check_registers(body, source, ""); }
			for (const char* body : {"floats", "ints", "truncs", "loops", "edge"}) {
				const std::string listing = register_listing(body, source);
				check_true(listing.find("stack MATH") == std::string::npos && listing.find("SCALAR_V") == std::string::npos, std::string(body) + " runs its math:: calls as typed words: " + listing);
			}
			const std::string loops = register_listing("loops", source);
			check_true(loops.find("MATH_F") != std::string::npos && loops.find("TO_INT") != std::string::npos && loops.find(" abs") != std::string::npos && loops.find("MATH_MANY") != std::string::npos,
			           "a float row, a truncation, an int's abs and a pair each have their word: " + loops);
			check_true(without_joins(loops).find("_VV") == std::string::npos && loops.find("MOV_S s") == std::string::npos, "a typed math result feeds typed arithmetic and lands in its local: " + loops);
			const std::string pairs = register_listing("pairs", source);
			check_eq(size_t{2}, count_of(pairs, " kept"), "min and max over an int beside a float keep the kind of the one they pick: " + pairs);
			check_true(pairs.find("SCALAR_V") == std::string::npos, "and are typed words: " + pairs);
			check_true(pairs.find("stack MATH") == std::string::npos, "no pair escapes: " + pairs);
			const std::string cells = register_listing("cells", R"(int cells(int n, float f) { float s = 0.0; for (int i = 0; i < n; ++i) { math::vec2 v = math::vec2(i, f); s += v.x; } return math::itrunc(s); } cells(3, 2.5);)");
			check_true(cells.find("SCALAR_V") == std::string::npos && cells.find("stack MATH") == std::string::npos && cells.find("TO_INT") != std::string::npos && cells.find("float32 of int") != std::string::npos,
			           "a vector made of ints runs as typed words: " + cells);
		});

		// The word rounds as the cast does: the sign and the payload of a NaN, results no normal number holds, the ties to even, what goes beyond the largest
		test("a_vectors_component_is_rounded_to_the_bits_of_the_cast", [this]() {
			const std::vector<uint64_t> numbers { 0x7FF8000012345678u, 0x7FF8123460000000u, 0xFFF8ABCDE1234567u, 0x7FF4000000000000u, 0xFFF4000020000000u, 0x7FF0000000000000u, 0xFFF0000000000000u,
				0x8000000000000000u, 0x0000000000000000u, 0x0000000000000001u, 0x8000000000000001u, 0x000FFFFFFFFFFFFFu, 0x3690000000000000u, 0x3690000000000001u, 0xB690000000000000u, 0x36A0000000000000u,
				0x37A16C262777579Cu, 0x380FFFFFE0000000u, 0x380FFFFFFFFFFFFFu, 0x47EFFFFFE0000000u, 0x47EFFFFFEFFFFFFFu, 0x47EFFFFFF0000000u, 0xC7EFFFFFF0000000u, 0x7FEFFFFFFFFFFFFFu,
				0x3FB999999999999Au, 0x3FF0000010000000u, 0x3FF0000030000000u, 0x3FF0000010000001u, 0xBFD5555555555555u };
			const std::string source = R"(
				using math::vec3; class Place { vec3 at; } float part(vec3 v) { return v.x; }
				string rounded(Place& o, vec3 ones, int n) {
					string s;
					for (int i = 0; i < n; ++i) {
						float x = number(i);
						o.at = ones * x * ones; vec3 v = ones * x * ones; vec3 made = vec3(1.0, x, 1.0);
						s += `${bits(x)}: ${bits(o.at.x)} ${bits(v.y)} ${bits(made.y)} ${bits(part(vec3(x, 1.0, 1.0)))}\n`;
					}
					return s;
				}
				Place place; rounded(place, vec3(1, 1, 1), numbers());
			)";
			std::string expected;
			for (const uint64_t bits : numbers) {
				const volatile double wide = std::bit_cast<double>(bits);
				const volatile float narrow = static_cast<float>(wide);
				const std::string cast = std::to_string(std::bit_cast<int64_t>(static_cast<double>(narrow)));
				expected += std::to_string(static_cast<int64_t>(bits)) + ": " + cast + " " + cast + " " + cast + " " + cast + "\n";
			}
			std::string listed;
			auto answer = [&](const char* what, auto prepare) {
				auto eng = make_default_engine();
				prepare(*eng);
				eng->add_function("number", [&numbers](int64_t i) { return std::bit_cast<double>(numbers[static_cast<size_t>(i)]); });
				eng->add_function("numbers", [&numbers]() { return static_cast<int64_t>(numbers.size()); });
				eng->add_function("bits", [](double value) { return std::bit_cast<int64_t>(value); });
				eng->disassembly_sink([&](const std::string& listing, const std::string&) { listed += listing.find("== reg rounded (") != std::string::npos ? listing : ""; });
				check_eq(expected, eng->execute(source).as_string(), what);
			};
			answer("the interpreter", [](engine& eng) { eng.set_backend(backend_type::interpreter); });
			answer("the stack form", [](engine& eng) { eng.set_backend(backend_type::vm); jai::detail::engine_access::register_vm(eng, false); });
			answer("the register form", [](engine& eng) { eng.set_backend(backend_type::vm); jai::detail::engine_access::register_vm(eng, true); });
			listed.clear();
			answer("every body in registers", [this](engine& eng) { eng.set_backend(backend_type::vm); in_registers(eng); });
			check_true(listed.find("NARROW_F") != std::string::npos && listed.find("MATH_F") == std::string::npos, "a rounding is a word of its own: " + listed);
		});

		// A typed truncation of a float no int holds, and INT64_MIN's abs: the general form raises its own text in its own place, caught in the
		// body or not, in a loop's rotated test and with other operands still to be written
		test("a_typed_math_word_with_no_value_raises_as_the_general_form_does", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				string raises(int which, float z) {
					const int LOW = -BIG - 1;
					try {
						if (which == 0) { int a = math::abs(LOW + which); return `${a}`; }
						if (which == 1) { int a = math::itrunc(1.0e300 + z); return `${a}`; }
						if (which == 2) { int a = math::ifloor(math::sqrt(-1.0 + z)); return `${a}`; }
						if (which == 3) { int a = math::itrunc(1.0 / z); return `${a}`; }
						if (which == 4) { int a = math::itrunc(9223372036854775808.0 + z); return `${a}`; }
						if (which == 5) { int a = math::ifloor(-1.0 / z); return `${a}`; }
						if (which == 6) { int a = 7 + which * math::abs(LOW + which - 6); return `${a}`; }
						if (which == 7) { int a = math::ifloor(-9223372036854775809.0 * 2.0 + z); return `${a}`; }
						if (which == 8) { int total = 0; for (int i = 0; i < 3; ++i) { total += math::abs(LOW + 2 - i); } return `${total}`; }
						if (which == 9) { int n = 0; float f = 4.0e18; while (math::itrunc(f) > 0) { f = f * 2.0; n = n + 1; } return `${n}`; }
						return "none";
					} catch (e) { return `${which} raised ${e}`; }
					return "?";
				}
				string out = "";
				for (int w = 0; w < 11; ++w) { out += raises(w, 0.0) + "|"; }
				out;
			)";
			check_registers("raises", source, "", false, true);
			for (const char* call : {"math::itrunc(x * 1.0e300)", "math::ifloor(x / 0.0)", "math::abs(-9223372036854775807 - n)"}) {
				check_registers("deep", "int deep(float x, int n) { int a = n + 1; int b = a + " + std::string(call) + "; return b; }\nint outer(int n) { return deep(n * 2.0, n) + 1; }\nouter(1);", "", true, true);
			}
		});

		// math:: over operands of no proven kind: plain numbers take the kernel's answer in the loop, and a vector, text, an object, a bool, a
		// char, null and a bound reference take the source op, which answers or raises as it does on the stack
		test("a_math_call_over_unproven_operands_answers_as_the_general_form_does", [this]() {
			const std::string source = R"(
				enum E { a = 3, b = -4 }
				class P { int v = 5; P(int x) { v = x; } P operator-() { return P(-v); } }
				var any(int k) {
					if (k == 0) { return 3; } if (k == 1) { return -2.5; } if (k == 2) { return math::vec2(1.5, -2.5); } if (k == 3) { return "text"; }
					if (k == 4) { return P(4); } if (k == 5) { return E::b; } if (k == 6) { return 'c'; } if (k == 7) { return true; } if (k == 8) { return math::ivec3(1, -2, 3); }
					if (k == 9) { return null; } if (k == 10) { return math::color(0.25, 0.5, 0.75, 1.0); }
					return 9223372036854775807;
				}
				string one(int k) {
					var x = any(k);
					string s = "";
					try { s += `${math::abs(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::sqrt(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::floor(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::itrunc(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::ifloor(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::sign(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::round(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::is_nan(x)} ${math::is_inf(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::sin(x)} ${math::trunc(x)}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string two(int k, int j) {
					var x = any(k); var y = any(j);
					string s = "";
					try { s += `${math::min(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::max(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::pow(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::atan2(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::wrap_add(x, y)} ${math::wrap_mul(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::fmod(x, y)} ${math::hypot(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::distance(x, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::dot(x, y)}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string many(int k, int j, int l) {
					var x = any(k); var y = any(j); var z = any(l);
					string s = "";
					try { s += `${math::clamp(x, y, z)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::lerp(x, y, z)} ${math::mix(x, y, z)} ${math::unmix(x, y, z)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::wrap(x, y, z)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::mix_in(x, y, z, 2)} ${math::unmix_out(x, y, z, 2.0)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::distance(x, y, z, 1)} ${math::distance_squared(1, x, 2.5, y)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::remap(x, y, z, 0, 10.0)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${math::vec2(x, y)} ${math::vec3(x, y, z)} ${math::ivec2(x, 2)} ${math::color(0.5, 0.25, 0.125, 1.0)} ${math::vec4(x, y, z, 1)}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string refs(int n) {
					int i = -n; float f = -2.5 * n; var v = -n;
					int& ri = i; float& rf = f; var& rv = v;
					array<int> xs = [-3, 4, -5]; array<float> fs = [-1.5, 2.5]; array<var> vs = [-1, 2.5, math::vec2(3.0, -4.0)];
					string s = `${math::abs(ri)} ${math::abs(rf)} ${math::abs(rv)} ${math::sqrt(rf * rf)} ${math::min(ri, rv)} ${math::max(rf, ri)}`;
					for (int k = 0; k < 3; ++k) { s += ` ${math::abs(xs[k])} ${math::abs(vs[k])}`; }
					s += ` ${math::abs(fs[0])} ${math::floor(fs[1])} ${math::itrunc(fs[1])} ${math::min(xs[0], xs[1])} ${math::max(fs[0], fs[1])} ${math::pow(xs[1], 2)}`;
					return s;
				}
				string out = "";
				for (int k = 0; k < 12; ++k) { out += one(k) + ";" + two(k, 0) + ";" + two(1, k) + ";" + two(k, k) + "\n"; }
				out += many(0, 1, 0) + ";" + many(1, 0, 1) + ";" + many(0, 0, 0) + ";" + many(1, 1, 1) + ";" + many(2, 0, 1) + ";" + many(0, 3, 1) + ";" + many(2, 2, 2) + ";" + many(11, 0, 1) + ";" +
					many(5, 0, 1) + ";" + many(0, 1, 7) + "\n";
				out + refs(3);
			)";
			for (const char* body : {"one", "two", "many", "refs"}) {
				check_registers(body, source, "");
				const std::string listing = register_listing(body, source);
				check_true(listing.find("SCALAR_V") != std::string::npos && listing.find("stack MATH") == std::string::npos, std::string(body) + " keeps its math:: calls in the loop: " + listing);
			}
		});

		// cast<int>, cast<float> and cast<bool> of a value stay in the loop: a proven float truncates and a proven int widens as typed words,
		// whose results feed typed arithmetic, and every other operand converts where it stands or takes the general cast
		test("a_scalar_cast_converts_in_the_loop_and_keeps_its_kind", [this]() {
			const std::string source = R"(
				const int BIG = 9223372036854775807;
				string typed(int n, float x, bool b) {
					int a = cast<int>(x); float f = cast<float>(n); int same = cast<int>(n); float fsame = cast<float>(x); bool bb = cast<bool>(b);
					int bi = cast<int>(b); float bf = cast<float>(b); bool ib = cast<bool>(n); bool fb = cast<bool>(x);
					int sum = cast<int>(x * 2.5) + cast<int>(x) * 2; float g = cast<float>(n) / 4 + cast<float>(n * 3);
					return `${a} ${f} ${same} ${fsame} ${bb} ${bi} ${bf} ${ib} ${fb} ${sum} ${g} ${cast<int>(-x)} ${cast<float>(BIG)} ${cast<int>(cast<float>(n) * 0.5)}`;
				}
				string loops(int n) {
					float acc = 0.25; int cells = 0;
					for (int i = 0; i < n; ++i) { int ix = cast<int>(acc); cells += ix + cast<int>(acc * 0.5); acc = acc * 1.5 + cast<float>(i); }
					int j = 0;
					while (cast<int>(acc) > j * 1000) { j = j + 1; }
					return `${acc} ${cells} ${j}`;
				}
				string edge(float z) {
					float nan = math::sqrt(-1.0 + z); float inf = 1.0 / z; float nz = -0.0 + z * -1.0;
					return `${cast<int>(nz)} ${cast<bool>(nz)} ${cast<bool>(nan)} ${cast<bool>(inf)} ${cast<int>(-9223372036854775808.0 + z)} ${cast<int>(0.9999 + z)} ${cast<int>(-0.9999 + z)} ${cast<float>(-BIG - 1)} ${cast<int>(9.2e18 + z)}`;
				}
				typed(7, 2.75, true) + "|" + typed(-3, -2.75, false) + "|" + typed(0, 0.0, true) + "|" + loops(12) + "|" + edge(0.0);
			)";
			for (const char* body : {"typed", "loops", "edge"}) {
				check_registers(body, source, "");
				check_true(register_listing(body, source).find("stack CAST") == std::string::npos, std::string(body) + " casts in the loop: " + register_listing(body, source));
			}
			const std::string loops = register_listing("loops", source);
			check_true(loops.find("TO_INT") != std::string::npos && loops.find("I2F") != std::string::npos, "a float truncates and an int widens as typed words: " + loops);
			check_true(without_joins(loops).find("_VV") == std::string::npos && loops.find("SCALAR_V") == std::string::npos && loops.find("MOV_S s") == std::string::npos,
			           "a typed cast's result feeds typed arithmetic and lands in its local: " + loops);
		});

		// A typed cast of a float no int holds raises the general cast's text in its place, caught in the body or not
		test("a_typed_cast_of_a_float_no_int_holds_raises_as_the_general_cast_does", [this]() {
			const std::string source = R"(
				string raises(int which, float z) {
					try {
						if (which == 0) { int a = cast<int>(1.0e300 + z); return `${a}`; }
						if (which == 1) { int a = cast<int>(math::sqrt(-1.0 + z)); return `${a}`; }
						if (which == 2) { int a = cast<int>(1.0 / z); return `${a}`; }
						if (which == 3) { int a = cast<int>(-1.0 / z); return `${a}`; }
						if (which == 4) { int a = cast<int>(9223372036854775808.0 + z); return `${a}`; }
						if (which == 5) { int a = 3 + which * cast<int>(-9.3e18 + z); return `${a}`; }
						if (which == 6) { int n = 0; float f = 4.0e18; while (cast<int>(f) > 0) { f = f * 2.0; n = n + 1; } return `${n}`; }
						return "none";
					} catch (e) { return `${which} raised ${e}`; }
					return "?";
				}
				string out = "";
				for (int w = 0; w < 8; ++w) { out += raises(w, 0.0) + "|"; }
				out;
			)";
			check_registers("raises", source, "", false, true);
			check_registers("deep", "int deep(float x, int n) { int a = n + 1; int b = a + cast<int>(x * 1.0e300); return b; }\nint outer(int n) { return deep(n * 2.0, n) + 1; }\nouter(1);", "", true, true);
		});

		// A scalar cast over an operand of no proven kind: an int, a float, a bool and an enum's value convert where they stand, and text, a
		// char, an object with a conversion, null, a vector, a flags value into a bool and a float no int holds take the general cast. The casts
		// that are no scalar conversion (a class, a handle, an enum, a char, a string, a reference) are the general cast's as before
		test("a_scalar_cast_over_an_unproven_operand_answers_as_the_general_cast_does", [this]() {
			const std::string source = R"(
				enum E { a = 3, b = -4 }
				enum_flags Perm { read, write, exec }
				class P { int v = 5; P(int x) { v = x; } int to_int() { return v * 2; } }
				class Animal { string name = "a"; }
				class Dog : Animal { int legs = 4; }
				var any(int k) {
					if (k == 0) { return 3; } if (k == 1) { return -2.75; } if (k == 2) { return true; } if (k == 3) { return "42"; } if (k == 4) { return 'c'; }
					if (k == 5) { return E::b; } if (k == 6) { return P(4); } if (k == 7) { return null; } if (k == 8) { return math::vec2(1.5, -2.5); }
					if (k == 9) { return 1.0e300; } if (k == 10) { return Perm::write; } if (k == 11) { return false; } if (k == 12) { return "x"; } if (k == 13) { return 0; } if (k == 14) { return 0.0; }
					return 9223372036854775807;
				}
				string one(int k) {
					var x = any(k);
					string s = "";
					try { s += `${cast<int>(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${cast<float>(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${cast<bool>(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${cast<string>(x)} `; } catch (e) { s += `E:${e} `; }
					try { s += `${cast<int>(cast<char>(x))} `; } catch (e) { s += `E:${e} `; }
					try { int i = cast<int>(x); float f = cast<float>(x); s += `${i + 1} ${f * 2.0} ${cast<int>(x) + 1} ${cast<float>(x) + 0.5}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string refs(int n) {
					int i = n; float f = n * 1.5; var v = n * 2.5; bool b = n > 2;
					int& ri = i; float& rf = f; var& rv = v; bool& rb = b;
					array<int> xs = [3, -4]; array<float> fs = [1.5, -2.5]; array<var> vs = [7, 2.5, true, -0.5];
					string s = `${cast<float>(ri)} ${cast<int>(rf)} ${cast<int>(rv)} ${cast<int>(rb)} ${cast<bool>(ri)}`;
					for (int k = 0; k < 2; ++k) { s += ` ${cast<float>(xs[k])} ${cast<int>(fs[k])} ${cast<int>(xs[k])} ${cast<bool>(fs[k])}`; }
					for (int k = 0; k < 4; ++k) { s += ` ${cast<int>(vs[k])}`; }
					return s;
				}
				string others(int n) {
					Dog d = Dog(); shared_ptr<Dog> h = make_shared<Dog>(); shared_ptr<Animal> base = h;
					Animal copy = cast<Animal>(d); shared_ptr<Dog> back = cast<shared_ptr<Dog>>(base); auto dyn = dynamic_cast<Dog>(base);
					E e = cast<E>(3); int ei = cast<int>(e); float ef = cast<float>(E::b); string es = cast<string>(e);
					int x = n; int& r = cast<int&>(x); r = r + 5;
					string s = `${copy.name} ${back.legs} ${dyn != null} ${e} ${ei} ${ef} ${es} ${x} ${cast<int>('a')} ${cast<int>(cast<char>(66))} ${cast<string>(n)}`;
					try { E bad = cast<E>(n + 100); s += ` ${bad}`; } catch (err) { s += ` E:${err}`; }
					try { s += ` ${cast<int>("12")}`; } catch (err) { s += ` E:${err}`; }
					return s;
				}
				string out = "";
				for (int k = 0; k < 16; ++k) { out += one(k) + "\n"; }
				out + refs(3) + "\n" + refs(0) + "\n" + others(4);
			)";
			for (const char* body : {"one", "refs", "others"}) { check_registers(body, source, ""); }
			const std::string one = register_listing("one", source);
			check_true(one.find("= cast ") != std::string::npos && one.find("SCALAR_V") != std::string::npos, "an unproven operand's scalar cast has its word: " + one);
			check_eq(size_t{2}, count_of(one, "stack CAST"), "only the casts to string and to char are no scalar conversion: " + one);
		});

		// ++ and -- on a local that is no proven int (a var's, a float's, an auto's) step where the local holds a plain number and keep its
		// stamp; a char, an enum's value, a bool, text, null, a vector and an object with the operator take the source op, and so does a name
		test("a_step_on_a_local_of_no_proven_int_stays_in_the_loop", [this]() {
			const std::string source = R"(
				enum E { a = 3, b = -4 }
				enum_flags Perm { read, write, exec }
				class C { int v = 5; C(int x) { v = x; } C operator++() { v += 10; return this; } C operator++(int) { C old = C(v); v += 100; return old; } }
				int counter = 10;
				float level = 1.5;
				var loose = 7;
				var any(int k) {
					if (k == 0) { return 3; } if (k == 1) { return -2.5; } if (k == 2) { return true; } if (k == 3) { return "text"; } if (k == 4) { return 'c'; }
					if (k == 5) { return E::b; } if (k == 6) { return C(4); } if (k == 7) { return null; } if (k == 8) { return math::vec2(1.5, -2.5); }
					if (k == 9) { return 9223372036854775807; } if (k == 10) { return Perm::write; } if (k == 11) { return -9223372036854775807 - 1; } if (k == 12) { return math::ivec2(3, -4); }
					return 0.0;
				}
				string steps(int n) {
					var i = n; var f = n * 0.5; float g = 1.25; auto a = n * 2; auto h = 0.75;
					string s = "";
					for (var k = 0; k < 3; ++k) { s += `${k}`; }
					for (var k = 3; k > 0; k--) { s += `${k}`; }
					i++; ++i; i--; f++; --f; f--; g++; ++g; g--; a++; --a; a++; h--; h++; ++h;
					var x = i++; var y = ++i; var z = f--; var w = --f; float gg = g++; float gh = ++g; auto aa = a--; auto ab = --a;
					return `${s} ${i} ${f} ${g} ${a} ${h} ${x} ${y} ${z} ${w} ${gg} ${gh} ${aa} ${ab} ${i++ + ++i} ${g-- - --g}`;
				}
				string kinds(int k) {
					var v = any(k);
					string s = "";
					try { v++; s += `${v} `; } catch (e) { s += `E:${e} `; }
					try { var old = v++; s += `${old} ${v} `; } catch (e) { s += `E:${e} `; }
					try { var now = ++v; s += `${now} ${v} `; } catch (e) { s += `E:${e} `; }
					try { --v; v--; s += `${v} ${--v} ${v--}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string names(int n) {
					string s = "";
					for (int i = 0; i < n; ++i) { counter++; ++level; loose++; --counter; counter++; }
					s += `${counter} ${level} ${loose} ${counter++} ${++counter} ${level--} ${--level} ${loose--} ${--loose}`;
					::counter++; ++::counter;
					return s + ` ${counter}`;
				}
				string refs(int n) {
					int i = n; float f = n * 0.5; var v = n; int& ri = i; float& rf = f; var& rv = v;
					array<int> xs = [1, 2]; array<float> fs = [0.5]; array<var> vs = [1, 2.5];
					ri++; ++rf; rv--; xs[0]++; ++xs[1]; fs[0]--; vs[0]++; --vs[1];
					auto bump = [&i, &f]() { i++; ++f; return i; };
					int b = bump() + bump();
					for (int k = 0; k < 2; k++) { i++; f--; }
					return `${i} ${f} ${v} ${ri++} ${++rf} ${rv--} ${xs[0]} ${xs[1]} ${fs[0]} ${vs[0]} ${vs[1]} ${b}`;
				}
				string over(int which) {
					const int BIG = 9223372036854775807;
					try {
						if (which == 0) { var v = BIG; v++; return `${v}`; }
						if (which == 1) { var v = -BIG - 1; --v; return `${v}`; }
						if (which == 2) { var v = BIG; var w = ++v; return `${w}`; }
						if (which == 3) { var v = BIG - 1; v++; var w = v--; return `${v} ${w}`; }
						if (which == 4) { counter = BIG; counter++; return `${counter}`; }
						return "none";
					} catch (e) { counter = 0; return `${which} raised ${e}`; }
					return "?";
				}
				string out = steps(5) + "|" + steps(-2) + "\n";
				for (int k = 0; k < 14; ++k) { out += kinds(k) + "\n"; }
				out += names(3) + "|" + names(1) + "|" + refs(4) + "\n";
				for (int w = 0; w < 6; ++w) { out += over(w) + "|"; }
				out;
			)";
			for (const char* body : {"steps", "kinds", "names", "refs", "over"}) { check_registers(body, source, ""); }
			const std::string steps = register_listing("steps", source);
			check_true(steps.find("STEP_V") != std::string::npos && steps.find("stack INCDEC") == std::string::npos, "a var's, a float's and an auto's step have their word: " + steps);
			check_true(register_listing("kinds", source).find("stack INCDEC") == std::string::npos, "the step's word runs the source op for a value it has no row for");
		});

		// Unary - and ~ over a value of no proven kind take the operator's scalar rows where the value stands; a char, a flags value, a
		// vector, an object with the operator and an overflow take the source op. A proven int's complement is typed
		test("a_unary_operator_over_an_unproven_operand_stays_in_the_loop", [this]() {
			const std::string source = R"(
				enum E { a = 3, b = -4 }
				enum_flags Perm { read, write, exec }
				class C { int v = 5; C(int x) { v = x; } C operator-() { return C(-v); } C operator~() { return C(v + 1000); } bool to_bool() { return v > 0; } }
				var any(int k) {
					if (k == 0) { return 3; } if (k == 1) { return -2.5; } if (k == 2) { return true; } if (k == 3) { return "text"; } if (k == 4) { return 'c'; }
					if (k == 5) { return E::b; } if (k == 6) { return C(4); } if (k == 7) { return null; } if (k == 8) { return math::vec2(1.5, -2.5); }
					if (k == 9) { return 9223372036854775807; } if (k == 10) { return Perm::write; } if (k == 11) { return -9223372036854775807 - 1; } if (k == 12) { return math::ivec2(3, -4); }
					return 0.0;
				}
				string unary(int k) {
					var v = any(k);
					string s = "";
					try { s += `${-v} `; } catch (e) { s += `E:${e} `; }
					try { s += `${~v} `; } catch (e) { s += `E:${e} `; }
					try { s += `${!v} `; } catch (e) { s += `E:${e} `; }
					try { s += `${+v} `; } catch (e) { s += `E:${e} `; }
					try { var m = -v; var t = ~v; s += `${m} ${t}`; } catch (e) { s += `E:${e}`; }
					return s;
				}
				string typed(int n, float x, bool b) {
					int m = -n; int t = ~n; float y = -x; bool c = !b; int tt = ~(n * 3) + ~~n; int acc = 0;
					for (int i = 0; i < 4; ++i) { acc += ~i ^ (i << 2); acc = acc + -i; }
					array<int> xs = [n, -n]; int e = -xs[0] + ~xs[1];
					return `${m} ${t} ${y} ${c} ${tt} ${acc} ${e} ${-(-x)} ${~t}`;
				}
				string over(int which) {
					const int BIG = 9223372036854775807;
					try {
						if (which == 0) { var v = -BIG - 1; var m = -v; return `${m}`; }
						if (which == 1) { int v = -BIG - 1; int m = -v; return `${m}`; }
						if (which == 2) { var v = -BIG - 1; return `${~v} ${~BIG}`; }
						return "none";
					} catch (e) { return `${which} raised ${e}`; }
					return "?";
				}
				string out = "";
				for (int k = 0; k < 14; ++k) { out += unary(k) + "\n"; }
				out + typed(5, 2.5, true) + "|" + typed(-7, -0.0, false) + "|" + over(0) + "|" + over(1) + "|" + over(2) + "|" + over(3);
			)";
			for (const char* body : {"unary", "typed", "over"}) { check_registers(body, source, ""); }
			const std::string unary = register_listing("unary", source);
			check_true(unary.find("= unary ") != std::string::npos, "- and ~ over an unproven operand have their word: " + unary);
			check_eq(size_t{1}, count_of(unary, "stack UNARY"), "only unary plus keeps no register form: " + unary);
			const std::string typed = register_listing("typed", source);
			check_true(typed.find("stack UNARY") == std::string::npos && typed.find("BIT_XOR_II") != std::string::npos, "a proven int's complement in a loop is its exclusive or with the ones: " + typed);
		});

		// A math:: constructor called with no arguments has no operand to judge: the kernel builds its value in the loop
		test("a_math_constructor_with_no_arguments_stays_in_the_loop", [this]() {
			const std::string source = R"(
				class Look { math::color light; math::vec2 at; math::ivec3 cell; }
				string made(int n) {
					math::vec2 a = math::vec2(); math::vec3 b = math::vec3(); math::color c = math::color(); var d = math::ivec2();
					Look look = Look();
					string s = "";
					for (int i = 0; i < n; ++i) { math::vec2 step = math::vec2(); step.x = i; a = a + step; s += `${math::ivec3()}`; }
					return `${a} ${b} ${c} ${d} ${look.light} ${look.at} ${look.cell} ${s}`;
				}
				made(3);
			)";
			check_registers("made", source, "");
			const std::string listing = register_listing("made", source);
			check_true(listing.find("stack MATH") == std::string::npos && listing.find("SCALAR_V") != std::string::npos, "the constructors have their word: " + listing);
		});

		// dynamic_cast<T>(e) over a handle stays in the loop: a handle to a T or a subclass comes back under T's type and any other as T's
		// null. A class value (a handle to its copy), a weak handle, null, a value that is no object and the last holder of an object turned
		// away take the general cast
		test("a_dynamic_cast_of_a_handle_stays_in_the_loop", [this]() {
			const std::string source = R"(
				string LOG = "";
				class Entity { int id = 0; bool alive = true; Entity(int i) { id = i; } string kind() { return "entity"; } ~Entity() { LOG += `~${id}`; } }
				class Plant : Entity { int energy = 5; Plant(int i) : Entity(i) {} override string kind() { return "plant"; } }
				class Animal : Entity { int legs = 4; Animal(int i) : Entity(i) {} override string kind() { return "animal"; } }
				class Herbivore : Animal { Herbivore(int i) : Animal(i) {} override string kind() { return "herbivore"; } }
				class Rock { int weight = 9; }
				string handles(array<shared_ptr<Entity>>& all) {
					string s = "";
					for (auto& other : all) {
						if (auto plant = dynamic_cast<Plant>(other)) { plant.energy += 1; s += `P${plant.id}:${plant.energy} `; }
						if (auto animal = dynamic_cast<Animal>(other)) { s += `A${animal.id}:${animal.legs}:${animal.kind()} `; }
						if (other.alive && dynamic_cast<Herbivore>(other)) { s += `H${other.id} `; }
						if (!dynamic_cast<Entity>(other)) { s += "never "; }
						auto same = dynamic_cast<Entity>(other); s += `${same.id == other.id}`;
					}
					return s;
				}
				string odd(int n) {
					shared_ptr<Entity> none; shared_ptr<Entity> held = make_shared<Herbivore>(40 + n); weak_ptr<Entity> weak = held; weak_ptr<Entity> gone;
					Plant value = Plant(50 + n); var loose = n; var text = "t"; var rock = make_shared<Rock>();
					string s = `${dynamic_cast<Plant>(none) == null} ${dynamic_cast<Animal>(held) != null} ${dynamic_cast<Plant>(held) == null}`;
					auto locked = dynamic_cast<Herbivore>(weak); s += ` ${locked != null} ${dynamic_cast<Plant>(gone) == null}`;
					var boxed = value; auto copy = dynamic_cast<Plant>(boxed); copy.energy = 99; s += ` ${value.energy} ${boxed.energy} ${copy.energy}`;
					if (dynamic_cast<Plant>(boxed)) { s += " boxed-is-plant"; }
					if (dynamic_cast<Entity>(value)) { s += " value-is-entity"; }
					s += ` ${dynamic_cast<Plant>(loose) == null} ${dynamic_cast<Plant>(text) == null} ${dynamic_cast<Entity>(rock) == null}`;
					var lone = make_shared<Animal>(60 + n); s += ` ${dynamic_cast<Plant>(lone) == null}`;
					var made = make_shared<Herbivore>(70 + n); auto fresh = dynamic_cast<Animal>(made); s += ` ${fresh.kind()}`;
					return s + " " + LOG;
				}
				array<shared_ptr<Entity>> all = [make_shared<Plant>(1), make_shared<Herbivore>(2), make_shared<Animal>(3), make_shared<Entity>(4), make_shared<Plant>(5)];
				handles(all) + "|" + handles(all) + "|" + odd(1) + "|" + odd(2) + "|" + LOG;
			)";
			for (const char* body : {"handles", "odd"}) { check_registers(body, source, ""); }
			const std::string handles = register_listing("handles", source);
			check_true(handles.find("DYN_CAST") != std::string::npos && handles.find("stack CAST") == std::string::npos, "each dynamic_cast has its word: " + handles);
		});

		// The word keeps nothing of the classes it meets: after a reload swaps a base, the next cast asks the class as it stands
		test("a_dynamic_cast_asks_the_live_class_after_a_reload", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(class A { int a = 1; } class B { int b = 2; } class D : A { int dv = 3; }
					function casts(var h, int rounds) -> string {
						string out = "";
						for (int i = 0; i < rounds; ++i) { if (dynamic_cast<B>(h)) { out += "B,"; } else { out += "-,"; } if (auto a = dynamic_cast<A>(h)) { out += "A,"; } }
						return out;
					}
					shared_ptr<D> hd = make_shared<D>();
					casts(hd, 3);)",
				R"(class D : B { int dv = 3; } casts(hd, 4) + "|" + casts(make_shared<D>(), 2);)",
				R"(class D : A { int dv = 3; } casts(hd, 2);)"});
			check_eq(0ull, exits, "a dynamic_cast predicts no kind");
		});

		test("elem_place_decl_and_range_for", [this]() {
			check_registers("run", R"(
				class Instr {
					int op;
					int a;
					int b;
				}
				class Ent {
					int hp;
					bool alive;
					Ent(int h, bool a) { hp = h; alive = a; }
					int step(int d) {
						hp += d;
						if (hp > 50) { alive = false; }
						return hp;
					}
				}
				int sum_pair(const Instr& x, const Instr& y) {
					return x.op * 100 + x.a + y.b;
				}
				string run() {
					array<Instr> code;
					for (int i = 0; i < 30; i++) {
						code.push(Instr{i % 4, i * 2, i * 3});
					}
					int acc = 0;
					for (int pc = 0; pc < code.size(); pc++) {
						const Instr& ins = code[pc];
						acc += ins.op + ins.a + ins.b;
						if (pc + 1 < code.size()) {
							acc += sum_pair(ins, code[pc + 1]);
						}
						// Force inline buffer growth while ins is live
						if (pc == 5) {
							for (int k = 0; k < 40; k++) { code.push(Instr{1, k, k}); }
							acc += ins.a * 10;
						}
					}
					array<shared_ptr<Ent>> es;
					for (int i = 0; i < 20; i++) {
						es.push(new Ent(i * 4, true));
					}
					int eacc = 0;
					for (auto& e : es) {
						if (!e.alive) { continue; }
						eacc += e.step(7);
					}
					for (auto& e : es) {
						if (!e.alive) { e = new Ent(1, true); }
					}
					int alive_count = 0;
					for (auto& e : es) {
						if (e.alive) { alive_count += 1; }
					}
					return `${acc}:${eacc}:${alive_count}:${code.size()}`;
				}
				run();
			)", "");
		});

		test("elem_place_base_ref_and_views_remain", [this]() {
			check_registers("run", R"(
				class Base {
					int x = 1;
				}
				class Derived : Base {
					int y = 2;
				}
				int read_base(Base& b) {
					b.x += 10;
					return b.x;
				}
				array<Base> make_tmp() {
					array<Base> a;
					a.push(Base{42});
					return a;
				}
				string run() {
					array<Derived> ds;
					for (int i = 0; i < 6; i++) {
						Derived d;
						d.x = i;
						d.y = i * 5;
						ds.push(d);
					}
					int s = 0;
					for (int i = 0; i < ds.size(); i++) {
						s += read_base(ds[i]);
					}
					string err = "none";
					try {
						const Base& dead = make_tmp()[0];
						s += dead.x;
					} catch (var e) {
						err = "caught";
					}
					return `${s}:${ds[3].x}:${err}`;
				}
				run();
			)", "");
		});

		test("elem_ref_follows_across_mutations_and_raises_on_removal", [this]() {
			check_registers("run", R"(
				class Item { int id = 0; int val = 0; Item(int a, int b) { id = a; val = b; } }
				class Base { int id = 0; Base(int a) { id = a; } }
				class Sub : Base { int extra = 0; Sub(int a, int e) : Base(a) { extra = e; } }

				int touch_ref(Item& it, array<Item>& arr, int mode) {
					if (mode == 0) {
						for (int k = 0; k < 40; k++) { arr.push(Item(100 + k, k)); }
					} else if (mode == 1) {
						arr.insert(0, Item(900, 9));
						arr.insert(1, Item(901, 8));
					} else if (mode == 2) {
						arr.remove(0);
					}
					it.val += 10;
					return it.id * 1000 + it.val;
				}

				string run() {
					string out = "";
					// 1. Inline class array: follow across grow, insert before/at, remove before, remove_if, slice; raise on own removal
					array<Item> items = [Item(1, 10), Item(2, 20), Item(3, 30), Item(4, 40), Item(5, 50)];
					Item& r = items[2];
					int& rv = items[2].val;
					out += `${touch_ref(r, items, 0)}|`;
					out += `${r.id}:${r.val}:${rv}|`;
					out += `${touch_ref(r, items, 1)}|`;
					out += `${r.id}:${r.val}:${rv}|`;
					out += `${touch_ref(r, items, 2)}|`;
					items.remove_if([](const Item& x) { return x.id >= 100 || x.id == 1 || x.id == 901; });
					r.val += 5;
					out += `${r.id}:${r.val}:${rv}:${items.size()}|`;
					items.slice(1, 3);
					out += `${r.id}:${r.val}:${rv}:${items.size()}|`;
					items.remove(0);
					try { out += `${r.val}`; } catch (e) { out += `[${e}]`; }
					try { out += `${rv}`; } catch (e) { out += `[${e}]`; }

					// 2. Boxed polymorphic array + filter + pop + resize + clear
					array<Base> bs = [Base(1), Sub(2, 20), Base(3), Sub(4, 40)];
					Base& br = bs[2];
					bs.insert(0, Base(9));
					bs.filter([](const Base& x) { return x.id != 1; });
					out += `|${br.id}`;
					bs.resize(2);
					try { out += `${br.id}`; } catch (e) { out += `[${e}]`; }

					// 3. Scalar array: insert, remove before, filter, slice, pop, clear
					array<int> xs = [10, 20, 30, 40, 50];
					int& x3 = xs[3];
					xs.insert(0, 1);
					xs.insert(2, 2);
					xs.remove(1);
					x3 += 7;
					xs.filter([](int v) { return v != 2 && v != 20; });
					xs.slice(1, 4);
					out += `|${x3}`;
					xs.clear();
					try { x3 = 99; } catch (e) { out += `[${e}]`; }
					return out;
				}
				run();
			)", "3040|3:40:40|3050|3:50:50|3060|3:65:65:4|3:65:65:2|[Reference to a removed array element][Reference to a removed array element]|3[Reference to a removed array element]|47[Reference to a removed array element]");
		});

		// Register-level leaf inliner (Stage 1): free-function live reload mid-loop, return-type change, and sandbox rollback
		test("inlined_leaf_redeclared_while_caller_is_live_and_with_changed_return_type", [this]() {
			const std::string base_src = R"(
				int leaf(int x) { return x * 2 + 1; }
				int drive(int n) {
					int s = 0;
					for (int i = 0; i < n; i++) {
						s += leaf(i);
						if (i == 2) { do_reload(); }
					}
					return s;
				}
			)";
			// Verify leaf actually inlines (slow twin sits under kind exits, no CALL_DIRECT to leaf in body)
			const std::string listing = register_listing("drive",
				"void do_reload() {}\n" + base_src + "\ndrive(5);");
			const size_t exits_pos = listing.find("kind exits:");
			check_true(exits_pos != std::string::npos, "drive has slow twin section: " + listing);
			const std::string body_part = listing.substr(0, exits_pos);
			const std::string twin_part = listing.substr(exits_pos);
			check_true(body_part.find("CALL_DIRECT") == std::string::npos || body_part.find("leaf(") == std::string::npos,
				"leaf is inlined in drive's body: " + body_part);
			check_true(twin_part.find("leaf(") != std::string::npos, "leaf has an out-of-line slow twin: " + twin_part);

			// Live reload mid-loop: iterations 0,1,2 run old leaf (1+3+5=9); callback reloads leaf -> iterations 3,4 run new leaf (300+400=700)
			auto run_live = [&](backend_type bt, bool reg) {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (reg) { in_registers(*eng); }
				eng->add_function("do_reload", [e = eng.get()]() {
					e->execute("int leaf(int x) { return x * 100; }");
				});
				eng->execute(base_src);
				const int64_t r1 = eng->execute("drive(5);").as_int();
				// Sandbox rollback test: snapshot before second reload, reload leaf, verify new, rollback, verify pre-snapshot
				auto sb = eng->snapshot();
				eng->execute("int leaf(int x) { return x + 1000; }");
				const int64_t r2 = eng->execute("leaf(7);").as_int();
				sb.rollback();
				const int64_t r3 = eng->execute("drive(2);").as_int();
				return std::to_string(r1) + "|" + std::to_string(r2) + "|" + std::to_string(r3);
			};
			const std::string expected_live = run_live(backend_type::interpreter, false);
			check_eq(std::string("709|1007|100"), expected_live);
			check_eq(expected_live, run_live(backend_type::vm, true), "live reload + rollback parity");

			// Reload changing return type (float -> string) on a caller that predicted float
			auto run_retype = [&](backend_type bt, bool reg) {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (reg) { in_registers(*eng); }
				eng->execute(R"(
					float scale(int x) { return x * 0.5; }
					string fmt(int x) { return `${scale(x)}`; }
				)");
				const std::string a = eng->execute("fmt(4);").as_string();
				eng->execute(R"(string scale(int x) { return `S${x}`; })");
				const std::string b = eng->execute("fmt(4);").as_string();
				return a + "|" + b;
			};
			const std::string expected_retype = run_retype(backend_type::interpreter, false);
			check_eq(std::string("2.0|S4"), expected_retype);
			check_eq(expected_retype, run_retype(backend_type::vm, true), "return-type-changing reload parity");
		});

		// Sibling method inlining: GUARD_CLASS routes subclass overrides with 0 kind exits, and live class reload mid-loop invalidates
		test("inlined_sibling_method_override_and_live_class_reload", [this]() {
			const std::string cls_src = R"(
				class Base {
					int x = 10;
					int helper(int k) { return x + k; }
					int run(int n) {
						int s = 0;
						for (int i = 0; i < n; i++) {
							s += helper(i);
							if (i == 2) { on_mid(); }
						}
						return s;
					}
				}
			)";
			const std::string listing = register_listing("run", "void on_mid() {}\n" + cls_src + "\nBase().run(4);");
			check_true(listing.find("GUARD_CLASS") != std::string::npos, "sibling call emits GUARD_CLASS: " + listing);

			// Subclass override must stay in register form with 0 kind exits
			const unsigned long long exits = kind_exits_over({
				"void on_mid() {}\n" + cls_src + "\nBase().run(5);",
				R"(class Sub : Base { int helper(int k) override { return x * 10 + k; } } `${Base().run(5)}|${Sub().run(5)}`;)"
			});
			check_eq(0ull, exits, "subclass override routes through GUARD_CLASS with 0 kind exits");

			// Live class reload mid-loop inside Base::run
			auto run_live_cls = [&](backend_type bt, bool reg) {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (reg) { in_registers(*eng); }
				eng->add_function("on_mid", [e = eng.get()]() {
					e->execute(R"(
						class Base {
							int x = 10;
							int helper(int k) { return x * 100 + k; }
							int run(int n) {
								int s = 0;
								for (int i = 0; i < n; i++) { s += helper(i); }
								return s;
							}
						}
					)");
				});
				eng->execute(cls_src);
				return eng->execute("Base().run(5);").as_int();
			};
			const int64_t expected_cls = run_live_cls(backend_type::interpreter, false);
			// i=0,1,2: (10+0)+(10+1)+(10+2)=33; reload; i=3,4: (1000+3)+(1000+4)=2007 => 2040
			check_eq(int64_t{2040}, expected_cls);
			check_eq(expected_cls, run_live_cls(backend_type::vm, true), "live class reload mid-loop parity");
		});

		// Free function called from inside a method must guard against subclass or reload adding a shadowing member
		test("inlined_free_fn_in_method_shadowed_by_subclass_or_reload", [this]() {
			const unsigned long long exits = kind_exits_over({
				R"(
					int tag(int k) { return k + 1; }
					class Box {
						int go(int n) {
							int s = 0;
							for (int i = 0; i < n; i++) { s += tag(i); }
							return s;
						}
					}
					Box b = Box();
					`${b.go(4)}`;
				)",
				R"(
					class SubBox : Box { int tag(int k) { return k + 100; } }
					`${b.go(4)}|${SubBox().go(4)}`;
				)",
				R"(
					int tag(int k) { return k + 50; }
					`${b.go(4)}|${SubBox().go(4)}`;
				)",
				R"(
					class Box {
						int tag(int k) { return k + 1000; }
						int go(int n) {
							int s = 0;
							for (int i = 0; i < n; i++) { s += tag(i); }
							return s;
						}
					}
					`${b.go(4)}|${Box().go(4)}`;
				)"
			});
			check_eq(0ull, exits, "free fn in method shadowed by subclass/reload takes 0 kind exits");
		});

		// Runtime error inside an inlined leaf preserves exact error text and stack trace (callee line over caller call line)
		test("inlined_leaf_runtime_error_preserves_exact_stack_trace_and_message", [this]() {
			const std::string div_src =
				"int bad_div(int a, int b) {\n"
				"    return a / b;\n"
				"}\n"
				"int caller(int x) {\n"
				"    return bad_div(10, x);\n"
				"}\n"
				"`${caller(2)} ${caller(0)}`;\n";
			check_registers("caller", div_src, "", true);

			const std::string ovf_src =
				"int dec_one(int a) {\n"
				"    return a - 1;\n"
				"}\n"
				"int run_ovf(int x) {\n"
				"    return dec_one(x);\n"
				"}\n"
				"int lo = -9223372036854775807 - 1;\n"
				"`${run_ovf(5)} ${run_ovf(lo)}`;\n";
			check_registers("run_ovf", ovf_src, "", true);
		});

		// Debugger breakpoint inside an inlined leaf routes through slow twin (Hooked loop) and stops at callee's line
		test("inlined_leaf_debugger_breakpoint_and_frames", [this]() {
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			in_registers(*eng);
			const std::string src =
				"int leaf(int x) {\n"        // line 1
				"    return x * 3 + 1;\n"    // line 2
				"}\n"                        // line 3
				"int drive(int n) {\n"       // line 4
				"    int s = 0;\n"           // line 5
				"    for (int i = 0; i < n; i++) {\n" // line 6
				"        s += leaf(i);\n"    // line 7
				"    }\n"                    // line 8
				"    return s;\n"            // line 9
				"}\n";                       // line 10
			eng->execute(src);
			// Warm run first without debugger so drive compiles with leaf inlined
			check_eq(int64_t{12}, eng->execute("drive(3);").as_int());

			auto& dbg = eng->debugger();
			std::mutex m;
			std::condition_variable cv;
			bool stopped = false;
			jai::debug::stop_info last;
			dbg.set_on_stopped([&](const jai::debug::stop_info& si) {
				std::lock_guard<std::mutex> lk(m);
				last = si;
				stopped = true;
				cv.notify_all();
			});
			dbg.set_breakpoints("<script>", {2});
			dbg.set_enabled(true);

			int64_t dbg_result = 0;
			std::thread th([&] { dbg_result = eng->execute("drive(3);").as_int(); });
			{
				std::unique_lock<std::mutex> lk(m);
				check_true(cv.wait_for(lk, std::chrono::seconds(5), [&] { return stopped; }), "breakpoint inside inlined leaf stopped");
				stopped = false;
			}
			check_eq(std::string("breakpoint"), last.reason);
			check_eq(2, last.line);
			dbg.set_breakpoints("<script>", {});
			dbg.resume();
			th.join();
			dbg.set_enabled(false);
			check_eq(int64_t{12}, dbg_result);
		});

		// Object-method inlining (Commit 2): value and const-ref receivers, this.field scalar / array[i] / .size()/.empty(),
		// OOB bail with exact stack trace, subclass override (0 kind exits), and live class reload mid-loop
		test("inlined_object_method_value_ref_array_builtin_and_reload", [this]() {
			const std::string grid_src = R"(
				class Grid {
					int w = 4;
					array<int> cost = [1, 0, 2, 1, 1, 0, 1, 3];
					int heuristic(int a, int b) {
						return math::abs((a % w) - (b % w)) + math::abs((a / w) - (b / w));
					}
					bool passable(int cell) { return cost[cell] > 0; }
				}
				class Bag {
					array<int> data = [10, 20, 30];
					bool empty() { return data.empty(); }
					int size() { return data.size(); }
				}
				int scan(const Grid& g, int n) {
					Bag b = Bag();
					int s = 0;
					for (int i = 0; i < n; i++) {
						if (!b.empty()) { s += b.size(); }
						if (g.passable(i % 8)) { s += g.heuristic(i % 8, 7); }
						if (i == 2) { on_mid(); }
					}
					return s;
				}
			)";
			const std::string listing = register_listing("scan", "void on_mid() {}\n" + grid_src + "\nGrid g = Grid(); scan(g, 5);");
			const std::string body = listing.substr(0, listing.find("kind exits:"));   // the calls a failed guard takes stand behind it
			check_true(body.find("GUARD_CLASS") != std::string::npos && body.find("CALL_METHOD") == std::string::npos,
				"object methods stand in the call's place behind GUARD_CLASS: " + listing);

			// Subclass override via const Grid& parameter routes through GUARD_CLASS with 0 kind exits
			const unsigned long long exits = kind_exits_over({
				"void on_mid() {}\n" + grid_src + "\nGrid g = Grid(); `${scan(g, 6)}`;",
				R"(class SubGrid : Grid { int heuristic(int a, int b) override { return (a + b) * 10; } }
				   SubGrid sg = SubGrid(); `${scan(g, 6)}|${scan(sg, 6)}`;)"
			});
			check_eq(0ull, exits, "object-method subclass override takes 0 kind exits");

			// Out-of-bounds inside inlined passable() bails cleanly to slow twin with exact error & stack trace
			const std::string oob_src =
				"class Grid {\n"
				"    array<int> cost = [1, 0, 2];\n"
				"    bool passable(int cell) { return cost[cell] > 0; }\n"
				"}\n"
				"bool probe(const Grid& g, int idx) {\n"
				"    return g.passable(idx);\n"
				"}\n"
				"Grid g = Grid();\n"
				"`${probe(g, 2)} ${probe(g, 99)}`;\n";
			check_registers("probe", oob_src, "", true);

			// Live class reload mid-loop inside scan(g, 5)
			auto run_live = [&](backend_type bt, bool reg) {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (reg) { in_registers(*eng); }
				eng->add_function("on_mid", [e = eng.get()]() {
					e->execute(R"(
						class Grid {
							int w = 4;
							array<int> cost = [1, 0, 2, 1, 1, 0, 1, 3];
							int heuristic(int a, int b) { return 1000 + a + b; }
							bool passable(int cell) { return cost[cell] > 0; }
						}
					)");
				});
				eng->execute(grid_src);
				return eng->execute("Grid g = Grid(); scan(g, 5);").as_int();
			};
			const int64_t expected_live = run_live(backend_type::interpreter, false);
			check_eq(expected_live, run_live(backend_type::vm, true), "live object-method class reload parity");
		});

		test("inlined_leaf_falloff_return_releases_receiver_and_returns_null", [this]() {
			check_registers("<lambda>", R"(
				[[warn_mode]];
				class Box {
					int n = 1;
					var keep(int k) { if (k % 3 == 1) { return true; } }
					int bump(int k) { n += k; return n; }
				}
				string drive(int count) {
					string out = "";
					Box b;
					for (int i = 0; i < count; ++i) {
						int r = b.bump(i);
						auto arr = [i, i + 1, i + 2, i + 3];
						arr.filter((int v) => b.keep(v));
						out += `${r}:${arr}|`;
					}
					return out + `${b.n}`;
				}
				drive(4);
			)", "1:[1]|2:[1, 4]|4:[4]|7:[4]|7");
		});

		test("inlined_const_ref_elem_inline_boxed_local_oob_subclass_and_reload", [this]() {
			// 1. Inline array<Entry> (astar MinHeap::before shape) + bool this.field read
			check_registers("drive", R"(
				class Entry { int f; int g; int cell; }
				class Heap {
					array<Entry> data;
					bool rev = false;
					bool before(const Entry& a, const Entry& b) {
						if (a.f != b.f) { return rev ? a.f > b.f : a.f < b.f; }
						if (a.g != b.g) { return a.g > b.g; }
						return a.cell < b.cell;
					}
					int count_pairs() {
						int c = 0;
						for (int i = 0; i + 1 < data.size(); i++) {
							int j = i + 1;
							if (before(data[i], data[j])) { c++; }
						}
						return c;
					}
					bool is_rev() { return rev; }
				}
				string drive() {
					Heap h;
					h.data.push(Entry{2, 5, 1});
					h.data.push(Entry{4, 1, 2});
					h.data.push(Entry{4, 3, 0});
					h.data.push(Entry{4, 3, 5});
					int c1 = h.count_pairs();
					h.rev = true;
					int c2 = h.count_pairs();
					return `${c1}|${c2}|${h.is_rev()}`;
				}
				drive();
			)", "2|1|true");

			// 2. Boxed array<Event> element + local Event (eventsim Scheduler::later shape) + local array<Event> & const ref
			check_registers("drive", R"(
				class Event { int time; int seq; function<int()> fn; }
				class Sched {
					array<Event> queue;
					bool later(const Event& a, const Event& b) {
						return a.time > b.time || (a.time == b.time && a.seq > b.seq);
					}
					int insert_pos(int t, int s) {
						Event e{t, s, () => t};
						int lo = 0;
						int hi = queue.size();
						while (lo < hi) {
							int mid = (lo + hi) / 2;
							if (later(queue[mid], e)) { lo = mid + 1; } else { hi = mid; }
						}
						queue.insert(lo, e);
						return lo;
					}
				}
				bool cmp_free(const Event& a, const Event& b) {
					return a.time < b.time || (a.time == b.time && a.seq < b.seq);
				}
				int count_free(const array<Event>& xs) {
					int c = 0;
					for (int i = 0; i + 1 < xs.size(); i++) {
						int j = i + 1;
						if (cmp_free(xs[i], xs[j])) { c++; }
					}
					return c;
				}
				string drive() {
					Sched sc;
					int p0 = sc.insert_pos(10, 0);
					int p1 = sc.insert_pos(5, 1);
					int p2 = sc.insert_pos(10, 2);
					int p3 = sc.insert_pos(20, 3);
					int cf = count_free(sc.queue);
					return `${p0},${p1},${p2},${p3}|${cf}`;
				}
				drive();
			)", "0,1,0,0|0");

			// 3. Out-of-bounds on data[idx] inside inlined before() bails to slow twin at exact caller line
			check_registers("probe", R"(
				class Entry { int f; int g; }
				class Heap {
					array<Entry> data;
					bool before(const Entry& a, const Entry& b) { return a.f < b.f; }
					bool check_oob(int i, int j) { return before(data[i], data[j]); }
				}
				bool probe() {
					Heap h;
					h.data.push(Entry{1, 2});
					return h.check_oob(0, 99);
				}
				probe();
			)", "", true);

			// 4. Subclass passed to const Base& bails cleanly with zero kind_exits
			check_registers("drive", R"(
				class Entry { int f = 1; }
				class SubEntry : Entry { int extra = 9; }
				bool lt_entry(const Entry& a, const Entry& b) { return a.f < b.f; }
				string drive() {
					Entry e1; e1.f = 2;
					Entry e2; e2.f = 5;
					SubEntry s1; s1.f = 7;
					return `${lt_entry(e1, e2)}|${lt_entry(s1, e2)}|${lt_entry(e2, s1)}`;
				}
				drive();
			)", "true|false|true");

			// 5. Live reload of Entry mid-loop (field moved + field made private) invalidates inlined const T& site
			auto run_reload = [&](backend_type bt, bool reg, const std::string& reload_code) {
				auto eng = make_default_engine();
				eng->set_backend(bt);
				if (reg) { in_registers(*eng); }
				eng->add_function("do_reload", [e = eng.get(), &reload_code]() { e->execute(reload_code); });
				eng->execute(R"(
					class Entry { int f = 0; int g = 0; }
					class Heap {
						array<Entry> data;
						bool before(const Entry& a, const Entry& b) { return a.f < b.f; }
						string scan(int rounds) {
							string out = "";
							for (int i = 0; i < rounds; i++) {
								if (i == 2) { do_reload(); }
								int a = 0;
								int j = 1;
								try { out += before(data[a], data[j]) ? "1," : "0,"; }
								catch (e) { out += `!${e},`; }
							}
							return out;
						}
					}
				)");
				return eng->execute("Heap h; h.data.push(Entry{2, 9}); h.data.push(Entry{5, 1}); h.scan(4);").as_string();
			};
			const std::string moved = "class Entry { int pad = 99; int g = 0; int f = 0; }";
			check_eq(run_reload(backend_type::interpreter, false, moved),
			         run_reload(backend_type::vm, true, moved), "live Entry field-move reload parity");
			const std::string priv = "class Entry { private: int f = 0; public: int g = 0; }";
			check_eq(run_reload(backend_type::interpreter, false, priv),
			         run_reload(backend_type::vm, true, priv), "live Entry field-private reload parity");
		});

		// A function copied into its caller reads and writes what the class it was written in may, the words around it what theirs may
		test("a_copied_function_keeps_the_class_it_was_written_in", [this]() {
			const std::string source = R"(
				class Vault {
					float open = 1.0;
					private: float gold = 5.0; array<float> xs = [1.0, 2.0];
					public:
					float left() { return gold; }
					float mine() { return this.gold; }
					float other(const Vault& o) { return o.gold + o.xs[1]; }
					void give(Vault& o, float v) { o.gold = v; o.xs[1] = 0.5; }
					static float peek(const Vault& o) { return o.gold; }
					float asks(var& o, int times) { float s = 0.0; for (int i = 0; i < times; ++i) { s += this.gold; if (i == times - 1) { s += steal(o); } } return s; }
				}
				class Open { float gold = 7.0; }
				float steal(var& v) { return v.gold; }
				void rob(var& v) { v.gold = 0.0; }
				float outside(Vault& a, Vault& b, var& v, int times) {
					float s = 0.0;
					for (int i = 0; i < times; ++i) {
						a.give(b, 1.0 + i);
						s += a.other(b) + b.mine() + Vault::peek(b) + b.left();
						if (i == times - 1) { s += v.gold; }
					}
					return s;
				}
				string main() {
					string out = "";
					Vault a; Vault b; Open w;
					for (int times : [1, 3, 90, 90]) {
						try { out += `${outside(a, b, w, times)} `; } catch (e) { out += `${e} `; }
						try { out += `${outside(a, b, b, times)} `; } catch (e) { out += `${e} `; }
						try { out += `${a.asks(w, times)} `; } catch (e) { out += `${e} `; }
						try { out += `${a.asks(b, times)} `; } catch (e) { out += `${e} `; }
						try { rob(b); out += "robbed "; } catch (e) { out += `${e} `; }
					}
					return out + `${b.left()}`;
				}
				main();
			)";
			const std::string no = "Cannot access private member 'gold' of class 'Vault' ";
			for (const std::string function : {"outside", "asks"}) { check_registers(function, source, "11.5 " + no + "12.0 " + no + no + "32.5 " + no + "22.0 " + no + no + "16432.0 " + no + "457.0 " + no + no + "16432.0 " + no + "457.0 " + no + no + "90.0"); }
			const std::string lambdas = R"(
				class Vault {
					private: float gold = 3.0;
					public:
					void set(float v) { gold = v; }
					int order(array<Vault>& all) { auto less = [](const Vault& a, const Vault& b) { return a.gold < b.gold; }; all.sort(less); return all.size(); }
					float nested(var& o, float k) { auto outer = [k](var& a) { auto inside = [](var& b) { return b.gold; }; return inside(a) * k; }; return outer(o); }
					static float look(var& o) { auto f = [](var& a) { return a.gold; }; return f(o); }
					function<float(var&)> hand() { return [](var& a) { return a.gold; }; }
				}
				class Other { private: float gold = 9.0; }
				class Open { float gold = 7.0; }
				float outside(Vault& v, var& o, function<float(var&)> hand, int times) {
					float s = 0.0;
					for (int i = 0; i < times; ++i) { s += v.nested(v, 2.0) + Vault::look(v) + hand(v); if (i == times - 1) { s += v.nested(o, 1.0) + Vault::look(o) + hand(o); } }
					return s;
				}
				string main() {
					string out = ""; Vault v; Other other; Open open; auto hand = v.hand();
					for (int times : [1, 90, 90]) {
						try { out += `${outside(v, open, hand, times)} `; } catch (e) { out += `${e} `; }
						try { out += `${outside(v, other, hand, times)} `; } catch (e) { out += `${e} `; }
					}
					array<Vault> all; for (int i = 0; i < 8; ++i) { Vault x; x.set((i * 5) % 8); all.push(x); }
					out += `${v.order(all)}`;
					for (Vault& x : all) { out += ` ${Vault::look(x)}`; }
					return out;
				}
				main();
			)";
			const std::string other = "Cannot access private member 'gold' of class 'Other' ";
			check_registers("outside", lambdas, "33.0 " + other + "1101.0 " + other + "1101.0 " + other + "8 0.0 1.0 2.0 3.0 4.0 5.0 6.0 7.0");
		});

		// A body compiled while another body's leaves are being found has its own calls' leaves too, whatever called it first
		test("a_body_compiled_as_a_candidate_inlines_its_own_leaves", [this]() {
			const std::string source = R"(
				int leaf(int x) { return x * 2 + 1; }
				int middle(int x) { if (x > 100) { return leaf(x) - 1; } return leaf(x) + leaf(x + 1); }
				int looped(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += leaf(i); } return s; }
				int outer(int x) { return middle(x) + looped(x); }
				`${outer(3)} ${outer(200)}`;
			)";
			check_registers("outer", source, "25 40400");
			for (const std::string body : {"middle", "looped"}) {
				const std::string listing = register_listing(body, source), words = listing.substr(0, listing.find("kind exits:"));
				check_true(words.find("leaf(") == std::string::npos && listing.find("leaf(") != std::string::npos, body + " calls leaf in its slow twin alone: " + listing);
			}
			std::string chain = "int f0(int x) { return x + 1; }\n";
			for (int i = 1; i <= 24; ++i) { chain += "int f" + std::to_string(i) + "(int x) { return f" + std::to_string(i - 1) + "(x) + f0(x); }\n"; }
			check_registers("f24", chain + "`${f24(1)}`;", "50");
			check_registers("ping", R"(
				int pong(int n) { if (n <= 0) { return 100; } return ping(n - 1) + 1; }
				int ping(int n) { if (n <= 0) { return 200; } return pong(n - 1) + 1; }
				`${ping(5)} ${pong(5)}`;
			)", "105 205");
			check_eq(0ull, kind_exits_over({"int inner(int n) { return n + 1; } int middle(int n) { return inner(n); } int outer(int n) { return middle(n) * 10; } `${middle(1)} ${outer(1)}`;",
			                                "int inner(int n) { return n + 100; } `${middle(1)} ${outer(1)}`;", "int middle(int n) { return -inner(n); } `${outer(1)}`;"}), "a leaf of a leaf declared again is called again");
		});

		// A leaf that reads program variables: their values as they stand at each call, through a redeclaration of the value, the kind or the callee
		test("an_inlined_leaf_reads_program_variables", [this]() {
			const std::string source = R"(
				const int MASK = 4;
				int bias = 1;
				float scale = 0.5;
				bool on = true;
				int pick(int x) { return on ? (x & MASK) + bias : bias; }
				float scaled(int x) { return x * scale; }
				class Cell { int state = 6; bool held() { return (state & MASK) != 0; } void hold() { state = state | MASK; } void free() { state = state - MASK; } }
				string run() {
					string out = "";
					Cell c;
					for (int i = 0; i < 4; ++i) { bias += i; out += `${pick(i + 3)} ${scaled(i)} ${c.held()};`; if (i == 1) { on = false; c.free(); } if (i == 2) { c.hold(); } }
					on = true;
					return out;
				}
				run();
			)";
			check_registers("run", source, "1 0.0 true;6 0.5 true;4 1.0 false;7 1.5 true;");
			const std::string listing = register_listing("run", source);
			for (const std::string callee : {"pick(", "scaled(", " held(", " hold(", " free("}) { check_true(listing.substr(0, listing.find("kind exits:")).find(callee) == std::string::npos, callee + " is a leaf of run: " + listing); }
			check_eq(0ull, kind_exits_over({source, "bias = 40; run();", "const int MASK = 1; run();", "scale = 2; run();", "int bias = 7; run();",
			                                "int pick(int x) { return -x; } run();", "var bias = \"b\"; try { run(); } catch (e) { `${e}`; }"}), "a redeclared variable costs a leaf its twin, no exit");
			check_eq(0ull, kind_exits_over({
				"int limit = 5; class Box { int n = 1; bool full() { return n >= limit; } int fill() { int t = 0; while (!full()) { ++n; ++t; } return t; } } Box b; `${b.fill()}`;",
				"class Tight : Box { int limit = 2; } Tight t; `${t.fill()} ${b.fill()}`;",
				"class Box { int n = 1; int limit = 3; bool full() { return n >= limit; } int fill() { int t = 0; while (!full()) { ++n; ++t; } return t; } } Box c; `${c.fill()} ${b.fill()}`;"}),
				"a member that takes the name, in a subclass or after a reload");
		});

		// A leaf that stores its receiver's fields: each store seen by whatever runs next, a raise behind one leaves it done, one ahead of it undone
		test("an_inlined_leaf_stores_its_receivers_fields", [this]() {
			const std::string source = R"(
				class Rng {
					int state = 7; float f = 1.0; bool flip = false; int zero = 0;
					int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; }
					int bump(int k) { state += k; state -= 1; state *= 2; return state; }
					int pre() { return ++state; }
					int post() { return state--; }
					float grow(int k) { f += k; f *= 0.5; f = f - 1; return f; }
					float whole(int k) { f = k; return f; }
					bool toggle() { flip = !flip; return flip; }
					void set(int k) { state = k; }
					int chain(int k) { int q = (state = k + 1); return q * 10 + state; }
					int late(int k) { state = k; return 100 / zero; }
					int early(int k) { int q = 100 / zero; state = k; return q; }
					int over() { state = 9223372036854775807; return ++state; }
				}
				int risky(Rng& r, int which, int i) { r.set(77); return which == 0 ? r.late(i) : which == 1 ? r.early(i) : r.over(); }
				string attempt(Rng& r, int which, int i) { try { return `${risky(r, which, i)}`; } catch (e) { return `[${e} ${e.line} ${r.state}]`; } }
				string run(Rng& r, Rng own) {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						out += `${r.next()} ${r.bump(i) + r.state} ${r.pre()}${r.post()}${r.state} ${r.grow(i)} ${r.whole(i)} ${r.toggle()} ${r.chain(i)} `;
						r.set(i + 40);
						out += `${r.state}|${own.next()}`;
						out += attempt(r, 0, i) + attempt(r, 1, i) + attempt(own, 2, i);
						own.set(5);
					}
					return out;
				}
				Rng shared;
				run(shared, Rng());
			)";
			check_registers("run", source, "");
			const std::string run = register_listing("run", source), risky = register_listing("risky", source);
			for (const std::string method : {"next", "bump", "pre", "post", "grow", "whole", "toggle", "set", "chain", "late", "early", "over"}) {
				const std::string& listing = method == "late" || method == "early" || method == "over" ? risky : run;
				check_true(!listing.empty() && listing.substr(0, listing.find("kind exits:")).find(" " + method + "(") == std::string::npos, method + " runs in the caller's words: " + listing);
			}
			// an uncaught raise behind a store: the trace of the call the leaf stands for
			check_registers("run", "class C {\n int n = 0;\n int d = 0;\n int step(int k) {\n  n = n + k;\n  return n / d;\n }\n}\nint run(C& c) {\n return c.step(2);\n}\nC c;\nrun(c);\n", "", true);
			// fields retyped, moved, given accessors, or the method overridden, while the caller runs
			for (const std::string& reload : {std::string("class C { float n = 0; int step(int k) { n = n + k; return cast<int>(n * 10); } }"), std::string("class C { int pad = 9; int n = 0; int step(int k) { n = n + k; return n + 1000; } }"),
			                                  std::string("class C { private: int real = 0; public: int n { get { return real; } set { real = value + 1; } } int step(int k) { n = n + k; return n; } }"),
			                                  std::string("class D : C { int step(int k) override { n += 100; return n; } } swap();")}) {
				const auto answer = [&](backend_type backend, bool registers) {
					auto eng = make_default_engine();
					eng->set_backend(backend);
					if (registers) { in_registers(*eng); }
					engine* const raw = eng.get();
					eng->add_function("reload", [raw, &reload]() { raw->execute(reload); });
					eng->execute("class C { int n = 0; int step(int k) { n = n + k; return n; } }\nshared_ptr<C> held = new C();\nvoid swap() { }");
					try {
						return eng->execute("string run() { string out = \"\"; for (int i = 0; i < 5; ++i) { out += `${held.step(i)},`; if (i == 2) { reload(); } } return out; } run();").as_string();
					} catch (const std::exception& error) { return std::string(error.what()); }
				};
				check_eq(answer(backend_type::interpreter, false), answer(backend_type::vm, true), reload);
			}
		});

		// The receiver by any typed spelling: a field, a member of one, an element, a call's result, an auto; null and a subclass's object behind each
		test("an_inlined_leafs_receiver_is_any_typed_spelling", [this]() {
			const std::string source = R"(
				string trace = "";
				class Tcb { int state = 1; shared_ptr<Tcb> link = null; bool held() { return (state & 4) != 0 || state == 2; } void hold() { state = state | 4; } int id() { return state * 10; } ~Tcb() { trace += `~${state}`; } }
				class Loud : Tcb { int extra = 3; int loud() { return extra; } }
				class Odd : Tcb { int id() override { return -1; } }
				class Owner {
					shared_ptr<Tcb> cur = null; Tcb own; array<Tcb> kept = [Tcb(), Tcb()]; array<shared_ptr<Tcb>> all = [];
					string walk() {
						string out = "";
						while (cur != null) { if (cur.held()) { out += "h"; } else { out += "f"; cur.hold(); } out += `${cur.id()}`; cur = cur.link; }
						own.hold(); out += `${own.id()}${own.held()}`;
						for (int i = 0; i < 2; ++i) { kept[i].hold(); out += `${kept[i].id()}`; all[i].hold(); out += `${all[i].id()}`; }
						return out;
					}
				}
				shared_ptr<Tcb> made(int s) { shared_ptr<Tcb> t = new Tcb(); t.state = s; return t; }
				string run(int which) {
					Owner o;
					shared_ptr<Tcb> a = new Tcb(); shared_ptr<Tcb> b = which == 1 ? new Loud() : new Tcb(); a.link = b;
					if (which == 2) { b.link = new Odd(); }
					o.cur = a; o.all.push(a); o.all.push(b);
					auto c = made(which);
					string out = o.walk() + `${c.id()}${made(8 + which).id()}${o.own.id()}${o.kept[1].id()}`;
					try { bool x = a.link.link.held(); out += `${x}`; } catch (e) { out += `[${e} ${e.line}]`; }
					try { o.cur.hold(); } catch (e) { out += `[${e} ${e.line}]`; }
					return out;
				}
				string all = "";
				for (int r = 0; r < 2; ++r) { for (int k = 0; k < 3; ++k) { all += run(k) + ";"; } }
				all + trace;
			)";
			check_registers("walk", source, "");
			const std::string plain = source.substr(0, source.find("class Odd")) + source.substr(source.find("class Owner"));   // no subclass overrides id
			const std::string listing = register_listing("walk", plain.substr(0, plain.find("if (which == 2)")) + plain.substr(plain.find("o.cur = a;"))), words = listing.substr(0, listing.find("kind exits:"));
			check_true(!words.empty() && words.find("CALL_METHOD") == std::string::npos, "each call is a leaf: " + words);
			check_registers("run", "class T {\n int n = 1;\n int get() {\n  return n;\n }\n}\nclass H {\n shared_ptr<T> t = null;\n int run() {\n  return t.get();\n }\n}\nH h;\nh.run();\n", "", true);
			// a class below the site's that answers with the leaf's own body runs it; one loaded later that overrides it does not
			check_eq(0ull, kind_exits_over({
				"class A { int n = 5; int get() { return n; } int twice() { return get() * 2; } } class B : A { int m = 1; } int sum(A& a) { int s = 0; for (int i = 0; i < 4; ++i) { s += a.get(); } return s; } A a; B b; b.n = 7; `${sum(a)} ${a.twice()} ${b.twice()} ${b.get()}`;",
				"class C : A { int get() override { return n + 100; } } C c; `${a.twice()} ${b.twice()} ${c.twice()}`;",
				"class B : A { int get() override { return -n; } } `${b.twice()} ${b.get()} ${a.twice()}`;"}));
		});

		// Arguments that are calls, stores, member reads or raise: evaluated behind the callee's probe, as the call's are, and the leaf after them
		test("an_inlined_leaf_takes_arguments_evaluated_in_order", [this]() {
			const std::string source = R"(
				string trace = "";
				int say(int x) { trace += `${x}`; return x; }
				int mix(int a, int b) { return a * 10 + b; }
				float half(float x) { return x / 2; }
				class P { int x = 1; int y = 2; int add(int k) { return x + k; } int dot(const P& o) { return x * o.x + y * o.y; } P twice() { P r; r.x = x * 2; r.y = y * 2; return r; } }
				int run(P& p, const P& q, int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						s += mix(say(i), mix(say(i + 1), p.x + i)) + mix(p.y, q.x) + mix(-i, i * 2 - 3);
						s += p.add(say(i)) + p.add(p.add(q.y)) + p.dot(q) + p.dot(p) + p.dot(q.twice()) + q.dot(p);
						s += cast<int>(half(i) + half(0.25) + half(p.x * 1.5));
					}
					return s;
				}
				P p; P q; q.x = 3;
				`${run(p, q, 4)} ${trace}`;
			)";
			check_registers("run", source, "");
			const std::string listing = register_listing("run", source), words = listing.substr(0, listing.find("kind exits:"));
			for (const std::string callee : {"mix(", "half(", " add(", " dot("}) { check_true(words.find(callee) == std::string::npos, callee + " is a leaf of run: " + words); }
			check_registers("run", "int mix(int a, int b) {\n return a / b;\n}\nint zero(int x) {\n return x / 0;\n}\nint run(int a) {\n return mix(a, mix(a, zero(a)));\n}\nrun(3);\n", "", true);
			check_registers("run", "int mix(int a, int b) {\n return a / b;\n}\nint same(int x) {\n return x;\n}\nint run(int a) {\n return mix(a,\n  same(a) - 3);\n}\nrun(3);\n", "", true);
			// an argument that binds the callee's name again, or defines its class again: the call is of the callee its probe found
			for (const std::string& again : {std::string("int mix(int a, int b) { return 5000 + a + b; }"), std::string("class P { int x = 50; int add(int k) { return x * 1000 + k; } int run(int n) { return -1; } int own(int k) { return -k; } }")}) {
				const auto answer = [&](backend_type backend, bool registers) {
					auto eng = make_default_engine();
					eng->set_backend(backend);
					if (registers) { in_registers(*eng); }
					engine* const raw = eng.get();
					eng->add_function("reload", [raw, &again](int i) -> int { if (i == 3) { raw->execute(again); } return i; });
					eng->execute("int mix(int a, int b) { return a * 10 + b; }\nclass P { int x = 1; int add(int k) { return x + k; } int own(int k) { return x * 100 + k; } int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s * 3 + own(reload(i)); } return s; } }\nP p;");
					std::string out;
					for (const std::string body : {"s = s * 3 + mix(i, reload(i));", "s = s * 3 + p.add(reload(i));"}) {
						out += eng->execute("int run() { int s = 0; for (int i = 0; i < 6; ++i) { " + body + " } return s; } `${run()} ${run()} `;").as_string();
					}
					return out + eng->execute("P o; `${o.run(6)}`;").as_string();
				};
				check_eq(answer(backend_type::interpreter, false), answer(backend_type::vm, true), again);
			}
		});

		// An element bound to a reference parameter while a later argument moves, replaces or removes it: the leaf reads what the reference
		// names once every argument has run, never the value the argument evaluated to
		test("an_inlined_leaf_reads_an_element_where_a_later_argument_left_it", [this]() {
			const std::string source = R"(
				class P { int v = 0; }
				class Q { string n = "q"; int v = 0; }
				array<P> A = []; array<Q> B = []; array<shared_ptr<P>> H = [];
				void fill() {
					A = []; B = []; H = [];
					for (int i = 1; i <= 5; ++i) { P p; p.v = i; A.push(p); Q q; q.v = i; B.push(q); shared_ptr<P> h = new P(); h.v = i; H.push(h); }
				}
				int move(int op) {
					P p; p.v = 90; Q q; q.v = 90; shared_ptr<P> h = new P(); h.v = 90;
					if (op == 0) { A.reverse(); B.reverse(); H.reverse(); }
					else if (op == 1) { A.insert(0, p); B.insert(0, q); H.insert(0, h); }
					else if (op == 2) { A[4] = p; B[4] = q; H[4] = h; }
					else if (op == 3) { for (int i = 0; i < 40; ++i) { A.push(p); B.push(q); H.push(h); } }
					else if (op == 4) { A.remove(0); B.remove(0); H.remove(0); }
					else { A.pop(); B.pop(); H.pop(); }
					return 7;
				}
				int rdp(const P& p, int x) { return p.v * 10 + x; }
				int rdq(const Q& q, int x) { return q.v * 10 + x; }
				string run(int op) {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						fill(); out += `${rdp(A[4], move(op))} `;
						fill(); out += `${rdq(B[4], move(op))} `;
						fill(); out += `${rdp(H[4], move(op))} `;
					}
					return out;
				}
				string attempt(int op) { try { return run(op); } catch (e) { return `[${e}]`; } }
				`${attempt(0)}|${attempt(1)}|${attempt(2)}|${attempt(3)}|${attempt(4)}|${attempt(5)}`;
			)";
			check_registers("run", source, "");
			const std::string listing = register_listing("run", source);
			check_true(listing.find("INLINED_ARG") != std::string::npos, "the leaf stands in run's words: " + listing);
		});

		// A leaf that calls a leaf of its own: both levels in the caller's words, both frames in a trace, and either one declared again
		test("an_inlined_leaf_holds_its_own_leaf", [this]() {
			const std::string source = R"(
				int BIAS = 3;
				class Rng {
					int state = 11; int uses = 0;
					Rng(int s) { state = s; }
					int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; }
					int below(int n) { return next() % n; }
					int ratio(int d) { uses++; return next() / d; }
				}
				class Loud : Rng { Loud(int s) : super(s) {} int extra() { return below(5) + state % 3; } }
				class Fixed : Rng { Fixed() : super(1) {} int next() override { return 7; } }
				int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
				int bias(int v) { return clampi(v + BIAS, 0, 9); }
				string run(Rng& r, int n) { string out = ""; for (int i = 0; i < n; ++i) { out += `${r.below(10)} ${bias(i * 2)} `; } return out + `${r.state}`; }
				string attempt(Rng& r, int d) { try { int q = r.ratio(d); return `${q}`; } catch (e) { return `[${e} ${e.line} ${r.uses}]`; } }
				Rng a = Rng(5); Loud b = Loud(9); Fixed c = Fixed();
				string out = "";
				for (int k = 0; k < 3; ++k) { out += `${run(a, 4)} ${run(b, 3)} ${run(c, 3)} ${b.extra()}`; BIAS += 1; }
				out + attempt(a, 3) + attempt(a, 0) + attempt(b, 0) + attempt(a, 5);
			)";
			check_registers("run", source, "");
			const std::string plain = source.substr(0, source.find("class Fixed")) + source.substr(source.find("int clampi"), source.find("Rng a =") - source.find("int clampi")) + "Rng a = Rng(5); run(a, 4);";
			const std::string listing = register_listing("run", plain), words = listing.substr(0, listing.find("kind exits:"));
			check_true(!words.empty() && words.find("CALL_METHOD") == std::string::npos && words.find("bias(") == std::string::npos, "two levels in run's words: " + words);
			check_registers("run", "class R {\n int s = 4;\n int next() {\n  s = s + 1;\n  return 12 / (s - 7);\n }\n int below(int n) {\n  int k = n + 1;\n  return next() % k;\n }\n}\nint run(R& r) {\n int t = 0;\n for (int i = 0; i < 4; ++i) {\n  t += r.below(i);\n }\n return t;\n}\nR r;\nrun(r);\n", "", true);
			check_eq(0ull, kind_exits_over({"int inner(int n) { return n + 1; } int middle(int n) { return inner(n) * 2; } int outer(int n) { return middle(n) + inner(n); } `${outer(1)} ${outer(2)}`;",
			                                "int inner(int n) { return n + 100; } `${outer(1)} ${middle(1)}`;", "int middle(int n) { return -inner(n); } `${outer(1)}`;",
			                                "class K { int v = 1; int one() { return v; } int two() { return one() + 1; } } class D : K { } int use(K& k) { return k.two(); } K k; D d; `${use(k)} ${use(d)} ${use(d)}`;",
			                                "class D : K { int one() override { return 50; } } D e; `${use(k)} ${use(e)} ${use(d)}`;",
			                                "class K { int v = 1; int one() { return v + 7; } int two() { return one() + 1; } } K m; `${use(m)} ${use(k)}`;"}), "either level declared again is called again");
		});

		// A class's operator is a call of its method, and a leaf that returns `T(args)` makes the object in place
		test("a_class_operator_runs_as_its_method_and_makes_its_result_in_place", [this]() {
			const std::string source = R"(
				string trace = "";
				class V {
					float x = 0.0; float y = 0.0; int tag = 7;
					V() {}
					V(float a, float b) { x = a; y = b; }
					V operator+(const V& o) { return V(x + o.x, y + o.y); }
					V operator-(const V& o) { return V(x - o.x, y - o.y); }
					V operator*(float k) { return V(x * k, y * k); }
					V operator/(int k) { return V(x / k, k); }
					float operator%(const V& o) { return x * o.x + y * o.y; }
					bool operator<(const V& o) { return x < o.x; }
					V flip() { float t = x; return V(y, t); }
					V pick(bool first) { if (first) { return V(x, 1); } return V(2, y); }
					string show() { return `<${x} ${y} ${tag}>`; }
				}
				class L { int n = 0; L(int a) { n = a; } ~L() { trace += `~${n} `; } L operator+(const L& o) { return L(n + o.n); } L twice() { return L(n * 2); } }
				string run(const V& p, V& q, int n) {
					string out = "";
					V acc;
					for (int i = 0; i < n; ++i) {
						V d = p - q;
						acc = acc + d * i;
						out += `${d.show()}${(p + q).x}${(p - q).flip().y}${p % q}${(p * 2) % (q / 2)}${p < q}${p.pick(i % 2 == 0).show()}`;
						q = q + V(1, i);
						V e = d; e.x = 100; out += `${d.x}${e.x}`;
						p + q;
					}
					return out + acc.show();
				}
				string dying(int n) {
					for (int i = 0; i < n; ++i) { L a = L(i); L b = L(10); L c = a + b; trace += `[${c.n}]`; (a + c).twice(); trace += "|"; L d = (a + b).twice(); a + b; L e = L(100 + i) + L(200 + i); trace += `{${d.n}${e.n}}`; }
					return trace;
				}
				V a = V(1.5, 2.5); V b = V(-1, 4);
				run(a, b, 5) + b.show() + dying(3);
			)";
			check_registers("run", source, "");
			const std::string listing = register_listing("run", source), words = listing.substr(0, listing.find("kind exits:"));
			check_true(count_of(words, "INLINED_NEW") >= 6 && words.find("SUB_VV") == std::string::npos, "the operators' objects are made in run's words: " + words);
			check_registers("run", "class V {\n int x = 1;\n V operator-(const V& o) {\n  return V(x / o.x);\n }\n V(int a) { x = a; }\n}\nint run(const V& a, const V& b) {\n V c = a - b;\n return c.x;\n}\nrun(V(3), V(0));\n", "", true);
			check_registers("run", "class V {\n int x = 1;\n V(int a) { x = a; }\n V operator-(const V& o) { return V(x - o.x); }\n}\nint run(shared_ptr<V> a, const V& b) {\n V c = a - b;\n return c.x;\n}\nrun(null, V(0));\n", "", true);
			check_eq(0ull, kind_exits_over({
				"class V { int x = 1; V(int a) { x = a; } V operator+(const V& o) { return V(x + o.x); } } int sum(const V& a, const V& b) { int s = 0; for (int i = 0; i < 3; ++i) { V c = a + b; s += c.x; } return s; } `${sum(V(2), V(3))}`;",
				"class V { int x = 1; int y = 5; V(int a) { x = a * 2; } V operator+(const V& o) { return V(x + o.x + y); } } `${sum(V(2), V(3))}`;",
				"class W : V { W(int a) : super(a) {} V operator+(const V& o) override { return V(-1); } } `${sum(W(2), V(3))} ${sum(V(2), W(3))}`;"}), "the operator's class declared again and derived from");
		});

		// `s += template` and `s = s + ...` append their pieces to the target in place, in the chain's order, whatever a piece runs or raises
		test("a_text_chain_appends_to_its_target_in_place", [this]() {
			const std::string source = R"(
				string trace = "";
				int say(int x) { trace += `s${x}`; return x; }
				class P { int v = 3; string format_value() { trace += "f"; return `P${v}`; } }
				string bad(int d) { string s = "keep"; try { s += `a${d}b${10 / d}c${d}`; } catch (e) { s += `[${e}]`; } return s; }
				string run(int n) {
					string s = "";
					string other = "o";
					array<string> words = ["x", "yy", "zzz"]; P p; var any = 2.5; char c = 'q'; bool on = true;
					for (int i = 0; i < n; ++i) {
						string held = s;
						s += `${i}|${i:>4}|${words[i % 3]}|${i * 2 + 1}|${on}${c}${any}|${p}|${other}`;
						s = s + other + words[i % 3] + "e";
						s += `${say(i)}${s.size()}${say(i + 1)}`;
						other += `${i}`;
						i % 2 == 0 ? held : s;
						s += held.size() > 40 ? "" : `<${held}>`;
						on = !on; any = i;
					}
					return s + trace + bad(5) + bad(0);
				}
				string rows(int n) {
					string page = "head\n";
					for (int i = 0; i < n; ++i) {
						string name = `n${i}`; int cents = i * 1234 + 7;
						page += `| ${i:>6} | ${name:<8} | ${cents / 100:>6}.${cents % 100:02} | ${trace.size()} |\n`;
						page = page + name + "!" + name;
						if (i == 2) { string same = page; page += `${i}${name}`; page += same.size() > 10 ? "" : same; }
					}
					return page;
				}
				run(4) + rows(5);
			)";
			check_registers("run", source, "");
			const std::string listing = register_listing("rows", source);
			check_true(count_of(listing, "TEXT_APPEND") >= 2 && listing.find("join") == listing.rfind("join"), "the chains append in place: " + listing);
		});

		// An argument a later one changes, one a reference parameter would take, and objects only the call holds: each as the call has them, the
		// operands going last first behind the leaf
		test("an_inlined_leafs_arguments_are_the_calls", [this]() {
			check_registers("run", R"(
				string trace = "";
				class P { int x = 1; float f = 2.5; P(int a) { x = a; } int add(int k) { return x + k; } int bump(int& r) { r += x; return r; } int mul(var k) { return x * 2; } }
				class L { int n = 0; L(int a) { n = a; } ~L() { trace += `~${n} `; } L operator+(const L& o) { return L(n + o.n); } int with(const L& o) { return n * 100 + o.n; } }
				int mix(int a, int b) { return a * 10 + b; }
				int refd(int& a, int b) { return a * 10 + b; }
				int swapish(P& p, int v) { p.x = v; return v; }
				int both(const L& a, const L& b) { return a.n * 1000 + b.n; }
				string run(P& p, P& q, array<int> xs, array<P> ps) {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						out += `${mix(p.x, swapish(p, i + 5))} ${mix(xs[i], swapish(q, xs[i]))} ${p.add(q.x)} ${p.add(xs[i])} ${mix(ps[i].x, swapish(ps[i], 40))} `;
						out += `${refd(p.x, i)} ${p.add(p.bump(q.x))} ${q.x} ${ps[i].add(swapish(ps[i], 3))} ${mix(p.f > 2 ? 1 : 2, q.mul(p.f))} `;
						int a = L(i).with(L(10 + i)); int b = both(L(20 + i), L(30 + i)); L c = L(40) + L(50); int d = (L(1) + L(2)).with(L(3) + L(4));
						trace += `[${a} ${b} ${c.n} ${d}]`;
					}
					return out + trace;
				}
				P p = P(3); P q = P(4);
				run(p, q, [1, 2, 3, 4], [P(6), P(7), P(8), P(9)]);
			)", "");
		});

		// field = handle; over a null, a held object, one only the field holds (its destructor runs at the store and may write the field again)
		test("a_handle_stored_into_a_bare_field_lets_the_old_one_go", [this]() {
			check_registers("step", R"(
				string trace = "";
				class N { int id = 0; shared_ptr<N> next = null; N(int a) { id = a; } ~N() { trace += `~${id}`; } }
				class M : N { M(int a) : super(a) {} }
				class List {
					shared_ptr<N> cur = null; shared_ptr<N> last = null; var any = null;
					void step(int i) {
						shared_ptr<N> made = i % 3 == 2 ? new M(i) : new N(i);
						last = cur;
						cur = made;
						cur = cur;
						if (i % 4 == 3) { cur = null; }
						any = cur;
						cur = new N(100 + i);
						if (last != null) { cur.next = last; last = last.next; }
						trace += `|${cur.id}${last == null}`;
					}
				}
				string run() { List l; for (int i = 0; i < 9; ++i) { l.step(i); } return trace; }
				run() + trace;
			)", "");
		});

		// A leaf at the depth cap raises as the call it stands for does, and one below the cap does not
		test("an_inlined_leaf_counts_against_the_depth_cap", [this]() {
			const std::string source = R"(
				string trace = "";
				int leaf(int x) { trace += `.`; return x + 1; }
				int plain(int x) { return x + 1; }
				class C { int n = 1; C() {} C(int k) { n = plain(k); } int get() { return n; } int deep(int k) { return k == 0 ? get() : deep(k - 1) + get(); } }
				int down(int k) { if (k == 0) { return plain(k); } return down(k - 1) + plain(k); }
				int built(int k) { if (k == 0) { C c = C(k); return c.n; } return built(k - 1) + plain(k); }
				string at(int which, int k) { C c; try { return `${which == 0 ? down(k) : which == 1 ? c.deep(k) : built(k)}`; } catch (e) { return `[${e} ${e.line}]`; } }
				string out = "";
				for (int r = 0; r < 2; ++r) { for (int which = 0; which < 3; ++which) { for (int k = 0; k < 14; ++k) { out += at(which, k) + " "; } } }
				out;
			)";
			for (const int cap : {6, 9, 12}) {
				const auto answer = [&](backend_type backend, bool registers) {
					auto eng = make_default_engine();
					eng->set_backend(backend);
					eng->max_call_depth(backend_type::interpreter, cap);
					eng->max_call_depth(backend_type::vm, cap);
					if (registers) { in_registers(*eng); }
					return eng->execute(source).as_string();
				};
				const std::string expected = answer(backend_type::interpreter, false);
				check_true(expected.find("recursion") != std::string::npos && expected.find("3 ") != std::string::npos, "some calls pass and some raise: " + expected);
				check_eq(expected, answer(backend_type::vm, false), "the vm at " + std::to_string(cap));
				check_eq(expected, answer(backend_type::vm, true), "registers at " + std::to_string(cap));
			}
		});

		test("a_breakpoint_in_a_leaf_that_stores_stops_there_and_the_store_runs_once", [this]() {
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			in_registers(*eng);
			eng->execute("class C {\n int n = 0;\n int step(int k) {\n  n = n + k;\n  return n;\n }\n}\nC c;\nint drive(int times) {\n int s = 0;\n for (int i = 0; i < times; ++i) {\n  s += c.step(i);\n }\n return s;\n}\n");
			check_eq(int64_t{4}, eng->execute("drive(3);").as_int());
			auto& dbg = eng->debugger();
			std::mutex m;
			std::condition_variable cv;
			int stops = 0;
			int line = 0;
			dbg.set_on_stopped([&](const jai::debug::stop_info& stop) {
				const std::lock_guard<std::mutex> held(m);
				++stops;
				line = stop.line;
				cv.notify_all();
			});
			dbg.set_breakpoints("<script>", {5});
			dbg.set_enabled(true);
			int64_t result = 0;
			std::thread run([&] { result = eng->execute("drive(3);").as_int(); });
			for (int stop = 1; stop <= 3; ++stop) {
				std::unique_lock<std::mutex> held(m);
				check_true(cv.wait_for(held, std::chrono::seconds(5), [&] { return stops >= stop; }), "the breakpoint in the leaf stops each call");
				check_eq(5, line);
				held.unlock();
				dbg.resume();
			}
			run.join();
			dbg.set_enabled(false);
			check_eq(int64_t{13}, result);
			check_eq(int64_t{6}, eng->execute("c.n;").as_int());
		});

		test("a_receiver_and_a_reference_argument_are_taken_where_they_are_evaluated", [this]() {
			// the element a receiver or a T& argument names is the one evaluation saw: it follows an insert a later argument makes, and the
			// call raises once a later argument removed it; the register form holds the receiver's reference, a view from its capture
			check_registers("run", R"(
				class P { int v = 0; int take(int x) { return v * 100 + x; } }
				array<P> A = [];
				int ins0() { P p; p.v = 9; A.insert(0, p); return 7; }
				int popl() { A.pop(); return 7; }
				int two(P& p, int x) { p.v += 1000; return p.v + x; }
				string run() {
					string out = "";
					for (int round = 0; round < 3; ++round) {
						A = [];
						for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); }
						int taken = A[1].take(ins0());
						int bound = two(A[2], ins0());
						out += `${taken}:${bound}:`;
						try { int gone = A[5].take(popl()); out += `${gone}`; } catch (e) { out += `[${e}]`; }
						try { int gone = two(A[4], popl()); out += `${gone}`; } catch (e) { out += `[${e}]`; }
						out += "|";
					}
					return out;
				}
				run();
			)", "207:1009:[Reference to a removed array element][Reference to a removed array element]|207:1009:[Reference to a removed array element][Reference to a removed array element]|"
			    "207:1009:[Reference to a removed array element][Reference to a removed array element]|");
			// rows under a builtin, a map entry and a field of an element as receivers; the builtin's receiver is captured though its call needs no probe
			check_registers("run", R"(
				class Inner { int w = 0; int get(int x) { return w * 10 + x; } }
				class O { Inner inner; int v = 0; }
				class P { int v = 0; int take(int x) { return v * 100 + x; } }
				array<array<int>> rows = [];
				map<string, P> m = {};
				array<O> os = [];
				int shift() { rows.insert(0, [9, 9, 9, 9]); return 7; }
				int drop() { rows.pop(); return 7; }
				int put() { P q; q.v = 9; m["j"] = q; return 7; }
				int erase() { m.erase("k"); return 7; }
				int front() { os.insert(0, O()); return 7; }
				int gone() { os.remove(2); return 7; }
				string run() {
					string out = "";
					for (int round = 0; round < 3; ++round) {
						rows = [[1], [2, 2], [3, 3, 3]];
						rows[1].push(shift());
						int pushed = rows[2].size();
						int other = rows[1].size();
						out += `${pushed}${other}`;
						try { rows[3].push(drop()); } catch (e) { out += `[${e}]`; }
						m = {};
						P p; p.v = 2; m["k"] = p;
						int entry = m["k"].take(put());
						out += `:${entry}`;
						try { int lost = m["k"].take(erase()); out += `${lost}`; } catch (e) { out += `[${e}]`; }
						os = [O(), O(), O()];
						os[1].inner.w = 2;
						int part = os[1].inner.get(front());
						out += `:${part}`;
						try { int lost = os[2].inner.get(gone()); out += `${lost}`; } catch (e) { out += `[${e}]`; }
						out += "|";
					}
					return out;
				}
				run();
			)", "31[Reference to a removed array element]:207[Reference to a removed map entry]:27[Reference to a removed array element]|"
			    "31[Reference to a removed array element]:207[Reference to a removed map entry]:27[Reference to a removed array element]|"
			    "31[Reference to a removed array element]:207[Reference to a removed map entry]:27[Reference to a removed array element]|");
			// an uncaught raise names the call's own statement on every backend: the error and its trace are the interpreter's
			check_registers("run", R"(
				class P { int v = 0; int take(int x) { return v * 100 + x; } }
				array<P> A = [];
				int popl() { A.pop(); return 7; }
				int run() {
					for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); }
					int kept = A[1].take(popl());
					return kept + A[2].take(popl());
				}
				run();
			)", "", true);
			check_registers("run", R"(
				class P { int v = 0; }
				array<P> A = [];
				int popl() { A.pop(); return 7; }
				int two(P& p, int x) {
					p.v += 1000;
					return p.v + x;
				}
				int run() {
					for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); }
					int kept = two(A[1], popl());
					return kept + two(A[2], popl());
				}
				run();
			)", "", true);
		});

		test("a_var_parameter_takes_its_argument_where_it_stands", [this]() {
			// a call binds a var parameter under the var's stamp: a free function's, a method's and a constructor's, whatever the argument is
			check_registers("run", R"(
				enum Color { RED, GREEN = 5, BLUE }
				enum_flags Bits { A, B, C }
				class N { int x = 1; N(int a) { x = a; } }
				class D : N { D(int a) : super(a) {} }
				class Holder {
					var held = null;
					Holder(var v) { held = v; }
					var swap(var v) { var old = held; held = v; return old; }
					var total(var a, int b, var c) { return a + b + c; }
				}
				function kinds(var v) { string before = `${v}`; v = "text"; v += "+"; return `${before}>${v}`; }
				function twice(var a, var b) { return a + b; }
				function fib(var n) { if (n < 2) { return n; } return fib(n - 2) + fib(n - 1); }
				function rec(var n, var acc) { if (n == 0) { return acc; } return rec(n - 1, acc + n); }
				function grown(var a) { a.push(4); return a.size(); }
				function shown(var o) { if (o == null) { return "null"; } return `x${o.x}`; }
				function mixed(int a, var b, string c, float d) { b = "s"; return `${a}|${b}|${c}|${d}`; }
				string run() {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						out += kinds(1) + kinds(2.5) + kinds(true) + kinds('c') + kinds("s") + kinds(Color::GREEN) + kinds(Bits::A | Bits::C) + kinds(null) + kinds([1, 2]) + kinds({"a": 1});
						out += `${twice(1, 2)} ${twice(1.5, 2)} ${twice("a", "b")} ${fib(12)} ${rec(20, 0)} ${rec(5, 0.5)}`;
						array<int> keep = [1, 2, 3];
						out += `${grown(keep)} ${keep.size()} ${grown([1])}`;
						shared_ptr<N> n = new N(i + 10);
						shared_ptr<D> d = new D(i + 20);
						shared_ptr<N> none = null;
						out += shown(n) + shown(d) + shown(null) + shown(none) + shown(new N(i + 30));
						Holder h(n);
						Holder g(5);
						var was = h.swap(d);
						out += `${was.x} ${h.held.x} ${g.swap("z")} ${g.held} ${g.total(1, 2, 3)} ${g.total(1.5, 2, 3)} ${g.swap(null)} ${g.held == null}`;
						Color c = Color::BLUE;
						var vc = c;
						out += mixed(i, i, "q", i) + mixed(i, 1.5, "q", 2.5) + mixed(i, Color::BLUE, "q", 1) + kinds(vc) + kinds(c) + "|";
					}
					return out;
				}
				run();
			)", "");
			check_registers("run", R"(
				function less(var n) { return n < 2; }
				string run() {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						try { out += `${less(i)}`; out += `${less("x")}`; } catch (e) { out += `[${e} ${e.line}]`; }
						try { var big = 9223372036854775807; big += i; out += `${big}`; } catch (e) { out += `[${e}]`; }
					}
					return out;
				}
				run();
			)", "");
		});

		test("a_method_with_a_var_parameter_warms_its_call_site", [this]() {
			// its table stands though a var parameter's row names no storage: the site holds the method, and a reload of the class finds it there
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			jai::detail::engine_access::register_vm(*eng, true);
			eng->inline_word_cutoff(0);   // the call stays one: a copied add has no site to hold the method
			eng->execute("class Sum { int n = 0; void add(var v) { n += v; } } int run(Sum& s) { for (int i = 0; i < 9; ++i) { s.add(i); } return s.n; } Sum s;");
			check_eq((int64_t)36, eng->execute("run(s);").as_int());
			const auto before = jai::detail::engine_access::cells_counters(*eng).class_sites_forgotten;
			eng->execute("class Sum { int n = 0; void add(var v) { n += v * 2; } }");
			check_eq(before + 2, jai::detail::engine_access::cells_counters(*eng).class_sites_forgotten, "the call's site held the method, as the field's read held its slot");
			check_eq((int64_t)108, eng->execute("run(s);").as_int());
		});

		test("a_field_argument_binds_a_reference_parameter", [this]() {
			// o.f, this.f, a chain of members and a T& parameter's own field, each to a T& parameter of a function or a method: the callee writes
			// the field, a destroyed object raises where it is read, and a call whose other argument is the object itself binds as the general call does
			check_registers("run", R"(
				string trace = "";
				class N {
					int x = 0;
					string name = "";
					shared_ptr<N> left = null;
					shared_ptr<N> right = null;
					var any = null;
					float f = 1.5;
					N(int a) { x = a; name = `n${a}`; }
					~N() { trace += `~${x} `; }
					void set(shared_ptr<N>& slot, shared_ptr<N> to) { slot = to; }
					void rewire(N& other) { set(left, other.right); set(other.right, null); set(this.right, new N(x + 100)); }
				}
				class Tree { shared_ptr<N> root = null; N value = N(7); }
				void put(shared_ptr<N>& slot, shared_ptr<N> to) { slot = to; }
				void bump(int& a, float& b, string& c) { a += 1; b *= 2.0; c += "!"; }
				void clear_both(shared_ptr<N>& link, shared_ptr<N>& root) { root = null; if (link != null) { link.x += 1; } link = null; }
				void val_and_ref(shared_ptr<N> v, shared_ptr<N>& r, int k) { r = null; if (v != null) { v.x += k; } }
				void split(shared_ptr<N> orig, shared_ptr<N>& lower, shared_ptr<N>& upper, int value) {
					if (orig == null) { lower = null; upper = null; }
					else if (orig.x < value) { lower = orig; split(orig.right, orig.right, upper, value); }
					else { upper = orig; split(orig.left, lower, orig.left, value); }
				}
				void insert(shared_ptr<N>& root, int x) {
					if (root == null) { root = new N(x); return; }
					if (x < root.x) { insert(root.left, x); } else { insert(root.right, x); }
				}
				string show(shared_ptr<N> n) { if (n == null) { return "."; } return `(${show(n.left)}${n.x}${show(n.right)})`; }
				void var_ref(var& v, var to) { v = to; }
				void tail(shared_ptr<N>& a, int n) { if (n == 0) { a = null; return; } return tail(a.left, n - 1); }
				void round(int i) {
					shared_ptr<N> a = new N(1 + i * 10);
					shared_ptr<N> b = new N(2 + i * 10);
					put(a.left, b);
					put(a.right, new N(3 + i * 10));
					bump(a.x, a.f, a.name);
					trace += `${a.x} ${a.f} ${a.name} ${show(a)};`;
					val_and_ref(a.left, a.left, 5);
					trace += `${show(a)} ${show(b)};`;
					put(a.left, b);
					try { clear_both(a.left, a); } catch (e) { trace += `[${e} ${e.line}]`; }
					trace += `${a == null} ${show(b)};`;
					Tree t;
					for (int k = 0; k < 6; ++k) { insert(t.root, (k * 7 + 3) % 11); }
					trace += show(t.root);
					shared_ptr<N> lo = null;
					shared_ptr<N> hi = null;
					split(t.root, lo, hi, 5);
					trace += `${show(lo)} ${show(hi)};`;
					split(t.root, t.root, hi, 3);
					trace += `${show(t.root)} ${show(hi)};`;
					bump(t.value.x, t.value.f, t.value.name);
					var_ref(b.any, 5); var_ref(b.any, "s"); var_ref(b.x, 9);
					trace += `${t.value.x} ${t.value.f} ${t.value.name} ${b.any} ${b.x};`;
					try { var_ref(b.x, "no"); } catch (e) { trace += `[${e}]`; }
					N p(40); N q(41);
					q.right = new N(42);
					p.rewire(q);
					trace += `${show(p.left)} ${show(q.right)};`;
					shared_ptr<N> o = new N(60);
					o.left = new N(61);
					o.left.left = new N(62);
					tail(o.left, 1);
					trace += show(o);
				}
				string run() { for (int i = 0; i < 3; ++i) { round(i); } return trace; }
				run();
			)", "");
		});

		test("a_handle_argument_is_captured_as_it_stands", [this]() {
			// a by-value handle ahead of an argument that rewrites what it read keeps the object it read; a class value's copy is still taken then
			check_registers("run", R"(
				class V { int n = 0; V(int a) { n = a; } }
				class N { int x = 0; shared_ptr<N> next = null; V held = V(3); N(int a) { x = a; } }
				shared_ptr<N> rewrite(shared_ptr<N> o) { shared_ptr<N> was = o.next; o.next = new N(o.x + 50); o.held.n += 1; return was; }
				string two(shared_ptr<N> a, shared_ptr<N> b) { return `${a == null ? -1 : a.x},${b == null ? -1 : b.x};`; }
				string value(V v, shared_ptr<N> b) { return `${v.n},${b == null ? -1 : b.x};`; }
				string bound(shared_ptr<N>& a, shared_ptr<N> b) { a = b; return `${a == null ? -1 : a.x};`; }
				string run() {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						shared_ptr<N> o = new N(i);
						out += two(o.next, rewrite(o)) + two(o.next, rewrite(o)) + two(rewrite(o), o.next);
						out += value(o.held, rewrite(o)) + bound(o.next, rewrite(o)) + bound(o.next, null) + two(o, o.next) + "|";
					}
					return out;
				}
				run();
			)", "");
		});

		test("a_handle_returns_under_its_functions_type", [this]() {
			// a derived class's handle, any null, a var's handle and a field's: each returns as the declared handle, and what is no handle still raises
			check_registers("run", R"(
				class A {
					int x = 1; shared_ptr<A> next = null; A(int v) { x = v; }
					shared_ptr<A> tail() { return next == null ? null : next; }
					shared_ptr<A> pick(bool b) { return b ? next : null; }
				}
				class B : A { int y = 2; B(int v) : super(v) {} }
				shared_ptr<A> none() { return null; }
				shared_ptr<A> up(shared_ptr<B> b) { return b; }
				shared_ptr<A> field(shared_ptr<A> a) { return a.next; }
				shared_ptr<A> local(int v) { shared_ptr<A> made = new B(v); return made; }
				shared_ptr<A> typed_null() { shared_ptr<B> b = null; return b; }
				shared_ptr<A> dyn(var v) { return v; }
				function any(shared_ptr<A> a) { return a.next; }
				int count(shared_ptr<A> a) { if (a == null) { return 0; } return 1 + count(a.next); }
				string run() {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						shared_ptr<A> a = new A(i);
						a.next = new B(i + 10);
						a.next.next = new A(i + 20);
						out += `${none() == null} ${field(a).x} ${a.tail().x} ${a.pick(true).x} ${a.pick(false) == null} ${typed_null() == null}`;
						out += `${up(new B(i + 30)).x} ${local(i + 40).x} ${count(a)} ${dyn(null) == null} ${dyn(a).x} ${any(a).x}`;
						var w = none(); w = 5; out += `${w}`;
						try { out += `${none().x}`; } catch (e) { out += `[${e} ${e.line}]`; }
						try { out += `${dyn(5).x}`; } catch (e) { out += `[${e}]`; }
						shared_ptr<B> back = dynamic_cast<shared_ptr<B>>(field(a)); out += `${back.y}|`;
						shared_ptr<A> same = field(a); out += `${same == a.next} ${same != a} ${a == none()} ${same == a.next.next}`;
					}
					return out;
				}
				run();
			)", "");
		});

		test("a_var_holds_a_number_as_any_other_does", [this]() {
			// a var's int and float against literals, typed numbers, each other and what is no number: the loop's rows answer as the general operators do
			check_registers("run", R"(
				enum E { ONE = 1, TWO }
				class C { int v = 0; C(int a) { v = a; } bool operator==(const C& o) { return v == o.v; } bool operator<(const C& o) { return v < o.v; } }
				class Plain { int v = 0; }
				string cmp(var a, var b) {
					string s = "";
					s += a == b ? "=" : "."; s += a != b ? "!" : ".";
					try { s += a < b ? "<" : "."; s += a <= b ? "l" : "."; s += a > b ? ">" : "."; s += a >= b ? "g" : "."; } catch (e) { s += `[${e}]`; }
					if (a == b) { s += "e"; } if (a != b) { s += "n"; }
					return s;
				}
				string ari(var a, var b) {
					string s = "";
					try { s += `${a + b} `; } catch (e) { s += `[${e}]`; }
					try { s += `${a - b} `; } catch (e) { s += `[${e}]`; }
					try { s += `${a * b} `; } catch (e) { s += `[${e}]`; }
					try { s += `${a / b} `; } catch (e) { s += `[${e}]`; }
					try { s += `${a % b} `; } catch (e) { s += `[${e}]`; }
					try { s += `${a & b} ${a | b} ${a ^ b} ${a << b} ${a >> b} `; } catch (e) { s += `[${e}]`; }
					var c = a;
					try { c += b; s += `${c} `; c -= b; s += `${c} `; c *= b; s += `${c}`; c = "s"; } catch (e) { s += `[${e}]`; }
					return s;
				}
				float sums(var n) {
					var sum = 0.0;
					for (var i = 0; i <= n; ++i) { sum += math::exp(1.0 / (1.0 + i)); sum += math::max(i, 1.5) + math::abs(-i) + math::pow(i, 2) + math::floor(i) + math::sign(i); }
					return sum;
				}
				string run() {
					string out = "";
					array<var> all = [1, 2, -3, 1.0, 2.5, math::sqrt(-1.0), true, 'a', "a", null, E::ONE, 9223372036854775807];
					for (int r = 0; r < 2; ++r) {
						for (auto& a : all) { for (auto& b : all) { out += cmp(a, b) + ari(a, b) + ";"; } }
					}
					C one(1); C two(2); shared_ptr<C> h = new C(1); shared_ptr<C> g = new C(1); shared_ptr<C> none = null;
					shared_ptr<Plain> p = new Plain(); shared_ptr<Plain> q = new Plain(); shared_ptr<Plain> o = p;
					out += `${one == two} ${one < two} ${one == one} ${h == null} ${null == h} ${none == null} ${h != none} ${h == g} ${p == q} ${p != q} ${p == o} ${p != o}`;
					out += `${sums(50)} ${sums(3.0)}`;
					float typed = 1.5; var iv = 3; typed += iv; int ti = 4; ti += iv; out += `${typed} ${ti}`;
					var x = E::ONE; x += 1; out += `${x} ${x == E::TWO}`;
					return out;
				}
				run();
			)", "");
		});

		test("a_loops_generic_head_compares_the_same_at_its_back_edge", [this]() {
			// the test repeated at the back edge runs its own operator where no row of the loop's takes the operands: an enum beside an int, a class's
			// operators, one that throws, operands no operator takes; and a run out of its budget names the loop as the general form does
			const std::string heads = R"(
				string trace = "";
				enum Sk { SWORDS, MAGIC, COUNT }
				enum State { DORMANT, HUNT = 3, DEAD }
				class V { int n = 0; V(int a) { n = a; } bool operator<(const V& o) { if (n == 99) { throw "operator threw"; } return n < o.n; } bool operator!=(const V& o) { return n != o.n; } }
				class Brain { State state = State::DORMANT; int seen = 0; shared_ptr<Brain> next = null;
					coroutine int think() { while (state == State.DORMANT) { ++seen; if (seen > 3) { state = State.HUNT; } yield seen; } while (state != State.DEAD) { ++seen; if (seen > 6) { state = State.DEAD; } yield seen * 10; } } }
				string run() {
					for (int r = 0; r < 2; ++r) {
						int n = 0; for (int i = 0; i < Sk.COUNT; ++i) { ++n; } for (int i = 0; i != Sk.COUNT; ++i) { ++n; } for (var i = 0; i < Sk.COUNT; ++i) { ++n; } int k = 5; while (k > Sk.MAGIC) { --k; }
						V a(0); V top(3); int turns = 0; while (a < top) { a.n += 1; ++turns; } while (a != V(6)) { a.n += 1; ++turns; }
						trace += `${n} ${k} ${a.n} ${turns}`;
						Brain b; for (int x : b.think()) { trace += `,${x}`; }
						var x = 0; var limit = "z";
						try {
							while (x < limit) {
								x += 1;
							}
						} catch (e) { trace += `[${e} ${e.line}]`; }
						a.n = 97; top.n = 200;
						try {
							while (a < top) {
								a.n += 1;
							}
						} catch (e) { trace += `[${e} ${a.n}]`; }
						string s = ""; while (s != "aaa") { s += "a"; } float f = 0.0; while (f < 2) { f += 0.5; } bool go = true; while (go == true) { go = false; } trace += `${s} ${f} ${go}`;
						shared_ptr<Brain> head = new Brain(); head.next = new Brain(); int count = 0; while (head != null) { head = head.next; ++count; } var h = head; while (h == null) { h = new Brain(); ++count; }
						array<var> mixed = [1, 2.5, V(1), "s", null]; int m = 0; while (mixed[m] != null) { ++m; } trace += `${count} ${m}|`;
					}
					return trace;
				}
				run();
			)";
			check_registers("run", heads, "");
			auto spent = [this](backend_type backend, bool registers) -> std::string {
				auto e = make_default_engine();
				e->set_backend(backend);
				if (registers) { jai::detail::engine_access::register_vm(*e, true); }
				e->execution_budget(0.05);
				try { e->execute("void run(var top) {\n\tvar at = 0;\n\twhile (at < top) {\n\t\tat = 1;\n\t}\n}\nrun(5);"); return "ran out"; }
				catch (const std::exception& error) { return std::string(error.what()) + "\n" + e->format_stack_trace(); }
			};
			check_eq(spent(backend_type::vm, false), spent(backend_type::vm, true));
		});

		test("a_hosts_operator_is_asked_ahead_of_the_loops_compare", [this]() {
			struct marker { int n = 0; };
			auto answer = [](backend_type backend, bool registers) {
				auto e = make_default_engine();
				e->set_backend(backend);
				if (registers) { jai::detail::engine_access::register_vm(*e, true); }
				dynamic_binder<marker>(*e, "Marker").constructor<>().build();
				e->add_function("==", [](const marker&, const jai::script_value&) { return true; });
				return e->execute("string run() { Marker m; string out = \"\"; for (int i = 0; i < 3; ++i) { if (m == null) { out += \"t\"; } else { out += \"f\"; } bool b = m == null; out += `${b}`; } return out; } run();").as_string();
			};
			const std::string expected = answer(backend_type::interpreter, false);
			check_eq(expected, answer(backend_type::vm, false));
			check_eq(expected, answer(backend_type::vm, true));
		});

		test("a_declaration_copies_the_element_its_subscript_reads", [this]() {
			// T x = a[i] over every kind of element: the local is its own value, a class value's a copy, and a value T does not hold raises as it does from anywhere
			check_registers("run", R"(
				string trace = "";
				enum E { A, B = 4 }
				class P { int v = 0; P(int a) { v = a; } ~P() { trace += `~${v} `; } }
				string pick(var& a, var i) { string out = ""; var x = a[i]; out += `${x},`; x = "changed"; out += `${x} ${a[i]};`; return out; }
				void typed(array<var>& vs, int i) {
					try { int n = vs[i]; trace += `int ${n}`; } catch (e) { trace += `[${e} ${e.line}]`; }
					try { string s = vs[i]; s += "!"; trace += `str ${s} ${vs[i]}`; } catch (e) { trace += `[${e} ${e.line}]`; }
					try { float f = vs[i]; trace += `float ${f}`; } catch (e) { trace += `[${e} ${e.line}]`; }
					try { bool b = vs[i]; trace += `bool ${b}`; } catch (e) { trace += `[${e} ${e.line}]`; }
					try { E e = vs[i]; trace += `E ${e}`; } catch (e) { trace += `[${e} ${e.line}]`; }
				}
				void go() {
					array<var> vs = [1, "two", 3.5, null, [1, 2], true, 'c', E::B, new P(1), P(2)];
					array<string> ss = ["a", "b"]; array<char> cs = ['q']; array<E> es = [E::A, E::B]; array<P> ps = [P(7)]; array<shared_ptr<P>> hs = [new P(8)];
					for (int r = 0; r < 2; ++r) {
						for (int i = 0; i < vs.size(); ++i) { typed(vs, i); if (i != 4 && i < 8) { trace += pick(vs, i); } }
						var inner = vs[4]; inner.push(9); trace += `${inner} ${vs[4]}`;
						string s = ss[r]; s += "x"; char c = cs[0]; E e = es[r]; var ve = es[1]; trace += `${s} ${ss} ${c} ${e} ${ve}`;
						P p = ps[0]; p.v = 70; shared_ptr<P> h = hs[0]; h.v += 1; var vh = hs[0]; trace += `${p.v} ${ps[0].v} ${hs[0].v} ${vh.v}`;
						try { var gone = ss[5]; trace += `${gone}`; } catch (e) { trace += `[${e} ${e.line}]`; }
					}
				}
				string run() { go(); return trace; }
				run();
			)", "");
		});

		test("a_range_for_steps_over_every_array_in_the_loop", [this]() {
			// by value, by reference and typed, over typed, untyped and inline arrays, and over a typed reference to an untyped one, whose step answers another way
			check_registers("run", R"(
				class P { int v = 0; P(int a) { v = a; } }
				class Q : P { Q(int a) : super(a) {} }
				int sum(array<int>& xs) { int t = 0; for (int x : xs) { t += x; } for (auto& x : xs) { t += x; } for (int& x : xs) { x += 1; } for (var x : xs) { t += x; } for (const auto& x : xs) { t += x; } return t; }
				int held(array<P>& ps) { int t = 0; for (P p : ps) { p.v += 100; t += p.v; } for (P& p : ps) { p.v += 1; } for (const P& p : ps) { t += p.v; } for (auto& p : ps) { t += p.v; } for (auto p : ps) { p.v = 0; } return t; }
				string text(array<string>& xs) { string t = ""; for (string s : xs) { s += "!"; t += s; } for (var s : xs) { t += s; } for (float f : [1, 2]) { t += `${f}`; } return t; }
				var& open(var& v) { return v; }
				string run() {
					string out = "";
					var dyn = [1, 2, 3]; array<var> any = [4, 5]; array<int> plain = [6, 7]; array<var> bad = [1, "x"]; var texts = ["a", "b"];
					array<P> ps = [P(1), P(2)]; array<var> objs = [P(3), P(4)]; array<P> mixed = [P(5), Q(6)];
					for (int r = 0; r < 3; ++r) {
						array<int>& a = dyn; out += `${sum(a)} ${dyn} ${sum(plain)}`;
						try { array<int>& b = open(any); out += `${sum(b)}`; } catch (e) { out += `[${e}]`; }
						try { array<int>& c = open(bad); for (int x : c) { out += `${x}`; } } catch (e) { out += `[${e} ${e.line}]`; }
						try { for (int x : bad) { out += `${x}`; } } catch (e) { out += `[${e} ${e.line}]`; }
						array<string>& t = texts; array<P>& o = open(objs);
						out += `${text(t)} ${held(ps)} ${held(mixed)} ${held(o)} ${ps[0].v}`;
						int grown = 0; for (var x : any) { if (any.size() < 5) { any.push(x); } ++grown; } out += `${grown} ${any.size()}`; while (any.size() > 2) { any.pop(); }
						for (int x : []) { out += "never"; } for (var x : [[1, 2], [3]]) { for (var y : x) { out += `${y}`; if (y == 1) { break; } } }
						for (float f : plain) { out += `${f}`; } for (var c : "hi") { out += c; } var m = {"k": 1, "j": 2}; for (auto& [k, v] : m) { out += `${k}${v}`; }
					}
					return out;
				}
				run();
			)", "", false, true);
		});

		test("a_maps_get_and_has_answer_in_the_loop", [this]() {
			// a scalar entry or the default lands where it is found; every other entry, a key the map's type refuses and an enum's number take the method
			check_registers("run", R"(
				enum E { A, B }
				class P { int v = 0; P(int a) { v = a; } }
				string look(map<string, int>& m, string k, int d) { return `${m.get(k, d)}${m.has(k)}${m.contains(k)}`; }
				string open(var m, var k, var d) {
					string s = "";
					try { s += `${m.get(k, d)}`; } catch (e) { s += `[${e} ${e.line}]`; }
					try { s += `${m.has(k)}`; } catch (e) { s += `[${e} ${e.line}]`; }
					return s;
				}
				string run() {
					string out = "";
					map<string, int> si = {"a": 1, "bb": 2}; map<int, float> fi = {1: 1.5}; map<string, string> ss = {"x": "y"}; map<string, var> sv = {"n": 1, "s": "t", "z": null, "o": new P(1), "a": [1]};
					map<E, int> ei = {E::A: 5}; map<char, bool> cb = {'c': true}; map<string, shared_ptr<P>> sp = {"p": new P(2)}; map<string, E> se = {"e": E::B};
					for (int r = 0; r < 3; ++r) {
						out += look(si, "a", 9) + look(si, "zz", 9) + `${fi.get(1, 0.0)} ${fi.get(2, 0.5)} ${fi.has(1)} ${ss.get("x", "d")} ${ss.get("q", "d")}`;
						for (auto& k : ["n", "s", "z", "q"]) { out += `${sv.get(k, -1)}${si.get(k, 100)}`; }
						out += `${sv.get("o", null).v} ${sv.get("a", null)} ${ei.get(E::A, 0)} ${ei.get(E::B, 7)} ${ei.has(E::B)} ${cb.get('c', false)} ${cb.has('d')}`;
						out += `${sp.get("p", null).v} ${sp.get("no", null) == null} ${se.get("e", E::A)} ${se.get("nope", E::A)}`;
						out += open(si, "a", 1) + open(si, 5, 1) + open(ei, 0, 9) + open(ei, E::A, 9) + open(fi, 1, "none");
						si[`n${r}`] = r; fi[r + 5] = r; sv["n"] = r + 0.5; sv["o"] = new P(10 + r); cb['c'] = r % 2 == 0; se["e"] = E::A;
						out += `${si} ${fi} ${cb}|`;
					}
					return out;
				}
				run();
			)", "");
		});

		test("an_element_reference_loads_what_its_array_keeps", [this]() {
			// auto& over every kind of array, its element read as a value, stored into maps and written: a copy taken stays, a removed element raises
			check_registers("run", R"(
				class P { int v = 0; P(int a) { v = a; } }
				int len(string s) { return s.size(); }
				string run() {
					string out = "";
					array<string> words = ["a", "bb", "ccc", "a"];
					array<float> fs = [1.5, 2.5]; array<int> is = [1, 2, 3]; array<bool> bs = [true, false]; array<char> cs = ['x', 'y'];
					array<P> ps = [P(1), P(2)]; array<shared_ptr<P>> hs = [new P(3), new P(4)]; array<var> vs = [1, "two", 3.5, null, [1]];
					for (int r = 0; r < 3; ++r) {
						map<string, int> tab = {}; map<int, float> mf = {}; map<string, var> mv = {}; map<char, bool> mb = {};
						for (auto& s : words) { int c = tab.get(s, 0) + 1; tab[s] = c; mv[s] = s; mf[c] = c; out += `${s}${len(s)}`; }
						out += `${tab} ${mv} ${mf}`;
						float t = 0.0; for (auto& f : fs) { t += f; f *= 2.0; mf[1] = f; }
						int k = 0; for (auto& i : is) { k += i; i += 1; }
						for (auto& b : bs) { b = !b; } for (auto& c : cs) { mb[c] = true; mv["c"] = c; }
						for (auto& p : ps) { k += p.v; P q = p; q.v = 50; p.v += 1; }
						for (auto& h : hs) { k += h.v; shared_ptr<P> q = h; q.v += 1; mv["p"] = h; }
						for (auto& v : vs) { var w = v; out += `${w}`; }
						out += `${t} ${k} ${fs} ${is} ${bs} ${mb} ${mv.size()}`;
						mv["p"] = 1; mv["p"] = null; mv["p"] = "x"; mv["p"] += "y"; out += `${mv["p"]}`;
						string text = words[1]; for (auto& s : words) { s += "+"; } out += `${text} ${words}`; for (auto& s : words) { s = s.substr(0, s.size() - 1); }
						auto& last = words[3]; string seen = last; words.push("zz"); out += last; words.pop(); words.insert(0, "00"); out += `${last} ${seen}`; words.remove(0);
						string& gone = words[3]; words.pop(); try { string g = gone; out += g; } catch (e) { out += `[${e} ${e.line}]`; } words.push("a");
					}
					return out;
				}
				run();
			)", "");
			check_registers("run", R"(
				string trace = "";
				class Loud { int n = 0; Loud(int a) { n = a; } ~Loud() { trace += `~${n}`; } }
				string run() {
					map<string, int> typed = {}; var key = 5; var bad = "x"; map<string, var> held = {};
					for (int i = 0; i < 3; ++i) {
						try { typed[key] = 1; } catch (e) { trace += `[${e} ${e.line}]`; }
						try { typed["a"] = bad; } catch (e) { trace += `[${e} ${e.line}]`; }
						held["l"] = new Loud(i);
						held["l"] = i;
						typed[`k${i}`] = i;
						trace += `${held["l"]};`;
					}
					return `${trace}${typed}`;
				}
				run();
			)", "");
		});
	}

private:
	// every function body on registers, and every loop of it: none runs as a cell block (engine_access::loops)
	static void in_registers(engine& eng) {
		jai::detail::engine_access::register_vm(eng, true);
		jai::detail::engine_access::register_loops(eng, jai::detail::engine_access::loops::never);
	}

	// kind_exit: the program's own values differ from what the checker predicts of them (a typed reference over an untyped array), or a typed
	// conversion's operand has no value of the result's kind (a float no int holds), which leaves the register form the same way
	void check_registers(const std::string& function, const std::string& source, const std::string& expected_text, bool ends_in_error = false, bool kind_exit = false) {
		bool raised = false;
		auto answer = [&source, &raised](engine& eng) -> std::string {
			try {
				return eng.execute(source).as_string();
			} catch (const std::exception& error) {
				raised = true;
				return std::string(error.what()) + "\n" + eng.format_stack_trace();
			}
		};
		std::string expected = expected_text;
		if (expected.empty()) {   // the interpreter's answer: a value, or the error and trace a test of one says it compares
			auto spelled = make_default_engine();
			spelled->set_backend(backend_type::interpreter);
			expected = answer(*spelled);
			check_true(raised == ends_in_error, (ends_in_error ? "the oracle raised the error the test is about: " : "the oracle ran the program to its value: ") + expected);
		}
		auto plain = make_default_engine();
		plain->set_backend(backend_type::vm);
		check_eq(expected, answer(*plain));
		auto interpreted = make_default_engine();
		interpreted->set_backend(backend_type::interpreter);
		check_eq(expected, answer(*interpreted));
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		jai::detail::engine_access::register_vm(*eng, true);
		check_eq(expected, answer(*eng));
		auto looped = make_default_engine();   // every body and every loop of it in registers
		looped->set_backend(backend_type::vm);
		in_registers(*looped);
		bool translated = false;
		std::string listed;   // each body the engine compiled, by its listing's first line
		looped->disassembly_sink([&](const std::string& listing, const std::string&) {
			translated = translated || listing.find("== reg " + function + " (") != std::string::npos;
			listed += listing.substr(0, listing.find('\n')) + "; ";
		});
		check_eq(expected, answer(*looped), "loops in registers");
		check_true(translated, function + " runs in register form, of " + listed);
		if (!kind_exit) { check_eq(0ull, jai::detail::engine_access::cells_counters(*looped).kind_exits, function + "'s loops leave the register form for no prediction"); }
		if (!kind_exit) { check_eq(0ull, jai::detail::engine_access::cells_counters(*eng).kind_exits, function + "'s program leaves the register form for no prediction"); }
	}

	// source's answer (its value, or its error and trace) on the VM and on the register VM, where function runs in register form; an empty
	// expected_text: the VM's own answer. The interpreter makes no tail call, so it is not asked
	void check_tail_calls(const std::string& function, const std::string& source, const std::string& expected_text) {
		auto answer = [&source](engine& eng) -> std::string {
			try {
				return eng.execute(source).as_string();
			} catch (const std::exception& error) {
				return std::string(error.what()) + "\n" + eng.format_stack_trace();
			}
		};
		auto plain = make_default_engine();
		plain->set_backend(backend_type::vm);
		const std::string on_vm = answer(*plain);
		const std::string expected = expected_text.empty() ? on_vm : expected_text;
		check_eq(expected, on_vm, function + " on the vm");
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		in_registers(*eng);
		bool translated = false;
		eng->disassembly_sink([&](const std::string& listing, const std::string&) { translated = translated || listing.find("== reg " + function + " (") != std::string::npos; });
		check_eq(expected, answer(*eng), function + " in register form");
		check_true(translated, function + " runs in register form");
	}

	// The steps run in turn in one engine, on the oracle (the interpreter) and on the register VM, whose answers agree step by step: the
	// side exits the register VM took (cell_counters::kind_exits). files: what the steps import or include
	unsigned long long kind_exits_over(const std::vector<std::string>& steps, const std::vector<std::pair<std::string, std::string>>& files = {},
	                                   backend_type oracle = backend_type::interpreter) {
		const std::filesystem::path dir = test_temp_directory() / "register_vm_kind_exits";
		auto answers = [&](engine& eng) {
			std::filesystem::remove_all(dir);
			std::filesystem::create_directories(dir);
			for (const auto& [name, text] : files) { std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << text; }
			jai::stdlib::register_all(eng);
			eng.add_include_path(dir.string());
			eng.import_recheck_interval(0);
			eng.add_function("replace_file", [&dir](const std::string& name, const std::string& by) {
				std::filesystem::copy_file(dir / by, dir / name, std::filesystem::copy_options::overwrite_existing);
			});
			std::vector<std::string> out;
			for (const std::string& step : steps) {
				try {
					out.push_back(eng.execute(step).to_string());
				} catch (const std::exception& error) {
					out.push_back(std::string("raised: ") + error.what());
				}
			}
			return out;
		};
		auto spelled = make_default_engine();
		spelled->set_backend(oracle);
		const std::vector<std::string> expected = answers(*spelled);
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		in_registers(*eng);
		const std::vector<std::string> got = answers(*eng);
		for (size_t i = 0; i < steps.size(); ++i) { check_eq(expected[i], got[i], "step " + std::to_string(i)); }
		std::error_code ignored;
		std::filesystem::remove_all(dir, ignored);
		return jai::detail::engine_access::cells_counters(*eng).kind_exits;
	}

	static size_t count_of(const std::string& listing, const std::string& text) {
		size_t found = 0;
		for (size_t at = listing.find(text); at != std::string::npos; at = listing.find(text, at + text.size())) { ++found; }
		return found;
	}

	// the listing's first line that holds text; empty: none does
	static std::string line_with(const std::string& listing, const std::string& text) {
		const size_t at = listing.find(text);
		if (at == std::string::npos) { return {}; }
		const size_t from = listing.rfind('\n', at) + 1, to = listing.find('\n', at);   // no line break before it: npos + 1 is 0
		return listing.substr(from, to == std::string::npos ? to : to - from);
	}

	// function's register listing once source ran on the register VM; empty: it has none
	std::string register_listing(const std::string& function, const std::string& source) {
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		in_registers(*eng);
		std::string found;
		eng->disassembly_sink([&](const std::string& listing, const std::string&) {
			const size_t at = listing.find("== reg " + function + " (");
			if (at == std::string::npos) { return; }
			const size_t end = listing.find("\n== ", at + 1);
			found = listing.substr(at, end == std::string::npos ? end : end - at);
		});
		eng->execute(source);
		return found;
	}

	// a listing without its template strings' joins (BIN_VV ... join ...), for a check that no arithmetic in it is generic
	static std::string without_joins(const std::string& listing) {
		std::string result;
		for (size_t at = 0; at < listing.size();) {
			const size_t end = listing.find('\n', at);
			const std::string line = listing.substr(at, end == std::string::npos ? end : end - at + 1);
			if (line.find(" join ") == std::string::npos) { result += line; }
			at = end == std::string::npos ? listing.size() : end + 1;
		}
		return result;
	}
};

} // namespace jai::foundry::tests

using register_vm_tests = jai::foundry::tests::register_vm_tests;
FOUNDRY_REGISTER(register_vm_tests)
