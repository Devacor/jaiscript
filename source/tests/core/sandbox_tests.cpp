#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/stdlib/rollback.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/signals/signal.hpp>
#include <jaiscript/signals/signal_impl.hpp>
#include <jaiscript/signals/signal_binding.hpp>
#include <jaiscript/detail/execution_limits.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace sandbox_test_detail {
    struct host_bus {
        jai::signal_emitter<void(int)> on_event_sig;
        jai::signal<void(int)> on_event{on_event_sig};
    };

    struct host_dtor_probe {
        std::shared_ptr<int> alive_count;
        host_dtor_probe() = default;
        explicit host_dtor_probe(std::shared_ptr<int> c) : alive_count(std::move(c)) {
            if (alive_count) { ++(*alive_count); }
        }
        host_dtor_probe(const host_dtor_probe& o)
            : alive_count(o.alive_count), eng_ptr(o.eng_ptr), saw_rolling_back(o.saw_rolling_back) {
            if (alive_count) { ++(*alive_count); }
        }
        ~host_dtor_probe() {
            if (alive_count) { --(*alive_count); }
            if (saw_rolling_back && eng_ptr) { *saw_rolling_back = eng_ptr->rolling_back(); }
        }
        engine* eng_ptr = nullptr;
        std::shared_ptr<bool> saw_rolling_back;
    };

    struct pure_cpp_rb {
        int tag = 0;
        std::shared_ptr<std::vector<std::string>> log;
        pure_cpp_rb() = default;
        explicit pure_cpp_rb(std::shared_ptr<std::vector<std::string>> l) : log(std::move(l)) {}
        pure_cpp_rb(const pure_cpp_rb&) = default;
        ~pure_cpp_rb() { if (log) { log->push_back("~cpp_rb:" + std::to_string(tag)); } }
        void on_rollback_destroy() { if (log) { log->push_back("destroy:" + std::to_string(tag)); } }
        void on_rollback_create() { if (log) { log->push_back("create:" + std::to_string(tag)); } }
        void on_rollback_update() { if (log) { log->push_back("update:" + std::to_string(tag)); } }
    };

    struct cpp_rollback_base {
        std::shared_ptr<std::vector<std::string>> log;
        int tag = 0;
        cpp_rollback_base() = default;
        void on_rollback_destroy() { if (log) { log->push_back("cpp:destroy:" + std::to_string(tag)); } }
        void on_rollback_create() { if (log) { log->push_back("cpp:create:" + std::to_string(tag)); } }
        void on_rollback_update() { if (log) { log->push_back("cpp:update:" + std::to_string(tag)); } }
    };
}

class sandbox_tests : public suite {
public:
    sandbox_tests() : suite("Sandbox") {}

    void forge_tests() override {
        test("a rollback restores an object that only a closure over this reaches", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->execute(R"(
                class P {
                    int k = 1;
                    auto alone() { return [this]() { k += 1; return k; }; }
                    auto listed(int z) { return [this, z]() { k += z; return k; }; }
                    auto nested(int z) { return [this, z]() { auto in = [this]() { k += 1; return k; }; return in() + z; }; }
                    auto made(int z) { return [this, y = z]() { k += y; return k; }; }
                }
                P a; P b; P c; P d;
                array<function<int()>> all = [make_shared<P>(a).alone(), make_shared<P>(b).listed(10), make_shared<P>(c).nested(100), make_shared<P>(d).made(1000)];
                string calls() { string r = ""; for (auto& f : all) { r += `${f()} `; } return r; }
            )");
            check_eq(std::string("2 11 102 1001 "), eng->execute("calls()").as_string());
            {
                auto sb = eng->snapshot();
                check_eq(std::string("3 21 103 2001 "), eng->execute("calls()").as_string());
                check_eq(std::string("4 31 104 3001 "), eng->execute("calls()").as_string());
            }
            check_eq(std::string("3 21 103 2001 "), eng->execute("calls()").as_string());
        });

        // 1. Globals, namespaces, class statics, nested containers, closures, utf8, vecs
        test("mutable state rollback across roots and containers", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->execute(R"(
                namespace ns {
                    int nval = 10;
                    array<int> narr = [1, 2];
                }
                class Box {
                    static int total = 5;
                    int x = 0;
                    string tag = "";
                    Box(int a, string t) { x = a; tag = t; }
                }
                int g = 10;
                array<int> ints = [10, 20, 30];
                array<Box> boxes = [Box(1, "a"), Box(2, "b")];
                map<string, array<int>> gmap = {"k": [7, 8]};
                utf8_string u = "hello";
                math::vec2 v = math::vec2(1.0, 2.0);
                int seed = 1;
                auto bump = [&]() { seed += 1; return seed; };
                bump(); // seed == 2
            )");

            {
                auto sb = eng->snapshot();
                check_true(sb.active());
                check_true(sb.status() == snapshot_status::active);
                eng->execute(R"(
                    g = 999;
                    ns::nval = 777;
                    ns::narr.push(3);
                    Box::total = 500;
                    ints[0] = -1;
                    ints.push(40);
                    boxes[0].x = 88;
                    boxes.push(Box(3, "c"));
                    gmap["k"].push(9);
                    gmap["extra"] = [100];
                    u = "changed";
                    v.x = 99.0;
                    bump();
                    bump();
                    int temp_global = 42;
                )");
                check_eq(eng->execute("g").as_int(), 999);
                check_eq(eng->execute("seed").as_int(), 4);
                check_eq(eng->execute("boxes.size()").as_int(), 3);
            }

            check_eq(eng->execute("g").as_int(), 10);
            check_eq(eng->execute("ns::nval").as_int(), 10);
            check_eq(eng->execute("ns::narr.size()").as_int(), 2);
            check_eq(eng->execute("Box::total").as_int(), 5);
            check_eq(eng->execute("ints.size()").as_int(), 3);
            check_eq(eng->execute("ints[0]").as_int(), 10);
            check_eq(eng->execute("boxes.size()").as_int(), 2);
            check_eq(eng->execute("boxes[0].x").as_int(), 1);
            check_eq(eng->execute("boxes[1].tag").as_string(), "b");
            check_eq(eng->execute("gmap.size()").as_int(), 1);
            check_eq(eng->execute("gmap[\"k\"].size()").as_int(), 2);
            check_eq(eng->execute("to_string(u)").as_string(), "hello");
            check_eq(eng->execute("v.x").as_float(), 1.0);
            check_eq(eng->execute("bump()").as_int(), 3);
            check_false(eng->has_variable("temp_global"));
        });

        // 2. Host signal receivers, coroutines, held_values, mid-scope imports at depth 0
        test("depth-0 rollback disconnects signals retires coroutines invalidates held values and prunes imports", [this]() {
            auto eng = make_engine();
            using sandbox_test_detail::host_bus;
            dynamic_binder<host_bus>(*eng, "HostBus")
                .constructor<>()
                .property("on_event", &host_bus::on_event)
                .build();
            auto bus = std::make_shared<host_bus>();
            eng->add_global("bus", bus);
            int pre_hits = 0, sb_hits = 0;
            eng->add_function("bump_pre", [&](int v) { pre_hits += v; });
            eng->add_function("bump_sb", [&](int v) { sb_hits += v; });

            const std::filesystem::path dir = jai::foundry::test_temp_directory() / "sb_imp_clean";
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
            std::filesystem::create_directories(dir);
            const std::filesystem::path mod_path = dir / "ephemeral_mod.jai";
            {
                std::ofstream f(mod_path, std::ios::binary | std::ios::trunc);
                f << "int mod_g = 77; int mod_fn() { return mod_g + 5; }\n";
            }
            eng->add_include_path(dir.string());

            eng->execute(R"(
                bus.on_event.connect("pre", [](var v) { bump_pre(v); });
                coroutine int seq(int s) { yield s; yield s + 1; return s + 2; }
                var outer_co = seq(10);
                int first = outer_co.next();
            )");
            bus->on_event_sig(3);
            check_eq(pre_hits, 3);

            std::optional<held_value> inner_held;
            {
                auto sb = eng->snapshot();
                eng->execute(R"(
                    bus.on_event.connect("sb", [](var v) { bump_sb(v); });
                    import "ephemeral_mod.jai";
                    var inner_co = seq(200);
                    int i1 = inner_co.next();
                )");
                check_eq(eng->execute("mod_fn()").as_int(), 82);
                inner_held.emplace(eng->execute("mod_g"));
                bus->on_event_sig(5);
                check_eq(pre_hits, 8);
                check_eq(sb_hits, 5);
            }

            check_false(eng->is_imported(mod_path.string()));
            check_false(eng->has_variable("mod_g"));
            check_throws([&]() { (void)inner_held->as_int(); });
            bus->on_event_sig(4);
            check_eq(pre_hits, 12);
            check_eq(sb_hits, 5);
            check_eq(eng->execute("outer_co.next()").as_int(), 11);
        });

        // 3. snapshot_execute copies safe values out and refuses dangling handles
        test("snapshot_execute copies out safe values and refuses closures coroutines weak_ptr and local classes", [this]() {
            auto eng = make_engine();
            eng->execute("int g = 5; class Pre { int v = 0; Pre(int a) { v = a; } }");
            check_eq(eng->snapshot_execute("g = 99; g * 2").as_int(), 198);
            check_eq(eng->execute("g").as_int(), 5);
            check_eq(eng->snapshot_execute("Pre(42)").as<script_value>().is_object(), true);
            check_throws([&]() { (void)eng->snapshot_execute("[]() { return g; }"); });
            check_throws([&]() { (void)eng->snapshot_execute("class Local { int x = 1; } Local()"); });
            check_throws([&]() { (void)eng->snapshot_execute("shared_ptr<Pre> p = new Pre(1); weak_ptr<Pre> w = p; w"); });
        });

        // 4. release() FIFO sliding ring + LIFO nested reparenting + safe outliving of engine
        test("release supports LIFO reparenting FIFO sliding ring and outliving engine", [this]() {
            auto eng = make_engine();
            using sandbox_test_detail::host_bus;
            dynamic_binder<host_bus>(*eng, "HostBus")
                .constructor<>()
                .property("on_event", &host_bus::on_event)
                .build();
            auto bus = std::make_shared<host_bus>();
            eng->add_global("bus", bus);
            eng->execute("int x = 10; int sig_hits = 0; array<int> xs = [1, 2];");

            // Outermost release keeps mutations, held_values, and signal connections
            std::optional<held_value> kept_hold;
            {
                auto sb = eng->snapshot();
                eng->execute(R"(
                    x = 25; xs.push(3);
                    bus.on_event.connect("kept", [](var v) { sig_hits += v; });
                )");
                kept_hold.emplace(eng->execute("x + 5"));
                sb.discard();
                check_true(!sb.active());
                check_true(sb.status() == snapshot_status::discarded);
            }
            check_eq(eng->execute("x").as_int(), 25);
            check_eq(eng->execute("xs.size()").as_int(), 3);
            check_eq(kept_hold->as_int(), 30);
            bus->on_event_sig(4);
            check_eq(eng->execute("sig_hits").as_int(), 4);

            // Nested LIFO release reparents to enclosing scope
            std::optional<held_value> nested_hold;
            {
                auto outer = eng->snapshot();
                eng->execute("x = 100;");
                {
                    auto inner = eng->snapshot();
                    eng->execute(R"(
                        x = 200; xs.push(99);
                        bus.on_event.connect("inner", [](var v) { sig_hits += v * 10; });
                    )");
                    nested_hold.emplace(eng->execute("x + 1"));
                    inner.discard();
                }
                check_eq(eng->execute("x").as_int(), 200);
                bus->on_event_sig(2);
                check_eq(eng->execute("sig_hits").as_int(), 26);
            }
            check_eq(eng->execute("x").as_int(), 25);
            check_eq(eng->execute("xs.size()").as_int(), 3);
            check_throws([&]() { (void)nested_hold->as_int(); });
            bus->on_event_sig(3);
            check_eq(eng->execute("sig_hits").as_int(), 7);

            // FIFO sliding ring in std::deque
            const std::string sim_src = R"(
                class Fighter { int x = 0; int hp = 100; Fighter(int px) { x = px; } }
                Fighter p1 = Fighter(-4);
                Fighter p2 = Fighter(4);
                int tick = 0;
                void step(int a, int b) {
                    tick += 1;
                    p1.x += a; p2.x += b;
                    if (a == 2 && math::abs(p2.x - p1.x) <= 3) { p2.hp -= 12; }
                }
                int h() { return (tick * 31 + p1.x * 131 + p2.x * 257 + p1.hp * 521 + p2.hp * 1031) & 0x7FFFFFFF; }
            )";
            std::vector<int> t1(20), t2(20);
            for (int f = 0; f < 20; ++f) { t1[f] = (f % 4 == 0 ? 2 : 1); t2[f] = (f % 3 == 0 ? -1 : 0); }

            auto ref = make_engine();
            ref->execute(sim_src);
            for (int f = 0; f < 20; ++f) { ref->execute("step(" + std::to_string(t1[f]) + "," + std::to_string(t2[f]) + ");"); }
            const int64_t expected = ref->execute("h()").as_int();

            struct slot { int frame = 0; snapshot_scope guard; };
            auto sim = make_engine();
            sim->execute(sim_src);
            std::deque<slot> ring;
            auto p2_in = t2;
            p2_in[7] = 1;
            auto push = [&](int f, int a, int b) {
                if (ring.size() == 8) { ring.front().guard.discard(); ring.pop_front(); }
                slot s; s.frame = f; s.guard = sim->snapshot();
                sim->execute("step(" + std::to_string(a) + "," + std::to_string(b) + ");");
                ring.push_back(std::move(s));
            };
            for (int f = 0; f < 20; ++f) {
                push(f, t1[f], p2_in[f]);
                if (f == 11) {
                    p2_in[7] = t2[7];
                    size_t idx = 0;
                    while (idx < ring.size() && ring[idx].frame != 7) { ++idx; }
                    ring[idx].guard.rollback();
                    ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(idx), ring.end());
                    for (int rf = 7; rf <= 11; ++rf) { push(rf, t1[rf], p2_in[rf]); }
                }
            }
            while (!ring.empty()) { ring.front().guard.discard(); ring.pop_front(); }
            check_eq(sim->execute("h()").as_int(), expected);

            // Safe outliving of destroyed engine
            std::deque<snapshot_scope> orphans;
            {
                auto tmp = make_engine();
                tmp->execute("int z = 1;");
                orphans.push_back(tmp->snapshot());
                check_true(orphans[0].active());
            }
            check_true(!orphans[0].active());
            orphans[0].discard();
            orphans.clear();
        });

        // 5. E1: Time-travel destructors (rollback runs no script ~T() on displaced objects; C++ dtors & live locals still run)
        test("E1 rollback suppresses script destructors on displaced objects while running C++ destructors and live locals", [this]() {
            auto eng = make_engine();
            auto cpp_alive = std::make_shared<int>(0);
            auto cpp_saw_rb = std::make_shared<bool>(false);
            dynamic_binder<sandbox_test_detail::host_dtor_probe>(*eng, "CppProbe")
                .constructor<>()
                .build();
            eng->add_function("make_cpp_probe", [cpp_alive, cpp_saw_rb, raw_eng = eng.get()]() {
                sandbox_test_detail::host_dtor_probe p(cpp_alive);
                p.eng_ptr = raw_eng;
                p.saw_rolling_back = cpp_saw_rb;
                return p;
            });

            eng->execute(R"(
                int live_entities = 0;
                int dtor_log = 0;
                class Entity {
                    int id = 0;
                    Entity(int i) { id = i; live_entities += 1; }
                    ~Entity() { live_entities -= 1; dtor_log += id; }
                }
                array<shared_ptr<Entity>> world = [new Entity(1)];
                array<CppProbe> probes = [];
            )");
            check_eq(eng->execute("live_entities").as_int(), 1);
            check_eq(*cpp_alive, 0);

            {
                auto sb = eng->snapshot();
                eng->execute(R"(
                    world.push(new Entity(10));
                    probes.push(make_cpp_probe());
                    // Object born AND destroyed inside the scope runs ~Entity() normally; its state write is rewound too
                    { Entity transient = Entity(100); }
                )");
                check_eq(eng->execute("live_entities").as_int(), 2);
                check_eq(eng->execute("dtor_log").as_int(), 100);
                check_eq(*cpp_alive, 1);
                // Rollback: Entity(10) is displaced (un-created) -> script ~Entity() MUST NOT run!
                // CppProbe's C++ destructor MUST run with eng->rolling_back() == true!
            }
            check_eq(eng->execute("live_entities").as_int(), 1);
            check_eq(eng->execute("dtor_log").as_int(), 0);
            check_eq(eng->execute("world.size()").as_int(), 1);
            check_eq(*cpp_alive, 0);
            check_true(*cpp_saw_rb);
            check_false(eng->rolling_back());

            // A live local holding an object the scope made keeps an un-created object: its ~Surv() never runs
            eng->execute("int survivor_dtor = 0; class Surv { ~Surv() { survivor_dtor += 1; } } array<shared_ptr<Surv>> g_survs = [];");
            std::optional<snapshot_scope> held_sb;
            eng->add_function("open_sb", [&]() { held_sb.emplace(eng->snapshot()); });
            eng->add_function("do_rb", [&]() { if (held_sb) { held_sb->rollback(); held_sb.reset(); } });
            eng->execute(R"(
                void run_live_local() {
                    open_sb();
                    shared_ptr<Surv> local_ref = new Surv();
                    g_survs.push(local_ref);
                    do_rb();
                    // g_survs is restored empty, but local_ref still keeps Surv alive!
                    if (g_survs.size() != 0 || survivor_dtor != 0) { throw "bad mid state"; }
                }
                run_live_local();
            )");
            check_eq(eng->execute("survivor_dtor").as_int(), 0);
        });

        // 6. E-prime: Open checkpoints are invisible (exact ~T(), exact use_count(), exact weak_ptr expiry, in-place resurrection)
        test("E-prime open checkpoint is invisible for destructors use_count weak_ptr expiry and resurrects in place", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->execute(R"(
                int dtor_hits = 0;
                class Item {
                    int tag = 0;
                    Item(int t) { tag = t; }
                    ~Item() { dtor_hits += tag; }
                }
                shared_ptr<Item> g_item = new Item(7);
                weak_ptr<Item> g_weak = g_item;
                array<Item> g_arr = [Item(11)];
            )");

            // A. Release twin: exact use_count(), exact ~Item() at pop/null, exact weak_ptr expiry, NO second dtor on release()
            {
                auto sb = eng->snapshot();
                check_eq(eng->execute("g_item.use_count()").as_int(), 1);
                check_eq(eng->execute("g_weak.expired()").as_bool(), false);

                eng->execute("g_arr.pop();");
                check_eq(eng->execute("dtor_hits").as_int(), 11); // fired immediately at pop, NOT delayed!

                eng->execute("g_item = null;");
                check_eq(eng->execute("dtor_hits").as_int(), 18); // 11 + 7 immediately!
                check_eq(eng->execute("g_weak.expired()").as_bool(), true);
                check_true(eng->execute("g_weak.lock()").is_null());

                sb.discard(); // must NOT fire ~Item() a second time!
            }
            check_eq(eng->execute("dtor_hits").as_int(), 18);

            // B. Rollback resurrection: object dies in-scope (weak_ptr expires, ~Item() fires), then rollback resurrects it IN PLACE!
            eng->execute(R"(
                dtor_hits = 0;
                g_item = new Item(42);
                g_weak = g_item;
                g_arr = [Item(5)];
            )");
            {
                auto sb = eng->snapshot();
                check_eq(eng->execute("g_item.use_count()").as_int(), 1);
                eng->execute("g_item.tag = 999; g_item = null; g_arr.pop();");
                check_eq(eng->execute("g_weak.expired()").as_bool(), true);
                check_eq(eng->execute("dtor_hits").as_int(), 1004); // 999 + 5
                // Now sb rolls back -> resurrects g_item and g_arr[0] in place with original fields!
            }
            check_eq(eng->execute("dtor_hits").as_int(), 0);
            check_eq(eng->execute("g_weak.expired()").as_bool(), false);
            check_eq(eng->execute("g_weak.lock().tag").as_int(), 42);
            check_eq(eng->execute("g_item.tag").as_int(), 42);
            check_eq(eng->execute("g_item.use_count()").as_int(), 1);
            check_eq(eng->execute("g_arr.size()").as_int(), 1);
            check_eq(eng->execute("g_arr[0].tag").as_int(), 5);

            // Dropping the resurrected object later still runs ~Item() normally!
            eng->execute("g_item = null;");
            check_eq(eng->execute("dtor_hits").as_int(), 42);
            check_eq(eng->execute("g_weak.expired()").as_bool(), true);
        });

        // 7. Item C: Rollback while script frames are live (T& into array/map, range-for, cell loop, method, coroutine, parallel_for)
        test("C live-frame rollback invalidates removed element and map refs and stays visible to loops and methods", [this]() {
            auto eng = make_engine();
            std::optional<snapshot_scope> active_sb;
            eng->add_function("sb_open", [&]() { active_sb.emplace(eng->snapshot()); });
            eng->add_function("sb_rollback", [&]() { if (active_sb) { active_sb->rollback(); active_sb.reset(); } });

            eng->execute(R"(
                class Pt {
                    int x = 0;
                    int y = 0;
                    Pt(int a, int b) { x = a; y = b; }
                    int mutate_and_rewind() {
                        sb_open();
                        x = 999;
                        sb_rollback();
                        return x;
                    }
                }
                array<int> arr = [10, 20];
                array<Pt> pts = [Pt(1, 2), Pt(3, 4)];
                map<string, int> mp = {"keep": 100};
                Pt obj = Pt(7, 8);
            )");

            // C1: T& to surviving array element sees restored value; T& to removed element throws!
            check_eq(eng->execute(R"(
                int test_arr_refs() {
                    sb_open();
                    arr[0] = 555;
                    arr.push(999);
                    int& keep_ref = arr[0];
                    int& doomed_ref = arr[2];
                    sb_rollback();
                    bool threw = false;
                    try { int bad = doomed_ref; } catch (e) { threw = true; }
                    if (!threw) { throw "expected removed array element error"; }
                    return keep_ref;
                }
                test_arr_refs()
            )").as_int(), 10);

            // C2: T& to surviving map entry sees restored value; T& to removed entry throws!
            check_eq(eng->execute(R"(
                int test_map_refs() {
                    sb_open();
                    mp["keep"] = 777;
                    mp["gone"] = 888;
                    int& kref = mp["keep"];
                    int& gref = mp["gone"];
                    sb_rollback();
                    bool threw = false;
                    try { int bad = gref; } catch (e) { threw = true; }
                    if (!threw) { throw "expected removed map entry error"; }
                    return kref;
                }
                test_map_refs()
            )").as_int(), 100);

            // C3: Method on a restored object sees restored fields
            check_eq(eng->execute("obj.mutate_and_rewind()").as_int(), 7);

            // C4: Typed scalar loop / cell loop over array<int> and inline array<Pt>
            check_eq(eng->execute(R"(
                int test_loops() {
                    int sum = 0;
                    for (int i = 0; i < 4; ++i) {
                        sb_open();
                        arr[0] = 1000 + i;
                        pts[0].x = 2000 + i;
                        sb_rollback();
                        sum += arr[0] + pts[0].x;
                    }
                    return sum;
                }
                test_loops()
            )").as_int(), 44); // 4 * (10 + 1)

            // C5: Active coroutine preserved when rollback happens inside it
            check_eq(eng->execute(R"(
                int co_val = 5;
                coroutine int co_rb() {
                    sb_open();
                    co_val = 99;
                    yield co_val;
                    sb_rollback();
                    yield co_val;
                    return co_val;
                }
                int run_co_rb() {
                    var c = co_rb();
                    int a = c.next();
                    int b = c.next();
                    return a * 100 + b;
                }
                run_co_rb()
            )").as_int(), 9905);

            // C6: Refusal inside parallel_for
            check_throws([&]() {
                eng->execute(R"(
                    array<int> ps = [1, 2, 3, 4];
                    parallel_for (int x : ps) { sb_open(); }
                )");
            });
        });

        // 8. Item D: Program change at depth > 0 expires guard cleanly without deleting live code
        test("D program change while script frames are live expires rollback instead of deleting live code", [this]() {
            auto eng = make_engine();
            snapshot_scope guard;
            bool active_after_decl = true;
            snapshot_status status_after_rb = snapshot_status::active;
            eng->add_function("open_d", [&]() { guard = eng->snapshot(); });
            eng->add_function("check_and_rb_d", [&]() {
                active_after_decl = guard.active();
                guard.rollback();
                status_after_rb = guard.status();
            });
            eng->add_function("declare_mid_run", [&]() {
                eng->execute("int dynamically_declared_global = 123;");
            });

            eng->execute(R"(
                int base_v = 1;
                void driver() {
                    open_d();
                    base_v = 2;
                    declare_mid_run();
                    check_and_rb_d();
                }
                driver();
            )");
            check_false(active_after_decl);
            check_true(status_after_rb == snapshot_status::expired_program_changed);
            check_true(guard.expired());
            // Live code & newly declared global were NOT torn down under the active frame
            check_eq(eng->execute("dynamically_declared_global").as_int(), 123);
        });

        // 9. Budgets: memory_cap charges retained checkpoints; terminal_error never clears mid-script; step budget trips
        test("budgets charge retained checkpoints preserve terminal_error and enforce step budget", [this]() {
            // 9a. Memory cap charges retained checkpoints and refunds on release
            {
                auto eng = make_engine();
                eng->execute("array<int> big = []; for (int i = 0; i < 4000; ++i) { big.push(i); }");
                eng->memory_cap(256 * 1024); // 256 KiB
                std::deque<snapshot_scope> ring;
                bool tripped = false;
                try {
                    for (int i = 0; i < 64; ++i) {
                        ring.push_back(eng->snapshot());
                    }
                } catch (const std::exception&) {
                    tripped = true;
                }
                check_true(tripped);
                // Releasing refunds the charged checkpoint memory so a single checkpoint fits again
                while (!ring.empty()) { ring.front().discard(); ring.pop_front(); }
                eng->memory_cap(0);
                eng->memory_cap(256 * 1024);
                auto ok = eng->snapshot();
                check_true(ok.active());
            }

            // 9b. Rollback during unwind of a terminal budget kill MUST NOT clear terminal_error (cannot catch!)
            {
                auto eng = make_engine();
                std::optional<snapshot_scope> sb;
                eng->add_function("open_b", [&]() { sb.emplace(eng->snapshot()); });
                eng->add_function("rb_b", [&]() { if (sb) { sb->rollback(); sb.reset(); } });
                eng->execution_step_budget(50);
                bool escaped_catch = false;
                try {
                    eng->execute(R"(
                        int x = 1;
                        try {
                            open_b();
                            x = 2;
                            while (true) { x += 1; }
                        } catch (e) {
                            rb_b();
                            x = 999;
                        }
                    )");
                } catch (const std::exception&) {
                    escaped_catch = true;
                }
                check_true(escaped_catch);
                if (sb) { sb->rollback(); sb.reset(); }
                eng->execution_step_budget(0);
                check_eq(eng->execute("x").as_int(), 1);
            }
        });

        // 10. Container E-prime: arr=[], m={}, f=null, owner dropped, sibling closures, Release & Rollback twins, teardown with parked shells
        test("container E-prime exact destructor timing on dropped containers closures and sibling captures", [this]() {
            auto run_scenario = [&](bool with_checkpoint, bool do_release) -> std::string {
                std::string trace;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->add_function("log", [&](const std::string& s) { trace += s + ";"; });
                eng->execute(R"(
                    class Probe {
                        string name = "";
                        Probe(string n) { name = n; }
                        ~Probe() { log("~" + name); }
                    }
                    class Holder {
                        array<shared_ptr<Probe>> list = [];
                        Holder(shared_ptr<Probe> p) { list.push(p); }
                    }
                    array<shared_ptr<Probe>> arr = [new Probe("a1"), new Probe("a2")];
                    weak_ptr<Probe> wa1 = arr[0];
                    map<string, shared_ptr<Probe>> mp = {"k": new Probe("m1")};
                    weak_ptr<Probe> wm1 = mp["k"];
                    shared_ptr<Holder> holder = new Holder(new Probe("h1"));
                    weak_ptr<Probe> wh1 = holder.list[0];

                    // Closure holding a Probe + two sibling closures sharing a by-ref capture
                    shared_ptr<Probe> cp = new Probe("c1");
                    weak_ptr<Probe> wc1 = cp;
                    var clo = [cp]() { return cp.name; };
                    cp = null;

                    int shared_counter = 10;
                    var f1 = [&shared_counter]() { shared_counter += 1; return shared_counter; };
                    var f2 = [&shared_counter]() { shared_counter += 10; return shared_counter; };
                )");

                std::optional<snapshot_scope> sb;
                if (with_checkpoint) { sb.emplace(eng->snapshot()); }

                eng->execute(R"(
                    log("uc_a1=" + to_string(arr[0].use_count()));
                    arr = [];
                    log("wa1_exp=" + to_string(wa1.expired()));
                    mp = {};
                    log("wm1_exp=" + to_string(wm1.expired()));
                    holder = null;
                    log("wh1_exp=" + to_string(wh1.expired()));
                    clo = null;
                    log("wc1_exp=" + to_string(wc1.expired()));
                    f1 = null;
                )");

                if (sb) {
                    if (do_release) {
                        sb->discard();
                    } else {
                        sb->rollback();
                        // After rollback: containers, instances, weak_ptrs, closure, AND sibling capture sharing are all back!
                        check_eq(eng->execute("arr.size()").as_int(), 2);
                        check_eq(eng->execute("arr[0].name").as_string(), "a1");
                        check_eq(eng->execute("wa1.expired()").as_bool(), false);
                        check_eq(eng->execute("mp[\"k\"].name").as_string(), "m1");
                        check_eq(eng->execute("wm1.expired()").as_bool(), false);
                        check_eq(eng->execute("holder.list[0].name").as_string(), "h1");
                        check_eq(eng->execute("wh1.expired()").as_bool(), false);
                        check_eq(eng->execute("clo()").as_string(), "c1");
                        check_eq(eng->execute("wc1.expired()").as_bool(), false);
                        check_eq(eng->execute("f1()").as_int(), 11);
                        check_eq(eng->execute("f2()").as_int(), 21);
                    }
                    sb.reset();
                }
                return trace;
            };

            // Release twin: exact byte-for-byte identical destructor trace, use_count, and weak_ptr expiry!
            const std::string baseline = run_scenario(false, false);
            const std::string release_twin = run_scenario(true, true);
            check_eq(release_twin, baseline);

            // Rollback twin + Double life: drops fire at the exact same moment,
            // rollback resurrects everything in place, and engine teardown destroys the resurrected
            // objects in exact reverse declaration order!
            const std::string rollback_run = run_scenario(true, false);
            check_eq(rollback_run, baseline + "~c1;~h1;~m1;~a2;~a1;");

            // Engine teardown with open checkpoint and parked container shells must not leak or crash
            {
                auto eng = make_engine();
                eng->execute("class P { int x = 1; } array<P> a = [P()]; map<string, P> m = {\"k\": P()};");
                auto sb = eng->snapshot();
                eng->execute("a = []; m = {};");
                // Intentionally let eng and sb go out of scope with parked shells still watched
                (void)sb;
            }
        });

        // 11. Parallel region inside an open checkpoint (1, 2, 8 workers; Release & Rollback twins)
        test("parallel_for inside an open checkpoint stays race-free across 1 2 and 8 workers", [this]() {
            for (int workers : {1, 2, 8}) {
                auto eng = make_engine();
                eng->execute(R"(
                    class Item {
                        int v = 0;
                        Item(int x) { v = x; }
                    }
                    array<Item> items = [];
                    for (int i = 0; i < 32; ++i) { items.push(Item(i)); }
                    array<int> out = [];
                    for (int i = 0; i < 32; ++i) { out.push(0); }
                )");
                auto sb = eng->snapshot();
                eng->execute("parallel_for (int i : [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15]) { int tmp = items[i].v * 2; }");
                eng->execute("items = [];");
                if (workers == 2) {
                    sb.discard();
                    check_eq(eng->execute("items.size()").as_int(), 0);
                } else {
                    sb.rollback();
                    check_eq(eng->execute("items.size()").as_int(), 32);
                    check_eq(eng->execute("items[7].v").as_int(), 7);
                }
            }
        });

        // The objects a region made, held by the program's handles, by an array the region wrote by index and by an array inside an object its
        // element's handle reaches: a checkpoint brings them back after later regions let them go, whichever ends first, it or the engine
        test("a checkpoint and a clone hold the objects a parallel region made", [this]() {
            const auto program = [](bool destructor) {
                return std::string("class Leaf { int id = 0; Leaf(int i) { id = i; } ") + (destructor ? "~Leaf() { id = -1; } " : "") + R"(}
                    class Shelf { array<Leaf> books = []; Leaf top = Leaf(0); }
                    array<shared_ptr<Shelf>> shelves = [];
                    array<shared_ptr<Leaf>> handles = [];
                    array<Leaf> out = [];
                    array<int> ids = [];
                    for (int i = 0; i < 24; ++i) { ids.push(i); out.push(Leaf(0)); handles.push(make_shared<Leaf>(0)); shelves.push(make_shared<Shelf>()); }
                    void round(int base) {
                        parallel_for (int i, shared_ptr<Shelf>& s, shared_ptr<Leaf>& h : ids, shelves, handles) {
                            for (int k = 0; k < 20; ++k) { Leaf gone = Leaf(k); shared_ptr<Leaf> also = make_shared<Leaf>(gone.id); }
                            s.books.push(Leaf(i + base));
                            s.top = Leaf(i + base * 2);
                            h = make_shared<Leaf>(i + base * 3);
                            out[i] = Leaf(i + base * 4);
                        }
                    }
                    string held() {
                        int sum = 0;
                        for (var s : shelves) { sum += s.top.id; for (Leaf& l : s.books) { sum += l.id; } }
                        for (var h : handles) { sum += h.id; }
                        for (Leaf& l : out) { sum += l.id; }
                        return `${sum} in ${reflect::instances("Leaf").size()}`;
                    }
                )";
            };
            const std::string first = "241104 in 96", let_go = "shelves.clear(); handles.clear(); out.clear();";
            for (const int workers : {1, 8}) {
                for (const bool destructor : {false, true}) {
                    for (const bool engine_first : {false, true}) {
                        const std::string at = std::to_string(workers) + " workers, " + (destructor ? "a destructor, " : "no destructor, ") + (engine_first ? "the engine ends first: " : "the engine ends last: ");
                        const auto held = [](engine& of) { return of.execute("held()").to_string(); };
                        auto eng = make_engine();
                        stdlib::register_all(*eng);
                        eng->on_clone([](engine& e) { stdlib::register_all(e); });
                        eng->parallel_thread_count(static_cast<size_t>(workers));
                        eng->execute(program(destructor));
                        eng->execute("round(1000);");
                        check_eq(first, held(*eng), at + "the first region's");
                        {
                            auto scope = eng->snapshot();
                            eng->execute("round(5000); shelves[0].top.id = 1; handles[1].id = 2; out[2].id = 3;");
                            check_eq(std::string("1180383 in 120"), held(*eng), at + "a second region in the scope");
                            scope.rollback();
                        }
                        check_eq(first, held(*eng), at + "the second region rolled back");
                        {
                            auto scope = eng->snapshot();
                            eng->execute(let_go);
                            scope.rollback();
                        }
                        check_eq(first, held(*eng), at + "the program let go, rolled back");

                        auto copy = eng->clone();
                        copy->parallel_thread_count(static_cast<size_t>(workers));
                        copy->execute("round(5000);");
                        check_eq(std::string("1225380 in 120"), held(*copy), at + "a region of the clone's");
                        {
                            auto scope = eng->snapshot();
                            eng->execute("round(7000);");
                            scope.discard();
                        }
                        check_eq(std::string("1705380 in 120"), held(*eng), at + "a region whose scope was discarded");

                        std::optional<snapshot_scope> last;
                        last.emplace(eng->snapshot());
                        eng->execute("round(9000); " + let_go);   // the earlier regions' objects are the checkpoint's alone, and this one's are gone
                        if (engine_first) {
                            eng.reset();
                            check_true(last->status() == snapshot_status::rolled_back, at + "the scope went with its engine");
                            last.reset();
                        } else {
                            last.reset();
                            check_eq(std::string("1705380 in 120"), held(*eng), at + "all of it let go, rolled back");
                            copy.reset();
                            eng->execute(let_go);
                            check_eq(std::string("0 in 0"), held(*eng), at + "none is left");
                            continue;
                        }
                        check_eq(std::string("1225380 in 120"), held(*copy), at + "the clone keeps its own");
                        copy->execute("round(5000); " + let_go);
                        check_eq(std::string("0 in 0"), held(*copy), at + "none of the clone's is left");
                    }
                }
            }
        });

        // 12. Depth-0 structural reload refusal + new class unwind + dead instance resurrection
        test("depth-0 sandbox refuses class redefinition while unwinding new classes and resurrecting dead instances", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->execute(R"(
                class Mob {
                    int hp = 10;
                    Mob(int h) { hp = h; }
                }
                shared_ptr<Mob> m = new Mob(77);
                weak_ptr<Mob> wm = m;
            )");
            {
                auto sb = eng->snapshot();
                // Redefining an existing class while a snapshot is open is refused cleanly
                bool threw = false;
                try {
                    eng->execute(R"(
                        class Mob {
                            string name = "changed";
                            int hp = 10;
                            int armor = 5;
                        }
                    )");
                } catch (const std::exception& e) {
                    threw = std::string(e.what()).find("Cannot redefine class 'Mob'") != std::string::npos;
                }
                check_true(threw, "expected Mob redefinition inside sandbox to be refused");
                // Defining a brand-new class and dropping m inside the scope still rolls back cleanly
                eng->execute(R"(
                    class TempMob { int v = 9; }
                    m = null;
                )");
                check_eq(eng->execute("wm.expired()").as_bool(), true);
            }
            check_eq(eng->execute("wm.expired()").as_bool(), false);
            check_eq(eng->execute("m.hp").as_int(), 77);
            check_eq(eng->is_type_registered("TempMob"), false);
        });

        test("what a site kept of a class a rollback freed never answers for the next class at its address", [this]() {
            const auto epochs = [](engine& eng, const char* cls) {
                const auto def = detail::engine_access::get_class_registry(eng).find_script_class(cls);
                return std::pair<uint64_t, uint64_t>{def ? def->method_epoch() : 0, def ? def->field_shape_epoch() : 0};
            };
            for (const bool registers : {false, true}) {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                if (registers) { eng->set_backend(backend_type::vm); detail::engine_access::register_vm(*eng, true); }
                eng->execute("int read(var p) { return p.b; } int copied(const var& p) { return p.b; } int called(var p) { return p.total(); }");
                std::string got, expected;
                std::pair<uint64_t, uint64_t> last{0, 0};
                for (int i = 0; i < 40; ++i) {   // the two classes are declared in as many steps and hold b in another slot
                    const bool first = i % 2 == 0;
                    auto scope = eng->snapshot();
                    eng->execute(first ? "class T0 { int a = 1; int b = 2; int c = 3; int total() { return a; } }" : "class T1 { int b = 5; int a = 6; int c = 7; int total() { return b; } }");
                    const auto now = epochs(*eng, first ? "T0" : "T1");
                    check_true(now.first > last.first && now.second > last.second, "a class's epochs start past every number an earlier class had");
                    last = now;
                    const std::string cls = first ? "T0" : "T1";
                    got += eng->execute("([]() { " + cls + " t; array<" + cls + "> ts = [t]; int s = 0; for (int i = 0; i < 20; ++i) { s += read(t) + copied(ts[0]) * 100 + called(t) * 10000; } return s; })()").to_string() + " ";
                    expected += first ? "204040 " : "1010100 ";
                    scope.rollback();
                }
                check_eq(expected, got, registers ? "registers" : "the runner's backend");
            }
        });

        // 13. Rollback hooks: on_rollback_destroy, on_rollback_create, on_rollback_update (0- and 1-arg), chaining, C++ base, safety
        test("rollback hooks order chaining changed-only prev value-vs-handle local disarm and safety rails", [this]() {
            std::vector<std::string> log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->add_function("rec", [&](const std::string& s) { log.push_back(s); });

            eng->execute(R"(
                int g_touched = 0;

                class Base {
                    int id = 0;
                    int sound = 0;
                    Base(int i, int s) { id = i; sound = s; }
                    ~Base() { rec("~Base:" + to_string(id)); }
                    void on_rollback_destroy() { g_touched = 999; rec("Base:destroy:" + to_string(id)); }
                    void on_rollback_create() { sound = 700 + id; rec("Base:create:" + to_string(id)); }
                    void on_rollback_update() { rec("Base:update:" + to_string(id)); }
                }

                class Derived : Base {
                    int fx = 0;
                    array<int> tags = [];
                    Derived(int i, int s, int f) : Base(i, s) { fx = f; tags = [f]; }
                    ~Derived() { rec("~Derived:" + to_string(id)); }
                    void on_rollback_destroy() { rec("Derived:destroy:" + to_string(id)); }
                    void on_rollback_create() { fx = 800 + id; rec("Derived:create:" + to_string(id)); }
                    void on_rollback_update(const Derived& prev) {
                        rec("Derived:update:" + to_string(id) + ":prev_fx=" + to_string(prev.fx) + ":cur_fx=" + to_string(fx) +
                            ":prev_tag=" + to_string(prev.tags[0]) + ":cur_tag=" + to_string(tags[0]));
                        fx = fx + 1000;
                    }
                }

                class Node {
                    int val = 0;
                    shared_ptr<Node> n = null;
                    Node(int v) { val = v; }
                    ~Node() { rec("~Node:" + to_string(val)); }
                    void on_rollback_destroy() { rec("Node:destroy:" + to_string(val)); }
                    void on_rollback_update(const Node& prev) {
                        bool same_ptr = (prev.n == n);
                        rec("Node:update:" + to_string(val) + ":same=" + to_string(same_ptr) +
                            ":prev_n_val=" + (prev.n != null ? to_string(prev.n.val) : "null") +
                            ":cur_n_val=" + (n != null ? to_string(n.val) : "null"));
                    }
                }

                shared_ptr<Derived> survivor_changed = new Derived(1, 10, 11);
                shared_ptr<Derived> survivor_untouched = new Derived(2, 20, 22);
                shared_ptr<Derived> doomed_revived = new Derived(3, 30, 33);
                array<shared_ptr<Derived>> spawned = [];

                shared_ptr<Node> na = new Node(100);
                shared_ptr<Node> root = new Node(1);
                root.n = na;
            )");

            {
                auto sb = eng->snapshot();
                eng->execute(R"(
                    // 1. Mutate survivor_changed (including nested array!), leave survivor_untouched alone!
                    survivor_changed.fx = 99;
                    survivor_changed.tags[0] = 999;
                    // 2. Kill doomed_revived in-scope (runs ~Derived / ~Base normally)
                    doomed_revived = null;
                    // 3. Spawn two new objects in-scope (newest-first on_rollback_destroy!)
                    spawned.push(new Derived(10, 1, 1));
                    spawned.push(new Derived(20, 2, 2));
                    // 4. Reassign root.n to a brand new Node(200)
                    root.n = new Node(200);
                )");
                log.clear(); // focus log strictly on the rollback sequence!
            }

            // Verify destroy-hook writes to program state were rewound, while create/update writes persisted!
            check_eq(eng->execute("g_touched").as_int(), 0);
            check_eq(eng->execute("doomed_revived.sound").as_int(), 703); // Base:create wrote 700+3
            check_eq(eng->execute("doomed_revived.fx").as_int(), 803);    // Derived:create wrote 800+3
            check_eq(eng->execute("survivor_changed.fx").as_int(), 1011); // Derived:update wrote 11+1000
            check_eq(eng->execute("survivor_untouched.fx").as_int(), 22); // untouched -> NO update hook!

            // Verify exact hook sequence:
            //   1. Destroy newest-first (Node(200), Derived(20) Derived->Base, Derived(10) Derived->Base)
            //   2. Create oldest-first (Derived(3) Base->Derived)
            //   3. Update oldest-first (Derived(1) Base->Derived, Node(1) — NO Derived(2)!)
            //   4. ZERO ~Derived / ~Base / ~Node calls during rollback (including when prev drops Node(200)!)
            std::string joined;
            for (const auto& s : log) { joined += s + "|"; }
            const std::string expected_log =
                "Node:destroy:200|Derived:destroy:20|Base:destroy:20|Derived:destroy:10|Base:destroy:10|"
                "Base:create:3|Derived:create:3|"
                "Base:update:1|Derived:update:1:prev_fx=99:cur_fx=11:prev_tag=999:cur_tag=11|"
                "Node:update:1:same=false:prev_n_val=200:cur_n_val=100|";
            check_eq(joined, expected_log);

            // Local-held un-created object runs on_rollback_destroy() ONCE and disarms ~T() (never both!)
            log.clear();
            std::optional<snapshot_scope> held;
            eng->add_function("open_h", [&]() { held.emplace(eng->snapshot()); });
            eng->add_function("rb_h", [&]() { if (held) { held->rollback(); held.reset(); } });
            eng->execute(R"(
                void local_uncreated() {
                    open_h();
                    shared_ptr<Derived> loc = new Derived(77, 0, 0);
                    rb_h();
                    // loc exits here: ~Derived / ~Base MUST NOT run because on_rollback_destroy already ran!
                }
                local_uncreated();
            )");
            check_eq(log.size(), 2u);
            check_eq(log[0], std::string("Derived:destroy:77"));
            check_eq(log[1], std::string("Base:destroy:77"));

            // Safety rails: throwing hook + re-entrant snapshot() hook recorded on snapshot_scope, rollback still completes!
            {
                auto eng2 = make_engine();
                bool tried_reenter = false;
                eng2->add_function("try_reenter", [&]() {
                    tried_reenter = true;
                    auto inner = eng2->snapshot();
                    (void)inner;
                });
                eng2->execute(R"(
                    int x = 1;
                    class BadHook {
                        void on_rollback_destroy() {
                            try_reenter();
                        }
                    }
                    array<shared_ptr<BadHook>> bh = [];
                )");
                auto sb = eng2->snapshot();
                eng2->execute("x = 42; bh.push(new BadHook());");
                sb.rollback();
                check_true(tried_reenter);
                check_eq(sb.hook_error_count(), 1u);
                check_true(sb.last_hook_error().find("rollback hook") != std::string::npos);
                check_eq(eng2->execute("x").as_int(), 1);
                check_eq(eng2->execute("bh.size()").as_int(), 0);
            }

            // C++ auto-detected hooks on C++ base inherited by script subclass
            {
                auto eng3 = make_engine();
                auto clog = std::make_shared<std::vector<std::string>>();
                dynamic_binder<sandbox_test_detail::cpp_rollback_base>(*eng3, "CppRbBase")
                    .constructor<>()
                    .property("tag", &sandbox_test_detail::cpp_rollback_base::tag)
                    .build();
                eng3->add_function("attach_log", [clog](sandbox_test_detail::cpp_rollback_base& b) { b.log = clog; });
                eng3->execute(R"(
                    class ScriptSub : CppRbBase {
                        int v = 0;
                        ScriptSub(int t) : CppRbBase() { tag = t; attach_log(this); }
                        void on_rollback_destroy() { }
                        void on_rollback_update() { }
                    }
                    shared_ptr<ScriptSub> s1 = new ScriptSub(1);
                    array<shared_ptr<ScriptSub>> extras = [];
                )");
                {
                    auto sb = eng3->snapshot();
                    eng3->execute("s1.v = 55; extras.push(new ScriptSub(2));");
                }
                check_eq(clog->size(), 2u);
                check_eq((*clog)[0], std::string("cpp:destroy:2"));
                check_eq((*clog)[1], std::string("cpp:update:1"));
            }
        });

        test("immutable enum maps stay valid in VM cell-loop caches across rollback", [this]() {
            auto eng = make_engine();
            eng->execute(R"(
                enum Ai { None, Critter, Melee, Pack, Guard, Summon }
                array<int> kinds = [];
                array<int> counts = [0, 0, 0, 0];
                for (int i = 0; i < 64; ++i) { kinds.push(i % 6); }

                int tally() {
                    int acc = 0;
                    for (int i = 0; i < kinds.size(); ++i) {
                        int a = kinds[i];
                        if (a == Ai.Melee || a == Ai.Pack) {
                            counts[0] = counts[0] + 1;
                            acc = acc + 10;
                        } else if (a == Ai.Guard) {
                            counts[1] = counts[1] + 1;
                            acc = acc + 100;
                        } else if (a == Ai.Summon) {
                            counts[2] = counts[2] + 1;
                            acc = acc + 1000;
                        } else {
                            counts[3] = counts[3] + 1;
                            acc = acc + 1;
                        }
                    }
                    return acc;
                }
            )");
            // Warm up VM cell-loop enum_entry caches before checkpointing
            const int64_t expected = eng->execute("tally()").as_int();
            for (int rep = 0; rep < 5; ++rep) {
                auto sb = eng->snapshot();
                const int64_t r1 = eng->execute("tally()").as_int();
                sb.rollback();
                const int64_t r2 = eng->execute("tally()").as_int();
                check_eq(r1, expected);
                check_eq(r2, expected);
            }
        });

        test("suspended created completed and dead coroutines rewind across rollback", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execute(R"(
                int destroyed = 0;
                class Agent {
                    int id = 0;
                    int steps = 0;
                    coroutine<int> brain = null;
                    Agent(int i) {
                        id = i;
                        brain = think();
                    }
                    ~Agent() { destroyed = destroyed + 1; }
                    coroutine think() -> int {
                        int acc = id * 10;
                        while (true) {
                            steps = steps + 1;
                            acc = acc + 1;
                            yield acc;
                        }
                    }
                }

                coroutine make_seq(int start) -> int {
                    for (int k : [0, 1, 2]) {
                        yield start + k;
                    }
                    return start + 100;
                }

                shared_ptr<Agent> a1 = new Agent(1);
                shared_ptr<Agent> a2 = new Agent(2);
                int first1 = a1.brain.next(); // 11
                int first2 = a2.brain.next(); // 21

                coroutine<int> fresh = make_seq(50);   // status == created
                coroutine<int> mid = make_seq(70);     // status == suspended at k=0
                int m0 = mid.next();                   // 70
            )");
            check_eq(eng->execute("first1").as_int(), 11);
            check_eq(eng->execute("first2").as_int(), 21);
            check_eq(eng->execute("m0").as_int(), 70);

            {
                auto sb = eng->snapshot();
                eng->execute(R"(
                    // Advance surviving method coroutine a1.brain multiple yields
                    a1.brain.next(); // 12
                    a1.brain.next(); // 13
                    // Kill a2 AND its method coroutine during forward execution
                    a2.brain = null;
                    a2 = null;
                    // Start fresh (created -> suspended)
                    fresh.next();
                    // Drive mid to completion (suspended -> completed)
                    mid.next(); // 71
                    mid.next(); // 72
                    mid.next(); // 170 (done)
                )");
                check_eq(eng->execute("destroyed").as_int(), 1);
                check_eq(eng->execute("mid.done()").as_bool(), true);
                sb.rollback();
            }

            // a1.brain rewound back to after first yield (next is 12, steps is 1)
            check_eq(eng->execute("a1.steps").as_int(), 1);
            check_eq(eng->execute("a1.brain.next()").as_int(), 12);
            // a2 and its method coroutine resurrected cleanly (next is 22, steps is 1)
            check_eq(eng->execute("a2 != null && a2.brain != null").as_bool(), true);
            check_eq(eng->execute("a2.steps").as_int(), 1);
            check_eq(eng->execute("a2.brain.next()").as_int(), 22);
            // fresh rewound back to created with initial_args intact (first yield is 50)
            check_eq(eng->execute("fresh.next()").as_int(), 50);
            // mid rewound from completed back to suspended at k=0 (next yield is 71, then 72, then 170)
            check_eq(eng->execute("mid.done()").as_bool(), false);
            check_eq(eng->execute("mid.next()").as_int(), 71);
            check_eq(eng->execute("mid.next()").as_int(), 72);
            check_eq(eng->execute("mid.next()").as_int(), 170);
            check_eq(eng->execute("mid.done()").as_bool(), true);

            // Running-coroutine guard: rolling back a coroutine while it is currently executing throws cleanly
            script_value held_scope_val(std::monostate{}, eng.get());
            eng->add_function("arm_scope_val", [&](script_value sv) { held_scope_val = std::move(sv); });
            eng->add_function("get_scope_val", [&]() -> script_value { return held_scope_val; });
            eng->execute(R"(
                string running_err = "";
                coroutine active_co() -> int {
                    yield 1;
                    try {
                        get_scope_val().rollback();
                    } catch (e) {
                        running_err = e;
                    }
                    return 2;
                }
                coroutine<int> g_co = active_co();
                g_co.next();
                function run_guard_test() -> void {
                    var s = snapshot();
                    arm_scope_val(s);
                    g_co.next();
                    s.discard();
                }
                run_guard_test();
            )");
            held_scope_val = script_value(std::monostate{}, eng.get());
            const std::string err_msg = eng->execute("running_err").as_string();
            check_true(err_msg.find("Cannot roll back a coroutine while it is running") != std::string::npos, "got: " + err_msg);
        });

        test("class-keyed maps untouched changed nested and dead keys restore intact with zero restore errors", [this]() {
            // 1. Untouched map with operator< class keys (probe p2b): must NOT be cleared/corrupted or call operator<
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(R"(
                    int cmp_calls = 0;
                    class K {
                        int v = 0;
                        K(int x) { v = x; }
                        bool operator<(const K& o) { cmp_calls = cmp_calls + 1; return v < o.v; }
                    }
                    map<K, string> m = {};
                    int counter = 0;
                    m[K(5)] = "five";
                    m[K(3)] = "three";
                    m[K(9)] = "nine";
                    int cmps_before = cmp_calls;
                )");
                {
                    auto sb = eng->snapshot();
                    eng->execute("counter = 1;");
                    sb.rollback();
                    check_eq(sb.hook_error_count(), size_t(0));
                }
                check_eq(eng->execute("counter").as_int(), 0);
                check_eq(eng->execute("m.size()").as_int(), 3);
                check_eq(eng->execute("cmp_calls == cmps_before").as_bool(), true); // untouched map did not rebuild!
                check_eq(eng->execute(R"(
                    string out = "";
                    for (var [k, val] : m) { out += to_string(k.v) + "=" + val + " "; }
                    out;
                )").as_string(), "3=three 5=five 9=nine ");
            }

            // 2. Changed maps with operator< keys, hash()/operator== keys with ~H(), and nested class-value keys (probe p2)
            auto run_changed = [&](bool scoped) -> std::string {
                std::string dtors;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("rec_dtor", [&dtors](const std::string& s) { dtors += s + ";"; });
                eng->execute(R"(
                    class K {
                        int v = 0;
                        K(int x) { v = x; }
                        bool operator<(const K& o) { return v < o.v; }
                        bool operator==(const K& o) { return v == o.v; }
                    }
                    class H {
                        int n = 0;
                        H(int x) { n = x; }
                        ~H() { rec_dtor("~H" + to_string(n)); }
                        int hash() { return n; }
                        bool operator==(const H& o) { return n == o.n; }
                    }
                    class Inner {
                        int a = 0;
                        string tag = "";
                        Inner(int x, string t) { a = x; tag = t; }
                    }
                    class OuterKey {
                        Inner inner = Inner(0, "");
                        OuterKey(int x, string t) { inner = Inner(x, t); }
                        bool operator<(const OuterKey& o) {
                            if (inner.a != o.inner.a) { return inner.a < o.inner.a; }
                            return inner.tag < o.inner.tag;
                        }
                        bool operator==(const OuterKey& o) {
                            return inner.a == o.inner.a && inner.tag == o.inner.tag;
                        }
                    }

                    map<K, int> m = {};
                    map<H, int> hm = {};
                    map<OuterKey, string> nm = {};
                    m[K(5)] = 50; m[K(3)] = 30; m[K(9)] = 90;
                    hm[H(1)] = 1; hm[H(2)] = 2;
                    nm[OuterKey(2, "b")] = "two-b";
                    nm[OuterKey(1, "a")] = "one-a";
                    nm[OuterKey(2, "a")] = "two-a";
                )");
                dtors.clear();
                if (scoped) {
                    auto sb = eng->snapshot();
                    eng->execute(R"(
                        m.erase(K(5)); m[K(7)] = 70; m[K(1)] = 10;
                        hm.erase(H(1)); hm[H(3)] = 3;
                        nm.erase(OuterKey(1, "a")); nm[OuterKey(9, "z")] = "nine-z";
                    )");
                    // Confirm H(1) really died during erase in-scope
                    check_true(dtors.find("~H1;") != std::string::npos, "expected ~H1 during erase, got: " + dtors);
                    dtors.clear();
                    sb.rollback();
                    check_eq(sb.hook_error_count(), size_t(0));
                    check_eq(dtors, std::string("")); // E1: no ~H during rollback!
                }
                std::string summary = eng->execute(R"(
                    string s = "m:";
                    for (var [k, val] : m) { s += " " + to_string(k.v) + "=" + to_string(val); }
                    s += " h5=" + to_string(m.contains(K(5))) + " h7=" + to_string(m.contains(K(7)));
                    s += " | hm:";
                    for (var [k, val] : hm) { s += " " + to_string(k.n) + "=" + to_string(val); }
                    s += " h1=" + to_string(hm.contains(H(1))) + " h3=" + to_string(hm.contains(H(3)));
                    s += " | nm:";
                    for (var [k, val] : nm) { s += " " + to_string(k.inner.a) + k.inner.tag + "=" + val; }
                    s += " hn=" + to_string(nm.contains(OuterKey(1, "a"))) + " h9=" + to_string(nm.contains(OuterKey(9, "z")));
                    s;
                )").as_string();
                dtors.clear();
                eng.reset(); // teardown must destroy both surviving H(1) and H(2)!
                check_true(dtors.find("~H1;") != std::string::npos && dtors.find("~H2;") != std::string::npos,
                           "expected both ~H1 and ~H2 at teardown, got: " + dtors);
                return summary;
            };

            const std::string plain = run_changed(false);
            const std::string rolled = run_changed(true);
            check_eq(rolled, plain);
            check_true(rolled.find("m: 3=30 5=50 9=90 h5=true h7=false") != std::string::npos, "got: " + rolled);
            check_true(rolled.find("hm: 1=1 2=2 h1=true h3=false") != std::string::npos, "got: " + rolled);
            check_true(rolled.find("nm: 1a=one-a 2a=two-a 2b=two-b hn=true h9=false") != std::string::npos, "got: " + rolled);
        });

        test("revived instances reclaim exact class registry order for head middle tail multi-drop and watermark", [this]() {
            auto run_order = [&](const std::string& drop_code, bool scoped) -> std::string {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(R"(
                    class E {
                        int id = 0;
                        E(int i) { id = i; }
                        ~E() { }
                    }
                    shared_ptr<E> a = make_shared<E>(1);
                    shared_ptr<E> b = make_shared<E>(2);
                    shared_ptr<E> c = make_shared<E>(3);
                    shared_ptr<E> d = make_shared<E>(4);
                )");
                if (scoped) {
                    auto sb = eng->snapshot();
                    eng->execute(drop_code);
                    sb.rollback();
                }
                return eng->execute(R"(
                    var all = reflect::instances("E");
                    string s = "";
                    for (var x : all) { s += to_string(x.id) + " "; }
                    s;
                )").as_string();
            };

            const std::string baseline = run_order("", false);
            check_eq(baseline, std::string("1 2 3 4 "));
            check_eq(run_order("b = null;", true), baseline);               // middle (p1b)
            check_eq(run_order("a = null;", true), baseline);               // head
            check_eq(run_order("d = null;", true), baseline);               // tail
            check_eq(run_order("c = null; b = null;", true), baseline);     // adjacent pair dropped in reverse
            check_eq(run_order("a = null; c = null; d = null;", true), baseline); // head + inner + tail
            check_eq(run_order("d = null; c = null; b = null; a = null;", true), baseline); // all dropped

            // Destroy-hook tail watermark stays intact when tail dies & revives while a newer local survives
            std::vector<std::string> destroy_log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("dlog", [&destroy_log](const std::string& s) { destroy_log.push_back(s); });
            eng->execute(R"(
                class H {
                    int id = 0;
                    H(int i) { id = i; }
                    void on_rollback_destroy() { dlog("destroy:" + to_string(id)); }
                }
                shared_ptr<H> h1 = make_shared<H>(1);
                shared_ptr<H> h2 = make_shared<H>(2);
                string test_watermark() {
                    auto outer = snapshot();
                    h2 = null;
                    shared_ptr<H> h3 = make_shared<H>(3);
                    outer.rollback();
                    var all = reflect::instances("H");
                    string s = "";
                    for (var x : all) { s += to_string(x.id) + " "; }
                    return s;
                }
            )");
            // h3 is still held by local when reflect::instances runs, so order must be 1 2 3 (h3 at tail!)
            check_eq(eng->execute("test_watermark()").as_string(), std::string("1 2 3 "));
            check_eq(destroy_log.size(), size_t(1));
            check_eq(destroy_log[0], std::string("destroy:3"));
        });

        test("independent engines park and resurrect containers concurrently without shared registry state", [this]() {
            constexpr int kThreads = 4;
            constexpr int kRounds = 25;
            std::atomic<int> passed{0};
            std::vector<std::thread> workers;
            workers.reserve(kThreads);
            for (int t = 0; t < kThreads; ++t) {
                workers.emplace_back([&, t]() {
                    auto eng = make_engine();
                    stdlib::register_all(*eng);
                    eng->execute(R"(
                        class Box {
                            int v = 0;
                            Box(int x) { v = x; }
                            ~Box() { }
                        }
                        array<Box> arr = [Box(1), Box(2), Box(3)];
                        map<string, Box> mp = {"a": Box(10), "b": Box(20)};
                        int base = 7;
                        var fn = [&]() -> int { return base + arr[1].v; };
                    )");
                    bool ok = true;
                    for (int r = 0; r < kRounds; ++r) {
                        auto sb = eng->snapshot();
                        eng->execute("arr = []; mp = {}; fn = null; base = 999;");
                        sb.rollback();
                        if (eng->execute("arr.size()").as_int() != 3 ||
                            eng->execute("mp[\"b\"].v").as_int() != 20 ||
                            eng->execute("fn()").as_int() != 9) {
                            ok = false;
                            break;
                        }
                    }
                    if (ok) { ++passed; }
                });
            }
            for (auto& w : workers) { w.join(); }
            check_eq(passed.load(), kThreads);
        });

        test("deep value graphs have no depth cap in update hooks and snapshot_execute checks nested classes", [this]() {
            // Item 12: on_rollback_update(prev) and differ work accurately past depth 32 (depth 45)
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                std::vector<std::string> hits;
                eng->add_function("rec", [&](const std::string& s) { hits.push_back(s); });
                eng->execute(R"(
                    int DEPTH = 45;
                    var nest(int d) { if (d == 0) { return [1]; } array<var> a = [nest(d - 1)]; return a; }
                    int leaf(var& a, int d) { if (d == 0) { return a[0]; } return leaf(a[0], d - 1); }
                    void set_leaf(var& a, int d, int v) { if (d == 0) { a[0] = v; } else { set_leaf(a[0], d - 1, v); } }
                    class DeepNode {
                        var tree = null;
                        void on_rollback_update(const DeepNode& prev) {
                            DeepNode p = prev;
                            rec(to_string(leaf(p.tree, DEPTH)) + "->" + to_string(leaf(tree, DEPTH)));
                        }
                    }
                    DeepNode dn;
                    dn.tree = nest(DEPTH);
                )");
                // Unchanged deep tree must NOT trigger on_rollback_update
                {
                    auto sb = eng->snapshot();
                }
                check_eq(hits.size(), size_t(0));
                // Mutated leaf at depth 45 MUST show prev=99 and restored=1
                {
                    auto sb = eng->snapshot();
                    eng->execute("set_leaf(dn.tree, DEPTH, 99);");
                }
                check_eq(hits.size(), size_t(1));
                check_eq(hits[0], std::string("99->1"));
            }

            // Item 9: snapshot_execute refuses snapshot-local class nested inside pre-existing class field / array / map
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->execute("class Box { var v = null; }");
                check_throws([&]() {
                    (void)eng->snapshot_execute("class Local { int q = 9; } Box b; b.v = Local(); b;");
                });
                check_throws([&]() {
                    (void)eng->snapshot_execute("class Local { int q = 9; } Box b; b.v = [Local()]; b;");
                });
                check_throws([&]() {
                    (void)eng->snapshot_execute("class Local { int q = 9; } Box b; b.v = {\"k\": Local()}; b;");
                });
            }
        });

        test("replacing or disconnecting a named signal receiver inside a sandbox matches release twin and restores on rollback", [this]() {
            // Matches probe E: mode 0 (no scope) == new|new, mode 1 (release) == new|new, mode 2 (rollback) == new|old
            for (int mode = 0; mode < 3; ++mode) {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                dynamic_binder<sandbox_test_detail::host_bus>(*eng, "HostBus")
                    .constructor<>()
                    .property("on_event", &sandbox_test_detail::host_bus::on_event)
                    .build();
                auto bus = std::make_shared<sandbox_test_detail::host_bus>();
                eng->add_global("bus", bus);
                std::string trace;
                eng->add_function("hit", [&trace](std::string s) { trace += s; });
                eng->execute(R"(bus.on_event.connect("a", [](var v) { hit("old"); });)");
                if (mode == 0) {
                    eng->execute(R"(bus.on_event.connect("a", [](var v) { hit("new"); });)");
                    bus->on_event_sig(1);
                    trace += "|";
                    bus->on_event_sig(1);
                    check_eq(trace, std::string("new|new"));
                } else {
                    auto sb = eng->snapshot();
                    eng->execute(R"(bus.on_event.connect("a", [](var v) { hit("new"); });)");
                    bus->on_event_sig(1);
                    trace += "|";
                    if (mode == 1) {
                        sb.discard();
                        bus->on_event_sig(1);
                        check_eq(trace, std::string("new|new"));
                    } else {
                        sb.rollback();
                        bus->on_event_sig(1);
                        check_eq(trace, std::string("new|old"));
                    }
                }
            }
            // Disconnecting a pre-existing receiver inside a scope is undone by rollback
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                dynamic_binder<sandbox_test_detail::host_bus>(*eng, "HostBus")
                    .constructor<>()
                    .property("on_event", &sandbox_test_detail::host_bus::on_event)
                    .build();
                auto bus = std::make_shared<sandbox_test_detail::host_bus>();
                eng->add_global("bus", bus);
                std::string trace;
                eng->add_function("hit", [&trace](std::string s) { trace += s; });
                eng->execute(R"(bus.on_event.connect("a", [](var v) { hit("old"); });)");
                {
                    auto sb = eng->snapshot();
                    eng->execute(R"(bus.on_event.disconnect("a");)");
                    bus->on_event_sig(1);
                    check_eq(trace, std::string(""));
                    sb.rollback();
                }
                bus->on_event_sig(1);
                check_eq(trace, std::string("old"));
            }
        });

        test("pure C++ host classes auto-detect and invoke on_rollback_destroy, create, and update hooks", [this]() {
            auto log = std::make_shared<std::vector<std::string>>();
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                dynamic_binder<sandbox_test_detail::pure_cpp_rb>(*eng, "CppRb")
                    .constructor<>()
                    .property("tag", &sandbox_test_detail::pure_cpp_rb::tag)
                    .build();
                eng->add_function("make_cpp_rb", [log](int t) {
                    auto p = std::make_shared<sandbox_test_detail::pure_cpp_rb>(log);
                    p->tag = t;
                    return p;
                });
                eng->execute(R"(
                    shared_ptr<CppRb> keep = make_cpp_rb(1);
                    array<shared_ptr<CppRb>> list = [];
                    void init() { list.push(make_cpp_rb(3)); }
                    init();
                )");
                log->clear();
                std::string hook_err;
                size_t hook_err_count = 0;
                {
                    auto sb = eng->snapshot();
                    eng->execute("keep->tag = 11; list.clear(); list.push(make_cpp_rb(2));");
                    log->push_back("-- rollback");
                    sb.rollback();
                    hook_err_count = sb.hook_error_count();
                    hook_err = sb.last_hook_error();
                }
                check_eq(eng->execute("keep->tag").as_int(), 11);
                check_eq(eng->execute("list.size()").as_int(), 1);
                check_eq(eng->execute("list[0]->tag").as_int(), 3);
                std::string joined;
                for (const auto& s : *log) { if (!joined.empty()) joined += ","; joined += s; }
                check_eq(size_t(0), hook_err_count, "hook_err=" + hook_err + " log=" + joined);
                // Order: destroy:2 BEFORE ~cpp_rb:2, then create:3, then update:11
                check_eq(size_t(5), log->size(), "log=" + joined);
                check_eq((*log)[0], std::string("-- rollback"));
                check_eq((*log)[1], std::string("destroy:2"));
                check_eq((*log)[2], std::string("~cpp_rb:2"));
                check_eq((*log)[3], std::string("create:3"));
                check_eq((*log)[4], std::string("update:11"));
            }
        });

        test("by-reference capture cells follow E-prime on drop, release, and rollback revival", [this]() {
            // Release twin (matches p12_true.jai vs p12_false.jai)
            auto run_twin = [&](bool scoped) -> std::string {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                std::string trace;
                eng->add_function("rec", [&](std::string s) {
                    if (!trace.empty()) { trace += "|"; }
                    trace += s;
                });
                eng->execute(R"(
                    class E { int id = 0; E(int i) { id = i; } ~E() { rec("~E" + to_string(id)); } }
                    var f = null;
                    var g = null;
                    void mk() { E e = E(1); f = [&e]() { return e.id; }; g = [&e]() { return e.id + 10; }; }
                    void go(bool sc) {
                        mk();
                        rec("made:" + to_string(f()) + ":" + to_string(g()));
                        if (sc) {
                            auto s = snapshot();
                            f = null; g = null;
                            rec("dropped");
                            s.discard();
                            rec("released");
                        } else {
                            f = null; g = null;
                            rec("dropped");
                            rec("released");
                        }
                        rec("end");
                    }
                )");
                eng->execute(scoped ? "go(true);" : "go(false);");
                return trace;
            };
            const std::string unguarded = run_twin(false);
            const std::string released = run_twin(true);
            check_eq(unguarded, released);
            check_eq(std::string("made:1:11|~E1|dropped|released|end"), released);

            // Rollback revival: dropping f & g destroys E(1) immediately, rollback resurrects shared ref cell in place!
            {
                int dtors = 0;   // the engine's end counts too
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->add_function("on_dtor", [&]() { ++dtors; });
                eng->execute(R"(
                    class E { int id = 0; E(int i) { id = i; } ~E() { on_dtor(); } }
                    var inc = null;
                    var read = null;
                    void mk() {
                        E e = E(1);
                        inc = [&e]() { e.id = e.id + 5; return e.id; };
                        read = [&e]() { return e.id; };
                    }
                    mk();
                )");
                {
                    auto sb = eng->snapshot();
                    eng->execute("inc(); inc = null; read = null;");
                    check_eq(1, dtors); // E destroyed immediately on drop inside scope
                    sb.rollback();
                }
                check_eq(1, eng->execute("read()").as_int());
                // Shared capture cell identity survived revival: inc() mutates the same cell read() observes
                check_eq(6, eng->execute("inc()").as_int());
                check_eq(6, eng->execute("read()").as_int());
            }
        });

        test("rollback suppresses script destructors on cancelled in-scope script_run and restores host-held script objects", [this]() {
            // Item 11 (probe2 I): cancelling a suspended in-scope script_run during rollback suppresses script ~T() (E1),
            // while cancelling outside rollback still runs ~T() normally.
            for (bool scoped : {false, true}) {
                int dtors = 0;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->add_function("on_foo_dtor", [&]() { ++dtors; });
                eng->execute(R"(class Foo { int n = 0; Foo(int i) { n = i; } ~Foo() { on_foo_dtor(); } })");
                std::optional<snapshot_scope> sb;
                if (scoped) { sb.emplace(eng->snapshot()); }
                script_run r = eng->start(R"(void body() { Foo f = Foo(7); sleep(10.0); } body();)");
                check_eq(false, r.done());
                if (scoped) {
                    sb->rollback();
                    check_eq(0, dtors); // E1: rollback suppresses ~Foo on cancelled in-scope run
                } else {
                    r.cancel();
                    check_eq(1, dtors); // control: normal cancel runs ~Foo
                }
            }

            // Item 14 (probe B): script object reachable only from host held_value is restored on rollback,
            // and destroying a temporary held_value mid-scope never dangles or delays ~T().
            {
                int temp_dtors = 0;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->add_function("on_temp_dtor", [&]() { ++temp_dtors; });
                eng->execute(R"(
                    class Foo { int n = 1; }
                    class Temp { int k = 9; ~Temp() { on_temp_dtor(); } }
                    shared_ptr<Foo> make_foo() { return make_shared<Foo>(); }
                    shared_ptr<Temp> make_temp() { return make_shared<Temp>(); }
                )");
                held_value h = eng->execute("make_foo()");
                eng->add_function("host_obj", [&h]() -> script_value { return h; });
                std::optional<held_value> temp_h;
                temp_h.emplace(eng->execute("make_temp()"));
                {
                    auto sb = eng->snapshot();
                    eng->execute("host_obj()->n = 5;");
                    check_eq(5, eng->execute("host_obj()->n").as_int());
                    temp_h.reset();
                    check_eq(1, temp_dtors); // E-prime: temp destroyed immediately on host drop
                    sb.rollback();
                }
                check_eq(1, eng->execute("host_obj()->n").as_int());
            }
        });

        test("static locals rewind mutations, first-time init, and script-open sandboxes", []() {
            int dtors = 0;   // the engine's own end runs script destructors that count here
            int rb_destroys = 0;
            int rb_updates = 0;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("on_dtor", [&dtors]() { ++dtors; });
            eng->add_function("on_rb_destroy", [&rb_destroys]() { ++rb_destroys; });
            eng->add_function("on_rb_update", [&rb_updates]() { ++rb_updates; });
            eng->execute(R"(
                int init_calls = 0;
                class Box {
                    int v = 0;
                    Box(int x) { v = x; init_calls += 1; }
                    ~Box() { on_dtor(); }
                    void on_rollback_destroy() { on_rb_destroy(); }
                    void on_rollback_update() { on_rb_update(); }
                }
                int bump_ready() {
                    static int n = 10;
                    static Box b = Box(1);
                    n += 1;
                    b.v += 10;
                    return n * 100 + b.v;
                }
                int first_time() {
                    static int k = 5;
                    static Box lazy = Box(7);
                    k += 1;
                    lazy.v += 1;
                    return k * 100 + lazy.v;
                }
                int script_first_time() {
                    static int s = 40;
                    s += 2;
                    return s;
                }
                int test_in_script_rollback() {
                    auto sb = snapshot();
                    int a = script_first_time();
                    sb.rollback();
                    if (sb.expired()) { return -1; }
                    return a * 1000 + script_first_time();
                }
            )");

            // Initialize bump_ready() before sandbox
            check_eq(1111, eng->execute("bump_ready()").as_int());
            check_eq(1, eng->get_variable("init_calls").as_int());

            {
                auto sb = eng->snapshot();
                check_eq(1221, eng->execute("bump_ready()").as_int());
                check_eq(608, eng->execute("first_time()").as_int());
                check_eq(2, eng->get_variable("init_calls").as_int());
                sb.rollback();
            }

            // lazy Box created inside sandbox got on_rollback_destroy, ~Box suppressed; ready Box got on_rollback_update
            check_eq(0, dtors);
            check_eq(1, rb_destroys);
            check_eq(1, rb_updates);
            check_eq(1, eng->get_variable("init_calls").as_int());
            // Re-calling after rollback starts from checkpoint state and re-runs first_time()'s static init!
            check_eq(1221, eng->execute("bump_ready()").as_int());
            check_eq(608, eng->execute("first_time()").as_int());
            check_eq(2, eng->get_variable("init_calls").as_int());

            // Script-opened sandbox initializing a static local must NOT expire as expired_program_changed
            check_eq(42042, eng->execute("test_in_script_rollback()").as_int());
            check_eq(44, eng->execute("script_first_time()").as_int());
        });

        test("reclassed survivors restore class registry without crashing, late destructors stay silent during rollback, and snapshot_execute copies survive their own rollback", []() {
            // S1: reclassed survivor (with and without destructor) restores exact class registry & type
            {
                int d_dtors = 0;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("d_dtor", [&d_dtors]() { ++d_dtors; });
                eng->execute(R"(
                    class Base { int held = 1; }
                    class D : Base { int extra = 3; ~D() { d_dtor(); } }
                    Base a;
                    Base g;
                    Base c;
                    a.held = 10; g.held = 20; c.held = 30;
                    void run_reclass() {
                        auto s = snapshot();
                        g = D();
                        g.held = 5;
                        s.rollback();
                    }
                    run_reclass();
                )");
                check_eq(1, d_dtors); // only the temporary D() rhs died in-scope; none during rollback
                check_eq(3, eng->execute("reflect::instances(\"Base\").size()").as_int());
                check_eq(0, eng->execute("reflect::instances(\"D\").size()").as_int());
                check_eq("Base", eng->execute("reflect::type_of(g)").as_string());
                check_eq(20, eng->execute("g.held").as_int());
                // Verify exact checkpoint registry order (a -> g -> c)
                check_eq(102030, eng->execute(R"(
                    auto xs = reflect::instances("Base");
                    xs[0].held * 10000 + xs[1].held * 100 + xs[2].held
                )").as_int());
                eng.reset();
                check_eq(1, d_dtors); // g is a Base again, so teardown runs no ~D and never crashes!
            }

            // S2 / NEW-1: late-destructor instance born and reclassed inside scope must NOT run ~D during rollback
            {
                int d_dtors = 0;
                int dtors_before_rb = 0;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("d_dtor", [&d_dtors]() { ++d_dtors; });
                eng->add_function("mark_before_rb", [&]() { dtors_before_rb = d_dtors; });
                eng->execute(R"(
                    class Base { int held = 1; }
                    class D : Base { ~D() { d_dtor(); } }
                    class Box { Base b; }
                    shared_ptr<Box> box;
                    void run_late() {
                        auto s = snapshot();
                        box = make_shared<Box>();
                        box->b = D();
                        box->b.held = 5;
                        mark_before_rb();
                        s.rollback();
                    }
                    run_late();
                )");
                check_eq(1, dtors_before_rb); // only the temporary D() rhs died before rollback
                check_eq(dtors_before_rb, d_dtors); // ZERO script destructors during rollback!
                check_true(eng->execute("box == null").as_bool());
            }

            // S3: snapshot_execute returned copy must not be un-created by its own rollback and keeps ~H armed
            {
                int hooks = 0, dtors = 0;   // the engine's end counts too
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->add_function("hook_hit", [&hooks]() { ++hooks; });
                eng->add_function("dtor_hit", [&dtors]() { ++dtors; });
                eng->execute(R"(
                    class H {
                        int v = 1;
                        ~H() { dtor_hit(); }
                        void on_rollback_destroy() { hook_hit(); }
                    }
                    H keep;
                )");
                {
                    held_value r = eng->snapshot_execute("keep.v = 5; keep;");
                    check_eq(0, hooks);
                    check_eq(0, dtors);
                    check_eq(1, eng->execute("keep.v").as_int());
                    check_eq(2, eng->execute("reflect::instances(\"H\").size()").as_int());
                }
                check_eq(0, hooks);
                check_eq(1, dtors);
                check_eq(1, eng->execute("reflect::instances(\"H\").size()").as_int());
            }
        });

        test("weak signal undo preserves release twin and resurrects replaced or disconnected closures across nested scopes", []() {
            // S4 (probe6): replacing or disconnecting a named script receiver holding the last ref to E
            // runs ~E immediately (exact release twin), and rollback resurrects E and restores the receiver!
            auto run_signal_case = [&](bool do_replace, bool do_rollback) -> std::string {
                std::string log;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("rec", [&log](const std::string& s) { log += s + ";"; });
                bind_signal_type<void(int)>(*eng, "int_signal");
                dynamic_binder<sandbox_test_detail::host_bus>(*eng, "HostBus")
                    .constructor<>()
                    .property("on_event", &sandbox_test_detail::host_bus::on_event)
                    .build();
                auto bus = std::make_shared<sandbox_test_detail::host_bus>();
                bus->on_event_sig.script_engine(eng.get());
                eng->add_global("bus", bus);

                eng->execute(R"(
                    class E {
                        int id = 0;
                        E(int x) { id = x; }
                        ~E() { rec("~E" + to_string(id)); }
                    }
                    shared_ptr<E> e = make_shared<E>(1);
                    bus.on_event.connect("a", [e](int v) { rec("old" + to_string(e->id) + ":" + to_string(v)); });
                    e = null;
                )");
                log.clear();

                {
                    auto sb = eng->snapshot();
                    if (do_replace) {
                        eng->execute(R"(
                            bus.on_event.connect("a", [](int v) { rec("new:" + to_string(v)); });
                        )");
                    } else {
                        eng->execute(R"(bus.on_event.disconnect("a");)");
                    }
                    log += "after_op;";
                    bus->on_event_sig.emit(7);
                    log += "before_end;";
                    if (do_rollback) {
                        sb.rollback();
                    } else {
                        sb.discard();
                    }
                    log += "after_end;";
                }
                bus->on_event_sig.emit(9);
                log += "before_destroy;";
                eng.reset();
                return log;
            };

            // Release twin: ~E1 MUST fire BEFORE "after_op;" (not delayed to sb.discard()!)
            const std::string rel_replace = run_signal_case(/*do_replace=*/true, /*do_rollback=*/false);
            check_eq(std::string("~E1;after_op;new:7;before_end;after_end;new:9;before_destroy;"), rel_replace);
            const std::string rel_disc = run_signal_case(/*do_replace=*/false, /*do_rollback=*/false);
            check_eq(std::string("~E1;after_op;before_end;after_end;before_destroy;"), rel_disc);

            // Rollback: ~E1 fires in-scope, rollback resurrects E1 and reconnects "old1", then teardown destroys ~E1
            const std::string rb_replace = run_signal_case(/*do_replace=*/true, /*do_rollback=*/true);
            check_eq(std::string("~E1;after_op;new:7;before_end;after_end;old1:9;before_destroy;~E1;"), rb_replace);
            const std::string rb_disc = run_signal_case(/*do_replace=*/false, /*do_rollback=*/true);
            check_eq(std::string("~E1;after_op;before_end;after_end;old1:9;before_destroy;~E1;"), rb_disc);

            // Nested scopes: outer opens -> inner replaces "a" and adds "b" -> outer rolls back directly
            {
                std::string log;
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->add_function("rec", [&log](const std::string& s) { log += s + ";"; });
                bind_signal_type<void(int)>(*eng, "int_signal");
                dynamic_binder<sandbox_test_detail::host_bus>(*eng, "HostBus")
                    .constructor<>()
                    .property("on_event", &sandbox_test_detail::host_bus::on_event)
                    .build();
                auto bus = std::make_shared<sandbox_test_detail::host_bus>();
                bus->on_event_sig.script_engine(eng.get());
                eng->add_global("bus", bus);
                eng->execute(R"(
                    class E { int id = 0; E(int x) { id = x; } ~E() { rec("~E" + to_string(id)); } }
                    shared_ptr<E> e = make_shared<E>(1);
                    bus.on_event.connect("a", [e](int v) { rec("a0:" + to_string(e->id) + ":" + to_string(v)); });
                    e = null;
                )");
                log.clear();
                {
                    auto s1 = eng->snapshot();
                    eng->execute(R"(
                        var keep = [](int v) { rec("b1:" + to_string(v)); };
                        bus.on_event.connect("b", keep);
                    )");
                    {
                        auto s2 = eng->snapshot();
                        eng->execute(R"(
                            bus.on_event.connect("a", [](int v) { rec("a2:" + to_string(v)); });
                            bus.on_event.connect("b", [](int v) { rec("b2:" + to_string(v)); });
                        )");
                        s1.rollback(); // unwinds s2 and s1 together!
                        (void)s2;
                    }
                }
                check_true(log.find("~E1;") != std::string::npos, "expected ~E1 during replace: " + log);
                log.clear();
                bus->on_event_sig.emit(3);
                check_eq(std::string("a0:1:3;"), log); // "a" restored to a0, "b" completely disconnected!
                eng.reset();
                check_eq(std::string("a0:1:3;~E1;"), log);
            }
        });

        test("class redefinition is refused while a snapshot is open and compound maps restore after other maps", []() {
            // S5 (probe4 R): redefining an existing class while a snapshot is open throws cleanly without mutating class
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                eng->execute(R"(
                    class C {
                        int a = 1;
                        int get() { return a; }
                    }
                    C orig;
                    orig.a = 42;
                )");
                {
                    auto sb = eng->snapshot();
                    bool threw = false;
                    std::string err;
                    try {
                        eng->execute(R"(
                            class C {
                                int a = 9;
                                int b = 2;
                                int get() { return a + b; }
                            }
                        )");
                    } catch (const std::exception& e) {
                        threw = true;
                        err = e.what();
                    }
                    check_true(threw, "expected class redefinition inside sandbox to throw");
                    check_true(err.find("Cannot redefine class 'C'") != std::string::npos, "got: " + err);
                    sb.rollback();
                    check_eq(sb.hook_error_count(), size_t(0));
                }
                check_eq(42, eng->execute("orig.get()").as_int());
                check_eq(1, eng->execute("C fresh; fresh.get()").as_int());
            }

            // S6(a+b): compound-keyed map whose operator< reads another map restores accurately after other maps,
            // and map with live entry reference restores cleanly without O(n^2) mismatch.
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(R"(
                    map<int, int> weights = { 1: 100, 2: 200, 3: 300 };
                    class Key {
                        int id = 0;
                        Key(int i) { id = i; }
                        bool operator<(const Key& o) { return weights[id] < weights[o.id]; }
                        bool operator==(const Key& o) { return id == o.id; }
                    }
                    map<Key, string> km = {};
                    km[Key(1)] = "one";
                    km[Key(2)] = "two";
                    km[Key(3)] = "three";

                    map<string, int> watched = { "a": 1, "b": 2, "c": 3 };
                    int& ref_b = watched["b"];
                )");
                {
                    auto sb = eng->snapshot();
                    eng->execute(R"(
                        // Flip weights and erase/add entries in both maps
                        weights[1] = 999;
                        weights[3] = 1;
                        km.erase(Key(2));
                        km[Key(1)] = "changed";
                        watched["b"] = 99;
                        watched["d"] = 4;
                        watched.erase("a");
                    )");
                    sb.rollback();
                    check_eq(sb.hook_error_count(), size_t(0));
                }
                check_eq(100, eng->execute("weights[1]").as_int());
                check_eq(300, eng->execute("weights[3]").as_int());
                check_eq(std::string("1=one;2=two;3=three;"), eng->execute(R"(
                    string out = "";
                    for (var [k, v] : km) { out += to_string(k.id) + "=" + v + ";"; }
                    out;
                )").as_string());
                check_eq(2, eng->execute("ref_b").as_int());
                check_eq(3, eng->execute("watched.size()").as_int());
                check_eq(1, eng->execute("watched[\"a\"]").as_int());
                check_eq(false, eng->execute("watched.contains(\"d\")").as_bool());
            }
        });

        test("a paused coroutine keeps every local across a rolled-back scope, empty or advancing, from script and from C++", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execute(R"(
                using math::vec2;
                string trail = "";
                class P { int v = 1; }
                class D { int v = 1; ~D() { trail += "~D" + to_string(v) + ";"; } }
                coroutine int c_value() { P p; p.v = 3; yield p.v; p.v += 1; yield p.v; }
                coroutine int c_valueinit() { P p = P(); p.v = 3; yield p.v; p.v += 1; yield p.v; }
                coroutine int c_dtor() { D d; d.v = 3; yield d.v; d.v += 1; yield d.v; }
                coroutine int c_shared() { shared_ptr<P> p = make_shared<P>(); p->v = 3; yield p->v; p->v += 1; yield p->v; }
                coroutine int c_var() { var x = P(); x.v = 3; yield x.v; x.v += 1; yield x.v; }
                coroutine int c_param(P q) { q.v = 3; yield q.v; q.v += 1; yield q.v; }
                coroutine int c_map() { map<string, int> m = {"a": 3}; yield m["a"]; m["a"] += 1; yield m["a"]; }
                coroutine int c_arrobj() { array<P> a = [P()]; a[0].v = 3; yield a[0].v; a[0].v += 1; yield a[0].v; }
                coroutine int c_weak() { shared_ptr<P> keep = make_shared<P>(); keep->v = 3; weak_ptr<P> w = keep; yield w.lock()->v; keep->v += 1; yield w.lock()->v; }
                coroutine int c_lambda() { int n = 3; auto f = [&n]() { n += 1; return n; }; yield n; yield f(); }
                coroutine int c_vec() { vec2 p = vec2(3.0, 0.0); yield cast<int>(p.x); p.x += 1.0; yield cast<int>(p.x); }
                coroutine<int> h;
                coroutine<int> make(string kind) {
                    if (kind == "value") { return c_value(); }
                    if (kind == "valueinit") { return c_valueinit(); }
                    if (kind == "dtor") { return c_dtor(); }
                    if (kind == "shared") { return c_shared(); }
                    if (kind == "var") { return c_var(); }
                    if (kind == "param") { return c_param(P()); }
                    if (kind == "map") { return c_map(); }
                    if (kind == "arrobj") { return c_arrobj(); }
                    if (kind == "weak") { return c_weak(); }
                    if (kind == "lambda") { return c_lambda(); }
                    return c_vec();
                }
                array<string> kinds = ["value", "valueinit", "dtor", "shared", "var", "param", "map", "arrobj", "weak", "lambda", "vec"];
                string resumed() {
                    try { return to_string(h.next()); } catch (e) { return "THREW " + to_string(e); }
                }
                string in_script(bool advance) {
                    string out = "";
                    for (string k : kinds) {
                        h = make(k);
                        out += k + ":" + to_string(h.next());
                        {
                            auto s = snapshot();
                            if (advance) { out += ">" + to_string(h.next()); }
                            s.rollback();
                        }
                        out += "," + resumed() + ";";
                        h = null;
                    }
                    return out + trail;
                }
            )");
            const std::string expected_empty = "value:3,4;valueinit:3,4;dtor:3,4;shared:3,4;var:3,4;param:3,4;map:3,4;arrobj:3,4;weak:3,4;lambda:3,4;vec:3,4;~D4;";
            const std::string expected_advance = "value:3>4,4;valueinit:3>4,4;dtor:3>4,4;shared:3>4,4;var:3>4,4;param:3>4,4;map:3>4,4;arrobj:3>4,4;weak:3>4,4;lambda:3>4,4;vec:3>4,4;~D4;";
            check_eq(expected_empty, eng->execute("trail = \"\"; in_script(false)").as_string());
            check_eq(expected_advance, eng->execute("trail = \"\"; in_script(true)").as_string());

            for (const bool advance : {false, true}) {
                eng->execute("trail = \"\";");
                std::string out;
                for (const char* kind : {"value", "valueinit", "dtor", "shared", "var", "param", "map", "arrobj", "weak", "lambda", "vec"}) {
                    out += std::string(kind) + ":" + std::to_string(eng->execute("h = make(\"" + std::string(kind) + "\"); h.next()").as_int());
                    {
                        auto s = eng->snapshot();
                        if (advance) { out += ">" + std::to_string(eng->execute("h.next()").as_int()); }
                    }
                    out += "," + eng->execute("string r = resumed(); h = null; r").as_string() + ";";
                }
                out += eng->execute("trail").as_string();
                check_eq(advance ? expected_advance : expected_empty, out);
            }
        });

        test("a static local whose initializer calls a script function re-initializes after its first initialization is rolled back", []() {
            const char* program = R"(
                int calls = 0;
                int pure() { return 7; }
                int next_id() { calls += 1; return calls; }
                int f_call() { static int x = pure(); x += 1; return x; }
                int f_expr() { static int x = pure() + 1; return x; }
                int f_side() { static int x = next_id(); return x; }
                string all() { return to_string(f_call()) + "," + to_string(f_expr()) + "," + to_string(f_side()); }
                string in_script() {
                    string out = "";
                    {
                        auto s = snapshot();
                        out += all();
                        s.rollback();
                        out += s.expired() ? " expired " : " rolled back ";
                    }
                    return out + all() + " calls=" + to_string(calls);
                }
            )";
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(program);
                {
                    auto s = eng->snapshot();
                    check_eq(std::string("8,8,1"), eng->execute("all()").as_string());
                }
                check_eq(0, eng->execute("calls").as_int());
                check_eq(std::string("8,8,1"), eng->execute("all()").as_string());
                check_eq(9, eng->execute("f_call()").as_int());
            }
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execute(program);
                check_eq(std::string("8,8,1 rolled back 8,8,1 calls=1"), eng->execute("in_script()").as_string());
                check_eq(9, eng->execute("f_call()").as_int());
            }
        });

        test("a rollback that undid a module's reload gives the import its old stamp back, so importing the changed file reloads it", []() {
            const std::filesystem::path dir = jai::foundry::test_temp_directory() / "sb_reimport_stamp";
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
            std::filesystem::create_directories(dir);
            const std::filesystem::path mod_path = dir / "stamped_mod.jai";
            int stamp_shift = 0;
            const auto write_module = [&](int version) {
                {
                    std::ofstream f(mod_path, std::ios::binary | std::ios::trunc);
                    f << "int mf() { return " << version << "; }\nnote_run();\n";
                }
                stamp_shift += 5;
                std::filesystem::last_write_time(mod_path, std::filesystem::last_write_time(mod_path) + std::chrono::seconds(stamp_shift));
            };
            auto eng = make_engine();
            stdlib::register_all(*eng);
            int runs = 0;
            eng->add_function("note_run", [&runs]() { ++runs; });
            eng->import_recheck_interval(0);
            eng->add_include_path(dir.string());
            const std::string imp = "import \"stamped_mod.jai\"; mf()";
            write_module(1);
            check_eq(1, eng->execute(imp).as_int());
            write_module(2);
            {
                auto sb = eng->snapshot();
                check_eq(2, eng->execute(imp).as_int());
            }
            check_eq(1, eng->execute("mf()").as_int());
            check_eq(2, runs);
            check_eq(2, eng->execute(imp).as_int());
            check_eq(3, runs);
            check_eq(2, eng->execute(imp).as_int());
            check_eq(3, runs);

            // a reload outside any scope, then a scope that changes the program's shape: the rollback keeps the newer stamp
            write_module(3);
            check_eq(3, eng->execute(imp).as_int());
            check_eq(4, runs);
            {
                auto sb = eng->snapshot();
                eng->execute("int declared_in_scope = 1;");
            }
            check_false(eng->has_variable("declared_in_scope"));
            check_eq(3, eng->execute(imp).as_int());
            check_eq(4, runs);
            std::filesystem::remove_all(dir, ec);
        });

        test("an exception thrown out of a snapshot scope survives the rollback: no destroy hook, fields intact, ~T when its catch ends", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            engine* raw = eng.get();
            eng->add_function("in_cpp_scope", [raw](bool use, std::function<void()> f) {
                if (use) {
                    auto s = raw->snapshot();
                    f();
                } else {
                    f();
                }
            });
            eng->execute(R"(
                int g = 0;
                class Inner {
                    int v = 0;
                    Inner(int x) { v = x; }
                    ~Inner() { note("~Inner" + to_string(v)); }
                    void on_rollback_destroy() { note("destroy Inner" + to_string(v)); }
                }
                class Err {
                    string msg = "";
                    shared_ptr<Inner> inner;
                    Err(string m) { msg = m; inner = make_shared<Inner>(7); }
                    ~Err() { note("~Err " + msg); }
                    void on_rollback_destroy() { note("destroy Err " + msg); }
                }
                void thrower(string m) { g += 1; throw Err(m); }
                void scoped(bool use, string m) {
                    if (use) {
                        auto s = snapshot();
                        thrower(m);
                    } else {
                        thrower(m);
                    }
                }
                void caught_outside(bool use) {
                    try { scoped(use, "a"); } catch (Err e) { note("caught " + e.msg + " inner " + to_string(e.inner->v)); }
                    note("after");
                }
                void rethrown_from_scope(bool use) {
                    try {
                        if (use) {
                            auto s = snapshot();
                            try { thrower("b"); } catch (Err e) { note("caught in scope " + e.msg); throw e; }
                        } else {
                            try { thrower("b"); } catch (Err e) { note("caught in scope " + e.msg); throw e; }
                        }
                    } catch (Err e) { note("caught outside " + e.msg + " inner " + to_string(e.inner->v)); }
                    note("after");
                }
                void nested(bool use) {
                    try {
                        if (use) {
                            auto outer = snapshot();
                            g += 10;
                            {
                                auto inner = snapshot();
                                g += 100;
                                thrower("c");
                            }
                        } else {
                            thrower("c");
                        }
                    } catch (Err e) { note("caught " + e.msg + " inner " + to_string(e.inner->v)); }
                    note("after");
                }
                void through_host(bool use) {
                    try { in_cpp_scope(use, []() { thrower("d"); }); } catch (Err e) { note("caught " + e.msg + " inner " + to_string(e.inner->v)); }
                    note("after");
                }
            )");
            for (const char* scenario : {"caught_outside", "rethrown_from_scope", "nested", "through_host"}) {
                log.clear();
                eng->execute(std::string(scenario) + "(false);");
                const std::string plain = log;
                const int64_t g_before = eng->execute("g").as_int();
                log.clear();
                eng->execute(std::string(scenario) + "(true);");
                check_eq(plain, log, std::string(scenario) + ": the scoped run's events are the plain run's");
                check_eq(g_before, eng->execute("g").as_int(), std::string(scenario) + ": the scope's writes are undone");
            }

            log.clear();
            try { eng->execute("thrower(\"e\");"); } catch (const std::exception&) { log += "host caught;"; }
            const std::string plain = log;
            const int64_t g_before = eng->execute("g").as_int();
            log.clear();
            try {
                auto s = eng->snapshot();
                eng->execute("thrower(\"e\");");
            } catch (const std::exception&) { log += "host caught;"; }
            check_eq(plain, log, "a C++ scope the throw leaves");
            check_eq(g_before, eng->execute("g").as_int());
        });

        test("a thrown closure, or a thrown object holding one, keeps what its captures hold on every backend", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            eng->execute(R"(
                int g = 0;
                class P {
                    int v = 0;
                    P(int x) { v = x; }
                    ~P() { note("~P " + to_string(v)); }
                    void on_rollback_destroy() { note("destroy P " + to_string(v)); }
                }
                class Err {
                    string m = "";
                    function<int()> fn;
                    Err(string a) { m = a; }
                    ~Err() { note("~Err " + m); }
                }
                void scoped(bool use, function<void()> body) {
                    if (use) {
                        auto s = snapshot();
                        g += 1;
                        body();
                    } else {
                        body();
                    }
                }
                void thrown_closures(bool use) {
                    try { scoped(use, []() { shared_ptr<P> p = make_shared<P>(1); auto f = [p]() { return p->v; }; throw f; }); } catch (var f) { note("caught " + to_string(f())); }
                    note("after");
                    try { scoped(use, []() { P cp = P(2); auto f = [cp]() { return cp.v; }; throw f; }); } catch (var f) { note("caught " + to_string(f())); }
                    note("after");
                    try { scoped(use, []() { shared_ptr<P> p = make_shared<P>(3); Err e = Err("fn"); e.fn = [p]() { return p->v; }; throw e; }); } catch (Err e) { note("caught " + to_string(e.fn())); }
                    note("after");
                }
            )");
            log.clear();
            eng->execute("thrown_closures(false);");
            const std::string plain = log;
            log.clear();
            eng->execute("thrown_closures(true);");
            check_eq(plain, log);
            check_eq(0, eng->execute("g").as_int());
        });

        test("what a thrown object reaches only through an object the rollback restores is un-created with its hook", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            eng->execute(R"(
                class P {
                    int v = 0;
                    P(int x) { v = x; }
                    ~P() { note("~P " + to_string(v)); }
                    void on_rollback_destroy() { note("destroy P " + to_string(v)); }
                }
                class Box { array<P> items; shared_ptr<P> one; }
                class Err {
                    string m = "";
                    shared_ptr<Box> box;
                    shared_ptr<P> keep;
                    Err(string a) { m = a; }
                    ~Err() { note("~Err " + m); }
                }
                shared_ptr<Box> gbox = make_shared<Box>();
                void throw_through_restored(bool keep_one) {
                    auto s = snapshot();
                    gbox->items.push(P(5));
                    gbox->one = make_shared<P>(6);
                    Err e = Err("reach");
                    e.box = gbox;
                    if (keep_one) { e.keep = gbox->one; }
                    throw e;
                }
                void run_it(bool keep_one) {
                    try { throw_through_restored(keep_one); } catch (Err e) {
                        note("caught items=" + to_string(e.box->items.size()) + " one null=" + to_string(e.box->one == null) + " keep null=" + to_string(e.keep == null));
                    }
                    note("after P=" + to_string(reflect::instances("P").size()));
                }
            )");
            log.clear();
            eng->execute("run_it(false);");
            check_eq(std::string("~P 5;destroy P 6;destroy P 5;caught items=0 one null=true keep null=true;~Err reach;after P=0;"), log);
            log.clear();
            eng->execute("run_it(true);");
            check_eq(std::string("~P 5;destroy P 5;caught items=0 one null=true keep null=false;~Err reach;~P 6;after P=0;"), log);
        });

        test("an object made inside nested scopes and kept by a live local is un-created once", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            eng->execute(R"(
                class K {
                    string n = "";
                    K(string a) { n = a; }
                    ~K() { note("~K " + n); }
                    void on_rollback_destroy() { note("destroy K " + n); }
                }
                int g = 0;
                void nested() {
                    shared_ptr<K> keep;
                    {
                        auto s1 = snapshot();
                        g = 1;
                        {
                            auto s2 = snapshot();
                            keep = make_shared<K>("k");
                            g = 2;
                        }
                        note("after inner g=" + to_string(g));
                    }
                    note("after outer g=" + to_string(g) + " keep=" + keep->n);
                    keep = null;
                    note("dropped");
                }
            )");
            eng->execute("nested();");
            check_eq(std::string("destroy K k;after inner g=1;after outer g=0 keep=k;dropped;"), log);
        });

        test("an object made in a scope and kept by a live local runs no destructor after the rollback, with or without a hook", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            eng->execute(R"(
                class H {
                    string n = "";
                    H(string a) { n = a; }
                    ~H() { note("~H " + n); }
                    void on_rollback_destroy() { note("destroy H " + n); }
                }
                class N {
                    string n = "";
                    N(string a) { n = a; }
                    ~N() { note("~N " + n); }
                }
                int g = 0;
                void kept() {
                    shared_ptr<H> h;
                    shared_ptr<N> n;
                    {
                        auto s = snapshot();
                        g = 1;
                        h = make_shared<H>("hooked");
                        n = make_shared<N>("plain");
                        s.rollback();
                    }
                    note("after rollback g=" + to_string(g) + " h=" + h->n + " n=" + n->n);
                    h = null;
                    note("dropped h");
                    n = null;
                    note("dropped n");
                }
            )");
            eng->execute("kept();");
            check_eq(std::string("destroy H hooked;after rollback g=0 h=hooked n=plain;dropped h;dropped n;"), log);
        });

        test("a rollback ring stays under a memory cap: what a rollback un-created is forgotten once no open scope can un-create it again", []() {
            const char* program = R"(
                class Spark { int a = 0; array<int> pad = [1, 2, 3, 4, 5, 6, 7, 8]; void on_rollback_destroy() { } }
                array<shared_ptr<Spark>> sparks = [];
                int run_ring(int frames) {
                    array<snapshot_scope> ring = [];
                    for (int f = 0; f < frames; ++f) {
                        if (ring.size() == 8) { ring[0].discard(); ring.remove(0); }
                        ring.push(snapshot());
                        sparks.push(make_shared<Spark>());
                        if (sparks.size() > 16) { sparks.remove(0); }
                        if (f % 2 == 1) { ring[ring.size() - 1].rollback(); ring.remove(ring.size() - 1); }
                        if (f == 999) { mark(); }
                    }
                    return frames;
                }
            )";
            size_t steady = 0;
            {
                auto eng = make_engine();
                stdlib::register_all(*eng);
                stdlib::register_rollback(*eng);
                eng->execution_budget(0);
                eng->memory_cap(size_t(1) << 30);
                engine* raw = eng.get();
                eng->add_function("mark", [raw, &steady]() { steady = detail::engine_access::execution_limits(*raw).memory_used; });
                eng->execute(program);
                eng->execute("run_ring(1000);");
            }
            check_true(steady > 0);
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execution_budget(0);
            eng->memory_cap(steady + 256 * 1024);
            eng->add_function("mark", []() {});
            eng->execute(program);
            std::string error;
            try { eng->execute("run_ring(40000);"); } catch (const std::exception& e) { error = e.what(); }
            check_eq(std::string(), error);
        });

        test("an outer rollback leaves alone what inner rollbacks un-created, however many of them the host keeps", []() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execution_budget(0);
            int hooks = 0;
            eng->add_function("hooked", [&hooks]() { ++hooks; });
            eng->execute("class K { void on_rollback_destroy() { hooked(); } }");
            std::vector<std::optional<script_value>> held;
            {
                auto outer = eng->snapshot();
                for (int i = 0; i < 1000; ++i) {
                    auto inner = eng->snapshot();
                    held.emplace_back(eng->execute("make_shared<K>();"));
                    inner.rollback();
                    if (i % 3 == 0) { held.pop_back(); }
                }
                check_eq(1000, hooks);
                outer.rollback();
            }
            check_eq(1000, hooks);
            check_eq(size_t(666), held.size());
        });

        test("an object an inner rollback un-created and a later inner rollback revived is un-created again by the outer rollback", []() {
            std::string log;
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_function("note", [&log](const std::string& s) { log += s + ";"; });
            eng->execute(R"(
                class K { ~K() { note("~K"); } void on_rollback_destroy() { note("destroy"); } void on_rollback_create() { note("create"); } }
                shared_ptr<K> gkeep;
                void main() {
                    shared_ptr<K> local;
                    {
                        auto o = snapshot();
                        {
                            auto i2 = snapshot();
                            local = make_shared<K>();
                        }
                        gkeep = local;
                        {
                            auto i3 = snapshot();
                            gkeep = null;
                            local = null;
                        }
                        local = gkeep;
                    }
                    note("after o");
                    local = null;
                    note("dropped");
                }
                main();
            )");
            check_eq(std::string("destroy;create;destroy;after o;dropped;"), log);
        });

        test("a rollback takes a random back to its draw wherever it is kept", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->execute(R"(
                class Dice : random { int sides = 6; Dice() : random(3) {} }
                class Table { random dice; Table() { dice = random(7); } }
                random fate(99);
                Table table;
                Dice d6;
                shared_ptr<Table> shared = make_shared<Table>();
                shared_ptr<random> own = make_shared<random>(12);
                array<random> many = [random(1), random(2)];
                map<string, random> named = {"a": random(3)};
                var loose = random(4);
                array<int> draws() {
                    return [fate.next_int(1, 1000000), table.dice.next_int(1, 1000000), d6.next_int(1, 1000000), shared.dice.next_int(1, 1000000),
                        own.next_int(1, 1000000), many[1].next_int(1, 1000000), named["a"].next_int(1, 1000000), loose.next_int(1, 1000000)];
                }
                array<int> first; array<int> second; array<int> again;
                void play() {
                    auto s = snapshot();
                    first = draws(); second = draws();
                    array<int> kept = first; array<int> later = second;
                    s.rollback();
                    first = kept; second = later;
                    again = draws();
                }
                play();
                string before = fate.state;
                bool same = false;
                void replace() {
                    auto s = snapshot();
                    fate = random(5);
                    fate.seed(8);
                    s.rollback();
                    same = fate.state == before;
                }
                replace();
            )");
            check_eq(int64_t(8), eng->execute("again.size()").as_int());
            check_eq(eng->execute("to_string(first)").as_string(), eng->execute("to_string(again)").as_string());
            check_true(eng->execute("to_string(first)").as_string() != eng->execute("to_string(second)").as_string());
            check_true(eng->execute("same").as_bool());
        });

        test("a rollback takes a random back between the host's executes and through nested snapshots", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            eng->execute("random fate(99);");
            const char* draw = "fate.next_int(1, 1000000)";
            auto outer = eng->snapshot();
            const int64_t first = eng->execute(draw).as_int();
            {
                auto inner = eng->snapshot();
                const int64_t second = eng->execute(draw).as_int();
                eng->execute(draw);
                inner.rollback();
                check_eq(second, eng->execute(draw).as_int());
            }
            outer.rollback();
            check_eq(first, eng->execute(draw).as_int());
        });

        test("a rollback puts the library's other values back", [this]() {
            std::string log;   // before the engine: Noisy's destructor writes to it when the engine ends
            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            stdlib::register_web(*eng);
            stdlib::register_spider(*eng);
            eng->add_function("note", [&log](const std::string& a_text) { log += a_text + ";"; });
            eng->execute(R"(
                class Noisy { string n; Noisy(string s) { n = s; } ~Noisy() { note("~" + n); } }
                pair two = pair(1, "one");
                pair deep = pair([1, 2], make_shared<Noisy>("kept"));
                time::date day = time::utc_date(2026, 12, 26);
                time::stopwatch watch;
                web::url link = web::parse_url("http://a.example/x");
                auto answer = spider::response(200, "body");
                answer.header("X-A", "1");
                binary::writer out;
                out.int32(5);
                binary::reader bytes = binary::reader(out.to_string());
                void change() {
                    auto s = snapshot();
                    two.first = 9; two.second = "nine";
                    deep.first.push(3); deep.second = null;
                    day.year = 1999;
                    watch.start();
                    link.host = "b.example";
                    answer.status = 404; answer.body = "gone"; answer.header("X-A", "2"); answer.set_cookie("c", "1");
                    out.int32(6);
                    bytes.int16();
                    s.rollback();
                }
                change();
                note(to_string(two.first) + two.second);
                note(to_string(deep.first.size()) + deep.second.n);
                note(to_string(day.year));
                note(to_string(watch.is_running()));
                note(link.host);
                note(to_string(answer.status) + answer.body + answer.header("X-A") + to_string(answer.cookies.size()));
                note(to_string(out.size()) + to_string(bytes.pos()));
            )");
            check_eq(std::string("~kept;1one;2kept;2026;false;a.example;200body10;40;"), log);
        });
    }
};

} // namespace jai::foundry::tests

using sandbox_tests = jai::foundry::tests::sandbox_tests;
FOUNDRY_REGISTER(sandbox_tests)
