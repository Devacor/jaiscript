#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/foundry.hpp>
#include "../case_table.hpp"

namespace jai::foundry::tests {

struct MakeSharedVec {
	int x = 0;
	MakeSharedVec() = default;
	explicit MakeSharedVec(int a_x) : x(a_x) {}
};

class make_shared_tests : public suite {
public:
	make_shared_tests() : suite("Make Shared") {}

	std::string outcome(const std::string& a_source, bool a_library = false) {
		auto eng = make_engine();
		if (a_library) { stdlib::register_all(eng); }
		dynamic_binder<MakeSharedVec>(*eng, "Vec")
			.constructor<>()
			.constructor<int>()
			.property("x", &MakeSharedVec::x)
			.build();
		std::string result;
		try {
			auto value = eng->execute(a_source);
			result = value.is_null() ? std::string("<null>") : value.to_string();
		} catch (const std::exception& e) {
			result = std::string("error: ") + e.what();
		}
		return result;
	}

	void same_as_new(const std::string& a_make_shared, const std::string& a_new, const std::string& a_expected) {
		auto spelled = outcome(a_make_shared);
		check_eq(a_expected, spelled);
		check_eq(outcome(a_new), spelled);
	}

	void forge_tests() override {
		// U& r = p over a handle p names p's object, as C++'s U& r = *p does: a later store to p neither reseats nor nulls r, a
		// store through r assigns into the object, and a U& parameter given a handle binds the same way. A null handle names nothing.
		// var& and shared_ptr<U>& still name the handle variable
		test("a_class_reference_over_a_handle_names_its_object", [this]() {
			const std::string u = "class U { int hp = 10; }\nshared_ptr<U> p = new U();\n";
			check_eq(std::string("10"), outcome(u + "U& r = p;\nshared_ptr<U> keep = p;\np = new U();\np.hp = 5;\nr.hp;"));
			check_eq(std::string("error: Reference to a destroyed object"), outcome(u + "U& r = p;\np = new U();\nr.hp;"));
			check_eq(std::string("error: Reference to a destroyed object"), outcome(u + "U& r = p;\np = null;\nr.hp = 3;\nr.hp;"));
			check_eq(std::string("3"), outcome(u + "U& r = p;\nshared_ptr<U> keep = p;\np = null;\nr.hp = 3;\nkeep.hp;"));
			check_eq(std::string("7"), outcome(u + "U& r = p;\nU t;\nt.hp = 7;\nr = t;\np.hp;"));
			check_eq(std::string("11"), outcome(u + "void heal(U& a) { p = new U(); a.hp += 1; }\nshared_ptr<U> keep = p;\nheal(p);\nkeep.hp;"));
			check_eq(std::string("11"), outcome(u + "array<shared_ptr<U>> ps = [p];\nvoid heal(U& a) { ps.clear(); a.hp += 1; }\nheal(ps[0]);\np.hp;"));
			check_eq(std::string("error: Reference target is null"), outcome("class U { int hp = 10; }\nshared_ptr<U> n = null;\nU& r = n;\nr.hp;"));
			check_eq(std::string("error: Reference target is null"), outcome("class U { int hp = 10; }\nshared_ptr<U> n = null;\nvoid f(U& a) {}\nf(n);\n0;"));
			check_eq(std::string("true"), outcome(u + "var& v = p;\np = null;\nv == null;"));
			check_eq(std::string("true"), outcome(u + "shared_ptr<U>& h = p;\np = null;\nh == null;"));
		});

		// null has no object: a U& over any slot that holds it raises where it binds, as over a null handle variable
		test("a_class_reference_over_null_raises_where_it_binds", [this]() {
			check_eq(std::string(3 * 42, '.'), outcome(R"jai(class U { int hp = 1; int eat(U& u) { return 1; } int operator+(U& u) { return 1; } int operator-(const U& u) { return 1; } int operator[](U& u) { return 1; } int operator()(U& u) { return 1; } }
class O { shared_ptr<U> h; var v = null; U& obj() { return h; } U& any() { return v; } int inside() { U& r = h; return 1; } }
O o; U me; shared_ptr<U> gh; var gv = null; string said = "";
array<shared_ptr<U>> hs = [null]; array<var> vs = [null]; map<string, shared_ptr<U>> ms = {"a": null}; map<string, var> mv = {"a": null};
int take(U& u) { return 1; } int look(const U& u) { return 1; } var nothing() { return null; }
void row(function<void()> f) { try { f(); said += "bound "; } catch (e) { said += `${e}` == "Reference target is null" ? "." : `${e} `; } }
for (int i = 0; i < 3; ++i) {
	row([]() { U& r = gh; }); row([]() { U& r = gv; }); row([]() { U& r = hs[0]; }); row([]() { U& r = vs[0]; }); row([]() { U& r = ms["a"]; }); row([]() { U& r = mv["a"]; }); row([]() { U& r = o.h; }); row([]() { U& r = o.v; }); row([]() { U& r = o.obj(); }); row([]() { U& r = o.any(); }); row([]() { const U& r = hs[0]; }); row([]() { const U& r = o.h; }); row([]() { o.inside(); }); row([]() { shared_ptr<U> l; U& r = l; }); row([]() { var l = null; U& r = l; });
	row([]() { shared_ptr<U> l; take(l); }); row([]() { var l = null; take(l); }); row([]() { take(gh); }); row([]() { take(gv); }); row([]() { take(hs[0]); }); row([]() { take(vs[0]); }); row([]() { take(ms["a"]); }); row([]() { take(mv["a"]); }); row([]() { take(o.h); }); row([]() { take(o.v); }); row([]() { take(o.obj()); }); row([]() { take(nothing()); }); row([]() { look(hs[0]); }); row([]() { look(vs[0]); }); row([]() { look(o.h); }); row([]() { look(nothing()); });
	row([]() { me.eat(hs[0]); }); row([]() { me.eat(o.h); }); row([]() { me + hs[0]; }); row([]() { me - hs[0]; }); row([]() { me[hs[0]]; }); row([]() { me(hs[0]); }); row([]() { for (U& u : hs) {} }); row([]() { for (const U& u : vs) {} }); row([]() { hs.for_each([](U& u) {}); }); row([]() { auto f = [](U& u) { return 1; }; f(hs[0]); }); row([]() { function<int(U&)> f = take; f(hs[0]); });
}
said)jai"));
		});

		test("a_var_given_null_keeps_nothing_of_the_handle_it_held", [this]() {
			check_eq(std::string("null null null null object"), outcome("class U { int hp = 10; }\n"
				"string local() { var w = make_shared<U>(); w = null; return reflect::type_of(w); }\n"
				"string parameter(var w) { w = null; return reflect::type_of(w); }\n"
				"string captured() { var w = make_shared<U>(); auto f = [&w]() { w = null; }; f(); return reflect::type_of(w); }\n"
				"var g = make_shared<U>(); g = null; shared_ptr<U> h = make_shared<U>(); h = null;\n"
				"`${local()} ${parameter(make_shared<U>())} ${captured()} ${reflect::type_of(g)} ${reflect::type_of(h)}`", true));
		});

		test("make_shared_answers_as_new_spells_it", [this]() {
			struct spelling_case { const char* code; const char* spelled_new; const char* expected; };
			const spelling_case cases[] = {
				{"shared_ptr<Vec> m = make_shared<Vec>(1); var n = m; n.x = 7; m.x", "shared_ptr<Vec> m = new Vec(1); var n = m; n.x = 7; m.x", "7"},
				{"auto m = make_shared<Vec>(); m.x", "auto m = new Vec(); m.x", "0"},
				{"class P { int a = 0; P(int v) { a = v; } } auto p = make_shared<P>(4); auto q = p; q.a = 9; p.a",
				 "class P { int a = 0; P(int v) { a = v; } } auto p = new P(4); auto q = p; q.a = 9; p.a", "9"},
				{"namespace ns { class A { int x = 3; } } auto a = make_shared<ns::A>(); a.x", "namespace ns { class A { int x = 3; } } auto a = new ns::A(); a.x", "3"},
				{"auto a = make_shared<array<int>>(); 1", "auto a = new array<int>(); 1", nullptr},
				{"auto a = make_shared<Vec>(1, 2, 3); 1", "auto a = new Vec(1, 2, 3); 1", nullptr},
			};
			check_each(cases, [this](const spelling_case& c) {
				const auto spelled = outcome(c.code);
				if (c.expected) { check_eq(std::string(c.expected), spelled); }
				check_eq(outcome(c.spelled_new), spelled);
			});
		});
		test("checker_types_it_as_shared_ptr", [this]() {
			same_as_new(
				"class P { int a = 2; } auto m = make_shared<P>(); shared_ptr<P> n = m; n.a",
				"class P { int a = 2; } auto m = new P(); shared_ptr<P> n = m; n.a", "2");
			check(outcome("class P { } auto m = make_shared<P>(); m = 5;").find("cannot assign 'int' to 'm' declared 'shared_ptr<P>'") != std::string::npos);
		});
		test("unknown_type_errors_like_new", [this]() {
			auto spelled = outcome("auto a = make_shared<Nope>(); 1");
			check(spelled != "1");
			check_eq(outcome("auto a = new Nope(); 1"), spelled);
		});
		test("missing_arguments_is_a_parse_error", [this]() {
			check_true(outcome("auto a = make_shared<Vec>; 1").rfind("error: parse failed:\n<script>:1:26: error: expected '(' after make_shared<T>", 0) == 0);
		});
		test("user_function_named_make_shared_stays_callable", [this]() {
			check_eq(std::string("6"), outcome("int make_shared(int v) { return v * 2; } make_shared(3)"));
			check_eq(std::string("5"), outcome("int make_shared(int v) { return v; } auto a = make_shared<Vec>(5); a.x"));
		});
		test("handle_results_and_stores_keep_the_declared_handle_type", [this]() {
			check_eq(std::string("111110"), outcome(R"(
				class Base { int v() { return 1; } }
				class Derived : Base { int v() override { return 2; } }
				class Holder {
					shared_ptr<Derived> d = new Derived();
					shared_ptr<Holder> link = null;
					shared_ptr<Base> as_base() { return d; }
					shared_ptr<Holder> me() { return shared_from_this(); }
				}
				int run() {
					shared_ptr<Holder> h = new Holder();
					h.link = new Holder();
					int total = 0;
					shared_ptr<Base> b = null;
					for (int i = 0; i < 5; ++i) { b = h.as_base(); total += b.v(); }
					b = new Base();
					total += b.v() * 100;
					shared_ptr<Holder> again = null;
					for (int i = 0; i < 3; ++i) { again = h.me(); }
					if (again == h) { total += 1000; }
					shared_ptr<Holder> x = null;
					for (int i = 0; i < 4; ++i) { x = h.link; }
					if (x == h.link && x != h) { total += 10000; }
					var dyn = h.as_base();
					dyn = new Holder();
					if (dyn != null) { total += 100000; }
					return total;
				}
				run()
			)"));
		});
		test("handle_result_and_store_of_another_class_raise", [this]() {
			auto eng = make_engine();
			auto r = eng->execute(R"([[warn_mode]];
				class Base { int v() { return 1; } }
				class Other { int w = 0; }
				class Holder {
					shared_ptr<Base> b = new Base();
					shared_ptr<Base> get() { return b; }
					shared_ptr<Other> wrong() { return b; }
				}
				string run() {
					string out = "";
					shared_ptr<Holder> h = new Holder();
					shared_ptr<Other> o = null;
					try { o = h.get(); out += "stored"; } catch (e) { out += e; }
					out += "|";
					try { o = h.wrong(); out += "returned"; } catch (e) { out += e; }
					return out;
				}
				run()
			)");
			check_eq(std::string("Cannot assign Base to 'o' (declared shared_ptr<Other>)|Cannot return Base from 'wrong' (declared -> shared_ptr<Other>)"), r.as<std::string>());
		});
	}
};

}

using make_shared_tests = jai::foundry::tests::make_shared_tests;
FOUNDRY_REGISTER(make_shared_tests)
