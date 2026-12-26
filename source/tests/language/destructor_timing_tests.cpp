#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

#include <optional>
#include <sstream>
#include <string>
#include <thread>

using namespace jai::foundry;

namespace jai::foundry::tests {

struct teardown_mark {
    std::string* log;
    std::string name;
    teardown_mark(std::string* a_log, std::string a_name) : log(a_log), name(std::move(a_name)) {}
    ~teardown_mark() { *log += name; }
};

// C++ object lifetimes (the contract): a block's locals die at its closing brace in reverse declaration order, a loop
// body's at the end of each iteration, parameters at the end of the callee after its locals, a prvalue argument is the
// parameter itself, a member dies after its own class's destructor body and before its base's, and program-scope
// variables die at engine teardown in reverse construction order. Every expected log below is the C++ program's.
class destructor_timing_tests : public suite {
public:
    destructor_timing_tests() : suite("Destructor Timing") {}

    static constexpr const char* k_prelude = R"(
        string LOG = "";
        class Token { string name = ""; Token() {} Token(string n) { name = n; } ~Token() { LOG = LOG + name; } }
    )";

    // The program's last expression is the log; both the default engine and one with proofs off run it
    void expect_log(const std::string& program, const std::string& expected) {
        for (int variant = 0; variant < 2; ++variant) {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            if (variant == 1) {
                eng->type_proofs(false);
            }
            std::string got;
            try {
                got = eng->execute(std::string(k_prelude) + program).as_string();
            } catch (const std::exception& e) {
                got = std::string("threw: ") + e.what();
            }
            check_eq(expected, got, variant == 0 ? "default engine" : "proofs off");
        }
    }

    // No prelude: lifetimes hold whether or not a class declares a destructor. The programs run in order on one engine (a later one
    // declares what the functions an earlier one compiled never saw); the last one's result is the outcome
    void expect_outcome(const std::vector<std::string>& programs, const std::string& expected) {
        for (int variant = 0; variant < 2; ++variant) {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            if (variant == 1) {
                eng->type_proofs(false);
            }
            std::string got;
            try {
                for (const std::string& program : programs) { got = eng->execute(program).as_string(); }
            } catch (const std::exception& e) {
                got = std::string("threw: ") + e.what();
            }
            check_eq(expected, got, variant == 0 ? "default engine" : "proofs off");
        }
    }

    // A row's program after the prelude, its last expression the log: the default engine and one with proofs off
    struct temp_row { const char* name; const char* program; const char* expected; };
    void expect_rows(const char* prelude, std::initializer_list<temp_row> rows) {
        for (const temp_row& row : rows) {
            for (int variant = 0; variant < 2; ++variant) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                if (variant == 1) {
                    eng->type_proofs(false);
                }
                std::string got;
                try {
                    got = eng->execute(std::string(prelude) + row.program).as_string();
                } catch (const std::exception& e) {
                    got = std::string("threw: ") + e.what();
                }
                check_eq(std::string(row.expected), got, std::string(row.name) + (variant == 0 ? ": default engine" : ": proofs off"));
            }
        }
    }

    // a class whose destructor logs its id, a source of them through a reference (so the checker leaves the call's type to the run),
    // a free function of them and a program-scope array
    static constexpr const char* k_temps = R"JAI(
        string LOG = "";
        class Tok {
            int id = 0;
            Tok() {}
            Tok(int i) { id = i; }
            ~Tok() { LOG = LOG + "~" + to_string(id) + " "; }
            int val() { return id; }
            Tok operator*(int k) { return Tok(id * k); }
        }
        class Gen {
            int c = 0;
            Tok make() { c = c + 1; return Tok(c); }
            string name() { c = c + 1; return "n" + to_string(c); }
            int boom() { throw "boom"; return 0; }
        }
        int NEXT = 100;
        Tok fresh() { NEXT = NEXT + 1; return Tok(NEXT); }
        array<Tok> POOL = [];
    )JAI";

    static constexpr const char* k_observed = R"(
        class P { int v = 3; }
        class Box { shared_ptr<P> t = null; var u = null; }
        string OUT = "";
        function note(string s) -> void { OUT = OUT + s + " "; }
    )";

    void forge_tests() override {
        test("a_loop_is_left_though_destructors_on_the_way_out_run_loops_of_their_own", [this]() {
            auto engine = make_engine();
            check_eq(std::string(".~0~1 .~0~1.~2 .~0~11 ~0~1~2 ~0~1|~0~1| ~9"), engine->execute(R"jai(
                string log = "";
                class C { int n = 0; C(int k) { n = k; } ~C() { for (int x : [1, 2]) { if (x == 1) { continue; } } log += `~${n}`; } }
                void leave() { for (int i = 0; i < 4; ++i) { C c(i); if (i == 1) { break; } log += "."; } }
                void skip() { for (int i = 0; i < 3; ++i) { C c(i); if (i == 1) { continue; } log += "."; } }
                int answer() { for (int i = 0; i < 4; ++i) { C c(i); if (i == 1) { return i; } log += "."; } return -1; }
                void forever() { int i = 0; while (true) { C c(i); i += 1; if (i == 3) { break; } if (i > 6) { log += "!"; break; } } }
                void nested() { for (int i = 0; i < 2; ++i) { for (int j = 0; j < 3; ++j) { C c(j); if (j == 1) { break; } } log += "|"; } }
                void choose(int k) { switch (k) { case 1: { C c(9); break; } case 2: log += "fell"; break; default: log += "d"; } }
                leave(); log += " "; skip(); log += " "; log += `${answer()}`; log += " "; forever(); log += " "; nested(); log += " "; choose(1);
                log
            )jai").as<std::string>());
        });

        test("locals_die_as_control_leaves_their_scope_innermost_first", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                function f() -> void { Token a = Token("a"); { Token i = Token("i"); Token j = Token("j"); } LOG = LOG + "|"; Token b = Token("b"); }
                f(); LOG;
            )", "ji|ba"},
                // a const reference holds the temporary it binds and dies as a local, whatever ends its scope
                {R"(
                function mk(string n) -> Token { return Token(n); }
                function g() -> int {
                    Token a = Token("a"); const Token& r = mk("r");
                    { const Token& b = Token("b"); } LOG = LOG + "|";
                    for (int i = 0; i < 2; i++) { const Token& c = mk(to_string(i)); LOG = LOG + "."; }
                    Token z = Token("z"); return 1;
                }
                function h() -> void { const Token& t = mk("t"); throw "x"; }
                g(); try { h(); } catch (e) { LOG = LOG + "c"; } LOG;
            )", "b|.0.1zratc"},
                {R"(
                function f() -> void { for (int k = 0; k < 2; k++) { Token t = Token(to_string(k)); LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", ".0.1|"},
                {R"(
                function f() -> void { int k = 0; while (k < 2) { Token t = Token(to_string(k)); k++; LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", ".0.1|"},
                {R"(
                function f() -> void { for (int k = 0; k < 3; k++) { Token t = Token(to_string(k)); { Token u = Token("u"); if (k == 1) { break; } } LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", "u.0u1|"},
                {R"(
                function f() -> void { for (int k = 0; k < 2; k++) { Token t = Token(to_string(k)); if (k == 0) { continue; } LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", "0.1|"},
                {R"(
                function f() -> void { Token a = Token("a"); { Token b = Token("b"); if (true) { Token c = Token("c"); return; } } }
                f(); LOG;
            )", "cba"},
                // a range-for's range is the loop's outermost local: the body's locals and the loop variable die before it, the
                // locals declared ahead of the loop after it; nested loops end innermost first, and a range dies last to first
                {R"(
                function arr(string a, string b) -> array<Token> { array<Token> r = [Token(a), Token(b)]; return r; }
                function g() -> int { Token a = Token("a"); for (auto t : arr("x", "y")) { Token b = Token("b"); return 1; } return 0; }
                function h() -> int { for (auto o : arr("x", "y")) { for (auto i : arr("m", "n")) { return 1; } } return 0; }
                g(); LOG = LOG + "|"; h(); LOG = LOG + "|";
                for (auto t : arr("x", "y")) { LOG = LOG + "["; } LOG = LOG + "|";
                for (auto t : arr("x", "y")) { LOG = LOG + "["; break; } LOG;
            )", "bxyxa|mnmxyx|[x[yyx|[xyx"},
                {R"(
                function f() -> void { try { Token a = Token("a"); { Token b = Token("b"); throw 1; } } catch (e) { LOG = LOG + "!"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "ba!|"},
                {R"(
                function g() -> void { Token a = Token("a"); { Token b = Token("b"); throw 1; } }
                function f() -> void { try { g(); } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "ba!"},
                // a range dies inside the scopes the throw leaves, after its loop's interior, in the same function or a callee
                {R"(
                function arr() -> array<Token> { array<Token> r = [Token("x"), Token("y")]; return r; }
                function boom() -> int { throw "boom"; return 0; }
                function f() -> void { try { Token a = Token("a"); for (auto t : arr()) { Token b = Token("b"); boom(); } } catch (e) { LOG = LOG + "c"; } LOG = LOG + "|"; }
                function g() -> void { Token a = Token("a"); for (auto t : arr()) { Token b = Token("b"); boom(); } }
                function k() -> void { try { g(); } catch (e) { LOG = LOG + "c"; } LOG = LOG + "|"; }
                f(); k(); LOG;
            )", "bxyxac|bxyxac|"},
                {R"(
                function f(Token p) -> void { Token l = Token("l"); LOG = LOG + "body"; }
                f(Token("p")); LOG;
            )", "bodylp"},
                {R"(
                function one(Token p) -> void { LOG = LOG + "body"; }
                function f() -> void { Token t = Token("t"); one(t); LOG = LOG + "|"; }
                f(); LOG;
            )", "bodyt|t"},
                {R"(
                function f(array<Token>& ts) -> void { for (Token t : ts) { LOG = LOG + "<" + t.name + ">"; } LOG = LOG + "|"; }
                array<Token> TS; TS.push(Token("p")); TS.push(Token("q"));
                LOG = ""; f(TS); LOG;
            )", "<p>p<q>q|"},
                {R"(
                function f(array<Token>& ts) -> void { for (auto& t : ts) { LOG = LOG + "<" + t.name + ">"; } LOG = LOG + "|"; }
                array<Token> TS; TS.push(Token("p")); TS.push(Token("q"));
                LOG = ""; f(TS); LOG;
            )", "<p><q>|"},
                {R"(
                function f() -> void { for (Token t = Token("i"); LOG.size() < 3; LOG = LOG + ".") { } LOG = LOG + "|"; }
                f(); LOG;
            )", "...i|"},
                {R"(
                function f() -> void { if (Token("c").name == "c") { LOG = LOG + "body"; } }
                f(); LOG;
            )", "cbody"},
                {R"(
                function f() -> void { int k = 0; while (Token(to_string(k)).name != "2") { LOG = LOG + "."; k++; } LOG = LOG + "|"; }
                f(); LOG;
            )", "0.1.2|"},
                {R"(
                function f(int k) -> void { switch (k) { case 1: { Token t = Token("c"); LOG = LOG + "."; break; } default: LOG = LOG + "d"; } LOG = LOG + "|"; }
                f(1); f(2); LOG;
            )", ".c|d|"},
                {R"(
                function f() -> void { { shared_ptr<Token> h = new Token("h"); LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", ".h|"},
                {R"(
                function f() -> void { { var v = Token("v"); LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", ".v|"},
                {R"(
                function f() -> void { shared_ptr<Token> keep = null; { shared_ptr<Token> h = new Token("h"); keep = h; } LOG = LOG + "|"; }
                f(); LOG;
            )", "|h"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        // C++ [except.ctor]: a throw out of a constructor destroys every fully constructed subobject in reverse order; the
        // throwing level's own destructor body never runs, its members (all constructed before its body) do die
        test("a_reference_keeps_no_local_past_the_locals_block", [this]() {
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"void f() { { Token b(\"b\"); auto& r = b; } LOG += \"|\"; } f();", "b|."},
                {"void f() { { Token b(\"b\"); Token& p = b; var& q = p; } LOG += \"|\"; } f();", "b|."},
                {"void f() { { Token a(\"a\"); Token b(\"b\"); auto& r = a; Token c(\"c\"); } LOG += \"|\"; } f();", "cba|."},
                {"Token& same(Token& t) { return t; } void f() { { Token b(\"b\"); auto& r = same(b); } LOG += \"|\"; } f();", "b|."},
                {"Token& made() { Token b(\"b\"); return b; } void f() { { auto& r = made(); LOG += \",\"; } LOG += \"|\"; } f();", ",b|."},
                {"void f(bool c) { { Token a(\"a\"); Token b(\"b\"); Token& r = c ? a : b; } LOG += \"|\"; } f(true);", "ba|."},
                {"void f() { for (int i = 0; i < 2; ++i) { Token b(`${i}`); auto& r = b; LOG += r.name + \",\"; } LOG += \"|\"; } f();", "0,01,1|."},
                {"void f() { int i = 0; while (true) { Token b(`${i}`); auto& r = b; if (i++ == 0) { continue; } break; } LOG += \"|\"; } f();", "01|."},
                {"void f() { for (int i : [1, 2]) { Token b(`${i}`); auto& r = b; } LOG += \"|\"; } f();", "12|."},
                {"void f() { { Token b(\"b\"); for (auto& r = b; false;) { } LOG += \",\"; } LOG += \"|\"; } f();", ",b|."},
                {"void f() { if (true) { Token b(\"b\"); auto& r = b; } LOG += \"|\"; switch (1) { case 1: { Token c(\"c\"); auto& r = c; } } LOG += \"|\"; } f();", "b|c|."},
                {"void f() { try { { Token b(\"b\"); auto& r = b; throw 1; } } catch (e) { LOG += \"e\"; } LOG += \"|\"; } f();", "be|."},
                {"int f() { Token a(\"a\"); { Token b(\"b\"); auto& r = b; return 1; } } LOG += to_string(f());", "ba1."},
                {"void f() { { array<Token> a = [Token(\"x\")]; auto& r = a; auto& e = r[0]; } LOG += \"|\"; } f();", "x|."},
                {"class H { Token t = Token(\"t\"); } void f() { { H h; H& r = h; Token& p = r.t; } LOG += \"|\"; } f();", "t|."},
                {"void f() { { auto h = make_shared<Token>(\"h\"); auto& r = h; } LOG += \"|\"; } f();", "h|."},
                {"void f() { { auto [x, y] = [make_shared<Token>(\"x\"), make_shared<Token>(\"y\")]; auto& r = x; } LOG += \"|\"; } f();", "yx|."},
                {"coroutine int f() { { Token b(\"b\"); auto& r = b; yield 1; } LOG += \"|\"; yield 2; } for (auto v : f()) { LOG += to_string(v); }", "1b|2."},
                {"void f() { { Token b(\"b\"); Token& p = b; auto l = [&]() { return p.name; }; LOG += l() + \",\"; } LOG += \"|\"; } f();", "b,b|."},
                {"var kept = null; void f() { { Token b(\"b\"); Token& p = b; kept = [&]() { return p.name; }; } LOG += \"|\"; } f(); LOG += kept() + \",\"; kept = null;", "|b,b."},
                {"void f() { Token b(\"b\"); { auto& r = b; } LOG += \"|\"; } f();", "|b."},
                {"void f() { { Token b(\"b\"); if (auto& r = b; true) { } LOG += \",\"; } LOG += \"|\"; } f();", ",b|."},
                {"void f() { try { throw Token(\"t\"); } catch (Token& e) { auto& r = e; LOG += \",\"; } LOG += \"|\"; } f();", ",t|."},
                {"Token g(\"g\"); void f() { { auto& r = g; } LOG += \"|\"; } f();", "|."},
                {"void f() { { Token b(\"b\"); auto& r = b; string& p = r.name; string& q = p; auto& s = r.name; } LOG += \"|\"; } f();", "b|."},
                {"void f() { { Token b(\"b\"); auto l = [&]() { return b.name; }; string& p = b.name; LOG += l() + \",\"; } LOG += \"|\"; } f();", "b,b|."},
                {"class H { math::vec2 v = math::vec2(1, 2); array<Token> ts = [Token(\"e\")]; ~H() { LOG += \"H\"; } } void f() { { H h; H& r = h; float& x = r.v.x; string& p = r.ts[0].name; } LOG += \"|\"; } f();", "He|."},
                {"void f(bool c) { { Token a(\"a\"); Token b(\"b\"); Token& r = c ? a : b; string& p = r.name; } LOG += \"|\"; } f(true);", "ba|."},
                {"Token& same(Token& t) { return t; } void f() { { Token b(\"b\"); auto& r = same(b); string& p = r.name; } LOG += \"|\"; } f();", "b|."},
                {"void f() { for (int i = 0; i < 2; ++i) { Token b(`${i}`); auto& r = b; string& p = r.name; if (i == 0) { continue; } break; } LOG += \"|\"; } f();", "01|."},
                {"void f() { try { Token b(\"b\"); auto& r = b; string& p = r.name; throw 1; } catch (e) { LOG += \"e\"; } LOG += \"|\"; } f();", "be|."},
                {"void f() { try { throw Token(\"t\"); } catch (Token& e) { auto l = [&]() { return e.name; }; string& p = e.name; LOG += l() + \",\"; } LOG += \"|\"; } f();", "t,t|."},
                {"void f() { { auto [x, y] = [make_shared<Token>(\"x\"), make_shared<Token>(\"y\")]; auto l = [&]() { return x.name; }; string& p = x.name; LOG += l() + \",\"; } LOG += \"|\"; } f();", "x,yx|."},
                {"void f() { { array<shared_ptr<Token>> ts = [make_shared<Token>(\"a\"), make_shared<Token>(\"b\")]; for (auto t : ts) { auto l = [&]() { return t.name; }; string& p = t.name; LOG += l(); } ts.clear(); } LOG += \"|\"; } f();", "abba|."},
                {"void f() { { Token b(\"b\"); auto& r = b; for (int i = 0; i < 5000; ++i) { string& p = r.name; } } LOG += \"|\"; } f();", "b|."},
                {"void f(Token& t) { { string& p = t.name; } LOG += \"|\"; } { Token b(\"b\"); f(b); LOG += \",\"; }", "|,b."},
                {"void f() { { var x = 1; int& p = x; p = 2; x = Token(\"t\"); } LOG += \"|\"; } f();", "t|."},
                {"void f() { { var x = 1; var& r = x; int& p = r; p = 2; x = Token(\"t\"); } LOG += \"|\"; } f();", "t|."},
                {"void f() { { var x = 1; auto put = [&x]() { x = Token(\"t\"); }; int& p = x; put(); } LOG += \"|\"; } f();", "t|."},
                {"int& same(var& v) { return v; } void f() { { var x = 1; int& p = same(x); x = Token(\"t\"); } LOG += \"|\"; } f();", "t|."},
                {"void f(bool c) { { var x = 1; var y = 2; int& p = c ? x : y; x = Token(\"t\"); } LOG += \"|\"; } f(true);", "t|."},
                {"void f() { { array<Token> a = [Token(\"a\")]; string& p = a[0].name; p = \"b\"; } LOG += \"|\"; } f();", "b|."},
                {"void f() { { array<Token> a = [Token(\"a\")]; Token& t = a[0]; string& p = t.name; } LOG += \"|\"; } f();", "a|."},
                {"void f() { { map<string, array<Token>> m = {\"k\": [Token(\"a\")]}; string& p = m[\"k\"][0].name; } LOG += \"|\"; } f();", "a|."},
                {"array<Token> g = [Token(\"a\")]; void f() { { string& p = g[0].name; g = [Token(\"b\")]; } LOG += \"|\"; } f(); g.clear();", "a|b."},
                {"string& first(array<Token>& a) { return a[0].name; } void f() { { array<Token> a = [Token(\"a\")]; string& p = first(a); } LOG += \"|\"; } f();", "a|."},
            }, [&](const auto& row) { expect_log(row.first + " LOG += \".\"; LOG", row.second); });
        });

        test("a_throw_out_of_construction_destroys_exactly_the_constructed_subobjects", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                class B { B() { throw "boom"; } ~B() { LOG = LOG + "~B"; } }
                class D : B { int x = 1; ~D() { LOG = LOG + "~D"; } }
                class E : B { E() {} ~E() { LOG = LOG + "~E"; } }
                function f() -> void { try { D d; } catch (x) { LOG = LOG + "!"; } try { E e; } catch (x) { LOG = LOG + "?"; } }
                f(); LOG;
            )", "!?"},
                {R"(
                int note(string s) { LOG = LOG + s; return 1; }
                int thrower() { throw "t"; return 0; }
                class A { A(int v) { note("A"); } ~A() { note("~A"); } }
                class G : A { int k = note("k"); G() : super(thrower()) { note("G"); } ~G() { note("~G"); } }
                class B { B() { throw "b"; } }
                class E : B { int k = note("k"); E() { note("E"); } ~E() { note("~E"); } }
                function f() -> void { try { G g; } catch (x) { LOG = LOG + "|" + x; } try { E e; } catch (x) { LOG = LOG + "|" + x; } }
                f(); LOG;
            )", "|t|b"},
                {R"(
                class B { B() { LOG = LOG + "B"; } ~B() { LOG = LOG + "~B"; } }
                class D : B { D() { LOG = LOG + "D"; throw "x"; } ~D() { LOG = LOG + "~D"; } }
                function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "BD~B!"},
                {R"(
                class B { B() {} ~B() { LOG = LOG + "~B"; } }
                class D : B { Token t = Token("t"); Token u = Token("u"); D() { throw "x"; } ~D() { LOG = LOG + "~D"; } }
                function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "ut~B!"},
                {R"(
                class B { ~B() { LOG = LOG + "~B"; } }
                class D : B { D() { throw "x"; } ~D() { LOG = LOG + "~D"; } }
                function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "~B!"},
                {R"(
                class A { A() { LOG = LOG + "A"; } ~A() { LOG = LOG + "~A"; } }
                class B : A { B() { LOG = LOG + "B"; throw "x"; } ~B() { LOG = LOG + "~B"; } }
                class C : B { C() { LOG = LOG + "C"; } ~C() { LOG = LOG + "~C"; } }
                function f() -> void { try { C c; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "AB~A!"},
                {R"(
                int boom() { throw "f"; return 0; }
                class B { B() { LOG = LOG + "B"; } ~B() { LOG = LOG + "~B"; } }
                class D : B { Token t = Token("t"); int k = boom(); D() { LOG = LOG + "D"; } ~D() { LOG = LOG + "~D"; } }
                class E : B { Token t = Token("e"); int k = boom(); ~E() { LOG = LOG + "~E"; } }
                function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } try { E e; } catch (e) { LOG = LOG + "?"; } }
                f(); LOG;
            )", "Bt~B!Be~B?"},
                {R"(
                class B { B() { LOG = LOG + "B"; } ~B() { LOG = LOG + "~B"; } }
                class C : B { C(int v) { LOG = LOG + "T"; } C() : this(1) { LOG = LOG + "D"; throw "x"; } ~C() { LOG = LOG + "~C"; } }
                function f() -> void { try { C c; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "BTD~C~B!"},
                {R"(
                class M { M() { LOG = LOG + "M"; } ~M() { LOG = LOG + "~M"; } }
                class B { B() { LOG = LOG + "B"; throw "b"; } ~B() { LOG = LOG + "~B"; } }
                class D : B { M m; D() { LOG = LOG + "D"; } ~D() { LOG = LOG + "~D"; } }
                function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "B!"},
                {R"(
                class M { string tag = ""; M(string t) { tag = t; LOG = LOG + t; } ~M() { LOG = LOG + "~" + tag; } }
                class Bad { Bad() { LOG = LOG + "X"; throw "m"; } ~Bad() { LOG = LOG + "~X"; } }
                class A { M ma = M("a"); A() { LOG = LOG + "A"; } ~A() { LOG = LOG + "~A"; } }
                class T : A { M mt = M("t"); Bad bad; M after = M("z"); T() { LOG = LOG + "T"; } ~T() { LOG = LOG + "~T"; } }
                function f() -> void { try { T t; } catch (e) { LOG = LOG + "!"; } }
                f(); LOG;
            )", "aAtX~t~A~a!"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        // C++ [class.base.init]: bases first, then members in declaration order (a member without an initializer is
        // default-constructed at its turn), then the body; destruction reverses it
        test("bases_then_members_then_the_body_at_every_level", [this]() {
            const std::string members = R"(
                class M { string tag = ""; M() { LOG = LOG + "m"; } M(string t) { tag = t; LOG = LOG + t; } ~M() { LOG = LOG + "~" + tag; } }
                class A { M ma = M("a"); A() { LOG = LOG + "A"; } ~A() { LOG = LOG + "~A"; } }
                class B : A { M mb = M("b"); M plain; B() { LOG = LOG + "B"; } ~B() { LOG = LOG + "~B"; } }
                class C : B { M mc = M("c"); C() { LOG = LOG + "C"; } ~C() { LOG = LOG + "~C"; } }
            )";
            expect_log(members + "function f() -> void { A a; LOG = LOG + \"|\"; } f(); LOG;", "aA|~A~a");
            expect_log(members + "function f() -> void { B b; LOG = LOG + \"|\"; } f(); LOG;", "aAbmB|~B~~b~A~a");
            expect_log(members + "function f() -> void { C c; LOG = LOG + \"|\"; } f(); LOG;", "aAbmBcC|~C~c~B~~b~A~a");
        });

        test("a_throwing_hybrid_body_destroys_its_cpp_base_once", [this]() {
            struct counted_base { std::shared_ptr<int> deaths; ~counted_base() { if (deaths) { ++*deaths; } } };
            auto deaths = std::make_shared<int>(0);
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            dynamic_binder<counted_base>(*eng, "CountedBase")
                .constructor<>()
                .method("arm", [deaths](counted_base& self) { self.deaths = deaths; })
                .build();
            std::string got;
            try {
                got = eng->execute(R"(
                    string LOG = "";
                    class D : CountedBase { D() : super() { arm(); LOG = LOG + "D"; throw "x"; } ~D() { LOG = LOG + "~D"; } }
                    function f() -> void { try { D d; } catch (e) { LOG = LOG + "!"; } }
                    f(); LOG;
                )").as_string();
            } catch (const std::exception& e) {
                got = std::string("threw: ") + e.what();
            }
            check_eq(std::string("D!"), got, "the script level's destructor body never runs");
            check_eq(1, *deaths, "the C++ base dies once");
        });

        test("a_prvalue_argument_is_the_parameter_of_whatever_it_calls", [this]() {
            const std::string h = R"(class H { int k = 0; H(Token p) { LOG = LOG + "body"; } } )";
            const std::string m = R"(class M { void take(Token p) { LOG = LOG + "body"; } } )";
            const std::string r = R"(class R { int k = 0; R(Token& r, Token p) { LOG = LOG + "body"; } } )";
            const std::string t = R"(class T { int k = 0; T(Token p) { LOG = LOG + "body"; throw 1; } } )";
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                function args(Token p, Token q) -> void { LOG = LOG + "body"; }
                args(Token("x"), Token("y")); LOG;
            )", "bodyyx"},
                {h + R"(function f() -> void { H x = H(Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|"},
                {h + R"({ H x = H(Token("p")); LOG = LOG + "|"; } LOG;)", "bodyp|"},
                {h + R"(H G = H(Token("p")); LOG = LOG + "|"; LOG;)", "bodyp|"},
                {R"(
                class H2 { int k = 0; H2(Token a, Token b) { LOG = LOG + "body"; } }
                function f() -> void { H2 x = H2(Token("a"), Token("b")); LOG = LOG + "|"; } f(); LOG;
            )", "bodyba|"},
                {h + R"({ shared_ptr<H> x = new H(Token("p")); LOG = LOG + "|"; } LOG;)", "bodyp|"},
                {h + R"(function f() -> void { shared_ptr<H> x = new H(Token("p")); LOG = LOG + "|"; } f(); LOG = LOG + "!"; LOG;)", "bodyp|!"},
                {h + R"(function f() -> shared_ptr<H> { return new H(Token("p")); } shared_ptr<H> x = f(); LOG = LOG + "|"; LOG;)", "bodyp|"},
                {h + R"(
                function f() -> void { for (int i = 0; i < 3; i++) { shared_ptr<H> x = new H(Token(to_string(i))); LOG = LOG + "."; } LOG = LOG + "|"; }
                f(); LOG;
            )", "body0.body1.body2.|"},
                {R"(
                class H2 { int k = 0; H2(Token a, Token b) { LOG = LOG + "body"; } }
                function f() -> void { shared_ptr<H2> x = new H2(Token("a"), Token("b")); LOG = LOG + "|"; } f(); LOG;
            )", "bodyba|"},
                {m + R"(M G; G.take(Token("p")); LOG = LOG + "|"; LOG;)", "bodyp|"},
                {m + R"(function f() -> void { M m; m.take(Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|"},
                {m + R"(function f() -> void { shared_ptr<M> m = new M(); m.take(Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|"},
                {m + R"(function f() -> void { M().take(Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|"},
                {R"(class S { static void take(Token p) { LOG = LOG + "body"; } } S::take(Token("p")); LOG = LOG + "|"; LOG;)", "bodyp|"},
                {R"(auto lf = [](Token p) { LOG = LOG + "body"; }; lf(Token("p")); LOG = LOG + "|"; LOG;)", "bodyp|"},
                {h + R"(
                function g(H x) -> void { LOG = LOG + "g"; }
                function f() -> void { g(H(Token("p"))); LOG = LOG + "|"; } f(); LOG;
            )", "bodypg|"},
                {h + R"(
                function g(shared_ptr<H> x, Token q) -> void { LOG = LOG + "g"; }
                function f() -> void { g(new H(Token("p")), Token("q")); LOG = LOG + "|"; } f(); LOG;
            )", "bodypgq|"},
                {h + R"(
                class O { int k = 0; O(H a) { LOG = LOG + "o"; } }
                function f() -> void { O o = O(H(Token("p"))); LOG = LOG + "|"; shared_ptr<O> n = new O(H(Token("q"))); LOG = LOG + "|"; } f(); LOG;
            )", "bodypo|bodyqo|"},
                {r + R"(function f() -> void { Token t = Token("t"); R x = R(t, Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|t"},
                {r + R"(function f() -> void { Token t = Token("t"); shared_ptr<R> x = new R(t, Token("p")); LOG = LOG + "|"; } f(); LOG;)", "bodyp|t"},
                {r + R"(function f() -> void { Token t = Token("t"); Token u = Token("u"); R x = R(t, u); LOG = LOG + "|"; } f(); LOG;)", "bodyu|ut"},
                {R"(
                class B { int b = 0; B(Token p) { LOG = LOG + "base"; } }
                class D : B { int d = 0; D(Token q) : super(Token("p")) { LOG = LOG + "body"; } }
                function f() -> void { D x = D(Token("q")); LOG = LOG + "|"; shared_ptr<D> y = new D(Token("r")); LOG = LOG + "|"; } f(); LOG;
            )", "basepbodyq|basepbodyr|"},
                {R"(
                class G { int k = 0; G(Token p) { LOG = LOG + "target"; } G(int n) : this(Token("p")) { LOG = LOG + "body"; } }
                function f() -> void { G x = G(1); LOG = LOG + "|"; shared_ptr<G> y = new G(2); LOG = LOG + "|"; } f(); LOG;
            )", "targetpbody|targetpbody|"},
                {t + R"(function f() -> void { try { shared_ptr<T> x = new T(Token("p")); } catch (e) { LOG = LOG + "c"; } LOG = LOG + "|"; } f(); LOG;)", "bodypc|"},
                {t + R"(function f() -> void { try { T x = T(Token("p")); } catch (e) { LOG = LOG + "c"; } LOG = LOG + "|"; } f(); LOG;)", "bodypc|"},
                {R"(
                class H { int k = 0; H(Token p) { LOG = LOG + "body"; } }
                coroutine gen() -> int { shared_ptr<H> h = new H(Token("p")); LOG = LOG + "y"; yield 1; H k = H(Token("q")); LOG = LOG + "z"; yield 2; }
                function f() -> void { var g = gen(); g.next(); LOG = LOG + "|"; g.next(); LOG = LOG + "|"; g.next(); LOG = LOG + "|"; }
                f(); LOG;
            )", "bodypy|bodyqz||"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        // A converting constructor makes the slot's object once, and a temporary it converts is that constructor's parameter
        // (C++17): a function's, a method's, a constructor's and new's parameter, a declaration, a return and an assignment
        test("a_conversion_makes_one_object_from_its_source", [this]() {
            const std::string l = R"(class L { string k = ""; L(Token t) { k = t.name; LOG = LOG + "L"; } ~L() { LOG = LOG + "~" + k; } } )";
            expect_log(l + R"(
                class M { void take(L l) { LOG = LOG + "m"; } }
                class H { int k = 0; H(L l) { LOG = LOG + "h"; } }
                function take(L l) -> void { LOG = LOG + "f"; }
                function word(Token t) -> void { LOG = LOG + t.name; }
                function f() -> void {
                    take(Token("a")); LOG = LOG + "|";
                    Token v = Token("v"); take(v); LOG = LOG + "|";
                    word("w"); LOG = LOG + "|";
                    M m; m.take(Token("b")); LOG = LOG + "|";
                    H h = H(Token("c")); LOG = LOG + "|";
                    shared_ptr<H> n = new H(Token("d")); LOG = LOG + "|";
                }
                f(); LOG;
            )", "Laf~a|Lvf~v|ww|Lbm~b|Lch~c|Ldh~d|v");
            expect_log(l + R"(
                class Hold { L f = L(Token("i")); void set() { f = Token("u"); } }
                function ret_temp() -> L { return Token("r"); }
                function ret_local() -> L { Token loc = Token("o"); return loc; }
                function f() -> void {
                    L a = Token("d"); LOG = LOG + "|";
                    L b = ret_temp(); LOG = LOG + "|";
                    L c = ret_local(); LOG = LOG + "|";
                    a = Token("q"); LOG = LOG + "|";
                    Hold h; LOG = LOG + "|";
                    h.f = Token("s"); LOG = LOG + "|";
                    h.set(); LOG = LOG + "|";
                }
                f(); LOG;
            )", "Ld|Lr|Lo|Lq~q|Li|Ls~s|Lu~u|~u~o~r~q");
        });

        // A user copy constructor builds every copy C++ copy-constructs; a prvalue initializing a slot and a returned own local are
        // elided; a base's copy constructor builds the base of a class that declares none; a throwing one leaves no object
        // C++ overload resolution: one argument of the class, a value or what a shared_ptr<T> holds, picks the copy constructor (the
        // declared one, else the implicit one) in every construction spelling; a prvalue of the class is the object itself (C++17)
        test("a_single_argument_of_the_class_is_a_copy_or_the_prvalue_itself", [this]() {
            expect_log(R"(
                class P { string n = ""; P(string s) { n = s; } ~P() { LOG = LOG + "~" + n; } }
                class Q { string n = ""; Q(string s) { n = s; } Q(const Q& o) { n = o.n + "'"; LOG = LOG + "c" + n; } ~Q() { LOG = LOG + "~" + n; } }
                class R { var held = null; R(var v) { held = v; } }
                class S { shared_ptr<S> parent; S() {} S(shared_ptr<S> p) { parent = p; } }
                function f() -> void {
                    P a = P("a"); shared_ptr<P> h = new P("h");
                    P b = P(a); P c = P(h); auto d = new P(h); auto e = make_shared<P>(a); P g{h}; P t = P(P("t"));
                    LOG = LOG + "|" + b.n + c.n + d.n + e.n + g.n + t.n + to_string(same_object(d, h)) + "|";
                    Q q = Q("q"); shared_ptr<Q> qh = new Q("r"); Q q1 = Q(q); auto q2 = new Q(qh); Q q3 = Q(Q("t"));
                    R r0 = R(1); R r1 = R(r0); auto root = new S(); auto child = new S(root);
                    LOG = LOG + "|" + reflect::type_of(r1.held) + to_string(same_object(child.parent, root)) + "|";
                }
                f(); LOG;
            )", "|ahhahtfalse|cq'cr'|inttrue|~t~r'~q'~r~q~t~h~a~h~h~a~h~a");
        });

        // The same through any name of the object: a const T&, a T&, an element or a field reached through one, a var, a reference
        // to a class derived from it, a const reference to a handle
        test("an_object_a_reference_names_is_copied_by_every_construction", [this]() {
            const std::string program = R"(
                class Ray { float a = 0.0; float b = 0.0; Ray(float a_a, float a_b) : a(a_a), b(a_b) {} }
                class Beam : Ray { Beam(float x) : Ray(x, x) {} }
                class Hall { array<Ray> rays = [Ray(1.0, 2.0)]; Ray one = Ray(1.0, 2.0); }
                class Gaze { Ray ray; Gaze(const Ray& a_ray) : ray(a_ray) {} }
                class Open { Ray ray; Open(Ray& a_ray) : ray{a_ray} {} }
                class Pick { Ray ray; Pick(const Hall& h) : ray(h.rays[0]) {} Pick(const Gaze& g) : ray(g.ray) {} Pick(const Beam& b) : ray(b) {} }
                class Loose { Ray ray; Loose(const auto& a_ray) : ray(a_ray) {} }
                class Own { Ray ray; Own(var v) : ray(v) {} }
                namespace sky { class Arc { float b = 0.0; Arc(float x, float y) : b(y) {} } }
                class Lens { class Ring { float b = 0.0; Ring(float x, float y) : b(y) {} } }
                class Box<T> { T b; Box(T x, T y) : b(y) {} }
                void note(float b) { LOG = LOG + to_string(b) + " "; }
                Ray made(const Ray& r) { return Ray(r); }
                void f(const Ray& r) {
                    Ray c1(r); note(c1.b); Ray c2{r}; note(c2.b); auto c3 = Ray(r); note(c3.b); note(Ray(r).b); note((new Ray(r)).b); note(make_shared<Ray>(r).b);
                    array<Ray> xs = [Ray(r), r]; xs.push(Ray(r)); note(xs[0].b + xs[1].b + xs[2].b); note(made(r).b); auto g = [](const Ray& k) { return Ray(k); }; note(g(r).b);
                }
                void h(const sky::Arc& a, const Lens::Ring& r, const Box<float>& b, const shared_ptr<Ray>& p, const Hall& w) {
                    sky::Arc a1(a); note(a1.b); note(sky::Arc(a).b); Lens::Ring r1(r); note(r1.b); Box<float> b1(b); note(b1.b); Ray p1(p); note(p1.b); Ray w1(w.one); note(w1.b);
                    for (const Ray& k : w.rays) { Ray c(k); note(c.b); } for (const auto& k : w.rays) { Ray c(k); note(c.b); }
                }
                Ray k(1.0, 2.0); Gaze gaze(k); Open open(k); k.b = 9.0; note(gaze.ray.b); note(open.ray.b); k.b = 2.0;
                note(Pick(Hall()).ray.b); note(Pick(gaze).ray.b); note(Pick(Beam(3.0)).ray.b); note(Loose(k).ray.b); note(Own(k).ray.b);
                f(k); h(sky::Arc(1.0, 4.0), Lens::Ring(1.0, 5.0), Box<float>(1.0, 6.0), make_shared<Ray>(1.0, 7.0), Hall());
                var v = k; array<var> vs = [k]; Ray v1(v); note(v1.b); Ray v2(vs[0]); note(v2.b);
                LOG;
            )";
            expect_log(program, "2.0 2.0 2.0 2.0 3.0 2.0 2.0 2.0 2.0 2.0 2.0 2.0 2.0 6.0 2.0 2.0 4.0 4.0 5.0 6.0 7.0 2.0 2.0 2.0 2.0 2.0 ");
            // what a reference names is no Ray: refused at load, as its value is
            const std::string ray = "class Ray { float a = 0.0; float b = 0.0; Ray(float a_a, float a_b) : a(a_a), b(a_b) {} } class Dot { float x = 0.0; }\n";
            for (const char* source : { "class G { Ray ray; G(const string& s) : ray(s) {} }", "class G { Ray ray; G(const float& s) : ray(s) {} }", "class G { Ray ray; G(float& s) : ray(s) {} }",
                                        "class G { Ray ray; G(const Dot& d) : ray(d) {} }", "class G { Ray ray; G(const Dot& d) : ray(d.x) {} }", "void f(const array<Dot>& ds) { Ray r(ds[0]); }",
                                        "void f(const Dot& d) { auto r = new Ray(d); }", "void f(const weak_ptr<Ray>& d) { Ray r(d); }" }) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                std::string got = "loaded";
                try { eng->execute(ray + source); } catch (const std::exception& e) { got = e.what(); }
                check_true(got.find("'Ray' expects 2 argument(s), got 1") != std::string::npos, std::string(source) + ": " + got);
            }
        });

        // C++ [class.copy.ctor]: a base an initializer list names with one object of the base is built by the base's copy constructor, the
        // implicit one member by member when it declares none, and so is the object a constructor delegates to with one of its class
        test("a_base_named_with_an_object_of_it_is_a_copy", [this]() {
            const std::string program = R"(
                class C { string n = ""; C(string s) { n = s; } C(const C& o) { n = o.n + "'"; LOG = LOG + "c" + n; } ~C() { LOG = LOG + "~" + n; } }
                class Ray { C m; float b = 0.0; Ray(float x, string s) : m(C(s)), b(x) {} ~Ray() { LOG = LOG + "~R"; } }
                class Plain { float v = 1.0; C q = C("p"); }
                class Sun : Ray { Sun(const Ray& r) : Ray(r) { LOG = LOG + "S"; } }
                class Star : Ray { Star(Ray& r) : super(r) {} Star(shared_ptr<Ray> h, int k) : Ray(h) {} }
                class Side : Plain { Side(const Plain& p) : Plain(p) {} }
                class Both : Ray, Plain { Both(const Ray& r, const Plain& p) : Ray(r), Plain(p) {} }
                class Self : Ray { float x = 3.0; Self(int k) : Ray(1.0, "s") {} Self(const Self& o) : Ray(o), x(o.x + 1.0) {} }
                class Two { C m = C("t"); float x = 0.0; Two(float v) : x(v) {} Two(const Two& o, float k) : Two(o) { x += k; LOG = LOG + "D"; } }
                class Top { string t = "t"; Top() {} Top(const Top& o) : t(o.t + "'") { LOG = LOG + "T"; } ~Top() { LOG = LOG + "~T"; } }
                class Mid : Top { C m = C("m"); int k = 1; Mid(int x, int y) : k(x + y) {} }
                class Low : Mid { Low(const Mid& o) : Mid(o) { LOG = LOG + "L"; } }
                void bar() { LOG = LOG + "|"; }
                void named() { Ray r(2.0, "a"); Sun s(r); bar(); s.b += 1.0; LOG = LOG + s.m.n + to_string(s.b) + to_string(r.b); bar(); }
                void super_named() { Ray r(2.0, "a"); Star s(r); bar(); LOG = LOG + s.m.n; bar(); }
                void handle() { auto h = new Ray(4.0, "h"); Star s(h, 1); bar(); LOG = LOG + s.m.n + to_string(s.b); bar(); }
                void further() { Sun s(Ray(2.0, "a")); bar(); Sun t(s); bar(); LOG = LOG + t.m.n; bar(); }
                void plain() { Plain p; p.v = 7.0; Side s(p); bar(); LOG = LOG + s.q.n + to_string(s.v); bar(); }
                void both() { Ray r(2.0, "a"); Plain p; p.v = 7.0; Both b(r, p); bar(); LOG = LOG + b.m.n + b.q.n + to_string(b.b + b.v); bar(); }
                void self() { Self a(1); a.b = 7.0; Self b = a; bar(); LOG = LOG + b.m.n + to_string(b.b) + to_string(b.x); bar(); }
                void delegated() { Two a(5.0); Two b(a, 1.0); bar(); LOG = LOG + b.m.n + to_string(b.x); bar(); }
                void above() { Mid a(3, 4); Low b(a); bar(); LOG = LOG + b.t + b.m.n + to_string(b.k); bar(); }
            )";
            const std::vector<std::pair<const char*, const char*>> rows = {
                { "named", "ca'S|a'3.02.0|~R~a'~R~a" },
                { "super_named", "ca'|a'|~R~a'~R~a" },
                { "handle", "ch'|h'4.0|~R~h'~R~h" },
                { "further", "ca'S~R~a|ca''|a''|~R~a''~R~a'" },
                { "plain", "cp'|p'7.0|~p'~p" },
                { "both", "ca'cp'|a'p'9.0|~p'~R~a'~p~R~a" },
                { "self", "cs'|s'7.04.0|~R~s'~R~s" },
                { "delegated", "ct'D|t'6.0|~t'~t" },
                { "above", "Tcm'L|t'm'7|~m'~T~m~T" },
            };
            for (const auto& [name, expected] : rows) { expect_log(program + name + "(); LOG;", expected); }
            // a constructor of the base that takes the object, a nocopy base, what a copied closure is bound to
            expect_log(R"(
                class Ray { float b = 0.0; Ray(float x) : b(x) {} }
                class Q { float b = 0.0; Q(float x) : b(x) {} Q(const Ray& r) : b(r.b + 1.0) {} }
                class W : Q { W(const Q& q) : Q(q) {} W(float f) : Q(f) {} W(const Ray& r, int k) : Q(r) {} }
                nocopy class N { int x = 1; N(int a, int b) {} }
                class O : N { O(const N& n) : N(n) {} }
                class Btn { function<int()> f; int n = 1; Btn(int a, int b) { f = [this]() { return n; }; } }
                class Big : Btn { Big(const Btn& o) : Btn(o) { n = 5; } }
                LOG = `${W(Q(2.0)).b} ${W(3.0).b} ${W(Ray(4.0), 1).b}`;
                N n(1, 2); try { O o(n); } catch (e) { LOG = LOG + (`${e}`.contains("Cannot copy an instance of nocopy class 'N'") ? " nocopy" : `${e}`); }
                Btn b(1, 2); Big g(b); LOG = LOG + ` ${g.f()} ${b.f()}`;
                LOG;
            )", "2.0 3.0 5.0 nocopy 5 1");
        });

        // this names the object, an lvalue (C++'s *this): a declaration and an assignment copy it; a T& return and a T& declaration
        // bind it
        test("this_is_copied_where_a_value_is_made_and_bound_where_a_reference_is", [this]() {
            expect_log(R"(
                class T {
                    int n = 6;
                    T bump() { T old = this; n += 1; return old; }
                    T& self() { return this; }
                    void through() { T& r = this; r.n += 10; }
                    void into(T& out) { out = this; }
                    ~T() { LOG = LOG + to_string(n) + ";"; }
                }
                function f() -> void {
                    T t; T b = t.bump(); t.self().n += 1; t.through(); T o; t.into(o); o.n = 50;
                    LOG = LOG + `${b.n} ${t.n}|`;
                }
                f(); LOG;
            )", "6 18|50;6;18;");
        });

        test("a_copy_constructor_builds_every_copy", [this]() {
            const std::string c = R"(class C { string n = ""; C(string s) { n = s; } C(const C& o) { if (o.n == "bad") { throw "x"; } n = o.n + "'"; LOG = LOG + "c" + n; } ~C() { LOG = LOG + "~" + n; } } )";
            expect_log(c + R"(
                C G = C("g");
                function take(C v) -> void { LOG = LOG + "t"; }
                function ret_glob() -> C { return G; }
                function ret_param(C p) -> C { return p; }
                function ret_local() -> C { C r = C("r"); return r; }
                function f() -> void {
                    C a = C("a"); C b = a; LOG = LOG + "|";
                    take(a); take(C("p")); LOG = LOG + "|";
                    C r1 = ret_glob(); C r2 = ret_param(a); C r3 = ret_local(); LOG = LOG + "|";
                    array<C> xs = [a]; for (C e : xs) { LOG = LOG + "."; } LOG = LOG + "|";
                    auto l = [a]() { return a.n; }; LOG = LOG + "|";
                    b = a; LOG = LOG + "|";
                }
                f(); LOG;
            )", "ca'|ca't~a't~p|cg'ca'ca''~a'|ca'ca''.~a''|ca'||~a'~a'~r~a''~g'~a~a");
            expect_log(c + R"(
                class B { string bn = ""; B(string s) { bn = s; } B(const B& o) { bn = o.bn + "'"; LOG = LOG + "cB"; } }
                class D : B { C m = C("m"); D(string s) : super(s) {} }
                function f() -> void {
                    D d = D("d"); D e = d; LOG = LOG + "|" + e.bn + e.m.n + "|";
                    C bad = C("bad");
                    try { C copy = bad; } catch (err) { LOG = LOG + "caught"; }
                    array<C> src = [C("p"), C("bad")];
                    try { array<C> cp = src; } catch (err) { LOG = LOG + "|caught"; }
                    LOG = LOG + "|";
                }
                f(); LOG;
            )", "cBcm'|d'm'|caughtcp'~p'|caught|~bad~p~bad~m'~m");
            // a returned parameter moves an array's storage (no element copies) and moves a class memberwise, copying a field
            // whose class declares a copy constructor
            expect_log(c + R"(
                class E { C c = C("e"); }
                function pass(array<C> p) -> array<C> { return p; }
                function passe(E e) -> E { return e; }
                function f() -> void {
                    C a = C("a"); array<C> xs = [a]; LOG = LOG + "|";
                    array<C> r = pass(xs); LOG = LOG + "|" + r[0].n + "|";
                    E e = E(); E e2 = passe(e); LOG = LOG + "|" + e2.c.n + "|";
                }
                f(); LOG;
            )", "ca'|ca''|a''|ce'ce''~e'|e''|~e''~e~a''~a'~a");
            // a class a namespace declares is ns::N: its T(const T&), spelled with the bare name inside, is its copy constructor
            expect_log(R"(
                namespace ns { class N { string n = ""; N(string s) { n = s; } N(const N& o) { n = o.n + "'"; LOG = LOG + "c" + n; } ~N() { LOG = LOG + "~" + n; } } }
                function f() -> void { ns::N a = ns::N("a"); ns::N b = a; LOG = LOG + "|"; }
                f(); LOG;
            )", "ca'|~a'~a");
        });

        test("a_returned_local_moves", [this]() {
            expect_log(R"(
                function make() -> Token { Token t = Token("m"); return t; }
                function f() -> void { Token x = make(); LOG = LOG + "|"; }
                f(); LOG;
            )", "|m");
            // a member read off a call's result is copied, and the result dies with the return, ahead of the locals
            expect_log(R"(
                class Box { Token m; Box(string s) { m.name = s; } }
                shared_ptr<Box> G = new Box("g");
                function off_temporary(string s) -> Token { Token loc = Token("l"); return Box(s).m; }
                function shared_box() -> shared_ptr<Box> { return G; }
                function off_kept() -> Token { return shared_box().m; }
                function f() -> void { Token y = off_temporary("x"); LOG = LOG + "|"; Token z = off_kept(); z.name = "c"; LOG = LOG + "|"; }
                f(); LOG = LOG + "|" + G.m.name; LOG;
            )", "xl||cx|g");
            // read through the handle's last owner the member is still an lvalue: returned or passed, it is copied
            expect_log(R"(
                class Box { Token m; Box(string s) { m.name = s; } }
                function last(string s) -> shared_ptr<Box> { return new Box(s); }
                function off_last(string s) -> Token { return last(s).m; }
                function take(Token t) -> void { LOG = LOG + "t"; }
                function f() -> void { Token y = off_last("h"); LOG = LOG + "|"; take(last("a").m); LOG = LOG + "|"; }
                f(); LOG;
            )", "h|taa|h");
            // the object lives for the call, whichever parameter takes the part
            const std::string box = "class Box { Token m; int v = 1; Box(string s) { m.name = s; } } function make(string s) -> shared_ptr<Box> { return new Box(s); } ";
            const std::pair<const char*, const char*> calls[] = {
                {"void take(int n) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v); }", "ta"},
                {"void take(var n) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v); }", "ta"},
                {"void take(string n) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->m.name); }", "ta"},
                {"void take(int n, int k = 2) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v); }", "ta"},
                {"void take(int n, int k) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v, make(\"b\")->v); }", "tba"},
                {"void take(int& n, int k) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v, make(\"b\")->v); }", "tba"},
                {"void take(int& n) { LOG = LOG + \"t\"; } void f() { take(make(\"a\")->v); }", "ta"},
                {"class Q { Q(int n) { LOG = LOG + \"t\"; } void m(Token n) { LOG = LOG + \"m\"; } } void f() { Q q = Q(make(\"a\")->v); q.m(make(\"b\")->m); }", "tambb"},
                {"class Q { static void take(int n) { LOG = LOG + \"t\"; } } void f() { Q::take(make(\"a\")->v); }", "ta"},
                {"void f() { auto take = [](Token n) { LOG = LOG + \"t\"; }; take(make(\"a\")->m); }", "taa"},
            };
            for (const auto& [program, expected] : calls) { expect_log(box + program + " f(); LOG;", expected); }
        });

        test("members_die_after_their_class_body_and_before_the_base", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                class Base { Token bm = Token("bm"); Base() {} ~Base() { LOG = LOG + "~B"; } }
                class Derived : Base { Token d1 = Token("d1"); Token d2 = Token("d2"); Derived() {} ~Derived() { LOG = LOG + "~D"; } }
                function f() -> void { Derived d = Derived(); LOG = ""; }
                f(); LOG;
            )", "~Dd2d1~Bbm"},
                {R"(
                class Base { Token bm = Token("bm"); Base() {} ~Base() { LOG = LOG + "~B"; } }
                class Plain : Base { Token pm = Token("pm"); Plain() {} }
                function f() -> void { Plain p = Plain(); LOG = ""; }
                f(); LOG;
            )", "pm~Bbm"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        test("program_scope_variables_die_at_teardown_in_reverse", [this]() {
            for (int variant = 0; variant < 2; ++variant) {
                std::string log;
                {
                    auto eng = make_engine();
                    if (variant == 1) { eng->type_proofs(false); }
                    eng->add_function("note", [&log](std::string s) { log += s; });
                    eng->execute(R"(
                        class T { string n = ""; T(string s) { n = s; } ~T() { note(n); } }
                        T G1 = T("1");
                        namespace ns { T inner = T("n"); }
                        class S { static T s = T("s"); }
                        T G2 = T("2");
                        auto keep = [c = T("c")]() { return c.n; };
                        array<T> GA;
                        GA.push(T("a"));
                    )");
                    log.clear();
                }
                check_eq(std::string("ac2sn1"), log, "the last constructed dies first: namespace members, statics and captures alike");
            }
            // host objects alone, in a program no script destructor names: their C++ destructors keep the order
            std::string log;
            {
                auto eng = make_engine();
                dynamic_binder<teardown_mark>(*eng, "Mark").build();
                eng->add_function("mark", [&log](std::string s) { return std::make_shared<teardown_mark>(&log, std::move(s)); });
                eng->execute(R"(
                    var G1 = mark("1");
                    namespace ns { var inner = mark("n"); }
                    class S { static var s = mark("s"); }
                    var G2 = mark("2");
                )");
            }
            check_eq(std::string("2sn1"), log, "a host object's C++ destructor runs in reverse construction order without any script destructor");
        });

        test("a_receivers_destructor_runs_at_teardown_whatever_holds_it", [this]() {
            // a program-scope value that holds an object (a bound method its receiver, a closure its capture, a method coroutine its
            // receiver) dies at teardown in its turn, so the object's destructor runs once while the engine still runs script;
            // TYPE is the class, as itself and as an instance of a generic class
            struct holder { const char* what; const char* program; const char* held; };
            static const holder holders[] = {
                {"nothing", "TYPE kept; kept.name = \"kept\";", ""},
                {"the instance", "TYPE kept; kept.name = \"kept\";", "kept"},
                {"a closure over it", "TYPE kept; kept.name = \"kept\"; auto f = kept.getter();", "f"},
                {"a bound method", "TYPE kept; kept.name = \"kept\"; auto f = reflect::bind(kept, \"get\");", "f"},
                {"a bound method in a var", "TYPE kept; kept.name = \"kept\"; var f = reflect::bind(kept, \"get\");", "f"},
                {"a bound method in a variable made before its receiver", "var f = null; TYPE kept; kept.name = \"kept\"; f = reflect::bind(kept, \"get\");", "f"},
                {"a bound method in a function slot", "TYPE kept; kept.name = \"kept\"; function f = reflect::bind(kept, \"get\");", "f"},
                {"a bound method in a typed function slot", "TYPE kept; kept.name = \"kept\"; function<int()> f = reflect::bind(kept, \"get\");", "f"},
                {"a bound method the object makes of itself", "TYPE kept; kept.name = \"kept\"; auto f = kept.bound();", "f"},
                {"a bound method that alone holds its receiver", "TYPE make() { TYPE made; made.name = \"kept\"; return made; } auto f = reflect::bind(make(), \"get\");", "f"},
                {"a bound method of a handle", "auto kept = new TYPE(); kept.name = \"kept\"; auto f = reflect::bind(kept, \"get\");", "f"},
                {"a reference to a bound method", "TYPE kept; kept.name = \"kept\"; auto bound = reflect::bind(kept, \"get\"); auto& f = bound;", "f"},
                {"an array of bound methods", "TYPE kept; kept.name = \"kept\"; array<var> f = [reflect::bind(kept, \"get\"), reflect::bind(kept, \"get\")];", "f"},
                {"a map of bound methods", "TYPE kept; kept.name = \"kept\"; map<string, var> f = {\"a\": reflect::bind(kept, \"get\")};", "f"},
                {"a lambda that captured a bound method", "TYPE kept; kept.name = \"kept\"; auto bound = reflect::bind(kept, \"get\"); auto f = [bound]() { return bound(); };", "f"},
                {"a field of another object", "class Keeper { var f = null; } TYPE kept; kept.name = \"kept\"; Keeper f; f.f = reflect::bind(kept, \"get\");", "f"},
                {"a static", "class Keeper { static var f = null; } TYPE kept; kept.name = \"kept\"; Keeper::f = reflect::bind(kept, \"get\");", ""},
                {"a typed static", "TYPE kept; kept.name = \"kept\"; class Keeper { static function<int()> f = reflect::bind(kept, \"get\"); }", ""},
                {"a namespace variable", "namespace keep { var f = null; } TYPE kept; kept.name = \"kept\"; keep::f = reflect::bind(kept, \"get\");", ""},
                {"a bound method called through its variable", "TYPE kept; kept.name = \"kept\"; auto f = reflect::bind(kept, \"get\"); f(); f();", "f"},
                {"a bound method a function called through its parameter", "int call(function f) { return f(); } TYPE kept; kept.name = \"kept\"; call(reflect::bind(kept, \"get\"));", ""},
                {"a bound method a function called through its var parameter", "int call(var f) { return f(); } TYPE kept; kept.name = \"kept\"; call(reflect::bind(kept, \"get\"));", ""},
                {"a method coroutine, never started", "TYPE kept; kept.name = \"kept\"; auto f = kept.drain();", "f"},
                {"a method coroutine, suspended", "TYPE kept; kept.name = \"kept\"; auto f = kept.drain(); f.next();", "f"},
                {"a method coroutine, finished", "TYPE kept; kept.name = \"kept\"; auto f = kept.drain(); f.next(); f.next(); f.next();", "f"},
            };
            std::string wrong;
            for (const char* declared : {"class Tracked { int v = 4; string name; ~Tracked() { note_end(name); } int get() { return v; } function getter() { return [this]() { return v; }; } "
                                         "function bound() { return reflect::bind(this, \"get\"); } coroutine int drain() { yield v; yield v; return v; } }",
                                         "class Tracked<T> { T v; string name; ~Tracked() { note_end(name); } T get() { return v; } function getter() { return [this]() { return v; }; } "
                                         "function bound() { return reflect::bind(this, \"get\"); } coroutine T drain() { yield v; yield v; return v; } }"}) {
                const std::string type = std::string_view(declared).find("<T>") != std::string_view::npos ? "Tracked<int>" : "Tracked";
                for (const holder& h : holders) {
                    for (const bool host_holds : {false, true}) {
                        if (host_holds && !*h.held) { continue; }
                        std::string program = h.program;
                        for (size_t at = program.find("TYPE"); at != std::string::npos; at = program.find("TYPE", at)) { program.replace(at, 4, type); }
                        std::string log;
                        std::optional<held_value> held;
                        {
                            auto e = make_engine();
                            jai::stdlib::register_all(*e);
                            e->add_function("note_end", [&log](const std::string& text) { log += text + ";"; });
                            e->execute(declared);
                            e->execute(program);
                            if (!log.empty()) { wrong += type + ", " + h.what + ": died while the program held it\n"; }
                            if (host_holds) { held.emplace(e->get_variable(h.held)); }
                        }
                        if (log != "kept;") { wrong += type + ", " + h.what + (host_holds ? ", which the host holds too" : "") + ": the destructor log is '" + log + "'\n"; }
                    }
                }
            }
            check_eq(std::string(), wrong, "the object's destructor runs once at teardown");
        });

        test("a_called_bound_method_holds_its_receiver_no_longer_than_its_value", [this]() {
            // the call of a bound method through a name keeps nothing of it: the receiver dies with the last value that binds it
            const std::string res = R"(
                class Res { string name = ""; Res(string n) { name = n; } ~Res() { LOG = LOG + name; } int get() { return 1; } }
                int call(function f) { return f(); }
                int call_var(var f) { return f(); }
            )";
            const std::pair<std::string, std::string> cases[] = {
                {"function scope() -> void { Res r = Res(QrQ); call(reflect::bind(r, QgetQ)); } scope(); LOG = LOG + Q|Q; LOG;", "r|"},
                {"function scope() -> void { Res r = Res(QrQ); call_var(reflect::bind(r, QgetQ)); } scope(); LOG = LOG + Q|Q; LOG;", "r|"},
                {"function scope() -> void { Res r = Res(QrQ); auto f = reflect::bind(r, QgetQ); f(); } scope(); LOG = LOG + Q|Q; LOG;", "r|"},
                {"function scope() -> void { auto r = new Res(QrQ); auto f = reflect::bind(r, QgetQ); f(); f(); } scope(); LOG = LOG + Q|Q; LOG;", "r|"},
                {"function scope(string n) -> void { Res r = Res(n); call(reflect::bind(r, QgetQ)); } scope(QaQ); LOG = LOG + Q|Q; scope(QbQ); LOG = LOG + Q|Q; LOG;", "a|b|"},
                {"var g = reflect::bind(new Res(QrQ), QgetQ); g(); g = null; LOG = LOG + Q|Q; LOG;", "r|"},
                {"function scope() -> void { for (int i = 0; i < 3; ++i) { auto f = reflect::bind(Res(to_string(i)), QgetQ); f(); LOG = LOG + Q,Q; } } scope(); LOG;", ",0,1,2"},
            };
            check_each(cases, [&](const auto& c) {
                std::string program = c.first;
                for (char& ch : program) { if (ch == 'Q') { ch = '"'; } }
                expect_log(res + program, c.second);
            });
        });

        test("an_object_only_a_cycle_keeps_is_destroyed_at_teardown", [this]() {
            // objects no variable names any more (a handle, a container, a closure or a bound method of their own keeps them) are
            // destroyed with the engine: each destructor runs once while script still runs, the last constructed first, and an object
            // only one member holds follows that member's object; TYPE is the class, as itself and as an instance of a generic class
            struct shape { const char* what; const char* program; const char* log; };
            static const shape shapes[] = {
                {"a cycle of two", "auto a = new TYPE(\"a\"); auto b = new TYPE(\"b\"); a.other = b; b.other = a;", "b;a;"},
                {"a cycle of three", "auto a = new TYPE(\"a\"); auto b = new TYPE(\"b\"); auto c = new TYPE(\"c\"); a.other = b; b.other = c; c.other = a;", "c;a;b;"},
                {"an object that holds itself", "auto a = new TYPE(\"a\"); a.other = a;", "a;"},
                {"two cycles", "auto a = new TYPE(\"a\"); a.other = a; auto b = new TYPE(\"b\"); b.other = b;", "b;a;"},
                {"a cycle through an array", "auto a = new TYPE(\"a\"); a.kids.push(a); auto b = new TYPE(\"b\"); auto c = new TYPE(\"c\"); b.kids.push(c); c.kids.push(b);", "c;b;a;"},
                {"a cycle through a map", "auto b = new TYPE(\"b\"); auto c = new TYPE(\"c\"); b.named[\"c\"] = c; c.named[\"b\"] = b;", "c;b;"},
                {"a cycle through nested containers", "auto a = new TYPE(\"a\"); auto b = new TYPE(\"b\"); a.kids.push([{\"b\": b}]); b.named[\"a\"] = [a];", "b;a;"},
                {"a cycle through a lambda capture", "auto a = new TYPE(\"a\"); a.act = [a]() { return a.name; };", "a;"},
                {"a cycle through a bound method", "auto a = new TYPE(\"a\"); a.act = reflect::bind(a, \"get\");", "a;"},
                {"a cycle through a coroutine frame", "auto a = new TYPE(\"a\"); a.act = a.steps(); a.act.next();", "a;"},
                {"a cycle through a coroutine never started", "auto a = new TYPE(\"a\"); a.act = a.steps();", "a;"},
                {"the members of an object that holds itself", "auto a = new TYPE(\"a\"); a.other = a; a.kids.push(new TYPE(\"kid\")); a.kids.push(new TYPE(\"last\")); a.named[\"m\"] = new TYPE(\"mapped\"); a.named[\"n\"] = new TYPE(\"next\");",
                 "a;next;mapped;last;kid;"},
                {"an object two members of a cycle share", "auto a = new TYPE(\"a\"); auto b = new TYPE(\"b\"); auto shared = new TYPE(\"shared\"); a.other = b; b.other = a; a.kids.push(shared); b.kids.push(shared);",
                 "shared;b;a;"},
                {"an object made before the cycle that shares it", "auto shared = new TYPE(\"shared\"); auto a = new TYPE(\"a\"); auto b = new TYPE(\"b\"); a.other = b; b.other = a; a.kids.push(shared); b.kids.push(shared);",
                 "b;a;shared;"},
                {"a by-value member of an object that holds itself", "auto h = new Holder(); h.self = h;", "holder;inner;"},
                {"a member's own member", "auto h = new Holder(); h.self = h; h.inner.kids.push(new TYPE(\"deep\"));", "holder;inner;deep;"},
                {"a cycle a closure of a closure keeps", "auto a = new TYPE(\"a\"); auto inner = [a]() { return a.name; }; a.act = [inner]() { return inner(); };", "a;"},
                {"a cycle beside a variable the program still names", "auto a = new TYPE(\"a\"); a.other = a; KEPT = new TYPE(\"kept\");", "kept;a;"},
            };
            std::string wrong;
            for (const char* declared : {"class Node { string name; var other = null; array<var> kids; map<string, var> named; var act = null; Node(string n) { name = n; } "
                                         "~Node() { note_end(name); } string get() { return name; } coroutine int steps() { yield 1; yield 2; return 3; } } "
                                         "class Holder { Node inner = Node(\"inner\"); var self = null; ~Holder() { note_end(\"holder\"); } } var KEPT = null;",
                                         "class Node<T> { T name; var other = null; array<var> kids; map<string, var> named; var act = null; Node(T n) { name = n; } "
                                         "~Node() { note_end(name); } T get() { return name; } coroutine int steps() { yield 1; yield 2; return 3; } } "
                                         "class Holder { Node<string> inner = Node<string>(\"inner\"); var self = null; ~Holder() { note_end(\"holder\"); } } var KEPT = null;"}) {
                const std::string type = std::string_view(declared).find("<T>") != std::string_view::npos ? "Node<string>" : "Node";
                for (const shape& s : shapes) {
                    std::string program = s.program;
                    for (size_t at = program.find("TYPE"); at != std::string::npos; at = program.find("TYPE", at)) { program.replace(at, 4, type); }
                    std::string log;
                    {
                        auto e = make_engine();
                        jai::stdlib::register_all(*e);
                        e->add_function("note_end", [&log](const std::string& text) { log += text + ";"; });
                        e->execute(declared);
                        e->execute("void make() { " + program + " } make();");
                        if (!log.empty()) { wrong += type + ", " + s.what + ": '" + log + "' died while the cycle held it\n"; }
                        log.clear();
                    }
                    if (log != s.log) { wrong += type + ", " + s.what + ": the destructor log is '" + log + "', expected '" + s.log + "'\n"; }
                }
            }
            check_eq(std::string(), wrong, "every destructor runs once at teardown, in its order");
        });

        test("a_destructor_at_teardown_finds_the_rest_of_its_cycle_whole", [this]() {
            // every destructor of the objects teardown destroys runs before any of them loses a member: one reads another's fields
            // and calls its methods whether or not that one's destructor already ran, and a destructor that lets go of the cycle
            // itself destroys nothing twice
            struct shape { const char* what; const char* declared; const char* program; const char* log; };
            static const shape shapes[] = {
                {"each reads the other",
                 "class Peer { string name; int hp = 7; var other = null; Peer(string n) { name = n; } string hello() { return name + \"!\"; } "
                 "~Peer() { note_end(name + \" sees \" + other.name + \" \" + to_string(other.hp) + \" \" + other.hello()); } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b sees a 7 a!;a sees b 7 b!;"},
                {"each reads a typed member of the other",
                 "class Peer { string name; array<int> scores = [1, 2]; map<string, int> ages = {\"x\": 3}; var other = null; Peer(string n) { name = n; } "
                 "~Peer() { note_end(name + \" \" + to_string(other.scores.size()) + to_string(other.ages[\"x\"])); } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b 23;a 23;"},
                {"a destructor writes the other",
                 "class Peer { string name; int hits = 0; var other = null; Peer(string n) { name = n; } ~Peer() { other.hits += 1; note_end(name + to_string(hits)); } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b0;a1;"},
                {"a destructor lets go of its cycle",
                 "class Peer { string name; var other = null; Peer(string n) { name = n; } ~Peer() { note_end(name); other = null; } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b;a;"},
                {"a destructor empties the container that holds the next object",
                 "class Peer { string name; array<var> kids; Peer(string n) { name = n; } ~Peer() { note_end(name); kids.clear(); } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.kids.push(b); b.kids.push(a);", "b;a;"},
                {"a derived object's base destructor runs after its own, ahead of the next object",
                 "class Base { string name; var other = null; ~Base() { note_end(\"base of \" + name); } } "
                 "class Peer : Base { Peer(string n) { name = n; } ~Peer() { note_end(name); } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b;base of b;a;base of a;"},
                {"a destructor that raises is reported and the rest still run",
                 "class Peer { string name; var other = null; Peer(string n) { name = n; } ~Peer() { note_end(name); if (name == \"b\") { throw \"boom\"; } } }",
                 "auto a = new Peer(\"a\"); auto b = new Peer(\"b\"); a.other = b; b.other = a;", "b;a;"},
            };
            std::string wrong;
            for (const shape& s : shapes) {
                std::string log;
                std::string reported;
                {
                    auto e = make_engine();
                    jai::stdlib::register_all(*e);
                    e->add_function("note_end", [&log](const std::string& text) { log += text + ";"; });
                    e->set_script_error_handler([&reported](const std::string& text) { reported += text; });
                    e->execute(s.declared);
                    e->execute(std::string("void make() { ") + s.program + " } make();");
                    if (!log.empty()) { wrong += std::string(s.what) + ": '" + log + "' died while the cycle held it\n"; }
                    log.clear();
                }
                if (log != s.log) { wrong += std::string(s.what) + ": the destructor log is '" + log + "', expected '" + s.log + "'\n"; }
                const bool raises = std::string_view(s.declared).find("throw") != std::string_view::npos;
                if (raises != (reported.find("boom") != std::string::npos)) { wrong += std::string(s.what) + ": reported '" + reported + "'\n"; }
            }
            check_eq(std::string(), wrong, "a destructor at teardown sees whole objects");
        });

        test("a_value_the_host_keeps_past_its_engine_was_destroyed_with_the_engine", [this]() {
            // a plain script_value the host kept is the host's to drop, before the engine or after: the object it names is destroyed
            // with the engine, once, and dropping the value afterwards runs nothing
            std::string log;
            std::optional<jai::script_value> kept;
            std::optional<jai::script_value> cycle;
            {
                auto e = make_engine();
                jai::stdlib::register_all(*e);
                e->add_function("note_end", [&log](const std::string& text) { log += text + ";"; });
                e->execute("class Node { string name; var other = null; Node(string n) { name = n; } ~Node() { note_end(name); } }");
                kept.emplace(static_cast<const jai::script_value&>(e->execute("new Node(\"kept\");")));
                cycle.emplace(static_cast<const jai::script_value&>(e->execute("auto a = new Node(\"a\"); auto b = new Node(\"b\"); a.other = b; b.other = a; a = null; b;")));
                e->execute("b = null;");
                check_eq(std::string(), log, "the host's values keep their objects alive");
            }
            check_eq(std::string("b;a;kept;"), log, "the engine destroys what the host still holds");
            kept.reset();
            cycle.reset();
            check_eq(std::string("b;a;kept;"), log, "dropping the values after the engine runs nothing");
        });

        test("a_destructor_at_teardown_sees_the_functions_a_run_sees", [this]() {
            // every destructor the engine's own destruction runs (a global, a namespace member, a static, a suspended run's local)
            // calls what a destructor mid-run calls: the formatted print, format, the stdlib namespaces, a host function
            auto out = std::make_shared<std::ostringstream>();
            std::string noted;
            {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                eng->set_output_stream(out);
                eng->add_function("note", [&noted](std::string s) { noted += s + "|"; });
                eng->execute(R"(
                    class Res {
                        string name = "a";
                        ~Res() {
                            print("out {}", name);
                            print(`tmpl ${name}`);
                            print(format("f {:>3}", name), " ", string::to_upper(name), " ", math::sqrt(16.0), " ", to_string(3));
                            note(format("{}!", name));
                        }
                    }
                    Res g;
                    namespace ns { Res inner; }
                    class Holder { static Res kept; }
                    void f() { Res local; local.name = "local"; }
                    ns::inner.name = "n";
                    Holder::kept.name = "s";
                    f();
                    print("end of script");
                )");
            }
            const auto lines = [](const std::string& n) { return "out " + n + "\ntmpl " + n + "\nf " + std::string(3 - std::min<size_t>(3, n.size()), ' ') + n + " " +
                                                                 (n == "local" ? std::string("LOCAL") : n == "a" ? std::string("A") : n == "n" ? std::string("N") : std::string("S")) + " 4.0 3\n"; };
            check_eq(lines("local") + "end of script\n" + lines("s") + lines("n") + lines("a"), out->str());
            check_eq(std::string("local!|s!|n!|a!|"), noted);
        });

        test("a_destructor_error_at_teardown_is_reported", [this]() {
            std::string reported;
            bool threw = false;
            try {
                auto eng = make_engine();
                eng->set_script_error_handler([&reported](const std::string& message) { reported += message; });
                eng->execute(R"(
                    class Bad { Bad() {} ~Bad() { throw "teardown"; } }
                    Bad B = Bad();
                )");
            } catch (...) {
                threw = true;
            }
            check_false(threw, "teardown does not propagate");
            check_true(reported.find("teardown") != std::string::npos, "reported: " + reported);
            // so is one a destructor raises while another error unwinds (C++ would terminate): the first error reaches its handler,
            // whether the dying local is the try body's, a callee's or a grafted callee's, and whether a throw or a run-time error unwinds
            for (const char* unwinds : {"boom();", "throw \"t\";", "int z = 1 / (LOG.size() - LOG.size());"}) {
                for (const bool in_callee : {false, true}) {
                    std::string during;
                    auto eng = make_engine();
                    eng->set_script_error_handler([&during](const std::string& message) { during += message; });
                    const std::string body = std::string("Bad b = Bad(\"b\"); ") + unwinds;
                    const std::string program = std::string(R"(
                        string LOG = "";
                        class Bad { string name = ""; Bad(string n) { name = n; } ~Bad() { LOG = LOG + name; throw "d" + name; } }
                        function boom() -> int { throw "boom"; return 0; }
                    )") + (in_callee ? "function g() -> void { " + body + " } function f() -> void { try { g(); }" : "function f() -> void { try { " + body + " }") +
                        R"( catch (e) { LOG = LOG + "|c"; } LOG = LOG + "|after"; }
                        try { f(); } catch (e) { LOG = LOG + "|outer:" + e.message; }
                        LOG;
                    )";
                    check_eq(std::string("b|c|after"), eng->execute(program).as_string(), program);
                    check_true(during.find("db") != std::string::npos, "reported while unwinding: " + during);
                }
            }
        });

        // A destructor that runs while an expression releases a temporary leaves nothing of its own body on the value stack
        test("a_destructor_inside_an_expression_keeps_the_expression_value", [this]() {
            expect_log(R"(
                function a2() -> bool { string s = Token("a").name; return s == "a"; }
                function a5() -> int { return Token("abc").name.size(); }
                bool ok = a2(); int n = a5();
                LOG = LOG + "|" + to_string(ok) + to_string(n); LOG;
            )", "aabc|true3");
        });

        test("an_abandoned_coroutine_destroys_its_locals", [this]() {
            expect_log(R"(
                coroutine gen() -> int { Token a = Token("a"); yield 1; yield 2; }
                function f() -> void { var g = gen(); g.next(); LOG = LOG + "|"; g = null; LOG = LOG + "|"; }
                f(); LOG;
            )", "|a|");
            // suspended inside a handler: the handler's locals, then the thrown object it holds, then the body's locals
            expect_log(R"(
                coroutine gen() -> int { Token a = Token("a"); try { throw Token("t"); } catch (e) { Token h = Token("h"); yield 1; } yield 2; }
                function f() -> void { var g = gen(); g.next(); LOG = LOG + "|"; g = null; LOG = LOG + "|"; }
                f(); LOG;
            )", "|hta|");
            // a suspended range-for ends as a return would end it: its interior, its range, then the locals ahead of it
            expect_log(R"(
                function arr() -> array<Token> { array<Token> r = [Token("x"), Token("y")]; return r; }
                coroutine gen() -> int { Token a = Token("a"); for (auto t : arr()) { Token b = Token("b"); yield 1; } }
                function f() -> void { var g = gen(); g.next(); LOG = LOG + "|"; g = null; LOG = LOG + "|"; }
                f(); LOG;
            )", "|bxyxa|");
            // a by-value parameter is one object: the argument the call made moves into it at the first resume
            expect_log(R"(
                coroutine gen(Token p) -> int { Token a = Token("a"); Token b = Token("b"); yield 1; yield 2; }
                function f() -> void { var g = gen(Token("p")); LOG = LOG + "<"; g.next(); LOG = LOG + "|"; g = null; LOG = LOG + "|"; }
                f(); LOG;
            )", "<|bap|");
        });

        // C++ destroys the exception object as its handler exits; a rethrow carries it to the next handler
        test("a_thrown_object_dies_as_its_handler_exits", [this]() {
            expect_log(R"(
                function f() -> void {
                    try { throw Token("e"); } catch (e) { Token k = e.value; k.name = "k"; LOG = LOG + "h"; }
                    LOG = LOG + "|";
                    for (int i = 0; i < 2; i++) { try { throw Token(to_string(i)); } catch (e) { if (i == 0) { continue; } LOG = LOG + "h"; } }
                    LOG = LOG + "|";
                    try { try { throw Token("n"); } catch (e) { throw "new"; } } catch (e) { LOG = LOG + "c"; }
                    LOG = LOG + "|";
                    try { try { throw Token("r"); } catch (e) { LOG = LOG + "i"; throw; } } catch (e) { LOG = LOG + "o"; }
                    LOG = LOG + "|";
                }
                f(); LOG;
            )", "hke|0h1|nc|ior|");
            // a handler's locals die ahead of the thrown object it holds, when the handler returns or breaks too
            expect_log(R"(
                function r() -> int { try { throw Token("t"); } catch (e) { Token l = Token("l"); return 1; } return 0; }
                function f() -> void { r(); for (int i = 0; i < 2; i++) { try { throw Token("u"); } catch (e) { Token m = Token("m"); break; } } }
                f(); LOG;
            )", "ltmu");
            // and when an error leaves the handler: a new throw to an outer handler, or out of the function from a nested block
            expect_log(R"(
                function f() -> void { try { try { throw Token("n"); } catch (e) { Token h = Token("h"); throw "new"; } } catch (e) { LOG = LOG + "c"; } }
                function g() -> void { try { throw Token("x"); } catch (e) { Token w = Token("w"); { Token y = Token("y"); throw "out"; } } }
                f(); try { g(); } catch (e) { LOG = LOG + "|"; }
                LOG;
            )", "hncywx|");
            // the error thrown two frames down, a rethrow (the caught object lives on in the outer handler), nested handlers the error
            // leaves together, and a handler local whose own destructor throws (its error goes to the script error handler)
            expect_log(R"(
                class Bad { string name; Bad(string n) { name = n; } ~Bad() { LOG = LOG + name; throw "dtor " + name; } }
                function deeper() -> int { throw "deep"; }
                function deep() -> int { Token d = Token("d"); return deeper(); }
                function c1() -> void { try { try { throw Token("a"); } catch (e) { Token h = Token("h"); deep(); } } catch (e) { LOG = LOG + "c"; } }
                function c2() -> void { try { try { throw Token("r"); } catch (e) { Token h = Token("h"); throw; } } catch (e) { LOG = LOG + "o"; } }
                function c3() -> void { for (int i = 0; i < 2; i++) { try { throw Token("u"); } catch (e) { Token m = Token("m"); if (i == 0) { continue; } break; } } }
                function c5() -> void { try { try { throw Token("p"); } catch (e) { Token h1 = Token("1"); try { throw Token("q"); } catch (f) { Token h2 = Token("2"); throw "both"; } } } catch (e) { LOG = LOG + "n"; } }
                function c6() -> void { try { try { throw Token("s"); } catch (e) { Bad b = Bad("b"); Token k = Token("k"); throw "new"; } } catch (e) { LOG = LOG + "z"; } }
                c1(); LOG = LOG + "|"; c2(); LOG = LOG + "|"; c3(); LOG = LOG + "|"; c5(); LOG = LOG + "|"; c6();
                LOG;
            )", "dhac|hor|mumu|2q1pn|kbsz");
            // a coroutine's handler across a yield, then a new throw: the handler's local, then the caught object, then the outer handler
            expect_log(R"(
                coroutine int gen() {
                    try { try { throw Token("g"); } catch (e) { Token h = Token("h"); yield 1; throw "after"; } } catch (e) { LOG = LOG + "c"; }
                    yield 2;
                }
                var co = gen();
                var first = co.next();
                LOG = LOG + "y";
                var second = co.next();
                LOG;
            )", "yhgc");
            // at program scope too, where the handler's scopes are environments: a break, a continue from a nested block, a new
            // throw and a rethrow each close the handler's scopes, then the thrown object dies
            expect_log(R"(
                for (int i = 0; i < 1; i++) { try { throw Token("a"); } catch (e) { Token h = Token("h"); break; } }
                LOG = LOG + "|";
                for (int i = 0; i < 2; i++) { try { throw Token(to_string(i)); } catch (e) { Token h = Token("h"); { Token k = Token("k"); continue; } } }
                LOG = LOG + "|";
                try { try { throw Token("n"); } catch (e) { Token h = Token("h"); throw "new"; } } catch (e) { LOG = LOG + "c"; }
                LOG = LOG + "|";
                try { try { throw Token("r"); } catch (e) { throw; } } catch (e) { LOG = LOG + "o"; }
                LOG;
            )", "ha|kh0kh1|hnc|or");
        });

        test("a_coroutine_keeps_its_locals_across_yields", [this]() {
            expect_log(R"(
                coroutine gen() -> int { Token a = Token("a"); yield 1; LOG = LOG + "r"; yield 2; }
                function f() -> void { var g = gen(); g.next(); LOG = LOG + "|"; g.next(); LOG = LOG + "|"; g.next(); LOG = LOG + "|"; }
                f(); LOG;
            )", "|r|a|");
        });

        // Assignment into a slot holding a class instance by value is C++'s copy assignment: the
        // slot keeps its object, the declared class's members take the source's, then a temporary source dies
        test("assignment_copy_assigns_and_the_temporary_dies", [this]() {
            expect_log(R"(
                function f() -> void { Token x = Token("a"); x = Token("b"); LOG = LOG + "|"; }
                f(); LOG;
            )", "b|b");
            expect_log(R"(
                function f() -> void { Token x = Token("a"); Token y = Token("c"); x = y; LOG = LOG + "|"; }
                f(); LOG;
            )", "|cc");
            expect_log(R"(
                function f() -> void { Token x = Token("a"); Token y = (x = Token("b")); LOG = LOG + to_string(same_object(x, y)) + "|"; }
                f(); LOG;
            )", "bfalse|bb");
            // a field a method or constructor body names, on every run of the site
            expect_log(R"(
                class W { Token d = Token("i"); W(string s) { d = Token(s); } function set(string s) -> void { d = Token(s); } }
                function f() -> void {
                    for (int i = 0; i < 2; i++) { W k = W("k" + to_string(i)); LOG = LOG + "|"; }
                    W w = W("w"); w.set("a"); LOG = LOG + "|"; w.set("b"); LOG = LOG + "|"; w.set("c"); LOG = LOG + "|";
                }
                f(); LOG;
            )", "k0|k0k1|k1wa|b|c|c");
        });

        test("assignment_keeps_the_object_references_and_handles_name", [this]() {
            expect_log(R"(
                function f() -> string { shared_ptr<Token> h = new Token("a"); Token& x = cast<Token&>(h); Token& r = x; x = Token("b"); return r.name + h.name + to_string(same_object(h, x)); }
                string out = f(); out + ":" + LOG;
            )", "bbtrue:bb");
            expect_log(R"(
                function f() -> string { Token x = Token("a"); Token& r = x; r = Token("r"); LOG = LOG + "|"; return x.name; }
                string out = f(); out + ":" + LOG;
            )", "r:r|r");
        });

        // No slicing: a source of another class the slot admits re-classes the slot's object in place:
        // the levels it loses die (destructor body, then their members), it takes the source's class, every member assigns
        // from the source; references, handles and same_object keep seeing the one object
        test("assignment_from_another_admitted_class_reclasses_the_object_in_place", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {std::string(k_family) + R"(
                function f() -> string { Base x = Base(); Base& h = x; D2 s = D2(); s.a = 5; s.d2 = 6; x = s; LOG = LOG + "|";
                    return to_string(x.a) + reflect::type_of(h) + to_string(same_object(h, x)) + to_string(cast<D2&>(x).d2); }
                string out = f(); out + ":" + LOG;
            )", "5D2true6:|2B2B"},
                {std::string(k_family) + R"(
                function f() -> string { Base x = D1(); Base& h = x; D2 s = D2(); s.a = 7; LOG = LOG + "|"; x = s; LOG = LOG + "|";
                    return to_string(x.a) + to_string(cast<D2&>(h).d2) + to_string(same_object(h, x)); }
                string out = f(); out + ":" + LOG;
            )", "73true:|1t|2B2B"},
                {std::string(k_family) + R"(
                function f() -> string { Base x = D1(); Base& h = x; Base b = Base(); b.a = 9; LOG = LOG + "|"; x = b; LOG = LOG + "|";
                    string r = to_string(x.a) + reflect::type_of(h) + to_string(same_object(h, x));
                    try { int k = cast<D1&>(x).d1; r = r + "no"; } catch (e) { r = r + "!"; }
                    return r; }
                string out = f(); out + ":" + LOG;
            )", "9Basetrue!:|1t|BB"},
                {R"(
                class P { int a = 0; P() {} }
                class Q : P { Q() {} ~Q() { LOG = LOG + "Q"; } }
                function f() -> void { P x = P(); x = Q(); LOG = LOG + "|"; }
                f(); LOG;
            )", "Q|Q"},
                {R"(
                class P { int a = 0; P() {} ~P() { LOG = LOG + "P"; } }
                class Q : P { Q() {} ~Q() { LOG = LOG + "Q"; } }
                function f() -> void { P x = Q(); x = P(); LOG = LOG + "|"; }
                f(); LOG;
            )", "QP|P"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        test("a_reference_to_a_dropped_member_raises", [this]() {
            expect_log(std::string(k_family) + R"(
                function f() -> string { Base x = D1(); D1& dx = cast<D1&>(x); int& r = dx.d1; Token& t = dx.t1; x = Base(); string out = "";
                    try { int k = r; out = out + "read"; } catch (e) { out = out + e; }
                    out = out + "/";
                    try { r = 4; out = out + "write"; } catch (e) { out = out + e; }
                    out = out + "/";
                    try { string n = t.name; out = out + "member"; } catch (e) { out = out + e; }
                    LOG = "";
                    return out; }
                f();
            )", "Reference to a removed field/Reference to a removed field/Reference to a removed field");
            expect_log(std::string(k_family) + R"(
                function f() -> string { Base x = D1(); D1& dx = cast<D1&>(x); int& r = dx.d1; string out = "";
                    for (int i = 0; i < 3; i++) { x = D2(); D1 back = D1(); back.d1 = 10 + i; x = back; out = out + to_string(r); }
                    LOG = "";
                    return out; }
                f();
            )", "101112");
        });

        test("an_unrelated_source_still_raises", [this]() {
            expect_log(std::string(k_family) + R"(
                [[warn_mode]]
                class Other { int a = 1; Other() {} }
                function f() -> string { Base x = Base(); Base& h = x; var o = Other(); string r = "";
                    try { x = o; r = "no"; } catch (e) { r = e; }
                    return r + "|" + reflect::type_of(h) + to_string(same_object(h, x)); }
                string out = f(); LOG = ""; out;
            )", "Cannot assign Other to 'x' (declared Base)|Basetrue");
        });

        test("every_by_value_slot_reclasses_in_place", [this]() {
            const std::string family = std::string(k_family);
            expect_log(family + R"(
                function f() -> string { array<Base> a; a.push(Base()); Base& h = a[0]; a[0] = D2(); return reflect::type_of(a[0]) + to_string(same_object(h, a[0])) + to_string(cast<D2&>(h).d2); }
                string out = f(); LOG = ""; out;
            )", "D2true3");
            expect_log(family + R"(
                class Holder { Base b; }
                function f() -> string { Holder o; Base& h = o.b; o.b = D2(); return reflect::type_of(h) + to_string(same_object(h, o.b)) + to_string(cast<D2&>(o.b).d2); }
                string out = f(); LOG = ""; out;
            )", "D2true3");
            expect_log(family + R"(
                class S { static Base st; }
                function f() -> string { Base& h = S::st; S::st = D2(); return reflect::type_of(h) + to_string(same_object(h, S::st)) + to_string(cast<D2&>(S::st).d2); }
                string out = f(); LOG = ""; out;
            )", "D2true3");
            expect_log(family + R"(
                function f() -> string { map<string, Base> m; m["k"] = Base(); Base& h = m["k"]; m["k"] = D2(); return reflect::type_of(h) + to_string(same_object(h, m["k"])) + to_string(cast<D2&>(m["k"]).d2); }
                string out = f(); LOG = ""; out;
            )", "D2true3");
            expect_log(family + R"(
                function put(Base& p) -> void { p = D2(); }
                function f() -> string { Base x = Base(); Base& h = x; Base& r = x; r = D1(); string first = reflect::type_of(h); put(x);
                    return first + reflect::type_of(h) + to_string(same_object(h, x)); }
                string out = f(); LOG = ""; out;
            )", "D1D2true");
            expect_log(family + R"(
                class Acc { int n = 0; Acc() {} Acc(int v) { n = v; } function operator+(Acc o) -> Acc { return Sum(n + o.n); } }
                class Sum : Acc { int parts = 2; Sum(int v) { n = v; } }
                function f() -> string { Acc x = Acc(1); Acc& h = x; Acc two = Acc(2); x += two; return reflect::type_of(h) + to_string(h.n) + to_string(same_object(h, x)) + to_string(cast<Sum&>(x).parts); }
                string out = f(); LOG = ""; out;
            )", "Sum3true2");
        });

        test("a_reference_declared_narrower_than_its_storage_keeps_its_class", [this]() {
            expect_log(std::string(k_family) + R"(
                [[warn_mode]]
                function f() -> string { Base x = D1(); D1& r = cast<D1&>(x); string out = "";
                    try { var s = D2(); r = s; out = "no"; } catch (e) { out = e; }
                    return out + "|" + reflect::type_of(x); }
                string out = f(); LOG = ""; out;
            )", "Cannot assign D2 to 'r' (declared D1&)|D1");
        });

        test("field_element_map_and_static_stores_copy_assign", [this]() {
            expect_log(R"(
                class Holder { Token t; }
                function f() -> string { Holder o; Token& h = o.t; o.t = Token("n"); LOG = LOG + "|"; return h.name + to_string(same_object(h, o.t)); }
                string out = f(); out + ":" + LOG;
            )", "ntrue:n|n");
            expect_log(R"(
                function f() -> string { array<Token> a; Token p = Token("p"); a.push(p); Token& h = a[0]; a[0] = Token("q"); LOG = LOG + "|"; return h.name + to_string(same_object(h, a[0])); }
                string out = f(); out + ":" + LOG;
            )", "qtrue:q|pq");
            expect_log(R"(
                function f() -> string { map<string, Token> m; m["k"] = Token("m"); LOG = LOG + "/"; Token& h = m["k"]; m["k"] = Token("n"); LOG = LOG + "|"; return h.name + to_string(same_object(h, m["k"])); }
                string out = f(); out + ":" + LOG;
            )", "ntrue:/n|n");
            expect_log(R"(
                class S { static Token st; }
                function f() -> string { Token& h = S::st; S::st = Token("s"); LOG = LOG + "|"; return h.name + to_string(same_object(h, S::st)); }
                string out = f(); out + ":" + LOG;
            )", "strue:s|");
        });

        // A store's own call result that nothing else holds is the slot's object, whatever spells the slot (o.f, this.f, C::s, a
        // setter's parameter, a bare name, an element); a named object is copied, a class field copy-assigns
        test("a_field_store_takes_a_call_result_and_copies_a_named_object", [this]() {
            static constexpr const char* k_copied = R"(
                class C { string n = ""; C(string s) { n = s; } C(const C& o) { n = o.n + "2"; LOG = LOG + "c"; } ~C() { LOG = LOG + n; } }
                function make(string s) -> C { return C(s); }
            )";
            expect_log(std::string(k_copied) + R"(
                class HV { var f = 0; }
                class HD { C f = C("i"); }
                function f() -> void {
                    C k = C("k"); HV w; w.f = k; LOG = LOG + "|";
                    HV v; v.f = make("v"); LOG = LOG + "|";
                    HD d; d.f = make("d"); LOG = LOG + "|";
                    var x = 0; x = make("x"); LOG = LOG + "|";
                    var a = [0]; a[0] = make("a"); LOG = LOG + "|";
                }
                f(); LOG;
            )", "c||d|||axdvk2k");
            expect_log(std::string(k_copied) + R"(
                class HT { var f = 0; function put() -> void { this.f = make("t"); } }
                class HS { static var s = 0; }
                class HP { var f = 0; function _set_f(var v) -> void { f = v; } }
                function f() -> void {
                    HT t; t.put(); LOG = LOG + "|";
                    HS::s = make("s"); LOG = LOG + "|";
                    HP p; p.f = make("p"); LOG = LOG + "|";
                }
                f(); LOG;
            )", "||cp|p2t");
            // an = into a var element or a var map value, replacing one or a fresh entry, as into an untyped array's element
            expect_log(std::string(k_copied) + R"(
                function f() -> void {
                    C k = C("k");
                    array<var> a = [0]; a[0] = make("a"); LOG = LOG + "|";
                    map<string, var> m; m["r"] = 0; m["r"] = make("r"); LOG = LOG + "|";
                    m["f"] = make("f"); LOG = LOG + "|";
                    m["n"] = k; LOG = LOG + "|";
                    var u = [0]; u[0] = make("u"); LOG = LOG + "|";
                }
                f(); LOG;
            )", "|||c||urk2fak");
        });

        test("a_fresh_element_takes_the_temporary_and_a_pushed_one_copies", [this]() {
            expect_log(R"(
                function f() -> void { map<string, Token> m; m["k"] = Token("m"); LOG = LOG + "|"; }
                f(); LOG;
            )", "|m");
            expect_log(R"(
                function f() -> void { array<Token> a; a.push(Token("p")); LOG = LOG + "/"; a[0] = Token("q"); LOG = LOG + "|"; }
                f(); LOG;
            )", "p/q|q");
        });

        test("a_compound_assignment_copy_assigns_the_operator_result", [this]() {
            expect_log(R"(
                class Acc { int n = 0; Acc(int v) { n = v; } ~Acc() { LOG = LOG + to_string(n); } function operator+(Acc o) -> Acc { return Acc(n + o.n); } }
                function f() -> string { Acc x = Acc(1); Acc& h = x; Acc two = Acc(2); x += two; LOG = LOG + "|"; return to_string(h.n) + to_string(same_object(h, x)); }
                string out = f(); out + ":" + LOG;
            )", "3true:23|23");
            // a declared operator+= (and ++, --) is what the compound calls, on the object in place: no temporary, nothing stored
            // back, the expression its result; one that does not take the operand leaves a op= b as a = a op b
            expect_log(R"(
                class Acc {
                    int n = 0;
                    Acc(int v) { n = v; }
                    ~Acc() { LOG = LOG + to_string(n) + ";"; }
                    Acc operator+(Acc o) { LOG = LOG + "+"; return Acc(n + o.n); }
                    Acc& operator+=(int k) { n += k; LOG = LOG + "i"; return this; }
                    Acc& operator-=(int k) { n -= k; LOG = LOG + "d"; return this; }
                    Acc& operator++() { n += 100; LOG = LOG + "p"; return this; }
                    Acc operator++(int) { Acc old = Acc(n); n += 1000; LOG = LOG + "P"; return old; }
                }
                class Box { Acc a = Acc(7); void bump() { a += 1; } }
                function twice(Acc& r) -> void { r += 2; r += 2; }
                function f() -> string {
                    Acc x = Acc(1); Acc& h = x;
                    x += 2; ++x; auto& back = (x -= 1); back += 10; twice(x);
                    auto old = x++; LOG = LOG + "|";
                    array<Acc> xs = [Acc(5)]; xs[0] += 1; Box b; b.bump(); b.a += 1; var v = Acc(3); v += 1; h += 1;
                    Acc two = Acc(2); x += two; LOG = LOG + "|";
                    return `${h.n} ${same_object(h, x)} ${old.n} ${xs[0].n} ${b.a.n} ${v.n}`;
                }
                string out = f(); out + ":" + LOG;
            )", "1119 true 116 6 9 4:ipdiiiP|iiiii+2;1119;|2;4;9;6;116;1119;");
        });

        test("a_var_slot_replaces_its_value", [this]() {
            expect_log(R"(
                function f() -> string { var v = Token("a"); shared_ptr<Token> h = make_shared<Token>(v); v = Token("b"); LOG = LOG + "|"; return h.name + v.name; }
                string out = f(); out + ":" + LOG;
            )", "ab:a|ab");
        });

        // make_shared<T>(value) holds a copy, which dies with the handle, and the value dies with its scope
        test("a_handle_made_from_a_value_leaves_the_value_its_scope", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                function f() -> string { shared_ptr<Token> keep = null; { Token x = Token("a"); shared_ptr<Token> h = make_shared<Token>(x); h.name = "c"; keep = h; LOG = LOG + "|"; } LOG = LOG + "|"; return keep.name; }
                string out = f(); out + ":" + LOG;
            )", "c:|a|c"},
                {R"(
                function f() -> void { Token x = Token("a"); { shared_ptr<Token> h = make_shared<Token>(x); h.name = "c"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "c|a"},
                {R"(
                function f() -> void { shared_ptr<Token> h = make_shared<Token>("t"); LOG = LOG + "|"; }
                f(); LOG;
            )", "|t"},
                {R"(
                function f() -> void { array<shared_ptr<Token>> all; { Token x = Token("a"); all.push(make_shared<Token>(x)); all[0].name = "c"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "a|c"},
                {R"(
                function f() -> void { map<string, shared_ptr<Token>> all; { Token x = Token("a"); all["k"] = make_shared<Token>(x); all["k"].name = "c"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "a|c"},
                {R"(
                function f() -> void { var v = Token("a"); { auto h = dynamic_cast<Token>(v); h.name = "c"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "c|a"},
                {R"(
                function f() -> void { Token x = Token("a"); if (dynamic_cast<Token>(x)) { LOG = LOG + "|"; } LOG = LOG + "|"; }
                f(); LOG;
            )", "||a"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        test("a_hot_reloaded_instance_copy_assigns_with_the_new_layout", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(std::string(k_prelude) + R"(
                Token held = Token("x");
                Token& alias = held;
            )");
            const std::string got = eng->execute(R"(
                class Token { string name = ""; int hp = 7; Token() {} Token(string n) { name = n; } ~Token() { LOG = LOG + name; } }
                LOG = "";
                Token next = Token("y");
                next.hp = 9;
                held = next;
                alias.name + to_string(alias.hp) + to_string(same_object(alias, held)) + ":" + LOG;
            )").as_string();
            check_eq(std::string("y9true:"), got);
        });

        test("a_reclassed_instance_migrates_with_its_new_class", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(std::string(k_prelude) + k_family + R"(
                Base held = Base();
                Base& alias = held;
                held = D2();
            )");
            const std::string got = eng->execute(R"(
                class D2 : Base { int d2 = 3; int extra = 5; D2() {} ~D2() { LOG = LOG + "2"; } }
                LOG = "";
                reflect::type_of(alias) + to_string(cast<D2&>(held).extra) + to_string(same_object(alias, held)) + ":" + LOG;
            )").as_string();
            check_eq(std::string("D25true:"), got);
        });

        test("a_literal_element_copied_before_a_later_call_is_copied_once", [this]() {
            expect_log(R"(
                class Box { Token t; }
                function one() -> int { return 1; }
                function f() -> void {
                    var q = Box(); q.t = Token("q");
                    LOG = LOG + "1";
                    var arr = [q, Token("a")];
                    LOG = LOG + "2";
                    var m = {"k": q, "j": one()};
                    LOG = LOG + "3";
                    arr = [one(), q, one()];
                    LOG = LOG + "4";
                }
                f(); LOG;
            )", "q123aq4qqq");
        });

        test("push_takes_a_temporary_only_where_no_destructor_sees_it", [this]() {
            expect_log(R"(
                class Plain { int v = 0; array<int> xs; }
                class Holder { Token t; Holder(string n) { t = Token(n); } }
                function make(int v) -> Plain { Plain p; p.v = v; return p; }
                function f() -> string {
                    array<Plain> a; Plain p; p.v = 3; a.push(p); p.v = 4; a.push(make(7)); a[1].xs.push(5);
                    var b = []; b.push(make(8)); b[0].v = 9;
                    array<Holder> h; h.push(Holder("h"));
                    LOG = LOG + "|";
                    return to_string(a[0].v) + to_string(p.v) + to_string(a[1].v) + to_string(a[1].xs.size()) + to_string(b[0].v);
                }
                LOG = LOG + f() + LOG; LOG;
            )", "34719hh|h");
        });

        test("long_chains_release_without_native_recursion", [this]() {
            for (const char* drop : {"function f(int n) -> int { shared_ptr<Node> head = build(n); return head.x; } f(N);",
                                     "shared_ptr<Node> head = build(N); head = null;",
                                     "var v = build(N); v = 0;",
                                     "shared_ptr<Holder> t = null; for (int i = 0; i < N; i++) { shared_ptr<Holder> h = new Holder(); h.items = [t, {\"k\": i}]; t = h; } t = null;",
                                     "shared_ptr<Holder> t = null; for (int i = 0; i < N; i++) { shared_ptr<Holder> h = new Holder(); h.items = {\"n\": t}; t = h; } t = null;"}) {
                for (int n : {10000, 100000}) {
                    auto eng = make_engine();
                    jai::stdlib::register_all(eng);
                    eng->execution_budget(0);
                    std::string got;
                    try {
                        got = eng->execute("int N = " + std::to_string(n) + R"(;
                            class Node { int x = 0; shared_ptr<Node> next = null; }
                            class Holder { var items = null; }
                            function build(int n) -> shared_ptr<Node> {
                                shared_ptr<Node> head = null;
                                for (int i = 0; i < n; i++) { shared_ptr<Node> c = new Node(); c.x = i; c.next = head; head = c; }
                                return head;
                            }
                        )" + std::string(drop) + " \"ok\";").as_string();
                    } catch (const std::exception& e) {
                        got = e.what();
                    }
                    check_eq(std::string("ok"), got, std::string(drop) + " n=" + std::to_string(n));
                }
            }
        });

        // An array of class values dies in its map's order as an array<var> does; an ending map orders its entries only where something in
        // them can run a destructor, at whatever depth
        test("a_map_lets_go_of_its_last_key_first_whatever_holds_the_objects", [this]() {
            const std::string program = R"(
                string LOG = "";
                string take() { string s = LOG; LOG = ""; return s; }
                class N { string name; N(const string& n) : name(n) {} ~N() { LOG += name + " "; } };
                class Has { string name; array<N> in; Has(const string& n) : name(n) {} };
                string key(int i) { return `k${(i * 5) % 8}`; }
                void values() { map<string, array<N>> m; for (int i = 0; i < 8; ++i) { array<N> a; a.push(N(key(i) + ".0")); a.push(N(key(i) + ".1")); m[key(i)] = a; } LOG = ""; }
                void cleared() { map<string, array<N>> m; for (int i = 0; i < 8; ++i) { array<N> a; a.push(N(key(i))); m[key(i)] = a; } LOG = ""; m.clear(); LOG += "| "; m["z"] = [N("z")]; m["y"] = [N("y")]; LOG += "| "; }
                void assigned() { map<string, array<N>> m; for (int i = 0; i < 8; ++i) { m[key(i)] = [N(key(i))]; } LOG = ""; m = {"a": [N("a")]}; LOG += "| "; }
                void inside() { map<string, Has> m; for (int i = 0; i < 8; ++i) { Has h = Has(key(i)); h.in.push(N(key(i))); m[key(i)] = h; } LOG = ""; }
                void deep() { var m = {}; for (int i = 0; i < 8; ++i) { m[key(i)] = {"list": [1, [2, {"n": N(key(i))}], "t"], "a": {"b": {"c": i}}, "z": N(key(i) + "z")}; } LOG = ""; }
                void last_only() { var m = {}; for (int i = 0; i < 8; ++i) { m[key(i)] = {"x": {"y": [i, i, i]}}; } m["k3"]["x"]["y"][2] = N("three"); m["k6"]["x"]["w"] = N("six"); m["k1"]["n"] = N("one"); LOG = ""; }
                void refilled() { map<string, var> m; for (int turn = 0; turn < 3; ++turn) { for (int i = 0; i < 8; ++i) { if (turn == 1) { m[key(i)] = {"n": N(key(i))}; } else { m[key(i)] = {"n": i}; } } LOG += `${turn}: `; m.clear(); } }
                void inner_cleared() { map<string, map<string, var>> m; for (int turn = 0; turn < 2; ++turn) { m["in"] = {}; for (int i = 0; i < 4; ++i) { m["in"][key(i)] = turn == 0 ? 1 : 2; } m["in"].clear(); for (int i = 0; i < 4; ++i) { m["in"][key(i)] = N(key(i)); } LOG += "- "; m.clear(); } }
                void shared() { var inner = {"n": N("inner"), "a": N("first")}; map<string, var> m; m["b"] = inner; m["a"] = inner; m["c"] = N("c"); LOG = ""; }
                void functions() { map<string, var> m; for (int i = 0; i < 5; ++i) { N held = N(key(i)); m[key(i)] = {"f": [held]() { return held.name; }}; } LOG = ""; }
                void nested(int depth) { var m = N("bottom"); for (int i = 0; i < depth; ++i) { m = {"in": m, "n": N(`${i}`), "z": i}; } LOG = ""; }
                void quiet() { var m = {}; for (int i = 0; i < 8; ++i) { m[key(i)] = {"a": {"b": {"c": [1, 2, {"d": 3}]}}, "p": 2.5, "s": "text"}; } LOG = ""; }
                void writer() { map<string, var> m; for (int i = 0; i < 4; ++i) { m[key(i)] = {"q": [1, 2]}; } m["w"] = W(m); LOG = ""; }
                class W { map<string, var> other; W(const map<string, var>& m) : other(m) {} ~W() { other["k0"]["q"].push(N("late")); LOG += `w${other.size()} `; } };
                void erased() { map<string, array<N>> m; for (int i = 0; i < 4; ++i) { m[key(i)] = [N(key(i)), N(key(i) + "'")]; } LOG = ""; m.erase("k5"); LOG += "| "; }
                void walked() { map<int, array<N>> m; for (int i = 0; i < 6; ++i) { m[(i * 5) % 6] = [N(`${(i * 5) % 6}`)]; } LOG = ""; for (auto& [k, v] : m) { if (k == 2) { break; } } LOG += "| "; }
            )";
            for (const auto& [call, expected] : std::initializer_list<std::pair<std::string, std::string>>{
                {"values()", "k7.1 k7.0 k6.1 k6.0 k5.1 k5.0 k4.1 k4.0 k3.1 k3.0 k2.1 k2.0 k1.1 k1.0 k0.1 k0.0 "},
                {"cleared()", "k7 k6 k5 k4 k3 k2 k1 k0 | | z y "},
                {"assigned()", "k7 k6 k5 k4 k3 k2 k1 k0 | a "},
                {"inside()", "k7 k6 k5 k4 k3 k2 k1 k0 "},
                {"deep()", "k7z k7 k6z k6 k5z k5 k4z k4 k3z k3 k2z k2 k1z k1 k0z k0 "},
                {"last_only()", "six three one "},
                {"refilled()", "0: 1: k7 k6 k5 k4 k3 k2 k1 k0 2: "},
                {"inner_cleared()", "- k7 k5 k2 k0 - k7 k5 k2 k0 "},
                {"shared()", "c inner first inner first inner first "},
                {"functions()", "k7 k5 k4 k2 k0 "},
                {"nested(3)", "2 1 0 bottom "},
                {"nested(12)", "11 10 9 8 7 6 5 4 3 2 1 0 bottom "},
                {"quiet()", ""},
                {"writer()", "late w4 late "},
                {"erased()", "k5' k5 | k7' k7 k2' k2 k0' k0 "},
                {"walked()", "| 5 4 3 2 1 0 "},
            }) {
                expect_outcome({program + call + "; LOG;"}, expected);
            }
        });

        test("nested_containers_release_without_native_recursion", [this]() {
            auto eng = make_engine();
            jai::script_value nested = jai::script_value::make_array(nullptr, eng.get());
            for (int i = 0; i < 1000000; ++i) {
                jai::script_value outer = jai::script_value::make_array(nullptr, eng.get());
                outer.get_array_storage()->values().push_back(jai::script_value(static_cast<jai::script_int>(i), eng.get()));
                outer.get_array_storage()->values().push_back(std::move(nested));
                nested = std::move(outer);
            }
            nested = jai::script_value(std::monostate{}, eng.get());
            jai::script_value maps = jai::script_value::make_map(nullptr, nullptr, eng.get());
            for (int i = 0; i < 1000000; ++i) {
                jai::script_value outer = jai::script_value::make_map(nullptr, nullptr, eng.get());
                outer.get_map_storage()->insert_or_assign(jai::script_value("next", eng.get()), std::move(maps));
                maps = std::move(outer);
            }
            maps = jai::script_value(std::monostate{}, eng.get());
            check(true);
        });

        test("a_long_chain_at_teardown_releases_without_native_recursion", [this]() {
            for (const char* program : {"shared_ptr<Node> head = build(100000);",
                                        "class Holder { static shared_ptr<Node> head = null; } Holder::head = build(100000);",
                                        "class Holder { static var bag = null; } Holder::bag = [build(50000), {\"k\": build(50000)}];",
                                        "class Tail { ~Tail() {} } shared_ptr<Node> head = build(100000); Tail t;"}) {
                auto eng = make_engine();
                eng->execution_budget(0);
                eng->execute(std::string(R"(
                    class Node { int x = 0; shared_ptr<Node> next = null; }
                    function build(int n) -> shared_ptr<Node> {
                        shared_ptr<Node> head = null;
                        for (int i = 0; i < n; i++) { shared_ptr<Node> c = new Node(); c.x = i; c.next = head; head = c; }
                        return head;
                    }
                )") + program);
                eng.reset();
                check(true);
            }
        });

        // A destructor class's instance shares one allocation with its control block: a weak handle held past its death
        // keeps that memory, reads expired, and a death the release stack defers still runs its body over live fields
        test("weak_handles_outlive_a_destructor_class_death_at_every_limit", [this]() {
            const std::string program = R"(
                class P { int id = 0; array<int> xs = [1, 2, 3]; shared_ptr<P> next = null; ~P() { LOG = LOG + "d" + to_string(id) + ":" + to_string(xs.size()); } }
                array<weak_ptr<P>> KEEP = [];
                function run() -> void {
                    shared_ptr<P> head = null;
                    for (int i = 0; i < 6; i++) { shared_ptr<P> n = new P(); n.id = i; n.next = head; head = n; weak_ptr<P> w = n; KEEP.push(w); }
                    head = null;
                }
                run();
                int alive = 0;
                for (auto& w : KEEP) { if (!w.expired()) { alive = alive + 1; } }
                LOG + "|" + to_string(alive);
            )";
            for (uint32_t limit : {1000000u, 0u, 1u, 3u}) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                detail::engine_access::release_recursion_limit(*eng, limit);
                check_eq(std::string("d5:3d4:3d3:3d2:3d1:3d0:3|0"), eng->execute("string LOG = \"\";" + program).as_string(),
                         "limit " + std::to_string(limit));
            }
        });

        // The release stack keeps C++ order exactly: every limit, the stack always (0) to never in practice, logs alike
        // call sites remember the callee they last validated (inline guards, the call-site cache, a worker's memo); none of those
        // keeps a closure alive: a capturing closure called at a site dies when its variable lets go, and a self-referencing
        // closure's cell cycle is released when its frame exits, at the same points as with no cache
        test("a_closure_a_call_site_validated_dies_on_time", [this]() {
            expect_log(R"(
                var f = [t = Token("c")](int x) -> int { return x + 1; };
                int s = 0;
                for (int i = 0; i < 3; ++i) { s += f(i); }
                LOG = LOG + "a";
                f = [](int x) -> int { return x; };
                LOG = LOG + "|";
                for (int i = 0; i < 3; ++i) { s += f(i); }
                function mk() -> int {
                    Token keep = Token("k");
                    var g;
                    g = [&](int n) -> int { if (n == 0) { return 0; } return g(n - 1) + 1; };
                    int r = 0;
                    for (int i = 0; i < 3; ++i) { r += g(2); }
                    return r;
                }
                int r = mk();
                LOG = LOG + "|" + to_string(r) + "|" + to_string(s);
                LOG
            )", "ac|k|6|9");
        });

        test("the_release_stack_keeps_destruction_order", [this]() {
            const std::string shapes = R"(
                class Tag { string n = ""; Tag() {} Tag(string s) { n = s; } ~Tag() { LOG = LOG + n; } }
                class Base { string id = ""; ~Base() { LOG = LOG + "b" + id; } }
                class Link : Base { Tag first; shared_ptr<Link> next = null; Tag last; ~Link() { LOG = LOG + "<" + id; } }
                class Plain { Tag t; shared_ptr<Link> link = null; var bag = null; }
                class Dropper { shared_ptr<Dropper> other = null; string id = ""; ~Dropper() { LOG = LOG + "d" + id; other = null; LOG = LOG + "/" + id; } }
                function chain(int n) -> shared_ptr<Link> {
                    shared_ptr<Link> head = null;
                    for (int i = 0; i < n; i++) {
                        shared_ptr<Link> c = new Link();
                        c.id = to_string(i); c.first = Tag("f" + to_string(i)); c.last = Tag("l" + to_string(i)); c.next = head; head = c;
                    }
                    return head;
                }
                function run() -> void {
                    { shared_ptr<Link> h = chain(12); }
                    LOG = LOG + "|";
                    { var p = Plain(); p.t = Tag("pt"); p.link = chain(3); p.bag = [Tag("x"), chain(2), {"k": chain(2), "j": Tag("y")}, [[Tag("z")]]]; }
                    LOG = LOG + "|";
                    { var arr = []; for (int i = 0; i < 6; i++) { var q = Plain(); q.t = Tag("q" + to_string(i)); q.bag = arr; arr = [q, Tag("a" + to_string(i))]; } }
                    LOG = LOG + "|";
                    { shared_ptr<Dropper> d = null; for (int i = 0; i < 5; i++) { shared_ptr<Dropper> e = new Dropper(); e.id = to_string(i); e.other = d; d = e; } }
                }
                run(); LOG;
            )";
            std::string oracle;
            for (uint32_t limit : {1000000u, 0u, 1u, 2u, 5u}) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                detail::engine_access::release_recursion_limit(*eng, limit);
                std::string got;
                try {
                    got = eng->execute("string LOG = \"\";" + shapes).as_string();
                } catch (const std::exception& e) {
                    got = std::string("threw: ") + e.what();
                }
                if (oracle.empty()) {
                    oracle = got;
                    check(oracle.find("threw") == std::string::npos && oracle.size() > 100, oracle);
                } else {
                    check_eq(oracle, got, "limit " + std::to_string(limit));
                }
            }
        });

        // A chain of coroutines, each held by the frame, the arguments or the result of the next: what a frame holds twice, what its closures
        // share and what a destructor asks or resumes is as it was without the stack
        test("the_release_stack_keeps_a_coroutine_chains_order", [this]() {
            const std::string classes = R"(
                class Tag { string n = ""; Tag() {} Tag(string s) { n = s; } ~Tag() { LOG = LOG + n + " "; } }
                class Leaf { int v = 1; }
                shared_ptr<Leaf> LEAF = make_shared<Leaf>();
                class Count { shared_ptr<Leaf> held = LEAF; ~Count() { LOG = LOG + to_string(LEAF.use_count()) + " "; } }
                class Owner { string n; var held; array<var> all; Owner(string s, var x) : n(s), held(x) {} ~Owner() { LOG = LOG + "~" + n + " "; } }
                coroutine int numbers() { Tag t("numbers"); yield 1; yield 2; yield 3; yield 4; yield 5; yield 6; yield 7; yield 8; yield 9; }
                var NUMBERS;
                class Resumer { ~Resumer() { LOG = LOG + to_string(NUMBERS.next()) + " "; } }
            )";
            const std::vector<std::string> bodies {
                "Tag a(`a${i}`); { Tag b(`b${i}`); yield 1; Tag never(\"never\"); }",
                "Tag a(`a${i}`); Count c; Owner o(`o${i}`, prev); shared_ptr<Leaf> leaf = LEAF; Count d; o.all.push(prev); o.all.push(Tag(`x${i}`)); yield 1;",
                "Tag a(`a${i}`); if (i == 0) { yield 1; yield 2; } else { for (int v : prev) { Tag b(`b${i}`); Count c; yield v; } }",
                "Tag a(`a${i}`); for (var x : [Tag(`x${i}`), prev, Tag(`y${i}`)]) { Tag b(`b${i}`); yield 1; }",
                "Tag a(`a${i}`); if (i % 3 == 1) { return 1; } if (i % 3 == 2) { throw Owner(`t${i}`, prev); } yield 1;",
                "Tag a(`a${i}`); try { throw Owner(`t${i}`, prev); } catch (var e) { Tag c(`c${i}`); yield 1; }",
                "Tag a(`a${i}`); function f; f = [&](int k) { return k == 0 ? a.n.size() : f(k - 1); }; function g = [&]() { return f(2); }; Tag b(`b${i}`); yield g();",
                "Tag a(`a${i}`); Resumer r; auto p = prev; Resumer s; yield 1;",
            };
            for (const std::string& body : bodies) {
                std::string oracle;
                for (uint32_t limit : {1000000u, 0u, 1u, 2u, 5u}) {
                    auto eng = make_engine();
                    jai::stdlib::register_all(eng);
                    detail::engine_access::release_recursion_limit(*eng, limit);
                    const std::string got = eng->execute("string LOG = \"\";" + classes + "coroutine int link(int i, var prev, Tag t) { " + body + R"( }
                        void run(bool begun) {
                            var last;
                            for (int i = 0; i < 8; ++i) {
                                auto c = link(i, last, Tag(`t${i}`));
                                if (begun || i % 2 == 0) { try { c.next(); } catch (var e) { } }
                                last = c;
                            }
                            LOG = LOG + "| ";
                        }
                        NUMBERS = numbers();
                        NUMBERS.next();
                        run(true);
                        LOG = LOG + "| ";
                        run(false);
                        LOG = LOG + "| " + to_string(LEAF.use_count());
                        LOG;)").as_string();
                    if (oracle.empty()) {
                        oracle = got;
                        check(oracle.size() > 100 && oracle.ends_with("| 1") && oracle.find("never") == std::string::npos, body + ": " + oracle);
                    } else {
                        check_eq(oracle, got, "limit " + std::to_string(limit) + ": " + body);
                    }
                }
            }
        });

        // A field ends before the ones declared ahead of it, a handle others share among them: the destructor of a field ahead of it
        // counts one owner less, however deep in a chain it runs
        test("a_shared_handle_is_let_go_before_the_fields_ahead_of_it_end", [this]() {
            const std::string program = R"(
                class Leaf { int v = 1; }
                shared_ptr<Leaf> LEAF = new Leaf();
                class Probe { ~Probe() { LOG = LOG + to_string(LEAF.use_count()) + " "; } }
                class After { Probe p; shared_ptr<Leaf> s = LEAF; int n = 1; }
                class Ahead { int n = 1; shared_ptr<Leaf> s = LEAF; Probe p; }
                class Link { Probe p; shared_ptr<Leaf> s = LEAF; string n = "n"; shared_ptr<Link> next = null; }
                function chain(int n) -> shared_ptr<Link> {
                    shared_ptr<Link> head = null;
                    for (int i = 0; i < n; i++) { shared_ptr<Link> c = new Link(); c.next = head; head = c; }
                    return head;
                }
                function run() -> void {
                    { After a; }
                    { Ahead b; }
                    { shared_ptr<Link> h = chain(8); }
                }
                run(); LOG;
            )";
            for (uint32_t limit : {1000000u, 0u, 1u, 2u, 5u}) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                detail::engine_access::release_recursion_limit(*eng, limit);
                check_eq(std::string("1 2 8 7 6 5 4 3 2 1 "), eng->execute("string LOG = \"\";" + program).as_string(), "limit " + std::to_string(limit));
            }
        });

        // C++ [class.base.init]: every base constructs in declaration order (each with its own bases first), then the members, then
        // the body; destruction runs the reverse
        test("every_base_constructs_in_declaration_order_and_dies_in_reverse", [this]() {
            const std::string family = R"(
                class A { int a = 1; A() { LOG = LOG + "A"; } ~A() { LOG = LOG + "~A"; } }
                class P { int p = 2; P() { LOG = LOG + "P"; } ~P() { LOG = LOG + "~P"; } }
                class B : A { int b = 3; B() { LOG = LOG + "B"; } ~B() { LOG = LOG + "~B"; } }
                class C { int c = 4; C() { LOG = LOG + "C"; } ~C() { LOG = LOG + "~C"; } }
                class Q : P, C { int q = 5; Q() { LOG = LOG + "Q"; } ~Q() { LOG = LOG + "~Q"; } }
                class D : B, Q { Token t = Token("t"); D() { LOG = LOG + "D"; } ~D() { LOG = LOG + "~D"; } }
                class E : B, Q { }
                class F : A, C { int f = a + c; }
            )";
            expect_log(family + "function f() -> void { D d; LOG = LOG + \"|\"; } f(); LOG;", "ABPCQD|~Dt~Q~C~P~B~A");
            expect_log(family + "function f() -> void { E e; LOG = LOG + \"|\"; } f(); LOG;", "ABPCQ|~Q~C~P~B~A");
            expect_log(family + "function f() -> void { F o; LOG = LOG + to_string(o.f) + \"|\"; } f(); LOG;", "AC5|~C~A");
        });

        // C++ [class.base.init]: an initializer list names any base, in any order; the bases still construct in declaration order, an
        // unnamed one default-constructed, and super(...) is the first
        test("an_initializer_list_names_each_base", [this]() {
            const std::string family = R"JAI(
                class A { int a = 0; A(int v) { a = v; LOG = LOG + "A" + to_string(v); } }
                class C { int c = 0; C() { c = -1; LOG = LOG + "C()"; } C(int v) { c = v; LOG = LOG + "C" + to_string(v); } }
                class D : A, C { D() : C(2), A(1) { LOG = LOG + "D"; } }
                class E : A, C { E() : super(3) { LOG = LOG + "E"; } }
                class F : A, C { F(int x) : A(x), C(x * 10) { LOG = LOG + to_string(a + c); } }
            )JAI";
            expect_log(family + "D d; LOG;", "A1C2D");
            expect_log(family + "E e; LOG;", "A3C()E");
            expect_log(family + "F f = F(4); LOG;", "A4C4044");
        });

        test("an_initializer_list_names_only_bases_once_and_every_base_without_a_default", [this]() {
            const std::string prelude = "class A { A() {} A(int v) {} } class C { C() {} } class N { N(int v) {} } ";
            const std::vector<std::pair<std::string, std::string>> cases = {
                {"class H : C, N { H() {} } H h;", "Class 'H' must construct base 'N': it has no default constructor"},
                {"class H : C, N { } H h;", "Class 'H' must construct base 'N': it has no default constructor"},
                {"class K : A { K() : C() {} }", "Class 'K' has no base or field 'C' to initialize"},
                {"class L : A { L() : super(1), A(2) {} }", "Class 'L' constructs base 'A' twice"},
                {"class M : A, C { M() : C(), C() {} }", "Class 'M' constructs base 'C' twice"},
            };
            for (const auto& [program, text] : cases) {
                for (bool warn_region : {false, true}) {
                    auto eng = make_engine();
                    std::string got;
                    try {
                        eng->execute((warn_region ? "[[warn_mode]]; " : "") + prelude + program);
                    } catch (const std::exception& e) {
                        got = e.what();
                    }
                    check_true(got.find(text) != std::string::npos, (warn_region ? "a warn region: " : "strict: ") + program + " -> " + got);
                }
            }
        });

        test("a_throw_in_a_later_base_destroys_the_bases_before_it", [this]() {
            const std::string family = R"(
                class A { A() { LOG = LOG + "A"; } ~A() { LOG = LOG + "~A"; } }
                class Late { Late() { throw "boom"; } ~Late() { LOG = LOG + "~Late"; } }
                class C { C() { LOG = LOG + "C"; } ~C() { LOG = LOG + "~C"; } }
                class D : A, Late { D() { LOG = LOG + "D"; } ~D() { LOG = LOG + "~D"; } }
                class G : A, C { G() { throw "body"; } ~G() { LOG = LOG + "~G"; } }
            )";
            expect_log(family + "try { D d; } catch (e) { LOG = LOG + \"|\" + e; } LOG;", "A~A|boom");
            expect_log(family + "try { G g; } catch (e) { LOG = LOG + \"|\" + e; } LOG;", "AC~C~A|body");
        });

        test("an_override_of_a_later_base_s_method_is_an_override", [this]() {
            auto eng = make_engine();
            std::string got;
            try {
                got = eng->execute(R"(
                    class A { int a = 0; }
                    class C { string who() { return "c"; } string only() { return "o"; } }
                    class D : A, C { string who() override { return "d"; } }
                    D d; d.who() + d.only();
                )").as_string();
            } catch (const std::exception& e) {
                got = std::string("threw: ") + e.what();
            }
            check_eq(std::string("do"), got);
        });

        test("a_diamond_is_refused_at_load_and_at_declaration", [this]() {
            const std::string diamond = "class A { int a = 0; } class B : A { } class C : A { } class D : B, C { }";
            const std::string text = "Class 'D' inherits 'A' through both 'B' and 'C' (diamond inheritance is not supported)";
            for (bool warn_region : {false, true}) {
                auto eng = make_engine();
                std::string got;
                try {
                    eng->execute(warn_region ? "[[warn_mode]]; " + diamond : diamond);
                } catch (const std::exception& e) {
                    got = e.what();
                }
                check_true(got.find(text) != std::string::npos, (warn_region ? "a warn region: " : "strict: ") + got);
            }
            auto eng = make_engine();
            std::string direct;
            try {
                eng->execute("[[warn_mode]]; class A { int a = 0; } class B : A { } class D : A, B { }");
            } catch (const std::exception& e) {
                direct = e.what();
            }
            check_true(direct.find("Class 'D' inherits 'A' through both 'A' and 'B' (diamond inheritance is not supported)") != std::string::npos, direct);
        });

        test("a_reload_replaces_and_adds_destructors_and_copy_constructors", [this]() {
            for (int variant = 0; variant < 2; ++variant) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                if (variant == 1) {
                    eng->type_proofs(false);
                }
                std::string got;
                try {
                    eng->execute(R"(
                        string LOG = "";
                        class A { int a = 1; ~A() { LOG = LOG + "old"; } }
                        class B : A { int b = 2; }
                        class C { int c = 3; }
                    )");
                    eng->execute(R"(class A { int a = 1; ~A() { LOG = LOG + "new"; } })");
                    eng->execute(R"(class C { int c = 3; ~C() { LOG = LOG + "c"; } })");
                    got = eng->execute("function f() -> void { B b; A a; C c; } f(); LOG;").as_string();
                    // a copy constructor a reload adds runs at the next copy, and one it removes no longer does
                    eng->execute(R"(LOG = ""; class K { string n = "k"; K() {} K(const K& o) { n = o.n + "'"; LOG = LOG + "copy"; } })");
                    got += "|" + eng->execute("function g() -> string { K a; K b = a; return b.n; } g() + LOG;").as_string();
                    eng->execute(R"(LOG = ""; class K { string n = "k"; K() {} })");
                    got += "|" + eng->execute("g() + LOG;").as_string();
                } catch (const std::exception& e) {
                    got = std::string("threw: ") + e.what();
                }
                check_eq(std::string("cnewnew|k'copy|k"), got, variant == 0 ? "default engine" : "proofs off");
            }
            // a callee another unit redefines to return an instance: the compiled caller's condition temporary still dies before the body
            for (int variant = 0; variant < 2; ++variant) {
                auto eng = make_engine();
                if (variant == 1) { eng->type_proofs(false); }
                std::string got;
                try {
                    eng->execute(R"(
                        string LOG = "";
                        class T { string n; T(string a) { n = a; } ~T() { LOG = LOG + "-" + n; } bool to_bool() { return true; } }
                        int mk() { return 1; }
                        void h() { if (mk()) { LOG = LOG + "in"; } LOG = LOG + "|"; }
                        h();
                    )");
                    eng->execute(R"(T mk() { return T("x"); })");
                    got = eng->execute("h(); LOG;").as_string();
                } catch (const std::exception& e) {
                    got = std::string("threw: ") + e.what();
                }
                check_eq(std::string("in|-xin|"), got, variant == 0 ? "a reloaded callee, default engine" : "a reloaded callee, proofs off");
            }
        });

        // C++ destroys a local inside the function that declares it, so the frames of an error its destructor raises run through it
        test("a_destructor_error_at_a_scope_exit_traces_through_the_function", [this]() {
            const std::string program =
                "class Bad { ~Bad() { throw \"teardown\"; } }\n"
                "function g() -> void {\n"
                "    Bad b;\n"
                "}\n"
                "g();\n";
            std::string got;
            std::string reported;
            auto thrower = make_engine();
            try {
                thrower->execute(program);
            } catch (const std::exception& e) {
                got = e.what();
            }
            check_true(got.find("teardown") != std::string::npos, got);
            check_eq(std::string("at ~Bad (<script>:1);at g (<script>:3);at <script> (<script>:5);"), trace_frames(thrower->format_stack_trace()));

            auto eng = make_engine();
            eng->set_script_error_handler([&reported](const std::string& message) { if (reported.empty()) { reported = message; } });
            try {
                eng->execute("[[warn_mode]]; class Worse { ~Worse() { nowhere(); } }\nfunction h() -> void {\n    Worse w;\n}\nh();\n");
            } catch (const std::exception& e) {
                reported = e.what();
            }
            check_true(reported.find("nowhere") != std::string::npos, reported);
            check_eq(std::string("at ~Worse (<script>:1);at h (<script>:3);at <script> (<script>:5);"), trace_frames(reported));
        });

        // What a call was made on belongs to the caller's expression: where the call ends its last hold, no frame of the callee is in the trace
        test("a_receivers_or_a_functions_destructor_traces_from_the_caller", [this]() {
            const std::string classes =
                "bool armed = false; class C { int v = 1; ~C() { if (armed) { throw \"teardown\"; } } int operator+(int o) { return v + o; } "
                "bool operator<(int o) { return v < o; } int operator()(int o) { return v + o; } int m(int o) { g = null; return v + o; } } "
                "shared_ptr<C> g = null; C mc() { return C(); } var f = null; "
                "var mk() { auto c = make_shared<C>(); return [c](int o) { f = null; return o; }; } "
                "class D : C { int operator-(int o) { string s = `${o} and more than a short string`; return s.size() + v; } } D md() { return D(); } int via() { return mc() + 3; }\n";
            struct row { const char* held; const char* use; const char* between = ""; };
            const row uses[] = {
                {"", "mc() + 3"}, {"", "mc() < 2 ? 1 : 0"}, {"", "mc()(1)"}, {"", "mc().m(1)"}, {"g = make_shared<C>();", "g->m(1)"},
                {"g = make_shared<C>();", "g.m(1)"}, {"", "mk()(1)"}, {"f = mk();", "f(1)"}, {"", "md() - 3"}, {"", "via()", "at via (<script>:1);"}};
            for (const auto& [held, use, between] : uses) {
                auto eng = make_engine();
                try {
                    eng->execute(classes + "int go(int i) {\n    " + held + "\n    armed = i == 5;\n    int r = " + use +
                                 ";\n    armed = false;\n    return r;\n}\nfor (int i = 0; i < 6; ++i) { go(i); }\n");
                } catch (const std::exception&) {}
                check_eq(std::string("at ~C (<script>:1);") + between + "at go (<script>:5);at <script> (<script>:9);", trace_frames(eng->format_stack_trace()), use);
            }
        });

        // A member initializer's own error leaves the constructor as raised, at every level: what a catch receives is what was thrown
        test("an_initializer_error_propagates_as_raised_at_every_level", [this]() {
            auto run = [this](const std::string& program) {
                std::string got;
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                try {
                    got = eng->execute("[[warn_mode]]; " + program).as_string();
                } catch (const std::exception& e) {
                    got = std::string("threw: ") + e.what();
                }
                return got;
            };
            const std::string catcher = " string r = \"none\"; try { B b; } catch (e) { r = to_string(e); } r;";
            check_eq(std::string("Undefined variable 'zz'"), run("class B { int z = zz; }" + catcher), "the class's own field");
            check_eq(std::string("Undefined variable 'zz'"), run("class A { int s = zz; A() {} } class B : A { B() {} }" + catcher), "a base's field");
            check_eq(std::string("Undefined variable 'zz'"), run("class A { int s = zz; } class B : A { }" + catcher), "a constructor-less base's field");
            check_eq(std::string("Undefined variable 'zz'"), run("class A { A(int v) {} } class B : A { B() : super(zz) {} }" + catcher), "a super() argument");
            check_eq(std::string("42"), run("int boom() { throw 42; } class A { int s = boom(); A() {} } class B : A { B() {} }" + catcher),
                     "a thrown value arrives intact");
            check_eq(std::string("Undefined variable 'zz'|1"),
                     run("string LOG = \"\"; class A { int a = 1; A() {} ~A() { LOG = LOG + to_string(a); } } class B : A { int s = zz; B() {} }"
                         " string r = \"none\"; try { B b; } catch (e) { r = to_string(e); } r + \"|\" + LOG;"),
                     "the constructed base is destroyed");
        });

        // A value a statement reads or computes on the way to its consumer is held by nothing once the consumer has it: a member
        // read is the member itself (C++ copies it straight into the declaration), and a temporary dies with the operation that
        // consumes it, so the object dies when its last named owner lets go
        test("a_value_read_on_the_way_to_its_consumer_is_held_by_nothing_after_it", [this]() {
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                class Box { shared_ptr<Token> t = null; var d = null; int v = 0; Token tv = Token("v"); }
                function f() -> void {
                    shared_ptr<Box> b = new Box();
                    b.t = new Token("a"); shared_ptr<Token> x = b.t; x = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.t = new Token("b"); var y = b.t; y = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.t = new Token("c"); auto z = b.t; z = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.d = new Token("d"); var w = b.d; w = null; LOG = LOG + "<"; b.d = null; LOG = LOG + ">";
                    { Token copy = b.tv; copy.name = "e"; }
                    LOG = LOG + "|";
                    int k = b.v + 1;
                }
                f(); LOG;
            )", "<a><b><c><d>e|v"},
                {R"(
                class Box { shared_ptr<Token> t = null; }
                function f() -> void {
                    shared_ptr<Box> b = new Box(); shared_ptr<Box> c = new Box();
                    b.t = new Token("a"); bool z = b.t == null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.t = new Token("b"); if (b.t) { LOG = LOG + "?"; } LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.t = new Token("c"); if (b.t != null) { LOG = LOG + "?"; } LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    shared_ptr<Token> x = null;
                    b.t = new Token("d"); x = b.t; x = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    b.t = new Token("e"); c.t = b.t; c.t = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                }
                f(); LOG;
            )", "<a>?<b>?<c><d><e>"},
                {R"(
                class Box { shared_ptr<Token> t = null; }
                function clear(shared_ptr<Box> b) -> bool { b.t = null; LOG = LOG + "!"; return true; }
                function f() -> void {
                    shared_ptr<Box> b = new Box();
                    b.t = new Token("a"); bool z = b.t == null || clear(b); LOG = LOG + "|";
                    b.t = new Token("b"); if (b.t != null && clear(b)) { LOG = LOG + "?"; } LOG = LOG + "|";
                    b.t = new Token("c"); bool y = b.t != null && clear(b) && b.t == null; LOG = LOG + "|";
                }
                f(); LOG;
            )", "a!|b!?|c!|"},
                {R"(
                class Box { shared_ptr<Token> t = null; }
                class Holder {
                    shared_ptr<Box> bx = null;
                    function run() -> void {
                        bx = new Box(); shared_ptr<Box> other = new Box();
                        bx.t = new Token("a"); shared_ptr<Token> x = bx.t; x = null; LOG = LOG + "<"; bx.t = null; LOG = LOG + ">";
                        bx.t = new Token("b"); other.t = bx.t; other.t = null; LOG = LOG + "<"; bx.t = null; LOG = LOG + ">";
                        bx.t = new Token("c"); bool z = bx.t == null; LOG = LOG + "<"; bx.t = null; LOG = LOG + ">";
                    }
                }
                function f() -> void { Holder h = Holder(); h.run(); }
                f(); LOG;
            )", "<a><b><c>"},
                {R"(
                class Box { shared_ptr<Token> t = null; int v = 0; }
                function f() -> void {
                    array<shared_ptr<Box>> arr = [new Box(), new Box()];
                    arr[0].t = new Token("p"); arr[1].t = new Token("q");
                    for (int i = 0; i < 2; i++) { bool z = arr[i].t == null; arr[i].t = null; LOG = LOG + "."; }
                    LOG = LOG + "|";
                    array<shared_ptr<Token>> toks = [new Token("r")];
                    shared_ptr<Token> x = toks[0]; x = null; LOG = LOG + "<"; toks[0] = null; LOG = LOG + ">";
                    for (int i = 0; i < 2; i++) { arr[i].t = new Token("s" + to_string(i)); shared_ptr<Token> y = arr[i].t; y = null; arr[i].t = null; LOG = LOG + "."; }
                    LOG = LOG + "|";
                }
                f(); LOG;
            )", "p.q.|<r>s0.s1.|"},
                {R"(
                class V { int x = 0; string tag = ""; V() {} V(int a, string t) { x = a; tag = t; } ~V() { LOG = LOG + tag; } V operator+(V o) { return V(x + o.x, tag + o.tag); } }
                class W { string tag = ""; W(string t) { tag = t; } ~W() { LOG = LOG + tag; } W operator+(const W& o) { return W(tag + o.tag); } }
                function mk(string n) -> shared_ptr<Token> { return new Token(n); }
                function f() -> void {
                    bool z = mk("a") == null; LOG = LOG + "|";
                    for (int i = 0; i < 2; i++) { if (mk("L" + to_string(i)) != null) { LOG = LOG + "."; } LOG = LOG + ","; }
                    LOG = LOG + "|";
                    V a = V(1, "x"); V b = V(2, "y"); V c = V(3, "z");
                    V d = a + b + c; LOG = LOG + "|";
                    W e = W("p") + W("q"); LOG = LOG + "|";
                }
                f(); LOG;
            )", "a|L0.,L1.,|yzxy|qp|pqxyzzyx"},
                {R"(
                class Box { shared_ptr<Token> t = null; }
                function f() -> void {
                    shared_ptr<Box> b = new Box();
                    for (int i = 0; i < 3; i++) {
                        b.t = new Token(to_string(i)); shared_ptr<Token> x = b.t; x = null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">";
                    }
                    int n = 0;
                    while (n < 2) { b.t = new Token("w" + to_string(n)); if (b.t != null) { n++; } b.t = null; LOG = LOG + "."; }
                    LOG = LOG + "|";
                }
                f(); LOG;
            )", "<0><1><2>w0.w1.|"},
            };
            check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
        });

        test("with_no_destructor_class_every_local_temporary_and_parameter_dies_on_time", [this]() {
            // weak_ptr and use_count observe what a destructor would: block locals (a lambda's too), the value a declaration, compare,
            // condition, argument, arm, case, call or element read consumes, a switch subject a continue leaves, a callee's parameters
            expect_outcome({std::string(k_observed) + R"(
                function clear_check(shared_ptr<Box> b, weak_ptr<P> w) -> bool { b.t = null; note("in:" + to_string(w.expired())); return true; }
                function mk(weak_ptr<P>& w) -> shared_ptr<P> { shared_ptr<P> p = new P(); w = p; return p; }
                function take(bool a, bool b) -> void { }
                function pick(shared_ptr<Box> b) -> shared_ptr<P> { return b.t; }
                function g(shared_ptr<P> p) -> int { return p.v + 1; }
                function h(shared_ptr<P> p) -> int { shared_ptr<P> q = p; return q.v; }
                function locals() -> void {
                    weak_ptr<P> w = null;
                    { shared_ptr<P> s = new P(); w = s; } note("block:" + to_string(w.expired()));
                    for (int i = 0; i < 2; i++) { shared_ptr<P> s = new P(); w = s; } note("loop:" + to_string(w.expired()));
                    { var s = new P(); w = s; } note("var:" + to_string(w.expired()));
                    { shared_ptr<P> s = new P(); w = s; auto f = [s]() { return s.v; }; s = null; note("held:" + to_string(w.expired())); }
                    note("lambda:" + to_string(w.expired()));
                }
                function reads() -> void {
                    shared_ptr<Box> b = new Box();
                    b.t = new P(); weak_ptr<P> w = b.t;
                    shared_ptr<P> x = b.t; x = null; b.t = null; note("decl:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; bool z = b.t == null; b.t = null; note("cmp:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; if (b.t != null) { } b.t = null; note("cond:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; bool y = b.t == null || clear_check(b, w); note("full:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; take(b.t == null, clear_check(b, w)); note("args:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; shared_ptr<P> c = true ? b.t : null; c = null; b.t = null; note("arm:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; switch (b.t.v) { case 3: b.t = null; note("case:" + to_string(w.expired())); break; default: break; }
                    b.t = new P(); [[warn_mode]] z = b.t == null; note("count:" + to_string(b.t.use_count()));
                    b.u = new P(); w = b.u; var q = b.u; q = null; b.u = null; note("untyped:" + to_string(w.expired()));
                    weak_ptr<P> made = null;
                    bool m = mk(made) == null; note("call:" + to_string(made.expired()));
                    if (mk(made) != null) { note("body:" + to_string(made.expired())); }
                    array<shared_ptr<P>> a = [new P()]; w = a[0];
                    x = a[0]; x = null; a[0] = null; note("elem:" + to_string(w.expired()));
                    a[0] = new P(); w = a[0];
                    for (int i = 0; i < 1; i++) { bool e = a[i] == null; a[i] = null; } note("eloop:" + to_string(w.expired()));
                    for (int i = 0; i < 2; i++) {
                        if (i == 1) { note("continue:" + to_string(w.expired())); }
                        b.t = new P(); w = b.t;
                        switch (pick(b)) { case null: break; default: b.t = null; continue; }
                    }
                    note("subject:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; int k = g(b.t); b.t = null; note("param:" + to_string(w.expired()));
                    b.t = new P(); w = b.t; [[warn_mode]] k = h(b.t); b.t = null; note("local:" + to_string(w.expired()));
                }
                locals(); reads(); OUT;
            )"}, "block:true loop:true var:true held:false lambda:true decl:true cmp:true cond:true in:true full:true in:true args:true arm:true "
                 "case:true count:1 untyped:true call:true body:true elem:true eloop:true continue:true subject:true param:true local:true ");
        });

        // A call's arguments die after it pushed its result: a destructor that runs blocks, loops, calls, a caught throw or a
        // coroutine step then runs above that result, and the evaluation around the call goes on with it
        test("a_destructor_that_runs_code_while_a_call_releases_its_arguments", [this]() {
            struct Scale { int weigh(const script_value&) const { return 3; } };
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->add_function("probe", [](const script_value&) { return std::string("p"); });
            eng->add_function("probe", [](const script_value&, int a_n) { return std::string("q") + std::to_string(a_n); });
            dynamic_binder<Scale>(*eng, "Scale").constructor<>().method("weigh", &Scale::weigh).build();
            check_eq(std::string("<true><Busy><p><q2><3><true><true><true><5><7><m><m><2>|a3b3c3d3e3c3cs1f3g3h3i3j3"), eng->execute(R"(
                string LOG = "";
                class Busy {
                    string tag = "";
                    Busy(string t) { tag = t; }
                    ~Busy() {
                        int n = 0;
                        for (int i = 0; i < 3; i++) { n += i; }
                        while (n > 10) { n -= 1; }
                        { int inner = n; LOG = LOG + tag + to_string(inner); }
                    }
                }
                shared_ptr<Busy> make(string t) { return new Busy(t); }
                int helper(int x) { int s = 0; for (int i = 0; i < x; i++) { s += i; } return s; }
                class Caller { string tag = ""; Caller(string t) { tag = t; } ~Caller() { LOG = LOG + tag + to_string(helper(3)); } }
                class Catcher { ~Catcher() { try { throw "x"; } catch (e) { LOG = LOG + "c"; } } }
                coroutine int steps() { yield 1; yield 2; }
                var gen = steps();
                class Stepper { ~Stepper() { LOG = LOG + "s" + to_string(gen.next()); } }
                class Num { int v = 4; int operator+(shared_ptr<Busy> b) { return v + 1; } }
                class Keep { int k = 0; Keep(shared_ptr<Busy> b) { k = 7; } }
                class Show { string show(shared_ptr<Busy> b) { return "m"; } }
                Scale scale;
                Num num;
                Show sh;
                var bound = reflect::bind(sh, "show");
                string out = "<" + to_string(reflect::is_instance_of(make("a"), "Busy")) + ">";
                out += "<" + reflect::type_name(make("b")) + ">";
                out += "<" + probe(make("c")) + ">" + "<" + probe(make("d"), 2) + ">";
                out += "<" + to_string(scale.weigh(make("e"))) + ">";
                out += "<" + to_string(reflect::is_instance_of(new Caller("c"), "Caller")) + ">";
                out += "<" + to_string(reflect::is_instance_of(new Catcher(), "Catcher")) + ">";
                out += "<" + to_string(reflect::is_instance_of(new Stepper(), "Stepper")) + ">";
                out += "<" + to_string(num + make("f")) + ">";
                out += "<" + to_string(Keep(make("g")).k) + ">";
                out += "<" + sh.show(make("h")) + ">" + "<" + bound(make("i")) + ">";
                out += "<" + to_string(1 + helper(2) + reflect::type_name(make("j")).size() * 0) + ">";
                out + "|" + LOG;
            )").as_string());
            // a destructor's uncaught throw reaches the call's caller
            check_eq(std::string("caught boom tt"), eng->execute(R"(
                string TRAIL = "";
                class Thrower { ~Thrower() { for (int i = 0; i < 2; i++) { TRAIL = TRAIL + "t"; } throw "boom"; } }
                string got = "";
                try { got = "<" + reflect::type_name(new Thrower()) + ">"; } catch (e) { got = got + "caught " + e; }
                got + " " + TRAIL;
            )").as_string());
        });

        test("a_destructor_class_declared_after_a_function_compiled_runs_on_time", [this]() {
            expect_outcome({R"(
                string LOG = "";
                class Box { var t = null; }
                function f(shared_ptr<Box> b) -> void { bool z = b.t == null; LOG = LOG + "<"; b.t = null; LOG = LOG + ">"; }
                function g(shared_ptr<Box> b) -> void { if (b.t != null) { LOG = LOG + "?"; } LOG = LOG + "<"; b.t = null; LOG = LOG + ">"; }
                function k(shared_ptr<Box> b) -> void { { var x = b.t; } LOG = LOG + "<"; b.t = null; LOG = LOG + ">"; }
                shared_ptr<Box> warm = new Box(); f(warm); g(warm); k(warm); LOG = "";
            )", R"(
                class D { ~D() { LOG = LOG + "d"; } }
                shared_ptr<Box> b = new Box(); b.t = new D(); f(b); b.t = new D(); g(b); b.t = new D(); k(b);
                LOG;
            )"}, "<d>?<d><d>");
        });
        test("a_reference_never_reseats_and_never_owns_through_a_handle", [this]() {
            // An insert or erase at or below an element reference's index moves the element it named (C++ invalidates it): the next
            // use raises rather than naming the element now at that index. Append, reallocation and an in-place sort keep it. An
            // erased map entry stays gone when its key comes back. A bound reference reached through a handle names its object without
            // owning it: the object dies with its last owner, and the reference raises
            const std::pair<std::string, std::string> cases[] = {
                {R"(
                array<int> v = [10, 20, 30];
                int& below = v[2]; int& above = v[0]; int& at = v[1];
                v.insert(1, 15); LOG = LOG + to_string(above) + "|";
                try { LOG = LOG + to_string(below); } catch (e) { LOG = LOG + e; } LOG = LOG + "|";
                array<int> w = [1, 2, 3]; int& w2 = w[2]; int& w1 = w[1];
                w.remove(1);
                try { LOG = LOG + to_string(w2); } catch (e) { LOG = LOG + e; } LOG = LOG + "|";
                try { LOG = LOG + to_string(w1); } catch (e) { LOG = LOG + e; } LOG;
            )", "10|30|3|Reference to a removed array element"},
                {R"(
                array<int> v = [3, 1, 2]; int& first = v[0];
                for (int i = 0; i < 64; ++i) { v.push(9); }
                v.sort(); LOG = LOG + to_string(first) + "|";
                array<int> f = [1, 2, 3, 4]; int& last = f[3]; int& zero = f[0];
                f.filter([](int x) { return x != 2; });
                try { LOG = LOG + to_string(last); } catch (e) { LOG = LOG + e; } LOG = LOG + "|" + to_string(zero); LOG;
            )", "1|4|1"},
                {R"(
                map<string, int> m = {"a": 1}; int& e = m["a"];
                m.erase("a"); m["a"] = 77;
                try { LOG = LOG + to_string(e); } catch (err) { LOG = LOG + err; } LOG;
            )", "Reference to a removed map entry"},
                {R"(
                class Box { Token t = Token("t"); }
                shared_ptr<Box> p = new Box();
                Token& r = p.t;
                p = null; LOG = LOG + "|";
                try { LOG = LOG + r.name; } catch (e) { LOG = LOG + e; } LOG;
            )", "t|Reference to a destroyed object"},
                {R"(
                shared_ptr<Token> p = new Token("p");
                Token& r = p;
                p = null; LOG = LOG + "|";
                try { LOG = LOG + r.name; } catch (e) { LOG = LOG + e; } LOG;
            )", "p|Reference to a destroyed object"},
                {R"(
                shared_ptr<Token> p = new Token("p");
                function f(Token& t) -> void { p = null; LOG = LOG + "|"; try { LOG = LOG + t.name; } catch (e) { LOG = LOG + e; } }
                f(p); LOG;
            )", "p|Reference to a destroyed object"},
                {R"(
                class Pair { Token t = Token("e"); }
                array<Pair> xs = [Pair()];
                string& name = xs[0].t.name;
                xs.clear(); LOG = LOG + "|";
                try { LOG = LOG + name; } catch (e) { LOG = LOG + e; } LOG;
            )", "e|Reference to a removed array element"},
                // what keeps an object alive: the local a reference starts from, and a temporary for its full-expression
                {R"(
                class Box { Token t = Token("b"); }
                function f() -> string& { Box local; return local.t.name; }
                function g() -> void { auto& n = f(); LOG = LOG + n + "|"; }
                g(); string read = (new Box()).t.name; LOG = LOG + "|" + read; LOG;
            )", "b|bb|b"},
            };
            for (const auto& [program, expected] : cases) { expect_log(program, expected); }
        });

        test("a_const_reference_keeps_the_part_of_a_temporary_it_names", [this]() {
            // the element, entry or field a const T& names lives as long as it, the rest of the temporary dies ahead of the name; what another owner
            // keeps is bound where it lives
            const std::string prelude = R"(
                array<Token> mk() { return [Token("a"), Token("b"), Token("c")]; }
                map<string, Token> table() { return {"x": Token("m"), "y": Token("n")}; }
                array<array<Token>> grid() { return [[Token("p")], [Token("q"), Token("r")]]; }
                class Box { Token t = Token("t"); array<Token> ts = [Token("1"), Token("2")]; math::vec2 at = math::vec2(3, 4); }
                class One { Token t = Token("o"); Token& named() { return t; } Token& through() { Token& r = t; return r; } One& self() { return this; } }
                array<Box> boxes() { return [Box()]; }
                array<shared_ptr<Token>> handles() { return [make_shared<Token>("h"), make_shared<Token>("i")]; }
                array<Token> G = [Token("x"), Token("y")];
                array<Token>& all() { return G; }
                void say(string s) { LOG += "[" + s + "]"; }
            )";
            const std::pair<std::string, std::string> cases[] = {
                {"void f() { { const Token& r = mk().back(); say(r.name); } LOG += \"|\"; const Token& q = mk().front(); say(q.name); } f(); LOG;", "ba[c]c|cb[a]a"},
                {"void f() { const auto& r = mk().last(); say(r.name); } f(); LOG;", "ba[c]c"},
                {"const Token& r = mk().back(); say(r.name); LOG;", "ba[c]"},
                {"void f() { const Token& e = table().get(\"y\"); say(e.name); } f(); LOG;", "m[n]n"},
                {"void f() { const Token& g = grid().back()[0]; say(g.name); const Token& h = grid().back().back(); say(h.name); } f(); LOG;", "rp[q]qp[r]rq"},
                {"void f() { const array<Token>& g = grid().back(); say(to_string(g.size())); } f(); LOG;", "p[2]rq"},
                {"void f() { const Token& r = boxes().back().t; say(r.name); } f(); LOG;", "21[t]t"},
                {"void f() { const array<Token>& r = boxes().back().ts; say(to_string(r.size())); } f(); LOG;", "t[2]21"},
                {"void f() { const Token& r = Box().ts.back(); say(r.name); } f(); LOG;", "1t[2]2"},
                {"void f() { const Token& r = Box().ts[1]; say(r.name); } f(); LOG;", "1t[2]2"},
                {"void f() { const string& s = mk().back().name; say(s); const float& x = boxes().back().at.x; say(x == 3.0 ? \"3\" : \"?\"); } f(); LOG;", "cba[c]21t[3]"},
                // a method's T&, which names a field directly or through a reference of its own
                {"void f() { const Token& r = One().named(); say(r.name); } f(); LOG;", "[o]o"},
                {"void f() { const Token& r = One().through(); say(r.name); } f(); LOG;", "[o]o"},
                {"void f() { const Token& r = One().self().t; say(r.name); } f(); LOG;", "[o]o"},
                // a handle's object, a handle, and each arm of a conditional
                {"void f() { const Token& r = handles().back(); say(r.name); const shared_ptr<Token>& p = handles().front(); say(p->name); } f(); LOG;", "h[i]i[h]hi"},
                {"void f(bool mine) { const Token& r = mine ? mk().back() : all().back(); say(r.name); } f(true); f(false); LOG;", "ba[c]c[y]"},
                {"void f() { const Token& r = cast<Token&>(mk().back()); say(r.name); } f(); LOG;", "ba[c]c"},
                {"void f() { if (const Token& r = mk().back(); true) { say(r.name); } LOG += \"|\"; } f(); LOG;", "ba[c]c|"},
                {"coroutine int co() { const Token& r = mk().back(); yield 1; say(r.name); } for (int i : co()) { LOG += \".\"; } LOG;", "ba.[c]c"},
                {"namespace ns { const Token& r = mk().back(); } say(ns::r.name); LOG;", "ba[c]"},
                {"void f() { const Token& r = all().back(); G[1].name = \"z\"; say(r.name); const string& s = all().front().name; G[0].name = \"w\"; say(s); } f(); LOG;", "[z][w]"},
            };
            for (const auto& [program, expected] : cases) { expect_log(prelude + program, expected); }
        });

        test("an_element_of_a_temporary_a_const_reference_names_dies_with_its_block", [this]() {
            const std::string prelude = R"(
                array<Token> mk() { return [Token("a"), Token("b"), Token("c")]; }
                map<string, Token> table() { return {"x": Token("m"), "y": Token("n")}; }
            )";
            const std::pair<std::string, std::string> cases[] = {
                {"void f() { { const Token& x = mk()[1]; LOG += \"|\"; } LOG += \".\"; } f(); LOG;", "ca|b."},
                {"void f() { { const auto& x = table()[\"y\"]; LOG += \"|\"; } LOG += \".\"; } f(); LOG;", "m|n."},
                {"void f() { for (int i = 0; i < 2; ++i) { const Token& x = mk()[1]; LOG += \"|\"; } LOG += \".\"; } f(); LOG;", "ca|bca|b."},
                {"void f(bool b) { if (b) { const Token& x = mk()[1]; LOG += \"|\"; if (b) { return; } } } f(true); LOG += \".\"; LOG;", "ca|b."},
                {"{ const Token& x = mk()[1]; LOG += \"|\"; } LOG += \".\"; LOG;", "ca|b."},
                {"for (int i = 0; i < 2; ++i) { const Token& x = mk()[1]; LOG += \"|\"; } LOG += \".\"; LOG;", "ca|bca|b."},
                {"void f() { array<Token> held = mk(); { const Token& x = held[1]; LOG += \"|\"; } LOG += \".\"; } f(); LOG;", "|.cba"},
            };
            for (const auto& [program, expected] : cases) { expect_log(prelude + program, expected); }
        });

        // k_parts makes a fresh Q, its parts told as they die; what a const T& conversion or a var takes of it is the row's
        const std::string k_parts = "string L = \"\"; class P { int n = 0; P() { } P(int a) { n = a; } P(const P& o) { n = o.n; L += `copy${n} `; } ~P() { L += `~${n} `; } } "
            "class M { int n = 0; M(int a) { n = a; } ~M() { L += `~${n} `; } } "
            "class B { int k = 0; B(const P& p) { k = p.n; L += `B(${k}) `; } B(int i) { k = i; L += `B(int ${i}) `; } ~B() { L += `~B${k} `; } } "
            "class Q { P q = P(3); M m = M(4); shared_ptr<P> h = make_shared<P>(5); array<P> ps = [P(1), P(2)]; map<string, P> at = {\"k\": P(9)}; int n = 7; } "
            "Q mk() { L = \"\"; return Q(); } int c = 1; ";
        test("an_instance_read_out_of_a_temporary_is_copied_into_a_variable", [k_parts]() {
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"void t() { var p; p = mk().q; L += \". \"; } t(); print(L);", "copy3 ~9 ~2 ~1 ~5 ~4 ~3 . ~3 "},
                {"var p; p = mk().q; L += \". \"; print(L);", "copy3 ~9 ~2 ~1 ~5 ~4 ~3 . "},
                {"void t() { var p; int k = 0; auto l = [&p, &k]() { p = mk().q; k = 1; }; l(); L += \". \"; } t(); print(L);", "copy3 ~9 ~2 ~1 ~5 ~4 ~3 . ~3 "},
                {"void t() { var p; p = mk().m; L += \". \"; } t(); print(L);", "~9 ~2 ~1 ~5 ~4 ~3 . ~4 "},
                {"void t() { var p; p = mk().ps[1]; L += \". \"; } t(); print(L);", "copy2 ~9 ~2 ~1 ~5 ~4 ~3 . ~2 "},
                {"void t() { var p; p = mk().at[\"k\"]; L += \". \"; } t(); print(L);", "copy9 ~9 ~2 ~1 ~5 ~4 ~3 . ~9 "},
                // a handle is shared, a container moves, and a temporary of the class is the variable's
                {"void t() { var p; p = mk().h; L += \". \"; } t(); print(L);", "~9 ~2 ~1 ~4 ~3 . ~5 "},
                {"void t() { var p; p = mk().ps; L += \". \"; } t(); print(L);", "~9 ~5 ~4 ~3 . ~2 ~1 "},
                {"void t() { var p; L = \"\"; p = P(6); L += \". \"; p = [P(8)]; L += \". \"; p = c > 0 ? P(7) : p; L += \". \"; } t(); print(L);", ". ~6 . ~8 . ~7 "},
            }, k_parts);
        });

        // C++ [class.temporary]: `~M` prints what it finds in its object
        const std::string k_whole = R"JAI(string L = ""; void say(string s) { L += s + " "; } )JAI"
                R"JAI(class E { int n = 0; E(int i) { n = i; } E(const E& o) { n = o.n; say(`copy${n}`); } ~E() { say(`~${n}`); } } )JAI"
                R"JAI(class M { array<E> xs = [E(1), E(2)]; map<string, E> at = {"k": E(3)}; E e = E(4); array<int> ns = [5, 6]; string s = "text"; ~M() { say(`~M(${xs.size()},${at.size()},${e.n},${ns.size()},${s})`); } } )JAI"
                R"JAI(class Q { array<E> xs = [E(1), E(2)]; E e = E(4); array<E>& all() { return xs; } )JAI"
                R"JAI(array<E>& operator[](int i) { return xs; } Q& self() { return this; } } M make() { M m; return m; } Q plain() { Q q; return q; } )JAI"
                R"JAI(void take(array<E> a) { say(`take${a.size()}`); } void see(const array<E>& a) { say(`see${a.size()}`); } )JAI";
        const auto check_bodies = [](const std::string& a_prelude, const std::vector<std::pair<std::string, std::string>>& a_rows) {
            std::vector<std::pair<std::string, std::string>> programs;
            for (const auto& [body, log] : a_rows) { programs.emplace_back("void t() { " + body + " } t(); print(L);", log); }
            check_outputs(programs, a_prelude);
        };
        test("a_temporary_a_part_is_read_from_lives_to_the_end_of_its_full_expression", [k_whole, check_bodies]() {
            const std::string whole = "~M(2,1,4,2,text) ~4 ~3 ~2 ~1 ";
            check_bodies(k_whole + R"JAI(int mark() { say("mark"); return 1; } int boom() { throw "boom"; return 0; } int one(var sent) { return 1; } )JAI"
                R"JAI(M other; class V { int n = 0; V(int i) { n = i; } V operator+(const V& o) { return V(n + o.n); } ~V() { say(`~v${n}`); } } )JAI"
                R"JAI(coroutine void steps() { int n = make().e.n + one(yield 1); say("end"); } )JAI", {
                {R"JAI(for (auto& x : make().xs) { say(`b${x.n}`); } say("|");)JAI", "b1 b2 " + whole + "| "},
                {R"JAI(for (const E& x : plain().xs) { say(`b${x.n}`); } say("|");)JAI", "b1 b2 ~4 ~2 ~1 | "},
                {R"JAI(for (E x : make().xs) { say(`b${x.n}`); } say("|");)JAI", "copy1 b1 ~1 copy2 b2 ~2 " + whole + "| "},
                {"const auto& a = make().xs; say(`|${a.size()}`);", "~M(2,1,4,2,text) ~4 ~3 |2 ~2 ~1 "},
                {"int n = make().xs[1].n; say(`|${n}`);", whole + "|2 "},
                {"int n = make().xs.size(); say(`|${n}`);", whole + "|2 "},
                {"int n = make().ns[1]; say(`|${n}`);", whole + "|6 "},
                {R"JAI(see(make().xs); say("|");)JAI", "see2 " + whole + "| "},
                {R"JAI(var f = see; f(make().xs); say("|");)JAI", "see2 " + whole + "| "},
                {R"JAI(say(`${make().e.n}`); say("|");)JAI", "4 " + whole + "| "},
                {R"JAI(int n = make().e.n + mark(); say("|");)JAI", "mark " + whole + "| "},
                {"int n = plain().xs[mark()].n; say(`|${n}`);", "mark ~4 ~2 ~1 |2 "},
                {R"JAI(if (make().e.n == 4) { say("in"); } say("|");)JAI", whole + "in | "},
                {R"JAI(while (make().e.n == mark()) { } say("|");)JAI", "mark " + whole + "| "},
                {"int n = E(1).n + E(2).n; say(`|${n}`);", "~2 ~1 |3 "},
                {"int n = (V(1) + V(2)).n + mark(); say(`|${n}`);", "~v2 ~v1 mark ~v3 |4 "},
                {"int n = [E(1), E(2)][0].n + mark(); say(`|${n}`);", "mark ~2 ~1 |2 "},
                {"bool c = true; int n = (c ? make() : M()).e.n + mark(); say(`|${n}`);", "mark " + whole + "|5 "},
                {"auto l = []() { return make().e.n + mark(); }; int n = l(); say(`|${n}`);", "mark " + whole + "|5 "},
                // a throw, a loop's next pass and a coroutine's end let go of it once
                {R"JAI(try { int n = make().e.n + boom(); } catch (e) { say("caught"); } say("|");)JAI", whole + "caught | "},
                {R"JAI(for (int i = 0; i < 2; ++i) { try { int n = make().e.n + (i == 0 ? boom() : mark()); say("on"); } catch (e) { say("caught"); } })JAI", whole + "caught mark " + whole + "on "},
                {R"JAI(Q q; for (int i = 0; i < 3; ++i) { int n = (i == 1 ? make() : other).e.n + mark(); say("on"); })JAI", "mark on mark " + whole + "on mark on ~4 ~2 ~1 "},
                {R"JAI(auto run = steps(); run.next(); say("on"); run.next(); say("|");)JAI", "on " + whole + "end | "},
                {R"JAI({ auto run = steps(); run.next(); say("on"); } say("|");)JAI", "on " + whole + "| "},
            });
            // whatever its class: a handle in a field can tell as well
            check_bodies(R"JAI(string L = ""; void say(string s) { L += s + " "; } class N { int v = 1; } )JAI"
                R"JAI(weak_ptr<N> w; class G { shared_ptr<N> h = make_shared<N>(); int n = 3; G() { w = h; } } int look() { return w.expired() ? 0 : 1; } )JAI"
                R"JAI(int lookv(int a) { return look(); } int lookr(const int& a) { return look(); } )JAI", {
                {"int k = G().n + look(); say(`${k}`);", "4 "},
                {"say(`${lookv(G().n)}${lookr(G().n)}`);", "11 "},
                {"int k = G().n; say(`${k}${look()}`);", "30 "},
            });
        });

        // `~V` and `~N` write the parts read
        test("a_temporary_a_cast_an_assignment_or_a_step_makes_lives_as_a_calls_result_does", [check_bodies]() {
            check_bodies(R"JAI(string L = ""; void say(string s) { L += s + " "; } int f() { say("f"); return 1; } int same(int i) { return i; } )JAI"
                R"JAI(class P { int k = 3; int add(int o) { return k + o; } ~P() { say("~P"); } } )JAI"
                R"JAI(class V { int n = 0; P q; array<int> a = [10]; V(int i) { n = i; } V(const V& o) { n = o.n; say(`copy${n}`); } )JAI"
                R"JAI(~V() { say(`~${n}`); q.k = 0; a[0] = 0; } V operator++(int d) { V old = V(n); n += 1; return old; } } )JAI"
                R"JAI(class N { int c = 0; P q; N() { } N(const N& o) { c = o.c; say("copyN"); } N operator++() { c += 1; return this; } ~N() { say(`~N${c}`); q.k = 0; } } )JAI"
                R"JAI(shared_ptr<V> made() { return make_shared<V>(5); } class H { shared_ptr<V> h; } )JAI", {
                {"V v = V(1); int n = cast<V>(v).a[0] + f(); say(`|${n}`);", "copy1 f ~1 ~P |11 ~1 ~P "},
                {"V v = V(1); int n = cast<V>(v).q.add(f()); say(`|${n}`);", "copy1 f ~1 ~P |4 ~1 ~P "},
                {"V v = V(1); int n = same(cast<V>(v).q.k); say(`|${n}`);", "copy1 ~1 ~P |3 ~1 ~P "},
                {"V v = V(1); for (int i = 0; i < 2; ++i) { int n = cast<V>(v).q.k + f(); say(`|${n}`); }", "copy1 f ~1 ~P |4 copy1 f ~1 ~P |4 ~1 ~P "},
                {"int n = cast<shared_ptr<V>>(made()).a[0] + f(); say(`|${n}`);", "f ~5 ~P |11 "},
                {"int n = dynamic_cast<V>(made()).q.k + f(); say(`|${n}`);", "f ~5 ~P |4 "},
                {"V v = V(1); V w = V(2); int n = (v = w).q.k + f(); say(`|${n}`);", "copy2 f ~2 ~P |4 ~2 ~P ~2 ~P "},
                {"V v = V(1); int n = (v++).q.k + f(); say(`|${n}`);", "f ~1 ~P |4 ~2 ~P "},
                {"N m; int n = (++m).q.k + f(); say(`|${n}`);", "copyN f ~N1 ~P |4 ~N1 ~P "},
                {"bool c = true; V v = V(1); int n = (c ? cast<V>(v) : v).a[0] + f(); say(`|${n}`);", "copy1 f ~1 ~P |11 ~1 ~P "},
                {"bool c = true; V v = V(1); V w = V(2); int n = (c ? v : w).q.k + f(); say(`|${n}`);", "f |4 ~2 ~P ~1 ~P "},
                // a handle stored is its target's: the object ends where the target lets it go
                {"shared_ptr<V> h; auto go = [&h]() { h = null; say(`gone`); return 1; }; int n = (h = made()).n + go(); say(`|${n}`);", "~5 ~P gone |6 "},
                {"H o; auto go = [&o]() { o.h = null; say(`gone`); return 1; }; int n = (o.h = made()).q.k + go(); say(`|${n}`);", "~5 ~P gone |4 "},
                {"map<string, var> m; auto go = [&m]() { m.clear(); say(`gone`); return 1; }; int n = (m[`a`] = made()).n + go(); say(`|${n}`);", "~5 ~P gone |6 "},
            });
        });

        test("a_container_leaves_a_temporary_where_a_value_takes_it_and_nothing_else_sees_it", [k_whole, check_bodies]() {
            const std::string whole = "~M(2,1,4,2,text) ~4 ~3 ~2 ~1 ";
            check_bodies(k_whole + R"JAI(array<E> part() { return plain().xs; } void preset(array<E> a = plain().xs) { say(`preset${a.size()}`); } array<E> two() { return [E(1), E(2)]; } )JAI"
                R"JAI(void preset2(array<E> a = two()) { say(`preset${a.size()}`); } bool b() { return true; } class In { array<E> xs = [E(1), E(2)]; } )JAI"
                R"JAI(class Out { In in; E e = E(4); } Out outer() { Out o; return o; } class Holder { array<E> a = plain().xs; } )JAI"
                R"JAI(class GIn { array<E> xs = [E(1), E(2)]; ~GIn() { say(`~In${xs.size()}`); } } class GOut { GIn in; } GOut guarded() { GOut o; return o; } )JAI"
                R"JAI(shared_ptr<Q> shared() { auto q = make_shared<Q>(); return q; } class G { array<E> items = [E(1), E(2)]; array<E> _get_items() { return items; } } )JAI"
                R"JAI(G got() { G g; return g; } )JAI"
                R"JAI(function<int()> keeper; class K { array<E> xs = [E(1), E(2)]; K& keep_me() { keeper = () => xs.size(); return this; } K& locked() { lock = weak.lock(); return this; } } )JAI"
                R"JAI(weak_ptr<K> weak; shared_ptr<K> lock; K kept() { K k; return k; } K lent() { K k; k.keep_me(); return k; } )JAI"
                R"JAI(shared_ptr<K> held() { auto k = make_shared<K>(); weak = k; return k; } )JAI", {
                {R"JAI(array<E> a = plain().xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(auto a = plain().xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(var a = plain().xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(array<E> a; a = plain().xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(array<array<E>> a; a.push(plain().xs); say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(var a = [plain().xs]; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(auto f = [a = plain().xs]() { return 1; }; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(bool c = true; auto a = c ? plain().xs : array<E>(); say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(bool c = true; auto a = (c ? plain() : plain()).xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(auto a = part(); say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(take(plain().xs); say("|");)JAI", "take2 ~2 ~1 ~4 | "},
                {R"JAI(preset(); say("|");)JAI", "copy1 copy2 ~4 ~2 ~1 preset2 ~2 ~1 | "},
                {R"JAI(preset2(); say("|");)JAI", "preset2 ~2 ~1 | "},
                {R"JAI(array<E> a = outer().in.xs; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(Holder h; say("|");)JAI", "~4 | ~2 ~1 "},
                {R"JAI(for (int i = 0; i < 2; ++i) { auto a = plain().xs; say("|"); })JAI", "~4 | ~2 ~1 ~4 | ~2 ~1 "},
                {R"JAI(take(b() ? plain().xs : array<E>()); say("|");)JAI", "take2 ~2 ~1 ~4 | "},
                // a destructor finds its object whole, and what a handle, a T& or a lambda reaches stays: a copy
                {R"JAI(array<E> a = make().xs; say("|");)JAI", "copy1 copy2 " + whole + "| ~2 ~1 "},
                {R"JAI(auto a = make().at; say("|");)JAI", "copy3 " + whole + "| ~3 "},
                {R"JAI(array<E> a; a = make().xs; say("|");)JAI", "copy1 copy2 " + whole + "| ~2 ~1 "},
                {R"JAI(take(make().xs); say("|");)JAI", "copy1 copy2 take2 ~2 ~1 " + whole + "| "},
                {R"JAI(array<E> a = guarded().in.xs; say("|");)JAI", "copy1 copy2 ~In2 ~2 ~1 | ~2 ~1 "},
                {R"JAI(auto a = shared()->xs; say("|");)JAI", "copy1 copy2 ~4 ~2 ~1 | ~2 ~1 "},
                {R"JAI(auto a = plain().all(); say("|");)JAI", "copy1 copy2 ~4 ~2 ~1 | ~2 ~1 "},
                {R"JAI(auto a = plain()[0]; say("|");)JAI", "copy1 copy2 ~4 ~2 ~1 | ~2 ~1 "},
                {R"JAI(auto a = plain().self().xs; say("|");)JAI", "copy1 copy2 ~4 ~2 ~1 | ~2 ~1 "},
                {R"JAI(auto a = got().items; say("|");)JAI", "copy1 copy2 ~2 ~1 | ~2 ~1 "},
                {"auto a = lent().xs; say(`| ${keeper()}`);", "copy1 copy2 | 2 ~2 ~1 "},
                {"auto a = kept().keep_me().xs; say(`| ${keeper()}`);", "copy1 copy2 | 2 ~2 ~1 "},
                {"auto a = held()->locked().xs; say(`| ${lock->xs.size()}`);", "copy1 copy2 | 2 ~2 ~1 "},
                {R"JAI(var f = take; f(plain().xs); say("|");)JAI", "copy1 copy2 take2 ~2 ~1 ~4 ~2 ~1 | "},
                {R"JAI(E a = make().e; say("|");)JAI", "copy4 " + whole + "| ~4 "},
                {R"JAI(E a = plain().e; say("|");)JAI", "copy4 ~4 ~2 ~1 | ~4 "},
                {R"JAI(string a = make().s; say("|");)JAI", whole + "| "},
                {R"JAI(E a = make().xs[0]; say("|");)JAI", "copy1 " + whole + "| ~1 "},
                // an element is an lvalue in C++: copied
                {R"JAI(auto a = [part(), [E(3)]][0]; say("|");)JAI", "~4 copy1 copy2 ~3 ~2 ~1 | ~2 ~1 "},
                {R"JAI(var a = {"k": two()}["k"]; say("|");)JAI", "copy1 copy2 ~2 ~1 | ~2 ~1 "},
            });
        });

        test("an_element_leaves_a_temporary_where_it_holds_no_object", []() {
            const std::string rows = "class E { int n = 1; void note() { f = () => n; } } function<int()> f; array<array<E>> make() { array<array<E>> r; r.push([E()]); r[0][0].note(); return r; } ";
            const std::string seen = "function<int()> f; %R% make() { array<array<int>> r = [[1, 2]]; int& e = r[0][0]; f = [&e]() { return e; }; return r; } ";
            const auto returning = [&seen](std::string_view a_type) { std::string result = seen; return result.replace(result.find("%R%"), 3, a_type); };
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                // what a lambda holds is the temporary's object, not the copy, as from a named array
                {rows + "auto a = make()[0]; a[0].n = 5; print(f(), a[0].n);", "15"},
                {rows + "auto r = make(); auto a = r[0]; a[0].n = 5; print(f(), a[0].n);", "15"},
                {"class E { int n = 1; void note() { f = () => n; } } function<int()> f; class Q { array<E> xs = [E()]; } Q make() { Q q; q.xs[0].note(); return q; } "
                 "auto a = make().xs; a[0].n = 5; print(f(), a[0].n);", "55"},
                // an object held by value has no weak owner that could tell, one held by a handle stays the same object
                {"class E { int n = 1; E() { w = weak_from_this(); } } weak_ptr<E> w; try { E e; } catch (e) { print(e.message); }",
                 "weak_from_this() needs an object reached through a shared_ptr, and this one is a class value"},
                {"class E { int n = 1; E() { w = weak_from_this(); } } weak_ptr<E> w; array<array<shared_ptr<E>>> make() { array<array<shared_ptr<E>>> r; r.push([make_shared<E>()]); return r; } "
                 "auto a = make()[0]; print(w.expired(), a[0].use_count());", "false1"},
                // plain data moves whether or not its type is known: a reference follows its element
                {returning("array<array<int>>") + "auto a = make()[0]; a[0] = 5; print(f(), a[0]);", "55"},
                {returning("var") + "var a = make()[0]; a[0] = 5; print(f(), a[0]);", "55"},
                {"var a = {\"a\": {\"rows\": [1, 2]}, \"b\": 3}[\"a\"][\"rows\"]; a.push(3); print(a);", "[1, 2, 3]"},
            });
        });

        test("a_const_reference_converts_a_part_while_its_temporary_lives", [k_parts]() {
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"void t() { const B& x = mk().ps.back(); L += \". \"; } t(); print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . ~B2 "},
                {"void t() { const B& x = mk().ps[1]; L += \". \"; } t(); print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . ~B2 "},
                {"void t() { const B& x = mk().q; L += \". \"; } t(); print(L);", "B(3) ~9 ~2 ~1 ~5 ~4 ~3 . ~B3 "},
                {"void t() { const B& x = mk().at.get(\"k\"); L += \". \"; } t(); print(L);", "~2 ~1 ~5 ~4 ~3 B(9) ~9 . ~B9 "},
                {"void t() { const B& x = c > 0 ? mk().ps.back() : P(8); L += \". \"; } t(); print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . ~B2 "},
                {"const B& x = mk().ps.back(); L += \". \"; print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . "},
                {"namespace ns { const B& x = mk().ps.back(); } L += \". \"; print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . "},
                {"coroutine int co() { const B& x = mk().ps.back(); yield 1; L += \"y \"; } for (int i : co()) { L += \". \"; } print(L);", "B(2) ~9 ~2 ~1 ~5 ~4 ~3 . y ~B2 "},
            }, k_parts);
        });

        test("a_member_initializers_receiver_lives_to_its_end", [this]() {
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"class H { int n; H() : n(make(1).p.get()) { say(\"H\"); } } H h; print(L, h.n);", "get ~M1 H 7"},
                {"class H { int n = make(1).p.get(); H() { say(\"H\"); } } H h; print(L, h.n);", "get ~M1 H 7"},
                {"class H { W n; H() : n(make(1).p.get()) { say(\"H\"); } } H h; print(L, h.n.n);", "get ~M1 H 7"},
                {"class H { int n; H() : n(make(1).xs.size()) { say(\"H\"); } } H h; print(L, h.n);", "~M1 H 2"},
                {"class H { int n; H() : n(make(1).p.me().a) { say(\"H\"); } } H h; print(L, h.n);", "~M1 H 7"},
                {"class H { array<int> n; H() : n{make(1).p.get(), make(2).p.get()} { say(\"H\"); } } H h; print(L, h.n);", "get get ~M2 ~M1 H [7, 7]"},
            }, "string L = \"\"; void say(string s) { L += s + \" \"; } class P { int a = 7; int get() { say(\"get\"); return a; } P& me() { return this; } } "
               "class M { int id; P p; array<int> xs = [1, 2]; M(int i) { id = i; } ~M() { say(`~M${id}`); p.a = -1; xs.clear(); } } "
               "M make(int i) { return M(i); } class W { int n; W(int k) { n = k; } } ");
        });

        test("a_reference_never_keeps_an_element_its_container_let_go", [this]() {
            // C++: an element dies when its container removes it, replaces its storage or dies, whatever references name it; the
            // reference is then gone (here it raises at its next use), and a reference into a local keeps that local alive
            const std::pair<std::string, std::string> cases[] = {
                // a removal destroys the element at the removal, a read through the reference first (its view) included
                {R"(
                array<Token> xs = [Token("a"), Token("b")];
                Token& r = xs[0]; string seen = r.name;
                xs.clear(); LOG = LOG + "|";
                try { LOG = LOG + r.name; } catch (e) { LOG = LOG + "!"; } LOG;
            )", "ba|!"},
                {R"(
                array<Token> xs = [Token("a"), Token("b"), Token("c")];
                function f(Token& t) -> void { string seen = t.name; xs.pop(); LOG = LOG + "|"; try { LOG = LOG + t.name; } catch (e) { LOG = LOG + "!"; } }
                f(xs[2]); xs.remove(0); LOG = LOG + "|"; xs.resize(0); LOG;
            )", "c|!a|b"},
                // assigning the container destroys its old elements then; references into them raise, a reappearing index included
                {R"(
                array<Token> xs = [Token("a")];
                function f(Token& t) -> void { xs = [Token("n")]; LOG = LOG + "|"; try { LOG = LOG + t.name; } catch (e) { LOG = LOG + "!"; } }
                f(xs[0]); LOG = LOG + xs[0].name; LOG;
            )", "a|!n"},
                {R"(
                class Bag { array<Token> items; }
                Bag bag; bag.items.push(Token("a"));
                Token& r = bag.items[0];
                bag.items = array<Token>(); LOG = LOG + "|";
                try { LOG = LOG + r.name; } catch (e) { LOG = LOG + "!"; } LOG;
            )", "aa|!"},
                // an inner array its outer one removes dies with its elements (a pushed temporary is copied: its own death logs first)
                {R"(
                array<array<Token>> grid; grid.push(array<Token>()); grid[0].push(Token("a"));
                Token& r = grid[0][0];
                grid.clear(); LOG = LOG + "|";
                try { LOG = LOG + r.name; } catch (e) { LOG = LOG + "!"; } LOG;
            )", "aa|!"},
                // a map assigned over or cleared destroys its entries; entry references raise
                {R"(
                map<string, Token> m; m["k"] = Token("k");
                Token& e = m["k"];
                m = map<string, Token>(); LOG = LOG + "|";
                try { LOG = LOG + e.name; } catch (e2) { LOG = LOG + "!"; } LOG;
            )", "k|!"},
                // a temporary lives to the end of its full-expression, whatever references its reads make
                {R"(
                function make() -> array<Token> { array<Token> r = [Token("t")]; return r; }
                string n = make()[0].name; LOG = LOG + "|" + n; LOG;
            )", "t|t"},
                // a reference a function returns into its own local keeps that local alive, as [&] does
                {R"(
                function f() -> Token& { array<Token> local = [Token("x")]; return local[0]; }
                function g() -> void { auto& r = f(); LOG = LOG + r.name + "|"; }
                g(); LOG;
            )", "x|x"},
            };
            for (const auto& [program, expected] : cases) { expect_log(program, expected); }
        });

        test("a_receiver_its_method_lets_go_lives_until_the_method_returns", [this]() {
            // the developer's ruling: a method whose receiver loses its last owner during the call keeps it until the method returns, then
            // the destructor runs if nothing owns it (the receiver's own count inside the method is unspecified, never compared)
            const std::pair<std::string, std::string> cases[] = {
                // a global owner, the field passed bare by const T&
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { string r = to_string(rd(hp)); LOG = LOG + "in" + r + "," + to_string(hp) + "|"; return r; } }
                shared_ptr<T> G = null;
                int rd(const int& p) { G = null; LOG = LOG + "drop|"; return p; }
                G = new T(); string x = G.f(); LOG = LOG + "|caller" + x; LOG;
            )", "drop|in4,4|~|caller4"},
                // the same through this.hp
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { string r = to_string(rd(this.hp)); LOG = LOG + "in" + r + "," + to_string(this.hp) + "|"; return r; } }
                shared_ptr<T> G = null;
                int rd(const int& p) { G = null; LOG = LOG + "drop|"; return p; }
                G = new T(); string x = G.f(); LOG = LOG + "|caller" + x; LOG;
            )", "drop|in4,4|~|caller4"},
                // a field owner
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { string r = to_string(rd(hp)); LOG = LOG + "in" + r + "|"; return r; } }
                class H { shared_ptr<T> t = null; }
                H h;
                int rd(const int& p) { h.t = null; LOG = LOG + "drop|"; return p; }
                h.t = new T(); string x = h.t.f(); LOG = LOG + "|caller" + x; LOG;
            )", "drop|in4|~|caller4"},
                // an element owner
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { string r = to_string(rd(hp)); LOG = LOG + "in" + r + "|"; return r; } }
                array<shared_ptr<T>> all = [];
                int rd(const int& p) { all[0] = null; LOG = LOG + "drop|"; return p; }
                all.push(new T()); string x = all[0].f(); LOG = LOG + "|caller" + x; LOG;
            )", "drop|in4|~|caller4"},
                // a namespace variable owner
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { string r = to_string(rd(hp)); LOG = LOG + "in" + r + "|"; return r; } }
                namespace ns { shared_ptr<T> g = null; }
                int rd(const int& p) { ns::g = null; LOG = LOG + "drop|"; return p; }
                ns::g = new T(); string x = ns::g.f(); LOG = LOG + "|caller" + x; LOG;
            )", "drop|in4|~|caller4"},
                // a raise after the drop: the destructor runs at the unwinding pop, after the method's statements
                {R"(
                class T { int hp = 4; ~T() { LOG = LOG + "~"; } string f() { int r = rd(hp); LOG = LOG + "in" + to_string(r) + "|"; throw "boom"; return ""; } }
                shared_ptr<T> G = null;
                int rd(const int& p) { G = null; LOG = LOG + "drop|"; return p; }
                G = new T(); try { G.f(); } catch (e) { LOG = LOG + "|caught " + e; } LOG;
            )", "drop|in4|~|caught boom"},
                // a coroutine method: its frame holds the receiver while the coroutine lives
                {R"(
                class C { int hp = 4; ~C() { LOG = LOG + "~"; } coroutine walk() -> int { CG = null; LOG = LOG + "drop|"; yield hp; LOG = LOG + "resumed" + to_string(hp) + "|"; yield hp + 1; } }
                shared_ptr<C> CG = null;
                CG = new C(); var co = CG.walk(); int a = co.next(); LOG = LOG + "first" + to_string(a) + "|"; int b = co.next(); LOG = LOG + "second" + to_string(b) + "|"; co = null; LOG = LOG + "gone"; LOG;
            )", "drop|first4|resumed4|second5|~gone"},
            };
            for (const auto& [program, expected] : cases) { expect_log(program, expected); }
        });

        // C++ [class.temporary]: what is stored into, or called on, a part of a call's object runs while the object lives; it dies at the end of
        // the full expression, the last made first. Each row in the program and in a function
        test("an_object_a_call_returns_outlives_what_is_done_to_a_part_of_it", [this]() {
            const std::string classes = R"(
                class C { int cost = 1; string name = "a"; array<int> xs = [1, 2]; math::vec3 at; void put(int v) { cost = v; LOG += "put "; } int get() { LOG += "get "; return cost; } }
                class D { C cell; array<C> cells = [C(), C()]; string id = ""; D(string i) { id = i; } C& c() { return cell; }
                    ~D() { LOG += "~" + id + ":" + to_string([cell.cost, cells[1].cost]) + cell.name + to_string(cell.xs) + to_string(cell.at.x) + " "; } }
                shared_ptr<D> mk(string i) { return new D(i); }
                D val(string i) { return D(i); }
                int next() { LOG += "next "; return 1; }
                int seven(var sent) { return 7; }
                coroutine int steps() { mk("a")->cell.put(seven(yield 1)); LOG += "end "; }
            )";
            const std::string a = "~a:[1, 1]a[1, 2]0.0 ", b = "~b:[1, 1]a[1, 2]0.0 ", c = "~c:[1, 1]a[1, 2]0.0 ", put = "put ~a:[7, 1]a[1, 2]0.0 ";
            for (const auto& [code, log] : std::vector<std::pair<std::string, std::string>>{
                {"mk(\"a\")->cell.cost = 5;", "~a:[5, 1]a[1, 2]0.0 "},
                {"mk(\"a\")->cell.cost += 5;", "~a:[6, 1]a[1, 2]0.0 "},
                {"++mk(\"a\")->cell.cost; mk(\"a\")->cell.cost--;", "~a:[2, 1]a[1, 2]0.0 ~a:[0, 1]a[1, 2]0.0 "},
                {"mk(\"a\")->cell.name = \"b\";", "~a:[1, 1]b[1, 2]0.0 "},
                {"mk(\"a\")->cell.name += \"b\";", "~a:[1, 1]ab[1, 2]0.0 "},
                {"mk(\"a\")->cell.at.x = 5;", "~a:[1, 1]a[1, 2]5.0 "},
                {"mk(\"a\")->cell.xs.push(9);", "~a:[1, 1]a[1, 2, 9]0.0 "},
                {"mk(\"a\")->cell.xs[1] = 7;", "~a:[1, 1]a[1, 7]0.0 "},
                {"mk(\"a\")->cell.xs[0] += next();", "next ~a:[1, 1]a[2, 2]0.0 "},
                {"mk(\"a\")->cells[next()].cost = 7;", "next ~a:[1, 7]a[1, 2]0.0 "},
                {"mk(\"a\")->cells[next()].at.x += 7; LOG += \"end\";", "next " + a + "end"},
                {"mk(\"a\")->cells[next()].put(7);", "next put ~a:[1, 7]a[1, 2]0.0 "},
                {"mk(\"a\")->cell.put(7);", put},
                {"val(\"a\").cell.put(7);", put},
                {"D(\"a\").cell.put(7);", put},
                {"make_shared<D>(\"a\")->cell.put(7);", put},
                {"(new D(\"a\"))->cell.put(7);", put},
                {"(next() == 1 ? mk(\"a\") : mk(\"b\"))->cell.put(7);", "next " + put},
                {"mk(\"a\")->c().xs.push(9);", "~a:[1, 1]a[1, 2, 9]0.0 "},
                {"mk(\"a\")->cell.put(mk(\"b\")->cell.get()); LOG += \"end\";", "get put " + b + a + "end"},
                {"int n = mk(\"a\")->cell.get() + mk(\"b\")->cells[0].get(); LOG += \"end\";", "get get " + b + a + "end"},
                {"if (mk(\"a\")->cell.get() == 1) { LOG += \"in\"; }", "get " + a + "in"},
                {"for (int i = 0; i < 2; ++i) { mk(\"a\")->cell.put(i + 5); }", "put ~a:[5, 1]a[1, 2]0.0 put ~a:[6, 1]a[1, 2]0.0 "},
                {"auto run = steps(); run.next(); LOG += \"on \"; run.next();", "on " + put + "end "},
                {"var d = mk(\"a\"); d->cell.put(7); LOG += \"end \"; d = null;", "put end ~a:[7, 1]a[1, 2]0.0 "},
                {"int n = 1 + mk(\"a\")->cells[mk(\"b\")->cells[mk(\"c\")->cell.cost].cost].cost; LOG += to_string(n);", c + b + a + "2"},   // a read chain in the index of another
            }) {
                expect_log(classes + code + " LOG", log);
                expect_log(classes + "void run_it() { " + code + " } run_it(); LOG", log);
            }
        });

        // ... and what a statement's last call gives was made last: it goes ahead of the objects its methods were called on
        test("a_statements_own_value_dies_ahead_of_what_its_methods_were_called_on", [this]() {
            const std::string classes = R"(
                class V { int n = 0; V(int k) { n = k; } ~V() { LOG += "~" + to_string(n) + " "; } V neg() { return V(-n); } V plus(int by) { return V(n + by); } V& self() { return this; } int num() { return n; } }
                class H { shared_ptr<V> v = make_shared<V>(9); shared_ptr<V> give() { return v; } V copy() { return V(3); } ~H() { LOG += "~H "; } }
                V make() { return V(7); }
                H hold() { return H(); }
                int seven(var sent) { return 7; }
                coroutine int steps() { make().plus(seven(yield 1)); LOG += "end "; }
            )";
            for (const auto& [code, log] : std::vector<std::pair<std::string, std::string>>{
                {"make().neg();", "~-7 ~7 "},
                {"make().neg().neg();", "~7 ~-7 ~7 "},
                {"make().self().neg();", "~-7 ~7 "},
                {"hold().copy();", "~3 ~H ~9 "},
                {"hold().give().neg();", "~-9 ~H ~9 "},
                {"make().plus(make().num());", "~14 ~7 ~7 "},
                {"{ make().neg(); } LOG += \"end\";", "~-7 ~7 end"},
                {"for (int i = 0; i < 2; ++i) { make().plus(i); }", "~7 ~7 ~8 ~7 "},
                {"function<void()> f = () => { make().neg(); }; f();", "~-7 ~7 "},
                {"auto run = steps(); run.next(); LOG += \"on \"; run.next();", "on ~14 ~7 end "},
            }) {
                expect_log(classes + code + " LOG", log);
                expect_log(classes + "void run_it() { " + code + " } run_it(); LOG", log);
            }
        });

        test("a_switchs_subject_lives_to_the_switchs_end", [this]() {
            // A switch's subject is one value: its cases read it and it dies where the switch ends (a break, a continue or a return out of
            // it), whatever its bodies evaluate meanwhile. Each text is the interpreter's
            expect_rows(k_temps, {
                {"a_body_temp_lands", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.make()) { default: LOG = LOG + "in "; acc = acc + k * 3 + i * 5; LOG = LOG + "mid "; acc += g.make().val(); LOG = LOG + "late "; }
                            LOG = LOG + "out ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in mid ~2 late ~1 out in mid ~4 late ~3 out end returned"},
                {"a_body_temp_then_continue", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.make()) { default: LOG = LOG + "in "; acc = acc + k * 3 + i * 5; LOG = LOG + "mid "; continue; }
                            LOG = LOG + "unreached ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in mid ~1 in mid ~2 end returned"},
                {"a_body_temp_then_break", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.make()) { default: LOG = LOG + "in "; acc = acc + k * 3 + i * 5; LOG = LOG + "mid "; break; }
                            LOG = LOG + "out ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in mid ~1 out in mid ~2 out end returned"},
                {"a_body_temp_then_return", R"JAI(
                    int pick(Gen& g, int k) {
                        int acc = 0;
                        switch (g.make()) { default: LOG = LOG + "in "; acc = acc + k * 3 + 7; LOG = LOG + "mid "; return acc; }
                        return 0;
                    }
                    Gen gen;
                    int r = pick(gen, -1);
                    LOG = LOG + "out ";
                    r = pick(gen, -1);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in mid ~1 out in mid ~2 returned"},
                {"an_inner_switch", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.make()) { default: LOG = LOG + "in "; switch (g.make()) { default: acc = acc + k * 3 + i * 5; LOG = LOG + "inner "; } LOG = LOG + "between "; acc = acc + k * 2 + i; }
                            LOG = LOG + "out ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in inner ~2 between ~1 out in inner ~4 between ~3 out end returned"},
                {"a_string_subject_is_read_by_its_cases", R"JAI(
                    int run(Gen& g, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.name()) { case "n1": acc = acc + i * 3 + 1; break; case "n2": acc = acc + i * 5 + 2; break; default: acc = acc + 100; }
                        }
                        return acc;
                    }
                    Gen gen;
                    LOG = to_string(run(gen, 3));
                    LOG;
                )JAI",
                 "108"},
            });
        });

        test("a_parallel_chunks_destructor_failure_in_an_unwind_reaches_the_host_in_element_order", [this]() {
            // Each element raises in its own try; the dying local's destructor throws during that unwind, where nothing can catch it, and is
            // reported. A chunk's report waits for the join: the host's handler runs on the host's thread, once per element, in element order
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->parallel_thread_count(4);
            const std::thread::id host = std::this_thread::get_id();
            std::string reported;
            bool off_thread = false;
            eng->set_script_error_handler([&](const std::string& a_message) {
                off_thread = off_thread || std::this_thread::get_id() != host;
                reported += a_message.substr(0, a_message.find('\n')) + "|";
            });
            eng->execute("class D { string n; D(string s) { n = s; } ~D() { throw \"from \" + n; } }\n"
                         "function work() { array<int> xs = [0, 1, 2, 3]; parallel_for (int x : xs) { try { D w = D(\"w\" + to_string(x)); throw \"body\"; } catch (e) { } } }\n"
                         "work();");
            check_false(off_thread, "the handler ran on a worker thread");
            check_eq(std::string("from w0|from w1|from w2|from w3|"), reported);
        });

        // A switch's subject is a local of the switch's scope (C++17's switch (init; cond)): it dies after every owner its body made and
        // before every owner made ahead of the switch, whether a raise caught here, in a caller or inside the switch ends them, or a return
        // or the switch's end; in a function and at program scope. Each text is the interpreter's
        // a class with two class-typed fields dies body first, then its members in reverse declaration order, whether a scope ends, a
        // handle lets go or a raise unwinds past it
        test("a_class_with_class_fields_dies_body_then_members_in_reverse_on_every_exit", [this]() {
            expect_log(R"(
                class Holder { Token first = Token("1"); Token second = Token("2"); ~Holder() { LOG = LOG + "H"; } }
                { Holder h; } LOG = LOG + "|";
                shared_ptr<Holder> p = make_shared<Holder>(); p = null; LOG = LOG + "|";
                try { Holder u; throw 7; } catch (e) { LOG = LOG + "!"; }
                LOG;
            )", "H21|H21|H21!");
        });

        test("a_switch_subject_dies_as_a_local_of_its_switch", [this]() {
            const std::string prelude = R"JAI(string LOG = "";
class Tok { int id = 0; Tok() {} Tok(int i) { id = i; } ~Tok() { LOG = LOG + "~" + to_string(id) + " "; } int val() { return id; } }
class Gen { int c = 0; Tok make() { c = c + 1; return Tok(c); } int boom() { throw "boom"; return 0; } }
class Src { int c = 0; array<Tok> pool() { c = c + 1; array<Tok> r = [Tok(c * 100 + 1), Tok(c * 100 + 2)]; return r; } }
)JAI";
            struct row { const char* name; const char* body; const char* want; };
            const row rows[] = {
                {"switch__range__catch_here", R"JAI(int run(Gen& g, Src& s) { int acc = 0; try { switch (g.make()) { default: for (auto t : s.pool()) { LOG = LOG + "body "; acc += g.boom(); } } } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~101 ~102 ~101 ~1 caught end returned"},
                {"switch__block__catch_here", R"JAI(int run(Gen& g, Src& s) { int acc = 0; try { switch (g.make()) { default: { Tok i = g.make(); LOG = LOG + "body "; acc += g.boom(); } } } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~1 caught end returned"},
                {"switch__block__catch_caller", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: { Tok i = g.make(); LOG = LOG + "body "; acc += g.boom(); } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~1 caught end returned"},
                {"switch__block__return", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: { Tok i = g.make(); LOG = LOG + "body "; return acc; } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~1 end returned"},
                {"switch__counted__return", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: for (int k = 0; k < 2; ++k) { Tok i = g.make(); LOG = LOG + "body "; return acc; } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~1 end returned"},
                {"switch__nested__catch_mid", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: try { for (auto t : s.pool()) { for (auto u : s.pool()) { LOG = LOG + "body "; acc += g.boom(); } } } catch (e) { LOG = LOG + "caught-in "; } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~201 ~202 ~201 ~101 ~102 ~101 caught-in ~1 fell end returned"},
                {"switch__range__return", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: for (auto t : s.pool()) { LOG = LOG + "body "; return acc; } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~101 ~102 ~101 ~1 end returned"},
                {"switchrange__stmttemp__catch_here", R"JAI(int run(Gen& g, Src& s) { int acc = 0; try { switch (g.make()) { default: for (auto o : s.pool()) { LOG = LOG + "body "; acc += g.make().val() + g.boom(); } } } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~101 ~102 ~101 ~1 caught end returned"},
                {"switchrange__handler__catch_here", R"JAI(int run(Gen& g, Src& s) { int acc = 0; try { switch (g.make()) { default: for (auto o : s.pool()) { try { LOG = LOG + "body "; acc += g.boom(); } catch (e2) { Tok h = g.make(); LOG = LOG + "h "; acc += g.boom(); } } } } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body h ~2 ~101 ~102 ~101 ~1 caught end returned"},
                {"switchrange__block__catch_caller", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; switch (g.make()) { default: for (auto o : s.pool()) { { Tok i = g.make(); LOG = LOG + "body "; acc += g.boom(); } } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~2 ~101 ~102 ~101 ~1 caught end returned"},
                {"range__switch__catch_caller", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; for (auto o : s.pool()) { switch (g.make()) { default: LOG = LOG + "body "; acc += g.boom(); } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~1 ~101 ~102 ~101 caught end returned"},
                {"range__switch__return", R"JAI(int inner_fn(Gen& g, Src& s) { int acc = 0; for (auto o : s.pool()) { switch (g.make()) { default: LOG = LOG + "body "; return acc; } } LOG = LOG + "fell "; return acc; }
int run(Gen& g, Src& s) { int acc = 0; try { acc = inner_fn(g, s); } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "end "; return acc; }
Src SRC; Gen gen; run(gen, SRC); LOG = LOG + "returned"; LOG;)JAI", "body ~1 ~101 ~102 ~101 end returned"},
                {"top_switch__block__catch_here", R"JAI(Gen g; Src s; int acc = 0;
try { switch (g.make()) { default: { Tok i = g.make(); LOG = LOG + "body "; acc += g.boom(); } } } catch (e) { LOG = LOG + "caught "; }
LOG;)JAI", "body ~2 ~1 caught "},
                {"top_switch__range__catch_here", R"JAI(Gen g; Src s; int acc = 0;
try { switch (g.make()) { default: for (auto t : s.pool()) { LOG = LOG + "body "; acc += g.boom(); } } } catch (e) { LOG = LOG + "caught "; }
LOG;)JAI", "body ~101 ~102 ~101 ~1 caught "},
            };
            for (const row& r : rows) {
                auto eng = make_engine();
                jai::stdlib::register_all(eng);
                std::string got;
                try { got = eng->execute(prelude + r.body).as_string(); } catch (const std::exception& ex) { got = std::string("throw: ") + ex.what(); }
                check_eq(std::string(r.want), got, r.name);
            }
        });

        // A raise caught inside a switch leaves the subject alive for the rest of its switch: the subject handle still counts after the catch
        test("a_raise_caught_inside_a_switch_leaves_its_subject_alive", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            const std::string script = R"JAI(string LOG = "";
class Tok { int id = 0; Tok() {} Tok(int i) { id = i; } ~Tok() { LOG = LOG + "~" + to_string(id) + " "; } int val() { return id; } }
class Gen { int c = 0; Tok make() { c = c + 1; return Tok(c); } int boom() { throw "boom"; return 0; } }
class Src { int c = 0; array<Tok> pool() { c = c + 1; array<Tok> r = [Tok(c * 100 + 1), Tok(c * 100 + 2)]; return r; } }
shared_ptr<Tok> h = make_shared<Tok>(7);
shared_ptr<Tok> same(shared_ptr<Tok> x) { return x; }
int run(Src& s, Gen& g) {
	int acc = 0;
	switch (same(h)) {
		default: {
			try { for (auto t : s.pool()) { acc += g.boom(); } } catch (e) { LOG = LOG + "caught-in "; }
			LOG = LOG + "uc" + to_string(h.use_count()) + " ";
		}
	}
	LOG = LOG + "after uc" + to_string(h.use_count()) + " ";
	return acc;
}
Src SRC; Gen gen; run(SRC, gen); LOG;)JAI";
            check_eq(std::string("~101 ~102 ~101 caught-in uc2 after uc1 "), eng->execute(script).as_string());
        });

        // the condition of a ternary, && and || is its truth: what it read may be let go of by the branch, and dies there
        test("a_condition_holds_nothing_while_its_branch_runs", [this]() {
            expect_log(R"(
                shared_ptr<Token> h; var v;
                shared_ptr<Token> make(string n) { return make_shared<Token>(n); }
                int drop() { h = nullptr; v = null; LOG = LOG + "-"; return 1; }
                h = make("a"); int a = h ? drop() : 0;
                h = make("b"); bool b = h && drop() == 1;
                h = make("c"); bool c = !h || drop() == 1;
                h = make("d"); int d = !h ? 0 : drop();
                h = make("e"); if (h) { drop(); }
                v = make("f"); int f = v ? drop() : 0;
                v = make("g"); bool g = v && drop() == 1;
                int i = make("i") ? drop() : 0;
                bool j = make("j") && drop() == 1;
                for (int k = 0; k < 3; ++k) { h = make(`${k}`); d += h && drop() == 1 ? 1 : 0; }
                LOG;
            )", "a-b-c-d-e-f-g-i-j-0-1-2-");
        });
        test("a_returns_temporaries_die_inside_the_try_it_leaves", [this]() {
            // C++ [class.temporary], [stmt.return]: they die once the result is made, ahead of the locals the return leaves. What a destructor
            // throws there is the try's around the return, and the function has not returned
            const char* const prelude = R"JAI(
                string LOG = "";
                class T { int id = 0; T(int i) : id(i) {} ~T() { LOG += `~${id} `; if (id < 10) { throw `boom${id}`; } } int val() { return id * 10; } }
                class L { string n = ""; L(string s) { n = s; } ~L() { LOG += `~${n} `; } }
                class W { int v = 0; W(int x) : v(x) { LOG += `W${v} `; } }
                T make(int i) { return T(i); } var made = make;
            )JAI";
            expect_rows(prelude, {
                {"the_catch_returns", R"JAI(
                    int f() { try { return make(1).val(); } catch (e) { LOG += `caught ${e} `; return -1; } }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~1 caught boom1 -1"},
                {"the_catch_falls_through", R"JAI(
                    int f() { L a = L("a"); try { L b = L("b"); return make(1).val(); } catch (e) { LOG += `caught ${e} `; } LOG += "after "; return 42; }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~1 ~b caught boom1 after ~a 42"},
                {"a_callee_found_at_run_time", R"JAI(
                    int f() { try { return made(1).id; } catch (e) { LOG += `caught ${e} `; } return 42; }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~1 caught boom1 42"},
                {"in_a_catch", R"JAI(
                    int f() { try { throw L("x"); } catch (e) { L l = L("l"); return make(11).val(); } }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~11 ~l ~x 110"},
                {"in_a_catch_inside_a_try", R"JAI(
                    int f() { try { try { throw L("x"); } catch (e) { L l = L("l"); return make(1).val(); } } catch (e) { LOG += `caught ${e} `; } return 42; }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~1 ~l ~x caught boom1 42"},
                {"two_temporaries", R"JAI(
                    int f() { try { return make(1).val() + make(11).val(); } catch (e) { LOG += `caught ${e} `; } return 42; }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~11 ~1 caught boom1 42"},
                {"behind_the_results_conversion", R"JAI(
                    W f() { try { return make(1).val(); } catch (e) { LOG += `caught ${e} `; } return W(42); }
                    W r = f(); `${LOG}${r.v}`;
                )JAI", "W10 ~1 caught boom1 W42 42"},
                {"a_loop_goes_on", R"JAI(
                    int f() { for (int i = 8; i < 12; ++i) { try { return make(i).val(); } catch (e) { LOG += `caught ${e} `; } } return 42; }
                    int r = f(); `${LOG}${r}`;
                )JAI", "~8 caught boom8 ~9 caught boom9 ~10 100"},
                {"a_coroutine", R"JAI(
                    coroutine int g() { yield 5; try { return make(1).val(); } catch (e) { LOG += `caught ${e} `; } return 42; }
                    auto c = g(); c.next(); int r = c.next(); `${LOG}${r}`;
                )JAI", "~1 caught boom1 42"},
            });
        });
        test("a_refused_calls_arguments_die_last_made_first", [this]() {
            // a parameter that refuses, a conversion that throws, an argument that raises, a wrong count: whatever was bound by then
            const std::string prelude = R"JAI(string L = ""; void say(string s) { L += s + " "; } int boom() { throw "boom"; return 0; } array<var> v = ["text", 5]; )JAI"
                R"JAI(class P { int n = 0; P(int i) { n = i; } P(const P& o) { n = o.n; say(`copy${n}`); } ~P() { say(`~${n}`); } } shared_ptr<P> make(int i) { return make_shared<P>(i); } )JAI"
                R"JAI(class W { int w = 0; W(int a) { throw "conv"; } } void t(function<void()> f) { try { f(); say("ran"); } catch (e) { say("|"); } } )JAI";
            const std::vector<std::pair<std::string, std::string>> shapes = {   // the parameters, the arguments
                {"int c, const P& a, const P& b", "v[0], P(1), P(2)"},
                {"const P& a, int c, const P& b", "P(1), v[0], P(2)"},
                {"P a, P b, int c", "make(1), P(2), v[0]"},
                {"const P& a, W w, const P& b", "P(1), v[1], P(2)"},
                {"P a, const P& b, W w", "P(1), make(2), v[1]"},
                {"const P& a, P b, int c", "P(1), P(2), boom()"},
                {"const P& a", "P(1), P(2)"},
                {"const P& a, P b, int c", "P(1), P(2)"},
                {"P& a, const P& b", "P(1), P(2)"},
            };
            const std::vector<std::pair<std::string, std::string>> forms = {   // P the parameters, A the arguments
                {"void f(@P) { say(\"body\"); }", "var g = f; g(@A);"}, {"", "var g = [](@P) { say(\"body\"); }; g(@A);"},
                {"class C { void m(@P) { say(\"body\"); } } C c;", "var u = c; u.m(@A);"}, {"class C { void operator()(@P) { say(\"body\"); } } C c;", "var u = c; u(@A);"},
                {"class C { C(@P) { say(\"body\"); } }", "C made(@A);"}, {"class C { C(@P) { say(\"body\"); } }", "auto made = make_shared<C>(@A);"},
                {"class C { C(@P) { say(\"body\"); } } class D : C { D() : C(@A) { } }", "D made;"}, {"class C { C(@P) { say(\"body\"); } C() : this(@A) { } }", "C made;"}};
            const auto filled = [](std::string text, const std::pair<std::string, std::string>& shape) {
                for (size_t at = 0; (at = text.find('@', at)) != std::string::npos;) { text.replace(at, 2, text[at + 1] == 'P' ? shape.first : shape.second); }
                return text;
            };
            std::vector<std::pair<std::string, std::string>> programs;
            for (size_t f = 0; f < forms.size(); ++f) {
                for (size_t s = 0; s < shapes.size(); ++s) {
                    if ((f >= 4 && (s == 6 || s == 7)) || (s == 8 && f != 1)) { continue; }   // no constructor takes them, a load error; a T& only a lambda refuses a temporary
                    programs.emplace_back(filled(forms[f].first, shapes[s]) + " t([]() { " + filled(forms[f].second, shapes[s]) + " }); print(L);", "~2 ~1 | ");
                }
            }
            check_outputs(programs, prelude);
            // a handle's object is the parameter where a later argument is a variable, as where none is
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"void f(P a, int c) { say(\"body\"); } f(make(1), v[1]); print(L);", "body ~1 "},
                {"void f(P a, P b) { say(\"body\"); } P l(2); f(make(1), l); print(L);", "copy2 body ~2 ~1 "},
                {"void f(P a, P b, int c) { say(\"body\"); } f(make(1), make(2), v[1]); print(L);", "body ~2 ~1 "},
                {"class C { C(P a, int c) { say(\"body\"); } } C made(make(1), v[1]); print(L);", "body ~1 "},
            }, prelude);
        });
        test("a_raise_caught_in_its_frame_ends_the_try_bodys_temporaries", [this]() {
            // A statement's temporaries die with the statement, also when it raises and the same function catches: ahead of the handler's
            // body, the temporaries first, then the try's locals. A value a temporary held (a class value, a handle, a function value, an
            // array's elements, the array a read was guarded with, the element a failed accessor was read from) is not kept to the next
            // pass or to the frame's end. Each text is the interpreter's
            expect_rows(k_temps, {
                {"a_compound_operand", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"a_compound_onto_a_var", R"JAI(
                    int run(Gen& g, int k, int n) {
                        var acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"three_passes", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 3);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next ~3 ~30 caught next end returned"},
                {"in_a_method_body", R"JAI(
                    class W {
                        int acc = 0;
                        int run(Gen& g, int n) {
                            for (int i = 0; i < n; ++i) {
                                try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                                LOG = LOG + "next ";
                            }
                            LOG = LOG + "end ";
                            return acc;
                        }
                    }
                    Gen gen; W w;
                    w.run(gen, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"in_a_lambda_body", R"JAI(
                    Gen gen;
                    auto run = [](Gen& g, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    };
                    run(gen, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"in_a_grafted_callee", R"JAI(
                    int inner(Gen& g) {
                        int acc = 0;
                        acc |= g.make() * 10;
                        LOG = LOG + "unreached ";
                        return acc;
                    }
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc += inner(g); } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"a_callee_with_its_own_try", R"JAI(
                    int safe(Gen& g) {
                        int acc = 0;
                        try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "inner "; }
                        return acc;
                    }
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc += safe(g); acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 inner ~2 ~20 caught next ~3 ~30 inner ~4 ~40 caught next end returned"},
                {"the_compounds_operator_throws", R"JAI(
                    class Acc {
                        int n = 0;
                        Acc operator+(Tok t) { if (t.id > 0) { throw "operator threw"; } return this; }
                    }
                    int run(Gen& g, int n) {
                        var acc = Acc();
                        for (int i = 0; i < n; ++i) {
                            try { acc += g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"in_a_catch_block", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { try { acc += g.boom(); } catch (inner) { LOG = LOG + "inner "; acc |= g.make() * 10; } } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "inner ~1 ~10 caught next inner ~2 ~20 caught next end returned"},
                {"a_rethrow_from_the_handler", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { try { acc |= g.make() * 10; } catch (inner) { LOG = LOG + "inner "; throw; } } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 inner caught next ~2 ~20 inner caught next end returned"},
                {"a_throw_of_another_value_from_the_handler", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { try { acc |= g.make() * 10; } catch (inner) { LOG = LOG + "inner "; acc |= g.make() * 100; } } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 inner ~2 ~200 caught next ~3 ~30 inner ~4 ~400 caught next end returned"},
                {"scalar_temps_after_the_catch", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0; int m = 3;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            acc = acc + i * m + k * m; LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"it_does_not_live_to_the_frames_end", R"JAI(
                    int run(Gen& g, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            if (i == 0) { try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; } }
                            acc += i;
                            LOG = LOG + "pass ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, 3);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught pass pass pass end returned"},
                {"a_handle_is_not_held", R"JAI(
                    class Ref { shared_ptr<Tok> p = null; Ref(shared_ptr<Tok> q) { p = q; } Ref operator*(int k) { return Ref(p); } }
                    shared_ptr<Tok> H = make_shared<Tok>(500);
                    class Src { int c = 0; Ref wrap() { c = c + 1; return Ref(H); } }
                    Src SRC;
                    int run(Src& s, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= s.wrap() * 10; } catch (e) { LOG = LOG + "caught:" + to_string(H.use_count()) + " "; }
                            LOG = LOG + "next:" + to_string(H.use_count()) + " ";
                        }
                        LOG = LOG + "end:" + to_string(H.use_count()) + " ";
                        return acc;
                    }
                    run(SRC, 2);
                    LOG = LOG + "returned:" + to_string(H.use_count());
                    LOG;
                )JAI",
                 "caught:1 next:1 caught:1 next:1 end:1 returned:1"},
                {"a_switch_subject_whose_body_throws", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { switch (g.make()) { default: acc += g.boom(); } } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 caught next ~2 caught next end returned"},
                {"a_switch_around_a_try", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            switch (g.make()) { default: try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; } LOG = LOG + "after "; acc = acc + k * 3 + i; LOG = LOG + "late "; }
                            LOG = LOG + "out ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~2 ~20 caught after late ~1 out ~4 ~40 caught after late ~3 out end returned"},
                {"an_element_store_fails", R"JAI(
                    POOL.push(Tok(60)); POOL.push(Tok(61));
                    LOG = "";
                    int run(Gen& g, int k, int n, array<Tok>& a) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { a[k + 100] = g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2, POOL);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"a_read_after_a_call_fails", R"JAI(
                    POOL.push(Tok(60)); POOL.push(Tok(61));
                    LOG = "";
                    int run(Gen& g, int k, int n, array<Tok>& a) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc ^= fresh() - a[k + 100]; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2, POOL);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~101 caught next ~102 caught next end returned"},
                {"the_temp_then_the_trys_local", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { Tok held = g.make(); acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~2 ~20 ~1 caught next ~4 ~40 ~3 caught next end returned"},
                {"the_temp_then_the_trys_local_in_a_grafted_callee", R"JAI(
                    int inner(Gen& g) {
                        int acc = 0;
                        Tok held = g.make();
                        acc |= g.make() * 10;
                        return acc;
                    }
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc += inner(g); } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~2 ~20 ~1 caught next ~4 ~40 ~3 caught next end returned"},
                {"a_local_declared_after_the_statement_that_raised_is_not_there", R"JAI(
                    int run(Gen& g, int k, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= g.make() * 10; Tok late = g.make(); } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    Gen gen;
                    run(gen, -1, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught next ~2 ~20 caught next end returned"},
                {"a_coroutine_dropped_in_its_catch_and_one_run_to_its_end", R"JAI(
                    coroutine int steps(Gen g) {
                        int acc = 0;
                        var src = g;
                        try { acc |= src.make() * 10; } catch (e) { LOG = LOG + "caught "; yield 1; LOG = LOG + "resumed "; }
                        LOG = LOG + "after ";
                        yield 2;
                        return 0;
                    }
                    Gen gen;
                    {
                        auto co = steps(gen);
                        int a = co.next();
                        LOG = LOG + "took ";
                    }
                    LOG = LOG + "dropped ";
                    auto whole = steps(gen);
                    while (!whole.done()) { whole.next(); LOG = LOG + "step "; }
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught took dropped ~1 ~10 caught step resumed after step step returned"},
                {"an_element_store_of_a_string_fails", R"JAI(
                    array<string> NAMES = ["a", "b"];
                    int run(Gen& g, int k, int n, array<string>& a) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { a[k + 100] = g.name() + "x"; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + a[i] + " ";
                        }
                        return acc;
                    }
                    Gen gen;
                    run(gen, -1, 2, NAMES);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "caught a caught b returned"},
                {"an_array_of_class_values", R"JAI(
                    class Bag { int id = 0; Bag(int i) { id = i; } array<Tok> operator*(int k) { array<Tok> r = [Tok(id * k), Tok(id * k + 1)]; return r; } }
                    class Src { int c = 0; Bag bag() { c = c + 1; return Bag(c); } }
                    Src SRC;
                    int run(Src& s, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= s.bag() * 10; } catch (e) { LOG = LOG + "caught "; }
                            LOG = LOG + "next ";
                        }
                        LOG = LOG + "end ";
                        return 0;
                    }
                    run(SRC, 2);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~11 ~10 caught next ~21 ~20 caught next end returned"},
                {"a_function_value_over_a_handle", R"JAI(
                    shared_ptr<Tok> H = make_shared<Tok>(500);
                    class Fn { int id = 0; function<int()> operator*(int k) { shared_ptr<Tok> q = H; return [q]() { return q.id; }; } }
                    class Src { int c = 0; Fn fn() { c = c + 1; return Fn(); } }
                    Src SRC;
                    int run(Src& s, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc |= s.fn() * 10; } catch (e) { LOG = LOG + "caught:" + to_string(H.use_count()) + " "; }
                            LOG = LOG + "next:" + to_string(H.use_count()) + " ";
                        }
                        LOG = LOG + "end:" + to_string(H.use_count()) + " ";
                        return acc;
                    }
                    run(SRC, 2);
                    LOG = LOG + "returned:" + to_string(H.use_count());
                    LOG;
                )JAI",
                 "caught:1 next:1 caught:1 next:1 end:1 returned:1"},
                {"an_index_guard_snapshot_in_a_loop_inside_the_try", R"JAI(
                    array<int> IDX = [0, 1, 99];
                    int run(array<int>& idx, int n) {
                        int acc = 0;
                        try {
                            for (int i = 0; i < n; ++i) { acc += POOL[idx[i]].val(); LOG = LOG + "read "; }
                        } catch (e) { LOG = LOG + "caught "; POOL = []; LOG = LOG + "emptied "; }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    POOL.push(Tok(70)); POOL.push(Tok(71));
                    LOG = "";
                    run(IDX, 3);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "read read caught ~71 ~70 emptied end returned"},
                {"an_index_guard_snapshot_with_the_try_inside_the_loop", R"JAI(
                    array<int> IDX = [0, 1, 99, 0];
                    int run(array<int>& idx, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            try { acc += POOL[idx[i]].val(); LOG = LOG + "read "; }
                            catch (e) { LOG = LOG + "caught "; POOL = []; LOG = LOG + "emptied "; }
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    POOL.push(Tok(70)); POOL.push(Tok(71));
                    LOG = "";
                    run(IDX, 4);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "read read caught ~71 ~70 emptied caught emptied end returned"},
                {"a_guarded_read_on_each_side_of_a_try", R"JAI(
                    array<int> IDX = [0, 1, 0];
                    int run(Gen& g, array<int>& idx, int n) {
                        int acc = 0;
                        for (int i = 0; i < n; ++i) {
                            acc += POOL[idx[i]].val();
                            try { acc |= g.make() * 10; } catch (e) { LOG = LOG + "caught "; }
                            acc += POOL[idx[i]].val() * 2;
                            LOG = LOG + to_string(acc) + " ";
                        }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    POOL.push(Tok(70)); POOL.push(Tok(71));
                    LOG = "";
                    Gen gen;
                    run(gen, IDX, 3);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "~1 ~10 caught 210 ~2 ~20 caught 423 ~3 ~30 caught 633 end returned"},
                {"an_elements_accessor_fails", R"JAI(
                    class Part {
                        int id = 0;
                        Part() {}
                        Part(int i) { id = i; }
                        ~Part() { LOG = LOG + "~" + to_string(id) + " "; }
                        int _get_w() { return 100 / (id - 71); }
                    }
                    array<Part> PARTS = [];
                    int run(int n) {
                        int acc = 0;
                        try {
                            for (int i = 0; i < n; ++i) { acc += PARTS[i].w; LOG = LOG + "read "; }
                        } catch (e) { LOG = LOG + "caught "; PARTS = []; LOG = LOG + "emptied "; }
                        LOG = LOG + "end ";
                        return acc;
                    }
                    PARTS.push(Part(70)); PARTS.push(Part(71)); PARTS.push(Part(72));
                    LOG = "";
                    run(3);
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "read caught ~72 ~71 ~70 emptied end returned"},
                {"a_coroutine_suspended_in_a_try_body_then_raising_and_one_dropped_there", R"JAI(
                    coroutine int steps(Gen g) {
                        int acc = 0;
                        var src = g;
                        try {
                            switch (src.make()) { default: LOG = LOG + "in "; yield 1; LOG = LOG + "resumed "; }
                            acc |= src.make() * 10;
                            LOG = LOG + "unreached ";
                        } catch (e) { LOG = LOG + "caught "; }
                        LOG = LOG + "after ";
                        yield 2;
                        return 0;
                    }
                    Gen gen;
                    {
                        auto co = steps(gen);
                        int a = co.next();
                        LOG = LOG + "took ";
                    }
                    LOG = LOG + "dropped ";
                    auto whole = steps(gen);
                    while (!whole.done()) { whole.next(); LOG = LOG + "step "; }
                    LOG = LOG + "returned";
                    LOG;
                )JAI",
                 "in took ~1 dropped in step resumed ~1 ~2 ~20 caught after step step returned"},
            });
        });
    }

    // the frames of the first error a program raises, as the engine's stack trace lists them
    static std::string trace_frames(const std::string& text) {
        std::string result;
        size_t at = 0;
        while ((at = text.find("at ", at)) != std::string::npos) {
            const size_t end = text.find('\n', at);
            result += text.substr(at, end == std::string::npos ? std::string::npos : end - at) + ";";
            if (end == std::string::npos) { break; }
            at = end;
        }
        return result;
    }

    static constexpr const char* k_family = R"(
        class Base { int a = 1; Base() {} ~Base() { LOG = LOG + "B"; } }
        class D1 : Base { int d1 = 2; Token t1 = Token("t"); D1() {} ~D1() { LOG = LOG + "1"; } }
        class D2 : Base { int d2 = 3; D2() {} ~D2() { LOG = LOG + "2"; } }
    )";
};

}

using destructor_timing_tests = jai::foundry::tests::destructor_timing_tests;
FOUNDRY_REGISTER(destructor_timing_tests)
