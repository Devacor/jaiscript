// jaibite save/load: differential round-trip battery. For each script, a freshly
// parsed bite and a load(save(bite)) bite (into a DIFFERENT engine) must produce
// identical results and identical error text, on both backends.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/ast_serializer.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include "jaibite_sweep.hpp"
#include "../../../tools/jaiscript/file_io.hpp"
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <functional>
#include <optional>
#include <sstream>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace jaibite_test_detail {

    class jb_point {
    public:
        double x = 0;
        double y = 0;
        jb_point() = default;
        jb_point(double ax, double ay) : x(ax), y(ay) {}
        double sum() const { return x + y; }
    };

    class jb_tag {
    public:
        std::string label;
        jb_tag() = default;
        explicit jb_tag(const std::string& l) : label(l) {}
        std::string decorated() const { return "[" + label + "]"; }
    };

    inline void register_point(engine& eng) {
        dynamic_binder<jb_point>(eng, "JbPoint")
            .constructor<>()
            .constructor<double, double>()
            .method("sum", &jb_point::sum)
            .property("x", &jb_point::x)
            .property("y", &jb_point::y)
            .build();
    }

    inline void register_tag(engine& eng) {
        dynamic_binder<jb_tag>(eng, "JbTag")
            .constructor<>()
            .constructor<std::string>()
            .method("decorated", &jb_tag::decorated)
            .property("label", &jb_tag::label)
            .build();
    }

    using engine_setup = std::function<void(engine&)>;

    inline std::shared_ptr<engine> fresh_engine(bool use_vm, const engine_setup& setup) {
        auto e = jai::foundry::make_default_engine();
        jai::stdlib::register_all(e);
        if (setup) setup(*e);
        e->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
        return e;
    }

    struct run_output {
        bool threw = false;
        std::string error;
        std::string value;

        bool operator==(const run_output& other) const {
            return threw == other.threw && error == other.error && value == other.value;
        }
    };

    inline run_output run_once(jai::jaibite& bite) {
        run_output out;
        try {
            out.value = bite.execute().to_string();
        } catch (const std::exception& ex) {
            out.threw = true;
            out.error = ex.what();
        }
        return out;
    }

    inline std::string read_text(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::string result((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::erase(result, '\r');
        return result;
    }

    // Every jaiscript sample on the site (docs/site) and every source of the examples, as (name, text)
    inline std::vector<std::pair<std::string, std::string>> corpus_sources() {
        static const std::pair<std::string_view, std::string_view> entities[] = {
            {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#x27;", "'"}, {"&#39;", "'"}, {"&#8203;", ""}, {"&amp;", "&"}};
        std::vector<std::pair<std::string, std::string>> result;
        const std::filesystem::path root(JAISCRIPT_TESTS_SOURCE_ROOT);
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "docs" / "site")) {
            if (entry.path().extension() != ".html") { continue; }
            const std::string page = read_text(entry.path());
            const std::string_view open = "class=\"lang-jai\">";
            for (size_t at = page.find(open); at != std::string::npos; at = page.find(open, at)) {
                at += open.size();
                const std::string_view html(page.data() + at, page.find("</code>", at) - at);
                std::string code;
                bool in_tag = false;
                for (size_t i = 0; i < html.size(); ++i) {
                    if (html[i] == '<') { in_tag = true; continue; }
                    if (in_tag) { in_tag = html[i] != '>'; continue; }
                    auto entity = std::find_if(std::begin(entities), std::end(entities), [&](const auto& e) { return html.substr(i).starts_with(e.first); });
                    if (entity == std::end(entities)) { code += html[i]; continue; }
                    code += entity->second;
                    i += entity->first.size() - 1;
                }
                result.emplace_back(entry.path().filename().string() + " sample " + std::to_string(result.size()), std::move(code));
            }
        }
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "examples")) {
            if (entry.path().extension() == ".jai") { result.emplace_back(entry.path().string(), read_text(entry.path())); }
        }
        return result;
    }

} // namespace jaibite_test_detail

class jaibite_serialization_tests : public suite {
public:
    jaibite_serialization_tests() : suite("Jaibite Serialization") {}

    static std::filesystem::path unit_directory(const std::string& test) {
        const std::filesystem::path directory = test_temp_directory() / ("jaibite_" + test);
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
        std::filesystem::create_directories(directory);
        return directory;
    }
    static std::string write_unit(const std::filesystem::path& directory, const std::string& name, const std::string& text) {
        const std::filesystem::path path = directory / name;
        std::ofstream(path, std::ios::binary) << text;
        return path.string();
    }
    static std::string file_bytes(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    static void write_bytes(const std::filesystem::path& path, const std::string& bytes) {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
    }
    static std::shared_ptr<engine> stdlib_engine() {
        auto e = make_engine();
        stdlib::register_all(*e);
        return e;
    }

    // Bytes of a unit's cache file take a low-bit and a high-bit flip. As damaged, the cache is never the unit: the source is
    // parsed, answers as the source does, and the cache is written again; every byte of the header is tried, and every
    // stride-th of the bytes after it, which the integrity value answers for alike. With its integrity value written again the
    // file reaches the loader's own checks: it is refused and the source parsed, or it loads and runs as the program it now
    // is. Each mutant costs several file writes, so the stride is coarse here: JAIBITE_SWEEP_STRIDE=1 tries every byte, and the
    // bite sweep of the validation suite, which touches no file, is the fine one.
    static void sweep_disk_cache(bool a_resealed) {
        const auto directory = unit_directory(a_resealed ? "resealed_cache" : "corrupt_cache");
        const std::string root = write_unit(directory, "root.jai",
            "class Box<T> { T v; Box() { } Box(T x) { v = x; } T twice() { return v + v; } }\nT same<T>(T x) { return x; }\nauto a = Box<int>(21);\nBox<string> b; b.v = same(\"ab\");\nto_string(a.twice()) + b.twice();\n");
        check_eq(std::string("42abab"), stdlib_engine()->execute_file(root).to_string(), "the first run writes the cache");
        const std::filesystem::path cache = jaibite_cache_beside(root);
        check_true(std::filesystem::exists(cache), "the cache exists");
        const std::string original = file_bytes(cache);
        size_t mutants = 0;
        size_t same = 0;
        size_t other = 0;
        size_t raised = 0;
        size_t rewritten = 0;
        std::string first_wrong;
        const size_t stride = sweep_stride(std::max<size_t>(1, original.size() / (a_resealed ? 150 : 100)));
        const size_t dense = a_resealed ? 0 : detail::k_jaibite_header_size;
        for (size_t at = sweep_start(); at < sweep_end(original.size()); at += at < dense ? 1 : stride) {
            for (const char flip : {char(0x01), char(0x80)}) {
                std::string mutated = original;
                mutated[at] = static_cast<char>(mutated[at] ^ flip);
                if (a_resealed) { detail::jaibite_seal(reinterpret_cast<uint8_t*>(mutated.data()), mutated.size()); }
                write_bytes(cache, mutated);
                const std::string what = "cache byte " + std::to_string(at) + " ^ " + std::to_string(int(static_cast<unsigned char>(flip)));
                sweep_note(what);
                ++mutants;
                auto e = stdlib_engine();
                e->execution_budget(0);   // a clock-free bound: a mutant that loops ends at the same step under any load
                e->execution_step_budget(256);
                e->memory_cap(size_t(256) * 1024 * 1024);
                std::string got;
                try { got = e->execute_file(root).to_string(); } catch (const std::exception& ex) { got = std::string("ERR: ") + ex.what(); ++raised; }
                if (got == "42abab") { ++same; } else if (!got.starts_with("ERR: ")) { ++other; }
                if (got != "42abab") { sweep_note("  answered " + got.substr(0, 200)); }
                if (got != "42abab" && first_wrong.empty()) { first_wrong = what + " -> " + got.substr(0, 300); }
                if (file_bytes(cache) == original) { ++rewritten; }
            }
        }
        sweep_note(std::string(a_resealed ? "resealed" : "damaged") + " cache of " + std::to_string(original.size()) + " bytes: " + std::to_string(mutants) +
                   " mutants, " + std::to_string(same) + " answered as the source, " + std::to_string(other) + " another result, " + std::to_string(raised) +
                   " an error, " + std::to_string(rewritten) + " rewritten as first written");
        check_true(mutants >= 250 || !sweep_whole(), "the sweep's size: " + std::to_string(mutants));
        if (!a_resealed) {
            check_eq(mutants, same, "a damaged cache changes what the unit answers; the first: " + first_wrong);
            check_eq(mutants, rewritten, "a damaged cache is written again from the source");
        }
        write_bytes(cache, original);
        check_eq(std::string("42abab"), stdlib_engine()->execute_file(root).to_string(), "the cache as first written still loads");
    }

    void forge_tests() override {
        using namespace jaibite_test_detail;

        // Fresh bite vs saved->loaded-into-another-engine bite, two executions each
        // (second loaded run exercises the lazily compiled cached vm chunk), both backends.
        auto check_roundtrip = [this](const std::string& src, const engine_setup& setup = {}) {
            for (bool use_vm : { false, true }) {
                auto direct_engine = fresh_engine(use_vm, setup);
                auto direct_bite = direct_engine->jaibite(src);
                run_output direct_first = run_once(direct_bite);
                run_output direct_second = run_once(direct_bite);

                auto save_engine = fresh_engine(use_vm, setup);
                auto bytes = save_engine->jaibite(src).save_bytes();

                auto load_engine = fresh_engine(use_vm, setup);
                auto loaded_bite = load_engine->jaibite_load_bytes(bytes);
                check_true(loaded_bite.valid());
                run_output loaded_first = run_once(loaded_bite);
                run_output loaded_second = run_once(loaded_bite);

                check_eq(direct_first.threw, loaded_first.threw);
                check_eq(direct_first.error, loaded_first.error);
                check_eq(direct_first.value, loaded_first.value);
                check_eq(direct_second.threw, loaded_second.threw);
                check_eq(direct_second.error, loaded_second.error);
                check_eq(direct_second.value, loaded_second.value);
            }
        };

        test("programs_of_every_construct_run_alike_fresh_and_after_save_and_load", [check_roundtrip]() {
            const std::pair<std::string, std::string> programs[] = {
                {"typed_callables", R"(
                class Hero { int hp = 3; }
                function<string(int)> name = x => reflect::type_of(x);
                array<function<int(int)>> steps = [x => x + 1, x => x * 2];
                int apply(function<int(Hero)> key, Hero h) { return key(h); }
                coroutine int gen() { yield 4; }
                coroutine<int> h = gen();
                class Button { function<string(float)> label; Button() : label(v => reflect::type_of(v)) {} }
                Button b;
                name(1) + "|" + to_string(steps[1](steps[0](1))) + "|" + to_string(apply(e => e.hp, Hero())) + "|" + reflect::type_of(h) + "|" + to_string(h.next()) + "|" + b.label(1);
            )"},
                {"returning_nothing", R"(
                var xs = [1, 2]; var ys = [];
                xs.for_each(x => ys.push(x));
                var m = array::map(xs, x => ys.push(x));
                void add(var x) { return ys.push(x); }
                add(3);
                to_json(ys) + "|" + to_json(m);
            )"},
                {"arithmetic_strings", R"(
                int a = 7; int b = 3;
                float f = 2.5 * 4.0 + a;
                var s = "r:" + to_string(a * b + a % b) + "|" + to_string(a / b);
                s + "|" + to_string(f) + "|" + to_string(a > b) + "|" + to_string(-a) + "|" + to_string('Q');
            )"},
                {"functions_defaults_ref_params", R"(
                int bump(int& x, int by = 5) { x += by; return x; }
                class Holder { int v = 1; Holder() {} }
                auto h = Holder();
                int r1 = bump(h.v);
                auto arr = [10, 20, 30];
                int r2 = bump(arr[1], 2);
                int loc = 100;
                int r3 = bump(loc);
                to_string(r1) + "," + to_string(r2) + "," + to_string(arr[1]) + "," + to_string(h.v) + "," + to_string(r3) + "," + to_string(loc);
            )"},
                {"destructuring_keywords", R"(
                var [a, b] = [1, 2];
                a = "var";
                array<var> loose = [3, "x"];
                auto [c, d] = loose;
                c = "auto";
                string locked = "";
                try { auto [e, f] = [1, 2]; e = "no"; } catch (x) { locked = "locked"; }
                string rows = "";
                for (var [p, q, r] : [[1, 2, 3]]) { p = "row"; rows += p; }
                a + "," + c + "," + locked + "," + rows + "," + to_string(b) + d;
            )"},
                {"classes_inheritance_statics", R"(
                class Animal {
                    int legs = 4;
                    static int count = 0;
                    Animal() { count += 1; }
                    Animal(int l) { legs = l; count += 1; }
                    int describe() { return legs; }
                }
                class Bird : Animal {
                    Bird() : super(2) {}
                    int describe() override { return legs * 10; }
                }
                auto a = Animal();
                auto b = Bird();
                to_string(a.describe()) + "|" + to_string(b.describe()) + "|" + to_string(Animal::count);
            )"},
                {"keyword_member_names_and_inherited_statics", R"(
                class Base { static int count = 0; Base() { count += 1; } }
                class C : Base {
                    int array() { return 3; }
                    C() : super() {}
                    int map(int x) { return x * count; }
                    static int string() { return 7; }
                }
                auto c = C();
                auto d = C();
                to_string(c.map(5)) + "|" + to_string(c.array()) + "|" + to_string(C::string()) + "|" + to_string(Base::count);
            )"},
                {"lambdas_captures", R"(
                int base = 10;
                auto add = [=](int x) { return x + base; };
                int counter = 0;
                auto inc = [&]() { counter += 1; return counter; };
                inc(); inc();
                auto make_adder = [](int n) { return [=](int m) { return n + m; }; };
                to_string(add(5)) + "|" + to_string(counter) + "|" + to_string(make_adder(3)(4));
            )"},
                // method coroutines, a field-held handle, yields in expression positions and the completion-value conversion
                {"coroutine_methods_and_expression_yields", R"(
                class Gen {
                    int base = 10;
                    var h = null;
                    coroutine int steps(int n) {
                        for (int i = 0; i < n; ++i) { yield base + i; }
                        return -1;
                    }
                    coroutine function mixed() -> auto {
                        var t = ((yield 1) == null ? 10 : 0) + 1;
                        yield t;
                        return 2.5;
                    }
                }
                var g = Gen();
                g.h = g.steps(3);
                int total = 0;
                for (auto v : g.steps(2)) { total += v; }
                string s = to_string(g.h.next()) + "," + to_string(g.h.next());
                auto m = g.mixed();
                s += "|" + to_string(m.next()) + "," + to_string(m.next()) + "," + to_string(m.next()) + "," + to_string(m.done());
                coroutine int typed() { yield 1; return 2; }
                auto t = typed();
                t.next();
                var last = t.next();
                string e = "";
                try { t.next(); } catch (err) { e = to_string(err); }
                to_string(total) + "|" + s + "|" + reflect::type_of(last) + ":" + to_string(last) + "|" + e;
            )"},
                {"coroutines_range_for", R"(
                coroutine int gen(int n) {
                    for (int i = 0; i < n; ++i) { yield i * i; }
                    return -1;
                }
                coroutine sq() -> auto { yield 4; yield 9; return -1; }
                int total = 0;
                for (auto v : gen(5)) { total += v; }
                for (auto v : sq()) { total += v; }
                auto c = gen(3);
                int manual = 0;
                while (!c.done()) { manual += c.next(); }
                to_string(total) + "|" + to_string(manual);
            )"},
                {"maps_arrays", R"(
                var m = {"a": 1, "b": 2};
                m["c"] = m["a"] + m["b"];
                var arr = [1, 2, 3];
                arr.push(m["c"]);
                var s = "";
                for (auto kv : m) { s += kv.first + "=" + to_string(kv.second) + ";"; }
                for (auto& x : arr) { x *= 2; }
                s + to_string(arr.size()) + "|" + to_string(arr[3]);
            )"},
                {"try_catch_error_text", R"(
                var msg = "";
                try { throw "boom " + to_string(42); } catch (e) { msg = e; }
                var msg2 = "";
                try { var arr = [1]; var x = arr[10]; } catch (e2) { msg2 = e2; }
                msg + "|" + msg2;
            )"},
                // the catch variable's slot and symbol ride the bite: shadowing, callee isolation and yields inside the catch
                {"catch_variable_slot", R"(
                var e = "global";
                int callee() { int e = 5; return e; }
                string f() { string s = ""; try { throw "x"; } catch (e) { e += "!"; s = e + to_string(callee()); } return s + e; }
                string log = "";
                try { throw 2; } catch (e) { log = to_string(e) + "/"; }
                coroutine var g() { try { throw "c"; } catch (e) { yield e; yield e + "2"; return e; } }
                var h = g();
                log + f() + "|" + to_string(h.next()) + "|" + to_string(h.next()) + "|" + to_string(h.next()) + "|" + e;
            )"},
                {"parallel_for_zip", R"(
                class V { float x = 0.0; float y = 0.0; V() {} V(float a) { x = a; y = a * 2; } }
                array<V> vs = []; array<V> os = []; array<float> ss = [];
                for (int i = 0; i < 50; i++) { vs.push(V(i)); os.push(V()); ss.push(0.0); }
                parallel_for (auto& v, auto& o, auto& s : vs, os, ss) { o.x = v.x * v.y; o.y = v.y + 1.0; s = o.x + o.y; }
                to_string(os[7].x) + "|" + to_string(os[7].y) + "|" + to_string(ss[49]) + "|" + to_string(os.size());
            )"},
                {"uncaught_throw_error_text", R"(
                int helper(int n) { if (n > 2) { throw "kaboom at " + to_string(n); } return n; }
                helper(1) + helper(5);
            )"},
                {"kitchen_sink", R"(
                enum Color { Red, Green, Blue = 40, Teal }
                namespace util { int twice(int v) { return v * 2; } }
                auto [dx, dy] = [4, 7];
                int pick = 2;
                var name = "";
                switch (pick) {
                    case 1: name = "one";
                    case 2: name = "two"; fallthrough;
                    case 3: name += "+three";
                    default: name += "!";
                }
                int n = 0;
                while (true) { n++; if (n >= 3) { break; } }
                var t = n == 3 ? "yes" : "no";
                var maybe = null;
                var q = maybe?.anything;
                name + "|" + t + "|" + to_string(dx + dy) + "|" + to_string(util::twice(21)) + "|" + to_string(q == null) + "|" + to_string(Color::Blue) + "|" + to_string(Color::Teal);
            )"},
                {"cast_expressions", R"(
                class S { int x = 1; }
                class T : S { int t = 2; }
                class H { S p = S(); }
                auto h = H();
                h.p = T();
                cast<T&>(h.p).t = 5;
                T tv = cast<T>(h.p);
                tv.t = 9;
                shared_ptr<S> held = new T();
                shared_ptr<T> th = cast<shared_ptr<T>>(held);
                th.t += 1;
                class Counted { int copies = 0; Counted() {} Counted(const Counted& o) { copies = o.copies + 1; } }
                var counted = Counted();
                int before = counted.copies;
                if (dynamic_cast<Counted>(counted)) { before += 100; }
                auto handed = dynamic_cast<Counted>(counted);
                before += handed.copies * 10 + counted.copies;
                class Owner { shared_ptr<Owner> me() { shared_ptr<Owner> s = this; return s; } }
                Owner owner;
                var raised = "";
                try { owner.me(); } catch (e) { raised = e; }
                T tmp = T();
                auto& r = cast<T&>(tmp);
                r.t = 3;
                var f = 2.7;
                var c = "";
                try { var bad = cast<H>(h.p); } catch (e) { c = e; }
                raised + "|" + to_string(before) + "|" + to_string(cast<T&>(h.p).t) + "|" + to_string(tv.t) + "|" + to_string(tmp.t) + "|" + to_string(cast<int>(f)) + "|" + cast<string>(42) + "|" + c;
            )"},
                {"namespace_classes_keep_their_qualified_names", R"(
                namespace spider {
                    class Session { int a = 0; }
                    class SessionStore { int db = 0; SessionStore() {} SessionStore(int d) { db = d; } Session load() { Session s; s.a = db; return s; } }
                }
                spider::SessionStore sessions = spider::SessionStore(3);
                reflect::type_of(sessions) + " " + reflect::type_of(sessions.load()) + " " + to_string(sessions.load().a);
            )"},
            };
            check_each(programs, [&](const auto& program) { check_roundtrip(program.second); });
        });

        test("roundtrip_registered_type", [check_roundtrip]() {
            check_roundtrip(R"(
                auto p = JbPoint(3.0, 4.0);
                p.x = p.x + 10.0;
                auto t = JbTag("hi");
                to_string(p.sum()) + "|" + t.decorated() + "|" + to_string(p.x);
            )", [](engine& e) { register_point(e); register_tag(e); });
        });

        test("a_bite_parsed_under_other_namespace_classes_is_refused_at_load", [this]() {
            // a bare Point inside namespace geo is geo::Point where one exists: the saved parse holds only where the loading
            // engine answers that question alike, and a load anywhere else is refused with the class it read otherwise
            const std::string points = "namespace geo { class Point { int x = 1; } }";
            const std::string probe = "class Point { var x = 2; }\nnamespace geo { int probe() { Point p = Point(); return p.x; } }\ngeo::probe();";
            const auto saved_after_points = [&](bool points_ran) {
                auto eng = make_engine();
                if (points_ran) { eng->execute(points); }
                return eng->jaibite(probe).save_bytes();
            };
            const auto load = [&](const std::vector<uint8_t>& bytes, bool points_ran) {
                auto eng = make_engine();
                if (points_ran) { eng->execute(points); }
                try {
                    return "VALUE " + eng->jaibite_load_bytes(bytes).execute().to_string();
                } catch (const std::exception& e) {
                    return std::string("ERROR ") + e.what();
                }
            };
            for (bool saved : {false, true}) {
                const auto bytes = saved_after_points(saved);
                check_eq(std::string(saved ? "VALUE 1" : "VALUE 2"), load(bytes, saved), "the same namespace classes load the bite");
                const std::string refused = load(bytes, !saved);
                check_true(refused.find("static check failed") != std::string::npos && refused.find("class or enum 'Point'") != std::string::npos, refused);
            }
        });

        // What a program compiles to does not depend on where its parse came from: a bite names its types by spelling, and the map
        // key facts the compiler's rows read (type_info::map_key_cannot_refuse) are derived where every type is interned, so the
        // program loaded from its bite compiles exactly as its source does (an int-keyed map's reads skip the key check, its has and
        // get take the inline rows; an enum-keyed map's keep them)
        // A bite's run leaves the program's pools as a run of its text does: a text that names a file is a gather's root and pools
        // its unit, and a unit the pools hold is pooled again by each later run, so a later unit's check knows the typed global and the
        // function an earlier one declared whether that one ran as text or as a bite (the bite twin's seeds 54 and 175)
        test("a_bite_run_pools_its_unit_as_a_run_of_its_text_does", [this]() {
            const auto directory = unit_directory("bite_pools");
            std::string lib = write_unit(directory, "pooled_lib.jai", "int libv = 1;\n");
            std::replace(lib.begin(), lib.end(), char(92), '/');
            const std::vector<std::string> segments = {
                "import \"" + lib + "\";\n1;\n",
                "int t4 = 5;\nint twice(int a) { return a + a; }\nt4;\n",
                "int v = 88 * t4;\nint s = 0;\nfor (int i = 0; i < 3; ++i) { s = s + twice(i); }\nv + s;\n",
            };
            const auto compiled = [&](bool bites, bool import_as_text) {
                auto e = jaibite_test_detail::fresh_engine(true, {});
                auto author = jaibite_test_detail::fresh_engine(false, {});
                std::string result;
                e->disassembly_sink([&](const std::string&, const std::string& m) { result += m + "\n"; });
                std::vector<jaibite> made, loaded;
                made.reserve(segments.size());
                loaded.reserve(segments.size());
                for (size_t i = 0; i < segments.size(); ++i) {
                    if (!bites || (i == 0 && import_as_text)) {
                        result += e->execute(segments[i]).to_string() + "\n";
                        author->execute(segments[i]);
                        continue;
                    }
                    made.push_back(author->jaibite(segments[i]));
                    loaded.push_back(e->jaibite_load_bytes(made.back().save_bytes()));
                    result += e->execute(loaded.back()).to_string() + "\n";
                    author->execute(made.back());
                }
                e->disassembly_sink({});
                return result;
            };
            const std::string fresh = compiled(false, false);
            check_true(fresh.find("\n446\n") != std::string::npos, "the program's value");
            check_eq(fresh, compiled(true, true), "the importing unit run as text, the later ones as bites");
            check_eq(fresh, compiled(true, false), "every unit a bite");
        });

        // A later text that declares a class with a destructor checks the loaded units for its warnings, and that check leaves their code's
        // const stamps as they are: a function first compiled after it compiles alike whether its unit ran as text or as a bite (register O35)
        test("a_bite_unit_compiles_as_its_text_after_a_later_unit_redeclares_a_class", [this]() {
            const auto directory = unit_directory("bite_o35");
            std::string lib = write_unit(directory, "o35_enum.jai", "enum yrE { ea, eb, ec }\n");
            std::replace(lib.begin(), lib.end(), char(92), '/');
            const std::vector<std::string> segments = {
                "import \"" + lib + "\";\nclass zhN { ~zhN() { } }\nint f() { return cast<int>(yrE.ec); }\nint g() { return yrE.ea | yrE.ec; }\n0;\n",
                "class zhN { ~zhN() { } }\nf() * 10 + g();\n",
            };
            const auto compiled = [&](bool bites) {
                auto e = jaibite_test_detail::fresh_engine(true, {});
                auto author = jaibite_test_detail::fresh_engine(false, {});
                std::string result;
                e->disassembly_sink([&](const std::string&, const std::string& m) { result += m + "\n"; });
                std::vector<jaibite> made, loaded;
                made.reserve(segments.size());
                loaded.reserve(segments.size());
                for (const std::string& segment : segments) {
                    if (!bites) {
                        result += e->execute(segment).to_string() + "\n";
                        author->execute(segment);
                        continue;
                    }
                    made.push_back(author->jaibite(segment));
                    loaded.push_back(e->jaibite_load_bytes(made.back().save_bytes()));
                    result += e->execute(loaded.back()).to_string() + "\n";
                    author->execute(made.back());
                }
                e->disassembly_sink({});
                return result;
            };
            const std::string fresh = compiled(false);
            check_true(fresh.find("\n22\n") != std::string::npos, "the program's value");
            check_eq(fresh, compiled(true), "every unit a bite");
        });

        // A unit run from a bite is a loaded unit as its text is: a reload a later import makes judges it (a strict unit that writes a name
        // its literal import declares refuses the reload from either) and stamps its proofs again, so a write to a global its module now
        // declares const raises from either, and a call into a module that ran again compiles alike (registers O40, O41)
        test("a_bite_unit_is_judged_and_stamped_again_by_a_reload_as_its_text_is", [this]() {
            const auto directory = unit_directory("bite_o40");
            std::string dir = directory.string() + "/";
            std::replace(dir.begin(), dir.end(), char(92), '/');
            const std::vector<std::string> programs = {
                R"jai([[warn_mode]]
string d = "@DIR@";
import_recheck_interval(0);
file::write(d + "m.jai", "int K = 1;\n");
import(d + "m.jai");
int f() { K = 5; return K; }
file::write(d + "m.jai", "const int K = 1;\n// again \n");
string r = "";
try { import(d + "m.jai"); r = "ok"; } catch (e) { r = `${e}`; }
string o = "";
try { o = `${f()}`; } catch (e) { o = `!${e}`; }
`${r}|${o}|${K}`;
)jai",
                R"jai(string d = "@DIR@";
import_recheck_interval(0);
auto _ = file::write(d + "m.jai", "int base() { return 1; }\n");
import(d + "m.jai");
int f() { return base() + 20; }
auto _ = file::write(d + "m.jai", "int base() { return 1; }\n// again \n");
import(d + "m.jai");
auto _ = file::write(d + "n.jai", "int other = 1;\n");
import(d + "n.jai");
f();
)jai",
                R"jai(string d = "@DIR@";
import_recheck_interval(0);
auto _ = file::write(d + "m.jai", "class Q { int w() { return 1; } }\n");
import(d + "m.jai");
class S : Q { int w() override { return super::w() + 20; } }
S s = S();
auto _ = file::write(d + "m.jai", "class Q { int w() { return 1; } }\n// again \n");
import(d + "m.jai");
s.w();
)jai",
                R"jai(import "@DIR@m3.jai";
string d = "@DIR@";
import_recheck_interval(0);
int f() { K = 5; return K; }
auto _ = file::write(d + "m3.jai", "const int K = 1;\n// again \n");
string r = "";
try { import(d + "m3.jai"); r = "ok"; } catch (e) { r = `${e}`; }
string o = "";
try { o = `${f()}`; } catch (e) { o = `!${e}`; }
`${r}|${o}|${K}`;
)jai",
            };
            const std::vector<std::string> values = { "ok|!Cannot assign to 'K': it is read-only|1", "21", "21", "static check failed:" };
            std::string differing;
            // a bite carries no text: a listing names its unit's line and column without the line's excerpt
            const auto without_excerpts = [](const std::string& t) {
                std::string result;
                std::istringstream lines(t);
                for (std::string line; std::getline(lines, line);) { if (!line.starts_with("    ")) { result += line + "\n"; } }
                return result;
            };
            for (size_t i = 0; i < programs.size(); ++i) {
                std::string text = programs[i];
                for (size_t at = text.find("@DIR@"); at != std::string::npos; at = text.find("@DIR@", at)) { text.replace(at, 5, dir); }
                const auto run = [&](bool bite) {
                    write_unit(directory, "m3.jai", "int K = 1;\n");   // the module a literal import reads before the program runs
                    const auto web = [](engine& x) { jai_runner::register_file_io(x); };
                    auto e = jaibite_test_detail::fresh_engine(true, web);
                    std::string result;
                    e->disassembly_sink([&](const std::string&, const std::string& m) { result += m + "\n"; });
                    if (bite) {
                        auto author = jaibite_test_detail::fresh_engine(false, web);
                        auto loaded = e->jaibite_load_bytes(author->jaibite(text).save_bytes());
                        result = e->execute(loaded).to_string() + "\n" + result;
                    } else {
                        result = e->execute(text).to_string() + "\n" + result;
                    }
                    e->disassembly_sink({});
                    return result;
                };
                const std::string fresh = run(false);
                check_eq(values[i], fresh.substr(0, fresh.find('\n')), "program " + std::to_string(i) + "'s value");
                if (without_excerpts(run(true)) != without_excerpts(fresh)) { differing += " " + std::to_string(i); }
            }
            check_eq(std::string(), differing, "the programs whose bite runs or compiles otherwise than their text");
        });

        test("a_program_loaded_from_its_bite_compiles_as_its_source_does", [this]() {
            const std::string src = R"(
                enum Dir { north, south }
                map<int, array<int>> buckets_of(array<int>& xs) {
                    map<int, array<int>> buckets = {};
                    for (int i = 0; i < xs.size(); ++i) {
                        int key = xs[i] % 3;
                        if (buckets.contains(key)) { buckets[key].push(i); } else { buckets[key] = [i]; }
                    }
                    return buckets;
                }
                int weights(map<Dir, int>& w, map<string, int>& names) { return w[Dir::north] + w.get(Dir::south, 0) + names.get("a", 0) + (names.has("b") ? 1 : 0); }
                array<int> xs = [4, 5, 6, 7];
                map<Dir, int> w = {Dir::north: 2, Dir::south: 3};
                map<string, int> names = {"a": 1};
                to_string(buckets_of(xs).size()) + " " + to_string(weights(w, names));
            )";
            auto run = [&](engine& e, std::function<std::string()> go) {
                std::string manifests;
                e.disassembly_sink([&](const std::string&, const std::string& manifest) { manifests += manifest; });
                const std::string value = go();
                e.disassembly_sink({});
                return value + "\n" + manifests;
            };
            auto source_engine = jaibite_test_detail::fresh_engine(true, {});
            const std::string from_source = run(*source_engine, [&] { return source_engine->execute(src).to_string(); });
            const auto bytes = jaibite_test_detail::fresh_engine(true, {})->jaibite(src).save_bytes();
            auto bite_engine = jaibite_test_detail::fresh_engine(true, {});
            auto bite = bite_engine->jaibite_load_bytes(bytes);
            const std::string from_bite = run(*bite_engine, [&] { return bite.execute().to_string(); });
            check_true(from_source.rfind("3 6\n", 0) == 0, from_source.substr(0, 40));
            check_eq(from_source, from_bite, "the bite's compile is the source's");
        });

        // The checker converts a conditional's arm after the parser marked the element reads round it and in it; a bite holds the arm
        // converted, and its reads are marked alike. A class's conversion in an index is no written call: the row before it is the one evaluated first
        test("a_converted_arm_marks_its_element_reads_alike_from_a_bite", [this]() {
            const std::string src = R"(
                class V { int v = 1; float w = 2.0; }
                class N { int k = 3; int to_int() { return k; } }
                array<array<int>> rows = [[1, 2], [3, 4]];
                class W { int to_int() { rows[0] = [70, 80]; return 0; } }
                array<int> a = [1, 2, 3]; array<float> b = [1.5, 2.5, 3.5]; array<V> o = [V(), V(), V()]; array<N> n = [N(), N()];
                array<char> cs = ['a', 'b']; array<string> ss = ["x", "y"]; map<string, int> m = {"k": 7};
                int take(float x) { return cast<int>(x * 2.0); }
                float held(int i, bool c) { var x = c ? a[i] : 1.5; return x; }
                float right(int i, bool c) { return 3.0 * (c ? a[i] : 1.5); }
                float left(int i, bool c) { return b[i] + (c ? i : 1.5); }
                float unequal(int i) { return a[i] / ((false && false) ? a[0] : (-9 <=> 3)); }
                int argument(int i, bool c) { return take(c ? a[i + 1] : b[0]); }
                int fields(int i, bool c) { return take(c ? o[i + 1].v : o[i + 1].w); }
                float field(int i, bool c) { var x = c ? o[i].v : 1.5; return x; }
                float nested(int i, bool c) { var x = c ? (i > 0 ? rows[i][i + 0] : b[i]) : a[0]; return x; }
                int chain(int i, bool c) { int x = rows[i][c ? i : (i > 5)]; return x; }
                string text(int i, bool c) { return (c ? cs[i] : ss[i]) + "!"; }
                float entry(bool c) { var x = c ? m["k"] : 1.5; return x; }
                int object(int i, bool c) { return (c ? n[i] : 4) + 1; }
                int written(int i, W w) { int x = rows[i][int(w)]; return x + int(n[i]) + cast<int>(float(a[i])); }
                `${held(1, true)} ${right(1, true)} ${left(1, true)} ${unequal(1)} ${argument(1, true)} ${fields(1, true)} ${field(1, true)} ` +
                    `${nested(1, true)} ${chain(1, true)} ${text(1, true)} ${entry(true)} ${object(1, true)} ${written(0, W())}`;
            )";
            const auto run = [&](bool bite) {
                auto e = jaibite_test_detail::fresh_engine(true, {});
                std::string manifests;
                e->disassembly_sink([&](const std::string&, const std::string& manifest) { manifests += manifest + "\n"; });
                std::string value;
                if (bite) {
                    auto loaded = e->jaibite_load_bytes(jaibite_test_detail::fresh_engine(true, {})->jaibite(src).save_bytes());
                    value = loaded.execute().to_string();
                } else {
                    value = e->execute(src).to_string();
                }
                e->disassembly_sink({});
                return value + "\n" + manifests;
            };
            const std::string fresh = run(false);
            check_eq(std::string("2.0 6.0 3.5 -2.0 6 2 1.0 4.0 4 b! 7.0 4 5"), fresh.substr(0, fresh.find('\n')));
            check_eq(fresh, run(true), "the bite's compile is the source's");
        });

        // A host runs segment after segment on one engine, each as a bite it executes and then drops: nothing a later segment's
        // compile or run reads of an earlier one outlives that segment's bite (the fuzzer's bite twin crashed the optimized vm here)
        test("an_engines_bites_dropped_after_each_segment_leave_nothing_a_later_one_reads", [this]() {
            const std::string first = R"(int zlf0(int i) {
}
int zlf1(int i) {
	for (int k = 0; k < 2; k++) {
	}
}
for (int zi = 0; zi < 3; zi++) { zt = zt + zlf0(zi) + zlf1(zi); })";
            const std::string second = R"(string zru_path = "C:/some/folder/of/this/long/Temps/jaiscript-tests-33876-21894342906000-0/jaiscript_fuzz/zru3/zruunit.jai";
int zmf0(int i, map<string, int>& pm) {
	try {
		for (auto& [k, v] : own) {
		}
	} catch (e) { acc = acc + 1000; }
}
int zmf1(int i, map<string, int>& pm) {
	try {
		for (const auto [k, v] : zmG) {
		}
	} catch (e) { acc = acc + 1000; }
}
for (int zi = 0; zi < 3; zi++) { zmt = zmt + zmf0(zi, zmG) + zmf1(zi, zmG); })";
            int failures = 0;
            for (int round = 0; round < 64; ++round) {
                auto e = jai::engine::make();
                e->set_backend(backend_type::vm);
                for (const std::string* segment : {&first, &second}) {
                    try {
                        jai::jaibite bite = e->jaibite("[[warn_mode]];" + std::string(1, char(10)) + *segment);
                        e->execute(bite);
                    } catch (const std::exception&) { ++failures; }
                }
            }
            check_eq(128, failures, "every segment raises its undefined name, and nothing else happens");
        });

        // One text, one verdict: a bite made from a text that imports a file sees what the file declares, as execute(text) does (an
        // imported generic class as a field type)
        test("a_text_that_imports_gets_one_verdict_from_jaibite_and_from_execute", [this]() {
            const auto directory = unit_directory("import_verdict");
            std::string path = write_unit(directory, "zglib.jai", "class zgBox<T> { T v; T get() { return v; } }\n");
            std::replace(path.begin(), path.end(), char(92), '/');
            const std::string text = "import \"" + path + "\";\nclass zgHolder { zgBox<int> a; }\nzgHolder h;\nh.a.v = 4;\nh.a.get();\n";
            for (const auto backend : {backend_type::interpreter, backend_type::vm}) {
                auto by_text = jaibite_test_detail::fresh_engine(backend == backend_type::vm, {});
                std::string executed;
                try { executed = by_text->execute(text).to_string(); } catch (const std::exception& ex) { executed = std::string("throw: ") + ex.what(); }
                auto by_bite = jaibite_test_detail::fresh_engine(backend == backend_type::vm, {});
                std::string bitten;
                try { auto bite = by_bite->jaibite(text); bitten = by_bite->execute(bite).to_string(); } catch (const std::exception& ex) { bitten = std::string("throw: ") + ex.what(); }
                check_eq(std::string("4"), executed, "execute(text)");
                check_eq(executed, bitten, "jaibite(text) then execute(bite)");
            }
        });

        // A bite loads over the program its own import lines make, as execute(text) checks its text: an engine that never ran the import
        // loads it and runs it; a generic nothing the bite names declares still fails the load (reload_verdict_tests)
        test("a_bite_whose_imports_declare_its_generics_loads_in_an_engine_that_never_ran_them", [this]() {
            const auto directory = unit_directory("import_load");
            std::string path = write_unit(directory, "zgload.jai", "class zgBox<T> { T v; T get() { return v; } }\nT zgpick<T>(T a, T b) { return b; }\n");
            std::replace(path.begin(), path.end(), char(92), '/');
            const std::string text = "import \"" + path + "\";\nclass zgHolder { zgBox<int> a; }\nzgHolder h;\nh.a.v = 4;\nto_string(h.a.get()) + zgpick<string>(\"x\", \"y\");\n";
            const auto outcome = [](const std::function<std::string()>& run) {
                try { return run(); } catch (const std::exception& ex) { return std::string("throw: ") + ex.what(); }
            };
            const std::string executed = outcome([&] { return stdlib_engine()->execute(text).to_string(); });
            check_eq(std::string("4y"), executed, "execute(text)");
            const std::vector<uint8_t> bytes = stdlib_engine()->jaibite(text).save_bytes();
            auto loader = stdlib_engine();
            check_eq(executed, outcome([&] { return loader->jaibite_load_bytes(bytes).execute().to_string(); }), "made by one engine, loaded by a fresh one");

            auto maker = stdlib_engine();
            maker->execute(text);
            const std::vector<uint8_t> unimported = maker->jaibite("class zgHolder2 { zgBox<int> a; }\nzgHolder2 h;\nh.a.v = 5;\nh.a.get();\n").save_bytes();
            const std::string refused = outcome([&] { return stdlib_engine()->jaibite_load_bytes(unimported).execute().to_string(); });
            check_true(refused.find("unknown type 'zgBox<int>': no generic class 'zgBox' is declared") != std::string::npos, "nothing the bite names declares it: " + refused);
        });

        test("a_bite_carries_the_imports_of_its_generics", [this]() {
            const auto directory = unit_directory("generic_imports");
            std::string path = write_unit(directory, "zgdeep.jai", "int zg_deep = 40;\n");
            std::replace(path.begin(), path.end(), char(92), '/');
            const std::string text = "T zgraised<T>(T v) { import \"" + path + "\"; return v + zg_deep; }\nzgraised<int>(2);\n";
            check_eq(std::string("42"), stdlib_engine()->execute(text).to_string(), "execute(text)");
            const std::vector<uint8_t> bytes = stdlib_engine()->jaibite(text).save_bytes();
            auto loader = stdlib_engine();
            check_eq(std::string("42"), loader->jaibite_load_bytes(bytes).execute().to_string(), "made by one engine, loaded by a fresh one");
        });

        test("roundtrip_extern_and_check_mode_attributes", [this, check_roundtrip]() {
            check_roundtrip(R"([[warn_mode]];
                extern function host_fn;
                extern int host_int;
                extern loose;
                class Game { int v = 3; }
                extern shared_ptr<Game> G;
                inline int shared_count = 2;
                inline int shared_count = 9;
                namespace cfg { inline int depth = 3; }
                namespace cfg { inline int depth = 4; }
                var shared_text = to_string(shared_count) + to_string(cfg::depth);
                function use_all() -> int { return host_int + G.v; }
                var caught = "";
                try { use_all(); } catch (e) { caught = e; }
                var c2 = "";
                try { host_fn(1); } catch (e) { c2 = e; }
                int y = 4;
                { [[strict_mode]] int z = y + 1; y = z; }
                if (y > 0) [[warn_mode]] y = y + 1;
                [[strict_mode]] y = y * 2;
                function bump() { [[warn_mode]] y = y + 1; }
                bump();
                namespace cfg { extern int limit; int lim() { return limit; } }
                var c3 = "";
                try { cfg::lim(); } catch (e) { c3 = e; }
                caught + "|" + c2 + "|" + c3 + "|" + to_string(y) + "|" + shared_text + `|${y}`;
            )");
            // the format version sits right after the 4-byte magic
            using namespace jaibite_test_detail;
            auto bytes = fresh_engine(false, {})->jaibite("[[warn_mode]];\nextern int q;\nvar v = 1;").save_bytes();
            check_eq((int)detail::k_jaibite_version, (int)bytes[4], "jaibite format version");
            {   // import(...) round-trips: literal paths, a group, computed arguments and jai::force
                const auto dir = jai::foundry::test_temp_directory();
                { std::ofstream(dir / "jb_imp_a.jai") << "int JB_A = 3;\n"; }
                { std::ofstream(dir / "jb_imp_b.jai") << "int JB_B = 4;\n"; }
                const std::string src = "array<string> MODS = [\"jb_imp_b.jai\"];\n"
                                        "bool one = import(\"jb_imp_a.jai\");\nbool again = import(\"jb_imp_a.jai\", \"jb_imp_b.jai\", jai::force);\nbool more = import(MODS);\n"
                                        "to_string(one) + \"|\" + to_string(again) + \"|\" + to_string(more) + \"|\" + to_string(JB_A + JB_B);";
                for (bool use_vm : {false, true}) {
                    const auto setup = [&](engine& e) { e.add_include_path(dir.string()); e.import_recheck_interval(0); };
                    auto saved = fresh_engine(use_vm, setup)->jaibite(src).save_bytes();
                    auto load_engine = fresh_engine(use_vm, setup);
                    auto loaded = load_engine->jaibite_load_bytes(saved);
                    check_true(loaded.valid());
                    check_eq(std::string("true|true|false|7"), run_once(loaded).value, "a loaded bite's imports run as parsed");
                }
                std::filesystem::remove(dir / "jb_imp_a.jai");
                std::filesystem::remove(dir / "jb_imp_b.jai");
            }
            // a loaded bite carries the attributes: a warn region's errors stay warnings on the
            // loading engine's own check, and the runtime raises
            for (const char* src : {"[[warn_mode]];\nint x = \"s\";\nx",
                                    "int a = 1;\n[[warn_mode]] int x = \"s\";\nx",
                                    "int a = 1;\n{ [[warn_mode]] a = 2; int x = \"s\"; }\na"}) {
                auto save_engine = fresh_engine(false, {});
                auto saved = save_engine->jaibite(src).save_bytes();
                auto load_engine = fresh_engine(false, {});
                auto loaded = load_engine->jaibite_load_bytes(saved);
                check_true(loaded.valid());
                check_false(load_engine->last_check_diagnostics().has_errors());
                run_output out = run_once(loaded);
                check_true(out.threw);
                check_true(out.error.find("Cannot initialize") == 0, "got: " + out.error);
            }
            // a strict region inside a warn region survives the trip too: bytes no checker saw (parsed and
            // serialized directly) gate the loader on the strict region alone
            auto unstamped_bytes = [](engine& a_engine, const std::string& a_source) {
                const auto templates = detail::engine_access::get_registered_template_types(a_engine);
                lexer lex(a_source, detail::engine_access::get_symbolizer(a_engine));
                auto tokens = lex.tokenize();
                parser syntax(tokens, detail::engine_access::get_symbolizer(a_engine), &a_engine, templates);
                auto declarations = syntax.parse();
                check_true(bool(declarations), "fixture must parse: " + a_source);
                return detail::serialize_jaibite(declarations.value(), *detail::engine_access::get_symbolizer(a_engine), a_engine.registration_fingerprint());
            };
            auto saver = fresh_engine(false, {});
            auto loader = fresh_engine(false, {});
            auto strict_bytes = unstamped_bytes(*saver, "[[warn_mode]];\nint a = 1;\n[[strict_mode]] int x = \"s\";\nx");
            check_throws<static_check_error>([&]() { loader->jaibite_load_bytes(strict_bytes); });
            auto warn_bytes = unstamped_bytes(*saver, "[[warn_mode]];\nint a = 1;\nint x = \"s\";\nx");
            check_true(loader->jaibite_load_bytes(warn_bytes).valid());
            auto plain_bytes = unstamped_bytes(*saver, "int a = 1;\nint x = \"s\";\nx");
            check_throws<static_check_error>([&]() { loader->jaibite_load_bytes(plain_bytes); });
        });

        // Symbol IDs are per-engine and order-dependent: pre-warming the loader's interner
        // and registering classes in a different order guarantees IDs differ, proving the
        // string-table relocation actually rewrites them.
        test("a_bite_runs_only_in_the_engine_that_made_it", [this]() {
            const std::string text = "jaibite: a bite runs in the engine that made it; carry it to another engine with save_bytes() and jaibite_load_bytes()";
            auto author = make_engine();
            jai::stdlib::register_all(author);
            jai::jaibite bite = author->jaibite("class J { int n = 4; int twice() { return n * 2; } } J j; j.n = 5; to_string(j.n) + \":\" + to_string(j.twice());");
            auto other = make_engine();
            jai::stdlib::register_all(other);
            std::string refused = "no error";
            try { other->execute(bite); } catch (const std::exception& ex) { refused = ex.what(); }
            check_eq(text, refused, "execute");
            refused = "no error";
            try { other->start(bite); } catch (const std::exception& ex) { refused = ex.what(); }
            check_eq(text, refused, "a suspendable run");
            check_eq(std::string("5:10"), author->execute(bite).to_string(), "its own engine runs it");
            auto loaded = other->jaibite_load_bytes(bite.save_bytes());
            check_eq(std::string("5:10"), loaded.execute().to_string(), "carried by its bytes: a class, an instance, a method call, a field");
        });

        test("cross_engine_symbol_relocation", [this]() {
            using namespace jaibite_test_detail;
            const std::string src = R"(
                auto p = JbPoint(1.0, 2.0);
                auto t = JbTag("x");
                int stray_name_one = 5;
                to_string(p.sum()) + t.decorated() + to_string(stray_name_one);
            )";
            for (bool use_vm : { false, true }) {
                auto engine_a = fresh_engine(use_vm, [](engine& e) { register_point(e); register_tag(e); });
                std::string expected = engine_a->execute(src).to_string();
                auto bytes = engine_a->jaibite(src).save_bytes();

                auto engine_b = fresh_engine(use_vm, [](engine& e) {
                    register_tag(e);   // reversed registration order vs engine_a
                    register_point(e);
                });
                engine_b->execute("var warm_a = 1; var warm_b = 2; int shift_the_interner = 3;");
                auto loaded = engine_b->jaibite_load_bytes(bytes);
                auto result = loaded.execute();
                check_eq(expected, result.to_string());
            }
        });

        // A bite saved after it ran loads and behaves exactly like a fresh parse, on both backends
        test("save_after_execute_matches_fresh", [this]() {
            using namespace jaibite_test_detail;
            const std::string src = R"(
                int seed = 3;
                auto scaled = [=](int v) { return v * seed; };
                coroutine int trickle(int n) {
                    for (int i = 0; i < n; ++i) { yield i + seed; }
                }
                int total = 0;
                for (auto v : trickle(3)) { total += v; }
                to_string(scaled(7)) + "|" + to_string(total);
            )";
            for (bool save_vm : { false, true }) {
                auto save_engine = fresh_engine(save_vm, {});
                auto bite = save_engine->jaibite(src);
                run_output pre_save_run = run_once(bite);
                check_false(pre_save_run.threw);
                auto bytes = bite.save_bytes();
                // Loading is not a rewriting pass. Use the same registration surface
                // so the saved header's host fingerprint is also expected to match.
                auto unchanged = save_engine->jaibite_load_bytes(bytes);
                check_true(bytes == unchanged.save_bytes(), "post-execution closure bytes stay identical");

                for (bool load_vm : { false, true }) {
                    auto fresh = fresh_engine(load_vm, {});
                    auto fresh_bite = fresh->jaibite(src);
                    run_output expected = run_once(fresh_bite);

                    auto load_engine = fresh_engine(load_vm, {});
                    auto loaded = load_engine->jaibite_load_bytes(bytes);
                    run_output actual = run_once(loaded);
                    check_eq(expected.threw, actual.threw);
                    check_eq(expected.error, actual.error);
                    check_eq(expected.value, actual.value);
                }
            }
        });

        // The corpus: every site sample and example source parses into bytes that load back to the same bytes, and every
        // one a plain engine accepts runs from its loaded bite as from its fresh one (output, result and error) on both
        // backends, so no token, type or node a real program uses is missing from the format. On the VM a Debug build also checks
        // that each root it compiles is a fixed point of the normal form (vm_compiler::normal_root)
        test("corpus_round_trip", [this]() {
            using namespace jaibite_test_detail;
            size_t structural = 0;
            size_t behavioral = 0;
            auto author = fresh_engine(false, {});
            auto reader = fresh_engine(false, {});
            const auto quiet = [](engine& e) {   // a step budget cuts the long samples short at the same step on every run
                e.set_output_stream(std::make_shared<std::ostringstream>());
                e.execution_budget(0);
                e.execution_step_budget(8);
            };
            const auto captured = [](engine& e, jai::jaibite& bite) {
                auto stream = std::make_shared<std::ostringstream>();
                e.set_output_stream(stream);
                run_output out = run_once(bite);
                out.value = stream->str() + "|" + out.value;
                return out;
            };
            for (const auto& [name, source] : corpus_sources()) {
                lexer lex(source, detail::engine_access::get_symbolizer(*author));
                auto tokens = lex.tokenize();
                parser syntax(tokens, detail::engine_access::get_symbolizer(*author), author.get(), detail::engine_access::get_registered_template_types(*author));
                auto declarations = syntax.parse();
                if (!declarations) { continue; }
                const auto bytes = detail::serialize_jaibite(declarations.value(), *detail::engine_access::get_symbolizer(*author), 0);
                std::vector<uint8_t> again;
                try {
                    uint64_t fingerprint = 0;
                    again = detail::serialize_jaibite(detail::deserialize_jaibite(bytes.data(), bytes.size(), reader.get(), fingerprint), *detail::engine_access::get_symbolizer(*reader), 0);
                } catch (const std::exception& ex) {
                    check_true(false, name + ": " + ex.what());
                    continue;
                }
                check_true(bytes == again, name + ": the loaded program writes the bytes it was read from");
                ++structural;
                // a run that reads the clock, sleeps or draws randomness differs from itself
                const bool repeatable = !name.ends_with(".jai") && source.find("sleep(") == std::string::npos && source.find("time::") == std::string::npos &&
                                        source.find("random") == std::string::npos;
                for (bool use_vm : { false, true }) {
                    if (!repeatable) { break; }
                    auto fresh = fresh_engine(use_vm, quiet);
                    std::optional<jai::jaibite> direct;
                    try { direct.emplace(fresh->jaibite(source)); } catch (const std::exception&) { break; }
                    const auto saved = direct->save_bytes();
                    const run_output expected = captured(*fresh, *direct);
                    auto loader = fresh_engine(use_vm, quiet);
                    std::optional<jai::jaibite> loaded;
                    try { loaded.emplace(loader->jaibite_load_bytes(saved)); } catch (const std::exception& ex) {
                        check_true(false, name + ": " + ex.what());
                        break;
                    }
                    const run_output actual = captured(*loader, *loaded);
                    check_eq(expected.error, actual.error, name);
                    check_eq(expected.value, actual.value, name);
                    behavioral += use_vm ? 1 : 0;
                }
            }
            check_true(structural > 400, "the corpus parsed: " + std::to_string(structural));
            check_true(behavioral > 200, "the corpus ran: " + std::to_string(behavioral));
        });

        test("class_and_lambda_bytes_stable_before_and_after_execute", [this]() {
            using namespace jaibite_test_detail;
            const char* src = R"(
                class StableClass {
                    int value = 7;
                    StableClass() {}
                    int get() { return value; }
                }
                auto c = StableClass();
                auto read = [=](int by) { return c.get() + by; };
                read(5);
            )";
            for (bool use_vm : { false, true }) {
                auto owner = fresh_engine(use_vm, {});
                auto bite = owner->jaibite(src);
                const auto before = bite.save_bytes();
                auto before_loaded = owner->jaibite_load_bytes(before);
                check_true(before == before_loaded.save_bytes(), "class/lambda bytes before execution");
                check_eq(int64_t(12), bite.execute().as_int());
                const auto after = bite.save_bytes();
                auto after_loaded = owner->jaibite_load_bytes(after);
                check_true(after == after_loaded.save_bytes(), "class/lambda bytes after execution");
            }
        });

        test("nested_lambda_chain_captures_survive_roundtrip", [this]() {
            using namespace jaibite_test_detail;
            const char* src = R"(
                var stored = null;
                function stash(var cb) -> void { stored = cb; }
                function with_probe(var cb) -> void { cb(7); }
                var run = [=](int outer) -> void {
                    with_probe([outer](var probe) -> void {
                        stash([outer, probe]() -> int { return probe * 10 + outer; });
                    });
                };
                function f(int k) -> int { var g = [=]() -> int { var h = [=]() -> int { return k; }; return h(); }; return g(); }
                run(3);
                stored() * 100 + f(9)
            )";
            auto author = fresh_engine(false, {});
            auto bytes = author->jaibite(src).save_bytes();
            for (bool load_vm : { false, true }) {
                auto host = fresh_engine(load_vm, {});
                auto loaded = host->jaibite_load_bytes(bytes);
                check_eq(int64_t(7309), loaded.execute().as_int());
            }
        });

        test("a_constructor_s_initializer_list_saves_and_clones_whether_it_ran_or_not", [this]() {
            using namespace jaibite_test_detail;
            const std::string declares = R"jai(
class Coin { int v = 3; } class Row { Coin coin; array<int> xs = [1, 2]; } int bump(int& x) { x += 1; return x; }
class C { int n = 0; C(Coin& c) { c.v += 1; n = c.v; } }
class D : C { Row r; int a; int b; D(Row& r, int k) : C(r.coin), a(bump(r.xs[k])), b(((int n) => n + r.coin.v + k)(10)) {} D(Row& r) : this(r, 1) {} }
string made() { Row r; D d(r); D e(r, 0); return `${d.n} ${d.a} ${d.b} ${e.n} ${e.a} ${e.b} ${r.coin.v} ${r.xs}`; }
)jai";
            const std::string expected = "4 3 15 5 2 15 5 [2, 3]";
            for (bool use_vm : { false, true }) {
                auto author = fresh_engine(use_vm, {});
                auto bite = author->jaibite(declares + "made();");
                auto prototype = fresh_engine(use_vm, {});
                prototype->execute(declares);
                for (int runs = 0; runs < 2; ++runs) {
                    const std::string where = std::string(use_vm ? "vm" : "interpreter") + ", run " + std::to_string(runs) + " times";
                    const auto bytes = bite.save_bytes();
                    for (bool load_vm : { false, true }) { check_eq(expected, fresh_engine(load_vm, {})->jaibite_load_bytes(bytes).execute().as_string(), where + ", loaded"); }
                    check_eq(expected, prototype->clone([](engine& target) { jai::stdlib::register_all(target); })->execute("made()").as_string(), where + ", cloned");
                    check_eq(expected, bite.execute().as_string(), where);
                    check_eq(expected, prototype->execute("made()").as_string(), where);
                }
            }
        });

        test("file_save_load_roundtrip", [this]() {
            using namespace jaibite_test_detail;
            auto path = (jai::foundry::test_temp_directory() / "jaibite_roundtrip_test.jbite").string();
            auto engine_a = fresh_engine(false, {});
            engine_a->jaibite("int x = 6; x * 7;").save(path);
            auto engine_b = fresh_engine(true, {});
            auto loaded = engine_b->jaibite_load(path);
            check_eq(int64_t(42), loaded.execute().as_int());
            std::filesystem::remove(path);
        });

        test("load_missing_file_throws", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            check_throws([&]() { e->jaibite_load("definitely_not_a_real_file.jbite"); });
        });

        test("load_rejects_bad_magic", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            auto bytes = e->jaibite("1 + 1;").save_bytes();
            bytes[0] = 'X';
            bool threw = false;
            try { e->jaibite_load_bytes(bytes); }
            catch (const std::exception& ex) {
                threw = true;
                check_true(std::string(ex.what()).find("magic") != std::string::npos);
            }
            check_true(threw);
        });

        test("load_rejects_version_mismatch", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            auto bytes = e->jaibite("1 + 1;").save_bytes();
            bytes[4] ^= 0xFF;   // format version lives right after the magic
            bool threw = false;
            try { e->jaibite_load_bytes(bytes); }
            catch (const std::exception& ex) {
                threw = true;
                check_true(std::string(ex.what()).find("version") != std::string::npos);
            }
            check_true(threw);
            // a bite of an earlier version is named as one whatever its header held then: the version is read before the rest
            std::vector<uint8_t> earlier(38, uint8_t(0));
            std::copy(detail::k_jaibite_magic, detail::k_jaibite_magic + 4, earlier.begin());
            earlier[4] = static_cast<uint8_t>(detail::k_jaibite_version - 1);
            std::string text;
            try { e->jaibite_load_bytes(earlier); } catch (const jai::runtime_error& ex) { text = ex.what(); }
            check_eq("jaibite: unsupported format version " + std::to_string(detail::k_jaibite_version - 1) + " (expected " +
                     std::to_string(detail::k_jaibite_version) + ")", text);
        });

        // Every strict prefix must fail with a clean error — never UB, crash, or success.
        test("load_rejects_truncation_everywhere", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            auto bytes = e->jaibite(R"(
                class C { int v = 1; C() {} int get() { return v; } }
                auto c = C();
                var m = {"k": [1, 2, 3]};
                c.get() + m["k"][2];
            )").save_bytes();
            // as cut, and with the integrity value written again so the cut reaches the reader
            for (size_t len = 0; len < bytes.size(); len += (len < 64 ? 1 : 7)) {
                std::vector<uint8_t> cut(bytes.begin(), bytes.begin() + len);
                check_throws([&]() { e->jaibite_load_bytes(cut); });
                detail::jaibite_seal(cut.data(), cut.size());
                check_throws([&]() { e->jaibite_load_bytes(cut); });
            }
        });

        // The value in a bite's header answers for every byte after it: one changed byte anywhere is refused before any of
        // the bite is read, on a host of either byte order (the value is defined over bytes)
        test("load_rejects_a_bite_whose_bytes_changed", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            const auto bytes = e->jaibite("string s = \"ab\"; s + s;").save_bytes();
            check_eq(std::string("abab"), e->jaibite_load_bytes(bytes).execute().to_string());
            const auto refusal = [&](const std::vector<uint8_t>& changed) {
                std::string text;
                try { e->jaibite_load_bytes(changed); } catch (const jai::runtime_error& ex) { text = ex.what(); }
                return text;
            };
            for (size_t at = detail::k_jaibite_integrity_at; at < bytes.size(); ++at) {
                for (int bit = 0; bit < 8; ++bit) {
                    auto changed = bytes;
                    changed[at] = static_cast<uint8_t>(changed[at] ^ (1u << bit));
                    check_eq(std::string("jaibite: corrupt data"), refusal(changed), "byte " + std::to_string(at) + " bit " + std::to_string(bit));
                }
            }
            auto longer = bytes;
            longer.push_back(0);
            check_eq(std::string("jaibite: corrupt data"), refusal(longer));
            auto shorter = bytes;
            shorter.pop_back();
            check_eq(std::string("jaibite: corrupt data"), refusal(shorter));
            // the values a host of either byte order computes, worked out apart from this code
            const uint8_t text[] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k'};
            check_eq(uint64_t(0x49f7774e9590d70bull), detail::jaibite_integrity_of(text, 0));
            check_eq(uint64_t(0xc2cf8ad362669225ull), detail::jaibite_integrity_of(text, 8));
            check_eq(uint64_t(0x63e0b0e82a8bf437ull), detail::jaibite_integrity_of(text, sizeof(text)));
        });

        test("load_rejects_trailing_bytes", [this]() {
            using namespace jaibite_test_detail;
            auto e = fresh_engine(false, {});
            auto bytes = e->jaibite("1 + 1;").save_bytes();
            bytes.push_back(0);
            detail::jaibite_seal(bytes.data(), bytes.size());
            std::string text;
            try { e->jaibite_load_bytes(bytes); } catch (const jai::runtime_error& ex) { text = ex.what(); }
            check_eq(std::string("jaibite: trailing bytes after declarations"), text);
        });

        // A count or a slot the file's own syntax does not account for is refused at load: a frame's local count, a parallel
        // body's capture of its enclosing frame, a check mode attribute, a break or continue with nothing to leave
        test("load_rejects_claims_the_syntax_does_not_name", [this]() {
            using namespace jaibite_test_detail;
            const std::string source = "string pad = \"" + std::string(2000, 'p') + "\";\n"
                "int f(int a) {\n    array<int> xs = [1, 2, 3];\n    int k = a;\n    parallel_for (auto& x : xs) { x += k; }\n    return xs[0];\n}\nf(1);";
            auto author = fresh_engine(false, {});
            const auto parse = [&]() {
                lexer lex(source, detail::engine_access::get_symbolizer(*author));
                auto tokens = lex.tokenize();
                parser syntax(tokens, detail::engine_access::get_symbolizer(*author), author.get(), detail::engine_access::get_registered_template_types(*author));
                auto declarations = syntax.parse();
                check_true(bool(declarations), "fixture must parse");
                return declarations.value();
            };
            const auto function_of = [](const std::vector<declaration_ptr>& declarations) {
                return std::static_pointer_cast<function_decl>(declarations[1]);
            };
            const auto parallel_of = [&](const std::vector<declaration_ptr>& declarations) {
                for (const auto& d : function_of(declarations)->body->declarations) {
                    if (d->get_type() == node_type::statement_decl && static_cast<statement_decl*>(d.get())->statement->get_type() == node_type::parallel_for_stmt) {
                        return static_cast<parallel_for_stmt*>(static_cast<statement_decl*>(d.get())->statement.get());
                    }
                }
                return static_cast<parallel_for_stmt*>(nullptr);
            };
            const auto load = [&](const std::vector<declaration_ptr>& declarations) {
                const auto bytes = detail::serialize_jaibite(declarations, *detail::engine_access::get_symbolizer(*author), author->registration_fingerprint());
                fresh_engine(false, {})->jaibite_load_bytes(bytes);
            };
            const auto refused = [&](const std::vector<declaration_ptr>& declarations, const std::string& text) {
                std::string what;
                try { load(declarations); } catch (const jai::runtime_error& ex) { what = ex.what(); }
                check_eq(text, what);
            };
            load(parse());
            auto inflated = parse();
            function_of(inflated)->local_count = 1000;
            refused(inflated, "jaibite: invalid program: local count exceeds encoded storage");
            auto captured = parse();
            check_false(parallel_of(captured)->frame_captures.empty(), "the body captures k");
            parallel_of(captured)->frame_captures[0].second = 500;
            refused(captured, "jaibite: invalid program: local slot out of range");
            auto moded = parse();
            parallel_of(moded)->check_mode_attr = 9;
            refused(moded, "jaibite: corrupt check mode attribute");
            auto stray_break = parse();
            stray_break.push_back(std::make_shared<statement_decl>(stray_break.back()->location, std::make_shared<break_stmt>(stray_break.back()->location)));
            refused(stray_break, "jaibite: invalid program: 'break' outside a loop or switch");
            auto stray_continue = parse();
            const auto at = function_of(stray_continue)->location;
            auto in_switch = std::make_shared<switch_stmt>(at, std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, script_int(1))));
            in_switch->default_case = std::make_shared<default_stmt>(at);
            in_switch->default_case->body.push_back(std::make_shared<continue_stmt>(at));
            function_of(stray_continue)->body->declarations.insert(function_of(stray_continue)->body->declarations.begin(), std::make_shared<statement_decl>(at, in_switch));
            refused(stray_continue, "jaibite: invalid program: 'continue' outside a loop");
            auto parallel_break = parse();
            static_cast<block_stmt*>(parallel_of(parallel_break)->body.get())->declarations.push_back(std::make_shared<statement_decl>(at, std::make_shared<break_stmt>(at)));
            refused(parallel_break, "jaibite: invalid program: 'break' outside a loop or switch");
        });

        // "The source on disk always wins": a cache whose bytes changed under an unchanged source is not the unit
        test("a_disk_cache_whose_text_changed_on_disk_is_not_run_for_the_source", [this]() {
            const auto directory = unit_directory("edited_cache");
            const std::string root = write_unit(directory, "root.jai",
                "class Box<T> { T v; T twice() { return v + v; } }\nT same<T>(T x) { return x; }\nBox<string> b; b.v = same(\"ab\");\nb.twice();\n");
            check_eq(std::string("abab"), stdlib_engine()->execute_file(root).to_string(), "the first run writes the cache");
            const std::filesystem::path cache = jaibite_cache_beside(root);
            check_true(std::filesystem::exists(cache), "the cache exists");
            std::string bytes = file_bytes(cache);
            const size_t at = bytes.find("ab");
            check_true(at != std::string::npos, "the cache holds the literal");
            bytes[at] = 'x';
            bytes[at + 1] = 'y';
            write_bytes(cache, bytes);
            check_eq(std::string("abab"), stdlib_engine()->execute_file(root).to_string(), "a cache that no longer matches its source");
        });

        // A cache an earlier format version wrote (a splice's spec once called format_value by name) is parsed again, never run
        test("a_disk_cache_of_an_earlier_version_is_parsed_again_with_this_versions_splices", [this]() {
            const auto directory = unit_directory("earlier_version_cache");
            const std::string shadow = "string format_value(var v, string s) { return \"X\"; }\nint a = 7;\n";
            const std::string root = write_unit(directory, "root.jai", shadow + "`[${a:>4}]`;\n");
            check_eq(std::string("[   7]"), stdlib_engine()->execute_file(root).to_string(), "the first run writes the cache");
            const std::filesystem::path cache = jaibite_cache_beside(root);
            const std::string written = file_bytes(cache);
            // the earlier desugaring of the same source, stamped as its cache
            std::vector<uint8_t> earlier = stdlib_engine()->jaibite(shadow + "(\"[\" + format_value((a), \">4\") + \"]\");\n").save_bytes();
            std::copy(written.begin() + detail::k_jaibite_source_at, written.begin() + detail::k_jaibite_header_size, earlier.begin() + detail::k_jaibite_source_at);
            detail::jaibite_seal(earlier.data(), earlier.size());
            write_bytes(cache, std::string(earlier.begin(), earlier.end()));
            check_eq(std::string("[X]"), stdlib_engine()->execute_file(root).to_string(), "a current-version cache runs as written");
            earlier[4] = static_cast<uint8_t>(detail::k_jaibite_version - 1);
            write_bytes(cache, std::string(earlier.begin(), earlier.end()));
            check_eq(std::string("[   7]"), stdlib_engine()->execute_file(root).to_string(), "an earlier version's cache");
            const std::string rewritten = file_bytes(cache);
            check_true(rewritten.size() > 4 && static_cast<uint8_t>(rewritten[4]) == detail::k_jaibite_version, "the cache is written again at this version");
        });

        // "A corrupt or truncated cache: the source is parsed and the cache rewritten, silently"
        test("a_corrupted_disk_cache_of_a_generic_unit_is_parsed_again", [this]() { sweep_disk_cache(false); });

        test("a_disk_cache_damaged_under_a_recomputed_integrity_value_never_crashes", [this]() { sweep_disk_cache(true); });

        // Registration fingerprint: advisory warning only — a mismatched engine still loads.
        test("registration_fingerprint_warning", [this]() {
            using namespace jaibite_test_detail;
            auto engine_a = fresh_engine(false, [](engine& e) { register_point(e); });
            auto bytes = engine_a->jaibite("1 + 2;").save_bytes();

            auto matching = fresh_engine(false, [](engine& e) { register_point(e); });
            auto loaded_match = matching->jaibite_load_bytes(bytes);
            check_false(loaded_match.registration_mismatch());

            auto missing = fresh_engine(false, {});
            auto loaded_mismatch = missing->jaibite_load_bytes(bytes);
            check_true(loaded_mismatch.registration_mismatch());
            check_eq(int64_t(3), loaded_mismatch.execute().as_int());
        });

        // Fixed by inclusion: zero-arg and variadic host
        // functions register as plain globals (never enter overloadedFunctions) and were
        // invisible to registration_fingerprint(), so a .jaibite saved against them loaded
        // with registration_mismatch()==false and died at execute. They now fold into
        // the fingerprint with an arity-class marker.
        test("registration_fingerprint_sees_zero_arg_and_variadic", [this]() {
            using namespace jaibite_test_detail;
            auto a = fresh_engine(false, {});
            auto b = fresh_engine(false, {});
            check_eq(a->registration_fingerprint(), b->registration_fingerprint());

            a->add_function("zero_arg_probe", []() -> jai::script_int { return 1; });
            check_true(a->registration_fingerprint() != b->registration_fingerprint());

            b->add_function("zero_arg_probe", []() -> jai::script_int { return 1; });
            check_eq(a->registration_fingerprint(), b->registration_fingerprint());

            a->add_variadic_function("variadic_probe",
                [](const std::vector<jai::script_value>& args) -> jai::script_value {
                    return jai::script_value((jai::script_int)args.size(), nullptr);
                });
            check_true(a->registration_fingerprint() != b->registration_fingerprint());

            // The failure scenario: save with the zero-arg fn, load into an engine
            // without it -> the advisory flag fires. A mismatched bite is re-checked at
            // load against THIS engine's surface: in a [[warn_mode]] unit the missing
            // function is a warning and the load proceeds; otherwise the load throws
            // before anything runs.
            auto warn_bytes = a->jaibite("[[warn_mode]]; zero_arg_probe();").save_bytes();
            auto bare = fresh_engine(false, {});
            auto loaded = bare->jaibite_load_bytes(warn_bytes);
            check_true(loaded.registration_mismatch());
            check_false(loaded.check_diagnostics().has_errors());
            bool warned = false;
            for (const auto& d : loaded.check_diagnostics().diagnostics) {
                warned = warned || d.message.find("use of undeclared identifier 'zero_arg_probe'") != std::string::npos;
            }
            check_true(warned, "the re-check against this engine's surface reports the missing function");
            auto bytes = a->jaibite("zero_arg_probe();").save_bytes();
            auto strict_bare = fresh_engine(false, {});
            std::string text;
            try { strict_bare->jaibite_load_bytes(bytes); }
            catch (const static_check_error& ex) { text = ex.what(); }
            check_true(text.find("use of undeclared identifier 'zero_arg_probe'") != std::string::npos,
                "strict load re-checks against this engine's surface (got: " + text + ")");
        });
    }
};

} // namespace jai::foundry::tests

using jaibite_serialization_tests = jai::foundry::tests::jaibite_serialization_tests;
FOUNDRY_REGISTER(jaibite_serialization_tests)
