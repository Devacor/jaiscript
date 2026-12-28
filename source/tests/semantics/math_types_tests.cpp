// The native math kinds (docs/site/guide/15-math.html): math::vec2, math::vec3 (binary32 components) and math::ivec2,
// math::ivec3 (int32 components), inline in the value. Every row runs on both backends with proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/timing.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/math/types.hpp>
#include <jaiscript/detail/aggregate_lowering.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/math/adapter.hpp>
#include <jaiscript/properties/property_manager.hpp>
#include <jaiscript/properties/observable_property.hpp>
#include <jaiscript/properties/macros.hpp>
#include <jaiscript/properties/property_serialization.hpp>
#include <jaiscript/serialization/archive.hpp>
#include <cstdlib>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class math_types_tests : public suite {
public:
    math_types_tests() : suite("Math Types") {}

    void forge_tests() override {
        auto run = [](const std::string& src, bool use_vm, bool proofs, bool lowering) {
            auto e = jai::foundry::make_default_engine();
            e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
            e->type_proofs(proofs);
            e->aggregate_lowering(lowering);
            e->execution_budget(0);
            jai::stdlib::register_all(e);
            try { return e->execute(src).to_string(); }
            catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
        };
        // every row on both backends, proofs on and off, typed vectors lowered and boxed
        auto expect = [this, run](const std::string& src, const std::string& expected, const char* what) {
            for (bool lowering : {true, false}) {
                for (bool proofs : {true, false}) {
                    for (bool use_vm : {false, true}) {
                        check_eq(expected, run(src, use_vm, proofs, lowering), std::string(what) + (use_vm ? " (vm" : " (interpreter") + (proofs ? "" : ", proofs off") + (lowering ? ")" : ", boxed)"));
                    }
                }
            }
        };
        // the text a statement raises, caught in script
        auto raised = [](const std::string& stmt) { return "string m = \"\"; try { " + stmt + " } catch (e) { m = e; } m"; };

        test("construction_and_text", [expect]() {
            expect("to_string(math::vec3(1, 2.5, 3))", "(1.0, 2.5, 3.0)", "three components");
            expect("to_string(math::vec3(1, 2))", "(1.0, 2.0, 0.0)", "z defaults to 0");
            expect("to_string(math::vec3())", "(0.0, 0.0, 0.0)", "zero");
            expect("to_string(math::ivec3(4, -2))", "(4, -2, 0)", "int components");
            expect("to_string(math::vec2(0.1, 1e30))", "(0.1, 1e+30)", "shortest binary32 text");
            expect("to_string(math::vec3(math::vec2(1, 2), 3))", "(1.0, 2.0, 3.0)", "a vec2 and z");
            expect("to_string(math::ivec3(math::vec3(1.9, -1.9, 2)))", "(1, -1, 2)", "vec to ivec truncates");
            expect("to_string(math::vec2(math::ivec2(3, -4)))", "(3.0, -4.0)", "ivec to vec");
            expect("reflect::type_of(math::vec3()) + \" \" + reflect::type_of(math::ivec2())", "math::vec3 math::ivec2", "reflect::type_of");
            expect("math::vec3 v; to_string(v)", "(0.0, 0.0, 0.0)", "a declaration default-constructs");
            expect("math::ivec2 p(3, 4); to_string(p)", "(3, 4)", "direct initialization");
            expect("math::vec3 v{1, 2, 3}; to_string(v)", "(1.0, 2.0, 3.0)", "brace initialization");
            expect("to_string(math::ivec2(true, 2))", "(1, 2)", "a bool component");
            expect("to_string(math::vec4(1, 2.5, 3, 4)) + reflect::type_of(math::vec4())", "(1.0, 2.5, 3.0, 4.0)math::vec4", "vec4");
            expect("to_string(math::vec4(math::vec3(1, 2, 3), 4)) + to_string(math::vec4(math::ivec2(1, 2), 3, 4))",
                   "(1.0, 2.0, 3.0, 4.0)(1.0, 2.0, 3.0, 4.0)", "a narrower vector completed by scalars");
        });

        test("constructor_errors", [expect, raised]() {
            expect(raised("math::vec3(1, 2, 3, 4);"), "math::vec3 expects 0 to 3 arguments", "arity");
            expect(raised("var a = \"a\"; math::vec2(a, 1);"), "math::vec2 expects numeric components", "a string component");
            expect(raised("var five = 5; math::vec3(five);"), "math::vec3 expects one vector of 3 components", "one scalar is not a vector");
            expect(raised("math::vec3(math::vec2(1, 2));"), "math::vec3 expects one vector of 3 components", "another dimension");
            expect(raised("math::ivec2(3000000000, 0);"), "Integer overflow: the value does not fit an int32 component", "int32 range");
            expect(raised("math::ivec2(1e100, 0);"), "Cannot convert float to integer: non-finite or out of range", "a float out of range");
            expect(raised("math::vec4(1, 2, 3, 4, 5);"), "math::vec4 expects 0 to 4 arguments", "vec4 arity");
            expect(raised("math::vec4(math::vec2(1, 2), 3);"), "math::vec4 expects a narrower vector followed by scalars that complete 4 components", "the scalars must complete the count");
            expect(raised("var five = 5; math::color(five);"), "math::color expects one color or one math::vec3", "a lone color argument is a color or a vec3");
        });

        test("components_and_aliases", [expect, raised]() {
            expect("math::vec3 v = math::vec3(1, 2, 3); to_string(v.x + v.y * 10 + v.z * 100)", "321.0", "x y z");
            expect("math::vec3 v = math::vec3(1, 2, 3); to_string(v.width + v.height * 10 + v.depth * 100)", "321.0", "width height depth");
            expect("math::vec2 w = math::vec2(4, 5); to_string(w.width + w.y)", "9.0", "vec2 aliases");
            expect("reflect::type_of(math::ivec3(1, 2, 3).x) + \" \" + reflect::type_of(math::vec3(1, 2, 3).x)", "int float", "component kinds");
            expect(raised("var w = math::vec2(); var z = w.z;"), "math::vec2 has no member 'z'", "vec2 has no z");
            expect(raised("var v = math::vec3(); var q = v.w;"), "math::vec3 has no member 'w'", "no w");
            expect(raised("var v = math::vec3(); v.magnitude();"), "math::vec3 has no member 'magnitude'", "no such method");
            expect("to_string(math::vec2(0.1, 0).x)", "0.10000000149011612", "a component widens exactly");
            expect("to_string(math::vec2(0.1, 0).x == 0.1)", "false", "binary32 is not binary64");
            expect("math::vec4 q = math::vec4(1, 2, 3, 4); q.w += 1; to_string(q.w + q.depth * 10)", "35.0", "vec4's w");
        });

        test("component_stores_land_in_named_storage", [expect, raised]() {
            expect("math::vec3 v; v.x = 5; v.depth = 7; to_string(v)", "(5.0, 0.0, 7.0)", "a local");
            expect("math::vec3 v = math::vec3(1, 1, 1); v.y += 2.5; v.x *= 3; v.z -= 4; to_string(v)", "(3.0, 3.5, -3.0)", "compound");
            expect("math::ivec2 p; p.x++; ++p.y; p.y++; to_string(p)", "(1, 2)", "increments");
            expect("math::vec3 a = math::vec3(1, 2, 3); math::vec3 b = a; b.x = 9; to_string(a) + to_string(b)", "(1.0, 2.0, 3.0)(9.0, 2.0, 3.0)", "a copy is a value");
            expect("class Body { math::vec3 pos; } var b = Body(); b.pos.x = 4; b.pos.y += 1; to_string(b.pos)", "(4.0, 1.0, 0.0)", "a field");
            expect("class C { math::vec3 pos; void mv() { pos.x += 1; this.pos.y = 5; } } var c = C(); c.mv(); c.mv(); to_string(c.pos)", "(2.0, 5.0, 0.0)", "a bare field and this.field in a method");
            expect("var arr = [math::vec3(1, 2, 3)]; arr[0].z = 9; to_string(arr[0])", "(1.0, 2.0, 9.0)", "an element");
            expect("var arr = [math::vec3(1, 2, 3), math::vec3()]; int i = 1; arr[i].x += 2; to_string(arr[1])", "(2.0, 0.0, 0.0)", "an element by index variable");
            expect("var m = {\"a\": math::ivec2(1, 2)}; m[\"a\"].x = 5; to_string(m[\"a\"])", "(5, 2)", "a map value");
            expect("math::vec3 v; var& r = v; r.x = 3; to_string(v)", "(3.0, 0.0, 0.0)", "through a reference");
            expect("function bump(math::vec3& p) { p.x += 1; } math::vec3 v; bump(v); bump(v); to_string(v)", "(2.0, 0.0, 0.0)", "a reference parameter");
            expect("function set(math::vec3 p) { p.x = 9; return p.x; } math::vec3 v; var r = set(v); to_string(v) + to_string(r)", "(0.0, 0.0, 0.0)9.0", "a value parameter is a copy");
            expect("math::vec3 G; function f() { G.x = 2; } f(); to_string(G)", "(2.0, 0.0, 0.0)", "a global from a function");
            expect("class S { static math::vec3 s; } S::s.x = 4; S::s.y += 2; S::s.z++; to_string(S::s)", "(4.0, 2.0, 1.0)", "a static member");
            expect("class T { static math::vec2 g; static void bump() { T::g.x += 1; g.y += 2; } } T::bump(); T::bump(); to_string(T::g)", "(2.0, 4.0)", "a static from a static method");
            expect("namespace ns { math::ivec2 v = math::ivec2(1, 1); void f() { v.y *= 5; } } ns::v.x = 7; ns::v.y -= 3; ns::f(); to_string(ns::v)", "(7, -10)", "a namespace variable");
            expect("var rows = [[math::ivec2(1, 1)], [math::ivec2(2, 2)]]; int i = 1; rows[i][0].x = 9; rows[i - 1][0].y += 4; to_string(rows[1][0]) + to_string(rows[0][0])", "(9, 2)(1, 5)", "nested and computed subscripts");
            expect("class Box { math::vec2 p; } var boxes = [Box(), Box()]; int i = 1; boxes[i].p.y = 6; boxes[1].p.x += 1; to_string(boxes[1].p)", "(1.0, 6.0)", "a field of an element");
            expect("math::vec3 v; var add = [&]() { v.y = 4; }; add(); to_string(v)", "(0.0, 4.0, 0.0)", "a [&] capture");
            expect(raised("function mk() { return math::vec3(1, 2, 3); } mk().x = 5;"), "Cannot assign to a member of a temporary: store the value in a variable first", "a temporary");
            expect(raised("var v = math::vec3(); var s = \"a\"; v.x = s;"), "Cannot store a non-numeric value in a math::vec3 component", "a string component");
            expect(raised("var v = math::vec2(); v.z = 1;"), "math::vec2 has no member 'z'", "a store to a missing component");
        });

        // The base is evaluated once, after the value, and the store lands in what it names
        test("a_component_store_reaches_an_element_by_any_index", [expect, raised]() {
            const std::string cells = "class Cell { math::vec3 at = math::vec3(1, 2, 3); } class Row { Cell cell; array<Cell> cells = [Cell(), Cell()]; "
                                      "void set(int w) { cells[0 + w].at.x = 6; this.cells[0 + w].at.y += 6; } } "
                                      "string o = \"\"; int calls = 0; int next() { o += \"n\"; return calls++; } float val(float v) { o += \"v\"; return v; } "
                                      "Cell make() { return Cell(); } array<Cell> c = [Cell(), Cell()]; int w = 1; string xs() { return to_string(c[0].at.x) + \" \" + to_string(c[c.size() - 1].at.x); } ";
            const std::string temporary = "Cannot assign to a member of a temporary: store the value in a variable first";
            expect(cells + "c[0 + w].at.x = 5; xs()", "1.0 5.0", "a computed index");
            expect(cells + "c[0 + w].at.x += 5; ++c[0 + w].at.x; c[0 + w].at.x--; xs()", "1.0 6.0", "compound and increments");
            expect(cells + "float a = (c[0 + w].at.x = 5); float b = c[0 + w].at.x++; float d = ++c[0 + w].at.x; to_string([a, b, d])", "[5.0, 5.0, 7.0]", "the values they give");
            expect(cells + "c[next()].at.x = val(5); c[next()].at.x += val(5); o + xs()", "vnvn5.0 6.0", "a call as the index runs once, after the value");
            expect(cells + "++c[next()].at.x; c[next()].at.x--; o + xs()", "nn2.0 0.0", "a call as an increment's index runs once");
            expect(cells + "function f(array<Cell>& a, int i, float v) { a[i + 1].at.x = v; a[i + 1].at.x += v; } for (int k = 0; k < 3; ++k) { f(c, 0, 5); } xs()", "1.0 10.0", "a reference parameter, in a loop");
            expect(cells + "Row r; r.set(1); r.cells[2 - w].at.z = 9; to_string(r.cells[1].at)", "(6.0, 8.0, 9.0)", "a bare field and this.field in a method");
            expect(cells + "var rows = [Row(), Row()]; rows[0 + w].cell.at.x = 5; rows[0 + w].cells[w - 1].at.x += 5; to_string(rows[1].cell.at.x) + to_string(rows[1].cells[0].at.x)", "5.06.0", "deeper, over a var");
            expect(cells + "map<string, Cell> m = {\"a\": Cell()}; m[\"a\"].at.x = 5; m[\"\" + \"a\"].at.x += 1; to_string(m[\"a\"].at.x)", "6.0", "a map's entry");
            expect(cells + "map<string, array<Cell>> m = {\"a\": [Cell(), Cell()]}; m[\"a\"][0 + w].at.x = 5; ++m[\"a\"][next()].at.x; to_string(m[\"a\"][1].at.x) + to_string(m[\"a\"][0].at.x) + o", "5.02.0n", "a map in the middle");
            expect(cells + "Cell& at(int i) { return c[i]; } at(next()).at.x = 5; at(1).at.x += 5; ++at(1).at.x; o + xs()", "n5.0 7.0", "what a call returning T& names");
            expect(cells + "var h = make_shared<Cell>(); shared_ptr<Cell> held() { return h; } held().at.x = 5; held()->at.x += 1; to_string(h.at.x)", "6.0", "an object through a handle");
            expect(cells + "array<shared_ptr<Cell>> hs = [make_shared<Cell>(), make_shared<Cell>()]; hs[0 + w].at.x = 5; hs[0 + w]->at.x += 1; to_string(hs[1].at.x) + to_string(hs[0].at.x)", "6.01.0", "handles as the elements");
            expect("string o = \"\"; class D { math::vec3 at; ~D() { o += to_string(at.x); } } make_shared<D>().at.x = 5; make_shared<D>().at.x += 6; o + \" end\"", "5.06.0 end", "a handle only the call holds: its object goes after the store");
            expect(cells + "Cell a; Cell b; (w == 1 ? a : b).at.x = 5; (w == 1 ? a : b).at.x += 1; to_string(a.at.x) + to_string(b.at.x)", "6.01.0", "the arm a conditional picks");
            expect(cells + "var swap = [&]() { c = [Cell(), Cell(), Cell()]; return 5.0; }; c[1 + w].at.x = swap(); c[1 + w].at.x += swap(); xs()", "1.0 6.0", "an array the right side assigns");
            expect(cells + "var k = c[0 + w]; c[0 + w].at.x = 5; to_string(k.at.x) + xs()", "1.01.0 5.0", "a copy keeps its value");
            expect(cells + "class Point { float x = 1; } class Pin { Point at; } var ps = [Pin(), Pin()]; ps[0 + w].at.x = 5; ps[0 + w].at.x += 1; to_string(ps[1].at.x) + to_string(ps[0].at.x)", "6.01.0", "a class's own field of the name");
            expect(cells + raised("c[1 + w].at.x = 5;"), "Array index 2 out of bounds for array of size 2", "an index out of range");
            expect(cells + raised("c[1 + w].at.x += 5;"), "Array index 2 out of bounds for array of size 2", "a compound's index out of range");
            expect(cells + raised("map<string, Cell> m; m[\"q\" + \"a\"].at.x = 5;"), "Key \"qa\" not found in map", "a key the map lacks");
            expect(cells + raised("var cut = [&]() { c.pop(); return 5.0; }; c[0 + w].at.x = cut();"), "Array index 1 out of bounds for array of size 1", "an element the right side removes");
            expect(cells + raised("make().at.x = 5;"), temporary, "a class a call gives by value");
            expect(cells + raised("make().at.x += 5;"), temporary, "a compound into one");
            expect(cells + raised("++make().at.x;"), temporary, "an increment of one");
            expect(cells + raised("Row().cells[0 + w].at.x = 5;"), temporary, "an element of a temporary's array, as c[i].cost is");
        });

        // A component is an lvalue wherever a reference binds, as in C++
        test("components_are_lvalues", [expect, raised]() {
            const std::string fns = "void f(float& a) { a = a * 10; } void g(var& a) { a = 2.7; } ";
            expect(fns + "math::vec3 v = math::vec3(1, 2, 3); f(v.y); to_string(v)", "(1.0, 20.0, 3.0)", "a reference parameter");
            expect("function k() -> string { math::vec2 v = math::vec2(1, 2); var bump = [](float& a) { a += 5; }; bump(v.x); return to_string(v); } k()", "(6.0, 2.0)", "a local of a lowered function");
            expect("math::vec3 v = math::vec3(1, 2, 3); auto& r = v.x; r = 5; r += 1; r++; to_string(v) + to_string(r)", "(7.0, 2.0, 3.0)7.0", "auto& r = v.x: stores, compound, increment");
            expect("math::vec3 v = math::vec3(1, 2, 3); float& r = v.z; v = math::vec3(0, 0, 0); r = 4; to_string(v)", "(0.0, 0.0, 4.0)", "a reference to the variable's component outlives a whole store");
            expect("math::vec2 v = math::vec2(1, 2); auto& r = v.y; v.y = 7; to_string(r)", "7.0", "a read through the reference sees the current component");
            expect("math::vec3 v = math::vec3(1, 2, 3); auto& r = cast<float&>(v.x); r = 8; to_string(v)", "(8.0, 2.0, 3.0)", "cast<float&>(v.x)");
            expect("class H { math::vec2 p = math::vec2(1, 2); } float& px(H& h) { return h.p.x; } var h = H(); auto& r = px(h); r = 5; to_string(h.p)", "(5.0, 2.0)", "a -> float& return of a component");
            expect("class H { math::vec2 p = math::vec2(1, 2); float& px() { return p.x; } } var h = H(); auto& r = h.px(); r = 5; to_string(h.p)", "(5.0, 2.0)", "a float& method returning a field's component");
            expect(fns + "class B { math::vec3 pos = math::vec3(1, 1, 1); } var b = B(); f(b.pos.x); to_string(b.pos)", "(10.0, 1.0, 1.0)", "a field's component");
            expect(fns + "class B { math::vec3 pos = math::vec3(1, 1, 1); void go() { f(pos.y); f(this.pos.z); } } var b = B(); b.go(); to_string(b.pos)", "(1.0, 10.0, 10.0)", "a bare field and this.field in a method");
            expect(fns + "array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4)]; int i = 1; f(a[i].y); f(a[0].x); to_string(a[0]) + to_string(a[1])", "(10.0, 2.0)(3.0, 40.0)", "an element of a typed vector buffer");
            expect(fns + "array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)]; int i = 0; f(a[i + 1].x); auto& r = a[i + 2].y; r = 7; auto& c = cast<float&>(a[2 - i].x); c = 9; to_string(a[1]) + to_string(a[2])", "(30.0, 4.0)(9.0, 7.0)", "components behind a computed subscript");
            expect(fns + "var b = [math::vec2(1, 2), math::vec2(3, 4)]; int j = 0; f(b[j + 1].y); to_string(b[1])", "(3.0, 40.0)", "a computed subscript of a var array");
            expect("var b = [math::vec2(1, 2)]; int j = 0; float& pick(array<math::vec2>& a, int k) { return a[k + 0].y; } auto& r = pick(b, j); r = 8; to_string(b[0])", "(1.0, 8.0)", "a -> float& return behind a computed subscript");
            expect(fns + "class S { static math::vec2 v = math::vec2(1, 2); } f(S::v.y); to_string(S::v)", "(1.0, 20.0)", "a static's component");
            expect("void h(float& c) { c = 0.5; } math::color col = math::color(1, 1, 1, 1); h(col.g); to_string(col)", "(1.0, 0.5, 1.0, 1.0)", "a color channel");
            expect(fns + "math::ivec2 q = math::ivec2(1, 1); math::ivec2 d = math::ivec2(1, 1); string a = \"\"; string b = \"\"; var f = 2.7; try { d.x = f; } catch (e) { a = e; } try { g(q.x); } catch (e) { b = e; } to_string(a == b && a != \"\" && to_string(q) == to_string(d))", "true", "a store through the reference refuses a float as v.x = value does");
        });

        test("a_compound_takes_the_value_of_a_subscript_right_side", [expect]() {
            // an element or map read arrives as a reference: every compound kernel takes its value (lowered and boxed alike)
            expect("math::vec2 p = math::vec2(1.0, 2.0); array<float> e = [0.5, 1.5]; p.x += e[1]; p.y -= e[0]; to_string(p)", "(2.5, 1.5)", "a component and a typed element");
            expect("function f() -> string { math::vec2 p = math::vec2(1.0, 2.0); array<float> e = [0.5, 1.5]; p.x += e[1]; p.y *= e[1]; return to_string(p); } f()", "(2.5, 3.0)", "a function's local");
            expect("math::vec2 p = math::vec2(1.0, 2.0); var e = [0.5, 1.5]; p.x += e[1]; to_string(p)", "(2.5, 2.0)", "an untyped element");
            expect("math::vec2 p = math::vec2(1.0, 2.0); map<string, float> m = {\"a\": 0.5}; p.x += m[\"a\"]; to_string(p)", "(1.5, 2.0)", "a map value");
            expect("math::ivec2 q = math::ivec2(1, 2); array<int> n = [3, 4]; q.x += n[1]; q.y -= n[0]; to_string(q)", "(5, -1)", "an int component");
            expect("array<math::vec2> a6 = [math::vec2(1, 2)]; array<float> e6 = [0.5, 1.5]; a6[0].x += e6[1]; to_string(a6[0])", "(2.5, 2.0)", "an element's component");
            expect("math::vec2 p = math::vec2(1.0, 2.0); array<math::vec2> d = [math::vec2(1, 1)]; p += d[0]; to_string(p)", "(2.0, 3.0)", "a whole vector");
            expect("math::vec2 p = math::vec2(1.0, 2.0); array<float> e = [0.5, 1.5]; auto& c = p.x; c += e[1]; to_string(p)", "(2.5, 2.0)", "a component reference");
        });

        test("every_copy_is_its_own_value", [expect]() {
            expect("math::vec3 a = math::vec3(1, 2, 3); var b = a; var c = [a, a]; c[1].y = 7; b.z = 9; to_string(a) + to_string(b) + to_string(c[0]) + to_string(c[1])",
                   "(1.0, 2.0, 3.0)(1.0, 2.0, 9.0)(1.0, 2.0, 3.0)(1.0, 7.0, 3.0)", "locals and elements");
            expect("math::ivec3 v = math::ivec3(1, 1, 1); var& r = v; r.y = 5; var copy = v; copy.x = 9; to_string(v) + to_string(copy)",
                   "(1, 5, 1)(9, 5, 1)", "a reference writes the named value, a copy does not");
            expect("function f() { math::vec3 v = math::vec3(1, 2, 3); var keep = [=]() { return v; }; v.x = 5; return to_string(keep()) + to_string(v); } f()",
                   "(1.0, 2.0, 3.0)(5.0, 2.0, 3.0)", "a [=] capture keeps its copy");
            expect("var m = {\"a\": math::vec3(1, 2, 3)}; var n = m; n[\"a\"].x = 9; to_string(m[\"a\"]) + to_string(n[\"a\"])",
                   "(1.0, 2.0, 3.0)(9.0, 2.0, 3.0)", "a map copy");
            expect("class P { math::ivec3 at; } var p = P(); p.at.x = 4; var q = p; q.at.x += 1; to_string(p.at) + to_string(q.at)",
                   "(4, 0, 0)(5, 0, 0)", "an instance copy");
            expect("var total = 0.0; for (int i = 0; i < 3000; i++) { math::vec3 p = math::vec3(i, 1, 2); var q = p; q.x += 1; total += q.x - p.x; } to_string(total)",
                   "3000.0", "node churn");
        });

        test("the_assignment_value_is_the_stored_component", [expect]() {
            expect("math::ivec2 p; var r = (p.x = 7); to_string(r)", "7", "int32 component");
            expect("math::vec3 v; var r = (v.x = 0.1); to_string(r)", "0.10000000149011612", "binary32 component");
            expect("math::ivec2 p; var r = p.y++; to_string(r) + to_string(p)", "0(0, 1)", "postfix yields the old value");
        });

        test("narrowing_and_overflow", [expect, raised]() {
            expect("math::vec2 v; v.x = 1e300; to_string(v.x)", "inf", "binary32 overflow is infinity");
            expect("math::vec2 v; v.y = -1e300; to_string(v.y)", "-inf", "negative infinity");
            expect(raised("math::ivec2 p; p.x = 3000000000;"), "Integer overflow: the value does not fit an int32 component", "an int32 store");
            expect(raised("math::ivec2 p = math::ivec2(2147483647, 0); p.x += 1;"), "Integer overflow: the value does not fit an int32 component", "a compound narrows the int64 sum");
            expect(raised("var q = math::ivec2(2147483647, 0) + 1;"), "Integer overflow in '+'", "vector arithmetic overflows");
            expect(raised("var q = -math::ivec2(-2147483647 - 1, 0);"), "Integer overflow in unary '-'", "negating INT32_MIN");
            expect(raised("var q = math::ivec2(1, 2) * 3000000000;"), "Integer overflow: the value does not fit an int32 component", "a scalar outside int32");
            expect(raised("math::vec2 v; v.x = 1e300; math::ivec2 p = cast<math::ivec2>(v);"), "Cannot convert float to integer: non-finite or out of range", "an infinite component does not convert");
            expect(raised("math::ivec2 p = cast<math::ivec2>(math::vec2(3e9, 0));"), "Integer overflow: the value does not fit an int32 component", "a finite component beyond int32");
            expect("math::ivec3 p = cast<math::ivec3>(math::vec3(-2.9, 2.9, -0.0)); to_string(p)", "(-2, 2, 0)", "float to int32 truncates toward zero");
            expect("math::vec2 v; v.x = 1e300; v.x -= v.x; to_string(v == v) + to_string(v != v) + to_string(v == math::vec2())", "falsetruefalse", "NaN is unequal and nonzero");
        });

        test("operators", [expect, raised]() {
            expect("to_string(math::vec3(1, 2, 3) + math::vec3(0.5, 0.5, 0.5))", "(1.5, 2.5, 3.5)", "vec + vec");
            expect("to_string(math::vec3(1, 2, 3) - math::vec3(1, 1, 1))", "(0.0, 1.0, 2.0)", "vec - vec");
            expect("to_string(math::vec3(1, 2, 3) * 2) + to_string(2 * math::vec3(1, 2, 3))", "(2.0, 4.0, 6.0)(2.0, 4.0, 6.0)", "scalar on either side");
            expect("to_string(math::vec2(3, 6) / 2) + to_string(6 / math::vec2(3, 6))", "(1.5, 3.0)(2.0, 1.0)", "division both ways");
            expect("to_string(math::vec2(1, 2) * math::vec2(3, 4))", "(3.0, 8.0)", "componentwise product");
            expect("to_string(-math::vec3(1, -2, 0))", "(-1.0, 2.0, -0.0)", "negation");
            expect("math::vec2 v = math::vec2(1, -2); math::vec2 w = +v; w.x = 9; to_string(+v) + to_string(w) + to_string(+math::ivec2(3, 4)) + to_string(+math::color(0.25, 0.5, 0.75) == math::color(0.25, 0.5, 0.75))", "(1.0, -2.0)(9.0, -2.0)(3, 4)true", "unary plus is the identity, a copy");
            expect("to_string(math::ivec2(7, -7) / 2) + to_string(math::ivec2(7, -7) % 4)", "(3, -3)(3, -3)", "int division truncates, modulo keeps the sign");
            expect("to_string(math::ivec3(1, 2, 3) * 2 + 1)", "(3, 5, 7)", "ivec arithmetic");
            expect("to_string(math::vec4(1, 2, 3, 4) * 2 - math::vec4(1, 1, 1, 1))", "(1.0, 3.0, 5.0, 7.0)", "vec4 arithmetic");
            expect("to_string(math::vec2(0.1, 0) + 0.2)", "(0.3, 0.2)", "binary32 arithmetic");
            expect("math::vec3 v = math::vec3(1, 1, 1); v += math::vec3(1, 2, 3); v *= 2; to_string(v)", "(4.0, 6.0, 8.0)", "compound on a vector");
            expect("class Body { math::vec3 pos; } var b = Body(); b.pos += math::vec3(1, 2, 3); b.pos *= 2; to_string(b.pos)", "(2.0, 4.0, 6.0)", "compound on a vector field");
            expect("`p=${math::ivec2(1, 2)}`", "p=(1, 2)", "a splice's text");
            expect(raised("var q = math::ivec2(1, 2) * 1.5;"), "Invalid operands for * operator", "ivec and float");
            expect(raised("var q = math::vec3(1, 2, 3) + math::ivec3(1, 2, 3);"), "Invalid operands for + operator", "mixed kinds");
            expect(raised("var q = math::vec2(1, 2) + math::vec3(1, 2, 3);"), "Invalid operands for + operator", "mixed dimensions");
            expect(raised("var q = math::vec2(1, 2) % 2;"), "Invalid operands for % operator", "vec modulo");
            expect("to_string(math::vec2(1, -1) / 0)", "(inf, -inf)", "float division by zero is IEEE");
            expect(raised("var q = math::ivec2(1, 1) / math::ivec2(1, 0);"), "Division by zero", "int division by zero");
            expect(raised("var q = math::ivec2(1, 1) % math::ivec2(1, 0);"), "Modulo by zero", "int modulo by zero");
            expect("to_string(math::vec2(1, 1) < math::vec2(2, 2))", "true", "lexicographic ordering");
            expect("to_string(math::ivec3(1, 1, 1) <=> math::ivec3(1, 1, 1))", "0", "spaceship equality");
        });

        test("component_wise_library", [expect, raised]() {
            expect("to_string(math::mix(math::vec2(0, 10), math::vec2(10, 20), 0.5))", "(5.0, 15.0)", "mix, float t");
            expect("to_string(math::lerp(math::vec3(0, 0, 0), math::vec3(10, 20, 40), math::vec3(0.5, 0.25, 1)))", "(5.0, 5.0, 40.0)", "lerp, per-component t");
            expect("to_string(math::mix(math::vec4(0, 0, 0, 0), math::vec4(1, 2, 3, 4), 0.5))", "(0.5, 1.0, 1.5, 2.0)", "vec4");
            expect("var m = math::mix(math::ivec2(0, 0), math::ivec2(1, 3), 0.5); to_string(m) + reflect::type_of(m)", "(0.5, 1.5)math::vec2", "ivec inputs give a vec");
            expect("to_string(math::unmix(math::vec2(0, 10), math::vec2(10, 20), math::vec2(5, 20)))", "(0.5, 1.0)", "unmix");
            expect("to_string(math::unmix(math::vec2(1, 1), math::vec2(1, 3), math::vec2(1, 2)))", "(0.0, 0.5)", "unmix over an empty range is 0");
            expect("to_string(math::mix_in(math::vec2(0, 0), math::vec2(8, 8), 0.5, 2.0)) + to_string(math::mix_out(math::vec2(0, 0), math::vec2(8, 8), 0.5, 2.0))",
                   "(2.0, 2.0)(6.0, 6.0)", "eased mixes");
            expect("to_string(math::mix_in_out(math::vec2(0, 0), math::vec2(8, 8), 0.25, 2.0)) + to_string(math::mix_out_in(math::vec2(0, 0), math::vec2(8, 8), 0.75, 2.0))",
                   "(1.0, 1.0)(5.0, 5.0)", "in-out and out-in");
            expect("to_string(math::unmix_in(math::vec2(0, 0), math::vec2(4, 4), math::vec2(1, 4), 2.0))", "(0.5, 1.0)", "unmix_in");
            expect("to_string(math::unmix_out(0.0, 4.0, 3.0, 2.0)) + to_string(math::unmix_in_out(0.0, 8.0, 2.0, 2.0)) + to_string(math::unmix_out_in(0.0, 8.0, 6.0, 2.0))",
                   "0.50.35355339059327380.8535533905932737", "the float eased unmixes");
            expect("to_string(math::remap(5.0, 0.0, 10.0, 100.0, 200.0)) + to_string(math::remap(math::vec2(0, 10), 0.0, 10.0, math::vec2(0, 0), math::vec2(1, 2)))",
                   "150.0(0.0, 2.0)", "remap");
            expect("to_string(math::remap(3.0, 1.0, 1.0, 7.0, 9.0))", "7.0", "remap over an empty range is the low end");
            expect("to_string(math::round(2.5)) + to_string(math::round(-2.5)) + to_string(math::round(math::vec2(1.4, 1.6)))", "3.0-3.0(1.0, 2.0)", "math::round (half away from zero)");
            expect("to_string(math::floor(math::vec3(1.5, -1.5, 2))) + to_string(math::ceil(math::vec2(1.2, -1.2)))", "(1.0, -2.0, 2.0)(2.0, -1.0)", "floor, ceil");
            expect("var f = math::floor(math::ivec2(3, 4)); to_string(f) + reflect::type_of(f)", "(3.0, 4.0)math::vec2", "math::floor of an ivec gives a vec");
            expect("to_string(math::abs(math::vec2(-1.5, 2))) + to_string(math::abs(math::ivec2(-3, 4)))", "(1.5, 2.0)(3, 4)", "abs keeps ivec exact");
            expect("to_string(math::min(math::vec2(1, 5), math::vec2(3, 2))) + to_string(math::max(math::ivec2(1, 5), 3))", "(1.0, 2.0)(3, 5)", "min, max, scalar broadcast");
            expect("to_string(math::clamp(math::vec3(-1, 0.5, 2), 0.0, 1.0)) + to_string(math::clamp(math::ivec2(-5, 9), math::ivec2(0, 0), math::ivec2(4, 4)))",
                   "(0.0, 0.5, 1.0)(0, 4)", "clamp");
            expect("to_string(math::clamp(5, 10, 0)) + to_string(math::clamp(20, 10, 0)) + to_string(math::clamp(math::vec2(5, 20), 10.0, 0.0)) + to_string(math::clamp(math::ivec2(5, 20), 10, 0))",
                   "100(10.0, 0.0)(10, 0)", "lo above hi: lo when the value is below lo, else hi");
            expect("var c = math::clamp(math::ivec2(-5, 9), 0.0, 4.0); to_string(c) + reflect::type_of(c)", "(0.0, 4.0)math::vec2", "a float bound gives a vec");
            expect("to_string(math::mix(0.0, 10.0, math::vec2(0.1, 0.9)))", "(1.0, 9.0)", "scalar ends, vector t");
            expect(raised("var q = math::mix(math::vec2(0, 0), math::vec3(1, 1, 1), 0.5);"), "math::mix expects vectors of the same dimensions", "dimensions must agree");
            expect(raised("var v = math::vec2(4, 9); var q = math::sqrt(v);"), "math::sqrt expects a numeric argument", "math::sqrt stays scalar");
            expect(raised("var q = math::abs(math::ivec2(-2147483647 - 1, 0));"), "Integer overflow: the value does not fit an int32 component", "abs of INT32_MIN");
            expect("function f(math::vec3 a, math::vec3 b) -> math::vec3 { math::vec3 m = math::mix(a, b, 0.5); return math::floor(m); } to_string(f(math::vec3(0, 1, 2), math::vec3(3, 4, 6)))",
                   "(1.0, 2.0, 4.0)", "typed slots take the library's vectors");
        });

        test("library_arity", [expect]() {
            // one table (math_arity_of): the lowered and boxed calls raise its text, the checker leaves the result untyped
            expect("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); for (int i = 0; i < 2; i++) { p.x += 1; } string m = \"\"; "
                   "try { var r = math::min(p); m = to_string(r); } catch (e) { m = e; } try { var r = math::clamp(p, 1.0); m += \"|\" + to_string(r); } catch (e) { m += \"|\" + e; } "
                   "try { var r = math::mix_in(p, p, 0.5); m += \"|\" + to_string(r); } catch (e) { m += \"|\" + e; } try { var r = math::normalize(p, p); m += \"|\" + to_string(r); } catch (e) { m += \"|\" + e; } var sp = p; return m + to_string(sp); } f()",
                   "math::min expects 2 arguments|math::clamp expects 3 arguments (value, lo, hi)|math:: eased mix/unmix expects 4 arguments (start, end, percent_or_value, strength)|math::normalize expects 1 argument(3.0, 2.0, 3.0)",
                   "a library call's arity");
        });

        test("color", [expect, raised]() {
            expect("to_string(math::color()) + to_string(math::color(1, 0, 0)) + to_string(math::color(0.5, 0.25, 0, 0.5)) + reflect::type_of(math::color())",
                   "(1.0, 1.0, 1.0, 1.0)(1.0, 0.0, 0.0, 1.0)(0.5, 0.25, 0.0, 0.5)math::color", "construction: opaque white by default, alpha 1 when omitted");
            expect("math::color c = math::color(0.25, 0.5, 0.75, 0.5); c.g = 0.125; c.a *= 2; to_string(c.r + c.g * 10 + c.b * 100 + c.a * 1000)",
                   "1076.5", "the r g b a channels");
            expect(raised("var c = math::color(); var q = c.x;"), "math::color has no member 'x'", "no x on a color");
            expect("function f(math::color p) -> math::color { p.r = p.r + 1; p.a -= 0.5; return p; } to_string(f(math::color()))", "(2.0, 1.0, 1.0, 0.5)", "a channel store on a parameter lands in its slot");
            expect(raised("var c = math::color(1, 2, 3, 4, 5);"), "math::color expects 0 to 4 arguments", "arity");
            expect("to_string(math::color(0.25, 0.5, 0.5, 1) * 2)", "(0.5, 1.0, 1.0, 2.0)", "arithmetic over all four channels");
            expect(raised("var q = math::color() + math::vec4(1, 1, 1, 1);"), "Invalid operands for + operator", "a color and a vec4 do not add");
            expect("to_string(math::color() == math::color(1, 1, 1, 1)) + to_string(math::color() == math::vec4(1, 1, 1, 1))", "truefalse", "a color never equals a vec4");
            expect("var c = math::color(); string m = \"\"; try { math::vec4 v = c; } catch (e) { m = e; } to_string(m.contains(\"declared math::vec4\"))", "true", "a color does not convert to a vec4");
            expect("to_json(math::color(1, 0.5, 0, 1))", "{\"$type\":\"math::color\",\"$val\":{\"r\":1.0,\"g\":0.5,\"b\":0.0,\"a\":1.0}}", "JSON channels");
            expect("var c = from_json(to_json(math::color(0.1, 0.2, 0.3, 0.4))); to_string(c) + reflect::type_of(c)", "(0.1, 0.2, 0.3, 0.4)math::color", "JSON math::round trip");
            expect("var c = from_binary(base64_decode(base64_encode(to_binary(math::color(0.1, 0.2, 0.3, 0.4))))); to_string(c)", "(0.1, 0.2, 0.3, 0.4)", "binary round trip");
            // OKLab (reference values from an independent implementation of Ottosson's transform)
            expect("var m = math::mix(math::color(1, 0, 0), math::color(0, 0, 1), 0.5); "
                   "to_string(math::abs(m.r - 0.55044109) < 1e-5 && math::abs(m.g - 0.32562068) < 1e-5 && math::abs(m.b - 0.63650066) < 1e-5 && m.a == 1.0)",
                   "true", "math::mix(red, blue, 0.5) in OKLab");
            expect("var m = math::mix(math::color(1, 1, 1), math::color(0, 0, 0), 0.5); "
                   "to_string(math::abs(m.r - 0.38857287) < 1e-5 && math::abs(m.g - m.r) < 1e-6 && math::abs(m.b - m.r) < 1e-6)",
                   "true", "math::mix(white, black, 0.5) is the perceptual mid-gray");
            expect("function near(math::color a, math::color b) -> bool { return math::abs(a.r - b.r) < 1e-5 && math::abs(a.g - b.g) < 1e-5 && math::abs(a.b - b.b) < 1e-5; } "
                   "bool ok = true; for (auto c : [math::color(1, 0, 0), math::color(0, 1, 0), math::color(0, 0, 1), math::color(0.2, 0.4, 0.6)]) { ok = ok && near(math::mix(c, c, 0.3), c); } to_string(ok)",
                   "true", "primaries round trip within 1e-5");
            expect("var r = math::color(1, 0, 0); var b = math::color(0, 0, 1); to_string(math::mix_in(r, b, 0.5, 2.0) == math::mix(r, b, 0.25)) + to_string(math::lerp(r, b, 0.5) == math::mix(r, b, 0.5))",
                   "truetrue", "the eased mixes weight OKLab");
            expect("to_string(math::mix(math::color(0, 0, 0, 0), math::color(0, 0, 0, 1), 0.25).a)", "0.25", "alpha blends linearly");
            expect("to_string(math::mix_rgb(math::color(1, 0, 0), math::color(0, 0, 1), 0.5))", "(0.5, 0.0, 0.5, 1.0)", "mix_rgb is per channel");
            expect("var m = math::mix_hsv(math::color(1, 0, 0.16666667), math::color(1, 0.16666667, 0), 0.5); to_string(math::abs(m.r - 1.0) < 1e-5 && m.g < 1e-5 && m.b < 1e-5)",
                   "true", "mix_hsv takes the shortest arc across 0/360");
            expect("var m = math::mix_hsv(math::color(0.5, 0.5, 0.5), math::color(1, 0, 0), 0.5); to_string(math::abs(m.r - 0.75) < 1e-5 && math::abs(m.g - 0.375) < 1e-5 && math::abs(m.b - 0.375) < 1e-5)",
                   "true", "an achromatic endpoint takes the other's hue");
            expect("to_string(math::mix_hsv(math::color(1, 0, 0), math::color(0, 0, 1), 0.5))", "(1.0, 0.0, 1.0, 1.0)", "red to blue through magenta");
            expect(raised("var q = math::mix(math::color(), math::color(), math::vec4(0.5, 0.5, 0.5, 0.5));"), "math::mix on colors expects (math::color, math::color, float)", "t is a float for colors");
            expect(raised("var q = math::mix(math::color(), math::vec4(), 0.5);"), "math::mix on colors expects (math::color, math::color, float)", "a color and a vector do not math::mix");
            expect(raised("var q = math::min(math::color(), math::vec4());"), "a math::color combines only with colors and scalars", "nor combine per channel");
            expect("var c = math::clamp(math::color(2, -1, 0.5, 1), 0.0, 1.0); to_string(c) + reflect::type_of(c)", "(1.0, 0.0, 0.5, 1.0)math::color", "per-channel rows keep the color");
        });

        test("geometry", [expect, raised]() {
            expect("to_string(math::dot(math::vec3(1, 2, 3), math::vec3(4, 5, 6))) + to_string(math::vec3(1, 2, 3).dot(math::vec3(4, 5, 6)))", "32.032.0", "dot, free and method");
            expect("var d = math::dot(math::ivec2(2, 3), math::ivec2(4, 5)); to_string(d) + reflect::type_of(d)", "23int", "dot of ivecs is an exact int");
            expect("to_string(math::dot(math::vec2(0.5, 1), math::ivec2(2, 3)))", "4.0", "a vec and an ivec dot as floats");
            expect("to_string(math::cross(math::vec3(1, 0, 0), math::vec3(0, 1, 0))) + to_string(math::vec3(0, 1, 0).cross(math::vec3(1, 0, 0)))", "(0.0, 0.0, 1.0)(0.0, 0.0, -1.0)", "cross");
            expect("var c = math::cross(math::ivec3(1, 2, 3), math::ivec3(4, 5, 6)); to_string(c) + reflect::type_of(c)", "(-3, 6, -3)math::ivec3", "cross of ivec3 stays exact");
            expect("to_string(math::cross(math::vec2(1, 2), math::vec2(3, 4))) + to_string(math::cross(math::ivec2(1, 2), math::ivec2(3, 4)))", "-2.0-2", "the 2D cross is a scalar");
            expect("var v = math::vec3(3, 4, 0); to_string(v.length()) + to_string(math::length_squared(v)) + to_string(math::length(v))", "5.025.05.0", "length");
            expect("var p = math::ivec2(3, 4); to_string(p.length_squared()) + reflect::type_of(p.length_squared()) + to_string(p.length())", "25int5.0", "an ivec's length_squared is exact, its length a float");
            expect("to_string(math::normalize(math::vec2(3, 4))) + to_string(math::vec2(0, -2).normalized())", "(0.6, 0.8)(0.0, -1.0)", "normalize");
            expect("to_string(math::normalize(math::vec3())) + to_string(math::vec3().normalized())", "(0.0, 0.0, 0.0)(0.0, 0.0, 0.0)", "the zero vector normalizes to zero");
            expect("var n = math::ivec2(0, 5).normalized(); to_string(n) + reflect::type_of(n)", "(0.0, 1.0)math::vec2", "normalizing an ivec gives a vec");
            expect("to_string(math::distance(math::vec2(0, 0), math::vec2(3, 4))) + to_string(math::distance_squared(math::vec2(1, 1), math::vec2(4, 5))) + to_string(math::vec2(0, 0).distance_to(math::vec2(3, 4)))",
                   "5.025.05.0", "distance over vectors");
            expect("var d = math::distance_squared(math::ivec3(1, 1, 1), math::ivec3(4, 5, 1)); to_string(d) + reflect::type_of(d) + to_string(math::distance(0, 0, 3, 4))", "25int5.0", "exact ivec distance_squared; the scalar form stays");
            expect("map<string, math::ivec3> m = {\"a\": math::ivec3(1, 2, 3)}; array<int> xs = [1]; array<math::ivec2> vs = [math::ivec2(1, 2)]; "
                   "string f(var a, var b) { xs[0] = math::distance_squared(a, b); int k = math::distance_squared(a, b); for (auto& v : vs) { v.y += math::distance_squared(m[\"a\"], math::ivec3(2, -3, 0)); } "
                   "auto d = math::distance_squared(m[\"a\"], math::ivec3(2, -3, 0)); return to_string(xs) + to_string(k) + to_string(vs) + to_string(d / 2) + to_string(math::distance_squared(a, b) / 2); } "
                   "f(math::ivec2(1, 2), math::ivec2(4, 4))",
                   "[13]13[(1, 37)]176", "of vectors whose kind only the run knows");
            expect("to_string(math::reflect(math::vec2(1, -1), math::vec2(0, 1)))", "(1.0, 1.0)", "reflect");
            expect("to_string(math::project(math::vec2(2, 3), math::vec2(4, 0))) + to_string(math::project(math::vec2(2, 3), math::vec2()))", "(2.0, 0.0)(0.0, 0.0)", "project, onto zero is zero");
            expect("to_string(math::angle_between(math::vec2(1, 0), math::vec2(0, 1))) + to_string(math::angle_between(math::vec2(1, 0), math::vec2()))", "1.57079632679489660.0", "angle_between in radians; a zero vector gives 0");
            expect("to_string(math::angle_between(math::vec3(1, 1, 1), math::vec3(2, 2, 2)) < 1e-7) + to_string(math::abs(math::angle_between(math::vec2(1, 0), math::vec2(-1, 0)) - 3.141592653589793) < 1e-12)",
                   "truetrue", "the cosine is clamped");
            expect("var p = math::perpendicular(math::ivec2(1, 2)); to_string(math::perpendicular(math::vec2(1, 2))) + to_string(p) + reflect::type_of(p)", "(-2.0, 1.0)(-2, 1)math::ivec2", "perpendicular");
            expect("var r = math::rotate(math::vec2(1, 0), 1.5707963267948966); var s = math::vec2(1, 0).rotated(3.141592653589793); "
                   "to_string(math::abs(r.x) < 1e-7 && math::abs(r.y - 1) < 1e-7 && math::abs(s.x + 1) < 1e-7 && math::abs(s.y) < 1e-7)", "true", "rotate a vec2");
            expect("var r = math::rotate(math::vec3(1, 0, 0), math::vec3(0, 0, 2), 1.5707963267948966); var s = math::vec3(0, 1, 0).rotated(math::vec3(1, 0, 0), 3.141592653589793); "
                   "to_string(math::abs(r.x) < 1e-7 && math::abs(r.y - 1) < 1e-7 && math::abs(r.z) < 1e-7 && math::abs(s.y + 1) < 1e-7 && math::abs(s.z) < 1e-6)", "true", "rotate a vec3 about an axis (Rodrigues; the axis is normalized)");
            expect("to_string(math::rotate(math::vec3(1, 2, 3), math::vec3(), 1.0)) + reflect::type_of(math::rotate(math::ivec2(1, 0), 0.5))", "(1.0, 2.0, 3.0)math::vec2", "a zero axis leaves the vector; an ivec rotates into a vec");
            expect("to_string(math::angle(math::vec2(0, 1))) + to_string(math::vec2(-1, 0).angle()) + to_string(math::angle(math::ivec2(0, -1))) + to_string(math::angle(math::vec2())) + "
                   "to_string(math::vec2(-0.0, -0.0).angle()) + to_string(math::angle(math::vec2(-1, -0.0)))", "1.57079632679489663.141592653589793-1.57079632679489660.00.03.141592653589793",
                   "angle is atan2(y, x) in (-pi, pi]; the zero vector gives 0");
            expect("var u = math::from_angle(0); var w = math::from_angle(0.0, 3); var q = math::from_angle(1.5707963267948966, 2); "
                   "to_string(u) + reflect::type_of(u) + to_string(w) + to_string(math::abs(q.x) < 1e-7 && q.y == 2.0) + to_string(math::abs(math::from_angle(0.75).angle() - 0.75) < 1e-7)",
                   "(1.0, 0.0)math::vec2(3.0, 0.0)truetrue", "from_angle is (cos, sin) scaled by the length");
            expect("var r = math::rotate_around(math::vec2(2, 1), math::vec2(1, 1), 1.5707963267948966); var s = math::ivec2(3, 0).rotated_around(math::ivec2(1, 0), 3.141592653589793); var p = math::vec2(0.1, 0.7); "
                   "to_string(math::abs(r.x - 1) < 1e-7 && math::abs(r.y - 2) < 1e-7 && math::abs(s.x + 1) < 1e-6 && math::abs(s.y) < 1e-6) + reflect::type_of(s) + to_string(p.rotated_around(p, 1.25) == p)",
                   "truemath::vec2true", "rotate_around turns a point about a pivot; ivecs give a vec2");
            expect(raised("var q = math::angle(math::vec3());"), "math::angle expects a vec2", "angle is two-dimensional");
            expect(raised("var a = \"x\"; var q = math::from_angle(a);"), "math::from_angle expects (angle) or (angle, length)", "from_angle takes numbers");
            expect(raised("var q = math::rotate_around(math::vec3(), math::vec3(), 1.0);"), "math::rotate_around expects (vec2, pivot, angle)", "rotate_around is two-dimensional");
            expect(raised("var v = math::vec2(1, 0); var q = v.rotated_around(2.0, 1.0);"), "math::rotate_around expects (vec2, pivot, angle)", "the pivot is a vec2");
            expect("array<float> turns = [0.0, 0.5, 1.0, 1.5]; array<float> out = [0.0, 0.0, 0.0, 0.0]; parallel_for (auto& t, auto& o : turns, out) { o = math::angle(math::rotate_around(math::from_angle(t, 2.0), math::vec2(1, 1), 0.25)); } "
                   "float serial = math::angle(math::rotate_around(math::from_angle(1.5, 2.0), math::vec2(1, 1), 0.25)); to_string(out[3] == serial && out[0] != out[1])", "true", "a parallel body takes the rotation set");
            expect("math::vec3 v = math::vec3(3, 4, 0); auto f = [v]() { return v.length(); }; to_string(f())", "5.0", "a method kept for later is a lambda");
            expect("function speed(math::vec3 v) -> float { return v.length(); } math::vec3 n = math::vec3(0, 3, 4).normalized(); float d = n.dot(math::vec3(0, 1, 0)); to_string(speed(math::vec3(0, 3, 4))) + to_string(d)",
                   "5.00.6000000238418579", "typed slots take the results");
            expect(raised("var q = math::dot(math::vec2(), math::vec3());"), "math::dot expects two vectors of the same dimensions", "dimensions must agree");
            expect(raised("var q = math::dot(math::color(), math::color());"), "math::dot expects two vectors of the same dimensions", "a color has no geometry");
            expect(raised("var q = math::cross(math::vec4(), math::vec4());"), "math::cross expects two vec2 or two vec3 vectors", "no 4D cross");
            expect(raised("var q = math::perpendicular(math::vec3());"), "math::perpendicular expects a vec2", "perpendicular is 2D");
            expect(raised("var q = math::rotate(math::vec3(1, 0, 0), 1.0);"), "math::rotate expects (vec2, angle) or (vec3, axis, angle)", "a vec3 rotates about an axis");
            expect(raised("var five = 5; var q = math::length(five);"), "math::length expects a vector", "a scalar has no length here");
            expect(raised("var q = math::distance(1, 2, 3);"), "math::distance expects 2 vectors or 4 arguments (x1, y1, x2, y2)", "distance arity");
            expect(raised("var v = math::vec3(); var q = v.dot();"), "'dot' expects 1 argument", "method arity");
            expect(raised("var v = math::vec3(); var q = v.rotated(1.0);"), "'rotated' expects 2 arguments (axis, angle)", "a vec3 rotates about an axis, as a method too");
            expect(raised("var v = math::vec3(); var q = v.foo();"), "math::vec3 has no member 'foo'", "an unknown method");
            expect(raised("var c = math::color(); var q = c.length();"), "math::color has no member 'length'", "no geometry methods on a color");
            expect(raised("var q = math::length_squared(math::ivec3(-2147483647 - 1, -2147483647 - 1, 0));"), "Integer overflow in '+'", "an exact sum follows the integer policy");
        });

        // the boxed interpreter is the oracle: every other configuration prints the same text
        // a row counts as lowering coverage only when it runs to a value (a row whose configurations all raise proves nothing)
        // and the lowering rewrote its body, or left that to its compile; `lowers` false marks a row about what stays boxed
        auto agree = [this, run](const std::string& src, const char* what, bool lowers = true) {
            const std::string oracle = run(src, false, true, false);
            check(oracle.rfind("ERROR: ", 0) != 0, std::string(what) + ": the program runs (" + oracle + ")");
            for (bool lowering : {true, false}) {
                for (bool proofs : {true, false}) {
                    for (bool use_vm : {false, true}) {
                        check_eq(oracle, run(src, use_vm, proofs, lowering), std::string(what) + (use_vm ? " (vm" : " (interpreter") + (proofs ? "" : ", proofs off") + (lowering ? ")" : ", boxed)"));
                    }
                }
            }
            auto e = jai::foundry::make_default_engine();
            e->set_backend(jai::backend_type::vm);
            e->aggregate_lowering(true);
            e->execution_budget(0);
            jai::stdlib::register_all(e);
            try { e->execute(src); } catch (const std::exception&) {}
            check_eq(lowers, detail::engine_access::aggregate_lowered_sites(*e) > 0, std::string(what) + (lowers ? ": the lowering rewrites the row" : ": the row stays as parsed"));
        };

        test("lowering", [expect, agree, raised, this]() {
            // statements over typed locals in a function body
            agree("function f(int a, int b) -> string { math::ivec2 c = math::ivec2(a, b); return `${c.x},${c.y}`; } f(3, 4) + f(-5, 6)", "a vector whose components are the frame's last slots");
            agree("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); math::vec3 v = math::vec3(0.5, 0.25, 2); float dt = 0.1; "
                  "for (int i = 0; i < 5; i++) { p += v * dt; v *= 0.99; p.y -= 0.01; } var sp = p; var sv = v; return to_string(sp) + to_string(sv) + to_string(p.x + v.z); } f()", "an integrator");
            agree("function f() -> string { math::vec2 p = math::vec2(1.5, -2); p = math::vec2(p.y, p.x); p = -p + p * 2; p /= 4; var sp = p; return to_string(sp); } f()", "a value that reads its target");
            agree("function f() -> string { math::vec2 p = math::vec2(1.5, -2); p *= p.x; math::vec2 q = math::vec2(3, 4); q += math::vec2(q.y, q.x); math::ivec2 r = math::ivec2(2, 3); r = math::ivec2(r.y, r.x) * r.x; "
                  "math::vec3 w = math::vec3(1, 2, 3); w = math::vec3(w.z, w.x + w.y, w.x); var sp = p; var sq = q; var sr = r; var sw = w; return to_string(sp) + to_string(sq) + to_string(sr) + to_string(sw); } f()",
                  "a store whose later components read earlier ones");
            agree("function f() -> string { math::ivec3 a = math::ivec3(7, -9, 4); a.x += 5; a.y *= -3; a.z /= 3; a = a % 4; a = a - math::ivec3(1, 1, 1); a = 2 * a; var sa = a; var na = -a; return to_string(sa) + to_string(na); } f()", "ivec rows");
            agree("function f() -> string { math::vec3 v = math::vec3(1.9, -1.9, 1e10); math::ivec3 c = math::ivec3(v.x, v.y, 0); math::vec3 w = c; math::vec3 u = math::vec3(16777217, 0.1, true); return to_string(c) + to_string(w) + to_string(u); } f()", "conversions and narrowing");
            agree("function f() -> string { math::vec4 q = math::vec4(math::vec3(1, 2, 3), 4); math::vec3 e = math::vec3(math::vec2(5, 6), 7); math::ivec2 g = math::ivec2(math::vec2(2.5, -3.5)); var sq = q; var se = e; var sg = g; return to_string(sq) + to_string(se) + to_string(sg); } f()", "extension and conversion constructors");
            agree("function f() -> string { math::vec2 a = math::vec2(0, 10); math::vec2 b = math::vec2(10, 20); math::vec2 m = math::mix(a, b, 0.25); math::vec2 l = math::lerp(a, b, math::vec2(0.5, 0.1)); "
                  "math::vec2 c = math::clamp(m, 1.0, 12.0); math::vec2 r = math::floor(l + 0.5); math::ivec2 i = math::min(math::ivec2(3, 9), math::ivec2(5, 2)); math::vec2 e = math::mix_in_out(a, b, 0.3, 2.0); "
                  "math::vec2 u = math::remap(m, 0.0, 10.0, a, b); return to_string(m) + to_string(l) + to_string(c) + to_string(r) + to_string(i) + to_string(e) + to_string(u) + to_string(math::abs(-m)); } f()", "the component-wise family");
            agree("function f() -> string { math::vec3 p = math::vec3(3, 0, 4); math::vec3 n = p.normalized(); math::vec3 z = math::vec3().normalized(); math::vec3 c = math::cross(p, math::vec3(0, 1, 0)); "
                  "float d = math::dot(p, n) + p.length() + p.length_squared() + p.distance_to(n) + math::distance_squared(p, c); return to_string(n) + to_string(z) + to_string(c) + to_string(d) + to_string(p.cross(n)); } f()", "the geometry rows");
            agree("function f() -> string { math::ivec3 a = math::ivec3(2, 3, 4); math::ivec3 b = math::ivec3(-1, 5, 2); math::ivec2 h = math::ivec2(3, -7); var d = math::dot(a, b); var c = math::cross(a, b); "
                  "var p = math::perpendicular(h); var l = a.length_squared(); var s = math::distance_squared(a, b); return to_string(d) + reflect::type_of(d) + to_string(c) + to_string(p) + to_string(l) + to_string(s) + to_string(math::cross(h, math::ivec2(1, 1))); } f()", "exact ivec geometry");
            agree("function f() -> string { math::vec3 v = math::vec3(1, -2, 0.5); math::vec3 n = math::vec3(0, 1, 0); math::vec3 axis = math::vec3(1, 1, 0.25); math::vec2 p = math::vec2(3, -1); math::ivec3 iv = math::ivec3(4, -5, 6); float t = 0.7; "
                  "math::vec3 r = math::reflect(v, n); math::vec3 j = math::project(v, axis); math::vec3 z = math::project(v, math::vec3()); math::vec2 q = math::rotate(p, t); math::vec2 q2 = p.rotated(2); "
                  "math::vec3 w = math::rotate(v, axis, t); math::vec3 w2 = v.rotated(math::vec3(), t); math::vec3 w3 = math::rotate(iv, axis, 1.25); float a = math::angle_between(v, axis) + math::angle_between(v, math::vec3()) + math::angle_between(iv, v); "
                  "return to_string(r) + to_string(j) + to_string(z) + to_string(q) + to_string(q2) + to_string(w) + to_string(w2) + to_string(w3) + to_string(a) + to_string(math::reflect(iv, n)); } f()", "reflect, project, rotate and angle_between");
            agree("function f(var d) -> string { math::vec2 p = math::vec2(3, -1); math::vec2 c = math::vec2(0.5, 2); math::ivec2 ip = math::ivec2(-4, 0); float t = 0.7; int k = 2; "
                  "float a = math::angle(p) + p.angle() + math::angle(ip) + math::angle(math::vec2()) + math::angle(p - c) + ip.angle() + math::angle(d); math::vec2 u = math::from_angle(t); math::vec2 w = math::from_angle(a, k); "
                  "math::vec2 w2 = math::from_angle(d.x, d.y); math::vec2 r = math::rotate_around(p, c, t); math::vec2 r2 = p.rotated_around(c, k); math::vec2 r3 = math::rotate_around(ip, c, a); math::vec2 r4 = ip.rotated_around(ip, t); "
                  "var r5 = math::rotate_around(d, p, t); var r6 = d.rotated_around(c, d.angle()); "
                  "return to_string(a) + to_string(u) + to_string(w) + to_string(w2) + to_string(r) + to_string(r2) + to_string(r3) + to_string(r4) + to_string(r5) + to_string(r6); } f(math::vec2(-2, -0.0))", "angle, from_angle and rotate_around");
            agree("function f() -> string { math::ivec3 big = math::ivec3(2000000000, 2000000000, 2000000000); math::vec3 n = big.normalized(); return to_string(big.length()) + to_string(n) + to_string(math::distance(big, -big)); } f()", "ivec components widen where the kernel reads doubles");
            agree("function f() -> string { math::color c = math::color(0.25, 0.5, 0.75, 0.5); c.g = 0.125; c.a *= 2; math::color m = math::mix(c, math::color(1, 0, 0), 0.5); math::color k = math::clamp(c * 3, 0.0, 1.0); "
                  "math::color r = math::mix_rgb(c, m, 0.5); var sc = c; var sm = m; var sk = k; var sr = r; return to_string(sc) + to_string(sm) + to_string(sk) + to_string(sr) + to_string(c == m); } f()", "colors lowered, OKLab boxed");
            agree("function g(math::vec3 q) -> float { float s = 0.0; for (int i = 0; i < 4; i++) { q.x += 1; s += q.x; } return s + q.length(); } to_string(g(math::vec3(1, 2, 3)))", "a parameter unpacks at entry");
            agree("function f() -> string { math::vec2 p = math::vec2(1, 2); string s = \"\"; if (p.x > 0.5) p += math::vec2(1, 1); else p.x = 0; while (p.y < 10.0) { p.y *= 2; } "
                  "switch (1) { case 1: { math::vec2 k = p * 2; s += to_string(k.x) + to_string(k.y); break; } default: break; } if (p == math::vec2(2, 12)) { s += \"eq\"; } if (p != p) { s += \"ne\"; } if (p != math::vec2()) { s += \"t\"; } var sp = p; return s + to_string(sp); } f()", "statement forms");
            agree("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); auto fn = [p]() { return p.length(); }; auto t = [&]() { p.x = 7; }; t(); var arr = [p, p + p]; return to_string(fn()) + to_string(p) + to_string(arr[1]); } f()", "escapes stay boxed");
            agree("function h(math::vec3& r) -> void { r.y = 9; } function f() -> string { math::vec3 p = math::vec3(1, 2, 3); h(p); math::vec3 q = p; q.z = 5; return to_string(p) + to_string(q); } f()", "a reference argument");
            const std::string lamp = "class Lamp { math::color light = math::color(0.5, 0.25, 0.125); math::vec2 at = math::vec2(1, 2); float k = 0.5; int n = 3; array<Lamp> more; } ";
            agree(lamp + "function f(const Lamp& o) -> string { math::color light = o.light; math::color sum = math::color(0, 0, 0); for (int i = 0; i < 3; i++) { sum += light * o.k; sum = sum + light * o.n; sum -= o.light * o.k; } return to_string(sum.r) + to_string(sum.a); } f(Lamp())", "a plain number field beside a vector local");
            agree(lamp + "function f(Lamp& o) -> math::color { return (o.light + math::color(1, 2, 3) * o.k) * o.n - o.light; } to_string(f(Lamp()))", "an expression in a body with no vector local");
            agree(lamp + "class Row { array<Lamp> lamps = [Lamp(), Lamp(), Lamp()]; function sides() -> math::vec2 { math::vec2 result; for (Lamp& l : lamps) { l.k *= 2; result += l.at * l.k; } return result; } } to_string(Row().sides())", "fields of a loop's variable");
            agree("function f(float a) -> math::color { return math::color(0.1, 0.2, 0.3) + math::color(0.4, 0.5, 0.6) * a; } to_string(f(0.5))", "constructors in an expression and no local");
            agree(lamp + "function f(Lamp& o) -> math::vec2 { return o.at * o.k; } to_string(f(Lamp()))", "one operation that makes one whole vector", false);
            // the field's class changes what it holds between two calls: the expression as written takes over
            agree("class Any { var at = math::vec2(1, 2); var k = 0.5; } function f(Any& o, math::vec2 p) -> string { math::vec2 sum = p; sum += p * o.k; sum += o.at * o.k; float a = sum.x * 100 + sum.y; return to_string(a); } "
                  "Any o; string s = f(o, math::vec2(3, 4)); o.k = 3; s += f(o, math::vec2(3, 4)); o.at = math::vec2(5, 6) ; o.k = math::vec2(2, 2); s + f(o, math::vec2(3, 4))", "var fields that change their type");
            // a call that is not the vector library takes the variable itself, whatever its name
            agree("class Probe { function dot(math::vec3& v) -> float { v.x = 9; return 1.0; } } function f() -> string { math::vec3 p = math::vec3(1, 2, 3); Probe pr = Probe(); "
                  "for (int i = 0; i < 3; i++) { p.y += 1; } pr.dot(p); p.z += 1; var sp = p; return to_string(sp); } f()", "a user method named like a vector method");   // its compile finds that the method takes p itself
            agree("class Probe { function length(math::vec3& v) -> float { v.x = 9; return 1.0; } } function f() -> string { math::vec3 p = math::vec3(1, 2, 3); var pr = Probe(); "
                  "for (int i = 0; i < 3; i++) { p.y += 1; } float l = pr.length(p); p.z += l; var sp = p; return to_string(sp); } f()", "an untyped receiver's method named like a vector method");
            agree("namespace math { function length(math::vec3& v) -> float { v.x = 9; return 2.0; } } function f() -> string { math::vec3 p = math::vec3(3, 4, 0); float l = 0.0; "
                  "for (int i = 0; i < 2; i++) { l += math::length(p); } float px = p.x; return to_string(l) + \" \" + to_string(px); } f()", "a math:: name is the library's");
            // every node kind that evaluates an expression sees the lowered components
            agree("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); for (int i = 0; i < 3; i++) { p.x += 1; } string m = \"\"; "
                  "try { import(p.x > 2.0 ? \"lowering_missing_a.jai\" : \"lowering_missing_b.jai\"); } catch (e) { m = e; } float px = p.x; return m + to_string(px); } f()", "a computed import path");
            agree("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); for (int i = 0; i < 3; i++) { p.x += 1; } string m = \"\"; "
                  "try { var r = include(p.x > 2.0 ? \"lowering_missing_a.jai\" : \"lowering_missing_b.jai\"); } catch (e) { m = e; } float px = p.x; return m + to_string(px); } f()", "a computed include path");   // its file sees the variable: it stays boxed and is read where it lies
            agree("function f() -> string { math::vec3 p = math::vec3(1, 2, 3); for (int i = 0; i < 3; i++) { p.x += 1; } auto l = [q = p.x, w = p]() { return q + w.y; }; p.x = 0; float px = p.x; return to_string(l()) + to_string(px); } f()",
                  "an init-capture");   // a lambda's init-captures read the variable: it stays boxed and is read where it lies
            agree("function f() -> string { math::vec2 a = math::vec2(1e30, 1); math::vec2 b = a * 1e30; math::vec2 z = math::vec2(0, 0) * -1.0; return to_string(b) + to_string(z) + to_string(b - b); } f()", "infinities, NaN and negative zero");
            // raising statements leave their target as it was, with the boxed texts
            expect("function f() -> string { math::ivec2 a = math::ivec2(2147483647, 5); string m = \"\"; try { a = a + math::ivec2(1, 0); } catch (e) { m = e; } return m + to_string(a); } f()",
                   "Integer overflow in '+'(2147483647, 5)", "an ivec overflow");
            expect("function f() -> string { math::ivec2 a = math::ivec2(4, 5); string m = \"\"; try { a = a / math::ivec2(2, 0); } catch (e) { m = e; } return m + to_string(a); } f()",
                   "Division by zero(4, 5)", "an ivec division by zero");
            expect("function f() -> string { math::vec2 v = math::vec2(4, 5); string m = \"\"; try { v = v / math::vec2(2, 0); } catch (e) { m = e; } return m + to_string(v); } f()",
                   "(2.0, inf)", "a vec division by zero is IEEE");
            expect("function f() -> string { math::vec3 v = math::vec3(1, 2, 3); string m = \"\"; try { v.y = \"a\"; } catch (e) { m = e; } return m + to_string(v); } f()",
                   "Cannot store a non-numeric value in a math::vec3 component(1.0, 2.0, 3.0)", "a component store's text");
            expect("[[warn_mode]] function f() -> string { math::vec3 v = math::vec3(1, 2, 3); string m = \"\"; try { var w = v.w; } catch (e) { m = e; } try { v.w = 1; } catch (e) { m += \"|\" + e; } return m; } f()",
                   "math::vec3 has no member 'w'|math::vec3 has no member 'w'", "an unknown component");
            expect("function f() -> string { math::vec3 v = math::vec3(1, 2, 3); var s = \"x\"; string m = \"\"; try { v = s; } catch (e) { m = e; } return to_string(m.contains(\"declared math::vec3\")) + to_string(v); } f()",
                   "true(1.0, 2.0, 3.0)", "a typed store's rejection names the local");
            expect("function f() -> string { math::ivec2 a = math::ivec2(1, 2); var big = 3000000000; string m = \"\"; try { a.x = big; } catch (e) { m = e; } try { a = math::ivec2(1e100, 0); } catch (e) { m += \"|\" + e; } return m + to_string(a); } f()",
                   "Integer overflow: the value does not fit an int32 component|Cannot convert float to integer: non-finite or out of range(1, 2)", "int32 narrowing texts");
            // the VM runs component slots
            auto e = jai::foundry::make_default_engine();
            e->set_backend(jai::backend_type::vm);
            e->execution_budget(0);
            std::string listings;
            e->disassembly_sink([&](const std::string& listing, const std::string&) { listings += listing; });
            e->execute("function f() -> float { math::vec3 p = math::vec3(1, 2, 3); for (int i = 0; i < 3; i++) { p += math::vec3(1, 1, 1); } return p.x; } f();");
            // the debugger's locals: component slots fold back into the source-level vector, temporaries drop
            std::vector<std::pair<std::string, script_value>> locals = {{"p", script_value(std::monostate{}, e.get())}, {"n", script_value(script_int(4), e.get())},
                {"p$x", script_value(1.0, e.get())}, {"p$y", script_value(2.5, e.get())}, {"p$z", script_value(3.0, e.get())}, {"$t0", script_value(9.0, e.get())},
                {"c$x", script_value(script_int(7), e.get())}, {"c$y", script_value(script_int(-1), e.get())}};
            jai::detail::fold_lowered_locals(locals, e.get());
            std::string shown;
            for (const auto& [name, value] : locals) { shown += name + "=" + value.to_string() + " "; }
            check_eq(std::string("p=(1.0, 2.5, 3.0) n=4 c=(7, -1) "), shown, "lowered locals fold for the debugger");
            listings.clear();
            e->execute("function g() -> float { math::vec3 v = math::vec3(1, 2, 3); math::vec3 w = math::rotate(v, math::vec3(0, 0, 1), 0.5); float a = math::angle_between(v, w); "
                       "math::vec2 d = math::from_angle(a, 2.0); math::vec2 o = math::rotate_around(d, math::vec2(1, 1), a); return w.x + a + o.angle(); } g();");
            const std::string rotate_call = "MATH " + std::to_string(static_cast<int>(jai::detail::math_fn::rotate_)) + " ";
            const std::string angle_call = "MATH " + std::to_string(static_cast<int>(jai::detail::math_fn::angle_between_)) + " ";
            bool boxed_rotation_set = false;
            for (const char* name : {"angle", "from_angle", "rotate_around"}) {
                boxed_rotation_set = boxed_rotation_set || listings.find("MATH " + std::to_string(static_cast<int>(jai::detail::math_intrinsic_from_name(name))) + " ") != std::string::npos;
            }
            check(!listings.empty() && listings.find(rotate_call) == std::string::npos && listings.find(angle_call) == std::string::npos && !boxed_rotation_set,
                  "rotate, angle_between, angle, from_angle and rotate_around run as component arithmetic, no boxed call: " + listings.substr(0, 3000));
            (void)raised;
        });

        // math::mix_rgb over lowered colors lowers per channel (a + (b - a) * t in binary64, one rounding to binary32, alpha alike): a float
        // or an int weight, a weight divided by a nonzero literal, an endpoint that is an expression; a lowered vector rebuilt as a value
        // takes the constructor's own rounding with no f32$ ahead of it; a scalar row divided by a nonzero literal lowers
        test("lowered_mix_rgb_and_rebuilt_values", [agree, this]() {
            const std::string idx = "function idx(math::color c) -> int { return math::itrunc(c.r * 255.0) * 65536 + math::itrunc(c.g * 255.0) * 256 + math::itrunc(c.b * 255.0); } ";
            const std::string mixes = "function mixes() -> string { math::color a = math::color(0.25, 0.5, 0.75, 0.5); math::color b = math::color(1, 0.125, 0, 1); string s = \"\"; "
                                      "for (int i = 0; i < 5; i++) { math::color m = math::mix_rgb(a, b, i / 4.0); math::color n = math::mix_rgb(a * 0.5, b, 2); var sm = m; var sn = n; s += to_string(sm) + to_string(sn); } "
                                      "math::color z = math::mix_rgb(a, b, -0.75); math::color q = math::mix_rgb(a, a, 1e300); var sz = z; var sq = q; return s + to_string(sz) + to_string(sq); } ";
            const std::string rebuilt = "function rebuilt() -> int { math::color a = math::color(0.1, 0.2, 0.3); int t = 0; for (int i = 0; i < 4; i++) { t += idx(a * 1.5); a.r += 0.01; } return t; } ";
            const std::string divided = "function divided() -> string { math::vec2 p = math::vec2(0.1, 0.7); for (int i = 0; i < 4; i++) { p = p * (i / 3.0) + p; } float rx = p.x; float ry = p.y; return to_string(rx) + \" \" + to_string(ry); } ";
            agree(mixes + "mixes()", "mix_rgb per channel");
            agree(idx + rebuilt + "to_string(rebuilt())", "a rebuilt value takes the constructor's rounding");
            agree(divided + "divided()", "a scalar row divided by a nonzero literal");
            auto e = jai::foundry::make_default_engine();
            e->set_backend(jai::backend_type::vm);
            e->execution_budget(0);
            jai::stdlib::register_all(e);
            std::string listings;
            e->disassembly_sink([&](const std::string& listing, const std::string&) { listings += listing; });
            e->execute(idx + mixes + rebuilt + divided + "mixes() + to_string(rebuilt()) + divided();");
            auto chunk_of = [&](const char* name) {   // a function's chunk: its header to the next one
                const size_t at = listings.find(std::string("== ") + name + " (");
                if (at == std::string::npos) { return std::string(); }
                const size_t end = listings.find("\n== ", at + 1);
                return listings.substr(at, end == std::string::npos ? std::string::npos : end - at);
            };
            const std::string divided_listing = chunk_of("divided");
            const std::string mix_call = "MATH " + std::to_string(static_cast<int>(jai::detail::math_fn::mix_rgb_)) + " ";
            const std::string vec2_call = "MATH " + std::to_string(static_cast<int>(jai::detail::math_fn::vec2_)) + " ";
            check(listings.find(mix_call) == std::string::npos, "mix_rgb runs as component arithmetic, no boxed call: " + listings.substr(0, 3000));
            check(!divided_listing.empty() && divided_listing.find(vec2_call) == std::string::npos, "the divided row runs as component arithmetic: " + divided_listing);
        });

        // a mix_rgb a call takes whole stays the kernel's call (its endpoints reboxed), a mix stored to a lowered local still runs per channel
        test("a_mix_needed_whole_stays_the_kernel_call", [agree, this]() {
            const std::string idx = "function idx(math::color c) -> int { return math::itrunc(c.r * 255.0) * 65536 + math::itrunc(c.g * 255.0) * 256 + math::itrunc(c.b * 255.0); } ";
            const std::string passed = "function passed() -> int { math::color a = math::color(1.0, 0.5, 0.25); math::color b = math::color(0.0, 0.25, 1.0); int t = 0; "
                                       "for (int i = 0; i < 6; i++) { t += idx(math::mix_rgb(a, b, i / 5.0)); math::color m = math::mix_rgb(b, a, 0.5); t -= idx(m * 0.5); } return t; } ";
            agree(idx + passed + "to_string(passed())", "a mix passed whole and a mix stored");
            auto e = jai::foundry::make_default_engine();
            e->set_backend(jai::backend_type::vm);
            e->execution_budget(0);
            jai::stdlib::register_all(e);
            std::string listings;
            e->disassembly_sink([&](const std::string& listing, const std::string&) { listings += listing; });
            e->execute(idx + passed + "passed();");
            const size_t at = listings.find("== passed (");
            const std::string listing = at == std::string::npos ? std::string() : listings.substr(at, listings.find("\n== ", at + 1) == std::string::npos ? std::string::npos : listings.find("\n== ", at + 1) - at);
            const std::string mix_call = "MATH " + std::to_string(static_cast<int>(jai::detail::math_fn::mix_rgb_)) + " ";
            size_t calls = 0;
            for (size_t p = listing.find(mix_call); p != std::string::npos; p = listing.find(mix_call, p + 1)) { ++calls; }
            check(calls >= 1 && calls <= 2, "the passed mix is one kernel call (twice where the loop keeps a guarded copy), the stored one per channel: " + listing);
        });

        // an ivec row lowers to the int64 operation, each component tested to fit int32, and a component store of a typed array element to its
        // narrowing: a value out of range takes the general form's raise
        test("lowered_ivec_loops", [expect, agree, this]() {
            agree("function f() -> string { math::ivec3 p = math::ivec3(3, -1, -4); math::ivec3 q = math::ivec3(2, 8, -2); array<int> e = [12, 34, 19, -4]; int acc = 0; "
                  "for (int i = 0; i < 4; i++) { q.z = q.z - e[i] % 5; p = p + q; acc = acc + q.x - p.x; acc = acc + p.z * 2; } var sp = p; return to_string(acc) + to_string(sp); } f()", "a component store of an element and a vector sum");
            agree("function f() -> string { math::ivec3 p = math::ivec3(7, -1, 1); math::ivec3 q = math::ivec3(6, 4, 8); array<int> e = [18, 35, 15, 31, 46, 51]; "
                  "for (int i = 0; i < 6; i++) { p = p + q; if (p.z > 20) { p.z = p.z - 17; } p.x += e[i]; } var sp = p; return to_string(sp); } f()", "a compound component store of an element");
            agree("function f() -> string { math::ivec2 a = math::ivec2(9, -7); math::ivec2 b = math::ivec2(2, 3); int k = 3; for (int i = 0; i < 5; i++) { a = a * b - a / b + a % b; a = -a + b * k - k * b; a = a / 2; } "
                  "var sa = a; return to_string(sa); } f()", "every operator, the scalar sides and a negation");
            agree("function f() -> string { math::vec2 p = math::vec2(0.5, 1.5); array<float> e = [0.25, -2.5, 4.0]; for (int i = 0; i < 3; i++) { p.y = p.y - e[i] * 0.5; p.x += e[i]; } var sp = p; return to_string(sp); } f()",
                  "a component store of a float element");
            const char* overflow_rows[][3] = {
                {"math::ivec2 a = math::ivec2(2147483600, 1); math::ivec2 b = math::ivec2(20, 0);", "a = a + b;", "Integer overflow in '+'"},
                {"math::ivec2 a = math::ivec2(-2147483600, 1); math::ivec2 b = math::ivec2(20, 0);", "a = a - b;", "Integer overflow in '-'"},
                {"math::ivec2 a = math::ivec2(70000, 1); math::ivec2 b = math::ivec2(7, 1);", "a = a * b;", "Integer overflow in '*'"},
                {"math::ivec2 a = math::ivec2(-2147483647 - 1, 4); math::ivec2 b = math::ivec2(-1, 1);", "a = a / b;", "Integer overflow in '/'"},
                {"math::ivec2 a = math::ivec2(8, 4); math::ivec2 b = math::ivec2(2, 1);", "b = b - math::ivec2(1, 0); a = a / b;", "Division by zero"},
                {"math::ivec2 a = math::ivec2(8, 4); math::ivec2 b = math::ivec2(2, 1);", "b = b - math::ivec2(1, 0); a = a % b;", "Modulo by zero"},
                {"math::ivec2 a = math::ivec2(-2147483646, 4); math::ivec2 b = math::ivec2(1, 0);", "a = a - b; a = -a; a = -a;", "Integer overflow in unary '-'"},
                {"math::ivec2 a = math::ivec2(0, 0); int k = 1000000000;", "k = k * 2; a = a * k;", "Integer overflow: the value does not fit an int32 component"},
            };
            for (const auto& row : overflow_rows) {
                const std::string src = std::string("function f() -> string { ") + row[0] + " string m = \"\"; try { for (int i = 0; i < 6; i++) { " + row[1] + " } } catch (e) { m = e; } var sa = a; return m + to_string(sa); } f()";
                agree(src, row[2]);
                for (bool use_vm : {false, true}) {
                    auto e = jai::foundry::make_default_engine();
                    e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
                    e->execution_budget(0);
                    jai::stdlib::register_all(e);
                    const std::string got = e->execute(src).to_string();
                    check(got.rfind(row[2], 0) == 0, std::string(row[2]) + (use_vm ? " (vm): " : " (interpreter): ") + got);
                }
            }
            agree("function f() -> int { math::ivec3 p = math::ivec3(3, -1, -4); math::ivec3 q = math::ivec3(2, 8, -2); array<int> e = [12, 34, 19, -4]; int acc = 0; "
                       "for (int i = 0; i < 4; i++) { q.z = q.z - e[i] % 5; p = p + q; p = -p * 2; acc = acc + p.z; } return acc; } to_string(f())", "the loop's result");
        });

        // an ivec row computes ahead of its expression: where a component does not fit int32 or a divisor is 0 the expression runs as written and raises in its own order
        test("ivec_rows_raise_as_written", [agree]() {
            for (const auto& [type, value] : std::initializer_list<std::pair<const char*, const char*>>{
                     {"ivec2", "v * i + t * 5"}, {"ivec2", "(v * i + t * 5) / 14"}, {"ivec2", "v / d + t % d"}, {"ivec2", "v % t + v / t"}, {"ivec2", "i / t - v"}, {"ivec2", "-v - t"},
                     {"ivec2", "v * (9223372036854775807 - i) + t"}, {"ivec2", "v * (4294967296 + i) + t"}, {"ivec2", "math::clamp(v * 2, 0, 255)"}, {"ivec2", "math::max(math::min(v, t), d) + math::abs(v)"},
                     {"ivec2", "math::perpendicular(v) * 2 - t"}, {"ivec3", "math::cross(w, w + ivec3(1, d, i))"}, {"ivec2", "ivec2(u / g) + v * 2"}, {"ivec2", "ivec2(i + 1, i / d) * 3 + v"},
                     {"vec2", "vec2(v * 2) / g + u / g"}, {"int", "(v * 2).dot(t) + (v + t).y"}, {"bool", "v * 2 == v + v"}, {"bool", "v + t != ivec2(d, i) * 2"},
                     {"ivec2", "ivec2(i & 7, d | 3) + v"}, {"bool", "ivec2(i ^ d, i >> 1) == v * 1"}, {"ivec2", "ivec2(i << (d & 3), 1 << i) + t"}}) {
                agree(std::string("using math::vec2, math::ivec2, math::ivec3; string f(const ivec2& v, const ivec2& t, const ivec3& w, const vec2& u, int i, int d, float g) { try { ") + type + " r = " + value + R"jai(; return to_string(r); } catch (e) { return `!${e}`; } }
string out = ""; for (int i : [3, -1, 0, 65536, 2147483647, -2147483648]) { for (int d : [2, 0, -1, 2147483647]) {
	out += f(ivec2(i, 7), ivec2(5, d), ivec3(i, 2, 3), vec2(i * 0.5, 3.0e9), i, d, d * 1.5) + "|"; } } out;)jai", value);
            }
            agree(R"jai(using math::ivec2, math::ivec3; class Box { ivec2 p = ivec2(3, 4); ivec3 q = ivec3(5, 6, 7); }
string f(Box& b, array<ivec2>& xs, int i, int d) { string s = ""; ivec2 v(i, 7);
	try { v += xs[1]; v *= i; v /= d; } catch (e) { s += `!${e}`; } s += to_string(v);
	try { v.x += i; v.y = v.x - d; v.x = -v.x; } catch (e) { s += `!${e}`; } s += to_string(v);
	try { b.p += xs[1] * i; b.p = b.p / d + 1; } catch (e) { s += `!${e}`; } s += to_string(b.p);
	try { b.p.x *= i; b.p.y = b.p.x + d; } catch (e) { s += `!${e}`; } s += to_string(b.p);
	try { xs[i & 1] -= b.p * 2; xs[0] %= d; } catch (e) { s += `!${e}`; } s += to_string(xs);
	try { b.q = b.q.cross(b.q * i + d); } catch (e) { s += `!${e}`; } return s + to_string(b.q); }
string out = ""; for (int i : [3, -1, 0, 65536, 2147483647, -2147483648]) { for (int d : [2, 0, -1, 2147483647]) {
	Box b; array<ivec2> xs = [ivec2(1, 2), ivec2(i, 9)]; out += f(b, xs, i, d) + f(b, xs, i, d) + "|"; } } out;)jai", "a store that raises leaves its target as it was");
        });

        // the component-wise family over binary32 rows runs the scalar function per component: an int among the operands widens first and the result is a float,
        // whichever operand a pick takes; the least of a pair with a NaN, a signed zero and an int past 2^53 are the boxed kernel's
        test("family_rows_with_ints", [agree]() {
            for (const char* value : {"math::clamp(u, 0, 255)", "math::min(u, i)", "math::max(i * d, u)", "math::max(v, g)", "math::min(v * 2, vec2(t) * 0.5)", "math::abs(u * -g)", "math::floor(u * g) + math::ceil(v)",
                                      "math::round(vec2(v) / 2.0) - math::round(u)", "math::mix(v, t, 0.25)", "math::lerp(u, v, i)", "math::unmix(u, t, g)", "math::remap(u, 0, i, d, g)", "math::mix_in(u, v, g, 2)",
                                      "math::clamp(u, 9007199254740993 - i, 9223372036854775807)", "math::min(u / 0.0, u * n)", "math::max(vec2(-0.0, n), vec2(0, 1))"}) {
                agree(std::string("using math::vec2, math::ivec2; string f(const ivec2& v, const ivec2& t, const vec2& u, int i, int d, float g, float n) { vec2 r = ") + value + R"jai(; vec2 s = u; s = r + s; var b = r; return to_string(b) + to_string(s) + to_string(r.x * 3); }
string out = ""; for (int i : [3, -1, 0, 65536, 2147483000]) { for (int d : [2, 0, -1, 1000003]) { out += f(ivec2(i / 3, 7), ivec2(5, d), vec2(i * 0.3, -2.5), i, d, d * 1.1, math::sqrt(-1.0)) + "|"; } } out;)jai", value);
            }
        });

        // the lowering's walks stop above the end of the stack: what nests deeper stays as written, and whoever runs it answers or says so
        test("deep_vector_sums", [this]() {
            auto e = jai::foundry::make_default_engine();
            for (const int terms : {300, 700, 1500, 3000, 12000}) {
                std::string sum = "v";
                for (int i = 1; i < terms; ++i) { sum += " + v"; }
                std::string got;
                try { got = e->execute("using math::vec3; float f(vec3 v) { vec3 r = " + sum + "; r += v; return r.x; } f(vec3(1, 2, 3));").to_string(); }
                catch (const std::exception& x) { got = x.what(); }
                check(got.rfind(std::to_string(terms + 1), 0) == 0 || got.find("esting too deep") != std::string::npos, std::to_string(terms) + " terms: " + got.substr(0, 200));
                check_eq((int64_t)4, e->execute("2 + 2").as_int(), "the engine still works");
            }
            std::string least = "o.p";
            for (int i = 0; i < 60; ++i) { least = "math::min(" + least + ", o.p + v)"; }   // a walk that asks a part twice a level would not come back
            check_eq(std::string("1.0"), e->execute("using math::vec3; class Held { vec3 p = vec3(1, 2, 3); } float f(Held& o, vec3 v) { vec3 r = " + least + "; r += v; return r.x; } Held o; f(o, vec3(0, 0, 0));").to_string());
        });

        // math::min, max, pow, atan2, fmod, hypot and the wrap family over two scalars run as one math temp (and a cell operation): an int pair stays
        // exact, a mixed pair keeps the picked operand's kind, an operand that is no number takes the kernel's text through the general op
        test("scalar_pair_rows_in_cells", [agree, this]() {
            agree("int g = 7; float h = 2.5; function f() -> string { array<int> e = [5, -3, 9, 12]; array<float> w = [0.5, -1.25, 3.0]; int s = 0; float t = 0.0; var mixed = 0; "
                  "for (int i = 0; i < 4; i++) { s = s + math::min(e[i], g) + math::max(i * 2, e[i] - 1) + math::wrap_mul(e[i], 3) + math::wrap_add(e[i], 9223372036854775807) % 5; "
                  "t = t + math::pow(w[i % 3], 2) + math::atan2(w[i % 3], h) + math::max(0, w[i % 3]); mixed = math::min(i, 1.5); } "
                  "return to_string(s) + \" \" + to_string(t) + \" \" + to_string(mixed) + reflect::type_of(mixed); } f()", "pair rows over elements, locals, globals and literals", false);
            agree("function f() -> string { int a = 9007199254740993; int b = 9007199254740992; int m = 0; for (int i = 0; i < 3; i++) { m = math::max(a, b) - math::min(b, a); } return to_string(m); } f()",
                  "an int pair compares exactly above 2^53", false);
            agree("function f() -> string { array<float> w = [5.5, -7.25, 3.0, 0.0]; array<int> e = [7, -9, 4, 0]; float t = 0.0; string z = \"\"; "
                  "for (int i = 0; i < 4; i++) { t = t + math::fmod(w[i], 2.5) + math::fmod(e[i], 3) + math::hypot(w[i], e[i]) + math::hypot(3, 4); z = to_string(math::fmod(1.0, w[3])); } "
                  "var m = \"\"; var v = 2; try { for (int i = 0; i < 3; i++) { var r = math::hypot(v, 1.5); if (i == 1) { v = \"s\"; } } } catch (er) { m = er; } "
                  "return to_string(t) + \" \" + z + \" \" + m; } f()", "fmod and hypot over elements, int and float operands, a zero divisor", false);
            agree("function f() -> string { var v = 3; float s = 0.0; string m = \"\"; try { for (int i = 0; i < 4; i++) { s = s + math::pow(v, 2); if (i == 2) { v = \"x\"; } } } catch (e) { m = e; } "
                  "var k = 1.5; int w = 0; string n = \"\"; try { for (int i = 0; i < 3; i++) { w = math::wrap_add(w, 2); if (i == 1) { w = 0; var q = math::wrap_sub(k, 1); } } } catch (e) { n = e; } "
                  "var p = 1; string o = \"\"; try { for (int i = 0; i < 3; i++) { var r = math::min(p, 4); if (i == 1) { p = \"s\"; } } } catch (e) { o = e; } return m + \"|\" + n + \"|\" + o + to_string(s); } f()",
                  "an operand that is no number raises the kernel's text", false);
            agree("function f() -> float { array<float> w = [0.5, -1.25, 3.0, 2.0]; float t = 0.0; int s = 0; for (int i = 0; i < 4; i++) { t = t + math::max(w[i], 0.0) + math::pow(w[i], 2); s = math::min(s + i, 3); t = t + math::fmod(w[i], 1.5) + math::hypot(w[i], 2.0); } return t + s; } to_string(f())", "the loop's result", false);
        });

        // A vector where it lies (a field through this, a reference or a handle, an element, a global, a chain of these) computes as its components: each
        // program reads them in every shape and prints what the boxed interpreter prints
        test("vectors_read_where_they_lie", [agree]() {
            agree(R"jai(class Body {
	math::vec3 p = math::vec3(1, 2, 3);
	math::vec3 v = math::vec3(0.1, 0.2, 0.3);
	math::ivec2 cell = math::ivec2(7, 3);
	math::color tint = math::color(0.1, 0.2, 0.3, 1.0);
	math::vec2 uv = math::vec2(0.25, 0.75);
	float mass = 2.5;
	int n = 3;
	array<math::vec3> trail = [math::vec3(1, 0, 0), math::vec3(0, 1, 0), math::vec3(0.1, 0.1, 0.1)];
	float dots() { return p.dot(v) + p.length() + v.x; }
	math::vec3 step(float dt) { return p + v * dt; }
	math::vec3 scaled() { return p * mass + v * n; }
	void advance(float dt) { p += v * dt; }
	math::vec3 cross_it() { return p.cross(v) - v.cross(p) * 0.5; }
	float mixed() { math::vec3 a = p; a += v; a = a * mass; return a.dot(p) + a.x; }
	float over_trail() { float s = 0; for (int i = 0; i < 3; ++i) { s += trail[i].dot(p) + trail[i].y; } return s; }
	math::color shade(float k) { return tint * k + tint; }
	int cells() { return cell.x * 10 + cell.y; }
	math::ivec2 grid() { return cell * 2 + math::ivec2(1, 1); }
	bool same(const Body& o) { return p == o.p && v != o.p; }
}
class Outer { Body b; Body c; math::vec3 at = math::vec3(5, 6, 7); float far() { return (b.p - c.p + at).length() + b.p.x * at.y; } }
Body g;
math::vec3 gv = math::vec3(3, 1, 4);
float change(Body& o) { o.p = math::vec3(100, 200, 300); return 1.0; }
math::vec3 changed(Body& o) { o.p = math::vec3(10, 20, 30); return math::vec3(1, 1, 1); }
int calls = 0;
Body& next(Body& o) { calls++; return o; }
float free_ref(const Body& o, float k) { return o.p.dot(o.v) * k + o.p.x; }
float free_vec(const math::vec3& a, const math::vec3& b) { return a.dot(b) + a.length() + (a - b).length_squared(); }
math::vec3 free_ret(const math::vec3& a, float k) { return a * k + a; }
float traps_order(Body& o) {
	float s = o.p.dot(changed(o));
	s += o.p.x;
	o.p = math::vec3(1, 2, 3);
	s += o.p.length() * change(o) + o.p.z;
	o.p = math::vec3(1, 2, 3);
	return s;
}
string traps_once(Body& o) {
	calls = 0;
	float a = next(o).p.dot(next(o).v);
	string r = to_string(a) + " " + to_string(calls);
	array<math::vec3> xs = [math::vec3(1, 1, 1), math::vec3(2, 2, 2), math::vec3(3, 3, 3)];
	int i = 0;
	float b = xs[i++].dot(o.v);
	return r + " " + to_string(b) + " " + to_string(i);
}
string traps_raise(array<math::vec3>& xs, shared_ptr<Body> dead, shared_ptr<Body> live) {
	string r = "";
	try { float a = xs[9].dot(dead.p); r += to_string(a); } catch (e) { r += "1:" + e; }
	try { float a = dead.p.dot(xs[9]); r += to_string(a); } catch (e) { r += " 2:" + e; }
	try { math::vec3 a = live.p + xs[7]; r += to_string(a); } catch (e) { r += " 3:" + e; }
	try { math::ivec2 a = live.cell / math::ivec2(0, 1); r += to_string(a); } catch (e) { r += " 4:" + e; }
	try { math::ivec2 a = live.cell * 2000000000; r += to_string(a); } catch (e) { r += " 5:" + e; }
	try { math::vec3 a = live.p / 0; r += to_string(a); } catch (e) { r += " 6:" + e; }
	try { math::vec3 a = live.p / (live.mass - 2.5); r += to_string(a); } catch (e) { r += " 7:" + e; }
	try { math::vec3 a = (live.p / live.n) + xs[live.n]; r += to_string(a); } catch (e) { r += " 8:" + e; }
	try { math::vec3 a = live.p * (live.n / 0) + xs[5]; r += to_string(a); } catch (e) { r += " 9:" + e; }
	try { math::vec3 a = live.p / 0.0 + dead.v; r += to_string(a); } catch (e) { r += " 10:" + e; }
	return r;
}
string traps_refs(Body& o) {
	float& rx = o.p.x;
	rx = 42.0;
	math::vec3& rp = o.p;
	rp.y += 1.5;
	string r = to_string(o.p) + to_string(rp.dot(o.v)) + to_string(rp * 2 + rx);
	auto f = [&]() { return rp.x + o.p.y + rx; };
	rx = 1.0;
	r += to_string(f());
	auto g2 = [=]() { return rp.x + rx; };
	rp = math::vec3(1, 2, 3);
	return r + to_string(g2()) + to_string(o.p);
}
string traps_round(Body& o) {
	o.p.x = 0.1; o.v.x = 0.2;
	float a = o.p.x + o.v.x;
	math::vec3 s = o.p + o.v;
	math::vec3 q = o.p * 0.1 + o.v * 0.7 - o.p / 3.0;
	string r = to_string(a) + to_string(s.x) + to_string(s.x == a) + to_string(q) + to_string(q.x);
	o.p.x = 1.0; o.v.x = 0.1;
	return r;
}
string traps_library(const Body& a, const Body& b) {
	return to_string(math::lerp(a.p, b.v, 0.3)) + to_string(math::mix(a.p, b.v, a.mass / 10)) + to_string(a.p.normalized()) + to_string(math::normalize(a.p - b.v)) +
		to_string(math::reflect(a.p, b.v)) + to_string(math::project(a.p, b.v)) + to_string(math::clamp(a.p, 1.5, 2.5)) + to_string(math::min(a.p, b.v)) + to_string(math::abs(-a.p)) +
		to_string(math::distance(a.p, b.v)) + to_string(a.p.distance_to(b.v)) + to_string(math::angle_between(a.p, b.v)) + to_string(a.uv.rotated(0.5)) + to_string(math::rotate(a.p, b.v, 0.3)) +
		to_string(math::floor(a.p * 1.7)) + to_string(math::mix_rgb(a.tint, b.tint, 0.5)) + to_string(math::vec3(a.uv, a.mass)) + to_string(math::vec3(a.p.x, a.uv.y, a.n)) + to_string(a.uv.angle()) +
		to_string(math::cross(a.uv, b.uv)) + to_string(a.cell.dot(b.cell)) + to_string(a.cell.length()) + to_string(a.tint.r + a.tint.a) + to_string(a.p.x * a.p.y - a.p.z);
}
string traps_loop(Outer& o) {
	string r = "";
	array<math::vec3> pts = [o.at, o.b.p, o.c.v];
	for (math::vec3 q : pts) { r += to_string(q.dot(o.at)); }
	for (math::vec3 q : o.b.trail) { q *= 2; r += to_string(q) + to_string(q.x); }
	for (const math::vec3& q : o.b.trail) { r += to_string(q.length() + q.y); }
	for (math::vec3& q : o.b.trail) { q += o.at * 0.5; q.x -= 1; }
	r += to_string(o.b.trail);
	for (int i = 0; i < 3; ++i) { pts[i] = pts[i] + o.at; pts[i] += o.b.v * 0.1; pts[i].x += 1; }
	pts[0] = pts[1];
	r += to_string(pts);
	while (o.b.p.length() < 50) { o.b.p *= 1.5; }
	r += to_string(o.b.p);
	o.b.p = math::vec3(1, 2, 3);
	for (int i = 0; o.b.p.x + i < 4; ++i) { r += to_string(i); }
	if (o.b.p.dot(o.b.p) > 13.9 && o.b.p.dot(o.b.p) < 14.1) { r += "in"; }
	math::vec3 w = o.b.p.x > 0 ? o.b.p + o.at : o.at;
	return r + to_string(w);
}
class Derived : Body { math::vec3 extra = math::vec3(9, 9, 9); float d() { return extra.dot(p) + super::dots(); } }
string traps_var(var v, var o) {
	return to_string(v.dot(o.p)) + to_string(o.p + v) + to_string(o.p.x * 2) + to_string(v.x);
}
string traps_global() { return to_string(gv.dot(g.p)) + to_string(gv * 2 - g.p) + to_string(g.p.length() + gv.x); }
string traps_int(Body& o) {
	math::ivec2 c = o.cell;
	c += o.cell; c.x -= 3;
	int k = o.cell.x + c.y;
	math::vec2 f = o.cell;
	return to_string(c) + to_string(k) + to_string(f * 0.5) + to_string(o.cell % 4) + to_string(-o.cell) + to_string(o.cell / 2) + to_string(o.cell + 1);
}
Body b1; Outer out1; Derived d1;
Body b2; b2.p = math::vec3(-0.5, 0.25, 8); b2.v = math::vec3(0.3, -0.7, 0.9); b2.tint = math::color(0.9, 0.5, 0.1, 0.5);
string out = "";
for (int round = 0; round < 3; ++round) {
	string all = "";
	all += to_string(b1.dots()) + to_string(b1.step(0.5)) + to_string(b1.scaled()) + to_string(b1.cross_it()) + to_string(b1.mixed()) + to_string(b1.over_trail()) + to_string(b1.shade(0.3)) + to_string(b1.cells()) + to_string(b1.grid()) + to_string(b1.same(b2)) + to_string(b1.same(b1)) + "\n";
	b1.advance(0.01);
	all += to_string(out1.far()) + to_string(free_ref(b1, 0.5)) + to_string(free_vec(b1.p, b2.v)) + to_string(free_ret(b1.p, 0.3)) + to_string(free_vec(math::vec3(1, 2, 3), gv)) + "\n";
	all += to_string(traps_order(b2)) + "\n" + traps_once(b2) + "\n";
	array<math::vec3> two = [math::vec3(1, 2, 3)];
	all += traps_raise(two, null, make_shared<Body>()) + "\n";
	all += traps_refs(b2) + "\n" + traps_round(b2) + "\n" + traps_library(b1, b2) + "\n" + traps_loop(out1) + "\n" + to_string(d1.d()) + traps_var(math::vec3(1, 2, 3), b1) + traps_global() + traps_int(b1) + "\n";
	out += all;
}
out)jai", "fields, references, elements, globals, loops and the traps between a read and its use");
            agree(R"jai(class Ball { math::vec3 p = math::vec3(1, 2, 3); math::vec3 v = math::vec3(0.5, 0.25, 0.125); math::color tint = math::color(0.2, 0.4, 0.6, 1); float r = 1.5; int n = 2; var any = 0;
	Ball() {}
	Ball(int i) { p = math::vec3(i, i * 0.5, i * 0.25); v = p * 0.1; any = p; }
	float size() { return p.length() + r; }
	math::vec3& where() { return p; }
	math::vec3& at() { return p; }
}
class Solid { math::vec3 p = math::vec3(2, 1, 0.5); math::vec3 v = math::vec3(0.2, 0.1, 0.05); array<math::vec3> ring = [math::vec3(1, 1, 1), math::vec3(2, 0, 1)]; float reach(const math::vec3& q) { return (q - p).length() + q.dot(v) + ring[1].x * q.dot(ring[0]) + (ring[1] * q.x - p).x; } }
class Holder { shared_ptr<Ball> ball = make_shared<Ball>(3); array<Ball> balls = [Ball(1), Ball(2), Ball(3)]; map<string, Ball> named = {"a": Ball(4), "b": Ball(5)}; map<string, math::vec3> ways = {"x": math::vec3(1, 0, 0), "y": math::vec3(0, 1, 0)};
	array<array<math::vec3>> rows = [[math::vec3(1, 1, 1), math::vec3(2, 2, 2)], [math::vec3(3, 3, 3)]];
	static math::vec3 up = math::vec3(0, 1, 0);
	float all(int i) {
		float s = ball.p.dot(ball.v) + ball->p.x + balls[i].p.dot(up) + balls[i].v.length() + (balls[i].p - ball.p).length_squared();
		s += named["a"].p.dot(ways["x"]) + (ways["y"] * 2 + named["b"].v).x;
		s += rows[0][i % 2].dot(rows[1][0]) + rows[1][0].z;
		return s;
	}
}
namespace space { math::vec3 origin = math::vec3(7, 8, 9); class Ray { math::vec3 from = math::vec3(1, 1, 1); math::vec3 way = math::vec3(0, 0, 1); math::vec3 at(float t) { return from + way * t; } } float far(const Ray& r) { return (r.from - origin).length() + r.at(2.0).z + origin.x; } }
string refs(Holder& h) {
	string r = "";
	math::vec3& w = h.ball.where();
	w += h.balls[0].p; r += to_string(h.ball.p) + to_string(w.dot(h.ball.v));
	const math::vec3& c = h.ball.at(); r += to_string(c * 2) + to_string(c.x + c.length());
	math::vec3& e = h.rows[0][1]; e.y = 9; r += to_string(e.dot(h.rows[0][0])) + to_string(h.rows[0][1] - e);
	h.rows[0].push(math::vec3(4, 4, 4)); r += to_string(e + h.rows[0][2]);
	Ball& b = h.balls[2]; b.p = b.v * 3; r += to_string(b.p.dot(b.v)) + to_string(b.size());
	float& y = b.p.y; y = 5; r += to_string(b.p) + to_string((b.p + b.v).y);
	auto q = b.p; q += b.v; r += to_string(q) + to_string(b.p);
	var u = b.p; u += b.v; r += to_string(u) + to_string(u.dot(b.p)) + to_string(b.p.dot(u));
	return r;
}
string anyones(var o, var xs, Ball& b) {
	string r = to_string(o.p.dot(b.p)) + to_string(o.any) + to_string(b.any) + to_string(xs[0] + b.p) + to_string(xs[1]) + to_string(b.p + xs[0]);
	b.any = b.p + b.v; r += to_string(b.any) + to_string(b.any.x);
	b.any = 5; r += to_string(b.p * b.any);
	b.any = math::vec3(1, 0, 0); r += to_string(b.p.cross(b.any));
	return r;
}
string many(const Ball& a, const Ball& b) {
	math::vec3 d = a.p - b.p; float l = d.length(); math::vec3 n = l > 0 ? d / l : a.v;
	math::vec3 m = (a.p + b.p) * 0.5 + a.v.cross(b.v) - n * (a.v.dot(n) - b.v.dot(n));
	math::color c = a.tint * 0.5 + b.tint * 0.5; c.a = 1; c.r += a.tint.g * b.r;
	bool near = (a.p - b.p).length() < a.r + b.r && a.p.x < b.p.x;
	math::vec3 pick = near ? a.p : b.p + a.v;
	if (a.p == b.p || a.v != b.v) { pick = -pick; }
	switch (a.n) { case 2: pick *= a.n; break; default: pick = b.p; }
	return to_string(d) + to_string(n) + to_string(m) + to_string(c) + to_string(near) + to_string(pick);
}
coroutine float steps(Ball b) { for (int i = 0; i < 3; ++i) { yield b.p.dot(b.v) + b.p.x; b.p += b.v; math::vec3 q = b.p * 2 - b.v; yield q.length(); } }
string lambdas(Ball& b) {
	math::vec3 k = b.p + b.v;
	auto f = [&](float t) { return b.p.dot(k) * t + (k - b.p).x; };
	auto g = [=]() { return k.dot(b.p) + b.v.y; };
	k.x += 1; b.p.y += 1;
	return to_string(f(2.0)) + to_string(g());
}
string gone(Holder& h) {
	string r = "";
	try { r += to_string(h.balls[7].p.dot(h.ball.p)); } catch (e) { r += e; }
	try { r += to_string(h.named["zz"].p.dot(h.ball.p)); } catch (e) { r += e; }
	try { r += to_string(h.rows[1][4] + h.ball.p); } catch (e) { r += e; }
	try { r += to_string(h.ball.p + h.rows[-1][0]); } catch (e) { r += e; }
	shared_ptr<Ball> none; 
	try { r += to_string(h.ball.p.dot(none.p)); } catch (e) { r += e; }
	try { r += to_string(none.v * h.ball.r); } catch (e) { r += e; }
	return r;
}
string shared_out(Holder& h) {
	array<math::vec3> out = []; for (int i = 0; i < 64; ++i) { out.push(math::vec3(i, 1, 2)); }
	array<float> sums = []; sums.resize(64);
	Solid b;
	parallel_for (int i = 0; i < 64; ++i) {
		math::vec3 q = out[i] * 0.5 + b.p;
		out[i] = q + b.v * i;
		sums[i] = q.dot(b.p) + b.v.x + out[i].length() + b.reach(out[i]) + q.dot(b.ring[i % 2]);
	}
	return to_string(out[5]) + to_string(out[63]) + to_string(sums[7]) + to_string(sums[63]);
}
Holder h;
string out = "";
for (int round = 0; round < 3; ++round) {
	Holder fresh; Ball one(2); Ball two(3); two.p.z = 9; two.r = 40;
	string all = to_string(fresh.all(round % 3)) + to_string(h.all(1)) + "\n" + refs(fresh) + "\n";
	all += anyones(one, [math::vec3(1, 2, 3), 5], two) + "\n" + many(one, two) + many(two, one) + many(one, one) + "\n";
	space::Ray ray; ray.way = math::vec3(0.5, 0.5, 0.5); all += to_string(space::far(ray)) + to_string(ray.at(round)) + "\n";
	for (float s : steps(one)) { all += to_string(s) + " "; }
	all += lambdas(two) + "\n" + gone(fresh) + "\n" + shared_out(fresh) + "\n";
	out += all;
}
out)jai", "handles, maps, arrays of arrays, namespaces, coroutines, lambdas, parallel bodies and what is missing");
        });

        test("vector_reads_keep_order_and_texts", [expect, agree, this]() {
            const std::string body = "class Body { math::vec3 p = math::vec3(1, 2, 3); math::vec3 v = math::vec3(4, 5, 6); math::ivec2 c = math::ivec2(7, 0); int n = 0; } ";
            const auto text = [](const std::string& params, const std::string& e) { return "string f(" + params + ") { try { return to_string(" + e + "); } catch (x) { return x; } } "; };
            // two operands that both fail raise the first one's text
            expect(body + text("array<math::vec3>& xs, shared_ptr<Body> o", "xs[9].dot(o.p)") + "array<math::vec3> xs = [math::vec3()]; f(xs, null)", "Array index 9 out of bounds for array of size 1", "an element, then a null handle");
            expect(body + text("array<math::vec3>& xs, shared_ptr<Body> o", "o.p.dot(xs[9])") + "array<math::vec3> xs = [math::vec3()]; f(xs, null)", "Cannot access 'p' on null ('o' is null)", "a null handle, then an element");
            expect(body + text("Body& o, array<math::vec3>& xs", "o.c / o.c + math::ivec2(xs[3])") + "Body o; array<math::vec3> xs = [math::vec3()]; f(o, xs)", "Division by zero", "a zero divisor, then an element out of range");
            expect(body + text("Body& o, array<math::vec3>& xs", "math::ivec2(xs[3].x, 0) + o.c / o.c") + "Body o; array<math::vec3> xs = [math::vec3()]; f(o, xs)", "Array index 3 out of bounds for array of size 1", "an element out of range, then a zero divisor");
            expect(body + text("Body& o, array<math::vec3>& xs", "o.p * (1 / o.n) + xs[3]") + "Body o; array<math::vec3> xs = [math::vec3()]; f(o, xs)", "Division by zero", "an int divided by zero, then an element");
            expect(body + text("Body& o", "o.c * 2000000000") + "Body o; f(o)", "Integer overflow in '*'", "an ivec overflow");
            // the operand after a call reads what the call left, each side runs once, and a failure keeps what ran ahead of it
            expect(body + "math::vec3 move(Body& o) { o.p = math::vec3(10, 20, 30); return math::vec3(1, 1, 1); } string f(Body& o) { return to_string(o.p.dot(move(o))); } Body o; f(o)", "60.0", "a receiver and an argument that writes it");
            expect(body + "int calls = 0; Body& next(Body& o) { ++calls; return o; } string f(Body& o) { return to_string(next(o).p.dot(next(o).v)) + \" \" + to_string(calls); } Body o; f(o)", "32.0 2", "what a call names is asked once");
            expect("string f(array<math::vec3>& xs, math::vec3 v) { int i = 0; float a = xs[i++].dot(v); return to_string(a) + \" \" + to_string(i); } array<math::vec3> xs = [math::vec3(1, 2, 3), math::vec3()]; f(xs, math::vec3(1, 1, 1))", "6.0 1", "an index that counts");
            expect("string log = \"\"; int at(int i) { log += to_string(i); return i; } string f(array<math::vec3>& xs) { try { math::vec3 r = xs[at(0)] + xs[at(7)]; return to_string(r); } catch (e) { return e + \" \" + log; } } array<math::vec3> xs = [math::vec3()]; f(xs)",
                   "Array index 7 out of bounds for array of size 1 07", "a failing operand after one with an effect");
            // references stay places, a component rounds to binary32 where it is stored
            expect(body + "string f(Body& o) { float& r = o.p.x; math::vec3& w = o.p; r = 9; float a = w.dot(o.v); w.x = 1; auto g = [&]() { return r + w.y + o.p.z; }; o.p.z = 7; return to_string(a) + \" \" + to_string(g()); } Body o; f(o)", "64.0 10.0", "float& into a field, a T& to it and a [&]");
            expect("class P { math::vec2 a = math::vec2(0.1, 0.2); math::vec2 b = math::vec2(0.7, 0.3); } string f(P& p) { float s = p.a.x + p.b.x; math::vec2 t = p.a + p.b; return to_string(s == t.x) + to_string(t) + to_string(s); } P p; f(p)", "false(0.8, 0.5)0.7999999895691872", "an operator's component rounds, a sum of two components does not");
        });

        test("vector_reads_across_reloads_and_bites", [this]() {
            const std::string uses = "string f(P& o, array<P>& os) { math::K q = o.p * 2 + o.p; q += os[1].p; return to_string(o.p.dot(q)) + to_string(o.p.x + os[0].p.y) + to_string(q) + to_string(o.p == q); } "
                                     "string g(P& o) { string s = \"\"; for (int i = 0; i < 20; ++i) { math::K q = o.p * i; s = to_string(q.length() + o.p.x); } return s; } string h(P& o) { for (int i = 0; i < 9; ++i) { o.p = o.p * 0.5 + o.p; o.p += o.p * 0.25; } return to_string(o.p); } P o; array<P> os = [P(), P()]; ";
            const auto kind = [](std::string src, const std::string& k) { for (size_t at; (at = src.find("math::K")) != std::string::npos;) { src.replace(at, 7, k); } return src; };
            const auto results = [&](bool use_vm, bool lowering, bool trusted) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
                e->aggregate_lowering(lowering);
                e->execution_budget(0);
                jai::stdlib::register_all(e);
                std::string out;
                const auto step = [&](const std::string& src) {
                    try {
                        if (trusted) { auto bite = e->jaibite(src); auto again = e->jaibite_load_bytes(bite.save_bytes()); out += again.execute().to_string(); }
                        else { out += e->execute(src).to_string(); }
                    } catch (const std::exception& ex) { out += std::string("ERROR: ") + ex.what(); }
                    out += "\n";
                };
                step("class P { math::vec3 p = math::vec3(1, 2, 3); } " + kind(uses, "math::vec3") + "f(o, os) + g(o) + h(o)");
                step("class P { math::vec3 p = math::vec3(4, 5, 6); int more = 1; } f(o, os) + g(o) + h(o)");
                step("class P { math::ivec3 p = math::ivec3(1, 2, 3); } o = P(); os = [P(), P()]; f(o, os) + g(o) + h(o)");
                step("class P { math::vec2 p = math::vec2(1, 2); } o = P(); os = [P(), P()]; f(o, os) + g(o) + h(o)");
                step("class P { float p = 2; } o = P(); os = [P(), P()]; f(o, os)");
                step("class P { var p = math::vec3(1, 1, 1); } o = P(); os = [P(), P()]; f(o, os) + g(o) + h(o)");
                step("class P { math::vec3 _p = math::vec3(3, 3, 3); math::vec3 _get_p() { return _p * 2; } } o = P(); os = [P(), P()]; f(o, os) + g(o) + h(o)");
                return out;
            };
            const std::string oracle = results(false, false, false);
            check(oracle.starts_with("56.03.0(4.0, 8.0, 12.0)"), "the first program runs: " + oracle);
            for (bool use_vm : {false, true}) {
                for (bool lowering : {false, true}) {
                    for (bool trusted : {false, true}) {
                        check_eq(oracle, results(use_vm, lowering, trusted), std::string(use_vm ? "vm" : "interpreter") + (lowering ? "" : ", boxed") + (trusted ? ", from a saved bite" : ""));
                    }
                }
            }
        });

        test("vectors_handed_to_calls", [agree]() {
            const std::string shared = R"(using math::vec2; using math::ivec2; float sum(vec2 v) { v.x += 1.0; return v.x + v.y; } void bump(vec2& v) { v.x += 1.0; v.y *= 2.0; } void add(float& f) { f += 0.1; }
                float len(const vec2& v) { return v.x * v.x + v.y * v.y; } vec2& larger(vec2& a, vec2& b) { if (a.x > b.x) { return a; } return b; } float num(float a, float b) { return a * 2.0 + b; }
                class Field { float k = 3.0; array<vec2> kept; float at(vec2 p) { return p.x * k + p.y; } void push(vec2& p) { p.x -= 1.0; } float near(const vec2& p) { return p.y * k; } static float fixed(vec2 p) { return p.x - p.y; } void note(vec2 p) { kept.push(p); } }
                class Wide : Field { float at(vec2 p) override { return p.x + 1000.0; } } )";
            const auto loop = [&](const char* body, const char* before = "") {
                return shared + "string f(int n) { string out = \"\"; " + before + " for (int i = 0; i < n; ++i) { vec2 p = vec2(i, 0.5) + vec2(0.25, 0.1); " + body + " out += `${p.x} ${p.y} `; } return out; } f(3) + f(3)";
            };
            agree(loop("float d = sum(p) + p.x; d += len(p) + num(p.x, p.y); out += to_string(d);"), "by value, const T& and components");
            agree(loop("bump(p); add(p.y); out += to_string(sum(p));"), "a T& writes the caller's local, whole and one component");
            agree(loop("vec2 q = p * 2.0; const vec2& r = larger(p, q); vec2& s = larger(q, p); s.x = 9.0; out += to_string(r.x + sum(p) + q.y);"), "a callee that hands its T& back");
            agree(shared + "string which(vec2 v) { return `value ${v.x} `; } string which(ivec2& c) { c.y += 5; return `ref ${c.y} `; } "
                  "string f(int n) { string out = \"\"; for (int i = 0; i < n; ++i) { vec2 p = vec2(i, 1) * 1.5; ivec2 c = ivec2(i, 3) + ivec2(1, 1); out += which(p) + which(c) + `${p.x} ${c.x} ${c.y} `; } return out; } f(3)", "overloads by value and by T&");
            agree(shared + "class Scene { Field field; shared_ptr<Field> other = make_shared<Wide>(); float inner(vec2 p) { return p.x * p.y; } "
                  "float all(vec2 from, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = from + vec2(i, 0.5); p.y += p.x; r += field.at(p) + other.at(p) * p.x; vec2 q = p * 0.5; r += inner(q) + q.x + q.y; "
                  "vec2 s = p + q; r += Field::fixed(s) + s.x + field.near(s) + s.y + s.x; field.push(s); r += s.x; } return r; } } Scene w; Field g; shared_ptr<Field> h = make_shared<Wide>(); "
                  "float outside(int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = vec2(i, 0.5) * 1.5; r += g.at(p) + p.x + p.y; vec2 q = p + p; r += h.at(q) * q.x + q.y; g.push(q); r += q.x; } return r; } "
                  "to_string(w.all(vec2(0.1, 0.2), 5)) + to_string(outside(4))", "methods on a field, a handle, a global and by a bare name");
            agree(loop("list.push(p); named[\"a\"] = p; g.note(p); p.x = -1.0; out += `${list.back()} ${named[\"a\"]} ${g.kept.size()} `;", "array<vec2> list; map<string, vec2> named; Field g;"), "a container keeps what it was given");
            agree(shared + "coroutine float walk(vec2 at) { for (int i = 0; i < 2; ++i) { yield at.x + at.y * i; } return 0.0; } "
                  "string f(int n) { string out = \"\"; for (int i = 0; i < n; ++i) { vec2 p = vec2(i, 1) * 1.5; auto w = walk(p); p.x = 50.0; for (float f : w) { out += `${f} `; } out += `${p.x} ${p.y} `; } return out; } f(3)", "a coroutine");
            agree(shared + "array<float> f() { array<int> at = [0, 1, 2, 3, 4, 5, 6, 7]; array<float> out; out.resize(8); Field g; parallel_for (int i : at) { vec2 p = vec2(i, 0.5) * 0.5; vec2 q = p + p; bump(q); out[i] = sum(p) + p.x + p.y + len(q) + q.x + q.y + g.at(p); } return out; } "
                  "class Made { vec2 a; float b = 0.0; Made(vec2 from) { vec2 q = from * 2.0; q.x += q.y; a = q; b = sum(q) + q.x; } } array<float> g() { array<int> at = [0, 1, 2, 3]; array<float> out; out.resize(4); parallel_for (int i : at) { Made m = Made(vec2(i, 1)); out[i] = m.b + m.a.y; } return out; } "
                  "to_string(f()) + to_string(g())", "a parallel body, and a constructor that compiles in one");
            agree(shared + "void refuse(vec2 v) { if (v.x > 1.0) { throw `too far ${v.x} `; } } void taken(vec2& v) { v.y += 7.0; if (v.x > 1.0) { throw \"taken \"; } } "
                  "string f() { string out = \"\"; for (int i = 0; i < 3; ++i) { vec2 p = vec2(i, 1) * 1.5; try { refuse(p); } catch (e) { out += `${e} ${p.x} ${p.y} `; } try { taken(p); } catch (e) { out += e; } out += `${p.x} ${p.y} `; } return out; } f()", "a raise inside the call");
        });

        // a loop that runs on code compiled while its callees took values, when they come to take a T&, and back
        test("a_reload_turns_a_parameter_into_a_reference_under_a_running_loop", [this]() {
            const std::string values = "using math::vec2; float take(vec2 p) { p.x += 100.0; return p.x + p.y; } float num(float v) { v += 0.1; return v; } float both(vec2 a, float b) { a.y += 1.0; b += 1.0; return a.y + b; } "
                                       "class Scene { float k = 2.0; float dist(vec2 p) { p.y += 10000.0; return p.x * k; } } void fails(vec2 p) { p.x = 77.0; throw \"raised\"; } vec2 back(vec2 p) { return p; }";
            const std::string writes = "using math::vec2; float take(vec2& p) { p.x += 100.0; for (int i = 0; i < 2; ++i) { p.y += 0.1; } return p.x + p.y; } float num(float& v) { v += 0.1; return v; } float both(vec2& a, float& b) { a.y += 1.0; b += 1.0; return a.y + b; } "
                                       "class Scene { float k = 2.0; float dist(vec2& p) { p.y += 10000.0; return p.x * k; } } void fails(vec2& p) { p.x = 77.0; throw \"raised\"; } vec2 back(vec2& p) { p.x += 5.0; return p; }";
            const std::string loops = R"(using math::vec2; Scene scene; string f() { string out = ""; int i = 0; while (true) { vec2 p = vec2(i, 0.5) + vec2(0.25, 0.25); turn(i);
                    float d = p.x + take(p) + p.x; d = d * 2.0 + p.y * num(p.y) + p.y; out += `${d} ${p.x} ${p.y}|`; vec2 q = p * 0.5; d = num(q.y) + q.x + q.y; out += `${d}|`; vec2 r = p + q; d = both(r, r.y) + r.x + r.y; out += `${d}|`;
                    vec2 s = r + q; d = scene.dist(s) + s.x + s.y; out += `${d}|`; vec2 t = s * 2.0; try { fails(t); } catch (e) { out += e; } out += `${t.x} ${t.y}|`; vec2 u = t - s; vec2 w = back(u); out += `${w.x} ${u.x} ${u.y}\n`;
                    if (++i == 8) { break; } } return out; } )";
            const auto run_it = [&](jai::backend_type backend, bool lowering) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(backend);
                e->aggregate_lowering(lowering);
                e->execution_budget(0);
                jai::stdlib::register_all(e);
                jai::engine* const eng = e.get();
                e->add_function("turn", [eng, &values, &writes](int i) { if (i == 2 || i == 6) { eng->execute(writes); } else if (i == 4) { eng->execute(values); } });
                e->execute(values);   // a unit of its own, which `turn` runs again
                e->execute(loops);
                try { return e->execute("f()").to_string() + e->execute("f()").to_string(); } catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
            };
            const std::string oracle = run_it(jai::backend_type::interpreter, false);
            check(oracle.find("ERROR") == std::string::npos, "the loops run to their end: " + oracle);
            check_eq(oracle, run_it(jai::backend_type::vm, true), "vm");
            check_eq(oracle, run_it(jai::backend_type::vm, false), "vm, boxed");
        });

        // ... and where the reference the new body takes may outlive the call, the running loop's call raises, its next one binds the local
        test("a_reload_to_a_callee_that_keeps_its_reference_raises_under_a_running_loop", [this]() {
            const auto run_it = [&](const std::string& written) {
                auto e = jai::foundry::make_default_engine();
                e->set_backend(jai::backend_type::vm);
                e->execution_budget(0);
                jai::stdlib::register_all(e);
                e->add_function("turn", [eng = e.get(), &written](int i) { if (i == 1) { eng->execute("using math::vec2; " + written); } });
                e->execute("using math::vec2; vec2 step(vec2 p) { return p; } string f(int from) { string out = \"\"; for (int i = from; i < from + 3; ++i) { vec2 p = vec2(i, 0.5) * 2.0; turn(i); try { vec2 q = step(p); out += `${q.x} `; } catch (e) { out += `${e} `; } out += `${p.x} ${p.y} ${p.x + p.y}|`; } return out; }");
                const std::string running = e->execute("f(0)").to_string();
                return running + e->execute("f(3)").to_string();
            };
            const std::string refused = "Cannot pass non-lvalue to reference parameter 'p' of 'step' ";
            check_eq("0.0 0.0 1.0 1.0|" + refused + "2.0 1.0 3.0|" + refused + "4.0 1.0 5.0|7.0 7.0 1.0 8.0|9.0 9.0 1.0 10.0|11.0 11.0 1.0 12.0|", run_it("vec2& step(vec2& p) { p.x += 1.0; return p; }"), "returned");
            check_eq("0.0 0.0 1.0 1.0|" + refused + "2.0 1.0 3.0|" + refused + "4.0 1.0 5.0|7.0 7.0 1.0 8.0|9.0 9.0 1.0 10.0|11.0 11.0 1.0 12.0|", run_it("vec2 step(vec2& p) { auto add = [&]() { p.x += 1.0; }; add(); return p; }"), "captured");
        });

        test("vector_reads_in_a_large_frame", [agree]() {
            std::string locals, sum = "0";
            for (int i = 0; i < 300; ++i) { locals += "int n" + std::to_string(i) + " = i + " + std::to_string(i) + "; "; sum += " + n" + std::to_string(i); }
            agree("class Body { math::vec3 p = math::vec3(1, 2, 3); math::vec3 v = math::vec3(4, 5, 6); } string f(Body& o, array<math::vec3>& xs, int i) { " + locals +
                  "math::vec3 q = o.p * i + xs[i]; q += o.v; float s = q.dot(o.p) + o.v.y; return to_string(" + sum + ") + to_string(s) + to_string(q) + to_string(xs[0] == o.p); } "
                  "Body o; array<math::vec3> xs = [math::vec3(1, 2, 3), math::vec3(1, 1, 1)]; string r = \"\"; for (int k = 0; k < 4; ++k) { r += f(o, xs, k % 2); } r", "300 locals beside the vectors");
        });

        test("a_conditional_over_a_component_keeps_its_temporary", [agree]() {
            for (const auto& [value, what] : std::initializer_list<std::pair<const char*, const char*>>{
                     {"math::vec3 d = s * 2.0; d += s;", "a local in components"}, {"math::vec3& d = o.p;", "a field a reference names"}, {"const math::vec3& d = s;", "a parameter"}}) {
                agree(std::string(R"jai(string log; class World { math::vec3 p = math::vec3(1, 1, 1); } World w;
class T { string n; math::vec3 p = math::vec3(2, 2, 2); T(string a) { n = a; } ~T() { log += "~" + n + "|"; } math::vec3 at() { return p; } }
T make(string a) { return T(a); } math::vec3 other(string a) { log += a + "|"; return math::vec3(1, 2, 3); }
void row(math::vec3 s, World& o) { )jai") + value + R"jai( math::vec3 v = (d.x > 0.5 ? T("a") : make("b")).at() + other("c"); log += to_string(v) + "\n"; o.p.x -= 0.4; }
for (int i = 0; i < 4; ++i) { row(math::vec3(i % 2, 1, 1), w); } log;)jai", what);
            }
        });

        // C++ [class.temporary]: an object no name holds that a part is read from lives to the end of the statement; its destructor reads what the statement stored
        test("a_temporary_beside_vectors_lives_to_its_statements_end", [agree, this]() {
            const std::string world = R"jai(string log;
class World { math::vec3 p = math::vec3(1, 1, 1); math::ivec2 cell; float s = 0.0; array<math::vec3> xs = [math::vec3(1, 1, 1), math::vec3(2, 2, 2)]; } World w;
class T { string n; math::vec3 p = math::vec3(2, 2, 2); int one = 1; float k = 2.0; T(string a) { n = a; } ~T() { log += "~" + n + to_string(w.p) + to_string(w.xs[1]) + to_string(w.cell) + to_string(w.s) + "|"; }
	math::vec3 at() { return p; } math::vec3& ref() { return p; } T& self() { return this; } float len() { return k; } string name() { return n; } array<T> two() { return [T(n + "0"), T(n + "1")]; } }
T make(string a) { return T(a); } shared_ptr<T> handle(string a) { return make_shared<T>(a); } var loose(string a) { return make_shared<T>(a); }
math::vec3 other(string a) { log += a + "|"; return math::vec3(1, 2, 3); } math::vec3 boom(string a) { throw a; } math::vec3 took(const T& t) { return t.p; }
)jai";
            struct row { const char* what; const char* body; bool lowers; };
            for (const row& r : std::initializer_list<row>{
                     {"a method by value", "o.p = T(\"a\").at() * 2.0 + other(\"b\");", false},
                     {"a T& it hands back", "o.p = T(\"a\").ref() * 2.0 + other(\"b\");", false},
                     {"a T& behind this", "o.p = T(\"a\").self().at() + other(\"b\") * 2.0;", false},
                     {"a field", "o.p = make(\"a\").p * 2.0 + other(\"b\");", false},
                     {"a handle", "o.p = handle(\"a\").at() + d + other(\"b\");", false},
                     {"a var", "o.p = loose(\"a\").p * 2.0 + other(\"b\") + d;", false},
                     {"an element", "o.p = make(\"a\").two()[1].p * 2.0 + other(\"b\");", false},
                     {"a number", "o.p = d * T(\"a\").len() + other(\"b\");", false},
                     {"two of them", "o.p = T(\"a\").at() * 2.0 + make(\"b\").p;", false},
                     {"the library", "o.s = math::dot(T(\"a\").at(), other(\"b\")) + d.x;", true},
                     {"a method's argument", "o.s = d.dot(T(\"a\").at()) + d.dot(other(\"b\"));", false},
                     {"a constructor's argument", "o.p = math::vec3(T(\"a\").len(), d.x, 1.0) + other(\"b\");", true},
                     {"deeper in a call", "o.p = other(T(\"a\").name()) * 2.0 + other(\"b\");", false},
                     {"a compound", "o.p += T(\"a\").at() * 2.0 + other(\"b\");", false},
                     {"an element's store", "o.xs[1] = T(\"a\").at() * 2.0 + other(\"b\"); o.xs[T(\"c\").one] += other(\"d\") * 2.0;", false},
                     {"through a T&", "math::vec3& r = o.p; r = T(\"a\").at() * 2.0 + other(\"b\"); r += make(\"c\").p * 2.0;", false},
                     {"an ivec", "o.cell = math::ivec2(T(\"a\").one, 2) + math::ivec2(d.x > 0.5 ? 1 : 2, 3) * 2;", true},
                     {"a declaration", "math::vec3 v = T(\"a\").at() * 2.0 + other(\"b\"); o.p = v;", true},
                     {"a condition", "if (T(\"a\").at() + d == other(\"b\")) { log += \"same|\"; }", false},
                     {"a raise", "try { o.p = T(\"a\").at() * 2.0 + boom(\"b\"); } catch (m) { log += `caught ${m}|`; }", false},
                     {"a return", "var f = [](math::vec3 e) -> math::vec3 { return T(\"a\").at() * 2.0 + other(\"b\") + e; }; o.p = f(d);", false},
                     {"an argument alone", "o.p = took(T(\"a\")) * 2.0 + other(\"b\");", true},
                     {"a name", "T t(\"a\"); o.p = t.at() * 2.0 + other(\"b\");", true}}) {
                agree(world + "void row(math::vec3 d, World& o) { " + r.body + " }\nfor (int i = 0; i < 3; ++i) { row(math::vec3(i, 0.5, 0.25), w); log += to_string(w.p) + \"\\n\"; } log;", r.what, r.lowers);
            }
            auto e = make_engine();
            jai::stdlib::register_all(e);
            check_eq(std::string("b|~a(5.0, 6.0, 7.0)(2.0, 2.0, 2.0)(0, 0)0.0|"), e->execute(world + "void f() { w.p = T(\"a\").at() * 2.0 + other(\"b\"); } f(); log;").as_string(), "the destructor runs behind the store");
        });

        test("calls_among_vectors_run_once_in_their_order", [agree]() {
            agree(R"jai(string log;
class Box { math::vec3 p = math::vec3(1, 2, 3); float k = 2.0; int n = 5; array<math::vec3> xs = [math::vec3(1, 1, 1), math::vec3(2, 2, 2)]; int i = 0; }
float f(Box& o) { o.p = math::vec3(10, 10, 10); o.k = 100.0; o.n = 7; o.i = 1; return 1.0; }
float g(Box& o) { o.p.x = 50.0; return 1.0; }
math::vec3 h(Box& o) { o.p.y = 60.0; return math::vec3(1, 1, 1); }
float inc(float& n) { n += 100.0; return 1.0; }
int inci(int& n) { n += 1; return n; }
Box o; log += to_string(o.p * f(o)) + "|"; o = Box(); log += to_string(o.p * g(o)) + "|"; o = Box(); log += to_string(o.p + h(o)) + "|"; o = Box(); log += to_string(o.p * o.k * f(o)) + "|"; o = Box(); log += to_string(h(o) * o.k * f(o) * o.k) + "|";
o = Box(); log += to_string(o.p.dot(h(o))) + "|"; o = Box(); log += to_string(math::dot(o.p, h(o))) + "|"; o = Box(); log += to_string(o.p.x * g(o)) + "|"; o = Box(); log += to_string((o.p * o.n) * f(o)) + "|"; 
o = Box(); log += to_string(o.xs[o.i] * f(o)) + "|"; o = Box(); log += to_string(o.xs[o.i] + o.xs[o.i] * f(o)) + "|"; 
void t() { float n = 1.0; math::vec3 v(1, 2, 3); log += to_string(v * n * inc(n)) + "|"; log += to_string(v * n) + "|"; log += to_string(v * inc(n) * n) + "|"; int k = 1; log += to_string(v * k * inci(k)) + "|"; log += to_string(v * inci(k) * k) + "|"; auto l = [&]() { n = 3.0; v.x = 9; return 1.0; }; log += to_string(v * n * l()) + "|"; log += to_string(v * l() * n) + "|"; }
t();
void a() { Box o; math::vec3 s = o.p; s += o.p * f(o); log += to_string(s) + "|"; o = Box(); o.p += o.p * f(o); log += to_string(o.p) + "|"; o = Box(); o.p += h(o) * o.k; log += to_string(o.p) + "|"; o = Box(); o.p = o.p + h(o) * o.k; log += to_string(o.p) + "|"; }
a();
log;)jai", "a call that writes what the expression reads");
            // the call's result lands ahead, whatever names its receiver, and the arithmetic about it runs on components
            for (const auto& [value, lowers] : std::initializer_list<std::pair<const char*, bool>>{
                     {"p * 2.0 - mid(p.z)", true}, {"mid(3.0) - p * 2.0", true}, {"p + c.at(2.0) * 0.5", true}, {"p * c.size(2.0) + p", true}, {"(r.at(1.0) + r.at(2.0)) * 0.5", true},
                     {"p + h.at(2.0) * 0.5", true}, {"xs[0].at(2.0) - p * 3.0", true}, {"-mid(2.0) / 4.0", true}, {"r.held.at(4.0) + p * 2.0", true}, {"mid(3.0) - p", false}, {"mid(3.0)", false}, {"c.at(3.0)", false}}) {
                agree(std::string(R"jai(math::vec3 mid(float z) { return math::vec3(z, z, z); }
class C { float k = 1.5; math::vec3 at(float z) { k += 1.0; return math::vec3(z, k, z); } float size(float z) { k *= 2.0; return k + z; } }
class R { C held; math::vec3 at(float z) { return math::vec3(z, 1, z); } }
string f(C& c, R& r, shared_ptr<C> h, array<C>& xs, math::vec3 p) { math::vec3 w = )jai") + value + R"jai(; return to_string(w); }
string out = ""; C c; R r; array<C> xs = [C()]; for (int i = 0; i < 3; ++i) { out += f(c, r, make_shared<C>(), xs, math::vec3(1, 2, 3)); } out;)jai", value, lowers);
            }
            agree(R"jai(using math::vec3;
class Box { vec3 p = vec3(1, 2, 3); array<vec3> xs = [vec3(1, 2, 3)]; vec3& at() { return p; } vec3 copy() { return p; } float& k() { return p.x; } }
vec3 xs = vec3(1, 2, 3); vec3 ys = vec3(4, 5, 6); Box B; array<vec3> zs = [vec3(1, 2, 3)]; float n = 2.0;
vec3& same() { return xs; } vec3 copied() { return xs; } Box& box() { return B; } array<vec3>& list() { return zs; } float& num() { return n; } int zero() { return 0; }
float re() { xs = vec3(7, 7, 7); B.p = vec3(8, 8, 8); zs[0] = vec3(9, 9, 9); n = 50.0; B.xs[0] = vec3(6, 6, 6); return 1.0; }
vec3 rev() { re(); return vec3(1, 1, 1); }
void reset() { xs = vec3(1, 2, 3); B = Box(); zs[0] = vec3(1, 2, 3); n = 2.0; }
string row(string name, function f) { reset(); string s = name + " " + to_string(f()) + "|"; reset(); s += to_string(f()) + "\n"; return s; }
string out = "";
out += row("method on T&", [&]() { return same().dot(vec3(re(), 0, 0)); });
out += row("method on a copy", [&]() { return copied().dot(vec3(re(), 0, 0)); });
out += row("method on a T& method", [&]() { return B.at().dot(vec3(re(), 1, 0)); });
out += row("method on a copying method", [&]() { return B.copy().dot(vec3(re(), 1, 0)); });
out += row("method on a field behind a call", [&]() { return box().p.dot(vec3(re(), 0, 0)); });
out += row("method on an element behind a call", [&]() { return list()[0].dot(vec3(re(), 0, 0)); });
out += row("method on an element behind a field", [&]() { return box().xs[zero()].dot(vec3(re(), 0, 0)); });
out += row("method on a conditional", [&]() { return (n > 1.0 ? xs : ys).dot(vec3(re(), 0, 0)); });
out += row("method on a conditional of calls", [&]() { return (n > 1.0 ? same() : ys).dot(vec3(re(), 0, 0)); });
out += row("cross on T& and on", [&]() { return same().cross(vec3(re(), 0, 0)) + vec3(1, 1, 1) * 2.0; });
out += row("operand T&", [&]() { return same() + vec3(re(), 0, 0) * 2.0; });
out += row("operand T& method", [&]() { return B.at() + vec3(re(), 0, 0) * 2.0; });
out += row("operand field behind a call", [&]() { return box().p + vec3(re(), 0, 0) * 2.0; });
out += row("operand element behind a call", [&]() { return list()[0] + vec3(re(), 0, 0) * 2.0; });
out += row("operand conditional", [&]() { return (n > 1.0 ? xs : ys) + vec3(re(), 0, 0) * 2.0; });
out += row("operand T& number", [&]() { return num() * ys + rev(); });
out += row("operand T& number on the right", [&]() { return ys * num() + rev() * 2.0; });
out += row("T& times number after", [&]() { return same() * re() + ys; });
out += row("argument T&", [&]() { return math::dot(same(), rev()); });
out += row("argument T& in cross", [&]() { return math::cross(same(), rev()) + ys; });
out += row("argument T& in lerp", [&]() { return math::lerp(same(), rev(), 0.5) + ys; });
out += row("argument field behind a call", [&]() { return math::dot(box().p, rev()); });
out += row("constructor of a T& number", [&]() { return vec3(num(), re(), num()) + ys; });
out += row("component of T&", [&]() { return vec3(same().x, re(), same().x) + ys; });
out += row("component of T& times", [&]() { return ys * same().x + rev(); });
out += row("both T&", [&]() { return same() + B.at() * num(); });
out += row("negated T&", [&]() { return -same() + rev(); });
vec3 s = vec3(0, 0, 0);
out += row("compound", [&]() { s = vec3(0, 0, 0); s += same() * re() + ys; return s; });
out += row("compound on T&", [&]() { same() += vec3(re(), 0, 0) + ys * 2.0; return xs; });
out += row("typed local", [&]() { vec3 l = same() + rev() * 2.0; l += box().p * re(); return l; });
out;)jai", "a receiver another holds, read behind the arguments");
            agree(R"jai(using math::vec3;
class Box { vec3 p = vec3(1, 2, 3); vec3& at() { return p; } vec3 copy() { return p; } }
class Far : Box { vec3 q = vec3(5, 5, 5); vec3& at() override { return q; } vec3 copy() override { return q; } }
vec3 xs = vec3(1, 2, 3); Box B; Far F; vec3& same() { return xs; }
float re() { xs = vec3(7, 7, 7); B.p = vec3(8, 8, 8); F.q = vec3(9, 9, 9); return 1.0; }
void reset() { xs = vec3(1, 2, 3); B.p = vec3(1, 2, 3); F.q = vec3(5, 5, 5); }
string out = "";
void rows(Box& b, const Box& c, shared_ptr<Box> h) {
	vec3 v(1, 1, 1); float s = 0.0;
	s = b.at().dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	s = b.at().dot(v) + b.at().length_squared() * re(); out += to_string(s) + " "; reset();
	s = b.copy().dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	s = (b.copy() * 2.0).dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	s = (-b.at()).dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	s = h.at().dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	s = b.at().cross(v * re()).dot(b.at()); out += to_string(s) + " "; reset();
	s = same().cross(b.at() * re()).length(); out += to_string(s) + " "; reset();
	vec3 w = b.at().normalized() * 2.0 + b.at() * re(); out += to_string(w) + " "; reset();
	auto g = [&]() -> vec3& { return b.p; }; s = g().dot(vec3(re(), 1, 0)); out += to_string(s) + " "; reset();
	auto k = [&]() { return b.p; }; s = k().dot(vec3(re(), 1, 0)); out += to_string(s) + "\n"; reset();
}
for (int i = 0; i < 3; ++i) { rows(B, B, make_shared<Box>()); rows(F, F, make_shared<Far>()); }
out;)jai", "a receiver a T& method hands back, the class's own and an override's");
            agree(R"jai(string log;
using math::vec3, math::color, math::vec2, math::ivec2;
string LOG = "";
class Lamp { vec3 at = vec3(1, 2, 3); color light = color(0.5, 0.25, 0.125); float k = 2.0; int n = 3; array<vec3> xs = [vec3(1, 1, 1), vec3(2, 2, 2)]; shared_ptr<Lamp> next;
	float power(vec3 p) { LOG += "p"; return k * p.x; }
	float dim() { k *= 0.5; LOG += "d"; return k; }
	vec3 middle(float z) { LOG += "m"; return vec3(z, 1.0, 2.0); }
	color shade(vec3 hit) { return (color(0.25, 0.5, 0.75) + color(1, 2, 3) * power(hit)) * k + color(0.5, 0.5, 0.5) * dim() + (light + light * power(hit)) * k; }
	vec3 march(vec3 ray, float far) { vec3 p = at + ray * far; vec3 off = p - middle(p.z); off += middle(off.x) * k; off -= middle(1.0); off *= dim(); return off - at * dim() + at; }
	float glare(vec3 ray) { return (at - middle(ray.z)).length_squared() + math::dot(at, middle(2.0)) * dim(); }
	void set(vec3& to, vec3 ray) { to = at + ray * power(ray) - middle(to.x); at = to * dim() + at * dim(); at += ray * dim() + at; xs[1] = xs[0] * dim() + xs[n - 2] * dim(); }
	vec3 bad(int i) { LOG += "["; return xs[i] * dim() + middle(9.0); }
	vec3 bad2(int i) { LOG += "["; return middle(9.0) * dim() + xs[i]; }
	vec3 bad3(shared_ptr<Lamp> o) { return o.at * dim() + middle(1.0); }
	vec3 bad4(shared_ptr<Lamp> o) { return middle(1.0) * dim() + o.at * k; }
	vec3 bad5(float z) { return (at / z) * dim() + middle(1.0); }
	vec3 bad6(float z) { return middle(1.0) * dim() + at / z; }
	vec3 pick(bool a) { return (a ? at : middle(4.0)) * dim() + (a ? middle(5.0) : at) * k; }
	vec3 stores() { int i = 0; return xs[i++] * dim() + xs[i] * dim() + at; }
	vec3 stores2() { float z = 1.0; return at * z + middle(z = 5.0) * z + at; }
}
float grow(float& n) { n += 1.0; return n; }
int growi(int& n) { n += 1; return n; }
float zap(vec3& v) { v = vec3(7, 7, 7); return 2.0; }
string t(var v) { return to_string(v) + " "; }
vec3 refs(vec3& v, float& n, const vec3& c) { return v * n * zap(v) + c * grow(n) + v * n; }
vec3 locals() { float n = 2.0; vec3 v(1, 2, 3); int k = 1; auto up = [&]() { n *= 3.0; return 1.0; }; vec3 a = v * n * grow(n) + v * n * up() + v * n; vec3 b = v * k * growi(k) + v * k; a += b * growi(k) * k; a -= v * up() * n; return a; }
vec2 plane(vec2 at, float far) { vec2 drain(0.5, 0.25); vec2 off = at - drain; at = drain + off.rotated(far) * grow(far) + off; return at * far; }
ivec2 whole(ivec2 at) { int k = 2; ivec2 b = at * growi(k) + at * k; return b + at * growi(k) - ivec2(growi(k), k); }
ivec2 over(ivec2 at) { int k = 2; return at * 2000000000 + at * growi(k); }
void run() {
	Lamp l;
	log += to_string(l.shade(vec3(1, 2, 3))) + " " + to_string(LOG) + "|"; LOG = "";
	log += to_string(l.march(vec3(0.5, 1, 1), 2.0)) + " " + to_string(LOG) + "|"; LOG = "";
	log += to_string(l.glare(vec3(1, 1, 1))) + " " + to_string(LOG) + "|"; LOG = "";
	vec3 to(1, 1, 1); l.set(to, vec3(1, 2, 3)); log += to_string(to) + " " + to_string(l.at) + " " + to_string(l.xs[1]) + " " + to_string(LOG) + "|"; LOG = ""; l = Lamp(); l.set(l.at, vec3(1, 2, 3)); log += to_string(l.at) + " " + to_string(LOG) + "|"; LOG = "";
	for (int i = 0; i < 4; ++i) {
		try { log += to_string(l.bad(i)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = "";
		try { log += to_string(l.bad2(i)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = "";
		try { log += to_string(l.bad5(i)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = "";
		try { log += to_string(l.bad6(i)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = "";
	}
	try { log += to_string(l.next.at + l.at * l.dim()) + "|"; } catch (e) { log += to_string(e) + "|"; }
	try { log += to_string(l.bad3(l.next)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = ""; try { log += to_string(l.bad4(l.next)) + "|"; } catch (e) { log += to_string(e) + " " + to_string(LOG) + "|"; } LOG = "";
	log += to_string(l.pick(true)) + " " + to_string(l.pick(false)) + " " + to_string(l.stores()) + " " + to_string(l.stores2()) + " " + to_string(LOG) + "|"; LOG = "";
	vec3 v(1, 2, 3); float n = 2.0; log += to_string(refs(v, n, v)) + " " + to_string(v) + " " + to_string(n) + "|"; v = vec3(1, 2, 3); log += to_string(refs(v, n, vec3(1, 1, 1))) + "|";
	log += to_string(locals()) + " " + to_string(plane(vec2(1, 2), 0.5)) + " " + to_string(whole(ivec2(1, 2))) + "|";
	try { log += to_string(over(ivec2(1, 2))) + "|"; } catch (e) { log += to_string(e) + "|"; }
}
shared_ptr<Lamp> keep; run(); run();
log;)jai", "calls, elements and errors in the order written");
        });

        // 2^60 + 2^36 + 1 rounds up to a binary32 and down through a double
        test("a_vector_stored_out_of_ints_and_floats_rounds_each_once", [agree]() {
            agree(R"jai(string log;
class Body { math::vec3 p; math::vec2 q; math::color c; math::ivec3 cell; float m = 0.1; shared_ptr<Body> next; array<math::vec3> xs = [math::vec3(1, 1, 1)];
	void place(int a, float b) { p = math::vec3(a, b, a); q = math::vec2(b, a); c = math::color(a, b, m); next.p = math::vec3(b, a, 3); xs[0] = math::vec3(a, a, b); cell = math::ivec3(a, 7, -a); }
	void mix(int a, float b) { p = p * 0.5 + math::vec3(a, b, 1); cell = cell * 2 + math::ivec3(1, 1, a); } }
void at(Body& b, math::vec3& v, int a, float f) { b.p = math::vec3(a, f, f); v = math::vec3(f, a, a); b.c = math::color(f, a, a, a); }
string shown(Body& b) { return `${b.p} ${b.q} ${b.c} ${b.cell} ${b.next.p} ${b.xs}`; }
Body b; b.next = make_shared<Body>(); math::vec3 v;
for (int k = 0; k < 3; ++k) {
	for (int a : [3, 16777217, -16777219, 1152921573326323713, 2147483647, -2147483647, 2147483648, -2147483648]) {
		math::vec3 kept = b.p; math::ivec3 was = b.cell; string raised;
		try { b.place(a, a * 0.1); } catch (e) { raised = to_string(e); }
		log += `${raised} ${kept == b.p} ${was == b.cell} ${b.p.x == math::vec3(a, 0, 0).x} ${b.p.x == 1152921642045800448.0} ${shown(b)}\n`; raised = "";
		try { b.mix(a % 1000, k); at(b, v, a, 0.1 * k); } catch (e) { raised = to_string(e); }
		log += `${raised} ${v} ${shown(b)}\n`;
	}
}
log;)jai", "stores of whole vectors in small methods");
        });
        test("a_path_ends_at_a_vector_of_an_array", [agree]() {
            agree(R"jai(string log;
class B { math::vec3 p = math::vec3(7, 8, 9); array<math::vec3> xs = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; array<math::ivec2> cells = [math::ivec2(7, 8), math::ivec2(9, 10)]; }
class D : B { float extra = 1; D() { p = math::vec3(0.5, 0.25, 0.125); xs = [math::vec3(3, 2, 1), math::vec3(6, 5, 4)]; } }
class O { B b; shared_ptr<B> h = make_shared<B>(); array<B> bs = [B(), B()]; array<shared_ptr<B>> hs = [make_shared<B>(), make_shared<D>()]; }
math::vec3 given(O& o, int i) { return o.b.xs[i]; }
var loose(O& o, int i) { return o.b.xs[i]; }
math::ivec2 cell(O& o, int i) { return o.h.cells[i]; }
bool same(O& o, int i, math::vec3 v) { return o.b.xs[i] == v; }
float far(O& o, int i, math::vec3 v) { return math::distance(o.b.xs[i], v); }
float ends(O& o, int i) { return o.b.xs[i].x + o.b.p.y + o.h.p.z + o.bs[i].p.x + o.hs[i].p.y + o.h.xs[1 - i].dot(o.bs[i].p) + o.hs[i].xs[i].length() + o.h.cells[i].x; }
void stores(O& o, int i, math::vec3 d) { o.b.xs[i] += d; o.h.xs[1 - i] = d + o.b.p; o.bs[i].p = o.h.p - d; o.hs[i].p += d * 0.5; o.b.p = o.b.xs[i] * 0.5; }
string tried(function f) { try { return to_string(f()); } catch (e) { return to_string(e); } }
void run() {
	O o; math::vec3 v = math::vec3(4, 5, 6);
	for (int k = 0; k < 6; ++k) {
		int i = k % 2;
		log += to_string(given(o, i)) + to_string(loose(o, i)) + to_string(cell(o, i)) + to_string(same(o, i, v)) + to_string(far(o, i, v)) + " " + to_string(ends(o, i)) + "|";
		stores(o, i, v * 0.25);
	}
	math::vec3 kept = o.b.p; o.b.p += v; o.h = make_shared<D>();
	for (int i = 0; i < 2; ++i) { stores(o, i, v); log += to_string(ends(o, i)) + to_string(kept) + "|"; }
	for (int i : [2, -1]) { log += tried([&]() { return given(o, i); }) + tried([&]() { return ends(o, i); }) + tried([&]() { stores(o, i, v); return 0; }) + "|"; }
	o.h = null;
	log += tried([&]() { return ends(o, 0); }) + tried([&]() { stores(o, 0, v); return 0; }) + to_string(o.b.xs) + to_string(o.bs[0].p) + to_string(o.hs[1].p);
}
run();
log;)jai", "the vector whole, its components and stores, once the sites are warm");
            agree(R"jai(string log;
class B { math::vec3 p = math::vec3(7, 8, 9); array<math::vec3> xs = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; }
class O { map<string, B> ms = {"a": B(), "b": B()}; map<string, math::vec3> mv = {"a": math::vec3(1, 1, 2), "b": math::vec3(2, 0, 1)}; array<var> us = [B(), make_shared<B>()]; array<array<B>> rows = [[B(), B()], [B(), B()]]; }
float ends(O& o, int i, string k) { return o.ms[k].p.x + o.ms[k].xs[i].y + o.us[i].p.z + o.rows[i][1 - i].p.dot(o.mv[k]) + math::distance(o.rows[1][i].xs[i], o.ms[k].p) + o.us[1 - i].xs[i].length(); }
void stores(O& o, int i, string k, math::vec3 d) { o.ms[k].p += d; o.us[i].p = o.ms[k].p * 0.5 + d; o.rows[i][0].p -= d; o.mv[k] += d; o.ms[k].xs[i] = d + o.mv[k]; }
string tried(function f) { try { return to_string(f()); } catch (e) { return to_string(e); } }
class Plain { map<string, B> ms = {"b": B()}; array<array<B>> rows = [[B(), B()], [B(), B()]]; }
string apart(Plain& o) { array<float> out = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]; parallel_for (int i : [0, 1, 2, 3, 4, 5, 6, 7]) { out[i] = o.rows[i % 2][1].p.dot(o.rows[1][i % 2].xs[1]) + o.ms["b"].p.y; } return to_string(out); }
void run() {
	O o; math::vec3 d = math::vec3(0.5, 0.25, 0.125); Plain plain; log += apart(plain);
	for (int j = 0; j < 8; ++j) { string k = j % 3 == 0 ? "a" : "b"; log += to_string(ends(o, j % 2, k)) + "|"; stores(o, j % 2, k, d); }
	plain.rows[0][1].p = d; plain.ms["b"].p += d; log += apart(plain); o.us[0] = 5;
	for (string k : ["a", "c"]) { log += tried([&]() { return ends(o, 0, k); }) + tried([&]() { stores(o, 0, k, d); return 0; }) + tried([&]() { return ends(o, 2, k); }) + tried([&]() { stores(o, -1, k, d); return 0; }) + "|"; }
	log += to_string(o.mv) + to_string(o.ms["a"].p) + to_string(o.rows[1][0].p);
}
run();
log;)jai", "through maps, untyped arrays and arrays of arrays, and first read in a parallel body");
        });

        test("vectors_stored_where_they_live", [agree]() {
            agree(R"jai(string log;
class Mote { math::vec3 p; math::vec3 v; math::color c; math::ivec2 cell; var any; float k = 0.5; array<math::vec3> trail; array<int> turns = [1, 0]; Mote() { any = math::vec3(1, 1, 1); trail = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; }
	void step(float t) { p = p + v * t; }
	void go(float t) { this.p += v * t; v *= 0.9; }
	void swap_() { p = math::vec3(p.y, p.z, p.x); }
	void walk(int i) { trail[i] += v; trail[(i + 1) % 2] = trail[i] * k + p; trail[turns[turns[i]]] += v * 0.5; }
	void vars(float t) { any = v * t + p; any += v * t; any += v; }
	void cells(int n) { cell += math::ivec2(n, 1); cell = cell * 2 + math::ivec2(1, n); }
	void light(float a) { c = math::color(a, a * 0.5, 1); c += c * a; c = c * 0.5 + math::color(0.1, 0.2, 0.3, 0.4) * a; } };
class Boss : Mote { math::vec3 home; void step(float t) override { home += p - v * t; p = home; } };
void put(math::vec3& out, const math::vec3& a, float k) { out = math::vec3(a.x * k, a.y, k); }
void add(math::vec3& out, const math::vec3& a, float k) { out += a * k; out = out * k + a; out *= 2.0; }
void stain(math::color& at, float a) { at = math::color(a, 1, a * a); at = at * 0.5 + math::color(a, a, a, a); }
math::vec3 middle = math::vec3(1, 2, 3); math::vec3 g;
void onto_program(float k) { g = middle * k + g; g += middle * k; middle = middle + g * 0.25; }
void run() {
	Mote o; Boss b; o.v = math::vec3(1, 2, 3); b.v = math::vec3(0.1, 0.2, 0.3); b.p = o.v;
	array<math::vec3> xs(4); var loose = [math::vec3(1, 1, 1), 2, "x"]; map<string, math::vec3> m; m["a"] = math::vec3(9, 8, 7); m["b"] = m["a"];
	math::vec3 local = math::vec3(1, 0, 1); auto keep = o.p;
	for (int i = 0; i < 4; ++i) {
		keep = o.p; math::vec3 same = o.p; var held = o.p;
		o.step(0.5); b.step(0.25); o.go(0.25); b.go(0.5); o.swap_(); o.walk(i % 2); o.vars(0.5); o.cells(i); o.light(0.1 * i); b.vars(0.1 * i);
		o.p = o.p + o.v * o.k; xs[i] = o.p + o.v * o.k; xs[i] += o.v * o.k; xs[(i * 3) % 4] -= o.v * o.k; xs[3 - i] = xs[i] * 0.5 + xs[(i + 1) % 4];
		put(xs[i], o.p, 2.0); add(xs[i], o.p, 0.5); add(local, xs[i], 0.25); put(o.p, o.p, 0.5); add(o.p, o.p, 0.5); add(m["a"], local, 0.1); put(m["b"], local, 0.1); add(g, local, 0.5);
		add(loose[0], local, 2.0); add(o.trail[i % 2], o.trail[(i + 1) % 2], 0.5); stain(o.c, 0.3 * i);
		m["a"] = m["a"] * 0.5 + local; m["a"] += local * 0.5; loose[0] = local * 0.5 + o.p; loose[0] += local * 0.25;
		onto_program(0.1 * i);
		log += to_string(i) + " " + to_string(keep) + " " + to_string(same) + " " + to_string(held) + " " + to_string(o.p) + " " + to_string(o.v) + " " + to_string(o.c) + " " + to_string(o.cell) + " " + to_string(o.any) + " " + to_string(o.trail) + " " + to_string(b.p) + " " + to_string(b.home) + " " + to_string(b.any) + " " + to_string(xs) + " " + to_string(local) + " " + to_string(m) + " " + to_string(loose) + " " + to_string(g) + " " + to_string(middle) + "|";
	}
	for (math::vec3& x : xs) { x += o.v * 0.5; x = x * 0.5 + o.p; }
	for (auto& x : xs) { x = x * 2.0 - o.p; }
	auto change = [&](float k) { local = local * k + o.p; local += o.p * k; o.p = local * k - o.v; };
	change(0.5); change(0.25);
	math::vec3& named = o.trail[1]; named = named * 2.0 + o.p; named += o.p * 0.5; named *= named * 0.5;
	log += to_string(xs) + " " + to_string(local) + " " + to_string(o.p) + " " + to_string(o.trail) + "|";
}
run();
log;)jai", "fields, elements, references, map entries, var and program names");
            agree(R"jai(string log;
class P { math::vec3 p = math::vec3(1, 2, 3); math::ivec2 c = math::ivec2(2147483000, 5); float k = 2.0; shared_ptr<P> next; array<math::vec3> xs = [math::vec3(1, 2, 3)]; };
int calls = 0;
int bump() { ++calls; return 0; }
string tried(function f) { try { f(); return "no error"; } catch (e) { return to_string(e); } }
void onto(math::vec3& r, shared_ptr<P> n, float k) { r += n.p * k; }
void run() {
	P o; shared_ptr<P> none; array<math::vec3> xs(2); int zero = 0; float nil = 0.0;
	log += to_string(tried([&]() { o.c += math::ivec2(1000, 1) * 2; })) + " " + to_string(o.c) + "|";
	log += to_string(tried([&]() { o.c = o.c * 2 + o.c; })) + " " + to_string(o.c) + "|";
	log += to_string(tried([&]() { o.p = o.p / nil + o.p; })) + " " + to_string(o.p) + "|";
	log += to_string(tried([&]() { o.p /= nil; })) + " " + to_string(o.p) + "|"; o.p = math::vec3(1, 2, 3);
	log += to_string(tried([&]() { none.p = o.p * 2.0 + o.p; })) + "|";
	log += to_string(tried([&]() { none.p += o.p * 2.0; })) + "|";
	log += to_string(tried([&]() { o.p = none.p * 2.0 + o.p; })) + " " + to_string(o.p) + "|";
	log += to_string(tried([&]() { o.next.p += none.p * 2.0; })) + "|";
	log += to_string(tried([&]() { xs[5] = none.p * 2.0 + o.p; })) + "|";
	log += to_string(tried([&]() { xs[5] += o.p * 2.0; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { xs[2] = o.p * 2.0 + o.p; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { xs[-1] = o.p * 2.0 + o.p; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { xs[1 % zero] += o.p * 2.0; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { xs[1 % zero] = none.p * 2.0; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { xs[1 % zero] = o.p / nil; })) + " " + to_string(xs) + "|";
	log += to_string(tried([&]() { onto(o.p, none, 2.0); })) + " " + to_string(o.p) + "|";
	log += to_string(tried([&]() { onto(xs[1], o.next, 2.0); })) + " " + to_string(xs) + "|";
	xs[bump()] += o.p * o.k; xs[bump()] = xs[bump()] * 0.5 + o.p; o.xs[bump()] += xs[bump()] * o.k; log += to_string(calls) + " " + to_string(xs) + " " + to_string(o.xs) + "|";
	int i = 0; xs[i++] += o.p * o.k; xs[i--] = o.p * o.k + o.p; log += to_string(i) + " " + to_string(xs) + "|";
	var odd = o.p; odd = math::vec2(1, 2) * 2.0; log += to_string(odd) + "|"; odd += math::vec2(1, 1) * 0.5; log += to_string(odd) + "|";
	var what = 3; log += to_string(tried([&]() { what += o.p * 2.0 + o.p; })) + " " + to_string(what) + "|"; what = o.p * 2.0 + o.p; log += to_string(what) + "|";
}
run(); run();
log;)jai", "what raises stores nothing, in the order written");
            agree(R"jai(string log;
class Mote { math::vec3 p; math::vec3 v; void step(float t) { p = p + v * t; v *= 0.5; p += v * t; } };
void shade(math::color& at, const math::vec3& n, float k) { at = math::color(n.x * k, n.y, n.z) * k; at += at * 0.5; at.r = k; }
void run() {
	array<Mote> motes; array<math::color> cells(64); array<math::vec3> lit(64);
	for (int i = 0; i < 64; ++i) { Mote m; m.p = math::vec3(i, i * 0.5, 1); m.v = math::vec3(1, 0.1 * i, 2); motes.push(m); }
	for (int round = 0; round < 3; ++round) {
		parallel_for (int i = 0; i < 64; ++i) {
			Mote mine = motes[i]; mine.step(0.25); mine.p = mine.p + mine.v * 0.1; mine.v += mine.v * 0.5; mine.v *= 0.75; motes[i] = mine;
			math::vec3 sum = motes[i].p * 0.5 + motes[i].v;
			lit[i] = sum * 2.0 + motes[i].p; lit[i] += sum * 0.25;
			math::color lamp; shade(lamp, motes[i].p, 0.01 * i); cells[i] = lamp * 0.5 + cells[i];
			map<string, math::vec3> own; own["a"] = sum; own["a"] += sum * 0.5; math::vec3& e = own["a"]; e = e * 0.5 + sum; lit[i] -= own["a"] * 0.125;
		}
	}
	log += to_string(lit[3]) + " " + to_string(lit[63]) + " " + to_string(cells[5]) + " " + to_string(cells[63]) + " " + to_string(motes[7].p) + " " + to_string(motes[7].v) + "|";
	math::vec3 all; for (const auto& x : lit) { all += x * 0.5; } log += to_string(all) + "|";
}
run();
log;)jai", "stores in a parallel body");
            agree(R"jai(string log;
class A { math::vec3 p = math::vec3(1, 2, 3); var any = math::vec3(1, 1, 1); math::color c = math::color(1, 1, 1); };
void twice(math::vec3& r, float k) { r = r * k + r; r += r * k; }
void run() {
	math::vec3 v = math::vec3(0.5, 0.25, 0.125);
	for (int i = 0; i < 3; ++i) {
		A a; var kept = a.p; A copy = a; auto same = a.p; var both = a.any; math::color old = a.c;
		a.p += v * 2.0; a.any = v * 2.0 + v; a.any += v * 0.5; a.c = a.c * 0.5 + a.c; twice(a.p, 0.5); log += to_string(i) + " " + to_string(kept) + " " + to_string(copy.p) + " " + to_string(same) + " " + to_string(both) + " " + to_string(old) + " " + to_string(a.p) + " " + to_string(a.any) + " " + to_string(a.c) + "|";
		var x = v; var y = x; var z = y; twice(x, 0.5); log += to_string(x) + " " + to_string(y) + " " + to_string(z) + "|"; math::vec3& r = y; r += v * 2.0; r = r * 0.5 + v; log += to_string(x) + " " + to_string(y) + " " + to_string(z) + " " + to_string(r) + "|";
		array<math::vec3> xs = [v, v]; var el = xs[0]; auto part = xs[1]; xs[0] += v * 3.0; xs[1] = xs[0] * 2.0 + xs[1]; twice(xs[0], 0.25); log += to_string(xs) + " " + to_string(el) + " " + to_string(part) + "|";
		var ys = [v, el, 3]; var held = ys[0]; twice(ys[0], 0.5); ys[1] = v * 3.0 + v; ys[1] += v * 3.0; log += to_string(ys) + " " + to_string(held) + " " + to_string(el) + "|";
		map<string, math::vec3> m; m["a"] = v; var of = m["a"]; m["a"] += v * 4.0; m["a"] = m["a"] * 0.5 + v; twice(m["a"], 0.5); log += to_string(m) + " " + to_string(of) + "|";
		const A fixed; math::vec3 taken = fixed.p; taken += v * 2.0; log += to_string(taken) + " " + to_string(fixed.p) + "|";
		shared_ptr<A> h = make_shared<A>(); shared_ptr<A> g = h; h.p += v * 2.0; g.p = g.p * 2.0 + h.p; var out = g.p; twice(h.p, 0.5); log += to_string(h.p) + " " + to_string(g.p) + " " + to_string(out) + "|";
		var f = [x](float k) { var mine = x; mine = mine * k + mine; return mine; }; log += to_string(f(2.0)) + " " + to_string(x) + "|";
		math::vec3 self = v; self = self * 2.0 + self; a.p = a.p; a.p = a.p * 1.0 + a.p * 0.0; log += to_string(self) + " " + to_string(a.p) + "|";
	}
}
run();
log;)jai", "a value another name holds is not written through");
            agree(R"jai(string log;
class Cam { math::vec3 eye = math::vec3(1, 2, 3); math::color tint; array<math::vec3> way = [math::vec3(1, 1, 1), math::vec3(2, 2, 2)]; static math::vec3 home = math::vec3(7, 7, 7); var any = math::vec3(1, 0, 0);
	static void move_home(float k) { home = home * k + middle; home += middle * k; }
	void bring(float k) { home = home * k + eye; middle += eye * k; eye = middle * k + eye; } };
namespace scene { math::vec3 sun = math::vec3(0, 1, 0); Cam cam; void turn(float k) { sun = sun * k + cam.eye; sun += cam.eye * k; cam.eye = sun * 0.5 + sun; cam.eye += sun * k; } }
math::vec3 middle = math::vec3(1, 2, 3); Cam cam; shared_ptr<Cam> held = make_shared<Cam>(); array<Cam> cams = [Cam(), Cam()]; map<string, math::vec3> named; var loose = math::vec3(1, 1, 1); math::ivec2 cell = math::ivec2(1, 2);
auto& alias = middle;
void step(int i, float k) {
	middle = middle * k + cam.eye; middle += cam.eye * k; cam.eye = middle * k + cam.eye; cam.eye += middle * 0.125; cam.way[i % 2] = middle * k + cam.eye; cam.way[(i + 1) % 2] += middle * k;
	held.eye = held.eye * k + middle; held.eye += middle * k; cams[i % 2].eye = cams[1].eye * k + middle; cams[i % 2].eye += middle * k; cams[i % 2].way[0] += middle * k;
	loose = middle * k + cam.eye; loose += middle * k; cam.any = middle * k + cam.eye; cell = cell * 2 + math::ivec2(i, 1); cell += math::ivec2(i, 1) * 2; cam.tint = math::color(k, k * 2.0, 0.5); cam.tint += cam.tint * k;
	Cam::home = Cam::home * k + middle; Cam::home += middle * k; scene::sun = scene::sun * k + middle; scene::cam.eye = middle * k + scene::sun; ::middle = ::middle * 0.5 + cam.eye; alias = alias * 0.5 + cam.eye; alias += cam.eye * 0.25;
}
void shadow(float k) { math::vec3 middle = math::vec3(9, 9, 9); middle += cam.eye * k; ::middle += middle * 0.001; var kept = ::middle; ::middle = ::middle * 0.5 + middle; log += to_string(kept) + " " + to_string(middle) + " " + to_string(::middle) + "|"; }
for (int i = 0; i < 12; ++i) {
	auto before = middle; step(i, 0.25); scene::turn(0.125); Cam::move_home(0.25); cam.bring(0.0625); shadow(0.5); middle = middle * 0.25 + before;
	named["a"] = middle * 2.0 + before; named["a"] += middle * 0.5; cam.eye = cam.eye * 0.25 + middle;
	if (i == 6) { loose = 3; cam.any = "text"; }
	log += to_string(i) + " " + to_string(before) + " " + to_string(middle) + " " + to_string(cam.eye) + " " + to_string(cam.way) + " " + to_string(held.eye) + " " + to_string(cams[0].eye) + " " + to_string(cams[1].eye) + " " + to_string(cams[0].way) + " " + to_string(loose) + " " + to_string(cam.any) + " " + to_string(cell) + " " + to_string(cam.tint) + " " + to_string(Cam::home) + " " + to_string(scene::sun) + " " + to_string(scene::cam.eye) + " " + to_string(named) + " " + to_string(alias) + "|";
}
function late = [](float k) { middle = middle * k + cam.eye; cam.eye += middle * k; }; late(0.5); late(0.5); log += to_string(middle) + " " + to_string(cam.eye) + "|";
string tried(function f) { try { f(); return "no error"; } catch (e) { return to_string(e); } }
shared_ptr<Cam> none; log += to_string(tried([]() { none.eye = middle * 2.0 + middle; })) + " " + to_string(tried([]() { cams[7].eye += middle * 2.0; })) + " " + to_string(tried([]() { cell = cell * 2000000000; })) + " " + to_string(cell) + " " + to_string(cams[0].eye) + "|";
log;)jai", "a program's variables, paths from them and computed indexes");
        });

        test("equality_and_truthiness", [expect, raised]() {
            expect("to_string(math::vec3(1, 2, 3) == math::vec3(1, 2, 3))", "true", "equal");
            expect("to_string(math::vec3(1, 2, 3) != math::vec3(1, 2, 4))", "true", "not equal");
            expect("to_string(math::vec3(1, 2, 3) == math::ivec3(1, 2, 3))", "true", "a vec equals an ivec of the same values");
            expect("to_string(math::vec2(1, 2) == math::vec3(1, 2, 0))", "false", "different dimensions");
            expect("to_string(math::vec4(1, 2, 3, 4) == math::vec4(1, 2, 3, 4)) + to_string(math::vec3(1, 2, 3) == math::vec4(1, 2, 3, 0))", "truefalse", "vec4 equality");
            expect("to_string(math::vec2(1, 2) == 1)", "false", "a scalar");
            expect("to_string(math::vec2(0, 0) == null)", "false", "null");
            expect(raised("var v = math::vec2(); if (v) { }"), "a math::vec2 is not a condition: compare it", "a vec is no condition");
            expect(raised("var v = math::vec3(); bool n = !v;"), "a math::vec3 is not a condition: compare it", "nor an operand of !");
            expect(raised("var v = math::ivec3(0, 0, 2); bool b = v;"), "Cannot initialize 'b' (declared bool) with math::ivec3", "nor a bool slot's value");
        });

        test("typed_slots", [expect, raised]() {
            expect("math::vec3 v = math::ivec3(1, 2, 3); to_string(v)", "(1.0, 2.0, 3.0)", "ivec into a vec slot");
            expect("math::ivec2 p = cast<math::ivec2>(math::vec2(1.5, -2.5)); to_string(p)", "(1, -2)", "a vec cast into an ivec slot");
            expect("function f(math::vec3 p) { return p.x; } to_string(f(math::ivec3(7, 2, 3)))", "7.0", "a parameter converts");
            expect("math::vec2 g() { return math::ivec2(2, 1); } to_string(g())", "(2.0, 1.0)", "a return widens");
            expect("class H { math::vec2 cell; } var h = H(); h.cell = math::ivec2(3, 4); to_string(h.cell)", "(3.0, 4.0)", "a field widens");
            expect("string s = to_string(math::vec2(1, 2)); s", "(1.0, 2.0)", "a string slot takes the text to_string gives");
            expect("auto a = math::vec2(1, 2); a = math::ivec2(3, 4); to_string(a)", "(3.0, 4.0)", "auto infers the kind");
            expect("var a = math::ivec2(1, 2); a = 5; to_string(a)", "5", "var stays dynamic");
            expect("var five = 5; string m = \"\"; try { math::vec3 v = five; } catch (e) { m = e; } to_string(m.contains(\"declared math::vec3\"))", "true", "an int rejects, naming the declared type");
            expect("var w = math::vec2(1, 2); string m = \"\"; try { math::vec3 v = w; } catch (e) { m = e; } to_string(m.contains(\"declared math::vec3\"))", "true", "another dimension rejects");
        });

        test("containers_and_keys", [expect]() {
            expect("array<math::vec3> a = [math::vec3(1, 2, 3)]; a[0].x = 5; a.push(math::vec3()); to_string(a.size()) + to_string(a[0])", "2(5.0, 2.0, 3.0)", "a typed array");
            expect("array<math::vec2> b = [math::ivec2(1, 2)]; to_string(b[0])", "(1.0, 2.0)", "the element boundary widens");
            expect("map<math::ivec2, int> grid; grid[math::ivec2(1, 2)] = 5; grid[math::ivec2(1, 2)] += 1; to_string(grid[math::ivec2(1, 2)]) + to_string(grid.size())", "61", "a typed map keyed by ivec2");
            expect("var m = {}; m[math::ivec2(1, 2)] = \"a\"; m[math::ivec2(1, 2)]", "a", "a dynamic map key");
            expect("var m = {}; m[math::vec2(0.0, 1)] = 1; m[math::vec2(-0.0, 1)] = 2; m[math::vec2(math::nan, 1)] = 3; m[math::vec2(-math::nan, 1)] = 4; to_string(m.size())", "2", "keys order float components as float keys do: -0.0 is 0.0, every NaN one");
            expect("var m = {}; m[math::vec2(1, 2)] = 1; m[math::vec3(1, 2, 0)] = 2; m[math::ivec2(1, 2)] = 3; to_string(m.size()) + to_string(m[math::vec3(1, 2, 0)])",
                   "32", "keys of different kinds are different keys");
            expect("var s = 0.0; for (auto v : [math::vec2(1, 2), math::vec2(3, 4)]) { s += v.x + v.y; } to_string(s)", "10.0", "range-for");
        });

        test("typed_vector_buffers", [expect, agree, raised, this]() {
            expect("array<math::vec3> a = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; a.push(math::ivec3(7, 8, 9)); a.join(\" \") + to_string(a.size())",
                   "(1.0, 2.0, 3.0) (4.0, 5.0, 6.0) (7.0, 8.0, 9.0)3", "literal, push and text");
            expect("array<math::vec2> a; a.push(math::vec2(1, 2)); a.push(math::vec2(3, 4)); a.push(math::vec2(5, 6)); var p = a.pop(); a.reverse(); a.join(\" \") + to_string(p)",
                   "(3.0, 4.0) (1.0, 2.0)(5.0, 6.0)", "pop and reverse");
            expect("array<math::ivec3> a = [math::ivec3(1, 1, 1), math::ivec3(2, 2, 2), math::ivec3(3, 3, 3)]; a.remove(1); a.push(math::ivec3(9, 9, 9)); a.join(\" \")",
                   "(1, 1, 1) (3, 3, 3) (9, 9, 9)", "remove");
            expect("array<math::vec4> a = [math::vec4(1, 2, 3, 4)]; a[0] = math::vec4(5, 6, 7, 8); a[0].w += 1; to_string(a[0])", "(5.0, 6.0, 7.0, 9.0)", "an element store, then a component");
            expect("array<math::color> a = [math::color(0.5, 0.25, 1, 1)]; a[0].g *= 2; a[0].a = 0.5; to_string(a[0])", "(0.5, 0.5, 1.0, 0.5)", "a color buffer");
            expect("array<math::vec3> a = [math::vec3(), math::vec3()]; int i = 1; a[i].x += 1; a[i].x += 1; a[i - 1].y = 3; a[0].z++; ++a[1].z; a.join(\" \")",
                   "(0.0, 3.0, 1.0) (2.0, 0.0, 1.0)", "component stores by index");
            expect("array<math::ivec2> a = [math::ivec2(1, 2)]; var& r = a[0]; r.x = 7; r.y += 1; to_string(a[0])", "(7, 3)", "a component store through an element reference");
            expect("array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4)]; for (auto& v : a) { v.x *= 10; } a.join(\" \")", "(10.0, 2.0) (30.0, 4.0)", "a by-reference range-for");
            expect("array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4)]; for (auto v : a) { v.x = 0; } a.join(\" \")", "(1.0, 2.0) (3.0, 4.0)", "a by-value range-for copies");
            expect("array<math::vec3> a = [math::vec3(1, 2, 3)]; math::vec3 v = a[0]; v.x = 9; var w = a[0]; w.y = 9; to_string(a[0]) + to_string(v) + to_string(w)",
                   "(1.0, 2.0, 3.0)(9.0, 2.0, 3.0)(1.0, 9.0, 3.0)", "an element read is a copy");
            expect("array<math::vec3> a = [math::vec3(1, 2, 3)]; array<math::vec3> b = a; b[0].x = 5; to_string(a[0]) + to_string(b[0])", "(1.0, 2.0, 3.0)(5.0, 2.0, 3.0)", "an array copy is a value");
            expect("array<math::ivec2> a = [math::ivec2(1, -2)]; array<math::vec2> b = a; array<var> c = a; c.push(1); b.join(\" \") + c.join(\" \") + reflect::type_of(c[0])",
                   "(1.0, -2.0)(1, -2) 1math::ivec2", "conversions by value");
            expect("array<var> d = [math::ivec2(1, 2), math::vec2(3.5, 4)]; array<math::vec2> e = d; e.join(\" \")", "(1.0, 2.0) (3.5, 4.0)", "a dynamic array into a vector buffer");
            expect("array<math::vec3> a = [math::vec3(1, 2, 3)]; array<math::vec3> b = [math::vec3(1, 2, 3)]; to_string(a == b) + to_string(a.contains(math::vec3(1, 2, 3))) + to_string(a.index_of(math::vec3(1, 2, 3)))",
                   "truetrue0", "equality and search");
            expect("array<math::vec2> a = [math::vec2(1, 2)]; array<math::vec2> b = [math::vec2(3, 4)]; var c = array::append(a, b); c[1].x = 7; c.join(\" \") + b.join(\" \")",
                   "(1.0, 2.0) (7.0, 4.0)(3.0, 4.0)", "concatenate");
            expect("array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)]; array::slice(a, 1, 3).join(\" \")", "(3.0, 4.0) (5.0, 6.0)", "slice");
            expect("array<math::vec2> a = [math::vec2(0.1, 1e30)]; var j = from_json(to_json(a)); var b = from_binary(base64_decode(base64_encode(to_binary(a)))); j.join(\" \") + b.join(\" \")",
                   "(0.1, 1e+30)(0.1, 1e+30)", "text and binary archives");
            expect(raised("array<math::vec3> a; a.push(math::vec2(1, 2));"), "Cannot push 'math::vec2' to array<math::vec3>", "another dimension rejects");
            expect(raised("array<math::vec3> a = [math::vec3()]; var five = 5; a[0] = five;"), "Cannot assign 'int' to element of type 'math::vec3'", "a scalar element store rejects");
            expect(raised("array<math::ivec2> a = [math::ivec2()]; a[0].x = 3000000000;"), "Integer overflow: the value does not fit an int32 component", "an int32 component store narrows");
            expect("array<math::vec2> a = [math::vec2(3, 4), math::vec2(1, 2)]; a.sort(); to_string(a[0]);", "(1.0, 2.0)", "default vector sort");
            agree("function f() -> string { array<math::vec3> pts; for (int i = 0; i < 6; i++) { pts.push(math::vec3(i, i * 2, 1)); } float s = 0.0; "
                  "for (int i = 0; i < pts.size(); i++) { pts[i].x += 1; pts[i].z *= 0.5; math::vec3 p = pts[i]; s += p.x + p.y + p.z; } "
                  "for (auto& p : pts) { p.y = -p.y; } return pts.join(\" \") + to_string(s); } f()", "a typed loop over a vector buffer");
            agree("function f() -> string { array<math::ivec2> cells = [math::ivec2(1, 2), math::ivec2(3, 4)]; math::ivec2 acc; for (int i = 0; i < cells.size(); i++) { acc += cells[i] * 2; cells[i].y -= acc.x; } "
                  "var sa = acc; return to_string(sa) + cells.join(\" \"); } f()", "ivec elements into a lowered accumulator");
            agree("function f(array<math::vec2>& pts, array<math::ivec3> cells) -> string { int i = 1; float dy = 0.25; pts[i].x = 3; pts[i].y += dy; pts[0].x *= 2; pts[0].y -= 1; pts[i].x++; "
                  "cells[i].z = 7; cells[0].x += 5; cells[0].y *= -3; cells[i].x /= 2; cells[i].y %= 3; cells[0].z--; float s = pts[i].x + pts[0].y + cells[i].z; "
                  "return pts.join(\" \") + cells.join(\" \") + to_string(s); } array<math::vec2> p = [math::vec2(1, 2), math::vec2(3, 4)]; array<math::ivec3> c = [math::ivec3(1, 2, 3), math::ivec3(4, 5, 6)]; f(p, c) + p.join(\" \")",
                  "element component stores and reads, by reference and by value");
            agree("function f() -> string { array<math::vec2> pts = [math::vec2(1, 2)]; array<math::ivec2> cells = [math::ivec2(2147483647, 0)]; int i = 3; string m = \"\"; "
                  "try { pts[i].x = 1; } catch (e) { m += e + \"|\"; } try { var q = pts[i].y; } catch (e) { m += e + \"|\"; } try { cells[0].x += 1; } catch (e) { m += e + \"|\"; } "
                  "try { cells[0].y = 3000000000; } catch (e) { m += e + \"|\"; } try { cells[0].y = 1.5; } catch (e) { m += e + \"|\"; } try { pts[0].x /= 0; } catch (e) { m += e + \"|\"; } "
                  "try { pts[0].x = \"a\"; } catch (e) { m += e + \"|\"; } return m + pts.join(\" \") + cells.join(\" \"); } f()", "element component texts");
            agree("function f() -> string { array<math::color> cs = [math::color(0.5, 0.25, 1, 1)]; array<math::vec4> qs = [math::vec4(1, 2, 3, 4)]; int k = 0; cs[k].g *= 2; cs[k].a = 0.5; qs[k].w += cs[k].g; "
                  "math::vec4 q = qs[k]; math::color c = cs[0]; q.x += c.r; var sq = q; var sc = c; return to_string(sq) + to_string(sc) + qs.join(\" \"); } f()", "colors and vec4 elements unpack into lowered locals");
            agree("function f() -> string { array<math::vec3> a = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; math::vec3 v = math::vec3(0.5, 0.25, 2); float dt = 0.1; int i = 0; int j = 1; string m = \"\"; "
                  "a[i] += v * dt; a[j] -= v; a[i] *= 2.0; a[j] = v + v; a[i] = math::vec3(a[i].y, a[i].x, a[j].z); a[j] += a[i]; a[i] = a[j] * 0.5; "
                  "try { a[i] /= math::vec3(1, 0, 1); } catch (e) { m += e + \"|\"; } int k = 5; try { a[k] += v; } catch (e) { m += e + \"|\"; } "
                  "array<math::ivec2> c = [math::ivec2(0, 1)]; math::ivec2 w = math::ivec2(1, 2147483647); try { c[0] += w; } catch (e) { m += e + \"|\"; } c[0] += math::ivec2(3, 4); c[0] %= math::ivec2(2, 3); "
                  "try { c[0] /= math::ivec2(1, 0); } catch (e) { m += e + \"|\"; } return m + a.join(\" \") + c.join(\" \") + to_string(v); } f()", "whole element stores lower to component stores");
            auto e = jai::foundry::make_engine();
            jai::stdlib::register_all(e);
            script_value arr = e->execute("array<math::vec3> a = [math::vec3(1, 2, 3)]; a");
            const script_array* node = arr.unchecked_array_node();
            check(node->kind() == script_array::kind_t::v3 && node->bytes().size() == 12, "array<math::vec3> is a 12-byte-stride buffer");
            std::string view_error;
            try { (void)arr.as_array(); } catch (const std::exception& ex) { view_error = ex.what(); }
            check_eq(std::string("array<math::vec3> is a typed buffer: the script_value vector view exists only for array<var> "
                                 "(iterate with script_array::for_each, or assign to an array<var> first)"), view_error);
            check(e->execute("array<math::color> c = [math::color()]; c").unchecked_array_node()->kind() == script_array::kind_t::rgba, "array<math::color> is a color buffer");
        });

        test("json", [expect]() {
            expect("to_json(math::vec3(1, 0.5, -2))", "{\"$type\":\"math::vec3\",\"$val\":{\"x\":1.0,\"y\":0.5,\"z\":-2.0}}", "to_json");
            expect("to_string(from_json(to_json(math::ivec3(1, -2, 3))))", "(1, -2, 3)", "round trip ivec3");
            expect("var v = from_json(to_json(math::vec2(0.1, 1e30))); to_string(v) + reflect::type_of(v)", "(0.1, 1e+30)math::vec2", "math::round trip binary32 exactly");
            expect("var a = from_json(to_json([math::ivec2(1, 2), 3])); to_string(a[0]) + to_string(a[1])", "(1, 2)3", "nested in an array");
            expect("var v = from_json(to_json(math::vec4(1, -2.5, 0.1, 4))); to_string(v) + reflect::type_of(v)", "(1.0, -2.5, 0.1, 4.0)math::vec4", "math::round trip vec4");
        });

        test("binary_archive", [expect]() {
            expect("var v = from_binary(base64_decode(base64_encode(to_binary(math::vec3(0.1, -2, 1e30))))); to_string(v) + reflect::type_of(v)", "(0.1, -2.0, 1e+30)math::vec3", "binary32 bits math::round trip");
            expect("var p = from_binary(base64_decode(base64_encode(to_binary(math::ivec2(-2147483647 - 1, 7))))); to_string(p)", "(-2147483648, 7)", "int32 bits round trip");
            expect("var q = from_binary(base64_decode(base64_encode(to_binary(math::vec4(0.1, 2, 3, -4))))); to_string(q) + reflect::type_of(q)", "(0.1, 2.0, 3.0, -4.0)math::vec4", "vec4 math::round trip");
        });

        test("static_checker", [this]() {
            auto e = jai::foundry::make_engine();
            jai::stdlib::register_all(e);
            auto errors = [&](const std::string& src) {
                std::string all;
                for (const auto& d : e->check(src).diagnostics) {
                    if (d.severity == check_diagnostic::level::error) { all += d.message + "|"; }
                }
                return all;
            };
            check_eq(std::string(""), errors("math::vec3 v = math::vec3(1, 2, 3); float f = v.x + v.depth; math::ivec3 c = cast<math::ivec3>(v); v.y = 2;"), "clean program");
            check_eq(std::string("math::vec3 has no member 'w'|"), errors("math::vec3 v; var q = v.w;"), "an unknown component");
            check_eq(std::string("math::vec2 has no member 'z'|"), errors("math::vec2 v; v.z = 1;"), "a missing component store");
            check(errors("math::vec3 v = 5;").find("math::vec3") != std::string::npos, "an int into a vec3 slot is a load error naming the type");
            check(errors("math::vec3 v = math::vec2(1, 2);").find("math::vec3") != std::string::npos, "another dimension is a load error");
            check_eq(std::string(""), errors("var d = math::vec2(1, 2); math::vec3 v = d;"), "a var source stays dynamic");
            check_eq(std::string(""), errors("math::vec3 a; math::vec3 b; math::vec3 m = math::mix(a, b, 0.5); math::ivec2 c = math::min(math::ivec2(1, 2), 3); float f = math::mix(1.0, 2.0, 0.5);"),
                     "the library types its vector results");
            check(errors("math::vec3 a; float f = math::floor(a);").find("float") != std::string::npos, "a vector result is not a float");
            check_eq(std::string(""), errors("math::color c = math::mix(math::color(), math::color(0, 0, 0), 0.5); math::color d = math::mix_hsv(c, c, 0.5); float r = c.r;"),
                     "colors type through the library");
            check(errors("math::vec4 v = math::color();").find("math::vec4") != std::string::npos, "a color into a vec4 slot is a load error");
            check_eq(std::string("math::color has no member 'x'|"), errors("math::color c; var q = c.x;"), "a vector name on a color");
            check_eq(std::string(""), errors("var v = math::vec2(1, 2); var w = math::floor(v); math::vec2 x = w;"), "a var argument leaves the result dynamic");
            check_eq(std::string(""), errors("math::vec3 a; math::vec3 b; float d = a.dot(b); math::vec3 n = a.normalized(); math::vec3 c = math::cross(a, b); int e = math::ivec2(1, 2).length_squared(); "
                                             "math::vec2 r = math::ivec2(1, 0).rotated(0.5); float l = math::length(a) + a.distance_to(b) + math::angle_between(a, b); int k = math::dot(math::ivec3(), math::ivec3()); "
                                             "math::vec2 h = math::from_angle(l, 2); float t = h.angle() + math::angle(math::ivec2(1, 2)); math::vec2 o = h.rotated_around(r, t); math::vec2 p = math::rotate_around(math::ivec2(1, 0), h, t);"),
                     "the geometry library types its results");
            check_eq(std::string("math::vec3 has no member 'foo'|"), errors("math::vec3 v; var q = v.foo();"), "an unknown method");
            check_eq(std::string("'dot' expects 1 argument|"), errors("math::vec3 v; var q = v.dot();"), "a method's arity");
            check_eq(std::string("'rotated_around' expects 2 arguments (pivot, angle)|'angle' expects 0 arguments|math::vec3 has no member 'angle'|"),
                     errors("math::vec2 v; var q = v.rotated_around(v); var a = v.angle(1); math::vec3 w; var b = w.angle();"), "the rotation methods' arity; angle is a vec2's");
            check(errors("math::vec2 v; math::vec2 a = math::angle(v);").find("math::vec2") != std::string::npos && errors("float f = math::from_angle(1.0);").find("float") != std::string::npos, "angle is a float, from_angle a vec2");
            check_eq(std::string(""), errors("math::vec3 p; math::vec3 a = math::min(p); float c = math::length(p, p);"),
                     "a library call's count is the kernel's runtime error (docs/site/embedding/06-static-checking.html \"Namespaces, and recovery\"), its result untyped");
        });
    }
};

} // namespace jai::foundry::tests

using math_types_tests = jai::foundry::tests::math_types_tests;
FOUNDRY_REGISTER(math_types_tests)

// Host math types adapted to the native kinds (docs/site/embedding/15-math-adapters.html): they cross every binding as math values
namespace adapter_hosts {
    struct point3 { float x = 0, y = 0, z = 0; point3() = default; point3(float a, float b, float c) : x(a), y(b), z(c) {} template <class A> void serialize(A& ar) { ar(JAI_NVP(x), JAI_NVP(y), JAI_NVP(z)); } friend bool operator==(const point3&, const point3&) = default; };
    struct cell3 { int x = 0, y = 0, z = 0; template <class A> void serialize(A& ar) { ar(JAI_NVP(x), JAI_NVP(y), JAI_NVP(z)); } };
    struct rgba { float R = 1, G = 1, B = 1, A = 1; template <class Ar> void serialize(Ar& ar) { ar(JAI_NVP(R), JAI_NVP(G), JAI_NVP(B), JAI_NVP(A)); } };
    struct extent { float width = 0, height = 0, depth = 0; template <class A> void serialize(A& ar) { ar(JAI_NVP(width), JAI_NVP(height), JAI_NVP(depth)); } };
    struct body {
        point3 pos;
        extent size;
        rgba tint;
        std::vector<point3> path;
        point3 get_pos() const { return pos; }
        void set_pos(const point3& p) { pos = p; }
        point3 moved(point3 d) const { return point3(pos.x + d.x, pos.y + d.y, pos.z + d.z); }
    };
    // the class-bound twin the adapters replace (a Point bound with dynamic_binder)
    struct cpoint { float x = 0, y = 0, z = 0; cpoint() = default; cpoint(float a, float b, float c) : x(a), y(b), z(c) {} };
}
JAI_BIND_VEC3((adapter_hosts::point3), x, y, z)
JAI_BIND_IVEC3((adapter_hosts::cell3), x, y, z)
JAI_BIND_COLOR((adapter_hosts::rgba), R, G, B, A)
JAI_BIND_VEC3((adapter_hosts::extent), width, height, depth)

namespace adapter_hosts {
    // reflected properties of adapted types surface as the math kinds with no per-property binding
    class shape : public jai::property_owner<shape> {
    public:
        JAI_PROPERTY((point3), position);
        JAI_PROPERTY((extent), size, extent{1, 2, 3});
        JAI_OBSERVABLE_PROPERTY((point3), velocity);
        JAI_NAMED_PROPERTY((rgba), "tint", currentTint);
        JAI_PROPERTY((cell3), cell);
        JAI_NAMED_PROPERTY((rgba), "hue", currentHue, rgba{0.5f, 0.5f, 0.5f, 1.0f});
        int velocity_changes = 0;
        jai::receiver<void(const point3&, const point3&)>::shared_type velocity_receiver;
        shape() { velocity_receiver = velocity.on_change.connect([this](const point3&, const point3&) { ++velocity_changes; }); }
    };
}

namespace jai::foundry::tests {

class math_adapter_tests : public suite {
public:
    math_adapter_tests() : suite("Math Adapters") {}

    static std::shared_ptr<jai::engine> host(bool use_vm) {
        using namespace adapter_hosts;
        auto e = jai::foundry::make_default_engine();
        e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
        e->execution_budget(0);
        jai::stdlib::register_all(e);
        e->add_function("scale3", [](point3 p, float k) { return point3(p.x * k, p.y * k, p.z * k); });
        e->add_function("len2", [](const point3& p) { return static_cast<double>(p.x * p.x + p.y * p.y + p.z * p.z); });
        e->add_function("bump", [](point3& p) { p.x += 100; return static_cast<double>(p.x); });
        e->add_function("cell_sum", [](cell3 c) { return static_cast<script_int>(c.x + c.y + c.z); });
        e->add_function("tint_of", [](rgba c) { return rgba{c.R * 0.5f, c.G, c.B, c.A}; });
        e->add_function("default_tint", []() { return rgba{}; });
        e->add_function("box", [](extent x) { return extent{x.width * 2, x.height, x.depth}; });
        e->add_function("path_len", [](std::vector<point3> path) { return static_cast<script_int>(path.size()); });
        e->add_function("path_sum", [](std::vector<point3> path) { double s = 0; for (const auto& p : path) s += p.x + p.y + p.z; return s; });
        e->add_function("make_path", [](int n) { std::vector<point3> out; for (int i = 0; i < n; ++i) out.emplace_back(float(i), float(i) * 2, 1.0f); return out; });
        e->add_function("native3", [](jai::vec3 v) { return jai::vec3{v.z, v.y, v.x}; });
        jai::dynamic_binder<body>(*e, "Body")
            .constructor<>()
            .property("pos", &body::pos)
            .property("size", &body::size)
            .property("tint", &body::tint)
            .property("path", &body::path)
            .property("p2", &body::get_pos, &body::set_pos)
            .method("moved", &body::moved)
            .build();
        return e;
    }

    void forge_tests() override {
        auto run = [](const std::string& src, bool use_vm) {
            auto e = host(use_vm);
            try { return e->execute(src).to_string(); }
            catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
        };
        auto expect = [this, run](const std::string& src, const std::string& expected, const char* what) {
            for (bool use_vm : {false, true}) {
                check_eq(expected, run(src, use_vm), std::string(what) + (use_vm ? " (vm)" : " (interpreter)"));
            }
        };

        test("parameters_and_returns", [expect]() {
            expect("var r = scale3(math::vec3(1, 2, 3), 2); to_string(r) + reflect::type_of(r)", "(2.0, 4.0, 6.0)math::vec3", "a host value in and out");
            expect("to_string(len2(math::vec3(1, 2, 2)))", "9.0", "a const reference parameter");
            expect("math::vec3 v = math::vec3(1, 2, 3); var r = bump(v); to_string(r) + to_string(v)", "101.0(101.0, 2.0, 3.0)", "a reference parameter writes the callee's value back");
            expect("to_string(cell_sum(math::ivec3(1, 2, 3))) + to_string(cell_sum(math::vec3(1.9, 2.1, 3)))", "66", "an int host type; a vec3 converts by the typed-slot table");
            expect("var c = tint_of(math::color(0.5, 0.25, 1, 1)); to_string(c) + reflect::type_of(c) + to_string(default_tint())", "(0.25, 0.25, 1.0, 1.0)math::color(1.0, 1.0, 1.0, 1.0)", "a color host type");
            expect("var b = box(math::vec3(2, 3, 4)); to_string(b.width + b.height + b.depth)", "11.0", "the width/height/depth aliases read a host extent");
            expect("to_string(native3(math::vec3(1, 2, 3)))", "(3.0, 2.0, 1.0)", "jai::vec3 is its own adapter");
            expect("string m = \"\"; try { scale3(5, 2); } catch (e) { m = e; } m", "No overload of 'scale3' takes (int, int)", "a scalar is not a vector");
            expect("string m = \"\"; try { scale3(math::vec2(1, 2), 2); } catch (e) { m = e; } m", "No overload of 'scale3' takes (math::vec2, int)", "another dimension is not a vector of this kind");
        });

        test("vectors_of_host_values", [expect, this]() {
            expect("array<math::vec3> a = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)]; to_string(path_len(a)) + to_string(path_sum(a))", "221.0", "a vector buffer into std::vector");
            expect("var p = make_path(3); p.join(\" \") + reflect::type_of(p[2])", "(0.0, 0.0, 1.0) (1.0, 2.0, 1.0) (2.0, 4.0, 1.0)math::vec3", "std::vector out as a vector buffer");
            auto e = host(false);
            script_value p = e->execute("make_path(2)");
            check(p.unchecked_array_node()->kind() == script_array::kind_t::v3, "a returned std::vector<point3> is an array<math::vec3> buffer");
            script_value v = e->make_value(adapter_hosts::point3(1, 2, 3));
            check_eq(std::string("(1.0, 2.0, 3.0)"), v.to_string(), "make_value of a host value is a math value");
            auto back = e->execute("math::vec3(7, 8, 9)").as<adapter_hosts::point3>();
            check(back.x == 7 && back.y == 8 && back.z == 9, "as<Host>() reads a math value");
            std::string refused;
            try { (void)e->execute("\"x\"").as<adapter_hosts::point3>(); } catch (const std::exception& ex) { refused = ex.what(); }
            check_eq(std::string("Cannot convert string to math::vec3"), refused, "as<Host>() names what the value holds");
        });

        test("bound_members", [expect]() {
            expect("var b = Body(); b.pos = math::vec3(1, 2, 3); b.pos.x = 5; b.pos.z += 1; to_string(b.pos) + reflect::type_of(b.pos)", "(5.0, 2.0, 4.0)math::vec3", "a member reads and stores as a math value, components included");
            expect("var b = Body(); math::vec3 v = b.pos; v.x = 9; to_string(b.pos) + to_string(v)", "(0.0, 0.0, 0.0)(9.0, 0.0, 0.0)", "a member read is a copy");
            expect("var b = Body(); b.size = math::vec3(1, 2, 3); b.size.height = 7; to_string(b.size.width + b.size.height)", "8.0", "an extent member");
            expect("var b = Body(); b.tint.g = 0.5; to_string(b.tint)", "(1.0, 0.5, 1.0, 1.0)", "a color member");
            expect("var b = Body(); b.p2 = math::vec3(1, 1, 1); b.p2.y = 3; to_string(b.p2) + to_string(b.pos)", "(1.0, 3.0, 1.0)(1.0, 3.0, 1.0)", "a getter/setter property");
            expect("var b = Body(); b.pos = math::vec3(1, 2, 3); to_string(b.moved(math::vec3(1, 1, 1)))", "(2.0, 3.0, 4.0)", "a method");
            expect("var b = Body(); b.path = [math::vec3(1, 2, 3)]; to_string(b.path.size())", "1", "a vector member");
            expect("void f(float& a) { a = 9; } var b = Body(); b.pos = math::vec3(1, 2, 3); f(b.pos.y); auto& r = b.pos.z; r = 4; to_string(b.pos)", "(1.0, 9.0, 4.0)", "a component of a member binds by reference");
            expect("void f(float& a) { a = 9; } var b = Body(); b.p2 = math::vec3(1, 2, 3); f(b.p2.x); to_string(b.pos)", "(9.0, 2.0, 3.0)", "a component of a getter/setter property stores through the setter");
            expect("var bs = [Body(), Body()]; int w = 1; bs[0 + w].pos.y = 5; bs[0 + w].pos.y += 1; ++bs[0 + w].p2.x; to_string(bs[1].pos) + to_string(bs[0].pos)", "(1.0, 6.0, 0.0)(0.0, 0.0, 0.0)", "a component of an element's member, by a computed index");
        });

        test("reflected_properties", [this]() {
            // every JAI_PROPERTY of an adapted type is a math value in script, and stores (whole, component, compound) reach the
            // live C++ member through the property's own assignment
            for (bool use_vm : {false, true}) {
                using adapter_hosts::shape;
                auto e = host(use_vm);
                jai::dynamic_binder<shape>(*e, "Shape").build();
                auto s = std::make_shared<shape>();
                e->add_global("s", e->make_value(s));
                const std::string label = use_vm ? " (vm)" : " (interpreter)";
                check_eq(std::string("math::vec3(1.0, 2.0, 3.0)math::color"), e->execute("reflect::type_of(s.position) + to_string(s.size) + reflect::type_of(s.tint)").to_string(), "types" + label);
                e->execute("s.position = math::vec3(1, 2, 3); s.position.x = 5; s.position.y += 10; s.position.z++; s.size.height = 7; s.tint.g = 0.5; s.cell.x = 4; s.cell.y += 2;");
                check(s->position->x == 5 && s->position->y == 12 && s->position->z == 4, "whole, component and compound stores reach the member" + label);
                check(s->size->height == 7 && s->size->width == 1, "an extent's alias store" + label);
                check(s->currentTint->G == 0.5f && s->currentTint->R == 1.0f, "a named property" + label);
                check(s->cell->x == 4 && s->cell->y == 2, "an int kind" + label);
                e->execute("s.velocity = math::vec3(1, 1, 1); s.velocity.x = 2; s.velocity.y *= 3;");
                check(s->velocity->x == 2 && s->velocity->y == 3 && s->velocity->z == 1, "an observable property" + label);
                check_eq(3, s->velocity_changes, "every store notifies" + label);
                check_eq(std::string("(5.0, 12.0, 4.0)"), e->execute("math::vec3 p = s.position; p.x = 0; to_string(s.position)").to_string(), "a read is a copy" + label);
                check_eq(std::string("true"), e->execute("string m = \"\"; try { s.position = 5; } catch (e) { m = e; } to_string(m.contains(\"math::vec3\"))").to_string(), "a scalar store rejects" + label);
            }
        });

        test("reflected_property_named_like_a_method", [this]() {
            // a bound method of the property's name is the class's spelling; the property is reached through it
            for (bool use_vm : {false, true}) {
                using adapter_hosts::shape;
                auto e = host(use_vm);
                jai::dynamic_binder<shape>(*e, "Shape").method("hue", [](shape& self) { return self.currentHue.get(); }).build();
                auto s = std::make_shared<shape>();
                e->add_global("s", e->make_value(s));
                const std::string label = use_vm ? " (vm)" : " (interpreter)";
                check_eq(std::string("math::color(0.5, 0.5, 0.5, 1.0)"), e->execute("reflect::type_of(s.hue()) + to_string(s.hue())").to_string(), "the method answers" + label);
                check_eq(std::string("math::vec3"), e->execute("reflect::type_of(s.position)").to_string(), "other properties still surface" + label);
            }
        });

        test("adapter_vs_class_binding_timing", [this]() {
            // A/B against the class-bound path (a Point bound with dynamic_binder): opt-in, prints the ratio
            if (!std::getenv("JAI_MATH_ADAPTER_BENCH")) { return; }
            for (bool use_vm : {false, true}) {
                auto e = host(use_vm);
                using adapter_hosts::cpoint;
                jai::dynamic_binder<cpoint>(*e, "CPoint").constructor<>().constructor<float, float, float>()
                    .property("x", &cpoint::x).property("y", &cpoint::y).property("z", &cpoint::z).build();
                e->add_function("cscale3", [](cpoint p, float k) { return cpoint(p.x * k, p.y * k, p.z * k); });
                const char* adapted = "function f(int n) -> float { math::vec3 p = math::vec3(1, 2, 3); float s = 0.0; for (int i = 0; i < n; i++) { math::vec3 q = scale3(p, 1.5); s += q.x; } return s; } f(200000);";
                const char* classed = "function f(int n) -> float { var p = CPoint(1, 2, 3); float s = 0.0; for (int i = 0; i < n; i++) { var q = cscale3(p, 1.5); s += q.x; } return s; } f(200000);";
                auto timed = [&e](const char* src) { return [&e, src] { return time_seconds([&] { e->execute(src); }); }; };
                compare_speed(std::string("math::vec3 through the adapter against a class-bound point") + (use_vm ? " (vm)" : " (interpreter)"), timed(classed), timed(adapted), 5);
            }
        });
    }
};

} // namespace jai::foundry::tests

using math_adapter_tests = jai::foundry::tests::math_adapter_tests;
FOUNDRY_REGISTER(math_adapter_tests)
