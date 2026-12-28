// Letters after a math vector (docs/site/guide/15-math.html "Letters"): `v.xz`, `v.zyx`, `c.bgra` read a new vector of the components
// named, `r g b a` name what `x y z w` do, `math::color3` is a second name of `math::vec3`, and a store through letters is refused with
// the assignment to write instead. Each case holds the interpreter, the vm (typed vectors lowered and boxed) and the vm-reference
// backend to one stated result.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class vector_letters_tests : public suite {
public:
	vector_letters_tests() : suite("Vector Letters") {}

	enum class backend { interpreter, vm, vm_boxed, vm_reference };
	static constexpr std::pair<backend, const char*> k_backends[] = {
		{backend::interpreter, " (interpreter)"}, {backend::vm, " (vm)"}, {backend::vm_boxed, " (vm, boxed)"}, {backend::vm_reference, " (vm-reference)"}};

	static std::string run(backend which, const std::string& source) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (which == backend::vm_boxed) { e->aggregate_lowering(false); }
		if (which == backend::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		try { return e->execute(source).to_string(); } catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
	}

	void gives(const std::string& source, const std::string& expected, const std::string& what) {
		for (const auto& [which, name] : k_backends) { check_eq(expected, run(which, source), what + name); }
	}
	// the load, or the run where the load does not know the type, refuses the program with the text
	void refused(const std::string& source, const std::string& text, const std::string& what) {
		for (const auto& [which, name] : k_backends) {
			const std::string result = run(which, source);
			check(result.rfind("ERROR: ", 0) == 0 && result.find(text) != std::string::npos, what + name + ": " + result);
		}
	}
	static std::string raised(const std::string& statement) { return "string m = \"\"; try { " + statement + " } catch (e) { m = e; } m"; }

	void forge_tests() override {
		test("letters_read_a_new_vector", [this]() {
			gives("math::vec4 v = math::vec4(1, 2, 3, 4); `${v.xz} ${v.zyx} ${v.xxx} ${v.wzyx} ${v.yy}`",
			      "(1.0, 3.0) (3.0, 2.0, 1.0) (1.0, 1.0, 1.0) (4.0, 3.0, 2.0, 1.0) (2.0, 2.0)", "any order, repeated");
			gives("math::vec4 v = math::vec4(1, 2, 3, 4); reflect::type_of(v.xz) + reflect::type_of(v.xyz) + reflect::type_of(v.xyzw)", "math::vec2math::vec3math::vec4", "the count names the type");
			gives("math::ivec3 i = math::ivec3(1, 2, 3); `${i.zx} ${i.zyx} ${i.bg} `  + reflect::type_of(i.zx) + reflect::type_of(i.xxx)", "(3, 1) (3, 2, 1) (3, 2) math::ivec2math::ivec3", "an ivec gives ivecs");
			gives("math::color c = math::color(0.25, 0.5, 0.75, 1); `${c.rgb} ${c.grb} ${c.ar} ${c.bgra} ${c.grba} ` + reflect::type_of(c.rgb) + reflect::type_of(c.ar) + reflect::type_of(c.bgra)",
			      "(0.25, 0.5, 0.75) (0.5, 0.25, 0.75) (1.0, 0.25) (0.75, 0.5, 0.25, 1.0) (0.5, 0.25, 0.75, 1.0) math::vec3math::vec2math::color", "a color gives vec2, vec3 and color");
			gives("math::vec3 v = math::vec3(1, 2, 3); math::vec2 q = v.xy; v.x = 9; q.y = 7; `${v} ${q}`", "(9.0, 2.0, 3.0) (1.0, 7.0)", "a copy, neither tied to the other");
			gives("math::vec4 v = math::vec4(1, 2, 3, 4); `${v.zyx.xz} ${v.wzyx.xy.y} ${v.xy.yx}`", "(3.0, 1.0) 3.0 (2.0, 1.0)", "letters of letters");
			gives("var v = math::vec3(1, 2, 3); var c = math::color(0.25, 0.5, 0.75, 1); `${v.xz} ${v.bgr} ${c.rgb} ${c.bgra}`", "(1.0, 3.0) (3.0, 2.0, 1.0) (0.25, 0.5, 0.75) (0.75, 0.5, 0.25, 1.0)", "through a var");
		});

		test("both_sets_name_the_components", [this]() {
			gives("math::vec4 v = math::vec4(1, 2, 3, 4); `${v.r} ${v.g} ${v.b} ${v.a} ${v.rg} ${v.bgr} ${v.abgr}`", "1.0 2.0 3.0 4.0 (1.0, 2.0) (3.0, 2.0, 1.0) (4.0, 3.0, 2.0, 1.0)", "reads");
			gives("math::vec3 v = math::vec3(1, 2, 3); v.r = 5; v.g += 1; v.b *= 2; v.r++; to_string(v)", "(6.0, 3.0, 6.0)", "stores");
			gives("math::ivec2 i = math::ivec2(1, 2); i.r = 7; i.g -= 5; to_string(i)", "(7, -3)", "an ivec's stores");
			gives("math::vec3 v = math::vec3(1, 2, 3); auto& g = v.g; g = 9; g += 1; `${v} ${v.y}`", "(1.0, 10.0, 3.0) 10.0", "a reference to one");
			gives("var v = math::vec3(1, 2, 3); v.b = 8; v.r += v.b; to_string(v)", "(9.0, 2.0, 8.0)", "through a var");
			gives("class Lamp { math::vec3 tint = math::vec3(1, 2, 3); array<math::vec3> all = [math::vec3(4, 5, 6)]; } Lamp l; "
			      "float walk(Lamp& o, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { o.tint.g += 1.0; o.all[0].b = o.tint.g; s += o.tint.r + o.all[0].b; } return s; } `${walk(l, 3)} ${l.tint} ${l.all}`",
			      "15.0 (1.0, 5.0, 3.0) [(4.0, 5.0, 5.0)]", "a field's and an element's in a loop");
			gives(raised("var w = math::vec2(); var z = w.b;"), "math::vec2 has no member 'b'", "a letter the vector lacks");
			gives(raised("var v = math::vec3(); var z = v.a;"), "math::vec3 has no member 'a'", "nor has a vec3 an a");
		});

		test("words_that_are_none", [this]() {
			refused("math::vec3 v; var q = v.xg;", "math::vec3 has no member 'xg'", "the sets do not mix");
			refused("math::vec2 v; var q = v.xz;", "math::vec2 has no member 'xz'", "a letter the vector lacks");
			refused("math::vec4 v; var q = v.xyzwx;", "math::vec4 has no member 'xyzwx'", "five letters");
			refused("math::color c; var q = c.xy;", "math::color has no member 'xy'", "a color has no x");
			refused("math::ivec2 i; var q = i.xyxy;", "math::ivec2 has no member 'xyxy': there is no math::ivec4", "four of an ivec");
			gives(raised("var i = math::ivec3(); var q = i.xyzx;"), "math::ivec3 has no member 'xyzx': there is no math::ivec4", "four of an ivec, through a var");
			gives(raised("var v = math::vec3(); var q = v.xg;"), "math::vec3 has no member 'xg'", "mixed, through a var");
		});

		test("letters_from_every_place", [this]() {
			gives("int calls = 0; function f() -> math::vec3 { ++calls; return math::vec3(1, 2, 3); } string s = to_string(f().zx); s + to_string(calls)", "(3.0, 1.0)1", "a call runs once");
			gives("class Body { math::vec3 pos = math::vec3(1, 2, 3); math::color tint = math::color(0.25, 0.5, 0.75); math::vec2 ground() { return pos.xz; } math::vec2 back() { return this.pos.zx; } } "
			      "Body b; auto h = make_shared<Body>(); map<string, math::vec3> m = {\"k\": math::vec3(4, 5, 6)}; array<math::vec3> vs = [math::vec3(7, 8, 9)]; math::vec3& r = b.pos; "
			      "`${b.pos.xz} ${h->tint.rgb} ${b.ground()} ${b.back()} ${m[\"k\"].yx} ${vs[0].zz} ${r.yz}`",
			      "(1.0, 3.0) (0.25, 0.5, 0.75) (1.0, 3.0) (3.0, 1.0) (5.0, 4.0) (9.0, 9.0) (2.0, 3.0)", "a field, a handle, a method, an entry, an element, a reference");
			gives("math::vec2 flip(math::vec2 p) { p.x += 1.0; return p.yx; } math::vec3 v = math::vec3(1, 2, 3); `${flip(v.xy)} ${v}`", "(2.0, 2.0) (1.0, 2.0, 3.0)", "an argument is a copy");
			gives("float sum(const math::vec2& p) { return p.x + p.y; } float all(math::vec2& p) { return p.x - p.y; } math::vec3 v = math::vec3(1, 2, 3); `${sum(v.yz)} ${all(v.zx)}`", "5.0 2.0", "a reference that only reads takes the new vector");
			gives("math::vec3 v = math::vec3(1, 2, 3); const math::vec2& r = v.xy; v.x = 9; to_string(r)", "(1.0, 2.0)", "a const reference holds it");
			gives("array<math::vec3> vs = [math::vec3(1, 2, 0), math::vec3(3, 4, 0)]; parallel_for (auto& v : vs) { v.z = v.xy.dot(v.yx); } to_string(vs)", "[(1.0, 2.0, 4.0), (3.0, 4.0, 24.0)]", "in a parallel body");
			gives("math::vec3 v = math::vec3(1, 2, 3); auto f = [v]() { return v.zy; }; to_string(f())", "(3.0, 2.0)", "a captured one");
		});

		test("over_the_locals_of_a_function", [this]() {
			gives("string go(math::vec3 p, int n) { math::vec3 v = p; math::ivec2 cell = math::ivec2(6, 8); math::color c = math::color(0.25, 0.5, 0.75, 0.5); float s = 0.0; "
			      "for (int i = 0; i < n; ++i) { v.x += 1.0; math::vec2 q = v.xz; q = q.yx * 2.0; s += q.x + v.xy.dot(v.zy); v = v.zyx; cell = cell.yx; c = c.bgra; } "
			      "const math::vec2& held = v.xy; v.x = 100.0; return `${s} ${v} ${cell} ${c} ${held}`; } go(math::vec3(1, 2, 3), 2) + go(math::vec3(1, 2, 3), 1)",
			      "32.0 (100.0, 2.0, 4.0) (6, 8) (0.25, 0.5, 0.75, 0.5) (2.0, 2.0)16.0 (100.0, 2.0, 2.0) (8, 6) (0.75, 0.5, 0.25, 0.5) (3.0, 2.0)", "a loop that turns them");
			gives("float part(math::vec3 v, bool wide) { math::vec2 p = wide ? v.xy : v.zz; array<math::vec2> all = [p, v.yz, v.bg]; float s = 0.0; for (auto q : all) { s = s * 10.0 + q.xx.y; } return s; } `${part(math::vec3(1, 2, 3), true)} ${part(math::vec3(1, 2, 3), false)}`",
			      "123.0 323.0", "a conditional, a list and a component of the letters");
		});

		// the lines a program writes: each beside the constructor of components it replaces
		test("what_a_program_writes", [this]() {
			const std::string names = "using math::vec2; using math::vec3; using math::color; ";
			gives(names + "vec3 at = vec3(0.1, 2.7, -3.3); vec2 grain = (at.y > 1.0 ? at.xz : vec2(at.z + at.x * 0.35, 1.7)) * 34.0 + vec2(700.0, 2100.0); "
			      "vec2 written = (at.y > 1.0 ? vec2(at.x, at.z) : vec2(at.z + at.x * 0.35, 1.7)) * 34.0 + vec2(700.0, 2100.0); to_string(grain == written)", "true", "the grain of a cave's floor");
			gives(names + "vec2 aside = vec2(0.6, -0.8); vec3 up = vec3(0.3, 0.7, 0.0); vec3 by = up; up.z = -aside.dot(up.xy); by.z = -aside.dot(vec2(by.x, by.y)); to_string(up == by)", "true", "a camera's up");
			gives(names + "vec3 a = vec3(1.5, 2, 7); vec3 b = vec3(-2.5, 9, 4); `${math::length(a.xy)} ${a.xz - b.xz} ${a.xy.dot(b.xy)} ${a.xz.length()}`",
			      "2.5 (4.0, 3.0) 14.25 " + run(backend::interpreter, "to_string(math::length(math::vec2(1.5, 7)))"), "lengths, differences and products");
			gives(names + "color c = color(0.5, 0.25, 1, 0.5); color d = color(c.rgb * 0.5, c.a); `${c.rgb * 0.5} ${d}`", "(0.25, 0.125, 0.5) (0.25, 0.125, 0.5, 0.5)", "a color darkened, its alpha kept");
			gives(names + "color c = color(0.25, 0.5, 0.75, 0.5); `${color(c.gbr)} ${color(c.g, c.b, c.r)} ${c.gbra}`", "(0.5, 0.75, 0.25, 1.0) (0.5, 0.75, 0.25, 1.0) (0.5, 0.75, 0.25, 0.5)", "channels turned: opaque from three, the alpha from four");
			gives("float walk(const math::vec3& from, int n, bool letters) { math::vec3 p = from; float s = 0.0; for (int i = 0; i < n; ++i) { p.x += 0.25; p.z -= 0.125; "
			      "s += letters ? math::length(p.xz) + p.xz.dot(p.zx) : math::length(math::vec2(p.x, p.z)) + math::vec2(p.x, p.z).dot(math::vec2(p.z, p.x)); } return s; } "
			      "math::vec3 at = math::vec3(0.1, 0.2, 0.3); to_string(walk(at, 50, true) == walk(at, 50, false))", "true", "a loop over a local");
		});

		// a local that changes in a loop is held as its numbers: a call takes the letters named, not the vector
		test("letters_as_an_argument_of_a_split_local", [this]() {
			const std::string takes = "string any(var v) { return `${v}`; } string two(math::vec2 v) { return `${v}`; } string held(const math::vec2& v) { return `${v}`; } "
			                          "string both(var a, var b) { return `${a} ${b}`; } class Box { public: var held; Box(var h) : held(h) {} string show(var o) { return `${held} ${o}`; } }; ";
			const auto looped = [&](const std::string& kind, const std::string& change, const std::string& out) {
				return takes + "string run(" + kind + " p) { string out = \"\"; for (int i = 0; i < 2; ++i) { " + change + " out = " + out + "; } return out; } ";
			};
			gives(looped("math::vec3", "p.x += 1;", "any(p.xz) + any(p.zyx)") + "run(math::vec3(1, 2, 3))", "(3.0, 3.0)(3.0, 2.0, 3.0)", "a var parameter");
			gives(looped("math::vec3", "p.x += 1;", "two(p.yx) + held(p.xy)") + "run(math::vec3(1, 2, 3))", "(2.0, 3.0)(3.0, 2.0)", "a typed one and a const T&");
			gives(looped("math::vec3", "p.x += 1;", "both(p.yx, p.x) + both(p.x, p.yy) + both(p.xy, p)") + "run(math::vec3(1, 2, 3))", "(2.0, 3.0) 3.03.0 (2.0, 2.0)(3.0, 2.0) (3.0, 2.0, 3.0)", "beside a component and the vector");
			gives(looped("math::vec3", "p.x += 1;", "Box(p.xy).show(p.yz)") + "run(math::vec3(1, 2, 3))", "(3.0, 2.0) (2.0, 3.0)", "a constructor's and a method's");
			gives(looped("math::vec3", "p.x += 1; var f = [](var v) { return `${v}`; }; array<var> all = []; all.push(p.yx); all.push(p.zyx);", "f(p.zy) + to_string(all)") + "run(math::vec3(1, 2, 3))",
			      "(3.0, 2.0)[(2.0, 3.0), (3.0, 2.0, 3.0)]", "a lambda's and a push");
			gives(looped("math::vec3", "p.x += 1;", "to_string(p.xy.dot(p.yx)) + to_string(math::dot(p.xz, p.zy)) + to_string(math::vec3(p.zy, p.x))") + "run(math::vec3(1, 2, 3))", "12.015.0(3.0, 2.0, 3.0)", "the library's");
			gives(looped("math::color", "p.r *= 0.5;", "any(p.rgb) + any(p.bgra) + both(p.gb, p.a)") + "run(math::color(1, 0.5, 0.75, 0.25))", "(0.25, 0.5, 0.75)(0.75, 0.5, 0.25, 0.25)(0.5, 0.75) 0.25", "a color's");
			gives(looped("math::ivec3", "p.x += 1;", "any(p.xz) + both(p.zyx, p.y)") + "run(math::ivec3(1, 2, 3))", "(3, 3)(3, 2, 3) 2", "an ivec3's");
		});

		test("a_store_through_letters_is_refused", [this]() {
			const std::string v = "math::vec3 v; ";
			refused(v + "v.xy = math::vec2(1, 2);", "'v.xy' is a new vec2 and cannot be written: assign v.x and v.y", "a store");
			refused(v + "v.xy += math::vec2(1, 2);", "'v.xy' is a new vec2 and cannot be written: assign v.x and v.y", "a compound store");
			refused(v + "v.zyx = v;", "'v.zyx' is a new vec3 and cannot be written: assign v.z, v.y and v.x", "three, in their order");
			refused(v + "v.rg = math::vec2(1, 2);", "'v.rg' is a new vec2 and cannot be written: assign v.r and v.g", "by the letters written");
			refused(v + "v.xx = math::vec2(1, 2);", "'v.xx' is a new vec2 and cannot be written: assign v.x", "each once");
			refused(v + "v.xy.x = 1;", "'v.xy' is a new vec2 and cannot be written: assign v.x and v.y", "a component of it");
			refused(v + "v.xyz.xy = math::vec2(1, 2);", "'v.xyz' is a new vec3 and cannot be written: assign v.x, v.y and v.z", "letters of it");
			refused("math::color c; c.bgra = c;", "'c.bgra' is a new color and cannot be written: assign c.b, c.g, c.r and c.a", "a color's");
			refused("class Body { math::vec3 pos; } Body o; o.pos.xz = math::vec2(1, 2);", "'o.pos.xz' is a new vec2 and cannot be written: assign o.pos.x and o.pos.z", "a field's");
			refused("array<math::vec3> vs = [math::vec3()]; vs[0].xy = math::vec2(1, 2);", "'vs[0].xy' is a new vec2 and cannot be written: assign vs[0].x and vs[0].y", "an element's");
			refused(v + "v.xy++;", "'v.xy' is a new vec2 and cannot be written: assign v.x and v.y", "a step");
			refused(v + "auto& r = v.xy;", "'v.xy' is a new vec2 and cannot bind to a reference: drop the & to hold it as a value", "a reference");
			refused(v + "auto& r = v.xy.x;", "ake reference of non-lvalue expression", "a reference to a component of it");
			refused("void put(math::vec2& p) { p.x = 5; } " + v + "put(v.xy);", "'put' writes through parameter 'p'", "a parameter that writes");
			refused("math::vec2& part(math::vec3& p) { return p.xy; } " + v + "part(v);", "Function with reference return type must return an lvalue reference", "a returned reference");
		});

		test("a_store_through_letters_of_a_var_raises", [this]() {
			const auto kept = [](const std::string& statement) { return "var v = math::vec3(1, 2, 3); string m = \"\"; try { " + statement + " } catch (e) { m = e; } `${m} ${v}`"; };
			gives(kept("v.xy = math::vec2(8, 9);"), "'v.xy' is a new vec2 and cannot be written: assign v.x and v.y (1.0, 2.0, 3.0)", "a store");
			gives(kept("v.zy += math::vec2(8, 9);"), "'v.zy' is a new vec2 and cannot be written: assign v.z and v.y (1.0, 2.0, 3.0)", "a compound store");
			gives(kept("v.xy.x = 1;"), "Cannot assign to a member of a temporary: store the value in a variable first (1.0, 2.0, 3.0)", "a component of it");
			gives(raised("math::vec3 make() { return math::vec3(1, 2, 3); } make().xy = math::vec2(8, 9);"), "Cannot assign to a member of a temporary: store the value in a variable first", "a call's result has no component to name");
			gives("[[warn_mode]]; string late(math::vec3 v) { math::vec3 w = v; string m = \"\"; try { w.x = 7; w.zx = v.xy; } catch (e) { m = e; } return `${m} ${w}`; } late(math::vec3(1, 2, 3))",
			      "'w.zx' is a new vec2 and cannot be written: assign w.z and w.x (7.0, 2.0, 3.0)", "where the load only warns, the local keeps its name");
			const std::string named = "'v.zy' is a new vec2 and cannot be written: assign v.z and v.y (1.0, 2.0, 3.0)";
			gives("string late() { var v = math::vec3(1, 2, 3); string m = \"\"; try { v.zy = math::vec2(8, 9); } catch (e) { m = e; } return `${m} ${v}`; } late()", named, "a function's local");
			gives("string late() { var v = math::vec3(1, 2, 3); string m = \"\"; try { v.zy += math::vec2(8, 9); } catch (e) { m = e; } return `${m} ${v}`; } late()", named, "a compound store on it");
			gives("string late(var v) { string m = \"\"; try { v.zy = math::vec2(8, 9); } catch (e) { m = e; } return `${m} ${v}`; } late(math::vec3(1, 2, 3))", named, "a parameter");
			gives("string late() { var v = math::vec3(1, 2, 3); var f = [v]() { string m = \"\"; try { v.zy = math::vec2(8, 9); } catch (e) { m = e; } return `${m} ${v}`; }; return f(); } late()", named, "a capture");
			gives("var v = math::vec3(1, 2, 3); bool raised = false; try { v.xy++; } catch (e) { raised = true; } `${raised} ${v}`", "true (1.0, 2.0, 3.0)", "a step");
			refused("var v = math::vec3(1, 2, 3); auto& r = v.xy;", "Cannot take reference of non-lvalue expression", "a reference");
		});

		test("names_of_the_program_are_its_own", [this]() {
			gives("class Popup { int rgb = 0; string text = \"hit\"; } Popup f; f.rgb = 0xC80A14; f.rgb += 1; int& r = f.rgb; r -= 1; `${f.rgb == 0xC80A14} ${f.text}`", "true hit", "a field rgb");
			gives("class Cell { math::vec2 xy = math::vec2(1, 2); } Cell c; c.xy.x = 5; c.xy = c.xy.yx; var other = c; other.xy.y = 7; `${c.xy} ${other.xy}`", "(2.0, 5.0) (2.0, 7.0)", "a field xy that is a vector");
			gives("class Pal { array<int> rgb = [1, 2, 3]; } Pal p; p.rgb[1] = 9; to_string(p.rgb)", "[1, 9, 3]", "a field rgb that is an array");
			gives("class color3 { int r = 7; } color3 c; c.r += 1; math::color3 v = math::color3(1, 2, 3); `${c.r} ${v}`", "8 (1.0, 2.0, 3.0)", "a class color3 beside math::color3");
		});

		test("what_may_raise_raises_once", [this]() {
			gives(raised("math::ivec2 a = math::ivec2(6, 8); math::ivec2 b = math::ivec2(2, 0); math::ivec2 q = (a / b).xx;"), "Division by zero", "a component the letters drop still raises");
			gives("math::ivec2 a = math::ivec2(6, 8); math::ivec2 b = math::ivec2(2, 4); to_string((a / b).xx) + to_string((a * b).yx)", "(3, 3)(32, 12)", "one they repeat is worked out");
			gives("int calls = 0; function den() -> math::ivec2 { ++calls; return math::ivec2(2, 0); } string m = \"\"; try { var q = (math::ivec2(6, 8) / den()).xx; } catch (e) { m = e; } m + to_string(calls)", "Division by zero1", "the divisor is asked for once");
		});

		test("color3_is_a_vec3", [this]() {
			gives("math::color3 c = math::color3(1, 0.5, 0.25); math::vec3 v = c; c.r = 0.5; `${c} ${v} ${reflect::type_of(c)} ${c + v} ${c.xy}`", "(0.5, 0.5, 0.25) (1.0, 0.5, 0.25) math::vec3 (1.5, 1.0, 0.5) (0.5, 0.5)", "one type");
			gives("using math::color3; color3 lit(color3 c, float by) { return c * by; } array<color3> cs = [color3(1, 2, 3)]; auto make = math::color3; `${lit(cs[0], 2.0)} ${make(4, 5, 6)} ${reflect::type_of(cs[0])}`",
			      "(2.0, 4.0, 6.0) (4.0, 5.0, 6.0) math::vec3", "a parameter, a result, an element, a function value");
			gives(raised("var five = 5; math::color3(five);"), "math::vec3 expects one vector of 3 components", "the texts name the type");
		});

		test("a_color_of_a_vec3", [this]() {
			gives("`${math::color(math::vec3(0.25, 0.5, 0.75))} ${math::color(math::vec3(0.25, 0.5, 0.75), 0.5)} ${math::color(math::color3(1, 2, 3), 1)}`", "(0.25, 0.5, 0.75, 1.0) (0.25, 0.5, 0.75, 0.5) (1.0, 2.0, 3.0, 1.0)", "opaque, or with its alpha");
			const std::string refusal = "math::color does not take a math::ivec3: divide it as a math::vec3 (math::vec3(v) / 255.0), or name its components";
			gives(raised("math::ivec3 i = math::ivec3(200, 100, 50); math::color(i);"), refusal, "an ivec3 of channels to 255");
			gives(raised("var i = math::ivec3(200, 100, 50); math::color(i, 0.5);"), refusal, "and with an alpha");
			gives("math::ivec3 v = math::ivec3(255, 0, 255); `${math::color(math::vec3(v) / 255.0)} ${math::color(v.r / 255.0, v.g / 255.0, v.b / 255.0)}`", "(1.0, 0.0, 1.0, 1.0) (1.0, 0.0, 1.0, 1.0)", "both ways out");
			gives(raised("var one = 1; math::color(one, 2);"), "math::color expects a math::vec3 and an alpha as its two arguments", "two numbers");
			gives(raised("math::color c; math::color(c, 0.5);"), "math::color expects a math::vec3 and an alpha as its two arguments", "a color and an alpha");
			gives(raised("math::vec4 v; math::color(v);"), "math::color expects one color or one math::vec3", "a vec4");
			refused("math::color(1, 2);", "argument 1 of 'math::color': cannot pass 'int' where a vector or color is expected", "two numbers at the load");
		});

		test("a_mix_of_colors_and_of_their_letters", [this]() {
			gives("math::color red = math::color(1, 0, 0); math::color blue = math::color(0, 0, 1); `${math::lerp(red.rgb, blue.rgb, 0.5)} ${math::lerp(red, blue, 0.5) == math::color(math::lerp(red.rgb, blue.rgb, 0.5))}`",
			      "(0.5, 0.0, 0.5) false", "three letters mix by component, a color in OKLab");
		});

		test("json_keeps_the_names_x_y_z_w", [this]() {
			gives("to_json(math::vec3(1, 2, 3).bgr)", R"({"$type":"math::vec3","$val":{"x":3.0,"y":2.0,"z":1.0}})", "what is written");
			refused(R"(from_json("{\"$type\":\"math::vec2\",\"$val\":{\"r\":1.0,\"g\":2.0}}");)", "Malformed math::vec2 component in JSON", "what is read");
		});
	}
};

} // namespace jai::foundry::tests

using vector_letters_tests = jai::foundry::tests::vector_letters_tests;
FOUNDRY_REGISTER(vector_letters_tests)
