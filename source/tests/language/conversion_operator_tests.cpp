#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace conversion_operator_hosts {
	struct gauge {
		int64_t level = 7;
	};
}

// operator int(), operator float(), operator bool() and operator string() are the to_int(), to_float(), to_bool() and to_string()
// methods spelled as C++ declares them; explicit (C++) keeps a conversion operator or a converting constructor out of every
// implicit conversion
namespace jai::foundry::tests {

class conversion_operator_tests : public suite {
public:
	conversion_operator_tests() : suite("Conversion Operators") {}

	// the printed lines joined by '|', or "load: <the first error>", or "run: <the error>"
	std::string outcome(const std::string& code, bool host = false) {
		auto e = make_engine();
		stdlib::register_all(e);
		if (host) {
			dynamic_binder<conversion_operator_hosts::gauge>(*e, "Gauge")
				.constructor<>()
				.method("to_int", [](const conversion_operator_hosts::gauge& g) -> script_int { return g.level; })
				.build();
		}
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { e->execute(code); } catch (const std::exception& ex) {
			std::string what = ex.what();
			if (what.find("static check failed") != std::string::npos || what.find("parse failed") != std::string::npos) {
				const size_t at = what.find("error: ");
				std::string text = at == std::string::npos ? what : what.substr(at + 7);
				if (const size_t end = text.find_first_of("\r\n"); end != std::string::npos) { text = text.substr(0, end); }
				return "load: " + text;
			}
			return "run: " + what;
		}
		std::string printed = out->str();
		for (char& ch : printed) { if (ch == '\n') { ch = '|'; } }
		while (!printed.empty() && printed.back() == '|') { printed.pop_back(); }
		return printed;
	}

	static std::string prelude(bool operators) {
		const std::string conversions = operators
			? "operator int() { return n; } operator float() { return n + 0.5; } operator bool() { return n != 0; } operator string() { return \"C\" + ::to_string(n); }"
			: "int to_int() { return n; } float to_float() { return n + 0.5; } bool to_bool() { return n != 0; } string to_string() { return \"C\" + ::to_string(n); }";
		return "class C { int n = 3; C() {} C(int a) { n = a; } " + conversions + " } "
		       "function takes_int(int x) { return x; } function takes_float(float x) { return x; } function takes_string(string s) { return s; } C c; ";
	}

	void forge_tests() override {
		test("a_conversion_operator_converts_wherever_its_method_spelling_does", [this]() {
			const char* uses[][2] = {
				{"print(cast<int>(c), \" \", cast<float>(c), \" \", cast<bool>(c), \" \", cast<string>(c));", "3 3.5 true C3"},
				{"int n = c; float f = c; string s = c; bool b = c; print(n, \" \", f, \" \", s, \" \", b);", "3 3.5 C3 true"},
				{"print(takes_int(c), \" \", takes_float(c), \" \", takes_string(c));", "3 3.5 C3"},
				{"if (c) { print(\"yes\"); } print(!c, \" \", c ? 1 : 2, \" \", c && true, \" \", c || false);", "yes|false 1 true true"},
				{"print(c); print(`${c}`); print(\"x\" + c); print(to_string(c)); print(format(\"{}\", c));", "C3|C3|xC3|C3|C3"},
				{"shared_ptr<C> h = new C(4); weak_ptr<C> w = h; print(cast<int>(h), \" \", cast<int>(w), \" \", h.to_int(), \" \", h.operator int());", "4 4 4 4"},
				{"var v = c; int n = v; string s = v; print(n, \" \", s, \" \", cast<float>(v));", "3 C3 3.5"},
				{"C z = C(0); print(!z, \" \", z ? \"t\" : \"f\", \" \", cast<int>(z));", "true f 0"},
				{"print(c.to_int(), \" \", c.operator int(), \" \", c.operator string(), \" \", c.to_bool(), \" \", c.operator bool());", "3 3 C3 true true"},
			};
			for (const auto& use : uses) {
				check_eq(std::string(use[1]), outcome(prelude(true) + use[0]), std::string("operators: ") + use[0]);
				check_eq(std::string(use[1]), outcome(prelude(false) + use[0]), std::string("methods: ") + use[0]);
			}
		});

		test("a_class_declaring_both_spellings_of_one_conversion_fails_the_load", [this]() {
			check_eq(std::string("load: class 'B' declares both to_int() and operator int(): keep one"),
			         outcome("class B { int to_int() { return 1; } operator int() { return 2; } }"), "method first");
			check_eq(std::string("load: class 'B' declares both to_bool() and operator bool(): keep one"),
			         outcome("class B { operator bool() { return true; } bool to_bool() { return false; } }"), "operator first");
			check_eq(std::string("7"), outcome("class B { int n = 7; operator int() { return n; } int to_int(int base) { return n * base; } } B b; print(cast<int>(b));"),
			         "a to_int overload with a parameter is another method");
			check_eq(std::string("1 b"), outcome("class B { operator int() { return 1; } string to_string() { return \"b\"; } } B b; print(cast<int>(b), \" \", b);"),
			         "two conversions, one spelling each");
			check_eq(std::string("9"), outcome("class A { operator int() { return 1; } } class D : A { override int to_int() { return 9; } } D d; print(cast<int>(d));"),
			         "a derived class overrides the operator with the method spelling");
		});

		test("a_conversion_operator_is_a_method_of_no_parameters", [this]() {
			check_eq(std::string("load: operator int() takes no parameters: it converts the object it is called on"),
			         outcome("class B { operator int(int a) { return a; } }"), "a parameter");
			check_eq(std::string("load: operator bool() converts the object it is called on: it cannot be static"),
			         outcome("class B { static operator bool() { return true; } }"), "static");
			check_eq(std::string("load: JaiScript has no const methods: a method that writes no field already works on a const object"),
			         outcome("class B { operator bool() const { return true; } }"), "a trailing const, as on any method");
		});

		test("a_reload_switches_between_the_spellings", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute("class R { int n = 2; int to_int() { return n; } } R r;");
			check_eq((int64_t)2, e->execute("int a = r; a").as_int(), "the method spelling");
			e->execute("class R { int n = 2; operator int() { return n * 10; } }");
			check_eq((int64_t)20, e->execute("int b = r; b").as_int(), "reloaded as the operator");
			e->execute("class R { int n = 2; int to_int() { return n * 100; } }");
			check_eq((int64_t)200, e->execute("int c = r; c").as_int(), "and back");
			std::string refused = "no error";
			try { e->execute("class R { int n = 2; int to_int() { return n; } operator int() { return n; } }"); } catch (const std::exception& ex) { refused = ex.what(); }
			check_true(refused.find("class 'R' declares both to_int() and operator int(): keep one") != std::string::npos, "a reload declaring both fails as a first load does: " + refused);
			check_eq((int64_t)200, e->execute("int d = r; d").as_int(), "the refused reload changed nothing");
		});

		test("a_host_classs_bound_conversion_answers_every_spelling", [this]() {
			check_eq(std::string("7 7 7 7"), outcome("Gauge g; int n = g; print(cast<int>(g), \" \", g.to_int(), \" \", g.operator int(), \" \", n);", true), "a bound to_int");
		});

		test("reflection_and_texts_show_the_conversion_as_declared", [this]() {
			const std::string names = "array<string> names = []; for (auto& m : reflect::methods(\"C\")) { names.push(m[\"name\"]); } print(names);";
			check_eq(std::string("[\"operator bool\", \"operator float\", \"operator int\", \"operator string\"]"), outcome(prelude(true) + names), "operators");
			check_eq(std::string("[\"to_bool\", \"to_float\", \"to_int\", \"to_string\"]"), outcome(prelude(false) + names), "methods");
			check_eq(std::string("[[]]"), outcome(prelude(true) + "print(reflect::method_arguments(\"C\", \"operator int\"));"), "an operator's arguments by its spelling");
			const std::string arity = outcome("class B { operator int() { return 1; } } B b; b.operator int(4);");
			check_true(arity.find("load: ") == 0 && arity.find("operator int") != std::string::npos && arity.find("to_int") == std::string::npos, "an arity error names the operator: " + arity);
		});

		test("an_explicit_conversion_runs_only_when_asked_for", [this]() {
			const std::string cls = "class E { int n = 3; explicit operator int() { return n; } explicit operator float() { return 1.5; } "
			                        "explicit operator bool() { return n != 0; } explicit operator string() { return \"E3\"; } } "
			                        "function takes_int(int x) { return x; } function takes_bool(bool b) { return b; } function takes_string(string s) { return s; } "
			                        "class Holder { int slot = 0; } E e; var v = e; ";
			check_eq(std::string("3 1.5 true E3"), outcome(cls + "print(cast<int>(e), \" \", cast<float>(e), \" \", cast<bool>(e), \" \", cast<string>(e));"), "cast");
			check_eq(std::string("yes|false 1 true true|w|f"), outcome(cls + "if (e) { print(\"yes\"); } print(!e, \" \", e ? 1 : 2, \" \", e && true, \" \", e || false); "
			                                                          "while (e) { print(\"w\"); break; } for (; e;) { print(\"f\"); break; }"), "contextual bool");
			check_eq(std::string("E3|E3|E3|E3"), outcome(cls + "print(e); print(`${e}`); print(to_string(e)); print(format(\"{}\", e));"), "text the program asks for");
			const char* typed[][2] = {
				{"int n = e;", "operator int() is explicit; write cast<int>(x)"},
				{"float f = e;", "operator float() is explicit; write cast<float>(x)"},
				{"bool b = e;", "operator bool() is explicit; write cast<bool>(x)"},
				{"string s = e;", "operator string() is explicit; write cast<string>(x)"},
				{"takes_int(e);", "operator int() is explicit; write cast<int>(x)"},
				{"takes_bool(e);", "operator bool() is explicit; write cast<bool>(x)"},
				{"takes_string(e);", "operator string() is explicit; write cast<string>(x)"},
				{"Holder h; h.slot = e;", "operator int() is explicit; write cast<int>(x)"},
				{"function give() -> int { E x; return x; }", "operator int() is explicit; write cast<int>(x)"},
				{"string t = \"x\" + e;", "cannot convert 'E' implicitly: operator string() is explicit; write cast<string>(x)"},
			};
			for (const auto& row : typed) {
				const std::string got = outcome(cls + row[0]);
				check_true(got.find("load: ") == 0 && got.find(row[1]) != std::string::npos, std::string(row[0]) + " -> " + got);
			}
			const char* dynamic[][2] = {
				{"int n = v;", "run: Cannot convert 'E' implicitly: operator int() is explicit; write cast<int>(x)"},
				{"float f = v;", "run: Cannot convert 'E' implicitly: operator float() is explicit; write cast<float>(x)"},
				{"bool b = v;", "run: Cannot convert 'E' implicitly: operator bool() is explicit; write cast<bool>(x)"},
				{"string s = v;", "run: Cannot convert 'E' implicitly: operator string() is explicit; write cast<string>(x)"},
				{"takes_int(v);", "run: Cannot convert 'E' implicitly: operator int() is explicit; write cast<int>(x)"},
				{"var t = \"x\" + v;", "run: Cannot convert 'E' implicitly: operator string() is explicit; write cast<string>(x)"},
				{"var t = v + \"x\";", "run: Cannot convert 'E' implicitly: operator string() is explicit; write cast<string>(x)"},
			};
			for (const auto& row : dynamic) { check_eq(std::string(row[1]), outcome(cls + row[0]), row[0]); }
			check_eq(std::string("int"), outcome(cls + "string pick(int x) { return \"int\"; } string pick(var x) { return \"var\"; } print(pick(cast<int>(e)));"), "cast picks the overload");
			check_eq(std::string("var"), outcome(cls + "string pick(int x) { return \"int\"; } string pick(var x) { return \"var\"; } print(pick(v));"),
			         "an explicit conversion takes no part in choosing an overload");
		});

		test("an_explicit_constructor_never_converts_implicitly", [this]() {
			const std::string cls = "class Money { int cents = 0; Money() {} explicit Money(int c) { cents = c; } } "
			                        "function takes(Money m) { return m.cents; } class Wallet { Money held; } ";
			check_eq(std::string("5 6 7 8 9 10"), outcome(cls + "Money a = Money(5); Money b = cast<Money>(6); Money c(7); Money d{8}; auto e = new Money(9); auto f = make_shared<Money>(10); "
			                                             "print(a.cents, \" \", b.cents, \" \", c.cents, \" \", d.cents, \" \", e.cents, \" \", f.cents);"), "direct construction");
			const char* refused[] = {"Money m = 5;", "Money m; m = 5;", "takes(5);", "function give() -> Money { return 5; }", "Wallet w; w.held = 5;"};
			for (const char* row : refused) {
				const std::string got = outcome(cls + row);
				check_true(got.find("load: ") == 0 && got.find("Money(int) is explicit; write Money(x)") != std::string::npos, std::string(row) + " -> " + got);
			}
			check_eq(std::string("run: Cannot convert 'int' implicitly: Money(int) is explicit; write Money(x)"), outcome(cls + "var five = 5; Money m = five;"), "from a var");
			check_eq(std::string("run: Cannot convert 'int' implicitly: Money(int) is explicit; write Money(x)"), outcome(cls + "var five = 5; takes(five);"), "an argument from a var");
			check_eq(std::string("float"), outcome("class P { P() {} explicit P(int c) {} } string pick(P p) { return \"P\"; } string pick(float f) { return \"float\"; } print(pick(5));"),
			         "an explicit constructor takes no part in choosing an overload");
			check_eq(std::string("P"), outcome("class P { P() {} P(int c) {} } string pick(P p) { return \"P\"; } string pick(string s) { return \"string\"; } print(pick(5));"),
			         "a converting constructor still chooses its overload");
			check_eq(std::string("4"), outcome("class D { int n = 0; D() {} D(int a, int unused = 0) { n = a; } } D d = D(4); print(d.n);"), "a defaulted parameter's opt-out still holds");
			check_eq(std::string("0 3"), outcome("class W { int a = 0; int b = 0; explicit W() {} explicit W(int x, int y) { a = x; b = y; } } W w; W v{1, 3}; print(w.a, \" \", v.b);"),
			         "explicit on a constructor that does not convert");
		});

		// a call converts an argument for a by-value or const T& parameter by K(argument): a constructor's T& binds what the argument names
		test("a_converting_constructors_reference_binds_what_the_argument_names", [this]() {
			struct kind { const char* type; const char* init; const char* write; const char* shown; const char* after; };   // `after`: what n writes leave, for n of 0, 3, 6 and 9
			const kind kinds[] = {
				{"string", "\"a\"", "x += \"b\";", "V.length()", "1 4 7 10"},
				{"string", "\"a\"", "x = x + \"cd\";", "V.length()", "1 7 13 19"},
				{"int", "1", "x += 1;", "V", "1 4 7 10"},
				{"float", "1.0", "x = x + 2.0;", "int(V)", "1 7 13 19"},
				{"array<int>", "[1]", "x.push(2);", "V.size()", "1 4 7 10"},
				{"array<int>", "[1]", "x = [x[0] + 1];", "V[0]", "1 4 7 10"},
				{"map<string, int>", "{\"a\": 1}", "x[\"a\"] += 1;", "V[\"a\"]", "1 4 7 10"},
				{"map<string, int>", "{\"a\": 1}", "x = {\"a\": x[\"a\"] + 1};", "V[\"a\"]", "1 4 7 10"},
				{"E", "E::a", "x = cast<E>(int(x) + 1);", "int(V)", "0 3 6 9"},
				{"C", "C()", "x.v += 1;", "V.v", "1 4 7 10"},
				{"shared_ptr<C>", "make_shared<C>()", "int was = x->v; x = make_shared<C>(); x->v = was + 1;", "V->v", "1 4 7 10"},
			};
			struct source { const char* spelled; const char* named; };
			const source sources[] = {{"l", "l"}, {"r", "l"}, {"p", "p"}, {"g", "g"}, {"o.f", "o.f"}, {"h.f", "h.f"}, {"os[1].f", "os[1].f"}, {"xs[0]", "xs[0]"}, {"xs[i % 1]", "xs[0]"},
			                          {"ms[\"k\"]", "ms[\"k\"]"}, {"ref()", "g"}, {"o.at()", "o.f"}, {"C2::s", "C2::s"}};
			const char* calls[] = {"take(S);", "both(S, other());", "both(S, S2());", "views(S);", "w.take(S);", "W::st(S);", "fn(S);", "W made(S);", "make_shared<W>(S);"};
			for (const kind& k : kinds) {
				const auto shown = [&k](const std::string& of) { std::string s = k.shown; s.replace(s.find('V'), 1, of); return s; };
				const std::string t = k.type;
				std::string code = "enum E { a, b, c, d, e, f, g, h, i, j } class C { int v = 1; } class K { K(" + t + "& x) { " + k.write + " } } "
				                   "class C2 { static " + t + " s = " + k.init + "; } class O { " + t + " f = " + k.init + "; " + t + "& at() { return f; } } "
				                   "class W { W() {} W(K k) {} void take(K k) {} static void st(K k) {} } "
				                   "void take(K k) {} void both(K k, int n) {} void views(const K& k) {} int other() { return 1; } int S2() { return 2; } var fn = [](K k) {}; W w; "
				                   + t + " g = " + k.init + "; " + t + "& ref() { return g; } O o; shared_ptr<O> h = make_shared<O>(); array<O> os = [O(), O()]; array<" + t + "> xs = []; map<string, " + t + "> ms; ";
				std::string runs, want;
				size_t n = 0;
				for (const source& s : sources) {
					for (const char* call : calls) {
						std::string body = call;
						body.replace(body.find('S'), 1, s.spelled);
						if (body[0] == 'W' && body[1] == ':') { body = std::string("W::st(") + s.spelled + ");"; }
						const std::string fn = "t" + std::to_string(n++);
						code += "string " + fn + "(" + t + "& p) { " + t + " l = " + k.init + "; " + t + "& r = l; string seen = to_string(" + shown(s.named) + "); "
						        "for (int turn = 0; turn < 9; ++turn) { int i = turn; " + body + " if (turn % 3 == 2) { seen += \" \" + to_string(" + shown(s.named) + "); } } return seen; } ";
						runs += "{ g = " + std::string(k.init) + "; o.f = " + k.init + "; h.f = " + k.init + "; os[1].f = " + k.init + "; xs = [" + k.init + "]; ms[\"k\"] = " + k.init + "; C2::s = " + k.init + "; " + t + " a = " + k.init + "; " +
						        "string got = " + fn + "(a); if (got != \"" + k.after + "\") { print(\"" + s.spelled[0] + " " + std::to_string(n - 1) + ": \" + got); } } ";
					}
				}
				check_eq(std::string(), outcome(code + runs), t + " | " + k.write);
			}
		});

		// `k = e` stores K(e): the constructor binds what e names. `K k = e` and `return e` convert a copy
		test("a_store_converts_the_place_and_a_declaration_and_a_return_a_copy", [this]() {
			struct kind { const char* type; const char* init; const char* write; const char* shown; const char* once; const char* twice; };
			const kind kinds[] = {
				{"string", "\"a\"", "x += \"b\";", "V.length()", "2", "3"}, {"int", "1", "x += 1;", "V", "2", "3"}, {"float", "1.0", "x += 1.0;", "int(V)", "2", "3"},
				{"array<int>", "[1]", "x.push(2);", "V.size()", "2", "3"}, {"map<string, int>", "{\"a\": 1}", "x[\"a\"] += 1;", "V[\"a\"]", "2", "3"},
				{"E", "E::a", "x = cast<E>(int(x) + 1);", "int(V) + 1", "2", "3"}, {"C", "C()", "x.v += 1;", "V.v", "2", "3"},
				{"shared_ptr<C>", "make_shared<C>()", "int was = x->v; x = make_shared<C>(); x->v = was + 1;", "V->v", "2", "3"},
			};
			const char* sources[] = {"l", "r", "p", "g", "o.f", "h.f", "os[1].f", "xs[0]", "xs[i - 1]", "ms[\"k\"]", "ref()", "o.at()", "C2::s"};
			const char* named[] = {"l", "l", "p", "g", "o.f", "h.f", "os[1].f", "xs[0]", "xs[0]", "ms[\"k\"]", "g", "o.f", "C2::s"};
			for (const kind& k : kinds) {
				const std::string t = k.type;
				std::string code = "enum E { a, b, c, d } class C { int v = 1; } class K { int n = 0; K() {} K(" + t + "& x) { " + k.write + " n = 1; } } "
				                   "class C2 { static " + t + " s = " + k.init + "; } class O { " + t + " f = " + k.init + "; " + t + "& at() { return f; } } class T { K k; void set(" + t + "& e) { k = e; this.k = e; } } "
				                   + t + " g = " + k.init + "; " + t + "& ref() { return g; } O o; shared_ptr<O> h = make_shared<O>(); array<O> os = [O(), O()]; array<" + t + "> xs = []; map<string, " + t + "> ms; ";
				std::string runs;
				for (size_t s = 0; s < std::size(sources); ++s) {
					std::string shown = k.shown;
					shown.replace(shown.find('V'), 1, named[s]);
					const std::string e = sources[s], id = std::to_string(s);
					code += "K back" + id + "(" + t + "& p, " + t + "& l) { int i = 1; return " + (e == "r" ? "l" : e) + "; } "
					        "string t" + id + "(" + t + "& p) { " + t + " l = " + k.init + "; " + t + "& r = l; int i = 1; string seen = \"\"; int made = 0; "
					        "K d = " + e + "; made += d.n; seen += to_string(" + shown + "); K b = back" + id + "(p, l); made += b.n; seen += to_string(" + shown + "); "
					        "K k; k = " + e + "; made += k.n; seen += to_string(" + shown + "); T t; t.k = " + e + "; made += t.k.n; return seen + to_string(" + shown + ") + \" \" + to_string(made); } ";
					runs += "{ g = " + std::string(k.init) + "; o.f = " + k.init + "; h.f = " + k.init + "; os[1].f = " + k.init + "; xs = [" + k.init + "]; ms[\"k\"] = " + k.init + "; C2::s = " + k.init + "; " + t + " a = " + k.init +
					        "; string got = t" + id + "(a); if (got != \"11" + k.once + k.twice + " 4\") { print(\"" + id + ": \" + got); } } ";
				}
				runs += "{ T t; " + t + " e = " + k.init + "; t.set(e); if (" + std::string(k.shown).replace(std::string(k.shown).find('V'), 1, "e") + " != " + k.twice + ") { print(\"a method's own field\"); } } ";
				check_eq(std::string(), outcome(code + runs), t);
			}
		});

		test("a_store_the_class_answers_itself_constructs_nothing", [this]() {
			check_eq(std::string("5 2"), outcome("class K { int n = 0; K() {} K(int& x) { x += 1; n = x; } void operator=(int v) { n = 2; } } int e = 5; K k; k = e; print(e, \" \", k.n);"), "operator=(int)");
			check_eq(std::string("6 6"), outcome("namespace ns { class K { int n = 0; K() {} K(int& x) { x += 1; n = x; } } void put(K& k, int& e) { k = e; } } int e = 5; ns::K k; ns::put(k, e); print(e, \" \", k.n);"), "a class of a namespace");
			check_eq(std::string("6 6"), outcome("class Q { class Z { int n = 0; Z() {} Z(int& x) { x += 1; n = x; } } } int e = 5; Q::Z k; k = e; print(e, \" \", k.n);"), "a nested class");
			check_eq(std::string("6 6"), outcome("class K { int n = 0; K() {} K(int& x) { x += 1; n = x; } } void put(K& k, int& e) { int K = 1; k = e; } int e = 5; K k; put(k, e); print(e, \" \", k.n);"), "a local of the class's name");
			check_eq(std::string("5 5 6"), outcome("class K { int n = 0; K() {} K(int& x) { x += 1; n = x; } explicit K(string& s) { s += \"x\"; } } int e = 5; K a; { K b = e; print(e, \" \", e, \" \", b.n); }"), "a declaration");
			check_eq(std::string("run: Cannot pass non-lvalue to reference parameter 'x' of 'K'"), outcome("class K { K() {} K(int& x) { x += 1; } } K k; k = 5;"), "a literal");
		});

		test("a_converting_constructors_reference_binds_a_methods_own_field", [this]() {
			check_eq(std::string("ab abb abbb abbbb"), outcome("class K { K(string& x) { x += \"b\"; } } void take(K k) {} void both(K k, int n) {} int one() { return 1; } "
			         "class O { string f = \"a\"; void go() { take(f); string s = f; take(this.f); s += \" \" + f; both(f, one()); s += \" \" + f; both(this.f, one()); print(s + \" \" + f); } } O o; o.go();"), "a string field");
			check_eq(std::string("2 3 4 5"), outcome("class K { K(array<int>& x) { x.push(7); } } void take(K k) {} void both(K k, int n) {} int one() { return 1; } "
			         "class O { array<int> f = [1]; string all() { string s = \"\"; take(f); s += to_string(f.size()); take(this.f); s += \" \" + to_string(f.size()); "
			         "both(f, one()); s += \" \" + to_string(f.size()); both(this.f, one()); return s + \" \" + to_string(f.size()); } } O o; print(o.all());"), "an array field");
		});

		test("a_conversion_with_a_reference_runs_after_every_argument_is_taken", [this]() {
			const std::string cls = "string log = \"\"; class K { string got; K(string& x) { log += \"K\"; got = x; x += \"!\"; } } class L { int got = 0; L(int& x) { log += \"L\"; got = x; x = 0; } } "
			                        "string s = \"a\"; int n = 4; string& name() { log += \"s\"; return s; } int& count() { log += \"n\"; return n; } "
			                        "string& edit() { log += \"e\"; s += \"e\"; return s; } int put() { s = \"new\"; return 7; } "
			                        "string two(K k, L l) { return k.got + to_string(l.got); } string later(K k, int v) { return k.got + to_string(v); } string pair(K a, K b) { return a.got + \" \" + b.got; } ";
			check_eq(std::string("a4 snKL a! 0"), outcome(cls + "string r = two(name(), count()); print(r, \" \", log, \" \", s, \" \", n);"), "two conversions");
			check_eq(std::string("new7 new!"), outcome(cls + "string r = later(s, put()); print(r, \" \", s);"), "the later argument writes the variable");
			check_eq(std::string("ae ae! eK ae!!"), outcome(cls + "string r = pair(s, edit()); print(r, \" \", \"eK\", \" \", s);"), "both name one string");
			check_eq(std::string("a7 new x"), outcome(cls + "string by(string v, L l) { return v + to_string(l.got); } int q = 7; int& late() { s = \"new\"; return q; } string r = by(s, late()); print(r, \" \", s, \" x\");"), "a by-value string is taken ahead of it");
		});

		test("a_converting_constructors_reference_refuses_a_const_and_a_temporary", [this]() {
			const std::string cls = "class K { K(int& x) { x += 1; } } class S { S(string& x) { x += \"!\"; } } class A { A(array<int>& x) { x.push(1); } } class R { int n = 0; R(int& x) { n = x; } } class M { int n = 0; M(const string& x) { n = x.length(); } } "
			                        "void k(K v) {} void s(S v) {} void a(A v) {} int r(R v) { return v.n; } int m(M v) { return v.n; } void kc(const K& v) {} int one() { return 1; } array<int> made() { return [1]; } ";
			check_eq(std::string("run: Cannot pass non-lvalue to reference parameter 'x' of 'K'"), outcome(cls + "k(5);"), "a literal");
			check_eq(std::string("run: Cannot pass non-lvalue to reference parameter 'x' of 'K'"), outcome(cls + "k(one());"), "a call's value");
			check_eq(std::string("run: Cannot pass int to parameter 'v' of 'kc' (declared K&)"), outcome(cls + "kc(one());"), "a const T&");
			check_eq(std::string("run: Cannot pass non-lvalue to reference parameter 'x' of 'A'"), outcome(cls + "a(made());"), "an array");
			check_eq(std::string("done"), outcome(cls + "s(\"text\"); print(\"done\");"), "a string& takes a writable temporary");
			check_eq(std::string("5 6 4"), outcome(cls + "const int c = 5; const string t = \"four\"; print(r(c), \" \", r(6), \" \", m(t));"), "a constructor that only reads");
			for (const char* row : {"const int c = 5; k(c);", "const string c = \"c\"; s(c);", "const array<int> c = [1]; a(c);", "const int c = 5; kc(c);", "class O { int f = 1; } const O c; k(c.f);", "const array<int> c = [1]; k(c[0]);",
			                        "const string c = \"c\"; int two(S v, int n) { return n; } two(c, one());", "class O { int f = 1; void go() { k(f); } } const O c; c.go();",
			                        "class T { } class H { H(shared_ptr<T>& x) { x = null; } } void h(H v) {} const shared_ptr<T> c = make_shared<T>(); h(c);"}) {
				const std::string got = outcome(cls + row);
				check_true(got.find("const 'c'") != std::string::npos || got.find("'c' is const") != std::string::npos, std::string(row) + " -> " + got);
			}
		});

		// a function's name has no place to bind: the constructor that takes the function converts it, beside one that takes a T&
		test("a_function_s_name_converts_where_another_constructor_takes_a_reference", [this]() {
			const std::string cls = "class G { int n = 0; G(string& s) { s += \"x\"; n = 1; } G(function<int()> f) { n = f(); } } namespace ns { int eight() { return 8; } } "
			                        "int seven() { return 7; } int one() { return 1; } int g(G v) { return v.n; } int two(G v, int k) { return v.n + k; } ";
			check_eq(std::string("7 8 8 9 9 7"), outcome(cls + "function<int()> held = seven; print(g(seven), \" \", two(seven, one()), \" \", g(ns::eight), \" \", two(ns::eight, one()), \" \", g([]() { return 9; }), \" \", g(held));"), "names");
		});

		test("a_conversion_binds_a_parallel_bodys_own_local", [this]() {
			const std::string cls = "class K { int n = 0; K(string& x) { x += \"b\"; n = x.length(); } } int take(K k) { return k.n; } string g = \"a\"; array<int> out = [0, 0, 0, 0]; ";
			check_eq(std::string("[8, 8, 8, 8]"), outcome(cls + "parallel_for (int i = 0; i < 4; ++i) { string l = \"z\"; out[i] = take(l) + take(l) + l.length(); } print(out);"), "a local");
			const std::string got = outcome(cls + "parallel_for (int i = 0; i < 4; ++i) { out[i] = take(g); }");
			check_true(got.find("argument passes enclosing state 'g' to reference parameter 'x' of 'K', which writes it") != std::string::npos, got);
		});

		test("a_jaibite_keeps_the_spelling_and_explicit", [this]() {
			auto author = make_engine();
			stdlib::register_all(author);
			jai::jaibite bite = author->jaibite(
				"class J { int n = 4; J() {} explicit J(int a) { n = a; } explicit operator int() { return n; } operator string() { return \"J\"; } } "
				"J j; var v = j; array<string> names = []; for (auto& m : reflect::methods(\"J\")) { names.push(m[\"name\"]); } "
				"string refused = \"\"; try { int x = v; } catch (e) { refused = e; } "
				"string ctor = \"\"; var five = 5; try { J k = five; } catch (e) { ctor = e; } "
				"to_string(names) + \"|\" + refused + \"|\" + ctor + \"|\" + to_string(cast<int>(j));");
			check_eq(std::string("[\"operator int\", \"operator string\"]|Cannot convert 'J' implicitly: operator int() is explicit; write cast<int>(x)|"
			                     "Cannot convert 'int' implicitly: J(int) is explicit; write J(x)|4"), author->execute(bite).to_string(), "the bite, read back");
		});

		test("explicit_qualifies_a_constructor_or_a_conversion_operator", [this]() {
			check_eq(std::string("load: explicit qualifies a constructor or a conversion operator; to_int() converts implicitly: declare explicit operator int()"),
			         outcome("class B { explicit int to_int() { return 1; } }"), "a to_int() method");
			check_eq(std::string("load: explicit qualifies a constructor or a conversion operator"), outcome("class B { explicit void go() {} }"), "a method");
			check_eq(std::string("load: explicit qualifies a constructor or a conversion operator"), outcome("class B { explicit int n = 0; }"), "a field");
		});
	}
};

}

using conversion_operator_tests = jai::foundry::tests::conversion_operator_tests;
FOUNDRY_REGISTER(conversion_operator_tests)
