// const (docs/site/guide/03-value-semantics.html "const: set once, then only read"): declarations, parameters, class constants, C++'s top-level rule (deep through values, stopping at
// handles), the load-time diagnostics and the run-time texts. Every test runs on whichever backend the runner selected
// (--backend=vm for the vm); the interpreter is the oracle.

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {

struct run_result {
    std::string output;
    std::string error;
};

run_result run(const std::string& source) {
    auto e = make_engine();
    stdlib::register_all(*e);
    auto out = std::make_shared<std::ostringstream>();
    e->set_output_stream(out);
    run_result r;
    try {
        e->execute(source);
    } catch (const std::exception& ex) {
        r.error = ex.what();
    }
    r.output = out->str();
    return r;
}

bool contains(const std::string& haystack, std::string_view needle) { return haystack.find(needle) != std::string::npos; }

#define CHECK_ERROR(source, needle) do { const auto r_ = run(source); check_true(contains(r_.error, needle), std::string(source) + " -> " + r_.error); } while (0)

// A class with parts of every kind, methods that hand one back by reference, and functions that write or read what they are given
constexpr const char* k_parts = R"JS(
class P { int w = 1; void grow() { w += 1; } }
class M {
    string s = "ab"; array<int> xs = [1, 2]; shared_ptr<P> h = make_shared<P>();
    void grow() { s += "g"; }
    void put_in(array<int>& t) { t.push(9); }
    int size() { return xs.size(); }
    M& self() { return this; }
    string& text() { return s; }
    array<int>& list() { return xs; }
    shared_ptr<P>& handle() { return h; }
    P& held() { return h; }
}
M gm;
void add(string& t) { t += "x"; }
void look(string& t) { print(t); }
void keep(shared_ptr<P> x) { x.w = 4; }
void grow_one(M& t) { t.grow(); }
int total(M& t) { return t.size(); }
)JS";

}   // namespace

class const_tests : public suite {
public:
    const_tests() : suite("Const") {}

    void forge_tests() override {
        // An enum's value read with a dot and called, or a const map's key read so, writes nothing: the text is the call's, not the
        // const rule's, at load and at run time
        test("a_call_of_an_enum_value_or_a_map_key_is_no_write", [this]() {
            CHECK_ERROR("enum Lvl { low, high } print(Lvl.high(1));", "error: cannot call 'high': it is an int, not a function");
            CHECK_ERROR("namespace ns { enum Lvl { low, high } } print(ns::Lvl.high(1));", "error: cannot call 'high': it is an int, not a function");
            CHECK_ERROR("const map<string, int> cm = {\"high\": 2}; print(cm.high(1));", "error: map has no member 'high'; read the key as [\"high\"]");
            const auto lvl = run("enum Lvl { low, high } print(Lvl.high(1));");
            check_false(contains(lvl.error, "is const"), lvl.error);
            const auto at_run = run(R"JS(
                [[warn_mode]];
                enum Lvl { low, high }
                const var cm = {"high": 2};
                try { print(Lvl.high(1)); } catch (e) { print(e); }
                try { print(Lvl::high(1)); } catch (e) { print(e); }
                try { print(cm.high(1)); } catch (e) { print(e); }
                print(Lvl.high, " ", Lvl.size(), " ", cm.size());
            )JS");
            check_eq(std::string(""), at_run.error);
            check_eq(std::string("Cannot call 'high': it is an int, not a function\nCannot call 'high': it is an int, not a function\n"
                                 "map has no member 'high'; read the key as [\"high\"]\nhigh 2 1\n"), at_run.output);
        });

        // ------------------------------------------------------------------ declarations
        test("const_reads_like_a_variable", [this]() {
            const auto r = run(R"JS(
                const int a = 4;
                const b = a * 2;
                const string s = "hi";
                function f() { const int x = 1; return x + a; }
                print(a, " ", b, " ", s, " ", f());
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("4 8 hi 5\n"), r.output);
        });

        test("store_to_a_const_is_a_load_error", [this]() {
            CHECK_ERROR("const int a = 1; a = 2;", "cannot assign to const 'a'");
            CHECK_ERROR("function f() { const int a = 1; a += 2; return a; } f();", "cannot assign to const 'a'");
            CHECK_ERROR("function f() { const int a = 1; a++; return a; } f();", "cannot assign to const 'a'");
            CHECK_ERROR("function f() { const int a = 1; --a; return a; } f();", "cannot assign to const 'a'");
        });

        test("store_to_a_const_raises_at_run_time", [this]() {
            const auto r = run(R"JS([[warn_mode]];
                function f() { const int a = 1; try { a = 2; } catch (e) { print("caught: ", e); } return a; }
                print(f());
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("caught: Cannot assign to 'a': it is read-only\n1\n"), r.output);
        });

        test("const_needs_an_initializer", [this]() {
            CHECK_ERROR("const int a;", "const 'a' needs an initializer");
            CHECK_ERROR("function f() { const x; }", "const 'x' needs an initializer");
            check_eq(std::string(""), run("class P { int x = 3; } const P p; print(p.x);").error);
        });

        test("javascript_spelling_is_const_auto", [this]() {
            const auto r = run("const xs = [1, 2]; xs.push(3);");
            check_true(contains(r.error, "cannot call 'push' on 'xs': 'xs' is const and 'push' changes it"), r.error);
        });

        test("builtin_methods_write_a_const_as_the_reference_states", [this]() {
            // the reference's effect column decides: a reading method loads on a const, a mutator is an error, and a method that
            // hands the elements to a callback reads unless the callback writes through the reference its element binds
            const auto r = run(R"JS(
                const array<int> xs = [1, 2, 3, 4];
                bool big(int x) { return x > 2; }
                int total = 0;
                xs.for_each([&](int x) { total += x; });
                xs.for_each([](int& x) { total += x; });
                print(xs.reduce((a, b) => a + b, 0), " ", xs.some(x => x > 3), " ", xs.every(big), " ", xs.find_index(x => x == 3), " ", xs.find(x => x > 1));
                print(total, " ", array::map(xs, x => x * 2), " ", xs);
                const string s = "abc";
                print(s.is_valid_utf8(), " ", s.to_bytes().size(), " ", s.find("b"));
                class C { }
                const shared_ptr<C> h = new C();
                print(same_object(h, h), " ", h.cpp_ref_count() > 0);
                int sum(array<int>& v) { return v.reduce((a, b) => a + b, 0); }
                print(sum([5, 6]));
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("10 true false 2 2\n20 [2, 4, 6, 8] [1, 2, 3, 4]\ntrue 3 1\ntrue true\n11\n"), r.output);
            CHECK_ERROR("const array<int> xs = [1, 2]; xs.slice(1);", "cannot call 'slice' on 'xs': 'xs' is const and 'slice' changes it");
            CHECK_ERROR("const array<int> xs = [1, 2]; xs.find([](int& x) { x = 0; return true; });", "'xs' is const and 'find' changes it");
            CHECK_ERROR("const array<int> xs = [1, 2]; xs.for_each([](int& x) { x += 1; });", "'xs' is const and 'for_each' changes it");
            CHECK_ERROR("void zero(int& x) { x = 0; } const array<int> xs = [1, 2]; xs.for_each(zero);", "'xs' is const and 'for_each' changes it");
            CHECK_ERROR("void clear_all(array<int>& v) { v.for_each([](int& x) { x = 0; }); } clear_all([1]);", "'clear_all' writes through parameter 'v'");
            const auto held = run(R"JS(
                const array<int> xs = [1, 2];
                function bump = [](int& x) { x += 1; };
                try { xs.for_each(bump); } catch (e) { print(e); }
                print(xs);
            )JS");
            check_eq(std::string(""), held.error);
            check_eq(std::string("Cannot call 'for_each' on 'xs': 'xs' is const and 'for_each' changes it\n[1, 2]\n"), held.output);
        });

        // ------------------------------------------------------------------ deep through values
        test("a_const_value_is_deeply_read_only", [this]() {
            CHECK_ERROR("const array<int> a = [1, 2]; a[0] = 5;", "cannot assign to 'a[0]': 'a' is const");
            CHECK_ERROR("const map<string, int> m = {\"k\": 1}; m[\"k\"] = 2;", "'m' is const");
            CHECK_ERROR("class P { int x = 0; } const P p; p.x = 1;", "cannot assign to 'p.x': 'p' is const");
            CHECK_ERROR("class P { array<int> xs = []; } const P p; p.xs.push(1);", "'p' is const and 'push' changes it");
            CHECK_ERROR("const string s = \"ab\"; s += \"c\";", "cannot assign to const 's'");
        });

        test("methods_that_write_their_receiver", [this]() {
            const char* cls = R"JS(
                class Counter {
                    int n = 0;
                    void bump() { n += 1; }
                    void bump_twice() { bump(); bump(); }
                    int read() { return n; }
                    int bumped() { bump(); return 0; }
                    int by_default(int again = bumped()) { return again > 0 ? by_default() : n; }
                    int down(int again = 3) { return again > 0 ? down(again - 1) : down_to(n); }
                    int down_to(int to = 0) { return to; }
                }
            )JS";
            check_eq(std::string("0\n"), run(std::string(cls) + "const Counter c; print(c.read());").output);
            check_eq(std::string("0 0\n"), run(std::string(cls) + "const Counter c; print(`${c.down()} ${c.down(1)}`);").output);
            CHECK_ERROR(std::string(cls) + "const Counter c; c.by_default(1);", "'by_default' writes its receiver");
            CHECK_ERROR(std::string(cls) + "const Counter c; c.bump();", "'c' is const and 'bump' writes its receiver");
            CHECK_ERROR(std::string(cls) + "const Counter c; c.bump_twice();", "'bump_twice' writes its receiver");
        });

        // super::name(...) is a call on the same object of the method the base of the class the code is written in has: judged as bare name() and
        // this.name() are, the base's own calls by the object's class. Let through before, the const's field changed
        test("a_base_method_called_with_super_writes_the_receiver", [this]() {
            const std::string cls = R"JS(
                class Layer {
                    int n = 1;
                    array<int> xs = [];
                    void bump() { n += 1; }
                    int lum() { return n; }
                    void touch() { }
                    void poke() { }
                    void prod() { poke(); }
                    void fill(array<int>& into) { into.push(1); }
                    Layer& self() { return this; }
                }
                class Glass : Layer {
                    void bump() override { super::bump(); }
                    int lum() override { return super::lum() * 2; }
                    void touch() override { super::bump(); }
                    void poke() override { n += 1; }
                    void twice() { super::bump(); super::bump(); }
                    void outer() { twice(); }
                    void in_lambda() { auto f = [this]() { super::bump(); }; f(); }
                    void prods() { super::prod(); }
                    void fills() { super::fill(xs); }
                    void handed() { super::self().n = 4; }
                    int operator-(int by) { super::bump(); return n - by; }
                    int looks() { return super::self().n; }
                    int fills_its_own() { array<int> mine = []; super::fill(mine); return mine.size(); }
                }
                class Pane : Glass { }
                class Deep : Pane {
                    void bump() override { super::bump(); }
                    int lum() override { return super::lum() + 1; }
                }
            )JS";
            const auto reads = run(cls + "const Glass g; const Pane p; const Deep d; print(g.lum(), \" \", p.lum(), \" \", d.lum(), \" \", d.looks(), \" \", g.fills_its_own()); "
                                         "void f(const Layer& l) { l.touch(); print(l.lum()); } Layer plain; f(plain); void h(const var& w) { print(w.lum(), \" \", w.looks()); } h(g);");
            check_eq(std::string("2 2 3 1 1\n1\n2 1\n"), reads.output, reads.error);
            for (const char* method : { "bump", "touch", "twice", "outer", "in_lambda", "prods", "fills", "handed" }) {
                const std::string m(method);
                for (const char* object : { "Glass", "Pane", "Deep" }) {
                    CHECK_ERROR(cls + "const " + object + " g; g." + m + "();", "cannot call '" + m + "' on 'g': 'g' is const and '" + m + "' writes its receiver (line ");
                    CHECK_ERROR(cls + "void f(const " + object + "& g) { g." + m + "(); }", "cannot call '" + m + "' on 'g': 'g' is const and '" + m + "' writes its receiver (line ");
                    CHECK_ERROR(cls + "void f(const var& w) { w." + m + "(); } " + object + " g; f(g);", "Cannot call '" + m + "' on 'w': 'w' is const and '" + m + "' writes its receiver");
                }
                CHECK_ERROR(cls + "const array<Glass> gs = [Glass()]; gs[0]." + m + "();", "'gs' is const and '" + m + "' writes its receiver");
                check_eq(std::string("ran\n"), run(cls + "Deep g; g." + m + "(); print(\"ran\");").output, m);
            }
            CHECK_ERROR(cls + "const Glass g; int left = g - 1;", "cannot call 'operator-' on 'g': 'g' is const and 'operator-' writes its receiver");
            CHECK_ERROR(cls + "void f(const Layer& l) { l.touch(); } Layer plain; f(plain); Glass g; f(g);", "Cannot call 'touch' on 'l': 'l' is const and 'touch' writes its receiver");
        });

        // A mutable alias of the receiver or of a field (T&, auto&, var&, a range-for T&, an alias of an alias) is the receiver's storage
        // with the source's type, so a write through it writes the receiver as the direct spelling does: refused at load on a typed const
        // and when the call runs through a var. A class reference over a handle field names the handle's object, which no const owns, and
        // a local declared in a block shadows an alias only inside it (register O73)
        test("a_method_writing_its_receiver_through_an_alias_writes_it", [this]() {
            const char* cls = R"JS(
                class Other { int count = 0; }
                class World {
                    int count = 0;
                    array<int> xs = [1];
                    shared_ptr<Other> next = make_shared<Other>();
                    void c() { World& self = this; self.count++; }
                    void reset() { World& self = this; World fresh; self = fresh; }
                    void call_through() { World& self = this; self.c(); }
                    void push_through() { auto& self = this; self.xs.push(1); }
                    void field_alias() { int& n = this.count; n += 1; }
                    void var_alias() { var& self = this; self.count++; }
                    void chain_alias() { World& a = this; World& b = a; b.count += 2; }
                    void element_alias() { for (int& x : xs) { x += 1; } }
                    void after_block() { { int count = 0; count++; } count++; }
                    void after_shadow() { World& s = this; { World s; s.count = 7; } s.count++; }
                    void pointee() { Other& o = next; o.count = 5; }
                    void handle_field() { var& h = next; h.count = 6; }
                    void shadowed() { World& s = this; { World s; s.count = 7; } }
                    int read() { World& self = this; return self.count + next.count; }
                }
            )JS";
            const auto runs = run(std::string(cls) + "const World cw; cw.pointee(); cw.handle_field(); cw.shadowed(); print(cw.read()); "
                                                     "void f(const var& w) { w.pointee(); w.shadowed(); print(w.read()); } World t; f(t);");
            check_eq(std::string("6\n5\n"), runs.output, runs.error);
            for (const char* method : { "c", "reset", "call_through", "push_through", "field_alias", "var_alias", "chain_alias", "element_alias", "after_block", "after_shadow" }) {
                const std::string m(method);
                CHECK_ERROR(std::string(cls) + "const World cw; cw." + m + "();", "cannot call '" + m + "' on 'cw': 'cw' is const and '" + m + "' writes its receiver");
                CHECK_ERROR(std::string(cls) + "void f(const var& w) { w." + m + "(); } World t; f(t);", "Cannot call '" + m + "' on 'w': 'w' is const and '" + m + "' writes its receiver");
            }
        });

        // The method knows what a call runs that is a lambda written there, a variable nothing rebinds or a function its body declares, so a field given
        // to one that writes its T& is written as by a named function's. What only reads the field, writes a copy or may be another by then runs
        test("a_method_that_gives_its_field_to_a_lambda_writes_what_the_lambda_does", [this]() {
            const std::string cls = R"JS(
                void put(int& x) { x = 70; }
                void look(int& x) { print(x); }
                auto keeps = [](int& x) { x = 70; };
                class C {
                    int n = 1;
                    array<int> xs = [2, 1];
                    void local() { auto f = [](int& x) { x = 70; }; f(n); }
                    void element() { auto f = [](int& x) { x = 70; }; f(xs[0]); }
                    void in_a_var() { var f = [](int& x) { x = 70; }; f(n); }
                    void named() { function<void(int&)> f = put; f(n); }
                    void copied() { auto f = [](int& x) { x = 70; }; auto g = f; g(n); }
                    void whole() { auto f = [](C& x) { x.n = 70; }; f(this); }
                    void sorted() { auto f = [](array<int>& x) { x.sort(); }; f(xs); }
                    void two_down() { auto f = [](int& x) { put(x); }; f(n); }
                    void within() { auto f = [](int& x) { x = 70; }; auto g = [&]() { f(n); }; g(); }
                    void through() { auto f = [](int& x) { x = 70; }; auto g = [&](int& y) { f(y); }; g(n); }
                    void given_where_written() { [](int& x) { x = 70; }(n); }
                    void captured_where_written() { [&]() { n = 70; }(); }
                    void handed_back() { auto f = [](int& x) -> int& { return x; }; f(n) = 70; }
                    void captured_handed_back() { auto f = [&]() -> int& { return n; }; f() = 70; }
                    void declared() { void set(int& x) { x = 70; } set(n); }
                    void declared_by_name() { void set() { n = 70; } set(); }
                    void declared_recursive() { void set(int& x, int k) { if (k > 0) { set(x, k - 1); } else { x = 70; } } set(n, 2); }
                    void program_lambda() { keeps(n); }
                }
            )JS";
            for (const char* method : { "local", "element", "in_a_var", "named", "copied", "whole", "sorted", "two_down", "within", "through", "given_where_written", "captured_where_written",
                                        "handed_back", "captured_handed_back", "declared", "declared_by_name", "declared_recursive", "program_lambda" }) {
                const std::string m(method);
                CHECK_ERROR(cls + "const C o = C(); o." + m + "();", "cannot call '" + m + "' on 'o': 'o' is const and '" + m + "' writes its receiver (line ");
                CHECK_ERROR(cls + "void f(const C& o) { o." + m + "(); } C t; f(t);", "cannot call '" + m + "' on 'o': 'o' is const and '" + m + "' writes its receiver (line ");
                CHECK_ERROR(cls + "const var o = C(); o." + m + "();", "Cannot call '" + m + "' on 'o': 'o' is const and '" + m + "' writes its receiver");
                const auto plain = run(cls + "C o; o." + m + "(); print(\"ran\");");
                check_eq(std::string("ran\n"), plain.output, m + ": " + plain.error);
            }
            for (const char* body : { "{ auto f = [](int& x) { x = 70; }; f(k); }", "{ keeps(k); }", "{ [](int& x) { x = 70; }(k); }", "{ void set(int& x) { x = 70; } set(k); }" }) {
                CHECK_ERROR(cls + "void m(int& k) " + body + " const var part = [1]; m(part[0]);", "to parameter 'k' of 'm': 'm' writes through it");
            }
            const std::string readers = R"JS(
                void put(int& x) { x = 70; }
                void look(int& x) { print(x); }
                class C {
                    int n = 1;
                    array<int> xs = [2, 3];
                    void local() { auto f = [](int& x) { print(x); }; f(n); }
                    void named() { function<void(int&)> f = look; f(n); }
                    void hides() { auto put = [](int& x) { print(x); }; put(n); }
                    void counts() { int k = 0; auto f = [&](int& x) { k += x; }; f(n); print(k); }
                    void its_own() { auto f = [](array<int>& x) { x.push(1); }; array<int> mine = xs; f(mine); print(mine.size()); }
                    void by_value() { auto f = [](int x) { x = x + 1; print(x); }; f(n); }
                    void assigned() { function<void(int&)> f = put; f = look; f(n); }
                    void declared() { void put(int& x) { print(x); } put(n); }
                    void handed_back() { auto f = [](int& x) -> int& { return x; }; print(f(n)); }
                    void each() { auto f = [](int& x) { print(x); }; xs.for_each(f); }
                    void each_of(function<void(int)> f) { f(n); xs.for_each(f); }
                }
            )JS";
            const std::string calls = "o.local(); o.named(); o.hides(); o.counts(); o.its_own(); o.by_value(); o.assigned(); o.declared(); o.handed_back(); o.each(); o.each_of([](int x) { print(x); }); print(o.n, o.xs);";
            for (const std::string& object : { "const C o = C(); " + calls, "const var o = C(); " + calls, "void f(const C& o) { " + calls + " } C t; f(t);", "void f(const var& o) { " + calls + " } C t; f(t);" }) {
                const auto reads = run(readers + object);
                check_eq(std::string("1\n1\n1\n1\n3\n2\n1\n1\n1\n2\n3\n1\n2\n3\n1[2, 3]\n"), reads.output, object + reads.error);
            }
        });

        // A variable of the program's or of a namespace's is asked for what it holds when the method runs, however often that changes between two calls
        test("a_method_that_gives_its_field_to_a_programs_variable_is_judged_by_what_that_holds", [this]() {
            const std::string given = R"JS(
                void put(int& x) { x = 70; }
                void look(int& x) { print(x); }
                function<void(int&)> f = look;
                namespace N { function<void(int&)> f = look; }
                class C { int n = 1; void m() { f(n); } void two() { m(); } void in_space() { N::f(n); } }
                const C typed = C();
                const var held = C();
                const var part = [1];
                void on(int& k) { f(k); }
                void tries(function<void()> t) { try { t(); } catch (e) { print("raised"); } }
                void all() {
                    tries([]() { typed.m(); });
                    tries([]() { typed.two(); });
                    tries([]() { held.m(); });
                    tries([]() { held.in_space(); });
                    tries([]() { on(part[0]); });
                }
            )JS";
            const std::string ran = "1\n1\n1\n1\n1\n", raised = "raised\nraised\nraised\nraised\nraised\n";
            const auto r = run(given + "all(); f = put; N::f = put; all(); all(); f = look; N::f = look; all(); f = [](int& x) { x = 5; }; N::f = f; all(); "
                                       "f = [](int& x) { print(x); }; N::f = f; all(); print(typed.n, held.n, part);");
            check_eq(ran + raised + raised + ran + raised + ran + "11[1]\n", r.output, r.error);
            CHECK_ERROR(given + "f = put; held.m();", "Cannot call 'm' on 'held': 'held' is const and 'm' writes its receiver");
            CHECK_ERROR(given + "f = put; on(part[0]);", "Cannot pass 'part[0]' of const 'part' to parameter 'k' of 'on': 'on' writes through it");
        });

        // array::map, array::filter and map::filter hand the container's own elements to the callback, as for_each does
        test("a_namespace_transforms_callback_writes_no_element_of_a_const", [this]() {
            const std::string given = R"JS(
                int bump(int& x) { x += 10; return x; }
                int look(int& x) { return x + 1; }
                function<int(int&)> made(bool writes) { if (writes) { return [](int& x) { x += 10; return x; }; } return [](int& x) { return x + 1; }; }
                class P { int hp = 1; }
                class C { array<int> xs = [1, 2]; void writes() { auto y = array::map(xs, [](int& x) { x += 1; return x; }); } int reads() { return array::map(xs, look)[1]; } }
                const array<int> xs = [1, 2];
                const map<string, int> m = {"a": 1};
                const map<string, array<int>> lists = {"a": [1]};
                const var vs = [3, 4];
                const var vm = {"a": 1};
                const array<P> ps = [P()];
                const array<shared_ptr<P>> handles = [new P()];
                const C c = C();
            )JS";
            for (const auto& [call, text] : std::initializer_list<std::pair<const char*, const char*>>{
                     { "auto y = array::map(xs, [](int& x) { x += 1; return x; });", "cannot call 'array::map' on 'xs': 'xs' is const and 'array::map' changes it" },
                     { "auto y = array::map(xs, bump);", "cannot call 'array::map' on 'xs': 'xs' is const and 'array::map' changes it" },
                     { "auto y = array::filter(xs, [](int& x) { x += 1; return true; });", "cannot call 'array::filter' on 'xs': 'xs' is const and 'array::filter' changes it" },
                     { "auto y = map::filter(m, [](string k, int& x) { x += 1; return true; });", "cannot call 'map::filter' on 'm': 'm' is const and 'map::filter' changes it" },
                     { "auto y = map::filter(lists, [](string k, array<int>& x) { x.push(2); return true; });", "'lists' is const and 'map::filter' changes it" },
                     { "auto y = array::map(lists[\"a\"], bump);", "'lists' is const and 'array::map' changes it" },
                     { "auto y = array::map(ps, [](auto& p) { p.hp = 5; return 1; });", "'ps' is const and 'array::map' changes it" },
                     { "auto y = array::map(handles, [](auto& p) { p = new P(); return 1; });", "'handles' is const and 'array::map' changes it" },
                     { "auto y = array::map(c.xs, bump);", "cannot call 'array::map' on 'c.xs': 'c' is const and 'array::map' changes it" },
                     { "c.writes();", "cannot call 'writes' on 'c': 'c' is const and 'writes' writes its receiver" },
                     { "void on(const array<int>& p) { auto y = array::map(p, bump); }", "'p' is const and 'array::map' changes it" },
                     { "void on(array<int>& p) { auto y = array::map(p, bump); } on(xs);", "'on' writes through parameter 'p' (line " } }) {
                CHECK_ERROR(given + call, text);
            }
            for (const char* call : { "array::map(vs, bump)", "array::map(vs, [](int& x) { x += 1; return x; })", "array::filter(vs, [](int& x) { x += 1; return true; })",
                                      "map::filter(vm, [](string k, int& x) { x += 1; return true; })", "array::map(xs, made(true))", "array::map(vs, made(true))", "array::map(xs, held)", "array::map(vs, held)" }) {
                const auto r = run(given + "auto held = made(true); try { print(" + call + "); } catch (e) { print(e); } print(xs, vs, vm);");
                check_true(r.error.empty() && r.output.starts_with("Cannot call '") && r.output.ends_with("changes it\n[1, 2][3, 4]{\"a\": 1}\n"), std::string(call) + ": " + r.output + r.error);
            }
            const auto reads = run(given + R"JS(
                auto held = made(false);
                print(array::map(xs, look), array::map(vs, look), array::map(xs, held), array::map(vs, held), array::map(xs, made(false)));
                print(array::filter(xs, [](int x) { x += 1; return x > 2; }), map::filter(m, [](string& k, int x) { k = "z"; x += 5; return x == 6; }), map::filter(vm, [](string k, int& x) { return x == 1; }));
                print(array::map(handles, [](auto& p) { p.hp += 4; return p.hp; }), handles[0].hp, c.reads());
                void reading(array<int>& p) { print(array::map(p, look), array::slice(p, 0, 1), array::concat(p, p)); }
                reading(xs);
                array<int> mine = [1, 2];
                print(array::map(mine, bump), mine, xs, m, vs, vm);
            )JS");
            check_eq(std::string("[2, 3][4, 5][2, 3][4, 5][2, 3]\n[2]{\"a\": 1}{\"a\": 1}\n[5]53\n[2, 3][1][1, 2, 1, 2]\n[11, 12][11, 12][1, 2]{\"a\": 1}[3, 4]{\"a\": 1}\n"), reads.output, reads.error);
        });

        // An element callback a variable holds is that variable's, not the function of its name, and one that hands its element on is asked what that does
        test("an_element_callback_of_a_const_is_the_one_the_name_reaches", [this]() {
            const auto r = run("void f(int& x) { x = 70; } void look(int& x) { print(x); } const array<int> xs = [1, 2]; const var vs = [3, 4]; "
                               "{ auto f = [](int x) { print(x); }; xs.for_each(f); vs.for_each(f); } { auto f = [](int& x) { look(x); }; xs.for_each(f); vs.for_each(f); } "
                               "vs.for_each([](int& x) { look(x); }); vs.for_each(look);");
            check_eq(std::string("1\n2\n3\n4\n1\n2\n3\n4\n3\n4\n3\n4\n"), r.output, r.error);
            const std::string given = "void f(int x) { print(x); } void put(int& x) { x = 70; } const array<int> xs = [1, 2]; const var vs = [3, 4]; ";
            for (const char* call : { "{ auto f = [](int& x) { x = 70; }; xs.for_each(f); }", "{ auto f = [](int& x) { put(x); }; xs.for_each(f); }" }) {
                CHECK_ERROR(given + call, "annot call 'for_each' on 'xs': 'xs' is const and 'for_each' ");
            }
            for (const char* call : { "{ auto f = [](int& x) { put(x); }; vs.for_each(f); }", "vs.for_each([](int& x) { put(x); });", "vs.for_each(put);" }) {
                CHECK_ERROR(given + call, "annot call 'for_each' on 'vs': 'vs' is const and 'for_each' ");
            }
        });

        // A write names a const when its path does: through a handle's reset(), a conditional's arm, an element a builtin hands back or what a
        // method returns by reference. Past a handle, in a copy or in another object it writes nothing of the const's
        test("a_write_of_a_part_of_a_const_is_refused_however_the_part_is_named", [this]() {
            const std::string given = std::string(k_parts) + "const M cm; const array<M> cms = [M(), M()]; const map<string, M> cmm = {\"k\": M()}; const shared_ptr<P> ch = make_shared<P>(); "
                "const weak_ptr<P> cw = ch; M m; shared_ptr<P> mh = ch; bool c = true; int i = 0; ";
            struct refused { const char* program; const char* said; };
            for (const refused& r : std::initializer_list<refused>{
                     {"ch.reset();", "cannot call 'reset' on 'ch': 'ch' is const and 'reset' changes it"},
                     {"ch.reset(make_shared<P>());", "cannot call 'reset' on 'ch': 'ch' is const and 'reset' changes it"},
                     {"cw.reset();", "cannot call 'reset' on 'cw': 'cw' is const and 'reset' changes it"},
                     {"cm.h.reset();", "cannot call 'reset' on 'cm.h': 'cm' is const and 'reset' changes it"},
                     {"cms[i].h.reset();", "cannot call 'reset' on 'cms[i].h': 'cms' is const and 'reset' changes it"},
                     {"void f(const M& p) { p.h.reset(); }", "cannot call 'reset' on 'p.h': 'p' is const and 'reset' changes it"},
                     {"(c ? ch : mh).reset();", "cannot call 'reset' on '(c ? ch : mh)': 'ch' is const and 'reset' changes it"},
                     {"(c ? cm : m).s += \"x\";", "cannot assign to '(c ? cm : m).s': 'cm' is const"},
                     {"(c ? m : cm).s = \"x\";", "cannot assign to '(c ? m : cm).s': 'cm' is const"},
                     {"(c ? cm : m).xs.push(2);", "cannot call 'push' on '(c ? cm : m).xs': 'cm' is const and 'push' changes it"},
                     {"(c ? cm : m).s.append(\"x\");", "cannot call 'append' on '(c ? cm : m).s': 'cm' is const and 'append' changes it"},
                     {"(c ? cms[0] : m).grow();", "'cms' is const and 'grow' writes its receiver"},
                     {"add((c ? cm : m).s);", "'add' writes through parameter 't'"},
                     {"string& r = (c ? cm : m).s;", "cannot bind 'r' (declared string&)"},
                     {"cast<string&>((c ? cm : m).s) = \"x\";", "to string&"},
                     {"string& f(M& p) { return (c ? cm : p).s; }", "from 'f' by reference"},
                     {"cm.self().s += \"x\";", "cannot assign to 'cm.self(...).s': 'cm' is const"},
                     {"cm.self().self().xs[0] = 5;", "'cm' is const"},
                     {"cm.self().xs.push(2);", "cannot call 'push' on 'cm.self(...).xs': 'cm' is const and 'push' changes it"},
                     {"cm.self().grow();", "'cm' is const and 'grow' writes its receiver"},
                     {"cm.handle().reset();", "'cm' is const and 'reset' changes it"},
                     {"cm.text() = \"x\";", "'cm' is const"},
                     {"add(cm.self().s);", "'add' writes through parameter 't'"},
                     {"M& r = cm.self();", "cannot bind 'r' (declared M&)"},
                     {"auto& r = cm.self(); r.s = \"x\";", "'r' is const"},
                     {"auto& r = (c ? cm : m); r.xs.push(2);", "cannot call 'push' on 'r.xs': 'r' is const and 'push' changes it"},
                     {"auto& r = cms.back(); r.text() = \"x\";", "'r' is const"},
                     {"auto& r = cm; add(r.text());", "'add' writes through parameter 't'"},
                     {"auto& r = cm.self(); auto& q = r.self(); q.grow();", "'q' is const and 'grow' writes its receiver"},
                     {"auto& r = cm.h; r.reset();", "'r' is const and 'reset' changes it"},
                     {"auto& r = cms; for (auto& e : r) { e.text() = \"x\"; }", "'e' is const"},
                     {"const array<array<M>> aa = [[M()]]; for (auto& e : aa.back()) { e.grow(); }", "'e' is const and 'grow' writes its receiver"},
                     {"for (auto& kv : cmm) { kv.second.text() = \"x\"; }", "'kv' is const"},
                     {"for (auto& [k, v] : cmm) { add(v.text()); }", "'add' writes through parameter 't'"},
                     {"auto& r = cmm; for (auto& [k, v] : r) { v.s = \"x\"; }", "'v' is const"},
                     {"const auto& r = m; r.s = \"x\";", "cannot assign to 'r.s': 'r' is const"},
                     {"const auto& r = (c ? m : gm).self(); r.text() = \"x\";", "'r' is const"},
                     {"const auto& r = m.xs; r.push(3);", "cannot call 'push' on 'r': 'r' is const and 'push' changes it"},
                     {"array<array<M>> aa = [[M()]]; for (const auto& e : aa.back()) { add(e.text()); }", "'add' writes through parameter 't'"},
                     {"cms.back().s += \"x\";", "'cms' is const"},
                     {"cms.first().grow();", "'cms' is const and 'grow' writes its receiver"},
                     {"cmm.get(\"k\").xs.push(2);", "'cmm' is const and 'push' changes it"},
                     {"cms.back().self().s.append(\"x\");", "'cms' is const and 'append' changes it"}}) {
                const std::string error = run(given + r.program).error;
                check_true(contains(error, "static check failed") && contains(error, r.said), std::string(r.program) + " -> " + error);
            }
            const auto r = run(given + R"JS(
                class Own { int got = 0; void reset(int a) { got = a; } }
                class Lent { M mine; M& self() { return gm; } M& either(bool b) { if (b) { return mine; } return gm; } M fresh() { return mine; } }
                const shared_ptr<Own> own = make_shared<Own>(); own.reset(4);
                const Lent lent; lent.self().s += "1"; lent.either(false).s.append("2"); lent.fresh().grow();
                ch.w = 5; ch.grow(); cm.h.w = 7; cm.held().w += 1; (c ? ch : mh).grow(); cms.back().h.grow();
                const M& r = cm.self(); auto& q = cms.back(); M l = cms.back(); l.s += "x"; auto e = (c ? cm : m); e.grow();
                shared_ptr<P> lh = ch; lh.reset(); (c ? m : gm).s += "3";
                print(own.got, " ", gm.s, " ", ch.w, " ", cm.h.w, " ", cms[1].h.w, " ", r.s, q.s, l.s, e.s, m.s, " ", lh == null, " ", (c ? cm : m).s, " ", cm.self().s.size(), " ", cms.back().s);
            )JS");
            check_eq(std::string("4 ab12 7 8 2 abababxabgab3 true ab 2 ab\n"), r.output, r.error);
            // a name for a handle the const holds writes the object, a copy its own
            const auto named = run(given + R"JS(
                const map<string, shared_ptr<P>> chm = {"k": make_shared<P>()}; const array<shared_ptr<P>> chs = [make_shared<P>()];
                auto& ah = cm.h; ah.w = 2; ah.grow(); auto& ar = cms; ar[0].h.grow(); for (auto& e : ar) { e.h.grow(); }
                for (auto& kv : chm) { kv.second.w = 5; kv.second.grow(); } for (auto& [k, v] : chm) { v.grow(); }
                auto& hr = chs.back(); hr.grow(); for (auto& e : chs) { e.grow(); } auto& am = cm.self(); M own = am; own.s += "x";
                const auto& mr = m.h; mr.w = 8; mr.grow(); const auto& r = m; r.h.grow(); P& p = m.h; const auto& sum = p.w + 1; print(mr.w, " ", r.size(), " ", sum);
                print(ah.w, " ", cms[0].h.w, " ", cms[1].h.w, " ", chm["k"].w, " ", chs[0].w, " ", own.s, " ", am.text(), am.xs.size(), am.size());
            )JS");
            check_eq(std::string("10 2 11\n3 3 2 7 3 abx ab22\n"), named.output, named.error);
        });

        // the same through a var, where the write raises when it runs
        test("a_write_of_a_part_of_a_const_var_raises_however_the_part_is_named", [this]() {
            const std::string given = std::string(k_parts) + "class PB { int w = 1; } class PD : PB { int got = 0; void reset() { got = 9; } } const var cv = M(); const var ch = make_shared<P>(); const var cvs = [M()]; "
                "const shared_ptr<PB> cb = make_shared<PB>(); const shared_ptr<PB> cd = make_shared<PD>(); const var hm = make_shared<M>(); class Box { M m; } const var cx = Box(); "
                "const var hs = [hm]; M m; bool c = true; const M cm; class Pair { M m; M& it() { return m; } } void both(string& a, string& b) { a += \"1\"; b += \"2\"; } "
                "class Put { void put(string& t) { t += \"x\"; } } class Skip : Put { void put(string& t) override { } } void put_by(Put& p) { p.put(cv.s); } Skip skip; "
                "void store_text(const auto& p) { p.text() = \"x\"; } void grow_self(const auto& p) { p.self().grow(); } void alias_text(const auto& p) { auto& t = p.text(); t = \"x\"; } void extend_text(const var& p) { p.text().append(\"x\"); } class Lent { string& text() { return gm.s; } } "
                "class Crew { array<M> ms = [M()]; array<shared_ptr<M>> hs = [make_shared<M>()]; Crew& it() { return this; } array<M>& all() { return ms; } array<shared_ptr<M>>& held() { return hs; } } ";
            struct raised { const char* program; const char* said; };
            for (const raised& r : std::initializer_list<raised>{
                     {"ch.reset();", "Cannot call 'reset' on 'ch': 'ch' is const and 'reset' changes it"},
                     {"cv.h.reset();", "Cannot call 'reset' on 'cv.h': 'cv' is const and 'reset' changes it"},
                     {"auto& r = cv.h; r.reset();", "Cannot call 'reset' on 'r': 'r' is const and 'reset' changes it"},
                     {"cb.reset();", "Cannot call 'reset' on 'cb': 'cb' is const and 'reset' changes it"},
                     {"cvs[0].s.append(\"x\");", "Cannot call 'append' on 'cvs[0].s': 'cvs' is const and 'append' changes it"},
                     {"cvs[0].grow();", "Cannot call 'grow' on 'cvs[0]': 'cvs' is const and 'grow' writes its receiver"},
                     {"(c ? cv : m).s += \"x\";", "Cannot assign to '(c ? cv : m).s': it is read-only ('cv' is const)"},
                     {"(c ? cv : m).xs.push(2);", "Cannot call 'push' on '(c ? cv : m).xs': 'cv' is const and 'push' changes it"},
                     {"cv.text() = \"x\";", "Cannot assign to 'cv.text(...)': it is read-only ('cv' is const)"},
                     {"cv.self().s += \"x\";", "Cannot assign to 'cv.self(...).s': it is read-only ('cv' is const)"},
                     {"cvs[0].text() += \"x\";", "Cannot assign to 'cvs[0].text(...)': it is read-only ('cvs' is const)"},
                     {"cv.text().append(\"x\");", "Cannot call 'append' on 'cv.text(...)': 'cv' is const and 'append' changes it"},
                     {"cvs.back().s = \"x\";", "Cannot assign to 'cvs.back(...).s': it is read-only ('cvs' is const)"},
                     {"cv.self().xs.push(2);", "Cannot call 'push' on 'cv.self(...).xs': 'cv' is const and 'push' changes it"},
                     {"add(cv.text());", "Cannot pass 'cv.text(...)' of const 'cv' to parameter 't' of 'add': 'add' writes through it"},
                     {"string& r = cv.text();", "Cannot bind 'r' (declared string&) to"},
                     {"store_text(cv);", "Cannot assign to 'p.text(...)': it is read-only ('p' is const)"},
                     {"extend_text(cv);", "Cannot call 'append' on 'p.text(...)': 'p' is const and 'append' changes it"},
                     {"cv.self().grow();", "Cannot call 'grow' on 'cv.self(...)': 'cv' is const and 'grow' writes its receiver"},
                     {"cvs.back().grow();", "Cannot call 'grow' on 'cvs.back(...)': 'cvs' is const and 'grow' writes its receiver"},
                     {"const var pair = Pair(); pair.it().grow();", "Cannot call 'grow' on 'pair.it(...)': 'pair' is const and 'grow' writes its receiver"},
                     {"cvs.back().self().grow();", "Cannot call 'grow' on 'cvs.back(...).self(...)': 'cvs' is const and 'grow' writes its receiver"},
                     {"grow_self(cv);", "Cannot call 'grow' on 'p.self(...)': 'p' is const and 'grow' writes its receiver"},
                     {"cv.self().self().grow();", "Cannot call 'grow' on 'cv.self(...).self(...)': 'cv' is const and 'grow' writes its receiver"},
                     {"cvs[0].self().self().self().s = \"x\";", "Cannot assign to 'cvs[0].self(...).self(...).self(...).s': it is read-only ('cvs' is const)"},
                     {"cv.self().list().push(3);", "Cannot call 'push' on 'cv.self(...).list(...)': 'cv' is const and 'push' changes it"},
                     {"cv.self().text() = \"x\";", "Cannot assign to 'cv.self(...).text(...)': it is read-only ('cv' is const)"},
                     {"const var crew = Crew(); crew.all().back().grow();", "Cannot call 'grow' on 'crew.all(...).back(...)': 'crew' is const and 'grow' writes its receiver"},
                     {"auto& r = cv.text(); r = \"x\";", "Cannot assign to 'r': it is read-only"},
                     {"auto& r = cv.self().xs; r.push(2);", "Cannot call 'push' on 'r': 'r' is const and 'push' changes it"},
                     {"auto& r = cvs[0].self(); r.text() = \"x\";", "Cannot assign to 'r.text(...)': it is read-only ('r' is const)"},
                     {"auto& r = cvs.back(); r.s += \"x\";", "Cannot assign to 'r.s': it is read-only ('r' is const)"},
                     {"auto& r = cvs.back(); auto& q = r.text(); add(q);", "Cannot pass const 'q' to parameter 't' of 'add': 'add' writes through it"},
                     {"for (auto& e : cv.list()) { e = 5; }", "Cannot assign to 'e': it is read-only"},
                     {"alias_text(cv);", "Cannot assign to 't': it is read-only"},
                     {"grow_one(cx.m);", "Cannot pass 'cx.m' of const 'cx' to parameter 't' of 'grow_one': 'grow_one' writes through it"},
                     {"add(cv.s);", "Cannot pass 'cv.s' of const 'cv' to parameter 't' of 'add': 'add' writes through it"},
                     {"both(m.s, cv.s);", "Cannot pass 'cv.s' of const 'cv' to parameter 'b' of 'both': 'both' writes through it"},
                     {"add((c ? cv : m).s);", "Cannot pass '(c ? cv : m).s' of const 'cv' to parameter 't' of 'add': 'add' writes through it"}}) {
                const auto got = run(given + "try { " + r.program + " print(\"ran\"); } catch (e) { print(e); } print(cv.s, cv.xs, cvs[0].s, ch == null, cv.h == null, cb == null);");
                check_true(got.error.empty() && contains(got.output, r.said) && contains(got.output, "\nab[1, 2]abfalsefalsefalse\n"), std::string(r.program) + " -> " + got.error + got.output);
            }
            const auto r = run(given + R"JS(
                hm.s += "1"; add(hm.s); hm.h.reset(); hm.grow(); (c ? hm : hm).s.append("2"); ch.w = 5; ch.grow(); cd.reset(); look(cv.s); put_by(skip); print(total(cx.m)); grow_one(hs[0]); add((c ? hm : hm).s);
                print(hm.s, " ", hm.h == null, " ", ch.w, " ", cd == null, " ", cv.s);
            )JS");
            check_eq(std::string("ab\n2\nab1xg2gx true 6 false ab\n"), r.output, r.error);
            // a handle's object, a getter that hands back no part of the const and a read run
            const auto through = run(given + "store_text(hm); extend_text(hm); hs[0].text() += \"1\"; cv.held().w = 7; const var lent = Lent(); lent.text() += \"2\"; extend_text(lent); "
                                             "print(hm.s, \" \", cv.h.w, \" \", gm.s, \" \", cv.text().size(), cv.text() + \"!\", cv.self().xs);");
            check_eq(std::string("xx1 7 ab2x 2ab![1, 2]\n"), through.output, through.error);
            const auto far = run(given + "const var crew = Crew(); crew.it().held().back().grow(); crew.it().it().held()[0].s += \"1\"; cv.self().self().h.w = 8; cv.self().self().handle().grow(); cv.self().held().w += 1; "
                                         "print(crew.hs[0].s, \" \", cv.h.w, \" \", cv.self().self().size(), crew.it().all().back().size());");
            check_eq(std::string("abg1 10 22\n"), far.output, far.error);
            // so does what an auto& names past a handle, what it names since the container changed, and a method some override of which only reads
            const auto named = run(given + "class Still { string s = \"s\"; Still& self() { return this; } void grow() { } } class Lazy : M { void grow() override { } } class Idle { M m = Lazy(); M& it() { return m; } } "
                "void last(const auto& p, var& all, var next) { auto& t = p.back(); all.push(next); t.s = \"y\"; } var all = [hm]; last(all, all, M()); "
                "auto& t = hm.text(); t = \"z\"; hm.self().grow(); grow_self(hm); auto& e = hs.back(); e.s += \"1\"; hs.back().grow(); const var still = Still(); still.self().grow(); "
                "const var idle = Idle(); idle.it().grow(); const var lent = Lent(); auto& o = lent.text(); o += \"3\"; print(hm.s, \" \", all[1].s, \" \", idle.m.s, \" \", gm.s);");
            check_eq(std::string("zgg1g ab ab ab3\n"), named.output, named.error);
            // a typed const beside it is refused at load all the same
            CHECK_ERROR(given + "both(cv.s, cm.s);", "'both' writes through parameter 'b'");
        });

        // What a var field holds decides whether a const's method writes the const through it: a container, a text or an object is the const's own, what
        // stands behind a handle is not. The answer is the object's, not its class's: one class holds either
        test("a_method_of_a_const_writes_no_value_its_var_field_holds", [this]() {
            const std::string given =
                "class P { int hp = 1; var in = [1]; void hit() { hp = 5; } int read() { return hp; } } void put(int& i) { i = 5; } void heal(P& p) { p.hp = 5; } void put_text(auto& t) { t.append(\"c\"); } auto lam = [](int& i, int v) { i = v; }; "
                "class C { var v; C(var given) : v(given) { } auto& part() { return v; } void low() { v[0] = 5; } ";
            const std::vector<std::string> array_writes = {
                "v[0] = 5;", "v[0] += 4;", "++v[0];", "v.push(5);", "put(v[0]);", "lam(v[0], 5);", "int k = 1; v[k] = 5;", "int k = 1; put(v[k]);", "for (auto& e : v) { e = 5; }",
                "auto& r = v; r[0] = 5;", "auto& e = v[0]; e = 5;", "auto& me = this; me.v[0] = 5;", "auto f = [&]() { v[0] = 5; }; f();", "v.for_each([](auto& e) { e = 5; });", "low();", "part()[0] = 5;"};
            const std::vector<std::string> object_writes = {
                "v[0].hp = 5;", "v[0].hit();", "v[0].in[0] = 5;", "v.back().hp = 5;", "v.front().hit();", "heal(v[0]);", "for (auto& e : v) { e.in[0] = 5; }", "int k = 0; put(v[k].in[k]);", "for (auto& e : v) { e.hp = 5; }", "for (P& e : v) { e.hit(); }",
                "v.for_each([](auto& e) { e.hp = 5; });", "v.for_each([](P& e) { e.hit(); });", "auto& e = v[0]; e.in.push(5);", "int k = 0; v[k].hp = 5;", "part()[0].hit();"};
            const auto each = [&](const std::string& held, const std::vector<std::string>& codes, const std::string& shown, bool writes, const std::string& kept) {
                for (const std::string& code : codes) {
                    for (const char* made : {"const var c = C(", "const C c("}) {
                        const auto r = run(given + "void m() { " + code + " } } " + made + held + "); try { c.m(); print(\"ran\"); } catch (e) { print(e); } print(" + shown + ");");
                        const std::string expected = writes ? "Cannot call 'm' on 'c': 'c' is const and 'm' writes its receiver (line 1)\n" + kept + "\n" : "ran\n" + kept + "\n";
                        check_eq(expected, r.output, made + held + "); " + code + " -> " + r.error);
                    }
                }
            };
            each("[1, 2]", array_writes, "c.v", true, "[1, 2]");
            each("[P(), P()]", object_writes, "c.v[0].hp, c.v[0].in", true, "1[1]");
            each("[new P(), new P()]", object_writes, "c.v[0].hp > 1 || c.v[1].hp > 1 || c.v[0].in[0] == 5 || c.v[0].in.size() > 1", false, "true");
            each("[new P(), new P()]", {"v[0] = new P();", "v.push(new P());", "v[0].reset();", "for (auto& e : v) { e = new P(); }", "v.for_each([](auto& e) { e = new P(); });"}, "c.v.size(), c.v[0].hp", true, "21");
            each("\"ab\"", {"v.append(\"c\");", "put_text(v);"}, "c.v", true, "ab");
            each("{\"a\": [1], \"n\": 2}", {"v[\"a\"][0] = 5;", "v[\"a\"].push(5);", "v[\"n\"] = 5;", "put(v[\"a\"][0]);", "v.erase(\"n\");"}, "c.v", true, "{\"a\": [1], \"n\": 2}");
            each("{\"a\": P(), \"b\": P()}", {"for (auto& kv : v) { kv.second.hp = 5; }", "for (auto& [k, p] : v) { p.hit(); }", "string k = \"b\"; v[k].hp = 5;"}, "c.v[\"b\"].hp", true, "1");
            each("{\"a\": new P(), \"b\": new P()}", {"for (auto& kv : v) { kv.second.hp = 5; }", "for (auto& [k, p] : v) { p.hit(); }", "string k = \"b\"; v[k].hp = 5;"}, "c.v[\"b\"].hp", false, "5");
            // a literal key tells which element is written; where a variable picks it, one handle among them lets the call run
            each("[P(), new P()]", {"v[0].hp = 5;", "v.front().hit();"}, "c.v[0].hp", true, "1");
            each("[P(), new P()]", {"v[1].hp = 5;", "v.back().hit();", "int k = 1; v[k].hp = 5;"}, "c.v[1].hp", false, "5");
            // nothing stands there yet, and what only reads or writes a copy
            each("null", {"if (v != null) { v.hp = 5; }", "int n = v == null ? 1 : 2;"}, "c.v == null", false, "true");
            each("[1, 2]", {"int n = 0; for (auto& e : v) { n += e; }", "int n = v[0] + v.size();", "var c = v; c.push(5); c[0] = 5;", "int n = 0; v.for_each([&](int e) { n += e; });"}, "c.v", false, "[1, 2]");
            each("[P(), P()]", {"int n = v[0].read() + v.back().read();", "P c = v[0]; c.hp = 5; c.hit();", "int n = 0; v.for_each([&](auto& e) { n += e.hp; });"}, "c.v[0].hp", false, "1");

            // one call site, and one function's T&: each object answers for itself, and again once what it holds changed
            const auto turns = run(given + "void m() { v[0].hp = 5; } } void by(const var& c) { try { c.m(); print(\"ran\"); } catch (e) { print(\"kept\"); } } C a([P()]); C b([new P()]); "
                "for (int i = 0; i < 2; ++i) { by(a); by(b); } a.v[0] = new P(); by(a); b.v = [P()]; by(b); a.m(); b.m(); print(a.v[0].hp, b.v[0].hp);");
            check_eq(std::string("kept\nran\nkept\nran\nran\nkept\n55\n"), turns.output, turns.error);
            const auto lent = run(given + "} void hurt(C& c) { c.v[0].hp = 5; } void by(const var& all, int i) { try { hurt(all[i]); print(\"ran\"); } catch (e) { print(e); } } var cs = [C([P()]), C([new P()])]; "
                "for (int i = 0; i < 4; ++i) { by(cs, i % 2); } cs[0].v[0] = new P(); by(cs, 0); cs[1].v = [P()]; by(cs, 1); print(cs[0].v[0].hp, cs[1].v[0].hp);");
            const std::string kept = "Cannot pass 'all[i]' of const 'all' to parameter 'c' of 'hurt': 'hurt' writes through it (line 1)\n";
            check_eq(kept + "ran\n" + kept + "ran\nran\n" + kept + "51\n", lent.output, lent.error);
            // what a method hands back of it, an operator and a conversion ask what it holds alike
            struct use { const char* code; const char* said; };
            for (const use& u : std::initializer_list<use>{
                     {"c.part()[0].hp = 5;", "Cannot assign to 'c.part(...)[0].hp': it is read-only ('c' is const)"},
                     {"c.part()[0].hit();", "Cannot call 'hit' on 'c.part(...)[0]': 'c' is const and 'hit' writes its receiver"},
                     {"c.part().for_each([](auto& e) { e.hp = 5; });", "Cannot call 'for_each' on 'c.part(...)': 'c' is const and 'for_each' changes it"},
                     {"int n = c + 1;", "'operator+' writes its receiver"},
                     {"int n = c;", "'operator int' writes its receiver"}}) {
                const std::string body = given + "int operator+(int n) { v[0].hp = 5; return n; } operator int() { v[0].hp = 5; return 1; } } ";
                const auto own = run(body + "const var c = C([P()]); try { " + u.code + " print(\"ran\"); } catch (e) { print(e); } print(c.v[0].hp);");
                check_true(own.error.empty() && contains(own.output, u.said) && contains(own.output, "\n1\n"), std::string(u.code) + " -> " + own.error + own.output);
                const auto far = run(body + "const var c = C([new P()]); " + u.code + " print(c.v[0].hp);");
                check_eq(std::string("5\n"), far.output, std::string(u.code) + " -> " + far.error);
            }
            // a declared array of handles, and one of var, given to a callback likewise: a handle's object is written, the array is not
            for (const char* xs : {"array<shared_ptr<P>>", "array<var>", "var"}) {
                const auto r = run(given + "} class D { " + xs + " xs = [new P()]; void m() { xs.for_each([](auto& e) { e.hp += 1; }); xs.for_each([](P& e) { e.hp += 1; }); } } const D d; d.m(); "
                    "const " + xs + " xs = [new P()]; xs.for_each([](auto& e) { e.hp += 3; }); xs.for_each([](P& e) { e.hit(); }); print(d.xs[0].hp, xs[0].hp);");
                check_eq(std::string("35\n"), r.output, std::string(xs) + " -> " + r.error);
            }
            CHECK_ERROR("class P { int hp = 1; } const array<shared_ptr<P>> xs = [new P()]; xs.for_each([](auto& e) { e = new P(); });", "'for_each' changes it");
            CHECK_ERROR("class P { int hp = 1; } const array<P> xs = [P()]; xs.for_each([](auto& e) { e.hp = 5; });", "'for_each' changes it");
        });

        // an element is the const's own however its key is written: the write is judged once the key ran
        // A call of a name the class declares no method of runs what its field holds: an object by value is the const's own, and its operator() is judged as a
        // method is; a function, and what stands behind a handle, are not
        test("a_call_of_what_a_consts_field_holds_is_judged_as_a_methods", [this]() {
            const std::string given =
                "class C { int r = 3; void operator()(int i) { r = i; } } class R { int r = 3; int operator()(int i) { return r + i; } } class B { int r = 3; B& operator()() { return this; } void grow() { r = 9; } } "
                "class W { void operator()(int& x) { x = 70; } } class L { int operator()(int& x) { return x; } } "
                "class H { C c; R k; B b; W w; L l; int n = 3; array<C> cs = [C()]; map<string, C> mc = {{\"a\", C()}}; shared_ptr<C> p = make_shared<C>(); var v = C(); var vs = [C()]; var vp = make_shared<C>(); "
                "function<int(int)> f = [](int i) { return i; }; void go() { c(5); } void via() { this.c(5); } void far() { cs[0](5); } void both() { go(); } void loose() { v(5); } void looser() { vs[0](5); } void back() { b().r = 5; } "
                "void given() { w(n); } void given_by() { this.w(n); } int look() { return k(1) + f(2) + l(n); } void held() { p(5); vp(5); } "
                "string all() { return `${c.r}${b.r}${n}${cs[0].r}${mc[\"a\"].r}${v.r}${vs[0].r}`; } }\n";
            struct call { const char* code; const char* said; };
            for (const call& c : std::initializer_list<call>{
                     {"o.c(5);", "annot call 'operator()' on 'o.c': 'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"o.v(5);", "annot call 'operator()' on 'o.v': 'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"o.cs[0](5);", "annot call 'operator()' on 'o.cs[0]': 'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"int i = 0; o.cs[i](5);", "'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"o.mc[\"a\"](5);", "'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"o.vs[0](5);", "annot call 'operator()' on 'o.vs[0]': 'o' is const and 'operator()' writes its receiver (line 1)"},
                     {"auto& q = o.c; q(5);", "'q' is const and 'operator()' writes its receiver (line 1)"},
                     {"auto& q = o; q.c(5);", "annot call 'operator()' on 'q.c': 'q' is const and 'operator()' writes its receiver (line 1)"},
                     {"o.go();", "annot call 'go' on 'o': 'o' is const and 'go' writes its receiver (line"},
                     {"o.via();", "annot call 'via' on 'o': 'o' is const and 'via' writes its receiver (line"},
                     {"o.far();", "annot call 'far' on 'o': 'o' is const and 'far' writes its receiver (line"},
                     {"o.both();", "annot call 'both' on 'o': 'o' is const and 'both' writes its receiver (line"},
                     {"o.loose();", "annot call 'loose' on 'o': 'o' is const and 'loose' writes its receiver (line"},
                     {"o.looser();", "annot call 'looser' on 'o': 'o' is const and 'looser' writes its receiver (line"},
                     {"o.back();", "annot call 'back' on 'o': 'o' is const and 'back' writes its receiver (line"},
                     {"o.given();", "annot call 'given' on 'o': 'o' is const and 'given' writes its receiver (line"},
                     {"o.given_by();", "annot call 'given_by' on 'o': 'o' is const and 'given_by' writes its receiver (line"},
                     {"o.b().r = 5;", "annot assign to 'o.b(...).r': "},
                     {"o.b().grow();", "annot call 'grow' on 'o.b(...)': 'o' is const and 'grow' writes its receiver (line 1)"}}) {
                for (const char* held : {"const H o;", "const var o = H();", "H g; const H& o = g;", "H g; const var& o = g;"}) {
                    const std::string program = given + held + " print(o.all()); try { " + c.code + " print(\"ran\"); } catch (e) { print(e); } print(o.all());";
                    const auto r = run(program);
                    check_true(contains(r.error + r.output, c.said) && !contains(r.output, "ran") && (!r.error.empty() || r.output.ends_with("\n3333333\n")), std::string(held) + " " + c.code + " -> " + r.error + r.output);
                }
                const auto r = run(given + "H o; " + c.code + " print(o.all() == \"3333333\" ? \"kept\" : \"written\");");
                check_eq(std::string("written\n"), r.output, std::string(c.code) + " -> " + r.error);
            }
            for (const char* held : {"const H o;", "const var o = H();", "H g; const H& o = g;", "H g; const var& o = g;"}) {   // a read, a copy, a function and what stands behind a handle
                const auto r = run(given + held + " o.p(4); o.vp(4); int n = o.k(1) + o.look() + o.f(2) + o.b().r; print(n, o.p.r, o.vp.r); o.held(); C d = o.c; d(5); B e = o.b(); e.r = 5; var w = o.c; w(5); print(o.p.r, o.vp.r, d.r, w.r, o.all());");
                check_eq(std::string("1844\n55553333333\n"), r.output, std::string(held) + " -> " + r.error);
            }
            // a function ahead of the const it calls, and of a name for one
            for (const char* held : {"const C c;", "const var c = C();", "const H h; auto& c = h.c;", "const var h = H(); auto& c = h.c;"}) {
                const auto r = run(given + "void t() { try { c(5); print(\"ran\"); } catch (e) { print(e); } } " + held + " t(); print(c.r);");
                check_true(contains(r.error + r.output, "annot call 'operator()' on 'c': 'c' is const and 'operator()' writes its receiver (line 1)") && (!r.error.empty() || r.output.ends_with("\n3\n")), std::string(held) + " -> " + r.error + r.output);
            }
            for (const char* held : {"C c;", "const var c = make_shared<C>();", "const var h = make_shared<H>(); auto& c = h.c;"}) {
                const auto r = run(given + "void t() { c(5); } " + held + " t(); print(c.r);");
                check_eq(std::string("5\n"), r.output, std::string(held) + " -> " + r.error);
            }
        });

        // A function that calls its T& writes what it is given where the operator() that runs does: a const of such a class is refused, a function, a class
        // whose operator() reads and what stands behind a handle are not
        test("a_const_given_to_a_function_that_calls_it_is_judged_by_its_operator", [this]() {
            const std::string given =
                "class C { int r = 3; void operator()(int i) { r = i; } } class R { int r = 3; int operator()(int i) { return r + i; } } class H { C c; R k; array<C> cs = [C()]; } "
                "void typed(C& e) { e(5); } void open(auto& e) { e(5); } void loose(var& e) { e(5); } void on(auto& e) { open(e); } void first(auto& e) { e[0](5); } void field(auto& e) { e.c(5); } "
                "class G { void m(C& e) { e(5); } G() {} G(C& e) { e(5); } static void s(auto& e) { e(5); } } G g; auto lam = [](C& e) { e(5); }; function<void(C&)> fv = typed;\n";
            struct root { const char* decl; const char* name; const char* shown; };
            for (const root& k : std::initializer_list<root>{{"const C a;", "a", "a.r"}, {"const var a = C();", "a", "a.r"}, {"const H h;", "h.c", "h.c.r"}, {"const var h = H();", "h.c", "h.c.r"},
                                                             {"const array<C> cs = [C()];", "cs[0]", "cs[0].r"}, {"const var cs = [C()];", "cs[0]", "cs[0].r"}}) {
                for (const char* call : {"typed(@);", "open(@);", "loose(@);", "on(@);", "g.m(@);", "G t(@);", "G::s(@);", "lam(@);", "fv(@);", "[](auto& e) { e(5); }(@);"}) {
                    std::string code = call;
                    code.replace(code.find('@'), 1, k.name);
                    const auto r = run(given + k.decl + " try { " + code + " print(\"ran\"); } catch (e) { print(e); } print(" + k.shown + ");");
                    check_true(contains(r.error + r.output, "writes through ") && contains(r.error + r.output, "parameter 'e'") && !contains(r.output, "ran") && (!r.error.empty() || r.output.ends_with("\n3\n")), std::string(k.decl) + " " + code + " -> " + r.error + r.output);
                }
            }
            for (const char* program : {"const array<C> a = [C()]; try { a.for_each([](auto& e) { e(5); }); print(\"ran\"); } catch (e) { print(e); } print(a[0].r);",
                                        "const var a = [C()]; try { a.for_each([](auto& e) { e(5); }); print(\"ran\"); } catch (e) { print(e); } print(a[0].r);",
                                        "const array<C> a = [C()]; try { a.for_each(open); print(\"ran\"); } catch (e) { print(e); } print(a[0].r);",
                                        "const array<C> a = [C()]; try { first(a); print(\"ran\"); } catch (e) { print(e); } print(a[0].r);",
                                        "const var a = [C()]; try { first(a); print(\"ran\"); } catch (e) { print(e); } print(a[0].r);",
                                        "const H a; try { field(a); print(\"ran\"); } catch (e) { print(e); } print(a.c.r);",
                                        "const var a = H(); try { field(a); print(\"ran\"); } catch (e) { print(e); } print(a.c.r);"}) {
                const auto r = run(given + program);
                check_true(contains(r.error + r.output, "const") && !contains(r.output, "ran") && (!r.error.empty() || r.output.ends_with("\n3\n")), std::string(program) + " -> " + r.error + r.output);
            }
            struct call { const char* code; const char* printed; };
            for (const call& c : std::initializer_list<call>{
                     {"C a; typed(a); print(a.r); a = C(); open(a); print(a.r); array<C> cs = [C()]; cs.for_each([](auto& e) { e(5); }); print(cs[0].r);", "5\n5\n5\n"},
                     {"const R a; open(a); loose(a); on(a); print(a.r);", "3\n"},
                     {"const var a = R(); open(a); loose(a); on(a); print(a.r);", "3\n"},
                     {"const H h; open(h.k); print(h.k.r); const array<R> rs = [R()]; rs.for_each([](auto& e) { e(5); }); first(rs); print(rs[0].r);", "3\n3\n"},
                     {"const shared_ptr<C> a = make_shared<C>(); open(a); print(a->r); const var b = make_shared<C>(); loose(b); print(b.r);", "5\n5\n"},
                     {"const array<shared_ptr<C>> a = [make_shared<C>()]; a.for_each([](auto& e) { e(5); }); print(a[0]->r); first(a);", "5\n"},
                     {"const function<void(int)> f = [](int i) { print(i); }; open(f); loose(f); const var v = f; open(v); on(v);", "5\n5\n5\n5\n"},
                     {"const array<function<void(int)>> fs = [[](int i) { print(i); }]; first(fs); fs.for_each([](auto& e) { e(6); }); const var vs = [[](int i) { print(i); }]; first(vs); vs.for_each([](auto& e) { e(6); });", "5\n6\n5\n6\n"},
                     {"void copy(C e) { e(5); } void copied(auto& e) { var d = e; d(5); } const C a; copy(a); copied(a); print(a.r);", "3\n"}}) {
                const auto r = run(given + c.code);
                check_eq(std::string(c.printed), r.output, std::string(c.code) + " -> " + r.error);
            }
        });

        // What a const's var slot holds decides what a T& given it may write: a class's names the object behind a handle, which the const does not own
        test("a_const_var_slot_given_to_a_reference_parameter_is_judged_by_what_it_holds", [this]() {
            const std::string given = "class P { int hp = 1; void hit() { hp = 8; } } class Q { var h; array<var> hs; map<string, var> m; Q(var a, var b, var c) : h(a), hs([b]), m({\"a\": c}) { } Q& self() { return this; } } "
                "class R { array<Q> qs; R(const Q& q) : qs([q]) { } } class T { T(P& p) { p.hp = 8; } T(int k) { } T(P& p, int k) : this(p) { } T(P& p, int k, int j) : this(p, k) { } void on(P& p) { p.hit(); } static void st(auto& p) { p.hp = 8; } } P spare; T t(spare); "
                "class U : T { U(P& p) : T(p) { } } class V : U { V(P& p, int k = 1) : super(p) { } } class W { V v; W(P& p) : v(p) { } } void over(P& p) { p.hp = 8; } void over(int k) { } void over(array<int>& a) { } void pass(P& p, int k = 2) { over(p); } "
                "void heal(P& p) { p.hp = 8; } void hit(auto& p) { p.hit(); } void hurt(var& p) { p.hp = 8; } void on(auto& p) { heal(p); } void set(var& p) { p = 3; } void fill(array<int>& a) { a.push(7); } auto lam = [](P& p) { p.hp = 8; };\n";
            struct slot { const char* name; const char* shown; };
            for (const slot& s : std::initializer_list<slot>{{"c.h", "c.h.hp"}, {"c.hs[0]", "c.hs[0].hp"}, {"c.hs.back()", "c.hs[0].hp"}, {"c.m[\"a\"]", "c.m[\"a\"].hp"}, {"c.self().h", "c.h.hp"}, {"r.qs.back().h", "r.qs[0].h.hp"}, {"v", "v.hp"}}) {
                for (const char* call : {"heal(@);", "hit(@);", "hurt(@);", "on(@);", "lam(@);", "t.on(@);", "T::st(@);", "T w(@);", "auto& a = @; heal(a);",
                                         "T w(@, 1);", "auto w = new T(@, 1, 2);", "U w(@);", "auto w = make_shared<V>(@);", "W w(@);", "pass(@);"}) {
                    std::string code = call;
                    code.replace(code.find('@'), 1, s.name);
                    for (const char* p : {"make_shared<P>()", "P()"}) {
                        for (const char* rooted : {"const Q c = Q(", "const var c = Q("}) {
                            if (std::string_view(s.name) == "c.hs.back()" && p[0] == 'P' && rooted[6] == 'Q') { continue; }   // a gap: 9.3
                            const std::string made = std::string(rooted) + p + ", " + p + ", " + p + "); " + (rooted[6] == 'Q' ? "const R r = R(c); " : "const var r = R(c); ") + "const var v = " + p + "; ";
                            const auto r = run(given + made + "try { " + code + " print(\"ran\"); } catch (e) { print(e); } print(" + s.shown + ");");
                            if (p[0] == 'm') { check_eq(std::string("ran\n8\n"), r.output, made + code + " -> " + r.error); }
                            else { check_true(contains(r.output, "writes through it (line") && r.output.ends_with("\n1\n"), made + code + " -> " + r.error + r.output); }
                        }
                    }
                }
            }
            // each worker judges its own const
            for (const char* call : {"heal(c.h);", "T w(c.h);", "U w(c.h);", "pass(c.h);"}) {
                for (const char* p : {"make_shared<P>()", "P()"}) {
                    const auto r = run(given + "array<int> out = [0, 0]; try { parallel_for (int i = 0; i < 2; ++i) { const var c = Q(" + p + ", 1, 1); " + call + " out[i] = c.h.hp; } print(\"ran\"); } catch (e) { print(\"raised\"); } print(out);");
                    check_eq(std::string(p[0] == 'm' ? "ran\n[8, 8]\n" : "raised\n[0, 0]\n"), r.output, std::string(call) + p + " -> " + r.error);
                }
            }
            // the overload that names the nearest class runs: what the others would do settles nothing
            for (const std::string other : {"int k", "K& k", "const C& k", "auto& k", "var& k", "B& k", "shared_ptr<P> k"}) {
                const std::string set = "class B { int hp = 1; } class P : B { int to_int() { return hp; } } class S : P { } class K { int n = 0; } class C { C(P& p) { } } class Q { var h; Q(var v) : h(v) { } } "
                                        "void over(P& p) { p.hp = 8; } void over(" + other + ") { } void pass(P& p) { over(p); } class T { T(P& p) { p.hp = 8; } T(" + other + ") { } } class U : T { U(P& p) : T(p) { } } "
                                        "void two(int j, P& p) { p.hp = 8; } void two(int j, " + other + ") { } void both(P& p) { two(1, p); } ";
                for (const char* call : {"pass(c.h);", "U w(c.h);", "both(c.h);"}) {
                    for (const char* made : {"P()", "S()"}) {
                        if (call[0] == 'b' && made[0] == 'S') { continue; }
                        const std::string judged = std::string("const var c = Q(") + made + "); ";
                        const auto r = run(set + judged + "try { " + call + " print(\"ran\"); } catch (e) { print(\"raised\"); } print(c.h.hp);");
                        check_eq(std::string("raised\n1\n"), r.output, other + " " + call + made + " -> " + r.error);
                        const auto w = run(set + "array<int> out = [0, 0]; try { parallel_for (int i = 0; i < 2; ++i) { " + judged + call + " out[i] = c.h.hp; } print(\"ran\"); } catch (e) { print(\"raised\"); } print(out);");
                        check_eq(std::string("raised\n[0, 0]\n"), w.output, "parallel " + other + " " + call + made + " -> " + w.error);
                    }
                }
            }
            for (const char* other : {"class S : P { } void over(S& s) { }", "class X { int n = 0; } class S : X, P { } void over(X& x) { }"}) {
                const auto r = run(std::string("class P { int hp = 1; } ") + other + " void over(P& p) { p.hp = 8; } void pass(P& p) { over(p); } class Q { var h = S(); } const var c = Q(); pass(c.h); print(c.h.hp);");
                check_eq(std::string("1\n"), r.output, std::string(other) + " -> " + r.error);
            }
            // an overload whose number the object converts to may run: nothing is certain there
            check_eq(std::string("3\n"), run("class N { int hp = 3; int to_int() { return hp; } } void over(N& p, string s) { p.hp = 8; } void over(int k, int j) { } void pass(N& p) { over(p, 1); } class Q { var h = N(); } void f(const var& c) { pass(c.h); } Q q; f(q); print(q.h.hp);").output);
            // what writes the slot itself needs no asking
            CHECK_ERROR(given + "const Q c = Q(new P(), 1, 1); set(c.h);", "'set' writes through parameter 'p' (line 1); 'c' is const");
            CHECK_ERROR(given + "const Q c = Q([1], 1, 1); fill(c.h);", "'fill' writes through parameter 'a' (line 1); 'c' is const");
        });

        test("a_write_through_a_computed_key_of_a_const_var_raises_as_a_literal_ones_does", [this]() {
            const std::string given = std::string(k_parts) + "const var cvs = [M(), M()]; const var cvm = {\"k\": M()}; const var hs = [make_shared<M>()]; const var mix = [M(), make_shared<M>()]; "
                "const var nest = [[M()], [M()]]; const var rows = [[1, 2], [3]]; const var deep = [{\"k\": make_shared<M>()}, {\"k\": M()}]; const var txt = [\"ab\"]; int i = 0; string none; M fb; bool c = true; "
                "int at(int j) { return j; } string& text_at(int j) { return cvs[j + 0].s; } void store_in(const auto& p, int j) { p[j + 0].s = \"x\"; } "
                "class First { int got = 0; First(int j) : got(cvs[j + 0].xs.pop()) { } } ";
            struct raised { const char* program; const char* said; };
            for (const raised& r : std::initializer_list<raised>{
                     {"cvs[i + 1].s = \"x\";", "Cannot assign to 'cvs[...].s': it is read-only ('cvs' is const)"},
                     {"cvs[at(0)].s += \"x\";", "Cannot assign to 'cvs[...].s': it is read-only ('cvs' is const)"},
                     {"cvs[i + 1].xs[0] = 7;", "Cannot assign to 'cvs[...].xs[0]': it is read-only ('cvs' is const)"},
                     {"cvs[i + 1].xs[at(0)] = 7;", "Cannot assign to 'cvs[...].xs[...]': it is read-only ('cvs' is const)"},
                     {"cvs[i + 1].xs[0]++;", "Cannot assign to 'cvs[...].xs[0]': it is read-only ('cvs' is const)"},
                     {"cvs[at(0)].xs.push(3);", "Cannot call 'push' on 'cvs[...].xs': 'cvs' is const and 'push' changes it"},
                     {"cvs[i + 1].grow();", "Cannot call 'grow' on 'cvs[...]': 'cvs' is const and 'grow' writes its receiver"},
                     {"cvs[i + 1].self().grow();", "Cannot call 'grow' on 'cvs[...].self(...)': 'cvs' is const and 'grow' writes its receiver"},
                     {"cvs[i + 1].text() = \"x\";", "Cannot assign to 'cvs[...].text(...)': it is read-only ('cvs' is const)"},
                     {"cvm[none + \"k\"].s = \"x\";", "Cannot assign to 'cvm[...].s': it is read-only ('cvm' is const)"},
                     {"cvm.get(none + \"k\").s = \"x\";", "Cannot assign to 'cvm.get(...).s': it is read-only ('cvm' is const)"},
                     {"cvm.get(none + \"k\", fb).grow();", "Cannot call 'grow' on 'cvm.get(...)': 'cvm' is const and 'grow' writes its receiver"},
                     {"mix[i + 0].grow();", "Cannot call 'grow' on 'mix[...]': 'mix' is const and 'grow' writes its receiver"},
                     {"nest[i + 1][at(0)].s = \"x\";", "Cannot assign to 'nest[...][...].s': it is read-only ('nest' is const)"},
                     {"nest[at(1)][0].grow();", "Cannot call 'grow' on 'nest[...][0]': 'nest' is const and 'grow' writes its receiver"},
                     {"deep[i + 1][none + \"k\"].s = \"x\";", "Cannot assign to 'deep[...][...].s': it is read-only ('deep' is const)"},
                     {"rows[i + 1].push(9);", "Cannot call 'push' on 'rows[...]': 'rows' is const and 'push' changes it"},
                     {"rows[i + 1][0] = 9;", "Cannot assign to 'rows[...][0]': it is read-only ('rows' is const)"},
                     {"txt[i + 0].append(\"x\");", "Cannot call 'append' on 'txt[...]': 'txt' is const and 'append' changes it"},
                     {"txt[i + 0][0] = 'x';", "Cannot assign to 'txt[...][0]': it is read-only ('txt' is const)"},
                     {"add(cvs[i + 1].s);", "Cannot pass 'cvs[...].s' of const 'cvs' to parameter 't' of 'add': 'add' writes through it"},
                     {"grow_one(cvs[i + 1]);", "Cannot pass 'cvs[...]' of const 'cvs' to parameter 't' of 'grow_one': 'grow_one' writes through it"},
                     {"string& r = cvs[i + 1].s;", "Cannot bind 'r' (declared string&) to 'cvs[...].s' of const 'cvs'"},
                     {"for (int& e : cvs[i + 1].xs) { e = 5; }", "Cannot bind 'e' (declared int&) to an element of const 'cvs'"},
                     {"cast<string&>(cvs[i + 1].s) = \"x\";", "Cannot cast 'cvs[...].s' of const 'cvs' to string&"},
                     {"text_at(1) = \"x\";", "Cannot return 'cvs[...].s' of const 'cvs' from 'text_at' by reference"},
                     {"store_in(cvs, 1);", "Cannot assign to 'p[...].s': it is read-only ('p' is const)"},
                     {"First f(1);", "Cannot call 'pop' on 'cvs[...].xs': 'cvs' is const and 'pop' changes it"}}) {
                const std::string wrote = r.program;
                for (const auto& [declared, program] : { std::pair(std::string(), wrote), std::pair("void f() { " + wrote + " } ", std::string("f();")), std::pair("auto f = [&]() { " + wrote + " }; ", std::string("f();")) }) {
                    const auto got = run(given + declared + "try { " + program + " print(\"ran\"); } catch (e) { print(e); } "
                                                 "print(cvs[0].s, cvs[1].s, cvs[1].xs, cvm[\"k\"].s, mix[0].s, nest[1][0].s, rows, deep[1][\"k\"].s, txt, fb.s);");
                    check_true(got.error.empty() && contains(got.output, r.said) && contains(got.output, "\nabab[1, 2]ababab[[1, 2], [3]]ab[\"ab\"]ab\n"), declared + program + " -> " + got.error + got.output);
                }
            }
            // every call of a chain is judged at the key they all wait for, the outer one first
            const std::string chained = given + "class C { int n = 0; C& bump() { n += 1; return this; } C& self() { return this; } int got() { return n; } } const var cc = [[C(), C()], [C(), C()]]; ";
            for (const raised& r : std::initializer_list<raised>{
                     {"cc[0][i + 1].bump().self();", "Cannot call 'bump' on 'cc[0][...]'"},
                     {"cc[0][i + 1].self().bump();", "Cannot call 'bump' on 'cc[0][...].self(...)'"},
                     {"int g = cc[0][i + 1].self().bump().got();", "Cannot call 'bump' on 'cc[0][...].self(...)'"},
                     {"cc[at(0)][i + 1].self().bump().self();", "Cannot call 'bump' on 'cc[...][...].self(...)'"},
                     {"cc[at(0)][i + 1].bump().self().got();", "Cannot call 'bump' on 'cc[...][...]'"},
                     {"cc[at(0)][i + 1].self().self().got();", "ran"}}) {
                const std::string wrote = r.program;
                for (const auto& [declared, program] : { std::pair(std::string(), wrote), std::pair("void f() { " + wrote + " } ", std::string("f(); f();")) }) {
                    const auto got = run(chained + declared + "try { " + program + " print(\"ran\"); } catch (e) { print(e); } print(cc[0][1].n);");
                    check_true(got.error.empty() && contains(got.output, r.said) && got.output.ends_with("\n0\n"), declared + program + " -> " + got.error + got.output);
                }
            }
            // a handle on the way, whichever key finds it, and get()'s own fallback are written
            const auto r = run(given + "hs[i + 0].s = \"1\"; hs[at(0)].grow(); mix[i + 1].s = \"2\"; cvs[i + 1].h.w = 5; cvs[i + 1].h.grow(); deep[i + 0][none + \"k\"].s = \"3\"; cvm.get(none + \"-\", fb).s = \"4\"; "
                                       "add(mix[at(1)].s); string& r = hs[i + 0].s; r += \"5\"; for (int& e : hs[i + 0].xs) { e = 9; } store_in(hs, 0); "
                                       "print(hs[0].s, hs[0].xs, \" \", mix[1].s, \" \", cvs[1].h.w, \" \", deep[0][\"k\"].s, \" \", fb.s, \" \", cvs[i + 1].s.size(), cvs[i + 1].size());");
            check_eq(std::string("x[9, 9] 2x 6 3 4 22\n"), r.output, r.error);
            // each key runs once, where it stands (0 + 1 is the literal 1, which raises ahead of the value), and one that runs the same store or a missing one changes nothing about it
            const auto order = run(given + "int say(string t, int j) { print(t); return j; } string give() { print(\"value\"); return \"x\"; } "
                "void store(int n) { nest[n == 0 ? say(\"last\", 1) : again(n)][say(\"key\", 0)].s = \"x\"; } int again(int n) { try { store(n - 1); } catch (e) { print(\"inner\"); } return 1; } "
                "void tell(function f) { try { f(); print(\"ran\"); } catch (e) { print(e); } } "
                "tell([]() { cvs[say(\"key\", 1)].s = give(); }); tell([]() { cvs[0 + 1].s = give(); }); tell([]() { const int z = 0; cvs[z + 1].s = give(); }); tell([]() { cvs[say(\"key\", 1)].xs.push(say(\"argument\", 3)); }); tell([]() { cvs[at(7)].s = \"x\"; }); tell([]() { store(1); }); print(cvs[1].s, nest[1][0].s);");
            check_eq(std::string("value\nkey\nCannot assign to 'cvs[...].s': it is read-only ('cvs' is const)\nCannot assign to 'cvs[1].s': it is read-only ('cvs' is const)\nvalue\nCannot assign to 'cvs[...].s': it is read-only ('cvs' is const)\nkey\nCannot call 'push' on 'cvs[...].xs': 'cvs' is const and 'push' changes it\n"
                                 "Array index 7 out of bounds for array of size 2\nlast\nkey\ninner\nkey\nCannot assign to 'nest[...][...].s': it is read-only ('nest' is const)\nabab\n"), order.output, order.error);
        });

        // a yield inside a key, or behind one, is judged once the body resumes and the key ran, at whatever depth it resumes
        test("a_yield_inside_a_computed_key_of_a_const_var_keeps_its_judgment", [this]() {
            const std::string given = "class V { string s = \"a\"; array<int> xs = [1, 2]; V& self() { return this; } void grow() { xs.push(1); } operator bool() { xs.push(9); return true; } } "
                "const var cvs = [V(), V()]; const var cvm = {\"k\": V(), \"j\": V()}; const var rows = [[make_shared<V>(), V()], [V(), make_shared<V>()]]; "
                "int at(int i, var given) { return i; } void take(string& q) { q = \"z\"; } "
                "void show() { print(cvs[1].s, cvs[1].xs, cvm[\"k\"].s, rows[0][0].s, rows[0][0].xs, rows[0][1].s, rows[0][1].xs, rows[1][0].s, rows[1][1].s); } ";
            struct raised { const char* body; const char* said; };
            for (const raised& r : std::initializer_list<raised>{
                     {"cvs[at(1, yield 5)].s = \"x\";", "Cannot assign to 'cvs[...].s': it is read-only ('cvs' is const)"},
                     {"cvs[at(1, yield 5)].s += \"x\";", "Cannot assign to 'cvs[...].s': it is read-only ('cvs' is const)"},
                     {"cvs[at(1, yield 5)].xs[0]++;", "Cannot assign to 'cvs[...].xs[0]': it is read-only ('cvs' is const)"},
                     {"cvs[at(1, yield 5)].self().s = \"x\";", "Cannot assign to 'cvs[...].self(...).s': it is read-only ('cvs' is const)"},
                     {"cvm[(yield 5) == null ? \"k\" : \"j\"].s = \"x\";", "Cannot assign to 'cvm[...].s': it is read-only ('cvm' is const)"},
                     {"cvs[at(1, yield 5)].grow();", "Cannot call 'grow' on 'cvs[...]': 'cvs' is const and 'grow' writes its receiver (line 1)"},
                     {"take(cvs[at(1, yield 5)].s);", "Cannot pass 'cvs[...].s' of const 'cvs' to parameter 'q' of 'take': 'take' writes through it (line 1)"},
                     {"string& r = cvs[at(1, yield 5)].s; r = \"x\";", "Cannot bind 'r' (declared string&) to 'cvs[...].s' of const 'cvs'; declare it const string& or auto&"},
                     {"auto& r = cvs[at(1, yield 5)].s; yield 5; r = \"x\";", "Cannot assign to 'r': it is read-only"},
                     {"cast<string&>(cvs[at(1, yield 5)].s) = \"x\";", "Cannot cast 'cvs[...].s' of const 'cvs' to string&: cast<string>(cvs[...].s) copies it"},
                     {"for (int& e : cvs[at(1, yield 5)].xs) { e = 9; }", "Cannot bind 'e' (declared int&) to an element of const 'cvs'; declare it const int& or auto&"},
                     {"if (cvs[at(1, yield 5)]) { }", "Cannot call 'operator bool' on 'cvs[...]': 'cvs' is const and 'operator bool' writes its receiver (line 1)"},
                     {"rows[at(0, null)][at(1, yield 5)].s = \"x\";", "Cannot assign to 'rows[...][...].s': it is read-only ('rows' is const)"},
                     {"rows[at(0, yield 5)][at(1, null)].s = \"x\";", "Cannot assign to 'rows[...][...].s': it is read-only ('rows' is const)"},
                     {"rows[at(0, yield 5)][at(1, yield 5)].s = \"x\";", "Cannot assign to 'rows[...][...].s': it is read-only ('rows' is const)"}}) {
                const std::string step = "void step(auto h, int deeper) { if (deeper > 0) { step(h, deeper - 1); } else { h.next(); } } ";
                const auto got = run(given + "coroutine int w() { " + r.body + " yield 0; } " + step + "auto h = w(); try { for (int i = 0; !h.done(); ++i) { step(h, i % 3); } print(\"ran\"); } catch (e) { print(e); } show();");
                check_eq(std::string(r.said) + "\na[1, 2]aa[1, 2]a[1, 2]aa\n", got.output, r.body + got.error);
            }
            // each body answers for its own keys, a loop's key may move on, and what a handle names is written
            const std::string two = "coroutine int w(int i) { rows[at(i, null)][at(1, yield 5)].s = \"x\"; yield 0; } void go(auto h) { try { h.next(); print(\"ran\"); } catch (e) { print(\"raised\"); } } auto a = w(1); auto b = w(0); ";
            check_eq(std::string("ran\nran\nran\nraised\na[1, 2]aa[1, 2]a[1, 2]ax\n"), run(given + two + "go(a); go(b); go(a); go(b); show();").output);
            check_eq(std::string("ran\nran\nraised\nran\na[1, 2]aa[1, 2]a[1, 2]ax\n"), run(given + two + "go(b); go(a); go(b); go(a); show();").output);
            check_eq(std::string("a[1, 2]ax[9, 9]a[1, 2]ax\n"),
                     run(given + "coroutine int w() { int j = 0; for (int& e : rows[0][j].xs) { j = 1; yield 5; e = 9; } rows[at(0, yield 5)][at(0, yield 5)].s = \"x\"; auto& r = rows[at(1, yield 5)][1].s; yield 5; r = \"x\"; } "
                                 "for (int v : w()) { } show();").output);
        });

        // map.get(key, fallback) names the const's element where the key is, and the caller's own fallback where it is missing
        test("a_write_through_get_with_a_fallback_raises_where_the_const_holds_the_key", [this]() {
            const std::string given = std::string(k_parts) + "const map<string, M> cm = {\"k\": M()}; const var cv = {\"k\": M()}; const map<string, shared_ptr<P>> hs = {\"k\": make_shared<P>()}; "
                "const map<string, array<int>> rows = {\"k\": [1]}; string key = \"k\"; M fb; array<int> none; "
                "void grow_in(const map<string, M>& m, string at, M& other) { m.get(at, other).grow(); } ";
            struct raised { const char* program; const char* said; };
            for (const raised& r : std::initializer_list<raised>{
                     {"cm.get(\"k\", fb).grow();", "Cannot call 'grow' on 'cm.get(...)': 'cm' is const and 'grow' writes its receiver (line 5)"},
                     {"cm.get(key, fb).s += \"x\";", "Cannot assign to 'cm.get(...).s': it is read-only ('cm' is const)"},
                     {"cm.get(key, fb).s = \"x\";", "Cannot assign to 'cm.get(...).s': it is read-only ('cm' is const)"},
                     {"cm.get(\"k\", fb).xs.push(2);", "Cannot call 'push' on 'cm.get(...).xs': 'cm' is const and 'push' changes it"},
                     {"rows.get(\"k\", none).push(2);", "Cannot call 'push' on 'rows.get(...)': 'rows' is const and 'push' changes it"},
                     {"add(cm.get(\"k\", fb).s);", "Cannot pass 'cm.get(...).s' of const 'cm' to parameter 't' of 'add': 'add' writes through it"},
                     {"M& r = cm.get(\"k\", fb);", "Cannot bind 'r' (declared M&) to"},
                     {"grow_in(cm, \"k\", fb);", "Cannot call 'grow' on 'm.get(...)': 'm' is const and 'grow' writes its receiver"},
                     {"cv.get(\"k\", fb).s = \"x\";", "Cannot assign to 'cv.get(...).s': it is read-only ('cv' is const)"},
                     {"cv.get(\"k\").s = \"x\";", "Cannot assign to 'cv.get(...).s': it is read-only ('cv' is const)"},
                     {"cv.get(\"k\", fb).grow();", "Cannot call 'grow' on 'cv.get(...)': 'cv' is const and 'grow' writes its receiver"},
                     {"auto& r = cm.get(\"k\", fb); r.s = \"x\";", "Cannot assign to 'r.s': it is read-only ('r' is const)"},
                     {"auto& r = cv.get(\"k\", fb); r.xs.push(3);", "Cannot call 'push' on 'r.xs': 'r' is const and 'push' changes it"},
                     {"auto& r = cv.get(\"k\"); r.s += \"x\";", "Cannot assign to 'r.s': it is read-only ('r' is const)"}}) {
                const auto got = run(given + "try { " + r.program + " print(\"ran\"); } catch (e) { print(e); } print(cm[\"k\"].s, cm[\"k\"].xs, cv[\"k\"].s, rows[\"k\"], fb.s);");
                check_true(got.error.empty() && contains(got.output, r.said) && contains(got.output, "\nab[1, 2]ab[1]ab\n"), std::string(r.program) + " -> " + got.error + got.output);
            }
            const auto r = run(given + "cm.get(\"none\", fb).grow(); cm.get(\"none\", fb).s += \"1\"; cv.get(\"none\", fb).s += \"2\"; grow_in(cm, \"none\", fb); rows.get(\"none\", none).push(3); add(cm.get(\"none\", fb).s); "
                                       "hs.get(\"k\", null).grow(); print(fb.s, \" \", none, \" \", hs[\"k\"].w, \" \", cm.get(\"k\", fb).size(), cm.get(\"k\", fb).s, cm.get(\"k\", fb).text());");
            check_eq(std::string("abg12gx [3] 2 2abab\n"), r.output, r.error);
            // the fallback an auto& names stays the caller's, though the map takes the key later
            const auto later = run(given + "void f(const auto& m, map<string, M>& all) { auto& r = m.get(\"late\", fb); all[\"late\"] = M(); r.s += \"1\"; } map<string, M> all; f(all, all); "
                                           "auto& r = cm.get(\"none\", fb); r.s += \"2\"; print(fb.s, all[\"late\"].s);");
            check_eq(std::string("ab12ab\n"), later.output, later.error);
        });

        // One rule for what a body writes: a write whose path the receiver starts, whatever steps the path takes and whatever writes there
        test("what_a_method_writes_is_what_its_paths_name", [this]() {
            const std::string fields = "int n = 1; string s = \"ab\"; array<int> xs = [1, 2]; array<array<int>> aa = [[1], [2]]; array<string> ss = [\"a\", \"b\"]; M m; array<M> ms = [M(), M()]; "
                "map<string, M> mm = {\"k\": M()}; shared_ptr<P> h = make_shared<P>(); weak_ptr<P> k; shared_ptr<M> hm = make_shared<M>(); var w = make_shared<M>(); "
                "array<shared_ptr<P>> hs = [make_shared<P>(), make_shared<P>()]; int i = 0; bool b = true; "
                "Q() { k = h; } Q& self() { return this; } M& at(int j) { return ms[j]; } shared_ptr<P>& part() { return h; } M& other() { return gm; } M& either(bool c) { if (c) { return m; } return gm; } "
                "P& held() { return h; } M local() { return M(); } void put(array<int>& t) { t.push(9); } void put_through(array<int>& t) { put(t); } int count(array<int>& t) { return t.size(); } int size_of(M& t) { return t.size(); } ";
            const char* const writes[] = {
                "s.append(\"x\");", "ms[1].s.append(\"x\");", "ms[i + 1].s.append(\"x\");", "ms[1].xs.push(2);", "ms[i + 1].grow();", "mm[\"k\"].s.append(\"x\");", "mm[\"k\"].grow();", "aa[0].push(1);",
                "ss[1].append(\"x\");", "ss[1].to_upper();", "h.reset();", "this.h.reset();", "h.reset(make_shared<P>());", "k.reset();", "hs[1].reset();", "ms[1].h.reset();", "(b ? h : m.h).reset();",
                "(b ? m : ms[0]).s += \"x\";", "(b ? m : ms[0]).s.append(\"x\");", "(b ? s : m.s).append(\"x\");", "(b ? m : ms[0]).grow();", "(b ? m : local()).grow();", "M l; (b ? l : m).grow();", "(b ? xs : m.xs).push(2);",
                "add(ms[1].s);", "add((b ? m : ms[0]).s);", "put(xs);", "this.put(xs);", "m.put_in(xs);", "put_through(xs);", "self().s += \"x\";", "this.self().s.append(\"x\");", "at(1).s += \"x\";", "at(1).grow();", "m.self().s += \"x\";",
                "ms.back().s += \"x\";", "ms.first().xs.push(1);", "mm.get(\"k\").s += \"x\";", "aa.back().push(1);", "hs.back().reset();", "part().reset();", "auto& r = ms[1]; r.s.append(\"x\");", "auto& r = self(); r.s += \"x\";",
                "M& r = at(1); r.s += \"x\";", "shared_ptr<P>& r = h; r.reset();", "for (auto& e : ms) { e.s.append(\"x\"); }", "for (auto& e : hs) { e.reset(); }", "for (auto& [key, v] : mm) { v.grow(); }",
                "for (auto& kv : mm) { kv.second.s += \"x\"; }", "for (auto& e : self().ms) { e.s += \"x\"; }", "auto l = [&]() { ms[1].s.append(\"x\"); }; l();", "parallel_for (auto& e : ss) { e += \"x\"; }"};
            const char* const reads[] = {
                "M l = ms[1]; l.grow();", "h.w = 5;", "h.grow();", "hs[1].grow();", "ms[1].h.grow();", "(b ? h : m.h).grow();", "(b ? h : m.h).w = 2;", "print(ms[1].s.size());", "print((b ? m : ms[0]).s);", "print(self().n, at(1).s);",
                "print(count(xs), total(m));", "print(size_of(m));", "M l = at(1); l.grow();", "other().s += \"x\";", "either(false).s += \"x\";", "held().w = 5;", "held().grow();", "local().grow();", "M l; (b ? l : l).s += \"x\"; print(l.s);",
                "array<M> l = ms; l.back().grow(); print(l[1].s);", "array<M> l = ms; for (auto& e : l) { e.s += \"x\"; } print(l[0].s);", "for (auto& e : hs) { e.grow(); }", "for (auto& e : ms) { e.h.grow(); }",
                "for (auto [key, v] : mm) { v.s += \"x\"; print(v.s); }", "P& r = h; r.w = 3;", "auto& r = h; r.w = 3;", "shared_ptr<P> r = h; r.reset();", "gm.h.reset(); gm.h = make_shared<P>();",
                "keep(h);", "keep(hs[0]);", "keep(m.h);", "grow_one(hm);", "w.s += \"x\";", "w.grow();", "M& r = hm; r.grow();", "hm->self().s += \"x\";", "hm->h.reset();", "for (auto& e : hm->xs) { e += 1; }", "print(mm.get(\"k\").s);"};
            std::string written = std::string(k_parts) + "class Q { " + fields, load, late;
            for (size_t at = 0; at < std::size(writes); ++at) {
                const std::string name = "w" + std::to_string(at);
                written += "void " + name + "() { " + writes[at] + " }\n";
                load += "q." + name + "();\n";
                late += "try { v." + name + "(); print(\"" + name + " ran\"); } catch (e) { }\n";
            }
            written += "}\n";
            const std::string error = run(written + "const Q q;\n" + load).error;
            for (size_t at = 0; at < std::size(writes); ++at) {
                check_true(contains(error, "cannot call 'w" + std::to_string(at) + "' on 'q': 'q' is const and 'w" + std::to_string(at) + "' writes its receiver"), writes[at]);
            }
            const auto raised = run(written + "const var v = Q();\n" + late);
            check_eq(std::string(), raised.output, raised.error);
            std::string read = std::string(k_parts) + "class Q { " + fields, calls;
            for (size_t at = 0; at < std::size(reads); ++at) {
                const std::string name = "r" + std::to_string(at);
                read += "void " + name + "() { " + reads[at] + " }\n";
                calls += "q." + name + "(); v." + name + "();\n";
            }
            check_eq(std::string(), run(read + "}\nconst Q q; const var v = Q();\n" + calls).error);
        });

        // A static is the class's storage, not the instance's: a method or operator that writes only statics, however it spells them,
        // runs on a const as it does through a var; one that also writes a field stays refused (register O67)
        test("writing_a_static_is_no_receiver_write", [this]() {
            const char* cls = R"JS(
                class Tally {
                    int n = 0;
                    static int count = 0;
                    static array<int> log = [];
                    void bare() { count += 1; }
                    void plain() { count = count + 1; }
                    void qualified() { Tally::count += 1; }
                    void qualified_plain() { Tally::count = Tally::count + 1; }
                    void through() { bare(); qualified(); }
                    void pushes() { log.push(n); }
                    void both() { count += 1; n += 1; }
                    void field_through() { both(); }
                    Tally operator+(int by) { count += by; return Tally(); }
                    bool operator==(const Tally& o) { count += 1; return n == o.n; }
                    Tally operator-(int by) { count += by; n -= by; return Tally(); }
                }
            )JS";
            const std::pair<const char*, const char*> runs[] = {
                {"const Tally c; c.bare(); c.plain(); print(Tally::count);", "2\n"},
                {"const Tally c; c.qualified(); c.qualified_plain(); print(Tally::count);", "2\n"},
                {"const Tally c; c.through(); print(Tally::count);", "2\n"},
                {"const Tally c; c.pushes(); c.pushes(); print(Tally::log.size());", "2\n"},
                {"const Tally c; Tally d = c + 2; print(Tally::count);", "2\n"},
                {"const Tally c; Tally d; print(c == d, \" \", Tally::count);", "true 1\n"},
                {"void f(const Tally& c) { c.bare(); c.pushes(); } Tally t; f(t); print(Tally::count);", "1\n"},
                {"const array<Tally> ts = [Tally()]; for (const auto& t : ts) { t.bare(); } print(Tally::count);", "1\n"},
                {"void f(const var& c) { c.bare(); c.through(); } Tally t; f(t); print(Tally::count);", "3\n"},
            };
            for (const auto& [source, output] : runs) {
                const auto r = run(std::string(cls) + source);
                check_eq(std::string(output), r.output, std::string(source) + " -> " + r.error);
            }
            CHECK_ERROR(std::string(cls) + "const Tally c; c.both();", "cannot call 'both' on 'c': 'c' is const and 'both' writes its receiver");
            CHECK_ERROR(std::string(cls) + "const Tally c; c.field_through();", "'field_through' writes its receiver");
            CHECK_ERROR(std::string(cls) + "const Tally c; Tally d = c - 2;", "cannot call 'operator-' on 'c': 'c' is const and 'operator-' writes its receiver");
            CHECK_ERROR(std::string(cls) + "void f(const var& c) { c.both(); } Tally t; f(t);", "Cannot call 'both' on 'c': 'c' is const and 'both' writes its receiver");
        });

        test("a_const_handle_keeps_its_pointee_writable", [this]() {
            const auto r = run(R"JS(
                class P { int hp = 1; void hit() { hp -= 1; } }
                const shared_ptr<P> h = new P();
                h.hp = 10;
                h.hit();
                print(h.hp);
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("9\n"), r.output);
            CHECK_ERROR("class P { } const shared_ptr<P> h = new P(); h = new P();", "cannot assign to const 'h'");
        });

        test("const_var_decides_by_the_held_kind", [this]() {
            const auto handle = run(R"JS(
                class P { int hp = 1; }
                const var h = new P();
                h.hp = 5;
                print(h.hp);
            )JS");
            check_eq(std::string(""), handle.error);
            check_eq(std::string("5\n"), handle.output);
            const auto value = run(R"JS(
                const var a = [1, 2];
                try { a[0] = 5; } catch (e) { print("caught: ", e); }
                print(a[0]);
            )JS");
            check_eq(std::string(""), value.error);
            check_eq(std::string("caught: Cannot assign to 'a[0]': it is read-only ('a' is const)\n1\n"), value.output);
        });

        // ------------------------------------------------------------------ references, casts, returns
        test("references_to_a_const", [this]() {
            check_eq(std::string("3\n"), run("const int a = 3; const int& r = a; print(r);").output);
            CHECK_ERROR("function f() { const int a = 3; int& r = a; }", "cannot bind 'r' (declared int&) to const 'a'");
            CHECK_ERROR("function f() { const int a = 3; auto& r = a; r = 4; }", "cannot assign to const 'r'");
            CHECK_ERROR("function f() { const int a = 3; var x = cast<int&>(a); }", "cannot cast const 'a' to int&");
            CHECK_ERROR("const int a = 3; int& f() { return a; }", "cannot return const 'a' from 'f' by reference");
        });

        test("copies_of_a_const_are_writable", [this]() {
            const auto r = run(R"JS(
                const array<int> a = [1, 2];
                auto b = a;
                b.push(3);
                var c = a;
                c[0] = 9;
                print(to_json(a), " ", to_json(b), " ", to_json(c));
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("[1,2] [1,2,3] [9,2]\n"), r.output);
        });

        // ------------------------------------------------------------------ parameters
        test("const_reference_parameter_takes_literals", [this]() {
            const auto r = run(R"JS(
                int twice(const int& x) { return x * 2; }
                auto plus = (const int& x) => x + 1;
                print(twice(21), " ", plus(1));
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("42 2\n"), r.output);
            CHECK_ERROR("void f(const int& x) { x = 2; }", "cannot assign to const 'x'");
            CHECK_ERROR("void f(const int x) { x = 2; }", "cannot assign to const 'x'");
            // a const T& binds a T made from what a T parameter takes (C++); a T& binds only an lvalue of its type
            const auto c = run(R"JS(
                int twice(const int& x) { return x * 2; }
                float half(const float& x) { return x / 2; }
                float f = 2.5; int i = 3; var v = 7; var fv = 7.9;
                print(twice(true), " ", half(3), " ", half(i), " ", f, " ", twice(v));
                try { twice(fv); } catch (e) { print(" ", e); }
            )JS");
            check_eq(std::string(""), c.error);
            check_eq(std::string("2 1.5 1.5 2.5 14\n Cannot pass float to parameter 'x' of 'twice' (declared int&)\n"), c.output);
            CHECK_ERROR("int twice(const int& x) { return x * 2; } float f = 2.5; twice(f);", "argument 1 of 'twice': cannot bind 'float' to 'x' declared 'const int&'");
            CHECK_ERROR("int twice(const int& x) { return x * 2; } twice(\"s\");", "argument 1 of 'twice': cannot bind 'string' to 'x' declared 'const int&'");
            CHECK_ERROR("void bump(int& x) { x += 1; } float f = 1.5; bump(f);", "argument 1 of 'bump': cannot bind 'float' to 'x' declared 'int&'");
        });

        test("a_const_into_a_writing_reference_parameter", [this]() {
            const auto r = run("void inc(int& x) { x += 1; } const int a = 1; inc(a);");
            check_true(contains(r.error, "'inc' writes through parameter 'x'"), r.error);
            check_true(contains(r.error, "'a' is const"), r.error);
            check_eq(std::string("1\n"), run("int get(int& x) { return x; } const int a = 1; print(get(a));").output);
        });

        test("a_const_into_a_constructors_writing_reference_parameter", [this]() {
            const std::string given = "class A { A(int& r) { r = 9; } A(string s) {} } namespace N { class A { A(int& r) { r = 9; } } } class Row { int n = 1; } "
                "class C { C() {} C(C& o) { o.k = 9; } int k = 1; } const int g = 1; const array<int> gs = [1]; const Row row; const C c; int v = 1; ";
            struct refused { const char* root; const char* program; };
            for (const refused& r : std::initializer_list<refused>{
                     {"g", "A a = A(g);"}, {"g", "A a(g);"}, {"g", "auto a = new A(g);"}, {"gs", "auto a = make_shared<A>(gs[0]);"},
                     {"row", "auto a = new A(row.n);"}, {"c", "auto a = new C(c);"}, {"g", "N::A a = N::A(g);"}, {"g", "N::A a(g);"},
                     {"p", "void f(const int& p) { auto a = new A(p); } f(v);"}, {"p", "void w(int& r) { r = 9; } void w(string s) {} void f(const int& p) { w(p); } f(v);"}, {"g", "class B : A { B() : super(g) {} } B b;"},
                     {"gs", "class B : A { B() : A(gs[0]) {} } B b;"}, {"p", "class B : A { B(const int& p) : super(p) {} } B b = B(v);"},
                     {"g", "class B : Row, A { B() : A(g) {} } B b;"}, {"g", "class B { B() : this(g) {} B(int& r) { r = 9; } } B b;"},
                     {"g", "class B { A a; B() : a(g) {} } B b;"}}) {
                const std::string error = run(given + r.program).error;
                check_true(contains(error, "'" + std::string(r.root) + "' is const") && contains(error, "' writes through parameter '"), std::string(r.program) + ": " + error);
            }
            const auto r = run(given + "class Made { int n = 0; Made(int& r) { n = r; } Made(int& r, int k) : this(r) {} } class T : Made { T(int& r) : super(r) {} } "
                "class D : A { D() : super(v) {} } class Copy { Copy() {} Copy(const Copy& o) { n = o.n; } int n = 1; } const Copy k; "
                "Made made = Made(g); auto t = new T(g); D d; auto copy = new Copy(k); Made two = Made(g, 2); print(made.n, t.n, two.n, v, g, copy.n);");
            check_eq(std::string(), r.error);
            check_eq(std::string("111911\n"), r.output);
            // a parallel body hands an outer variable to a base that only reads, by its name and as super
            const auto body = run("class Made { int n = 0; Made(int& r) { n = r; } } class ByName : Made { ByName(int& r) : Made(r) {} } class BySuper : Made { BySuper(int& r) : super(r) {} } "
                "int cap = 5; array<int> out = [0, 0]; parallel_for (int i = 0; i < 2; ++i) { ByName a(cap); BySuper b(cap); out[i] = a.n * 10 + b.n; } print(out);");
            check_eq(std::string("[55, 55]\n"), body.output, body.error);
        });

        // the constructor a conversion runs takes a const itself by its T&: refused at load where the types tell it, else as the parameter converts it.
        // One that only reads takes the const; a declaration by value, a return, a loop's variable by value and a coroutine convert a copy
        test("a_const_a_conversion_hands_to_a_constructor_that_writes_it", [this]() {
            const std::string given = "class Coin { int v = 3; } class Late : Coin { int w = 1; } class Taken { int v = 0; Taken() {} Taken(Coin& c) { c.v += 1; v = c.v; } } class Peek { int v = 0; Peek(Coin& c) { v = c.v; } } "
                "class Own { int v = 0; Own() {} Own(Coin& c) { c.v += 1; } Own& operator=(const Coin& c) { v = 100; return this; } } class Money { int v = 0; Money(var x) { v = 5; } Money(Coin& c) { c.v += 1; v = 6; } } "
                "class Row { Coin coin; Late late; array<Coin> coins = [Coin()]; shared_ptr<Coin> h = new Coin(); Taken kept; } class W { Taken t; W(Taken a) { t = a; } } class Q { int take(Taken t) { return t.v; } static int all(const Taken& t) { return t.v; } } "
                "const Row fixed; const var cv = Row(); const Coin whole; Row mine; int taken(const Taken& t) { return t.v; } int byval(Taken t) { return t.v; } int peek(const Peek& p) { return p.v; } int money(Money m) { return m.v; } "
                "int first(var v) { return 1; } int first(const Taken& t) { return 2; } int kind(Coin c) { return 1; } int kind(const Taken& t) { return 2; } Taken ret(const Row& r) { return r.coin; } coroutine int co(Taken t) { yield t.v; } "
                "auto lam = [](Taken t) { return t.v; }; function<int(Taken)> held = byval; Q q; Taken into; "
                "class Below : W { Below(const Row& r) : W(r.coin) {} } class Holds { W w; Holds(const Row& r) : w(r.coin) {} } class Again { Again(const Row& r) : this(r.coin, 1) {} Again(Taken t, int n) {} } ";
            for (const char* program : {"taken(fixed.coin);", "byval(fixed.coin);", "byval(fixed.coins[0]);", "byval(fixed.late);", "taken(whole);", "q.take(fixed.coin);", "Q::all(fixed.coin);", "into = fixed.coin;", "mine.kept = fixed.coin;",
                                        "cast<Taken>(fixed.coin);", "const Taken& r = fixed.coin;", "for (const Taken& t : fixed.coins) {}", "int asked(const Row& r) { return taken(r.coin); }",
                                        "class Z { Taken z; Z(const Row& r) { z = r.coin; } }", "auto w = W(fixed.coin);"}) {
                CHECK_ERROR(given + program, "'Taken' writes through parameter 'c' (line 1); '");
            }
            const std::string written = " to parameter 'c' of 'Taken': 'Taken' writes through it (line 1)\n";
            struct raised { const char* program; std::string said; };
            for (const raised& r : std::vector<raised>{
                     {"taken(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written}, {"byval(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written}, {"byval(cv.late);", "Cannot pass 'cv.late' of const 'cv'" + written},
                     {"byval(cv.coins[0]);", "Cannot pass 'cv.coins[0]' of const 'cv'" + written}, {"q.take(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written}, {"Q::all(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written},
                     {"lam(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written}, {"lam(fixed.coin);", "Cannot pass 'fixed.coin' of const 'fixed'" + written}, {"held(fixed.coin);", "Cannot pass 'fixed.coin' of const 'fixed'" + written},
                     {"W w(cv.coin);", "Cannot pass 'cv.coin' of const 'cv'" + written}, {"W w(fixed.coin);", "Cannot pass 'fixed.coin' of const 'fixed'" + written},
                     {"Below b(fixed);", "Cannot pass 'r.coin' of const 'r'" + written}, {"Holds h(fixed);", "Cannot pass 'r.coin' of const 'r'" + written}, {"Again a(fixed);", "Cannot pass 'r.coin' of const 'r'" + written},
                     {"money(cv.coin);", "Cannot pass 'cv.coin' of const 'cv' to parameter 'c' of 'Money': 'Money' writes through it (line 1)\n"}}) {
                const auto got = run(given + "try { " + r.program + " print(\"ran\"); } catch (e) { print(e); } print(fixed.coin.v, cv.coin.v, cv.late.v, cv.coins[0].v);");
                check_eq(r.said + "3333\n", got.output, std::string(r.program) + " -> " + got.error);
            }
            const auto runs = run(given + R"JS(
                Taken a = fixed.coin; Taken b = cv.coin; print(a.v, b.v, ret(fixed).v, ret(cv).v, co(fixed.coin).next(), co(cv.coin).next()); for (Taken t : fixed.coins) { print(t.v); } for (Taken t : cv.coins) { print(t.v); }
                print(peek(fixed.coin), peek(cv.coin), first(fixed.coin), first(cv.coin), kind(fixed.coin), kind(cv.coin), money(5)); Own o; o = fixed.coin; print(o.v);
                var copy = cv.coin; Coin typed = fixed.coin; print(byval(copy), byval(typed), byval(mine.coin), copy.v, typed.v, mine.coin.v);
                print(fixed.coin.v, fixed.coins[0].v, cv.coin.v, cv.coins[0].v); print(byval(fixed.h), byval(cv.h), fixed.h->v, cv.h->v);
            )JS");
            check_eq(std::string("444444\n4\n4\n3311115\n100\n444444\n3333\n4444\n"), runs.output, runs.error);
        });

        // a lambda, a function a variable holds, one named by its path, a functor, a constructor: the T& is refused a const where the callee
        // writes through it, at load where the call's callee is in sight, else as it binds
        test("a_const_into_the_writing_reference_parameter_of_whatever_a_call_runs", [this]() {
            struct refused { const char* program; const char* said; };
            for (const refused& r : std::initializer_list<refused>{
                     {"const int c = 1; auto f = [](int& x) { x = 70; }; f(c);", "'f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"const array<int> c = [1, 2]; auto f = [](int& x) { x = 70; }; f(c[0]);", "'f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"class P { int a = 1; void set(int x) { a = x; } } const P c = P(); auto f = [](P& x) { x.set(71); }; f(c);", "'f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"const int c = 1; [](int& x) { x = 70; }(c);", "the lambda writes through parameter 'x' (line 1); 'c' is const"},
                     {"namespace N { void f(int& x) { x = 70; } } const array<int> c = [1, 2]; N::f(c[0]);", "'N::f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"namespace N { void f(int& x) { x = 70; } const int K = 1; void g() { f(K); } }", "'f' writes through parameter 'x' (line 1); 'K' is const"},
                     {"namespace N { void f(int& x) { x = 70; } void g(int& x) { f(x); } } const int c = 1; N::g(c);", "'N::g' writes through parameter 'x' (line 1); 'c' is const"},
                     // a name with a declared or a var type, holding what one declaration gave it
                     {"const array<int> c = [1, 2]; function<void(int&)> f = [](int& x) { x = 70; }; f(c[0]);", "'f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"const array<int> c = [1, 2]; function<void(array<int>&)> f = [](array<int>& x) { x[0] = 70; }; f(c);", "'f' writes through parameter 'x' (line 1); 'c' is const"},
                     {"class P { int a = 1; void set(int x) { a = x; } } const array<P> ps = [P()]; var f = [](P& x) { x.set(5); }; for (const P& p : ps) { f(p); }", "'f' writes through parameter 'x' (line 1); 'p' is const"}}) {
                CHECK_ERROR(r.program, r.said);
            }
            const std::string given = "class P { int a = 1; array<int> own = [1, 2]; void set(int x) { a = x; } int area() { return a * 2; } } const array<int> c = [1, 2]; const var cv = [1, 2]; "
                "const P cp; const var cu = {\"c\": [1, 2], \"p\": P()}; const var ms = [1, \"a\"]; const array<P> ps = [P()]; const var vs = [P()]; int total = 0; bool yes = true; "
                "namespace N { void f(int& x) { x = 70; } void deep(int n, int& x) { if (n == 0) { x = 70; } else { deep(n - 1, x); } } } "
                "namespace M { void f(int& x) { x = 70; } void f(string& s) { s = \"z\"; } } int look(int& x) { return x; } int& same(int& x) { return x; } int& same_of_same(int& x) { return same(x); } "
                "void push_one(var& x) { x.push(1); } void store_back(int& x) { same(x) = 70; } function<void(int&)> make() { return [](int& x) { x = 70; }; } "
                "class Taker { int got = 0; Taker(int& x) { got = x; x = 70; } } class Holds { Taker t; Holds(int& x) : t(x) {} } class Sub : Taker { Sub(int& x) : Taker(x) {} } class Up : Taker { Up(int& x) : super(x) {} } "
                "class Fixed : Taker { Fixed() : Taker(cv[0]) {} } class Again { int n = 0; Again() : Again(cv[0]) {} Again(int& x) { x = 70; } } "
                "class Call { void operator()(int& x) { x = 70; } void f(int& x) { x = 70; } } class Field { function<void(int&)> f = [](int& x) { x = 70; }; } Call call; Field field; var held = Call(); "
                "void by(var g) { g(cp); } void with(const P& p, var g) { g(p); } ";
            const std::string to_x = "to parameter 'x' of ", lambda = to_x + "lambda: the lambda writes through it", c0 = "Cannot pass 'c[0]' of const 'c' ", cv0 = "Cannot pass 'cv[0]' of const 'cv' ";
            CHECK_ERROR(given + "Holds t(c[0]);", "'Holds' writes through parameter 'x' (line 1); 'c' is const");
            struct raised { const char* program; std::string said; };
            for (const raised& r : std::vector<raised>{
                     {"function<void(int&)> f = look; f = [](int& x) { x = 70; }; f(c[0]);", c0 + lambda},
                     {"function<void(array<int>&)> f = [](array<int>& x) {}; f = [](array<int>& x) { x[0] = 70; }; f(c);", "Cannot pass const 'c' " + lambda},
                     {"by([](P& x) { x.a = 70; });", "Cannot pass const 'cp' " + lambda},
                     {"by([](auto& x) { x.set(71); });", "Cannot pass const 'cp' " + lambda},
                     {"by([](P& x) { x.own.push(3); });", "Cannot pass const 'cp' " + lambda},
                     {"P mine; with(mine, [](P& x) { x.set(5); });", "Cannot pass const 'p' " + lambda},
                     {"var fs = [[](int& x) { x = 70; }]; fs[0](c[0]);", c0 + lambda},
                     {"field.f(c[0]);", c0 + lambda},
                     {"var f = look; f = [](P& x) { x.set(5); }; for (const P& p : ps) { f(p); }", "Cannot pass const 'p' " + lambda},
                     {"var f = [](int& a, int& x) { x = 9; }; int k = 1; f(cv[1], k); f(k, cv[1]);", "Cannot pass 'cv[1]' of const 'cv' " + lambda},
                     {"var f = [](var& x) { x.push(9); }; f(cu[\"c\"]);", "Cannot pass 'cu[...]' of const 'cu' " + lambda},
                     {"push_one(cu[\"c\"]);", "Cannot pass 'cu[...]' of const 'cu' to parameter 'x' of 'push_one': 'push_one' writes through it"},
                     {"N::f(cv[0]);", cv0 + to_x + "'f': 'f' writes through it"},
                     {"N::deep(2, cv[0]);", cv0 + to_x + "'deep': 'deep' writes through it"},
                     {"M::f(ms[0]);", "Cannot pass 'ms[0]' of const 'ms' " + to_x + "'f': 'f' writes through it"},
                     {"M::f(ms[1]);", "Cannot pass 'ms[1]' of const 'ms' to parameter 's' of 'f': 'f' writes through it"},
                     {"held.f(cv[0]);", cv0 + to_x + "'f': 'f' writes through it"},
                     {"held.f(c[0]);", c0 + to_x + "'f': 'f' writes through it"},
                     {"call(cv[0]);", cv0 + to_x},
                     {"held(cv[0]);", cv0 + to_x},
                     {"function<void(int, int&)> rec; rec = [&](int n, int& x) { if (n == 0) { x = 70; return; } rec(n - 1, x); }; rec(3, c[0]);", c0 + lambda},
                     // the function a variable holds now, at one call
                     {"var f = [](int& x) { total += x; }; for (int i = 0; i < 2; ++i) { f(cv[0]); f = [](int& x) { x = 70; }; }", cv0 + lambda},
                     {"var f = look; f(cv[0]); f = N::f; f(cv[0]);", cv0 + to_x + "'f': 'f' writes through it"},
                     // a constructor's body, its list and the constructor its list picks
                     {"Taker t(cv[0]);", cv0 + to_x + "'Taker': 'Taker' writes through it"},
                     {"auto t = Taker(cv[0]);", cv0 + to_x + "'Taker': 'Taker' writes through it"},
                     {"auto t = make_shared<Taker>(cv[0]);", cv0 + to_x + "'Taker': 'Taker' writes through it"},
                     {"Holds t(cv[0]);", cv0 + to_x + "'Holds': 'Holds' writes through it"},
                     {"Sub t(cv[0]);", cv0 + to_x + "'Sub': 'Sub' writes through it"},
                     {"Up t(cv[0]);", cv0 + to_x + "'Up': 'Up' writes through it"},
                     {"Up t(c[0]);", c0 + to_x + "'Up': 'Up' writes through it"},
                     {"Fixed t;", cv0 + to_x + "'Taker': 'Taker' writes through it"},
                     {"Again t;", cv0 + to_x + "'Again': 'Again' writes through it"},
                     // handed back by reference
                     {"same(cv[0]) = 70;", cv0 + to_x + "'same': 'same' writes through it"},
                     {"same_of_same(cv[0]) = 70;", cv0 + to_x + "'same_of_same': 'same_of_same' writes through it"},
                     {"store_back(cv[0]);", cv0 + to_x + "'store_back': 'store_back' writes through it"},
                     {"auto& x = yes ? cv[0] : cv[1]; x = 70;", "Cannot assign to 'x': it is read-only"},
                     // a callback written in the call or made by it
                     {"cv.for_each((int& x) => { x = 70; });", "Cannot call 'for_each' on 'cv': 'cv' is const and 'for_each' "},
                     {"cv.for_each(make());", "Cannot call 'for_each' on 'cv': 'cv' is const and 'for_each' "},
                     {"c.for_each(field.f);", "Cannot call 'for_each' on 'c': 'c' is const and 'for_each' "}}) {
                const auto got = run(given + "try { " + r.program + " print(\"ran\"); } catch (e) { print(e); } print(c, cv, cu[\"c\"], cp.a, cp.own, cu[\"p\"].a, ps[0].a, ms);");
                check_true(got.error.empty() && got.output.starts_with(r.said) && got.output.ends_with("\n[1, 2][1, 2][1, 2]1[1, 2]11[1, \"a\"]\n"), std::string(r.program) + " -> " + got.error + got.output);
            }
            // one that only reads takes the const, a copy is its own, and what a handle names is no const's
            const auto reads = run(given + R"JS(
                var act = [](P& x) { return x.area(); }; print(act(cp), act(cu["p"]), act(ps[0]), act(vs[0]));
                act = [](auto& x) { return x.own.size(); }; print(act(cp), act(cu["p"]));
                act = [](P x) { x.set(5); return x.a; }; print(act(cp), act(cu["p"]), cp.a);
                act = [](const P& x) { return x.a; }; print(act(cp), act(vs[0]));
                act = [](int& x, int n = 3) { return x + n; }; print(act(c[0]), act(cv[1], 1), look(cv[0]), look(c[1]));
                act = [](array<int> x) { x.push(1); return x.size(); }; print(act(c), act(cv), act(cu["c"]), c, cv);
                class Sum { int total = 0; Sum() {} Sum(int& x) { total = x; } void add(int& x) { total += x; } void see(P& x) { total += x.area(); } }
                var sum = Sum(cv[1]); Sum typed(c[0]); sum.add(cv[0]); sum.see(cp); typed.add(cv[1]); typed.see(cu["p"]); print(sum.total, typed.total);
                const var h = make_shared<P>(); const array<shared_ptr<P>> hs = [make_shared<P>()]; const shared_ptr<P> hp = make_shared<P>(); const var mix = [P(), make_shared<P>()];
                act = [](P& x) { x.set(70); }; act(h); act(hs[0]); act(hp); int one = 0; act(mix[one + 1]); print(h.a, " ", hs[0].a, " ", hp.a, " ", mix[1].a);
                try { act(mix[one]); } catch (e) { print(e); } print(mix[0].a);
                print(c.some((int& x) => x > 1), cv.reduce((int a, int& b) => a + b, 0)); c.for_each((int& x) => { total += x; }); cv.for_each((int& x) => { total += x; }); print(total);
            )JS");
            check_eq(std::string("2222\n22\n551\n11\n4312\n333[1, 2][1, 2]\n55\n70 70 70 70\nCannot pass 'mix[one]' of const 'mix' to parameter 'x' of lambda: the lambda writes through it (line 11)\n1\ntrue3\n6\n"), reads.output, reads.error);
            // a parallel body's own const, on a worker
            const auto parallel = run(given + R"JS(
                var g = [](int& x) { x = 70; }; var r = [](int& x) { return x + 1; }; array<int> out = [0, 0, 0];
                parallel_for (int i = 0; i < 3; ++i) { const var k = [i]; try { g(k[0]); } catch (e) { out[i] = 50; } out[i] += k[0] + r(k[0]) * 10; }
                print(out);
            )JS");
            check_eq(std::string("[60, 71, 82]\n"), parallel.output, parallel.error);
        });

        // what a method or an operator of a const hands back by T& is the const's only where it lies in the const: a variable of the program's,
        // a static, another object's element or a component of either stays writable
        test("a_reference_a_const_hands_back_to_what_is_not_its_own", [this]() {
            const std::string given = "int g = 5; math::vec2 gv = math::vec2(5.0, 2.0); int s = 5; array<int> ys = [5]; int one = 1; "
                "class Box { array<int> xs = [1, 2]; int& operator[](int i) { if (i < 0) { return g; } return xs[i]; } } "
                "class K { int n = 0; array<int> xs = [1, 2]; static int sg = 5; int& out() { return g; } int& stat() { return sg; } math::vec2& vec() { return gv; } "
                "int& pick(bool own, int& o) { if (own) { return n; } return o; } int& at(bool own, array<int>& o) { if (own) { return xs[0]; } return o[0]; } "
                "int& operator()(int i) { return g; } int& operator[](int i) { return g; } int& operator+(int i) { return g; } } "
                "void bump(int& x) { x += 1; } void bump(float& x) { x += 1; } class Taker { Taker(int& x) { x += 1; } Taker(float& x) { x += 1; } } "
                "function<void(int&)> held_i = [](int& x) { x += 1; }; function<void(float&)> held_f = [](float& x) { x += 1; }; ";
            const std::string state = " print(g + K::sg + s + ys[0] + gv.x == 26.0, k.n, k.xs, b.xs);";
            const auto given_to = [](const std::string& part, bool component) {
                return std::vector<std::string>{ "[](" + std::string(component ? "float" : "int") + "& x) { x += 1; }(" + part + ");",
                    "auto f = [](" + std::string(component ? "float" : "int") + "& x) { x += 1; }; f(" + part + ");",
                    std::string(component ? "held_f(" : "held_i(") + part + ");", "Taker t(" + part + ");", "bump(" + part + ");" };
            };
            for (const char* declared : { "const var k = K(); const var b = Box(); ", "const K k; const Box b; " }) {
                for (const char* part : { "k.out()", "k.stat()", "k.pick(false, s)", "k.at(false, ys)", "k(1)", "k[1]", "k[one + 1]", "(k + 1)", "k.vec().x", "b[-1]", "b[-one]",
                                          "(one == 1 ? k.out() : s)", "(one == 1 ? k[1] : s)", "(one == 2 ? k[1] : s)", "(one == 2 ? k[1] : ys[0])", "(one == 1 ? (one == 2 ? k[1] : s) : k[1])" }) {
                    for (const std::string& call : given_to(part, std::string_view(part) == "k.vec().x")) {
                        const auto r = run(given + declared + call + state);
                        check_eq(std::string("true0[1, 2][1, 2]\n"), r.output, declared + call + " -> " + r.error);
                    }
                }
            }
            // the same methods and operators, handing back the const's own, and a conditional of names, const when either arm is (C++)
            for (const char* part : { "k.pick(true, s)", "k.at(true, ys)", "b[0]", "b[one]", "(one == 1 ? k.at(true, ys) : s)", "(one == 1 ? b[one] : s)", "(one == 2 ? k.xs[one - 1] : s)", "(one == 1 ? ys : k.xs)[one - 1]" }) {
                auto calls = given_to(part, false);
                calls.pop_back();   // a named function's is judged ahead of its call, by the path alone
                for (const std::string& call : calls) {
                    const auto r = run(given + "const var k = K(); const var b = Box(); try { " + call + " print(\"ran\"); } catch (e) { print(e); }" + state);
                    check_true(r.output.starts_with("Cannot pass ") && contains(r.output, std::string(" of const '") + (contains(part, "k.") ? "k" : "b") + "' to parameter") && contains(r.output, " writes through it") &&
                               r.output.ends_with("\nfalse0[1, 2][1, 2]\n"), call + " -> " + r.error + r.output);
                }
            }
        });

        // an init-capture runs where the lambda is made and a default where it is called; what a lambda holds as its own copy it may write
        test("a_lambdas_capture_list_and_defaults_are_read_for_writes", [this]() {
            const std::string call = " const int a = 1; f(a); print(a);";
            for (const char* body : {"auto g = [m = ++n]() { return m; };", "auto g = [m = inc(n)]() { return m; };", "auto g = [m = [&]() { n = 5; return 1; }()]() { return m; };",
                                     "auto g = [&n]() { n += 1; };", "auto g = [=, &n]() { n += 1; };", "auto g = [&]() { n += 1; };", "auto g = () => n += 1;"}) {
                CHECK_ERROR("int inc(int& x) { return ++x; } void f(int& n) { " + std::string(body) + " }" + call, "'f' writes through parameter 'n'");
            }
            for (const char* body : {"auto g = [n]() { n += 1; return n; }; print(g(), n);", "auto g = [=]() { n += 1; return n; }; print(g(), n);", "auto g = [n = n]() { n += 1; return n; }; print(g(), n);",
                                     "auto g = [](int& n) { n += 1; return n; }; int k = 1; print(g(k), n);"}) {
                const auto r = run("void f(int& n) { " + std::string(body) + " }" + call);
                check_eq(std::string(), r.error, body);
                check_eq(std::string("21\n1\n"), r.output, body);
            }
            for (const char* made : {"[m = ++v]() { return m; }", "[m = ++this->v]() { return m; }", "[this](int b = ++v) { return b; }", "[=](int b = ++this->v) { return b; }", "[=]() { return ++v; }"}) {
                CHECK_ERROR("class A { int v = 1; int m() { auto g = " + std::string(made) + "; return g(); } } const A a; a.m();", "'a' is const and 'm' writes its receiver");
            }
            for (const char* made : {"[v = 1]() { return ++v; }", "[r]() { return ++r; }", "[=]() { return ++r; }", "[this](int b = v + 1) { return b; }"}) {
                const auto r = run("class A { int v = 1; int m() { int& r = v; auto g = " + std::string(made) + "; return g(); } } const A a; print(a.m(), a.v);");
                check_eq(std::string(), r.error, made);
                check_eq(std::string("21\n"), r.output, made);
            }
        });

        test("const_is_not_part_of_a_signature", [this]() {
            const auto r = run("class A { void m(int& x) { } void m(const int& x) { } }");
            check_true(contains(r.error, "'m' is already defined with parameters (int&)"), r.error);
            CHECK_ERROR("function f() { } function f() { }", "'f' is already defined");
        });

        // ------------------------------------------------------------------ loops, bindings, captures
        test("range_for_over_a_const", [this]() {
            CHECK_ERROR("function f(array<int> xs) { for (const auto& x : xs) { x = 1; } }", "cannot assign to const 'x'");
            CHECK_ERROR("const array<int> xs = [1]; for (auto& x : xs) { x = 1; }", "cannot assign to const 'x'");
            CHECK_ERROR("const array<int> xs = [1]; for (int& x : xs) { }", "cannot bind 'x' (declared int&) to an element of const 'xs'");
            check_eq(std::string("3\n"), run("const array<int> xs = [1, 2]; int t = 0; for (auto x : xs) { x += 1; t += 0; } for (const auto& x : xs) { t += x; } print(t);").output);
            CHECK_ERROR("const map<string, int> m = {\"a\": 1}; for (auto& [k, v] : m) { v = 2; }", "cannot assign to const 'v'");
            // const alone is const auto, as in a declaration
            check_eq(std::string("3 a1\n"), run("array<int> xs = [1, 2]; int t = 0; for (const x : xs) { t += x; } map<string, int> m = {\"a\": 1}; for (const [k, v] : m) { print(t, \" \", k, v); }").output);
            CHECK_ERROR("array<int> xs = [1]; for (const x : xs) { x = 2; }", "cannot assign to const 'x'");
            CHECK_ERROR("map<string, int> m = {\"a\": 1}; for (const [k, v] : m) { v = 2; }", "cannot assign to const 'v'");
            CHECK_ERROR("map<string, int> m = {\"a\": 1}; for (const auto& [k, v] : m) { v = 2; }", "cannot assign to const 'v'");
            CHECK_ERROR("array<int> xs = [1]; for (const : xs) { }", "a range-for's const variable needs a name: for (const x : xs)");
            // over value elements of a known class a write through the const variable fails the load, whatever spells it
            const std::string monster = "class M { int hp = 10; void hit(int n) { hp -= n; } int left() { return hp; } }\n";
            for (const char* spelled : {"const m", "const auto m", "const auto& m", "const M m", "const M& m"}) {
                const std::string loop = monster + "array<M> pack = [M(), M()]; for (" + spelled + " : pack) ";
                CHECK_ERROR(loop + "{ m.hit(1); }", "static check failed");
                CHECK_ERROR(loop + "{ m.hit(1); }", "cannot call 'hit' on 'm': 'm' is const and 'hit' writes its receiver");
                CHECK_ERROR(loop + "{ m.hp = 1; }", "cannot assign to 'm.hp': 'm' is const");
                check_eq(std::string("1010"), run(loop + "{ print(m.left(), skip_newline); }").output);
            }
            CHECK_ERROR(monster + "map<string, M> named = {\"a\": M()}; for (const [k, v] : named) { v.hit(1); }", "error: cannot call 'hit' on 'v': 'v' is const and 'hit' writes its receiver");
            CHECK_ERROR(monster + "map<string, M> named = {\"a\": M()}; for (const auto& [k, v] : named) { v.hp = 1; }", "error: cannot assign to 'v.hp': 'v' is const");
            // elements the load cannot type are the run's to refuse; a const handle keeps its object writable
            const auto late = run(monster + "var pack = [M()]; for (const m : pack) { m.hit(1); }");
            check_true(contains(late.error, "Cannot call 'hit' on 'm': 'm' is const and 'hit' writes its receiver") && !contains(late.error, "static check failed"), late.error);
            check_eq(std::string("98"), run(monster + "array<shared_ptr<M>> pack = [new M()]; for (const m : pack) { m.hit(1); print(m.hp, skip_newline); }"
                                                      " map<string, shared_ptr<M>> named = {\"a\": pack[0]}; for (const [k, v] : named) { v.hp -= 1; print(v.left(), skip_newline); }").output);
            CHECK_ERROR(monster + "array<shared_ptr<M>> pack = [new M()]; for (const m : pack) { m = null; }", "cannot assign to const 'm'");
            // the class a loop spells is what its variable is, over handles too, as `const M& m = pack[0];` is
            for (const char* spelled : {"const M& m", "const M m"}) {
                const std::string loop = monster + "array<shared_ptr<M>> pack = [new M()]; for (" + spelled + " : pack) { ";
                CHECK_ERROR(loop + "m.hp = 1; }", "error: cannot assign to 'm.hp': 'm' is const");
                CHECK_ERROR(loop + "m.hp += 1; }", "error: cannot assign to 'm.hp': 'm' is const");
                CHECK_ERROR(loop + "m.hit(1); }", "error: cannot call 'hit' on 'm': 'm' is const and 'hit' writes its receiver");
                check_eq(std::string("10"), run(loop + "print(m.left(), skip_newline); }").output);
            }
            check_eq(std::string("8"), run(monster + "array<shared_ptr<M>> pack = [new M()]; for (const shared_ptr<M>& m : pack) { m.hp -= 1; } for (const auto& m : pack) { m.hit(1); }"
                                                      " print(pack[0].hp, skip_newline);").output);
        });

        test("captures_keep_constness_like_cpp", [this]() {
            CHECK_ERROR("function f() { const int a = 1; auto g = [a]() { a = 2; }; }", "cannot assign to const 'a'");
            CHECK_ERROR("function f() { const int a = 1; auto g = [&a]() { a = 2; }; }", "cannot assign to const 'a'");
            const auto r = run(R"JS(
                function f() { const int a = 1; auto g = [b = a]() { b += 1; return b; }; return g(); }
                print(f());
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("2\n"), r.output);
        });

        test("destructuring_and_for_init", [this]() {
            CHECK_ERROR("function f() { const auto [a, b] = [1, 2]; a = 3; }", "cannot assign to const 'a'");
            CHECK_ERROR("function f() { for (const int i = 0; i < 3; i++) { } }", "cannot assign to const 'i'");
            CHECK_ERROR("function f() { const [a, b] = [1, 2]; b = 3; }", "cannot assign to const 'b'");
            CHECK_ERROR("function f() { for (const i = 0; i < 3; i++) { } }", "cannot assign to const 'i'");
            check_eq(std::string("3 0\n"), run("const [a, b] = [1, 2]; int n = 0; for (const start = 0; n < 2; n++) { } print(a + b, \" \", n - 2);").output);
            CHECK_ERROR("class M { int hp = 1; void hit() { hp -= 1; } } array<M> pack = [M(), M()]; const [a, b] = pack; a.hit();",
                        "error: cannot call 'hit' on 'a': 'a' is const and 'hit' writes its receiver");
        });

        // ------------------------------------------------------------------ class constants
        test("class_constants_are_static", [this]() {
            const auto r = run(R"JS(
                class Hero {
                    const int MAX_HP = 100;
                    static const float SPEED = 2.5;
                    int hp = 0;
                    void heal() { hp = MAX_HP; }
                }
                Hero h;
                h.heal();
                print(h.hp, " ", Hero::MAX_HP, " ", Hero::SPEED);
            )JS");
            check_eq(std::string(""), r.error);
            check_eq(std::string("100 100 2.5\n"), r.output);
            CHECK_ERROR("class C { const int K = 1; } C::K = 2;", "cannot assign to const 'C::K'");
            CHECK_ERROR("class C { const int K = 1; void f() { K = 2; } }", "cannot assign to const 'K'");
            CHECK_ERROR("class C { const int K; }", "const 'K' needs an initializer");
        });

        // ------------------------------------------------------------------ program scope
        test("a_rerun_initializes_again", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            auto out = std::make_shared<std::ostringstream>();
            e->set_output_stream(out);
            const std::string src = "const int LIMIT = 7; print(LIMIT);";
            e->execute(src);
            e->execute(src);
            check_eq(std::string("7\n7\n"), out->str());
        });

        test("another_unit_cannot_store_to_a_const", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            e->execute("const int LIMIT = 7;");
            std::string err;
            try { e->execute("LIMIT = 8;"); } catch (const std::exception& ex) { err = ex.what(); }
            check_true(contains(err, "cannot assign to const 'LIMIT'"), err);
            err.clear();
            try { e->add_global("LIMIT", script_value(script_int(9), e.get())); } catch (const std::exception& ex) { err = ex.what(); }
            check_true(contains(err, "Cannot assign to 'LIMIT': it is read-only"), err);
        });

        // ------------------------------------------------------------------ folding and hot reload
        test("a_redefined_class_constant_reaches_every_use", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            e->execute("class C { const int K = 1; } int readk() { return C::K; }");
            check_eq(script_int(1), e->execute("readk();").as_int());
            check_eq(script_int(1), e->execute("readk();").as_int());
            e->execute("class C { const int K = 2; }");
            check_eq(script_int(2), e->execute("readk();").as_int());
            e->execute("class C { static int K = 3; }");   // no longer a const: a mutable static keeps its value, the read is general again
            check_eq(script_int(2), e->execute("readk();").as_int());
            e->execute("C::K = 5;");
            check_eq(script_int(5), e->execute("readk();").as_int());
        });

        test("a_running_frame_sees_the_new_value", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            engine* raw = e.get();
            e->add_function("redefine", [raw](script_int k) {
                raw->execute("class C { const int K = " + std::to_string(k) + "; }");
                return k;
            });
            e->execute(R"JS(
                class C { const int K = 1; }
                int run() { int t = 0; for (int i = 0; i < 4; i++) { t += C::K; if (i == 1) { redefine(10); } } return t; }
            )JS");
            check_eq(script_int(22), e->execute("run();").as_int());
        });

        test("a_reopened_namespace_constant", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            e->execute("namespace cfg { const int W = 3; } int w() { return cfg::W; }");
            check_eq(script_int(3), e->execute("w();").as_int());
            check_eq(script_int(3), e->execute("w();").as_int());
            e->execute("namespace cfg { const int W = 4; }");
            check_eq(script_int(4), e->execute("w();").as_int());
        });

        // ------------------------------------------------------------------ enums
        test("an_enum_name_is_a_const_map", [this]() {
            check_true(contains(run("enum Dir { n, e } Dir = 5;").error, "cannot assign to const 'Dir'"));
            check_true(contains(run("enum Dir { n, e } Dir[\"s\"] = 2;").error, "'Dir' is const"));
            const auto r = run("enum Dir { n, e } int d = Dir::e; d = Dir::n; print(d, \" \", Dir.e, \" \", Dir.size());");
            check_eq(std::string(""), r.error);
            check_eq(std::string("0 e 2\n"), r.output);
        });

        test("a_redefined_enum_reaches_every_use", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            e->execute("enum Fx { fire, poison } int p() { return Fx::poison; } int q() { int t = 0; for (int i = 0; i < 3; i++) { t += Fx.poison; } return t; }");
            check_eq(script_int(1), e->execute("p();").as_int());
            check_eq(script_int(1), e->execute("p();").as_int());
            check_eq(script_int(3), e->execute("q();").as_int());
            e->execute("enum Fx { poison, fire }");
            check_eq(script_int(0), e->execute("p();").as_int());
            check_eq(script_int(0), e->execute("q();").as_int());
        });

        test("namespace_constants", [this]() {
            check_eq(std::string("3\n"), run("namespace cfg { const int W = 3; } print(cfg::W);").output);
            CHECK_ERROR("namespace cfg { const int W = 3; } cfg::W = 4;", "cannot assign to const 'cfg::W'");
        });

        // A write the run time decides (a path through a var, a method on a const var) raises where it stands when the function
        // holding it is called from another function's body: the VM grafts such a callee, and the graft's copy of the body carried
        // no guard, so the const was written. Each case's callee is on line 6; the error names that line and the whole stack.
        test("a_guarded_write_raises_in_a_function_another_function_calls", [this]() {
            const std::string prelude =
                "class Box { var items = [1, 2]; int n = 0; void set(int x) { n = x; } int get() { return n; } }\n"
                "const Box cb;\n"
                "const var cv = Box();\n"
                "const var carr = [1, 2, 3];\n"
                "void report(function body) { try { body(); print(\"ran\"); } catch (e) { print(e, \" @\", e.line, \" #\", e.stack.size()); } }\n";
            const std::string state = " print(cb.items, \" \", cb.n, \" \", cv.items, \" \", cv.n, \" \", carr);\n";
            const std::string untouched = "[1, 2] 0 [1, 2] 0 [1, 2, 3]\n";
            const std::string store = "Cannot assign to 'cv.n': it is read-only ('cv' is const)";
            struct guarded_case { const char* callee; const char* caller; std::string expected; bool warn_region = false; };
            const guarded_case cases[] = {
                {"void w() { cb.items.push(3); }", "void d() { w(); } report([]() { d(); });", "Cannot call 'push' on 'cb.items': 'cb' is const and 'push' changes it @6 #5\n"},
                {"void w() { cv.items.push(9); }", "void d() { w(); } report([]() { d(); });", "Cannot call 'push' on 'cv.items': 'cv' is const and 'push' changes it @6 #5\n"},
                {"void w() { cv.n = 5; }", "void d() { w(); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w() { ++cv.n; }", "void d() { w(); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w() { cv.n++; }", "void d() { w(); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w() { cv.n += 4; }", "void d() { w(); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w() { carr[0] = 9; }", "void d() { w(); } report([]() { d(); });", "Cannot assign to 'carr[0]': it is read-only ('carr' is const) @6 #5\n"},
                {"void w() { cv.set(6); }", "void d() { w(); } report([]() { d(); });", "Cannot call 'set' on 'cv': 'cv' is const and 'set' writes its receiver (line 1) @6 #5\n"},
                {"void w() { cv.n = 5; } void w2() { w(); }", "void d() { w2(); } report([]() { d(); });", store + " @6 #6\n"},
                {"void w() { cv.n = 5; } void w2() { w(); } void w3() { w2(); }", "void d() { w3(); } report([]() { d(); });", store + " @6 #7\n"},
                {"void w() { for (int i = 0; i < 2; ++i) { cv.n = i + 1; } }", "void d() { w(); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w(bool c) { if (c) { cv.n = 3; } }", "void d() { w(true); } report([]() { d(); });", store + " @6 #5\n"},
                {"void w() { cv.n = 5; }", "void d() { for (int i = 0; i < 3; ++i) { w(); } } report([]() { d(); });", store + " @6 #5\n"},
                {"int w(int a) { cv.n = a; return a + 1; }", "void d() { int r = w(4); print(r); } report([]() { d(); });", store + " @6 #5\n"},
                {"int w(int a) { cv.n = a; return a + 1; }", "void d() { int r = 1 + w(4) * 2; print(r); } report([]() { d(); });", store + " @6 #5\n"},
                {"int w(int a) { cv.n = a; return a + 1; }", "int d() { return w(4); } report([]() { print(d()); });", store + " @6 #5\n"},
                {"int w(int a) { cv.n = a; return a + 1; }", "void d() { if (w(4) > 0) { print(\"then\"); } } report([]() { d(); });", store + " @6 #5\n"},
                {"int w(int a) { cv.n = a; return a + 1; }", "void d() { auto l = (int a) => w(a); print(l(2)); } report([]() { d(); });", store + " @6 #6\n"},
                {"int w() { return cv.get() + 1; }", "void d() { print(w()); } report([]() { d(); });", "1\nran\n"},
                {"class H { void touch() { cv.n = 11; } void via() { touch(); } static void st() { cv.n = 12; } int calc(int a) { cv.n = a; return a * 2; } }",
                 "void d() { H h; h.touch(); } report([]() { d(); });", store + " @6 #5\n"},
                {"class H { void touch() { cv.n = 11; } void via() { touch(); } static void st() { cv.n = 12; } int calc(int a) { cv.n = a; return a * 2; } }",
                 "void d() { H h; h.via(); } report([]() { d(); });", store + " @6 #6\n"},
                {"class H { void touch() { cv.n = 11; } void via() { touch(); } static void st() { cv.n = 12; } int calc(int a) { cv.n = a; return a * 2; } }",
                 "void d() { H::st(); } report([]() { d(); });", store + " @6 #5\n"},
                {"class H { void touch() { cv.n = 11; } void via() { touch(); } static void st() { cv.n = 12; } int calc(int a) { cv.n = a; return a * 2; } }",
                 "void d() { H h; int r = h.calc(3); print(r); } report([]() { d(); });", store + " @6 #5\n"},
                // a warn region (the unit's first statement leads it) lets the load pass and the node raise its text when it is reached
                {"void w() { cb.n = 6; }", "void d() { w(); } report([]() { d(); });", "Cannot assign to 'cb.n': it is read-only ('cb' is const) @6 #5\n", true},
                {"int w(int a) { return a + (cb.n = 7); }", "void d() { print(w(1)); } report([]() { d(); });", "Cannot assign to 'cb.n': it is read-only ('cb' is const) @6 #5\n", true},
                {"void w(bool c) { if (c) { { cb.items.push(4); } } }", "void d() { w(true); } report([]() { d(); });",
                 "Cannot call 'push' on 'cb.items': 'cb' is const and 'push' changes it @6 #5\n", true},
                {"void w() { cast<Box&>(cb).n = 4; }", "void d() { w(); } report([]() { d(); });", "Cannot cast const 'cb' to Box&: cast<Box>(cb) copies it @6 #5\n", true},
                {"void w() { cb.n = 6; } void w2() { w(); } void w3() { w2(); }", "void d() { w3(); } report([]() { d(); });",
                 "Cannot assign to 'cb.n': it is read-only ('cb' is const) @6 #7\n", true},
                {"enum Lvl { low, mid, high } void w() { Lvl.clear(); }", "void d() { w(); } report([]() { d(); });",
                 "Cannot call 'clear' on 'Lvl': 'Lvl' is const and 'clear' changes it @6 #5\n", true},
            };
            std::string failures;
            for (const guarded_case& c : cases) {
                const std::string source = (c.warn_region ? "[[warn_mode]] " : "") + prelude + c.callee + "\n" + c.caller + state;
                const auto r = run(source);
                const std::string want = c.expected + untouched;
                if (!r.error.empty() || r.output != want) {
                    failures += std::string(c.callee) + " / " + c.caller + "\n  expected: " + want + "  got:      " + r.output + (r.error.empty() ? "" : "  error: " + r.error + "\n");
                }
            }
            check_true(failures.empty(), failures);
        });
    }
};

}   // namespace jai::foundry::tests

using const_tests = jai::foundry::tests::const_tests;
FOUNDRY_REGISTER(const_tests)
