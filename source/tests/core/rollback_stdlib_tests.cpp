#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/stdlib/rollback.hpp>
#include <jaiscript/core/dynamic_binder.hpp>

#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class rollback_stdlib_tests : public suite {
public:
    rollback_stdlib_tests() : suite("RollbackStdlib") {}

    void forge_tests() override {
        test("register_rollback is opt-in and absent from register_all", []() {
            auto eng_default = make_engine();
            stdlib::register_all(*eng_default);
            check_true(!eng_default->has_function("snapshot"));
            check_true(!eng_default->is_type_registered("snapshot_scope"));
            bool threw_default = false;
            try {
                eng_default->execute("void f() { auto s = snapshot(); } f();");
            } catch (const std::exception&) {
                threw_default = true;
            }
            check_true(threw_default);

            auto eng_opt = make_engine();
            stdlib::register_all(*eng_opt);
            stdlib::register_rollback(*eng_opt);
            check_true(eng_opt->has_function("snapshot"));
            check_true(eng_opt->is_type_registered("snapshot_scope"));
            check_true(eng_opt->is_nodiscard_function("snapshot"));
        });

        test("Rule A script sandbox rolls back program state while keeping function locals and ring sliding", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);

            eng->execute(R"(
                int g = 10;
                array<int> arr = [1, 2, 3];
                namespace ns {
                    int v = 100;
                }
                class Counter {
                    static int total = 5;
                    int x = 0;
                    Counter(int v) { x = v; }
                }
                Counter c(7);

                string run_rule_a() {
                    int local_keep = 42;
                    {
                        auto s = snapshot();
                        g = 999;
                        arr.push(99);
                        ns::v = 888;
                        Counter::total = 777;
                        c.x = 666;
                        local_keep = 123;
                        // RAII auto-rollback on scope exit!
                    }
                    string r1 = to_string(g) + ":" + to_string(arr.size()) + ":" + to_string(ns::v) + ":" +
                                to_string(Counter::total) + ":" + to_string(c.x) + ":" + to_string(local_keep);

                    // Explicit release keeps mutations
                    {
                        auto s2 = snapshot();
                        g = 20;
                        if (!s2.active()) { return "BAD_ACTIVE"; }
                        s2.discard();
                        if (s2.active()) { return "BAD_INACTIVE"; }
                    }
                    string r2 = to_string(g);

                    // Sliding ring in function locals: release oldest, rewind to middle, resimulate
                    array<snapshot_scope> ring;
                    for (int f = 0; f < 6; ++f) {
                        if (ring.size() == 3) {
                            ring[0].discard();
                            ring.remove(0);
                        }
                        ring.push(snapshot());
                        g = g + 1;
                    }
                    // g is 26; ring has checkpoints before g=23, g=24, g=25
                    int before_rewind = g;
                    ring[0].rollback(); // rewinds to g=23
                    int after_rewind = g;
                    ring.clear();
                    return r1 + "|" + r2 + "|" + to_string(before_rewind) + "->" + to_string(after_rewind);
                }
            )");

            check_eq(eng->execute("run_rule_a();").as_string(), "10:3:100:5:7:123|20|26->23");
            check_eq(eng->get_variable("g").as_int(), 23);
        });

        test("Rule B refuses program namespace and static snapshot_scope while allowing locals and dynamic escapes", []() {
            const std::vector<std::pair<std::string, std::string>> bad_cases = {
                {"global typed", "snapshot_scope g = snapshot();"},
                {"global uninit", "snapshot_scope g;"},
                {"global array", "array<snapshot_scope> ring;"},
                {"global map", "map<string, snapshot_scope> m;"},
                {"global shared_ptr", "shared_ptr<snapshot_scope> p;"},
                {"global auto", "auto g = snapshot();"},
                {"global auto array literal", "auto ring = [snapshot()];"},
                {"namespace typed", "namespace ns { snapshot_scope g = snapshot(); }"},
                {"namespace array", "namespace ns { array<snapshot_scope> ring; }"},
                {"namespace auto", "namespace ns { auto g = snapshot(); }"},
                {"class static typed", "class C { static snapshot_scope s; }"},
                {"class static array", "class C { static array<snapshot_scope> ring; }"},
                {"class static auto", "class C { static auto s = snapshot(); }"},
                {"function static local typed", "void f() { static snapshot_scope s = snapshot(); }"},
                {"function static local auto", "void f() { static auto s = snapshot(); }"},
                {"warn_mode still refuses", "[[warn_mode]] snapshot_scope g = snapshot();"},
            };

            for (const auto& [label, code] : bad_cases) {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                bool caught = false;
                std::string msg;
                try {
                    eng->execute(code);
                } catch (const std::exception& ex) {
                    caught = true;
                    msg = ex.what();
                }
                check_true(caught, label + " should be refused");
                check_true(msg.find("snapshot_scope cannot be stored in a global, namespace, or static variable") != std::string::npos,
                           label + " error mismatch: " + msg);
            }

            // Allowed cases: top-level block local, dynamic var global escape, non-static object field
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(R"(
                    int x = 1;
                    {
                        auto s = snapshot();
                        x = 9;
                        s.rollback();
                    }
                )");
                check_eq(eng->get_variable("x").as_int(), 1);
            }
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(R"(
                    int x = 1;
                    var g = null;
                    class Box {
                        snapshot_scope held;
                    }
                    Box box;

                    void open_into_var() {
                        g = snapshot();
                        x = 50;
                    }
                    void open_into_field() {
                        box.held = snapshot();
                        x = 77;
                    }
                )");
                eng->execute("open_into_var();");
                check_eq(eng->get_variable("x").as_int(), 50);
                eng->execute("g.rollback();");
                check_eq(eng->get_variable("x").as_int(), 1);

                eng->execute("open_into_field();");
                check_eq(eng->get_variable("x").as_int(), 77);
                eng->execute("box.held.rollback();");
                check_eq(eng->get_variable("x").as_int(), 1);
            }
        });

        test("Rule C script rollback with references inline arrays methods coroutines destructors and parallel_for", []() {
            std::vector<std::string> log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);

            eng->add_function("rec", [&log](const std::string& s) { log.push_back(s); });

            eng->execute(R"(
                class Elem {
                    int id = 0;
                    Elem(int i) { id = i; }
                    ~Elem() { rec("~" + to_string(id)); }
                }
                class Vec2 {
                    int x = 0;
                    int y = 0;
                    Vec2(int a, int b) { x = a; y = b; }
                }

                array<int> nums = [10, 20, 30];
                array<Vec2> pts = [Vec2(1, 2), Vec2(3, 4)];
                array<Elem> elems = [Elem(1), Elem(2)];

                class Actor {
                    int hp = 100;
                    int self_rewind() {
                        auto s = snapshot();
                        hp = 1;
                        s.rollback();
                        return hp;
                    }
                }
                Actor hero;

                string test_ref_invalidation() {
                    auto s = snapshot();
                    int& r0 = nums[0];
                    r0 = 999;
                    nums.push(40);
                    int& r3 = nums[3];
                    s.rollback();
                    // r0 still points to surviving element 0 (restored to 10); r3 points past restored end and throws!
                    int live_v = r0;
                    string removed_err = "NONE";
                    try {
                        int bad = r3;
                        removed_err = to_string(bad);
                    } catch (var e) {
                        removed_err = "REMOVED";
                    }
                    return to_string(live_v) + ":" + removed_err;
                }

                int test_inline_cell_loop() {
                    auto s = snapshot();
                    int sum = 0;
                    for (int i = 0; i < pts.size(); ++i) {
                        pts[i].x = pts[i].x + 100;
                        sum = sum + pts[i].x;
                    }
                    s.rollback();
                    return pts[0].x * 10 + pts[1].x;
                }

                void test_dtor_twin() {
                    auto s = snapshot();
                    elems = [];
                    s.rollback();
                }

                coroutine gen_steps() {
                    yield 1;
                    yield 2;
                }
                var saved_co = null;
                bool test_coroutine_rollback() {
                    auto s = snapshot();
                    var co = gen_steps();
                    int first = co.next();
                    saved_co = co;
                    s.rollback();
                    // co created inside rolled-back scope must refuse resume
                    try {
                        co.next();
                        return false;
                    } catch (var e) {
                        return first == 1;
                    }
                }
            )");

            check_eq(eng->execute("hero.self_rewind();").as_int(), 100);
            check_eq(eng->execute("test_ref_invalidation();").as_string(), "10:REMOVED");
            check_eq(eng->execute("nums[0];").as_int(), 10);
            check_eq(eng->execute("nums.size();").as_int(), 3);
            check_eq(eng->execute("test_inline_cell_loop();").as_int(), 13);
            check_true(eng->execute("test_coroutine_rollback();").as_bool());

            // E-prime container drop + rollback resurrection + double life
            log.clear();
            eng->execute("test_dtor_twin();");
            // Both ~1 and ~2 ran at `elems = [];` inside scope, then elems was resurrected!
            check_eq(log.size(), size_t(2));
            check_eq(eng->execute("elems.size();").as_int(), 2);
            check_eq(eng->execute("elems[0].id;").as_int(), 1);
            check_eq(eng->execute("elems[1].id;").as_int(), 2);

            // parallel_for refuses snapshot(), rollback(), release(); but parallel_for INSIDE an open script sandbox succeeds!
            eng->execute(R"(
                array<int> par_data = [1, 2, 3, 4];
                int test_parallel_inside_snapshot() {
                    auto s = snapshot();
                    parallel_for (int& x : par_data) {
                        x = x * 10;
                    }
                    int mid = par_data[2];
                    s.rollback();
                    return mid * 100 + par_data[2];
                }
            )");
            check_eq(eng->execute("test_parallel_inside_snapshot();").as_int(), 3003);

            bool par_sandbox_refused = false;
            try {
                eng->execute(R"(
                    void bad_par() {
                        parallel_for (int& x : par_data) {
                            auto s = snapshot();
                            s.discard();
                            x = x + 1;
                        }
                    }
                    bad_par();
                )");
            } catch (const std::exception& ex) {
                par_sandbox_refused = std::string(ex.what()).find("jai::serial") != std::string::npos ||
                                      std::string(ex.what()).find("parallel") != std::string::npos;
            }
            check_true(par_sandbox_refused);
        });

        test("Rule D script structural change expires scope and throws on rollback", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("mutate_program", [e = eng.get()](const std::string& code) {
                e->execute(code);
            });

            eng->execute(R"(
                string test_rule_d() {
                    auto s = snapshot();
                    bool before = s.expired();
                    mutate_program("int late_global = 99;");
                    bool after = s.expired();
                    string err = "";
                    try {
                        s.rollback();
                    } catch (var e) {
                        err = to_string(e);
                    }
                    return (before ? "1" : "0") + ":" + (after ? "1" : "0") + ":" + err;
                }
                bool test_rule_d_destructor_safe() {
                    auto s = snapshot();
                    mutate_program("int another_late = 123;");
                    return s.expired();
                }
            )");

            const std::string res = eng->execute("test_rule_d();").as_string();
            check_true(res.rfind("0:1:", 0) == 0, "expected 0:1:<err>, got: " + res);
            check_true(res.find("Cannot rewind past a change to the program") != std::string::npos, "got: " + res);
            check_true(eng->execute("test_rule_d_destructor_safe();").as_bool());
        });

        test("serialization and engine::clone refuse snapshot_scope", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);

            eng->execute(R"(
                class Holder {
                    snapshot_scope s;
                }
                string check_ser_refusals() {
                    auto s = snapshot();
                    int ok = 0;
                    try { to_json(s); } catch (var e) { if (to_string(e).find("Cannot serialize a snapshot_scope") >= 0) ok += 1; }
                    try { to_json([s]); } catch (var e) { if (to_string(e).find("Cannot serialize a snapshot_scope") >= 0) ok += 1; }
                    Holder h;
                    h.s = s;
                    try { to_json(h); } catch (var e) { if (to_string(e).find("Cannot serialize a snapshot_scope") >= 0) ok += 1; }
                    try { to_binary(s); } catch (var e) { if (to_string(e).find("Cannot serialize a snapshot_scope") >= 0) ok += 1; }
                    try { to_binary([s]); } catch (var e) { if (to_string(e).find("Cannot serialize a snapshot_scope") >= 0) ok += 1; }
                    s.discard();
                    return to_string(ok);
                }
            )");
            check_eq(eng->execute("check_ser_refusals();").as_string(), "5");

            // engine::clone() refuses cloning a snapshot_scope stored in a dynamic global
            eng->execute("var leaked = null; void stash() { leaked = snapshot(); } stash();");
            bool clone_refused = false;
            try {
                (void)eng->clone([](engine& e) {
                    stdlib::register_all(e);
                    stdlib::register_rollback(e);
                });
            } catch (const std::exception& ex) {
                clone_refused = std::string(ex.what()).find("cannot clone a snapshot_scope") != std::string::npos;
            }
            check_true(clone_refused);
            eng->execute("leaked.discard();");
        });

        test("script sandbox fires rollback hooks and records hook re-entrancy errors", []() {
            std::vector<std::string> events;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);

            eng->add_function("ev", [&events](const std::string& s) { events.push_back(s); });

            eng->execute(R"(
                class Unit {
                    int id = 0;
                    int hp = 10;
                    Unit(int i, int h) { id = i; hp = h; }
                    void on_rollback_destroy() { ev("destroy:" + to_string(id)); }
                    void on_rollback_create() { ev("create:" + to_string(id)); }
                    void on_rollback_update(const Unit& prev) {
                        ev("update:" + to_string(id) + ":" + to_string(prev.hp) + "->" + to_string(hp));
                    }
                }

                class BadHook {
                    void on_rollback_destroy() {
                        auto nested = snapshot();
                        nested.discard();
                    }
                }

                array<Unit> units = [Unit(1, 10), Unit(2, 20)];
                array<BadHook> bads;

                string run_hooks() {
                    auto s = snapshot();
                    units[0].hp = 99;        // survivor modified -> on_rollback_update
                    units.remove(1);         // destroyed in scope -> on_rollback_create
                    units.push(Unit(3, 30)); // born in scope -> on_rollback_destroy
                    bads.push(BadHook());    // hook tries snapshot() -> caught & recorded on s
                    s.rollback();
                    return to_string(s.hook_error_count()) + "|" + s.last_hook_error();
                }
            )");

            const std::string err_info = eng->execute("run_hooks();").as_string();
            check_true(err_info.rfind("1|", 0) == 0, "expected 1 hook error, got: " + err_info);
            check_true(err_info.find("Cannot open, discard, or roll back a snapshot inside a rollback hook") != std::string::npos,
                       "unexpected hook error: " + err_info);

            // Verify order: destroy(3) before restore, then create(2) and update(1: 99->10) after restore
            bool saw_destroy = false, saw_create = false, saw_update = false;
            size_t idx_destroy = 999, idx_create = 999, idx_update = 999;
            for (size_t i = 0; i < events.size(); ++i) {
                if (events[i] == "destroy:3") { saw_destroy = true; idx_destroy = i; }
                if (events[i] == "create:2") { saw_create = true; idx_create = i; }
                if (events[i] == "update:1:99->10") { saw_update = true; idx_update = i; }
            }
            check_true(saw_destroy && saw_create && saw_update);
            check_true(idx_destroy < idx_create && idx_destroy < idx_update);

            // Script `throw` inside rollback hooks during script s.rollback() must NEVER escape
            // rollback() or kill the caller, and must record every hook failure identically to C++ rollback.
            std::vector<std::string> script_errors;
            eng->set_script_error_handler([&](const std::string& msg) { script_errors.push_back(msg); });
            eng->execute(R"(
                int g_val = 0;
                class Thrower {
                    int id = 0;
                    int v = 0;
                    Thrower(int i) { id = i; }
                    void on_rollback_destroy() { g_val = 777; if (id == 2) { throw "boom2"; } }
                    void on_rollback_update() { if (id == 1) { throw "upd1"; } }
                }
                array<Thrower> throwers = [Thrower(1)];
                string run_throwing_hooks() {
                    auto s = snapshot();
                    throwers[0].v = 9;
                    throwers.push(Thrower(2));
                    throwers.push(Thrower(3));
                    g_val = 5;
                    s.rollback();
                    return to_string(g_val) + ":" + to_string(throwers.size()) + ":" + to_string(throwers[0].v) +
                           ":" + to_string(s.hook_error_count()) + ":" + s.last_hook_error();
                }
                string run_throwing_hooks_during_outer_throw() {
                    try {
                        auto s = snapshot();
                        throwers[0].v = 42;
                        throwers.push(Thrower(2));
                        throw "outer_err";
                    } catch (var e) {
                        return to_string(e) + ":" + to_string(throwers.size()) + ":" + to_string(throwers[0].v);
                    }
                    return "missed";
                }
            )");
            const std::string throw_res = eng->execute("run_throwing_hooks();").as_string();
            check_true(throw_res.rfind("0:1:0:2:", 0) == 0, "expected 0:1:0:2:<err>, got: " + throw_res);
            check_true(throw_res.find("upd1") != std::string::npos, "expected upd1 in last_hook_error, got: " + throw_res);
            check_true(script_errors.empty(), "rollback hook throws must not spam script_error_handler");

            const std::string outer_res = eng->execute("run_throwing_hooks_during_outer_throw();").as_string();
            check_eq(outer_res, "outer_err:1:0");
            check_true(script_errors.empty(), "outer unwind hook throws must not spam script_error_handler");
        });

        test("script sandbox enforces execution and memory budgets and skips hooks on budget kill", []() {
            // 1. Memory cap prevents unbounded checkpoint stacking
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->memory_cap(256 * 1024);

                bool hit_cap = false;
                try {
                    eng->execute(R"(
                        array<int> big;
                        for (int i = 0; i < 4000; ++i) { big.push(i); }
                        void stack_scopes() {
                            array<snapshot_scope> scopes;
                            for (int k = 0; k < 200; ++k) {
                                scopes.push(snapshot());
                            }
                        }
                        stack_scopes();
                    )");
                } catch (const std::exception& ex) {
                    hit_cap = std::string(ex.what()).find("memory") != std::string::npos ||
                              std::string(ex.what()).find("Memory") != std::string::npos;
                }
                check_true(hit_cap, "stacking checkpoints must hit memory cap");
            }

            // 2. Execution budget stops sandbox/rollback loop and cannot be caught; hooks skipped on budget kill
            {
                int hook_calls = 0;
                bool caught_in_script = false;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execution_budget(0.05);

                eng->add_function("bump_hook", [&hook_calls]() { ++hook_calls; });
                eng->add_function("mark_caught", [&caught_in_script]() { caught_in_script = true; });

                bool budget_killed = false;
                try {
                    eng->execute(R"(
                        class Watch {
                            void on_rollback_destroy() { bump_hook(); }
                        }
                        array<Watch> ws;
                        void spin() {
                            try {
                                auto outer = snapshot();
                                ws.push(Watch());
                                while (true) {
                                    auto s = snapshot();
                                    s.rollback();
                                }
                            } catch (var e) {
                                mark_caught();
                            }
                        }
                        spin();
                    )");
                } catch (const std::exception& ex) {
                    budget_killed = std::string(ex.what()).find("budget") != std::string::npos ||
                                    std::string(ex.what()).find("limit") != std::string::npos ||
                                    std::string(ex.what()).find("time") != std::string::npos;
                }
                check_true(budget_killed, "infinite sandbox/rollback loop must hit execution budget");
                check_true(!caught_in_script, "script catch must not swallow terminal budget kill");
                check_eq(hook_calls, 0);
            }
        });

        test("a snapshot_scope value never reads null after a rollback brings back one that died", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execute(R"(
                class Holder { snapshot_scope s; array<snapshot_scope> ring; int n = 0; }
                Holder h;
                int g = 0;
                bool is_null(var v) { return v == null; }
                void open_into_field() { h.s = snapshot(); g = 5; h.n = 1; }
                string own_rollback() {
                    open_into_field();
                    h.s.rollback();
                    return to_string(g) + " " + to_string(h.n) + " " + to_string(is_null(h.s)) + " " + to_string(h.s.active());
                }
                string ring_element() {
                    h.ring.push(snapshot_scope());
                    auto outer = snapshot();
                    h.ring.clear();
                    outer.rollback();
                    return to_string(h.ring.size()) + " " + to_string(is_null(h.ring[0])) + " " + to_string(h.ring[0].active());
                }
                string discarded_then_dropped() {
                    h.s = snapshot();
                    auto inner = snapshot();
                    g = 9;
                    h.s.discard();
                    h.s = snapshot_scope();
                    inner.rollback();
                    return to_string(g) + " " + to_string(is_null(h.s)) + " " + to_string(h.s.active());
                }
            )");
            check_eq(std::string("0 0 false false"), eng->execute("own_rollback()").as_string());
            check_eq(std::string("1 false false"), eng->execute("ring_element()").as_string());
            check_eq(std::string("0 false false"), eng->execute("discarded_then_dropped()").as_string());
        });

        test("a rollback makes a spent snapshot_scope through the bound class, never through a script function of that name", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execute(R"(
                int g = 0;
                array<int> log = [];
                class H { snapshot_scope s; }
                H h;
                snapshot_scope snapshot_scope() { g += 1000; log.push(g); throw "x"; }
                string run_it() {
                    h.s = snapshot();
                    g = 1;
                    log.push(1);
                    string out = "";
                    try { h.s.rollback(); out += "returned"; } catch (e) { out += "threw " + to_string(e); }
                    return out + " g=" + to_string(g) + " log=" + to_string(log.size()) + " active=" + to_string(h.s.active());
                }
            )");
            check_eq(std::string("returned g=0 log=0 active=false"), eng->execute("run_it()").as_string());
        });

        test("Rule B judges a call by the overload it reaches when a host overloads snapshot with another result", []() {
            const auto refused = [](const std::string& code) {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("snapshot", [](script_int x) -> script_int { return x * 2; });
                try { eng->execute(code); } catch (const std::exception& e) {
                    return std::string(e.what()).find("snapshot_scope cannot be stored in a global, namespace, or static variable") != std::string::npos;
                }
                return false;
            };
            check_true(refused("auto g = snapshot();"), "global auto");
            check_true(refused("auto g2 = [snapshot()];"), "global array literal");
            check_true(refused("snapshot_scope g3 = snapshot();"), "global typed");
            check_true(refused("int sf() { static auto s = snapshot(); return 1; }"), "static local auto");
            check_false(refused("auto n = snapshot(4); int local_use() { auto s = snapshot(); return s.active() ? 1 : 0; }"), "the int overload and a local scope");
        });
    }
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::rollback_stdlib_tests)
