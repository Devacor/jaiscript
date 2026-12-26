#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/foundry.hpp>
#include <string>
#include <tuple>
#include "../case_table.hpp"

namespace jai::foundry::tests {

class numeric_operator_transition_tests : public suite {
	struct money { script_int v = 0; money() = default; money(script_int a_v) : v(a_v) {} };
	struct coin { script_int v = 0; };
	struct rate { script_int v = 5; };
public:
	numeric_operator_transition_tests() : suite("Numeric Operator Transitions") {}

	void forge_tests() override {
		// A global operator takes an operand of a class or bound type: one whose operands are all builtin (numbers, chars, bools,
		// strings, containers, untyped) is refused at registration, and the builtin operators keep their meaning
		test("a_global_operator_over_builtin_operands_is_refused_at_registration", [this]() {
			struct thing { script_int n = 0; };
			const char* const operators[] = {"+", "-", "*", "/", "%", "<", "<=", ">", ">=", "==", "!=", "<=>", "&", "|", "^", "<<", ">>", "[]"};
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			dynamic_binder<thing>(*eng, "Thing").constructor<>().property("n", &thing::n).build();
			auto outcome = [](const std::function<void()>& a_register) {
				try { a_register(); } catch (const std::exception& e) { return std::string(e.what()); }
				return std::string("registered");
			};
			const std::string rule = ": a host operator takes an operand of a class or bound type; operators on builtin operands are never replaced";
			for (const char* name : operators) {
				const std::string head = "cannot register operator '" + std::string(name) + "' over ";
				check_eq(head + "(int, int)" + rule, outcome([&]() { eng->add_function(name, [](script_int a, script_int b) { return a + b; }); }), name);
				check_eq(head + "(float, int)" + rule, outcome([&]() { eng->add_function(name, [](script_float a, script_int b) { return a + b; }); }), name);
				check_eq(head + "(char, bool)" + rule, outcome([&]() { eng->add_function(name, [](char a, bool b) { return a + b; }); }), name);
				check_eq(head + "(string, string)" + rule, outcome([&]() { eng->add_function(name, [](const std::string& a, const std::string& b) { return a + b; }); }), name);
				check_eq(head + "(array, int)" + rule, outcome([&]() { eng->add_function(name, [](const std::vector<script_int>& a, script_int b) { return static_cast<script_int>(a.size()) + b; }); }), name);
				check_eq(head + "(var, var)" + rule, outcome([&]() { eng->add_function(name, [](const script_value&, const script_value&) { return true; }); }), name);
				check_eq(head + "(int)" + rule, outcome([&]() { eng->add_function(name, [](script_int a) { return -a; }); }), name);
				check_eq(head + "untyped operands" + rule, outcome([&]() {
					eng->add_function_with_arity(name, [](const std::vector<script_value>& a) -> checked_result<script_value> { return a[0]; }, 2);
				}), name);
				check_eq(head + "untyped operands" + rule, outcome([&]() {
					eng->add_global(name, script_value::make_function([](const std::vector<script_value>& a) -> checked_result<script_value> { return a[0]; }, eng.get()));
				}), name);
			}
			check_eq(std::string("5,1,true,[1,2]"), eng->execute("int a = 2; int b = 3; var x = 7; var y = 3; array<int> v = [2, 1]; v.sort(); `${a + b},${x % y},${a < b},${to_json(v)}`;").as_string(), "the builtins answer");
			eng->add_function("*", [](const thing& a, script_int b) { return a.n * b; });
			eng->add_function("*", [](script_int a, const thing& b) { return a * b.n * 10; });
			eng->add_function("==", [](const thing&, const script_value&) { return true; });
			check_eq(std::string("12,120,true,6"), eng->execute("Thing t; t.n = 4; int k = 3; `${t * k},${k * t},${t == null},${k * 2}`;").as_string(), "a class operand on either side registers");
		});
		// a op= b is a = a op b whoever answers op, for every target a compound writes
		test("a_global_operator_answers_a_compound_as_its_binary_form", [this]() {
			auto run = [&](int mode, const std::string& body) {
				auto eng = make_engine();
				eng->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
				eng->vm_reference_mode(mode == 2);
				jai::stdlib::register_all(*eng);
				dynamic_binder<money>(*eng, "Money").constructor<>().constructor<script_int>().property("v", &money::v);
				dynamic_binder<coin>(*eng, "Coin").constructor<>().property("v", &coin::v);
				dynamic_binder<rate>(*eng, "Rate").constructor<>().property("v", &rate::v).method("-", [](script_int a, const rate& b) { return a - b.v * 100; });
				const auto takes = [&](const char* op, auto answer) {
					eng->add_function(op, [answer](script_int a, const money& b) { return answer(a, b.v); });
					eng->add_function(op, [answer](const money& a, const money& b) { return money(answer(a.v, b.v)); });
				};
				takes("+", [](script_int a, script_int b) { return a + b; });
				takes("-", [](script_int a, script_int b) { return a - b; });
				takes("*", [](script_int a, script_int b) { return a * b; });
				takes("/", [](script_int a, script_int b) { return a / b; });
				takes("%", [](script_int a, script_int b) { return a % b; });
				takes("&", [](script_int a, script_int b) { return a & b; });
				takes("|", [](script_int a, script_int b) { return a | b; });
				takes("^", [](script_int a, script_int b) { return a ^ b; });
				takes("<<", [](script_int a, script_int b) { return a << b; });
				takes(">>", [](script_int a, script_int b) { return a >> b; });
				eng->add_function("+", [](const std::string& a, const money& b) { return a + "$" + std::to_string(b.v); });
				eng->add_function("+", [](script_float a, const money& b) { return a + static_cast<script_float>(b.v) + 0.5; });
				eng->add_function("+", [](const std::vector<script_int>& a, const money& b) { auto result = a; result.push_back(b.v); return result; });
				eng->add_function("+", [](script_int a, coin& b) { b.v += 1; return a + b.v; });
				eng->add_function("+", [](const money& a, script_int& b) { b += 1; return money(a.v + b); });
				eng->add_function("^", [](script_int a, const coin& b) { return "s" + std::to_string(a + b.v); });
				eng->add_function("-", [](script_int, const coin&) -> script_int { throw std::runtime_error("no change"); });
				script_int bound = 10;
				eng->add_global_ref("bound", bound);
				const std::string given = "class H { int x = 10; float f = 10.0; string s = \"a\"; var v = 10; Money n = ten(); array<int> xs = [10]; static int st = 10; shared_ptr<Money> p = make_shared<Money>(10); } "
					"class W { int v = 3; int operator+(const Money& o) { return 77; } } Money ten() { return Money(10); } Money m = Money(4); Coin c; c.v = 4; Rate r; string out; int px = 10; var pv = 10; ";
				try {
					eng->execute(given + body);
					return eng->execute("out;").as_string();
				} catch (const std::exception& e) { return "raised: " + std::string(e.what()); }
			};
			struct target { const char* before; const char* place; const char* after; };
			const target targets[] = {
				{ "int x = 10;", "x", "x" }, { "float x = 10.0;", "x", "x" }, { "string x = \"a\";", "x", "x" }, { "bool x = true;", "x", "x" }, { "auto x = 10;", "x", "x" },
				{ "var x = 10;", "x", "x" }, { "var x = \"a\";", "x", "x" }, { "var x = \"a\".to_utf8();", "x", "x" }, { "var x = null;", "x", "x" }, { "array<int> x = [10];", "x", "x" },
				{ "", "px", "px" }, { "", "::px", "px" }, { "", "pv", "pv" }, { "", "bound", "bound" }, { "H h;", "h.x", "h.x" }, { "H h;", "h.f", "h.f" }, { "H h;", "h.s", "h.s" }, { "H h;", "h.v", "h.v" },
				{ "H::st = 10;", "H::st", "H::st" }, { "auto h = make_shared<H>();", "h.x", "h.x" }, { "array<int> a = [10, 20];", "a[1]", "a" }, { "var a = [10, \"b\"];", "a[0]", "a" },
				{ "array<string> a = [\"a\"];", "a[0]", "a" }, { "H h;", "h.xs[0]", "h.xs" }, { "map<string, int> a = {\"k\": 10};", "a[\"k\"]", "a" }, { "math::vec2 x = math::vec2(1.0, 2.0);", "x.y", "x" },
				{ "int y = 10; int& x = y;", "x", "y" }, { "array<int> a = [10, 20]; auto& x = a[1];", "x", "a" }, { "H h; int& x = h.x;", "x", "h.x" }, { "var y = 10; int& x = y;", "x", "y" },
				{ "int x = 10; auto f = [&]() {", "x", "0); }; f(); out += to_string(x" }, { "Money x = ten();", "x", "x.v" }, { "Money y = ten(); Money& x = y;", "x", "y.v" }, { "H h;", "h.n", "h.n.v" },
				{ "array<Money> a = [ten()];", "a[0]", "a[0].v" }, { "var x = W();", "x", "x" }, { "int x = 10; for (int i = 0; i < 3; ++i) {", "x", "x); } out += to_string(x" },
			};
			std::string failures;
			const auto compare = [&](const std::string& compound, const std::string& plain) {
				const std::string wanted = run(0, plain);
				if (wanted.starts_with("raised")) { failures += plain + "\n  " + wanted + "\n"; }
				for (int mode = 0; mode < 3; ++mode) {
					if (const std::string got = run(mode, compound); got != wanted) { failures += std::to_string(mode) + " " + compound + "\n  wanted " + wanted + "\n  got    " + got + "\n"; }
				}
				return wanted;
			};
			for (const target& t : targets) {
				std::string compound, plain;
				int f = 0;
				for (const std::string with : { "+ m", "- m", "* m", "/ m", "% m", "& m", "| m", "^ m", "<< m", ">> m", "+ ten()", "+ make_shared<Money>(4)", "+ H().n", "+ c", "^ c", "- c", "- r" }) {
					const std::string op = with.substr(0, with.find(' ')), right = with.substr(op.size()), name = "f" + std::to_string(f++);
					const auto body = [&](const std::string& store) {
						return "void " + name + "() { px = 10; pv = 10; bound = 10; c.v = 4; out += \"|\"; " + t.before + " " + store + "; out += to_string(" + t.after + "); } try { " + name + "(); } catch (e) { out += \"!\"; } out += to_string(c.v); ";
					};
					compound += body(std::string(t.place) + " " + op + "=" + right);
					plain += body(std::string(t.place) + " = " + t.place + " " + op + right);
				}
				const std::string wanted = compare(compound, plain);
				if (&t == targets) { check_eq(std::string("|144|64|404|24|24|04|144|144|1604|04|204|144|204|155|!4|!4|-4904"), wanted); }
			}
			check_eq(std::string("14 104"), compare("int x = 10; x += m; out += to_string(x); Money n = ten(); int k = 3; n += k; H h; h.n += k; array<Money> a = [ten()]; a[0] += k; out += \" \" + to_string(n.v + h.n.v + a[0].v + k + 53);",
				"int x = 10; x = x + m; out += to_string(x); Money n = ten(); int k = 3; n = n + k; H h; h.n = h.n + k; array<Money> a = [ten()]; a[0] = a[0] + k; out += \" \" + to_string(n.v + h.n.v + a[0].v + k + 53);"));
			// a handle's compound writes the object it holds, whoever answers the operator
			compare("auto x = make_shared<Money>(10); auto y = x; x += m; H h; auto p = h.p; h.p += m; var a = [y]; a[0] += m; out += to_string(x.v) + to_string(y.v) + to_string(h.p.v) + to_string(p.v);", "out += \"18181414\";");
			compare("int x = 10; try { x -= c; } catch (e) { out += e.message; } out += to_string(x);", "out += \"no change10\";");
			compare("array<int> a = [10, 20]; int at() { out += \"t\"; return 1; } Money by() { out += \"b\"; return ten(); } a[at()] += by(); out += to_string(a);", "out += \"bt[10, 30]\";");
			compare("bound %= 3; out += to_string(bound);", "out += \"1\";");
			check_eq(std::string(), failures);
		});
		test("a_compound_registered_as_a_global_operator_is_refused", [this]() {
			struct thing { script_int n = 0; };
			auto eng = make_engine();
			dynamic_binder<thing>(*eng, "Thing").constructor<>().property("n", &thing::n).build();
			const auto outcome = [&](const std::string& name, bool global) {
				try {
					if (global) { eng->add_global(name, script_value(script_int(1), eng.get())); } else { eng->add_function(name, [](thing& a, const thing& b) { a.n += b.n; }); }
				} catch (const std::exception& e) { return std::string(e.what()); }
				return std::string("registered");
			};
			for (const std::string op : { "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>" }) {
				const std::string said = "cannot register operator '" + op + "=' as a global function: register '" + op + "', which answers 'a " + op + "= b' too, or bind '" + op + "=' on the class";
				check_eq(said, outcome(op + "=", false));
				check_eq(said, outcome(op + "=", true));
			}
			for (const std::string op : { "++", "--", "~", "=", "()" }) { check_eq("cannot register operator '" + op + "' as a global function: bind it on the class", outcome(op, false)); }
			for (const std::string op : { "<=", ">=", "==", "!=", "<=>" }) { check_eq(std::string("registered"), outcome(op, false)); }
		});
		// every row runs on the interpreter (the oracle) and on the vm with proofs on and off; the oracle shows the failure rows ran
		test("numeric_operators_match_the_interpreter_on_every_operand_path", [this]() {
			const std::tuple<const char*, const char*, const char*> cases[] = {
				// var operands in frame slots take the dynamic operators: every kind pair, landing and failure
				// reads as the interpreter reads it, with proofs and without
				{"dynamic_slot_operand_ops_match_the_interpreter",
					"function f(var a, var b) {\n"
					"    var t = a + b;\n"
					"    var u = 0; u = a * b;\n"
					"    var w = (a - b) * 2;\n"
					"    float g = a + b;\n"
					"    if (a < b) { t = t + 1; }\n"
					"    if (a == b) { t = t - 1; }\n"
					"    return to_string(t) + \",\" + to_string(u) + \",\" + to_string(w) + \",\" + to_string(g) + \",\" + reflect::type_of(u);\n"
					"}\n"
					"function bits(var a, var b) { var r = (a & b) | (a ^ b); r = r << 2; var s = r >> 1; return to_string(r) + \",\" + to_string(s); }\n"
					"function fail(var a, var b, var k) {\n"
					"    try {\n"
					"        if (k == 0) { var q = a / b; return to_string(q); }\n"
					"        if (k == 1) { var q = a % b; return to_string(q); }\n"
					"        if (k == 2) { var q = a * b; return to_string(q); }\n"
					"        if (k == 3) { var q = a << b; return to_string(q); }\n"
					"        if (k == 5) { var q = a + b; return to_string(q); }\n"
					"        var q = a - b; return to_string(q);\n"
					"    } catch (e) { return \"caught: \" + e; }\n"
					"}\n"
					"var out = f(3, 4) + \"|\" + f(2.5, 4) + \"|\" + f(7, 2.0) + \"|\" + f(6, 6) + \"|\" + bits(12, 10) + \"|\" + fail(\"x\", \"y\", 5);\n"
					"out = out + \"|\" + fail(1, 0, 0) + \"|\" + fail(1.0, 0.0, 0) + \"|\" + fail(5, 0, 1) + \"|\" + fail(9223372036854775807, 2, 2);\n"
					"out = out + \"|\" + fail(1, 64, 3) + \"|\" + fail(-9223372036854775807, 2, 4) + \"|\" + fail(\"s\", 1, 4);\n"
					"out;\n",
					"caught"},
				// operands that reach a binary through the stack (call results, member reads): the numeric rows, the failures and an
				// operator registered mid-run read as the interpreter reads them
				{"stack_operand_binaries_match_the_interpreter",
					"class P { var a = 0; var b = 0; P(var x, var y) { a = x; b = y; } }\n"
					"function id(var v) { return v; }\n"
					"function rows(var x, var y) {\n"
					"    var p = P(x, y);\n"
					"    var out = [];\n"
					"    out.push(p.a + p.b); out.push(p.a - p.b); out.push(p.a * p.b); out.push(id(x) < id(y)); out.push(id(x) >= id(y));\n"
					"    out.push(id(x) == id(y)); out.push(id(x) != id(y)); out.push(p.a <= p.b); out.push(p.a > p.b);\n"
					"    try { out.push(id(x) / id(y)); } catch (e) { out.push(\"caught: \" + e); }\n"
					"    try { out.push(id(x) % id(y)); } catch (e) { out.push(\"caught: \" + e); }\n"
					"    return to_string(out);\n"
					"}\n"
					"function big(var x) { try { return to_string(id(x) * id(x)); } catch (e) { return \"caught: \" + e; } }\n"
					"rows(7, 3) + \"|\" + rows(2.5, 4) + \"|\" + rows(9, 0) + \"|\" + rows(1.0, 0.0) + \"|\" + rows(-4, 2.0) + \"|\" + big(4000000000) + \"|\" + big(3.0);\n",
					"caught"},
				// the census rows: float compounds, string compares and concats through the dynamic ops, string appends, environment stores
				{"general_form_string_float_and_environment_rows_match_the_interpreter",
					"var g = 0; int gi = 1; float gf = 0.5; var gs = \"a\"; string gt = \"t\";\n"
					"function floats(float x, float y) { float s = 0.0; for (int i = 0; i < 4; ++i) { s += x; s -= y * 0.5; s *= 1.5; } return s; }\n"
					"function widen(int k) { float w = 1.5; float v = 0.25; for (int i = 0; i < 3; ++i) { w = k; v = i; } "
					"var q = (w = k + 1); var big = 9007199254740993; w = big; "
					"return `${to_string(w)},${to_string(v)},${to_string(q)},${reflect::type_of(q)}${reflect::type_of(w)}`; }\n"
					"function strs(var a, var b) {\n"
					"    var out = \"\";\n"
					"    if (a < b) { out += \"lt\"; } if (a == b) { out += \"eq\"; } if (a != b) { out += \"ne\"; } if (a >= b) { out += \"ge\"; }\n"
					"    var c = a + b; string d = a + b; var e = \"\"; e = c + d; var n = null;\n"
					"    if (n == a) { out += \"null\"; }\n"
					"    for (int i = 0; i < 3; ++i) { out += a; out += \"-\"; }\n"
					"    return `${out}|${c}|${d}|${e}`;\n"
					"}\n"
					"function globals() {\n"
					"    for (int i = 0; i < 5; ++i) { g = i; gi = i * 2; gf = i + 0.25; gs = `s${to_string(i)}`; gt = gs; }\n"
					"    g = 2.5; g = true; g = 'c';\n"
					"    var r = `${to_string(g)},${to_string(gi)},${to_string(gf)},${gs},${gt},${reflect::type_of(g)}${reflect::type_of(gi)}${reflect::type_of(gf)}`;\n"
					"    var bad = \"no\"; var frac = 2.75;\n"
					"    try { gi = bad; } catch (e) { r = `${r},caught: ${e}`; }\n"
					"    try { gi = frac; } catch (e) { r = `${r},caught: ${e}`; }\n"
					"    return `${r},${to_string(gi)}`;\n"
					"}\n"
					"class Body { var v = 0; int n = 0; float w = 0.0; }\n"
					"function sq(var k) { return k * k; }\n"
					"function mixed(var a, var b) {\n"
					"    var s = 0.5; var t = 1; var arr = [1, 2.5, 3]; var m = {\"k\": 4}; var acc = 0.0;\n"
					"    var o = Body();\n"
					"    for (var i = 0; i < 3; ++i) {\n"
					"        s += a * b; s -= a; s *= 1.25; s /= b; s += i; s += 2; t += a;\n"
					"        acc = acc + arr[i] * sq(i); acc = acc + m[\"k\"] * sq(i);\n"
					"        o.v = i; o.v = s; o.v = \"str\"; o.n = i; o.w = s; var d = i; var e = s; d = d + 1;\n"
					"    }\n"
					"    try { s /= 0; } catch (e) { s = s + 1000; }\n"
					"    return `${to_string(s)},${to_string(t)},${to_string(acc)},${to_string(o.v)}${to_string(o.n)}${to_string(o.w)}`;\n"
					"}\n"
					"class Node2 { var v = 0; var next = null; }\n"
					"function setr(var& r, var v) { r = v; }\n"
					"function refs() {\n"
					"    var a = 1; var b = null; var arr = [1, 2]; int ti = 3;\n"
					"    setr(a, 2.5); setr(b, Node2()); var n = b; n.v = 7; setr(arr[0], \"e\"); setr(a, b);\n"
					"    var& ra = a; ra = 11; ra = \"s\"; setr(b, null);\n"
					"    try { setr(ti, \"bad\"); } catch (e) { ra = `${ra} caught: ${e}`; }\n"
					"    return `${to_string(a)},${to_string(b)},${to_string(arr)},${to_string(n.v)},${to_string(ti)}`;\n"
					"}\n"
					"g = 9; gi = 3;\n"
					"`${floats(2.0, 1.0)}|${widen(7)}|${strs(\"x\", \"y\")}|${strs(\"q\", \"q\")}|${globals()}|${to_string(g)}${to_string(gi)}|${mixed(2.0, 4)}|${mixed(3, 2)}|${refs()}`;\n",
					"caught"},
				// `return a op b` over every numeric row, the declining rows (overflow, a zero divisor) and the non-numeric operands
				{"return_binary_rows_match_the_interpreter",
					"function id(var v) { return v; }\n"
					"int ti(int v) { return v; }\n"
					"function r(var a, var b, int k) {\n"
					"    if (k == 0) { return id(a) + id(b); } if (k == 1) { return id(a) - id(b); } if (k == 2) { return id(a) * id(b); } if (k == 3) { return id(a) / id(b); }\n"
					"    if (k == 4) { return id(a) % id(b); } if (k == 5) { return id(a) < id(b); } if (k == 6) { return id(a) <= id(b); } if (k == 7) { return id(a) > id(b); }\n"
					"    if (k == 8) { return id(a) >= id(b); } if (k == 9) { return id(a) == id(b); } return id(a) != id(b);\n"
					"}\n"
					"int typed(int a, int b) { return ti(a) * ti(b); }\n"
					"float mixed(int a, float b) { return id(a) / id(b); }\n"
					"function row(var a, var b) { var out = \"\"; for (int k = 0; k < 11; ++k) { try { out += to_string(r(a, b, k)) + \",\"; } catch (e) { out += \"[\" + e + \"],\"; } } return out; }\n"
					"var out = row(7, 3) + \"|\" + row(2.5, 4) + \"|\" + row(9, 0) + \"|\" + row(1.0, 0.0) + \"|\" + row(-7, 2.0) + \"|\" + row(\"a\", \"b\");\n"
					"out += \"|\" + row(9223372036854775807, 2) + \"|\" + to_string(typed(6, 7)) + \",\" + to_string(mixed(1, 4.0));\n"
					"try { typed(4611686018427387904, 4); } catch (e) { out += \",\" + e; }\n"
					"bool lt(var x, var y) { return id(x) < id(y); }\n"
					"var xs = [3, 1.5, 2, -4]; xs.sort(lt); out += \",\" + to_string(xs);\n"
					"out;\n",
					"["},
			};
			check_each(cases, [&](const auto& c) {
				auto run = [&](backend_type type, bool proofs) {
					auto eng = jai::foundry::make_default_engine();
					eng->set_backend(type);
					eng->type_proofs(proofs);
					jai::stdlib::register_all(*eng);
					return eng->execute(std::get<1>(c)).as_string();
				};
				const std::string oracle = run(backend_type::interpreter, true);
				check_true(oracle.find(std::get<2>(c)) != std::string::npos, oracle);
				for (bool proofs : {true, false}) {
					check_eq(oracle, run(backend_type::vm, proofs));
				}
			});
		});
		// A global operator a host registers for its own class takes that class's operands; every other pair keeps the builtin
		// meaning (typed, var, compound, element, template text, sort), on every backend, as an engine without the registration
		// answers
		test("a_global_operator_over_a_host_class_leaves_other_operands_to_the_builtin", [this]() {
			struct thing { script_int n = 0; };
			const std::string script =
				"function rows(var x, var y) {\n"
				"    var out = [];\n"
				"    out.push(x + y); out.push(x - y); out.push(x * y); out.push(x / y); out.push(x % y);\n"
				"    out.push(x < y); out.push(x <= y); out.push(x > y); out.push(x >= y); out.push(x == y); out.push(x != y); out.push(x <=> y);\n"
				"    return to_string(out);\n"
				"}\n"
				"function bits(var x, var y) { return to_string([x & y, x | y, x ^ y, x << y, x >> y]); }\n"
				"function typed(int a, int b, float f) {\n"
				"    int n = a + b; n += b; n -= 1; n *= 2; n /= 3; n %= 5; n &= 7; n |= 8; n ^= 3; n <<= 2; n >>= 1;\n"
				"    float g = f * a; g += f; g -= 0.5; g /= 2;\n"
				"    int loops = 0; for (int i = 0; i < 4; i++) { loops += i; }\n"
				"    bool c = a < b && a != b && b >= a;\n"
				"    return `${n},${g},${loops},${c},${a <=> b}`;\n"
				"}\n"
				"function places() {\n"
				"    var a = [1, 2]; a[0] += 5; a[1] *= 4; a[0] <<= 1;\n"
				"    var m = {\"k\": 2}; m[\"k\"] += 3; m[\"k\"] %= 4;\n"
				"    var v = 1; v += 2; var& r = v; r += 10; r -= 1;\n"
				"    string s = \"a\"; s += \"b\"; var t = \"x\" + \"y\"; t += s;\n"
				"    var xs = [3, 1, 2]; xs.sort();\n"
				"    var texts = [\"b\", \"a\"]; texts.sort();\n"
				"    return `${a},${m[\"k\"]},${v},${s},${t},${xs},${texts},${[1, 2] == [1, 2]},${\"a\" < \"b\"}`;\n"
				"}\n"
				"class P { int x = 1; var y = 2; } P p; p.x += 4; p.y += p.x; p.x <<= 1;\n"
				"int top = 1; top += 2; var dyn = top + 2; dyn += top;\n"
				"rows(7, 3) + \"|\" + rows(2.5, 4) + \"|\" + bits(12, 2) + \"|\" + typed(7, 3, 1.5) + \"|\" + places() + \"|\" + to_string(p.x) + to_string(p.y) + to_string(top) + to_string(dyn);\n";
			const char* const operators[] = {"+", "-", "*", "/", "%", "<", "<=", ">", ">=", "==", "!=", "<=>", "&", "|", "^", "<<", ">>"};
			auto run = [&](backend_type type, bool reference, bool registered, const std::string& source) {
				auto eng = jai::foundry::make_default_engine();
				eng->set_backend(type);
				eng->vm_reference_mode(reference);
				jai::stdlib::register_all(*eng);
				dynamic_binder<thing>(*eng, "Thing").constructor<>().property("n", &thing::n).build();
				if (registered) {
					for (const char* name : operators) {
						eng->add_function(name, [](thing& a, const thing& b) { return a.n * 100 + b.n; });
					}
				}
				try {
					auto result = eng->execute(source);
					return result.is_string() ? result.as_string() : std::string("<not a string>");
				} catch (const std::exception& e) {
					return std::string("threw: ") + e.what();
				}
			};
			const std::string oracle = run(backend_type::interpreter, false, false, script);
			check_true(oracle.find("threw") == std::string::npos && oracle.find("[10, 4, 21,") != std::string::npos, oracle);
			check_eq(oracle, run(backend_type::interpreter, false, true, script), "interpreter");
			check_eq(oracle, run(backend_type::vm, false, true, script), "vm");
			check_eq(oracle, run(backend_type::vm, true, true, script), "vm-reference");
			// the class's own operands run the host's operator, in every form
			const std::string own =
				"Thing a; a.n = 3; Thing b; b.n = 4; var out = [];\n"
				"out.push(a + b); out.push(a - b); out.push(a <=> b); out.push(a << b); out.push(a % b);\n"
				"var x = a; var y = b; out.push(x * y); out.push(x ^ y);\n"
				"to_string(out);\n";
			const std::string own_oracle = run(backend_type::interpreter, false, true, own);
			check_eq(std::string("[304, 304, 304, 304, 304, 304, 304]"), own_oracle, "the host operator runs for its class");
			check_eq(own_oracle, run(backend_type::vm, false, true, own), "vm own");
			check_eq(own_oracle, run(backend_type::vm, true, true, own), "vm-reference own");
		});
	}
};

} // namespace jai::foundry::tests

using numeric_operator_transition_tests_alias = jai::foundry::tests::numeric_operator_transition_tests;
FOUNDRY_REGISTER(numeric_operator_transition_tests_alias)
