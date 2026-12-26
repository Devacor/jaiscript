#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace jai::foundry;

namespace jai::foundry::tests {

// Access is decided by where code is written: a lambda or a named function written inside a class's method, constructor or
// initializer has the family's access wherever it is called from, and code written outside has none whoever calls it. The
// receivers are var, so every access is judged when it runs; each row is the value read or the error's text.
class lexical_access_tests : public suite {
public:
	lexical_access_tests() : suite("Lexical Access") {}

	void expect_result(const std::string& a_program, const std::string& a_expected, const std::string& a_what = {}) {
		for (int variant = 0; variant < 2; ++variant) {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			if (variant == 1) {
				eng->type_proofs(false);
			}
			std::string got;
			try {
				got = eng->execute(a_program).as_string();
			} catch (const std::exception& e) {
				got = std::string("threw: ") + e.what();
			}
			check_eq(a_expected, got, a_what + (variant == 0 ? " default engine" : " proofs off"));
		}
	}

	// a file whose text makes a lambda and declares a function, each reading a private member of what it is handed
	static std::string shared_text_file() {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / "jai_lexical_access_shared_text.jai";
		std::ofstream(p, std::ios::binary | std::ios::trunc) << "LAST = [](var o) { return o.secret; };\nfunction reader(var o) { return o.secret; }\nNAMED = reader;\n";
		return p.generic_string();
	}

	void forge_tests() override {
		// one file's text run by include(expr) from a method and from a program's function is the text of each: what the method's
		// run makes has the class's access, what the other makes has none, in either order and for the values made before
		test("one_included_text_run_inside_and_outside_a_class_is_the_text_of_each", [this]() {
			const std::string head = "var LAST = null;\nvar NAMED = null;\nstring P = \"" + shared_text_file() + "\";\n" + R"JAI(
				string OUT = "";
				function row(string label, var f, var a) { try { OUT += label + " " + to_string(f(a)) + ";"; } catch (e) { OUT += label + " " + to_string(e) + ";"; } }
				class K { private: int secret = 7; public: K() {}
					function lambda_inside() { include(P); return LAST; }
					function named_inside() { include(P); return NAMED; }
				}
				function lambda_outside() { include(P); return LAST; }
				function named_outside() { include(P); return NAMED; }
				K k = K();
			)JAI";
			const std::string denied = "Cannot access private member 'secret' of class 'K';";
			expect_result(head + R"JAI(
				var first = lambda_outside();
				row("outside", first, k); row("inside", k.lambda_inside(), k); row("outside", lambda_outside(), k); row("first", first, k);
				var first_named = named_outside();
				row("outside", first_named, k); row("inside", k.named_inside(), k); row("outside", named_outside(), k); row("first", first_named, k);
				OUT;
			)JAI", "outside " + denied + "inside 7;outside " + denied + "first " + denied + "outside " + denied + "inside 7;outside " + denied + "first " + denied);
			expect_result(head + R"JAI(
				var first = k.lambda_inside();
				row("inside", first, k); row("outside", lambda_outside(), k); row("inside", k.lambda_inside(), k); row("first", first, k);
				var first_named = k.named_inside();
				row("inside", first_named, k); row("outside", named_outside(), k); row("inside", k.named_inside(), k); row("first", first_named, k);
				OUT;
			)JAI", "inside 7;outside " + denied + "inside 7;first 7;inside 7;outside " + denied + "inside 7;first 7;");
		});

		// every capture form, called in the method, after it returned, from a function, from another class, from a field
		test("a_lambda_written_in_a_class_has_its_access_wherever_it_is_called", [this]() {
			expect_result(R"JAI(
				string OUT = "";
				function row(string label, var v) { OUT += label + " " + to_string(v) + ";"; }
				function attempt(var f) { try { return f(); } catch (e) { return e; } }
				function attempt1(var f, var a) { try { return f(a); } catch (e) { return e; } }
				class Base {
				private: int base_secret = 4; int base_hidden() { return 40; }
				public: Base() {}
				}
				class K : Base {
				private:
					int secret = 7;
					int hidden() { return 70; }
					K(int s) { secret = s; }
				public:
					K() {}
					int shown() { return secret; }
					var kept = null;
					var from_initializer = [](var o) { return o.secret; };
					function bare() { auto l = [](var o) { return o.secret; }; return l(this); }
					function typed() { auto l = [](K o) { return o.secret; }; return l(this); }
					function by_value() { int k = 2; auto l = [k](var o) { return o.secret * k; }; return l(this); }
					function by_copy() { int k = 2; auto l = [=](var o) { return o.secret * k; }; return l(this); }
					function by_reference() { int k = 2; auto l = [&](var o) { return o.secret * k; }; return l(this); }
					function with_this() { auto l = [this](var o) { return o.secret + secret; }; return l(this); }
					function arrow() { auto l = (var o) => o.secret; return l(this); }
					function anonymous() { auto l = function(var o) { return o.secret; }; return l(this); }
					function with_try() { try { auto l = [](var o) { try { return o.secret; } catch (e) { return e; } }; return l(this); } catch (e) { return e; } }
					function make() { return [](var o) { return o.secret; }; }
					function make_capturing() { int k = 3; return [k](var o) { return o.secret * k; }; }
					function make_maker() { return []() { return [](var o) { return o.secret; }; }; }
					void keep() { kept = [](var o) { return o.secret; }; }
				}
				class Other { public: function calls(var f, var o) { try { return f(o); } catch (e) { return e; } } }
				function apply(var f, var o) { return f(o); }
				K k = K();
				Other other = Other();
				row("[]", attempt(() => k.bare()));
				row("typed", attempt(() => k.typed()));
				row("[k]", attempt(() => k.by_value()));
				row("[=]", attempt(() => k.by_copy()));
				row("[&]", attempt(() => k.by_reference()));
				row("[this]", attempt(() => k.with_this()));
				row("arrow", attempt(() => k.arrow()));
				row("function", attempt(() => k.anonymous()));
				row("try", attempt(() => k.with_try()));
				row("returned", attempt1(k.make(), k));
				row("returned [k]", attempt1(k.make_capturing(), k));
				row("handed to a function", attempt(() => apply(k.make(), k)));
				row("called in another class", other.calls(k.make(), k));
				row("made by a returned lambda", attempt1(attempt(k.make_maker()), k));
				k.keep();
				row("kept in a field", attempt1(k.kept, k));
				row("of a field initializer", attempt1(k.from_initializer, k));
				OUT;
			)JAI",
				"[] 7;"
				"typed 7;"
				"[k] 14;"
				"[=] 14;"
				"[&] 14;"
				"[this] 14;"
				"arrow 7;"
				"function 7;"
				"try 7;"
				"returned 7;"
				"returned [k] 21;"
				"handed to a function 7;"
				"called in another class 7;"
				"made by a returned lambda 7;"
				"kept in a field 7;"
				"of a field initializer 7;");
		});

		// a derived class's reaches its base's private members, a static method's the class's; so does a lambda it makes
		test("a_function_declared_in_a_method_has_the_class_access", [this]() {
			expect_result(R"JAI(
				string OUT = "";
				function row(string label, var v) { OUT += label + " " + to_string(v) + ";"; }
				function attempt(var f) { try { return f(); } catch (e) { return e; } }
				function attempt1(var f, var a) { try { return f(a); } catch (e) { return e; } }
				class Base {
				private: int base_secret = 4; int base_hidden() { return 40; }
				public: Base() {}
				}
				class K : Base {
				private:
					int secret = 7;
					int hidden() { return 70; }
					K(int s) { secret = s; }
				public:
					K() {}
					int shown() { return secret; }
					function nested() { function inner(var o) { return o.secret; } return inner(this); }
					function nested_typed() { function inner(K o) -> int { return o.secret; } return inner(this); }
					function nested_try() { try { function inner(var o) { try { return o.secret; } catch (e) { return e; } } return inner(this); } catch (e) { return e; } }
					function nested_lambda() { function inner() { return [](var o) { return o.hidden(); }; } auto l = inner(); return l(this); }
					function nested_base() { function inner(var o) { return o.base_secret + o.base_hidden(); } return inner(this); }
					function nested_handed() { function inner(var o) { return o.secret; } return apply(inner, this); }
					static function fixed(var o) { auto l = [](var p) { return p.secret; }; return l(o); }
					static function fixed_nested(var o) { function inner(var p) { return p.secret + p.hidden(); } return inner(o); }
				}
				function apply(var f, var o) { return f(o); }
				K k = K();
				row("nested", attempt(() => k.nested()));
				row("typed", attempt(() => k.nested_typed()));
				row("try", attempt(() => k.nested_try()));
				row("a lambda it makes", attempt(() => k.nested_lambda()));
				row("members of the base", attempt(() => k.nested_base()));
				row("handed to a function", attempt(() => k.nested_handed()));
				row("lambda in a static method", attempt(() => K::fixed(k)));
				row("nested in a static method", attempt(() => K::fixed_nested(k)));
				OUT;
			)JAI",
				"nested 7;"
				"typed 7;"
				"try 7;"
				"a lambda it makes 70;"
				"members of the base 44;"
				"handed to a function 7;"
				"lambda in a static method 7;"
				"nested in a static method 77;");
		});

		// a function, a lambda and a builtin's callback called from a method, a static method and a coroutine method
		test("code_written_outside_a_class_has_no_access_whoever_calls_it", [this]() {
			expect_result(R"JAI(
				string OUT = "";
				function row(string label, var v) { OUT += label + " " + to_string(v) + ";"; }
				function attempt(var f) { try { return f(); } catch (e) { return e; } }
				function attempt1(var f, var a) { try { return f(a); } catch (e) { return e; } }
				class Base {
				private: int base_secret = 4; int base_hidden() { return 40; }
				public: Base() {}
				}
				class K : Base {
				private:
					int secret = 7;
					int hidden() { return 70; }
					K(int s) { secret = s; }
				public:
					K() {}
					int shown() { return secret; }
					function calls() { try { return peek(this); } catch (e) { return e; } }
					function calls_try() { try { return peek_try(this); } catch (e) { return e; } }
					int calls_typed_result() { return peek_int(this); }
					function calls_in_a_loop() { int total = 0; for (int i = 0; i < 3; ++i) { total += peek_sum(this, i); } return total; }
					function calls_lambda() { try { return outside(this); } catch (e) { return e; } }
					function calls_capturing_lambda() { try { return outside_capturing(this); } catch (e) { return e; } }
					function maps() { try { array<var> xs = [this]; array<var> ys = array::map(xs, peek_try); return ys[0]; } catch (e) { return e; } }
					function hands() { return attempt1(peek, this); }
					static function fixed(var o) { try { return peek(o); } catch (e) { return e; } }
					coroutine var steps(var o) { try { yield peek(o); } catch (e) { yield e; } }
				}
				function peek(var p) { return p.secret; }
				function peek_try(var p) { try { return p.secret; } catch (e) { return e; } }
				function peek_int(var p) -> int { return p.secret; }
				function peek_sum(var p, int n) -> int { return p.secret + n; }
				auto outside = [](var p) { return p.secret; };
				int factor = 2;
				auto outside_capturing = [factor](var p) { return p.secret * factor; };
				class Other { public: function reads(var o) { try { auto l = [](var p) { return p.secret; }; return l(o); } catch (e) { return e; } } }
				K k = K();
				Other other = Other();
				row("a function a method calls", k.calls());
				row("with a try in both", k.calls_try());
				row("with a declared result", attempt(() => k.calls_typed_result()));
				row("in a loop", attempt(() => k.calls_in_a_loop()));
				row("a lambda written outside", k.calls_lambda());
				row("a capturing one", k.calls_capturing_lambda());
				row("a callback of a builtin", k.maps());
				row("handed on", k.hands());
				row("from a static method", K::fixed(k));
				var co = k.steps(k);
				row("from a coroutine method", co.next());
				row("a lambda of another class", other.reads(k));
				row("at program scope", attempt(() => peek(k)));
				OUT;
			)JAI",
				"a function a method calls Cannot access private member 'secret' of class 'K';"
				"with a try in both Cannot access private member 'secret' of class 'K';"
				"with a declared result Cannot access private member 'secret' of class 'K';"
				"in a loop Cannot access private member 'secret' of class 'K';"
				"a lambda written outside Cannot access private member 'secret' of class 'K';"
				"a capturing one Cannot access private member 'secret' of class 'K';"
				"a callback of a builtin Cannot access private member 'secret' of class 'K';"
				"handed on Cannot access private member 'secret' of class 'K';"
				"from a static method Cannot access private member 'secret' of class 'K';"
				"from a coroutine method Cannot access private member 'secret' of class 'K';"
				"a lambda of another class Cannot access private member 'secret' of class 'K';"
				"at program scope Cannot access private member 'secret' of class 'K';");
		});

		// and a coroutine method's body, its lambda and its nested function
		test("private_methods_writes_and_constructors_follow_where_the_code_is_written", [this]() {
			expect_result(R"JAI(
				string OUT = "";
				function row(string label, var v) { OUT += label + " " + to_string(v) + ";"; }
				function attempt(var f) { try { return f(); } catch (e) { return e; } }
				function attempt1(var f, var a) { try { return f(a); } catch (e) { return e; } }
				class Base {
				private: int base_secret = 4; int base_hidden() { return 40; }
				public: Base() {}
				}
				class K : Base {
				private:
					int secret = 7;
					int hidden() { return 70; }
					K(int s) { secret = s; }
				public:
					K() {}
					int shown() { return secret; }
					function writer() { return [](var o) { o.secret = o.secret + 1; o.secret += 1; o.secret++; return o.secret; }; }
					function caller() { return [](var o) { return o.hidden(); }; }
					function constructs() { return []() { K made = K(9); return made.shown(); }; }
					function constructs_new() { return []() { auto made = new K(8); return made.shown(); }; }
					coroutine var steps(var o) { yield o.secret; auto l = [](var p) { return p.hidden(); }; yield l(o); function inner(var p) { return p.secret + 1; } yield inner(o); }
					function calls_writer() { try { return poke(this); } catch (e) { return e; } }
					function calls_caller() { try { return call_hidden(this); } catch (e) { return e; } }
				}
				function poke(var p) { p.secret = 1; return "wrote"; }
				function bump(var p) { p.secret += 1; return "wrote"; }
				function step(var p) { p.secret++; return "wrote"; }
				function call_hidden(var p) { return p.hidden(); }
				K k = K();
				row("writes", attempt1(k.writer(), k));
				row("a private method", attempt1(k.caller(), k));
				row("a private constructor", attempt(k.constructs()));
				row("through new", attempt(k.constructs_new()));
				var co = k.steps(k);
				row("a coroutine method", attempt(() => co.next()));
				row("its lambda", attempt(() => co.next()));
				row("its nested function", attempt(() => co.next()));
				row("outside: a write", k.calls_writer());
				row("outside: a compound write", attempt1(bump, k));
				row("outside: an increment", attempt1(step, k));
				row("outside: a private method", k.calls_caller());
				row("still", k.shown());
				OUT;
			)JAI",
				"writes 10;"
				"a private method 70;"
				"a private constructor 9;"
				"through new 8;"
				"a coroutine method 7;"
				"its lambda 70;"
				"its nested function 8;"
				"outside: a write Cannot access private member 'secret' of class 'K';"
				"outside: a compound write Cannot access private member 'secret' of class 'K';"
				"outside: an increment Cannot access private member 'secret' of class 'K';"
				"outside: a private method Cannot access private member 'hidden' of class 'K';"
				"still 7;");
		});

		// an accessor's access is the property's: a store asks for the setter's, a read for the getter's, a compound store and ++/--
		// for both; the class's own code and a derived class's use the property freely
		test("an_accessors_access_decides_the_property_spelling", [this]() {
			expect_result(R"JAI(
				string OUT = "";
				function row(string label, var v) { OUT += label + " " + to_string(v) + ";"; }
				function attempt1(var f, var a) { try { return f(a); } catch (e) { return e; } }
				class Vault {
				private:
					int gold = 5;
					void _set_coins(int v) { gold = v; }
					int _get_hoard() { return gold * 10; }
				public:
					Vault() {}
					int _get_coins() { return gold; }
					void _set_hoard(int v) { gold = v / 10; }
					int shown() { return gold; }
					function inside() { auto l = [](var o) { o.coins = 20; o.coins += 1; o.coins++; ++o.coins; o.hoard = o.hoard + 10; o.hoard += 10; o.hoard++; return o.coins * 1000 + o.hoard; }; return l(this); }
				}
				class Deep : Vault { public: function derived(var o) { o.coins = 9; o.coins += 1; return o.hoard; } }
				function read_coins(var o) { return o.coins; }
				function write_coins(var o) { o.coins = 3; return "wrote"; }
				function add_coins(var o) { o.coins += 1; return "wrote"; }
				function step_coins(var o) { o.coins++; return "wrote"; }
				function pre_coins(var o) { ++o.coins; return "wrote"; }
				function read_hoard(var o) { return o.hoard; }
				function write_hoard(var o) { o.hoard = 70; return "wrote"; }
				function add_hoard(var o) { o.hoard += 10; return "wrote"; }
				function step_hoard(var o) { o.hoard--; return "wrote"; }
				function call_setter(var o) { o._set_coins(4); return "wrote"; }
				function call_getter(var o) { return o._get_hoard(); }
				auto v = new Vault();
				row("read through a public getter", attempt1(read_coins, v));
				row("store through a private setter", attempt1(write_coins, v));
				row("compound store", attempt1(add_coins, v));
				row("x++", attempt1(step_coins, v));
				row("++x", attempt1(pre_coins, v));
				row("untouched", v.shown());
				row("store through a public setter", attempt1(write_hoard, v));
				row("stored", v.shown());
				row("read through a private getter", attempt1(read_hoard, v));
				row("compound store", attempt1(add_hoard, v));
				row("x--", attempt1(step_hoard, v));
				row("the setter by name", attempt1(call_setter, v));
				row("the getter by name", attempt1(call_getter, v));
				row("untouched", v.shown());
				row("a lambda written in the class", v.inside());
				auto d = new Deep();
				row("a derived class", d.derived(d));
				OUT;
			)JAI",
				"read through a public getter 5;"
				"store through a private setter Cannot access private member 'coins' of class 'Vault';"
				"compound store Cannot access private member 'coins' of class 'Vault';"
				"x++ Cannot access private member 'coins' of class 'Vault';"
				"++x Cannot access private member 'coins' of class 'Vault';"
				"untouched 5;"
				"store through a public setter wrote;"
				"stored 7;"
				"read through a private getter Cannot access private member 'hoard' of class 'Vault';"
				"compound store Cannot access private member 'hoard' of class 'Vault';"
				"x-- Cannot access private member 'hoard' of class 'Vault';"
				"the setter by name Cannot access private member '_set_coins' of class 'Vault';"
				"the getter by name Cannot access private member '_get_hoard' of class 'Vault';"
				"untouched 7;"
				"a lambda written in the class 25250;"
				"a derived class 100;");
		});

		// with a receiver of a declared class the load reports it, in the raise's text
		test("the_load_reports_a_property_whose_accessor_is_private", [this]() {
			const std::string vault = R"JAI(
				class Vault {
				private:
					int gold = 5;
					void _set_coins(int v) { gold = v; }
					int _get_hoard() { return gold * 10; }
				public:
					Vault() {}
					int _get_coins() { return gold; }
					void _set_hoard(int v) { gold = v / 10; }
					int shown() { return gold; }
					function inside() { auto l = [](var o) { o.coins = 20; o.coins += 1; o.coins++; ++o.coins; o.hoard = o.hoard + 10; o.hoard += 10; o.hoard++; return o.coins * 1000 + o.hoard; }; return l(this); }
				}
				class Deep : Vault { public: function derived(var o) { o.coins = 9; o.coins += 1; return o.hoard; } }
				Vault v;
			)JAI";
			const std::string coins = "error: Cannot access private member 'coins' of class 'Vault'";
			const std::string hoard = "error: Cannot access private member 'hoard' of class 'Vault'";
			const std::pair<const char*, const std::string*> refused[] = {
				{"v.coins = 3;", &coins}, {"v.coins += 1;", &coins}, {"v.coins++;", &coins}, {"++v.coins;", &coins},
				{"int read = v.hoard;", &hoard}, {"v.hoard += 10;", &hoard}, {"v.hoard--;", &hoard},
			};
			for (const auto& [statement, text] : refused) {
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				std::string got = "loaded";
				try {
					eng->execute(vault + statement);
				} catch (const std::exception& e) {
					got = e.what();
				}
				check_true(got.find(*text) != std::string::npos, std::string(statement) + " -> " + got);
			}
			expect_result(vault + "int read = v.coins; v.hoard = 70; to_string(read) + to_string(v.shown());", "57");
		});

		// [[warn_mode]] opts out of the load's check alone
		test("a_private_static_of_a_namespaces_class_is_private_as_a_programs_is", [this]() {
			const std::string members = "{ private: static int count = 4; static int hid(int a) { return a + 1; } public: static int ok(int a) { return hid(a) + NAME::hid(a) + NAME::count; } }";
			const auto rows = [&](const std::string& a_name, const std::string& a_classes) {
				std::string text = "[[warn_mode]];\n" + a_classes + R"JAI(
					string told(var f) { try { return to_string(f()); } catch (e) { return `${e}`; } }
					`${NAME::ok(1)} ${told([]() { return NAME::hid(1); })};${told([]() { auto f = NAME::hid; return f(1); })};${told([]() { return NAME::count; })}`;
				)JAI";
				for (size_t at; (at = text.find("NAME")) != std::string::npos;) { text.replace(at, 4, a_name); }
				const std::string denied = "' of class '" + a_name + "'";
				expect_result(text, "8 Cannot access private member 'hid" + denied + ";Cannot access private member 'hid" + denied + ";Cannot access private member 'count" + denied);
			};
			rows("P", "class P " + members);
			rows("ns::C", "namespace ns { class C " + members + " }");
			rows("a::b::C", "namespace a::b { class C " + members + " }");
			rows("ns::D", "namespace ns { class C {} class D : C " + members + " }");
		});

		// a use of an operator or a conversion is a call of it, judged where the use is written
		test("a_private_operator_or_conversion_answers_its_family_alone", [this]() {
			const std::string members = R"JAI(
				private:
					int v = 1;
					int operator[](int i) { return 10 + i; }
					int operator()(int i) { return 20 + i; }
					int operator+(const P& o) { return 30; }
					int operator-() { return 31; }
					int operator-(int k) { return 32; }
					P& operator+=(int k) { v += k; return this; }
					P& operator++() { ++v; return this; }
					int operator++(int) { return v++; }
					P& operator=(int k) { v = k; return this; }
					bool operator==(const P& o) { return true; }
					bool operator<(const P& o) { return v < o.v; }
					int to_int() { return 5; }
					bool to_bool() { return true; }
					string to_string() { return "S"; }
				public:
					P() {}
					P(int n) : v(n) {}
					P& operator-=(int k) { v -= k; return this; }
			)JAI";
			// a use, the member it runs, what the family reads, and whether a load that knows the class refuses it
			struct row { const char* use; const char* member; const char* inside; bool at_load; };
			const row rows[] = {
				{"return `${p[1]}`;", "operator[]", "11", true},
				{"return `${p(1)}`;", "operator()", "21", true},
				{"return `${p + q}`;", "operator+", "30", true},
				{"return `${-p}`;", "operator-", "31", true},
				{"p += 1; return \"done\";", "operator+=", "done", true},
				{"++p; return \"done\";", "operator++", "done", true},
				{"p++; return \"done\";", "operator++", "done", true},
				{"p = 5; return \"done\";", "operator=", "done", true},
				{"array<var> xs = [p]; xs[0] = 5; return \"done\";", "operator=", "done", false},
				{"map<string, var> m = {\"k\": p}; m[\"k\"] = 5; return \"done\";", "operator=", "done", false},
				{"return `${p == q}`;", "operator==", "true", true},
				{"return `${p != q}`;", "operator==", "false", true},
				{"return `${p < q}`;", "operator<", "true", true},
				{"int i = p; return `${i}`;", "to_int", "5", true},
				{"if (p) { return \"yes\"; } return \"no\";", "to_bool", "yes", true},
				{"return `${p}`;", "to_string", "S", true},
				{"return \"a\" + p;", "to_string", "aS", true},
				{"string s = p; return s;", "to_string", "S", true},
				{"shared_ptr<P> h = make_shared<P>(); return `${h[1]}`;", "operator[]", "11", false},
				{"array<P> xs = [q, p]; xs.sort(); return `${xs.size()}`;", "operator<", "2", false},
				{"array<P> xs = [q]; return `${xs.contains(p)}`;", "operator==", "true", false},
				{"map<P, int> m; m[p] = 1; m[q] = 2; return `${m.size()}`;", "operator<", "2", false},
				{"p -= 1; return \"done\";", nullptr, "done", false},
			};
			for (const auto& [use, member, inside, at_load] : rows) {
				const std::string refused = member ? "Cannot access private member '" + std::string(member) + "' of class 'P'" : std::string(inside);
				const std::string classes = "class P {" + members + "static string family(var p, var q) { " + use + " } }\n class D : P { static string derived(var p, var q) { " + use + " } }\n";
				const std::string caught = "string outside(var p, var q) { " + std::string(use) + " }\n string run(function f) { try { return f(P(1), P(2)); } catch (e) { return `${e}`; } }\n";
				expect_result(classes + caught + "run([](var p, var q) { return P::family(p, q); });", inside, std::string("the class: ") + use);
				expect_result(classes + caught + "run([](var p, var q) { return D::derived(p, q); });", inside, std::string("a derived class: ") + use);
				expect_result(classes + caught + "run(outside);", refused, std::string("outside: ") + use);
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				std::string loaded;
				try { loaded = eng->execute(classes + "string typed(P p, P q) { " + use + " }\n \"loaded\";").as_string(); } catch (const std::exception& e) { loaded = e.what(); }
				check_true(loaded.find(at_load ? refused : std::string("loaded")) != std::string::npos, std::string("a load that knows the class: ") + use + " -> " + loaded);
			}
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			check_eq(std::string("S"), eng->text_of(eng->execute("class P {" + members + "}\n P(3);")).value(), "the host reaches every member");
		});
		// a default argument is written where its function is: it reads the class's members ahead of the namespace's names, its private ones too
		// one text run by include(expr) from the methods of two classes: a lambda or a region's body in it is the code of each
		test("one_included_text_run_in_two_classes_is_the_code_of_each", [this]() {
			const std::filesystem::path file = std::filesystem::temp_directory_path() / "jai_lexical_access_two_classes.jai";
			std::ofstream(file, std::ios::binary | std::ios::trunc) << "MADE = [](var o) { return o.secret; };\nparallel_for (int i = 0; i < 2; ++i) { OUT[i] = 0.0; for (int n = 0; n < TIMES; ++n) { OUT[i] = ITEMS[i].secret + n; } }\n";
			const std::string program = "var MADE = null; array<float> OUT = [0.0, 0.0]; array<var> ITEMS = []; int TIMES = 1; string P = \"" + file.generic_string() + "\";\n" + R"JAI(
				class K { private: float secret = 7.0; public: var run() { MADE = null; include(P); return MADE; } }
				class L { private: float secret = 9.0; public: var run() { MADE = null; include(P); return MADE; } }
				string read(var f, var o) { try { return `${f(o)} `; } catch (e) { return `[${e}] `; } }
				string region(var by, var held) { ITEMS = [held, held]; OUT = [0.0, 0.0]; try { by.run(); return `${OUT} `; } catch (e) { return `[${e}] `; } }
				string all() {
					string s = ""; K k; L l; ITEMS = [k, k]; var of_k = k.run(); ITEMS = [l, l]; var of_l = l.run();
					for (int turn = 0; turn < 60; ++turn) { s = read(of_k, k) + read(of_l, l) + read(of_k, l) + read(of_l, k); }
					for (int times : [1, 60, 60]) { TIMES = times; s += region(k, k) + region(l, l) + region(k, l) + region(l, k); }
					return s;
				}
				all())JAI";
			const std::string no_k = "[Cannot access private member 'secret' of class 'K'] ", no_l = "[Cannot access private member 'secret' of class 'L'] ", hot = "[66.0, 66.0] [68.0, 68.0] " + no_l + no_k;
			for (const bool registers : {false, true}) {
				for (const size_t workers : {size_t{1}, size_t{4}}) {
					auto eng = make_engine();
					jai::detail::engine_access::register_vm(*eng, registers);
					jai::stdlib::register_all(eng);
					eng->parallel_thread_count(workers);
					check_eq("7.0 9.0 " + no_l + no_k + "[7.0, 7.0] [9.0, 9.0] " + no_l + no_k + hot + hot, eng->execute(program).as_string(), std::to_string(workers) + (registers ? " workers, registers" : " workers"));
				}
			}
		});

		// a class declared again, by a second execute or by its file run again: a lambda its first text made reads the private members of the
		// objects there are, old and new, and of no other class's
		test("a_lambda_kept_past_its_classes_text", [this]() {
			const std::string file = (std::filesystem::temp_directory_path() / "jai_lexical_access_declared_again.jai").generic_string();
			const std::string texts[] = {
				"class C { private: float hp = 1.0; public: static var typed() { return (C& o) => o.hp; } static var loose() { return (var o) => o.hp; } var with() { return [this](var o) { return o.hp + hp * 100.0; }; } }",
				"class C { int pad = 7; string name = \"n\"; private: float hp = 2.0; public: static var typed() { return (C& o) => o.hp * 10.0; } static var loose() { return null; } var with() { return null; } }",
				"class C { private: string pad = \"p\"; public: static var typed() { return null; } static var loose() { return null; } var with() { return null; } private: float hp = 3.0; }" };
			const std::string ask = R"JAI(class Else { private: float hp = 9.0; } var typed = C::typed(); var loose = C::loose(); var with = C().with(); var old = C(); var other = Else();
				string one(var f, var o) { try { return `${f(o)} `; } catch (e) { return `[${e}] `; } }
				string all(var a, var b, int times) { string s = ""; for (int i = 0; i < times; ++i) { s = ""; for (var f : [typed, loose, with]) { s += one(f, a) + one(f, b); } } return s + "| "; })JAI";
			for (const bool files : {false, true}) {
				for (const bool registers : {false, true}) {
					auto eng = make_engine();
					jai::detail::engine_access::register_vm(*eng, registers);
					jai::stdlib::register_all(eng);
					const auto declare = [&](const std::string& text) {
						if (!files) { eng->execute(text); return; }
						std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
						eng->execute_file(file);
					};
					declare(texts[0]);
					eng->execute(ask);
					std::string got = eng->execute("all(old, other, 60)").as_string();
					declare(texts[1]);
					eng->execute("var fresh = C();");
					got += eng->execute("all(old, fresh, 60) + all(fresh, other, 60)").as_string();
					eng->execute("old = null; with = loose;");
					declare(texts[2]);
					got += eng->execute("var last = C(); all(fresh, last, 60) + all(last, other, 60)").as_string();
					const std::string typed_no = "[Cannot pass Else to parameter 'o' of lambda (declared C&)] ", no = "[Cannot access private member 'hp' of class 'Else'] ";
					check_eq("1.0 " + typed_no + "1.0 " + no + "101.0 " + no + "| 1.0 2.0 1.0 2.0 101.0 102.0 | 2.0 " + typed_no + "2.0 " + no + "102.0 " + no + "| 2.0 3.0 2.0 3.0 2.0 3.0 | 3.0 " + typed_no + "3.0 " + no + "3.0 " + no + "| ",
					         got, std::string(files ? "the file run again" : "a second execute") + (registers ? ", registers" : ""));
				}
			}
		});

		test("a_default_argument_has_the_names_and_the_access_of_its_function", [this]() {
			const struct { const char* what; const char* program; const char* expected; } rows[] = {
				{"a private field of this", "class K { private: int q = 3; public: int g(int a = this.q) { return a; } } `${K().g()} ${K().g(5)}`", "3 5"},
				{"a private static", "class K { private: static int p() { return 3; } public: int g(int a = K::p()) { return a; } static int s(int a = p() + K::p()) { return a; } } `${K().g()} ${K::s()}`", "3 6"},
				{"super::", "class B { int m() { return 1; } } class K : B { override int m() { return 7; } int g(int a = super::m() * 10 + m()) { return a; } } `${K().g()}`", "17"},
				{"an operator", "class K { private: int q = 3; public: int operator()(int a = this.q) { return a; } } K k; `${k()}`", "3"},
				{"a constructor", "class K { private: int q = 3; static int p() { return 4; } public: int w = 0; K(int a = this.q + K::p()) { w = a; } } `${K().w}`", "7"},
				{"a coroutine", "class K { private: int q = 3; static int p() { return 4; } public: coroutine int g(int a = this.q + K::p()) { yield a; } } `${K().g().next()}`", "7"},
				{"a lambda a method keeps", "class K { private: static int p() { return 3; } public: var g() { return [](int a = K::p()) { return a; }; } } `${K().g()()}`", "3"},
				{"a function a method declares", "class K { private: int q = 4; static int p() { return 3; } public: var g() { int f(int a = K::p() + q) { return a; } return f; } } K k; `${k.g()()}`", "7"},
				{"a lambda in the default", "class K { private: int q = 3; public: int g(int a = [&]() { q += 1; return q; }()) { return a * 10 + q; } } `${K().g()}`", "44"},
				{"a field the namespace names too", "namespace N { int v = 100; class K { int v = 4; int g(int a = v + 1) { v += 1; return a * 1000 + v; } } } var k = N::K(); `${k.g()} ${k.g()} ${N::v}`", "5005 6006 100"},
				{"a method the namespace names too", "namespace N { int f() { return 100; } class K { int f() { return 4; } int g(int a = f() + 1) { return a * 1000 + f(); } } } `${N::K().g()}`", "5004"},
				{"a base's field the namespace names too", "namespace N { int v = 100; class B { int v = 4; } class K : B { int g(int a = v + 1) { return a * 1000 + v; } } } `${N::K().g()}`", "5004"},
				{"a constructor's field the namespace names too", "namespace N { int v = 100; class K { int v = 4; int w = 0; K(int a = v + 1) { w = a * 1000 + v; } } } `${N::K().w}`", "5004"},
				{"in a loop", "namespace N { int v = 100; class K { private: int v = 4; public: int g(int a = v + this.v) { return a * 1000 + v; } } } int run() { var k = N::K(); int s = 0; for (int i = 0; i < 300; ++i) { s += k.g(); } return s; } `${run()}`", "2401200"},
			};
			for (const auto& row : rows) { expect_result(row.program, row.expected, row.what); }
		});
	}
};

}

using lexical_access_tests = jai::foundry::tests::lexical_access_tests;
FOUNDRY_REGISTER(lexical_access_tests)
