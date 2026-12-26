#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

namespace array_method_hosts {
    struct gauge {
        int64_t v = 3;
        int64_t value() const { return v; }
        void set_value(int64_t a_v) { v = a_v; }
    };
}

namespace jai::foundry::tests {

class array_methods_tests : public suite {
public:
    array_methods_tests() : suite("Array Methods") {}

    void forge_tests() override {
        test("returning_the_accumulator_itself_reuses_only_an_unshared_value", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            check_eq(std::string("0 15 1"), e->execute(R"jai(
                int copies = 0;
                class Score {
                    int total;
                    Score() {}
                    Score(const Score& s) { total = s.total; ++copies; }
                }
                Score& collect(Score& out, int n) { out.total += n; return out; }
                Score before;
                array<int> scores = [1,2,3,4,5];
                auto after = scores.reduce(collect, before);
                format("{} {} {}", before.total, after.total, copies);
            )jai").as_string());
            check_eq(int64_t{6}, e->execute(R"jai(
                function read;
                class Point { int n; }
                Point& remember(Point& out, int n) {
                    out.n += n;
                    read = [&out]() { return out.n; };
                    return out;
                }
                array<int> points = [2, 3];
                auto result = points.reduce(remember, Point(1));
                result.n = 9;
                read();
            )jai").as_int());
        });

        test("a_reduce_result_by_reference_becomes_the_accumulators_own_value", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            check_eq(std::string("9 12"), e->execute(R"jai(
                class Player { int score; }
                Player& better(Player& a, Player& b) {
                    if (a.score > b.score) return a;
                    return b;
                }
                array<Player> team = [Player(1), Player(9), Player(4)];
                auto winner = team.reduce(better);
                winner.score = 12;
                format("{} {}", team[1].score, winner.score);
            )jai").as_string());
            check_eq(std::string("[[1], [2], [3]] [3, 4]"), e->execute(R"jai(
                array<int>& last(array<int>& previous, array<int>& current) {
                    previous.push(9);
                    return current;
                }
                array<array<int>> rows = [[1], [2], [3]];
                auto tail = rows.reduce(last);
                tail.push(4);
                format("{} {}", rows, tail);
            )jai").as_string());
            check_eq(int64_t{12}, e->execute(R"jai(
                shared_ptr<Player>& use_right(shared_ptr<Player>& a, shared_ptr<Player>& b) { return b; }
                array<shared_ptr<Player>> handles = [new Player(1), new Player(2)];
                auto selected = handles.reduce(use_right);
                selected.score = 12;
                handles[1].score;
            )jai").as_int());
        });

        test("predicates_and_comparators_read_a_bool_returned_by_reference", [this]() {
            auto e = make_engine();
            stdlib::register_all(*e);
            check_eq(std::string("1 1 3"), e->execute(R"jai(
                class Task { int id; bool done; }
                bool& completed(Task& t) { return t.done; }
                array<Task> jobs = [Task(1,false), Task(2,true), Task(3,false)];
                int n = jobs.remove_if(completed);
                format("{} {} {}", n, jobs[0].id, jobs[1].id);
            )jai").as_string());
            check_eq(std::string("[0, 2]"), e->execute(R"jai(
                array<bool> flags = [false, true, false];
                bool& selected(int i) { return flags[i]; }
                array<int> rows = [0, 1, 2];
                rows.remove_if(selected);
                to_string(rows);
            )jai").as_string());
            check_eq(std::string("7 1 12"), e->execute(R"jai(
                map<string, bool> chosen = {"a":false, "b":true};
                bool& accepted(string key, int count) { return chosen[key]; }
                map<string, int> counts = {"a":12, "b":7};
                auto kept = map::filter(counts, accepted);
                int dropped = counts.remove_if(accepted);
                format("{} {} {}", kept["b"], dropped, counts["a"]);
            )jai").as_string());
            check_eq(std::string("[1, 2, 3, 4]"), e->execute(R"jai(
                bool answer;
                bool& earlier(int a, int b) { answer = a < b; return answer; }
                array<int> nums = [4, 2, 3, 1];
                nums.sort(earlier);
                to_string(nums);
            )jai").as_string());
        });

        // one append at a time takes room ahead, whether its elements convert or not
        test("an_append_does_not_move_the_whole_array_each_time", [this]() {
            for (const char* more : {"[v, v]", "two"}) {
                auto e = make_engine();
                e->execute("array<float> held;");
                size_t moved = 0, room = 0;
                for (int i = 0; i < 1000; ++i) {
                    e->execute(std::string("{ float v = 0.5; array<float> two = [1.0, 2.0]; held.append(") + more + "); }");
                    auto held = e->execute("held");
                    const size_t now = held.deref().unchecked_get_array_storage()->capacity();
                    if (now != room) { ++moved; room = now; }
                }
                check_eq((int64_t)2000, e->execute("held.size()").as_int());
                check(moved < 40, std::string(more) + " moved the array " + std::to_string(moved) + " times");
            }
        });

        test("index_of_first_last_and_length_read_an_array", [this]() {
            check_results<int>({
                {"var arr = [1, 2, 3, 4, 5]; arr.index_of(3);", 2},
                {"var arr = [1, 2, 3]; arr.index_of(10);", -1},
                {"var arr = [10, 20, 30]; arr.first();", 10},
                {"var arr = [10, 20, 30]; arr.last();", 30},
                {"var arr = [1, 2, 3, 4, 5]; arr.length();", 5},
            });
        });

        test("has_and_contains_test_membership", [this]() {
            check_results<bool>({
                {"var arr = [1, 2, 3]; arr.has(2);", true},
                {"var arr = [1, 2, 3]; arr.has(10);", false},
                {"var arr = [1, 2, 3]; arr.contains(2);", true},
            });
        });

        test("slice_positive", [this]() {
            auto eng = make_engine();
            auto result = eng->execute("var arr = [1, 2, 3, 4, 5]; array::slice(arr, 1, 3);");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 2);
            check_eq(arr[0].as<int>(), 2);
            check_eq(arr[1].as<int>(), 3);
        });

        test("slice_negative", [this]() {
            auto eng = make_engine();
            auto result = eng->execute("var arr = [1, 2, 3, 4, 5]; array::slice(arr, -3, -1);");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 2);
            check_eq(arr[0].as<int>(), 3);
            check_eq(arr[1].as<int>(), 4);
        });

        test("filter", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [1, 2, 3, 4, 5, 6];
                array::filter(arr, [](auto x) -> auto { return x % 2 == 0; });
            )");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 3);
            check_eq(arr[0].as<int>(), 2);
            check_eq(arr[1].as<int>(), 4);
            check_eq(arr[2].as<int>(), 6);
        });

        test("sort", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [5, 2, 8, 1, 9];
                arr.sort();
                arr;
            )");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 5);
            check_eq(arr[0].as<int>(), 1);
            check_eq(arr[1].as<int>(), 2);
            check_eq(arr[2].as<int>(), 5);
            check_eq(arr[3].as<int>(), 8);
            check_eq(arr[4].as<int>(), 9);
        });

        test("sort_with_custom_comparator", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [1, 2, 3, 4, 5];
                arr.sort([](auto a, auto b) -> auto { return a > b; });
                arr;
            )");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 5);
            check_eq(arr[0].as<int>(), 5);
            check_eq(arr[1].as<int>(), 4);
            check_eq(arr[2].as<int>(), 3);
            check_eq(arr[3].as<int>(), 2);
            check_eq(arr[4].as<int>(), 1);
        });

        test("reverse", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [1, 2, 3, 4, 5];
                arr.reverse();
                arr;
            )");
            const auto& arr = result.as_array();
            check_eq(arr.size(), 5);
            check_eq(arr[0].as<int>(), 5);
            check_eq(arr[1].as<int>(), 4);
            check_eq(arr[2].as<int>(), 3);
            check_eq(arr[3].as<int>(), 2);
            check_eq(arr[4].as<int>(), 1);
        });

        test("remove_by_index", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [1, 2, 3, 4, 5];
                var removed = arr.remove(2);
                removed;
            )");
            check_eq(result.as<bool>(), true);

            result = eng->execute("arr.length();");
            check_eq(result.as<int>(), 4);
        });

        test("remove_if", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var arr = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
                arr.remove_if([](auto x) -> auto { return x % 2 == 0; });
            )");
            check_eq(result.as<int>(), 5);

            result = eng->execute("arr.length();");
            check_eq(result.as<int>(), 5);
        });

        test("remove_if_drops_first_to_last_once_the_array_holds_its_survivors", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            check_eq(std::string("0@2,2@2,4@2,h3|10@2,12@2,14@2,v3|99@2,20@2,22@2,m2:2"), eng->execute(R"(
                string log = "";
                int watched_size();
                class D { public: int id = 0; D(int i) { id = i; } ~D() { log += to_string(id) + "@" + to_string(watched_size()) + ","; } }
                array<shared_ptr<D>> hs;
                array<var> vs;
                array<shared_ptr<D>> ms;
                int which = 0;
                int watched_size() { return which == 0 ? hs.size() : which == 1 ? vs.size() : which == 2 ? ms.size() : -1; }
                for (int i = 0; i < 5; ++i) { hs.push(make_shared<D>(i)); vs.push(make_shared<D>(10 + i)); }
                for (int i = 0; i < 4; ++i) { ms.push(make_shared<D>(20 + i)); }
                log += "h" + to_string(hs.remove_if(d => d.id % 2 == 0)) + "|";
                which = 1;
                log += "v" + to_string(vs.remove_if(d => d.id % 2 == 0)) + "|";
                which = 2;
                log += "m" + to_string(ms.remove_if(d => { if (d.id == 21) { ms.push(make_shared<D>(99)); } return d.id % 2 == 0; })) + ":" + to_string(ms.size());
                which = 3;
                log;
            )").to_string());
        });

        test("remove_if_decides_on_the_elements_as_they_stood_whatever_its_predicate_writes", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            check_eq(std::string("3[1, 3, 5];2[1.5, 3.5];2[\"a\", \"c\"];2[false];1['a', 'c'];12;1[1, 2.5, 4];"), eng->execute(R"(
                using math::vec2;
                array<int> is = [1, 2, 3, 4, 5, 6];
                array<float> fs = [1.5, -2.0, 3.5, -4.0];
                array<string> ss = ["a", "bb", "c", "dd"];
                array<bool> bs = [true, false, true];
                array<char> cs = ['a', 'b', 'c'];
                array<vec2> v2 = [vec2(1, 2), vec2(-1, 0), vec2(3, 4)];
                var hv = [1, "x", 2.5, 4];
                string out = "";
                out += to_string(is.remove_if(x => { if (x == 2) { is.push(99); is.pop(); } return x % 2 == 0; })) + to_string(is) + ";";
                out += to_string(fs.remove_if(x => x < 0)) + to_string(fs) + ";";
                out += to_string(ss.remove_if(x => { if (x == "a") { ss.push("zz"); } return x.size() == 2; })) + to_string(ss) + ";";
                out += to_string(bs.remove_if(x => x)) + to_string(bs) + ";";
                out += to_string(cs.remove_if(x => x == 'b')) + to_string(cs) + ";";
                out += to_string(v2.remove_if(v => v.x < 0)) + to_string(v2.size()) + ";";
                out += to_string(hv.remove_if(x => { if (x == 1) { hv[3] = 5; } return x == "x"; })) + to_string(hv) + ";";
                out;
            )").to_string());
        });

        test("a_pass_that_drops_nothing_still_drops_what_its_predicate_pushed_and_tells_the_references", [this]() {
            auto eng = make_engine();
            stdlib::register_all(*eng);
            check_eq(std::string("[1, 2, 3];[];[1, 2];12[1, 12, 3];1213[12, 13]Reference to a removed array element;0[1, 2, 3];0[1, 2];[1, 2];"), eng->execute(R"(
                class P { int id = 0; P(int i) { id = i; } }
                array<int> is = [1, 2, 3]; array<P> ps = [P(1), P(2)]; array<function<int()>> kept; string out = "";
                string shown() { string s = "["; for (auto& p : ps) { s += (s.size() > 1 ? ", " : "") + `${p.id}`; } return s + "];"; }
                is.filter(x => { if (x == 1) { is.push(9); } return true; }); out += `${is};`;
                is.filter(x => { if (x == 1) { is.clear(); } return true; }); out += `${is};`;
                is = [1, 2, 3]; is.filter(x => { if (x == 1) { is.pop(); } return true; }); out += `${is};`;
                is = [1, 2, 3]; is.filter([&](int& x) { kept.push([&x]() { x += 10; return x; }); return true; }); out += `${kept[1]()}${is};`;
                is = [1, 2, 3]; kept.clear(); is.filter([&](int& x) { kept.push([&x]() { x += 10; return x; }); return x != 1; }); out += `${kept[1]()}${kept[2]()}${is}`;
                try { kept[0](); } catch (e) { out += `${e};`; }
                is = [1, 2, 3]; out += `${is.remove_if(x => { if (x == 1) { is.push(9); } return false; })}${is};`;
                out += `${ps.remove_if((P p) => { if (p.id == 1) { ps.push(P(9)); } return false; })}` + shown();
                ps.filter((P p) => { if (p.id == 1) { ps.push(P(9)); } return true; }); out += shown();
                out;
            )").to_string());
        });

        // Pins that subscript args stay BY-VALUE at the builtin boundary
        // (deref_builtin_args, builtin_methods.hpp): array lookups already deref'd
        // via operator== and push copies via vm_convert_array_element - these must
        // not regress while the map/string boundaries normalize.
        test("subscript_args_stay_by_value", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var src = [5, 6];
                var dst = [];
                dst.push(src[0]);
                src[0] = 50;
                var arr = [5, 6, 7];
                arr.has(src[1]) && arr.index_of(src[1]) == 1 && dst[0] == 5;
            )");
            check_eq(result.as<bool>(), true);
        });

        // std::vector's sizing: vector<T>(n) value-initializes n elements, vector<T>(n, v) copies v n times, vector<T>{a, b} is
        // the list; resize, assign and fill run the same constructors a C++ vector runs, and reserve changes nothing observable
        // join over a string array: empty and single arrays, empty, multi-character and multi-byte separators, empty pieces anywhere
        test("join_over_strings_gives_the_pieces_and_separators_in_order", [this]() {
            check_results<std::string>({
                {"array<string> a = []; a.join(\",\");", ""},
                {"array<string> a = [\"solo\"]; a.join(\", \");", "solo"},
                {"array<string> a = [\"a\", \"b\", \"c\"]; a.join(\"\");", "abc"},
                {"array<string> a = [\"a\", \"b\", \"c\"]; a.join(\", \");", "a, b, c"},
                {"array<string> a = [\"x\", \"y\"]; a.join(\"→\");", "x→y"},
                {"array<string> a = [\"été\", \"à\"]; a.join(\"·\");", "été·à"},
                {"array<string> a = [\"\", \"a\", \"\", \"b\", \"\"]; a.join(\"-\");", "-a--b-"},
                {"array<string> a = [\"\", \"\"]; a.join(\"\");", ""},
                {"array<string> a = [\"a piece past the small buffer\", \"another one\"]; a.join(\"\");", "a piece past the small bufferanother one"},
            });
        });

        // join against the concatenation built by hand, over a few hundred arrays of pieces drawn from a fixed set (empty, multi-byte, long)
        test("join_matches_a_hand_built_concatenation_over_many_arrays", [this]() {
            auto eng = make_engine();
            check_eq(std::string("0 300"), eng->execute(R"(
                array<string> PIECES = ["", "a", "bc", "é", "→→", "a piece well past the small string buffer", " "];
                array<string> SEPS = ["", ",", ", ", "·", " -- "];
                int state = 12345;
                int next(int n) { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return (state >> 8) % n; }
                int bad = 0;
                int runs = 0;
                for (int t = 0; t < 300; ++t) {
                    array<string> a = [];
                    int len = next(21);
                    for (int i = 0; i < len; ++i) { a.push(PIECES[next(7)]); }
                    string sep = SEPS[next(5)];
                    string hand = "";
                    for (int i = 0; i < len; ++i) { if (i > 0) { hand += sep; } hand += a[i]; }
                    if (a.join(sep) != hand) { bad += 1; }
                    runs += 1;
                }
                `${bad} ${runs}`;
            )").as<std::string>());
        });

        // a joined result at the memory cap: the smallest cap that admits it, and one byte under it refusing with the cap's text
        test("join_at_the_memory_cap_and_one_byte_over", [this]() {
            auto run = [](size_t cap) -> std::string {
                auto e = make_engine();
                e->execution_budget(0);
                e->memory_cap(cap);
                try {
                    return e->execute(R"(
                        array<string> a = [];
                        for (int i = 0; i < 64; ++i) { a.push("a piece of forty characters, give or tak"); }
                        string j = a.join(", ");
                        "ok";
                    )").to_string();
                } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
            };
            size_t lo = 1024, hi = 1 << 20;   // the smallest cap that admits the join, found by bisection
            while (lo < hi) { const size_t mid = lo + (hi - lo) / 2; if (run(mid) == "ok") { hi = mid; } else { lo = mid + 1; } }
            check_eq(std::string("ok"), run(lo));
            check_eq(std::string("throw:Script memory cap exceeded (") + std::to_string(lo - 1) + " bytes) - raise engine::memory_cap or break up the work", run(lo - 1));
        });

        test("sized_construction_and_resize_follow_std_vector", [this]() {
            const std::string prelude =
                "class C { int n = 1; C() { print(\"ctor\"); } C(const C& o) { n = o.n + 10; print(\"copy\"); } }\n"
                "class D { int n = 1; void operator=(const D& o) { n = o.n + 100; print(\"assign\"); } }\n";
            const std::pair<const char*, const char*> cases[] = {
                {"print(array<int>(3));", "[0, 0, 0]"},
                {"print(array<int>(3, 7));", "[7, 7, 7]"},
                {"array<int> a(2, 5); print(a);", "[5, 5]"},
                {"array<string> a(2, \"x\"); print(a);", "[\"x\", \"x\"]"},
                {"auto a = array<bool>(2); print(a);", "[false, false]"},
                {"print(array<array<int>>(2));", "[[], []]"},
                {"print(array<int>{3}, \" \", array<int>{1, 2});", "[3] [1, 2]"},
                {"array<int> a{4, 5}; print(a);", "[4, 5]"},
                {"print(array<int>(), \" \", array<int>{});", "[] []"},
                {"array<int> xs = [1, 2, 3]; xs.resize(5); print(xs); xs.resize(1); print(xs); xs.resize(3, 9); print(xs);",
                 "[1, 2, 3, 0, 0]\n[1]\n[1, 9, 9]"},
                {"array<int> xs = [1, 2, 3]; xs.assign(2, 4); print(xs); xs.fill(6); print(xs);", "[4, 4]\n[6, 6]"},
                {"array<int> xs = [1, 2]; xs.reserve(1000); print(xs.size(), \" \", xs);", "2 [1, 2]"},
                {"array<int> xs = [1, 2]; auto ys = array::resize(xs, 4, 3); auto zs = array::fill(xs, 0); print(xs, ys, zs);",
                 "[1, 2][1, 2, 3, 3][0, 0]"},
                {"var v = [1, \"a\"]; v.resize(3); print(v);", "[1, \"a\", null]"},
                {"array<C> a(2); print(a[0].n, a[1].n);", "ctor\nctor\n11"},
                {"C c; c.n = 5; array<C> a(2, c); print(a[0].n, a[1].n);", "ctor\ncopy\ncopy\n1515"},
                {"array<C> a; a.resize(1); C c; a.resize(3, c); a.fill(c); print(a.size());", "ctor\nctor\ncopy\ncopy\n3"},
                {"D d; d.n = 4; array<D> a(2); a.fill(d); print(a[0].n, a[1].n);", "assign\nassign\n104104"},
                {"D d; array<D> a(1); a.assign(3, d); print(a.size(), a[0].n, a[2].n);", "assign\n31011"},
                {"array<float> a(2, 3); print(a);", "[3.0, 3.0]"},
                {"array<char> a(3, 'z'); print(a);", "['z', 'z', 'z']"},
                {"array<int8> a(2, -3); array<uint8> b(2, 200); print(a, b);", "[-3, -3][200, 200]"},
                {"array<bool> a(3, true); print(a);", "[true, true, true]"},
                {"array<math::vec2> a(2, math::vec2(1, 2)); a[0].x = 5; print(a);", "[(5.0, 2.0), (1.0, 2.0)]"},
                {"array<var> a(2, 5); a[1] = \"s\"; print(a);", "[5, \"s\"]"},
                {"array<string> a(3, \"ab\"); a[0] += \"c\"; print(a);", "[\"abc\", \"ab\", \"ab\"]"},
                {"class P { int v = 1; } shared_ptr<P> p = make_shared<P>(); array<shared_ptr<P>> a(3, p); a[0].v = 9; print(p.use_count(), \" \", a[2].v);", "4 9"},
                {"array<int> a(70000, 4); a.resize(140001, 5); print(a.size(), \" \", a[69999], \" \", a[70000], \" \", a[140000]);", "140001 4 5 5"},
                {"array<uint8> b = [1]; var big = 300; try { b.resize(3, big); } catch (e) { print(e); } print(b.size());", "Cannot store 300 in array<uint8> (0..255)\n1"},
                {"array<int> a(2); array<float> f(2); array<string> s(2); array<char> c(1); print(a, f, s, c.size());", "[0, 0][0.0, 0.0][\"\", \"\"]1"},
                {"array<int> xs; xs.resize(-1);", "ERROR array size cannot be negative"},
                {"auto a = array<int>(-2);", "ERROR array size cannot be negative"},
                {"var count = \"3\"; array<int> xs; xs.resize(count);", "ERROR resize() size must be an int"},
                {"var s = \"x\"; auto a = array<int>(2, s);", "ERROR Cannot push 'string' to array<int>"},
                {"array<uint8> b; var big = 300; b.resize(2, big);", "ERROR Cannot store 300 in array<uint8> (0..255)"},
                {"array<int> xs = [1]; var s = \"x\"; xs.fill(s);", "ERROR Cannot push 'string' to array<int>"},
                {"array<int> xs; xs.fill(\"s\");", "ERROR error: fill() cannot store into 'array<int>': expected 'int', got 'string'"},
                {"auto a = array<int>(2, \"s\");", "ERROR error: resize() cannot store into 'array<int>': expected 'int', got 'string'"},
                {"array<int> xs; xs.resize(\"2\");", "ERROR error: resize() size must be an int, got 'string'"},
                {"array<int> a(1, 2, 3);", "ERROR array<T>(...) takes a size and an optional value, not 3 arguments"},
            };
            check_outputs(cases, prelude);
        });
        test("push_through_a_member_receiver_matches_the_builtin", [this]() {
            const std::string prelude =
                "enum Color { red, green }\n"
                "class Pair { int a = 0; int b = 0; Pair(int x, int y) { a = x; b = y; } Pair(const Pair& o) { a = o.a; b = o.b + 1; print(\"copy\"); } }\n"
                "class Bag { array<int> ints; array<float> fs; array<string> ss; array<Color> cs; array<Pair> ps; array<uint8> bs; array<var> vs; array<bool> flags; }\n"
                "Bag bag;\n";
            const std::pair<const char*, const char*> cases[] = {
                {"var v = 3; bag.ints.push(v); bag.ints.push(v + 1); print(bag.ints);", "[3, 4]"},
                {"var v = 2; bag.fs.push(v); bag.fs.push(1.5); print(bag.fs);", "[2.0, 1.5]"},
                {"var s = \"x\"; bag.ss.push(s); bag.ss.push(s + \"y\"); print(bag.ss);", "[\"x\", \"xy\"]"},
                {"bag.cs.push(Color::green); print(bag.cs.size());", "1"},
                {"var v = 1; try { bag.cs.push(v); } catch (e) { print(e); } print(bag.cs.size());", "Cannot push 'int' to array<Color>\n0"},
                {"Pair p(1, 2); bag.ps.push(p); print(bag.ps[0].a, bag.ps[0].b, p.b);", "copy\n132"},
                {"var big = 300; try { bag.bs.push(big); } catch (e) { print(e); } bag.bs.push(200); print(bag.bs);", "Cannot store 300 in array<uint8> (0..255)\n[200]"},
                {"var n = null; bag.vs.push(n); bag.vs.push(\"s\"); bag.vs.push([1]); print(bag.vs);", "[null, \"s\", [1]]"},
                {"var t = true; bag.flags.push(t); bag.flags.push(!t); print(bag.flags);", "[true, false]"},
                {"var s = \"x\"; bag.ints.push(s);", "ERROR Cannot push 'string' to array<int>"},
                {"array<int> xs = [1]; Bag b; b.ints = xs; b.ints.push(2); print(xs, b.ints);", "[1][1, 2]"},
                {"bag.ints.push(5); bag.ints.push(bag.ints[0]); print(bag.ints);", "[5, 5]"},
            };
            check_outputs(cases, prelude);
        });

        test("push_of_a_getter_backed_reference_matches_the_builtin", [this]() {
            const std::pair<const char*, const char*> cases[] = {
                {"void put(int& x) { bag.fs.push(x); } put(g.value); to_string(bag.fs)", "[3.0]"},
                {"void put(int& x) { bag.ints.push(x); } put(g.value); to_string(bag.ints)", "[3]"},
                {"void put(int& x) { bag.ss.push(x); } var r = \"\"; try { put(g.value); } catch (e) { r = e; } r", "Cannot push 'int' to array<string>"},
                {"void put(array<var>& x) { bag.vs.push(x); } put(g.items); to_string(bag.vs)", "[[]]"},
                {"void put(array<var>& x) { bag.ss.push(x); } var r = \"\"; try { put(g.items); } catch (e) { r = e; } r", "Cannot push 'array' to array<string>"},
            };
            std::string expected;
            std::string got;
            for (const auto& [src, want] : cases) {
                auto e = make_engine();
                stdlib::register_all(e);
                dynamic_binder<array_method_hosts::gauge>(*e, "Gauge")
                    .constructor<>()
                    .property("value", &array_method_hosts::gauge::value, &array_method_hosts::gauge::set_value)
                    .property("items", [](array_method_hosts::gauge&) { return std::vector<jai::script_value>{}; }, nullptr)
                    .build();
                expected += std::string(want) + "\n";
                try { got += e->execute(std::string("class Bag { array<int> ints; array<float> fs; array<string> ss; array<var> vs; }\nBag bag;\nvar g = Gauge();\n") + src).to_string() + "\n"; }
                catch (const std::exception& ex) { got += std::string("ERROR ") + ex.what() + "\n"; }
            }
            check_eq(expected, got);
        });
    }
};

} // namespace jai::foundry::tests

using array_methods_tests = jai::foundry::tests::array_methods_tests;
FOUNDRY_REGISTER(array_methods_tests)
