#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <filesystem>
#include <fstream>
#include <tuple>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {

void check_stdlib_ints(const std::vector<std::pair<std::string, int64_t>>& a_cases) {
    check_each(a_cases, [](const auto& c) {
        auto eng = make_engine();
        jai::stdlib::register_all(*eng);
        check_eq(c.second, eng->execute(c.first).as_int());
    });
}

// A program's files in a directory of their own, and engines that find them there
struct program_files {
    std::filesystem::path dir;
    explicit program_files(const std::string& a_name) : dir(jai::foundry::test_temp_directory() / ("namespace_program_" + a_name)) {
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~program_files() {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }
    void write(const std::string& a_file, const std::string& a_text) const {
        std::ofstream(dir / a_file, std::ios::binary | std::ios::trunc) << a_text;
    }
    std::shared_ptr<jai::engine> engine(bool a_cache = false) const {
        auto result = make_engine();
        jai::stdlib::register_all(*result);
        result->jaibite_cache(a_cache);
        result->add_include_path(dir.string());
        return result;
    }
};

// what namespace code raises reading bare a member that a unit loaded after it declares
std::string later_member(const std::string& a_space, const std::string& a_member) {
    const std::string qualified = a_space + "::" + a_member;
    return "Undefined variable '" + a_member + "': '" + qualified + "' was declared by a unit loaded after this code; write " + qualified + ", or reload this unit";
}

// the source's last value as text, or what its load or run raised
std::string outcome(jai::engine& a_engine, const std::string& a_source) {
    try {
        return execute_units(a_engine, a_source).to_string();
    } catch (const std::exception& e) {
        return std::string(e.what());
    }
}

}

class namespace_tests : public suite {
public:
    namespace_tests() : suite("Namespace Tests") {}

    void forge_tests() override {
        // using ns::name; (a comma list): the rest of the unit's text reads the name as its qualified spelling (parse
        // time, file-local, not transitive, any namespace; the name cannot be declared again)
        test("using_declarations", [&]() {
            const std::string utils = "namespace utils { auto add(a, b) { return a + b; } int LIMIT = 7; }\n";
            for (bool use_vm : {false, true}) {
                auto run = [&](const std::string& src) -> std::string {
                    auto eng = make_engine();
                    eng->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
                    stdlib::register_all(eng);
                    try { return eng->execute(src).to_string(); } catch (const std::exception& e) { return std::string("ERROR: ") + e.what(); }
                };
                const char* be = use_vm ? " (vm)" : " (interpreter)";
                check_eq(std::string("8"), run(utils + "using utils::add, utils::LIMIT; add(LIMIT, 1)"), std::string("a function and a variable") + be);
                check_eq(std::string("14.0math::vec3"), run("using math::vec3, math::dot; vec3 a = vec3(1, 2, 3); to_string(dot(a, a)) + reflect::type_of(a)"), std::string("math types") + be);
                check_eq(std::string("4.0"), run("using math::vec2; function f(vec2 p) -> vec2 { return p * 2; } to_string(f(vec2(1, 2)).y)"), std::string("types in signatures") + be);
                check_eq(std::string("7"), run(utils + "class C { int add = 5; } using utils::add; var c = C(); c.add + add(1, 1)"), std::string("a member name after '.' stays") + be);
                check_eq(std::string("x7"), run(utils + "using utils::LIMIT; `x${LIMIT}`"), std::string("a template string's splice") + be);
                check_eq(std::string("3"), run(utils + "function g() -> int { using utils::add; return add(1, 2); } g()"), std::string("inside a function") + be);
                check(run(utils + "using utils::add; int add = 3;").find("'add' names utils::add here") != std::string::npos, std::string("the name cannot be declared again") + be);
                check(run(utils + "using utils::add; function add() {}").find("'add' names utils::add here") != std::string::npos, std::string("nor as a function") + be);
                check(run("using vec3;").find("names no namespace") != std::string::npos, std::string("a using declaration takes a qualified name") + be);
                check(run(utils + "using utils::add; using utils::add;").find("already named by a using declaration") != std::string::npos, std::string("one name, one using") + be);
                // file-local: a later string of the same engine does not see it
                auto eng = make_engine();
                eng->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
                eng->execute(utils + "using utils::add; var first = add(1, 1);");
                bool leaked = true;
                try { eng->execute("add(1, 1)"); } catch (const std::exception&) { leaked = false; }
                check(!leaked, std::string("not transitive across units") + be);
                // an included file neither inherits the includer's using nor passes its own on
                const auto dir = jai::foundry::test_temp_directory();
                { std::ofstream(dir / "using_inc_a.jai") << "var from_a = add(2, 3);\n"; }
                { std::ofstream(dir / "using_inc_b.jai") << "using utils::LIMIT;\nvar from_b = LIMIT;\n"; }
                auto inc = make_engine();
                inc->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
                inc->add_include_path(dir.string());
                bool inherited = true;
                try { inc->execute(utils + "using utils::add; include \"using_inc_a.jai\";"); } catch (const std::exception&) { inherited = false; }
                check(!inherited, std::string("an included file does not inherit the includer's using") + be);
                auto inc2 = make_engine();
                inc2->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
                inc2->add_include_path(dir.string());
                check_eq((int64_t)7, inc2->execute(utils + "include \"using_inc_b.jai\"; from_b").as_int(), std::string("the included file's own using applies to its text") + be);
                auto inc3 = make_engine();
                inc3->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
                inc3->add_include_path(dir.string());
                bool passed_on = true;
                try { inc3->execute(utils + "include \"using_inc_b.jai\"; LIMIT"); } catch (const std::exception&) { passed_on = false; }
                check(!passed_on, std::string("and does not reach the includer") + be);
                std::filesystem::remove(dir / "using_inc_a.jai");
                std::filesystem::remove(dir / "using_inc_b.jai");
            }
        });

        test("namespace_members_resolve_by_their_qualified_names", [this]() {
            check_results<int>({
                {R"(
                namespace utils {
                    auto add(a, b) {
                        return a + b;
                    }
                }
                utils::add(10, 20)
            )", 30},
                {R"(
                namespace math {
                    auto square(x) {
                        return x * x;
                    }
                    auto square(x, y) {
                        return x * x + y * y;
                    }
                }
                auto r1 = math::square(5);
                auto r2 = math::square(3, 4);
                r1 + r2
            )", 50},
                {R"(
                namespace config {
                    auto MAX_SIZE = 100;
                    auto MIN_SIZE = 10;
                }
                config::MAX_SIZE + config::MIN_SIZE
            )", 110},
                {R"(
                namespace shapes {
                    class Rectangle {
                    public:
                        int width;
                        int height;

                        Rectangle(w, h) {
                            width = w;
                            height = h;
                        }

                        auto area() {
                            return width * height;
                        }
                    };
                }
                auto rect = shapes::Rectangle(5, 10);
                rect.area()
            )", 50},
                {R"(
                namespace outer {
                    namespace inner {
                        auto getValue() {
                            return 42;
                        }
                    }
                }
                outer::inner::getValue()
            )", 42},
                {R"(
                namespace my::nested::deep {
                    auto getValue() {
                        return 99;
                    }
                }
                my::nested::deep::getValue()
            )", 99},
                {R"(
                namespace mylib {
                    auto VERSION = 1;

                    auto getVersion() {
                        return VERSION;
                    }

                    class Info {
                    public:
                        auto describe() {
                            return 1;
                        }
                    };
                }

                auto v1 = mylib::VERSION;
                auto v2 = mylib::getVersion();
                auto info = mylib::Info();
                auto v3 = info.describe();

                v1 + v2 + v3
            )", 3},
                {R"(
                namespace test {
                    auto func(x) { return x; }
                    auto func(x) override { return x * 2; }
                }
                test::func(5)
            )", 10},
                {R"(
                namespace string {
                    auto length(s) {
                        return 42;
                    }
                }
                string::length("test")
            )", 42},
            });
        });

        test("namespace_redeclarations_unknown_members_and_wrong_arity_throw", [&]() {
            const std::tuple<std::string> sources[] = {
                {R"(
                    namespace test {
                        auto func(x) { return x; }
                        auto func(x) { return x * 2; }
                    }
                )"},
                {R"(
                    namespace test {
                        auto func() { return 1; }
                    }
                    test::nonexistent()
                )"},
                {R"(
                    namespace math {
                        auto add(a, b) { return a + b; }
                    }
                    math::add(1, 2, 3)
                )"},
            };
            check_each(sources, [](const auto& source) {
                auto eng = make_engine();
                check_throws([&]() { eng->execute(std::get<0>(source)); });
            });
        });

        test("namespace_complex_members", [&]() {
            auto eng = make_engine();

            // Test class with static method, instance method, and global variable
            eng->execute(R"(
                namespace my::nested {
                    class cat {
                    public:
                        static bool meow() {
                            return true;
                        }

                        bool climb() {
                            return true;
                        }
                    };

                    cat GLOBAL_CAT = cat();
                }
            )");

            // Test static method access
            auto result1 = eng->execute("my::nested::cat::meow()");
            check_eq(result1.as<bool>(), true);

            // Test global variable instance method access
            auto result2 = eng->execute("my::nested::GLOBAL_CAT.climb()");
            check_eq(result2.as<bool>(), true);
        });

        test("namespace_overrides_class_static", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class cat {
                public:
                    static auto meow() { return 1; }
                    static auto climb() { return 1; }
                    static auto meow(a) { return 5; }
                };

                namespace cat {
                    auto meow() override { return 2; }
                    auto dance() { return 2; }
                    auto meow(a, b) { return 10; }
                }
            )");

            // Namespace override of static method (0 params)
            auto r1 = eng->execute("cat::meow()");
            check_eq(r1.as<int>(), 2);

            // Class static method (1 param - no namespace override)
            auto r2 = eng->execute("cat::meow(1)");
            check_eq(r2.as<int>(), 5);

            // Namespace function (2 params)
            auto r3 = eng->execute("cat::meow(1, 2)");
            check_eq(r3.as<int>(), 10);

            // Class static method (no namespace override)
            auto r4 = eng->execute("cat::climb()");
            check_eq(r4.as<int>(), 1);

            // Namespace-only function
            auto r5 = eng->execute("cat::dance()");
            check_eq(r5.as<int>(), 2);
        });

        test("namespace_override_before_class", [&]() {
            auto eng = make_engine();
            // Define namespace with override BEFORE the class exists
            // The override keyword should still work when class is defined later
            eng->execute(R"(
                namespace dog {
                    auto bark() override { return 100; }
                    auto wag() { return 200; }
                }

                class dog {
                public:
                    static auto bark() { return 1; }
                    static auto sit() { return 2; }
                };
            )");

            // Namespace override should take precedence (defined before class)
            auto r1 = eng->execute("dog::bark()");
            check_eq(r1.as<int>(), 100);

            // Class static method (no namespace override)
            auto r2 = eng->execute("dog::sit()");
            check_eq(r2.as<int>(), 2);

            // Namespace-only function
            auto r3 = eng->execute("dog::wag()");
            check_eq(r3.as<int>(), 200);
        });
        // A namespace is a scope; its variables are cells (C++). Stores through ns::x, writes from the
        // namespace's own functions, initializers over earlier members, reopening in place, host entries read-only.
        test("namespace_variables_store_through_every_path_and_reopen_in_place", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                namespace ns { var x = 3; int y = 4; }
                ns::x = 10; ns::x += 5; ++ns::x;
                ns::y = 7; ns::y++;
                auto r = (ns::x = 20);
                to_string(ns::x) + " " + to_string(ns::y) + " " + to_string(r)
            )", "20 8 20"},
                {R"(
                namespace ns {
                    var x = 3;
                    function set(v) { x = v; }
                    function get() { return x; }
                    function bump() { x += 1; return x; }
                }
                ns::set(42);
                var a = to_string(ns::x) + " " + to_string(ns::get());
                ns::x = 5;
                a + " " + to_string(ns::get()) + " " + to_string(ns::bump()) + " " + to_string(ns::x)
            )", "42 42 5 6 6"},
                {R"(
                namespace ns { var x = 3; function get() { return x; } }
                namespace ns { var x = 30; }
                to_string(ns::x) + " " + to_string(ns::get())
            )", "30 30"},
                {R"(
                namespace ns { int y = 4; }
                int y = 4;
                function s(var flag) { if (flag) { return "s"; } return 1; }
                var out = ""; var out2 = "";
                try { ns::y = s(true); out = "stored"; } catch (e) { out = e; }
                try { y = s(true); out2 = "stored"; } catch (e) { out2 = e; }
                var fv = 7.9; var out3 = ""; var out4 = "";
                try { ns::y = fv; out3 = "stored"; } catch (e) { out3 = e; }
                try { y = fv; out4 = "stored"; } catch (e) { out4 = e; }
                var bv = true;
                ns::y = bv; y = bv;
                (out == out2 && out != "stored" && out3 == out4 && out3 != "stored" && to_string(ns::y) == "1" && to_string(y) == "1")
                    ? "same"
                    : (out + " | " + out2 + " | " + out3 + " | " + out4 + " | " + to_string(ns::y) + " | " + to_string(y))
            )", "same"},
            });
        });

        // @ is the variable, N::b in one program and b in the other
        test("a_store_by_the_qualified_name_is_the_plain_variables_store", [this]() {
            const std::string classes = R"(
                string log = "";
                class C { int v = 0; C(int a) { v = a; } C(const C& o) { log += "copy"; v = o.v; } ~C() { log += `~${v}`; } C operator+(int k) { return C(v + k); } }
                class A { int v = 0; A(int a) { v = a; } A& operator=(int k) { log += `=${k}`; v = k; return this; } }
            )";
            struct row { std::string type, first, store, expected; };
            const std::vector<row> rows = {
                {"C", "C(1)", "@ = C(5);", "~5|5"}, {"C", "C(1)", "C c = C(3); @ = c;", "|3"}, {"C", "C(1)", "C d = (@ = C(5));", "copy~5|5"},
                {"C", "C(1)", "@ = 7;", "~7|7"}, {"C", "C(1)", "@ = make_shared<C>(8);", "~8|8"}, {"C", "C(1)", "@ += 2;", "~3|3"}, {"C", "C(1)", "@ = @;", "|1"},
                {"auto", "C(1)", "@ = C(5);", "~5|5"}, {"var", "C(1)", "@ = C(5);", "~1|5"}, {"var", "C(1)", "C c = C(3); @ = c;", "copy~1|3"},
                {"var", "C(1)", "C d = (@ = C(5));", "~1copy|5"}, {"var", "C(1)", "@ += 2;", "~1|3"}, {"var", "null", "@ = C(3);", "|3"},
                {"var", "make_shared<C>(1)", "shared_ptr<C> k = @; @ = C(5); log += `k${k.v}`;", "~5k5|5"},
                {"var", "A(1)", "@ = 3;", "=3|3"}, {"shared_ptr<A>", "make_shared<A>(1)", "@ = 3;", "=3|3"}, {"A", "A(1)", "@ = 3;", "=3|3"},
            };
            const auto spelled = [](std::string text, const std::string& name) {
                for (size_t at = 0; (at = text.find('@', at)) != std::string::npos; at += name.size()) { text.replace(at, 1, name); }
                return text;
            };
            for (const row& r : rows) {
                const std::string declared = r.type + " b = " + r.first + "; ", used = r.store + " log + \"|\" + to_string(@.v)";
                for (const bool qualified : {true, false}) {
                    auto eng = make_engine();
                    jai::stdlib::register_all(*eng);
                    check_eq(r.expected, outcome(*eng, classes + (qualified ? "namespace N { " + declared + "} " : declared) + spelled(used, qualified ? "N::b" : "b")),
                        (qualified ? "N::b, " : "b, ") + r.type + ": " + r.store);
                }
            }
        });

        // ns::C::s names the class a namespace declares, for a store and a reference as for a read
        test("a_namespace_class_static_stores_through_every_path", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                namespace ns { class Q { static int B = 12; static float F = 1.5; } }
                namespace outer::inner { class R { static int C = 1; } }
                void bump(int& x) { x += 100; }
                ns::Q::B = 20; string o = to_string(ns::Q::B);
                ns::Q::B += 5; ++ns::Q::B; o += " " + to_string(ns::Q::B);
                ns::Q::F = 3; outer::inner::R::C = 7; o += " " + to_string(ns::Q::F) + " " + to_string(outer::inner::R::C);
                bump(ns::Q::B); o += " " + to_string(ns::Q::B);
                int& r = ns::Q::B; r = 1; o += " " + to_string(ns::Q::B);
                o
            )", "20 26 3.0 7 126 1"},
            });
        });

        test("namespace_initializers_nested_stores_and_member_calls_read_the_cells", [this]() {
            check_stdlib_ints({
                {R"(
                namespace ns { var x = 3; var y = x + 1; int z = y * 2; }
                ns::y * 100 + ns::z
            )", 408},
                {R"(
                namespace outer::inner { var z = 5; function get() { return z; } }
                outer::inner::z = 6;
                outer::inner::z += 1;
                outer::inner::z * 10 + outer::inner::get()
            )", 77},
                {R"(
                namespace ns { var twice = function(a) { return a * 2; }; }
                ns::twice(4)
            )", 8},
                {R"(
                namespace ns { function b() { return 11; } function a() { return ns::b(); } }
                ns::a()
            )", 11},
            });
        });

        test("host_registered_namespace_entry_is_read_only", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            detail::engine_access::set_namespace_entry(*eng, detail::engine_access::symbolize(*eng, "cfg"), detail::engine_access::symbolize(*eng, "host"),
                                                       script_value(static_cast<script_int>(5), eng.get()));
            auto result = eng->execute(R"(
                namespace cfg { var own = 1; function peek() { return cfg::host * 10 + own; } }
                var out = to_string(cfg::host) + " " + to_string(cfg::peek());
                try { cfg::host = 1; out = out + " stored"; } catch (e) { out = out + " " + e; }
                out
            )");
            check_eq(std::string("5 51 Cannot assign to 'host': it is read-only"), result.as<std::string>());
        });

        // C++ [basic.lookup.unqual]: a bare name in a namespace's code finds the namespace's members, then the enclosing
        // namespaces' (innermost first), then the globals; ::name reaches the global
        test("namespace_code_finds_bare_names_in_its_namespaces_innermost_first", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                int a() { return 100; }
                int k = 1000;
                namespace ns {
                    int k = 5;
                    int b() { return a() + k; }
                    int a() { return 1; }
                    int c() { return ::a() + ::k; }
                    auto mk() { return [](int x) { return a() + x; }; }
                    int sq(int v) { return v * v; }
                    int sq(int v, int w) { return v * w; }
                    int pick() { return sq(3) + sq(2, 5); }
                    coroutine int twice() { yield a(); yield a() + 1; }
                    int drive() { int total = 0; for (var v : twice()) { total += v; } return total; }
                }
                `${ns::b()} ${ns::c()} ${ns::mk()(10)} ${ns::pick()} ${ns::drive()} ${a()} ${k}`
            )", "6 1100 11 19 3 100 1000"},
                {R"(
                int depth = 0;
                namespace outer {
                    int depth = 1;
                    int f() { return 10; }
                    namespace inner {
                        int depth = 2;
                        int g() { return f() + depth; }
                    }
                }
                namespace outer::inner::deep { int h() { return f() * depth; } }
                namespace outer { int f2() { return depth; } }
                `${outer::inner::g()} ${outer::inner::deep::h()} ${outer::f2()} ${depth}`
            )", "12 20 1 0"},
                {R"(
                namespace shop {
                    int tax = 3;
                    int price(int v) { return v + tax; }
                    class Item {
                        int base = price(10);
                        int cost() { return price(base); }
                        static int listed() { return price(1); }
                    }
                    class Crate {
                        int n = 0;
                        Crate(int k) { n = price(k); }
                    }
                }
                auto item = shop::Item();
                `${item.base} ${item.cost()} ${shop::Item::listed()} ${shop::Crate(2).n}`
            )", "13 16 4 5"},
            });
        });

        test("a_namespace_reload_rebinds_its_bare_calls", [&]() {
            const auto dir = jai::foundry::test_temp_directory();
            const auto module = dir / "ns_reload_module.jai";
            { std::ofstream(module) << "namespace mod { int v() { return 1; } int get() { return v(); } }\n"; }
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            eng->add_include_path(dir.string());
            check_eq((int64_t)1, eng->execute("import \"ns_reload_module.jai\"; function reload() -> bool { return import(\"ns_reload_module.jai\"); } mod::get()").as_int());
            { std::ofstream(module) << "namespace mod { int v() { return 22; } int get() { return v(); } int more() { return v() + 1; } }\n"; }
            check_true(eng->execute("reload();").as_bool(), "the touched module re-ran");
            check_eq(std::string("22 23"), eng->execute("`${mod::get()} ${mod::more()}`;").as<std::string>());
            eng->execute("namespace mod { int v() override { return 5; } int v(int x) { return x; } int both() { return v() + v(30); } }");
            check_eq(std::string("5 35"), eng->execute("`${mod::get()} ${mod::both()}`;").as<std::string>());
            std::filesystem::remove(module);
        });

        // Every namespace block of a program adds to the one namespace, so a bare name in a namespace's code is the member another
        // file of the program declares: as a type whichever file is imported first, as a value when that file loads before the code's
        // own (lexical lookup, as of the unit; one loaded after is the error that names the member)
        test("a_namespaces_code_finds_bare_the_members_another_file_declares", [&]() {
            const std::string declaring = R"(
                int base = 1000;
                class Item { int price = 500; }
                namespace shop {
                    class Item { int price = 3; static int count = 2; Item() {} Item(int p) { price = p; } static int made() { return 7; } }
                    class Special : Item { int extra = 1; }
                    const int LIMIT = 4;
                    int tax(int p) { return p + 1; }
                    int tax(int p, int q) { return p + q; }
                    int base = 10;
                    namespace inner { int k() { return 5; } class Deep { int d = 9; } }
                }
            )";
            const std::string naming = R"(
                namespace shop {
                    int total() { Item i; return tax(i.price) + base; }
                    int consts() { return LIMIT + tax(1, 2); }
                    int statics() { return Item::count + Item::made(); }
                    int built() { return Item(8).price; }
                    int listed() { array<Item> a = [Item(1), Item(2)]; return a.size(); }
                    int handles() { auto h = make_shared<Item>(4); shared_ptr<Item> g = new Item(5); return h.price + g.price; }
                    int casts() { Special s; Item& i = cast<Item&>(s); return i.price; }
                    int param(Item it) { return it.price; }
                    class Crate { Item held; int both() { return held.price + tax(1); } }
                    void restock() { base = 20; }
                    namespace inner { int deep() { Deep d; Item i; return d.d + i.price; } }
                }
                namespace shop::inner { int up() { return tax(1) + base + k(); } }
                string report() {
                    string before = `${shop::total()} ${shop::consts()} ${shop::statics()} ${shop::built()} ${shop::listed()} ${shop::handles()} ${shop::casts()} ${shop::param(shop::Item(6))} ${shop::Crate().both()} ${shop::inner::deep()}`;
                    shop::restock();
                    return before + ` ${shop::base} ${shop::inner::up()} ${base} ${Item().price}`;
                }
            )";
            const std::string expected = "14 7 9 8 2 9 3 6 5 12 20 27 1000 500";
            program_files files("members");
            files.write("declaring.jai", declaring);
            files.write("naming.jai", naming);
            files.write("naming_imports.jai", "import \"declaring.jai\";\n" + naming);
            files.write("naming_subclass.jai", "namespace shop { class Crate : Item { int both() { return price + tax(1); } } int crate() { return Crate().both(); } }");
            files.write("naming_early.jai", "namespace shop { int early = tax(1); }");
            files.write("declaring_again.jai", "namespace shop { int tax(int p) { return 0; } }");
            files.write("base_again.jai", "namespace shop { int base = 77; int peek() { return base; } }");
            files.write("item_again.jai", "namespace shop { class Item { int price = 99; } int peek() { Item i; return i.price; } }");
            files.write("naming_hidden.jai", "string base = \"global\"; namespace shop { int hidden() { return tax(1) + base; } }");
            files.write("naming_using.jai", "using shop::Item, shop::tax, shop::base;\nint outside() { Item i; return tax(i.price) + base; }\nnamespace other { int inside() { Item i; return tax(i.price, 1); } }");
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"include \"declaring.jai\"; include \"naming.jai\"; report()", expected},   // one unit: what every program below must match
                {"import \"declaring.jai\"; import \"naming.jai\"; report()", expected},
                {"import \"naming.jai\"; import \"declaring.jai\"; report()", later_member("shop", "tax")},
                {"import \"naming_imports.jai\"; report()", expected},
                {"void load() { import \"declaring.jai\"; }\n" + naming + "\nload(); report()", later_member("shop", "tax")},
                {"import \"declaring.jai\"; import \"naming_subclass.jai\"; shop::crate()", "5"},
                {"import \"naming_using.jai\"; import \"declaring.jai\"; `${outside()} ${other::inside()}`", "14 4"},
                {"import \"declaring.jai\"; import \"naming_hidden.jai\"; shop::hidden()", "12"},   // the namespace's int hides the unit's own global string
                {"import \"naming_hidden.jai\"; import \"declaring.jai\"; shop::hidden()", later_member("shop", "tax")},
                // top-level code still runs in import order: the name resolves at load, its declaration has not run
                {"import \"naming_subclass.jai\"; import \"declaring.jai\"; shop::crate()", "Base class 'shop::Item' not found"},
                {"import \"naming_early.jai\"; import \"declaring.jai\"; shop::early", "Undefined variable 'tax'"},
                // one name declared by two files of the namespace is the redefinition it is in one file's two blocks
                {"import \"declaring.jai\"; import \"declaring_again.jai\"; shop::tax(1)", "Function 'tax' already exists in namespace 'shop'. Use 'override' keyword to replace it."},
                // a variable two files declare is the one variable, initialized again by the file that runs later; a class is replaced
                {"import \"declaring.jai\"; import \"base_again.jai\"; `${shop::base} ${shop::peek()}`", "77 77"},
                {"import \"base_again.jai\"; import \"declaring.jai\"; `${shop::base} ${shop::peek()}`", "10 10"},
                {"import \"declaring.jai\"; import \"item_again.jai\"; `${shop::peek()} ${shop::Item().price}`", "99 99"},
            }, [&](const auto& c) {
                auto eng = files.engine();
                const std::string got = outcome(*eng, c.first);
                check_eq(c.second, got.substr(0, got.find('\n')), c.first);
            });
        });

        // A bare name that resolves to a namespace's member is checked as its qualified spelling is, wherever the member is
        // declared: above the use, below it, in another block of the namespace or in another file of the program
        test("a_bare_namespace_member_checks_as_its_qualified_spelling", [&]() {
            const std::string members = "int tax(int p) { return p + 1; } int rate(int a, int b = 2) { return a + b; } int sq(int v) { return v; } "
                "int sq(int v, int w) { return v * w; } [[nodiscard]] int fee() { return 1; } coroutine int twice() { yield 1; yield 2; } int base = 10; ";
            // {the namespace's code, what the load says of it}: the same code names each member bare and as shop::member
            const std::vector<std::pair<std::string, std::string>> uses{
                {"int use() { return @tax(\"x\", 2, 3); }", "'shop::tax' expects 1 argument(s), got 3"},
                {"int use() { return @tax(\"x\"); }", "argument 1 of 'shop::tax': cannot pass 'string' to 'p' declared 'int'"},
                {"int use() { string s = @tax(1); return 0; }", "cannot initialize 's' declared 'string' with 'int'"},
                {"int use() { return @rate(); }", "'shop::rate' expects 1 to 2 argument(s), got 0"},
                {"int use() { return @sq(1, 2, 3); }", "no overload of 'shop::sq' matches this call (3 argument(s))"},
                {"void use() { @fee(); }", "the result of 'shop::fee' is discarded, but 'shop::fee' is [[nodiscard]]"},
                {"int use() { int k = @twice(); return k; }", "cannot initialize 'k' declared 'int' with 'coroutine<int>'"},
                {"int use() { string s = @base; return 0; }", "cannot initialize 's' declared 'string' with 'int'"},
                {"void use() { @base = \"x\"; }", "cannot assign 'string' to 'shop::base' declared 'int'"},
                {"int use() { int n = 0; for (var v : @twice()) { n += v; } auto _ = @fee(); @base = @sq(2) + @sq(2, 3) + @rate(1); return @tax(@base) + n; }", ""},
            };
            const auto spelled = [](std::string text, const std::string& prefix) {
                for (size_t at = text.find('@'); at != std::string::npos; at = text.find('@', at)) { text.replace(at, 1, prefix); }
                return text;
            };
            program_files files("bare");
            files.write("declaring.jai", "namespace shop { " + members + "}");
            check_each(uses, [&](const auto& use) {
                for (const std::string prefix : std::vector<std::string>{"", "shop::"}) {
                    const std::string code = "namespace shop { " + spelled(use.first, prefix) + " }";
                    files.write("naming.jai", code);
                    for (const std::string& program : std::vector<std::string>{
                        "namespace shop { " + members + "} " + code + " shop::use(); 1",
                        code + " namespace shop { " + members + "} shop::use(); 1",
                        "import \"declaring.jai\"; import \"naming.jai\"; shop::use(); 1",
                        "import \"naming.jai\"; import \"declaring.jai\"; shop::use(); 1",
                    }) {
                        const std::string got = outcome(*files.engine(), program);
                        const bool after = use.second.empty() && prefix.empty() && program.starts_with("import \"naming.jai\"");   // its members load after it
                        const std::string want = after ? "was declared by a unit loaded after this code" : use.second;
                        check_true(want.empty() ? got == "1" : got.find(want) != std::string::npos, program + "\n" + code + "\n" + got);
                    }
                }
            });
            // a function read as a value carries the declarations a signature slot judges
            check_each(std::vector<std::string>{"tax", "shop::tax"}, [&](const std::string& name) {
                const std::string got = outcome(*files.engine(), "namespace shop { int tax(int p) { return p + 1; } int use() { function<int(int)> fits = " + name +
                    "; function<string(string)> f = " + name + "; return fits(1); } } shop::use()");
                check_true(got.find("cannot initialize 'f' declared 'function<string(string)>' with 'function': 'shop::tax' declares parameter 'p' as 'int'") != std::string::npos, got);
            });
            // the name a bare use reaches is the nearest one: a local or a parameter, then the namespace's member, then each enclosing
            // namespace's, then the program's; ::name is the program's
            const std::string nested = R"(
                int f(int a) { return 1; }
                string base = "program";
                namespace outer {
                    int f(int a, int b) { return 2; }
                    int base = 5;
                    int g(int a) { return 7; }
                    namespace inner {
                        int f(int a, int b, int c) { return 3; }
                        USE
                    }
                }
            )";
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"int use() { return f(1, 2, 3) * 100 + ::f(1) * 10 + outer::f(1, 2) + g(1) + base; }", "324"},
                {"string use(function<string(string)> f, string base) { string s = base; return f(s) + to_string(::f(1)) + ::base; }", "program!1program"},
                {"int use() { auto g = [](string s) { return s.size(); }; return g(\"four\"); }", "4"},
                {"int use() { return f(1); }", "'outer::inner::f' expects 3 argument(s), got 1"},
                {"int use() { return f(1, 2); }", "'outer::inner::f' expects 3 argument(s), got 2"},
                {"int use() { return ::f(1, 2); }", "'f' expects 1 argument(s), got 2"},
                {"int use() { return g(1, 2); }", "'outer::g' expects 1 argument(s), got 2"},
                {"int use() { string s = base; return 0; }", "cannot initialize 's' declared 'string' with 'int'"},
                {"int use() { int n = ::base; return n; }", "cannot initialize 'n' declared 'int' with 'string'"},
            }, [&](const auto& c) {
                std::string program = nested;
                program.replace(program.find("USE"), 3, c.first);
                program += c.first.find("function<string(string)> f") != std::string::npos ? "outer::inner::use([](string s) { return s + \"!\"; }, base)" : "outer::inner::use()";
                const std::string got = outcome(*files.engine(), program);
                check_true(got == c.second || (got.size() > 30 && got.find(c.second) != std::string::npos), c.first + "\n" + got);
            });
            // another file's program-scope function of the name is judged only where the bare name reaches the program scope
            files.write("quiet.jai", "[[nodiscard]] int quiet(int x) { return x + 1; }");
            check_eq(std::string("6"), outcome(*files.engine(), "import \"quiet.jai\"; namespace shop { void quiet(string s) { } int use() { quiet(\"member\"); return 1; } } "
                "int local() { auto quiet = [](string s) { return 0; }; quiet(\"local\"); return 2; } class K { void quiet(string s) { } int run() { quiet(\"method\"); return 3; } } "
                "shop::use() + local() + K().run()"));
            const std::string dropped = outcome(*files.engine(), "import \"quiet.jai\"; void drop() { quiet(1); } 1");
            check_true(dropped.find("the result of 'quiet' is discarded") != std::string::npos, dropped);
            // a name both declare is judged as the member only where the member's declaration stands above the use; the function
            // reads the member its own file declares further down, and a call before that declaration has run raises
            const std::string early = outcome(*files.engine(), "namespace a { int v = 1; } namespace a::b { int g() { int k = v; return k; } int z = g(); string v = \"s\"; } a::b::z");
            check_true(early.find("Undefined variable 'v'") != std::string::npos && early.find("loaded after") == std::string::npos, early);
            files.write("early.jai", "string base = \"program\"; int tax(string s) { return 5; } namespace shop { string early() { string s = base; return s + to_string(tax(s)); } } string first = shop::early();");
            check_eq(std::string("program5"), outcome(*files.engine(), "import \"early.jai\"; import \"declaring.jai\"; first"));
        });

        // A reload pools what its files declare now, each parsed knowing the others: a member the namespace gains is found
        // bare by the namespace's other files, and a program that still names a dropped member no longer loads
        test("a_reload_brings_a_namespaces_new_members_to_its_other_files", [&]() {
            program_files files("reload");
            files.write("declaring.jai", "namespace shop { class Item { int price = 3; } int tax(int p) { return p + 1; } int base = 10; }");
            files.write("naming.jai", "namespace shop { int total() { Item i; return tax(i.price) + base; } }");
            auto eng = files.engine();
            check_eq(std::string("14"), outcome(*eng, "import \"declaring.jai\"; import \"naming.jai\"; function reload() -> bool { return import(\"declaring.jai\", \"naming.jai\"); } shop::total()"));
            files.write("declaring.jai", "namespace shop { class Item { int price = 3; } class Box { int w = 6; } enum Size { small, big = 7 } int tax(int p) { return p + 1; } int fee() { return 100; } int base = 10; }");
            files.write("naming.jai", "namespace shop { int total() { Item i; Box b; Size s = Size::big; return tax(i.price) + base + fee() + b.w + s; } }");
            check_eq(std::string("true"), outcome(*eng, "reload();"), "both files re-ran");
            check_eq(std::string("127"), outcome(*eng, "shop::total()"));
            files.write("declaring.jai", "namespace shop { class Item { int price = 3; } class Box { int w = 6; } enum Size { small, big = 7 } int fee() { return 100; } int base = 10; }");
            const std::string refused = outcome(*files.engine(), "import \"declaring.jai\"; import \"naming.jai\"; shop::total()");
            check_true(refused.find("naming.jai") != std::string::npos && refused.find("use of undeclared identifier 'tax'") != std::string::npos, refused);
        });

        // A cached unit's clean check stands while the files that declare the names it read stand: a later engine walks the
        // root alone, and a member the declaring file drops fails the cached unit's load
        test("a_cached_check_of_namespace_code_follows_the_file_that_declares_its_names", [&]() {
            const std::string declaring = "namespace shop { class Item { int price = 3; } int tax(int p) { return p + 1; } int base = 10; }";
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"import \"declaring.jai\"; import \"naming.jai\"; shop::total()", "14"},
                {"import \"naming.jai\"; import \"declaring.jai\"; shop::total()", later_member("shop", "tax")},
            }, [&](const auto& c) {
                const std::string& root = c.first;
                program_files files("cache");
                files.write("declaring.jai", declaring);
                files.write("naming.jai", "namespace shop { int total() { Item i; return tax(i.price) + base; } }");
                check_eq(c.second, outcome(*files.engine(true), root), "the load that writes the caches");
                auto cached = files.engine(true);
                check_eq(c.second, outcome(*cached, root), "the load that reads them");
                check_eq((uint64_t)1, detail::engine_access::check_walk_count(*cached), "the root's text alone is checked again");
                files.write("declaring.jai", "namespace shop { class Item { int price = 3; } int levy(int p) { return p + 1; } int base = 10; }");
                const std::string refused = outcome(*files.engine(true), root);
                check_true(refused.find("naming.jai") != std::string::npos && refused.find("use of undeclared identifier 'tax'") != std::string::npos, refused);
            });
        });

        // An enum a namespace declares is the type ns::Name: its code names it bare, every other file by the qualified name,
        // and every rule of an enum holds for it under that name
        test("a_namespace_declares_enums", [&]() {
            const std::string declaring = R"(
                enum Kind { plain = 40, other }
                namespace shop {
                    enum Kind { a, b, c = b + 5, d = Kind::c + 1 }
                    Kind next(Kind k) { return k == Kind::a ? Kind::b : Kind.a; }
                    array<Kind> all() { array<Kind> r = [Kind::a]; r.push(Kind::d); return r; }
                    map<string, Kind> named() { map<string, Kind> m = {"first": Kind::a}; m["last"] = cast<Kind>(7); return m; }
                    string word(Kind k) { switch (k) { case Kind::a: return "a"; case Kind::c: return "c"; default: return "other"; } }
                    int through_lambda() { auto f = [](Kind k) -> Kind { return k == Kind::c ? Kind::d : k; }; return f(Kind::c) + Kind::b; }
                    class Item {
                        Kind kind = Kind::b;
                        array<Kind> tags = [Kind::a, Kind::c];
                        Kind bump() { kind = cast<Kind>(kind + 5); return kind; }
                        static Kind first() { return Kind::a; }
                    }
                    int count() { return Kind.size(); }
                    int outer() { return ::Kind::other; }
                    string over(Kind k) { return "kind"; }
                    string over(int n) { return "int"; }
                }
                namespace shop { Kind later = Kind::d; }
                namespace a::b { enum Level { low = 1, high } Level top() { return Level::high; } }
                namespace a { namespace b { Level bottom = Level::low; enum Side { left, right } } }
            )";
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"`${shop::Kind::b} ${shop::Kind.c} ${shop::Kind::d} ${Kind::other} ${shop::outer()} ${reflect::type_of(Kind::plain)}`", "b c d other 41 Kind"},
                {"`${shop::next(shop::Kind::a)} ${reflect::type_of(shop::next(shop::Kind::b))} ${shop::all()} ${shop::named()} ${shop::word(shop::Kind::c)} ${shop::through_lambda()}`",
                 "b shop::Kind [a, d] {\"first\": a, \"last\": d} c 8"},
                {"shop::Item i; `${i.kind} ${reflect::type_of(i.kind)} ${i.bump()} ${reflect::type_of(shop::Item::first())} ${i.tags} ${reflect::fields(i)[0][\"type\"]} ${reflect::fields(i)[1][\"type\"]}`",
                 "b shop::Kind c shop::Kind [a, c] shop::Kind array<shop::Kind>"},
                {"shop::Kind k; array<shop::Kind> ks = [shop::Kind::b]; map<string, shop::Kind> m; m[\"x\"] = k; shop::Kind same(shop::Kind v) { return v; }\n"
                 "`${k} ${reflect::type_of(k)} ${reflect::type_of(ks[0])} ${reflect::type_of(same(cast<shop::Kind>(6)))} ${reflect::type_of(m[\"x\"])}`", "a shop::Kind shop::Kind shop::Kind shop::Kind"},
                {"var out = \"\"; try { cast<shop::Kind>(9); } catch (e) { out = e; } out", "Cannot cast 9 to 'shop::Kind': not one of its values"},
                {"string s = \"\"; for (auto [name, n] : shop::Kind) { s += name + \"=\" + to_string(n) + \" \"; } s + to_string(shop::count())", "a=a b=b c=c d=d 4"},
                {"var v = shop::Kind::b; shop::Kind k = v; var out = \"\"; try { throw shop::Kind::c; } catch (shop::Kind e) { out = reflect::type_of(e); }\n"
                 "`${reflect::type_of(v)} ${reflect::type_of(k)} ${shop::over(k)} ${shop::over(1)} ${out}`", "shop::Kind shop::Kind kind int shop::Kind"},
                {"shop::Item i; i.bump(); string j = to_json(i); shop::Item back = from_json(j); shop::Kind k = from_json<shop::Kind>(to_json(shop::Kind::d));\n"
                 "shop::Item binary = from_binary(to_binary(i)); array<shop::Kind> ks = from_json<array<shop::Kind>>(\"[0, 6]\");\n"
                 "`${j} ${reflect::type_of(back.kind)} ${back.kind} ${reflect::type_of(back.tags[1])} ${reflect::type_of(k)} ${k} ${reflect::type_of(binary.kind)} ${reflect::type_of(binary.tags[1])} ${reflect::type_of(ks[1])}`",
                 "{\"$type\":\"shop::Item\",\"$val\":{\"kind\":6,\"tags\":[0,6]}} shop::Kind c shop::Kind shop::Kind d shop::Kind shop::Kind shop::Kind"},
                {"var out = \"\"; try { shop::Kind k = from_json(\"7\"); } catch (e) { out = e; } out", "Cannot initialize 'k' (declared shop::Kind) with int"},
                {"`${shop::later} ${reflect::type_of(shop::later)} ${a::b::top()} ${reflect::type_of(a::b::bottom)} ${a::b::Level::high} ${reflect::type_of(a::b::Side::right)}`", "d shop::Kind high a::b::Level high a::b::Side"},
                {"using a::b::Level, shop::Item; Level l = Level::high; array<Level> ls = [l, Level.low]; Item i; `${l} ${reflect::type_of(ls[1])} ${reflect::type_of(i.kind)}`", "high a::b::Level shop::Kind"},
                {"namespace shop { int local() { enum Kind { x = 9, y } return Kind::y + Kind.size(); } int after() { return Kind::c; } } `${shop::local()} ${shop::after()}`", "12 6"},
                // the checker's rules, under the qualified name
                {"shop::Kind[\"a\"] = 5;", "error: cannot assign to 'shop::Kind[...]': 'shop::Kind' is const (declared at 4:26)"},
                {"namespace shop { void wipe() { Kind.clear(); } }", "error: cannot call 'clear' on 'shop::Kind': 'shop::Kind' is const and 'clear' changes it (declared at 4:26)"},
                {"shop::Kind k = 2;", "error: cannot initialize 'k' declared 'shop::Kind' with 'int': cast<shop::Kind>(n) converts an int that is one of its values"},
                {"shop::Kind k = Kind::plain;", "error: cannot initialize 'k' declared 'shop::Kind' with 'Kind': cast<shop::Kind>(n) converts an int that is one of its values"},
                {"Kind k = shop::Kind::a;", "error: cannot initialize 'k' declared 'Kind' with 'shop::Kind': cast<Kind>(n) converts an int that is one of its values"},
                {"namespace shop { void wrong() { Kind k = Kind::a; k = 1; } }", "error: cannot assign 'int' to 'k' declared 'shop::Kind': cast<shop::Kind>(n) converts an int that is one of its values (declared at 24:50)"},
                {"shop::Kind k = shop::Kind::a; k++;", "error: cannot apply '++' to 'shop::Kind'"},
                {"shop::Kind k = shop::Kind::zzz;", "error: no value 'zzz' in enum 'shop::Kind' (declared at 4:26)"},
                {"namespace shop { int wrong() { return Kind.zzz; } }", "error: no value 'zzz' in enum 'shop::Kind' (declared at 4:26)"},
                {"int x = shop::Kind;", "error: cannot initialize 'x' declared 'int' with 'enum shop::Kind': an enum's name is its value table, a map<string,int>; name one of its values (shop::Kind::a)"},
                {"array<shop::Kind> xs = [1];", "error: cannot initialize 'xs' declared 'array<shop::Kind>' with 'array': array element 0: expected 'shop::Kind', got 'int'"},
                {"var p = dynamic_cast<shared_ptr<shop::Kind>>(null);", "error: dynamic_cast<shop::Kind> names a class, and 'shop::Kind' is an enum: cast<shop::Kind>(n) converts an int that is one of its values"},
                {"a::Side s;", "error: unknown type 'a::Side'"},
                {"shop::Kind k = shop::Kinds::a;", "error: no member 'Kinds' in namespace 'shop'"},
            }, [&](const auto& c) {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                const std::string got = outcome(*eng, declaring + c.first);
                const size_t error = got.find("error: ");
                check_eq(c.second, error == std::string::npos ? got : got.substr(error, got.find('\n', error) - error), c.first);
            });
            // a later run names what an earlier one declared: the engine knows the enum, its values are the run's to find
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"shop::Kind k = shop::Kind::b; Kind g = Kind::other; namespace shop { Kind again(Kind v) { return v == Kind::b ? Kind::c : v; } }\n"
                 "`${reflect::type_of(k)} ${reflect::type_of(g)} ${shop::again(k)} ${reflect::type_of(shop::again(k))}`", "shop::Kind Kind c shop::Kind"},
                {"shop::Kind k = 2;", "error: cannot initialize 'k' declared 'shop::Kind' with 'int': cast<shop::Kind>(n) converts an int that is one of its values"},
                {"shop::Kind::zzz", "No value 'zzz' in enum 'shop::Kind'"},
                {"shop::Kind[\"a\"] = 5;", "error: cannot assign to 'shop::Kind[...]': 'shop::Kind' is const"},
            }, [&](const auto& c) {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                eng->execute(declaring);
                const std::string got = outcome(*eng, c.first);
                const size_t error = got.find("error: ");
                check_eq(c.second, error == std::string::npos ? got.substr(0, got.find('\n')) : got.substr(error, got.find('\n', error) - error), c.first);
            });
            // a unit that declares the enum where it names it, in any order
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"namespace shop { enum Kind { a, b } Kind k = Kind::b; } shop::Kind j = shop::k; `${j} ${reflect::type_of(j)}`", "b shop::Kind"},
                {"namespace shop { enum Kind { a, b } class Kind2 {} enum Other { Kind2, Kind = 5 } } `${shop::Other::Kind2} ${shop::Other::Kind}`", "Kind2 Kind"},
                {"namespace shop { Kind first() { return Kind::a; } enum Kind { a = 3, b } } `${shop::first()} ${reflect::type_of(shop::first())}`", "a shop::Kind"},
                {"namespace shop { enum Kind { a, b } } @@ namespace shop { enum Kind { c, d, e } } `${shop::Kind}`", "{\"c\": c, \"d\": d, \"e\": e}"},
                {"namespace shop { enum Kind { a, b = Kind::zzz } }", "parse failed:\n<script>:1:37: error: enum value 'b' names 'zzz', which is not an earlier value of 'shop::Kind'"},
            }, [&](const auto& c) {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                const std::string got = outcome(*eng, c.first);
                check_eq(c.second, got.substr(0, got.find("\n    ")), c.first);
            });
        });

        // The files of a program share a namespace's enum as they share its classes: named bare where the namespace is open,
        // in either import order; the declaration that runs last holds the name and a value another file's enum lacks is the
        // run's to find, as at program scope
        test("a_namespaces_code_finds_bare_the_enum_another_file_declares", [&]() {
            const std::string naming = R"(
                namespace shop {
                    Kind pick(int n) { return n > 0 ? Kind::b : cast<Kind>(n); }
                    array<Kind> both() { return [Kind::a, Kind.b]; }
                    class Tagged { Kind kind = Kind::b; map<string, Kind> named = {"x": Kind::a}; }
                    int table() { return Kind.size(); }
                }
                string report() {
                    shop::Tagged t = from_json(to_json(shop::Tagged()));
                    return `${shop::pick(1)} ${reflect::type_of(shop::pick(0))} ${reflect::type_of(shop::both()[1])} ${reflect::type_of(t.kind)} ${reflect::type_of(t.named["x"])} ${shop::table()}`;
                }
            )";
            const std::string expected = "b shop::Kind shop::Kind shop::Kind shop::Kind 2";
            program_files files("enums");
            files.write("declaring.jai", "enum Kind { global = 9 } namespace shop { enum Kind { a, b } }");
            files.write("naming.jai", naming);
            files.write("naming_imports.jai", "import \"declaring.jai\";\n" + naming);
            files.write("naming_using.jai", "using shop::Kind;\nKind outside() { Kind k = Kind::b; return k; }");
            files.write("naming_value.jai", "namespace shop { Kind wrong() { return Kind::zzz; } }");
            files.write("naming_slot.jai", "namespace shop { Kind slot() { Kind k = 1; return k; } }");
            files.write("declaring_again.jai", "namespace shop { enum Kind { c, d, e } }");
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"include \"declaring.jai\"; include \"naming.jai\"; report()", expected},
                {"import \"declaring.jai\"; import \"naming.jai\"; report()", expected},
                {"import \"naming.jai\"; import \"declaring.jai\"; report()", expected},
                {"import \"naming_imports.jai\"; report()", expected},
                {"import \"naming_using.jai\"; import \"declaring.jai\"; `${outside()} ${reflect::type_of(outside())} ${Kind::global}`", "b shop::Kind global"},
                {"import \"declaring.jai\"; import \"declaring_again.jai\"; `${shop::Kind}`", "{\"c\": c, \"d\": d, \"e\": e}"},
                {"import \"declaring_again.jai\"; import \"declaring.jai\"; `${shop::Kind}`", "{\"a\": a, \"b\": b}"},
                {"import \"naming_value.jai\"; import \"declaring.jai\"; shop::wrong()", "No value 'zzz' in enum 'shop::Kind'"},
                {"import \"naming_slot.jai\"; import \"declaring.jai\"; shop::slot()",
                 "error: cannot initialize 'k' declared 'shop::Kind' with 'int': cast<shop::Kind>(n) converts an int that is one of its values"},
            }, [&](const auto& c) {
                for (const char* pass : {"", " (the load that writes the caches)", " (the load that reads them)"}) {
                    auto eng = files.engine(*pass != 0);
                    const std::string got = outcome(*eng, c.first);
                    const size_t error = got.find("error: ");
                    check_eq(c.second, error == std::string::npos ? got.substr(0, got.find('\n')) : got.substr(error, got.find('\n', error) - error), c.first + pass);
                }
            });
        });

        // A namespace's generics meet its other members under their bare names as under shop::name: a generic function is
        // found and its type arguments deduced from a member's declared result, an instance's body is checked as hand-written
        // code is, a plain function of a generic's name keeps the calls it takes, and an enum is a type argument
        test("a_namespaces_generics_meet_its_bare_names_as_its_qualified_ones", [&]() {
            const std::string twice = "T twice<T>(T x) { return x + x; } ";
            const std::string tax = "int tax(int p) { return p + 1; } ";
            const std::string pick = "T pick<T>(T x) { return x; } int pick(int x) { return x + 100; } ";
            program_files files("generics");
            files.write("tax.jai", "namespace shop { " + tax + "}");
            files.write("twice.jai", "namespace shop { " + twice + "}");
            files.write("bump.jai", "namespace shop { T bump<T>(T x) { tax(x); return x; } }");
            files.write("kind.jai", "namespace shop { enum Kind { a, b } }");
            // {program, its value or what the load says, the note under an instance's error}: @ is "" and then "shop::"
            check_each(std::vector<std::tuple<std::string, std::string, std::string>>{
                {"namespace shop { " + twice + "int go() { return @twice(4) + @twice<int>(1); } } shop::go()", "10", ""},
                {"namespace shop { " + twice + tax + "int go() { return @twice(@tax(1)); } } shop::go()", "4", ""},
                {"namespace shop { " + twice + "int go() { return @twice(@tax(1)); } " + tax + "} shop::go()", "4", ""},
                {"import \"tax.jai\"; namespace shop { " + twice + "int go() { return @twice(@tax(1)); } } shop::go()", "4", ""},
                {"namespace shop { " + twice + "int go() { return shop::twice(shop::tax(1)); } } import \"tax.jai\"; shop::go()", "4", ""},
                {"namespace shop { " + twice + "int go() { return twice(tax(1)); } } import \"tax.jai\"; shop::go()", later_member("shop", "tax"), ""},
                {"import \"twice.jai\"; namespace shop { " + tax + "int go() { return @twice(@tax(1)); } } shop::go()", "4", ""},
                {"namespace shop { " + twice + "auto loose(p) { return p; } int go() { return @twice(@loose(1)); } } shop::go()",
                 "cannot deduce T for 'twice': argument 1's type is not known at load; write twice<T>(...)", ""},
                {"namespace shop { " + tax + "int base = 10; T bump<T>(T x) { @base = @base + @tax(1); return x; } int go() { return @bump(4) + @base; } } shop::go()", "16", ""},
                {"namespace shop { " + tax + "T bump<T>(T x) { @tax(x, 2); return x; } int go() { return @bump(4); } } shop::go()",
                 "'shop::tax' expects 1 argument(s), got 2", "in shop::bump<int>, instantiated at"},
                {"namespace shop { " + tax + "T bump<T>(T x) { @tax(x); return x; } int go() { return @bump(4); } string bad() { return @bump(\"s\"); } } shop::go()",
                 "argument 1 of 'shop::tax': cannot pass 'string' to 'p' declared 'int'", "in shop::bump<string>, instantiated at"},
                {"import \"bump.jai\"; namespace shop { " + tax + "int go() { return @bump(4); } } shop::go()", "4", ""},
                {"import \"bump.jai\"; import \"tax.jai\"; namespace shop { string go() { return @bump(\"s\"); } } shop::go()",
                 "argument 1 of 'shop::tax': cannot pass 'string' to 'p' declared 'int'", "in shop::bump<string>, instantiated at"},
                {"int tax(int p, int q) { return p + q; } T both<T>(T x) { return tax(x, x); } namespace shop { " + tax + "} both(4)", "8", ""},
                {"namespace shop { " + pick + "string go() { return to_string(@pick(1)) + @pick(\"s\") + @pick<string>(\"t\"); } } shop::go()", "101st", ""},
                {"namespace shop { string go() { return to_string(@pick(1)) + @pick(\"s\") + @pick<string>(\"t\"); } " + pick + "} shop::go()", "101st", ""},
                {"namespace shop { " + pick + "string go() { string s = @pick(1); return s; } } shop::go()", "cannot initialize 's' declared 'string' with 'int'", ""},
                {"namespace shop { enum Kind { a, b } class Stack<T> { array<T> items; } Kind kind<T>(T v) { return Kind::b; } "
                 "int go() { Stack<Kind> s; s.items.push(@kind(1)); return s.items.size(); } } "
                 "shop::Stack<shop::Kind> s; s.items.push(shop::kind(\"x\")); `${reflect::type_of(s)} ${s.items[0] == shop::Kind::b} ${reflect::type_of(s.items[0])} ${shop::go()}`",
                 "shop::Stack<shop::Kind> true shop::Kind 1", ""},
                {"import \"kind.jai\"; namespace shop { class Stack<T> { array<T> items; } Kind kind<T>(T v) { return Kind::b; } "
                 "string go() { Stack<Kind> s; s.items.push(@kind(1)); return reflect::type_of(s) + reflect::type_of(s.items[0]); } } shop::go()", "shop::Stack<shop::Kind>shop::Kind", ""},
            }, [&](const auto& c) {
                for (const std::string prefix : std::vector<std::string>{"", "shop::"}) {
                    std::string program = std::get<0>(c);
                    for (size_t at = program.find('@'); at != std::string::npos; at = program.find('@', at)) { program.replace(at, 1, prefix); }
                    const std::string got = outcome(*files.engine(), program);
                    const std::string& expected = std::get<1>(c);
                    check_true(got == expected || (got.size() > 30 && got.find(expected) != std::string::npos && got.find(std::get<2>(c)) != std::string::npos), program + "\n" + got);
                }
            });
        });

        // C++ [namespace.qual]: the first segment of a qualified name is looked up as a bare name is, so namespace code names a
        // nested namespace from where it stands, innermost first, whichever file opens it
        test("namespace_code_names_a_nested_namespace_relatively", [&]() {
            const std::string declaring = R"(
                namespace outer {
                    namespace inner {
                        class Item { int v = 2; static int made() { return 7; } }
                        enum Kind { a, b }
                        int base = 10;
                        const int LIMIT = 3;
                        int k() { return 4; }
                        namespace deep { int k() { return 5; } class Far { int v = 6; } }
                    }
                }
            )";
            const std::string naming = R"(
                namespace outer {
                    int call() { return inner::k() + inner::deep::k(); }
                    int read() { return inner::base + inner::LIMIT; }
                    void store() { inner::base = 20; }
                    int typed() { inner::Item i; inner::deep::Far f; array<inner::Item> all = [inner::Item()]; return i.v + f.v + all.size() + inner::Item::made(); }
                    inner::Kind kind(inner::Kind given) { inner::Kind k = inner::Kind::b; return given == k ? k : inner::Kind::a; }
                    auto later() { return [](int x) { return inner::k() + x; }; }
                    class User { int field = inner::k(); int method() { return inner::deep::k() + field; } }
                    namespace inner { int up() { return deep::k() + k(); } }
                    namespace other { int across() { return inner::k() * 2; } }
                }
                namespace outer::inner::deep { int sibling() { return deep::k(); } }
                string report() {
                    outer::store();
                    return `${outer::call()} ${outer::read()} ${outer::typed()} ${outer::kind(outer::inner::Kind::b) == outer::inner::Kind::b} ${outer::later()(1)} ` +
                           `${outer::User().method()} ${outer::inner::up()} ${outer::other::across()} ${outer::inner::deep::sibling()} ${outer::inner::k()}`;
                }
            )";
            const std::string expected = "9 23 16 true 5 9 9 8 5 4";
            const std::string hidden = "namespace inner { int k() { return 1; } int only() { return 2; } } namespace outer { namespace inner { int k() { return 40; } } ";
            program_files files("relative");
            files.write("declaring.jai", declaring);
            files.write("naming.jai", naming);
            files.write("nested_later.jai", "namespace outer { namespace inner { int late() { return 8; } } }");
            files.write("using_relative.jai", "namespace outer { namespace inner { int k() { return 4; } } using inner::k; int use() { return k(); } }");
            check_each(std::vector<std::pair<std::string, std::string>>{
                {declaring + naming + "report()", expected},
                {"import \"declaring.jai\"; import \"naming.jai\"; report()", expected},
                {"import \"naming.jai\"; import \"declaring.jai\"; report()", later_member("outer::inner", "k")},
                {"import \"nested_later.jai\"; namespace outer { int use() { return inner::late(); } } outer::use()", "8"},
                {"namespace outer { int use() { return inner::late(); } } import \"nested_later.jai\"; outer::use()", "8"},
                {"import \"using_relative.jai\"; outer::use()", "4"},
                // the innermost namespace of the name wins, and the search stops there; ::inner reaches the program's
                {hidden + "int use() { return inner::k() + ::inner::k(); } } outer::use()", "41"},
                {hidden + "int use() { return outer::inner::k(); } } outer::use()", "40"},
                {hidden + "int use() { return inner::only(); } } outer::use()", "no member 'only' in namespace 'outer::inner'"},
                {"namespace inner { int k() { return 1; } } namespace outer { int use() { return inner::k(); } } outer::use()", "1"},
                {"namespace outer { int use() { return nowhere::k(); } } outer::use()", "use of undeclared identifier 'nowhere'"},
                {"namespace game { namespace ai { int level() { return depth; } } extern ai::depth; } 1", "1"},
            }, [&](const auto& c) {
                auto eng = files.engine();
                const std::string got = outcome(*eng, c.first);
                check_true(got == c.second || (c.second.size() > 8 && got.find(c.second) != std::string::npos), c.first + "\n" + got);
            });
            auto earlier_run = files.engine();
            earlier_run->execute(declaring);
            check_eq(std::string("9"), outcome(*earlier_run, "namespace outer { int again() { return inner::k() + inner::deep::k(); } } outer::again()"), "a namespace an earlier run opened");
        });

        // A namespace's object is as typed through its qualified name as a program-scope object is through its own
        test("a_member_taken_through_a_qualified_namespace_variable_is_checked", [&]() {
            struct database { int rows = 2; };
            const std::string declaring = R"(
                class Part { int v = 2; }
                class Store { int n = 1; array<int> items = [1]; Part part; static int count = 5; int get(int k) { return n + k; } Part make() { return Part(); } static int made(int k) { return k; } }
                class Sub : Store { int get(int k) override { return 100; } int only = 5; }
                class List<T> { array<T> xs; int size() { return xs.size(); } void add(T v) { xs.push(v); } T first() { return xs[0]; } }
                T twice<T>(T v) { return v + v; }
                namespace mv {
                    Store db;
                    shared_ptr<Store> held = make_shared<Store>();
                    array<Store> list = [Store()];
                    map<string, Store> table = {"a": Store()};
                    array<int> numbers = [1, 2];
                    string title = "x";
                    auto inferred = Store();
                    var loose = Store();
                    Database host;
                    List<int> ints;
                    class Item { int n = 1; Item() {} Item(int k) { n = k; } static int made() { return 7; } static int count = 3; }
                    class Box<T> { T v; T get() { return v; } }
                    List<int> fresh() { List<int> l; l.add(4); return l; }
                    namespace in { Store deep; }
                }
            )";
            program_files files("receivers");
            files.write("declaring.jai", declaring);
            const auto engine = [&]() {
                auto result = files.engine();
                dynamic_binder<database>(*result, "Database").constructor<>().method("rows", [](database& self) { return self.rows; }).method("add", [](database& self, int a_count) { self.rows += a_count; }).build();
                return result;
            };
            const std::vector<std::pair<std::string, std::string>> refused{
                {"mv::db.nope();", "no member 'nope' in class 'Store'"},
                {"mv::db.nope = 1;", "no member 'nope' in class 'Store'"},
                {"string s = mv::db.get(1);", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::db.get(\"x\", 2);", "'get' expects 1 argument(s), got 2"},
                {"mv::db.get(\"x\");", "argument 1 of 'get': cannot pass 'string' to 'k' declared 'int'"},
                {"mv::db.n = \"x\";", "cannot assign 'string' to field 'n' declared 'int'"},
                {"mv::db.items.nope();", "no member 'nope' on 'array<int>'"},
                {"string s = mv::db.items.size();", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::db.part.nope;", "no member 'nope' in class 'Part'"},
                {"mv::db.make().nope();", "no member 'nope' in class 'Part'"},
                {"mv::held.nope();", "no member 'nope' in class 'Store'"},
                {"string s = mv::held.get(1);", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::list[0].nope;", "no member 'nope' in class 'Store'"},
                {"mv::table[\"a\"].nope();", "no member 'nope' in class 'Store'"},
                {"mv::numbers.nope();", "no member 'nope' on 'array<int>'"},
                {"mv::numbers.push(\"x\");", "cannot push into 'array<int>'"},
                {"string s = mv::numbers.size();", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::title.nope();", "no member 'nope' on 'string'"},
                {"mv::in::deep.nope();", "no member 'nope' in class 'Store'"},
                {"mv::db = 3;", "cannot assign 'int' to 'mv::db' declared 'Store'"},
                {"mv::host.nope();", "no member 'nope' in class 'Database'"},
                {"mv::ints.nope();", "no member 'nope' in class 'List<int>'"},
                {"mv::ints.add(\"x\");", "argument 1 of 'add': cannot pass 'string' to 'v' declared 'int'"},
                {"string s = mv::fresh().size();", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::Item().nope();", "no member 'nope' in class 'mv::Item'"},
                {"mv::Item(1, 2);", "mv::Item"},
                {"string s = mv::Item().n;", "cannot initialize 's' declared 'string' with 'int'"},
                {"string s = mv::Box<int>().get();", "cannot initialize 's' declared 'string' with 'int'"},
                {"string s = mv::Item::made();", "cannot initialize 's' declared 'string' with 'int'"},
                {"mv::Item::nope();", "no static member 'nope' in class 'mv::Item'"},
                {"string s = mv::Item::count;", "cannot initialize 's' declared 'string' with 'int'"},
            };
            const std::string import_first = "import \"declaring.jai\"; ";
            auto same_file = engine();
            auto other_file = engine();
            check_each(refused, [&](const auto& c) {
                const std::string in_function = "void f() { " + c.first + " } 1";
                const check_report here = same_file->check(declaring + in_function);
                check_true(here.has_errors() && here.format().find(c.second) != std::string::npos, "the same file: " + here.format());
                other_file->check(import_first + in_function);
                const check_report there = other_file->check(import_first + in_function);
                check_true(there.has_errors() && there.format().find(c.second) != std::string::npos, "another file: " + there.format());
            });
            const std::string inferred = outcome(*engine(), declaring + "void f() { mv::inferred.nope(); } 1");   // auto: typed below its declaration, as at program scope
            check_true(inferred.find("no member 'nope' in class 'Store'") != std::string::npos, inferred);
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"mv::db = Sub(); `${mv::db.get(1)} ${mv::db.n} ${cast<Sub&>(mv::db).only}`", "100 1 5"},   // the slot holds the subclass: the run dispatches on it
                {"Store& r = mv::db; r.n = 9; mv::db.items.push(2); `${mv::db.n} ${mv::db.items.size()}`", "9 2"},
                {"`${mv::held.get(1)} ${mv::list[0].n} ${mv::table[\"a\"].get(2)} ${mv::in::deep.n} ${mv::inferred.n} ${mv::numbers.size()} ${mv::title.size()}`", "2 1 3 1 1 2 1"},
                {"mv::loose.anything_at_all = 1; 1", "Cannot"},   // a var slot stays the run's to judge
                {"mv::host.add(3); mv::host.rows()", "5"},
                {"mv::ints.add(3); `${twice(mv::ints.size())} ${twice(mv::ints.first())} ${twice(mv::fresh().size())} ${twice(mv::db.get(1))}`", "2 6 2 4"},
                {"`${twice(mv::Item().n)} ${twice(mv::Item(4).n)} ${mv::Item::made()} ${mv::Item::count} ${twice(mv::Box<int>().get())}`", "2 8 7 3 0"},
            }, [&](const auto& c) {
                const std::string got = outcome(*engine(), declaring + c.first);
                check_true(got == c.second || (c.second == "Cannot" && got.find("static check failed") == std::string::npos), c.first + "\n" + got);
            });
        });

        test("a_qualified_host_registration_is_a_namespace_member", [&]() {
            // add_global("game::tick") and add_function("game::spawn") register into namespace game, as the library's
            // namespaces do: game::tick reads them, the namespace's code reads them bare, and script cannot assign them
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            int64_t host_tick = 41;
            eng->add_global_ref("game::tick", host_tick);
            eng->add_global("game::title", std::string("demo"));
            eng->add_function("game::spawn", [](int64_t n) -> int64_t { return n * 2; });
            eng->add_function("game::spawn", [](int64_t n, int64_t m) -> int64_t { return n * m; });
            host_tick = 42;
            check_true(eng->has_variable("game::tick") && eng->has_function("game::spawn"), "the host API still names the qualified global");
            auto result = eng->execute(R"(
                extern game::tick;
                namespace game {
                    int next() { return tick + spawn(1) + spawn(2, 3); }
                    class Clock { int read() { return tick + 1; } }
                }
                var out = `${game::tick} ${game::title} ${game::spawn(5)} ${game::next()} ${game::Clock().read()}`;
                try { game::tick = 1; } catch (e) { out = out + " | " + e; }
                out
            )");
            check_eq(std::string("42 demo 10 50 43 | Cannot assign to 'tick': it is read-only"), result.as<std::string>());
            bool refused = false;
            try { eng->execute("print(game::tock);"); } catch (const static_check_error& err) { refused = std::string(err.what()).find("no member 'tock' in namespace 'game'") != std::string::npos; }
            check_true(refused, "a member the host did not register");
            auto bare = eng->check("namespace game { void poke() { tick = 9; } }");
            check_true(bare.error_count() == 1 && bare.format().find("cannot assign to const 'tick'") != std::string::npos, "a bare store at load: " + bare.format());
            auto lenient = eng->execute("[[warn_mode]]; namespace game { void poke() { tick = 9; } } var o = \"\"; try { game::poke(); } catch (e) { o = e; } o");
            check_eq(std::string("Cannot assign to 'tick': it is read-only"), lenient.as<std::string>());
            check_eq((int64_t)42, host_tick);
        });

        test("namespace_variable_shared_by_every_unit", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            eng->execute("namespace ns { var x = 1; function get() { return x; } }");
            eng->execute("var x = 100; ns::x = 2;");
            auto result = eng->execute("to_string(x) + \" \" + to_string(ns::x) + \" \" + to_string(ns::get())");
            check_eq(std::string("100 2 2"), result.as<std::string>());
            // a unit that declares the global again versions the global's cell, never the namespace's own
            auto again = eng->execute("var x = 300; to_string(x) + \" \" + to_string(ns::x) + \" \" + to_string(ns::get())");
            check_eq(std::string("300 2 2"), again.as<std::string>());
        });

        test("a_namespace_functions_frame_holds_its_locals_and_its_temporaries_apart", [&]() {
            // the vm places a body's temporaries above its declared locals: a namespace function's frame is its declaration's
            // size, so a loop bound read from a parameter stays the parameter
            for (bool proofs : {true, false}) {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                eng->type_proofs(proofs);
                auto result = eng->execute(R"(
                    namespace qq {
                        int loop(array<string> pattern) {
                            int n = 0;
                            for (int i = 0; i < pattern.size(); i++) { n += 1; }
                            return n;
                        }
                        string joined(array<string> parts, string sep) {
                            string out = "";
                            for (int i = 0; i < parts.size(); i++) { out += (i > 0 ? sep : "") + parts[i] + to_string(i * 2 + parts.size()); }
                            return out;
                        }
                    }
                    to_string(qq::loop(["a"])) + " " + to_string(qq::loop(["a", "b", "c"])) + " " + qq::joined(["x", "y"], "-")
                )");
                check_eq(std::string("1 3 x2-y4"), result.to_string(), proofs ? "proofs on" : "proofs off");
            }
        });

        test("namespace_variable_binds_a_reference_by_its_qualified_name", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            auto result = eng->execute(R"(
                namespace ns { var x = 1; }
                function take(var& a) { a = 77; }
                var out = "";
                try { var& r = ns::x; r = 5; out = "bound:" + to_string(ns::x); } catch (e) { out = e; }
                var out2 = "";
                try { take(ns::x); out2 = "passed"; } catch (e) { out2 = e; }
                out + "|" + out2 + "|" + to_string(ns::x)
            )");
            const std::string text = result.as<std::string>();
            check_eq(std::string("bound:5|passed|77"), text);
        });

        // A namespace's name holds what a program-scope declaration of the same declarations holds: one declaration's function,
        // the overload set of several, a coroutine's mint, each over its unit's view of the namespace
        test("a_namespace_function_is_the_value_a_program_declaration_is", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                namespace ns { int one(int a) { return a + 1; } int two(int a) { return 1; } int two(string s) { return 2; } coroutine int gen(int n) { yield n; } }
            )");
            const auto& ns = detail::engine_access::script_namespaces(*eng)[detail::engine_access::symbolize(*eng, "ns")];
            auto cell = [&](const char* name) { return ns->scope->get_own_value_ptr(detail::engine_access::symbolize(*eng, name)); };
            auto thunk_of = [&](const char* name) -> const script_callable_thunk* {
                const script_value* v = cell(name);
                return v && v->is_function() ? v->as_function().target<script_callable_thunk>() : nullptr;
            };
            const auto* one = thunk_of("one");
            check_true(one && one->payload.kind == script_callable::kind_type::function && one->payload.fn, "one declaration: its function");
            check_true(one && one->payload.fn->closure_env && one->payload.fn->closure_env->viewed_scope() == ns->scope.get(), "over its unit's view of the namespace");
            const auto* two = thunk_of("two");
            check_true(two && two->payload.kind == script_callable::kind_type::overload_set && two->payload.overloads() &&
                       two->payload.overloads()->members.size() == 2, "two declarations: their overload set");
            const script_value* gen = cell("gen");
            check_true(gen && gen->is_function() && gen->as_function().target<coroutine_mint>(), "a coroutine: its mint");
        });

        // ns::f, using ns::f, a::b::f, ::f and a bare f in the namespace's code each run the function their name holds
        test("every_spelling_of_a_namespace_call_runs_its_function", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                namespace ns { int f(int k) { return k + 1; } int inner(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; } }
                namespace a::b { int f(int k) { return k * 2; } int g(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; } }
                int f(int k) { return k + 100; }
                int outer(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += ns::f(i) + a::b::f(i) + ::f(i) + f(i); } return s; }
                `${outer(10)} ${ns::inner(10)} ${a::b::g(10)}`
            )", "2235 55 90"},
                {R"(
                namespace ns { int f(int k) { return k + 1; } }
                using ns::f;
                int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; }
                to_string(run(10))
            )", "55"},
                {R"(
                namespace ns {
                    int f(int a) { return 1; }
                    int f(string s) { return 2; }
                    int f(float x) { return 3; }
                    int f(int a, int b) { return 4; }
                    coroutine int gen(int n) { yield n; yield n * 2; }
                    coroutine int gen(string s) { yield 7; }
                    int gen(int a, int b) { return a + b; }
                    void bump(int& x, int by) { x += by; }
                    void push(array<int>& xs, int v) { xs.push(v); }
                    int dflt(int a, int b = 10) { return a + b; }
                }
                int total = 0;
                for (int i = 0; i < 3; ++i) { total += ns::f(i) + ns::f("s") + ns::f(1.5) + ns::f(i, i); }
                int sum = 0;
                for (var v : ns::gen(5)) { sum += v; }
                int sum2 = 0;
                for (var v : ns::gen("q")) { sum2 += v; }
                int x = 1;
                for (int i = 0; i < 4; ++i) { ns::bump(x, i); }
                array<int> xs = [1];
                ns::push(xs, 9);
                array<int> e = [10, 20];
                ns::bump(e[1], 5);
                `${total} ${sum} ${sum2} ${ns::gen(2, 3)} ${x} ${xs.size()} ${e[1]} ${ns::dflt(1)} ${ns::dflt(1, 2)}`
            )", "30 15 7 5 7 2 25 11 3"},
            });
        });

        // A namespace function's frame reads its namespace's names wherever it is entered (global code, its own recursion, a sibling, a
        // nested namespace, a loop's block), and a program function it calls reads the program's
        test("a_namespace_functions_frames_read_their_namespace_wherever_they_are_entered", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                int g = 1;
                int read_g(int x) { int s = 0; for (int i = 0; i < x; ++i) { s += g; } return s; }
                int h(int x) { return x + g; }
                namespace ns {
                    int g = 100;
                    int fib(int n) { if (n < 2) { return n + g - 100; } return fib(n - 1) + fib(n - 2); }
                    int leaf(int a, int b) { return a * b + 1; }
                    int both(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += ::g + g + read_g(2) + h(i) + leaf(i, 3); } return t; }
                    namespace inner { int deep(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += g + fib(5) + leaf(i, i); } return t; } }
                }
                int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += ns::leaf(i, 2) + ns::fib(6) + ns::inner::deep(2); } return s; }
                `${ns::fib(15)} ${ns::both(10)} ${run(20)} ${ns::inner::deep(30)}`
            )", "610 1230 4820 11735"},
            });
        });

        // A sibling's call inlined where its caller stands in the namespace's environment answers as the call would: before and after an
        // override of the callee, from a lambda of the caller's (another environment), and for a callee that reads a namespace variable
        test("a_namespace_siblings_inlined_call_answers_as_the_call", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            eng->execute(R"(
                namespace ns {
                    int base = 5;
                    int leaf(int k) { return k * 3 + 1; }
                    int reads(int k) { return k + base; }
                    int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += leaf(i) + reads(i); } return s; }
                    int through(int n) { function g = [](int i) -> int { return leaf(i); }; int s = 0; for (int i = 0; i < n; ++i) { s += g(i); } return s; }
                }
            )");
            check_eq(std::string("240 145"), eng->execute("`${ns::run(10)} ${ns::through(10)}`;").as<std::string>(), "the sibling calls");
            eng->execute("namespace ns { int leaf(int k) override { return k; } } ns::base = 100;");
            check_eq(std::string("1090 45"), eng->execute("`${ns::run(10)} ${ns::through(10)}`;").as<std::string>(), "after an override and a store");
        });

        // A call no declaration takes falls to a static method of a class sharing the namespace's name, else the overload miss: one
        // declaration's arity, an overload set's, a coroutine's, through a function value as through the name
        test("a_namespace_call_no_declaration_takes_falls_to_the_class_then_the_miss", [this]() {
            const std::string misses = R"(
                string err(function f) { try { f(); return "ok"; } catch (e) { return e; } }
                string out = "";
                out += err([]() { ns::one(1, 2, 3); }) + "\n";
                out += err([]() { ns::one("x"); }) + "\n";
                out += err([]() { ns::two(1, 2); }) + "\n";
                out += err([]() { ns::two([1]); }) + "\n";
                out += err([]() { ns::tie(1, 1); }) + "\n";
                out += err([]() { ns::gen(1, 2); }) + "\n";
                out += err([]() { ns::mix(1, 2); }) + "\n";
                out += err([]() { ns::inner(); }) + "\n";
                out += err([]() { ns::nope(1); }) + "\n";
                function h = ns::one;
                out += err([]() { h(1, 2, 3); }) + "\n";
            )";
            const std::string declarations = R"(
                [[warn_mode]];
                namespace ns {
                    int one(int a) { return a + 1; }
                    int two(int a) { return 1; }
                    int two(string s) { return 2; }
                    int tie(int a, float b) { return 1; }
                    int tie(float a, int b) { return 2; }
                    coroutine int gen(int n) { yield n; yield n + 1; }
                    coroutine int mix(int n) { yield n; }
                    int mix(string s) { return 7; }
                    int inner() { return one(1, 2); }
                }
            )";
            check_stdlib_results<std::string>({
                {declarations + misses + "out", "No overload of 'one' takes (int, int, int)\n"
                                                "Cannot pass string to parameter 'a' of 'one' (declared int)\n"
                                                "No overload of 'two' takes (int, int)\n"
                                                "No overload of 'two' takes (array)\n"
                                                "Ambiguous call to 'tie' with (int, int): 'tie(int, float)' and 'tie(float, int)' match equally\n"
                                                "No overload of 'gen' takes (int, int)\n"
                                                "No overload of 'mix' takes (int, int)\n"
                                                "No overload of 'one' takes (int, int)\n"
                                                "Undefined variable 'ns::nope'\n"
                                                "No overload of 'one' takes (int, int, int)\n"},
                {declarations + R"(
                class ns {
                    static int one(int a, int b) { return a * b; }
                    static int one(int a, int b, int c) { return a + b + c; }
                    static int two(int a, int b) { return a - b; }
                    static int gen(int a, int b) { return 99; }
                    static void bump(int& x, int by) { x += by; }
                }
                namespace ns { int bump(int a) { return -1; } }
                int v = 1;
                ns::bump(v, 5);
                )" + misses + "out + `${ns::one(3, 4)} ${ns::two(9, 2)} ${ns::gen(1, 2)} ${ns::inner()} ${v}`",
                 "ok\n"
                 "Cannot pass string to parameter 'a' of 'one' (declared int)\n"
                 "ok\n"
                 "'two' expects 2 arguments, got 1\n"
                 "Ambiguous call to 'tie' with (int, int): 'tie(int, float)' and 'tie(float, int)' match equally\n"
                 "ok\n"
                 "No overload of 'mix' takes (int, int)\n"
                 "ok\n"
                 "class ns has no static member 'nope'\n"
                 "ok\n"
                 "12 7 99 2 6"},
            });
        });

        // A script static method called with fewer arguments than it declares raises its arity text (the in-loop entry binds none)
        test("a_static_method_called_short_raises_its_arity", [this]() {
            check_stdlib_results<std::string>({
                {R"(
                [[warn_mode]];
                class C { static int three(int a, int b, int c) { return a + b + c; } }
                string out = "";
                try { C::three(1, 2); } catch (e) { out = e; }
                out
            )", "'three' expects 3 arguments, got 2"},
            });
        });

        // A later unit's overload, an override and a reload of one overload reach a call site that already ran the name
        test("a_namespace_functions_later_declarations_reach_its_running_call_sites", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            eng->execute("namespace ns { int f(int a) { return a + 1; } } int run(var v) { int s = 0; for (int i = 0; i < 3; ++i) { s += ns::f(v); } return s; }");
            check_eq(int64_t(6), eng->execute("run(1);").as_int(), "one declaration");
            eng->execute("namespace ns { int f(string s) { return 100; } }");
            check_eq(std::string("6 300"), eng->execute("`${run(1)} ${run(\"x\")}`;").as<std::string>(), "a later unit's overload joins it");
            eng->execute("namespace ns { int f(int a) override { return a * 10; } }");
            check_eq(std::string("60 300"), eng->execute("`${run(2)} ${run(\"x\")}`;").as<std::string>(), "an override replaces its overload");

            const auto dir = jai::foundry::test_temp_directory();
            const auto module = dir / "ns_overload_reload_module.jai";
            { std::ofstream(module) << "namespace mod { int f(int a) { return 1; } int f(string s) { return 2; } }\n"; }
            auto reloading = make_engine();
            jai::stdlib::register_all(*reloading);
            reloading->add_include_path(dir.string());
            reloading->execute("import \"ns_overload_reload_module.jai\"; function reload() -> bool { return import(\"ns_overload_reload_module.jai\"); } "
                               "int run(var v) { int s = 0; for (int i = 0; i < 3; ++i) { s += mod::f(v); } return s; }");
            check_eq(std::string("3 6"), reloading->execute("`${run(1)} ${run(\"x\")}`;").as<std::string>());
            std::filesystem::last_write_time(module, std::filesystem::last_write_time(module) + std::chrono::seconds(2));
            { std::ofstream(module, std::ios::trunc) << "namespace mod { int f(int a) { return 30; } int f(string s) { return 2; } }\n"; }
            std::filesystem::last_write_time(module, std::filesystem::last_write_time(module) + std::chrono::seconds(4));
            check_true(reloading->execute("reload();").as_bool(), "the touched module re-ran");
            check_eq(std::string("90 6"), reloading->execute("`${run(1)} ${run(\"x\")}`;").as<std::string>(), "the reloaded overload runs");
            std::filesystem::remove(module);
        });

        // A library module registered after a namespace's function already ran is what that function's next call reads by bare name,
        // as the module's own functions do
        test("a_namespace_function_reads_a_library_module_registered_after_its_first_call", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                [[warn_mode]];
                namespace crypto { int same(string a, string b) { try { return constant_time_equals(a, b) ? 1 : 0; } catch (e) { return -1; } } }
                int run() { int s = 0; for (int i = 0; i < 3; ++i) { s += crypto::same("a", "a"); } return s; }
            )");
            check_eq(int64_t(-3), eng->execute("run();").as_int(), "before the module: an undefined name");
            jai::stdlib::register_crypto_functions(*eng);
            check_eq(int64_t(3), eng->execute("run();").as_int(), "after the module: its entry");
        });

        // A namespace function reads the namespace's host entries by bare name as they stand: one registered before its declaration,
        // one registered after, one registered again, an enclosing namespace's; a later unit's declaration of the name is read by the
        // code written after it
        test("a_namespace_function_reads_host_entries_registered_before_and_after_it", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            auto integer = [&](int64_t v) { return script_value(static_cast<script_int>(v), eng.get()); };
            eng->add_global("cfg::scale", integer(3));
            eng->execute("[[warn_mode]]; namespace cfg { int apply(int v) { return v * scale + offset; } } int run() { int s = 0; for (int i = 0; i < 2; ++i) { s += cfg::apply(2); } return s; }");
            eng->add_global("cfg::offset", integer(4));
            check_eq(int64_t(20), eng->execute("run();").as_int(), "an entry registered after the declaration");
            eng->add_global("cfg::scale", integer(5));
            check_eq(int64_t(28), eng->execute("run();").as_int(), "an entry registered again");
            eng->execute("[[warn_mode]]; namespace outer::inner { int get() { return k + 1; } }");
            eng->add_global("outer::k", integer(7));
            check_eq(int64_t(8), eng->execute("outer::inner::get();").as_int(), "an enclosing namespace's entry registered after");
            eng->add_global("hid::v", integer(1));
            eng->execute("namespace hid { int get() { return v; } }");
            check_eq(int64_t(1), eng->execute("hid::get();").as_int(), "the host's entry");
            eng->execute("namespace hid { int v = 50; }");
            check_eq(int64_t(1), eng->execute("hid::get();").as_int(), "a later unit's declaration leaves it to the code written before");
            eng->execute("namespace hid { int after() { return v; } }");
            check_eq(int64_t(50), eng->execute("hid::after();").as_int(), "the code written after reads the declaration");
        });

        // Namespace code reads a bare name where it is written (C++ lexical lookup, as of its unit): its own unit's members and those
        // of the units loaded before it, never a member a unit loaded later declares, mid-call or after; free functions, methods and
        // lambdas written outside the namespace read the program scope. The census of every shape the dynamic lookup answered
        // differently on the vm and the interpreter
        test("namespace_code_reads_bare_names_where_it_is_written", [&]() {
            program_files files("lexical");
            files.write("nsg.jai", "namespace ns { int g = 7; }");
            files.write("nsh.jai", "namespace ns { int h() { return 70; } }");
            files.write("nsig.jai", "namespace ns { namespace inner { int g = 7; } }");
            files.write("loc7.jai", "int g = 7;");
            files.write("locs.jai", "string g = \"seven\";");
            files.write("newg.jai", "int newg = 9;");
            const std::string later = later_member("ns", "g");
            check_each(std::vector<std::tuple<std::string, std::string, std::string>>{
                {"an import inside the function", R"(int g = 1; namespace ns { function f() -> string { string out = to_string(g); import "nsg.jai"; return out + "," + to_string(g); } } ns::f() + " " + ns::f())", "1,1 1,1"},
                {"an import by a function it calls", R"(int g = 1; function bring() { import "nsg.jai"; } namespace ns { function f() -> string { string out = to_string(g); bring(); return out + "," + to_string(g); } } ns::f() + " " + ns::f())", "1,1 1,1"},
                {"an import between two calls", R"(int g = 1; namespace ns { function f() -> int { return g; } } string a = to_string(ns::f()); import "nsg.jai"; a + " " + to_string(ns::f()))", "1 1"},
                {"its own unit declares the member further down, before the call", R"(int g = 1; namespace ns { function f() -> int { return g; } } namespace ns { int g = 7; } to_string(ns::f()))", "7"},
                {"a free function called from namespace code", R"(int g = 1; function h() -> int { return g; } namespace ns { int g = 7; function f() -> int { return h(); } } to_string(ns::f()) + " " + to_string(h()))", "1 1"},
                {"a free function after its caller's scoped include", R"(int g = 1; string P = "loc7.jai"; function h() -> int { return g; } function f() -> string { include(P); return to_string(g) + "," + to_string(h()); } f())", "7,1"},
                {"a free function's own scoped include", R"(int g = 1; string P = "loc7.jai"; function f() -> string { string a = to_string(g); include(P); return a + "," + to_string(g); } f() + " " + to_string(g))", "1,7 1"},
                {"a free function reads a global declared after it", R"(function f() -> int { return g; } int g = 5; to_string(f()))", "5"},
                {"a free function reads a global its own import declares", R"(function f() -> string { import "newg.jai"; return to_string(newg); } f())", "9"},
                {"a namespace class's method", R"(int g = 1; namespace ns { class C { int m() { return g; } } } ns::C c; string a = to_string(c.m()); import "nsg.jai"; a + " " + to_string(c.m()))", "1 1"},
                {"a program class's method called from namespace code", R"(int g = 1; class C { int m() { return g; } } namespace ns { int g = 7; function f() -> int { C c; return c.m(); } } to_string(ns::f()))", "1"},
                {"a lambda a namespace function made", R"(int g = 1; namespace ns { function mk() { return []() { return g; }; } } var l = ns::mk(); string a = to_string(l()); import "nsg.jai"; a + " " + to_string(l()) + " " + to_string(ns::mk()()))", "1 1 1"},
                {"a capturing lambda, mid-call", R"(int g = 1; namespace ns { function run() -> string { int k = 0; auto l = [&]() { return g + k; }; string a = to_string(l()); import "nsg.jai"; return a + "," + to_string(l()); } } ns::run())", "1,1"},
                {"a suspended coroutine", R"(int g = 1; namespace ns { coroutine int co() { yield g; yield g; } } auto h = ns::co(); string a = to_string(h.next()); import "nsg.jai"; a + " " + to_string(h.next()))", "1 1"},
                {"a function declared in a free function's body", R"(int g = 1; string P = "loc7.jai"; function f() -> string { function inner() -> int { return g; } string a = to_string(inner()); include(P); return a + "," + to_string(inner()); } f())", "1,7"},
                {"a bare call", R"(int h() { return 1; } namespace ns { function f() -> int { return h(); } } string a = to_string(ns::f()); import "nsh.jai"; a + " " + to_string(ns::f()))", "1 1"},
                {"a namespace class's static method", R"(int g = 1; namespace ns { class C { static int s() { return g; } } } string a = to_string(ns::C::s()); import "nsg.jai"; a + " " + to_string(ns::C::s()))", "1 1"},
                {"a hot loop around the import", R"(int g = 0; namespace ns { function f() -> string { string out = ""; for (int i = 0; i < 3; ++i) { out += to_string(g) + ","; if (i == 0) { import "nsg.jai"; } } return out; } } ns::f())", "0,0,0,"},
                {"a free function after an include that retypes the name", R"(int g = 1; string P = "locs.jai"; function h() -> string { return to_string(g); } function f() -> string { include(P); return to_string(g) + "," + h(); } f())", "seven,1"},
                {"a program lambda called from namespace code", R"(int g = 1; var l = []() { return g; }; namespace ns { int g = 7; function f() -> int { return l(); } } to_string(ns::f()))", "1"},
                {"a bare call, mid-call import by a callee", R"(int h() { return 1; } function bring() { import "nsh.jai"; } namespace ns { function f() -> string { string a = to_string(h()); bring(); return a + "," + to_string(h()); } } ns::f() + " " + ns::f())", "1,1 1,1"},
                {"a nested namespace, mid-call", R"(int g = 1; function bring() { import "nsig.jai"; } namespace ns { namespace inner { function f() -> string { string a = to_string(g); bring(); return a + "," + to_string(g); } } } ns::inner::f() + " " + ns::inner::f())", "1,1 1,1"},
                {"an import by a lambda, mid-call", R"(int g = 1; var bring = []() { import "nsg.jai"; }; namespace ns { function f() -> string { string a = to_string(g); bring(); return a + "," + to_string(g); } } ns::f() + " " + ns::f())", "1,1 1,1"},
                {"a namespace class's method, mid-call", R"(int g = 1; function bring() { import "nsg.jai"; } namespace ns { class C { string m() { string a = to_string(g); bring(); return a + "," + to_string(g); } } } ns::C c; c.m() + " " + c.m())", "1,1 1,1"},
                {"a coroutine made after the import", R"(int g = 1; namespace ns { coroutine int co() { yield g; } } auto h1 = ns::co(); string a = to_string(h1.next()); import "nsg.jai"; auto h2 = ns::co(); a + " " + to_string(h2.next()))", "1 1"},
                {"a loop whose callee imports", R"(int g = 0; function bring() { import "nsg.jai"; } namespace ns { function f() -> string { string out = ""; for (int i = 0; i < 3; ++i) { out += to_string(g) + ","; if (i == 0) { bring(); } } return out; } } ns::f() + " " + ns::f())", "0,0,0, 0,0,0,"},
                {"a loop that writes the name across the import", R"(int g = 0; function bring() { import "nsg.jai"; } namespace ns { function f() -> string { for (int i = 0; i < 2; ++i) { g = g + 1; if (i == 0) { bring(); } } return to_string(::g) + "," + to_string(ns::g); } } ns::f())", "2,7"},
                {"a static include is the unit's own text", R"(int g = 1; namespace ns { function f() -> int { return g; } } string a = to_string(ns::f()); include "nsg.jai"; a + " " + to_string(ns::f()))", "1 7"},
            }, [&](const auto& c) {
                check_eq(std::get<2>(c), outcome(*files.engine(), std::get<1>(c)), std::get<0>(c));
            });
            const std::string early = outcome(*files.engine(), R"(int g = 1; namespace ns { function f() -> int { return g; } } string a = to_string(ns::f()); namespace ns { int g = 7; } a)");
            check_true(early.find("Undefined variable 'g'") != std::string::npos && early.find("loaded after") == std::string::npos, "its own unit's member, called before the declaration runs: " + early);
            const std::string imported = outcome(*files.engine(), R"(namespace ns { function f() -> string { import "nsg.jai"; return to_string(g); } } ns::f())");
            check_true(imported.find(later) != std::string::npos, "a member only a later unit declares: " + imported);
            auto eng = files.engine();
            check_eq(std::string("1"), outcome(*eng, "int g = 1; namespace ns { function f() -> int { return g; } } to_string(ns::f())"));
            check_eq(std::string("1"), outcome(*eng, "namespace ns { int g = 7; } to_string(ns::f())"), "a later execute's member");
            check_eq(std::string("7"), outcome(*eng, "namespace ns { int f2() { return g; } } to_string(ns::f2())"), "code written after it reads it");
        });

        // A unit loaded again reads what was loaded since; the members another unit reads stay the live cells, through a new value and a
        // new type its declaring unit's reload gives them
        test("a_reload_rebinds_namespace_codes_bare_names_and_keeps_other_units_views_live", [&]() {
            program_files files("lexical_reload");
            const auto touch = [&](const std::string& a_file, const std::string& a_text) {
                const auto path = files.dir / a_file;
                const auto before = std::filesystem::exists(path) ? std::filesystem::last_write_time(path) : std::filesystem::file_time_type::clock::now();
                files.write(a_file, a_text);
                std::filesystem::last_write_time(path, before + std::chrono::seconds(4));
            };
            touch("uses.jai", "int g = 1; namespace ns { string f() { return to_string(g); } }");
            touch("declares.jai", "namespace ns { int g = 7; }");
            auto eng = files.engine();
            check_eq(std::string("1"), outcome(*eng, "import \"uses.jai\"; import \"declares.jai\"; function reload(string p) -> bool { return import(p); } ns::f()"), "declared by a unit loaded after it");
            touch("uses.jai", "int g = 1; namespace ns { string f() { return to_string(g); } }   ");
            check_eq(std::string("true 7"), outcome(*eng, "`${reload(\"uses.jai\")} ${ns::f()}`"), "the reloaded unit reads it");
            touch("declares.jai", "namespace ns { int g = 80; }");
            check_eq(std::string("true 80"), outcome(*eng, "`${reload(\"declares.jai\")} ${ns::f()}`"), "the declaring unit's reload gives a new value");
            touch("declares.jai", "namespace ns { string g = \"eighty\"; }");
            check_eq(std::string("true eighty"), outcome(*eng, "`${reload(\"declares.jai\")} ${ns::f()}`"), "and a new type");
        });

        // A namespace class's methods and field initializers, and a coroutine suspended in a namespace function, keep the view their
        // unit had: a member a later unit adds under the same name stays out of it
        // A lambda a namespace's top-level declaration makes is namespace code its unit writes: it reads the unit's view, never a member a
        // later unit adds under the name
        test("a_lambda_a_namespace_variable_holds_reads_its_units_view", [&]() {
            program_files files("lexical_lambda");
            files.write("nsg.jai", "namespace ns { int g = 7; }");
            check_eq(std::string("1 1"), outcome(*files.engine(), R"(int g = 1; namespace ns { auto get = []() { return g; }; } string a = to_string(ns::get()); import "nsg.jai"; a + " " + to_string(ns::get()))"));
            check_eq(std::string("1 1"), outcome(*files.engine(), R"(int g = 1; namespace ns { auto get = [=]() { return g; }; } string a = to_string(ns::get()); import "nsg.jai"; a + " " + to_string(ns::get()))"), "a default capture");
            check_eq(std::string("7"), outcome(*files.engine(), R"(int g = 1; namespace ns { auto get = []() { return g; }; } namespace ns { int g = 7; } to_string(ns::get()))"), "its own unit's member");
        });

        test("namespace_classes_and_suspended_coroutines_keep_their_units_view", [&]() {
            program_files files("lexical_view");
            files.write("nsg.jai", "namespace ns { int g = 7; }");
            check_eq(std::string("1 1"), outcome(*files.engine(), R"(int g = 1; namespace ns { class C { int k = g; int m() { return g; } } } import "nsg.jai"; ns::C c; to_string(c.k) + " " + to_string(c.m()))"));
            check_eq(std::string("7 7"), outcome(*files.engine(), R"(int g = 1; namespace ns { class C { int k = g; int m() { return g; } } } namespace ns { int g = 7; } ns::C c; to_string(c.k) + " " + to_string(c.m()))"), "its own unit's member");
            check_eq(std::string("1 1 1"), outcome(*files.engine(), R"(int g = 1; namespace ns { coroutine int co() { yield g; yield g; yield g; } } auto h = ns::co(); string a = to_string(h.next()); import "nsg.jai"; string b = to_string(h.next()); a + " " + b + " " + to_string(h.next()))"));
        });

    }
};

}

FOUNDRY_REGISTER(jai::foundry::tests::namespace_tests)
