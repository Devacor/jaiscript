#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <format>

namespace jai::foundry::tests {

class lambda_capture_tests : public suite {
public:
    lambda_capture_tests() : suite("Lambda Captures") {}
    
    void forge_tests() override {
        test("capture_lists_copy_or_share_the_locals_they_name", [this]() {
            const std::pair<const char*, int> cases[] = {
                {"[](auto x) -> auto { return x + 1; }(5)", 6},
                {"[=](auto x) -> auto { return x + 1; }(5)", 6},
                // function locals: [=] copies them (a top-level variable is a global, read when the lambda runs)
                {"function run() -> auto { auto x = 10; auto y = 20; auto z = 30; "
                 "auto lambda = [=](auto bonus) -> auto { return x + y + z + bonus; }; x = 100; y = 200; z = 300; "
                 "return lambda(5); } run();", 65},
                {"auto a = 1; auto b = 2; auto lambda = [&](auto multiplier) -> auto { a = a * multiplier; b = b * multiplier; "
                 "return a + b; }; auto result1 = lambda(10); auto result2 = lambda(2); result1 * 100 + result2;", 3060},
                {"function run() -> auto { auto x = 10; auto y = 20; auto counter = 0; "
                 "auto lambda = [=, &counter](auto bonus) -> auto { counter = counter + 1; return x + y + bonus + counter; }; "
                 "x = 100; y = 200; auto result1 = lambda(1); auto result2 = lambda(2); return result1 * 100 + result2; } run();", 3234},
                {"auto x = 10; auto y = 20; auto lambda = [x, y](auto bonus) -> auto { return x + y + bonus; }; x = 100; y = 200; lambda(5);", 35},
                {"auto counter = 0; auto increment = [&counter]() -> auto { counter = counter + 1; return counter; }; auto val1 = increment(); auto val2 = increment(); counter;", 2},
                {"auto f = [=]() -> auto { return 42; }; f()", 42},
                {"auto f = [=](auto x) -> auto { return x; }; f(99)", 99},
            };
            check_each(cases, [&](const auto& c) {
                auto eng = make_engine();
                check_eq(eng->execute(c.first).template as<int>(), c.second);
            });
        });

        test("a_for_loops_variable_is_its_own_each_iteration_for_a_reference_capture", [this]() {
            // top level (environment storage) and a function (frame slots); the value is copied forward ahead of the update
            const std::vector<std::pair<std::string, std::string>> cases = {
                {"array<var> f = []; for (int i = 0; i < 3; ++i) { f.push(() => i); } print(f[0](), f[1](), f[2]());", "012"},
                {"void run() { array<var> f = []; for (int i = 0; i < 3; ++i) { f.push(() => i); f.push([&]() { return i; }); f.push([&i]() { return i; }); "
                 "f.push(function() { return i; }); } string r = \"\"; for (auto g : f) { r += to_string(g()); } print(r); } run();", "000011112222"},
                {"array<var> f = []; for (int i = 0; i < 6; ++i) { f.push(() => i); auto bump = [&]() { i += 1; }; bump(); } print(f[0](), f[1](), f[2]());", "135"},
                {"void run() { array<var> f = []; for (int i = 0; i < 6; ++i) { f.push(() => i); auto bump = [&]() { i += 1; }; bump(); } print(f[0](), f[1](), f[2]()); } run();", "135"},
                {"void run() { array<var> f = []; for (int i = 0; i < 2; ++i) { f.push([&]() { i += 10; return i; }); } print(f[0](), \" \", f[0](), \" \", f[1]()); } run();", "10 20 11"},
                {"void run() { array<var> f = []; for (int i = 0; i < 4; ++i) { f.push(() => i); if (i % 2 == 0) { continue; } } print(f[0](), f[1](), f[2](), f[3]()); } run();", "0123"},
                {"void run() { array<var> f = []; for (int i = 0; i < 2; ++i) { for (int j = 0; j < 2; ++j) { f.push(() => i * 10 + j); } } "
                 "print(f[0](), \" \", f[1](), \" \", f[2](), \" \", f[3]()); } run();", "0 1 10 11"},
                {"void run() { array<var> f = []; for (int i = 0; i < 3; ++i) { f.push([i]() { return i; }); f.push([=]() { return i; }); } "
                 "string r = \"\"; for (auto g : f) { r += to_string(g()); } print(r); } run();", "001122"},
                // a loop inside a lambda the vm converts to capture slots
                {"int t() { int base = 0; var mk = [=]() { array<var> f = []; for (int i = 0; i < 3; ++i) { f.push(() => i); } return f[0]() * 100 + f[1]() * 10 + f[2]() + base; }; return mk(); } print(t());", "12"},
                // the copy runs only for an iteration whose variable a lambda still holds
                {"int copies = 0; class C { int n = 0; C() {} C(const C& o) { n = o.n; copies += 1; } }\n"
                 "array<var> f = []; for (C c = C(); c.n < 4; c.n += 1) { if (c.n == 1) { f.push(() => c.n); } } print(f[0](), \" \", copies);", "1 1"},
                // a variable declared in a loop body is the iteration's
                {"void run() { array<var> f = []; int n = 0; while (n < 3) { int k = n * 10; f.push([&]() { k += 1; return k; }); n += 1; } print(f[0](), \" \", f[1](), \" \", f[2]()); } run();", "1 11 21"},
                {"int total = 0; for (int i = 0; i < 4; ++i) { auto add = [&]() { total += i; }; add(); } print(total);", "6"},
            };
            check_outputs(cases, {}, true);
        });

        test("nested_lambda_reads_the_declaring_frame_not_the_creating_frame", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var stored = null;
                function stash(var cb) -> void { stored = cb; }
                function with_probe(var cb) -> void { cb(7); }
                var run = [=](int outer) -> void {
                    with_probe([=](var probe) -> void {
                        stash([outer, probe]() -> int { return probe * 10 + outer; });
                    });
                };
                run(3);
                stored()
            )");
            check_eq((int64_t)73, result.as_int());
        });

        test("explicit_capture_forwarded_only_through_a_nested_capture_list", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var stored = null;
                function stash(var cb) -> void { stored = cb; }
                function with_probe(var cb) -> void { cb(7); }
                var run = [=](int outer) -> void {
                    with_probe([outer](var probe) -> void {
                        stash([outer, probe]() -> int { return probe * 10 + outer; });
                    });
                };
                run(3);
                stored()
            )");
            check_eq((int64_t)73, result.as_int());
        });

        test("default_capture_chains_through_two_lambda_levels", [this]() {
            auto eng = make_engine();
            auto direct = eng->execute(R"(
                function f(int k) -> int { var g = [=]() -> int { var h = [=]() -> int { return k; }; return h(); }; return g(); }
                f(9)
            )");
            check_eq((int64_t)9, direct.as_int());
            auto mixed = eng->execute(R"(
                function f2(int k) -> int { int j = 1; var g = [=](int m) -> int { var h = [=]() -> int { return k + m + j; }; return h(); }; return g(2); }
                f2(9)
            )");
            check_eq((int64_t)12, mixed.as_int());
            auto bare = eng->execute(R"(
                function f3(int k) -> int { var g = [k]() -> int { var h = [k]() -> int { return k; }; return h(); }; return g(); }
                f3(4)
            )");
            check_eq((int64_t)4, bare.as_int());
            auto bound = eng->execute(R"(
                function f4(int a) -> int {
                    array<int> arr = [5, 6];
                    auto g = [=]() -> int { auto [x, y] = arr; return x + y; };
                    auto h = [arr]() -> int { auto [x, y] = arr; return x - y; };
                    auto k = [=]() -> int { auto inner = [z = a]() -> int { return z; }; return inner(); };
                    return g() * 100 + h() * 10 + k();
                }
                f4(4)
            )");
            check_eq((int64_t)1094, bound.as_int());
        });

        test("by_reference_capture_chains_writes_to_the_declaring_local", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                function f() -> int { int k = 1; var g = [&]() -> void { var h = [&]() -> void { k = 5; }; h(); }; g(); return k; }
                f()
            )");
            check_eq((int64_t)5, result.as_int());
        });

        test("nested_lambda_chain_replays_on_every_creation", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var made = [];
                function make(int seed) -> void { var g = [=]() -> int { var h = [=]() -> int { return seed; }; return h(); }; made.push(g); }
                make(1); make(2); make(3);
                made[0]() * 100 + made[1]() * 10 + made[2]()
            )");
            check_eq((int64_t)123, result.as_int());
        });

        // Capture-source ladder (detail/capture_ladder.hpp): the source of a captured name
        // is the enclosing frame's slot, then the member scope, then the environment chain,
        // so a same-named global never wins over a local, a parameter or a field. Every row
        // runs on both backends and pins byte parity; each shape also runs WITHOUT the global
        // (the control that was always green).
        auto run_both = [](const std::string& src, bool warn_region = false) {
            std::string out[2];
            int idx = 0;
            for (bool use_vm : {false, true}) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
                e->execution_budget(0);
                jai::stdlib::register_all(e);
                try { out[idx] = e->execute(warn_region ? "[[warn_mode]]; " + src : src).to_string(); }
                catch (const std::exception& ex) { out[idx] = std::string("ERROR: ") + ex.what(); }
                ++idx;
            }
            return std::make_pair(out[0], out[1]);
        };
        auto expect = [this, run_both](const std::string& src, const std::string& expected, const char* what) {
            auto [i_out, v_out] = run_both(src);
            check_eq(expected, i_out, std::string(what) + " (interpreter)");
            check_eq(expected, v_out, std::string(what) + " (vm)");
        };
        const std::string with_global = "int a = 5;\n";
        const std::string report = " to_string(f()) + \"|\" + to_string(a)";

        test("default_ref_capture_local_over_same_named_global", [expect, with_global, report]() {
            const std::string f = "int f() { int a = 1; auto lam = [&]() { return a * 10; }; a = 11; return lam(); }";
            expect(with_global + f + report, "110|5", "[&] cell-shares the local, not the global");
            expect(f + " to_string(f())", "110", "[&] without a global");
        });

        test("bare_capture_local_over_same_named_global", [expect, with_global, report]() {
            const std::string f = "int f() { int a = 1; auto lam = [=]() { return a * 10; }; a = 11; return lam(); }";
            expect(with_global + f + report, "10|5", "[=] snapshots the local, not the global");
            expect(f + " to_string(f())", "10", "[=] without a global");
            const std::string f2 = "int f() { int a = 1; auto lam = [=]() { return a * 10; }; return lam(); }";
            expect(with_global + f2 + report, "10|5", "[=] without a later mutation");
        });

        test("explicit_captures_local_over_same_named_global", [expect, with_global, report]() {
            const std::string fr = "int f() { int a = 1; auto lam = [&a]() { return a * 10; }; a = 11; return lam(); }";
            const std::string fv = "int f() { int a = 1; auto lam = [a]() { return a * 10; }; a = 11; return lam(); }";
            expect(with_global + fr + report, "110|5", "[&a] cell-shares the local");
            expect(with_global + fv + report, "10|5", "[a] snapshots the local");
            expect(fr + " to_string(f())", "110", "[&a] without a global");
            expect(fv + " to_string(f())", "10", "[a] without a global");
        });

        test("captured_parameter_shadows_global", [expect, with_global]() {
            const std::string f = "int f(int a) { auto r = [&]() { return a * 10; }; auto v = [=]() { return a * 10; }; auto b = [a]() { return a * 10; }; return r() * 10000 + v() * 100 + b(); }";
            expect(with_global + f + " to_string(f(2)) + \"|\" + to_string(a)", "202020|5", "a parameter is captured over the global");
            expect(f + " to_string(f(2))", "202020", "a parameter without a global");
        });

        test("nested_lambdas_capture_local_over_global", [expect, with_global, report]() {
            const std::string rr = "int f() { int a = 1; auto outer = [&]() { auto inner = [&]() { return a * 10; }; return inner(); }; a = 11; return outer(); }";
            const std::string vv = "int f() { int a = 1; auto outer = [=]() { auto inner = [=]() { return a * 10; }; return inner(); }; a = 11; return outer(); }";
            const std::string bb = "int f() { int a = 1; auto outer = [a]() { auto inner = [a]() { return a * 10; }; return inner(); }; a = 11; return outer(); }";
            const std::string xr = "int f() { int a = 1; auto outer = [&a]() { auto inner = [&]() { return a * 10; }; return inner(); }; a = 11; return outer(); }";
            const std::string mut = "int f() { int a = 1; auto outer = [&]() { auto inner = [&]() { a = a + 1; return a; }; inner(); return a; }; int r = outer(); return r * 100 + a; }";
            const std::string own = "int f() { int a = 1; auto outer = [&]() { auto inner = [&]() { int b = 2; return a * 10 + b; }; return inner(); }; return outer(); }";
            expect(with_global + rr + report, "110|5", "[&] through two levels");
            expect(with_global + vv + report, "10|5", "[=] through two levels");
            expect(with_global + bb + report, "10|5", "[a] through two levels");
            expect(with_global + xr + report, "110|5", "[&a] outer, [&] inner");
            expect(with_global + mut + report, "202|5", "nested mutation lands in the local, the global is untouched");
            expect(with_global + own + report, "12|5", "the inner lambda's own local stays its own");
            expect(rr + " to_string(f())", "110", "[&] two levels without a global");
            expect(mut + " to_string(f())", "202", "nested mutation without a global");
        });

        test("method_local_capture_shadows_field", [expect]() {
            const std::string cls =
                "int a = 5; int g = 500;\n"
                "class C {\n"
                "  int a = 7; int g = 70;\n"
                "  int m() { int a = 1; auto lam = [&]() { a = a + 1; return a; }; int r = lam(); return r * 1000 + a * 10 + this.a; }\n"
                "  int mv() { int a = 1; auto lam = [=]() { return a; }; a = 11; return lam() * 10 + this.a; }\n"
                "  int mb() { int a = 1; auto lam = [a]() { return a; }; a = 11; return lam() * 10 + this.a; }\n"
                "  int p(int a) { auto lam = [&]() { return a; }; return lam(); }\n"
                "  int gg() { int g = 1; auto lam = [&]() { g = g + 1; return g; }; int r = lam(); return r * 1000 + g * 10; }\n"
                "}\n";
            expect(cls + "to_string(C().m()) + \"|\" + to_string(a)", "2027|5", "[&] local over field over global");
            expect(cls + "to_string(C().mv()) + \"|\" + to_string(a)", "17|5", "[=] local over field");
            expect(cls + "to_string(C().mb()) + \"|\" + to_string(a)", "17|5", "[a] local over field");
            expect(cls + "to_string(C().p(3)) + \"|\" + to_string(a)", "3|5", "[&] parameter over field");
            expect(cls + "C c = C(); to_string(c.gg()) + \"|\" + to_string(c.g) + \"|\" + to_string(g)", "2020|70|500", "[&] local over field over global, all three untouched");
        });

        test("method_ref_capture_of_bare_field_cell_shares_field_over_global", [expect]() {
            // Fields outrank globals for the default captures; an EXPLICIT [g] / [&g] names a
            // member, which is not a capturable variable (C++: ill-formed) - the same text
            // the no-global shape always raised, and the global is never touched
            const std::string cls =
                "int g = 500;\n"
                "class C {\n"
                "  int g = 70;\n"
                "  int fref() { auto l = [&]() { g = g + 1; return g; }; int r = l(); return r * 100 + g; }\n"
                "  int fval() { auto l = [=]() { return g; }; g = 71; return l(); }\n"
                "  int fex() { auto l = [g]() { return g; }; return l(); }\n"
                "  int fexr() { auto l = [&g]() { g = g + 1; return g; }; int r = l(); return r * 100 + g; }\n"
                "}\n";
            expect(cls + "to_string(C().fref()) + \"|\" + to_string(g)", "7171|500", "[&] cell-shares the field");
            expect(cls + "to_string(C().fval()) + \"|\" + to_string(g)", "71|500", "[=] reads the live field");
            expect(cls + "string m = \"\"; try { C().fex(); } catch (e) { m = e; } m + \"|\" + to_string(g)",
                   "Cannot capture undefined variable 'g'|500", "[g] names a member: not capturable, global untouched");
            expect(cls + "string m = \"\"; try { C().fexr(); } catch (e) { m = e; } m + \"|\" + to_string(g)",
                   "Cannot capture undefined variable 'g'|500", "[&g] names a member: not capturable, global untouched");
            const std::string no_global = "[[warn_mode]];\nclass C { int g = 70; int fex() { auto l = [g]() { return g; }; return l(); } }\n";
            expect(no_global + "string m = \"\"; try { C().fex(); } catch (e) { m = e; } m",
                   "Cannot capture undefined variable 'g'", "[g] of a field without a global keeps its text");
        });

        test("default_capture_in_a_method_calls_a_bare_method", [expect]() {
            // A default capture that names a method captures the instance, as naming this does; [] captures nothing
            const std::string cls =
                "int twice(int a_x) { return -1; }\n"
                "class Base { int inherited(int a_x) { return a_x + 1000; } }\n"
                "class C : Base {\n"
                "  int bonus = 3;\n"
                "  int twice(int a_x) { return a_x * 2 + bonus; }\n"
                "  int arrow() { var f = x => x + twice(1); return f(10); }\n"
                "  int byRef() { var f = [&](int x) { return x + twice(1); }; return f(10); }\n"
                "  int byCopy() { var f = [=](int x) { return x + twice(1); }; return f(10); }\n"
                "  int functionForm() { var f = function(x) { return x + twice(1); }; return f(10); }\n"
                "  int snapshot() { var f = [=]() { return bonus * 100 + twice(0); }; bonus = 4; return f(); }\n"
                "  int base() { var f = x => inherited(x); return f(1); }\n"
                "  int hidden() { var f = x => secret(x); return f(1); }\n"
                "  int local() { var twice = x => 7; var f = x => twice(x); return f(1); }\n"
                "  var escaping() { return x => twice(x); }\n"
                "private:\n"
                "  int secret(int a_x) { return a_x + 50; }\n"
                "}\n";
            expect(cls + "C c; `${c.arrow()}|${c.byRef()}|${c.byCopy()}|${c.functionForm()}`", "15|15|15|15", "a bare method call in each default-capture form");
            expect(cls + "C c; to_string(c.snapshot())", "404", "[=] reads the live field beside the method call");
            expect(cls + "C c; `${c.base()}|${c.hidden()}|${c.local()}`", "1001|51|7", "inherited, private and a local of the method's name");
            expect(cls + "var f = C().escaping(); to_string(f(2))", "7", "the lambda keeps the instance");
            expect("[[warn_mode]];\n" + cls + "class D : C { int none() { var f = [](int x) { return x + twice(1); }; return f(10); } }\n"
                   "string m = \"\"; try { D().none(); } catch (e) { m = e; } m",
                   "Lambda capture list does not capture enclosing name 'twice'; name it, or use [this], [=] or [&]", "[] reaches no method");
        });

        test("a_lambda_captures_the_members_its_nested_lambdas_name", [expect]() {
            const std::string cls =
                "int bonus = -100;\n"
                "int died = 0;\n"
                "int twice(int a_x) { return -1; }\n"
                "class Caller { int bonus = 500; int twice(int a_x) { return -7; } int run(var a_f) { return a_f(); } }\n"
                "class C {\n"
                "  int bonus = 3;\n"
                "  int twice(int a_x) { return a_x * 2 + bonus; }\n"
                "  int arrowField() { var f = () => { var g = x => bonus + x; return g(5); }; return f(); }\n"
                "  int arrowMethod() { var f = () => { var g = x => twice(x); return g(5); }; return f(); }\n"
                "  int refField() { var f = [&]() { var g = [&](int x) { return bonus + x; }; return g(5); }; return f(); }\n"
                "  int refMethod() { var f = [&]() { var g = [&](int x) { return twice(x); }; return g(5); }; return f(); }\n"
                "  int copyField() { var f = [=]() { var g = [=](int x) { return bonus + x; }; return g(5); }; return f(); }\n"
                "  int copyMethod() { var f = [=]() { var g = [=](int x) { return twice(x); }; return g(5); }; return f(); }\n"
                "  int threeDeep() { var f = () => { var g = () => { var h = x => bonus + twice(x); return h(5); }; return g(); }; return f(); }\n"
                "  int write() { var f = [&]() { var g = [&]() { bonus = bonus + 1; }; g(); }; f(); return bonus; }\n"
                "  int liveCopy() { var f = [=]() { var g = [=]() { return bonus; }; return g(); }; bonus = 9; return f(); }\n"
                "  int liveInner() { var f = [&]() { var g = [=]() { return bonus; }; bonus = 5; return g(); }; bonus = 9; return f(); }\n"
                "  int writeCopy() { var f = [=]() { var g = [&]() { bonus += 1; }; g(); return bonus; }; int r = f(); return r * 100 + bonus; }\n"
                "  var fieldOnly() { return [&]() { return bonus; }; }\n"
                "  ~C() { died += 1; }\n"
                "  int ownLocal() { var f = () => { int bonus = 40; var g = x => bonus + x; return g(5); }; return f(); }\n"
                "  var escaping() { return () => { var g = x => bonus + twice(x); return g(5); }; }\n"
                "}\n";
            expect(cls + "C c; `${c.arrowField()}|${c.arrowMethod()}|${c.refField()}|${c.refMethod()}|${c.copyField()}|${c.copyMethod()}`",
                   "8|13|8|13|8|13", "a nested lambda's field and method in each default-capture form");
            expect(cls + "C c; `${c.threeDeep()}|${c.write()}|${c.ownLocal()}`", "16|4|45", "three deep, a write through [&], the outer lambda's own local");
            expect(cls + "`${C().liveCopy()}|${C().liveInner()}|${C().writeCopy()}`", "9|5|404", "[=] reads and writes the instance's field, as C++'s captured this does");
            expect(cls + "string r = \"\"; void run() { var f; { C c; f = c.fieldOnly(); } r = `${died}`; f = null; r += `|${died}`; } run(); r", "0|1",
                   "a lambda that names a field keeps its instance");
            expect(cls + "to_string(Caller().run(C().escaping()))", "16", "called from another class's method");
            expect("[[warn_mode]];\n" + cls + "class D : C { int none() { var f = []() { var g = [&](int x) { return bonus + x; }; return g(5); }; return f(); } }\n"
                   "string m = \"\"; try { D().none(); } catch (e) { m = e; } m",
                   "Lambda capture list does not capture enclosing name 'bonus'; name it, or use [this], [=] or [&]", "[] admits no member for a nested lambda");
        });

        // a base method's bare name reaches a member its receiver's class declares, a derived class's included: its [] lambda naming
        // one is refused for that receiver alone, whichever receiver made the lambda first
        test("a_base_methods_capture_free_lambda_is_judged_for_each_receiver", [this, expect]() {
            const std::string cls =
                "enum Op { a, b, c, d }\n"
                "class Shadow { int d = 40; }\n"
                "class B { int lam() { auto l = []() { return Op.d; }; return l(); } int direct() { return Op.d; } }\n"
                "class D : B { Shadow Op; }\n"
                "class F : B { static Shadow Op; }\n"
                "class G : B { int other = 1; }\n"
                "string t(var o) { try { return to_string(o.lam()); } catch (e) { return e == \"Lambda capture list does not capture enclosing name 'Op'; "
                "name it, or use [this], [=] or [&]\" ? \"E\" : e; } }\n"
                "B b; D d; F f; G g;\n";
            expect(cls + "`${t(d)}|${t(b)}|${t(d)}|${t(b)}|${d.direct()}|${b.direct()}`", "E|3|E|3|40|3", "the derived receiver first");
            expect(cls + "`${t(b)}|${t(d)}|${t(b)}|${t(d)}`", "3|E|3|E", "the base receiver first");
            expect(cls + "array<var> rs = [d, g, f, g, d, g, b, f, b];\nstring r = \"\";\nfor (int k = 0; k < 2; ++k) { for (var o : rs) { r += t(o); } r += \"|\"; }\nr",
                   "E3403E33403|E3403E33403|", "derived receivers alternating, one without the name between two that declare it (a static needs no capture)");
            // a class declared again with the name, its live instance migrating: the next creation is judged for the new members
            for (bool use_vm : {false, true}) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
                jai::stdlib::register_all(e);
                std::string out = e->execute(cls + "`${t(g)}${t(g)}`").to_string();
                out += "|" + e->execute("class G : B { int other = 1; Shadow Op; }\n`${t(g)}${t(d)}${t(b)}`").to_string();
                check_eq(std::string("33|EE3"), out, std::string("a redeclared receiver class (") + (use_vm ? "vm" : "interpreter") + ")");
            }
        });

        test("weak_this_captures_the_instance_without_keeping_it", [expect]() {
            const std::string cls =
                "int died = 0;\n"
                "class Timer {\n"
                "  int ticks = 0;\n"
                "  var callback;\n"
                "  ~Timer() { died += 1; }\n"
                "  var weak() { return [weak_this]() { if (weak_this.expired()) { return -1; } var self = weak_this.lock(); self.ticks += 1; return self.ticks; }; }\n"
                "  var weakBesideDefault(int a_step) { return [=, weak_this]() { if (weak_this.expired()) { return -1; } return weak_this.lock().ticks + a_step; }; }\n"
                "  var insideStrong() { return () => { var inner = [weak_this]() { return weak_this.expired(); }; return inner(); }; }\n"
                "  var insideWeak() { return [weak_this]() { var inner = [weak_this]() { return weak_this.expired(); }; return inner(); }; }\n"
                "  void tie() { callback = [weak_this]() { return weak_this.expired(); }; }\n"
                "}\n";
            expect(cls + "string r = \"\"; void run() { var f; var g; var n; { Timer t; f = t.weak(); g = t.weakBesideDefault(10); n = t.insideWeak(); "
                   "r = `${f()}|${g()}|${n()}|${died}`; } r += `|${died}|${f()}|${g()}|${n()}`; } run(); r",
                   "1|11|false|0|1|-1|-1|true", "the instance dies with its scope; the lambdas find it expired");
            expect(cls + "string r = \"\"; void run() { var s; { Timer t; s = t.insideStrong(); } r = `${died}|${s()}`; s = null; r += `|${died}`; } run(); r",
                   "0|false|1", "an enclosing default capture holds the instance a nested [weak_this] is made from");
            expect(cls + "void run() { Timer t; t.tie(); } run(); to_string(died)", "1", "an instance that holds its own [weak_this] lambda is no cycle");
            expect("[[warn_mode]];\nstring m = \"\"; try { var f = [weak_this]() { return 1; }; } catch (e) { m = e; } m",
                   "Cannot capture undefined variable 'weak_this'", "no instance to capture");
        });

        test("a_copy_rebinds_the_lambdas_it_holds_to_itself", [expect]() {
            // A lambda an object holds by value that is bound to the object, or to a value-held part of it, is bound to the
            // copy's part: the copy behaves as a save and a load of the object would. Anything else it reaches stays shared
            const std::string cls =
                "int total = 0;\n"
                "class Inner { int n = 0; var bump; void arm() { bump = [this]() { n += 1; return n; }; } }\n"
                "class Outer {\n"
                "  Inner inner; int hits = 0; var poke; var outside; var counted; var shared; var weak; var bound;\n"
                "  array<var> list; map<string, var> named; var same;\n"
                "  void arm(Inner& a_other) {\n"
                "    inner.arm(); poke = inner.bump; outside = a_other.bump;\n"
                "    int count = 0;\n"
                "    counted = [this, count]() { count += 1; hits += 1; return count; };\n"
                "    shared = [this, &total]() { total += 1; hits += 1000; return total; };\n"
                "    weak = [weak_this]() { return weak_this.expired() ? -1 : weak_this.lock().hits; };\n"
                "    bound = reflect::bind(this, \"score\");\n"
                "    list.push([this]() { hits += 10; return hits; });\n"
                "    named[\"h\"] = [this]() { hits += 100; return hits; };\n"
                "    same = counted;\n"
                "  }\n"
                "  int score() { return hits; }\n"
                "}\n"
                "Inner elsewhere; elsewhere.arm();\n"
                "Outer a; a.arm(elsewhere); a.counted();\n";
            expect(cls + "Outer b = a; b.poke(); b.poke(); `${a.inner.n}|${b.inner.n}`", "0|2", "a lambda bound to a value-held part binds to the copy's part");
            expect(cls + "Outer b = a; b.outside(); `${elsewhere.n}|${a.inner.n}|${b.inner.n}`", "1|0|0", "a lambda bound to another object stays bound to it");
            expect(cls + "Outer b = a; `${b.counted()}|${b.same()}|${a.counted()}|${a.hits}|${b.hits}`", "2|3|2|2|3",
                   "a copied capture is the copy's own, and two fields holding one lambda hold one lambda in the copy");
            expect(cls + "Outer b = a; b.shared(); a.shared(); `${total}|${a.hits}|${b.hits}`", "2|1001|1001", "a by-reference capture stays shared");
            expect(cls + "Outer b = a; b.hits = 7; `${a.weak()}|${b.weak()}|${a.bound()}|${b.bound()}`", "1|7|1|7", "weak_this and a bound method name the copy");
            expect(cls + "Outer b = a; b.list[0](); b.named[\"h\"](); `${a.hits}|${b.hits}`", "1|111", "lambdas in container fields");
            expect(cls + "void drive(Outer a_o) { a_o.counted(); a_o.poke(); } drive(a); array<Outer> all; all.push(a); all[0].poke(); "
                   "map<string, Outer> by; by[\"k\"] = a; by[\"k\"].poke(); Outer c; c = a; c.poke(); Outer d = cast<Outer>(a); d.poke(); "
                   "auto e = new Outer(a); e.poke(); auto f = [a]() { a.poke(); return a.inner.n; }; `${f()}|${a.hits}|${a.inner.n}`", "1|1|0",
                   "every copy route: argument, element, entry, assignment, cast, new, capture");
            expect(cls + "auto g = a.poke; g(); auto h = new Outer(); auto h2 = h; h2.arm(elsewhere); h.inner.bump(); `${a.inner.n}|${h2.inner.n}`", "1|1",
                   "a copy of the lambda itself, and of a handle, shares");
            expect(cls + "auto p = new Outer(); p.arm(elsewhere); Outer b = p; b.poke(); `${p.inner.n}|${b.inner.n}`", "0|1",
                   "a copy made through a handle binds to the copy");
            // the value copied is the root, whatever it is: a lambda in one element bound to another element binds to that element's copy
            const std::string siblings =
                "class Counter { int n = 0; var bump; var other; Counter() { bump = [this]() { n += 1; return n; }; } }\n"
                "class Team { array<Counter> members; }\n"
                "array<Counter> pair; pair.push(Counter()); pair.push(Counter()); pair[0].other = pair[1].bump;\n";
            expect(siblings + "var copy = pair; copy[0].other(); copy[0].other(); `${pair[1].n}|${copy[1].n}`", "0|2", "an array of siblings");
            expect(siblings + "Team t; t.members = pair; Team u = t; u.members[0].other(); `${pair[1].n}|${t.members[1].n}|${u.members[1].n}`", "0|0|1",
                   "the same array inside an object");
            expect(siblings + "map<string, Counter> named; named[\"a\"] = Counter(); named[\"b\"] = Counter(); named[\"a\"].other = named[\"b\"].bump; "
                   "auto copy = named; copy[\"a\"].other(); `${named[\"b\"].n}|${copy[\"b\"].n}`", "0|1", "a map of siblings");
            expect(siblings + "map<string, var> groups; groups[\"x\"] = [Counter()]; groups[\"y\"] = [Counter()]; groups[\"x\"][0].other = groups[\"y\"][0].bump; "
                   "var copy = groups; copy[\"x\"][0].other(); `${groups[\"y\"][0].n}|${copy[\"y\"][0].n}`", "0|1", "arrays nested in a map");
            expect(siblings + "array<var> mixed = [Counter(), 1, \"s\"]; mixed.push(mixed[0].bump); var copy = mixed; copy[3](); copy[3](); `${mixed[0].n}|${copy[0].n}`", "0|2",
                   "an untyped array holding a lambda beside the object it is bound to");
            expect(siblings + "int poke(array<Counter> a_pair) { a_pair[0].other(); return a_pair[1].n; } array<Counter> same() { return pair; } "
                   "int inside = poke(pair); auto back = same(); back[0].other(); auto held = [pair]() { pair[0].other(); return pair[1].n; }; "
                   "`${inside}|${back[1].n}|${held()}|${pair[1].n}`", "1|1|1|0", "a by-value argument, a return and a capture are copies of the array");
            expect(siblings + "Counter outside; pair[1].other = outside.bump; var copy = pair; copy[1].other(); auto g = pair[1].bump; g(); `${outside.n}|${pair[1].n}|${copy[1].n}`",
                   "1|1|0", "a lambda bound outside the copied value, and a lambda copied by itself, stay bound");
            const std::string typed =
                "class Unit { int n = 0; function<int()> bump; coroutine<int> route = walk(); Unit() { bump = [this]() { n += 1; return n; }; }\n"
                "  coroutine int walk() { while (true) { n += 10; yield n; } } }\n"
                "class Squad { array<Unit> members; array<function<int()>> orders; array<coroutine<int>> routes; }\n";
            expect(typed + "array<Unit> units; units.push(Unit()); units.push(Unit()); auto copy = units; copy[0].bump(); copy[1].route.next(); "
                   "`${units[0].n}|${units[1].n}|${copy[0].n}|${copy[1].n}`", "0|0|1|10", "function<R()> and coroutine<Y> fields");
            expect(typed + "Squad s; s.members.push(Unit()); s.orders.push(s.members[0].bump); s.routes.push(s.members[0].walk()); "
                   "Squad t = s; t.orders[0](); t.routes[0].next(); `${s.members[0].n}|${t.members[0].n}`", "0|11", "arrays of function<R()> and of coroutine<Y>");
            // below the depth a copy nests natively its levels are steps on a work list: the rebind is the step after an object's members
            const std::string deep =
                "class Leaf { int n = 0; var bump; void arm() { bump = [this]() { n += 1; return n; }; } }\n"
                "class Holder { Leaf leaf; var poke; void arm() { leaf.arm(); poke = leaf.bump; } }\n"
                "int at_leaf(var& a_node, int a_depth, int a_what) {\n"
                "  if (a_depth > 0) { return at_leaf(a_node[0], a_depth - 1, a_what); }\n"
                "  switch (a_what) { case 0: return a_node.bump(); case 1: return a_node.n; case 2: return a_node.poke(); case 3: return a_node.leaf.n; default: return a_node(); }\n"
                "}\n"
                "class Deep { int n = 0; var nest; void arm() { var f = [this]() { n += 1; return n; }; nest = [f]; for (int i = 0; i < 40; ++i) { nest = [nest]; } }\n"
                "  int fire() { return at_leaf(nest, 41, 4); } }\n"
                "var wrapped(var a_leaf) { var nest = [a_leaf]; for (int i = 0; i < 40; ++i) { nest = [nest]; } return nest; }\n";
            expect(deep + "Leaf leaf; leaf.arm(); var nest = wrapped(leaf); var copy = nest; at_leaf(copy, 41, 0); `${at_leaf(nest, 41, 1)}|${at_leaf(copy, 41, 1)}`", "0|1",
                   "an object under 41 arrays");
            expect(deep + "Holder holder; holder.arm(); var nest = wrapped(holder); var copy = nest; at_leaf(copy, 41, 2); `${at_leaf(nest, 41, 3)}|${at_leaf(copy, 41, 3)}`", "0|1",
                   "an object and its value field under 41 arrays");
            expect(deep + "Deep a; a.arm(); Deep b = a; b.fire(); `${a.n}|${b.n}`", "0|1", "a lambda under 41 arrays in the object's field");
            const std::string ctor =
                "class Cc { int n = 0; var f; Cc() { f = [this]() { n += 1; return n; }; } Cc(const Cc& a_other) { n = a_other.n; f = a_other.f; } }\n"
                "Cc one; one.f();\n";
            expect(ctor + "Cc two = one; two.f(); `${one.n}|${two.n}`", "1|2", "what a copy constructor takes from its source binds to the copy");
            const std::string spelled =
                "class Counter { int n = 0; var bump; Counter() { bump = [this]() { n += 1; return n; }; } Counter snapshot() { Counter old = this; return old; } }\n"
                "Counter c1; c1.bump();\n";
            expect(spelled + "auto r = new Counter(c1); r.bump(); Counter c2 = Counter(c1); c2.bump(); c2.bump(); Counter c3 = c1.snapshot(); c3.bump(); c3.bump(); c3.bump(); "
                   "shared_ptr<Counter> p = new Counter(); p.bump(); Counter c4 = Counter(p); c4.bump(); `${c1.n}|${r.n}|${c2.n}|${c3.n}|${p.n}|${c4.n}`", "1|2|3|4|1|2",
                   "a construction from an object of the class, from a handle to one, and a copy of this");
        });

        test("mutation_through_ref_capture_visible_in_enclosing_scope_with_global", [expect, with_global, report]() {
            const std::string f = "int f() { int a = 1; auto lam = [&]() { a = a + 100; return 0; }; lam(); return a; }";
            expect(with_global + f + report, "101|5", "the enclosing local sees the write, the global does not");
            expect(f + " to_string(f())", "101", "without a global");
        });

        test("global_still_reached_when_nothing_shadows", [expect]() {
            expect("int g = 1; int f() { auto l = [&]() { g = g + 10; return g; }; return l(); } to_string(f()) + \"|\" + to_string(g)",
                   "11|11", "[&] of an unshadowed global reaches it when the lambda runs");
            expect("int g = 1; int h() { auto l = [=]() { return g; }; g = 99; return l(); } to_string(h()) + \"|\" + to_string(g)",
                   "99|99", "[=] never captures a global: it is read when the lambda runs");
            expect("int g = 1; int k() { auto l = []() { return g; }; g = 7; return l(); } to_string(k()) + \"|\" + to_string(g)",
                   "7|7", "[] of a global stays live");
            expect("int g = 1; class C { int m() { auto l = [&]() { g = g + 10; return g; }; return l(); } } to_string(C().m()) + \"|\" + to_string(g)",
                   "11|11", "[&] of an unshadowed global inside a method cell-shares it");
            expect("int g = 1; class C { int m() { auto l = [g]() { return g; }; g = 99; return l(); } } to_string(C().m()) + \"|\" + to_string(g)",
                   "1|99", "[g] of an unshadowed global inside a method snapshots it");
        });

        // A lambda made in a function over that function's locals keeps its captures as cells on the closure (the vm's converted
        // form): every capture mode keeps the environment form's results
        test("converted_closures_keep_every_capture_mode", [expect]() {
            expect("function f() -> string { int n = 1; var inc = [&n]() { n = n + 1; return n; }; var peek = [n]() { return n; }; inc(); inc();"
                   " var all = [inc, peek, n]() { return to_string(inc()) + \"/\" + to_string(peek()) + \"/\" + to_string(n); };"
                   " return all() + \" \" + all() + \" \" + to_string(n); } f()", "4/1/3 5/1/3 5", "copies, shares and a captured closure");
            expect("function f() -> string { array<int> a = [1, 2, 3]; var p = [a]() { a.push(4); return a.size(); };"
                   " var q = [=]() { return a.size(); }; var r = [&]() { a.push(9); return a.size(); };"
                   " return to_string(p()) + to_string(p()) + to_string(q()) + to_string(r()) + to_string(a.size()); } f()",
                   "45344", "a copied array is the closure's own and lasts between calls");
            expect("function f() -> string { string s = \"ab\"; var w = [s]() { s += \"!\"; return s; }; var rd = [s]() { return s + \"?\"; };"
                   " w(); return w() + \" \" + rd() + \" \" + s; } f()", "ab!! ab? ab", "a written copy and a read-only copy");
            expect("int G = 5; function f() -> int { int k = 1; var g = [=]() { return k + G; }; G = 7; return g(); } to_string(f())", "8",
                   "a global resolves when the lambda runs");
            expect("function f() -> int { int t = 0; for (int i = 0; i < 4; ++i) { int k = i * 10; var g = [k](int x) { return x + k; }; t += g(1); } return t; } to_string(f())",
                   "64", "a loop's closures each copy their iteration's local");
        });

        test("converted_closures_release_in_order_and_without_recursion", [expect]() {
            expect("var log = \"\"; class T { string n; T(string s) { n = s; } ~T() { log += n + \";\"; } }"
                   " function f() { T a = T(\"a\"); T b = T(\"b\"); var c = [a, b]() { return a.n + b.n; }; c(); } f(); log",
                   "b;a;b;a;", "the captured copies die with the closure, last capture first");
            expect("function f(int n) -> int { var g = []() { return 0; }; for (int i = 0; i < n; ++i) { var prev = g; g = [prev]() { return 1; }; } return g(); }"
                   " to_string(f(200000))", "1", "a long chain of closures each holding the last releases without native recursion");
        });

        test("explicit_capture_of_undefined_name_text_parity", [this, run_both]() {
            // A warn region: the runtime text is the one under test
            auto [i_out, v_out] = run_both("auto l = [&nosuch]() { return 1; }; l()", true);
            check_true(i_out.find("Cannot capture undefined variable 'nosuch'") != std::string::npos, i_out);
            check_eq(i_out, v_out, "byte-identical across backends");
            auto [i_val, v_val] = run_both("auto l = [nosuch]() { return 1; }; l()", true);
            check_true(i_val.find("Cannot capture undefined variable 'nosuch'") != std::string::npos, i_val);
            check_eq(i_val, v_val, "byte-identical across backends");
        });

        test("a_called_function_reads_the_programs_names_past_its_callers_captures", [expect]() {
            const std::string reads = "int x = 5; function callee() { return x; }\n";
            expect(reads + "function mk() { string x = \"cap\"; return [x]() { return to_string(callee()) + \"|\" + x; }; } mk()()", "5|cap", "a copied local");
            expect(reads + "function mk() { string x = \"cap\"; return [&x]() { return to_string(callee()) + \"|\" + x; }; } mk()()", "5|cap", "a shared local");
            expect(reads + "function run() { string x = \"cap\"; var f = () => to_string(callee()) + \"|\" + x; return f(); } run()", "5|cap", "an arrow function's shared local");
            expect(reads + "string r = \"\"; { string x = \"blk\"; auto l = [x]() { return to_string(callee()) + \"|\" + x; }; r = l(); } r", "5|blk", "a block's local copied at top level");
            expect(reads + "string r = \"\"; { string x = \"blk\"; auto l = [&]() { return to_string(callee()) + \"|\" + x; }; r = l();"
                   " var g = function() { return to_string(callee()) + \"|\" + x; }; r += \"|\" + g(); } r", "5|blk|5|blk", "a block's local shared at top level");
            expect("int level = 1; function read_level() { return level; } auto pinned = [level]() { return read_level() * 10 + level; }; level = 2; to_string(pinned())",
                   "21", "a global pinned by [g] stays the lambda's own copy");
            expect("int k = 3; function read_k() { return k; } auto f = [k = 40]() { return read_k() + k; }; to_string(f())", "43", "an init-capture");
            expect("function run() { int a = 1; auto f = [a, m = (a = 9)]() { return a * 100 + m; }; return f(); } to_string(run())", "909", "init-captures run before the lambda takes the others");
            expect("int hp = 9; function read_hp() { return hp; } class C { int v = 2; function go() { int hp = 70; var f = [this, hp]() { return read_hp() + hp + v; }; return f(); } }"
                   " to_string(C().go())", "81", "a capture beside this");
            expect("int total = 0; function bump() { total += 1; } function run() { int total = 100; var f = [&total]() { bump(); return total; }; return f(); }"
                   " to_string(run()) + \"|\" + to_string(total)", "100|1", "a callee's store lands in the global");
            expect("int x = 5; array<int> arr = [1, 2, 3]; int idx = 0; int two(int a, int b) { return a + b; } function callee() { return two(x, arr[idx]); } callee();\n"
                   "string r = \"\"; { string x = \"blk\"; auto l = [x]() { return callee(); }; idx = 10; try { l(); } catch (e) { r = to_string(e); } idx = 0; r += \"|\" + to_string(l()); } r",
                   "Array index 10 out of bounds for array of size 3|6", "an inlined call's arguments keep their order and their global");
        });

        test("a_reference_a_closure_declares_binds_the_enclosing_name_it_spells", [this]() {
            // the enclosing function's names carry its slot numbers, which in the closure's own frame are its loop variable, the
            // reference being declared or a compiler temp
            auto expect_here = [this](const std::string& script, const std::string& expected, const std::string& label) {
                auto eng = make_engine();
                std::string got;
                try { got = eng->execute(script).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
                check_eq(expected, got, label);
            };
            const std::string h = "class H { int f = 2; } ";
            expect_here(h + "function drive(int n, H& hr) -> int { int acc = 0; auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = acc; r = r + hr.f; } }; run(); return acc; } "
                        "H hr = H(); drive(3, hr);", "6", "a local beside a captured reference parameter");
            expect_here(h + "function drive(int n, H& hr) -> int { int acc = 0; auto run = [&]() { for (int i = 0; i < n; ++i) { int t = hr.f; auto& r = acc; r = r + t; } }; run(); return acc; } "
                        "H hr = H(); drive(3, hr);", "6", "the captured reference parameter read a statement before");
            expect_here(h + "function drive(int n, H self, H& hr) -> int { auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = self.f; r = r + hr.f; } }; run(); return self.f; } "
                        "H h = H(); drive(3, H(), h);", "8", "a field of a by-value parameter beside a captured reference parameter");
            expect_here(h + "function drive(int n, H self) -> int { auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = self.f; r = r + 1; } }; run(); return self.f; } "
                        "drive(3, H());", "5", "a field of a by-value parameter");
            expect_here(h + "coroutine int cdrive(int n, H hr) { int acc = 0; auto run = [&]() { for (int i = 0; i < n; ++i) { int& r = acc; int t = hr.f; r = r + t; } }; run(); yield acc; } "
                        "auto g = cdrive(3, H()); g.next();", "6", "a closure inside a coroutine");
            expect_here(h + "function drive(int n, H& hr) -> int { int acc = 0; auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = cast<int&>(acc); r = r + hr.f; } }; run(); return acc; } "
                        "H hr = H(); drive(3, hr);", "6", "a reference cast of the local");
            expect_here(h + "function drive(int& out, H& hr, int n) -> int { auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = out; r = r + hr.f; } }; run(); return out; } "
                        "int o = 0; H h = H(); drive(o, h, 3); o;", "6", "an int& parameter");
            expect_here(h + "class W { int v = 0; function drive(int k, H& hr, int n) -> int { auto run = [&]() { for (int i = 0; i < n; ++i) { auto& r = k; r = r + hr.f; } }; run(); return k; } } "
                        "W w; H h = H(); w.drive(1, h, 3);", "7", "a by-value parameter, in a method");
            expect_here(h + "class W { function drive(int n, H& hr) -> int { auto run = [=]() { for (int i = 0; i < n; ++i) { int& r = hr.f; r = r + 1; } }; run(); return hr.f; } } "
                        "W w; H h = H(); w.drive(3, h) * 10 + h.f;", "22", "[=]: a field of a captured reference parameter's copy");
            expect_here(h + "void call_it(var fn) { fn(); } function drive(int n, H& hr) -> int { int acc = 0; auto run = [=]() { { auto& r = acc; int t = hr.f; r = r + t; } "
                        "{ auto& r = acc; int t = hr.f; r = r + t; } }; int pad = 7; acc = acc + pad - 7; call_it(run); return acc; } H h = H(); drive(3, h);", "0",
                        "[=], stored and called through another function");
            expect_here(h + "int nop(int a) { if (a < 0) { return nop(a + 1); } return 0; } function drive(int n, H& hr) -> int { int acc = 0; "
                        "auto run = [&]() { for (int i = 0; i < n; ++i) { acc = acc + nop(i); auto& r = hr.f; r = r + 6; } }; run(); return acc + hr.f; } H h = H(); drive(3, h);",
                        "20", "a field of a captured reference parameter after a raw call");
        });

        test("a_lambda_names_a_class_static_without_capturing_it", [this]() {
            // a static field has no instance to capture: [] names it, and every capture list reads and writes the one static, as C++ does
            const std::string script = R"JAI(
class S {
	static int z = 5;
	static int f = 1;
	static string h() { auto l = []() { return z; }; z = 6; return to_string(l()); }
	static string w() { auto l = []() { z = 9; return z; }; int r = l(); return to_string(r) + "/" + to_string(S::z); }
	static string c() { auto l = [=]() { return z; }; z = 7; return to_string(l()) + "/" + to_string(S::z); }
	static string r() { auto l = [&]() { return z; }; z = 11; return to_string(l()) + "/" + to_string(S::z); }
	string i() { auto l = []() { return z + f; }; z = 12; return to_string(l()); }
}
namespace ns { class Q { static int q = 3; static int g() { auto l = []() { return q; }; return l(); } } }
S::h() + " " + S::w() + " " + S::c() + " " + S::r() + " " + S().i() + " " + to_string(ns::Q::g());
)JAI";
            for (int mode = 0; mode < 3; ++mode) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(mode == 0 ? jai::backend_type::interpreter : jai::backend_type::vm);
                if (mode == 2) { e->vm_reference_mode(true); }
                jai::stdlib::register_all(e);
                std::string got;
                try { got = e->execute(script).as_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
                check_eq(std::string("6 9/9 7/7 11/11 13 3"), got, mode == 0 ? "interpreter" : mode == 1 ? "vm" : "vm-reference");
            }
        });
    }
};

} // namespace jai::foundry::tests

// Auto-register with the test framework
using lambda_capture_tests = jai::foundry::tests::lambda_capture_tests;
FOUNDRY_REGISTER(lambda_capture_tests)