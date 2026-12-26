// Regression tests for hot-reload correctness.

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <variant>
#include "../case_table.hpp"

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// C++ base for the script-extends-C++ reload test. Tracks live instances so the test can prove
// the _cpp_object survives a field-changing reload — neither dropped (which would run the
// destructor) nor silently reconstructed.
struct ReloadCppBase {
    int payload = 0;
    static int live_instances;
    ReloadCppBase() { ++live_instances; }
    ReloadCppBase(int v) : payload(v) { ++live_instances; }
    ~ReloadCppBase() { --live_instances; }
    int payload_value() const { return payload; }
};
int ReloadCppBase::live_instances = 0;

class hot_reload_correctness_tests : public suite {
public:
    hot_reload_correctness_tests() : suite("Hot Reload Correctness") {}

    void forge_tests() override {

        // Static fields are runtime state; a reload must preserve them, not reset to the
        // initializer.
        test("static_state_preserved_across_reload", [&]() {
            auto eng = make_engine();
            eng->execute("class Counter { static int count = 0; }");
            eng->execute("Counter::count = 5;");
            check_eq(eng->execute("Counter::count").as<int>(), 5);
            eng->execute("class Counter { static int count = 0; }"); // reload, same shape
            check_eq(eng->execute("Counter::count").as<int>(), 5);   // bug: resets to 0
        });

        // A reload whose added field's initializer fails for a live instance is rejected (docs/site/embedding/07-hot-reload.html
        // "A reload that is rejected"): the execute raises the initializer's error, and the class, its instances, the migration
        // counter and the report rows are as before; the next reload applies
        test("a_rejected_reload_raises_from_execute_and_records_nothing", [&]() {
            auto eng = make_engine();
            eng->hot_reload_reporting(true);
            eng->execute("function boom() -> int { throw \"boom\"; } class W { int a = 1; int m() { return 7; } } W w; w.a = 5;");
            const size_t migrations = detail::engine_access::hot_reload_field_migrations(*eng);
            std::string raised;
            try { eng->execute("class W { int a = 1; int n = a + boom(); int m() { return 8; } }"); } catch (const std::exception& e) { raised = e.what(); }
            check_true(raised.find("boom") != std::string::npos, "the execute raises the initializer's error: " + raised);
            check_eq(eng->execute("w.m()").as<int>(), 7);
            check_eq(eng->execute("W().m()").as<int>(), 7);
            check_eq(eng->execute("w.a").as<int>(), 5);
            check_throws([&]() { (void)eng->execute("w.n"); }, "the instance holds no field of the rejected class");
            check_true(eng->hot_reload_reports().empty(), "a rejected reload reports no row");
            check_eq(detail::engine_access::hot_reload_field_migrations(*eng), migrations);
            std::string refused;
            try { eng->execute("var text = \"str\"; class W { int a = 1; int n = text; int m() { return 8; } }"); } catch (const std::exception& e) { refused = e.what(); }
            check_true(refused.find("Cannot assign string to field 'n' of W (declared int)") != std::string::npos, "a refused value raises the field store's text: " + refused);
            check_eq(eng->execute("w.m()").as<int>(), 7);
            check_true(eng->hot_reload_reports().empty(), "nor does a refused one");
            eng->execute("class W { int a = 1; int n = a + 5; int m() { return 9; } }");
            check_eq(eng->execute("w.n").as<int>(), 10);
            check_eq(eng->execute("w.m()").as<int>(), 9);
            check_true(!eng->hot_reload_reports().empty(), "the reload that applies reports its rows");
        });

        // A static dropped from the new definition must no longer be accessible.
        test("removed_static_inaccessible_after_reload", [&]() {
            auto eng = make_engine();
            eng->execute("class S { static int a = 1; static int b = 2; }");
            eng->execute("class S { static int a = 1; }"); // b removed
            check_throws([&]() { (void)eng->execute("S::b"); }, "removed static must be inaccessible");
        });

        // Reloading a BASE class must not drop the derived instance's own field data.
        test("base_reload_preserves_derived_instance_data", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Base { int bv = 1; }
                class Derived : Base { int dv = 2; }
                auto d = Derived();
                d.bv = 88;
                d.dv = 99;
            )");
            eng->execute("class Base { int bv = 1; int nb = 7; }"); // base gains a field
            check_eq(eng->execute("d.dv").as<int>(), 99); // bug: derived data lost
            check_eq(eng->execute("d.bv").as<int>(), 88); // inherited data preserved
            check_eq(eng->execute("d.nb").as<int>(), 7);  // new inherited field added
        });

        // A field a reload adds starts on each live object as its initializer makes it there, with 'this' bound, as construction does
        // A rejected reload of a base leaves the classes below it as they were: the field it tried to add is no member of them, so a
        // bare name in an inherited method still reads the program's variable, on objects made before and after
        test("a_rejected_base_reload_leaves_the_classes_below_it_without_its_new_field", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                int gn = 7;
                int boom() { throw "boom"; }
                class Base { int b = 2; int probe() { return gn; } }
                class K : Base { int n = 1; }
                class Deep : K { int d = 3; }
                Base plain; K live; Deep deep;
            )");
            std::string refused;
            try {
                eng->execute("class Base { int b = 2; int gn = boom(); int probe() { return gn + 1000; } }");
            } catch (const std::exception& e) {
                refused = e.what();
            }
            check_true(refused.find("boom") != std::string::npos, "the reload is rejected: " + refused);
            check_eq((int64_t)7, eng->execute("plain.probe()").as_int(), "a live Base");
            check_eq((int64_t)7, eng->execute("live.probe()").as_int(), "a live K");
            check_eq((int64_t)7, eng->execute("deep.probe()").as_int(), "a live Deep");
            check_eq((int64_t)7, eng->execute("K fresh; fresh.probe()").as_int(), "a new K");
            check_eq((int64_t)7, eng->execute("Deep fresh_deep; fresh_deep.probe()").as_int(), "a new Deep");
            check_eq((int64_t)6, eng->execute("live.b + live.n + deep.d").as_int(), "the fields they hold");
            eng->execute("class Base { int b = 2; int gn = 500; int probe() { return gn; } }");
            check_eq((int64_t)500, eng->execute("live.probe()").as_int(), "a live K after a reload that stands");
            check_eq((int64_t)500, eng->execute("deep.probe()").as_int(), "a live Deep after it");
            check_eq((int64_t)500, eng->execute("K later; later.probe()").as_int(), "a new K after it");
            check_eq((int64_t)7, eng->execute("gn").as_int(), "the program's variable");
        });

        test("a_reloaded_initializer_that_calls_a_method_runs_on_each_live_object", [&]() {
            for (int variant = 0; variant < 2; ++variant) {
                auto eng = make_engine();
                if (variant == 1) {
                    eng->type_proofs(false);
                }
                eng->execute(R"(
                    class W { int a = 1; int twice() { return a * 2; } }
                    class V : W { int v = 0; }
                    W w; w.a = 5;
                    V v; v.a = 7;
                )");
                eng->execute("class W { int a = 1; int b = twice(); int twice() { return a * 2; } }");
                check_eq((int64_t)10, eng->execute("w.b").as_int(), "the live W");
                check_eq((int64_t)14, eng->execute("v.b").as_int(), "the live V");
                check_eq((int64_t)2, eng->execute("W fresh; fresh.b").as_int(), "a new W");
            }
        });

        // RETYPE MIGRATION RULE: changing a field's declared type on reload keeps the live value as cast<T> converts it (int -> string,
        // float -> int truncating toward zero, int -> float widening), on derived instances too; a value with no such conversion adopts
        // the new initializer, and a same-type initializer change keeps the live value
        test("a_reload_converts_a_retyped_fields_live_value_or_adopts_the_new_default", [this]() {
            struct retype_case { const char* code; const char* before; const char* reload; std::variant<int, double, std::string> expected; };
            const char* const derived = R"(
                class Base { int bv = 0; }
                class Derived : Base { int dv = 0; }
                auto d = Derived();
                d.bv = 42;
                d.dv = 99;
            )";
            const retype_case cases[] = {
                {"b.val", R"( class Box { int val = 0; } auto b = Box(); b.val = 42; )", "class Box { string val = \"\"; }", std::string("42")},
                {"b.f", R"( class Box { float f = 0.0; int i = 0; } auto b = Box(); b.f = 6.9; b.i = 3; )", "class Box { int f = 0; float i = 0.0; }", 6},
                {"b.i", R"( class Box { float f = 0.0; int i = 0; } auto b = Box(); b.f = 6.9; b.i = 3; )", "class Box { int f = 0; float i = 0.0; }", 3.0},
                {"b.s", R"( class Box { string s = ""; } auto b = Box(); b.s = "hello"; )", "class Box { int s = 5; }", 5},
                {"b.n", R"( class Box { float n = 0.0; } auto b = Box(); b.n = -6.5; )", "class Box { int n = 0; }", -6},
                {"b.a", R"( class Box { array<int> a = []; } auto b = Box(); b.a = [1, 2]; )", "class Box { string a = \"\"; }", std::string("[1, 2]")},
                {"b.o", R"( class Item { int k = 1; } class Box { Item o = Item(); } auto b = Box(); )", "class Box { int o = 4; }", 4},
                {"b.val", R"( class Box { int val = 0; } auto b = Box(); b.val = 42; )", "class Box { int val = 7; }", 42},
                {"d.bv", derived, "class Base { string bv = \"\"; }", std::string("42")},
                {"d.dv", derived, "class Base { string bv = \"\"; }", 99},
                // a dropped field that a base declares goes on as the base's, whether or not the class has another field left
                {"d.f.n", "class V { int n = 0; V(int a) { n = a; } } class B { V f = V(4); } class D : B { int f = 7; } auto d = D();", "class D : B { }", 4},
                {"d.f", "class B { int f = 4; } class D : B { string f = \"z\"; } auto d = D();", "class D : B { int m() { return 1; } }", 4},
                {"d.f[0]", "class B { array<int> f = [4]; } class D : B { int f = 7; } class E : D { int k = 2; } auto d = E();", "class D : B { }", 4},
                {"d.f", "class B { int f = 4; } class D : B { string f = \"z\"; } auto d = D();", "class D : B { int z = 0; }", 4},
                {"d.f", "class B { float f = 1.5; } class D : B { int f = 7; } auto d = D();", "class D : B { }", 7.0},
            };
            check_each(cases, [](const retype_case& c) {
                auto eng = make_engine();
                eng->execute(c.before);
                eng->execute(c.reload);
                auto value = eng->execute(c.code);
                if (const auto* i = std::get_if<int>(&c.expected)) {
                    check_eq(value.as<int>(), *i);
                } else if (const auto* f = std::get_if<double>(&c.expected)) {
                    check_eq(value.as<double>(), *f);
                } else {
                    check_eq(std::get<std::string>(c.expected), value.as<std::string>());
                }
            });
        });

        // An error in one instance's hot_reload_migrate hook must not abort the reload for
        // the others, and reaches the script-error handler with the class's name.
        test("migrate_hook_error_is_isolated", [&]() {
            auto eng = make_engine();
            std::string reported;
            eng->set_script_error_handler([&](const std::string& message) { reported += message; });
            eng->execute(R"(
                class Item {
                    int v = 0;
                    void hot_reload_migrate() { if (v == 1) { throw "boom"; } }
                }
                auto a = Item(); a.v = 1;
                auto b = Item(); b.v = 2;
            )");
            eng->execute("class Item { int v = 0; int w = 5; void hot_reload_migrate() { if (v == 1) { throw \"boom\"; } w = v * 10; } }");
            check_eq(eng->execute("b.w").as<int>(), 20); // b migrated despite a's hook throwing
            check_eq(eng->execute("b.v").as<int>(), 2);
            check_true(reported.find("Item::hot_reload_migrate failed: boom") != std::string::npos, reported);
        });

        // The hook runs against the new declaration: a retyped field already holds its converted value, and a field the
        // reload removes is still readable (the drop comes after the hook)
        test("migrate_hook_sees_retyped_fields_converted", [&]() {
            auto eng = make_engine();
            eng->execute("class Player { int hp = 100; } var p = Player(); p.hp = 62;");
            eng->execute("class Player { string hp = \"0\"; int n = 0; void hot_reload_migrate() { n = hp.size(); hp = `${hp}!`; } }");
            check_eq(std::string("62! 2"), eng->execute("`${p.hp} ${p.n}`").to_string());
        });

        // A base's reload that changes its fields runs its hook on every live instance whose base part migrated, derived ones at every
        // depth included; the hook is the base's own (a derived class's hook of the same name does not run: only the reloaded class's runs)
        test("a_base_reload_runs_its_hook_on_derived_instances", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                int calls = 0;
                string ran = "";
                class Base { int old_f = 10; string tag = "b"; }
                class A : Base { int extra = 1; }
                class B : A { int more = 2; }
                class Own : Base { int own = 3; void hot_reload_migrate() { ran += "own;"; } }
                Base b; b.old_f = 35;
                A a; a.old_f = 40;
                B c; c.old_f = 45;
                Own o; o.old_f = 50;
            )");
            eng->execute(R"(
                class Base { int new_f = 0; string tag = "b"; void hot_reload_migrate() { calls += 1; ran += tag + ";"; [[warn_mode]] new_f = this.old_f * 2; } }
            )");
            check_eq(std::string("calls=4 b=70 a=80 c=90 o=100 b;b;b;b; extra=1 more=2 own=3"),
                eng->execute("`calls=${calls} b=${b.new_f} a=${a.new_f} c=${c.new_f} o=${o.new_f} ${ran} extra=${a.extra} more=${c.more} own=${o.own}`").to_string());
            check_eq(std::string("no old_f"), eng->execute("string r = \"old_f kept\"; try { [[warn_mode]] var x = c.old_f; } catch (e) { r = \"no old_f\"; } r").to_string(),
                "the removed field leaves the derived instance after the hook");
        });

        // A changed base list migrates the inherited fields: the new base's fields start from their initializers, the old
        // base's leave, and the new chain's destructor runs at the object's death
        // docs/site/embedding/07-hot-reload.html "The hot_reload_migrate hook": a field the reload drops is read by the code its migration
        // runs; any other name the class does not declare is the module's mistake, whatever the reload does to the fields
        test("a_reload_that_changes_the_fields_is_checked_like_any_other", [this]() {
            const auto refused = [this](const std::string& a_members) {
                auto eng = make_engine();
                eng->execute("class A { int a = 2; int old = 5; static int seen = 9; int gone() { return 1; } }\nA x;");
                try { eng->execute("class A { int a = 2; int b = 0; " + a_members + " }"); } catch (const std::exception& e) { return std::string(e.what()); }
                return eng->execute("`${x}`;").to_string();
            };
            const auto refuses = [&](const std::string& a_members, const std::string& a_text) {
                const std::string got = refused(a_members);
                check(got.find(a_text) != std::string::npos, a_members + " -> " + got);
            };
            refuses("int get() { return typo; }", "use of undeclared identifier 'typo'");
            refuses("int get() { return typo(3); }", "use of undeclared identifier 'typo'");
            refuses("void set() { typo = 3; }", "use of undeclared identifier 'typo'");
            refuses("int get() { return this.typo; }", "no member 'typo' in class 'A'");
            refuses("int get() { return this.typo(); }", "no member 'typo' in class 'A'");
            refuses("int get() { return old; }", "use of undeclared identifier 'old'");
            refuses("int get() { return this.old; }", "no member 'old' in class 'A'");
            refuses("int get() { return old; } void hot_reload_migrate() { b = old; }", "use of undeclared identifier 'old'");
            refuses("void hot_reload_migrate() { b = typo; }", "use of undeclared identifier 'typo'");
            refuses("void hot_reload_migrate() { b = gone(); }", "use of undeclared identifier 'gone'");

            check_eq(std::string("A{a: 2, b: 5}"), refused("void hot_reload_migrate() { b = this.old; }"));
            check_eq(std::string("A{a: 2, b: 5}"), refused("void hot_reload_migrate() { b = old; }"));
            check_eq(std::string("A{a: 2, b: 9}"), refused("void hot_reload_migrate() { b = seen; }"));
            check_eq(std::string("A{a: 2, b: 10}"), refused("int twice() { return half() * 2; } int half() { return old; } void hot_reload_migrate() { b = twice(); }"), "a method the hook calls");
            check_eq(std::string("A{a: 2, b: 5}"), refused("void hot_reload_migrate() { auto read = [this]() { return this.old; }; b = read(); }"), "a lambda in the hook");
            check_eq(std::string("A{a: 2, b: 0, c: 6}"), refused("int c = this.old + 1;"), "an added field's initializer");
            check_eq(std::string("A{a: 2, b: 0, c: 6}"), refused("int c = old + 1;"));
            check_eq(std::string("A{a: 2, b: 0, c: 5}"), refused("int c = kept(); int kept() { return old; }"), "a method an initializer calls");
        });

        // fuzz reload band seed 1602982: the hook's read of a dropped field was accepted with its reload, so a later reload of another module,
        // which checks every loaded unit again, holds nothing against it
        test("a_hook_that_read_a_dropped_field_rejects_no_later_reload", [this]() {
            const std::filesystem::path dir = test_temp_directory();
            const std::string shape = (dir / "hooked_shape.jai").generic_string();
            const std::string other = (dir / "hooked_other.jai").generic_string();
            const auto write = [](const std::string& a_path, const std::string& a_text) { std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text; };
            const std::string imports = "import(\"" + shape + "\"); import(\"" + other + "\");\n";
            for (const std::string read : {"this.old", "old", "kept()"}) {
                write(shape, "class A { int a = 2; int old = 5; }\n");
                write(other, "int value() { return 1; }\n");
                auto eng = make_engine();
                eng->import_recheck_interval(0);
                eng->execute(imports + "A x;");
                write(shape, "class A { int a = 2; int b = 0; int kept() { return old; } void hot_reload_migrate() { b = kept() + " + read + "; } }\n");
                eng->execute(imports);
                write(other, "int value() { return 2; }\n// loaded again, a longer file\n");
                eng->execute(imports);
                check_eq(std::string("2 A{a: 2, b: 10}"), eng->execute("`${value()} ${x}`;").to_string(), read);
                write(other, "int value() { return nope; }\n// a mistake of its own, a longer file still\n");
                std::string refused;
                try { eng->execute(imports); } catch (const std::exception& e) { refused = e.what(); }
                check(refused.find("hooked_other.jai") != std::string::npos && refused.find("hooked_shape.jai") == std::string::npos, refused);
            }

            // the text whose reload was accepted runs again, as a host that runs it every frame does; a fresh engine holds no old shape
            auto eng = make_engine();
            eng->execute("class A { int a = 2; int old = 5; } A x;");
            const std::string reload = "class A { int a = 2; int b = 0; void hot_reload_migrate() { b = this.old; } }";
            for (int frame = 0; frame < 3; ++frame) {
                eng->execute(reload);
                eng->execute("class Moves { int n" + std::to_string(frame) + " = 0; }");
            }
            check_eq(std::string("A{a: 2, b: 5}"), eng->execute("`${x}`;").to_string());
            check_true(make_engine()->check(reload).has_errors());
        });

        test("a_changed_base_migrates_inherited_fields", [&]() {
            std::string log;
            auto eng = make_engine();
            eng->add_function("note", [&log](std::string s) { log += s; });
            eng->execute(R"(
                class B1 { int x = 1; int who() { return 1; } }
                class B2 { int y = 2; int who() { return 2; } ~B2() { note(`~${y}`); } }
                class D : B1 { int d = 0; D(int v) { d = v; } }
                var a = D(1);
                class E : D { int e = 5; E() : D(3) {} }
                var b = E();
            )");
            eng->execute("class D : B2 { int d = 0; D(int v) { d = v; } }");
            check_eq(std::string("2 2 1 2 3 5"), eng->execute("`${a.who()} ${a.y} ${a.d} ${b.y} ${b.d} ${b.e}`").to_string());
            check_eq(std::string("D has no member 'x'"), eng->execute("var r = \"\"; try { var gone = a.x; } catch (e) { r = e; } r;").to_string());
            eng->execute("a = null; b = null;");
            check_eq(std::string("~2~2"), log);
            eng->execute("var c = D(4);");
            eng->execute("class D { int d = 0; D(int v) { d = v; } }");
            check_eq(std::string("D has no member 'y' 4"), eng->execute("var r = \"\"; try { var gone = c.y; } catch (e) { r = e; } `${r} ${c.d}`;").to_string(),
                     "a base the reload removes takes its fields along");
            eng->execute("class B3 { int x = 1; } class D3 : B3 { int d = 0; } var k = D3(); k.x = 5;");
            eng->execute("class D3 : B3 { int d = 0; int e = 1; }");
            check_eq(std::string("5 1"), eng->execute("`${k.x} ${k.e}`").to_string(), "a derived class's own field change keeps its inherited values");
        });

        test("a_reload_swaps_a_class_with_its_base", [&]() {
            const std::string swapped =
                "class P { int k = 1; int who() { return 10 + k; } } class D : P { int z = 2; int who() override { return 20 + z; } } "
                "P p; p.k = 5; D d; d.k = 6; d.z = 7; P slot = D(); array<P> held = [P(), D()]; shared_ptr<P> h = make_shared<D>(); "
                "class H { P in = D(); } H box; int ask(H& b) { return b.in.who() + b.in.k; } int before = ask(box); @@"
                "class D { int z = 2; int who() { return 20 + z; } } class P : D { int k = 1; int who() override { return 10 + k; } } @@";
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"print(p, d, slot, held, h, box);", "P{z: 2, k: 5}D{z: 7}D{z: 2}[P{z: 2, k: 1}, D{z: 2}]D{z: 2}H{in: D{z: 2}}"},
                {"print(`${p.who()} ${d.who()} ${slot.who()} ${held[1].who()} ${h.who()} ${box.in.who()}`);", "15 27 22 22 22 22"},
                {"print(dynamic_cast<shared_ptr<D>>(h) != null, dynamic_cast<shared_ptr<D>>(make_shared<P>()) != null, dynamic_cast<shared_ptr<P>>(make_shared<D>()) == null);", "truetruetrue"},
                {"try { print(ask(box)); } catch (e) { print(e.message); } var v = d; try { print(v.k); } catch (e) { print(e.message); } D x = P(); print(x, p.z);",
                 "D has no member 'k'\nD has no member 'k'\nP{z: 2, k: 1}2"},
                {"held.push(P()); print(held); slot = P(); print(slot); D& r = p; r.z = 40; print(p, p.who());", "[P{z: 2, k: 1}, D{z: 2}, P{z: 2, k: 1}]\nP{z: 2, k: 1}\nP{z: 40, k: 5}15"},
                {"var v = D(); try { P n = v; print(n); } catch (e) { print(e.message); } try { held.push(v); } catch (e) { print(e.message); }",
                 "Cannot initialize 'n' (declared P) with D\nCannot push 'D' to array<P>"},
                {"for (auto& e : held) { print(e.who()); } P copy = slot; print(copy); array<P> all = held; all[0] = P(); print(all);", "11\n22\nD{z: 2}\n[P{z: 2, k: 1}, D{z: 2}]"},
                {"class P { int k = 1; int who() { return 10 + k; } } class D : P { int z = 2; int who() override { return 20 + z; } } @@ print(p, d, slot); print(ask(box));",
                 "P{k: 5}D{k: 1, z: 7}D{k: 1, z: 2}\n23"},
            }, swapped);
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"class A { int a = 1; int who() { return 100 + a; } } class B : A { int b = 2; int who() override { return 200 + b; } } class C : B { int c = 3; int who() override { return 300 + c; } } "
                 "A a; B b; C c; a.a = 4; b.a = 5; b.b = 6; c.a = 7; c.b = 8; c.c = 9; A slot = C(); array<A> held = [A(), B(), C()]; @@"
                 "class C { int c = 3; int who() { return 300 + c; } } class A : C { int a = 1; int who() override { return 100 + a; } } class B : A { int b = 2; int who() override { return 200 + b; } } @@"
                 "print(a, b, c); print(`${a.who()} ${b.who()} ${c.who()} ${slot.who()}`); print(slot, held); print(A(), B(), C());",
                 "A{c: 3, a: 4}B{c: 3, a: 5, b: 6}C{c: 9}\n104 206 309 303\nC{c: 3}[A{c: 3, a: 1}, B{c: 3, a: 1, b: 2}, C{c: 3}]\nA{c: 3, a: 1}B{c: 3, a: 1, b: 2}C{c: 3}"},
            });
        });

        test("a_rejected_reload_leaves_the_bases_as_they_were", [&]() {
            auto eng = make_engine();
            const auto run = [&](const std::string& code) { return printed_output(*eng, code); };
            const auto rejected = [&](const std::string& code) { const std::string got = run(code); check_true(got.rfind("ERROR ", 0) == 0 && got.find("boom") != std::string::npos, got); };
            check_eq(std::string(), run("int boom() { throw \"boom\"; } class P { int k = 1; } class D : P { int z = 2; } D d; d.k = 6; d.z = 7; P p; P slot = D();"));
            rejected("class D { int z = 2; int n = boom(); }");
            check_eq(std::string("P{k: 1, m: 4}D{k: 6, m: 4, z: 7}"), run("class P { int k = 1; int m = 4; } print(p, d);"), "D still derives from P");
            rejected("class D { int z = 2; } class P : D { int k = 1; int m = 4; int n = boom(); }");
            check_eq(std::string("P{k: 1, m: 4}D{z: 7}D{z: 2}"), run("print(p, d, slot);"), "D's own reload stands, P has no base");
            check_eq(std::string("P{k: 1, m: 4}D{z: 7, w: 8}"), run("class D { int z = 2; int w = 8; } print(p, d);"), "D's fields are no P's");
            check_eq(std::string("P{k: 1}D{z: 7, w: 8}"), run("class P { int k = 1; } print(p, d);"), "nor P's any D's");
            check_eq(std::string("P{z: 2, k: 1}D{z: 7}D{z: 2}"), run("class D { int z = 2; } class P : D { int k = 1; } print(p, d, slot);"));
        });

        test("a_class_whose_base_derives_from_it_is_refused", [&]() {
            const std::string link = "): a class value is never null; make one link a 'shared_ptr<P>' (an array or a map of them starts empty)";
            struct row { const char* reload; std::string path; bool at_load; };
            for (const row& r : {row{"class P : D { int k = 1; }", "P : D -> D : P", true}, row{"class P : E { int k = 1; }", "P : E -> E : D -> D : P", true},
                                 row{"class M : E { } class P : M { int k = 1; }", "P : M -> M : E -> E : D -> D : P", true},
                                 row{"class P : D { int k = 1; } class D { int z = 2; }", "P : D -> D : P", false}}) {
                auto eng = make_engine();
                eng->execute("class P { int k = 1; } class D : P { int z = 2; } class E : D { } D d; P p;");
                const std::string got = printed_output(*eng, r.reload);
                check_true(got.find("class 'P' holds itself by value (" + r.path + link) != std::string::npos, std::string(r.reload) + ": " + got);
                check_eq(r.at_load, got.find("static check failed") != std::string::npos, got);
                check_eq(std::string("P{k: 1}D{k: 1, z: 2}P{k: 1}E{k: 1, z: 2}"), printed_output(*eng, "print(p, d, P(), E());"), "the classes stand");
            }
        });

        test("a_class_declared_again_lists_once_with_its_base", [&]() {
            auto eng = make_engine();
            const auto cls = [&](const char* name) { return detail::engine_access::get_class_definition(eng.get(), name); };
            for (int i = 0; i < 10; ++i) { eng->execute("class P { int k = 1; } class D : P { int z = 2; } class S : P { }"); }
            check_eq(static_cast<size_t>(2), cls("P")->derived_classes().size());
            check_eq(static_cast<size_t>(3), cls("P")->class_family().size());
            eng->execute("class D { int z = 2; } class P : D { int k = 1; }");
            check_eq(static_cast<size_t>(1), cls("P")->derived_classes().size(), "S");
            check_eq(static_cast<size_t>(1), cls("D")->derived_classes().size(), "P");
            check_eq(static_cast<size_t>(3), cls("P")->class_family().size(), "a slot of P may still hold a D");
        });

        // A hot_reload_migrate hook that constructs a new same-class instance must not hang
        // the engine (instances_ mutated while iterated). The budget caps the runaway.
        test("migrate_hook_constructing_instance_terminates", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Node {
                    int v = 0;
                    void hot_reload_migrate() { auto n = Node(); }
                }
                auto root = Node();
            )");
            eng->execute("class Node { int v = 0; int extra = 1; void hot_reload_migrate() { auto n = Node(); } }");
            check_eq(eng->execute("root.extra").as<int>(), 1);
        });

        // A call site made warm (a bound-method or dispatch cache filled and hit) resolves anew after a reload: a new static or
        // instance body, a derived override that arrives later, a method the base gains
        test("a_warm_call_site_resolves_anew_after_a_reload", [this]() {
            struct warm_case { const char* code; const char* setup; int64_t warm; const char* reload; const char* after_call; int64_t after; };
            const warm_case cases[] = {
                {"Util::ver()", "class Util { static int ver() { return 1; } }", 1, "class Util { static int ver() { return 2; } }", "Util::ver()", 2},
                {"g.value()", "class Greeter { int value() { return 1; } } auto g = Greeter();", 1, "class Greeter { int value() { return 2; } }", "g.value()", 2},
                {"mc.f();", "class MC { int v = 0; int f() { return 1; } } auto mc = MC();", 1, "class MC { int v = 0; int f() { return 2; } }", "mc.f();", 2},
                {"od.f();", "class OvBase { int f() { return 1; } } class OvDer : OvBase { } auto od = OvDer();", 1,
                 "class OvDer : OvBase { int f() override { return 5; } }", "od.f();", 5},
                {"gd.f();", "class GBase { int f() { return 1; } } class GDer : GBase { } auto gd = GDer();", 1,
                 "class GBase { int f() { return 1; } int g() { return 9; } }", "gd.g();", 9},
            };
            check_each(cases, [](const warm_case& c) {
                auto eng = make_engine();
                eng->execute(c.setup);
                check_eq(c.warm, eng->execute(c.code).as_int());
                check_eq(c.warm, eng->execute(c.code).as_int());
                eng->execute(c.reload);
                check_eq(c.after, eng->execute(c.after_call).as_int());
            });
        });

        // Constructor overloads (arity-dispatched) must survive a reload. (Script *methods*
        // don't overload by arity — that's default-parameter territory — so the review's
        // "overload collapse" only applies to constructors here.)
        test("constructor_overload_survives_reload", [&]() {
            auto eng = make_engine();
            const char* def = R"(
                class Pt {
                    int x = 0;
                    int y = 0;
                    Pt(int a) { x = a; }
                    Pt(int a, int b) { x = a; y = b; }
                }
            )";
            eng->execute(def);
            check_eq(eng->execute("Pt(5).x").as<int>(), 5);
            check_eq(eng->execute("Pt(3, 4).y").as<int>(), 4);
            eng->execute(def); // reload, identical
            check_eq(eng->execute("Pt(7).x").as<int>(), 7);     // bug would collapse to 2-arg ctor
            check_eq(eng->execute("Pt(1, 2).y").as<int>(), 2);
        });

        // A script class extending a C++ (dynamic_binder) base holds the live C++ object in a
        // runtime _cpp_object field that never appears in the declared field defaults. A
        // field-changing reload must carry it across, so the inherited C++ method stays callable
        // and the C++ object is neither destructed nor rebuilt.
        test("cpp_object_survives_field_changing_reload", [&]() {
            auto eng = make_engine();
            const int base_live = ReloadCppBase::live_instances;

            dynamic_binder<ReloadCppBase>(*eng, "ReloadCppBase")
                .constructor<int>()
                .method("payload_value", &ReloadCppBase::payload_value)
                .build();

            eng->execute(R"(
                class Wrapper : ReloadCppBase {
                    int extra = 0;
                    Wrapper(int v) : super(v) {}
                }
                auto w = Wrapper(7);
                w.extra = 3;
            )");
            check_eq(eng->execute("w.payload_value()").as<int>(), 7);   // inherited C++ method works
            check_eq(ReloadCppBase::live_instances - base_live, 1);     // exactly one C++ base alive

            eng->execute(R"(
                class Wrapper : ReloadCppBase {
                    int extra = 0;
                    int added = 9;
                    Wrapper(int v) : super(v) {}
                }
            )"); // field-changing reload (gains `added`)

            check_eq(eng->execute("w.payload_value()").as<int>(), 7);   // _cpp_object preserved
            check_eq(eng->execute("w.added").as<int>(), 9);             // new field present
            check_eq(eng->execute("w.extra").as<int>(), 3);             // existing data kept
            check_eq(ReloadCppBase::live_instances - base_live, 1);     // not destructed, not rebuilt
        });

        // A reentrant execute (host callback firing mid-script) must define at TOP level:
        // redefining a function that is currently on the call stack replaces the global
        // binding (old frames finish with their old bodies) and the binding persists.
        test("function_redefined_mid_call_persists", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            eng->add_function("swap_fn", [raw]() {
                raw->execute("function f(n) { return 1000; }");
            });
            eng->add_function("swap_other", [raw]() {
                raw->execute("function g(n) { return 2000; }");
            });
            // A different, not-on-stack function defined mid-call persists
            eng->execute("function fo(n) { if (n == 2) { swap_other(); } if (n <= 0) { return 0; } return fo(n - 1) + 1; }");
            check_eq((int64_t)4, eng->execute("fo(4)").as_int());
            check_eq((int64_t)2000, eng->execute("g(1)").as_int());
            // Redefining the RUNNING function replaces the global binding: old frames
            // finish with their old bodies, recursion resolves the new one, and the
            // new definition persists
            eng->execute("function f(n) { if (n == 2) { swap_fn(); } if (n <= 0) { return 0; } return f(n - 1) + 1; }");
            check_eq((int64_t)1003, eng->execute("f(4)").as_int());
            check_eq((int64_t)1000, eng->execute("f(1)").as_int());
            check_eq((int64_t)1000, eng->execute("f(4)").as_int());
        });

        test("self_redefinition_mid_call_persists_after_return", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            eng->add_function("swap_min", [raw]() {
                raw->execute("function m(n) { return 77; }");
            });
            eng->execute("function m(n) { if (n == 1) { swap_min(); return m(0); } return 5; }");
            check_eq((int64_t)77, eng->execute("m(1)").as_int());
            // The interpreter used to lose the global binding entirely here
            check_eq((int64_t)77, eng->execute("m(0)").as_int());
        });

        // Class reloaded while one of its methods is mid-recursion: the continuing old
        // frame consistently fails to resolve the sibling method (pinned quirk on both
        // backends), but afterwards the instance, the class and new instances must all
        // stay alive and resolve the NEW body.
        test("class_reload_mid_recursion_keeps_globals_coherent", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            eng->add_function("swap_rec", [raw]() {
                raw->execute("class R { int rec(int k) { if (k <= 0) { return 0; } return rec(k - 1) + 100; } }");
            });
            eng->execute(R"(
                class R { int rec(int k) { if (k == 2) { swap_rec(); } if (k <= 0) { return 0; } return rec(k - 1) + 1; } }
                auto r = R();
            )");
            try { eng->execute("r.rec(4)"); } catch (const std::exception&) {}
            check_eq((int64_t)400, eng->execute("r.rec(4)").as_int());
            check_eq((int64_t)100, eng->execute("auto r2 = R(); r2.rec(1);").as_int());
        });

        // A reentrant execute must not clobber the suspended outer run's environment:
        // the VM used to lose the method-scope env (and with it 'this') after a host
        // callback executed script mid-ctor/mid-method.
        test("reentrant_execute_preserves_this_in_ctor_and_method", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            eng->add_function("reenter", [raw]() { raw->execute("g_r = g_r + 1;"); });
            eng->execute("var g_r = 0;");
            auto ctor_result = eng->execute(R"(
                class W2 {
                    int x = 0;
                    W2(int n) { reenter(); x = n; }
                    int bump(int n) { reenter(); x = x + n; return x; }
                }
                var w = W2(3);
                `${w.x}:${g_r}`;
            )");
            check_eq(std::string("3:1"), ctor_result.as<std::string>());
            check_eq((int64_t)10, eng->execute("w.bump(7)").as_int());
            check_eq((int64_t)2, eng->execute("g_r").as_int());
        });

        // Same failure surfaced silently when the ctor ran as a bind-time conversion:
        // the VM swallowed the broken ctor and reported "no suitable constructor".
        test("reentrant_execute_inside_conversion_ctor", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            eng->add_function("reenter2", [raw]() { raw->execute("g_c = g_c + 1;"); });
            eng->execute("var g_c = 0;");
            eng->execute(R"(
                class W3 { int x = 0; W3(int n) { reenter2(); x = n; } }
                function wants3(W3 w) -> int { return w.x; }
            )");
            check_eq((int64_t)5, eng->execute("wants3(5)").as_int());
            check_eq((int64_t)1, eng->execute("g_c").as_int());
        });

        // A nested execute's uncaught throw belongs to the C++ host: once the host
        // swallows it, the suspended outer run must resume clean. The interpreter used
        // to skip the exception-state scrub on reentrant prepare_for_execution, so the
        // nested exception leaked into (and killed, or teleported into a catch of) the
        // outer run.
        test("reentrant_execute_swallowed_throw_does_not_leak_into_outer_run", [&]() {
            auto eng = make_engine();
            jai::engine* raw = eng.get();
            bool host_caught = false;
            eng->add_function("swallow", [raw, &host_caught]() {
                try { raw->execute("throw \"nested boom\";"); }
                catch (const std::exception&) { host_caught = true; }
            });
            check_eq((int64_t)42, eng->execute("var ok = 0; swallow(); ok = 42; ok;").as_int());
            check_true(host_caught);
            // Not catchable by an unrelated outer try/catch either
            check_eq(std::string("none"),
                eng->execute("var got = \"none\"; try { swallow(); } catch (e) { got = `${e}`; } got;").as<std::string>());
            check_eq((int64_t)7, eng->execute("3 + 4").as_int());
        });

        // ===== Method-dispatch cache invalidation pins (per-site inline cache era) =====
        // The engine's source cache reuses the SAME AST across identical execute()
        // strings, so a repeated call string exercises one call site's cache across
        // reloads - every invalidation edge below must resolve fresh.

        // Redefinition INSIDE a loop: the loop-body call site flips mid-loop.
        test("method_cache_reload_mid_loop", [&]() {
            auto eng = make_engine();
            eng->add_function("reload", [raw = eng.get()](const std::string& a_text) { raw->execute(a_text); });
            auto result = eng->execute(R"(
                class ML { int f() { return 1; } }
                auto m = ML();
                auto acc = 0;
                for (auto i = 0; i < 4; i += 1) {
                    acc = acc * 10 + m.f();
                    if (i == 1) { reload("class ML { int f() { return 2; } }"); }
                }
                acc;
            )");
            check_eq((int64_t)1122, result.as_int());
        });

        // Method removed on reload: the hot call site must error, not run the old body.
        test("method_cache_method_removed", [&]() {
            auto eng = make_engine();
            eng->execute("class RM { int f() { return 1; } int g() { return 2; } } auto rm = RM();");
            check_eq((int64_t)2, eng->execute("rm.g();").as_int());
            check_eq((int64_t)2, eng->execute("rm.g();").as_int());
            eng->execute("class RM { int f() { return 1; } }");
            check_throws([&]() { auto r = eng->execute("rm.g();"); if (r.is_null()) throw std::runtime_error("member gone"); },
                         "removed method must not dispatch from a stale cache");
        });

        // A field with the method's name arriving on reload shadows the method
        // (field precedence) - a cached method dispatch must not bypass it.
        test("method_cache_field_shadows_method_after_reload", [&]() {
            auto eng = make_engine();
            eng->execute("class FS { int f() { return 1; } } auto fs = FS();");
            check_eq((int64_t)1, eng->execute("fs.f();").as_int());
            check_eq((int64_t)1, eng->execute("fs.f();").as_int());
            eng->execute("class FS { int f = 3; }");   // reload: f becomes a FIELD
            check_throws([&]() { auto r = eng->execute("fs.f();"); if (r.is_null()) throw std::runtime_error("not callable"); },
                         "field must shadow the stale cached method");
            check_eq((int64_t)3, eng->execute("fs.f;").as_int());
        });

        // Private methods stay denied even after the class's public methods have made
        // the class hot in dispatch caches.
        test("method_cache_private_stays_denied", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class PV {
                    int pub() { return secret() + 1; }
                private:
                    int secret() { return 10; }
                }
                auto pv = PV();
            )");
            check_eq((int64_t)11, eng->execute("auto s = 0; for (auto i = 0; i < 50; i += 1) { s = pv.pub(); } s;").as_int());
            check_throws([&]() { auto r = eng->execute("pv.secret();"); if (r.is_null()) throw std::runtime_error("denied"); },
                         "private method must stay denied through hot dispatch caches");
        });

        // Same call site serving two receiver classes (polymorphic site): each receiver
        // resolves its own method.
        test("method_cache_polymorphic_site", [&]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                class PA { int f() { return 1; } }
                class PB { int f() { return 2; } }
                function callf(var o) -> int { return o.f(); }
                auto pa = PA();
                auto pb = PB();
                auto acc = 0;
                for (auto i = 0; i < 3; i += 1) {
                    acc = acc * 10 + callf(pa);
                    acc = acc * 10 + callf(pb);
                }
                acc;
            )");
            check_eq((int64_t)121212, result.as_int());
        });

        // Typed single-overload method called with a convertible (not exact) argument
        // after the site is hot on exact arguments: conversion semantics unchanged.
        test("method_cache_arg_type_switch", [&]() {
            auto eng = make_engine();
            eng->execute("class AT { int g(int x) { return x * 2; } } auto at = AT();");
            check_eq((int64_t)4, eng->execute("at.g(2);").as_int());
            check_eq((int64_t)4, eng->execute("at.g(2);").as_int());     // hot on int
            check_eq((int64_t)2, eng->execute("at.g(true);").as_int());  // bool converts, same site
            check_eq(std::string("Cannot pass float to parameter 'x' of 'g' (declared int)"),
                     eng->execute("var fl = 2.4; var refused = \"\"; try { at.g(fl); } catch (e) { refused = e; } refused;").to_string());
        });

        // ---- parse-time type proofs across reloads ----
        // Field proofs armed by three executes (first execute -> stamped -> identical-reload
        // hit) must miss safely once a reload changes the field's facts: every step compares a
        // type_proofs(false) twin on the same backend, never a literal alone.
        struct proof_twins { std::shared_ptr<engine> on, off; };
        auto make_twins = []() {
            proof_twins t{make_engine(), make_engine()};
            t.off->type_proofs(false);
            jai::stdlib::register_all(t.on);
            jai::stdlib::register_all(t.off);
            return t;
        };
        auto outcome = [](engine& e, const std::string& src) -> std::string {
            try { return "VALUE " + e.execute(src).to_string(); }
            catch (const std::exception& ex) { return std::string("ERROR ") + ex.what(); }
        };
        auto step = [this, outcome](proof_twins& t, const std::string& src, const std::string& what) {
            const std::string on = outcome(*t.on, src);
            check_eq(outcome(*t.off, src), on, what);
            return on;
        };
        auto arm = [step](proof_twins& t, const std::string& unit, const std::string& use) {
            for (int pass = 0; pass < 3; ++pass) {
                step(t, unit, "arming unit pass " + std::to_string(pass));
                step(t, use, "arming use pass " + std::to_string(pass));
            }
        };
        const std::string show_int = "  string show() { return to_string(f) + \":\" + to_string(this.f) + \":\" + reflect::type_of(f); } }";
        const std::string v1_int =
            "class R { int f = 1;\n"
            "  int set(int v) { f = v; this.f = v; return f; }\n" + show_int + "\n"
            "R r = R(); r.set(41); r.f = 42; r.show()";
        const std::string use_int = "r.set(7); r.f = 9; r.show()";
        const std::string v2_string =
            "class R { string f = \"z\";\n"
            "  int set(int v) { f = to_string(v); this.f = to_string(v); return v; }\n"
            "  string show() { return f + \":\" + this.f + \":\" + reflect::type_of(f); } }";
        const std::string v2_var =
            "class R { var f = 0;\n"
            "  var set(var v) { f = v; this.f = v; return f; }\n" + show_int;
        const std::string v2_private =
            "class R {\n private: int f = 1;\n public:\n"
            "  int set(int v) { f = v; this.f = v; return f; }\n" + show_int;

        test("proof_field_retype_int_to_string_assigns", [this, step, arm, make_twins, v1_int, use_int, v2_string]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, v2_string, "reload int -> string");
            check_eq(std::string("VALUE 9:9:string"), step(t, "r.show()", "live value converted"));
            check_eq(std::string("VALUE 7:7:string"), step(t, "r.set(7); r.show()", "the reloaded body stores its text"));
            const std::string stale = step(t, use_int, "the armed use source stores an int into the string field");
            check(stale.rfind("ERROR", 0) == 0, "a string field takes no int, identically on both twins: " + stale);
            check_eq(std::string("VALUE 5:5:string"), step(t, "r.f = \"5\"; r.show()", "member store of text"));
            step(t, v1_int, "the armed unit reloads the class back to int");
            check_eq(std::string("VALUE 9:9:int"), step(t, use_int, "use after reloading back"));
        });

        test("proof_field_compound_follows_a_retyped_field", [this, step, arm, make_twins]() {
            // a compound on a field, in a function of another unit than the class (its chunk outlives the reload), in a loop and
            // outside one, direct and through a reference: the lane's guards miss when the field's type, accessor or class moves
            auto t = make_twins();
            const std::string v1 =
                "class R { int f = 1; float g = 0.5; }\n"
                "R r = R();";
            const std::string unit =
                "string spin(R& o, int n) { var& rf = o.f; for (int i = 0; i < n; ++i) { o.f += 2; o.g *= 2.0; rf += 1; } o.f -= 1; ++o.f; rf = rf + 1; return to_string(o.f) + \":\" + to_string(o.g) + \":\" + reflect::type_of(o.f); }\n"
                "string plain(R& o, int n) { for (int i = 0; i < n; ++i) { o.f += 2; } o.f -= 1; ++o.f; return to_string(o.f) + \":\" + to_string(o.g); }\n"
                "spin(r, 3) + \"/\" + plain(r, 2)";
            const std::string use = "spin(r, 2) + \"/\" + plain(r, 1)";
            step(t, v1, "the class");
            arm(t, unit, use);
            check_eq(std::string("VALUE 77:65536.0:int/79:65536.0"), step(t, use, "armed"));
            step(t, "class R { float f = 0.0; float g = 0.5; }", "reload int -> float");
            check_eq(std::string("VALUE 86.0:262144.0:float/88.0:262144.0"), step(t, use, "the compound follows the float field"));
            step(t, "class R { string f = \"\"; float g = 0.5; }", "reload float -> string");
            check_eq(std::string("ERROR Cannot apply '+=' to string and int"), step(t, use, "a string field takes no number"));
            step(t, "class R { int f = 0; float g = 0.5; int _set_f(int v) { g = 0.25; return v; } }", "reload string -> int behind a setter");
            check_eq(std::string("VALUE 0:0.25"), step(t, "r.f = 5; r.g = 1.0; plain(r, 2)", "every store of the compound runs the setter"));
        });

        test("proof_field_retype_float_to_int_truncates", [this, step, arm, make_twins]() {
            auto t = make_twins();
            const std::string v1 =
                "class R { float f = 1.5;\n"
                "  float set(float v) { f = v; this.f = v; return f; }\n"
                "  string show() { return to_string(f) + \":\" + to_string(this.f) + \":\" + reflect::type_of(f); } }\n"
                "R r = R(); r.set(4.5); r.f = 6.75; r.show()";
            const std::string use = "r.set(7.5); r.f = 9.25; r.show()";
            arm(t, v1, use);
            step(t, "class R { int f = 0;\n"
                    "  int set(float v) { f = cast<int>(v); this.f = cast<int>(v); return f; }\n"
                    "  string show() { return to_string(f) + \":\" + to_string(this.f) + \":\" + reflect::type_of(f); } }", "reload float -> int");
            check_eq(std::string("VALUE 9:9:int"), step(t, "r.show()", "live value truncated"));
            check_eq(std::string("VALUE 7:7:int"), step(t, "r.set(7.5); r.show()", "cast stores land through the ladder"));
            const std::string armed = step(t, use, "the armed use pushes a float into the int field");
            check_eq(std::string("ERROR Cannot assign float to field 'f' of R (declared int)"), armed);
            check_eq(std::string("VALUE 7:7:int"), step(t, "r.show()", "the refused store left the field"));
        });

        test("proof_field_retype_string_to_int_resets_default", [this, step, arm, make_twins]() {
            auto t = make_twins();
            const std::string v1 =
                "class R { string f = \"a\";\n"
                "  string set(string v) { f = v; this.f = v; return f; }\n"
                "  string show() { return f + \":\" + this.f + \":\" + reflect::type_of(f); } }\n"
                "R r = R(); r.set(\"x\"); r.f = \"hello\"; r.show()";
            const std::string use = "r.set(\"k\"); r.f = \"hello\"; r.show()";
            arm(t, v1, use);
            step(t, "class R { int f = 5;\n"
                    "  int set(int v) { f = v; this.f = v; return f; }\n"
                    "  string show() { return to_string(f) + \":\" + to_string(this.f) + \":\" + reflect::type_of(f); } }", "reload string -> int");
            check_eq(std::string("VALUE 5:5:int"), step(t, "r.show()", "unconvertible value adopts the new default"));
            const std::string armed = step(t, use, "the armed use pushes strings into the int field");
            check(armed.rfind("ERROR", 0) == 0, "raises identically on both twins: " + armed);
            check_eq(std::string("VALUE 9:9:int"), step(t, "r.set(9); r.show()", "int stores land"));
            const std::string bad = step(t, "r.f = \"nope\"; r.show()", "string into the retyped int field");
            check(bad.rfind("ERROR", 0) == 0, "raises identically on both twins: " + bad);
        });

        test("proof_field_retype_int_to_var_accepts_anything", [this, step, arm, make_twins, v1_int, use_int, v2_var]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, v2_var, "reload int -> var");
            check_eq(std::string("VALUE 9:9:int"), step(t, "r.show()", "value kept"));
            check_eq(std::string("VALUE s:s:string"), step(t, "r.set(\"s\"); r.show()", "var field takes a string"));
            check_eq(std::string("VALUE 2.5:2.5:float"), step(t, "r.f = 2.5; r.show()", "var field takes a float"));
            check_eq(std::string("VALUE 9:9:int"), step(t, use_int, "the armed use source"));
        });

        test("proof_field_removed_then_read_errors_like_unproven", [this, step, arm, make_twins, v1_int, use_int]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, "class R { int g = 0; int set(int v) { g = v; return g; } string show() { return to_string(g); } }", "reload drops f");
            const std::string read = step(t, "r.f", "removed field read");
            check(read.rfind("ERROR", 0) == 0, "removed field read raises identically: " + read);
            step(t, "r.f = 3; r.show()", "removed field write");
            step(t, use_int, "the armed use source against the shrunken class");
            check_eq(std::string("VALUE 9"), step(t, "r.set(9); r.show()", "surviving method works"));
            step(t, "class R { int g = 0; int set(int v) { f = v; return g; } string show() { return to_string(g); } }", "reload keeps a body naming the dropped field");
            step(t, "r.set(4); r.show()", "bare write to the dropped field");
        });

        test("proof_field_gains_custom_getter_on_reload", [this, step, arm, make_twins, v1_int, use_int, show_int]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            // a user _get_f added by the reload owns member reads (r.f, this.f); bare f stays the
            // field. The reload moves the shape epoch, so the armed proofs miss and the ladder
            // answers the same way on both twins
            step(t, "class R { int f = 1;\n  int _get_f() { return f * 10; }\n  int set(int v) { f = v; this.f = v; return f; }\n" + show_int, "reload adds _get_f");
            check_eq(std::string("VALUE 90"), step(t, "to_string(r.f)", "the reload's getter serves the member read"));
            check_eq(std::string("VALUE 9:90:int"), step(t, "r.show()", "bare f is the field, this.f the getter"));
            check_eq(std::string("VALUE 9:90:int"), step(t, use_int, "the armed use source"));
        });

        test("proof_field_gains_custom_setter_on_reload", [this, step, arm, make_twins, v1_int, use_int, show_int]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, "class R { int f = 1; int log = 0;\n  void _set_f(int v) { log = log + 1; }\n  int set(int v) { f = v; this.f = v; return f; }\n" + show_int, "reload adds _set_f");
            check_eq(std::string("VALUE 9:1"), step(t, "r.f = 3; to_string(r.f) + \":\" + to_string(r.log)", "the reload's setter owns the member store (it only logs)"));
            check_eq(std::string("VALUE 7:7:int"), step(t, use_int, "bare f = v lands, this.f = v and r.f = 9 go to the setter"));
            check_eq(std::string("VALUE 3"), step(t, "to_string(r.log)", "three member stores logged"));
        });

        test("proof_field_access_label_change_on_reload", [this, step, arm, make_twins, v1_int, use_int, v2_private]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, v2_private, "reload makes f private");
            const std::string denied = step(t, "r.f", "private field read from outside");
            check(denied.rfind("ERROR", 0) == 0, "access error identical on both twins: " + denied);
            const std::string denied_write = step(t, "r.f = 3", "private field write from outside");
            check(denied_write.rfind("ERROR", 0) == 0, "access error identical on both twins: " + denied_write);
            check_eq(std::string("VALUE 6:6:int"), step(t, "r.set(6); r.show()", "methods still reach the field"));
            const std::string armed = step(t, use_int, "the armed use source hits the access wall");
            check(armed.rfind("ERROR", 0) == 0, "armed member store denied identically: " + armed);
        });

        test("proof_base_reload_invalidates_derived_proofs", [this, step, arm, make_twins]() {
            auto t = make_twins();
            const std::string v1 =
                "class B { int bv = 1; }\n"
                "class D : B { int dv = 2;\n"
                "  int set(int v) { bv = v; this.bv = v; dv = v; return dv; }\n"
                "  string show() { return to_string(bv) + \":\" + to_string(this.bv) + \":\" + to_string(dv) + \":\" + reflect::type_of(bv); } }\n"
                "D d = D(); d.set(5); d.show()";
            const std::string use = "d.set(7); d.bv = 8; d.show()";
            arm(t, v1, use);
            step(t, "class B { string bv = \"s\"; int extra = 3; }", "base reload retypes bv and gains a field");
            check_eq(std::string("VALUE 8:8:7:string"), step(t, "d.show()", "inherited value converted on the derived instance"));
            const std::string stale = step(t, use, "armed derived stores of an int into the string field");
            check(stale.rfind("ERROR", 0) == 0, "a string field takes no int, identically on both twins: " + stale);
            check_eq(std::string("VALUE 3"), step(t, "to_string(d.extra)", "base gained a field"));
            const std::string as_int = step(t, "class E : B { int get() { return bv; } } E e = E(); e.get()", "a derived body returning the string field as int");
            check(as_int.rfind("ERROR", 0) == 0, "raises identically on both twins: " + as_int);
            step(t, "class B { int bv = 1; }", "base back to int");
            check_eq(std::string("VALUE 1"), step(t, "to_string(e.get())", "unconvertible string adopts the int default"));
            check_eq(std::string("VALUE 8:8:7:int"), step(t, use, "armed derived stores enforce int again"));
        });

        test("proof_class_gains_base_on_reload", [this, step, arm, make_twins, v1_int, use_int, show_int]() {
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, "class Base0 { int z = 9; }\nclass R : Base0 { int f = 1;\n  int set(int v) { f = v; this.f = v; return f; }\n" + show_int, "reload gives R a base");
            step(t, "r.show()", "existing instance under the new chain");
            step(t, "to_string(r.z)", "inherited field on the migrated instance");
            check_eq(std::string("VALUE 9:9:int"), step(t, use_int, "the armed use source"));
            check_eq(std::string("VALUE 3:3:int"), step(t, "R n = R(); n.set(2); n.f = 3; n.show()", "fresh instance"));
        });

        test("proof_class_becomes_open_on_reload", [this, step, arm, make_twins, v1_int, use_int, show_int]() {
            // a C++ base makes the chain open to the proof pass; instances armed under the
            // closed class keep answering like the twin
            auto t = make_twins();
            for (auto* e : {t.on.get(), t.off.get()}) {
                dynamic_binder<ReloadCppBase>(*e, "ReloadCppBase")
                    .constructor<int>()
                    .method("payload_value", &ReloadCppBase::payload_value)
                    .build();
            }
            arm(t, v1_int, use_int);
            step(t, "class R : ReloadCppBase { int f = 1; R() : super(0) {}\n  int set(int v) { f = v; this.f = v; return f; }\n" + show_int, "reload gives R a C++ base");
            step(t, "r.show()", "pre-reload instance under the hybrid class");
            step(t, use_int, "the armed use source under the hybrid class");
            check_eq(std::string("VALUE 3:3:int"), step(t, "R h = R(); h.set(2); h.f = 3; h.show()", "fresh hybrid instance"));
            check_eq(std::string("VALUE 5:5:int"), step(t, "h.set(4); h.f = 5; h.show()", "hybrid stores"));
        });

        test("proof_same_source_reexecute_vm_chunk_reuse", [this, step, arm, make_twins, v1_int, use_int, v2_string, v2_var, v2_private]() {
            // ONE use string executed again and again (the vm reuses its compiled chunk)
            // while the class reloads underneath it
            auto t = make_twins();
            arm(t, v1_int, use_int);
            step(t, v2_string, "reload -> string");
            for (int pass = 0; pass < 3; ++pass) {
                const std::string stale = step(t, use_int, "reused use after the string retype " + std::to_string(pass));
                check(stale.rfind("ERROR", 0) == 0, "an int store into the string field raises identically: " + stale);
            }
            step(t, v1_int, "reload -> int");
            for (int pass = 0; pass < 3; ++pass) { check_eq(std::string("VALUE 9:9:int"), step(t, use_int, "reused use after reloading back " + std::to_string(pass))); }
            step(t, v2_var, "reload -> var");
            for (int pass = 0; pass < 2; ++pass) { check_eq(std::string("VALUE 9:9:int"), step(t, use_int, "reused use after the var retype " + std::to_string(pass))); }
            step(t, v2_private, "reload -> private");
            for (int pass = 0; pass < 2; ++pass) {
                const std::string denied = step(t, use_int, "reused use against the access wall " + std::to_string(pass));
                check(denied.rfind("ERROR", 0) == 0, "denied identically: " + denied);
            }
        });

        test("proof_extend_reclass_misses", [this, step, arm, make_twins]() {
            // extend(obj, Class) re-classes the instance in place: the class pointer guard
            // misses and the ladder resolves against the new class on both twins
            auto t = make_twins();
            const std::string v1 =
                "class Pt { int a = 1;\n"
                "  int set(int v) { a = v; this.a = v; return a; }\n"
                "  string show() { return to_string(a) + \":\" + to_string(this.a); } }\n"
                "class Pt3 : Pt { int b = 2; Pt3() : super() {} }\n"
                "Pt p = Pt(); p.set(5); p.show()";
            const std::string use = "p.set(6); p.a = 7; p.show()";
            arm(t, v1, use);
            step(t, "extend(p, Pt3); p.show() + \":\" + to_string(p.b)", "re-classed in place");
            check_eq(std::string("VALUE 7:7"), step(t, use, "the armed use source on the re-classed receiver"));
            step(t, "p.b = 9; p.set(1); p.show() + \":\" + to_string(p.b)", "stores after the re-class");
        });

        // ---- Static state under a retype: the value converts as a retyped field's does (docs/site/reference/host.html
        // "Static members"), or the initializer runs where it has no conversion, and the NEW declared type governs every later
        // store; a dropped static disappears, a static NEW in the reload runs its initializer through the field table. ----
        test("static_retype_on_reload_converts_value_new_type_governs_stores", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            auto run = [&](const char* src) -> std::string {
                try { return eng->execute(src).to_string(); }
                catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
            };
            run("function L(var x) { return x; } class R { static int s = 0; } R::s = 7;");
            run("class R { static string s = \"init\"; }");
            check_eq(std::string("7:string"), run("to_string(R::s) + \":\" + reflect::type_of(R::s)"), "the int's text");
            check_true(run("R::s = 9;").find("ERROR") == 0, "the new declared type governs stores: a string takes no int");
            check_eq(std::string("9:string"), run("R::s = \"9\"; R::s + \":\" + reflect::type_of(R::s)"), "the new declared type governs stores");
            run("class R { static int s = 0; }");
            check_eq(std::string("0:int"), run("to_string(R::s) + \":\" + reflect::type_of(R::s)"), "a string has no conversion back: the initializer");
            const std::string err = run("R::s = L(\"zz\");");
            check_true(err.find("Cannot assign string to static 's' of R (declared int)") != std::string::npos, "unconvertible store raises under the new type (got: " + err + ")");
            check_eq(std::string("0:int"), run("to_string(R::s) + \":\" + reflect::type_of(R::s)"), "static untouched by the failed store");
            check_eq(std::string("4:int"), run("R::s = 4; to_string(R::s) + \":\" + reflect::type_of(R::s)"), "int governs again");
            run("class R { static int s = 0; }");
            check_eq(std::string("4"), run("to_string(R::s)"), "identical redefinition keeps the value");
            run("class R { static int s = 0; static float g = 3; }");
            check_eq(std::string("float:3.0"), run("reflect::type_of(R::g) + \":\" + to_string(R::g)"), "a static new in the reload converts its initializer");
            check_eq(std::string("4"), run("to_string(R::s)"), "the existing static kept its value");
            run("class R { static float g = 3; }");
            check_true(run("R::s").find("ERROR") == 0, "a dropped static is gone");
        });

        test("a_rejected_reload_gives_its_statics_their_old_values_back", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute("int boom() { throw \"boom\"; } class R { static const int limit = 1; static int n = 7; static string s = \"q\"; static int kept = 3; } auto f = []() { return R::n; }; R::n = 8;");
            const std::string shown = "`${R::limit} ${R::n} ${reflect::type_of(R::n)} ${R::s} ${reflect::type_of(R::s)} ${R::kept} ${f()}`";
            const std::string before = eng->execute(shown).to_string();
            check_eq(std::string("1 8 int q string 3 8"), before);
            std::string raised;
            try { eng->execute("class R { static const int limit = 2; static string n = \"none\"; static int s = 5; static int kept = 4; static int added = boom(); }"); } catch (const std::exception& e) { raised = e.what(); }
            check_true(raised.find("boom") != std::string::npos, "the initializer's error: " + raised);
            check_eq(before, eng->execute(shown).to_string());
            eng->execute("class R { static const int limit = 2; static string n = \"none\"; static int s = 5; static int kept = 4; static int added = 6; }");
            check_eq(std::string("2 8 string 5 int 3 8"), eng->execute(shown).to_string());
        });

        // A by-reference argument site remembers that its member is a plain script field of the receiver's class; a reload that
        // gives the field an accessor or another declared type, and a receiver of another class, take the full ladder again
        test("reference_argument_site_follows_reload_and_receiver_class", [&]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            auto run = [&](const char* src) -> std::string {
                try { return eng->execute(src).to_string(); }
                catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
            };
            run(R"(
                class P { int x = 1; }
                class Q { float x = 0.5; int pad = 0; }
                void bump(var& r) { r = r + 1; }
                void nudge(var& r) { r = r + 1.75; }
                function go(var& o) -> string { for (int i = 0; i < 3; i++) { bump(o.x); } return to_string(o.x); }
                function go_float(var& o) -> string { for (int i = 0; i < 3; i++) { nudge(o.x); } return to_string(o.x); }
                P p = P(); Q q = Q();
            )");
            check_eq(std::string("4"), run("go(p)"), "int field: each store lands as an int");
            check_eq(std::string("3.5"), run("go(q)"), "another class at the same site: its float field");
            check_eq(std::string("7"), run("go(p)"), "back to the first class");
            check_eq(std::string("ERROR: Cannot assign float to field 'x' of P (declared int)"), run("go_float(p)"), "int field: a float store is refused");
            check_eq(std::string("8.75"), run("go_float(q)"), "the float field at that site takes it");
            run("class P { float x = 1; }");
            check_eq(std::string("12.25"), run("go_float(p)"), "a reload that declares the field float governs the next binds");
            check_eq(std::string("15.25"), run("go(p)"), "and an int store widens into it");
            run("class P { float x = 1; float _get_x() { return x; } }");
            const std::string err = run("go(p)");
            check_true(err.find("Cannot pass non-lvalue to reference parameter") != std::string::npos, "a user accessor makes the member a non-lvalue (got: " + err + ")");
            run("class P { float x = 1; }");
            check_eq(std::string("18.25"), run("go(p)"), "dropping the accessor binds the field again");
            run(R"(
                class Base { int a = 0; }
                class D1 : Base { int d1 = 1; }
                void poke(int& r, Base& x) { x = Base(); r = 5; }
                function f() -> string {
                    Base x = D1(); string out = "";
                    for (int i = 0; i < 3; i++) { x = D1(); D1& dx = cast<D1&>(x); try { poke(dx.d1, x); out = out + "no"; } catch (e) { out = out + e + "/"; } }
                    return out;
                }
            )");
            check_eq(std::string("Reference to a removed field/Reference to a removed field/Reference to a removed field/"), run("f()"),
                "a bound member the callee's re-class drops raises at every bind");
        });

        // A program variable or a field whose declared type a reload changes so that reading it may run user code: code compiled while it
        // was an array of ints (its element read runs nothing, so pair's first argument was not taken ahead of the second) compiles again,
        // and pair's arguments run left to right (docs/site/embedding/07-hot-reload.html, Code on the live call stack). The functions are
        // a file's that imports the globals' module, so the checker reads its declarations
        const std::string retyping_a = "class Y { int operator[](int i) { MOB_X[0] = 99; return 7; } } array<int> MOB_X = [1, 2, 3]; Y MOB_Y = Y();";
        auto globals_module = [](const std::string& a_name) {
            const std::filesystem::path path = jai::foundry::test_temp_directory() / a_name;
            std::ofstream(path, std::ios::binary | std::ios::trunc) << "array<int> MOB_X = [1, 2, 3]; array<int> MOB_Y = [10, 20, 30];";
            return path.generic_string();
        };
        test("a_reload_that_retypes_a_global_recompiles_the_code_that_relied_on_its_type", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_globals.jai");
            eng->execute_file_source("D:/virtual/retype_rule/user.jai",
                "import \"" + a + "\"; int pair(int a, int b) { return a * 100 + b; } int probe() { return pair(MOB_X[0], MOB_Y[0]); }");
            check_eq(static_cast<script_int>(110), eng->execute("probe()").as_int());
            eng->execute_file_source(a, retyping_a);
            check_eq(static_cast<script_int>(107), eng->execute("probe()").as_int(), "MOB_X[0] is taken before MOB_Y[0] writes it");
        });

        // The line between a running frame that only reads the retyped global and one whose code took an ordering decision on its old
        // type: a frame that reads it lets the reload apply and finishes on its old body, reading what the global holds now
        test("a_reload_that_retypes_a_global_a_running_function_only_reads_applies", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_read_globals.jai");
            std::string refused;
            eng->add_function("reload_globals", [&]() {
                try { eng->execute_file_source(a, retyping_a); } catch (const std::exception& e) { refused = e.what(); }
            });
            eng->execute_file_source("D:/virtual/retype_rule/read_user.jai",
                "import \"" + a + "\"; int probe() { int before = MOB_Y[0]; reload_globals(); int after = MOB_Y[0]; return before * 100 + after; }");
            check_eq(static_cast<script_int>(1007), eng->execute("probe()").as_int(), "refused: " + refused);
            check_eq(std::string(), refused);
            check_eq(static_cast<script_int>(99), eng->execute("MOB_X[0]").as_int(), "the new MOB_Y's operator[] ran");
        });

        // ...and a frame whose call took pair's first argument after the second because MOB_Y[0] ran nothing: the declaration raises and
        // declares nothing, the reload's earlier statements stand; once no such frame is live the reload applies
        test("a_reload_that_retypes_a_global_a_running_function_relied_on_is_refused", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_live_globals.jai");
            std::string refused;
            eng->add_function("reload_globals", [&]() {
                try { eng->execute_file_source(a, retyping_a); } catch (const std::exception& e) { refused = e.what(); }
            });
            eng->execute_file_source("D:/virtual/retype_rule/live_user.jai",
                "import \"" + a + "\"; int pair(int a, int b) { return a * 100 + b; } int plain() { return pair(MOB_X[0], MOB_Y[0]); } "
                "int probe() { int before = pair(MOB_X[0], MOB_Y[0]); reload_globals(); return before + pair(MOB_X[0], MOB_Y[0]); }");
            check_eq(static_cast<script_int>(110), eng->execute("plain()").as_int());
            check_eq(static_cast<script_int>(220), eng->execute("probe()").as_int(), "refused: " + refused);
            check_true(refused.find("Cannot retype 'MOB_Y' from array<int> to Y while 'probe' runs") != std::string::npos, "refused: " + refused);
            check_eq(static_cast<script_int>(10), eng->execute("MOB_Y[0]").as_int(), "the refused declaration declared nothing");
            eng->execute_file_source(a, retyping_a);
            check_eq(static_cast<script_int>(107), eng->execute("plain()").as_int(), "applied with no such frame live");
        });

        // A textual include runs under the includer's unit: its declaration of the includer's global with another type writes that
        // global in place, and the includer's function compiled against the old type compiles again
        test("a_textual_include_that_retypes_the_includers_global_recompiles_its_functions", [&]() {
            auto eng = make_engine();
            const std::filesystem::path inc = jai::foundry::test_temp_directory() / "retype_rule_include.jai";
            std::ofstream(inc, std::ios::binary | std::ios::trunc) << "class Y { int operator[](int i) { GX[0] = 99; return 7; } } Y GY = Y();";
            eng->execute_file_source("D:/virtual/retype_rule/includer.jai",
                "array<int> GX = [1]; array<int> GY = [10]; int pair(int a, int b) { return a * 100 + b; } int probe() { return pair(GX[0], GY[0]); } "
                "int first = probe(); include \"" + inc.generic_string() + "\"; int second = probe();");
            check_eq(static_cast<script_int>(110), eng->execute("first").as_int());
            check_eq(static_cast<script_int>(107), eng->execute("second").as_int(), "GX[0] is taken before GY[0] writes it");
        });

        // A class reload that retypes a field: a subclass's method the reload leaves as it was, compiled against the old type, compiles again
        // (the first argument is an element that is an array, which the callee would otherwise copy only at the bind)
        test("a_class_reload_that_retypes_a_field_recompiles_the_methods_that_relied_on_its_type", [&]() {
            auto eng = make_engine();
            eng->execute("class K { array<array<int>> xs = [[1]]; array<int> ys = [10]; } int pair(array<int> a, int b) { return a[0] * 100 + b; } "
                         "class D : K { int probe() { return pair(xs[0], ys[0]); } } var the_k = D();");
            check_eq(static_cast<script_int>(110), eng->execute("the_k.probe()").as_int());
            eng->execute("class Y { int operator[](int i) { the_k.xs[0][0] = 99; return 7; } } class K { array<array<int>> xs = [[1]]; Y ys = Y(); }");
            check_eq(static_cast<script_int>(107), eng->execute("the_k.probe()").as_int(), "xs[0] is taken before ys[0] writes it");
        });

        // A field a class drops while its base declares one of another type is retyped to the base's: what relied on the old type and is
        // suspended refuses the reload, and once it has ended the reload applies
        test("a_class_reload_that_uncovers_a_bases_field_of_another_type_retypes_it", [&]() {
            auto eng = make_engine();
            const std::string probe = "int probe() { return pair(XS[0], ys[0]); } coroutine int steps() { yield pair(XS[0], ys[0]); yield pair(XS[0], ys[0]); } }";
            eng->execute("array<int> XS = [1]; class Y { int operator[](int i) { XS[0] = 99; return 7; } } int pair(int a, int b) { return a * 100 + b; } "
                         "class K { Y ys = Y(); } class D : K { array<int> ys = [10]; " + probe + " D d; auto h = d.steps();");
            check_eq(static_cast<script_int>(110), eng->execute("h.next()").as_int());
            std::string refused;
            try { eng->execute("class D : K { " + probe); } catch (const std::exception& e) { refused = e.what(); }
            check_true(refused.find("Cannot retype 'D.ys' from array<int> to Y while 'steps' runs") != std::string::npos, "refused: " + refused);
            check_eq(static_cast<script_int>(110), eng->execute("h.next()").as_int(), "the refused declaration changed nothing");
            eng->execute("h = null;");
            eng->execute("class D : K { " + probe);
            check_eq(static_cast<script_int>(107), eng->execute("d.probe()").as_int(), "XS[0] is taken before ys[0] writes it");
        });

        // A file reloaded by code without a frame of its own (a coroutine's body, a field's initializer) defines its functions again as any reload does
        test("a_reload_from_inside_a_coroutine_or_a_field_initializer_applies", [&]() {
            struct row { const char* held; const char* run; };
            for (const row& r : {row{"coroutine int steps() { yield again() + one(); yield one(); }", "auto h = steps(); h.next() * 100 + h.next()"},
                                 row{"class K { static coroutine int steps() { yield again() + one(); yield one(); } }", "auto h = K::steps(); h.next() * 100 + h.next()"},
                                 row{"class K { int a = again() + one(); int b = one(); }", "K k; k.a * 100 + k.b"}}) {
                auto eng = make_engine();
                const std::string file = "D:/virtual/inside_reload/module.jai";
                eng->add_function("again", [&eng, &file, text = std::string(r.held)]() -> script_int {
                    eng->execute_file_source(file, "int one() { return 2; } " + text);
                    return 10;
                });
                eng->execute_file_source(file, "int one() { return 1; } " + std::string(r.held));
                check_eq(static_cast<script_int>(1202), eng->execute(r.run).as_int(), r.run);
            }
        });

        // While a base's constructor runs, the object has no place for a field the base lacks: a reload that moves fields waits for it, one that keeps them applies
        test("a_class_that_moves_fields_is_not_declared_again_while_a_base_of_its_object_is_constructed", [&]() {
            struct row { const char* held; const char* after; const char* refused; int first; int then; };
            const std::string text = "' again while an object of 'D' is being constructed";
            const char* const by_field = "class K { int a = again(); } class D : K { int b = 7; int c = 1; }";
            const char* const by_body = "class K { int a = 0; K() { a = 4; again(); a += 6; } } class D : K { int b = 7; }";
            const char* const second = "class U { int u = 1; } class K { int a = 0; K() { a = 4; again(); a += 6; } } class D : U, K { int b = 7; }";
            for (const row& r : {row{by_field, "class K { int x = 1; int a = 5; } class D : K { int b = 8; int c = 1; }", "K", 1007, 508},
                                 row{by_field, "class K { string a = \"5\"; }", "K", 1007, 0},
                                 row{by_field, "class D : K { int b = 8; int c = 1; int e = 5; }", "D", 1007, 1008},
                                 row{by_field, "class D : K { int b = 8; }", "D", 1007, 1008},
                                 row{by_field, "class D : K { int b = 8; string c = \"x\"; }", "D", 1007, 1008},
                                 row{by_field, "class D { int a = 5; int b = 8; int c = 1; }", "D", 1007, 508},
                                 row{by_field, "var inner = D(); class K { int a = 5; int x = 1; }", "K", 1007, 507},
                                 row{by_body, "class K { int a = 5; int x = 1; }", "K", 1007, 507},
                                 row{second, "class K { int a = 5; int x = 1; }", "K", 1007, 507},
                                 row{"class K { int z = 1; int a = again(); } class D : K { int b = 7; }", "class K { int a = 5; }", "K", 1007, 507},
                                 row{"class L { int a = again(); } class K : L { int k = 2; } class D : K { int b = 7; }", "class K : L { int k = 3; int x = 1; }", "K", 1007, 1007},
                                 row{"class K { int a = 0; K() { seen = this; a = again(); } } shared_ptr<K> seen; class D : K { int b = 7; }", "seen.a = 3; class K { int a = 5; int x = 1; }", "K", 1007, 507},
                                 row{"class K { int a = again(); int b = 7; } class D : K { }", "class D : K { int c = 5; }", "D", 1007, 1007},
                                 row{"class K { int a = again(); int b = 7; } class D : K { }", "class K { int x = 1; int a = 5; int b = 8; }", "", 1007, 508},   // no field of its own
                                 row{by_field, "class K { int a = 5; }", "", 1007, 507},
                                 row{by_field, "class D : K { int c = 1; int b = 7; static int q = 3; int m() { return q; } }", "", 1007, 1007},   // the order moves nothing
                                 row{by_body, "class D : K { int b = 8; }", "", 1008, 1008},   // its own initializers had not begun
                                 row{second, "class D : U, K { int b = 8; }", "", 1008, 1008},
                                 row{second, "class K { int a = 5; }", "", 1007, 507}}) {
                auto eng = make_engine();
                std::string refused;
                bool reloading = false;
                eng->add_function("again", [&]() -> script_int {
                    if (std::exchange(reloading, true)) { return 10; }
                    try { eng->execute(r.after); } catch (const std::exception& e) { refused = e.what(); }
                    reloading = false;
                    return 10;
                });
                const std::string label = std::string(r.held) + " -> " + r.after;
                eng->execute(std::string(r.held) + " int made() { auto d = make_shared<D>(); return int(d.a) * 100 + d.b; }");
                check_eq(static_cast<script_int>(r.first), eng->execute("made()").as_int(), label + ": " + refused);
                check_true(*r.refused ? refused.find("Cannot declare '" + std::string(r.refused) + text) != std::string::npos : refused.empty(), label + ": " + refused);
                if (*r.refused) { check_eq(static_cast<script_int>(r.first), eng->execute("made()").as_int(), label + ": the class is as it was"); }
                if (r.then == 0) { continue; }
                eng->execute(r.after);
                check_eq(static_cast<script_int>(r.then), eng->execute("made()").as_int(), label + ": once it is built");
            }
        });

        // A level whose initializers have not begun when its class is declared again takes them as they are when it begins, its constructor's own list among them
        test("a_level_not_begun_takes_the_initializers_of_its_class_declared_again", [&]() {
            struct row { const char* held; const char* after; const char* run; const char* first; const char* then; };
            const char* const plain = "class D : K { int b = 7; int c = one(); }";
            const char* const over = "class D : K { int b = 7; int c = one(); } class E : D { int e = one(); int f = 3; }";
            const char* const listed = "class D : K { int b = say(\"b\", 7); int c = say(\"c\", 1); int e = say(\"e\", 2); D(int k) : c(say(\"C\", k)), e(say(\"Q\", k)) { log += \"|\"; } }";
            const char* const loop = "class D : K { int b = 7; int c = one(); int s = 0; D(int k) { for (int i = 0; i < 40; ++i) { s += i * b + k; } } }";
            const char* const passed = "class D : J { int b = 7; int c = one(); D(int k) : J(tell(k)) {} }";
            const char* const by_default = "class D : P { int b = 7; int c = one(); int g = 0; D(int k = tell(3)) { g = k; } }";
            const char* const show = "D d; `${d.a} ${d.b} ${d.c}`";
            const char* const show_e = "E d; `${d.a} ${d.b} ${d.c} ${d.e} ${d.f}`";
            for (const row& r : {row{plain, "class D : K { int b = 8; int c = 100; }", show, "5 8 100", "5 8 100"},
                                 row{plain, "class D : K { int b = 8; int c = 100; }", "auto d = make_shared<D>(); `${d.a} ${d.b} ${d.c}`", "5 8 100", "5 8 100"},
                                 row{"class D : K { int b = one(); int c = 7; }", "class D : K { int b = 100; int c = 8; }", show, "5 100 8", "5 100 8"},
                                 row{plain, "class D : K { int b = one() + 40; int c = b + 1; }", show, "5 41 42", "5 41 42"},
                                 row{"class D : K { int b = 7; int c = 1; }", "class D : K { int b = 8; int c = 100; }", show, "5 8 100", "5 8 100"},
                                 row{"class D : K { int b = 7; int c = 1; }", "class D : K { int b = one() + 1; int c = b + 1; }", show, "5 2 3", "5 2 3"},
                                 row{plain, "class D : K { int b; int c; }", show, "5 0 0", "5 0 0"},
                                 row{"class D : K { int b; int c = one(); }", "class D : K { int b = 8; int c; }", show, "5 8 0", "5 8 0"},
                                 row{over, "class D : K { int b = 8; int c = 100; }", show_e, "5 8 100 1 3", "5 8 100 1 3"},
                                 row{over, "class E : D { int e = 50; int f = one() + 50; }", show_e, "5 7 1 50 51", "5 7 1 50 51"},
                                 row{over, "class D : K { int b = 8; int c = 100; } class E : D { int e = 50; int f = one() + 50; }", show_e, "5 8 100 50 51", "5 8 100 50 51"},
                                 row{"class U { int u = one(); U() { log += \"U\"; } } class D : K, U { int b = 7; int c = one(); }", "class D : K, U { int b = 8; int c = 100; }",
                                     "D d; `${d.a} ${d.u} ${d.b} ${d.c} ${log}`", "5 1 8 100 U", "5 1 8 100 U"},
                                 row{"class U { int u = one(); } class D : U, K { int b = 7; int c = one(); }", "class D : U, K { int b = 8; int c = 100; }",
                                     "D d; `${d.a} ${d.u} ${d.b} ${d.c}`", "5 1 8 100", "5 1 8 100"},
                                 row{"class D : K { int b = 7; int c = one(); int s = 0; D(int k) { s = b + c + k; } }", "class D : K { int b = 8; int c = 100; int s = 0; D(int k) { s = -1; } }",
                                     "D d(1000); `${d.a} ${d.b} ${d.c} ${d.s}`", "5 8 100 1108", "5 8 100 -1"},
                                 row{listed, "class D : K { int b = say(\"B\", 8); int c = say(\"Z\", 100); int e = say(\"E\", 3); D(int k) : c(5) {} }",
                                     "D d(9); `${d.a} ${d.b} ${d.c} ${d.e} ${log}`", "5 8 9 9 BCQ|", "5 8 5 3 BE"},
                                 row{listed, "class D : K { int e = say(\"E\", 3); int c = say(\"Z\", 100); int b = say(\"B\", 8); D(int k) : c(5) {} }",
                                     "D d(9); `${d.a} ${d.b} ${d.c} ${d.e} ${log}`", "5 8 9 9 QCB|", "5 8 5 3 EB"},
                                 row{loop, "class D : K { int b = 8; int c = [=](int q) { return q * 2; }(b); int s = 1; D(int k) {} }",
                                     "D d(1); `${d.a} ${d.b} ${d.c} ${d.s}`", "5 8 16 6281", "5 8 16 1"},
                                 row{passed, "class D : J { int b = 8; int c = 100; D(int k) : J(1) {} }", "D d(33); `${d.a} ${d.b} ${d.c}`", "33 8 100", "1 8 100"},
                                 row{passed, "class D : J, V { int b = 8; int c = 100; D(int k) : J(1) {} }", "D d(33); `${d.a} ${d.b} ${d.c} ${log}`", "33 8 100 V", "1 8 100 V"},
                                 row{passed, "class D { int a = 4; int b = 8; int c = 100; D(int k) {} }", "D d(33); `${d.b} ${d.c}`", "8 100", "8 100"},
                                 row{by_default, "class D : P { int b = 8; int c = 100; int g = 0; D(int k = 4) {} }", "D d; `${d.a} ${d.b} ${d.c} ${d.g}`", "2 8 100 3", "2 8 100 0"}}) {
                auto eng = make_engine();
                bool armed = true;
                eng->add_function("again", [&]() { if (std::exchange(armed, false)) { eng->execute(std::string("[[warn_mode]];") + r.after); } });
                eng->execute(std::string("[[warn_mode]]; string log = \"\"; int one() { return 1; } int say(string s, int v) { log += s; return v; } int tell(int v) { again(); return v; } "
                                         "class K { int a = 0; K() { a = 5; again(); } } class J { int a = 0; J(int x) { a = x; } } class P { int a = 2; } class V { V() { log += \"V\"; } } ") + r.held);
                const std::string made = std::string("(function() -> string { [[warn_mode]]; ") + std::string(r.run).insert(std::string(r.run).rfind("; `") + 2, "return ") + "; })()";
                const std::string label = std::string(r.held) + " -> " + r.after;
                check_eq(std::string(r.first), eng->execute(made).to_string(), label);
                eng->execute("log = \"\";");
                check_eq(std::string(r.then), eng->execute(made).to_string(), label + ": once it is built");
            }
        });

        // The construction goes on with the initializers it began with, whatever class its own initializer's reload declares
        test("a_construction_whose_initializer_reloads_its_class_ends_as_it_began", [&]() {
            for (const char* again : {"class K { int b = 9; int a = 8; }", "class K { string z = \"z\"; int a = again(); int b = a + 1; }", "class K { int a = 8; int c = 7; int b = 9; }"}) {
                auto eng = make_engine();
                eng->add_function("again", [&eng, again, armed = std::make_shared<bool>(true)]() -> script_int {
                    if (std::exchange(*armed, false)) { eng->execute(again); }
                    return 10;
                });
                eng->execute("class K { int a = again(); int b = a + 1; } class D : K { int c = b + 1; }");
                check_eq(static_cast<script_int>(1011), eng->execute("K k; k.a * 100 + k.b").as_int(), again);
            }
        });

        test("a_refused_field_reload_names_what_the_field_becomes", [&]() {
            struct row { const char* base; const char* q; const char* becomes; const char* after; };
            for (const row& r : {row{"", "", "no field", "4"}, row{"", "var q = 5;", "var", "4"}, row{"", "int q = 5; int _get_q() { return 70; }", "int with a user accessor", "4"},
                                 row{"int q = 20;", "", nullptr, "4"}, row{"var q = 20;", "", "var", "4"}, row{"", "float q = 5.0;", nullptr, "4.0"}}) {
                auto eng = make_engine();
                const std::string steps = "coroutine string steps() { for (int i = 0; i < 3; ++i) { try { s_ = `${q / 2}`; } catch (e) { s_ = `${e}`; } yield s_; } } }";
                const std::string named = std::string(r.base) + "|" + r.q;
                eng->execute("class B { " + std::string(r.base) + " } class C : B { string s_ = \"\"; int q = 8; " + steps + " C c; auto h = c.steps();");
                check_eq(std::string("4"), eng->execute("h.next()").as_string(), named);
                const std::string reload = "class C : B { string s_ = \"\"; " + std::string(r.q) + " " + (*r.q || *r.base ? steps : "}");
                std::string refused;
                try { eng->execute(reload); } catch (const std::exception& e) { refused = e.what(); }
                const std::string text = r.becomes ? "Cannot retype 'C.q' from int to " + std::string(r.becomes) + " while 'steps' runs" : "";
                check_true(text.empty() ? refused.empty() : refused.find(text) != std::string::npos, named + ": " + refused);
                check_eq(std::string(r.after), eng->execute("h.next()").as_string(), named);
            }
        });

        // An auto local deduced from a program variable or a field (an alias, an element of one) holds its type under the same rule: the
        // code that trusted it compiles again after a retype, and a running frame that relied on it refuses the retype
        test("a_reload_that_retypes_a_global_recompiles_the_code_an_auto_alias_of_it_relied_on", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_alias_globals.jai");
            eng->execute_file_source("D:/virtual/retype_rule/alias_user.jai",
                "import \"" + a + "\"; int pair(int a, int b) { return a * 100 + b; } int probe() { auto& y = MOB_Y; return pair(MOB_X[0], y[0]); }");
            check_eq(static_cast<script_int>(110), eng->execute("probe()").as_int());
            eng->execute_file_source(a, retyping_a);
            check_eq(static_cast<script_int>(107), eng->execute("probe()").as_int(), "MOB_X[0] is taken before y[0] writes it");
        });
        // A global another function binds a reference to lives in a cell box; code reading it by name holds its fact the same, under the
        // same rule
        test("a_reload_that_retypes_a_boxed_global_recompiles_the_code_that_read_it_by_name", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_boxed_globals.jai");
            eng->execute_file_source("D:/virtual/retype_rule/boxed_user.jai",
                "import \"" + a + "\"; int pair(int a, int b) { return a * 100 + b; } int alias_it() { auto& y = MOB_Y; return y.size(); } "
                "int probe() { return pair(MOB_X[0], MOB_Y[0]); }");
            check_eq(static_cast<script_int>(3), eng->execute("alias_it()").as_int());
            check_eq(static_cast<script_int>(110), eng->execute("probe()").as_int());
            eng->execute_file_source(a, retyping_a);
            check_eq(static_cast<script_int>(107), eng->execute("probe()").as_int(), "MOB_X[0] is taken before MOB_Y[0] writes it");
        });
        test("a_reload_that_retypes_a_global_recompiles_the_code_an_auto_element_of_it_relied_on", [&]() {
            auto eng = make_engine();
            const std::filesystem::path a = jai::foundry::test_temp_directory() / "retype_rule_element_globals.jai";
            std::ofstream(a, std::ios::binary | std::ios::trunc) << "array<int> MOB_X = [1, 2, 3]; array<array<int>> MOB_R = [[10, 20]];";
            eng->execute_file_source("D:/virtual/retype_rule/element_user.jai",
                "import \"" + a.generic_string() + "\"; int pair(int a, int b) { return a * 100 + b; } "
                "int probe() { auto& row = MOB_R[0]; return pair(MOB_X[0], row[0]); }");
            check_eq(static_cast<script_int>(110), eng->execute("probe()").as_int());
            eng->execute_file_source(a.generic_string(),
                "class Y { int operator[](int i) { MOB_X[0] = 99; return 7; } } array<int> MOB_X = [1, 2, 3]; array<Y> MOB_R = [Y()];");
            check_eq(static_cast<script_int>(107), eng->execute("probe()").as_int(), "MOB_X[0] is taken before row[0] writes it");
        });
        test("a_reload_that_retypes_a_global_a_running_function_relied_on_through_an_auto_alias_is_refused", [&, retyping_a, globals_module]() {
            auto eng = make_engine();
            const std::string a = globals_module("retype_rule_alias_live_globals.jai");
            std::string refused;
            eng->add_function("reload_globals", [&]() {
                try { eng->execute_file_source(a, retyping_a); } catch (const std::exception& e) { refused = e.what(); }
            });
            eng->execute_file_source("D:/virtual/retype_rule/alias_live_user.jai",
                "import \"" + a + "\"; int pair(int a, int b) { return a * 100 + b; } "
                "int probe() { auto& y = MOB_Y; int before = pair(MOB_X[0], y[0]); reload_globals(); return before + pair(MOB_X[0], y[0]); }");
            check_eq(static_cast<script_int>(220), eng->execute("probe()").as_int(), "refused: " + refused);
            check_true(refused.find("Cannot retype 'MOB_Y' from array<int> to Y while 'probe' runs") != std::string::npos, "refused: " + refused);
        });
        test("a_class_reload_that_retypes_a_field_recompiles_the_methods_an_auto_alias_of_it_relied_on", [&]() {
            auto eng = make_engine();
            eng->execute("class K { array<array<int>> xs = [[1]]; array<int> ys = [10]; } int pair(array<int> a, int b) { return a[0] * 100 + b; } "
                         "class D : K { int probe() { auto& y = ys; return pair(xs[0], y[0]); } } var the_k = D();");
            check_eq(static_cast<script_int>(110), eng->execute("the_k.probe()").as_int());
            eng->execute("class Y { int operator[](int i) { the_k.xs[0][0] = 99; return 7; } } class K { array<array<int>> xs = [[1]]; Y ys = Y(); }");
            check_eq(static_cast<script_int>(107), eng->execute("the_k.probe()").as_int(), "xs[0] is taken before y[0] writes it");
        });

        // The host running a file an import loaded runs that module's unit: its declarations replace the module's (a const that is
        // no longer const takes stores, a function's new body is what its callers reach), and the import it was loaded by sees it
        // current (docs/site/embedding/07-hot-reload.html, the reload a host's run of a file is)
        const auto write_module = [](const std::filesystem::path& a_path, const std::string& a_text) {
            std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text;
            std::filesystem::last_write_time(a_path, std::filesystem::last_write_time(a_path) + std::chrono::seconds(2));
        };
        // A module rewritten at the same length within the file system's tick of the load that read it keeps its stamp: the engine tells
        // the versions apart by their bytes (the tick is pinned by setting each version's time back to the first one's)
        test("a_same_length_rewrite_in_the_tick_of_its_load_is_imported_again", [&]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "racy_stamp_module.jai";
            const auto write = [&](int version) { std::ofstream(m, std::ios::binary | std::ios::trunc) << "int racy_version() { return " << version << "; }\n"; };
            const std::string import_line = "import \"" + m.generic_string() + "\";";
            write(1);
            const auto tick = std::filesystem::last_write_time(m);
            eng->execute(import_line);
            std::string seen;
            for (int version = 2; version <= 9; ++version) {   // one digit: every version has the same length
                write(version);
                std::filesystem::last_write_time(m, tick);
                eng->execute(import_line);
                seen += std::to_string(eng->execute("racy_version()").as_int());
            }
            check_eq(std::string("23456789"), seen);
        });

        test("execute_file_of_an_imported_path_replaces_the_modules_declarations", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "execfile_unit_module.jai";
            write_module(m, "const int K = 3; int twice() { return K * 2; }");
            const std::filesystem::path u = jai::foundry::test_temp_directory() / "execfile_unit_user.jai";
            write_module(u, "import \"" + m.generic_string() + "\"; int use() { return twice(); }");
            eng->execute_file(u.generic_string());
            check_eq(static_cast<script_int>(6), eng->execute("use()").as_int());
            write_module(m, "int K = 3; int twice() { return K * 3; }");
            eng->execute_file(m.generic_string());
            check_eq(static_cast<script_int>(9), eng->execute("use()").as_int(), "the importer's next call takes the new body");
            std::string stored;
            try { eng->execute("K = 7;"); stored = std::to_string(eng->execute("K").as_int()); } catch (const std::exception& e) { stored = e.what(); }
            check_eq(std::string("7"), stored, "K is no longer const");
            check_eq(static_cast<script_int>(21), eng->execute("use()").as_int());
        });

        // ...and the import record is the module's: an import after the host's run re-runs nothing until the file changes again
        test("an_import_after_execute_file_of_its_path_runs_nothing_new", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            int runs = 0;
            eng->add_function("module_ran", [&]() { ++runs; });
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "execfile_unit_counted.jai";
            write_module(m, "module_ran(); int VALUE = 1;");
            eng->execute("import \"" + m.generic_string() + "\";");
            check_eq(1, runs);
            write_module(m, "module_ran(); int VALUE = 2;");
            eng->execute_file(m.generic_string());
            check_eq(2, runs);
            eng->execute("import \"" + m.generic_string() + "\";");
            check_eq(2, runs, "the import finds the module as the host's run left it");
            check_eq(static_cast<script_int>(2), eng->execute("VALUE").as_int());
        });

        // A store the checker could not resolve (under [[warn_mode]], a name a computed import declares later) reads the name's const mark
        // where it runs: a const another unit declared refuses it as one the program declares does, in a function compiled after the
        // import and in the top level compiled before it; once the module declares the name plain again, the same stores take
        test("a_store_no_check_resolved_reads_the_const_mark_of_the_name_it_finds", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "unresolved_const_module.jai";
            write_module(m, "const int K = 3;");
            eng->execute("[[warn_mode]];\nstring path = \"" + m.generic_string() + "\";\nstring log = \"\";\n"
                         "void run(int n) { for (int i = 0; i < n; ++i) { try { K = i; log += `k${K}`; } catch (e) { log += \"c\"; } } }\n"
                         "import(path);\nrun(3);\nstring top = \"\";\ntry { K = 9; top = `${K}`; } catch (e) { top = `${e}`; }");
            check_eq(std::string("ccc"), eng->execute("log").as<std::string>(), "a function compiled after the import");
            check_eq(std::string("Cannot assign to 'K': it is read-only"), eng->execute("top").as<std::string>(), "the top level compiled before it");
            check_eq(static_cast<script_int>(3), eng->execute("K").as_int());
            write_module(m, "int K = 3;");
            eng->execute("import(path);");
            eng->execute("log = \"\"; run(2);");
            check_eq(std::string("k0k1"), eng->execute("log").as<std::string>(), "the module's re-run declared K plain");
        });

        // A module's re-run that changes whether its variable is const judges the loaded units' writes again: a function compiled while it
        // was plain refuses the store once it is const, a graft of a writing function in a loop that runs across the re-run included, and
        // takes it again once a later re-run declares it plain. The user reads the module through a literal import, so the names resolve,
        // under [[warn_mode]], so the re-run's check of the loaded units reports its writes and applies
        test("a_rerun_that_makes_a_variable_const_or_plain_judges_the_loaded_writes_again", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "const_flip_module.jai";
            write_module(m, "int K = 1;");
            eng->add_function("flip_k", [&](const std::string& a_text) {
                write_module(m, a_text);
                try { eng->execute_file(m.generic_string()); return std::string(); } catch (const std::exception& e) { return std::string(e.what()); }
            });
            eng->execute_file_source("D:/virtual/const_flip/user.jai",
                "[[warn_mode]];\nimport \"" + m.generic_string() + "\";\n"
                "string w(int v) { try { K = v; return `${K}`; } catch (e) { return \"c\"; } }\n"
                "int bump() { try { ++K; return K; } catch (e) { return -1; } }\n"
                "void put(int v) { K = v; }\n"
                "string loop3() { string log = \"\"; for (int i = 0; i < 3; ++i) { try { put(i); log += \"s\"; } catch (e) { log += \"c\"; } if (i == 0) { log += flip_k(\"const int K = 1;\"); } } return log; }");
            check_eq(std::string("2"), eng->execute("w(2)").as<std::string>());
            check_eq(static_cast<script_int>(3), eng->execute("bump()").as_int());
            check_eq(std::string("scc"), eng->execute("loop3()").as<std::string>(), "the graft refuses once K is const");
            check_eq(std::string("c"), eng->execute("w(3)").as<std::string>());
            check_eq(static_cast<script_int>(-1), eng->execute("bump()").as_int());
            check_eq(static_cast<script_int>(1), eng->execute("K").as_int());
            check_eq(std::string(), eng->execute("flip_k(\"int K = 1;\")").as<std::string>());
            check_eq(std::string("4"), eng->execute("w(4)").as<std::string>(), "plain again");
        });

        // ...and is refused while code that runs holds such a write judged under the old answer (a function's frame, a program's top level):
        // the declaration declares nothing, every verdict stays as it was, and the re-run applies once no such code runs
        test("a_rerun_that_changes_constness_while_running_code_writes_the_name_is_refused", [&, write_module]() {
            auto flipping = [&](const std::filesystem::path& a_module, std::string& a_refused) {
                auto eng = make_engine();
                eng->import_recheck_interval(0);
                write_module(a_module, "int K = 1;");
                eng->add_function("flip_k", [&a_refused, &eng = *eng, a_module, write_module]() {
                    write_module(a_module, "const int K = 5;");
                    try { eng.execute_file(a_module.generic_string()); } catch (const std::exception& e) { a_refused = e.what(); }
                });
                return eng;
            };
            std::string refused;
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "const_flip_refused_module.jai";
            auto eng = flipping(m, refused);
            eng->execute_file_source("D:/virtual/const_flip/live_user.jai",
                "[[warn_mode]];\nimport \"" + m.generic_string() + "\";\nstring probe() { K = 2; flip_k(); K = 3; return `${K}`; }");
            check_eq(std::string("3"), eng->execute("probe()").as<std::string>(), "the frame's stores take as before");
            check_true(refused.find("Cannot change whether 'K' is const while 'probe' runs") != std::string::npos, "refused: " + refused);
            refused.clear();
            eng->execute("flip_k();");
            check_eq(std::string(), refused, "applied once no such code runs");
            check_eq(static_cast<script_int>(5), eng->execute("K").as_int());
            std::string stored;
            try { eng->execute("probe();"); } catch (const std::exception& e) { stored = e.what(); }
            check_true(stored.find("Cannot assign to 'K': it is read-only") != std::string::npos, stored);

            std::string top_refused;
            const std::filesystem::path m2 = jai::foundry::test_temp_directory() / "const_flip_refused_top_module.jai";
            auto top = flipping(m2, top_refused);
            top->execute("[[warn_mode]];\nimport \"" + m2.generic_string() + "\";\nK = 7;\nflip_k();\nK = 8;");
            check_true(top_refused.find("Cannot change whether 'K' is const while '<script>' runs") != std::string::npos, "refused: " + top_refused);
            check_eq(static_cast<script_int>(8), top->execute("K").as_int(), "the refused declaration declared nothing");
        });

        // A body that only uses a name through a var, as the const guard judges, compiles again when a re-run makes the name const: with a
        // writing operator declared from the start, and with the only writer arriving after the change
        test("a_use_through_a_var_compiled_before_its_name_became_const_is_judged", [&, write_module]() {
            const std::string plain = "class P { int n = 0; float operator*(float k) { return k; } }\n";
            const std::string writing = "class P { int n = 0; float operator*(float k) { n += 1; return k; } }\n";
            const std::string user = "[[warn_mode]];\nimport \"{0}\";\nstring g() { try { return `${K * 2.0}`; } catch (e) { return `${e}`; } }";
            for (int writer_first = 0; writer_first < 2; ++writer_first) {
                auto eng = make_engine();
                eng->import_recheck_interval(0);
                const std::filesystem::path m = jai::foundry::test_temp_directory() / ("const_use_later_module" + std::to_string(writer_first) + ".jai");
                write_module(m, (writer_first ? writing : plain) + "var K = P();");
                std::string text = user;
                text.replace(text.find("{0}"), 3, m.generic_string());
                eng->execute_file_source("D:/virtual/const_use_later/user" + std::to_string(writer_first) + ".jai", text);
                check_eq(std::string("2.0"), eng->execute("g()").as<std::string>(), "plain");
                write_module(m, (writer_first ? writing : plain) + "const var K = P();");
                eng->execute_file(m.generic_string());
                if (!writer_first) {
                    check_eq(std::string("2.0"), eng->execute("g()").as<std::string>(), "const with a reading operator");
                    write_module(m, writing + "const var K = P();");
                    eng->execute_file(m.generic_string());
                }
                const std::string judged = eng->execute("g()").as<std::string>();
                check_true(judged.find("Cannot call 'operator*' on 'K'") != std::string::npos, std::to_string(writer_first) + " judged: " + judged);
                check_eq(static_cast<script_int>(0), eng->execute("K.n").as_int(), "the const was never written");
            }
        });

        // A body that writes a name compiles again in place when a re-run makes the name const, and its use of the name through a var is
        // judged from then on: with a writing operator declared from the start, and with the only writer arriving after the change (the
        // body compiled again while no class could write, so the chunk its holders keep guards the use)
        test("a_use_through_a_var_in_a_body_compiled_again_for_a_const_change_is_judged", [&, write_module]() {
            const std::string plain = "class P { int n = 0; float operator*(float k) { return k; } }\n";
            const std::string writing = "class P { int n = 0; float operator*(float k) { n += 1; return k; } }\n";
            const std::string user = "[[warn_mode]];\nimport \"{0}\";\nbool w = false;\nstring g() { if (w) { K = P(); } try { return `${K * 2.0}`; } catch (e) { return `${e}`; } }";
            for (int writer_first = 0; writer_first < 2; ++writer_first) {
                auto eng = make_engine();
                eng->import_recheck_interval(0);
                const std::filesystem::path m = jai::foundry::test_temp_directory() / ("const_later_var_module" + std::to_string(writer_first) + ".jai");
                write_module(m, (writer_first ? writing : plain) + "var K = P();");
                std::string text = user;
                text.replace(text.find("{0}"), 3, m.generic_string());
                eng->execute_file_source("D:/virtual/const_later/var_user" + std::to_string(writer_first) + ".jai", text);
                check_eq(std::string("2.0"), eng->execute("g()").as<std::string>(), "plain");
                write_module(m, (writer_first ? writing : plain) + "const var K = P();");
                eng->execute_file(m.generic_string());
                if (!writer_first) {
                    check_eq(std::string("2.0"), eng->execute("g()").as<std::string>(), "const with a reading operator");
                    write_module(m, writing + "const var K = P();");
                    eng->execute_file(m.generic_string());
                }
                const std::string judged = eng->execute("g()").as<std::string>();
                check_true(judged.find("Cannot call 'operator*' on 'K'") != std::string::npos, std::to_string(writer_first) + " judged: " + judged);
                check_eq(static_cast<script_int>(0), eng->execute("K.n").as_int(), "the const was never written");
            }
        });

        // A refused change of const-ness takes back the judgment of every use through a var as well: a function whose writing operator on
        // the const reached through a var is judged when it runs keeps that judgment after a re-run that would make the name plain is refused
        test("a_refused_change_to_plain_leaves_a_use_through_a_var_judged", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::string writer = "class W { int n = 0; float operator*(float k) { n += 1; return k; } }\n";
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "const_flip_var_module.jai";
            write_module(m, writer + "const var K = W();");
            std::string refused;
            eng->add_function("unflip_k", [&]() {
                write_module(m, writer + "var K = W();");
                try { eng->execute_file(m.generic_string()); } catch (const std::exception& e) { refused = e.what(); }
            });
            eng->execute_file_source("D:/virtual/const_flip/var_user.jai",
                "[[warn_mode]];\nimport \"" + m.generic_string() + "\";\n"
                "string g() { try { return `${K * 2.0}`; } catch (e) { return `${e}`; } }\n"
                "string probe() { unflip_k(); if (K.n < 0) { float a = K * 1.0; } return \"ran\"; }");
            const std::string judged = eng->execute("g()").as<std::string>();
            check_true(judged.find("Cannot call 'operator*' on 'K'") != std::string::npos, "judged before: " + judged);
            check_eq(std::string("ran"), eng->execute("probe()").as<std::string>());
            check_true(refused.find("Cannot change whether 'K' is const while 'probe' runs") != std::string::npos, "refused: " + refused);
            const std::string after = eng->execute("g()").as<std::string>();
            check_true(after.find("Cannot call 'operator*' on 'K'") != std::string::npos, "judged after the refusal: " + after);
            check_eq(static_cast<script_int>(0), eng->execute("K.n").as_int(), "the const was never written");
        });

        // A reload its check rejects applies nothing, the verdicts of the loaded units' writes included: a function that stores to the
        // module's variable keeps storing after an edit that would have made the variable const fails the check
        test("a_rejected_reload_leaves_the_loaded_writes_judged_as_they_were", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "const_flip_rejected_module.jai";
            write_module(m, "int K = 1;");
            eng->execute_file_source("D:/virtual/const_flip/strict_user.jai",
                "import \"" + m.generic_string() + "\";\nstring w(int v) { try { K = v; return `${K}`; } catch (e) { return \"c\"; } }");
            check_eq(std::string("2"), eng->execute("w(2)").as<std::string>());
            write_module(m, "const int K = 1;");
            std::string rejected;
            try { eng->execute_file(m.generic_string()); } catch (const std::exception& e) { rejected = e.what(); }
            check_true(rejected.find("cannot assign to const 'K'") != std::string::npos, "rejected: " + rejected);
            check_eq(std::string("3"), eng->execute("w(3)").as<std::string>());
        });

        // A module's re-run that fails as it runs leaves the program's check tables as they were: a declaration the failure kept from running
        // (a const after the throw) is nothing a later unit's check reads, so the variable stays assignable, as it is
        test("a_rerun_that_fails_as_it_runs_leaves_no_declaration_it_did_not_run", [&, write_module]() {
            auto eng = make_engine();
            eng->import_recheck_interval(0);
            const std::filesystem::path m = jai::foundry::test_temp_directory() / "failed_rerun_module.jai";
            write_module(m, "int K = 1;");
            const std::string load = "import \"" + m.generic_string() + "\";";
            eng->execute(load);
            write_module(m, "throw \"stop\";\nconst int K = 2;");
            std::string failed;
            try { eng->execute(load); } catch (const std::exception& e) { failed = e.what(); }
            check_true(failed.find("stop") != std::string::npos, "failed: " + failed);
            std::string stored;
            try { eng->execute("K = 5;"); stored = std::to_string(eng->execute("K").as_int()); } catch (const std::exception& e) { stored = e.what(); }
            check_eq(std::string("5"), stored);
        });

        // A re-run of the same unit whose declaration without an initializer changes the variable's type keeps the value as cast<T>
        // converts it (a number widened or truncated toward zero, any value to its text); a value with no such conversion takes the type's
        // default. Every route that runs the unit again keeps it: the host's run of the file and an import that finds the file changed
        test("a_rerun_that_retypes_a_variable_without_an_initializer_keeps_its_value_by_the_cast_rule", [&, write_module]() {
            const std::string first = "class Crate { int n = 1; } int G = 6; float H = 6.5; float N = -6.5; int S = 42; array<int> A = [1, 2]; Crate C = Crate();";
            const std::string retyped = "class Crate { int n = 1; } float G; int H; int N; string S; string A; int C;";
            const std::string read = "`${G} ${reflect::type_of(G)} | ${H} ${reflect::type_of(H)} | ${N} | ${S} ${reflect::type_of(S)} | ${A} | ${C}`";
            const std::string expected = "6.0 float | 6 int | -6 | 42 string | " + std::string("[1, 2]") + " | 0";
            {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                const std::string path = (jai::foundry::test_temp_directory() / "rerun_retype_host.jai").generic_string();
                eng->execute_file_source(path, first);
                eng->execute_file_source(path, retyped);
                check_eq(expected, eng->execute(read).as<std::string>(), "the host's run of the file again");
                eng->execute_file_source(path, "float G; int H; int N; string S; string A; int C;");
                check_eq(expected, eng->execute(read).as<std::string>(), "a re-run that keeps each type keeps each value");
            }
            {
                auto eng = make_engine();
                jai::stdlib::register_all(*eng);
                eng->import_recheck_interval(0);
                const std::filesystem::path m = jai::foundry::test_temp_directory() / "rerun_retype_import.jai";
                write_module(m, first);
                eng->execute("void load_state() { import \"" + m.generic_string() + "\"; }\nload_state();");
                write_module(m, retyped);
                eng->execute("load_state();");
                check_eq(expected, eng->execute(read).as<std::string>(), "an import that finds the file changed");
            }
        });

        // Another unit's declaration of the name is a new variable (docs/site/guide/10-modules.html, Program-scope redeclarations): one
        // without an initializer starts at its type's default, and the code of the unit that declared the name first keeps reading its own
        test("another_units_declaration_without_an_initializer_is_a_new_variable_at_its_types_default", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(*eng);
            eng->execute("int P = 6; string own_p() { return `${P} ${reflect::type_of(P)}`; }");
            eng->execute("float P;");
            check_eq(std::string("6 int"), eng->execute("own_p()").as<std::string>(), "the first unit's code reads its own cell");
            check_eq(std::string("0.0 float"), eng->execute("`${P} ${reflect::type_of(P)}`").as<std::string>(), "a later unit reads the newest");
        });

        // The same text executed again is its unit run again: its declarations are the newest binding once more, so a variable another
        // unit declared since reads the re-run's value (a const too: the re-run declares it again)
        test("the_same_text_executed_again_is_the_newest_binding_of_its_names", [this]() {
            auto eng = make_engine();
            eng->execute("const int K = 1; int J = 1;");
            eng->execute("const int K = 2; int J = 2;");
            check_eq(std::string("2 2"), eng->execute("`${K} ${J}`").as<std::string>());
            eng->execute("const int K = 1; int J = 1;");
            check_eq(std::string("1 1"), eng->execute("`${K} ${J}`").as<std::string>(), "the first text's cells are the binding again");
            eng->execute("int L;");
            eng->execute("L = 5;");
            eng->execute("int L = 9;");
            eng->execute("int L;");
            check_eq(static_cast<script_int>(5), eng->execute("L").as_int(), "a re-run with no initializer keeps its own value and is the binding again");
        });

        // An object holds exactly the fields its class declares (guide 07-classes): a name a reload took away is refused at every store, at the site's
        // first one and at those its cache serves, while the hook still reads and writes the field
        test("a_field_a_reload_drops_takes_no_store", [this]() {
            const std::string program = R"(
                [[warn_mode]];
                class P { int x = 1; int k = 5; array<int> a = [3]; }
                class Q : P { void whole() { this.k = 9; } }
                void named(var& v) { v = 5; }
                P old; Q der; shared_ptr<P> h = make_shared<P>(); array<P> ps = [P()]; map<string, P> m; m["k"] = P();
                string three(function<void()> f) { string r = ""; for (int i = 0; i < 3; ++i) { try { f(); r += "ok;"; } catch (e) { r += to_string(e) + ";"; } } return r; }
                string local() { return three([]() { P o; o.k = 7; }); }
                string live() { return three([]() { old.k = 7; }); }
                string derived() { return three([]() { der.k = 7; }); }
                string whole() { return three([]() { der.whole(); }); }
                string handle() { return three([]() { h.k = 7; }); }
                string element() { return three([]() { ps[0].k = 7; }); }
                string entry() { return three([]() { m["k"].k = 7; }); }
                string text() { return three([]() { old.k = "s"; }); }
                string list() { return three([]() { old.a = [1, 2]; }); }
                string untyped() { return three([]() { var o = P(); o.k = 7; }); }
                string compound() { return three([]() { old.k += 1; }); }
                string ref() { return three([]() { var& r = old.k; r = 3; }); }
                string argument() { return three([]() { named(old.k); }); }
                string mirror() { return three([]() { reflect::set(old, "k", 7); }); }
                string mid(int n) { int took = 0; int refused = 0; P o; for (int i = 0; i < n; ++i) { try { o.k = i; took += 1; } catch (e) { refused += 1; } } return `${took} ${refused}`; }
            )";
            const auto thrice = [](const std::string& text) { return text + ";" + text + ";" + text + ";"; };
            const std::string p = thrice("Cannot assign to 'k': P has no such member"), q = thrice("Cannot assign to 'k': Q has no such member"), none = thrice("P has no member 'k'");
            const std::vector<std::pair<std::string, std::string>> doors = {
                {"local", p}, {"live", p}, {"derived", q}, {"whole", q}, {"handle", p}, {"element", p}, {"entry", p}, {"text", p}, {"untyped", p},
                {"list", thrice("Cannot assign to 'a': P has no such member")}, {"compound", none}, {"ref", none}, {"argument", none},
                {"mirror", thrice("reflect::set: 'P' has no member 'k'")}};
            for (const bool warm : {false, true}) {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->execute(program);
                if (warm) {
                    for (const auto& [name, refusal] : doors) { if (name != "text") { check_eq(std::string("ok;ok;ok;"), eng->execute(name + "();").to_string(), name + " before the reload"); } }
                    check_eq(std::string("300 0"), eng->execute("mid(300);").to_string());
                }
                eng->execute("[[warn_mode]]; class P { int x = 1; }");
                for (const auto& [name, refusal] : doors) { check_eq(refusal, eng->execute(name + "();").to_string(), name + (warm ? " at a site that stored" : " at a new site")); }
                check_eq(std::string("0 300"), eng->execute("mid(300);").to_string(), "a loop of stores");
                eng->execute("[[warn_mode]]; class P { int x = 1; int k = 8; }");
                check_eq(std::string("8 8"), eng->execute("`${old.k} ${der.k}`;").to_string(), "the field comes back at its initializer");
                check_eq(std::string("ok;ok;ok;"), eng->execute("live();").to_string(), "and takes stores");
                check_eq(std::string("7"), eng->execute("old.k;").to_string());
                std::string raised;
                try { eng->execute("[[warn_mode]]; class P { int x = 1; static int s = [1, 2][5]; }"); } catch (const std::exception& e) { raised = e.what(); }
                check_true(!raised.empty(), "a reload that raises");
                check_eq(std::string("ok;ok;ok;"), eng->execute("live();").to_string(), "a rejected reload drops nothing");
            }
        });

        test("a_hook_reads_and_writes_the_field_its_reload_drops", [this]() {
            auto eng = make_engine();
            eng->execute("[[warn_mode]]; string log = \"\"; class P { int x = 1; array<int> a = [3, 4]; } class Q : P { int y = 5; } P old; Q der; old.a = [5, 6];");
            eng->execute("[[warn_mode]]; class P { int x = 1; void hot_reload_migrate() { x = a[0] + this.a[1]; a = [7]; this.a.push(8); this.a[0] = 9; log += `${x} ${this.a};`; } }");
            check_eq(std::string("11 [9, 8];7 [9, 8];"), eng->execute("log;").to_string());
            check_eq(std::string("11 7"), eng->execute("`${old.x} ${der.x}`;").to_string());
            std::string raised;
            try { eng->execute("[[warn_mode]]; old.a = [1];"); } catch (const std::exception& e) { raised = e.what(); }
            check_true(raised.find("Cannot assign to 'a': P has no such member") != std::string::npos, raised);
        });

        // the slot a dropped field leaves holds nothing, so the class is judged by the fields it has, as a program loaded with it is
        test("a_dropped_field_says_nothing_about_its_class", [this]() {
            for (const bool dropped : {false, true}) {
                auto eng = make_engine();
                eng->execute(std::string("[[warn_mode]]; string log = \"\"; class Other { int y = 1; Other() {} Other(const Other& o) { y = o.y; } } class P { int x = 1; ") +
                             (dropped ? "array<int> a; " : "") + "P() {} ~P() { log += \"~P \"; } }\n"
                             "P give(P p) { return p; } string run() { log = \"\"; { P q = give(P()); log += \"| \"; } return log; }");
                if (dropped) { eng->execute("[[warn_mode]]; class P { int x = 1; P() {} ~P() { log += \"~P \"; } }"); }
                check_eq(std::string("| ~P "), eng->execute("run();").to_string(), "a parameter's return moves");
            }
            for (const bool dropped : {false, true}) {
                auto eng = make_engine();
                eng->execute(std::string("[[warn_mode]]; int counted = 0; class Loud { int z = 1; ~Loud() { counted += 1; } } class P { int x = 1; ") + (dropped ? "array<int> a; " : "") +
                             "} string run() { array<P> ps = [P(), P(), P()]; parallel_for (P& p : ps) { P q = p; q.x += 1; p.x = q.x; } return `${ps[0].x} ${ps[2].x} ${counted}`; }");
                if (dropped) { eng->execute("[[warn_mode]]; class P { int x = 1; }"); }
                check_eq(std::string("2 2 0"), eng->execute("run();").to_string(), "a parallel body copies the object");
            }
        });
    }
};

FOUNDRY_REGISTER(jai::foundry::tests::hot_reload_correctness_tests)

} // namespace jai::foundry::tests
