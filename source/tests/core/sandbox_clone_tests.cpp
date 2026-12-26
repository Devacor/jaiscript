#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/stdlib/web_text.hpp>
#include <jaiscript/stdlib/spider.hpp>
#include <jaiscript/stdlib/mail.hpp>
#include <jaiscript/stdlib/image.hpp>
#include <jaiscript/core/dynamic_binder.hpp>

#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace clone_test_detail {
    struct worker_handle {
        std::string tag;
        int calls = 0;
        worker_handle() = default;
        explicit worker_handle(std::string t) : tag(std::move(t)) {}
        std::string ping() { ++calls; return tag + ":" + std::to_string(calls); }
    };

    struct non_copyable_handle {
        int id = 0;
        non_copyable_handle() = default;
        explicit non_copyable_handle(int i) : id(i) {}
        non_copyable_handle(const non_copyable_handle&) = delete;
        non_copyable_handle& operator=(const non_copyable_handle&) = delete;
    };

    struct callback_box {
        std::function<int(int)> fn;
        int call(int x) { return fn ? fn(x) : -1; }
        void set(std::function<int(int)> f) { fn = std::move(f); }
    };
}

class engine_clone_tests : public suite {
public:
    engine_clone_tests() : suite("EngineClone") {}

    void forge_tests() override {
        test("engine clone independence after prototype destruction aggregate init destructors inline arrays and threads", [this]() {
            using clone_test_detail::worker_handle;
            auto register_host = [](engine& e) {
                stdlib::register_all(e);
                dynamic_binder<worker_handle>(e, "WorkerHandle")
                    .constructor<std::string>()
                    .method("ping", &worker_handle::ping)
                    .engine_clone_function([](const worker_handle& orig, engine&) {
                        return std::make_shared<worker_handle>(orig.tag + "_cloned");
                    })
                    .build();
                e.add_function("host_double", [](int x) { return x * 2; });
            };

            std::shared_ptr<engine> clone_a;
            std::shared_ptr<engine> clone_b;
            {
                auto proto = make_engine();
                proto->on_clone(register_host);
                register_host(*proto);
                proto->execute(R"(
                    enum Color { Red = 1, Green = 2, Blue = 3 }
                    namespace mathx {
                        int bias = 10;
                        int add_bias(int v) { return v + bias; }
                    }
                    class Item {
                        static int count = 0;
                        int id = 0;
                        string name = "";
                        Item(int i, string n) { id = i; name = n; Item::count = Item::count + 1; }
                        string describe() { return name + "#" + to_string(id); }
                    }
                    class SpecialItem : Item {
                        int bonus = 5;
                        SpecialItem(int i, string n, int b) : Item(i, n) { bonus = b; }
                        int score() { return id + bonus + host_double(mathx::add_bias(2)); }
                    }
                    namespace mv {
                        class NavTab {
                            string label;
                            string href;
                            bool active = false;
                        }
                    }
                    int dtor_hits = 0;
                    class Guard {
                        int tag = 0;
                        Guard(int t) { tag = t; }
                        ~Guard() { dtor_hits = dtor_hits + tag; }
                    }
                    class InlinePt {
                        int x = 0;
                        int y = 0;
                    }
                    array<InlinePt> inline_pts = [InlinePt{1, 10}, InlinePt{2, 20}, InlinePt{3, 30}, InlinePt{4, 40}];
                    array<int> shared_seed = [1, 2, 3];
                    auto base_fn = [](int k) { return [k](int x) { return x + k; }; };
                    var plus7 = base_fn(7);
                    var handle = WorkerHandle("db");
                    Item proto_item = Item(1, "seed");
                )");

                clone_a = proto->clone();
                clone_b = proto->clone();
            }

            // Both clones work completely after prototype destruction
            check_eq(clone_a->execute("SpecialItem(3, \"a\", 4).score()").as_int(), 31);
            check_eq(clone_b->execute("plus7(5)").as_int(), 12);
            check_eq(clone_a->execute("handle.ping()").as_string(), "db_cloned:1");
            check_eq(clone_b->execute("handle.ping()").as_string(), "db_cloned:1");

            // Aggregate initialization on namespaced class + destructor firing on clone
            check_eq(clone_a->execute(R"(
                auto tab = mv::NavTab("Feed", "/feed", true);
                tab.label + ":" + tab.href + ":" + (tab.active ? "1" : "0")
            )").as_string(), "Feed:/feed:1");
            check_eq(clone_a->execute("{ Guard g(7); } dtor_hits").as_int(), 7);
            check_eq(clone_b->execute("dtor_hits").as_int(), 0);

            // Multi-element inline array<ScriptClass> preserves distinct element values (no transient view aliasing!)
            check_eq(clone_a->execute("inline_pts[0].x + inline_pts[1].x * 10 + inline_pts[2].y * 100 + inline_pts[3].y * 10000").as_int(), 403021);
            check_eq(clone_b->execute("inline_pts[3].x").as_int(), 4);

            // Mutations in clone_a never leak to clone_b
            clone_a->execute("shared_seed.push(99); mathx::bias = 500; Item::count = 999;");
            check_eq(clone_a->execute("shared_seed.size()").as_int(), 4);
            check_eq(clone_b->execute("shared_seed.size()").as_int(), 3);
            check_eq(clone_b->execute("mathx::bias").as_int(), 10);
            check_eq(clone_b->execute("Item::count").as_int(), 1);

            // Multi-threaded concurrent execution of 4 cloned workers each using snapshot() per request
            constexpr int k_workers = 4;
            std::vector<std::shared_ptr<engine>> workers;
            for (int w = 0; w < k_workers; ++w) { workers.push_back(clone_b->clone()); }
            std::vector<std::string> errors(k_workers);
            std::vector<int64_t> results(k_workers, 0);
            std::vector<std::thread> threads;
            for (int w = 0; w < k_workers; ++w) {
                threads.emplace_back([&, w]() {
                    try {
                        auto& eng = *workers[w];
                        int64_t sum = 0;
                        for (int iter = 0; iter < 40; ++iter) {
                            auto sb = eng.snapshot();
                            eng.execute("shared_seed.push(" + std::to_string(iter) + "); mathx::bias = " + std::to_string(w + 1) + ";");
                            sum += eng.execute("SpecialItem(" + std::to_string(iter) + ", \"w\", 1).score() + plus7(shared_seed.size())").as_int();
                        }
                        results[w] = sum;
                        if (eng.execute("shared_seed.size()").as_int() != 3) {
                            errors[w] = "sandbox leaked shared_seed";
                        }
                    } catch (const std::exception& e) {
                        errors[w] = e.what();
                    }
                });
            }
            for (auto& t : threads) { t.join(); }
            for (int w = 0; w < k_workers; ++w) {
                check_eq(errors[w], std::string());
                check_true(results[w] > 0);
            }
        });

        test("engine clone preserves cycles shared references and refuses live coroutines and non-copyable host objects", [this]() {
            // Cycles & shared references
            {
                auto proto = make_engine();
                proto->execute(R"(
                    class Node {
                        int id = 0;
                        shared_ptr<Node> next = null;
                        Node(int i) { id = i; }
                    }
                    shared_ptr<Node> a = new Node(1);
                    shared_ptr<Node> b = new Node(2);
                    a.next = b;
                    b.next = a;
                )");
                auto cloned = proto->clone();
                check_eq(cloned->execute("a.next.next == a").as_bool(), true);
                check_eq(cloned->execute("a.next.id").as_int(), 2);
                cloned->execute("a.id = 99;");
                check_eq(proto->execute("a.id").as_int(), 1);
            }

            // Refuses live coroutine handle
            {
                auto proto = make_engine();
                proto->execute(R"(
                    coroutine int gen() { yield 1; return 2; }
                    var c = gen();
                    int first = c.next();
                )");
                check_throws([&]() { (void)proto->clone(); });
            }

            // Refuses non-copyable host object with no engine_clone_function
            {
                using clone_test_detail::non_copyable_handle;
                auto bind_nc = [](engine& e) {
                    dynamic_binder<non_copyable_handle>(e, "NoCopy")
                        .constructor<int>()
                        .build();
                };
                auto proto = make_engine();
                proto->on_clone(bind_nc);
                bind_nc(*proto);
                proto->execute("var nc = NoCopy(5);");
                check_throws([&]() { (void)proto->clone(); });
            }

            // Item 10: refuses copyable host object without engine_clone_function (prevents cross-engine callback aliasing)
            {
                using clone_test_detail::callback_box;
                auto bind_cb = [](engine& e) {
                    stdlib::register_all(e);
                    dynamic_binder<callback_box>(e, "CbBox")
                        .constructor<>()
                        .method("call", &callback_box::call)
                        .method("set", &callback_box::set)
                        .build();
                };
                auto proto = make_engine();
                proto->on_clone(bind_cb);
                bind_cb(*proto);
                auto box = std::make_shared<callback_box>();
                proto->add_global("box", box);
                proto->execute("int base = 100; box.set([](int x) { return base + x; });");
                std::string msg;
                try {
                    (void)proto->clone();
                } catch (const std::exception& e) {
                    msg = e.what();
                }
                check_true(msg.find("CbBox") != std::string::npos);
                check_true(msg.find("engine_clone_function") != std::string::npos);
            }

            // Item 4: deep 60,000-node linked list clones iteratively with zero C++ stack overflow
            {
                auto proto = make_engine();
                stdlib::register_all(*proto);
                proto->on_clone([](engine& e) { stdlib::register_all(e); });
                proto->execute(R"(
                    class Link { int v = 0; shared_ptr<Link> next; }
                    shared_ptr<Link> head;
                    void build(int n) {
                        for (int i = 0; i < n; ++i) {
                            auto x = make_shared<Link>();
                            x->v = i;
                            x->next = head;
                            head = x;
                        }
                    }
                    build(60000);
                )");
                auto cloned = proto->clone();
                check_eq(cloned->execute("head->v").as_int(), 59999);
                check_eq(cloned->execute("head->next->v").as_int(), 59998);
            }

            // Static locals: both already-initialized and lazy static locals clone independently
            {
                auto proto = make_engine();
                stdlib::register_all(*proto);
                proto->on_clone([](engine& e) { stdlib::register_all(e); });
                proto->execute(R"(
                    class Counter { int n = 0; Counter(int x) { n = x; } }
                    int next_warm() {
                        static int x = 10;
                        static Counter c = Counter(100);
                        x += 1;
                        c.n += 5;
                        return x * 1000 + c.n;
                    }
                    int next_cold() {
                        static int y = 3;
                        y += 2;
                        return y;
                    }
                )");
                check_eq(proto->execute("next_warm()").as_int(), 11105);

                auto c1 = proto->clone();
                auto c2 = proto->clone();
                proto.reset();

                check_eq(c1->execute("next_warm()").as_int(), 12110);
                check_eq(c1->execute("next_warm()").as_int(), 13115);
                check_eq(c1->execute("next_cold()").as_int(), 5);
                check_eq(c1->execute("next_cold()").as_int(), 7);

                // c2 stays completely independent of c1
                check_eq(c2->execute("next_warm()").as_int(), 12110);
                check_eq(c2->execute("next_cold()").as_int(), 5);
            }
        });

        test("clone preserves destructors weak_ptr stdlib host classes host functions limits and instance order", [this]() {
            // C1: cloned instances run their script destructors
            {
                auto proto = make_engine();
                stdlib::register_all(*proto);
                proto->on_clone([](engine& e) { stdlib::register_all(e); });
                proto->execute(R"(
                    int dh = 0;
                    class G { int t = 0; G(int x) { t = x; } ~G() { dh += t; } }
                    shared_ptr<G> keep = make_shared<G>(5);
                    array<G> list = [G(7)];
                    G val = G(20);
                    dh = 0;
                )");
                auto c = proto->clone();
                check_eq(12, c->execute("keep = null; list.clear(); dh").as_int());
                check_eq(13, c->execute("val = G(1); dh").as_int());
                check_eq(1, c->execute("reflect::instances(\"G\").size()").as_int());
                check_eq(3, proto->execute("reflect::instances(\"G\").size()").as_int());
                check_eq(12, proto->execute("keep = null; list.clear(); dh").as_int());
            }

            // C2: weak_ptr survives clone when target is in cloned graph, stays expired otherwise
            {
                auto proto = make_engine();
                stdlib::register_all(*proto);
                proto->on_clone([](engine& e) { stdlib::register_all(e); });
                proto->execute(R"(
                    class N { int v = 3; }
                    weak_ptr<N> w_before;
                    shared_ptr<N> s = make_shared<N>();
                    weak_ptr<N> w = s;
                    var wv = w;
                    w_before = s;
                    map<string, weak_ptr<N>> wm = {"k": s};
                    array<weak_ptr<N>> wa = [s];
                    weak_ptr<N> w_host_only;
                    shared_ptr<N> make_host_only() { auto x = make_shared<N>(); x->v = 99; w_host_only = x; return x; }
                )");
                held_value host_only = proto->execute("make_host_only()");
                check_false(proto->execute("w_host_only.expired()").as_bool());
                auto c = proto->clone();
                check_false(c->execute("w.expired()").as_bool());
                check_eq(3, c->execute("w.lock()->v").as_int());
                check_false(c->execute("w_before.expired()").as_bool());
                check_eq(3, c->execute("w_before.lock()->v").as_int());
                check_false(c->execute("wv == null").as_bool());
                check_eq(3, c->execute("wv.lock()->v").as_int());
                check_eq(3, c->execute("wm[\"k\"].lock()->v").as_int());
                check_eq(3, c->execute("wa[0].lock()->v").as_int());
                // Host-only target is NOT in cloned graph -> expired in clone!
                check_true(c->execute("w_host_only.expired()").as_bool());
                // Mutating s in clone is seen through w in clone (independent of prototype)
                c->execute("s->v = 42;");
                check_eq(42, c->execute("w.lock()->v").as_int());
                check_eq(3, proto->execute("s->v").as_int());
            }

            // C3 + C7: stdlib host classes (random, pair, date, stopwatch, url, html, image, smtp, spider::response) + engine::set_clone_function
            {
                auto reg = [](engine& e) {
                    stdlib::register_all(e);
                    stdlib::register_web(e);
                    stdlib::register_spider(e);
                    stdlib::register_mail(e, nullptr);
                    stdlib::register_image(e);
                    dynamic_binder<clone_test_detail::worker_handle>(e, "PostReg")
                        .constructor<std::string>()
                        .method("ping", &clone_test_detail::worker_handle::ping)
                        .build();
                    e.set_clone_function<clone_test_detail::worker_handle>("PostReg",
                        [](const clone_test_detail::worker_handle& orig, engine&) {
                            return std::make_shared<clone_test_detail::worker_handle>(orig.tag + "!");
                        });
                };
                auto proto = make_engine();
                reg(*proto);
                proto->on_clone(reg);
                proto->execute(R"(
                    class Box { int x = 7; }
                    random rng = random(42);
                    time::date d = time::date();
                    time::stopwatch sw = time::stopwatch();
                    web::url u = web::parse_url("https://example.com:8080/a/b?k=1");
                    auto p = pair(Box(), "hi");
                    auto resp = spider::response();
                    resp.status = 201;
                    resp.body = "hello";
                    resp.header("X-Test", "ok");
                    auto smtp = mail::smtp({"host": "localhost", "port": 2525});
                    auto pr = PostReg("via_engine");
                )");
                auto c = proto->clone();
                const int64_t r1 = proto->execute("rng.next_int(0, 100000)").as_int();
                const int64_t r2 = c->execute("rng.next_int(0, 100000)").as_int();
                check_eq(r1, r2);
                check_eq(proto->execute("d.unix_ms()").as_int(), c->execute("d.unix_ms()").as_int());
                check_eq("example.com", c->execute("u.host").as_string());
                check_eq(7, c->execute("p.first.x").as_int());
                check_eq("hi", c->execute("p.second").as_string());
                c->execute("p.first.x = 99;");
                check_eq(7, proto->execute("p.first.x").as_int());
                check_eq(201, c->execute("resp.status").as_int());
                check_eq("hello", c->execute("resp.body").as_string());
                check_eq("ok", c->execute("resp.header(\"X-Test\")").as_string());
                check_eq("via_engine!:1", c->execute("pr.ping()").as_string());
            }

            // C4 + C5 + C6: host function values, all execution limits, and reflect::instances order
            {
                auto proto = make_engine();
                stdlib::register_all(*proto);
                proto->on_clone([](engine& e) { stdlib::register_all(e); });
                proto->memory_cap(size_t(16) << 20);
                proto->binary_scan_limit(4096);
                proto->template_output_limit(8192);
                proto->untrusted_template_output_limit(2048);
                proto->untrusted_template_step_limit(50000);
                proto->execute(R"(
                    class E { int id = 0; E(int i) { id = i; } }
                    array<shared_ptr<E>> all_e = [];
                    for (int i = 1; i <= 5; ++i) { all_e.push(make_shared<E>(i)); }
                    shared_ptr<E> last = all_e[4];
                    var tostr = to_string;
                    string order() { string s = ""; for (var x : reflect::instances("E")) { s += to_string(x.id); } return s; }
                )");
                auto c = proto->clone();
                check_eq("12345", c->execute("order()").as_string());
                check_eq("7", c->execute("tostr(7)").as_string());
                check_true(c->execute("last == all_e[4]").as_bool());
                check_eq(size_t(16) << 20, c->memory_cap());
                check_eq(size_t(4096), c->binary_scan_limit());
                check_eq(size_t(8192), c->template_output_limit());
                check_eq(size_t(2048), c->untrusted_template_output_limit());
                check_eq(size_t(50000), c->untrusted_template_step_limit());
            }
        });

        test("a clone's functions read the bindings the prototype's did", [this]() {
            auto proto = make_engine();
            proto->execute("int G = 1; const int C = 5; string s = \"one\"; int first() { G += 10; return G + C; } auto lam = []() { return s; };");
            proto->execute("int G = 100; const int C = 50; string s = \"two\"; int second() { G += 1; return G + C; }");
            auto clone = proto->clone();
            check_eq((int64_t)16, clone->execute("first()").as_int());
            check_eq((int64_t)151, clone->execute("second()").as_int());
            check_eq((int64_t)26, clone->execute("first()").as_int());
            check_eq((int64_t)101, clone->execute("G").as_int());
            check_eq(std::string("one two"), clone->execute("lam() + \" \" + s").as_string());
            clone->execute("int G = 1000; int third() { return G; }");   // a run of the clone's own is later than all the prototype made
            check_eq((int64_t)36, clone->execute("first()").as_int());
            check_eq((int64_t)152, clone->execute("second()").as_int());
            check_eq((int64_t)1000, clone->execute("third()").as_int());
            check_eq((int64_t)16, proto->execute("first()").as_int());
            check_eq((int64_t)151, proto->execute("second()").as_int());
            auto again = clone->clone();
            check_eq((int64_t)46, again->execute("first()").as_int());
            check_eq((int64_t)1000, again->execute("G").as_int());
        });

        test("a clone keeps the program's coroutine functions", [this]() {
            auto proto = make_engine();
            proto->execute("int G = 1; coroutine int count(int n) { yield n; yield G; } var held = count; namespace shop { int x = 7; coroutine int items() { yield x; } }");
            auto clone = proto->clone();
            clone->execute("G = 3;");
            check_eq(std::string("5 3"), clone->execute("auto h = count(5); `${h.next()} ${h.next()}`").as_string());
            check_eq((int64_t)8, clone->execute("held(8).next()").as_int());
            check_eq((int64_t)7, clone->execute("shop::items().next()").as_int());
            check_eq(std::string("5 1"), proto->execute("auto h = count(5); `${h.next()} ${h.next()}`").as_string());
        });

        test("a clone's coroutine declared in a method keeps the clone of its object", [this]() {
            auto proto = make_engine();
            proto->execute("class K { int v = 1; static int s = 4; var mk() { int f() { return v + 1; } coroutine int g() { yield v; yield f(); } return g; } static var smk() { coroutine int g() { yield s; } return g; } } K k; var held = k.mk(); var statics = K::smk();");
            auto clone = proto->clone();
            clone->execute("k.v = 3; K::s = 5;");
            check_eq(std::string("3 4 5"), clone->execute("auto h = held(); `${h.next()} ${h.next()} ${statics().next()}`").as_string());
            check_eq(std::string("1 2 4"), proto->execute("auto h = held(); `${h.next()} ${h.next()} ${statics().next()}`").as_string());
        });

        test("a clone's function declared in a body keeps the functions declared beside it", [this]() {
            auto proto = make_engine();
            proto->execute("class K { int v = 1; static int s = 4; var g = null; var h = null; void over() { int f() { return v; } int q(int n) { return f() + n; } int q(bool b) { return f(); } h = q; } void mk() { int f() { return v; } void in() { int q() { return f() * 10 + v; } g = q; } in(); } "
                           "static var smk() { int f() { return s; } int q() { return f() * 10 + s; } return q; } } K k; k.mk(); k.over(); var statics = K::smk();"
                           "var kept = []; { int f() { return 2; } int q(int n) { return n == 0 ? f() : q(n - 1); } kept.push(q); int r(int a, int b = 3) { int c = a * b; auto add = [c](int d) { int e = c + d; return e; }; return add(f()); } kept.push(r); }");
            auto clone = proto->clone();
            auto second = clone->clone();
            const std::string read = "`${k.g()} ${statics()} ${kept[0](3)} ${kept[1](4)} ${kept[1](4, 5)} ${k.h(1)} ${k.h(true)}`";
            clone->execute("k.v = 3; K::s = 5;");
            check_eq(std::string("33 55 2 14 22 4 3"), clone->execute(read).as_string());
            check_eq(std::string("11 44 2 14 22 2 1"), second->execute(read).as_string());
            check_eq(std::string("11 44 2 14 22 2 1"), proto->execute(read).as_string());
            check_eq(std::string("77 33"), clone->execute("K other = k; other.v = 7; `${other.g()} ${k.g()}`").as_string());   // a copy made in the clone
        });

        test("a clone of a clone keeps the object of a lambda", [this]() {
            auto proto = make_engine();
            proto->execute("class K { int v = 1; var g = null; void mk() { g = [this]() { return v; }; } } K k; k.mk();");
            auto second = proto->clone()->clone();
            check_eq((int64_t)3, second->execute("k.v = 3; k.g()").as_int());
        });

        test("a clone function that returns no object makes clone() refuse, naming the class", [this]() {
            using clone_test_detail::worker_handle;
            const auto register_host = [](engine& e) {
                stdlib::register_all(e);
                dynamic_binder<worker_handle>(e, "WorkerHandle")
                    .constructor<std::string>()
                    .method("ping", &worker_handle::ping)
                    .engine_clone_function([](const worker_handle&, engine&) -> std::shared_ptr<worker_handle> { return nullptr; })
                    .build();
            };
            auto proto = make_engine();
            register_host(*proto);
            proto->on_clone(register_host);
            proto->execute("WorkerHandle w = WorkerHandle(\"a\");");
            std::string error;
            try { (void)proto->clone(); } catch (const std::exception& e) { error = e.what(); }
            check_eq(std::string("engine::clone(): the engine_clone_function of host class 'WorkerHandle' returned no object"), error);
            check_eq(std::string("a:1"), proto->execute("w.ping()").as_string());
        });
    }
};

} // namespace jai::foundry::tests

using engine_clone_tests = jai::foundry::tests::engine_clone_tests;
FOUNDRY_REGISTER(engine_clone_tests)
