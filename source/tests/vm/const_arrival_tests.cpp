#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// Code that ran while no class had a writing operator, met by the first class that has one: from its next call on, every use of a const
// through a var is judged, whatever compiled form its body, its callers and its closures hold
class const_arrival_tests : public suite {
public:
	const_arrival_tests() : suite("Const Writers Arriving") {}

	void forge_tests() override {
		struct row { const char* name; const char* declares; const char* warm; const char* answer; const char* judged; const char* refusal; };
		static const row table[] = {
			{ "a function", "int use(const var& v) { return v + 1; }",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a hot loop", "int use(const var& v) { int t = 0; for (int i = 0; i < 400; ++i) { t += v + 1; } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a nested loop", "int use(const var& v) { int t = 0; for (int j = 0; j < 20; ++j) { for (int i = 0; i < 20; ++i) { t += v + 1; } } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a callee in a hot loop", "int plus(const var& v) { return v + 1; } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += plus(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "two calls deep in a hot loop", "int plus(const var& v) { return v + 1; } int more(const var& y) { return plus(y) + 1; } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += more(x); } return t; }",
			  "use(4)", "2400", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a function in a namespace", "namespace N { int plus(const var& v) { return v + 1; } } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += N::plus(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a generic", "int plus<T>(const var& v, T k) { return v + 1; } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += plus(x, 2); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a function a variable holds", "int plus(const var& v) { return v + 1; } auto f = plus; int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += f(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a method", "class U { int go(const var& v) { return v + 1; } } U u;",
			  "u.go(4)", "5", "u.go(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a method in a hot loop", "class U { int go(const var& v) { return v + 1; } } U u; int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += u.go(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a method on this", "class U { int go(const var& v) { return v + 1; } int run(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += go(x); } return t; } } U u;",
			  "u.run(4)", "2000", "u.run(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "an override", "class B { int go(const var& v) { return 1; } } class U : B { int go(const var& v) override { return v + 1; } } U u; int use(B& b, const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += b.go(x); } return t; }",
			  "use(u, 4)", "2000", "use(u, p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a static method", "class U { static int go(const var& v) { return v + 1; } }",
			  "U::go(4)", "5", "U::go(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a static method in a hot loop", "class U { static int go(const var& v) { return v + 1; } } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += U::go(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a constructor", "class U { int r = 0; U(const var& v) { r = v + 1; } }",
			  "U(4).r", "5", "U(p).r", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a constructor in a hot loop", "class U { int r = 0; U(const var& v) { r = v + 1; } } int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { U u(x); t += u.r; } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a constructor's initializer", "class U { int r = 0; U(const var& v) : r(v + 1) {} }",
			  "U(4).r", "5", "U(p).r", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "super(...)", "class B { int r = 0; B(int x) { r = x; } } class U : B { U(const var& v) : super(v + 1) {} }",
			  "U(4).r", "5", "U(p).r", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "this(...)", "class U { int r = 0; U(int x) { r = x; } U(const var& v, int k) : this(v + k) {} }",
			  "U(4, 1).r", "5", "U(p, 1).r", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a field initializer", "const var g = P(); bool on = false; class U { int r = on ? g + 1 : 0; } int go(bool b) { on = b; return U().r; }",
			  "go(false)", "0", "go(true)", "Cannot call 'operator+' on 'g': 'g' is const and 'operator+'" },
			{ "a field initializer beside a parameter of its name", "const var g = P(); bool on = false; class U { int r = on ? g + 1 : 0; U(int g) {} } int go(bool b) { on = b; return U(3).r; }",
			  "go(false)", "0", "go(true)", "Cannot call 'operator+' on 'g': 'g' is const and 'operator+'" },
			{ "a default argument", "const var g = P(); bool on = false; int use(int k = on ? g + 1 : 0) { return k; } int go(bool b) { on = b; return use(); }",
			  "go(false)", "0", "go(true)", "Cannot call 'operator+' on 'g': 'g' is const and 'operator+'" },
			{ "a lambda", "auto use = [](const var& v) { return v + 1; };",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a lambda in a hot loop", "auto plus = [](const var& v) { return v + 1; }; int use(const var& x) { int t = 0; for (int i = 0; i < 400; ++i) { t += plus(x); } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a lambda in a lambda", "auto use = [](const var& v) { int n = 0; auto inner = [&]() { n = v + 1; }; inner(); return n; };",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a lambda that captures", "int use(const var& x) { int q = 1; auto f = [&](const var& v) { return v + q; }; return f(x); }",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a captured const", "int use(var x) { const var v = x; auto f = [&]() { return v + 1; }; return f(); }",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a lambda that captures, kept", "auto make(int q) { return [q](const var& v) { return v + q; }; } auto use = make(1);",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a lambda a method of an array calls", "int use(const array<var>& xs) { int t = 0; xs.for_each([&](const var& v) { t += v + 1; }); return t; }",
			  "use([1, 2])", "5", "use([p])", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a mapped array", "int use(const array<var>& xs) { array<int> r = array::map(xs, (const var& v) => v + 1); return r[0]; }",
			  "use([1, 2])", "2", "use([p])", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a coroutine", "coroutine int co(var x) { const var v = x; yield v + 1; } int use(const var& v) { auto h = co(v); return h.next(); }",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "an operator's body", "class U { int operator*(const var& v) { return v + 1; } } int use(const var& x) { U u; int t = 0; for (int i = 0; i < 400; ++i) { t += u * x; } return t; }",
			  "use(4)", "2000", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a namespace's const", "namespace N { const var v = P(); int use(bool on) { return on ? v + 1 : 0; } }",
			  "N::use(false)", "0", "N::use(true)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a class's const", "class K { static const var v = P(); static int use(bool on) { return on ? v + 1 : 0; } }",
			  "K::use(false)", "0", "K::use(true)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a const variable", "const var v = P(); int use(bool on) { return on ? v + 1 : 0; }",
			  "use(false)", "0", "use(true)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a const local", "int use(var x) { const var v = x; return v + 1; }",
			  "use(4)", "5", "use(p)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a const field", "class H { const var v = P(); int use(bool on) { return on ? v + 1 : 0; } } H h;",
			  "h.use(false)", "0", "h.use(true)", "Cannot call 'operator+' on 'v': 'v' is const and 'operator+'" },
			{ "a const's var field", "class H { var v = 4; } H h; H held; held.v = p; int use(const H& a) { int t = 0; for (int i = 0; i < 400; ++i) { t += a.v + 1; } return t; }",
			  "use(h)", "2000", "use(held)", "Cannot call 'operator+' on 'a.v': 'a' is const and 'operator+'" },
			{ "an array's element", "int use(const array<var>& xs) { int t = 0; for (const var& x : xs) { t += x + 1; } return t; }",
			  "use([1, 2])", "5", "use([p])", "Cannot call 'operator+' on 'x': 'x' is const and 'operator+'" },
			{ "a unary operator", "int use(const var& v) { return -v; }",
			  "use(4)", "-4", "use(p)", "Cannot call 'operator-' on 'v': 'v' is const and 'operator-'" },
			{ "a conversion", "int use(const var& v) { int i = v; return i; }",
			  "use(4)", "4", "use(p)", "Cannot call 'to_int' on 'v': 'v' is const and 'to_int'" },
			{ "a condition", "int use(const var& v) { return v ? 5 : 6; }",
			  "use(4)", "5", "use(p)", "Cannot call 'to_bool' on 'v': 'v' is const and 'to_bool'" },
		};

		// The class is declared again with writing operators by a later execute, beside a clone made before it and one made after: the clone
		// before meets a class of its own, the one after has a writer from its first compile
		test("a_reloaded_class_that_writes_is_judged_in_code_that_ran_before_it", [this]() {
			for (const auto& [name, make] : engines()) {
				for (const row& r : table) {
					const std::string where = std::string(r.name) + ", " + name;
					const auto e = make();
					e->execute(std::string(plain) + r.declares);
					warm(*e, r, where);
					const auto before = e->clone([](engine& a_target) { jai::stdlib::register_all(a_target); });
					warm(*before, r, where + ", cloned before");
					e->execute(writing);
					const auto after = e->clone([](engine& a_target) { jai::stdlib::register_all(a_target); });
					judged(*e, r, where);
					judged(*after, r, where + ", cloned after");
					before->execute(writing);
					judged(*before, r, where + ", cloned before");
				}
			}
		});

		// ...and by an import whose file changed
		test("a_reimported_class_that_writes_is_judged_in_code_that_ran_before_it", [this]() {
			const std::filesystem::path module = jai::foundry::test_temp_directory() / "const_arrival_module.jai";
			for (const auto& [name, make] : engines()) {
				for (const row& r : table) {
					const std::string where = std::string(r.name) + ", " + name;
					const auto e = make();
					e->import_recheck_interval(0);
					write_module(module, plain_class);
					e->execute("import \"" + module.generic_string() + "\"; P p;\n" + r.declares);
					warm(*e, r, where);
					write_module(module, writing);
					e->execute("import \"" + module.generic_string() + "\";");
					judged(*e, r, where);
				}
			}
		});

		// A method that hands its field to what takes it by value or by const T& writes nothing, whoever that is: the load says so, no call asks
		test("a_field_handed_to_a_slot_that_cannot_write_it_compiles_no_guard", [this]() {
			struct body { const char* code; const char* answer; bool guarded; };
			static const body lawful[] = {
				{ "float m() { return Vec(gain, 1.0).x; }", "2.0", false }, { "float m() { return Vec(xs[1], 1.0).x; }", "4.0", false }, { "float m() { Vec v(gain, 1.0); return v.x; }", "2.0", false },
				{ "float m() { return make_shared<Vec>(gain, 1.0).x; }", "2.0", false }, { "float m() { return Ways(gain).x; }", "2.0", false }, { "float m() { return Reader(gain).x; }", "2.0", false },
				{ "int m() { return Count(xs).n; }", "2", false }, { "float m() { return N::In(gain).x; }", "2.0", false }, { "float m() { return N::M::In(gain).x; }", "3.0", false }, { "float m() { return Holder(part).p.v; }", "1.0", false },
				{ "float m() { return mix(gain); }", "2.0", false }, { "float m() { return mix(gain, gain); }", "4.0", false }, { "float m() { return N::twice(gain); }", "4.0", false }, { "float m() { return N::M::twice(gain); }", "5.0", false },
				{ "static float h(float a) { return a; } float m() { return Lamp::h(gain); }", "2.0", false }, { "float m() { auto f = (float a) => a; return f(gain); }", "2.0", false },
			};
			for (const auto& [name, make] : engines()) {
				for (const body& b : lawful) {
					const std::string where = name + ", " + b.code;
					const auto e = make();
					std::string listing;
					e->disassembly_sink([&listing](const std::string& a_text, const std::string&) { listing += a_text; });
					e->execute(std::string(takers) + "class Lamp { float gain = 2.0; array<float> xs = [3.0, 4.0]; Part part; " + b.code + " } Lamp lamp; string use(const Lamp& l) { string r = \"\"; for (int i = 0; i < 300; ++i) { r = `${l.m()}`; } return r; }");
					check_eq(std::string(b.answer), answer(*e, "use(lamp)"), where);
					if (name == "the vm") { check_eq(b.guarded, listing.find("CONST_GUARD") != std::string::npos, where); }
					e->disassembly_sink({});
				}
			}
		});

		// ...and where the one it hands the field to writes it, the const refuses the call, at load or as it runs
		test("a_field_handed_to_a_slot_that_writes_it_is_refused_on_a_const", [this]() {
			static const char* const writes[] = {
				"void m() { Taker t(gain); }", "void m() { auto t = Taker(gain); }", "void m() { auto t = make_shared<Taker>(gain); }", "void m() { auto t = N::Taker(gain); }", "void m() { N::take(gain); }", "void m() { both(gain); }", "void m() { Passes t(gain); }",
				"static void h(float& a) { a = 9.0; } void m() { Lamp::h(gain); }", "void m() { auto t = TakesPart(part); }",
			};
			for (const auto& [name, make] : engines()) {
				for (const char* code : writes) {
					const std::string where = name + ", " + code;
					const auto e = make();
					e->execute(std::string(takers) + "class Lamp { float gain = 2.0; Part part; " + code + " } Lamp lamp; var held = Lamp();");
					const std::string typed = said(*e, "void use(const Lamp& l) { l.m(); } use(lamp);"), untyped = said(*e, "void any(const var& l) { l.m(); } any(held);");
					check_true(typed.find("'l' is const") != std::string::npos, where + ": " + typed);
					check_true(untyped.find("'l' is const") != std::string::npos, where + ": " + untyped);
					check_eq(std::string("2.0 2.0 1.0"), answer(*e, "`${lamp.gain} ${held.gain} ${lamp.part.v}`"), where);
				}
			}
		});

		// ...and so is one given to another object's method, to a generic's instance or to a function whose result is that field
		test("a_field_given_away_is_judged_by_what_is_done_with_it_there", [this]() {
			struct reader { const char* code; const char* answer; bool guarded; };
			static const reader reads[] = {
				{ "float m() { return same(gain); }", "2.0", false },
				{ "float m() { float r = same(gain); r = 5.0; return r; }", "5.0", false },
				{ "float m() { other(gain) = 3.0; return spare; }", "3.0", false },
				{ "float m() { return whole(part).v; }", "1.0", false },
				{ "float m() { Part p = whole(part); p.v = 5.0; return p.v; }", "5.0", false },
				{ "float& h() { return same(gain); } float m() { return h(); }", "2.0", false },
				{ "float m() { return Sink::sback(gain); }", "2.0", false },
				{ "float m() { Sink s; return s.look(gain); }", "2.0", false },
				{ "float m() { Sink s; return s.val(xs[1]); }", "4.0", false },
				{ "float m() { Sink s; s.keep(gain); return s.n; }", "2.0", false },
				{ "float m() { Sink s; return s.back(gain); }", "2.0", false },
				{ "float m() { return Sink().look(gain); }", "2.0", false },
				{ "float m() { return make().look(gain); }", "2.0", false },
				{ "float m() { shared_ptr<Sink> s = make_shared<Sink>(); return s->look(gain); }", "2.0", false },
				{ "float m() { return sink.look(gain); }", "2.0", false },
				{ "float m() { Loud d; d.ring(gain); return gain; }", "2.0", false },
				{ "float m() { Loud l; Door& d = l; d.ring(gain); return gain; }", "2.0", true },
				{ "float m() { var s = Sink(); return s.look(gain); }", "2.0", true },
				{ "float m() { Dimmer d; return d.see(this); }", "2.0", false },
				{ "float m() { Pipe p; return p(gain) + (p + part).v; }", "3.0", false },
				{ "math::vec2 at = math::vec2(1.0, 2.0); float m() { return look(at).x; }", "1.0", false },
				{ "math::vec2 at = math::vec2(1.0, 2.0); float m() { return id(at).x; }", "1.0", false },
				{ "math::vec2 at = math::vec2(1.0, 2.0); float m() { math::vec2 v; put(v, at); return v.y; }", "2.0", false },
			};
			struct writer { const char* code; bool load_only; };   // load_only: the run time does not type a program's variable or a static field
			static const writer writes[] = {
				{ "void m() { same(gain) = 9.0; }", false },
				{ "void m() { same(gain) += 1.0; }", false },
				{ "void m() { same(xs[0])++; }", false },
				{ "void m() { same(same(gain)) = 9.0; }", false },
				{ "void m() { deep(gain) = 9.0; }", false },
				{ "void m() { N::same(gain) = 9.0; }", false },
				{ "void m() { float& r = same(gain); r = 9.0; }", false },
				{ "void m() { whole(part).v = 9.0; }", false },
				{ "void m() { either(true, gain, part.v) = 9.0; }", false },
				{ "void m() { over(same(gain)); }", false },
				{ "float& h() { return same(gain); } void m() { h() = 9.0; }", false },
				{ "static float& st(float& a) { return a; } void m() { Lamp::st(gain) = 9.0; }", false },
				{ "void m() { Sink::sback(gain) = 9.0; }", false },
				{ "void m() { Sink s; s.back(gain) = 9.0; }", false },
				{ "void m() { Sink s; s.take(gain); }", false },
				{ "void m() { Sink s; s.take(xs[0]); }", false },
				{ "void m() { Sink s; s.pass(gain); }", false },
				{ "void m() { Sink s; s.two(gain); }", false },
				{ "void m() { over(gain); }", false },
				{ "void m() { Sink s; s.part(part); }", false },
				{ "void m() { Sink().take(gain); }", false },
				{ "void m() { make().take(gain); }", false },
				{ "void m() { auto s = Sink(); s.take(gain); }", false },
				{ "void m() { shared_ptr<Sink> s = make_shared<Sink>(); s->take(gain); }", false },
				{ "void m() { array<Sink> s = [Sink()]; s[0].take(gain); }", false },
				{ "void m() { array<Sink> ss = [Sink()]; for (Sink& s : ss) { s.take(gain); } }", false },
				{ "shared_ptr<Sink> to = make_shared<Sink>(); void m() { to->take(gain); }", false },
				{ "void h(Sink& s) { s.take(gain); } void m() { Sink s; h(s); }", false },
				{ "void m() { Sink s; auto f = [&]() { s.take(gain); }; f(); }", false },
				{ "void m() { Door d; d.knock(gain); }", false },
				{ "void m() { Dimmer d; d.dim(this); }", false },
				{ "void m() { lampback(this).gain = 9.0; }", false },
				{ "void m() { Pipe p; (p + part).v = 9.0; }", false },
				{ "void m() { Pipe p; Part& r = p + part; r.v = 9.0; }", false },
				{ "void m() { Pipe p; p(gain) = 9.0; }", false },
				{ "void m() { Mute q; q(gain); }", false },
				{ "void m() { sink.take(gain); }", true },
				{ "static Sink own; void m() { own.take(gain); }", true },
				{ "math::vec2 at = math::vec2(1.0, 2.0); void m() { put(at, math::vec2(7.0, 7.0)); }", false },
				{ "array<math::vec2> at = [math::vec2(1.0, 2.0)]; void m() { put(at[0], math::vec2(7.0, 7.0)); }", false },
				{ "math::vec2 at = math::vec2(1.0, 2.0); void m() { N::put(at, math::vec2(7.0, 7.0)); }", false },
				{ "math::vec2 at = math::vec2(1.0, 2.0); void m() { id(at).x = 7.0; }", false },
				{ "N::Leaf leaf; void m() { put(leaf, N::Leaf()); id(leaf).v = 7.0; }", false },
				{ "N::Leaf leaf; void m() { id(leaf).v = 7.0; }", false },
				{ "void m() { put(gain, 9.0); }", false },
			};
			const auto program = [](const char* a_code) {
				return std::string(givers) + "class Lamp { float gain = 2.0; array<float> xs = [3.0, 4.0]; Part part; " + a_code + " }\n"
				       "class Dimmer { void dim(Lamp& l) { l.gain = 9.0; } float see(Lamp& l) { return l.gain; } } Lamp& lampback(Lamp& l) { return l; } Lamp lamp; var held = Lamp();\n";
			};
			for (const auto& [name, make] : engines()) {
				for (const reader& r : reads) {
					const std::string where = name + ", " + r.code;
					const auto e = make();
					std::string listing;
					e->disassembly_sink([&listing](const std::string& a_text, const std::string&) { listing += a_text; });
					e->execute(program(r.code) + "float use(const Lamp& l) { return l.m(); }");
					check_eq(std::string(r.answer), answer(*e, "use(lamp)"), where);
					if (name == "the vm") { check_eq(r.guarded, listing.find("CONST_GUARD") != std::string::npos, where); }
					e->disassembly_sink({});
					e->execute("float any(const var& l) { return l.m(); }");
					check_eq(std::string(r.answer), answer(*e, "any(held)"), where);
				}
				for (const writer& w : writes) {
					const std::string where = name + ", " + w.code;
					const std::string loaded = said(*make(), program(w.code) + "void use(const Lamp& l) { l.m(); }");
					check_true(loaded.find("cannot call 'm' on 'l': 'l' is const") != std::string::npos, where + ": " + loaded);
					const auto e = make();
					e->execute(program(w.code));
					const std::string before = answer(*e, "to_json(lamp)");
					if (!w.load_only) {
						const std::string typed = said(*e, "void use(const Lamp& l) { l.m(); } use(lamp);"), untyped = said(*e, "void any(const var& l) { l.m(); } any(held);");
						check_true(typed.find("'l' is const") != std::string::npos, where + ": " + typed);
						check_true(untyped.find("'l' is const") != std::string::npos, where + ": " + untyped);
						check_eq(before, answer(*e, "to_json(lamp)"), where);
						check_eq(before, answer(*e, "to_json(held)"), where);
					}
					e->execute("lamp.m();");
					check_true(before != answer(*e, "to_json(lamp)"), where + ": writes nothing");
				}
			}
		});

		// A default that names a field is the argument of a call that leaves it out, and of no other
		test("a_default_that_names_a_field_is_judged_as_the_argument_it_stands_for", [this]() {
			struct row { const char* code; bool load_only; };   // load_only: the run time judges no operator a method runs on its receiver
			static const row writes[] = {
				{ "int m(Coin& c = coin) { c.v++; return c.v; }", false }, { "int m(Coin& c = coin) { return c.bump(); }", false }, { "int m(int& k = n) { k++; return k; }", false },
				{ "int m(array<Coin>& cs = coins) { cs[0].v++; return cs[0].v; }", false }, { "int m(Coin& c = this.coin) { c.v++; return c.v; }", false }, { "int m(Coin& c = coins[1]) { c.v++; return c.v; }", false },
				{ "int m(shared_ptr<Coin> p = null, Coin& c = coin) { return c.bump(); }", false }, { "Coin& r(Coin& c = coin) { return c; } int m() { r().v = 9; return 0; }", false },
				{ "int m(string s = coin) { return s.size(); }", true },
			};
			for (const auto& [name, make] : engines()) {
				const auto program = [](const std::string& a_code) {
					return "class Coin { int v = 3; int bump() { v++; return v; } string to_string() { v++; return \"c\"; } }\n"
					       "class Row { Coin coin; array<Coin> coins = [Coin(), Coin()]; int n = 0; " + a_code + " int sum() { return coin.v + coins[0].v + coins[1].v + n; } } Row row; var held = Row();\n";
				};
				for (const row& w : writes) {
					const std::string where = name + ", " + w.code;
					const std::string loaded = said(*make(), program(w.code) + "int use(const Row& k) { return k.m(); }");
					check_true(loaded.find("cannot call 'm' on 'k': 'k' is const") != std::string::npos, where + ": " + loaded);
					const auto e = make();
					e->execute(program(w.code));
					if (!w.load_only) {
						const std::string typed = said(*e, "int use(const Row& k) { return k.m(); } use(row);"), untyped = said(*e, "int any(const var& k) { return k.m(); } any(held);");
						check_true(typed.find("'k' is const") != std::string::npos, where + ": " + typed);
						check_true(untyped.find("'k' is const") != std::string::npos, where + ": " + untyped);
						check_eq(std::string("9 9"), answer(*e, "`${row.sum()} ${held.sum()}`"), where);
					}
					e->execute("row.m();");
					check_true(answer(*e, "row.sum()") != "9", where + ": writes nothing");
				}
				const auto e = make();
				e->execute(program("int m(Coin& c = coin) { c.v++; return c.v; } int look(const Coin& c = coin) { return c.v; } Coin& r(Coin& c = coin) { return c; }") + "Coin mine;\n"
				           "string typed(const Row& k) { return `${k.m(mine)} ${k.look()} ${k.r().v} ${k.coin.v}`; } string any(const var& k) { return `${k.m(mine)} ${k.look()} ${k.r().v} ${k.coin.v}`; }");
				check_eq(std::string("4 3 3 3"), answer(*e, "typed(row)"), name);
				check_eq(std::string("5 3 3 3"), answer(*e, "any(held)"), name);
				e->execute("mine.v = 3; int both(const var& k) { int t = k.m(mine); return t + k.m(); }");
				check_true(answer(*e, "both(held)").find("'k' is const") != std::string::npos, name);
				const std::string stored = said(*e, "void set(const var& k) { k.r().v = 9; } set(held);");
				check_true(stored.find("'k' is const") != std::string::npos, name + ": " + stored);
				check_eq(std::string("4 9 9"), answer(*e, "`${mine.v} ${row.sum()} ${held.sum()}`"), name);
			}
		});

		// The answer a backend keeps of a method is an epoch's: a class or a function declared again is asked again
		test("a_taker_declared_again_is_asked_again", [this]() {
			for (const auto& [name, make] : engines()) {
				const auto e = make();
				e->execute("class Pick { float x = 0.0; Pick(float a) : x(a) {} } float pick(float a) { return a; } class Lamp { float gain = 2.0; float m() { return Pick(gain).x; } float f() { return pick(gain); } } Lamp lamp;"
				           "float use(const var& l) { float t = 0.0; for (int i = 0; i < 300; ++i) { t = l.m() + l.f(); } return t; }");
				check_eq(std::string("4.0"), answer(*e, "use(lamp)"), name);
				e->execute("class Pick { float x = 0.0; Pick(float& a) { a = 9.0; x = a; } }");
				check_true(answer(*e, "use(lamp)").find("'l' is const") != std::string::npos, name + ", its class");
				e->execute("class Pick { float x = 0.0; Pick(float a) : x(a) {} }");
				check_eq(std::string("4.0"), answer(*e, "use(lamp)"), name);
				check_eq(std::string("2.0"), answer(*e, "lamp.gain"), name);
			}
		});

		// The judging costs nothing until a class writes: the guard is compiled then, not before
		test("no_guard_is_compiled_while_no_class_writes", [this]() {
			for (const auto& [name, make] : engines()) {
				if (name == "the interpreter") { continue; }
				for (const row& r : table) {
					const std::string where = std::string(r.name) + ", " + name;
					const auto e = make();
					std::string listing;
					e->disassembly_sink([&listing](const std::string& a_text, const std::string&) { listing += a_text; });
					e->execute(std::string(plain) + r.declares);
					warm(*e, r, where);
					check_true(listing.find("CONST_GUARD") == std::string::npos, where);
					listing.clear();
					e->execute(writing);
					judged(*e, r, where);
					const bool listed = name == "the vm" && std::string(r.name) != "a default argument";   // a listing leaves a default's chunk out
					if (listed) { check_true(listing.find("CONST_GUARD") != std::string::npos, where); }
					e->disassembly_sink({});
				}
			}
		});

		// A body that runs as the class arrives finishes as it was compiled; its next call is judged
		test("a_body_that_runs_as_the_class_arrives_is_judged_at_its_next_call", [this]() {
			static const char* const bodies[] = {
				"int use(const var& v, bool now) { if (now) { arrive(); } return v + 1; }",
				"auto use = [](const var& v, bool now) { if (now) { arrive(); } return v + 1; };",
				"auto make(int q) { return [q](const var& v, bool now) { if (now) { arrive(); } return v + q; }; } auto use = make(1);",
			};
			for (const auto& [name, make] : engines()) {
				for (const char* body : bodies) {
					const auto e = make();
					e->add_function("arrive", [raw = e.get()]() { raw->execute(writing); });
					e->execute(std::string(plain) + body);
					check_eq(std::string("5"), answer(*e, "use(4, false)"), name + ", " + body);
					check_eq(std::string("5"), answer(*e, "use(4, true)"), name + ", " + body);
					check_eq(std::string("Cannot call 'operator+' on 'v': 'v' is const and 'operator+' writes its receiver (line 1)"), answer(*e, "use(p, false)"), name + ", " + body);
					check_eq(std::string("0"), answer(*e, "p.n"), name + ", " + body);
					check_eq(std::string("5"), answer(*e, "use(4, false)"), name + ", " + body);
				}
			}
		});

		// While no class writes, a re-run that makes a variable const refuses no code that runs for reading it; a class that writes later is
		// judged there
		test("a_variable_made_const_while_code_that_only_uses_it_runs", [this]() {
			const std::filesystem::path module = jai::foundry::test_temp_directory() / "const_arrival_flip_module.jai";
			for (const auto& [name, make] : engines()) {
				const auto e = make();
				e->import_recheck_interval(0);
				std::string next = "const var K = 2;", refused;
				write_module(module, "var K = 2;");
				e->add_function("flip", [&, raw = e.get()]() {
					write_module(module, next);
					try { raw->execute_file(module.generic_string()); } catch (const std::exception& error) { refused = error.what(); }
				});
				e->execute("[[warn_mode]];\nimport \"" + module.generic_string() + "\";\nstring probe(bool now) { int a = K + 1; if (now) { flip(); } int b = K + 1; return `${a} ${b}`; }");
				check_eq(std::string("3 3"), answer(*e, "probe(true)"), name);
				check_eq(std::string(), refused, name);
				next = "class W { int n = 0; int operator+(int k) { n += 1; return n + k; } } const var K = W();";
				e->execute("flip();");
				check_eq(std::string(), refused, name);
				check_eq(std::string("Cannot call 'operator+' on 'K': 'K' is const and 'operator+' writes its receiver (line 1)"), answer(*e, "probe(false)"), name);
				check_eq(std::string("0"), answer(*e, "K.n"), name);
			}
		});
	}

private:
	static constexpr const char* plain_class = "class P { int n = 0; }\n";
	static constexpr const char* plain = "class P { int n = 0; } P p;\n";
	static constexpr const char* writing = "class P { int n = 0; int operator+(int k) { n += 1; return n + k; } int operator-() { n += 1; return n; } "
	                                       "int to_int() { n += 1; return n; } bool to_bool() { n += 1; return true; } }\n";

	static constexpr const char* takers =
		"class Vec { float x = 0.0; float y = 0.0; Vec(float a, float b) : x(a), y(b) {} } class Ways { float x = 0.0; Ways(float a) : x(a) {} Ways(float a, float b) : x(a + b) {} } class Reader { float x = 0.0; Reader(const float& a) : x(a) {} }\n"
		"class Count { int n = 0; Count(const array<float>& a) : n(a.size()) {} } class Part { float v = 1.0; } class Holder { Part p; Holder(Part q) : p(q) {} } class Taker { float x = 0.0; Taker(float& a) { a = 9.0; } } class TakesPart { TakesPart(Part& a) { a.v = 9.0; } }\n"
		"class In { In(float& a) { a = 9.0; } } class Passes { Passes(float& a) { auto t = Taker(a); } } float twice(float& a) { a = 9.0; return a; } float mix(float a) { return a; } float mix(float a, float b) { return a + b; } void both(float& a) { a = 9.0; } void both(float& a, int k) { a = 8.0; }\n"
		"namespace N { class In { float x = 0.0; In(float a) : x(a) {} } class Taker { Taker(float& a) { a = 9.0; } } float twice(float a) { return a * 2.0; } void take(float& a) { a = 9.0; }"
		" namespace M { class In { float x = 0.0; In(float a) : x(a + 1.0) {} } float twice(float a) { return a * 2.0 + 1.0; } } }\n";

	static constexpr const char* givers =
		"class Part { float v = 1.0; }\n"
		"class Sink { float n = 0.0; void take(float& a) { a = 9.0; } void pass(float& a) { take(a); } void two(float& a) { a = 9.0; } void two(string a) {} void part(Part& p) { p.v = 9.0; } float look(float& a) { return a; } float val(float a) { return a; } void keep(const float& a) { n = a; } float& back(float& a) { return a; } static float& sback(float& a) { return a; } }\n"
		"class Pipe { Part& operator+(Part& p) { return p; } float& operator()(float& a) { return a; } } class Mute { void operator()(float& a) { a = 0.0; } }\n"
		"class Door { void knock(float& a) { a = 9.0; } void ring(float& a) { a = 9.0; } } class Loud : Door { void knock(float& a) override { a = 8.0; } void ring(float& a) override {} }\n"
		"float spare = 1.0; float& same(float& a) { return a; } float& other(float& a) { return spare; } Part& whole(Part& p) { return p; } float& either(bool b, float& x, float& y) { if (b) { return x; } return y; } float& deep(float& a) { return same(a); }\n"
		"void over(float& a) { a = 9.0; } void over(string a) {} void put<T>(T& x, const T& to) { x = to; } T& id<T>(T& x) { return x; } T look<T>(T& x) { return x; } Sink make() { return Sink(); } Sink sink;\n"
		"namespace N { class Leaf { float v = 1.0; } void put<T>(T& x, const T& to) { x = to; } float& same(float& a) { return a; } }\n";

	// what running a program says: "ran", or its error
	static std::string said(engine& a_engine, const std::string& a_code) {
		try { a_engine.execute(a_code); return "ran"; } catch (const std::exception& error) { return error.what(); }
	}

	template<class Row>
	void warm(engine& a_engine, const Row& a_row, const std::string& a_where) {
		for (int i = 0; i < 3; ++i) { check_eq(std::string(a_row.answer), answer(a_engine, a_row.warm), a_where + ", before"); }
	}
	template<class Row>
	void judged(engine& a_engine, const Row& a_row, const std::string& a_where) {
		check_eq(std::string(a_row.refusal) + " writes its receiver (line 1)", answer(a_engine, a_row.judged), a_where);
		check_eq(std::string("0"), answer(a_engine, "p.n"), a_where + ", nothing written");
		check_eq(std::string(a_row.answer), answer(a_engine, a_row.warm), a_where + ", after");
	}
	static std::string answer(engine& a_engine, const std::string& a_expression) {
		return a_engine.execute("string answered = \"\"; try { answered = `${" + a_expression + "}`; } catch (e) { answered = `${e}`; } answered;").to_string();
	}
	static void write_module(const std::filesystem::path& a_path, const std::string& a_text) {
		std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text;
		std::filesystem::last_write_time(a_path, std::filesystem::last_write_time(a_path) + std::chrono::seconds(2));
	}

	using maker = std::function<std::shared_ptr<engine>()>;
	static std::vector<std::pair<std::string, maker>> engines() {
		using access = jai::detail::engine_access;
		std::vector<std::pair<std::string, maker>> result {
			{ "the interpreter", [] { return engine_of(backend_type::interpreter); } },
			{ "the vm", [] { return engine_of(backend_type::vm); } },
			{ "the vm without proofs", [] { auto e = engine_of(backend_type::vm); e->type_proofs(false); return e; } },
			{ "the reference vm", [] { auto e = engine_of(backend_type::vm); e->vm_reference_mode(true); return e; } },
		};
		for (const access::loops place : { access::loops::when_hot, access::loops::never, access::loops::at_once }) {
			result.emplace_back("registers, loops " + std::to_string(static_cast<int>(place)), [place] {
				auto e = engine_of(backend_type::vm);
				access::register_vm(*e, true);
				access::register_loops(*e, place);
				return e;
			});
		}
		return result;
	}
	static std::shared_ptr<engine> engine_of(backend_type a_backend) {
		auto result = make_default_engine();
		result->set_backend(a_backend);
		jai::stdlib::register_all(*result);
		return result;
	}
};

} // namespace jai::foundry::tests

using const_arrival_tests = jai::foundry::tests::const_arrival_tests;
FOUNDRY_REGISTER(const_arrival_tests)
