// An operator or a conversion is a method for const purposes (docs/site/guide/03-value-semantics.html "const"): one whose body writes
// its receiver is refused on a const value at load, where the checker types the path; an operator's non-const reference parameter
// refuses a const argument as a function's does. A use through a var is not judged. Every test runs on the backend the runner selected.

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace const_operator_hosts {
	struct probe {
		int64_t n = 0;
	};
	struct pholder {
		probe inner;
	};
}

namespace jai::foundry::tests {

namespace {

struct const_run {
	std::string output;
	std::string error;
};

const_run run_const(const std::string& source, bool bind_probe = false) {
	auto e = make_engine();
	stdlib::register_all(*e);
	if (bind_probe) {
		using const_operator_hosts::probe;
		dynamic_binder<probe>(*e, "Probe")
			.constructor<>()
			.property("n", &probe::n)
			.method("+", [](probe& a_self, int64_t a_by) { a_self.n += a_by; return a_self.n; })
			.method("-", [](const probe& a_self, int64_t a_by) { return a_self.n - a_by; })
			.method("[]", [](probe& a_self, int64_t a_at) -> int64_t { return a_self.n + a_at; })
			.method("bump", [](probe& a_self) { a_self.n += 1; })
			.method("get", [](const probe& a_self) { return a_self.n; })
			.method("to_float", [](probe& a_self) { return static_cast<double>(a_self.n); })
			.build();
		dynamic_binder<const_operator_hosts::pholder>(*e, "PHolder").constructor<>().property("inner", &const_operator_hosts::pholder::inner).build();
		e->add_function("shared_probe", []() { return std::make_shared<probe>(); });
		e->add_function("kept_probe", []() -> probe& {
			static probe kept;
			return kept;
		});
	}
	auto out = std::make_shared<std::ostringstream>();
	e->set_output_stream(out);
	const_run r;
	try {
		e->execute(source);
	} catch (const std::exception& ex) {
		r.error = ex.what();
	}
	r.output = out->str();
	return r;
}

bool has_text(const std::string& haystack, std::string_view needle) { return haystack.find(needle) != std::string::npos; }

// Counter's operators and conversions all write the object they run on (the owner's samples)
const char* const k_counter = R"JS(class Counter {
    int n = 0;
    Counter(int v) { n = v; }
    Counter operator+(const Counter& o) { n += 100; return Counter(n + o.n); }
    bool operator==(const Counter& o) { n = -1; return true; }
    Counter operator-() { n = 999; return Counter(0 - n); }
    string to_string() { n = 42; return "counter"; }
    int to_int() { n = 7; return n; }
    void bump() { n += 1; }
}
)JS";

}   // namespace

class const_operator_tests : public suite {
public:
	const_operator_tests() : suite("Const Operators") {}

	void refused(const std::string& source, const std::string& text) {
		const auto r = run_const(source);
		check_true(has_text(r.error, "static check failed") && has_text(r.error, text), source + " -> " + r.error);
	}
	void prints(const std::string& source, const std::string& expected, bool bind_probe = false) {
		const auto r = run_const(source, bind_probe);
		check_eq(std::string(""), r.error, source);
		check_eq(expected, r.output, source);
	}

	void forge_tests() override {
		// The owner's samples: each wrote a const object's field through an operator or a conversion
		test("a_writing_operator_or_conversion_refuses_a_const_at_load", [this]() {
			const std::string counter = k_counter;
			refused(counter + "void f(const Counter& c) { Counter d = c + Counter(1); }\nCounter a = Counter(5); f(a); print(a.n);",
			        "error: cannot call 'operator+' on 'c': 'c' is const and 'operator+' writes its receiver (line 4) (declared at 11:6)");
			refused(counter + "void f(const Counter& c) { bool b = c == Counter(1); }\nCounter a = Counter(5); f(a); print(a.n);",
			        "error: cannot call 'operator==' on 'c': 'c' is const and 'operator==' writes its receiver (line 5)");
			refused(counter + "void f(const Counter& c) { Counter d = -c; }\nCounter a = Counter(5); f(a); print(a.n);",
			        "error: cannot call 'operator-' on 'c': 'c' is const and 'operator-' writes its receiver (line 6)");
			refused(counter + "void f(const Counter& c) { int i = c; }\nCounter a = Counter(5); f(a); print(a.n);",
			        "error: cannot call 'to_int' on 'c': 'c' is const and 'to_int' writes its receiver (line 8)");
			refused(counter + "class User { void use(const Counter& c) { Counter d = c + Counter(1); } }\nCounter a = Counter(5); User u; u.use(a); print(a.n);",
			        "error: cannot call 'operator+' on 'c': 'c' is const and 'operator+' writes its receiver (line 4) (declared at 11:19)");
			refused(counter + "const Counter a = Counter(5); Counter d = a + Counter(1); print(a.n);",
			        "error: cannot call 'operator+' on 'a': 'a' is const and 'operator+' writes its receiver (line 4) (declared at 11:15)");
			refused(counter + "class Box { int v = 0; Box operator+(Counter& o) { o.n = 55; return Box(); } }\nvoid f(const Counter& c) { Box b; Box r = b + c; }\nCounter a = Counter(5); f(a); print(a.n);",
			        "error: 'operator+' writes through parameter 'o' (line 11); 'c' is const (declared at 12:6)");
		});

		// what an operator hands back by reference is a part of the const, as what a method hands back is: refused at load, at run time through a var
		test("a_part_an_operator_hands_back", [this]() {
			const std::string given = R"JS(class L { int n = 0; void bump() { n += 1; } int get() { return n; } }
L out;
class M { int x = 1; L leaf; array<L> ls = [L()]; M& self() { return this; } M& operator<<(int k) { return this; } L& operator+(int k) { return leaf; } L& operator-() { return leaf; } L& operator[](int i) { return ls[i]; } L& operator()(int k) { return leaf; } L operator*(int k) { return leaf; } L& operator/(int k) { return out; } void bump() { x += 1; } }
class Box { M mm; array<M> ms = [M()]; }
class Far { L leaf; L& operator[](int i) { return out; } L& operator+(int k) { return leaf; } } class Farther : Far { L& operator+(int k) override { return out; } }
void growl(L& l) { l.n += 1; } int look(const L& l) { return l.n; } void lend(const auto& p) { (p + 1).n = 5; }
const M cm; const var cv = M(); const Box cb; const array<M> cms = [M()]; const var cvs = [M(), M()]; const Far cf; M m; bool c = true; int i = 0;
)JS";
			for (const auto& [use, text] : std::vector<std::pair<std::string, std::string>>{
				{ "(cm << 1).bump();", "cannot call 'bump' on '(cm << 1)': 'cm' is const and 'bump' writes its receiver (line 3)" },
				{ "(cm << 1).x = 5;", "cannot assign to '(cm << 1).x': 'cm' is const" },
				{ "(cm + 1).n += 5;", "cannot assign to '(cm + 1).n': 'cm' is const" },
				{ "++(cm + 1).n;", "cannot assign to '(cm + 1).n': 'cm' is const" },
				{ "(-cm).n = 5;", "cannot assign to '(-cm).n': 'cm' is const" },
				{ "cm[0].n = 5;", "cannot assign to 'cm[0].n': 'cm' is const" },
				{ "cm[0].bump();", "cannot call 'bump' on 'cm[0]': 'cm' is const and 'bump' writes its receiver (line 1)" },
				{ "cm[0] = L();", "cannot assign to 'cm[0]': 'cm' is const" },
				{ "cm(1).n = 5;", "cannot assign to 'cm(...).n': 'cm' is const" },
				{ "cm(1).bump();", "cannot call 'bump' on 'cm(...)': 'cm' is const and 'bump' writes its receiver (line 1)" },
				{ "growl(cm + 1);", "'growl' writes through parameter 'l' (line 6); 'cm' is const" },
				{ "growl(cm[0]);", "'growl' writes through parameter 'l' (line 6); 'cm' is const" },
				{ "growl(cm(1));", "'growl' writes through parameter 'l' (line 6); 'cm' is const" },
				{ "L& r = cm + 1;", "cannot bind 'r' (declared L&) to '(cm + 1)' of const 'cm'; declare it const L& or auto&" },
				{ "L& r = cm[0];", "cannot bind 'r' (declared L&) to 'cm[0]' of const 'cm'; declare it const L& or auto&" },
				{ "auto& r = cm + 1; r.n = 5;", "cannot assign to 'r.n': 'r' is const" },
				{ "((cm << 1) + 1).n = 5;", "cannot assign to '((cm << 1) + 1).n': 'cm' is const" },
				{ "(cm << 1)[0].bump();", "cannot call 'bump' on '(cm << 1)[0]': 'cm' is const and 'bump' writes its receiver (line 1)" },
				{ "(cm.self() + 1).n = 5;", "cannot assign to '(cm.self(...) + 1).n': 'cm' is const" },
				{ "(cm << 1).self().x = 5;", "cannot assign to '(cm << 1).self(...).x': 'cm' is const" },
				{ "(cb.ms[0] + 1).n = 5;", "cannot assign to '(cb.ms[0] + 1).n': 'cb' is const" },
				{ "cb.mm[0].n = 5;", "cannot assign to 'cb.mm[0].n': 'cb' is const" },
				{ "cb.ms[0][0].n = 5;", "cannot assign to 'cb.ms[0][0].n': 'cb' is const" },
				{ "(c ? cm : m)[0].n = 5;", "cannot assign to '(c ? cm : m)[0].n': 'cm' is const" },
				{ "(cms.back() + 1).bump();", "cannot call 'bump' on '(cms.back(...) + 1)': 'cms' is const and 'bump' writes its receiver (line 1)" },
				{ "const M& rm = m; (rm + 1).n = 5;", "cannot assign to '(rm + 1).n': 'rm' is const" } }) {
				refused(given + use, text);
			}
			for (const auto& [use, text] : std::vector<std::pair<std::string, std::string>>{
				{ "(cv << 1).x = 5;", "Cannot assign to '(cv << 1).x': it is read-only ('cv' is const)" },
				{ "(cv + 1).bump();", "Cannot call 'bump' on '(cv + 1)': 'cv' is const and 'bump' writes its receiver" },
				{ "(cv + 1).n += 2;", "Cannot assign to '(cv + 1).n': it is read-only ('cv' is const)" },
				{ "(-cv).n = 5;", "Cannot assign to '(-cv).n': it is read-only ('cv' is const)" },
				{ "cv[0].n = 5;", "Cannot assign to 'cv[0].n': it is read-only ('cv' is const)" },
				{ "cv[0].bump();", "Cannot call 'bump' on 'cv[0]': 'cv' is const and 'bump' writes its receiver" },
				{ "cv[0] = L();", "Cannot assign to 'cv[0]': it is read-only ('cv' is const)" },
				{ "cv(1).n = 5;", "Cannot assign to 'cv(...).n': it is read-only ('cv' is const)" },
				{ "growl(cv + 1);", "Cannot pass '(cv + 1)' of const 'cv' to parameter 'l' of 'growl': 'growl' writes through it (line 6)" },
				{ "growl(cv[0]);", "Cannot pass 'cv[0]' of const 'cv' to parameter 'l' of 'growl': 'growl' writes through it (line 6)" },
				{ "L& r = cv + 1;", "Cannot bind 'r' (declared L&) to '(cv + 1)' of const 'cv'; declare it const L& or auto&" },
				{ "L& r = cv[0];", "Cannot bind 'r' (declared L&) to 'cv[0]' of const 'cv'; declare it const L& or auto&" },
				{ "auto& r = cv + 1; r.n = 5;", "Cannot assign to 'r.n': it is read-only ('r' is const)" },
				{ "auto& r = cv[0]; r.n = 5;", "Cannot assign to 'r.n': it is read-only ('r' is const)" },
				{ "((cv << 1) + 1).n = 5;", "Cannot assign to '((cv << 1) + 1).n': it is read-only ('cv' is const)" },
				{ "(cv << 1)[0].bump();", "Cannot call 'bump' on '(cv << 1)[0]': 'cv' is const and 'bump' writes its receiver" },
				{ "(cvs[0] + 1).n = 5;", "Cannot assign to '(cvs[0] + 1).n': it is read-only ('cvs' is const)" },
				{ "cvs[0][0].n = 5;", "Cannot assign to 'cvs[0][0].n': it is read-only ('cvs' is const)" },
				{ "(cvs[i + 1] + 1).bump();", "Cannot call 'bump' on '(cvs[...] + 1)': 'cvs' is const and 'bump' writes its receiver" },
				{ "cvs[i + 1][0].n = 5;", "Cannot assign to 'cvs[...][0].n': it is read-only ('cvs' is const)" },
				{ "cv[i + 0].n = 5;", "Cannot assign to 'cv[...].n': it is read-only ('cv' is const)" },
				{ "lend(m);", "Cannot assign to '(p + 1).n': it is read-only ('p' is const)" } }) {
				const auto r = run_const(given + use);
				check_true(!has_text(r.error, "static check failed") && has_text(r.error, text), use + " -> " + r.error);
			}
			// a read, a copy, a value the operator returns, and an object that is no part of the const
			prints(given + "print((cm << 1).x, (cm + 1).n, (-cm).n, cm[0].n, cm(1).n, (cm + 1).get(), cm[0].get(), look(cm + 1), look(cm[0]), (cv << 1).x, (cv + 1).get(), cv[0].get(), cv(1).get(), look(cv + 1), look(cv[0]));", "100000000100000\n");
			prints(given + "const L& r = cm + 1; auto& q = cm[0]; auto& p = cv + 1; L own = cm + 1; own.n = 7; var held = cv[0]; held.n = 8; print(r.n, q.n, p.n, own.n, held.n, cm.leaf.n, cv.ls[0].n);", "0007800\n");
			prints(given + "(cm * 1).bump(); (cv * 1).bump(); print(cm.leaf.n, cv.leaf.n);", "00\n");
			prints(given + "(cm / 1).n = 5; (cv / 1).n += 1; growl(cm / 1); L& r = cm / 1; r.n += 1; print(out.n);", "8\n");
			prints(given + "cf[0].n = 5; cf[0].bump(); growl(cf[0]); L& r = cf[0]; r.n += 1; auto& q = cf[0]; q.n += 1; print(out.n, \" \"); cf[0] = L(); print(out.n);", "9 \n0\n");
			prints(given + "void add(const Far& f) { (f + 1).n += 1; } Farther far; add(far); print(out.n);", "1\n");   // an override may hand back another object
		});

		// A double-quoted "${c}" is text, never spliced; a template's splice and every text a value is printed as run to_string
		test("a_text_runs_to_string_and_a_quoted_dollar_is_text", [this]() {
			const std::string counter = k_counter;
			prints(counter + "void f(const Counter& c) { string s = \"${c}\"; print(s); }\nCounter a = Counter(5); f(a); print(a.n);", "${c}\n5\n");
			const std::string text = "error: cannot call 'to_string' on 'c': 'c' is const and 'to_string' writes its receiver (line 7)";
			for (const char* use : { "string s = `${c}`;", "string s = `${c:>8}`;", "print(c);", "print(\"{}\", c);", "string s = format(\"{}\", c);",
			                         "string s = vformat(\"{}\", c);", "string s = format_value(c, \">8\");", "string s = to_string(c);", "string s = c;",
			                         "string s = \"x\" + c;", "string s = c + \"x\";", "const string& s = c;" }) {
				refused(counter + "void f(const Counter& c) { " + use + " }\nCounter a = Counter(5); f(a);", text);
			}
			// an overload that takes the const as it is runs ahead of one its conversion would reach, whichever comes first
			prints(counter + "int f(var v) { return 1; } int f(const string& s) { return 2; } const Counter a = Counter(5); print(f(a), a.n);", "15\n");
			prints(counter + "int f(const string& s) { return 2; } int f(var v) { return 1; } const Counter a = Counter(5); print(f(a), a.n);", "15\n");
		});

		// Every typed slot a class value converts into, and every condition
		test("a_conversion_into_any_typed_slot_or_a_condition", [this]() {
			const std::string cls = R"JS(class C {
    int n = 0;
    int to_int() { n = 7; return n; }
    float to_float() { n = 8; return 1.5; }
    bool to_bool() { n = 9; return true; }
}
class Holder { int v = 0; }
int take(int x) { return x; }
)JS";
			const std::string to_int = "is const and 'to_int' writes its receiver (line 3)";
			const std::string to_bool = "is const and 'to_bool' writes its receiver (line 5)";
			for (const char* use : { "take(c);", "int i = 0; i = c;", "int i = cast<int>(c);", "int i = int(c);", "Holder h; h.v = c;",
			                         "array<int> xs = [0]; xs[0] = c;", "const int& i = c;" }) {
				refused(cls + "void f(const C& c) { " + use + " }", to_int);
			}
			refused(cls + "int f(const C& c) { return c; }", to_int);
			refused(cls + "void f(const C& c) { float x = c; }", "is const and 'to_float' writes its receiver (line 4)");
			for (const char* use : { "if (c) { }", "while (c) { break; }", "for (; c;) { break; }", "bool b = !c;", "int x = c ? 1 : 2;",
			                         "bool b = c && true;", "bool b = false || c;", "bool b = c;", "const bool& b = c;" }) {
				refused(cls + "void f(const C& c) { " + use + " }", to_bool);
			}
		});

		// A conversion declared as C++ spells it is named so; subscripts and call operators take their C++ names
		test("the_text_names_the_method_as_declared", [this]() {
			refused("class C { int n = 0; operator int() { n = 7; return n; } }\nvoid f(const C& c) { int i = c; }",
			        "error: cannot call 'operator int' on 'c': 'c' is const and 'operator int' writes its receiver (line 1)");
			refused("class C { int n = 0; int operator[](int i) { n = i; return i; } }\nvoid f(const C& c) { int i = c[3]; }",
			        "error: cannot call 'operator[]' on 'c': 'c' is const and 'operator[]' writes its receiver (line 1)");
			refused("class C { int n = 0; int operator()(int a) { n = a; return a; } }\nvoid f(const C& c) { int i = c(3); }",
			        "error: cannot call 'operator()' on 'c': 'c' is const and 'operator()' writes its receiver (line 1)");
		});

		// c.x runs _get_x on c: refused where that method called by its name is, in every place a const is read
		test("a_writing_getter_refuses_a_const_at_load", [this]() {
			const std::string cls = "class G { int w = 1; int n = 0; int _get_w() { ++n; return w; } int _get_r() { return n; } int bare() { return w; } int own() { return this.w; } }\n"
			                        "class D : G { int k = 0; } class H { G g; shared_ptr<G> s = new G(); G& at() { return g; } int far() { return g.w; } int by() { return s.w; } }\n";
			const std::string wrote = "is const and '_get_w' writes its receiver (line 1)";
			struct row { const char* use; std::string text; };
			for (const row& r : { row{"void f(const G& c) { int i = c.w; }", "error: cannot call '_get_w' on 'c': 'c' " + wrote}, row{"void f(const G& c) { int i = c._get_w(); }", "'c' " + wrote},
			                      row{"void f(const G c) { print(c.w + 1); }", "'c' " + wrote}, row{"const G c; print(`${c.w}`);", "'c' " + wrote}, row{"const auto c = G(); int i = c.w;", "'c' " + wrote},
			                      row{"void f(const D& c) { int i = c.w; }", "'c' " + wrote}, row{"void f(const H& c) { int i = c.g.w; }", "error: cannot call '_get_w' on 'c.g': 'c' " + wrote},
			                      row{"void f(const array<G>& c) { int i = c[0].w; }", "error: cannot call '_get_w' on 'c[0]': 'c' " + wrote}, row{"void f(array<G> xs) { for (const auto& c : xs) { int i = c.w; } }", "'c' " + wrote},
			                      row{"void f(array<G> xs) { for (const c : xs) { int i = c.w; } }", "'c' " + wrote}, row{"void f(const G& a) { const G& c = a; int i = c.w; }", "'c' " + wrote},
			                      row{"void f(const G& c) { auto g = [c]() { return c.w; }; }", "'c' " + wrote},
			                      row{"void f(const G& c) { int i = c.own(); }", "error: cannot call 'own' on 'c': 'c' is const and 'own' writes its receiver (line 1)"},
			                      row{"void f(const H& c) { int i = c.far(); }", "error: cannot call 'far' on 'c': 'c' is const and 'far' writes its receiver (line 2)"} }) {
				refused(cls + r.use, r.text);
			}
			// a getter that reads, a bare field inside the class, a handle's object, a copy, a var, a warning
			prints(cls + "int f(const G& c) { G copy = c; return c.r * 100 + c.bare() * 10 + copy.w; }\nint g(const H& h) { return h.s.w + h.by(); }\nint v(const var& c) { return c.w; }\n"
			             "G a; H h; print(f(a), \" \", g(h), \" \", a.r); const shared_ptr<G> p = new G(); print(p.w + p.r, \" \", v(a), \" \", a.r);", "11 2 0\n2 1 1\n");
			const auto warned = run_const("[[warn_mode]];\n" + cls + "void f(const G& c) { int i = c.w; }\nG a; f(a); print(a.r);");
			check_eq(std::string(""), warned.error);
			check_eq(std::string("1\n"), warned.output);
		});

		// The right operand's operator answers when the left one's class takes nothing (C++20's reversed candidates)
		test("a_reversed_operator_on_a_const_right_operand", [this]() {
			refused("class V { int n = 0; int operator<=>(int k) { n = k; return 0; } }\nvoid f(const V& v) { bool b = 5 < v; }",
			        "error: cannot call 'operator<=>' on 'v': 'v' is const and 'operator<=>' writes its receiver (line 1)");
			refused("class V { int n = 0; bool operator==(int k) { n = k; return true; } }\nvoid f(const V& v) { bool b = 3 == v; }",
			        "error: cannot call 'operator==' on 'v': 'v' is const and 'operator==' writes its receiver (line 1)");
			// a left operand whose own operator takes the right one runs instead: the const right operand is only its argument
			prints("class V { int n = 0; bool operator==(const V& o) { n = 1; return true; } }\n"
			       "class W { bool operator==(const V& o) { return true; } }\n"
			       "void f(const V& v) { W w; print(w == v); }\nV a; f(a); print(a.n);", "true\n0\n");
			// an operand no overload takes reaches no method: the run time's own text
			const auto r = run_const("class V { int n = 0; int operator<=>(const V& o) { n = 1; return 0; } }\nvoid f(const V& v) { bool b = 5 < v; }\nV a; f(a);");
			check_true(has_text(r.error, "Invalid operands for < operator") && !has_text(r.error, "is const"), r.error);
		});

		// x op= y runs x's operator op=, else x = x op y: a const x is a store; a const y is its argument
		test("a_compound_operator_defined_by_a_writing_plus", [this]() {
			const std::string cls = "class N { int n = 0; N operator+(N& o) { o.n = 3; n += 1; return this; } }\n";
			refused(cls + "void f(const N& c) { c += N(); }", "error: cannot assign to const 'c'");
			refused(cls + "void f(const N& c) { N d; d += c; }", "error: 'operator+' writes through parameter 'o' (line 1); 'c' is const");
			refused("class N { int n = 0; N& operator+=(N& o) { o.n = 3; return this; } }\nvoid f(const N& c) { N d; d += c; }",
			        "error: 'operator+=' writes through parameter 'o' (line 1); 'c' is const");
			prints(cls + "void f(const N& c) { N d; N e; d += e; print(d.n, e.n); }\nN a; f(a); print(a.n);", "13\n0\n");
		});

		// A const loop variable and a structured binding over values of a known class are const values
		test("a_const_loop_variable_or_structured_binding", [this]() {
			const std::string cls = "class N { int n = 0; N operator-() { n = 9; return N(); } bool to_bool() { n = 8; return true; } }\n";
			refused(cls + "void f(array<N> xs) { for (const x : xs) { N y = -x; } }", "error: cannot call 'operator-' on 'x': 'x' is const and 'operator-' writes its receiver (line 1)");
			refused(cls + "void f(array<N> xs) { for (const auto& x : xs) { if (x) { } } }", "error: cannot call 'to_bool' on 'x': 'x' is const and 'to_bool' writes its receiver (line 1)");
			refused(cls + "void f(map<string, N> m) { for (const [k, v] : m) { N y = -v; } }", "error: cannot call 'operator-' on 'v': 'v' is const and 'operator-' writes its receiver (line 1)");
			refused(cls + "void f(map<N, int> m) { for (auto& [k, v] : m) { N y = -k; } }", "error: cannot mutate 'k': map keys are read-only and 'operator-' writes its receiver (line 1)");
			// elements held by handle: the const loop variable is a handle, and the object stays writable
			prints(cls + "array<shared_ptr<N>> hs = [new N()]; for (const h : hs) { N y = -h; } print(hs[0].n);", "9\n");
		});

		// A map orders its key through the class's < or <=>, else its hash(): each runs on the key it is handed
		test("a_const_map_key_orders_through_its_class", [this]() {
			const std::string ordered = "class K { int n = 0; K(int v) { n = v; } int operator<=>(const K& o) { n = 13; return 0; } }\n";
			const std::string hashed = "class H { int n = 0; H(int v) { n = v; } int hash() { n = 14; return 1; } bool operator==(const H& o) { return true; } }\n";
			refused(ordered + "void f(const K& c) { map<K, int> m = {}; m[K(1)] = 1; int x = m[c]; }",
			        "error: cannot call 'operator<=>' on 'c': 'c' is const and 'operator<=>' writes its receiver (line 1)");
			refused(ordered + "void f(const K& c) { map<K, int> m = {}; bool b = m.has(c); }", "'c' is const and 'operator<=>' writes its receiver (line 1)");
			refused(ordered + "void f(const K& c) { map<K, int> m = {}; m[c] = 2; }", "'c' is const and 'operator<=>' writes its receiver (line 1)");
			refused(hashed + "void f(const H& c) { map<H, int> m = {}; m[c] = 2; }",
			        "error: cannot call 'hash' on 'c': 'c' is const and 'hash' writes its receiver (line 1)");
		});

		// What reads stays a read: a reading operator or conversion, a const handle (its object stays writable), a copy
		test("reading_operators_and_handles_still_run", [this]() {
			prints("class V { int x = 1; V(int a) { x = a; } V operator+(const V& o) { return V(x + o.x); } bool operator==(const V& o) { return x == o.x; }\n"
			       "    int to_int() { return x; } bool to_bool() { return x != 0; } string to_string() { return `V${x}`; } }\n"
			       "void f(const V& v) { int i = v; V w = v + V(2); print(i, \" \", w.x, \" \", v == V(1), \" \", v ? 1 : 0, \" \", v, \" \", `${v}`); }\nf(V(1));",
			       "1 3 true 1 V1 V1\n");
			const std::string counter = k_counter;
			prints(counter + "const shared_ptr<Counter> p = new Counter(5); Counter d = p + Counter(1); print(p.n);", "105\n");
			prints(counter + "void f(const Counter& c) { Counter copy = c; Counter d = copy + Counter(1); print(copy.n); }\nCounter a = Counter(5); f(a); print(a.n);",
			       "105\n5\n");
		});

		// The documented gap: const is judged at load, so a use the checker cannot type (through a var) runs its writing operator, and
		// under [[warn_mode]] the refusal is a warning and the use runs
		test("a_use_in_warn_mode_or_through_a_handle_runs", [this]() {
			const std::string counter = k_counter;
			const auto warned = run_const("[[warn_mode]];\n" + counter +
			                              "void f(const Counter& c) { Counter d = c + Counter(1); int i = c; }\nCounter a = Counter(5); f(a); print(a.n);");
			check_eq(std::string(""), warned.error);
			check_eq(std::string("7\n"), warned.output);
			prints(counter + "const var p = new Counter(5); Counter d = p + Counter(1); print(p.n);", "105\n");
		});

		// Every compiled shape judges a use through a var before the writing operator or conversion runs
		test("a_var_path_raises_in_every_compiled_shape", [this]() {
			const std::string writer = "class W { int n = 0; float operator*(float k) { n += 1; return k; } float operator-() { n += 1; return 1.0; }\n"
			                           "    bool to_bool() { n += 1; return true; } }\n";
			const std::string times = "Cannot call 'operator*' on 'v': 'v' is const and 'operator*' writes its receiver (line 1)";
			const std::string truth = "Cannot call 'to_bool' on 'v': 'v' is const and 'to_bool' writes its receiver (line 2)";
			const std::vector<std::pair<std::string, std::string>> shapes = {
				{ "int f(const var& v) { return cast<int>(v * 8.0 + 0.5); }", times },
				{ "float f(const var& v) { return (v * 2.0) * 3.0; }", times },
				{ "float f(const var& v) { return -v + 1.0; }", "Cannot call 'operator-' on 'v': 'v' is const and 'operator-' writes its receiver (line 1)" },
				{ "float f(const var& v) { return 1.0 + v * 2.0; }", times },
				{ "float f(const var& v) { float x = 2.0; return x * (v * 2.0); }", times },
				{ "float f(const var& v) { array<float> xs = [1.0]; return xs[0] - v * 2.0; }", times },
				{ "int f(const var& v) { return (v ? 1 : 2) + 3; }", truth },
				{ "float take(float x) { return x; }\nfloat f(const var& v) { return take(v * 2.0); }", times },
				{ "int f(const var& v) { array<int> xs = [1, 2]; return xs[int(v * 0.0)]; }", times },
				{ "int f(const var& v) { if (v * 2.0 > 1.0) { return 1; } return 0; }", times },
				{ "int f(const var& v) { int n = 0; while (v) { n += 1; if (n > 2) { break; } } return n; }", truth },
				{ "float f(const var& v) { float t = 0.0; for (int i = 0; i < 3; ++i) { t += v * 1.0; } return t; }", times },
				{ "bool f(const var& v) { return !v && true; }", truth },
				{ "float f(const var& v) { float a = 1.0; float b = a < 2.0 ? v * 3.0 : 0.0; return b; }", times },
			};
			for (const auto& [body, text] : shapes) {
				const auto r = run_const(writer + body + "\nW w;\nprint(f(w));\nprint(w.n);");
				check_true(has_text(r.error, text) && r.output.empty(), body + " raised: " + r.error + " printed: " + r.output);
			}
		});

		// Across units: a use through a var is judged on the class the value has when it runs, one defined or reloaded later included
		test("a_var_path_after_a_class_changes", [this]() {
			auto units = [this](std::initializer_list<const char*> sources, const std::string& expected) {
				auto e = make_engine();
				stdlib::register_all(*e);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				for (const char* source : sources) { e->execute(source); }
				check_eq(expected, out->str());
			};
			units({ R"JS(class R { int n = 0; int operator+(int k) { return n + k; } }
int f(const var& v) { return v + 1; }
R r;
int t = 0;
for (int i = 0; i < 50; ++i) { t += f(r); }
print(t);
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
W w;
try { print(f(w)); } catch (err) { print(err); }
print(w.n, " ", f(r));
)JS", R"JS(class R { int n = 0; int operator+(int k) { n += k; return n; } }
R s;
try { print(f(s)); } catch (err) { print(err); }
print(s.n);
)JS" }, "50\nCannot call 'operator+' on 'v': 'v' is const and 'operator+' writes its receiver (line 1)\n0 1\n"
			        "Cannot call 'operator+' on 'v': 'v' is const and 'operator+' writes its receiver (line 1)\n0\n");
			units({ R"JS(int f(const var& v) { return v; }
int run(var x) { int t = 0; for (int i = 0; i < 40; ++i) { t += f(x); } return t; }
print(run(2));
)JS", R"JS(class W { int n = 0; int to_int() { n += 1; return 7; } }
W w;
try { print(run(w)); } catch (err) { print(err); }
print(w.n, " ", run(3));
)JS" }, "80\nCannot call 'to_int' on 'v': 'v' is const and 'to_int' writes its receiver (line 1)\n0 120\n");
			units({ R"JS(int twice(int x) { return x * 2; }
int sum(const var& xs) { int t = 0; for (int i = 0; i < 3; ++i) { int k = xs[i]; t += twice(k); float f = xs[i]; t += int(f); } return t; }
print(sum([1, 2, 3]));
)JS", R"JS(class W { int n = 0; int to_int() { n += 1; return 5; } }
W w;
array<var> ws = [w, w, w];
try { print(sum(ws)); } catch (err) { print(err); }
print(ws[0].n, " ", sum([4, 5, 6]));
)JS" }, "18\nCannot call 'to_int' on 'xs[i]': 'xs' is const and 'to_int' writes its receiver (line 1)\n0 45\n");
		});

		// operator[] alone, with no other writing operator in the program, is a writer as well: until one is declared no use is judged as it runs
		test("a_writing_subscript_alone_is_judged_through_a_var", [this]() {
			const std::string held = "class Held { int n = 3; int operator[](int i) { n += 1; return n; } } class Cell { Held at; } ";
			const std::string refusal = "Cannot call 'operator[]' on 'v': 'v' is const and 'operator[]' writes its receiver (line 1)\n3\n";
			for (const char* made : { "const Cell k; ", "const var k = Cell(); ", "Cell k; " }) {
				for (const char* look : { "int look(const auto& v) { return v[2]; } ", "int look(const var& v) { return v[2]; } ", "int look(const var& v) { const var& w = v; int i = 1; return v[i] + w[i]; } ",
				                          "auto look = [](const auto& v) { return v[2]; }; ", "int look(const var& v) { int t = 0; for (int i = 0; i < 3; ++i) { t += v[i]; } return t; } " }) {
					prints(held + look + made + "\ntry { print(look(k.at)); } catch (e) { print(e); } print(k.at.n);", refusal);
				}
			}
			prints(held + "class User { int look(const auto& v) { return v[2]; } } const Cell k; User u;\ntry { print(u.look(k.at)); } catch (e) { print(e); } print(k.at.n);", refusal);
			prints(held + "void f(const var& k) { const var& v = k.at; print(v[2]); } const Cell c;\ntry { f(c); } catch (e) { print(e); } print(c.at.n);", refusal);
			// one that only reads, one that hands back its element, and one that writes on what is no const run
			prints("class Row { array<int> xs = [4, 5]; int& operator[](int i) { return xs[i]; } } int look(const auto& v) { return v[1]; } const Row r;\nprint(look(r), r.xs);", "5[4, 5]\n");
			prints(held + "int look(auto& v) { return v[2]; } int by_value(var v) { return v[2]; } Cell k; const Cell c;\nprint(look(k.at), k.at.n, by_value(c.at), c.at.n);", "4443\n");
		});

		// A writer declared after the code it reaches (by a later unit, by a host call while a loop runs, by a reload, in the same unit) is
		// judged from the body's next entry: a function, a lambda, a method, a parallel body's callee
		test("a_writer_declared_late_is_judged_in_code_checked_before_it", [this]() {
			auto units = [this](std::initializer_list<const char*> sources, const char* nested, const std::string& expected) {
				auto e = make_engine();
				stdlib::register_all(*e);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				engine* raw = e.get();
				const std::string inner = nested ? nested : "";
				e->add_function("later", [raw, inner]() { raw->execute(inner); });
				for (const char* source : sources) { e->execute(source); }
				check_eq(expected, out->str());
			};
			const std::string refusal = "Cannot call 'operator+' on 'v': 'v' is const and 'operator+' writes its receiver (line 1)";
			units({ R"JS(var slot = 0;
int use(const var& v) { return v + 1; }
for (int i = 0; i < 4; ++i) { if (i == 2) { later(); } try { print(use(slot)); } catch (err) { print(err); } }
print(slot.n);
)JS" }, "class W { int n = 0; int operator+(int k) { n += 1; return k; } }\nslot = W();\n", "1\n1\n" + refusal + "\n" + refusal + "\n0\n");
			units({ R"JS(class R { int n = 0; int operator+(int k) { return n + k; } }
int use(const var& v) { return v + 1; }
R r;
int t = 0;
for (int i = 0; i < 50; ++i) { t += use(r); }
print(t);
)JS", R"JS(class R { int n = 0; int operator+(int k) { n += k; return n; } }
try { print(use(r)); } catch (err) { print(err); }
print(r.n);
)JS" }, nullptr, "50\n" + refusal + "\n0\n");
			units({ R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
auto use = [](const var& v) { return v + 1; };
W x;
try { print(use(x)); } catch (err) { print(err); }
print(x.n);
)JS" }, nullptr, refusal + "\n0\n");
			units({ R"JS(auto use = [](const var& v) { return v + 1; };
auto keep = [](const var& v) { int n = 0; auto inner = [&]() { n = v + 1; }; inner(); return n; };
print(use(1) + keep(1));
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
W x;
try { print(use(x)); } catch (err) { print(err); }
try { print(keep(x)); } catch (err) { print(err); }
print(x.n);
)JS" }, nullptr, "4\n" + refusal + "\n" + refusal + "\n0\n");
			units({ R"JS(class U { int use(const var& v) { return v + 1; } int twice(const var& v) { return use(v) + use(v); } }
U u;
int t = 0;
for (int i = 0; i < 30; ++i) { t += u.use(i) + u.twice(1); }
print(t);
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
W x;
try { print(u.use(x)); } catch (err) { print(err); }
try { print(u.twice(x)); } catch (err) { print(err); }
print(x.n, " ", u.use(2));
)JS" }, nullptr, "585\n" + refusal + "\n" + refusal + "\n0 3\n");
			units({ R"JS(int use(const var& v) { return v + 1; }
var slot = 0;
array<int> xs = [0, 0, 0, 0];
parallel_for (auto& x : xs) { var k = 1; x = use(k) + use(slot); }
print(xs[0] + xs[3]);
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
try { parallel_for (auto& x : xs) { W w; x = use(w); } } catch (err) { print(err); }
slot = W();
try { parallel_for (auto& x : xs) { x = use(slot); } } catch (err) { print(err); }
print(slot.n);
)JS" }, nullptr, "6\n" + refusal + "\nparallel_for: operator '+' of 'W' writes its object, and captured 'slot' is read-only (write a local copy, or the element) at 1:34\n0\n");
			units({ R"JS(class A {
private:
	int secret = 5;
	int hidden(int k) { return secret * k; }
public:
	var plain() { return [](const var& v) { A a; return a.secret + a.hidden(2) + (v + 1); }; }
	var kept() { return [this](const var& v) { static int calls = 0; calls += 1; return this.secret + this.hidden(2) + (v + 1) + calls * 1000; }; }
	var held(int by) { return [this, by](const var& v) { return this.secret + this.hidden(by) + (v + 1); }; }
}
A a;
array<var> all = [a.plain(), a.kept(), a.held(3)];
int by_callback(array<int> at) {
	int n = 0;
	at.for_each([&](const var& i) { if (i == 1) { later(); } n = n * 10 + (i + 1); });
	return n;
}
for (var each : all) { print(each(1)); }
print(by_callback([0, 1, 2, 3]));
for (int i = 0; i < 2; ++i) { for (var each : all) { print(each(1)); } }
print(by_callback([3, 2]));
)JS", R"JS(W w;
for (var each : all) { try { print(each(w)); } catch (err) { print(err); } }
print(w.n);
)JS" }, "class W { int n = 0; int operator+(int k) { n += 1; return k; } }", "17\n1017\n22\n1234\n17\n2017\n22\n17\n3017\n22\n43\n" + refusal + "\n" + refusal + "\n" + refusal + "\n0\n");
			units({ R"JS(int by_default(const var& k, var f = [](const var& v) { return v + 1; }) { return f(k); }
auto by_lambda = [](const var& k, var f = [](const var& v) { return v + 1; }) { return f(k); };
class A { int m(const var& k, var f = [](const var& v) { return v + 1; }) { return f(k); } }
A a;
for (int i = 0; i < 2; ++i) { print(by_default(i), by_lambda(i), a.m(i)); }
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
W w;
try { print(by_default(w)); } catch (err) { print(err); }
try { print(by_lambda(w)); } catch (err) { print(err); }
try { print(a.m(w)); } catch (err) { print(err); }
print(w.n);
)JS" }, nullptr, "111\n222\n" + refusal + "\n" + refusal + "\n" + refusal + "\n0\n");
			units({ R"JS(int use(const var& v) { return v + 1; }
int step(int x) { return x * 2 + 1; }
class Walk { int twice(int x) { return x * 2; } int go(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += twice(i); } return t; } }
Walk w;
int run() { int t = 0; for (int i = 0; i < 100; ++i) { t += step(i); } return t + w.go(100); }
print(run(), " ", use(1));
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
print(run());
W x;
try { print(use(x)); } catch (err) { print(err); }
print(run(), " ", x.n);
)JS" }, nullptr, "19900 2\n19900\n" + refusal + "\n19900 0\n");
			units({ R"JS(int use(const var& v) { return v + 1; }
print(use(1));
)JS", R"JS(class W { int n = 0; int operator+(int k) { n += 1; return k; } }
W x;
try { print(use(x)); } catch (err) { print(err); }
)JS", R"JS(int use(const var& v) { return v + 1; }
try { print(use(x)); } catch (err) { print(err); }
print(x.n);
)JS" }, nullptr, "2\n" + refusal + "\n" + refusal + "\n0\n");
		});

		// A method's or a constructor's const T& parameter applying a writing operator to a captured object: the body is refused at
		// load, wherever it is called from
		test("a_parallel_body_reaching_a_writing_operator_through_a_const_parameter", [this]() {
			const std::string leaf = "class Leaf { int v = 0; int operator+(int x) { v += 1; return v + x; } }\n";
			refused(leaf + "class User { int use(const Leaf& l) { return l + 1; } }\nLeaf CAP; User U; array<int> xs = [0, 0, 0, 0];\n"
			               "parallel_for (auto& x : xs) { x = U.use(CAP); }",
			        "error: cannot call 'operator+' on 'l': 'l' is const and 'operator+' writes its receiver (line 1)");
			refused(leaf + "class Maker { int r = 0; Maker(const Leaf& l) { r = l + 1; } }\nLeaf CAP; array<int> xs = [0, 0, 0, 0];\n"
			               "parallel_for (auto& x : xs) { x = Maker(CAP).r; }",
			        "error: cannot call 'operator+' on 'l': 'l' is const and 'operator+' writes its receiver (line 1)");
			// through a var a captured object is refused before the first element, by its own class; the body's own when it runs, as serial code
			const auto through_var = [&](const std::string& body) {
				return run_const("class Leaf { int v = 0; int operator+(int x) { v += 1; return v + x; } }\n"
				                 "class User { int use(const var& l) { return l + 1; } }\n"
				                 "Leaf CAP; User U; array<int> xs = [0]; parallel_for (auto& x : xs) { " + body + " } print(xs[0], \" \", CAP.v);");
			};
			const auto captured = through_var("x = U.use(CAP);");
			check_true(has_text(captured.error, "parallel_for: argument passes enclosing state 'CAP' to reference parameter 'l' of 'User::use', which writes it"), captured.error);
			const auto own = through_var("Leaf own; x = U.use(own);");
			check_true(has_text(own.error, "Cannot call 'operator+' on 'l': 'l' is const and 'operator+' writes its receiver (line 1)"), own.error);
		});

		// Through a var the use is judged on the value it evaluates to, whatever runs on the path: a computed index and a C++ property cross
		// by identity, a handle on the way lets the use run, and a parallel body refuses it (a captured const by the body's admission, a const
		// reference parameter by the same guard)
		test("a_use_through_a_var_is_judged_on_its_value_wherever_it_runs", [this]() {
			auto units = [this](std::initializer_list<const char*> sources, const std::string& expected) {
				auto e = make_engine();
				stdlib::register_all(*e);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				for (const char* source : sources) { e->execute(source); }
				check_eq(expected, out->str());
			};
			units({ "int f(const var& v) { return v + 1; }\n",
			        "class W { int n = 0; int operator+(int k) { n += 1; return k; } }\nW w;\ntry { print(f(w)); } catch (err) { print(err); }\nprint(w.n);\n" },
			      "Cannot call 'operator+' on 'v': 'v' is const and 'operator+' writes its receiver (line 1)\n0\n");
			const std::string box = "class C2 { int n = 0; C2() {} int to_int() { n += 1; return n; } }\n"
			                        "class Box { array<C2> cells = [C2(), C2()]; C2& cell(int i) { return cells[i]; } }\n"
			                        "class HBox { array<shared_ptr<C2>> cells = [make_shared<C2>(), make_shared<C2>()]; }\n"
			                        "const var b = Box();\nconst var hb = HBox();\nint k = 0;\n";
			const std::pair<std::string, const char*> rows[] = {
				{box + "int v = b.cells[k + 1];", "Cannot call 'to_int' on 'b.cells[...]': 'b' is const and 'to_int' writes its receiver (line 1)"},
				{box + "const int& v = b.cells[k + 1];", "Cannot call 'to_int' on 'b.cells[...]': 'b' is const and 'to_int' writes its receiver (line 1)"},
				{"class P { int n = 0; int operator+(int k) { n += 1; return k; } }\nconst var g = P();\narray<int> xs = [0, 0];\n"
				 "parallel_for (auto& x : xs) { x = g + 1; }", "parallel_for: operator '+' of 'P' writes its object, and captured 'g' is read-only"},
				// an operator's use names no count of arguments: every overload is asked
				{"class M { int n = 4; int operator-() { return n; } int operator-(int k) { n -= k; return n; } }\nM m;\narray<int> xs = [0, 0];\n"
				 "parallel_for (auto& x : xs) { x = m - 1; }", "parallel_for: operator '-' of 'M' writes its object, and captured 'm' is read-only"},
				{"class Q { int n = 0; void bump() { n += 1; } }\nconst var q = Q();\narray<int> xs = [0, 0];\nparallel_for (auto& x : xs) { q.bump(); }",
				 "parallel_for: method 'bump' of 'Q' writes its object, and captured 'q' is read-only"},
			};
			for (const auto& [source, text] : rows) {
				const auto r = run_const(source);
				check_true(has_text(r.error, text), source + " raised: " + r.error);
			}
			prints(box + "int v = hb.cells[k + 1];\nprint(v);", "1\n");
			prints(box + "const int& v = hb.cells[k + 1];\nprint(v);", "1\n");
			const auto host_property = run_const("const var h = PHolder();\nint x = h.inner + 1;", true);
			check_true(has_text(host_property.error, "Cannot call 'operator+' on 'h.inner': 'h' is const and 'operator+' is a non-const C++ method"), host_property.error);
		});


		// A bound C++ class's binding knows each method's constness: a non-const operator refuses a const value, a const one runs, and
		// the one subscript accessor, which serves reads too, runs
		test("a_bound_class_non_const_operator_refuses_a_const", [this]() {
			const auto load = run_const("void f(const Probe& p) { int x = p + 1; }", true);
			check_true(has_text(load.error, "error: cannot call 'operator+' on 'p': 'p' is const and 'operator+' is a non-const C++ method"), load.error);
			const auto field = run_const("class Holder { Probe p; }\nvoid f(const Holder& h) { int x = h.p + 1; }", true);
			check_true(has_text(field.error, "error: cannot call 'operator+' on 'h.p': 'h' is const and 'operator+' is a non-const C++ method"), field.error);
			prints("void f(const Probe& p) { print(p - 1, \" \", p[2]); }\nProbe q; q.n = 5; f(q); print(q.n);", "4 7\n5\n", true);
		});

		// the same for a method: a non-const one refuses a const value at load, a const one runs
		test("a_bound_class_non_const_method_refuses_a_const", [this]() {
			const auto param = run_const("void f(const Probe& p) { p.bump(); }", true);
			check_true(has_text(param.error, "error: cannot call 'bump' on 'p': 'p' is const and 'bump' is a non-const C++ method"), param.error);
			const auto local = run_const("const Probe c = Probe();\nc.bump();", true);
			check_true(has_text(local.error, "error: cannot call 'bump' on 'c': 'c' is const and 'bump' is a non-const C++ method"), local.error);
			const auto field = run_const("class Holder { Probe p; }\nvoid f(const Holder& h) { h.p.bump(); }", true);
			check_true(has_text(field.error, "error: cannot call 'bump' on 'h.p': 'h' is const and 'bump' is a non-const C++ method"), field.error);
			prints("void f(const Probe& p) { print(p.get()); }\nProbe q; q.n = 5; f(q); q.bump(); print(q.n);", "5\n6\n", true);
		});

		// Through a var the run time judges an operator or a conversion as the checker does a typed const: the method the use runs on the
		// value's class, a script one by whether it writes its receiver and a C++ one by its binding. A handle's object, a non-const value
		// and a C++ method bound const run
		test("a_writing_operator_or_conversion_through_a_var_raises_when_it_runs", [this]() {
			const std::string counter = k_counter;
			const std::string grid = "class Grid { int n = 0; int operator[](int i) { n += 1; return i; } int operator()(int x) { n += 1; return x; } }\n";
			const std::pair<std::string, const char*> rows[] = {
				{counter + "void f(const var& c) { Counter d = c + Counter(1); }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'operator+' on 'c': 'c' is const and 'operator+' writes its receiver (line 4)"},
				{counter + "void f(const var& c) { bool b = c == Counter(1); }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'operator==' on 'c': 'c' is const and 'operator==' writes its receiver (line 5)"},
				{counter + "void f(const var& c) { Counter d = -c; }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'operator-' on 'c': 'c' is const and 'operator-' writes its receiver (line 6)"},
				{counter + "void f(const var& c) { int i = c; }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'to_int' on 'c': 'c' is const and 'to_int' writes its receiver (line 8)"},
				{counter + "void f(const var& c) { const int& i = c; }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'to_int' on 'c': 'c' is const and 'to_int' writes its receiver (line 8)"},
				{counter + "const var g = Counter(5);\nconst string& s = g;",
				 "Cannot call 'to_string' on 'g': 'g' is const and 'to_string' writes its receiver (line 7)"},
				{counter + "void f(const var& c) { print(c); }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'to_string' on 'c': 'c' is const and 'to_string' writes its receiver (line 7)"},
				{counter + "void f(const var& c) { string s = vformat(\"{}\", c); }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'to_string' on 'c': 'c' is const and 'to_string' writes its receiver (line 7)"},
				{counter + "void f(const var& c) { string s = \"x\" + c; }\nCounter a = Counter(5); f(a);",
				 "Cannot call 'to_string' on 'c': 'c' is const and 'to_string' writes its receiver (line 7)"},
				{counter + "const var g = Counter(5);\nCounter d = g + Counter(1);",
				 "Cannot call 'operator+' on 'g': 'g' is const and 'operator+' writes its receiver (line 4)"},
				{counter + "class W { Counter c = Counter(5); }\nconst var w = W();\nint i = w.c;",
				 "Cannot call 'to_int' on 'w.c': 'w' is const and 'to_int' writes its receiver (line 8)"},
				{counter + "class Box { int v = 0; Box operator+(Counter& o) { o.n = 55; return Box(); } }\nvoid f(const var& c) { Box b; Box r = b + c; }\nCounter a = Counter(5); f(a);",
				 "'operator+' writes through parameter 'o' (line 11); 'c' is const"},
				{grid + "const var g = Grid();\nint a = g[1];", "Cannot call 'operator[]' on 'g': 'g' is const and 'operator[]' writes its receiver (line 1)"},
				{grid + "const var g = Grid();\nint b = g(1);", "Cannot call 'operator()' on 'g': 'g' is const and 'operator()' writes its receiver (line 1)"},
				{counter + "const var c = Counter(5);\nstring s = `${c}`;", "Cannot call 'to_string' on 'c': 'c' is const and 'to_string' writes its receiver (line 7)"},
				{counter + "class Holder { var held; }\nHolder h;\nh.held = Counter(6);\nvoid g(const Holder& k) { Counter d = k.held + Counter(1); }\ng(h);",
				 "Cannot call 'operator+' on 'k.held': 'k' is const and 'operator+' writes its receiver (line 4)"},
			};
			for (const auto& [source, text] : rows) {
				const auto r = run_const(source);
				check_true(has_text(r.error, text), source + " raised: " + r.error);
			}
			const auto host_operator = run_const("const var p = Probe();\nint x = p + 1;", true);
			check_true(has_text(host_operator.error, "Cannot call 'operator+' on 'p': 'p' is const and 'operator+' is a non-const C++ method"), host_operator.error);
			const auto host_conversion = run_const("const var p = Probe();\nfloat f = p;", true);
			check_true(has_text(host_conversion.error, "Cannot call 'to_float' on 'p': 'p' is const and 'to_float' is a non-const C++ method"), host_conversion.error);
			prints(counter + "const var h = new Counter(5);\nCounter d = h + Counter(1);\nprint(h.n);", "105\n");
			prints(counter + "var v = Counter(5);\nCounter d = v + Counter(1);\nprint(v.n);", "105\n");
			prints(counter + "class Reads { int to_int() { return 3; } }\nconst Reads r;\nconst var w = Reads();\nconst var t = \"text\";\nconst int& a = r;\nconst int& b = w;\nconst string& s = t;\nprint(a, b, s);", "33text\n");
			prints("const var p = Probe();\nprint(p - 1, \" \", p[2]);", "-1 2\n", true);
		});

		// through a var the run time judges it alike: a non-const C++ method raises where the call runs, a const one runs, a store
		// raises, and a handle's object (a shared_ptr, an object the host lends by reference) stays writable
		// A body whose result is a const use through a var keeps its call on every inliner path, so a graft never drops the use's value
		// (a destructor class anywhere sends the calls down the graft's own path; a prior call's typed parameter shaped the frame)
		test("a_stamped_return_through_a_var_keeps_its_call_and_its_value", [this]() {
			const std::string program = R"JS(string log = "";
void note(string t) { log = log + t + "|"; }
class Loud { int id = 0; Loud(int a_id) { id = a_id; } ~Loud() { note("~" + to_string(id)); } }
float rd_f(const float& p) { return p * 2.0; }
int rd_any(const var& p) { return p; }
void run() {
	float lf = 1.5;
	var lany = 4;
	note(to_string(rd_f(lf)));
	note(to_string(rd_any(lany)));
}
run();
print(log);
)JS";
			prints(program, "3.0|4|\n");
			prints("class C { int n = 0; operator int() { n = 7; return n; } }\n" + program, "3.0|4|\n");   // a writer: the stamp is honored
		});

		test("a_bound_class_non_const_method_through_a_var_raises_when_it_runs", [this]() {
			const std::pair<const char*, const char*> rows[] = {
				{"const var c = Probe();\nc.bump();", "Cannot call 'bump' on 'c': 'c' is const and 'bump' is a non-const C++ method"},
				{"void f(const var& p) { p.bump(); }\nProbe q;\nf(q);", "Cannot call 'bump' on 'p': 'p' is const and 'bump' is a non-const C++ method"},
				{"class Holder { Probe p; }\nconst var h = Holder();\nh.p.bump();", "Cannot call 'bump' on 'h.p': 'h' is const and 'bump' is a non-const C++ method"},
				{"const var c = Probe();\nc.n = 5;", "Cannot assign to 'c.n': it is read-only ('c' is const)"},
			};
			for (const auto& [source, text] : rows) {
				const auto r = run_const(source, true);
				check_true(has_text(r.error, text), std::string(source) + " raised: " + r.error);
			}
			prints("const var c = Probe();\nprint(c.get());", "0\n", true);
			prints("const var s = shared_probe();\ns.bump();\nprint(s.n);", "1\n", true);
			prints("const var& r = kept_probe();\nr.bump();\nprint(r.n);", "1\n", true);
		});
	}
};

}   // namespace jai::foundry::tests

using const_operator_tests = jai::foundry::tests::const_operator_tests;
FOUNDRY_REGISTER(const_operator_tests)
