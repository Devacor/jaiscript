#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include "../case_table.hpp"
#include <jaiscript/stdlib/stdlib.hpp>

namespace jai::foundry::tests {

class map_methods_tests : public suite {
public:
    map_methods_tests() : suite("Map Methods") {}

    void forge_tests() override {
        test("has_reports_whether_a_key_is_present", [this]() {
            check_results<bool>({
                {R"(var m = {"a": 1, "b": 2}; m.has("a");)", true},
                {R"(var m = {"a": 1, "b": 2}; m.has("z");)", false},
            });
        });

        test("get_falls_back_to_its_default_and_length_counts_entries", [this]() {
            check_results<int>({
                {R"(var m = {"a": 10, "b": 20}; m.get("a", 0);)", 10},
                {R"(var m = {"a": 10, "b": 20}; m.get("z", 99);)", 99},
                {R"(var m = {"a": 1, "b": 2, "c": 3}; m.length();)", 3},
            });
        });

        test("remove_existing", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var m = {"a": 1, "b": 2, "c": 3};
                var removed = m.remove("b");
                removed;
            )");
            check_eq(result.as<bool>(), true);

            result = eng->execute("m.length();");
            check_eq(result.as<int>(), 2);
        });

        test("remove_nonexistent", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var m = {"a": 1, "b": 2};
                m.remove("z");
            )");
            check_eq(result.as<bool>(), false);
        });

        test("remove_if", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var m = {"a": 1, "b": 2, "c": 3, "d": 4};
                m.remove_if([](auto k, auto v) -> auto { return v % 2 == 0; });
            )");
            check_eq(result.as<int>(), 2);

            result = eng->execute("m.length();");
            check_eq(result.as<int>(), 2);
        });

        test("filter", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var m = {"a": 1, "b": 2, "c": 3, "d": 4};
                m.filter([](auto k, auto v) -> auto { return v > 2; });
                m.length();
            )");
            check_eq(result.as<int>(), 2);
        });

        test("to_array", [this]() {
            auto eng = make_engine();
            auto result = eng->execute(R"(
                var m = {"x": 10, "y": 20};
                var pairs = m.to_array();
                pairs.length();
            )");
            check_eq(result.as<int>(), 2);

            // Check that each element is a 2-element array
            result = eng->execute("pairs[0].length();");
            check_eq(result.as<int>(), 2);
        });

        // Builtin args arrive BY-VALUE: a subscript read in argument position mints an
        // element/map-entry reference, and map key lookups compare through operator<=>
        // (which never derefs) - so m.has(arr[i]) silently missed while the hoisted-temp
        // spelling hit (the jaidoom MINFO.has(MO_TYPE[i]) workaround). These pin
        // hoisted-temp equivalence through deref_builtin_args (builtin_methods.hpp).
        test("map_methods_take_subscript_reads_as_keys_by_value", [this]() {
            check_results<bool>({
                {R"(
                var minfo = {};
                minfo[3004] = "trooper";
                minfo[9] = "shotgun";
                var types = [3004, 9, 42];
                minfo.has(types[0]) && minfo.has(types[1]) && !minfo.has(types[2]);
            )", true},
                {R"(
                var m = {"alpha": 1, "beta": 2};
                var keys = ["alpha", "gamma"];
                m.has(keys[0]) && m.contains(keys[0]) && !m.has(keys[1]);
            )", true},
                {R"(
                var m = {"a": 10, "b": 20, "c": 30};
                var keys = ["a", "b", "c", "z"];
                int got = m.get(keys[0], -1);
                var removed = m.remove(keys[1]);
                m.erase(keys[2]);
                got == 10 && removed && m.length() == 1 && m.get(keys[3], 99) == 99;
            )", true},
                {R"(
                var mi = {};
                mi[7] = true;
                var grid = [[7, 8], [9, 10]];
                var look = {"x": 7};
                mi.has(grid[0][0]) && mi.has(look["x"]) && !mi.has(grid[1][0]);
            )", true},
            });
        });

        // Literal JSON-style map keys (jaibite v4): {1: "a"} was "Expected expression"
        // while {"s": 0, 1: "a"} parsed - detection only gated on the FIRST entry.
        // Keys keep their runtime type: has(1) hits, has("1") misses.
        test("map_literal_keys_keep_their_kinds_and_a_bare_identifier_stringifies", [this]() {
            check_results<bool>({
                {R"(
                var m = {3004: "trooper", 9: "shotgun"};
                m.size() == 2 && m[3004] == "trooper" && m.has(9) && !m.has("9");
            )", true},
                {R"(
                var a = {"s": 0, 1: "a", 2.5: "f", true: "b", 'c': "ch"};
                var b = {1: "a", "s": 0};
                a.size() == 5 && a[1] == "a" && a[2.5] == "f" && a[true] == "b" && a['c'] == "ch" &&
                b.size() == 2 && b[1] == "a" && b["s"] == 0;
            )", true},
                {R"(
                int x = 42;
                var m = {x: 1};
                m.has("x") && !m.has(42);
            )", true},
            });
        });

        test("statement_block_disambiguation_holds", [this]() {
            auto eng = make_engine();
            // A brace starting `<literal> ?` is still a block (ternary statement), not a map
            auto result = eng->execute(R"(
                int r = 0;
                { 1 ? (r = 7) : (r = 9); }
                r;
            )");
            check_eq(result.as<int>(), 7);
            auto neg = eng->execute(R"(var m = {{-1, "neg"}}; m.has(-1);)");
            check_eq(neg.as<bool>(), true);
        });

        test("a_map_literals_key_is_any_expression_from_the_first_entry_on", [this]() {
            const std::string prelude = "class V { int n = 0; V(int a) { n = a; } auto operator<=>(const V& o) { return n <=> o.n; } } enum E { a = 3 } "
                "int f(int i) { return i * 2; } T same<T>(T x) { return x; } int one = 1; array<int> xs = [7];\n";
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"map<int, int> m = {-4: 3, 1: 2}; print(m);", "{-4: 3, 1: 2}"},
                {"map<V, int> m = {V(2): 5, V(1): 6}; print(m);", "{V{n: 1}: 6, V{n: 2}: 5}"},
                {"map<int, int> m = {f(1): 5, f(2): 6}; print(m);", "{2: 5, 4: 6}"},
                {"map<int, int> m = {1 + 2: 5, one + 1: 6, xs[0]: 7, (one): 8}; print(m);", "{1: 8, 2: 6, 3: 5, 7: 7}"},
                {"map<int, int> m = {one < 2 ? 5 : 6: 1, same<int>(9): 2}; print(m);", "{5: 1, 9: 2}"},
                {"map<string, int> m = {\"a\" + \"b\": 1, `c${one}`: 2, one: 3}; print(m);", "{\"ab\": 1, \"c1\": 2, \"one\": 3}"},
                {"var m = {null: 1, true: 2}; print(m.size(), m[null], m[true]);", "212"},
                {"print({-1: {-2: f(3)}}[-1][-2]); int g() { return {f(one): 4}[2]; } print(g()); print([{-1: 2}, {f(2): 3}]);", "6\n4\n[{-1: 2}, {4: 3}]"},
                {"for (auto [k, v] : {-1: \"a\", f(3): \"b\"}) { print(k, v); }", "-1a\n6b"},
                {"map<E, int> m = {E::a: 1}; print(m.size(), {E.a: 4}[E::a]);", "14"},
            }, prelude);
        });

        test("a_literals_keys_whose_operators_run_deep_keep_every_entry", [this]() {
            const std::string prelude = R"(int deep(int n) { if (n == 0) { return 0; } return deep(n - 1) + 1; }
                class K { int n = 0; K(int q) { n = q; } int operator<=>(const K& o) { return n - o.n + deep(1000 * (n + o.n)) * 0; } }
                class H { int n = 0; H(int q) { n = q; } bool operator==(const H& o) { return n == o.n; } int hash() { return deep(2500 * n) * 0 + n; } }
                class P { int n = 0; P(int q) { n = q; } }
            )";
            for (const char* key : {"K", "H"}) {
                const std::string of = key;
                auto e = engine::make();   // the vm's stack grows as the operator runs: the interpreter's own ends at a tenth of the depth
                const std::string got = printed_output(*e, prelude + "string go() { array<shared_ptr<P>> h = [make_shared<P>(20), make_shared<P>(30), make_shared<P>(10)]; map<" + of + ", shared_ptr<P>> m = {" + of + "(2): h[0], " +
                    of + "(3): h[1], " + of + "(1): h[2]}; int s = 0; int held = 0; for (auto& [k, v] : m) { s += k.n * v.n; held += v.use_count(); } return `${m.size()} ${s} ${held}`; } print(go());");
                check_eq(std::string("3 140 6"), got, of);
            }
        });

        test("a_brace_where_an_expression_starts_that_opens_no_map_is_an_error", [this]() {
            const char* const no_map[] = {"int x = {5};", "var x = {1, 2};", "var x = { print(1); };", "var x = {one ? 1 : 2};"};
            check_each(no_map, [&](const char* code) {
                const std::string got = printed_output(*make_engine(), std::string("int one = 1; ") + code);
                check_true(got.find("expected expression") != std::string::npos, got);
            });
            const std::string got = printed_output(*make_engine(), "var x = {\"k\" 5};");
            check_true(got.find("expected ':' after the map key") != std::string::npos, got);
        });

        test("hashed_maps_iterate_in_key_order", [this]() {
            // lookups are hashed; every observation of order (iteration, keys(), values(), to_json-free printing through a loop,
            // structural equality) sees key order, whatever the insertion order
            auto eng = make_engine(); stdlib::register_all(*eng);
            auto r = eng->execute(R"(
                function run() -> string {
                    map<var, int> m = {};
                    m["b"] = 1; m[3] = 2; m["a"] = 3; m[1] = 4; m[2.5] = 5; m[true] = 6; m[-7] = 7;
                    string out = "";
                    for (auto kv : m) { out = `${out}${kv.first}=${kv.second},`; }
                    array<var> ks = m.keys();
                    out = `${out}|${ks.size()}:${ks[0]}:${ks[ks.size() - 1]}`;
                    map<int, int> x = {}; map<int, int> y = {};
                    for (int i = 0; i < 50; ++i) { x[(i * 37) % 50] = i; }
                    for (int i = 49; i >= 0; --i) { y[(i * 37) % 50] = i; }
                    out = `${out}|${(x == y)}`;
                    int prev = -1; bool sorted = true;
                    for (auto kv : x) { if (kv.first <= prev) { sorted = false; } prev = kv.first; }
                    out = `${out}|${sorted}`;
                    return out;
                }
                run();
            )");
            check_eq(std::string("-7=7,1=4,3=2,2.5=5,a=3,b=1,true=6,|7:-7:true|true|true"), r.as<std::string>());
        });

        test("hashed_map_iteration_survives_mutation", [this]() {
            // a range-for whose body inserts or erases continues with the next greater key, as a std::map walk does
            auto eng = make_engine(); stdlib::register_all(*eng);
            auto r = eng->execute(R"(
                function run() -> string {
                    map<int, int> m = {1: 1, 3: 3, 5: 5};
                    string out = "";
                    for (auto kv : m) {
                        out = `${out}${kv.first},`;
                        if (kv.first == 1) { m[4] = 4; m[0] = 0; }   // 4 is ahead (visited), 0 is behind (not)
                        if (kv.first == 3) { m.remove(3); }           // erasing the current entry
                    }
                    out = `${out}|${m.size()}`;
                    map<int, int> e = {1: 1, 2: 2, 3: 3};
                    string seen = "";
                    for (auto kv : e) { seen = seen + to_string(kv.first); if (kv.first == 1) { e.remove(2); } }
                    return `${out}|${seen}`;
                }
                run();
            )");
            check_eq(std::string("1,3,4,5,|4|13"), r.as<std::string>());
        });

        test("hashed_map_keys_keep_their_kinds_and_float_identity", [this]() {
            auto eng = make_engine(); stdlib::register_all(*eng);
            auto r = eng->execute(R"(
                function run() -> string {
                    map<var, int> m = {};
                    m[0.0] = 1; m[-0.0] = 2; m[1] = 3; m[1.0] = 4; m["1"] = 5; m['1'] = 6;
                    return `${m.size()},${m[0.0]},${m[-0.0]},${m[1]},${m[1.0]},${m.has("1")},${m.has(2)}`;
                }
                run();
            )");
            check_eq(std::string("4,2,2,3,4,true,false"), r.as<std::string>());   // 0.0 and -0.0 are one key, and so are "1" and '1'
        });

        test("scalar_map_lanes_keep_the_general_semantics", [this]() {
            // stores and reads with raw scalar keys and values (fused and unfused sites), against the texts and post-states the
            // entry-reference path produces
            auto eng = make_engine();
            auto r = eng->execute(R"(
                function run() -> string {
                    map<string, int> ms = {};
                    array<string> keys = ["a", "b"];
                    string k = "b";
                    ms[k] = true;                // a bool converts into the int value slot
                    ms[keys[0]] = 7;
                    var v = (ms[keys[0]] = 9);   // the assignment's value
                    string out = `${ms["a"]},${ms[k]},${v},${ms.size()}`;
                    string miss = "";
                    try { var x = ms["zz"]; } catch (e) { miss = e; }
                    out = `${out},${miss},${ms.size()},${ms.has(keys[1])},${ms.has("q")}`;
                    var xs = "x"; try { ms[keys[0]] = xs; } catch (e) { out = `${out}|${e}`; }
                    out = `${out},${ms.size()}`;
                    map<int, float> mi = {};
                    for (int i = 0; i < 5; ++i) { mi[i & 1] = i; }
                    out = `${out}|${mi[0]},${mi[1]},${mi.size()}`;
                    try { map<int, int> bad = {}; var s = "s"; bad[s] = 1; } catch (e) { out = `${out}|${e}`; }
                    var& ref = keys[1];
                    ms[ref] = 5;
                    out = `${out}|${ms["b"]}`;
                    return out;
                }
                run();
            )");
            check_eq(std::string("9,1,9,2,Key \"zz\" not found in map,2,true,false|Cannot assign 'string' to element of type 'int',2|4.0,3.0,2|Cannot use 'string' as a key of type 'int'|5"),
                     r.as<std::string>());
        });

        test("a_methods_key_is_admitted_as_a_subscripts_key_is", [this]() {
            // contains, has, get, erase and remove take a key of another kind as m[k] does: a load error where the checker knows the key's
            // type, the same text when the call runs for a var key, on a typed map and through a declared reference over an untyped one
            const auto outcome = [this](const std::string& a_script) -> std::string {
                auto eng = make_engine();
                try { return eng->execute(a_script).as<std::string>(); }
                catch (const static_check_error& refused) {
                    const std::string text = refused.what();
                    for (const char* known : {"Cannot use 'int' as a key of type 'string'", "Cannot use 'string' as a key of type 'Color'"}) {
                        if (text.find(known) != std::string::npos) { return std::string("load: ") + known; }
                    }
                    return "load: " + text;
                }
            };
            const std::string typed = "map<string, int> m = {\"a\": 1};\n";
            for (const char* call : {"m.contains(5);", "m.has(5);", "m.get(5);", "m.get(5, 0);", "m.erase(5);", "m.remove(5);", "int k = 5; m.contains(k);"}) {
                check_eq(std::string("load: Cannot use 'int' as a key of type 'string'"), outcome(typed + call + "\n\"\";"), call);
            }
            check_eq(std::string("true|false|1|9|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|"
                                 "Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|1"),
                     outcome(typed + R"JAI(
function door(function fn) -> string { try { return `${fn()}`; } catch (e) { return e; } }
var k = 5;
string out = door([]() { return m.contains("a"); }) + "|" + door([]() { return m.has("z"); }) + "|" + door([]() { return m.get("a"); }) + "|" + door([]() { return m.get("z", 9); }) + "|";
out += door([]() { return m.contains(k); }) + "|" + door([]() { return m.has(k); }) + "|" + door([]() { return m.get(k); }) + "|" + door([]() { return m.get(k, 0); }) + "|";
out += door([]() { return m.erase(k); }) + "|" + door([]() { return m.remove(k); }) + "|" + door([]() { return m.size(); });
out;
)JAI"), "a var key");
            const std::string enum_keyed = "enum Color { red, green }\nmap<Color, int> c = {};\nc[Color.red] = 1;\n";
            check_eq(std::string("load: Cannot use 'string' as a key of type 'Color'"), outcome(enum_keyed + "c.contains(\"x\");\n\"\";"), "an enum-keyed map's literal key");
            check_eq(std::string("1|false|Cannot use 'string' as a key of type 'Color'|Cannot use 'int' as a key of type 'Color'"), outcome(enum_keyed + R"JAI(
function door(function fn) -> string { try { return `${fn()}`; } catch (e) { return e; } }
var s = "x"; var n = 0;
door([]() { return c.get(Color.red); }) + "|" + door([]() { return c.contains(Color.green); }) + "|" + door([]() { return c.contains(s); }) + "|" + door([]() { return c.get(n, 2); });
)JAI"), "an enum-keyed map's var keys");
            const std::string untyped = "var U = {\"a\": 1};\nU[5] = 2;\nmap<string, int>& r = U;\n";
            // the vm's inline has and get: a proven map with a var key asks the key, a var holding the map asks it, a typed key asks nothing
            check_eq(std::string("true,1;false,0;Cannot use 'int' as a key of type 'string';true,2;truefalse!truetruefalsefalse"), outcome(R"JAI(
map<string, int> L = {"a": 1, "b": 2};
array<var> ks = ["a", "z", 5, "b"];
string out = "";
for (var k : ks) { try { out += `${L.contains(k)},${L.get(k, 0)};`; } catch (e) { out += e + ";"; } }
var V = L;
for (var k : ks) { try { out += `${V.has(k)}`; } catch (e) { out += "!"; } }
for (int i = 0; i < 3; ++i) { string s = i == 0 ? "a" : "q"; out += `${L.contains(s)}`; }
out;
)JAI"), "the inline lanes");
            // through a reference a known key is checked at load, a method's and a subscript's alike; a var key waits for the run
            for (const char* call : {"r.contains(5);", "var v = r[5];"}) {
                check_eq(std::string("load: Cannot use 'int' as a key of type 'string'"), outcome(untyped + call + "\n\"\";"), call);
            }
            check_eq(std::string("1|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|2"), outcome(untyped + R"JAI(
function door(function fn) -> string { try { return `${fn()}`; } catch (e) { return e; } }
var k5 = 5; var k6 = 6;
door([]() { return r.get("a"); }) + "|" + door([]() { return r.contains(k5); }) + "|" + door([]() { return r.get(k6, 0); }) + "|" + door([]() { return r.erase(k5); }) + "|" + door([]() { return U.size(); });
)JAI"), "a declared reference over an untyped map");
        });
    }
};

} // namespace jai::foundry::tests

using map_methods_tests = jai::foundry::tests::map_methods_tests;
FOUNDRY_REGISTER(map_methods_tests)
