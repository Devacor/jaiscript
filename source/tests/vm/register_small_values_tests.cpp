#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <array>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// Small class values written with their operators: the operator's own call from every left operand a declaration gives a class (binary_expr::proven_operator),
// and what sends one to the general operation. Each program on the interpreter, the VM and its reference mode, and the register form with its loops as
// blocks once hot, at once and never, over either VM's source
class register_small_values_tests : public suite {
public:
	register_small_values_tests() : suite("Register Small Values") {}

	void forge_tests() override {
		test("every_left_operand_a_declaration_gives_a_class_is_a_call_of_its_operator", [this]() {
			for (const std::string left : { "loc", "d", "rl", "G", "GS[0]", "lb.at", "rb.at", "hb.at", "GB.at", "w.rows[0][0].at", "vs[i % 2]", "lv[0]", "w.m[\"a\"]", "ms[\"a\"]", "GW.rows[0][0].at",
			                                "pick(0)", "rb.ref()", "lb.ref()", "w.inner().at", "w.list()[0]", "vs[0].val()", "rl.val()", "rb.at.val()", "h.val()", "vs.front()", "vs.back()", "ec", "make()",
			                                "(i % 2 == 0 ? vs[0] : vs[1])", "(rl + d)", "(rb.at + d)", "(vs[0] + d)", "ns::nv", "S::sv" }) {
				operates(k_kinds + "float run(array<V>& vs, B& rb, W& w, map<string, V>& ms, const V& d, V loc, shared_ptr<V> h, shared_ptr<B> hb) {\n"
				         "	V& rl = vs[0]; auto ec = vs[1]; B lb = B(); array<V> lv = [V(5.0, 6.0)]; float s = 0.0;\n"
				         "	for (int i = 0; i < 6; ++i) { V r = " + left + " + d; s = s * 0.5 + r.x * 100.0 + r.y; }\n"
				         "	return s + rl.x + ec.x + lb.at.x + lv[0].x;\n}\n"
				         "run(GS, GB, GW, GW.m, V(0.25, 0.5), V(7.0, 8.0), make_shared<V>(9.0, 10.0), make_shared<B>())", "run");
			}
			for (const std::string left : { "at", "this.at", "ref()", "held[0]", "this.held[1]" }) {
				operates(k_kinds + "class Own { V at = V(1.0, 2.0); array<V> held = [V(3.0, 4.0), V(5.0, 6.0)]; V& ref() { return at; }\n"
				         "	float run(const V& d) { float s = 0.0; for (int i = 0; i < 6; ++i) { V r = " + left + " + d; s = s * 0.5 + r.x * 100.0 + r.y; } return s; } }\n"
				         "Own o; o.run(V(0.25, 0.5))", "run");
			}
		});

		test("every_operator_over_an_element_and_a_field_of_a_reference", [this]() {
			agree(k_kinds + R"(
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 6; ++i) {
						V& e = vs[i % 2]; V a = vs[i % 2] - d; V c = b.at * 2.0; V f = e / 4.0; V g = vs[0] % 2.0;
						b.at = b.at + vs[i % 2]; vs[i % 2] = vs[i % 2] - b.at * 0.25;
						r += `${a.x} ${c.y} ${f.x} ${g.x} ${b.at.x} ${e.x} ${vs[0] < vs[1]} ${vs[0] <= d} ${b.at > d} ${b.at >= vs[1]} ${(vs[0] - d).val().x}\n`;
					}
					return r;
				}
				run(GS, GB, V(0.25, 0.5)))", "run");
		});

		test("every_value_operator_a_class_declares_is_a_call_of_it", [this]() {
			for (const std::string op : { "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "==", "!=", "<", "<=", ">", ">=", "<=>" }) {
				const bool compares = op.find_first_of("=<>") != std::string::npos && op != "<<" && op != ">>";
				const std::string gives = op == "<=>" ? "int" : compares ? "bool" : "V", answer = op == "<=>" ? "n - o.n" : compares ? "n < o.n" : "V(n * 10 + o.n)";
				for (const std::string parameter : { "const V& o", "V o" }) {
					const run_result r = agree("class V { int n = 0; V(int a) { n = a; } " + gives + " operator" + op + "(" + parameter + ") { return " + answer + "; }" + (op == "-" || op == "+" ? " V operator" + op + "() { return V(-n); }" : "") + " }\n"
					    "string text(bool b) { return b ? \"t\" : \"f\"; } string text(int i) { return `${i}`; } string text(const V& v) { return `V${v.n}`; }\n"
					    "string run(array<V>& vs, V a, const V& d) { string s = \"\"; for (int i = 0; i < 6; ++i) { auto q = vs[i % 2] " + op + " d; auto w = a " + op + " vs[i % 2]; s += text(q) + text(w) + text(d " + op + " a) + \" \"; } return s; }\n"
					    "array<V> vs = [V(3), V(5)]; run(vs, V(4), V(4))", "run");
					size_t calls = 0;
					for (size_t at = r.source.find("\tCLASS_OP"); at != std::string::npos; at = r.source.find("\tCLASS_OP", at + 1)) { ++calls; }
					check_eq(size_t{ 3 }, calls, op + "(" + parameter + ") in the vm: " + r.source);
					check_true(r.registers.find("= " + op + "(") != std::string::npos, op + "(" + parameter + ") in the registers: " + r.registers);
				}
			}
		});

		// a != b is !(a == b) and a < b is (a <=> b) < 0 for a class that declares no != and no <; a derived class, an extend and a reload that declare one answer with it
		test("a_comparison_another_operator_answers_is_a_call_of_that_one", [this]() {
			const run_result r = agree(R"(
				int asked = 0;
				class V { int n = 1; V(int a) { n = a; } bool operator==(const V& o) { asked += 1; return n == o.n; } int operator<=>(const V& o) { asked += 10; return n - o.n; } }
				class D : V { D(int a) : super(a) {} bool operator<(const V& o) { asked += 100; return true; } bool operator!=(const V& o) { asked += 100; return true; } }
				class E : V { E(int a) : super(a) {} int operator<=>(const V& o) override { asked += 5; return o.n - n; } bool operator==(const V& o) override { asked += 5; return false; } }
				class Late : V { Late(int a) : super(a) {} bool operator!=(const V& o) { asked += 70; return false; } }
				string said(bool b) { const string r = `${b ? "t" : "f"}${asked} `; asked = 0; return r; }
				string run(array<V>& vs, V& h, V a, shared_ptr<V> none) {
					string s = "";
					for (int i = 0; i < 12; ++i) {
						V& v = vs[i % 3];
						s += said(v != a) + said(v < a) + said(v <= a) + said(v > a) + said(v >= a) + said(a != v) + said(a < v) + said(a != none) + said(h != a) + said(h < a);
						if (v != a || a >= v) { s += "|"; }
						if (v < a) { s += "w"; }
						s += "\n"; asked = 0;
						if (i == 5) { reload("extend(HS[0], Late);"); }
						if (i == 8) { reload("class V { int n = 1; V(int a) { n = a; } bool operator==(const V& o) { asked += 1; return n == o.n; } int operator<=>(const V& o) { asked += 10; return n - o.n; } bool operator!=(const V& o) { asked += 1000; return false; } bool operator<(const V& o) { asked += 1000; return false; } }"); }
					}
					return s;
				}
				array<V> VS = [V(3), D(4), E(5)]; array<shared_ptr<V>> HS = [make_shared<V>(3)]; run(VS, HS[0], V(4), null))", "run");
			size_t calls = 0;
			for (size_t at = r.source.find("\tCLASS_OP"); at != std::string::npos; at = r.source.find("\tCLASS_OP", at + 1)) { ++calls; }
			check_eq(size_t{ 12 }, calls, "every comparison but the one whose operand may be null: " + r.source);
			check_true(r.registers.find("= ==(") != std::string::npos && r.registers.find("= <=>(") != std::string::npos, "in the registers: " + r.registers);
		});

		test("methods_of_one_name_and_different_counts_run_in_the_registers_as_one_alone_does", [this]() {
			// a derived class that overrides one leaves it a call, as it does where one method stands alone
			const std::string overriding = "float sub(const V& o) override { return x * 100.0 - o.x; } float sub() override { return -x; }";
			for (const std::string& less : { overriding, std::string() }) {
				const run_result r = agree(R"(
					class V { float x = 0.0; V(float a) { x = a; } float sub(const V& o) { return x - o.x; } float sub() { return -x; } float twice() { return sub() * 2.0; } }
					class Less : V { Less(float a) : super(a) {} )" + less + R"( }
					class Same : V { Same(float a) : super(a) {} }
					string run(array<V>& vs, const V& d) {
						string s = "";
						for (int i = 0; i < 12; ++i) {
							V& v = vs[i % 3]; s += `${v.sub(d)} ${v.sub()} ${v.twice()} ${d.sub(v)} `;
							if (i == 5) { reload("class V { float x = 0.0; V(float a) { x = a; } float sub(const V& o) { return x + o.x; } float sub(float a) { return a; } float sub() { return x; } float twice() { return sub() * 3.0; } }"); }
						}
						return s;
					}
					array<V> vs = [V(1.0), Same(2.0), Less(3.0)]; run(vs, V(0.5))
				)", "run");
				check_eq(less.empty(), r.registers.find("GUARD_CLASS") != std::string::npos, "sub(d) and sub() stand in the call's place: " + r.registers);
			}
		});

		// a null, a handle's own object and an operand the operator does not take are answered as the general operation answers them, by a derived class's operators too
		test("a_comparison_asks_what_the_general_operation_asks", [this]() {
			check_eq(std::string(
				"true 1, true 1, true 1, false 0, true 1, true 1, true 1, \n"
				"false 10, false 10, false 10, true 0, false 10, false 10, \n"
				"false 10000, false 10000, true 100, false 100, false 10000, false 1000, false 1000, \n"
				"0 0 -1 0 both same\n"
				"true 1012, false 5, true 1, false 0, true 1, true 1, false 0, \n"
				"false 10, false 10, false 10, true 0, false 10, true 0, \n"
				"false 10000, false 10000, true 100, false 100, false 10000, false 1000, false 1000, \n"
				"0 0 -1 0 both same\n"
				"true 1012, false 1, true 1, false 0, true 1, true 1, false 0, \n"
				"false 10, true 10, false 10, true 0, false 10, true 0, \n"
				"false 10000, false 10000, true 100, false 100, false 10000, true 10000, false 1000, \n"
				"0 1 -1 0 same\n"), agree(R"(
				int asked = 0;
				class V {
					int n = 1; V(int a) { n = a; } V& me() { return this; }
					bool operator==(const V& o) { asked += 1; return n == o.n; } bool operator!=(V o) { asked += 10; return n != o.n; }
					bool operator<(float o) { asked += 100; return n < o; } bool operator>(const V& o) { asked += 1000; return n > o.n; } int operator<=>(const V& o) { asked += 10000; return n - o.n; }
					V operator-(const V& o) { return V(n - o.n); } V operator-() { return V(-n); }
				}
				class D : V { D(int a) : super(a) {} bool operator==(const V& o) override { asked += 5; return n + 1 == o.n; } }
				class E : V { E(int a) : super(a) {} int operator==(int o) override { asked += 7; return 3; } int operator>(const E& o) override { asked += 7; return 1; } }
				string said(bool b) { const string r = `${b} ${asked}, `; asked = 0; return r; }
				string run(V v, V& rv, array<V>& vs, shared_ptr<V> p, shared_ptr<V> none, array<var>& us) {
					string s = "";
					for (int i = 0; i < 3; ++i) {
						s += said(v == rv) + said(vs[i] == v) + said(v == p) + said(v == none) + said(p.me() == p.me()) + said(p.me() == v) + said(vs[i] == us[i]) + "\n";
						s += said(v != rv) + said(vs[i] != v) + said(v != p) + said(v != none) + said(p.me() != p.me()) + said(vs[i] != us[i]) + "\n";
						s += said(v < rv) + said(vs[i] < v) + said(v < 2) + said(v < 0.5) + said(v < p) + said(vs[i] > v) + said(v > rv) + "\n";
						s += `${(v <=> rv)} ${(vs[i] <=> v)} ${(v - rv - v).n} ${(-(v - rv)).n} `; asked = 0;
						if (v == rv && !(vs[i] > v)) { s += "both "; }
						s += v != rv ? "differ\n" : "same\n";
					}
					return s;
				}
				V G = V(1); array<V> vs = [V(1), D(1), E(2)]; array<var> us = [V(1), 5, null]; 
				run(V(1), G, vs, make_shared<V>(1), null, us)
			)", "run").text);
		});

		// the left operand is the receiver of its operator's call: taken when it is evaluated, it follows its element, and raises once that is gone
		test("the_right_operand_removes_replaces_grows_and_reassigns_what_holds_the_left_one", [this]() {
			for (const std::string spelled : { " + rhs(how)", ".plus(rhs(how))" }) {
				std::string functions, calls;
				int count = 0;
				for (const std::string left : { "vs[1]", "bs[1].at", "ms[\"a\"]", "hs[1]", "gs[1][0]", "nth(1)", "bs[1].ref()", "a[1]", "e", "b.at", "(how < 9 ? vs[1] : vs[0])" }) {
					const std::string name = "s" + std::to_string(count++);
					functions += "V " + name + "(array<V>& a, int how) { V& e = vs[1]; B& b = bs[1]; e.y = e.y + b.at.y; V r = " + left + spelled + "; r = r + r - r; return r; }\n";
					calls += "	fill(); try { r += `${" + name + "(vs, how).x} `; } catch (e) { r += \"gone \"; }\n";
				}
				std::string kinds = k_kinds;
				kinds.insert(kinds.find("V operator+(const V& o)"), "V plus(const V& o) { return V(x + o.x, y + o.y); } ");
				const std::string source = kinds + R"(
					array<V> vs; array<B> bs; map<string, V> ms; array<shared_ptr<V>> hs; array<array<V>> gs; V D = V(10.0, 10.0);
					void fill() {
						vs = [V(1.0, 1.0), V(2.0, 2.0), V(3.0, 3.0)]; bs = [B(), B()]; bs[1].at = V(4.0, 4.0); ms = {"a": V(5.0, 5.0)};
						hs = [make_shared<V>(6.0, 6.0), make_shared<V>(7.0, 7.0)]; gs = [[V(8.0, 8.0)], [V(9.0, 9.0)]];
					}
					V& nth(int i) { return vs[i]; }
					V rhs(int how) {
						if (how == 1) { vs.clear(); bs.clear(); ms.clear(); hs.clear(); gs.clear(); }
						if (how == 2) { V n = V(100.0, 100.0); vs[1] = n; bs[1].at = n; ms["a"] = n; hs[1] = make_shared<V>(100.0, 100.0); gs[1][0] = n; }
						if (how == 3) { for (int i = 0; i < 100; ++i) { vs.push(V(50.0, 0.0)); bs.push(B()); gs.push([V(50.0, 0.0)]); hs.push(make_shared<V>(50.0, 0.0)); } }
						if (how == 4) { V n = V(60.0, 0.0); vs.insert(0, n); bs.insert(0, B()); gs.insert(0, [n]); hs.insert(0, make_shared<V>(60.0, 0.0)); }
						if (how == 5) { V n = V(200.0, 200.0); vs = [n, n]; bs = [B(), B()]; ms = {"a": n}; hs = [make_shared<V>(200.0, 200.0), make_shared<V>(200.0, 200.0)]; gs = [[n], [n]]; }
						return D;
					}
				)" + functions + "string run() { string r = \"\"; for (int pass = 0; pass < 3; ++pass) { for (int how = 0; how < 6; ++how) {\n" + calls + "	r += \"\\n\"; } } return r; }\nrun()";
				std::string rows;
				for (int pass = 0; pass < 3; ++pass) {
					rows += "12.0 14.0 15.0 17.0 19.0 12.0 14.0 12.0 12.0 14.0 12.0 \ngone gone gone gone gone gone gone gone gone gone gone \n"
					        "110.0 110.0 110.0 110.0 110.0 110.0 110.0 110.0 110.0 110.0 110.0 \n12.0 14.0 15.0 17.0 19.0 12.0 14.0 12.0 12.0 14.0 12.0 \n"
					        "12.0 14.0 15.0 17.0 19.0 12.0 14.0 12.0 12.0 14.0 12.0 \ngone gone gone gone gone gone gone gone gone gone gone \n";
				}
				check_eq(rows, agree(source, "run").text);
			}
			check_eq(std::string("true gone false true "), agree(R"(
				array<array<int>> rows;
				array<int> other(int how) { if (how == 1) { rows.clear(); } if (how == 2) { rows[0] = [7]; } if (how == 3) { rows.insert(0, [9]); } return [1]; }
				string run() { string r = ""; for (int how = 0; how < 4; ++how) { rows = [[1], [2]]; try { r += `${rows[0] == other(how)} `; } catch (e) { r += "gone "; } } return r; }
				run())", "run").text);
		});

		// x[f()]: x follows its variable and its element while f runs, and raises once that is gone. Each access against the plain one at the place
		// where that is after f, on every kind of container, for a read, stores, compounds and references. An index with no call written in it, a class's
		// conversion or operator, reads the container that was evaluated ahead of it
		test("a_subscript_takes_its_container_as_a_method_call_takes_its_receiver", [this]() {
			struct container { std::string before, name; std::array<std::string, 4> after; };   // where it is once re() inserted ahead of it, replaced it, cleared what holds it, wrote into it
			const std::string gone = "gone";
			const auto still = [](const std::string& name) { return container{ "", name, { name, name, name, name } }; };
			const std::vector<container> containers{
				{ "", "rows[0]", { "rows[1]", "rows[0]", gone, "rows[0]" } }, { "", "m[\"a\"]", { "m[\"a\"]", "m[\"a\"]", gone, "m[\"a\"]" } }, { "", "us[0]", { "us[1]", "us[0]", gone, "us[0]" } },
				{ "", "hs[0].a", { "hs[1].a", "hs[0].a", gone, "hs[0].a" } }, { "", "deep[0][0]", { "deep[1][0]", gone, gone, "deep[0][0]" } }, { "", "first()", { "rows[1]", "rows[0]", gone, "rows[0]" } },
				{ "auto& l = rows[0]; ", "l", { "rows[1]", "rows[0]", gone, "rows[0]" } }, { "auto& l = m[\"a\"]; ", "l", { "m[\"a\"]", "m[\"a\"]", gone, "m[\"a\"]" } },
				still("g"), still("gv"), still("h.a"), still("q"), still("sq"), still("S::s"), still("ns::n") };
			const std::vector<std::string> forms{ "return `${L[I]}`;", "return `${L[I] * 2 + 1}`;", "L[I] = 7; return dump();", "L[I] += 7; return dump();", "L[I]++; return dump();", "int u = (L[I] = 7); return `${u} ${dump()}`;",
				"int& r = L[I]; r = 7; return dump();", "add(L[I]); return dump();" };
			std::string functions, calls;
			int count = 0, raising = 0;
			const auto pair = [&](int how, const std::string& accessed, const std::string& plain) {
				const std::string name = "f" + std::to_string(count++);
				raising += plain.starts_with("throw");
				functions += "string " + name + "() { " + accessed + " }\nstring " + name + "p() { act(); " + plain + " }\n";
				calls += "	r += told(taken(" + name + ", " + std::to_string(how) + "), taken(" + name + "p, " + std::to_string(how) + "), \"" + name + "\");\n";
			};
			const auto with = [](std::string text, const std::string& name, const std::string& index) {
				for (size_t at; (at = text.find("L[I]")) != std::string::npos;) { text.replace(at, 4, name + "[" + index + "]"); }
				return text;
			};
			for (const container& c : containers) {
				for (const std::string& form : forms) {
					for (int how = 0; how < 4; ++how) { pair(how, c.before + with(form, c.name, "re()"), c.after[how] == gone ? "throw \"gone\";" : with(form, c.after[how], "1")); }
				}
				if (c.name == "first()") { continue; }   // a T& result is looked at once the index ran
				for (const char* index : { "int(w)", "w + 0" }) {
					for (int how = 0; how < 4; ++how) {
						const char* evaluated = how == 3 && c.name.find("::") == std::string::npos ? "5" : how == 1 && c.name == "q" ? "9" : "2";   // what was written into it, a class value's assignment too
						pair(how, c.before + "return `${" + c.name + "[" + index + "]}`;", std::string("return \"") + evaluated + "\";");
					}
				}
			}
			for (const std::string text : { "t", "ts[0]", "o.t" }) {
				for (int how = 0; how < 4; ++how) {
					const std::string after = text != "ts[0]" ? text : how == 0 ? "ts[1]" : how == 2 ? gone : text;
					pair(how, "return `${" + text + "[re()]}`;", after == gone ? "throw \"gone\";" : "return `${" + after + "[1]}`;");
					pair(how, text + "[re()] = 'z'; return dump();", after == gone ? "throw \"gone\";" : after + "[1] = 'z'; return dump();");
				}
			}
			for (int how = 0; how < 4; ++how) { pair(how, "return `${mi[key()]}`;", "return `${mi[\"k\"]}`;"); pair(how, "mi[key()] += 7; return dump();", "mi[\"k\"] += 7; return dump();"); }
			const std::string source = R"(
				class H { array<int> a = [1, 2]; string t = "ab"; } class G { array<int> c = [1, 2]; int& operator[](int i) { return c[i]; } }
				class S { static array<int> s = [1, 2]; } namespace ns { array<int> n = [1, 2]; }
				array<array<int>> rows; map<string, array<int>> m; array<var> us; array<H> hs; array<int> g; var gv = 0; H h = H(); H o = H(); array<array<array<int>>> deep; string t = ""; array<string> ts; G q = G();
				shared_ptr<G> sq; map<string, int> mi; int how = 0;
				void fill() {
					rows = [[1, 2], [3, 4]]; m = {"a": [1, 2]}; us = [[1, 2]]; hs = [H()]; g = [1, 2]; gv = [1, 2]; h = H(); o = H(); deep = [[[1, 2]]]; t = "ab"; ts = ["ab"]; q = G(); sq = make_shared<G>();
					mi = {"k": 1}; S::s = [1, 2]; ns::n = [1, 2];
				}
				void act() {
					if (how == 0) { rows.insert(0, [8, 9]); us.insert(0, [8, 9]); hs.insert(0, H()); hs[0].a = [8, 9]; deep.insert(0, [[8, 9]]); ts.insert(0, "xy"); }
					if (how == 1) {
						rows[0] = [8, 9]; us[0] = [8, 9]; hs[0].a = [8, 9]; m["a"] = [8, 9]; g = [8, 9]; gv = [8, 9]; h.a = [8, 9]; deep[0] = [[8, 9]]; t = "xy"; ts[0] = "xy"; o.t = "xy"; mi = {"k": 5};
						G z = G(); z.c = [8, 9]; q = z; S::s = [8, 9]; ns::n = [8, 9];
					}
					if (how == 2) { rows.clear(); us.clear(); hs.clear(); m.clear(); deep.clear(); ts.clear(); }
					if (how == 3) { rows[0][1] = 5; us[0][1] = 5; hs[0].a[1] = 5; m["a"][1] = 5; g[1] = 5; gv[1] = 5; h.a[1] = 5; deep[0][0][1] = 5; t[1] = 'q'; ts[0][1] = 'q'; o.t[1] = 'q'; q.c[1] = 5; sq.c[1] = 5; }
				}
				void add(int& to) { to += 7; }
				int re() { act(); return 1; }
				string key() { act(); return "k"; }
				class W { operator int() { act(); return 1; } int operator+(int o) { act(); return 1 + o; } } W w = W();
				array<int>& first() { return rows[0]; }
				string dump() {
					string s = `${rows}${m}${us}${g}${gv}${h.a}${deep}${t}${ts}${o.t}${q.c}${sq.c}${mi}${S::s}${ns::n}`;
					for (auto& e : hs) { s += `${e.a}`; }
					return s;
				}
				string taken(function f, int k) { how = k; fill(); try { return f(); } catch (e) { return "gone"; } }
				int gone = 0;
				string told(const string& a, const string& b, const string& what) { if (b == "gone") { gone += 1; } return a == b ? "" : `${what} ${a}, plainly ${b}\n`; }
			)" + functions + "string run() { string r = \"\";\n" + calls + "	return r + `${gone}`; }\nrun()";
			check_eq(std::to_string(raising), agree(source, "run").text);
		});

		// f()[i] is a place where f returns a T&, as a[i] is: a reference, a T& argument and a T& result name the element, whatever it holds
		test("an_element_of_a_called_reference_is_a_place", [this]() {
			for (const std::string index : { "1", "one()" }) {
				std::string source = R"(
					class In { int n = 0; In(int a) { n = a; } }
					array<int> is = [1, 2]; array<float> fs = [1.0, 2.0]; array<bool> bs = [false, false]; array<string> ts = ["a", "b"]; array<var> vs = [1, 2]; array<In> xs = [In(1), In(2)];
					array<shared_ptr<In>> hs = [make_shared<In>(1), make_shared<In>(2)];
					array<int>& ints() { return is; } array<float>& floats() { return fs; } array<bool>& bools() { return bs; } array<string>& texts() { return ts; } array<var>& any() { return vs; }
					array<In>& objects() { return xs; } array<shared_ptr<In>>& handles() { return hs; } array<In> made() { return [In(5), In(6)]; }
					int one() { return 1; }
					void add(int& to) { to += 7; } void half(float& to) { to += 7.0; } void set(bool& to) { to = true; } void join(string& to) { to += "x"; } void take(var& to) { to = 9; }
					void rise(In& to) { to.n += 10; } void swap(shared_ptr<In>& to) { to = make_shared<In>(50); } int read(In o) { o.n += 100; return o.n; }
					int& element() { return ints()[I]; }
					string run() {
						is = [1, 2];
						int& r = ints()[I]; r = 7; string s = `${r} `; add(ints()[I]); s += `${r} `; element() += 7; s += `${r} ${is}\n`;
						float& f = floats()[I]; f = 3.0; half(floats()[I]); auto& g = floats()[I]; g += 1.0; bool& b = bools()[I]; b = false; set(bools()[I]);
						string& t = texts()[I]; t = "z"; join(texts()[I]); t += "y"; var& v = any()[I]; v = 3; take(any()[I]); s += `${fs} ${bs} ${ts} ${vs}\n`;
						In& o = objects()[I]; o.n = 9; rise(objects()[I]); In copy = objects()[I]; copy.n = 0; s += `${o.n} ${read(objects()[I])} ${o.n} `;
						shared_ptr<In>& h = handles()[I]; h = make_shared<In>(40); s += `${hs[1].n} `; swap(handles()[I]); s += `${hs[1].n}\n`;
						In own = made()[I]; return s + `${own.n} ${read(made()[I])} ${made()[0].n}\n`;
					}
					run())";
				for (size_t at; (at = source.find("[I]")) != std::string::npos;) { source.replace(at + 1, 1, index); }
				check_eq(std::string("7 14 21 [1, 21]\n[1.0, 11.0] [false, true] [\"a\", \"zxy\"] [1, 9]\n19 119 19 40 50\n6 106 5\n"), agree(source, "run").text);
			}
		});

		// and what a chain names behind such an element: its field, its own element, a map's entry
		test("a_chain_behind_an_element_of_a_called_reference_names_its_place", [this]() {
			for (const std::string index : { "1", "one()" }) {
				std::string source = R"(
					class P { int x = 1; array<int> ys = [1, 2, 3]; P(int a) { x = a; } }
					array<P> ps; array<array<int>> g; array<int> is; map<string, int> m; map<string, P> mp; map<string, array<int>> ma;
					array<P>& first() { return ps; } array<array<int>>& grid() { return g; } array<int>& ints() { return is; }
					map<string, int>& counts() { return m; } map<string, P>& people() { return mp; } map<string, array<int>>& lists() { return ma; }
					int one() { return 1; } string key() { return "a"; } void add(int& to) { to += 7; }
					string run() {
						ps = [P(1), P(2)]; g = [[1, 2, 3], [4, 5, 6]]; is = [1, 2]; m = {"a": 1}; mp = {"a": P(5)}; ma = {"a": [1, 2]}; string s = "";
						for (int i = 0; i < 3; ++i) {
							first()[I].x = 5; first()[I].x += 2; int& x = first()[I].x; x += 10; add(first()[I].x); int& y = first()[I].ys[2]; y = 9; add(first()[I].ys[1]);
							array<int>& ys = first()[I].ys; ys.push(i); s += `${first()[I].x} ${ps[1].ys} `;
							grid()[I][2] = 60; grid()[I][0] += 1; int& c = grid()[I][2]; c += 1; add(grid()[0][I]); array<int>& row = grid()[I]; row.push(i); s += `${g} `;
							ints()[I] += 1; int now = (ints()[I] += 1); s += `${is} ${now}\n`;
							counts()[key()] += 2; int& n = counts()["a"]; n += 1; add(counts()[key()]); people()[key()].x += 1; int& px = people()["a"].x; px += 1; int& e = lists()[key()][I]; e += 1; s += `${m} ${mp["a"].x} ${ma}\n`;
						}
						return s;
					}
					run())";
				for (size_t at; (at = source.find("[I]")) != std::string::npos;) { source.replace(at + 1, 1, index); }
				check_eq(std::string("24 [1, 9, 9, 0] [[1, 9, 3], [5, 5, 61, 0]] [1, 4] 4\n{\"a\": 11} 7 {\"a\": [1, 3]}\n24 [1, 16, 9, 0, 1] [[1, 16, 3], [6, 5, 61, 0, 1]] [1, 6] 6\n{\"a\": 21} 9 {\"a\": [1, 4]}\n24 [1, 23, 9, 0, 1, 2] [[1, 23, 3], [7, 5, 61, 0, 1, 2]] [1, 8] 8\n{\"a\": 31} 11 {\"a\": [1, 5]}\n"), agree(source, "run").text);
			}
		});

		// every operator, a left operand of no known class and a right one small enough to stand in place of its call: each as the method of the same body
		test("an_operator_takes_its_left_operand_as_a_method_call_takes_its_receiver", [this]() {
			const std::array<std::array<std::string, 2>, 6> operations{ {
				{ "(L + re(how)).n", "L.plus(re(how)).n" }, { "L < re(how)", "L.less(re(how))" }, { "L == re(how)", "L.same(re(how))" }, { "L & re(how)", "L.both(re(how))" },
				{ "(L * put()).n", "L.times(put()).n" }, { "(L * drop()).n", "L.times(drop()).n" } } };
			std::string functions, calls;
			int count = 0;
			for (const auto& [before, left] : std::vector<std::pair<std::string, std::string>>{ { "", "xs[0]" }, { "", "(how < 9 ? xs[0] : xs[1])" }, { "", "us[0]" }, { "", "hs[0]" }, { "", "vs[0].in" },
			         { "", "vs[0].h" }, { "", "m[\"a\"]" }, { "", "gv" }, { "", "gu" }, { "", "gh" }, { "", "g.in" }, { "", "g.any" }, { "", "g.h" }, { "", "first()" }, { "In& l = xs[0]; ", "l" },
			         { "var& l = us[0]; ", "l" }, { "V& l = vs[0]; ", "l.in" }, { "V& l = vs[0]; ", "l.any" }, { "var l = xs[0]; ", "l" }, { "", "ns::nu" }, { "", "S::su" } }) {
				for (const auto& operation : operations) {
					std::string shown[2];
					for (int spelled = 0; spelled < 2; ++spelled) {
						const std::string name = "f" + std::to_string(count++), text = operation[spelled];
						const size_t at = text.find('L');
						functions += "string " + name + "(int how) { " + before + "return `${" + text.substr(0, at) + left + text.substr(at + 1) + "}`; }\n";
						shown[spelled] = "taken(" + name + ", how)";
					}
					calls += "	r += told(" + shown[0] + ", " + shown[1] + ", `" + left + " " + operation[0] + "`, how);\n";
				}
			}
			const std::string source = R"(
				class In {
					int n = 0; In(int a) { n = a; }
					In operator+(const In& o) { return In(n * 100 + o.n); } bool operator<(const In& o) { return n < o.n; } bool operator==(const In& o) { return n == o.n; } int operator&(const In& o) { return n; }
					In operator*(int k) { return In(n * k); }
					In plus(const In& o) { return In(n * 100 + o.n); } bool less(const In& o) { return n < o.n; } bool same(const In& o) { return n == o.n; } int both(const In& o) { return n; }
					In times(int k) { return In(n * k); }
				}
				class V { In in = In(1); shared_ptr<In> h = make_shared<In>(1); var any = In(1); }
				class S { static var su = null; }
				namespace ns { var nu = null; }
				array<In> xs; array<var> us; array<shared_ptr<In>> hs; array<V> vs; map<string, In> m; In gv = In(1); var gu = null; shared_ptr<In> gh; V g = V();
				void all(int n) { gv = In(n); gu = In(n); gh = make_shared<In>(n); g.in = In(n); g.any = In(n); g.h = make_shared<In>(n); ns::nu = In(n); S::su = In(n); m["a"] = In(n); }
				void fill() { xs = [In(1), In(2)]; us = [In(1), In(2)]; hs = [make_shared<In>(1)]; vs = [V()]; all(1); }
				void clear() { xs.clear(); us.clear(); hs.clear(); vs.clear(); m.clear(); }
				In re(int how) {
					if (how == 1) { clear(); }
					if (how == 2) { xs[0] = In(7); us[0] = In(7); hs[0] = make_shared<In>(7); vs[0].in = In(7); vs[0].h = make_shared<In>(7); vs[0].any = In(7); all(7); }
					if (how == 3) { xs.insert(0, In(9)); us.insert(0, In(9)); hs.insert(0, make_shared<In>(9)); vs.insert(0, V()); vs[0].in = In(9); }
					return In(5);
				}
				int put() { gu = In(7); return 5; }
				int drop() { xs.clear(); return 5; }
				In& first() { return xs[0]; }
				string taken(function f, int how) { fill(); try { return f(how); } catch (e) { return "gone"; } }
				int gone = 0;
				string told(const string& a, const string& b, const string& what, int how) { if (b == "gone") { gone += 1; } return a == b ? "" : `${what} ${how}: ${a}, the method ${b}\n`; }
			)" + functions + "string run() { string r = \"\"; for (int how = 0; how < 4; ++how) {\n" + calls + "	} return r + `${gone}`; }\nrun()";
			check_eq(std::string("64"), agree(source, "run").text);
			for (const bool method : { false, true }) {   // the right operand yields, and what drives the coroutine writes
				const auto apply = [method](const std::string& left, const std::string& right) { return left + (method ? ".plus(" + right + ")" : " + " + right); };
				check_eq(std::string("1 105 2 105 3 305 null \n1 705 2 705 3 805 null \n1 105 2 905 3 305 null \n1 Reference to a removed array element\n"), agree(R"(
					class In { int n = 0; In(int a) { n = a; } In operator+(const In& o) { return In(n * 100 + o.n); } In plus(const In& o) { return In(n * 100 + o.n); } }
					array<In> xs; var gu = null;
					In take(var v) { return In(5); }
					coroutine int gen() { In r = )" + apply("xs[0]", "take(yield 1)") + "; yield r.n; In& l = xs[0]; r = " + apply("l", "take(yield 2)") + "; yield r.n; r = " + apply("gu", "take(yield 3)") + R"(; yield r.n; }
					string run() {
						string s = "";
						for (int how = 0; how < 4; ++how) {
							auto g = gen(); xs = [In(1), In(2)]; gu = In(3);
							try {
								while (!g.done()) {
									var v = g.next(); s += `${v} `;
									if (how == 1) { xs[0] = In(7); gu = In(8); } if (how == 2) { xs.insert(0, In(9)); } if (how == 3) { xs.clear(); }
								}
							} catch (e) { s += e; }
							s += "\n";
						}
						return s;
					}
					run())", "run").text);
			}
		});

		// a call written on the right: an object on the left is followed. None written, though a getter runs there: it is the one evaluated, alive though the
		// getter removed its element or grew the array. A number and a text are their values either way
		test("a_left_operand_is_followed_where_a_call_is_written_on_its_right", [this]() {
			struct operand { std::string left; bool element; };
			std::string functions, calls, expected;
			int count = 0;
			const auto each = [&](const std::string& text, const std::string& value, bool raises) {
				const std::string name = "f" + std::to_string(count++);
				functions += "string " + name + "() { return `${" + text + "}`; }\n";
				calls += "	r += \"" + name + "\"; for (int k = 0; k < 5; ++k) { r += ` ${taken(" + name + ", k)}`; } r += \"\\n\";\n";
				expected += name;
				for (int how = 0; how < 5; ++how) { expected += " " + (raises && how == 1 ? std::string("gone") : value); }
				expected += "\n";
			};
			for (const operand& o : std::vector<operand>{ { "xs[0]", true }, { "os[0].inn", true }, { "ms[\"a\"]", true }, { "g", false }, { "o.inn", false }, { "dyn", false } }) {
				each("(" + o.left + " + f()).n", "105", o.element);
				for (const std::string right : { "box.v", "(box.v ?? 1)", "[box.v][0]", "{\"k\": box.v}[\"k\"]", "int(box.v)", "math::abs(box.v)" }) { each("(" + o.left + " + " + right + ").n", "105", false); }
				for (const std::string op : { " < ", " != " }) { each(o.left + op + "box.v", "true", false); each(o.left + op + "f()", "true", o.element); }   // != is a call of ==
			}
			for (const std::string left : { "is[0]", "vs[0]", "os[0].k", "o.k", "plain", "some", "one()" }) {
				for (const std::string right : { "box.v", "f()" }) { each(left + " * " + right, "5", false); each(left + " < " + right, "true", false); }
			}
			for (const std::string left : { "ts[0]", "os[0].t", "o.t", "text" }) {
				for (const std::string right : { "box.s", "s()", "`${box.s:>1}`" }) { each(left + " + " + right, "az", false); }
			}
			const std::string source = R"(
				class In { int n = 0; In(int a) { n = a; } In operator+(int k) { return In(n * 100 + k); } bool operator<(int k) { return n < k; } bool operator==(int k) { return n == k; } }
				class Out { In inn = In(1); int k = 1; string t = "a"; }
				array<In> xs; array<Out> os; array<int> is; array<string> ts; array<var> vs; map<string, In> ms; Out o = Out(); In g = In(1); var dyn = null; int plain = 1; string text = "a"; var some = 1; int how = 0;
				void act() {
					if (how == 1) { xs.clear(); os.clear(); is.clear(); ts.clear(); vs.clear(); ms.clear(); }
					if (how == 2) { for (int i = 0; i < 100; ++i) { xs.push(In(50)); os.push(Out()); is.push(5); ts.push("p"); vs.push(5); } }
					if (how == 3) { xs.insert(0, In(9)); os.insert(0, Out()); os[0].inn = In(9); os[0].k = 9; os[0].t = "i"; is.insert(0, 9); ts.insert(0, "i"); vs.insert(0, 9); }
					if (how == 4 && is.size() > 0) { is[0] = 7; ts[0] = "w"; vs[0] = 7; os[0].k = 7; os[0].t = "w"; o.k = 7; o.t = "w"; plain = 7; text = "w"; some = 7; }
				}
				class Box { int _get_v() { act(); return 5; } string _get_s() { act(); return "z"; } }
				Box box = Box();
				int f() { act(); return 5; }
				string s() { act(); return "z"; }
				int& one() { return is[0]; }
				void fill() { xs = [In(1), In(2)]; os = [Out(), Out()]; is = [1, 2]; ts = ["a", "b"]; vs = [1, 2]; ms = {"a": In(1)}; o = Out(); g = In(1); dyn = In(1); plain = 1; text = "a"; some = 1; }
				string taken(function f, int k) { how = k; fill(); try { return f(); } catch (e) { return "gone"; } }
			)" + functions + "string run() { string r = \"\";\n" + calls + "	return r; }\nrun()";
			check_eq(expected, agree(source, "run").text);
			// the element read and removed in one hot function, and a member read over it
			check_eq(std::string("gone gone gone gone \ngone gone gone gone \ngone gone gone gone \ngone gone gone gone \n"), agree(R"(
				class In { int n = 0; In(int a) { n = a; } In operator+(int k) { return In(n + k); } }
				class Out { In inn = In(10); }
				array<In> xs; array<Out> os;
				int killer() { xs.clear(); os.clear(); return 5; }
				int element() { xs = [In(10)]; return (xs[0] + killer()).n; }
				int member() { os = [Out()]; return (os[0].inn + killer()).n; }
				int of_a(array<In>& a) { a = [In(10)]; return (a[0] + killer()).n; }
				int member_of_a(array<Out>& a) { a = [Out()]; return (a[0].inn + killer()).n; }
				string tried(function f) { try { return `${f()}`; } catch (e) { return "gone"; } }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += `${tried(element)} ${tried(member)} ${tried([]() { return of_a(xs); })} ${tried([]() { return member_of_a(os); })} \n`; } return r; }
				run())", "run").text);
		});

		test("the_object_the_right_operand_let_go_dies_after_the_operator", [this]() {
			agree(R"(
				string log = "";
				class N { int id = 0; N(int i) { id = i; } ~N() { log += `~${id} `; } N operator+(const N& o) { log += `${id}+${o.id} `; return N(id * 10 + o.id); } }
				class H { N n = N(5); }
				array<N> ns; array<H> hs;
				N drop(int k) { ns.clear(); hs.clear(); log += "dropped "; return N(k); }
				string run() {
					string r = "";
					for (int i = 0; i < 4; ++i) {
						ns.push(N(1)); ns.push(N(2)); hs.push(H()); log = "";
						if (i % 2 == 0) { N m = ns[1] + drop(3); r += `${m.id} `; } else { H& h = hs[0]; N m = h.n + drop(4); r += `${m.id} `; }
						r += log + "\n";
					}
					return r;
				}
				run())", "run");
		});

		test("a_reload_of_the_class_or_its_operator_ends_the_call", [this]() {
			agree(k_vec + R"(
				class B { V at = V(1.0, 2.0); }
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 12; ++i) {
						if (i == 3) { reload("class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } V operator+(const V& o) { return V(x - o.x, y - o.y); } }"); }
						if (i == 6) { reload("class V { float y = 0.0; float z = 7.0; float x = 0.0; V(float a, float b) { x = a; y = b; } V operator+(V o) { o.x += x + z; return o; } }"); }
						if (i == 9) { reload("class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } }"); }
						try { V a = vs[i % 2] + d; r += `${a.x} `; } catch (e) { r += `${e} `; }
						try { V a = b.at + d; r += `${a.x} `; } catch (e) { r += `${e} `; }
						try { V a = (vs[0] + d) + d; r += `${a.x}\n`; } catch (e) { r += `${e}\n`; }
					}
					return r;
				}
				B b; array<V> vs = [V(1.0, 2.0), V(3.0, 4.0)]; run(vs, b, V(0.25, 0.5)))", "run");
			// the right operand reloads: the operator that runs is the new one
			agree(k_vec + R"(
				class B { V at = V(1.0, 2.0); }
				V turn(int i, const V& d) {
					if (i == 3) { reload("class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } V operator+(const V& o) { return V(x - o.x, y - o.y); } }"); }
					return V(d.x, d.y);
				}
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 6; ++i) { V a = vs[i % 2] + turn(i, d); V c = b.at + turn(i - 1, d); r += `${a.x} ${c.x}\n`; }
					return r;
				}
				B b; array<V> vs = [V(1.0, 2.0), V(3.0, 4.0)]; run(vs, b, V(0.25, 0.5)))", "run");
		});

		test("a_derived_class_answers_with_its_own_operator", [this]() {
			agree(k_vec + R"(
				class W : V { W(float a, float b) : V(a, b) {} V operator+(const V& o) override { return V(x * 100.0 + o.x, 0.0); } }
				class Plain : V { Plain(float a, float b) : V(a, b) {} }
				class B { V at = V(1.0, 2.0); }
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 12; ++i) {
						V a = vs[i % 3] + d; b.at = vs[(i + 1) % 3]; V c = b.at + d; V e = (vs[2] + d) + d;
						r += `${a.x} ${c.x} ${e.x}\n`;
					}
					return r;
				}
				B b; array<V> vs = [V(1.0, 2.0), W(3.0, 4.0), Plain(5.0, 6.0)]; run(vs, b, V(0.25, 0.5)))", "run");
			// one no unit had declared when the call was compiled, and an object made one in place
			agree(k_vec + R"(
				class B { V at = V(1.0, 2.0); }
				array<V> VS = [V(1.0, 2.0), V(3.0, 4.0)]; array<shared_ptr<V>> HS = [make_shared<V>(5.0, 6.0)]; B OB;
				string run(array<V>& vs, array<shared_ptr<V>>& hs, B& b, const V& d) {
					string r = ""; V& e = hs[0];
					for (int i = 0; i < 12; ++i) {
						if (i == 4) { reload("class W : V { W(float a, float b) : V(a, b) {} V operator+(const V& o) override { return V(x * 100.0 + o.x, 0.0); } } VS[1] = W(3.0, 4.0); OB.at = W(7.0, 8.0);"); }
						if (i == 8) { reload("extend(HS[0], W); VS[0] = W(9.0, 10.0);"); }
						V a = vs[i % 2] + d; V c = b.at + d; V f = e + d;
						r += `${a.x} ${c.x} ${f.x}\n`;
					}
					return r;
				}
				run(VS, HS, OB, V(0.25, 0.5)))", "run");
		});

		test("what_is_no_object_of_the_class_raises_as_the_general_operation", [this]() {
			agree(k_kinds + R"(
				string run(array<V>& vs, map<string, V>& ms, array<B>& bs, const V& d) {
					string r = ""; V& e = vs[2]; B& b = bs[1];
					for (int i = 0; i < 6; ++i) {
						if (i == 3) { vs.pop(); bs.pop(); }
						try { V a = vs[2] + d; r += `${a.x} `; } catch (e) { r += `${e} `; }
						try { V a = ms[i % 2 == 0 ? "a" : "none"] + d; r += `${a.x} `; } catch (e) { r += `${e} `; }
						try { V a = e + d; r += `${a.x} `; } catch (e) { r += `${e} `; }
						try { V a = b.at + d; r += `${a.x}\n`; } catch (e) { r += `${e}\n`; }
					}
					return r;
				}
				array<V> three = [V(1.0, 2.0), V(3.0, 4.0), V(5.0, 6.0)]; array<B> two = [B(), B()]; run(three, GW.m, two, V(0.25, 0.5)))", "run");
			agree(R"(
				class V { float x = 0.0; V(float a) { x = a; } V operator+(const V& o) { if (o.x > 2.0) { throw `too far ${x}`; } return V(x + o.x); } }
				float run(array<V>& vs) { float s = 0.0; for (int i = 0; i < 6; ++i) { V r = vs[i] + vs[i + 1]; s += r.x; } return s; }
				array<V> vs = [V(0.0), V(1.0), V(2.0), V(3.0)]; run(vs))", "run");
		});

		test("a_right_operand_a_var_holds_binds_to_the_operators_parameter_as_a_methods_argument_does", [this]() {
			for (const std::string call : { "a + r", "a.plus(r)", "a - r", "a.less(r)", "a * r", "a.times(r)" }) {
				const std::string name = call.find('.') == std::string::npos ? call.substr(2, 1) : call.substr(2, call.find('(') - 2);
				const std::string text = agree(k_vec_of_every_parameter + "string one(V& a, var r) { try { V c = " + call + "; return `${c.x}`; } catch (e) { return e; } }\n"
				    "string run(V& a, array<var>& rs) { string s = \"\"; for (int k = 0; k < 3; ++k) { for (int i = 0; i < rs.size(); ++i) { s += one(a, rs[i]) + \"\\n\"; } } return s; }\n"
				    "V a = V(10.0); array<var> rs = [V(1.0), W(), D(3.0), 2, W()]; run(a, rs)", "one").text;
				const bool scalar = name == "*" || name == "times", reference = name == "+" || name == "plus";
				const std::string other = scalar ? "Cannot pass W to parameter 'f' of '" + name + "' (declared float)\n" : reference ? "Cannot pass W to parameter 'o' of '" + name + "' (declared V&)\n"
				                                                                                                                 : "Cannot convert W to V (no suitable single-argument constructor)\n";
				const std::string pass = scalar ? "Cannot pass V to parameter 'f' of '" + name + "' (declared float)\n" + other + "Cannot pass D to parameter 'f' of '" + name + "' (declared float)\n20.0\n" + other
				                       : reference ? "11.0\n" + other + "13.0\n12.0\n" + other : "9.0\n" + other + "7.0\n8.0\n" + other;
				check_eq(pass + pass + pass, text, call);
			}
			// in a loop, once a derived class was constructed: the site's row holds the operator's lean plan by then
			const std::string raised = "Cannot pass W to parameter 'o' of '+' (declared V&)\n";
			check_eq("11.0\n" + raised + "11.0\n" + raised, agree(k_vec_of_every_parameter + R"(
				string run(V& a, array<var>& rs) { string s = ""; for (int i = 0; i < rs.size(); ++i) { try { V c = a + rs[i]; s += `${c.x}\n`; } catch (e) { s += e + "\n"; } } return s; }
				D d = D(1.0); V a = V(10.0); array<var> rs = [V(1.0), W(), V(1.0), W()]; run(a, rs)
			)", "run").text);
		});

		// a var, a handle: the general operation's, whatever the object it finds
		test("an_operand_no_declaration_gives_a_class_keeps_the_general_operation", [this]() {
			for (const std::string left : { "dyn", "h", "hs[0]", "list[i % 3]" }) {
				agree(k_kinds + "string run(var dyn, shared_ptr<V> h, array<shared_ptr<V>>& hs, array<var>& list, const V& d) { string r = \"\";\n"
				      "	for (int i = 0; i < 6; ++i) { try { var a = " + left + " + d; r += `${a.x} `; } catch (e) { r += `${e} `; } } return r; }\n"
				      "array<var> list = [V(1.0, 2.0), 5, null]; run(V(1.0, 2.0), make_shared<V>(3.0, 4.0), [make_shared<V>(5.0, 6.0)], list, V(0.25, 0.5))", "run");
			}
		});

		// `T op= v;` is the class's own op= where it has one, else T = T op v
		test("a_compound_statement_calls_the_operator_of_every_target_a_declaration_gives_a_class", [this]() {
			for (const bool own : { true, false }) {
				const std::string kinds = k_adds(own) + R"(
					class I { V at; }
					class B {
						V at; I in; array<V> held = [V()];
						string own(const V& d) { for (int i = 0; i < 4; ++i) { at += d; this.at += twice(d); in.at += d; this.in.at += twice(d); held[0] += d; this.held[0] += twice(d); } return `${at.x} ${in.at.y} ${held[0].x}`; }
					}
					class W { array<array<B>> rows = [[B()]]; map<string, V> m = {"a": V()}; }
					class S { static V sv; }
					namespace ns { V nv; }
					V G; B GB; V& pick(V& v) { return v; } V twice(const V& d) { return V(d.x * 2.0, d.y * 2.0); }
					array<V> VS = [V(), V()]; array<array<V>> GG = [[V()], [V()]]; map<string, V> MS = {"a": V()}; array<B> BS = [B()]; W GW;
				)";
				const auto adds = [&](const std::string& source, const std::string& function, const std::string& sums, bool calls) {
					const run_result r = agree(kinds + source, function);
					const std::string what = source + r.source + r.registers;
					check_eq(sums, r.text, what);
					const bool general = r.source.find("COMPOUND") != std::string::npos;   // the call's row spells it small
					check_eq(calls, r.source.find(own ? " compound=0" : " compound=") != std::string::npos && !general, what);
					if (!calls) { return; }
					check_true(r.registers.find(own ? "= +=(" : "= +(") != std::string::npos && turn_of(r.registers).find("= +") == std::string::npos, "the operator stands in its call's place: " + what);
					check_true(own || r.registers.find("COMPOUND") == std::string::npos, what);   // the += of the class stores its fields with compounds of its own
				};
				const auto run = [&](const std::string& target, const std::string& read, bool calls) {
					adds("string run(array<V>& vs, array<array<V>>& gg, map<string, V>& ms, array<B>& bs, W& w, B& rb, V loc, shared_ptr<B> hb, shared_ptr<V> h, var dyn, const V& d) {\n"
					     "	V& rl = vs[1]; auto ec = V(); B lb; array<V> lv = [V()];\n"
					     "	for (int i = 0; i < 4; ++i) { " + target + " += d; " + target + " += twice(d); }\n"
					     "	return `${" + read + ".x} ${" + read + ".y}`;\n}\n"
					     "run(VS, GG, MS, BS, GW, GB, V(), make_shared<B>(), make_shared<V>(), V(), V(0.5, 1.0))", "run", "11.0 18.0", calls);
				};
				for (const std::string target : { "loc", "rl", "ec", "G", "::G", "vs[0]", "lv[0]", "gg[1][0]", "ms[\"a\"]", "GW.m[\"a\"]", "w.m[\"a\"]", "lb.at", "rb.at", "hb.at", "GB.at", "bs[0].at", "GW.rows[0][0].at", "w.rows[0][0].at", "lb.in.at", "GW.rows[0][0].in.at", "w.rows[0][0].in.at" }) {
					run(target, target, true);
				}
				run("vs[i % 1]", "vs[0]", true);
				run("bs[i % 1].in.at", "bs[0].in.at", true);
				adds("GB.own(V(0.5, 1.0))", "own", "11.0 18.0 11.0", true);
				for (const std::string target : { "dyn", "h", "ns::nv", "S::sv", "pick(loc)" }) { run(target, target, false); }
			}
		});

		// whatever names the right operand, the compound is the call its binary operator is, and a value the op= does not take gets the binary operator's answer
		test("a_compound_calls_the_operator_for_every_right_operand", [this]() {
			const std::string by_reference = "V& operator+=(const V& o) { x += o.x; return this; }", by_value = "V& operator+=(V o) { x += o.x; return this; }";
			const std::string adds = "V operator+(const V& o) { return V(x + o.x); }", scales = "V operator+(float o) { return V(x + o); }", shifts = "V& operator+=(float o) { x += o; return this; }";
			struct right { std::string parameter, argument, declared, then = {}; };
			const right rights[] = {
				{ "const V& r", "V(2.0)", "" }, { "V r", "V(2.0)", "" }, { "V q", "V(2.0)", "V& r = q;" }, { "V q", "V(2.0)", "const V& r = q;" }, { "V q", "V(2.0)", "auto& r = q;" }, { "const V& r", "DV(2.0)", "" },
				{ "var r", "V(2.0)", "", "r = i == 0 ? W() : 3;" }, { "var r", "1.5", "", "r = V(4.0);" }, { "var q", "V(2.0)", "var& r = q;", "q = W();" }, { "var q", "V(2.0)", "auto& r = q;", "q = 2;" }, { "var q", "V(2.0)", "V& r = q;", "q = W();" },
				{ "var r", "V(2.0)", "", "r = null;" }, { "shared_ptr<V> r", "make_shared<V>(2.0)", "", "r = null;" }, { "shared_ptr<V> q", "make_shared<V>(2.0)", "V& r = q;" }, { "array<V> q", "[V(2.0)]", "V& r = q[0];", "q.clear();" },
				{ "array<var> q", "[V(2.0)]", "auto& r = q[0];", "q[0] = W();" }, { "float r", "2.5", "" }, { "int r", "2", "" }, { "float q", "2.5", "float& r = q;" },
			};
			for (const std::string& operators : { by_reference, by_value, adds, by_reference + scales, by_value + scales, shifts + adds }) {
				for (const right& each : rights) {
					const run_result r = agree("class W { int w = 5; }\nclass V { float x = 5.0; V(float a) { x = a; } " + operators + " }\nclass DV : V { DV(float a) : super(a) {} }\n"
					                           "string run(" + each.parameter + ") {\n	" + each.declared + " V n = V(1.0); string s = \"\";\n"
					                           "	for (int i = 0; i < 3; ++i) { try { n += r; s += `${n.x} `; } catch (e) { s += `${e} `; } " + each.then + " }\n	return s;\n}\nrun(" + each.argument + ")", "run");
					// a += the load knows to refuse a V leaves the answer to the + beside it, which the general form finds
					const bool refused = operators == shifts + adds && (each.parameter == "V r" || each.parameter == "shared_ptr<V> r");
					check_eq(refused, r.source.find("COMPOUND") != std::string::npos, operators + each.parameter + each.declared + r.source);
					check_eq(!refused, r.source.find(" compound=") != std::string::npos, operators + each.parameter + each.declared + r.source);
				}
			}
		});

		test("a_compound_takes_its_value_first_and_then_what_its_target_names", [this]() {
			for (const std::string adding : { "V& operator+=(const V& o) { x += o.x; return this; }", "V operator+(const V& o) { return V(x + o.x); }" }) {
				std::string functions, calls;
				int count = 0;
				for (const std::string target : { "vs[1]", "bs[1].at", "ms[\"a\"]", "gs[1][0]", "hs[1].at", "a[1]", "e", "b.at", "one", "own.at" }) {
					const std::string name = "s" + std::to_string(count++);
					functions += "void " + name + "(array<V>& a, int how) { V& e = vs[1]; B& b = bs[1]; " + target + " += rhs(how); " + target + " += D; }\n";
					calls += "	fill(); try { " + name + "(vs, how); r += all(); } catch (e) { r += `${e}; ` + all(); }\n";
				}
				agree("class V { float x = 0.0; V(float a) { x = a; } " + adding + " }\n" + R"(
					class B { V at = V(4.0); }
					array<V> vs; array<B> bs; map<string, V> ms; array<shared_ptr<B>> hs; array<array<V>> gs; V one = V(1.0); B own; const V D = V(10.0);
					void fill() { vs = [V(1.0), V(2.0), V(3.0)]; bs = [B(), B()]; ms = {"a": V(5.0)}; hs = [make_shared<B>(), make_shared<B>()]; gs = [[V(8.0)], [V(9.0)]]; one = V(1.0); own = B(); }
					string all() {
						string s = ""; for (V& v : vs) { s += `${v.x} `; if (s.size() > 60) { break; } } s += "|"; for (B& b : bs) { s += ` ${b.at.x}`; if (s.size() > 90) { break; } } s += "|"; for (auto& [k, v] : ms) { s += ` ${k}${v.x}`; }
						s += "|"; for (auto& h : hs) { s += ` ${h.at.x}`; if (s.size() > 130) { break; } } s += "|"; for (auto& g : gs) { s += ` ${g[0].x}`; if (s.size() > 160) { break; } } return s + `| ${one.x} ${own.at.x}\n`;
					}
					V rhs(int how) {
						if (how == 1) { vs.clear(); bs.clear(); ms.clear(); hs.clear(); gs.clear(); }
						if (how == 2) { V n = V(100.0); vs[1] = n; bs[1].at = n; ms["a"] = n; hs[1] = make_shared<B>(); gs[1][0] = n; one = n; own.at = n; }
						if (how == 3) { for (int i = 0; i < 40; ++i) { vs.push(V(50.0)); bs.push(B()); gs.push([V(50.0)]); hs.push(make_shared<B>()); } }
						if (how == 4) { V n = V(60.0); vs.insert(0, n); bs.insert(0, B()); gs.insert(0, [n]); hs.insert(0, make_shared<B>()); }
						if (how == 5) { V n = V(200.0); vs = [n, n]; bs = [B(), B()]; ms = {"a": n}; hs = [make_shared<B>(), make_shared<B>()]; gs = [[n], [n]]; own = B(); }
						return V(20.0);
					}
				)" + functions + "string run() { string r = \"\"; for (int pass = 0; pass < 3; ++pass) { for (int how = 0; how < 6; ++how) {\n" + calls + " } } return r; }\nrun()", "run");
			}
		});

		test("a_reload_of_the_class_ends_a_compounds_call", [this]() {
			for (const std::string late : { "0", "1", "2" }) {
				check_true(agree(R"(
					class V { float x = 0.0; V(float a) { x = a; } void operator+=(const V& o) { x += o.x; } V operator-(const V& o) { return V(x - o.x); } }
					class B { V at = V(1.0); }
					void change(int i) {
						if (i == 3) { reload("class V { float x = 0.0; V(float a) { x = a; } void operator+=(const V& o) { x += o.x * 10.0; } V operator-(const V& o) { return V(x - o.x * 10.0); } }"); }
						if (i == 6) { reload("class V { float y = 0.0; float z = 7.0; float x = 0.0; V(float a) { x = a; } V operator+(const V& o) { return V(x + o.x + z); } V& operator-=(const V& o) { x -= o.x + z; return this; } }"); }
						if (i == 9) { reload("class V { float x = 0.0; V(float a) { x = a; } V operator+(V o) { o.x += x; return o; } V operator-(const V& o) { return V(x - o.x); } }"); }
						if (i == 12) { reload("class V { float x = 0.0; V(float a) { x = a; } }"); }
					}
					V turn(int i, const V& d) { change(i); return V(d.x); }
					string run(array<V>& vs, B& b, const V& d, int late) {
						V n = V(1.0); V& e = vs[1]; string r = "";
						for (int i = 0; i < 15; ++i) {
							if (late == 0) { change(i); }
							try { vs[0] += turn(late == 1 ? i : 0, d); r += `${vs[0].x} `; } catch (e) { r += `${e} `; }
							try { b.at += turn(late == 1 ? i - 1 : 0, d); r += `${b.at.x} `; } catch (e) { r += `${e} `; }
							try { n += d; e += d; r += `${n.x} ${e.x} `; } catch (e) { r += `${e} `; }
							try { vs[0] -= turn(late == 2 ? i : 0, d); r += `${vs[0].x} `; } catch (e) { r += `${e} `; }
							try { b.at -= d; r += `${b.at.x} `; } catch (e) { r += `${e} `; }
							try { n -= d; e -= d; r += `${n.x} ${e.x}\n`; } catch (e) { r += `${e}\n`; }
						}
						return r;
					}
					B b; array<V> vs = [V(1.0), V(3.0)]; run(vs, b, V(0.25), )" + late + ")", "run").text.starts_with("1.25 1.25 1.25 3.25 1.0 1.0 1.0 3.0\n"));
			}
		});

		// its own operator, its own op= beside its base's operator, an operator that gives another class; a class made one below in place
		test("a_derived_class_answers_a_compound_with_what_it_declares", [this]() {
			check_eq("1.25 1.25 0.25 1.0 1.0 0.0\n28.0 28.0 0.25 3.0 3.0 0.0\n5.25 5.25 0.25 5.0 5.0 0.0\n7.25 7.25 0.25 -242.75 -242.75 0.0\n", agree(R"(
				class V { float x = 0.0; V(float a) { x = a; } void operator+=(const V& o) { x += o.x; } V operator-(const V& o) { return V(x - o.x); } }
				class W : V { W(float a) : V(a) {} void operator+=(const V& o) override { x += o.x * 100.0; } V operator-(const V& o) override { return V(x - o.x * 100.0); } }
				class U : V { U(float a) : V(a) {} V& operator-=(const V& o) { x -= o.x * 1000.0; return this; } }
				class Plain : V { Plain(float a) : V(a) {} }
				class B { V at = V(1.0); }
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 12; ++i) {
						if (i % 4 == 0) { r = ""; vs = [V(1.0), W(3.0), Plain(5.0), U(7.0)]; }
						b.at = vs[i % 4]; V n = V(0.0); vs[i % 4] += d; b.at += d; n += d; r += `${vs[i % 4].x} ${b.at.x} ${n.x} `;
						vs[i % 4] -= d; b.at -= d; n -= d; r += `${vs[i % 4].x} ${b.at.x} ${n.x}\n`;
					}
					return r;
				}
				B b; array<V> vs; run(vs, b, V(0.25)))", "run").text);
			agree(R"(
				class W { int x = 9; W(int a) { x = a; } }
				class V { int x = 0; V(int a) { x = a; } V operator+(const V& o) { return V(x + o.x); } }
				class D : V { D(int a) : super(a) {} W operator+(const V& o) override { return W(5); } }
				class E : V { E(int a) : super(a) {} E operator+(const V& o) override { return E(x + o.x * 10); } }
				class B { V at = V(1); }
				string run(array<V>& vs, B& b, const V& d) {
					string r = "";
					for (int i = 0; i < 9; ++i) {
						V n = i % 3 == 1 ? D(7) : i % 3 == 2 ? E(8) : V(9); b.at = vs[i % 3];
						try { n += d; r += `${n.x} `; } catch (e) { r += `${e} ${n.x} `; }
						try { vs[i % 3] += d; r += `${vs[i % 3].x} `; } catch (e) { r += `${e} ${vs[i % 3].x} `; }
						try { b.at += d; r += `${b.at.x}\n`; } catch (e) { r += `${e} ${b.at.x}\n`; }
					}
					return r;
				}
				B b; array<V> vs = [V(1), D(2), E(3)]; run(vs, b, V(5)))", "run");
			agree(k_adds(false) + R"(
				array<shared_ptr<V>> HS = [make_shared<V>(5.0, 6.0)]; array<V> VS = [V(), V()];
				string run(array<V>& vs, array<shared_ptr<V>>& hs, const V& d) {
					string r = ""; V& e = hs[0];
					for (int i = 0; i < 12; ++i) {
						if (i == 4) { reload("class W : V { W(float a, float b) : V(a, b) {} V& operator+=(const V& o) { x += o.x * 100.0; return this; } } VS[1] = W(3.0, 4.0);"); }
						if (i == 8) { reload("extend(HS[0], W);"); }
						vs[i % 2] += d; e += d; r += `${vs[i % 2].x} ${e.x}\n`;
					}
					return r;
				}
				run(VS, HS, V(0.25, 0.5)))", "run");
		});

		test("a_compound_raises_what_its_general_form_raises", [this]() {
			agree(R"(
				class V { float x = 0.0; V(float a) { x = a; } V operator+(const V& o) { if (o.x > 2.0) { throw `far ${x}`; } return V(x + o.x); } void operator-=(const V& o) { x -= o.x; if (x < 0.0) { throw `under ${x}`; } } }
				class B { V at = V(1.0); }
				string run(array<V>& vs, map<string, V>& ms, array<B>& bs, shared_ptr<B> none, const V& d, const V& far) {
					string r = ""; V& e = vs[2]; B& b = bs[1]; V n = V(1.0);
					for (int i = 0; i < 6; ++i) {
						if (i == 3) { vs.pop(); bs.pop(); }
						try { vs[2] += d; r += `${vs[2].x} `; } catch (e) { r += `1 ${e} `; } try { vs[2] -= d; r += `${vs[2].x} `; } catch (e) { r += `2 ${e} `; }
						try { ms["none"] -= d; } catch (e) { r += `3 ${e} `; } try { ms["none"] += d; } catch (e) { r += `4 ${e} `; }
						try { e += d; r += `${e.x} `; } catch (e) { r += `5 ${e} `; } try { e -= d; r += `${e.x} `; } catch (e) { r += `6 ${e} `; }
						try { b.at += d; r += `${b.at.x} `; } catch (e) { r += `7 ${e} `; } try { b.at -= d; r += `${b.at.x} `; } catch (e) { r += `8 ${e} `; }
						try { n += far; } catch (e) { r += `9 ${e} `; } try { n -= far; } catch (e) { r += `10 ${e} `; }
						try { vs[0] += far; } catch (e) { r += `11 ${e} `; } try { vs[0] -= far; } catch (e) { r += `12 ${e} `; }
						try { none.at += d; } catch (e) { r += `13 ${e} `; } try { none.at -= d; } catch (e) { r += `14 ${e} `; }
						n = V(1.0); vs[0] = V(1.0); r += `${ms.size()}\n`;
					}
					return r;
				}
				array<V> vs = [V(1.0), V(2.0), V(3.0)]; map<string, V> ms = {"a": V(4.0)}; array<B> bs = [B(), B()]; run(vs, ms, bs, null, V(0.25), V(9.0)))", "run");
			agree(R"(
				class N { float x = 9.0; }
				class V { float x = 0.0; V(float a) { x = a; } V operator+(const V& o) { return V(x + o.x); } void operator-=(const V& o) { x -= o.x; } }
				class D : V { D(float a) : V(a) {} }
				class K { float x = 0.0; K(float a) { x = a; } K operator+(float o) { return K(x + o); } void operator-=(float o) { x -= o; } K operator*(int k) { return K(x * k); } void operator/=(int k) { x /= k; } }
				string run(array<var>& rs) {
					string s = "";
					for (int pass = 0; pass < 2; ++pass) {
						for (int i = 0; i < rs.size(); ++i) {
							var r = rs[i]; V v = V(1.0); array<V> vs = [V(1.0)]; K k = K(1.0); array<K> ks = [K(1.0)];
							try { v += r; s += `${v.x} `; } catch (e) { s += `${e} `; } try { v -= r; s += `${v.x} `; } catch (e) { s += `${e} `; }
							try { vs[0] += r; s += `${vs[0].x} `; } catch (e) { s += `${e} `; } try { vs[0] -= r; s += `${vs[0].x} `; } catch (e) { s += `${e} `; }
							try { k += r; s += `${k.x} `; } catch (e) { s += `${e} `; } try { k -= r; s += `${k.x} `; } catch (e) { s += `${e} `; }
							try { ks[0] *= r; s += `${ks[0].x} `; } catch (e) { s += `${e} `; } try { ks[0] /= r; s += `${ks[0].x}\n`; } catch (e) { s += `${e}\n`; }
						}
					}
					return s;
				}
				array<var> rs = [V(2.0), N(), D(7.0), make_shared<V>(8.0), 3, 2.5, "x", true, 'c', null, V(4.0)]; run(rs))", "run");
		});

		test("a_compound_on_a_property_reads_it_once_and_sets_what_the_operator_gives", [this]() {
			check_eq("get set 49.0 get set 51.0 base -1.0 get set 51.0 get set 47.0 ", agree(R"(
				string log = "";
				class V { float x = 0.0; V(float a) { x = a; } void operator+=(const V& o) { x += o.x; } V operator-(const V& o) { return V(x - o.x); } }
				class B { V at = V(1.0); void go() { at += V(1.0); at -= V(3.0); log += `base ${at.x} `; } }
				class D : B { V _get_at() { log += "get "; return V(50.0); } void _set_at(V v) { log += `set ${v.x} `; } }
				class E { V _get_at() { log += "get "; return V(50.0); } void _set_at(V v) { log += `set ${v.x} `; } void go() { this.at += V(1.0); this.at -= V(3.0); } }
				string run() { for (int i = 0; i < 3; ++i) { log = ""; B b; D d; E e; d.at -= V(1.0); d.at += V(1.0); b.go(); e.go(); } return log; }
				run())", "run").text);
		});

		// C++'s order: temporaries die in the reverse of their making
		// a op= b is a = a op b, stored under the target's own type: what a class's operator returns converts, assigns or is refused as in the plain assignment
		test("a_compound_on_a_name_stores_what_its_plain_assignment_stores", [this]() {
			const std::string classes = R"(
				class W { int w = 5; }
				class V {
					int n = 0; V() {} V(int a) { n = a; }
					V operator+(const V& o) { return V(n + o.n); } V operator-(const V& o) { return V(n - o.n); } V operator*(const V& o) { return V(n * o.n); }
					V operator/(const V& o) { return V(n / o.n); } V operator%(const V& o) { return V(n % o.n); } V operator^(const V& o) { return V(n ^ o.n); } V operator|(const V& o) { return V(n | o.n); }
				}
				shared_ptr<V> kept = make_shared<V>(4);
				class D : V {
					D(int a) : super(a) {}
					W operator+(const V& o) override { return W(); } int operator-(const V& o) override { return n - o.n; } var operator*(const V& o) override { return null; }
					D operator/(const V& o) override { return D(n + 1); } D& operator%(const V& o) override { n += 1; return this; } shared_ptr<V> operator^(const V& o) override { return kept; }
					V operator|(const V& o) override { throw "no"; }
				}
				class A { int n = 0; int assigned = 0; A(int a) { n = a; } A operator+(const A& o) { return A(n + o.n); } A& operator=(const A& o) { n = o.n; assigned += 1; return this; } }
				V d = V(2); A k = A(2); V G = V(1); var GD = 0;
				class Own { V at = D(7); var any = D(7); var row = [D(7)]; }
			)";
			const std::pair<std::string, std::string> targets[] = {
				{ "V n = D(7);", "n" }, { "static V n = D(7);", "n" }, { "var n = D(7);", "n" }, { "V b = D(7); V& n = b;", "n" }, { "var b = D(7); var& n = b;", "n" }, { "G = D(7);", "G" }, { "GD = D(7);", "GD" },
				{ "array<var> a = [D(7)]; var& n = a[0];", "n" }, { "map<string, V> m; m[\"k\"] = D(7); V& n = m[\"k\"];", "n" }, { "Own o; V& n = o.at;", "n" }, { "Own o; var& n = o.any;", "n" }, { "Own o;", "o.at" }, { "Own o;", "o.any" },
				{ "Own o; o.any = make_shared<D>(7); var& n = o.any;", "n" }, { "Own o; var& n = o.row[0];", "n" }, { "array<var> a = [D(7)]; array<var> b = a; var& n = b[0];", "n" },
			};
			int raised = 0;
			for (const auto& [declared, target] : targets) {
				for (const std::string op : { "+", "-", "*", "/", "%", "^", "|" }) {
					auto stores = [&](const std::string& a_store) {
						return agree(classes + "string f() { " + declared + " try { " + a_store + " } catch (e) { return `${e}: ` + to_json(" + target + "); } return to_json(" + target + "); }\n[f(), f(), to_json(kept)]", "f").text;
					};
					const std::string plain = stores(target + " = " + target + " " + op + " d;");
					check_eq(plain, stores(target + " " + op + "= d;"), declared + " " + op + "=");
					raised += plain.find("Cannot assign") != std::string::npos;
				}
			}
			check_eq(14, raised, "a declared class refuses the unrelated object and the null");
			for (const std::string declared : { "A n = A(1);", "var n = A(1);", "A b = A(1); A& n = b;", "var b = A(1); var& n = b;" }) {
				for (const std::string store : { "n += k;", "n = n + k;" }) {
					check_eq(std::string("5 2"), agree(classes + "string f() { " + declared + " " + store + " " + store + " return `${n.n} ${n.assigned}`; }\nf()", "f").text, declared + store);
				}
			}
			check_eq(std::string("x"), agree(classes + "string f() { var n = D(7); n -= d; n = \"x\"; var b = D(7); var& r = b; r -= d; r = \"x\"; return b == \"x\" ? n : \"\"; }\nf()", "f").text, "a var stays one");
			check_eq(std::string("[5,6] {\"a\":5}"), agree(classes + "string f() { array<var> a = [D(7), D(8)]; for (var& n : a) { n -= d; } map<string, var> m = {\"a\": D(7)}; for (auto& [k, n] : m) { n -= d; } return to_json(a) + \" \" + to_json(m); }\nf()", "f").text);
		});

		// the operator's script grows, clears or replaces what holds the target: the store finds the target again
		test("a_compound_through_a_reference_finds_its_element_after_the_operator", [this]() {
			for (const std::string act : { "", "for (int i = 0; i < 200; ++i) { held.push(i); }", "held.clear();", "held = [R(50)];", "held.insert(0, R(70));", "held[0] = R(60);" }) {
				const std::string source = "array<var> held; void act() { " + act + " }\n"
				                           "class R { int n = 0; R(int k) { n = k; } R operator+(const R& o) { int s = n; act(); return R(s + o.n); } }\n"
				                           "string f() { held = [R(1)]; var& n = held[0]; ";
				check_eq(agree(source + "n = n + R(2); return `${n.n} ${held.size()}`; }\nf()", "f").text, agree(source + "n += R(2); return `${n.n} ${held.size()}`; }\nf()", "f").text, act);
			}
		});

		test("the_value_of_a_dropped_compound_dies_ahead_of_its_right_hand_temporary", [this]() {
			const std::vector<std::array<std::string, 3>> targets {
				{ "local", "T x = T(1);", "x += mk(5);" },
				{ "global", "", "g += mk(5);" },
				{ "qualified", "", "::g += mk(5);" },
				{ "reference", "T x = T(1); T& r = x;", "r += mk(5);" },
				{ "auto_reference", "T x = T(1); auto& r = x;", "r += mk(5);" },
				{ "captured", "T x = T(1); var f = [&x]() { x += mk(5); };", "f();" },
				{ "captured_reference", "T x = T(1); T& r = x; var f = [&r]() { r += mk(5); };", "f();" },
				{ "parameter", "T x = T(1);", "param(x);" },
				{ "field", "H h = H();", "h.p += mk(5);" },
				{ "field_of_reference", "H h = H(); H& r = h;", "r.p += mk(5);" },
				{ "own_field", "H h = H();", "h.bare();" },
				{ "this_field", "H h = H();", "h.self();" },
				{ "field_in_lambda", "H h = H();", "h.lam();" },
				{ "static_field", "", "H::s += mk(5);" },
				{ "own_static", "H h = H();", "h.shared();" },
				{ "element", "array<T> a = [T(1)];", "a[0] += mk(5);" },
				{ "element_by_name", "array<T> a = [T(1)]; int i = 0;", "a[i] += mk(5);" },
				{ "element_reference", "array<T> a = [T(1)]; T& r = a[0];", "r += mk(5);" },
				{ "element_field", "array<H> a = [H()];", "a[0].p += mk(5);" },
				{ "map_entry", "map<int, T> m; m[1] = T(1);", "m[1] += mk(5);" },
				{ "range_for", "array<T> a = [T(1)];", "for (T& r : a) { r += mk(5); }" },
				{ "handle", "shared_ptr<T> h = make_shared<T>(1);", "h += mk(5);" },
				{ "handle_field", "H h = H();", "h.h += mk(5);" },
				{ "returned_reference", "T x = T(1);", "pick(x) += mk(5);" },
				{ "conditional", "T x = T(1); T y = T(2);", "(x.n == 1 ? x : y) += mk(5);" },
				{ "if_body", "T x = T(1);", "if (x.n == 1) x += mk(5);" },
				{ "for_update", "T x = T(1);", "for (int i = 0; i < 1; x += mk(5)) { ++i; }" },
				{ "for_start", "T x = T(1);", "for (x += mk(5); x.n < 0;) { }" },
				{ "switch_case", "T x = T(1);", "switch (x.n) { case 1: x += mk(5); }" },
			};
			for (const bool own : { true, false }) {
				std::string source = "string L = \"\";\nclass T { int n = 0; T(int a) { n = a; } T(const T& o) { n = o.n; L += `copy${n} `; } ~T() { L += `~${n} `; } ";
				source += own ? "T operator+=(const T& o) { n += o.n; return T(n + 1000); } }\n" : "T operator+(const T& o) { return T(n + o.n); } }\n";
				source += "T mk(int k) { return T(k); }\nT& pick(T& x) { return x; }\nvoid param(T& r) { r += mk(5); }\nT g = T(1);\n"
				          "class H { T p = T(1); shared_ptr<T> h = make_shared<T>(1); static T s = T(1); void bare() { p += mk(5); } void self() { this.p += mk(5); } void shared() { s += mk(5); }\n"
				          "	void lam() { var f = [this]() { p += mk(5); }; f(); } }\n";
				std::string calls, expected;
				for (const auto& [name, setup, statement] : targets) {
					source += "string at_" + name + "() { " + setup + " L = \"\"; " + statement + " return L; }\n";
					calls += "r += `" + name + ": ${at_" + name + "()}\\n`; ";
					const bool second = name == "qualified" || name == "own_static";   // the variable's second time
					expected += name + ": ~" + std::to_string((own ? 1000 : 0) + (second ? 11 : 6)) + " ~5 \n";
				}
				check_eq(expected + expected + expected, agree(source + "string run() { string r = \"\"; for (int i = 0; i < 3; ++i) { g = T(1); H::s = T(1); " + calls + "} return r; }\nrun()", "run").text);   // a site's first time, and past its proof
			}
			check_eq("~1006 ~5 ~1012 ~6 ", agree(R"(
				string L = ""; class T { int n = 0; T(int a) { n = a; } ~T() { L += `~${n} `; } T operator+=(const T& o) { n += o.n; return T(n + 1000); } }
				T mk(int k) { return T(k); } string run() { return L; } T g = T(1);
				g += mk(5); { g += mk(6); }
				run())", "run").text);
		});

		// the target is taken once: its operator inserts ahead of it, removes it, gives its variable another container
		test("a_compound_on_an_element_follows_it_as_one_through_a_reference_does", [this]() {
			const auto answers = [this](const std::string& statement) {
				return agree(R"(
					string log = ""; int mode = 0;
					class V { int x = 0; V() {} V(int a) { x = a; } V(const V& o) { x = o.x; } ~V() { log += `~${x} `; } V operator+(const V& o) { act(); log += "ran "; return V(x + o.x); } }
					class W { int x = 0; W(int a) { x = a; } W& operator+=(const V& o) { act(); x += o.x; return this; } }
					class B { V p = V(2); B() {} }
					array<V> gs; array<W> ws; array<B> bs; map<string, V> gm; array<array<V>> gg; const V D = V(100);
					void act() {
						if (mode == 1) { gs.insert(0, V(30)); ws.insert(0, W(30)); bs.insert(0, B()); gg.insert(0, [V(30)]); }
						if (mode == 2) { gs.clear(); ws.clear(); bs.clear(); gm.clear(); gg[1].clear(); }
						if (mode == 3) { gs = [V(70)]; ws = [W(70)]; bs = [B()]; gm = {"a": V(70)}; gg = [[V(70)]]; }
						if (mode == 4) { gs.erase(0); ws.erase(0); bs.erase(0); gg[1].erase(0); }
					}
					string all() {
						string s = "";
						for (const V& v : gs) { s += `${v.x} `; } s += "| "; for (const W& w : ws) { s += `${w.x} `; } s += "| "; for (const B& b : bs) { s += `${b.p.x} `; }
						s += gm.contains("a") ? `| ${gm["a"].x} | ` : "| none | "; for (const array<V>& row : gg) { for (const V& v : row) { s += `${v.x} `; } s += "/ "; }
						return s;
					}
					string run() {
						string s = "";
						for (int pass = 0; pass < 3; ++pass) {
							for (int m = 0; m < 5; ++m) {
								mode = 0; gs = [V(1), V(2), V(3)]; ws = [W(1), W(2), W(3)]; bs = [B(), B(), B()]; gm = {"a": V(5)}; gg = [[V(10), V(20)], [V(30), V(40)]]; mode = m; log = "";
								try { )" + statement + R"( } catch (e) { s += `${e}: `; log = ""; }
								s += log + "; " + all() + "\n";
							}
						}
						return s;
					}
					run())", "run").text;
			};
			const std::string direct = answers("gs[1] += D;");
			for (const char* row : { "1 102 3 |", "30 1 102 3 |", "Reference to a removed array element: ", "102 3 |" }) { check(direct.find(row) != std::string::npos, row + ("\n" + direct)); }
			check_eq(answers("V& r = gs[1]; r += D;"), direct);
			check_eq(answers("W& r = ws[1]; r += D;"), answers("ws[1] += D;"));
			check_eq(answers("V& r = gm[\"a\"]; r += D;"), answers("gm[\"a\"] += D;"));
			check_eq(answers("V& r = gg[1][1]; r += D;"), answers("gg[1][1] += D;"));
			check_eq(answers("B& r = bs[1]; r.p += D;"), answers("bs[1].p += D;"));
		});

		// a handle in a container: its object takes the result where it stands once the operator ran, held while its operator= runs
		test("a_compound_on_a_handles_element_reads_it_again_once_the_operator_ran", [this]() {
			const auto answers = [this](const std::string& type, const std::string& fill, const std::string& at, const std::string& clear, const std::string& renew) {
				return agree(R"(
					string log = ""; int mode = 0; bool live = false;
					class V { int x = 0; V(int a) { x = a; } V(const V& o) { x = o.x; } ~V() { log += `~${x} `; }
						V operator+(const V& o) { if (mode < 3) { act(mode); } log += "ran "; return V(x + o.x); }
						V& operator=(const V& o) { if (mode > 2) { act(mode - 2); } x = o.x + 1000; log += "took "; return this; } }
					shared_ptr<V> H(int k) { return make_shared<V>(k); }
					)" + type + R"( g; const V D = V(100);
					void act(int m) { if (!live) { return; } live = false; if (m == 1) { )" + clear + R"( } if (m == 2) { )" + renew + R"( } }
					string run() {
						string s = "";
						for (int m = 0; m < 5; ++m) {
							g = )" + fill + R"(; mode = m; log = ""; live = true;
							try { )" + at + R"( += D; } catch (e) { s += `${e}: `; }
							live = false; mode = 0; s += log + "| "; try { s += `${)" + at + R"(.x}`; } catch (e) { s += `${e}`; } s += "\n";
						}
						return s;
					}
					run() + run())", "run").text;
			};
			for (const char* type : { "array<shared_ptr<V>>", "array<var>" }) {
				const std::string said = answers(type, "[H(1), H(2)]", "g[1]", "g.clear();", "g = [H(60), H(70)];");
				check(said.rfind("ran took ~102 | 1102\n", 0) == 0, said);
				check(said.find("Reference to a removed array element: ") != std::string::npos, said);
			}
			for (const char* type : { "map<string, shared_ptr<V>>", "map<string, var>" }) {
				const std::string said = answers(type, "{\"a\": H(1), \"b\": H(2)}", "g[\"b\"]", "g.clear();", "g = {\"b\": H(70)};");
				check(said.rfind("ran took ~102 | 1102\n", 0) == 0, said);
				check(said.find("Reference to a removed map entry: ") != std::string::npos, said);
			}
		});

		// a field with no type of its own, through a reference a function returned (a crash through 0.6.0)
		test("a_compound_through_a_returned_reference_to_a_var_field_stores_as_its_plain_store_does", [this]() {
			check_eq(std::string("7 28 27 ab 9 | 12 | 5 | taken 31 | [1, 2]"), agree(R"(
				class V { int x = 1; V() {} V(int a) { x = a; } V operator+(const V& o) { return V(x + o.x); } }
				class B { var any = 4; var held = V(); int n = 5; array<int> own = [1]; }
				auto& pick(auto& x) { return x; }
				string run() {
					B b; array<B> bs = [B(), B()]; map<string, B> bm = {"k": B()}; string s = "";
					pick(b.any) += 3; s += `${b.any} `; pick(b.any) *= 4; s += `${b.any} `; pick(b.any) ^= 7; s += `${b.any} `;
					b.any = "a"; pick(b.any) += "b"; s += `${b.any} `; b.any = 9; pick(b.any) |= 1; s += `${b.any} | `;
					pick(bs[1].any) += 8; s += `${bs[1].any} | `; pick(bm["k"].any) += 1; s += `${bm["k"].any} | `;
					pick(b.held) += V(30); s += `taken ${b.held.x} | `; b.any = [1]; pick(b.any).push(2); s += `${b.any}`;
					return s;
				}
				run())", "run").text);
		});

		// the statement's unused result dies ahead of the receiver it holds
		test("a_member_compound_whose_operator_drops_the_receiver_keeps_one_order_of_deaths", [this]() {
			check_eq(std::string("ran ~103 ~4 ~103 ~2 end"), agree(R"(
				string log = "";
				class V { int x = 0; V(int a) { x = a; } V(const V& o) { x = o.x; } ~V() { log += `~${x} `; } V operator+(const V& o) { g = null; log += "ran "; return V(x + o.x); } }
				class B { shared_ptr<V> h = make_shared<V>(2); V v = V(3); var any = V(4); }
				shared_ptr<B> g; const V D = V(100);
				string run() { g = make_shared<B>(); log = ""; g.v += D; return log + "end"; }
				run())", "run").text);
		});

		test("a_temporary_is_an_operators_by_value_parameter_without_a_copy_as_it_is_a_methods", [this]() {
			const std::vector<std::array<std::string, 4>> cases {
				{ "method", "", "C r = x.plus(mk(5));", "~5 " },
				{ "plus", "", "C r = x + mk(5);", "~5 " },
				{ "minus", "", "C r = x - mk(5);", "~5 " },
				{ "less", "", "bool b = x < mk(5);", "~5 " },
				{ "bits", "", "C r = x & mk(5);", "~5 " },
				{ "three_way", "", "int b = x <=> mk(5);", "~5 " },
				{ "less_by_three_way", "K k = K(1);", "bool b = k < K(5);", "~5 " },
				{ "returned", "", "C r = sum(x);", "~5 " },
				{ "untyped", "var v = x;", "C r = v + mk(5);", "~5 " },
				{ "element", "array<C> a = [C(1)];", "C r = a[0] + mk(5);", "~5 " },
				{ "field", "H h = H();", "C r = h.p + mk(5);", "~5 " },
				{ "reference", "C& r = x;", "C s = r + mk(5);", "~5 " },
				{ "handle", "shared_ptr<C> h = make_shared<C>(1);", "C r = h + mk(5);", "~5 " },
				{ "returned_reference", "", "C r = pick(x) + mk(5);", "~5 " },
				{ "argument", "", "print_n(x + mk(5));", "~5 ~6 " },
				{ "own", "", "x *= mk(5);", "~5 ~1006 " },
				{ "own_field", "H h = H();", "h.p *= mk(5);", "~5 ~1006 " },
				{ "own_element", "array<C> a = [C(1)];", "a[0] *= mk(5);", "~5 ~1006 " },
				{ "own_reference", "C& r = x;", "r *= mk(5);", "~5 ~1006 " },
				{ "own_returned_reference", "", "pick(x) *= mk(5);", "~5 ~1006 " },
				{ "by_plus", "", "x += mk(5);", "~5 ~6 " },
				{ "by_plus_field", "H h = H();", "h.p += mk(5);", "~5 ~6 " },
				{ "by_plus_bare", "H h = H();", "h.bare();", "~5 ~6 " },
				{ "by_plus_element", "array<C> a = [C(1)];", "a[0] += mk(5);", "~5 ~6 " },
				{ "by_plus_reference", "C& r = x;", "r += mk(5);", "~5 ~6 " },
				{ "by_plus_element_reference", "array<C> a = [C(1)]; C& r = a[0];", "r += mk(5);", "~5 ~6 " },
				{ "by_plus_returned_reference", "", "pick(x) += mk(5);", "~5 ~6 " },
				{ "text", "var t = Q(1);", "t = t + Q(5) + \"x\";", "~5 ~1 " },
				{ "throws", "", "try { C r = x / mk(5); } catch (e) { }", "~5 " },
				{ "named_method", "C y = C(5);", "C r = x.plus(y);", "copy5 ~5 " },
				{ "named", "C y = C(5);", "C r = x + y;", "copy5 ~5 " },
				{ "named_element", "array<C> a = [C(5)];", "C r = x + a[0];", "copy5 ~5 " },
				{ "named_field", "H h = H();", "C r = x + h.p;", "copy1 ~1 " },
				{ "named_reference", "", "C r = x + pick(x);", "copy1 ~1 " },
				{ "named_own", "C y = C(5);", "x *= y;", "copy5 ~5 ~1006 " },
				{ "named_by_plus", "C y = C(5);", "x += y;", "copy5 ~5 ~6 " },
				{ "named_untyped", "var y = C(5);", "C r = x + y;", "copy5 ~5 " },
			};
			std::string source = R"(
				string L = "";
				class C {
					int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; L += `copy${n} `; } ~C() { L += `~${n} `; }
					C plus(C o) { return C(n + o.n); } C operator+(C o) { return C(n + o.n); } C operator-(C o) { return C(n - o.n); } bool operator<(C o) { return n < o.n; } C operator&(C o) { return C(n & o.n); }
					int operator<=>(C o) { return n - o.n; } C operator*=(C o) { n += o.n; return C(n + 1000); } C operator/(C o) { throw "no"; }
				}
				class K { int n = 0; K(int a) { n = a; } K(const K& o) { n = o.n; L += `copy${n} `; } ~K() { L += `~${n} `; } int operator<=>(K o) { return n - o.n; } }
				class Q { int n = 0; Q(int a) { n = a; } Q(const Q& o) { n = o.n; L += `copy${n} `; } ~Q() { L += `~${n} `; } string operator+(Q o) { return `${n + o.n}`; } }
				class H { C p = C(1); void bare() { p += mk(5); } }
				C mk(int k) { return C(k); } C& pick(C& x) { return x; } C sum(C& x) { return x + mk(5); } void print_n(const C& c) { }
			)";
			std::string calls, expected;
			for (const auto& [name, setup, statement, dies] : cases) {
				source += "string by_" + name + "(C& x) { " + setup + " L = \"\"; " + statement + " return L; }\n";
				calls += "{ C x = C(1); r += `" + name + ": ${by_" + name + "(x)}\\n`; } ";
				expected += name + ": " + dies + "\n";
			}
			check_eq(expected + expected + expected, agree(source + "string run() { string r = \"\"; for (int i = 0; i < 3; ++i) { " + calls + "} return r; }\nrun()", "run").text);   // a site's first time, and past its proof
		});

		test("a_handle_given_to_an_operator_counts_as_one_given_to_a_method", [this]() {
			check_eq("m1 m2 +1 +2 +=1 +=2 +=1 +=2 +=1 +=2 <1 <2 | m1 m2 +1 +2 +=1 +=2 +=1 +=2 +=1 +=2 <1 <2 | ", agree(R"(
				string L = "";
				class V {
					int n = 0; V(int a) { n = a; } void plus(shared_ptr<V> o) { L += `m${o.use_count()} `; } V operator+(shared_ptr<V> o) { L += `+${o.use_count()} `; return V(n + o.n); }
					V& operator+=(shared_ptr<V> o) { L += `+=${o.use_count()} `; n += o.n; return this; } bool operator<(shared_ptr<V> o) { L += `<${o.use_count()} `; return n < o.n; }
				}
				class P { V v = V(1); }
				string run() {
					V a = V(1); shared_ptr<V> h = make_shared<V>(4); P p = P(); array<V> xs = [V(1)];
					for (int i = 0; i < 2; ++i) {
						a.plus(make_shared<V>(4)); a.plus(h); V x = a + make_shared<V>(4); V y = a + h; a += make_shared<V>(4); a += h; p.v += make_shared<V>(4); p.v += h; xs[0] += make_shared<V>(4); xs[0] += h;
						if (a < make_shared<V>(4) || a < h || a.n > 0) { L += "| "; }
					}
					return L;
				}
				run())", "run").text);
		});

		test("an_operand_a_coroutine_keeps_over_a_yield_is_still_a_temporary", [this]() {
			check_eq("~5 ~1006 \n~5 ~6 \n~5 ~1006 \n~5 ~6 \n~5 ~1006 \n~5 ~6 \n~5 r ~6 \n", agree(R"(
				string L = "";
				class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; L += `copy${n} `; } ~C() { L += `~${n} `; } C operator+(C o) { return C(n + o.n); } C operator*=(C o) { n += o.n; return C(n + 1000); } }
				class H { C p = C(1); }
				C mk(int k) { return C(k); } C& pick(C& x, var y) { return x; } int at(var y) { return 0; }
				coroutine int steps(int how) {
					array<C> a = [C(1)]; array<H> hs = [H()]; L = "";
					if (how == 0) { a[at(yield 1)] *= mk(5); } if (how == 1) { a[at(yield 1)] += mk(5); } if (how == 2) { hs[at(yield 1)].p *= mk(5); } if (how == 3) { hs[at(yield 1)].p += mk(5); }
					if (how == 4) { pick(a[0], yield 1) *= mk(5); } if (how == 5) { pick(a[0], yield 1) += mk(5); } if (how == 6) { C r = pick(a[0], yield 1) + mk(5); L += "r "; }
					yield 2;
				}
				string run() { string r = ""; for (int how = 0; how < 7; ++how) { var c = steps(how); c.next(); c.next(); r += `${L}\n`; } return r; }
				run())", "run").text);
		});

		// operands read from the value stack, which a push of the instruction's own may move: taken before the first push
		test("a_general_element_store_and_read_take_every_operand_before_they_push", [this]() {
			agree(R"(
				class H { int n = 0; H(int k) { n = k; } }
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } }
				string named() { array<H> a = [H(1), H(2)]; H h = H(7); int i = 1; a[i] = h; a[0] = h; map<string, H> m = {"b": H(1)}; string k = "b"; m[k] = h; m["c"] = h; h.n = 3; return to_json(a) + to_json(m); }
				string texts() { array<string> r = ["a", "b"]; int i = 1; r[i] += "x"; r[0] = r[0] + r[1]; string s = ""; s += to_string(3) + ";"; s += to_string(4) + ";"; return to_json(r) + s; }
				string nested() { array<array<int>> g = [[1, 2], [3, 4]]; int i = 1; int j = 0; g[i][j] = 9; g[i][j] += 2; array<array<H>> h = [[H(1)], [H(2)]]; H o = H(8); h[i][j] = o; return `${g[i][j] + g[0][1]} ${h[1][0].n} ${h[i - 1][j + 0].n}`; }
				string refused() { array<int> a = [1]; string r = ""; int far = 5; try { a[far] = 2; } catch (e) { r += `${e};`; } try { r += `${a[far]}`; } catch (e) { r += `${e};`; } map<string, H> m; string k = "z"; try { r += `${m[k].n}`; } catch (e) { r += `${e};`; } return r; }
				string bodies() { array<V> r; r.resize(8, V(0.0, 0.0)); float g = 2.0; parallel_for (int i = 0; i < 8; ++i) { V a = V(i, g); V b(g, i); r[i] = V(a.x + b.x, a.y + b.y); } float s = 0.0; for (auto& v : r) { s = s * 2.0 + v.x - v.y * 0.5; } return `${s}`; }
				named() + texts() + nested() + refused() + bodies())", "named");
		});

		// a coroutine's stack starts empty and its own window fills it, so the first push after its locals moves it: its first parameter is the first slot of the
		// block the heap takes back, and a read of it there is wrong in every build
		test("a_coroutine_whose_locals_fill_its_stack_reads_its_first_parameter_right", [this]() {
			struct act { const char* parameters; const char* arguments; const char* body; const char* want; };
			for (const act& a : { act{ "int i, array<H> a, H h", "1, [H(1), H(2)], H(7)", "a[i] = h; yield `${a[1].n}`;", "7" },
			                      act{ "int i, map<int, H> a, H h", "1, {1: H(1)}, H(7)", "a[i] = h; yield `${a[1].n} ${a.size()}`;", "7 1" },
			                      act{ "array<H> a, map<int, H> h, int k", "[], {0: H(5)}, 0", "a.push(h[k]); yield `${a[0].n} ${a.size()}`;", "5 1" },
			                      act{ "int i, array<string> a, string t", "1, [\"a\", \"b\"], \"c\"", "a[i] += t; yield a[1];", "bc" },
			                      act{ "int i, map<string, int> m, string k", "4, {\"a\": 3}, \"a\"", "int r = i + m[k]; yield `${r} ${two(i, m[k])}`;", "7 43" },
			                      act{ "H i, map<string, H> m, string k", "H(4), {\"a\": H(3)}, \"a\"", "int r = i.n + m[k].n; i = m[k]; yield `${r} ${i.n}`;", "7 3" },
			                      act{ "string i, map<string, int> m, int k", "\"a\", {\"a\": 3}, 7", "m[i] += k; i += to_string(k) + \";\"; yield `${m[\"a\"]} ${i}`;", "10 a7;" },
			                      act{ "C c, int k", "C(4), 0", "C d = back(c); yield `${d.n} ${c.n}`;", "4 4" },
			                      act{ "E e, E d", "E(9), E(2)", "e -= d; yield `${e.n}`;", "7" } }) {
				for (const int count : { 3, 118, 120, 123, 126, 129 }) {
					std::string locals, sum = "0";
					for (int k = 0; k < count; ++k) { locals += "int v" + std::to_string(k) + " = " + std::to_string(k) + "; "; sum += " + v" + std::to_string(k); }
					const run_result got = agree("class H { string t; int n = 0; H(int k) { t = \"t\"; n = k; } }\nint two(int a, int b) { return a * 10 + b; }\n"
					                             "class C { int n = 0; C(int k) { n = k; } C(const C& o) { int a = 1; int b = 2; n = o.n + a + b - 3; } }\nC back(C c) { try { return c; } catch (e) { return c; } }\n"
					                             "class E { int n = 0; E(int k) { int a = k; n = a; } int operator-(const E& o) { return n - o.n; } }\ncoroutine string g(" + std::string(a.parameters) +
					                             ") { " + locals + a.body + " yield `${" + sum + "}`; }\nauto c = g(" + a.arguments + "); c.next()", "g");
					check_eq(std::string(a.want), got.text, std::string(a.body) + " with " + std::to_string(count) + " locals");
				}
			}
		});

		test("a_class_key_is_held_while_its_operators_run", [this]() {
			agree(R"(
				int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
				class K { int v = 0; K(int a) { v = a; } bool operator<(const K& o) { dig(30); return v < o.v; } }
				class H { int v = 0; H(int a) { v = a; } int hash() { dig(30); return v % 2; } bool operator==(const H& o) { dig(30); return v % 4 == o.v % 4; } }
				string ordered() { map<K, int> m; for (int i = 5; i > 0; --i) { m[K(i)] = i; } m[K(1)] += 5; m[K(2)]++; K z = K(3); m[z] = 30; string s = ""; for (auto& [k, v] : m) { s += `${k.v}:${v} `; } return s + `${m.has(z)} ${m.has(K(9))} ${m.erase(K(1))} ${m[K(2)]} ${m.size()}`; }
				string hashed() { map<H, string> m; H k = H(1); string z = "z"; m[k] = z; m[H(2)] = "b"; m[H(5)] = "c"; m[k] += "!"; return `${m.size()} ${m[H(1)]} ${m[H(6)]} ${m.get(H(9), "no")} ${m.get(H(3), "no")}`; }
				string held() { var m = {}; for (int i = 0; i < 6; ++i) { m[K(i)] = i; } m[K(2)] += 5; string r = `${m.size()} ${m.has(K(3))} ${m[K(2)]}`; try { m[K(8)] += 1; } catch (e) { r += " missing"; } return r; }
				ordered() + "|" + hashed() + "|" + held())", "ordered");
			auto e = make_engine();
			e->execute("int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; } class K { int v = 0; K(int a) { v = a; } bool operator<(const K& o) { return v < o.v; } } map<K, int> m; for (int i = 0; i < 5; ++i) { m[K(i)] = i; }");
			e->execute("class K { int v = 0; K(int a) { v = a; } bool operator<(const K& o) { dig(200); return o.v < v; } }");
			check_eq("0 4 3 2 1 0", e->execute("K z = K(0); string s = `${m[z]}`; for (auto& [k, v] : m) { s += ` ${k.v}`; } s").as_string());
		});

		test("a_store_finds_its_variable_again_after_the_script_it_ran", [this]() {
			agree(R"(
				int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
				int dead = 0;
				class A { int n = 0; A(int k) { n = k; } A& operator=(const A& o) { dig(40); n = o.n; return this; } }
				class C { int n = 0; C(int k) { dig(40); n = k; } }
				class K { int n = 0; K(int k) { n = k; } K(const K& o) { dig(40); n = o.n; } }
				class D { int n = 0; D(int k) { n = k; } ~D() { dig(40); dead += n; } }
				class E : D { int m = 0; E(int k) : super(k) { m = k; } ~E() { dig(40); dead += 100; } }
				class M { int n = 0; M(int k) { n = k; } operator int() { dig(40); return n; } string to_string() { dig(40); return `m${n}`; } }
				string assigned() { A n = A(1); A q = (n = A(5)); A k = A(3); k = n = q; var v = A(1); var w = (v = A(6)); shared_ptr<A> h = make_shared<A>(1); h = make_shared<A>(4); return `${n.n} ${q.n} ${k.n} ${v.n} ${w.n} ${h.n}`; }
				string converted() { C n = C(1); C q = (n = 7); int i = 1; M m = M(9); i = m; string s = "q"; s = m; return `${n.n} ${q.n} ${i} ${s}`; }
				string copied() { K n = K(1); K o = K(3); o = n; var v = 1; v = o; n.n = 8; return `${n.n} ${o.n} ${v.n}`; }
				string dying() { D d = D(1); d = D(2); var v = D(4); v = 5; v = D(8); v = "t"; D b = E(16); b = D(32); int seen = dead; b = E(64); return `${v} ${seen} ${b.n} ${d.n}`; }
				map<int, var> M4 = {}; void entry(int k) { M4[k & 3] = k; }
				string entries() { M4[2] = [make_shared<D>(128)]; for (int i = 0; i < 6; ++i) { entry(i); } return `${M4[2]} ${dead}`; }
				assigned() + "|" + converted() + "|" + copied() + "|" + dying() + "|" + entries())", "assigned");
		});

		// the reference is a slot of the frame, and what it names may be the caller's slot: the operator or conversion of the store moves both
		test("a_store_through_a_reference_finds_both_again_after_the_script_it_ran", [this]() {
			agree(R"(
				int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
				class O { int n = 0; O(int k) { n = k; } O operator+(const O& o) { dig(40); return O(n + o.n); } }
				class A { int n = 0; A(int k) { n = k; } A& operator=(const A& o) { dig(40); n = o.n; return this; } }
				class C { int n = 0; C(int k) { dig(40); n = k; } }
				class M { int n = 0; M(int k) { n = k; } operator int() { dig(40); return n; } string to_string() { dig(40); return `m${n}`; } }
				class H { O o = O(1); C c = C(1); int i = 1; var v = 0; }
				class K { int n = 0; K(int k) { n = k; } K(const K& o) { n = o.n + dig(40); } }
				string adds(O& r) { r += O(5); O q = (r += O(1)); return `${r.n} ${q.n} `; }
				string takes(C& r, A& a) { r = 7; a = A(5); return `${r.n} ${a.n} `; }
				string makes(auto& r, auto& c) { r = M(5); c = 8; return `${r} ${c.n} `; }
				string turns(int& r) { r = M(5); return `${r} `; }
				string joins(string& r) { r += M(5); r = M(6); return `${r} `; }
				string anys(var& r) { r += O(2); int n = r.n; r = "t"; return `${n} ${r} `; }
				string locals() { O o = O(1); C c = C(1); A a = A(1); int i = 1; string s = "s"; var v = O(3); C d = C(2); int j = 1;
					string x = adds(o) + takes(c, a) + turns(i) + joins(s) + anys(v) + makes(j, d); return x + `${o.n} ${c.n} ${a.n} ${i} ${s} ${v} ${j} ${d.n}`; }
				string named() { O o = O(1); O& r = o; r += O(5); C c = C(1); C& k = c; k = 7; int i = 1; int& n = i; n = M(4); string s = "s"; string& t = s; t = M(3); return `${o.n} ${r.n} ${c.n} ${i} ${s}`; }
				string holds(array<K>& ks) { H h; var& r = h.v; r = ks; int n = r[1].n; var t = (r = ks); array<var> a = [0]; var& e = a[0]; e = ks; return `${n > 40} ${r[1].n == n} ${t[0].n > 40} ${e[1].n == n}`; }
				string parts() { H h = H(); array<O> a = [O(1), O(2)]; map<string, O> m; m["a"] = O(1); O& e = a[1]; e += O(3); O& v = m["a"]; v += O(4); a[0] += O(9); m["a"] += O(2);
					string x = adds(h.o) + turns(h.i) + adds(a[0]) + adds(m["a"]); C& c = h.c; c = 9; return x + `${h.o.n} ${h.i} ${h.c.n} ${a[0].n} ${a[1].n} ${m["a"].n}`; }
				array<K> ks = [K(1), K(2)];
				locals() + "|" + named() + "|" + parts() + "|" + holds(ks))", "locals");
		});

		// format and a bound method's const script_value& read their arguments on the value stack: the block they stand in outlives the script the callee runs, and the
		// depths are those at which that script grows the first block of a program, a function and a coroutine
		test("a_host_callee_reads_its_arguments_after_the_script_it_ran", [this]() {
			struct keeper {
				script_value kept(const script_value& a_value, const script_value& a_second, std::function<int()> a_run) { const int ran = a_run(); return ran >= 0 ? script_value(a_value) : script_value(a_second); }
			};
			const auto bind = [](engine& e) { dynamic_binder<keeper>(e, "Keeper").constructor<>().method("kept", &keeper::kept).build(); };
			for (const std::string depth : { "5", "50", "56", "60", "64", "68", "72", "80" }) {
				agree(R"(
					int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
					class T { int n = 0; T(int k) { n = k; } string to_string() { dig()" + depth + R"(); return `T${n}`; } }
					string texts(T c) { string t = "<{}>"; return format("{} {}", c, T(4)) + vformat(t, c) + to_string(c); }
					coroutine string yields(T c) { yield format("{}-{}", c, T(6)); }
					string keeps(Keeper& k, string s, T c) { return `${k.kept(s, "other", []() { return dig()" + depth + R"(); })} ${k.kept(c, s, []() { return dig()" + depth + R"(); }).n}`; }
					string s = format("{} {}", T(1), T(2)); auto g = yields(T(5)); auto k = Keeper();
					s + "|" + texts(T(3)) + "|" + g.next() + "|" + keeps(k, "text", T(7)) + "|" + keeps(k, "text", T(8)))", "texts", bind);
			}
			// each coroutine starts a stack of its own, so one of these depths grows it while format runs, in every build
			const run_result swept = agree(R"(
				int DEPTH = 0; int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
				class T { int n = 0; T(int k) { n = k; } string to_string() { dig(DEPTH); return `T${n}`; } }
				coroutine string g() { yield format("{} {}", T(5), T(6)); }
				string sweep() { string wrong = ""; for (int d = 50; d < 76; ++d) { DEPTH = d; auto c = g(); string s = c.next(); if (s != "T5 T6") { wrong += `${d}: ${s}; `; } } return wrong; }
				sweep())", "sweep");
			check_eq(std::string(), swept.text, "format under every depth");
		});

		test("a_class_in_a_condition_converts_where_its_slot_stands", [this]() {
			agree(R"(
				int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; }
				class B { int v = 0; B(int a) { v = a; } bool to_bool() { dig(40); return v > 0; } B next() { return B(v - 1); } }
				string f(B a, var b, int n) {
					string s = "";
					if (a) { s += "a"; } if (!b) { s += "b"; } s += a && b ? "c" : "d"; s += a || b ? "e" : "f";
					while (a) { a = a.next(); s += "."; }
					if (B(n)) { s += "g"; } if (n) { s += "h"; } bool t = a.next() ? true : false; for (B i = B(2); i; i = i.next()) { s += "i"; }
					return s + `${t}`;
				}
				f(B(2), B(0), 1) + f(B(0), B(3), 0) + f(B(1), 4, 2))", "f");
		});

		// an operator or a method over small objects is its words in the call's place whatever names the operands, and a T& result nothing reads costs nothing
		test("an_operand_stands_in_its_operators_place_wherever_it_lives", [this]() {
			const std::string kinds = R"JAI(
				class V {
					float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; }
					V operator+(const V& o) { return V(x + o.x, y + o.y); } bool operator==(const V& o) { return x == o.x && y == o.y; } float dot(const V& o) { return x * o.x + y * o.y; }
					V& operator+=(const V& o) { x += o.x; y += o.y; return this; } void operator-=(const V& o) { x -= o.x; y -= o.y; } V& add(const V& o) { x += o.x; y += o.y; return this; }
				}
				class B { V at = V(1.0, 2.0); array<V> held = [V(1.0, 1.0), V(2.0, 2.0)]; }
				V G = V(1.0, 2.0); array<V> GS = [V(3.0, 4.0), V(5.0, 6.0)]; map<int, V> GM = {0: V(7.0, 8.0), 1: V(9.0, 1.0)}; B GB = B();
			)JAI";
			for (const std::string turn : {
				"V c = a + v[i & 1]; s += c.x;", "V c = v[i & 1] + v[1]; s += c.x;", "V c = v[0] + v[1] + v[i & 1]; s += c.x;", "V c = a + b.at; s += c.x;", "V c = a + b.held[i & 1]; s += c.x;", "V c = a + m[i & 1]; s += c.x;",
				"V c = m[i & 1] + a; s += c.x;", "V c = GS[i & 1] + GM[i & 1]; s += c.x;",
				"t += a;", "t += v[i & 1];", "t += a + v[i & 1];", "t += b.at;", "t += b.held[i & 1];", "t += m[1];", "u += a;", "r += a;", "e += a;", "v[i & 1] += a;", "b.at += a;", "b.held[i & 1] += a;", "m[i & 1] += a;", "G += a;",
				"t -= a;", "u -= a;", "r -= a;", "e -= b.at;", "v[i & 1] -= a;", "b.held[i & 1] -= a;", "m[i & 1] -= a;", "G -= v[i & 1];",
				"t.add(a);", "t.add(v[i & 1]);", "t.add(a + b.at);", "v[i & 1].add(a);", "b.at.add(t);", "b.held[i & 1].add(a);", "m[i & 1].add(v[1]);", "G.add(a);", "s += m[i & 1].dot(a);", "s += a.dot(b.held[i & 1]);",
				"if (t == a) { s += 1.0; }", "if (a == v[i & 1]) { s += 1.0; }", "if (a == m[i & 1]) { s += 1.0; }", "if (a != b.at) { s += 1.0; }", "if (a == b.held[i & 1]) { s += 1.0; }", "if (b.held[0] == b.held[i & 1]) { s += 1.0; }" }) {
				const run_result r = agree(kinds + "string run(array<V>& v, map<int, V>& m, B& b, const V& a, V t) { auto u = V(2.0, 1.0); auto& r = GS[1]; V& e = GS[0]; float s = 0.0;\n"
				                                   "	for (int i = 0; i < 40; ++i) { " + turn + " } return `${s} ${t} ${u} ${v} ${m} ${b} ${G}`; }\nrun(GS, GM, GB, V(0.5, 0.25), V(0.5, 0.75))", "run");
				const std::string words = turn_of(r.registers);
				check_true(words.find("GUARD_CLASS") != std::string::npos, turn + " stands in the call's place: " + r.registers);
				for (const char* const general : { " CALL_", "CMP_JMP_VV", "BIN_VV", "ARR_COMPOUND" }) { check_true(words.find(general) == std::string::npos, turn + " makes no call: " + r.registers); }
				check_true(r.exits < 10, turn + " is left to the call " + std::to_string(r.exits) + " times: " + r.registers);
			}
		});

		test("an_operators_operand_lives_dies_and_is_counted_as_its_calls_does", [this]() {
			agree(R"JAI(
				string log = "";
				class Loud {
					int id = 0; float x = 0.0; Loud(int i) { id = i; x = i; } ~Loud() { log += `~${id} `; }
					Loud& operator+=(const Loud& o) { x += o.x; return this; } Loud& add(const Loud& o) { x += o.x; return this; } Loud& told(const Loud& o) { log += `${id}<${o.id} `; return this; }
					Loud operator+(const Loud& o) { return Loud(id * 100 + o.id); } bool operator==(const Loud& o) { return id == o.id; }
				}
				Loud made(int i) { log += `m${i} `; return Loud(i); }
				string run() {
					string s = "";
					{
						Loud t = Loud(1); array<Loud> v = [Loud(2), Loud(3)]; shared_ptr<Loud> h = make_shared<Loud>(4);
						for (int i = 0; i < 4; ++i) {
							t += made(10 + i); log += "a "; made(20 + i).add(made(30 + i)); log += "b "; made(40 + i).told(t); log += "c "; v[0] += made(50 + i); log += "d "; v[i % 2].add(v[1]);
							h.add(t); h.told(made(60 + i)); log += `e${h.use_count()} `; made(70 + i).add(v[1]).told(made(90 + i)); log += "f "; if (made(80 + i) == v[1]) { log += "?"; } if (t == v[0]) { log += "?"; } Loud c = v[0] + v[1]; log += "g ";
							s += `${t.x} ${v[0].x} ${h.x} ${log}\n`; log = "";
						}
					}
					return s + log;
				}
				run()
			)JAI", "run");
		});

		// the body of the operator, not a later operand, moves, replaces or removes what its operands are
		test("an_operator_changes_the_container_its_operands_stand_in", [this]() {
			agree(R"JAI(
				array<V> GV; int how = 0; map<int, V> GM;
				void reshape() {
					if (how == 1) { GV.push(V(9.0)); GM[5] = V(9.0); } if (how == 2) { GV.clear(); GM.clear(); } if (how == 3) { GV.erase(0); GM.erase(0); } if (how == 4) { GV.insert(0, V(8.0)); } if (how == 5) { GV[0] = V(50.0); GV[1] = V(60.0); GM[0] = V(50.0); GM[1] = V(60.0); }
					if (how == 6) { GV = [V(70.0)]; GM = {0: V(70.0)}; } if (how == 7) { throw "no"; }
				}
				class V {
					float x = 0.0; V(float a) { x = a; }
					V& operator+=(const V& o) { x += 1.0; reshape(); x += o.x; return this; } void operator-=(const V& o) { x -= 1.0; reshape(); x -= o.x; } V& add(const V& o) { x += 1.0; reshape(); x += o.x; return this; }
					V operator+(const V& o) { reshape(); return V(x * 100.0 + o.x); } bool operator==(const V& o) { reshape(); return x < o.x; } float operator*(const V& o) { reshape(); return x * o.x; }
				}
				void fill() { GV = [V(1.0), V(2.0), V(3.0)]; GM = {0: V(1.0), 1: V(2.0)}; }
				string shown() { string s = ""; for (V& v : GV) { s += `${v.x},`; } s += "/"; for (auto [k, v] : GM) { s += `${k}:${v.x},`; } return s; }
				string tried(function f, int at, const V& d) { string s = ""; for (int i = 0; i < 3; ++i) { fill(); how = i == 1 ? at : 0; try { s += `${f(d)} `; } catch (e) { s += `!${e} `; } how = 0; s += shown() + " "; } return s; }
				string run() {
					string s = "";
					for (int at = 0; at < 8; ++at) {
						s += tried([](const V& d) { GV[0] += d; return GV.size(); }, at, V(0.5)) + tried([](const V& d) { GV[0] -= GV[1]; return GV.size(); }, at, V(0.5)) + tried([](const V& d) { GV[0].add(GV[1]); return GV.size(); }, at, V(0.5));
						s += tried([](const V& d) { V r = d + GV[1]; return r.x; }, at, V(0.5)) + tried([](const V& d) { V r = GV[1] + GV[0]; return r.x; }, at, V(0.5)) + tried([](const V& d) { return d == GV[0]; }, at, V(0.5)) + tried([](const V& d) { return d * GV[1]; }, at, V(0.5));
						s += tried([](const V& d) { V r = GM[1] + d; return r.x; }, at, V(0.5)) + tried([](const V& d) { GM[0] += d; return GM.size(); }, at, V(0.5)) + tried([](const V& d) { return d == GM[0]; }, at, V(0.5)) + tried([](const V& d) { GM[0].add(GM[1]); return GM.size(); }, at, V(0.5)) + "\n";
					}
					return s;
				}
				run()
			)JAI", "run");
			for (const bool whole : { true, false }) {   // a field of a program variable's object, and of a T& parameter's
				agree(R"JAI(
				int how = 0; function change = []() {};
				class V {
					float x = 0.0; V(float a) { x = a; }
					V& operator+=(const V& o) { x += 1.0; change(); x += o.x; return this; } void operator-=(const V& o) { x -= 1.0; change(); x -= o.x; } V& add(const V& o) { x += 1.0; change(); x += o.x; return this; }
					V operator+(const V& o) { change(); return V(x * 100.0 + o.x); } bool operator==(const V& o) { change(); return x < o.x; }
				}
				class Bag { V at = V(4.0); array<V> list; map<int, V> named; }
				Bag BAG;
				void fill() { BAG.at = V(4.0); BAG.list = [V(1.0), V(2.0), V(3.0)]; BAG.named = {0: V(1.0), 1: V(2.0)}; }
				string shown() { string s = `${BAG.at.x} `; for (V& v : BAG.list) { s += `${v.x},`; } s += "/"; for (auto [k, v] : BAG.named) { s += `${k}:${v.x},`; } return s; }
				change = []() {
					if (how == 1) { BAG.list.push(V(9.0)); BAG.named[5] = V(9.0); } if (how == 2) { BAG.list.clear(); BAG.named.clear(); } if (how == 3) { BAG.list.erase(0); BAG.named.erase(0); } if (how == 4) { BAG.list.insert(0, V(8.0)); }
					if (how == 5) { BAG.list[0] = V(50.0); BAG.list[1] = V(60.0); BAG.named[0] = V(50.0); BAG.named[1] = V(60.0); BAG.at = V(55.0); } if (how == 6) { BAG.list = [V(70.0)]; BAG.named = {0: V(70.0)}; } if (how == 7) { throw "no"; } if (how == 8) { Bag fresh; BAG = fresh; }
				};
				string tried(function f, int at, const V& d) { string s = ""; for (int i = 0; i < 3; ++i) { fill(); how = i == 1 ? at : 0; try { s += `${f(BAG, d)} `; } catch (e) { s += `!${e} `; } how = 0; s += shown() + " "; } return s + "\n"; }
				string run(bool whole) {
					string s = ""; const V d = V(0.5);
					for (int at = 0; at < 9; ++at) {
						if (whole) {
							s += tried([](Bag& b, const V& d) { BAG.list[0] += d; return 1; }, at, d) + tried([](Bag& b, const V& d) { BAG.list[1] -= BAG.list[0]; return 1; }, at, d) + tried([](Bag& b, const V& d) { BAG.named[0] += d; return 1; }, at, d) + tried([](Bag& b, const V& d) { BAG.at += BAG.list[1]; return 1; }, at, d) + tried([](Bag& b, const V& d) { BAG.list[0] += BAG.at; return 1; }, at, d);
							s += tried([](Bag& b, const V& d) { return d == BAG.at; }, at, d) + tried([](Bag& b, const V& d) { BAG.list[0].add(BAG.list[1]); return 1; }, at, d) + tried([](Bag& b, const V& d) { return (BAG.list[0] + BAG.named[1]).x; }, at, d) + tried([](Bag& b, const V& d) { BAG.named[1] += BAG.named[0]; return 1; }, at, d) + tried([](Bag& b, const V& d) { return BAG.list[0] == V(1.5); }, at, d);
						} else {
							s += tried([](Bag& b, const V& d) { b.list[0] += d; return 1; }, at, d) + tried([](Bag& b, const V& d) { b.list[1] -= b.list[0]; return 1; }, at, d) + tried([](Bag& b, const V& d) { b.named[0] += d; return 1; }, at, d) + tried([](Bag& b, const V& d) { b.at += b.list[1]; return 1; }, at, d) + tried([](Bag& b, const V& d) { b.list[0] += b.at; return 1; }, at, d);
							s += tried([](Bag& b, const V& d) { return d == b.at; }, at, d) + tried([](Bag& b, const V& d) { b.list[0].add(b.list[1]); return 1; }, at, d) + tried([](Bag& b, const V& d) { return (b.list[0] + b.named[1]).x; }, at, d) + tried([](Bag& b, const V& d) { b.named[1] += b.named[0]; return 1; }, at, d) + tried([](Bag& b, const V& d) { return b.list[0] == V(1.5); }, at, d);
						}
					}
					return s;
				}
				)JAI" + std::string(whole ? "run(true)" : "run(false)"), "run");
			}
			// its own words write the elements, itself through its parameter among them
			agree(R"JAI(
				array<V> GV; map<int, V> GM;
				class V {
					float x = 0.0; V(float a) { x = a; }
					V& operator+=(const V& o) { GV[0] = V(20.0); x += o.x; GV[1] = V(30.0); x += o.x; return this; } V& add(const V& o) { GV[0] = V(20.0); x += o.x; GV[1] = V(30.0); x += o.x; return this; }
					V& operator*=(const V& o) { x += o.x; if (x > 9.0) { return this; } x += o.x; return this; }
					bool operator==(const V& o) { GV[1] = V(33.0); return x < o.x; } bool operator<(const V& o) { x += 1.0; return x < o.x + 1.0; } V operator+(const V& o) { return V(x * 100.0 + o.x); } float operator*(const V& o) { GV[0] = V(3.0); return x * o.x; }
				}
				void fill() { GV = [V(1.0), V(2.0), V(3.0)]; GM = {0: V(1.0), 1: V(2.0)}; }
				string run(const V& d) {
					string s = "";
					for (int i = 0; i < 8; ++i) {
						fill(); GV[i % 2] += GV[1]; s += `${GV} `; GV[0].add(GV[i % 2]); s += `${GV} `; V t = V(4.0); t += t; s += `${t} `; t += GV[0]; s += `${t} `; t *= t; s += `${t} `; t *= GV[i % 3]; s += `${t} `; GV[i % 3] *= GV[i % 3]; s += `${GV} `; fill();
						s += `${GV[1] == GV[1]} ${d == GV[1]} ${GV[1] < GV[1]} ${d < GV[1]} ${GV[0] + GV[0]} ${GV[0] + GV[1] + GV[2]} ${GV[0] * GV[0]} ${d * GV[0]} ${GV} `; fill();
						GM[i % 2] += GM[1]; GM[0] *= GM[0]; s += `${GM[0] + GM[1]} ${GM[1] == GM[1]} ${d == GM[1]} ${GM} ${GV}\n`;
					}
					return s;
				}
				run(V(0.5))
			)JAI", "run");
			for (const std::string change : { "GV.push(V(9.0));", "GV.insert(0, V(8.0));", "GV[0].x = 80.0; GV[1].x = 81.0;", "GV.erase(0);" }) {
				agree("array<V> GV; int turn = 0;\nclass V { float x = 0.0; V(float a) { x = a; } V& operator+=(const V& o) { x += 1.0; if (turn == 2) { " + change + " } x += o.x; return this; }\n"
				      "	V operator+(const V& o) { if (turn == 2) { " + change + " } return V(x * 100.0 + o.x); } bool operator==(const V& o) { if (turn == 2) { " + change + " } return x < o.x; } }\n" + R"JAI(
				string run(const V& d) {
					string s = ""; V t = V(0.25);
					for (int i = 0; i < 24; ++i) {
						GV = [V(1.0), V(2.0), V(3.0)]; turn = i % 4;
						if (i < 4) { GV[0] += GV[1]; } else if (i < 8) { GV[1] += GV[1]; } else if (i < 12) { t += GV[1]; } else if (i < 16) { V r = GV[0] + GV[1] + d; t += r; } else if (i < 20) { if (GV[0] == GV[1]) { t += d; } } else { if (d == GV[1]) { t += d; } }
						turn = 0; s += `${t.x} ${GV}\n`;
					}
					return s;
				}
				run(V(0.5))
			)JAI", "run");
			}
		});

		test("an_operator_of_a_derived_a_nested_and_a_generic_class_answers_in_place", [this]() {
			agree(R"JAI(
				class V {
					float x = 0.0; V(float a) { x = a; }
					V& operator+=(const V& o) { x += o.x; return this; } V& add(const V& o) { x += o.x; return this; } V operator+(const V& o) { return V(x * 10.0 + o.x); } bool operator==(const V& o) { return x == o.x; }
					V& most(V& o) { if (o.x > x) { return o; } return this; } V& less(const V& o) { if (o.x < x) { x = o.x; return this; } x -= 1.0; return this; }
				}
				class Over : V { Over(float a) : super(a) {} V& operator+=(const V& o) override { x -= o.x; return this; } V operator+(const V& o) override { return V(x - o.x); } bool operator==(const V& o) override { return true; } }
				class Wide : V { float extra = 5.0; Wide(float a) : super(a) {} V& base(const V& o) { x += o.x; return this; } Wide& own(const V& o) { extra += o.x; return this; } }
				namespace deep { class N { float x = 1.0; N(float a) { x = a; } N& operator+=(const N& o) { x += o.x; return this; } class In { float x = 1.0; In& operator+=(const In& o) { x += o.x; return this; } } } }
				class G<T> { T x; G(T a) { x = a; } G<T>& operator+=(const G<T>& o) { x += o.x; return this; } }
				string run(array<V>& vs, V& b, Wide w, const V& d) {
					string s = ""; V o = Over(7.0); deep::N n = deep::N(2.0); deep::N::In in = deep::N::In(); G<float> gf = G<float>(1.5); G<int> gi = G<int>(2);
					for (int i = 0; i < 9; ++i) {
						vs[i % 3] += d; b += vs[i % 3]; o += vs[i % 3]; vs[i % 3].add(vs[1]); w += d; w.base(d); w.own(vs[i % 3]); w.add(w); n += n; in += in; gf += gf; gi += gi;
						vs[0].most(vs[1]); vs[1].most(b); b.less(vs[i % 3]); V& m = vs[2].most(vs[0]); m += d;
						V p = d + vs[i % 3]; V q = vs[i % 3] + vs[(i + 1) % 3]; V r = vs[0] + vs[1] + vs[2];
						s += `${vs} ${b} ${o} ${w} ${n.x} ${in.x} ${gf.x} ${gi.x} ${p} ${q} ${r} ${d == vs[i % 3]} ${vs[i % 3] == d} ${w == vs[2]}\n`;
					}
					return s;
				}
				array<V> VS = [V(1.0), Over(2.0), Wide(3.0)]; V VB = Wide(4.0); run(VS, VB, Wide(6.0), V(0.5))
			)JAI", "run");
		});

		test("an_operator_that_throws_leaves_its_operands_as_its_call_does", [this]() {
			const std::string raises = R"JAI(
				class V { float x = 0.0; V(float a) { x = a; } V& operator+=(const V& o) { x += 1.0; if (o.x > 3.0) { throw "over"; } x += o.x; return this; } bool operator==(const V& o) { if (o.x > 3.0) { throw "same"; } return x == o.x; } V operator+(const V& o) { if (o.x > 3.0) { throw "sum"; } return V(x + o.x); } }
				array<V> GS = [V(1.0), V(2.0), V(3.5)];
				string run(array<V>& vs, V t) {
					string s = "";
					for (int i = 0; i < 6; ++i) { try { t += vs[i % 3]; } catch (e) { s += `${e} `; } try { if (t == vs[i % 3]) { s += "= "; } } catch (e) { s += `${e} `; } try { V r = t + vs[i % 3]; s += `${r.x} `; } catch (e) { s += `${e} `; } try { vs[2] += vs[i % 3]; } catch (e) { s += `${e} `; } s += `${t.x} ${vs}\n`; }
					return s;
				}
				void last(array<V>& vs, V t) { for (int i = 0; i < 3; ++i) { t += vs[i]; } }
			)JAI";
			agree(raises + "run(GS, V(0.0))", "run");
			agree(raises + "last(GS, V(0.0))", "last");   // the error and its trace
		});

		test("an_operators_class_is_reloaded_between_two_turns", [this]() {
			agree(R"JAI(
				class V { float x = 0.0; V(float a) { x = a; } V& operator+=(const V& o) { x += o.x; return this; } V& add(const V& o) { x += o.x; return this; } V operator+(const V& o) { return V(x + o.x); } bool operator==(const V& o) { return x < o.x; } }
				V G = V(1.0); array<V> GS = [V(1.0), V(2.0)];
				string run(array<V>& vs, V t, const V& d) {
					string s = ""; V& r = vs[0]; auto u = V(3.0);
					for (int i = 0; i < 12; ++i) {
						t += d; r += vs[1]; vs[i % 2] += d; u += t; G += d; t.add(vs[0]); V c = d + vs[i % 2] + t;
						s += `${t.x} ${vs[0].x} ${vs[1].x} ${u.x} ${G.x} ${c.x} ${d == vs[1]}\n`;
						if (i == 3) { reload("class V { float x = 0.0; V(float a) { x = a; } V& operator+=(const V& o) { x += o.x * 2.0; return this; } V& add(const V& o) { x += o.x * 2.0; return this; } V operator+(const V& o) { return V(x + o.x + 100.0); } bool operator==(const V& o) { return x > o.x; } }"); }
						if (i == 7) { reload("class V { float pad = 0.25; float x = 0.0; V(float a) { x = a; } V& operator+=(const V& o) { x += o.x + pad; return this; } V& add(const V& o) { x += o.x + pad; return this; } V operator+(const V& o) { return V(o.x); } bool operator==(const V& o) { return x < o.x; } }"); }
					}
					return s;
				}
				run(GS, V(0.5), V(0.25))
			)JAI", "run");
		});

		test("a_parallel_body_runs_the_operators_of_its_elements", [this]() {
			const run_result r = agree(R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } V operator+(const V& o) { return V(x + o.x, y + o.y); } V& operator+=(const V& o) { x += o.x; y += o.y; return this; } V& add(const V& o) { x += o.x; y += o.y; return this; } bool operator==(const V& o) { return x == o.x; } }
				class P { V at; V by; array<V> held; int same = 0; }
				array<P> fill(int n) { array<P> ps; for (int i = 0; i < n; ++i) { P p; p.at = V(i, 1.0); p.by = V(0.5, i % 3); p.held = [V(i, 2.0), V(i % 5, 3.0)]; ps.push(p); } return ps; }
				void step(P& p, const V& d) { V t; for (int k = 0; k < 8; ++k) { V a = d + p.held[k & 1]; V b = p.held[0] + p.held[1] + p.at; t += a; t += p.held[k & 1]; p.at += p.by; p.held[k & 1] += b; p.held[0].add(p.held[1]); p.at.add(t); if (p.at == p.held[0]) { p.same += 1; } if (d == p.held[1]) { p.same += 1; } } p.by += t; }
				string sum(array<P>& ps) { float s = 0.0; int same = 0; for (P& p : ps) { s = s * 0.5 + p.at.x + p.at.y + p.by.x + p.held[0].x + p.held[1].y; same += p.same; } return `${s} ${same}`; }
				string par(int n) { array<P> ps = fill(n); const V d = V(0.25, 0.5); parallel_for (P& p : ps) { step(p, d); } return sum(ps); }
				string serial(int n) { array<P> ps = fill(n); const V d = V(0.25, 0.5); for (P& p : ps) { step(p, d); } return sum(ps); }
				par(300) + (par(300) == serial(300) ? " same" : " differs")
			)JAI", "step");
			check_true(r.text.ends_with(" same"), r.text);
		});

		// -v, +v and ~v are calls of the class's operator that takes no argument, in the call's place, wherever v lives and whatever takes the result
		test("a_unary_operator_is_a_call_of_the_classs_own_wherever_its_operand_lives", [this]() {
			const std::string kinds = R"JAI(
				class V {
					float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; }
					V operator-() { return V(-x, -y); } V operator+() { return V(x + 1.0, y); } V operator~() { return V(y, x); }
					V operator-(const V& o) { return V(x - o.x, y - o.y); } V operator+(const V& o) { return V(x + o.x, y + o.y); } bool operator==(const V& o) { return x == o.x && y == o.y; } V& add(const V& o) { x += o.x; return this; }
				}
				class B { V at = V(1.0, 2.0); array<V> held = [V(1.0, 1.0), V(2.0, 2.0)]; }
				V G = V(1.0, 2.0); array<V> GS = [V(3.0, 4.0), V(5.0, 6.0)]; map<int, V> GM = {0: V(7.0, 8.0), 1: V(9.0, 1.0)}; B GB = B();
				V make() { return V(1.0, 2.0); } V& pick(V& o) { return o; } float take(const V& o) { return o.x; }
			)JAI";
			const auto calls = [&](const std::string& turn, const std::string& op, size_t made) {
				const run_result r = agree(kinds + "string run(array<V>& v, map<int, V>& m, B& b, const V& a, V t) { auto u = V(2.0, 1.0); auto& r = GS[1]; V& e = GS[0]; float s = 0.0;\n"
				                                   "	for (int i = 0; i < 40; ++i) { " + turn + " } return `${s} ${t} ${u} ${v} ${m} ${b} ${G}`; }\nrun(GS, GM, GB, V(0.5, 0.25), V(0.5, 0.75))", "run");
				size_t sites = 0;
				for (size_t at = r.source.find("CLASS_OP argc=0"); at != std::string::npos; at = r.source.find("CLASS_OP argc=0", at + 1)) { ++sites; }
				check_eq(made, sites, turn + " calls the operator: " + r.source);
				check_true(r.source.find("UNARY") == std::string::npos, turn + " leaves none to the general operation: " + r.source);
				check_true(r.registers.find("= " + op + "(") != std::string::npos, turn + " has the call behind it: " + r.registers);
				check_true(turn_of(r.registers).find(" CALL_") == std::string::npos, turn + " makes no call: " + r.registers);
				check_true(r.exits < 10, turn + " is left to the call " + std::to_string(r.exits) + " times: " + r.registers);
			};
			for (const std::string operand : { "a", "t", "u", "r", "e", "v[0]", "v[i & 1]", "b.at", "b.held[i & 1]", "m[i & 1]", "G", "GS[i & 1]", "GB.at", "make()", "V(1.0, 2.0)", "pick(t)", "(a + t)", "(i & 1 ? t : u)" }) {
				for (const std::string op : { "-", "+", "~" }) { calls("V c = " + op + operand + "; s = s * 0.5 + c.x;", op, 1); }
			}
			for (const std::string turn : { "t = -a;", "v[i & 1] = -t;", "b.at = -b.at;", "m[1] = -a;", "s += (-a).x;", "s += take(-t);", "V c = -a + t; s += c.x;", "V c = t - -a; s += c.x;", "t.add(-a);", "(-t).add(a);", "if (-t == a) { s += 1.0; }", "if (a == -t) { s += 1.0; }" }) { calls(turn, "-", 1); }
			calls("V c = -(-a); s += c.x;", "-", 2);
			calls("if (-t == -a) { s += 1.0; }", "-", 2);
		});

		test("a_unary_operators_operand_and_result_live_as_its_calls_do", [this]() {
			for (const char* const gives : { "Loud operator-() { log += `-${id} `; return Loud(id * 100); }", "Loud& operator-() { x += 1.0; return this; }", "Loud operator-() { return this; }", "int operator-() { return -id; }",
			                                 "string operator-() { return `s${id}`; }", "shared_ptr<Loud> operator-() { return make_shared<Loud>(id * 100); }", "Loud operator-() { if (id > 60) { throw `t${id} `; } id += 1; return Loud(id); }" }) {
				agree(std::string(R"JAI(
					string log = "";
					class Loud { int id = 0; float x = 0.0; Loud(int i) { id = i; x = i; } Loud(const Loud& o) { id = o.id + 1000; x = o.x; log += `c${o.id} `; } ~Loud() { log += `~${id} `; } )JAI") + gives + R"JAI( }
					Loud made(int i) { log += `m${i} `; return Loud(i); }
					string run() {
						string s = "";
						{
							Loud t = Loud(1); array<Loud> v = [Loud(2), Loud(3)]; map<string, Loud> m = {"a": Loud(5)}; shared_ptr<Loud> h = make_shared<Loud>(4);
							for (int i = 0; i < 4; ++i) {
								try {
									auto a = -t; log += "a "; auto b = -v[i % 2]; log += "b "; auto c = -m["a"]; log += "c "; auto d = -made(10 + i); log += "d "; -made(20 + i); log += "e "; -t; -v[0]; log += "f "; var e = -t; log += "g ";
									auto g = -h; log += `h${h.use_count()} `; -h; log += `i${h.use_count()} `; { auto k = -h; log += `k${h.use_count()} `; } auto l = -Loud(60 + i); log += "l ";
								} catch (e) { log += `!${e}`; }
								s += `${t.x} ${v[0].x} ${m["a"].x} ${h.x} ${log}\n`; log = "";
							}
						}
						return s + log;
					}
					run()
				)JAI", "run");
			}
		});

		test("a_unary_operator_changes_what_its_operand_stands_in", [this]() {
			agree(R"JAI(
				int how = 0;
				class V { float x = 0.0; V(float a) { x = a; } V operator-() { x += 1.0; reshape(); return V(x * 100.0); } V& operator~() { x += 1.0; reshape(); return this; } }
				class H { V at = V(1.0); }
				array<V> GV; map<int, V> GM; H GH = H(); V G = V(3.0);
				void reshape() {
					if (how == 1) { GV.push(V(9.0)); GM[5] = V(9.0); } if (how == 2) { GV.clear(); GM.clear(); } if (how == 3) { GV.erase(0); GM.erase(0); } if (how == 4) { GV.insert(0, V(8.0)); }
					if (how == 5) { GV[0] = V(50.0); GM[0] = V(50.0); GH.at = V(50.0); G = V(50.0); } if (how == 6) { GV = [V(70.0)]; GM = {0: V(70.0)}; GH = H(); } if (how == 7) { throw "no"; }
				}
				string run(array<V>& vs, V& r) {
					string s = "";
					for (int i = 0; i < 32; ++i) {
						how = i % 8; GV = [V(1.0), V(2.0)]; GM = {0: V(3.0), 1: V(4.0)};
						try { V a = -vs[0]; s += `${a.x} `; } catch (e) { s += `${e} `; } GV = [V(1.0), V(2.0)]; try { V b = ~GV[i % 2]; s += `${b.x} `; } catch (e) { s += `${e} `; } try { V c = -GM[0]; s += `${c.x} `; } catch (e) { s += `${e} `; }
						try { V d = ~GH.at; s += `${d.x} `; } catch (e) { s += `${e} `; } try { V f = -G; s += `${f.x} `; } catch (e) { s += `${e} `; } try { V g = -r; s += `${g.x} `; } catch (e) { s += `${e} `; }
						s += `${vs} ${GM} ${GH.at.x} ${G.x}\n`;
					}
					return s;
				}
				run(GV, G)
			)JAI", "run");
		});

		// a derived class's own, one hidden behind a default, a private one, a class with none, a handle to nothing and a var: what answers or raises is the general operation's
		test("a_unary_operator_answers_for_the_object_it_finds", [this]() {
			agree(R"JAI(
				class V { int n = 0; V(int a) { n = a; } V operator-() { return V(-n); } V operator~() { return V(n + 1); } int minus() { return -n; } }
				class D : V { D(int a) : super(a) {} V operator-() override { return V(n * 10); } }
				class E : V { E(int a) : super(a) {} V operator-(int k = 3) override { return V(n * k); } }
				class F : V { F(int a) : super(a) {} V operator-(const V& o) override { return V(n - o.n); } }
				class P { int n = 1; private: P operator-() { P r; r.n = n + 1; return r; } public: int seen() { P q = -this; return q.n; } }
				class None { int n = 0; }
				namespace deep { class N { int n = 2; N operator-() { N r; r.n = -n; return r; } } }
				class G<T> { T n; G(T a) { n = a; } G<T> operator-() { return G<T>(-n); } }
				class Own { V at = V(4); V operator-() { return -at; } V twice() { return -(-this); } }
				string said(function f) { try { return `${f()} `; } catch (e) { return `${e} `; } }
				string run(array<V>& vs, V& b, shared_ptr<V> h, shared_ptr<V> none, var d) {
					string s = ""; deep::N n = deep::N(); G<int> g = G<int>(5); Own o = Own(); P p = P();
					for (int i = 0; i < 12; ++i) {
						V& v = vs[i % 4]; if (i == 5) { d = 7; } if (i == 6) { d = "t"; } if (i == 7) { d = None(); } if (i == 8) { d = D(8); }
						s += said([&]() { V r = -v; return r.n; }) + said([&]() { V r = ~v; return r.n; }) + said([&]() { V r = -b; return r.n; }) + said([&]() { V r = -h; return r.n; }) + said([&]() { V r = -none; return r.n; }) + said([&]() { var r = -d; return i < 5 || i > 7 ? r.n : r; });
						try { V r = -vs[(i + 1) % 4]; s += `${r.n} `; } catch (e) { s += `${e} `; } try { V r = -h; s += `${r.n} ${h.use_count()} `; } catch (e) { s += `${e} `; } try { V r = -none; s += `${r.n} `; } catch (e) { s += `${e} `; } try { var r = -d; s += "ok "; } catch (e) { s += `${e} `; }
						deep::N nn = -n; G<int> gg = -g; V oo = -o; V tt = o.twice(); s += `${nn.n} ${gg.n} ${oo.n} ${tt.n} ${p.seen()}\n`;
					}
					return s;
				}
				array<V> VS = [V(1), D(2), E(3), F(4)]; V VB = D(5); run(VS, VB, make_shared<D>(6), null, V(9))
			)JAI", "run");
			agree("class V { int n = 1; V operator-() { if (n > 3) { throw \"over\"; } V r; r.n = n + 1; return r; } }\nint run(V v) { for (int i = 0; i < 6; ++i) { v = -v; } return v.n; }\nrun(V())", "run");   // the error and its trace
		});

		test("a_unary_operators_class_is_reloaded_between_two_turns", [this]() {
			agree(R"JAI(
				class V { float x = 0.0; V(float a) { x = a; } V operator-() { return V(x + 1.0); } V operator~() { return V(x * 2.0); } }
				V G = V(1.0); array<V> GS = [V(1.0), V(2.0)];
				string run(array<V>& vs, V t, const V& d) {
					string s = "";
					for (int i = 0; i < 16; ++i) {
						try { V a = -t; V b = -vs[i % 2]; V c = ~d; V e = -G; s += `${a.x} ${b.x} ${c.x} ${e.x}\n`; } catch (e) { s += `${e}\n`; }
						if (i == 3) { reload("class V { float x = 0.0; V(float a) { x = a; } V operator-() { return V(x + 100.0); } V operator~() { return V(x * 3.0); } }"); }
						if (i == 7) { reload("class V { float pad = 0.25; float x = 0.0; V(float a) { x = a; } V operator~() { return V(x + pad); } }"); }
						if (i == 11) { reload("class V { float x = 0.0; V(float a) { x = a; } V operator-(int k = 2) { return V(x * k); } V operator~() { return V(x); } }"); }
					}
					return s;
				}
				run(GS, V(0.5), V(0.25))
			)JAI", "run");
		});

		test("a_parallel_body_runs_the_unary_operators_of_its_elements", [this]() {
			const run_result r = agree(R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } V operator-() { return V(-x, -y); } V operator~() { return V(y, x); } V operator+(const V& o) { return V(x + o.x, y + o.y); } }
				class P { V at; V by; array<V> held; }
				array<P> fill(int n) { array<P> ps; for (int i = 0; i < n; ++i) { P p; p.at = V(i, 1.0); p.by = V(0.5, i % 3); p.held = [V(i, 2.0), V(i % 5, 3.0)]; ps.push(p); } return ps; }
				void step(P& p, const V& d) { for (int k = 0; k < 8; ++k) { V a = -d; V b = ~p.held[k & 1]; p.at = -p.at + a + b; p.held[k & 1] = -(~p.by); p.by = ~(p.by + d); } }
				string sum(array<P>& ps) { float s = 0.0; for (P& p : ps) { s = s * 0.5 + p.at.x + p.at.y + p.by.x + p.held[0].x + p.held[1].y; } return `${s}`; }
				string par(int n) { array<P> ps = fill(n); const V d = V(0.25, 0.5); parallel_for (P& p : ps) { step(p, d); V e = -p.at; p.at = -e; } return sum(ps); }
				string serial(int n) { array<P> ps = fill(n); const V d = V(0.25, 0.5); for (P& p : ps) { step(p, d); } return sum(ps); }
				par(300) + (par(300) == serial(300) ? " same" : " differs")
			)JAI", "step");
			check_true(r.text.ends_with(" same"), r.text);
			// one that may not run there is refused on every turn
			agree(R"JAI(
				int hits = 0;
				class V { int n = 0; V() {} V(int k) { n = k; } V operator-() { return V(-n); } }
				class D : V { D(int k) { n = k; } V operator-() override { hits += 1; return V(n * 100); } }
				class Cell { V at; string t = ""; }
				void one(Cell& e) { for (int k = 0; k < 6; ++k) { try { V r = -e.at; e.t += `${r.n} `; } catch (z) { e.t += `${z} `; } } }
				string run() {
					array<Cell> cells; for (int i = 0; i < 6; ++i) { Cell c; c.at = V(i); if (i % 2 == 1) { c.at = D(i); } cells.push(c); } string s = "";
					parallel_for (auto& e : cells) { one(e); }
					for (auto& e : cells) { s += `${e.t}${hits}\n`; e.t = ""; one(e); s += e.t + "\n"; }
					return s;
				}
				run()
			)JAI", "one");
		});

		test("a_copy_written_as_a_construction_is_its_classes_copy_wherever_its_source_lives", [this]() {
			for (const std::string kind : {
				"class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }",
				"class V { float x = 0.0; V() {} V(float a) { x = a; } }",
				"class V { float x = 0.0; V() {} V(var a) { x = 100.0; } }",
				"class V { float x = 0.0; float y = 2.0; }",
				"class V { float x = 0.0; }",
				"class V { var x = 0.0; }",
				"class I { int n = 1; } class V { float x = 0.0; string s = \"t\"; array<int> a = [1, 2]; map<string, int> m = {\"k\": 1}; I i; shared_ptr<I> h; V() {} }",
				"class A { float z = 1.0; } class V : A { float x = 0.0; V() {} }",
				"class V { float x = 0.0; V() {} V(const V& o) { x = o.x + 0.25; ran += 1; } }",
				"class V { float x = 0.0; V() {} V(const V& o, int k = 0) { x = o.x + 0.25; ran += 1; } }",
				"class V { float x = 0.0; V() {} ~V() { ran += 1; } }",
				"class I { int n = 0; I() {} I(const I& o) { n = o.n + 1; ran += 1; } } class V { float x = 0.0; I i; V() {} }",
				"class V { float x = 0.0; function<float()> f; V() {} }",
			}) {
				agree("int ran = 0; " + kind + R"JAI(
					V one(float f) { V v; v.x = f; return v; }
					class H { V at; H(const V& a) : at(a) {} } class B { V at = one(3.0); }
					string run(array<V>& vs, B& b, map<string, V>& m, const V& d, V loc, shared_ptr<B> hb) {
						V& rl = vs[0]; string r = "";
						for (int i = 0; i < 40; ++i) {
							loc.x += 0.5;
							V c = V(loc); V e(vs[i % 2]); V f = V(b.at); V g(rl); V h = V(m["a"]); V k(hb.at); V l = V(d); V n = V(V(loc)); V q = V(one(i * 1.0)); H o(loc);
							auto p = make_shared<V>(loc); auto s = make_shared<V>(vs[1]); V(loc); vs.push(V(loc)); vs.pop();
							c.x += 1.0; e.x += 2.0; f.x += 3.0; g.x += 4.0; h.x += 5.0; k.x += 6.0; l.x += 7.0; n.x += 8.0; q.x += 9.0; o.at.x += 10.0; p.x += 11.0; s.x += 12.0;
							if (i % 13 == 0) { r += `${c.x} ${e.x} ${f.x} ${g.x} ${h.x} ${k.x} ${l.x} ${n.x} ${q.x} ${o.at.x} ${p.x} ${s.x} | ${loc.x} ${vs[0].x} ${vs[1].x} ${b.at.x} ${m["a"].x} ${hb.at.x} ${d.x}\n`; }
						}
						return r + `${ran}`;
					}
					array<V> GV = [one(1.0), one(2.0)]; B GB; map<string, V> GM = {"a": one(4.0)};
					run(GV, GB, GM, one(5.0), one(6.0), make_shared<B>())
				)JAI", "run");
			}
		});

		test("a_construction_from_an_object_of_its_own_class_is_made_at_its_site", [this]() {
			for (const std::string declared : { "V(float a, float b) { x = a; y = b; }", "V(const V& o) { x = o.x; y = o.y; }", "" }) {
				for (const std::string turn : { "V c = V(a);", "V c(a);", "H h(a);", "auto p = make_shared<V>(a);", "V c = V(v[i & 1]);", "V c = V(k.at);", "V c = V(m[\"a\"]);", "V c = V(r);", "V(a);" }) {
					auto e = make_default_engine();
					jai::stdlib::register_all(*e);
					e->execute("class V { float x = 1.0; float y = 2.0; " + (declared.empty() ? declared : "V() {} " + declared) + " } class H { V at; H(const V& o) : at(o) {} } class K { V at; } K GK;\n"
					           "void run(int n, V a, K& k) { array<V> v = [a, a]; map<string, V> m = {\"a\": a}; V& r = k.at; for (int i = 0; i < n; ++i) { " + turn + " } } run(100, V(), GK);");
					const auto before = jai::detail::engine_access::cells_counters(*e).general_named_calls;
					e->execute("run(400, V(), GK);");
					const auto general = jai::detail::engine_access::cells_counters(*e).general_named_calls - before;
					check_true(general < 20, turn + " of a class with [" + declared + "]: " + std::to_string(general) + " of 400 the general way");
				}
			}
		});

		test("a_site_that_copies_its_class_asks_each_argument_what_it_is", [this]() {
			for (const std::string program : {
				R"JAI(class V { float x = 1.0; V() {} int kind() { return 1; } } class D : V { float z = 2.0; D() {} int kind() override { return 2; } }
					string run(array<V>& vs) { string r = ""; for (int i = 0; i < 12; ++i) { V c = V(vs[i % 2]); c.x += 1.0; r += `${c.kind()} ${c.x} ${vs[i % 2].x}|`; } return r; }
					array<V> GV; GV.push(V()); GV.push(D()); run(GV))JAI",
				R"JAI(class V { float x = 1.0; V() {} V(const D& d) { x = d.z * 10.0; } int kind() { return 1; } } class D : V { float z = 2.0; D() {} int kind() override { return 2; } }
					string run(array<V>& vs) { string r = ""; for (int i = 0; i < 12; ++i) { V c = V(vs[i % 2]); c.x += 1.0; r += `${c.kind()} ${c.x} ${vs[i % 2].x}|`; } return r; }
					array<V> GV; GV.push(V()); GV.push(D()); run(GV))JAI",
				R"JAI(class V { float x = 1.0; V() {} V(float f) { x = f; } }
					string run(shared_ptr<V> h, V a) { string r = ""; for (int i = 0; i < 12; ++i) { V c = V(h); auto p = make_shared<V>(h); c.x += 1.0; p.x += 2.0; V e = V(a); r += `${c.x} ${p.x} ${h.x} ${e.x} ${h.use_count()} ${p.use_count()}|`; } return r; }
					run(make_shared<V>(5.0), V(7.0)))JAI",
				R"JAI(class V { float x = 1.0; V() {} V(shared_ptr<V> h) { x = h.x * 10.0; } }
					string run(shared_ptr<V> h, V a) { string r = ""; for (int i = 0; i < 12; ++i) { V c = V(h); V e = V(a); e.x += 1.0; r += `${c.x} ${h.x} ${e.x} ${a.x}|`; } return r; }
					run(make_shared<V>(), V()))JAI",
				R"JAI(class V { float x = 1.0; V() {} V(float f) { x = f; } }
					V of(var a) { return V(a); }
					string run(V a) { string r = ""; for (int i = 0; i < 24; ++i) { V c = i % 3 == 0 ? of(2.5) : of(a); c.x += 1.0; r += `${c.x} ${a.x}|`; } return r; }
					run(V(7.0)))JAI",
				R"JAI(class W { float y = 9.0; } class V { float x = 1.0; V() {} V(const W& w) { x = w.y; } }
					V of(var a) { return V(a); }
					string run(V a, W w) { string r = ""; for (int i = 0; i < 24; ++i) { V c = i % 3 == 0 ? of(w) : of(a); c.x += 1.0; r += `${c.x} ${a.x}|`; } return r; }
					run(V(), W()))JAI",
				R"JAI(nocopy class N { int n = 1; } class V { float x = 1.0; N f; V() {} V(var a) { x = 100.0; } }
					string run(V& a) { string r = ""; for (int i = 0; i < 6; ++i) { try { V c = V(a); r += `${c.x}|`; } catch (string e) { r += e; } catch (var e) { r += `E ${e}|`; } } return r; }
					V g; run(g))JAI",
				R"JAI(class I { int n = 1; } class V { shared_ptr<I> h; array<shared_ptr<I>> hs; V() {} V(int k) { h = make_shared<I>(); hs.push(h); } }
					string run(V a) { string r = ""; for (int i = 0; i < 8; ++i) { V c = V(a); auto p = make_shared<V>(a); r += `${a.h.use_count()} `; c.h.n += 1; c.hs.push(c.h); r += `${a.h.n} ${a.hs.size()} ${a.h.use_count()}|`; V(a); } return r + `${a.h.use_count()}`; }
					run(V(1)))JAI",
				R"JAI(int id = 0; string log = ""; class V { int n = 0; V() { n = ++id; log += `+${n} `; } ~V() { log += `-${n} `; } } class H { V at; H(const V& a) : at(a) { log += "h "; } }
					V make() { return V(); }
					void run(V a) { for (int i = 0; i < 6; ++i) { log += "[ "; V c = V(a); c.n = 100 + i; V e = V(make()); H h(a); h.at.n = 200 + i; auto p = make_shared<V>(a); p.n = 300 + i; V(a); a = V(e); log += "] "; } }
					run(V()); log)JAI",
				R"JAI(int id = 0; string log = ""; class V { int n = 0; V() { n = ++id; } V(const V& o) { n = ++id; log += `${o.n}>${n} `; } ~V() { log += `-${n} `; } } class H { V at; H(const V& a) : at(a) { log += "h "; } }
					V make() { return V(); }
					void run(V a, array<V>& vs, shared_ptr<V> s) { for (int i = 0; i < 6; ++i) { log += "[ "; V c = V(a); V d(a); V e = V(make()); H h(a); auto p = make_shared<V>(a); V(a); V f = V(vs[i % 2]); V g = V(s); log += "] "; } }
					array<V> GV; GV.push(V()); GV.push(V()); run(V(), GV, make_shared<V>()); log)JAI",
				R"JAI(class V { int n = 0; V() {} V(V& o) { o.n += 1; n = o.n * 10; } }
					string run(V a, array<V>& vs) { string r = ""; for (int i = 0; i < 8; ++i) { V c = V(a); V d = V(vs[i % 2]); r += `${c.n} ${a.n} ${d.n} ${vs[i % 2].n}|`; } return r; }
					array<V> GV; GV.push(V()); GV.push(V()); run(V(), GV))JAI",
				R"JAI(array<V> GV; class V { int n = 3; V() {} V(const V& o) { n = o.n; GV.clear(); n += o.n; } }
					int one() { V c = V(GV[0]); return c.n; }
					string run() { string r = ""; for (int i = 0; i < 6; ++i) { GV.push(V()); GV.push(V()); try { r += `${one()}|`; } catch (var e) { r += `${e}|`; } } return r; }
					run())JAI",
				R"JAI(class V { float x = 1.0; V() {} V twin() { V c = V(this); c.x += 1.0; return c; } shared_ptr<V> held() { return make_shared<V>(this); } }
					string run(V a, shared_ptr<V> h) { string r = ""; for (int i = 0; i < 12; ++i) { V c = a.twin(); V d = h.twin(); auto p = h.held(); p.x += 5.0; r += `${c.x} ${d.x} ${p.x} ${a.x} ${h.x} ${h.use_count()}|`; } return r; }
					run(V(), make_shared<V>()))JAI",
				R"JAI(class V { float x = 1.0; function<float()> f; V() { f = [this]() { return x; }; } }
					string run(V a) { string r = ""; for (int i = 0; i < 6; ++i) { V c = V(a); c.x += 1.0; auto p = make_shared<V>(a); p.x += 2.0; r += `${c.f()} ${p.f()} ${a.f()}|`; } return r; }
					run(V()))JAI",
				R"JAI(class V { float x = 1.0; V() {} }
					coroutine float each(V a) { for (int i = 0; i < 6; ++i) { V c = V(a); c.x += i; yield c.x; a.x += 1.0; } }
					string run() { string r = ""; auto c = each(V()); for (int i = 0; i < 6; ++i) { r += `${c.next()}|`; } return r; }
					run())JAI",
				R"JAI(class V { float x = 1.0; V() {} } class T { V at; array<T> kids; T() {} } T grow(int n) { T t; t.at.x = n; if (n > 0) { t.kids.push(grow(n - 1)); } return t; }
					string run(T a) { string r = ""; for (int i = 0; i < 6; ++i) { T c = T(a); c.kids[0].at.x += 1.0; r += `${c.kids[0].at.x} ${a.kids[0].at.x}|`; } return r; }
					run(grow(40)))JAI",
				R"JAI(namespace n { class V { float x = 1.0; V() {} V(float f) { x = f; } } } class V { float x = 50.0; V() {} V(const n::V& o) { x = o.x * 2.0; } } class G<T> { T x; G() {} G(T a) : x(a) {} }
					string run(n::V a, V b, G<int> g) { string r = ""; for (int i = 0; i < 8; ++i) { V c = V(a); n::V d = n::V(a); V e = V(b); G<int> h = G<int>(g); h.x += 1; d.x += 1.0; r += `${c.x} ${d.x} ${e.x} ${h.x} ${g.x}|`; } return r; }
					run(n::V(3.0), V(), G<int>(4)))JAI",
				R"JAI(int turn = 0; class V { float x = 1.0; V() {} } class H { V at; H(const V& a) : at(a) {} }
					string run(V a) { string r = ""; for (int i = 0; i < 30; ++i) { if (i == 10) { reload("class V { float x = 1.0; V() {} V(const V& o) { x = o.x + 100.0; } }"); } if (i == 20) { reload("class V { float x = 1.0; V() {} V(float f) { x = f; } }"); } V c = V(a); V d(a); H h(a); c.x += 1.0; r += `${c.x} ${d.x} ${h.at.x} ${a.x}|`; } return r; }
					run(V()))JAI",
				R"JAI(class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } } class H { V at; H(const V& a) : at(a) {} } class O { float x = 0.0; O() {} O(const O& o) { x = o.x + 1.0; } }
					class P { V at; O own; float s = 0.0; }
					void step(P& p, const V& d) { for (int i = 0; i < 20; ++i) { V c = V(p.at); V e(d); H h(c); O o = O(p.own); auto s = make_shared<V>(d); c.x += 1.0; h.at.y += c.x; s.x += 1.0; p.s = p.s * 0.5 + c.x + e.y + h.at.y + o.x + s.x; p.at.x += 0.25; } }
					float run(int n) { array<P> ps; for (int i = 0; i < n; ++i) { P p; p.at = V(i, 1.0); p.own.x = i; ps.push(p); } const V d = V(0.25, 0.5); parallel_for (P& p : ps) { step(p, d); } float s = 0.0; for (P& p : ps) { s = s * 0.5 + p.s; } return s; }
					float serial(int n) { array<P> ps; for (int i = 0; i < n; ++i) { P p; p.at = V(i, 1.0); p.own.x = i; ps.push(p); } const V d = V(0.25, 0.5); for (P& p : ps) { step(p, d); } float s = 0.0; for (P& p : ps) { s = s * 0.5 + p.s; } return s; }
					`${run(300)} ${run(300) == serial(300)}`)JAI",
			}) {
				agree(program, "run");
			}
		});
	}

private:
	// the words one turn of a function's loop runs, the calls and exits behind it left out
	static std::string turn_of(const std::string& a_listing) {
		const size_t end = a_listing.rfind(" back"), first = a_listing.rfind("-> ", end) + 3;
		const std::string word = a_listing.substr(first, end - first);
		const size_t head = a_listing.find("\n" + std::string(4 - word.size(), '0') + word);
		return a_listing.substr(head, end - head);
	}

	static std::string k_adds(bool a_own) {
		return std::string("class V { float x = 5.0; float y = 6.0; V() {} V(float a, float b) { x = a; y = b; } ") +
		       (a_own ? "V& operator+=(const V& o) { x += o.x; y += o.y; return this; } }\n" : "V operator+(const V& o) { return V(x + o.x, y + o.y); } }\n");
	}
	inline static const std::string k_vec = "class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } V operator+(const V& o) { return V(x + o.x, y + o.y); } }\n";
	inline static const std::string k_vec_of_every_parameter = R"(
		class V {
			float x = 0.0; V(float a) { x = a; }
			V operator+(const V& o) { return V(x + o.x); } V operator-(V o) { return V(x - o.x); } V operator*(float f) { return V(x * f); }
			V plus(const V& o) { return V(x + o.x); } V less(V o) { return V(x - o.x); } V times(float f) { return V(x * f); }
		}
		class W { float x = 2.0; }
		class D : V { D(float a) : super(a) {} }
	)";
	inline static const std::string k_kinds = R"(
		class V {
			float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; }
			V operator+(const V& o) { return V(x + o.x, y + o.y); } V operator-(const V& o) { return V(x - o.x, y - o.y); } V operator*(float k) { return V(x * k, y * k); }
			V operator/(float k) { return V(x / k, y / k); } V operator%(float k) { return V(x % k, y % k); }
			bool operator<(const V& o) { return x < o.x; } bool operator<=(const V& o) { return x <= o.x; } bool operator>(const V& o) { return x > o.x; } bool operator>=(const V& o) { return x >= o.x; }
			V val() { return V(x, y); }
		}
		class S { static V sv = V(1.0, 2.0); }
		namespace ns { V nv = V(3.0, 4.0); }
		class B { V at = V(1.0, 2.0); V& ref() { return at; } }
		V G = V(1.0, 2.0); B GB = B(); array<V> GS = [V(3.0, 4.0), V(5.0, 6.0)];
		class W { array<array<B>> rows = [[B()]]; map<string, V> m = {"a": V(3.0, 4.0)}; B& inner() { return rows[0][0]; } array<V>& list() { return GS; } }
		W GW = W();
		V& pick(int i) { return GS[i]; }
		V make() { return V(1.0, 2.0); }
	)";

	struct run_result {
		std::string text;
		std::string source;      // the function's listing on the VM
		std::string registers;   // and in register form
		unsigned long long exits = 0;   // its copied functions left to their own code there
	};

	// one answer (a value, or an error and its trace) on every backend and every way a register body's loops run
	run_result agree(const std::string& a_source, const std::string& a_function, const std::function<void(engine&)>& a_bind = {}) {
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
		auto fresh = [&a_bind](backend_type a_backend, bool a_registers = false, bool a_reference = false) {
			auto result = make_default_engine();
			result->set_backend(a_backend);
			if (a_reference) { result->vm_reference_mode(true); }
			jai::detail::engine_access::register_vm(*result, a_registers);   // before the library: the VM reads it as it is made
			jai::stdlib::register_all(*result);
			engine* const self = result.get();
			result->add_function("reload", [self](const std::string& a_text) { self->execute(a_text); });
			if (a_bind) { a_bind(*result); }
			return result;
		};
		auto keep = [&a_function](engine& a_engine, std::string& a_kept, const std::string& a_head) {
			a_engine.disassembly_sink([&a_kept, head = a_head + a_function + " ("](const std::string& a_listing, const std::string&) {
				const size_t at = a_listing.find(head);
				if (at != std::string::npos) { a_kept = a_listing.substr(at, a_listing.find("\n== ", at) - at); }
			});
		};
		run_result result;
		result.text = answer(*fresh(backend_type::interpreter));
		auto vm = fresh(backend_type::vm);
		keep(*vm, result.source, "== ");
		check_eq(result.text, answer(*vm), "the vm: " + a_source);
		check_eq(result.text, answer(*fresh(backend_type::vm, false, true)), "the vm's reference mode: " + a_source);
		for (const loops way : { loops::when_hot, loops::at_once, loops::never }) {
			for (const bool reference : { true, false }) {
				auto e = fresh(backend_type::vm, true, reference);
				jai::detail::engine_access::register_loops(*e, way);
				std::string listing;
				keep(*e, listing, "== reg ");
				check_eq(result.text, answer(*e), "register form, loops " + std::to_string(static_cast<int>(way)) + (reference ? " over the reference mode: " : ": ") + a_source);
				if (!reference) {
					result.registers = listing;
					result.exits = jai::detail::engine_access::cells_counters(*e).leaf_exits;
				}
			}
		}
		check_true(!result.registers.empty(), a_function + " runs in register form");
		return result;
	}

	// and each + of the function is a call of the class's operator, by its row or in the call's place
	void operates(const std::string& a_source, const std::string& a_function) {
		const run_result r = agree(a_source, a_function);
		check_true(r.source.find("CLASS_OP") != std::string::npos, "the vm calls the operator: " + a_source + r.source);
		check_true(r.registers.find("= +(") != std::string::npos && r.registers.find("ADD_VV") == std::string::npos, "the registers call the operator: " + a_source + r.registers);
	}
};
}
using register_small_values_tests = jai::foundry::tests::register_small_values_tests;
FOUNDRY_REGISTER(register_small_values_tests)
