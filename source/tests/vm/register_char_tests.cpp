#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// Characters and enums' values read as numbers in register form (C2I, CMP_JMP_CK), and what a loop's typed words rest on: each program on the interpreter, the VM and the
// register form with its loops as blocks once hot, at once and never
class register_char_tests : public suite {
public:
	register_char_tests() : suite("Register Characters") {}

	void forge_tests() override {
		test("a_character_beside_a_number_is_its_unsigned_byte", [this]() {
			const std::string listing = agree(R"(
				string text = "Hello, World 0123!\xff\x80";
				string run() {
					int h = 5381; int c = 0; float t = 0.0;
					for (int i = 0; i < text.size(); ++i) {
						h = (h * 33 + text[i]) & 0xFFFFFF; h = h ^ text[i]; h += text[i]; h -= text[i];
						c += text[i] * text[text.size() - 1 - i]; t += text[i]; t = t * 0.5 + text[i] / 2.0;
						if (text[i] > 97.5) { ++c; } if (97 <= text[i]) { ++c; } if (text[i] >= text[0]) { ++c; }
						c += cast<int>(text[i]); t += cast<float>(text[i]);
					}
					return `${h} ${c} ${t}`;
				}
				run())", "run");
			check_true(listing.find("C2I") != std::string::npos, "the characters are converted by a word of their own: " + listing);
			check_true(listing.find("ADD_VV") == std::string::npos, "no sum of them is the general one: " + listing);
		});
		test("both_sides_a_character", [this]() {
			agree(R"(
				int bad(string s) {
					int n = 0;
					for (int i = 0; i < s.size(); ++i) {
						if (s[i] == s[s.size() - 1 - i]) { n += 1; }
						if (s[i] < s[s.size() - 1 - i]) { n += 100; }
						n += s[i] - s[s.size() - 1 - i] + s[i] * s[0];
					}
					return n;
				}
				bad("abca\xff"))", "bad");
		});
		test("a_leaf_over_a_character_inlines", [this]() {
			const std::string listing = agree(R"(
				int digit(char c) { return c - '0'; }
				int number(string s) { int n = 0; for (int i = 0; i < s.size(); ++i) { char c = s[i]; n = n * 10 + digit(c); } return n; }
				number("90210"))", "number");
			const std::string ranged = agree(R"(
				int digit(char c) { return c - '0'; }
				int number(string s) { int n = 0; for (char c : s) { n = n * 10 + digit(c); } return n; }
				number("90210"))", "number");
			check_true(ranged.find("CALL_DIRECT") > ranged.find("kind exits") && ranged.find("LOAD_I16 k0 = 10") != std::string::npos, "a range loop's words are a loop's: " + ranged);
			check_true(listing.find("CALL_DIRECT") > listing.find("kind exits"), "digit's words are in number's: " + listing);
		});
		test("a_constant_a_leaf_passes_on_is_read_as_often_as_its_parameter", [this]() {
			const std::string listing = agree(R"(
				int shr(int x, int n) { return (x >> n) & ((1 << (64 - n)) - 1); }
				int halves(int x, int y) { return shr(x, 32) + shr(y, 32); }
				float square(float x, float by) { return x * by + by * by; }
				float grown(float x) { return square(x, 1.5) - square(0.5, x); }
				int own(int x, int n) { n = n + 1; return x * n + n; }
				int owned(int x) { return own(x, 7) + own(7, x); }
				string run(int s) {
					int r = 0; float f = 0.25;
					for (int i = 0; i < 6; ++i) { r += halves(s + i, r) + owned(i); f = grown(f) * 0.25; }
					for (int v : [3, 5, 8]) { if (v == 5) { continue; } r += halves(s + v, r) + owned(v); f = grown(f) * 0.25; }
					return `${r} ${f}`;
				}
				run(88172645463325252))", "run");
			check_true(listing.find("CALL_DIRECT") > listing.find("kind exits"), "the leaves are in the loop: " + listing);
		});
		// the checker's prediction is of a character; the value is what the container holds
		test("a_value_that_is_no_character_keeps_its_own_arithmetic", [this]() {
			agree(R"(
				string sum(var a, int n) { var t = 0; for (int i = 0; i < n; ++i) { t = t + a[i]; var x = a[i]; if (x == a[0]) { t = t + 1; } } return `${t}`; }
				sum("Hello", 5) + sum([1, 2, 3], 3) + sum([1.5, 2.5], 2) + sum(['a', 2, 2.5, 'b'], 4))", "sum");
		});
		test("a_character_joins_text_as_one", [this]() {
			agree("string twice(string s) { string o = \"\"; for (int i = 0; i < s.size(); ++i) { o = o + s[i]; o += s[i]; } return o; } twice(\"ab\\xff\")", "twice");
		});
		test("a_sum_over_the_range_raises_where_it_did", [this]() {
			agree("int over(string s) { int t = 9223372036854775700; for (int i = 0; i < s.size(); ++i) { t = t + s[i]; } return t; } over(\"zz\")", "over");
			agree("int past(string s) { int t = 0; for (int i = 0; i < 9; ++i) { t += s[i]; } return t; } past(\"abc\")", "past");
		});
		// x[i] beside a call is read before it: its own kind, and the value it had then
		test("an_element_ahead_of_a_call_keeps_its_kind_and_its_moment", [this]() {
			const std::string listing = agree(R"(
				float scale(int i) { return i * 0.5; }
				float dot(array<float>& x, int n) { float a = 0.0; for (int i = 0; i < n; ++i) { a = a + x[i] * scale(i); } return a; }
				array<float> xs = [1.5, 2.5, 3.5, 4.5];
				dot(xs, 4))", "dot");
			check_true(listing.find("MUL_VV") == std::string::npos && listing.find("DEREF_TOP") == std::string::npos, "the element is a float to the words after it: " + listing);
			agree(R"(
				array<int> xs = [1, 2, 3, 4];
				int change(int i) { xs[i] = 100; if (i == 2) { xs.clear(); for (int k = 0; k < 4; ++k) { xs.push(7 + k); } } return 1; }
				string run() { int t = 0; for (int i = 0; i < 4; ++i) { t = t * 3 + xs[i] * change(i); } return `${t} ${xs}`; }
				run())", "run");
		});
		test("an_element_ahead_of_a_call_from_an_array_of_anything", [this]() {
			agree(R"(
				int one(int i) { return 1; }
				string run(array<var>& x) { var t = 0; for (int i = 0; i < x.size(); ++i) { t = t + x[i] * one(i); } return `${t}`; }
				array<var> xs = [1, 2.5, 'a'];
				run(xs))", "run");
		});
		test("every_compare_of_two_numbers", [this]() {
			agree(R"(
				string ints(array<int> v) {
					string o = "";
					for (int a : v) { for (int b : v) {
						if (a < b) { o += "l"; } if (a <= b) { o += "L"; } if (a == b) { o += "e"; } if (a != b) { o += "n"; } if (a > b) { o += "g"; } if (a >= b) { o += "G"; }
						if (!(a < b)) { o += "1"; } if (!(a <= b)) { o += "2"; } if (!(a == b)) { o += "3"; } if (!(a != b)) { o += "4"; } if (!(a > b)) { o += "5"; } if (!(a >= b)) { o += "6"; }
						if (a < 3) { o += "x"; } if (a >= -2) { o += "y"; } bool k = a < b; bool m = a != b; if (k == m) { o += "z"; }
					} o += " "; }
					return o;
				}
				ints([-9223372036854775807, -2, 0, 3, 9223372036854775807]))", "ints");
			agree(R"(
				string floats(array<float> v) {
					string o = "";
					for (float a : v) { for (float b : v) {
						if (a < b) { o += "l"; } if (a <= b) { o += "L"; } if (a == b) { o += "e"; } if (a != b) { o += "n"; } if (a > b) { o += "g"; } if (a >= b) { o += "G"; }
						if (!(a < b)) { o += "1"; } if (!(a <= b)) { o += "2"; } if (!(a == b)) { o += "3"; } if (!(a != b)) { o += "4"; } if (!(a > b)) { o += "5"; } if (!(a >= b)) { o += "6"; }
						bool k = a < b; bool m = a != b; bool q = a >= b; if (k == m) { o += "z"; } if (q) { o += "q"; }
					} o += " "; }
					return o;
				}
				float zero = 0.0; float huge = 1e308;
				floats([-1.5, 0.0, -0.0, 2.5, huge * 10.0, -huge * 10.0, (huge * 10.0) - (huge * 10.0)]))", "floats");
		});
		test("a_loop_whose_test_is_a_constant", [this]() {
			const std::string listing = agree(R"(
				int run() { int n = 0; while (true) { n = n + 3; if (n > 50) { break; } if (n % 2 == 0) { continue; } n = n + 1; } while (false) { n = 0; } for (;;) { n = n + 1; if (n > 60) { return n; } } }
				run())", "run");
			check_true(listing.find("JFALSE_B") == std::string::npos, "a constant is not tested: " + listing);
			agree("int pick() { bool on = true; bool off = false; int n = 0; if (true) { n += 1; } if (false) { n += 2; } n += on && true ? 4 : 0; n += off || false ? 8 : 0; return n; } pick()", "pick");
		});
		// ref[y * w + x], this.field[i + 1] = v: the container is subscripted where it lives, behind its index's arithmetic
		test("a_container_is_fetched_behind_its_index", [this]() {
			const std::string listing = agree(R"(
				class Grid {
				  array<float> heat; array<int> code; int w; var base = 1; int at = 2;
				  Grid(int n) : w(n) { for (int i = 0; i < n * n; ++i) { heat.push(i * 0.5); code.push(i); } }
				  float around(int x, int y) { return this.heat[y * w + x] + heat[(y + 1) * w + x - 1] + heat[base] + code[at] + this.heat[this.at]; }
				  float step() {
				    auto& ht = heat; float s = 0.0;
				    for (int y = 1; y < w - 1; ++y) { int row = y * w;
				      for (int x = 1; x < w - 1; ++x) {
				        const int r = (x * 7 + y) % 4;
				        ht[row + x] = (ht[row - w + x] + ht[row + x + (r == 3 ? 0 : r - 1)] + ht[row + x] * 2.0) * 0.25;
				        s += ht[row + x] + around(x, y);
				      } }
				    return s;
				  }
				  void shift() { for (int i = 0; i + 1 < heat.size(); ++i) { heat[i] = heat[i + 1]; code[i + 1] = i; code[at] = code[base + 1]; } }
				}
				int sum(const array<int>& a, int k) { int t = 0; for (int i = 0; i < 4; ++i) { t += a[i * 2 + k]; } return t; }
				string run() {
				  Grid g(12); float s = 0.0; for (int i = 0; i < 40; ++i) { s += g.step(); g.shift(); }
				  var j = 3; auto& c = g.code; var u = c[j] + c[j + 1];
				  return `${s} ${sum(g.code, 3)} ${u}`;
				}
				run();
			)", "step");
			size_t in_place = 0;
			for (size_t at = listing.find("DEREF_INDEX"); at != std::string::npos; at = listing.find("DEREF_INDEX", at + 1)) { ++in_place; }
			check_true(in_place == 3 && listing.find("ADD_VV") == std::string::npos, "an index of plain arithmetic copies no handle, and a conditional's int is one: " + listing);
			agree(R"(
				class P { var w = 2; array<int> a = [1, 2, 3, 4, 5, 6, 7, 8]; int read(int i) { return a[i + w]; } void put(int i) { a[i * w] = i; } }
				string run() {
				  P p; int s = 0; string r = "";
				  for (int i = 0; i < 200; ++i) {
				    if (i == 150) { p.w = "x"; }
				    if (i == 170) { p.w = 1.0; }
				    if (i == 180) { p.w = 3; }
				    try { s += p.read(i % 5); p.put(i % 3); } catch (e) { r = `${e}`; ++s; }
				  }
				  return `${s} ${r} ${p.a}`;
				}
				run();
			)", "read");
		});
		test("a_dead_references_error_comes_before_its_indexs", [this]() {
			agree(R"(
				int pop_then(array<array<int>>& g, int x) { auto& row = g[1]; g.pop(); return row[x + 1]; }
				int only(array<array<int>>& g, int x) { auto& row = g[1]; return row[x + 1]; }
				void put(array<array<int>>& g, int x) { auto& row = g[1]; g.pop(); row[x * 2] = 4; }
				void div(array<array<int>>& g, int x) { auto& row = g[1]; row[7 / x] = 4; }
				string tried(int k, int x) {
				  array<array<int>> g = [[1, 2, 3], [4, 5, 6]];
				  try { if (k == 0) { return `${pop_then(g, x)}`; } if (k == 1) { return `${only(g, x)}`; } if (k == 2) { put(g, x); } if (k == 3) { div(g, x); } return `${g}`; } catch (e) { return `${e}`; }
				}
				string run() { string all = ""; for (int k = 0; k < 4; ++k) { for (int x : [0, 1, 5, 9223372036854775807]) { all += `${k} ${x}: ${tried(k, x)}
				`; } } return all; }
				run();
			)", "pop_then");
		});
		// An enum's value compares as its number: by the compare's own word against a member of an enum, tested where the checker alone says it is one
		test("an_enums_value_beside_a_member_compares_as_its_number", [this]() {
			const std::string reads = R"(
				enum Kind { none, number, plus = 5, minus = -3, wide = 300, far = 70000 } enum Other { first, second, fifth = 5 }
				class Token { Kind kind = Kind::none; Token(Kind k) { kind = k; } Kind own() { return kind; } int of() { if (kind == Kind::plus) { return 1; } return kind == Kind::minus ? 2 : 3; } }
				class Base { static const Kind usual = Kind::plus; }
				Kind next(Kind k) { switch (k) { case Kind::none: return Kind::number; case Kind::number: return Kind::plus; case Kind::plus: return Kind::minus; case Kind::minus: return Kind::wide; case Kind::wide: return Kind::far; default: return Kind::none; } }
			)";
			const std::string listing = agree(reads + R"(
				string tell(Kind k, Token& t, array<Kind>& ks, map<string, Kind>& m, int i) {
					string r = "";
					if (k == Kind::plus) { r += "a"; } if (Kind::plus == k) { r += "b"; } if (k != Kind::minus) { r += "c"; } if (k < Kind::plus) { r += "d"; } if (Kind::minus < k) { r += "e"; }
					if (t.kind == Kind::plus) { r += "f"; } if (t.own() == Kind::minus) { r += "g"; } if (ks[i] >= Kind::number) { r += "h"; } if (m["k"] == Kind::none) { r += "i"; }
					if (k == Other::fifth) { r += "j"; } if (k == Kind::wide || k == Kind::far) { r += "k"; } if (t.own() == Kind::wide || t.own() >= Kind::far) { r += "l"; } if (t.own() == k) { r += "m"; }
					if (k == 5) { r += "n"; } if (t.own() < 4.5) { r += "o"; } if (k == Base::usual) { r += "p"; }
					bool same = t.own() == Kind::number; bool other = k != Kind::number; return r + `${same}${other}${t.of()}${next(k)} `;
				}
				string all() {
					string r = ""; array<Kind> ks = [Kind::none, Kind::number, Kind::plus, Kind::minus, Kind::wide, Kind::far]; map<string, Kind> m = {"k": Kind::none};
					for (int i = 0; i < ks.size(); ++i) { Token t(ks[i]); r += tell(ks[ks.size() - 1 - i], t, ks, m, i); m["k"] = next(m["k"]); }
					return r;
				}
				all() + all())", "tell");
			check_true(listing.find("== enum 5)") != std::string::npos, "a predicted value is tested by the compare: " + listing);
			check_true(listing.find("== -3)") != std::string::npos, "a call's result is an enum's value already: " + listing);
			const std::string turned = agree(reads + "Kind k = Kind::none; string r = \"\"; for (int i = 0; i < 9; ++i) { k = next(k); r += to_string(k); } r", "next");
			check_true(turned.find("CMP_JMP_VV") == turned.rfind("CMP_JMP_VV") && turned.find("== enum -3)") != std::string::npos, "a switch over one: " + turned);
		});
		// what the checker takes for an enum's value is whatever the place holds: a null, a reference, another type a reload gave it
		test("what_is_no_enums_value_compares_as_ever", [this]() {
			agree(R"(
				enum Kind { none, number, plus }
				string seen(array<var>& xs) { string r = ""; for (int i = 0; i < xs.size(); ++i) { auto x = xs[i]; if (x == Kind::number) { r += "y"; } else { r += "n"; } if (x != Kind::none) { r += "+"; } } return r; }
				string held() { Kind k = Kind::none; string r = ""; auto step = [&]() { k = k == Kind::none ? Kind::number : k == Kind::number ? Kind::plus : Kind::none; }; for (int i = 0; i < 7; ++i) { step(); Kind& a = k; if (a == Kind::plus) { r += "p"; } if (k == Kind::number) { r += "n"; } } return r; }
				seen([Kind::number, 1, 1.0, "1", null, true, Kind::none, 'a']) + held())", "held");
			agree(R"(
				enum Kind { none, number } class Slot { shared_ptr<Slot> next; Kind kind = Kind::number; }
				string walk(shared_ptr<Slot> s) { int n = 0; while (s->kind == Kind::number) { ++n; s = s->next; } return `${n}`; }
				auto a = make_shared<Slot>(); a->next = make_shared<Slot>(); walk(a))", "walk");
			agree(R"(
				enum_flags Way { left, right, up }
				string ways(Way w) { string r = ""; for (int i = 0; i < 4; ++i) { if (w == Way::left) { r += "l"; } if ((w | Way::up) == Way::up) { r += "u"; } if (w != Way::right) { r += "."; } w = w | Way::right; } return r; }
				ways(Way::left))", "ways");
		});
		// past a join, a value is the number every way in left
		test("a_conditionals_value_keeps_its_kind", [this]() {
			agree(R"(
				string joins(int n) {
				  int a = 0; float f = 0.0; var v = 0; string t = ""; bool b = false;
				  for (int i = 0; i < n; ++i) {
				    a += 1 + (i % 3 == 0 ? 0 : i - 1) * (i > 4 ? 2 : i > 2 ? 3 : i);
				    f = f * 0.5 + (i % 2 == 0 ? 0.5 : f) + (i % 4 == 1 ? 1 : 2.5);
				    v = v + (i % 5 == 0 ? 1 : 0.25) + (i % 7 == 0 ? v : 1);
				    b = (i % 3 == 0 && i % 2 == 0) || (b ? i > 5 : i < 3);
				    t = t + (i % 2 == 0 ? "a" : `${i}`) + (b ? "1" : "0");
				    if ((i % 2 == 0 ? a > 3 : b) && (b ? true : i % 3 == 1)) { a += 3; }
				    a += switch_of(i) + (i % 6 == 0 ? (i % 4 == 0 ? 7 : a % 5) : 9);
				  }
				  return `${a} ${f} ${v} ${t} ${b}`;
				}
				int switch_of(int i) { switch (i % 3) { case 0: return i > 3 ? 1 : 2; case 1: return 5; default: return i - (i > 9 ? 9 : 1); } }
				joins(30);
			)", "joins");
		});
	}

private:
	// one answer (a value, or an error and its trace) on every backend and every way a register body's loops run; function's register listing
	std::string agree(const std::string& a_source, const std::string& a_function) {
		using loops = jai::detail::engine_access::loops;
		auto answer = [&a_source](engine& a_engine) -> std::string {
			try {
				return a_engine.execute(a_source).to_string();
			} catch (const std::exception& error) {
				return std::string(error.what()) + "\n" + a_engine.format_stack_trace();
			}
		};
		auto fresh = [](backend_type a_backend, bool a_registers = false) {
			auto result = make_default_engine();
			result->set_backend(a_backend);
			jai::detail::engine_access::register_vm(*result, a_registers);   // before the library: the VM reads it as it is made
			jai::stdlib::register_all(*result);
			return result;
		};
		const std::string expected = answer(*fresh(backend_type::interpreter));
		check_eq(expected, answer(*fresh(backend_type::vm)), "the vm");
		std::string result;
		for (const loops way : { loops::when_hot, loops::at_once, loops::never }) {
			auto e = fresh(backend_type::vm, true);
			jai::detail::engine_access::register_loops(*e, way);
			e->disassembly_sink([&](const std::string& a_listing, const std::string&) { if (a_listing.find("== reg " + a_function + " (") == 0) { result = a_listing.substr(0, a_listing.find("\n== ")); } });
			check_eq(expected, answer(*e), "register form, loops " + std::to_string(static_cast<int>(way)));
		}
		check_true(!result.empty(), a_function + " runs in register form");
		return result;
	}
};
}
using register_char_tests = jai::foundry::tests::register_char_tests;
FOUNDRY_REGISTER(register_char_tests)
