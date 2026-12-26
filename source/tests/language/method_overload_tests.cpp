// Tests for script-method overloading by arity and parameter type (mirrors the resolution
// JaiScript already does for constructors).

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include "../case_table.hpp"

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class method_overload_tests : public suite {
public:
    method_overload_tests() : suite("Method Overload Tests") {}

    void forge_tests() override {

        test("overload_by_arity", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Calc {
                    int add(int a) { return a + 100; }
                    int add(int a, int b) { return a + b; }
                }
                auto c = Calc();
            )");
            check_eq(eng->execute("c.add(5)").as<int>(), 105);
            check_eq(eng->execute("c.add(5, 7)").as<int>(), 12);
        });

        test("overload_by_type", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Printer {
                    string render(int x) { return "int"; }
                    string render(string s) { return "string"; }
                }
                auto p = Printer();
            )");
            check_eq(eng->execute("p.render(5)").as<std::string>(), std::string("int"));
            check_eq(eng->execute("p.render(\"hi\")").as<std::string>(), std::string("string"));
        });

        // Overload sets must survive a reload (rebuild, not collapse to last-declared).
        test("overload_set_survives_reload", [&]() {
            auto eng = make_engine();
            const char* def = R"(
                class Calc {
                    int add(int a) { return a + 100; }
                    int add(int a, int b) { return a + b; }
                }
            )";
            eng->execute(def);
            eng->execute("auto c = Calc();");
            check_eq(eng->execute("c.add(5)").as<int>(), 105);
            eng->execute(def); // reload, identical
            check_eq(eng->execute("c.add(5)").as<int>(), 105);
            check_eq(eng->execute("c.add(5, 7)").as<int>(), 12);
        });

        // ------------------------------------------------------- parameter defaults
        // A callable with N params of which K have trailing
        // defaults is callable with N-K..N args UNIFORMLY - instance methods, ctors
        // (incl. this()/super() delegation), static methods, namespace functions -
        // matching what free functions always did. Resolution gates share ONE kernel
        // (arity_accepts, core/overload_resolution.hpp); binding already evaluated
        // defaults on both backends.

        test("trailing_defaults_fill_at_every_callable_kind", [&]() {
            struct defaults_case { const char* code; const char* setup; int expected; };
            const char* const method = "class C { int f(int a, int b = 10, int c = 100) { return a + b + c; } } auto c = C();";
            const char* const ctor = "class C { int v = 0; C(int a, int b = 10) { v = a + b; } C() : this(5) {} }";
            const char* const super_chain = "class Base { int bv = 0; Base(int a, int b = 7) { bv = a + b; } } class D : Base { D(int x) : super(x) {} }";
            const char* const statics = "class S { static int f(int a, int b = 10) { return a + b; } } function g(int a, int b = 10) -> int { return a + b; }";
            const char* const space = "namespace N { function f(int a, int b = 10) -> int { return a + b; } }";
            const defaults_case cases[] = {
                {"c.f(1)", method, 111},
                {"c.f(1, 2)", method, 103},
                {"c.f(1, 2, 3)", method, 6},
                {"C(1).v", ctor, 11},
                {"C(1, 2).v", ctor, 3},
                {"C().v", ctor, 15},
                {"D(1).bv", super_chain, 8},
                {"S::f(1)", statics, 11},
                {"S::f(1, 2)", statics, 3},
                {"g(1)", statics, 11},
                {"g(1, 2)", statics, 3},
                {"N::f(1)", space, 11},
                {"N::f(1, 2)", space, 3},
            };
            check_each(cases, [](const defaults_case& c) {
                auto eng = make_engine();
                eng->execute(c.setup);
                check_eq(eng->execute(c.code).as<int>(), c.expected);
            });
        });

        test("defaults_coroutine_method", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class G { coroutine int gen(int start, int step = 5) { yield start; yield start + step; } }
                auto g = G();
                var h = g.gen(1);
            )");
            check_eq(eng->execute("h.next()").as<int>(), 1);
            check_eq(eng->execute("h.next()").as<int>(), 6);
        });

        test("defaults_overload_ambiguity_exact_arity_wins", [&]() {
            auto eng = make_engine();
            // Same-score ambiguity between an exact-arity overload and one that would
            // fill defaults: the candidate using FEWER defaults wins (pinned tie rule).
            eng->execute(R"(
                class A {
                    string f(int a) { return "one"; }
                    string f(int a, int b = 9) { return "two"; }
                }
                auto a = A();
            )");
            check_eq(eng->execute("a.f(1)").as<std::string>(), std::string("one"));
            check_eq(eng->execute("a.f(1, 2)").as<std::string>(), std::string("two"));
            // untyped tie shape: fewer defaults still wins
            eng->execute(R"(
                class B {
                    string g(var a) { return "one"; }
                    string g(var a, var b = 9) { return "two"; }
                }
                auto b = B();
            )");
            check_eq(eng->execute("b.g(1)").as<std::string>(), std::string("one"));
            check_eq(eng->execute("b.g(1, 2)").as<std::string>(), std::string("two"));
        });

        test("defaults_arity_errors_still_fire", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class E { int f(int a, int b = 10) { return a + b; } }
                auto e = E();
            )");
            check_throws([&]() { eng->execute("e.f();"); });          // below the window
            check_throws([&]() { eng->execute("e.f(1, 2, 3);"); });   // above the window
        });

        test("a_site_tells_an_object_from_a_handle_to_one", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class A { int v = 1; } class B : A {}
                int f(A a) { return 1; } int f(shared_ptr<A> a) { return 2; }
                int g(shared_ptr<A> a) { return 2; } int g(var a) { return 1; }
                class P {
                    int f(A a) { return 1; } int f(shared_ptr<A> a) { return 2; }
                    string own(array<var>& vs) { string s = ""; for (int i = 0; i < vs.size(); ++i) { var v = vs[i]; s += `${f(v)}`; } return s; }
                }
                string calls() {
                    array<var> vs = [A(), make_shared<A>(), B(), make_shared<B>(), A()];
                    P p; string s = "";
                    for (int i = 0; i < vs.size(); ++i) { var v = vs[i]; s += `${f(v)}${g(v)}${p.f(v)} `; }
                    return s + p.own(vs);
                }
            )");
            check_eq(std::string("111 222 111 222 111 12121"), eng->execute("calls()").as<std::string>());
        });

        // f(v), p.f(v) and h.f(v) over a var take the overload its value takes as the program stands at the call
        test("a_site_asks_again_which_overload_a_var_takes_once_a_definition_moved", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class A { int v = 1; }
                class P { int f(int x) { return 1; } int f(string x) { return 2; } int f(A x) { return 3; } string own(var v) { return `${f(v)}`; } }
                int f(int x) { return 1; } int f(string x) { return 2; } int f(A x) { return 3; }
                P p; shared_ptr<P> h = make_shared<P>();
                string calls() {
                    array<var> vs = [1, "s", A(), 2.5]; string s = "";
                    for (int turn = 0; turn < 3; ++turn) {
                        for (var& v : vs) {
                            try { s += `${f(v)}`; } catch (e) { s += "x"; }
                            try { s += `${p.f(v)}${h.f(v)}${p.own(v)} `; } catch (e) { s += "x "; }
                        }
                    }
                    return s;
                }
            )");
            const auto thrice = [](const std::string& turn) { return turn + turn + turn; };
            const auto calls = [&](const std::string& declared) { return eng->execute(declared + " calls();").as<std::string>(); };
            check_eq(thrice("1111 2222 3333 xx "), calls(""), "as declared");
            check_eq(thrice("1111 2222 3333 4x "), calls("int f(float x) { return 4; }"), "an overload added by a later run");
            check_eq(thrice("1555 2666 3777 4888 "), calls("class P { int f(int x) { return 5; } int f(string x) { return 6; } int f(A x) { return 7; } int f(float x) { return 8; } "
                                                          "string own(var v) { return `${f(v)}`; } } p = P(); h = make_shared<P>();"), "the class declared again");
            check_eq(thrice("9555 2666 3777 4888 "), calls("int f(int x) { return 9; }"), "a function declared again");
        });

        test("a_site_that_kept_an_overload_holds_no_argument_of_its_calls", [&]() {
            auto eng = make_engine();
            check_eq(std::string("4 5 5"), eng->execute(R"(
                int dead = 0; class D { ~D() { ++dead; } }
                int g(D& x) { return 1; } int g(int x) { return 2; } int g(shared_ptr<D> x) { return 3; }
                class Q { int g(D& x) { return 1; } int g(int x) { return 2; } int g(shared_ptr<D> x) { return 3; } } Q q;
                void one() { for (int i = 0; i < 4; ++i) { var v = i % 2 == 0 ? D() : make_shared<D>(); g(v); q.g(v); } }
                one(); string s = `${dead}`;
                { var v = D(); g(v); q.g(v); v = 3; s += ` ${dead}`; g(v); q.g(v); }
                s + ` ${dead}`;
            )").as<std::string>());
        });
    }
};

FOUNDRY_REGISTER(jai::foundry::tests::method_overload_tests)

} // namespace jai::foundry::tests
