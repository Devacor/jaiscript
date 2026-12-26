#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class switch_statement_tests : public suite {
public:
    switch_statement_tests() : suite("Switch Statement Tests") {}
    
    void forge_tests() override {
        test("basic_integer_switch", [this]() {
            auto engine = make_engine();
            jai::stdlib::register_all(engine);
            auto result = engine->execute(R"(
                auto x = 2;
                auto result = "";
                switch (x) {
                    case 1:
                        result = "one";
                    case 2:
                        result = "two";
                    case 3:
                        result = "three";
                    default:
                        result = "other";
                }
                result
            )");
            check_eq(result.template as<std::string>(), std::string("two"));
        });
        
        test("switch_runs_the_matching_case_and_falls_through_only_when_told", [this]() {
            const std::pair<const char*, const char*> cases[] = {
                {"auto x = 2; auto result = \"\"; switch (x) { case 1: result = result + \"one\"; fallthrough; "
                 "case 2: result = result + \"two\"; fallthrough; case 3: result = result + \"three\"; fallthrough; "
                 "default: result = result + \"default\"; } result", "twothreedefault"},
                {"auto x = 2; auto result = \"\"; switch (x) { case 1: result = \"one\"; break; case 2: result = \"two\"; "
                 "break; case 3: result = \"three\"; break; default: result = \"other\"; } result", "two"},
                {"auto name = \"Bob\"; auto greeting = \"\"; switch (name) { case \"Alice\": greeting = \"Hello Alice!\"; "
                 "case \"Bob\": greeting = \"Hey Bob!\"; case \"Charlie\": greeting = \"Hi Charlie!\"; "
                 "default: greeting = \"Hello stranger!\"; } greeting", "Hey Bob!"},
                {"auto x = 99; auto result = \"\"; switch (x) { case 1: result = \"one\"; case 2: result = \"two\"; default: result = \"default case\"; } result", "default case"},
                {"auto x = 99; auto result = \"unchanged\"; switch (x) { case 1: result = \"one\"; case 2: result = \"two\"; } result", "unchanged"},
                {"auto x = 1; auto y = 2; auto result = \"\"; switch (x) { case 1: switch (y) { case 1: result = \"x=1,y=1\"; "
                 "case 2: result = \"x=1,y=2\"; default: result = \"x=1,y=other\"; } case 2: result = \"x=2\"; "
                 "default: result = \"x=other\"; } result", "x=1,y=2"},
                {"auto get_name = [](int x) { switch (x) { case 1: return \"one\"; case 2: return \"two\"; case 3: return \"three\"; default: return \"other\"; } }; get_name(2)", "two"},
            };
            check_each(cases, [&](const auto& c) {
                auto engine = make_engine();
                check_eq(engine->execute(c.first).template as<std::string>(), std::string(c.second));
            });
        });

        test("an_empty_case_shares_the_body_of_the_label_below_it", [this]() {
            const std::vector<std::pair<std::string, std::string>> cases = {
                {"string r = \"\"; for (int i = 0; i < 6; ++i) { switch (i) { case 0: r += \"z\"; case 1: case 2: r += \"a\"; case 3: default: r += \"d\"; } } print(r);", "zaaddd"},
                {"string f(int i) { switch (i) { case 1: case 2: case 3: return \"low\"; case 4: break; case 5: case 6: return \"hi\"; case 7: } return \"none\"; }\n"
                 "string r = \"\"; for (int i = 0; i < 9; ++i) { r += f(i) + \" \"; } print(r);", "none low low low none hi hi none none "},
                {"int f(string s) { switch (s) { case \"a\": case \"b\": return 1; default: return 0; } } print(f(\"a\"), f(\"b\"), f(\"c\"));", "110"},
                {"int n = 0; int bump() { n += 1; return 9; } string r = \"u\"; switch (1) { case 1: case bump(): r = \"body\"; } print(r, n);", "body0"},
                {"int label(int v) { if (v > 2) { throw \"ran\"; } return v; } string r = \"\"; switch (2) { case label(1): r += \"1\"; case label(2): case label(3): r += \"2\"; fallthrough; case label(4): r += \"4\"; } print(r);", "24"},
                {"string r = \"u\"; switch (1) { case 1: } switch (1) { case 1: default: } switch (2) { case 1: break; case 2: r += \"2\"; } switch (1) { case 1: break; case 2: r += \"x\"; } print(r);", "u2"},
                {"switch (1) { default: case 2: print(1); }", "ERROR a label that shares a body with 'default' needs 'default' as the last label of the switch"},
                {"switch (1) { case 1: default: print(1); case 2: print(2); }", "ERROR a label that shares a body with 'default' needs 'default' as the last label of the switch"},
                {"switch (3) { default: break; case 2: print(2); } switch (3) { default: print(\"d\"); case 1: case 2: print(2); }", "d"},
            };
            check_outputs(cases);
        });

        test("a_fallthrough_goes_into_and_out_of_default_where_it_is_written", [this]() {
            const std::string bodies = "case 1: r += \"1\"; fallthrough; default: r += \"d\"; fallthrough; case 2: r += \"2\"; fallthrough; case 3: r += \"3\";";
            const std::string first = "default: r += \"d\"; fallthrough; case 1: r += \"1\"; case 2: r += \"2\"; fallthrough;";
            const std::string nested = "case 1: r += \"1\"; if (go) { fallthrough; } r += \".\"; default: { r += \"d\"; if (go) { fallthrough; } } case 2: r += \"2\";";
            const std::string traced = "case label(1): { T t(1); fallthrough; } default: { T t(0); fallthrough; } case label(2): { T t(2); }";
            const auto in_function = [](const std::string& body) { return "string f(int i, bool go) { string r = \"\"; switch (i) { " + body + " } return r; }\n"; };
            const auto in_program = [](const std::string& body, const std::string& after = "") {
                return "string r = \"\"; bool go = true; for (int i = 0; i < 4; ++i) { switch (i) { " + body + " } r += \" \"; " + after + "} print(r);";
            };
            const auto in_coroutine = [](const std::string& body) {
                return "coroutine string f(int i, bool go) { string r = \"\"; switch (i) { " + body + " } yield r; }\nfor (int i = 0; i < 4; ++i) { for (auto s : f(i, true)) { print(s); } }";
            };
            const std::string calls = "print(f(0, true), \" \", f(1, true), \" \", f(2, true), \" \", f(3, true));";
            const std::string t = "class T { int n; T(int a) { n = a; print(`+${n}`); } ~T() { print(`-${n}`); } } int label(int v) { print(`?${v}`); return v; }\n";
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {in_function(bodies) + calls, "d23 1d23 23 3"},
                {in_program(bodies), "d23 1d23 23 3 "},
                {in_coroutine(bodies), "d23\n1d23\n23\n3"},
                {in_function(first) + calls, "d1 1 2 d1"},
                {in_program(first), "d1 1 2 d1 "},
                {in_coroutine(first), "d1\n1\n2\nd1"},
                {in_function(nested) + calls + " print(f(0, false), \" \", f(1, false));", "d2 1.d2 2 d2\nd 1."},
                {in_program(nested), "d2 1.d2 2 d2 "},
                {in_coroutine(nested), "d2\n1.d2\n2\nd2"},
                {t + "void f(int i) { switch (i) { " + traced + " } } f(1); print(\"-\"); f(5);", "?1\n+1\n-1\n+0\n-0\n+2\n-2\n-\n?1\n?2\n+0\n-0\n+2\n-2"},
                {t + "switch (1) { " + traced + " } print(\"-\"); switch (5) { " + traced + " }", "?1\n+1\n-1\n+0\n-0\n+2\n-2\n-\n?1\n?2\n+0\n-0\n+2\n-2"},
                {"string f(string s) { switch (s) { default: print(\"d\"); fallthrough; case \"a\": print(\"a\"); break; case \"b\": print(\"b\"); } return s; } f(\"a\"); f(\"x\"); f(\"b\");", "a\nd\na\nb"},
                {"int f(int i) { switch (i) { case 1: return 1; default: fallthrough; case 2: return 2; } } print(f(1), f(2), f(3));", "122"},
                {"int f(int i) { while (true) { switch (i) { default: i -= 1; continue; case 0: return 7; case 5: break; } return i; } } print(f(3), \" \", f(5), \" \", f(9));", "7 5 5"},
                {"int f(int i) { switch (i) { case 1: return 1; default: fallthrough; case 2: print(\"end\"); } }", "ERROR 'f' declared to return 'int' may reach the end of its body without returning"},
                {"int f(int i) { switch (i) { case 1: fallthrough; default: print(\"d\"); fallthrough; case 2: return 2; } } print(f(1), f(9), f(2));", "d\nd\n222"},
            });
        });

        test("switch_with_expressions", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                auto x = 5;
                auto result = 0;
                switch (x + 5) {
                    case 8:
                        result = 8;
                    case 10:
                        result = 10;
                    case 12:
                        result = 12;
                    default:
                        result = -1;
                }
                result
            )");
            check_eq(result.template as<int>(), 10);
        });
        
        test("case_values_run_in_order_until_one_matches", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                int trace = 0;
                int mark(int v) { trace = trace * 10 + v; return v; }
                array<int> run(int x) {
                    trace = 0;
                    int hits = 0;
                    switch (x) {
                        case mark(1): hits += 1; fallthrough;
                        case mark(2): hits += 10;
                        case mark(3): hits += 100; fallthrough;
                        case mark(4): hits += 1000; fallthrough;
                        default: hits += 10000;
                    }
                    return [trace, hits];
                }
                [run(1), run(2), run(3), run(4), run(9)]
            )");
            check_eq(std::string("[[1, 11], [12, 10], [123, 11100], [1234, 11000], [1234, 10000]]"), result.to_string());
        });

        test("switch_on_a_call_evaluates_the_condition_once", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                int calls = 0;
                int next() { calls += 1; return calls; }
                int run() {
                    int out = 0;
                    for (int i = 0; i < 6; ++i) {
                        switch (next() % 3) {
                            case 0: out += 1;
                            case 1: out += 10;
                            default: out += 100;
                        }
                    }
                    return out * 100 + calls;
                }
                run()
            )");
            check_eq((int64_t)22206, result.as_int());
        });

        test("switch_on_dynamic_values_uses_the_languages_equality", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                class Key {
                    int k;
                    Key(int v) { k = v; }
                    bool operator==(const Key& other) { return k % 10 == other.k % 10; }
                }
                string number(var v) {
                    switch (v) {
                        case 1: return "one";
                        case 3.5: return "three and a half";
                        default: return "other";
                    }
                }
                string key(Key v) {
                    switch (v) {
                        case Key(1): return "one";
                        case Key(2): return "two";
                        default: return "other";
                    }
                }
                number(1.0) + "," + number(3.5) + "," + number(2) + "," + key(Key(12)) + "," + key(Key(21)) + "," + key(Key(5))
            )");
            check_eq(std::string("one,three and a half,other,two,one,other"), result.template as<std::string>());
        });

        test("break_and_continue_inside_a_switch_inside_a_loop", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                int run() {
                    int out = 0;
                    for (int i = 0; i < 10; ++i) {
                        switch (i & 3) {
                            case 0: continue;
                            case 1:
                                if (i > 4) { break; }
                                out += 1;
                            case 2: {
                                int local = i * 2;
                                out += local;
                            }
                            default:
                                switch (i) {
                                    case 3: out += 1000; break;
                                    default: out += 100;
                                }
                        }
                        out += 10000;
                    }
                    return out;
                }
                run()
            )");
            check_eq((int64_t)71117, result.as_int());
        });

        test("int_tables_keep_first_match_negative_sparse_and_non_int_subjects", [this]() {
            auto engine = make_engine();
            auto result = engine->execute(R"(
                int dense(var v) {
                    switch (v) {
                        case -2: return 1;
                        case 0: return 2;
                        case 3: return 3;
                        case 0: return 4;
                        case 7: return 5;
                        default: return 9;
                    }
                }
                int sparse(int v) {
                    switch (v) {
                        case 1: return 1;
                        case 1000000: return 2;
                        case -1000000: return 3;
                        case 5: return 4;
                    }
                    return 0;
                }
                int total = 0;
                for (int i = -3; i < 9; ++i) { total = total * 10 + dense(i); }
                array<int> out = [total, dense(3.0), dense(-2.0), dense(2.5), sparse(1000000), sparse(-1000000), sparse(5), sparse(6)];
                out
            )");
            check_eq(std::string("[919299399959, 3, 1, 9, 2, 3, 4, 0]"), result.to_string());
        });

        test("const_keys_follow_a_redeclaration", [this]() {
            // the same unit re-run (a reload of its file) re-initializes its consts in place: the table built from the old values goes stale
            auto engine = make_engine();
            engine->disable(jai::permissions::filesystem);
            const std::string path = "D:/virtual/switch/const_keys.jai";
            const std::string pick = R"(
                int pick(int v) {
                    switch (v) {
                        case A: return 10;
                        case B: return 20;
                        case C: return 30;
                        case D: return 40;
                        default: return 0;
                    }
                }
                int sum = pick(1) + pick(2) + pick(5);
            )";
            engine->execute_file_source(path, "const int A = 1; const int B = 2; const int C = 3; const int D = 4;" + pick);
            check_eq((int64_t)30, engine->execute("sum").as_int());
            engine->execute_file_source(path, "const int A = 5; const int B = 2; const int C = 3; const int D = 4;");
            check_eq((int64_t)10, engine->execute("pick(5)").as_int());
            check_eq((int64_t)0, engine->execute("pick(1)").as_int());
        });

        test("fallthrough_only_in_switch", [this]() {
            auto engine = make_engine();
            // This should fail to parse - fallthrough outside switch
            check_throws<parse_error>([&]() {
                engine->execute(R"(
                    fallthrough;
                )");
            });
        });

        test("a_declaration_in_an_unbraced_case_names_the_braces_once", [this]() {
            // a case body holds statements, as in C++: a declaration there is one error naming the braces, the rest of the switch
            // parses without a cascade, and the braced body declares
            const char* unbraced[] = {
                "string a = \"x\";\nswitch (a) {\n    case \"x\":\n        int n = 3;\n        print(n);\n    default: print(\"other\");\n}",
                "string a = \"x\";\nswitch (a) {\n    case \"y\": print(1);\n    default:\n        array<string> parts = \"a:b\".split(\":\");\n        print(parts);\n}",
            };
            for (const char* src : unbraced) {
                auto engine = make_engine();
                std::string got = "no error";
                try { engine->execute(src); } catch (const std::exception& ex) { got = ex.what(); }
                const std::string text = "error: a declaration in a case body needs the body in braces: case value: { ... }";
                const size_t at = got.find(text);
                check_true(at != std::string::npos && got.find("error:", at + 1) == std::string::npos, got);
            }
            auto engine = make_engine();
            check_eq((int64_t)3, engine->execute("string a = \"x\"; int r = 0; switch (a) { case \"x\": { int n = 3; r = n; } default: r = -1; } r;").as_int());
        });

        test("enum_and_char_switch_tables_cover_shadowing_reloads_coroutines_nesting_and_fallthrough", [this]() {
            enum class run_mode { interp, vm, vm_unproven, vm_ref };
            auto run_steps = [](run_mode m, const std::vector<std::string>& steps, std::string* listing_out = nullptr) -> std::string {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(m == run_mode::interp ? backend_type::interpreter : backend_type::vm);
                if (m == run_mode::vm_unproven) { e->type_proofs(false); }
                if (m == run_mode::vm_ref) { e->vm_reference_mode(true); }
                jai::stdlib::register_all(*e);
                if (listing_out && m == run_mode::vm) {
                    e->disassembly_sink([listing_out](const std::string& l, const std::string&) { *listing_out += l; *listing_out += "\n"; });
                }
                std::string out;
                for (const std::string& s : steps) {
                    try { out += e->execute(s).to_string(); }
                    catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
                    out += "|";
                }
                return out;
            };
            auto agree = [&](const std::vector<std::string>& steps, const std::string& expected, const std::string& what, std::string* listing_out = nullptr) {
                const std::string interp = run_steps(run_mode::interp, steps);
                check_eq(expected, interp, what + ": interp");
                check_eq(interp, run_steps(run_mode::vm, steps), what + ": vm");
                if (listing_out) { check_eq(interp, run_steps(run_mode::vm, steps, listing_out), what + ": the listed run"); }
                check_eq(interp, run_steps(run_mode::vm_unproven, steps), what + ": vm proofs off");
                check_eq(interp, run_steps(run_mode::vm_ref, steps), what + ": vm-reference");
            };

            // 1. Dense enum (:: and .) and char switches emit SWITCH_TABLE (free functions and methods)
            std::string listing;
            agree({ R"JAI(
                enum Op { push, add, sub, mul, div, halt }
                class Machine {
                    int dispatch_scoped(Op op) {
                        switch (op) {
                            case Op::push: return 10;
                            case Op::add: return 20;
                            case Op::sub: return 30;
                            case Op::mul: return 40;
                            case Op::div: return 50;
                            case Op::halt: return 60;
                            default: return -1;
                        }
                    }
                    int dispatch_dot(Op op) {
                        switch (op) {
                            case Op.push: return 1;
                            case Op.add: return 2;
                            case Op.sub: return 3;
                            case Op.mul: return 4;
                            case Op.div: return 5;
                            default: return 0;
                        }
                    }
                }
                int tok_char(char c) {
                    switch (c) {
                        case '+': return 1;
                        case '-': return 2;
                        case '*': return 3;
                        case '/': return 4;
                        case '%': return 5;
                        case '(': return 6;
                        case ')': return 7;
                        default: return 0;
                    }
                }
                Machine m;
                string out = to_string(m.dispatch_scoped(Op::mul)) + "," + to_string(m.dispatch_scoped(Op::halt)) + "," +
                             to_string(m.dispatch_dot(Op.sub)) + "," + to_string(m.dispatch_dot(Op.halt)) + "," +
                             to_string(tok_char('+')) + "," + to_string(tok_char(')')) + "," + to_string(tok_char('x'));
                out;
            )JAI" }, "40,60,3,0,1,7,0|", "dense enum and char switches", &listing);
            auto section = [&](const std::string& fn) {
                const size_t at = listing.find("== " + fn + " (");
                return at == std::string::npos ? std::string("<missing ") + fn + ">" : listing.substr(at, listing.find("\n== ", at + 3) - at);
            };
            check_true(section("dispatch_scoped").find("SWITCH_TABLE") != std::string::npos, "dispatch_scoped emits SWITCH_TABLE: " + section("dispatch_scoped"));
            check_true(section("dispatch_dot").find("SWITCH_TABLE") != std::string::npos, "dispatch_dot emits SWITCH_TABLE: " + section("dispatch_dot"));
            check_true(section("tok_char").find("SWITCH_TABLE") != std::string::npos, "tok_char emits SWITCH_TABLE: " + section("tok_char"));

            // 2. Shadowing: local, parameter, class member, base class member, and class reload adding a member
            agree({ R"JAI(
                enum Op { a = 1, b = 2, c = 3, d = 4 }
                class Shadow { int a = 10; int b = 20; int c = 30; int d = 40; }
                int shadow_local(int x) {
                    Shadow Op;
                    switch (x) {
                        case Op.a: return 1;
                        case Op.b: return 2;
                        case Op.c: return 3;
                        case Op.d: return 4;
                        default: return 0;
                    }
                }
                int shadow_param(Shadow Op, int x) {
                    switch (x) {
                        case Op.a: return 1;
                        case Op.b: return 2;
                        case Op.c: return 3;
                        case Op.d: return 4;
                        default: return 0;
                    }
                }
                class OwnMember {
                    Shadow Op;
                    int run(int x) {
                        switch (x) {
                            case Op.a: return 1;
                            case Op.b: return 2;
                            case Op.c: return 3;
                            case Op.d: return 4;
                            default: return 0;
                        }
                    }
                }
                class BaseMember { Shadow Op; }
                class DerivedMember : BaseMember {
                    int run(int x) {
                        switch (x) {
                            case Op.a: return 1;
                            case Op.b: return 2;
                            case Op.c: return 3;
                            case Op.d: return 4;
                            default: return 0;
                        }
                    }
                }
                Shadow s; OwnMember om; DerivedMember dm;
                to_string(shadow_local(1)) + "," + to_string(shadow_local(10)) + "," +
                to_string(shadow_param(s, 2)) + "," + to_string(shadow_param(s, 20)) + "," +
                to_string(om.run(3)) + "," + to_string(om.run(30)) + "," +
                to_string(dm.run(4)) + "," + to_string(dm.run(40));
            )JAI" }, "0,1,0,2,0,3,0,4|", "enum shadowing by local, param, class member, base member");

            // Class reload adding a member named like the enum (to class or base) invalidates any cached switch table
            agree({
                R"JAI(
                    enum Op { a = 1, b = 2, c = 3, d = 4 }
                    class Shadow { int a = 10; int b = 20; int c = 30; int d = 40; }
                    class BaseR { int keep = 0; }
                    class DerR : BaseR {
                        int pick(int x) {
                            switch (x) {
                                case Op.a: return 1;
                                case Op.b: return 2;
                                case Op.c: return 3;
                                case Op.d: return 4;
                                default: return 0;
                            }
                        }
                    }
                    DerR dr;
                    to_string(dr.pick(1)) + "," + to_string(dr.pick(10));
                )JAI",
                "class BaseR { int keep = 0; Shadow Op; } to_string(dr.pick(1)) + \",\" + to_string(dr.pick(10));"
            }, "1,0|0,1|", "base class reload adding shadowing member invalidates switch table");

            // 3. var holding char vs int cases, var holding int vs char cases, high-bit char, and string subject fallback
            agree({ R"JAI(
                int int_cases(var x) {
                    switch (x) {
                        case 65: return 1;
                        case 66: return 2;
                        case 67: return 3;
                        case 255: return 4;
                        default: return 0;
                    }
                }
                int char_cases(var x) {
                    switch (x) {
                        case 'A': return 1;
                        case 'B': return 2;
                        case 'C': return 3;
                        case '\xFF': return 4;
                        default: return 0;
                    }
                }
                to_string(int_cases('A')) + "," + to_string(int_cases('\xFF')) + "," + to_string(int_cases('Z')) + "," +
                to_string(char_cases(65)) + "," + to_string(char_cases(255)) + "," + to_string(char_cases(90)) + "," +
                to_string(char_cases("A")) + "," + to_string(char_cases("AA")) + "," + to_string(int_cases("A"));
            )JAI" }, "1,4,0,1,4,0,1,0,0|", "var char/int cross-match, high-bit char, string subject fallback");

            // 4. Duplicate case values (first case wins)
            agree({ R"JAI(
                enum Dup { a = 1, b = 1, c = 2, d = 3 }
                int dup_enum(Dup v) {
                    switch (v) {
                        case Dup::a: return 11;
                        case Dup::b: return 22;
                        case Dup::c: return 33;
                        case Dup::d: return 44;
                        default: return 0;
                    }
                }
                int dup_char(var v) {
                    switch (v) {
                        case 'a': return 1;
                        case 97: return 2;
                        case 'b': return 3;
                        case 'c': return 4;
                        default: return 0;
                    }
                }
                to_string(dup_enum(Dup::a)) + "," + to_string(dup_enum(Dup::b)) + "," + to_string(dup_char('a')) + "," + to_string(dup_char(97));
            )JAI" }, "11,11,1,1|", "duplicate case values: first case wins");

            // 5. Enum reloaded with values changed/reordered between runs
            agree({
                R"JAI(
                    enum Mode { a = 0, b = 1, c = 2, d = 3 }
                    int eval_mode(int x) {
                        switch (x) {
                            case Mode::a: return 10;
                            case Mode::b: return 20;
                            case Mode::c: return 30;
                            case Mode::d: return 40;
                            default: return 0;
                        }
                    }
                    to_string(eval_mode(0)) + "," + to_string(eval_mode(3));
                )JAI",
                "enum Mode { d = 0, c = 1, b = 2, a = 3 } to_string(eval_mode(0)) + \",\" + to_string(eval_mode(3));",
                "enum Mode { a = 10, b = 11, c = 12, d = 13 } to_string(eval_mode(0)) + \",\" + to_string(eval_mode(10));"
            }, "10,40|40,10|0,10|", "enum reload reordered and shifted");

            // 6. Coroutine yield inside a case (both char and enum switches)
            agree({ R"JAI(
                enum Act { a, b, c, d }
                coroutine int gen_char(string s) {
                    for (int i = 0; i < s.size(); ++i) {
                        char c = s[i];
                        switch (c) {
                            case '+': yield 1; yield 10;
                            case '-': yield 2;
                            case '*': yield 3;
                            case '/': yield 4;
                            default: yield 0;
                        }
                    }
                    return 99;
                }
                coroutine int gen_enum(array<Act> xs) {
                    for (int i = 0; i < xs.size(); ++i) {
                        Act a = xs[i];
                        switch (a) {
                            case Act::a: yield 100;
                            case Act::b: yield 200; yield 201;
                            case Act::c: yield 300;
                            case Act::d: yield 400;
                        }
                    }
                    return 999;
                }
                string r = "";
                auto g1 = gen_char("+*x-");
                while (!g1.done()) { r += to_string(g1.next()) + ","; }
                auto g2 = gen_enum([Act::b, Act::d, Act::a]);
                while (!g2.done()) { r += to_string(g2.next()) + ","; }
                r;
            )JAI" }, "1,10,3,0,2,99,200,201,400,100,999,|", "coroutine yield inside char and enum switch cases");

            // 7. Nested switch (enum outer + char inner and vice versa) & 8. Fallthrough across enum cases
            agree({ R"JAI(
                enum Outer { a, b, c, d }
                int nested(Outer o, char ch) {
                    int r = 0;
                    switch (o) {
                        case Outer::a: {
                            switch (ch) {
                                case 'x': r = 11; break;
                                case 'y': r = 12; break;
                                case 'z': r = 13; break;
                                case 'w': r = 14; break;
                                default: r = 19;
                            }
                        }
                        case Outer::b: r = 20;
                        case Outer::c: r = 30;
                        case Outer::d: r = 40;
                    }
                    return r;
                }
                string fall(Outer o) {
                    string s = "";
                    switch (o) {
                        case Outer::a: s += "a"; fallthrough;
                        case Outer::b: s += "b"; fallthrough;
                        case Outer.c: s += "c"; break;
                        case Outer.d: s += "d"; fallthrough;
                        default: s += "!";
                    }
                    return s;
                }
                to_string(nested(Outer::a, 'y')) + "," + to_string(nested(Outer::a, 'q')) + "," + to_string(nested(Outer::c, 'x')) + "|" +
                fall(Outer::a) + "," + fall(Outer::b) + "," + fall(Outer::c) + "," + fall(Outer::d);
            )JAI" }, "12,19,30|abc,bc,c,d!|", "nested switches and fallthrough across enum cases");

            // 9. F1: private statics reached through namespace/derived paths and reload-to-private (strict mode)
            agree({ R"JAI(
                [[warn_mode]]
                namespace ns {
                    class P { private: static const int A = 0; static const int B = 1; static const int C = 2; static const int D = 3;
                        public: static int inside(int x) { switch (x) { case ns::P::A: return 10; case ns::P::B: return 20; case ns::P::C: return 30; case ns::P::D: return 40; default: return -1; } } }
                    class Dv : P { int m(int x) { switch (x) { case ns::P::A: return 10; case ns::P::B: return 20; case ns::P::C: return 30; case ns::P::D: return 40; default: return -1; } } }
                    int ns_free(int x) { switch (x) { case P::A: return 10; case P::B: return 20; case P::C: return 30; case P::D: return 40; default: return -1; } }
                    int ns_free_q(int x) { switch (x) { case ns::Dv::A: return 10; case ns::Dv::B: return 20; case ns::Dv::C: return 30; case ns::Dv::D: return 40; default: return -1; } }
                }
                namespace outer { namespace inner { class Q { private: static const int A = 0; static const int B = 1; static const int C = 2; static const int D = 3; } } }
                class Other { int m(int x) { switch (x) { case outer::inner::Q::A: return 10; case outer::inner::Q::B: return 20; case outer::inner::Q::C: return 30; case outer::inner::Q::D: return 40; default: return -1; } } }
                int mixed(int x) { switch (x) { case 7: return 70; case 8: return 80; case 9: return 90; case ns::P::D: return 40; default: return -1; } }
                ns::Dv dv; Other o;
                string s = "";
                for (int r = 0; r < 2; ++r) {
                    try { s += to_string(ns::P::inside(3)) + " "; } catch (e) { s += "E1(" + e + ") "; }
                    try { s += to_string(dv.m(3)) + " "; } catch (e) { s += "E2(" + e + ") "; }
                    try { s += to_string(ns::ns_free(3)) + " "; } catch (e) { s += "E3(" + e + ") "; }
                    try { s += to_string(ns::ns_free_q(3)) + " "; } catch (e) { s += "E4(" + e + ") "; }
                    try { s += to_string(o.m(3)) + " "; } catch (e) { s += "E5(" + e + ") "; }
                    try { s += to_string(mixed(7)) + " "; } catch (e) { s += "E6(" + e + ") "; }
                    try { s += to_string(mixed(3)) + " "; } catch (e) { s += "E7(" + e + ") "; }
                }
                s;
            )JAI" },
            "40 40 E3(Cannot access private member 'A' of class 'ns::P') E4(Cannot access private member 'A' of class 'ns::P') E5(Cannot access private member 'A' of class 'outer::inner::Q') 70 E7(Cannot access private member 'D' of class 'ns::P') "
            "40 40 E3(Cannot access private member 'A' of class 'ns::P') E4(Cannot access private member 'A' of class 'ns::P') E5(Cannot access private member 'A' of class 'outer::inner::Q') 70 E7(Cannot access private member 'D' of class 'ns::P') |",
            "F1: private statics in namespace/derived paths");

            // F1 strict mode: reload static fields from public to private before first call (m12)
            agree({
                R"JAI(
                    namespace ns {
                        class P { static const int A = 0; static const int B = 1; static const int C = 2; static const int D = 3; }
                        int ns_free(int x) { switch (x) { case P::A: return 10; case P::B: return 20; case P::C: return 30; case P::D: return 40; default: return -1; } }
                    }
                    int outside(int x) { switch (x) { case ns::P::A: return 10; case ns::P::B: return 20; case ns::P::C: return 30; case ns::P::D: return 40; default: return -1; } }
                    "ok";
                )JAI",
                R"JAI(
                    namespace ns { class P { private: static const int A = 0; static const int B = 1; static const int C = 2; static const int D = 3; } }
                    string s = "";
                    for (int r = 0; r < 2; ++r) {
                        try { s += to_string(ns::ns_free(3)) + " "; } catch (e) { s += "E1(" + e + ") "; }
                        try { s += to_string(outside(3)) + " "; } catch (e) { s += "E2(" + e + ") "; }
                    }
                    s;
                )JAI"
            },
            "ok|E1(Cannot access private member 'A' of class 'ns::P') E2(Cannot access private member 'A' of class 'ns::P') E1(Cannot access private member 'A' of class 'ns::P') E2(Cannot access private member 'A' of class 'ns::P') |",
            "F1: reload public statics to private before first call (strict mode)");

            // 10. F2: K.A on a class name as a case key must raise "'K' is a class; use K::A"
            agree({ R"JAI(
                [[warn_mode]]
                class K { static const int A = 0; static const int B = 1; static const int C = 2; static const int D = 3; }
                int f(int x) { switch (x) { case K.A: return 10; case K.B: return 20; case K.C: return 30; case K.D: return 40; default: return -1; } }
                string s = "";
                for (int r = 0; r < 3; ++r) {
                    try { s += to_string(f(3)) + ";"; } catch (e) { s += "E(" + e + ");"; }
                }
                s;
            )JAI" }, "E('K' is a class; use K::A);E('K' is a class; use K::A);E('K' is a class; use K::A);|",
            "F2: class dot syntax in switch case raises error");

            // 11. O75: folded C::K and ns::P::A static reads revert when a reload makes them private
            agree({
                R"JAI(
                    class G { static const int A = 7; }
                    namespace ns2 { class P { static const int A = 8; } }
                    int get_g() { return G::A; }
                    int get_p() { return ns2::P::A; }
                    to_string(get_g()) + "," + to_string(get_p()) + "," + to_string(get_g()) + "," + to_string(get_p());
                )JAI",
                R"JAI(
                    class G { private: static const int A = 7; }
                    namespace ns2 { class P { private: static const int A = 8; } }
                    string s = "";
                    try { s += to_string(get_g()) + " "; } catch (e) { s += "E1(" + e + ") "; }
                    try { s += to_string(get_p()) + " "; } catch (e) { s += "E2(" + e + ") "; }
                    s;
                )JAI"
            }, "7,8,7,8|E1(Cannot access private member 'A' of class 'G') E2(Cannot access private member 'A' of class 'ns2::P') |",
            "O75: folded static const reads revert when reloaded private");

            // 12. Narrowed access check: a class with a private field still folds its public static consts
            // (and builds the switch table), and still refuses once the static const itself turns private
            std::string mixed_listing;
            agree({
                R"JAI(
                    class Mixed {
                        private: int secret = 0;
                        public:
                        static const int A = 0;
                        static const int B = 1;
                        static const int C = 2;
                        static const int D = 3;
                    }
                    class MixedSub : Mixed {}
                    int pick_mixed(int x) {
                        switch (x) {
                            case Mixed::A: return 10;
                            case Mixed::B: return 20;
                            case Mixed::C: return 30;
                            case Mixed::D: return 40;
                            default: return -1;
                        }
                    }
                    int pick_sub(int x) {
                        switch (x) {
                            case MixedSub::A: return 100;
                            case MixedSub::B: return 200;
                            case MixedSub::C: return 300;
                            case MixedSub::D: return 400;
                            default: return -1;
                        }
                    }
                    int read_mixed() { return Mixed::A + MixedSub::D; }
                    to_string(pick_mixed(2)) + "," + to_string(pick_sub(3)) + "," + to_string(read_mixed());
                )JAI",
                R"JAI(
                    class Mixed {
                        private: int secret = 0;
                        static const int A = 0;
                        public:
                        static const int B = 1;
                        static const int C = 2;
                        static const int D = 3;
                    }
                    string s = "";
                    try { s += to_string(pick_mixed(2)) + " "; } catch (e) { s += "E1(" + e + ") "; }
                    try { s += to_string(pick_sub(3)) + " "; } catch (e) { s += "E2(" + e + ") "; }
                    try { s += to_string(read_mixed()) + " "; } catch (e) { s += "E3(" + e + ") "; }
                    s;
                )JAI"
            }, "30,400,3|E1(Cannot access private member 'A' of class 'Mixed') E2(Cannot access private member 'A' of class 'Mixed') E3(Cannot access private member 'A' of class 'Mixed') |",
            "public static consts on a class with private fields fold and refuse on reload-to-private", &mixed_listing);
            const size_t pm_at = mixed_listing.find("== pick_mixed (");
            check_true(pm_at != std::string::npos && mixed_listing.substr(pm_at, mixed_listing.find("\n== ", pm_at + 3) - pm_at).find("SWITCH_TABLE") != std::string::npos,
                       "pick_mixed emits SWITCH_TABLE");
            const size_t ps_at = mixed_listing.find("== pick_sub (");
            check_true(ps_at != std::string::npos && mixed_listing.substr(ps_at, mixed_listing.find("\n== ", ps_at + 3) - ps_at).find("SWITCH_TABLE") != std::string::npos,
                       "pick_sub emits SWITCH_TABLE");

            // Runtime pin: without per-member access checks in folded_static_value, Mixed's private field causes
            // both build_switch_table (falling back into linear op_get_static comparisons) and read_mixed() to
            // record static_fold_refusals > 0; with it, both fold with zero refusals while a truly private static
            // read inside Mixed still refuses to fold.
            {
                const char* mixed_decls = R"JAI(
                    class Mixed {
                        private: int secret = 0;
                        static const int Priv = 99;
                        public:
                        static const int A = 0;
                        static const int B = 1;
                        static const int C = 2;
                        static const int D = 3;
                        static int read_priv() { return Mixed::Priv; }
                    }
                    class MixedSub : Mixed {}
                    int pick_mixed(int x) {
                        switch (x) {
                            case Mixed::A: return 10;
                            case Mixed::B: return 20;
                            case Mixed::C: return 30;
                            case Mixed::D: return 40;
                            default: return -1;
                        }
                    }
                    int pick_sub(int x) {
                        switch (x) {
                            case MixedSub::A: return 100;
                            case MixedSub::B: return 200;
                            case MixedSub::C: return 300;
                            case MixedSub::D: return 400;
                            default: return -1;
                        }
                    }
                    int read_mixed() { return Mixed::A + MixedSub::D; }
                )JAI";
                auto vm_sw = jai::foundry::make_default_engine();
                vm_sw->set_backend(backend_type::vm);
                jai::stdlib::register_all(*vm_sw);
                vm_sw->execute(std::string(mixed_decls) + "pick_mixed(2) + pick_sub(3);");
                auto vm_rd = jai::foundry::make_default_engine();
                vm_rd->set_backend(backend_type::vm);
                jai::stdlib::register_all(*vm_rd);
                vm_rd->execute(std::string(mixed_decls) + "read_mixed();");
                vm_rd->execute("Mixed::read_priv();");
            }
        });
    }
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::switch_statement_tests)