// A var keeps an enum value's enum wherever it comes from, straight and in loops, held to the text its consumers give
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class enum_element_read_tests : public suite {
public:
	enum_element_read_tests() : suite("Enum Element Reads") {}

	struct shape {
		const char* name;
		const char* body;
		const char* expected;   // null: the probe's text for a kept Color::green, `kept` times over
		int kept = 1;
	};

	static constexpr const char* k_kept = "Color,green,amb,color,decl,store,true,{\"$type\":\"Color\",\"$val\":1},true,green,sw";

	static constexpr const char* k_declarations = R"JAI(enum Color { red, green }
enum Shape { circle, square }
int f(int a) { return 1; }
int f(float a) { return 2; }
string g(Color c) { return "color"; }
function probe(var v) -> string {
	string o = reflect::type_of(v) + "," + to_string(v) + ",";
	try { o += to_string(f(v)); } catch (e) { o += "amb"; }
	o += ",";
	try { o += g(v); } catch (e) { o += "notcolor"; }
	try { Color c = v; o += ",decl"; } catch (e) { o += ",nodecl"; }
	try { array<Color> a = [Color::red]; a[0] = v; o += ",store"; } catch (e) { o += ",nostore"; }
	o += "," + to_string(v == Color::green) + "," + to_json(v) + "," + to_string(v == 1) + "," + `${v}`;
	switch (v) { case Color::green: o += ",sw"; break; default: o += ",nosw"; }
	return o;
}
class Holder {
	Color color = Color::green; var any = Color::green; array<Color> list = [Color::green]; array<var> anys = [Color::green];
	map<string, var> vm = {"k": Color::green}; map<string, Color> cm = {"k": Color::green};
	int pick(int a) { return 1; }
	int pick(float a) { return 2; }
	function get() { return anys[0]; }
	function gett() { return list[0]; }
	function inside_var() -> string { var a = anys[0]; return probe(a); }
	function inside_var_i(int i) -> string { var a = anys[i]; return probe(a); }
	function inside_typed() -> string { var a = list[0]; return probe(a); }
	function inside_this() -> string { var a = this.anys[0]; return probe(a); }
	function inside_field() -> string { var a = color; return probe(a); }
	function inside_store(int i) -> string { color = Color::red; color = anys[i]; return probe(color); }
	function inside_list_store(int i) -> string { list[i] = anys[i]; return probe(list[0]); }
	function inside_map() -> string { var a = vm["k"]; return probe(a); }
	function inside_overload(int i) -> string { var a = anys[i]; var b = list[i]; string o = ""; try { o += to_string(pick(a)); } catch (e) { o += "amb"; } try { o += to_string(pick(b)); } catch (e) { o += "amb"; } return o; }
	function loop_last() -> string { anys = [Color::red, Color::red, Color::green]; var last = 0; for (int j = 0; j < 3; ++j) { var e = anys[j]; last = e; } return probe(last); }
	function loop_last_typed() -> string { list = [Color::red, Color::red, Color::green]; var last = 0; for (int j = 0; j < 3; ++j) { last = list[j]; } return probe(last); }
	function loop_field() -> string { var last = 0; for (int j = 0; j < 3; ++j) { last = any; var c = color; last = c; } return probe(last); }
}
function elem(array<var>& a, int i) { return a[i]; }
function give() -> Color { return Color::green; }
function give_var() { return Color::green; }
function give_of(array<var>& a, int i) -> var { var e = a[i]; return e; }
string f2(int a) { return "int"; }
string f2(Color a) { return "Color"; }
function id(var v) { return v; }
function first_of(array<var>& a) { return a[0]; }
function pick_of(array<Color>& a, int i) -> Color { return a[i]; }
function as_var(Color c) -> var { return c; }
function elem_color(array<var>& a, int i) -> Color { return a[i]; }
function set_enum(var& x) { x = Color::green; }
function set_from(var& x, array<var>& a) { x = a[2]; }
class Box {
	var any = 3; Color color = Color::red; array<var> anys = [Color::red, Color::red, Color::green]; static var shared = 0;
	function get_any() { return any; }
	function get_color() -> Color { return color; }
	function fill(array<var>& a, int i) -> string { any = a[i]; color = a[i]; return probe(any) + probe(color); }
	function fill_loop(array<var>& a) -> string { for (int j = 0; j < 3; ++j) { any = a[j]; color = a[j]; } return probe(any) + probe(color); }
	function fill_this(array<var>& a) -> string { for (int j = 0; j < 3; ++j) { this.any = a[j]; this.color = a[j]; } return probe(any) + probe(color); }
	function read_loop() -> string { var last = 0; var last2 = 0; for (int j = 0; j < 3; ++j) { last = anys[j]; var e = this.anys[j]; last2 = e; } return probe(last) + probe(last2); }
}
var GV = Color::green;
Color GC = Color::green;
array<var> GES = [Color::red, Color::red, Color::green];
array<Color> GTS = [Color::red, Color::red, Color::green];
)JAI";

	static constexpr const char* k_locals = R"JAI(array<var> anys = [Color::green, 1];
array<Color> typed = [Color::green];
map<string, var> m = {"k": Color::green};
map<string, Color> tm = {"k": Color::green};
map<int, var> im = {0: Color::green};
array<array<Color>> nested = [[Color::green]];
array<var> nv = [[Color::green]];
array<array<var>> na = [[Color::green]];
Holder h;
int i = 0;
string k = "k";
array<var> es = [Color::red, Color::red, Color::green];
array<Color> ts = [Color::red, Color::red, Color::green];
map<int, var> ims = {0: Color::red, 1: Color::red, 2: Color::green};
map<int, Color> tms = {0: Color::red, 1: Color::red, 2: Color::green};
)JAI";

	static std::string in_function(const std::string& body) {
		return std::string(k_declarations) + "function drive() -> string {\n" + k_locals + body + "\n}\ndrive();\n";
	}

	static std::string at_top_level(const std::string& body) {
		return std::string(k_declarations) + k_locals + "string result = \"\";\n" + body + "\nresult;\n";
	}

	static std::string run(const std::string& script, bool proofs) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->type_proofs(proofs);
		try { return e->execute(script).as_string(); }
		catch (const std::exception& ex) { return std::string("throw: ") + ex.what(); }
	}

	void hold(const std::vector<shape>& shapes, bool top_level = false) {
		for (const shape& s : shapes) {
			const std::string script = top_level ? at_top_level(s.body) : in_function(s.body);
			std::string expected = s.expected ? s.expected : "";
			for (int i = 0; !s.expected && i < s.kept; ++i) { expected += k_kept; }
			check_eq(expected, run(script, true), std::string(s.name) + ": proofs on");
			check_eq(expected, run(script, false), std::string(s.name) + ": proofs off");
		}
	}

	void forge_tests() override {
		// a var or auto declared from an element of array<var> or array<E> in a function, a method or a lambda
		test("a_var_declared_from_an_element_keeps_its_enum", [this]() {
			hold({
				{"var from array<var>[0]", R"JAI(var x = anys[0]; return probe(x);)JAI", nullptr},
				{"var from array<var>[i]", R"JAI(var x = anys[i]; return probe(x);)JAI", nullptr},
				{"var from array<var>[i + 0]", R"JAI(var x = anys[i + 0]; return probe(x);)JAI", nullptr},
				{"auto from array<var>[0]", R"JAI(auto x = anys[0]; return probe(x);)JAI", nullptr},
				{"auto from array<var>[i]", R"JAI(auto x = anys[i]; return probe(x);)JAI", nullptr},
				{"var from array<Color>[0]", R"JAI(var x = typed[0]; return probe(x);)JAI", nullptr},
				{"var from array<Color>[i]", R"JAI(var x = typed[i]; return probe(x);)JAI", nullptr},
				{"auto from array<Color>[i]", R"JAI(auto x = typed[i]; return probe(x);)JAI", nullptr},
				{"var from a nested typed element", R"JAI(var x = nested[i][i]; return probe(x);)JAI", nullptr},
				{"var from a nested var element", R"JAI(var x = nv[i][i]; var y = na[i][i]; return probe(x) + probe(y);)JAI", nullptr, 2},
				{"var from a field's typed array", R"JAI(var x = h.list[i]; return probe(x);)JAI", nullptr},
				{"var from a field's var array", R"JAI(var x = h.anys[i]; return probe(x);)JAI", nullptr},
				{"var from a field", R"JAI(var x = h.color; var y = h.any; auto z = h.any; return probe(x) + probe(y) + probe(z);)JAI", nullptr, 3},
				{"var from a call", R"JAI(var x = h.get(); var y = h.gett(); var z = elem(anys, i); var w = give(); var u = give_var(); return probe(x) + probe(y) + probe(z) + probe(w) + probe(u);)JAI", nullptr, 5},
				{"var from a var and from a constant", R"JAI(var y = Color::green; var x = y; auto z = Color::green; return probe(x) + probe(z);)JAI", nullptr, 2},
				{"var from a conditional of elements", R"JAI(var x = i == 0 ? anys[0] : anys[1]; var y = i == 0 ? typed[0] : typed[0]; return probe(x) + probe(y);)JAI", nullptr, 2},
				{"var& to an element", R"JAI(var& x = anys[i]; return probe(x);)JAI", nullptr},
				{"a copy of the var", R"JAI(var x = anys[i]; var y = x; auto z = x; return probe(y) + probe(z);)JAI", nullptr, 2},
				{"arithmetic over the element is an int", R"JAI(var x = anys[i]; var y = anys[i] + 0; var z = typed[i] + 1; var n = -anys[i]; return reflect::type_of(x) + reflect::type_of(y) + reflect::type_of(z) + to_string(z) + reflect::type_of(n) + to_string(n);)JAI", R"JAI(Colorintint2int-1)JAI"},
				{"in a method", R"JAI(return h.inside_var() + h.inside_var_i(0) + h.inside_typed() + h.inside_this() + h.inside_field();)JAI", nullptr, 5},
				{"an overloaded method", R"JAI(return h.inside_overload(0);)JAI", R"JAI(ambamb)JAI"},
				{"in a lambda by reference", R"JAI(auto lam = [&]() { var e = anys[i]; return probe(e); }; return lam();)JAI", nullptr},
				{"in a lambda by copy", R"JAI(auto lam = [=]() { var e = anys[i]; return probe(e); }; return lam();)JAI", nullptr},
				{"a var parameter's element", R"JAI(auto fn = [](var a, int j) { var x = a[j]; return probe(x); }; return fn(anys, 0) + fn(typed, 0);)JAI", nullptr, 2},
				{"an array<var> parameter's element", R"JAI(auto fn = [](array<var> a, int j) { var x = a[j]; return probe(x); }; return fn(anys, 0);)JAI", nullptr},
				{"an array<var>& parameter's element", R"JAI(auto fn = [](array<var>& a, int j) { var x = a[j]; return probe(x); }; return fn(anys, 0);)JAI", nullptr},
				{"a const array<Color>& parameter's element", R"JAI(auto fn = [](const array<Color>& a, int j) { var x = a[j]; return probe(x); }; return fn(typed, 0);)JAI", nullptr},
				{"returned through a var local", R"JAI(return probe(give_of(anys, 0));)JAI", nullptr},
			});
		});

		// the same from a map's value, and the value as a key
		test("a_var_declared_from_a_map_value_keeps_its_enum", [this]() {
			hold({
				{"var from map<string, var>", R"JAI(var x = m["k"]; return probe(x);)JAI", nullptr},
				{"var from map<string, var> at a variable key", R"JAI(var x = m[k]; return probe(x);)JAI", nullptr},
				{"auto from map<string, var>", R"JAI(auto x = m["k"]; return probe(x);)JAI", nullptr},
				{"var from map<string, Color>", R"JAI(var x = tm["k"]; return probe(x);)JAI", nullptr},
				{"auto from map<string, Color>", R"JAI(auto x = tm["k"]; return probe(x);)JAI", nullptr},
				{"var from map<int, var>", R"JAI(var x = im[i]; return probe(x);)JAI", nullptr},
				{"var from a field's map", R"JAI(var x = h.vm["k"]; return probe(x);)JAI", nullptr},
				{"in a method", R"JAI(return h.inside_map();)JAI", nullptr},
				{"as a var map's key", R"JAI(map<var, int> kv = {}; var x = anys[i]; kv[x] = 1; for (auto [kk, vv] : kv) { return probe(kk); } return "";)JAI", nullptr},
				{"as an enum map's key", R"JAI(map<Color, int> km = {}; var x = anys[i]; km[x] = 1; km[anys[i]] = 2; return to_string(km.size()) + to_string(km[Color::green]);)JAI", R"JAI(12)JAI"},
			});
		});

		// an enum declaration takes its enum, an int or float declaration the number, another enum's and a plain int are refused by name
		test("a_typed_declaration_from_an_enum_element_takes_its_own_row", [this]() {
			hold({
				{"Color from array<var>", R"JAI(Color x = anys[i]; return probe(x);)JAI", nullptr},
				{"Color from array<Color>", R"JAI(Color x = typed[i]; return probe(x);)JAI", nullptr},
				{"int from array<var>", R"JAI(int x = anys[i]; return probe(x);)JAI", R"JAI(int,1,1,notcolor,nodecl,nostore,true,1,true,1,sw)JAI"},
				{"int from array<Color>", R"JAI(int x = typed[i]; return probe(x);)JAI", R"JAI(int,1,1,notcolor,nodecl,nostore,true,1,true,1,sw)JAI"},
				{"int from a map", R"JAI(int x = m["k"]; return probe(x);)JAI", R"JAI(int,1,1,notcolor,nodecl,nostore,true,1,true,1,sw)JAI"},
				{"float from array<var>", R"JAI(float x = anys[i]; return reflect::type_of(x) + to_string(x);)JAI", R"JAI(float1.0)JAI"},
				{"another enum from array<var>", R"JAI(try { Shape x = anys[i]; return probe(x); } catch (e) { return e.message; })JAI", R"JAI(Cannot initialize 'x' (declared Shape) with Color)JAI"},
				{"another enum's element", R"JAI(array<var> ss = [Shape::square]; string o = ""; try { Color c = ss[i]; o += "decl"; } catch (e) { o += e.message; } try { typed[i] = ss[i]; o += "store"; } catch (e) { o += e.message; } return o;)JAI", R"JAI(Cannot initialize 'c' (declared Color) with ShapeCannot assign 'Shape' to element of type 'Color')JAI"},
				{"another enum's element through a var", R"JAI(array<var> ss = [Shape::square]; var s = ss[i]; string o = ""; try { Color c = s; o += "decl"; } catch (e) { o += e.message; } try { typed[i] = s; o += "store"; } catch (e) { o += e.message; } return o;)JAI", R"JAI(Cannot initialize 'c' (declared Color) with ShapeCannot assign 'Shape' to element of type 'Color')JAI"},
				{"a plain int element", R"JAI(array<var> ss = [1]; var s = ss[i]; string o = ""; try { Color c = s; o += "decl"; } catch (e) { o += e.message; } try { typed[i] = s; o += "store"; } catch (e) { o += e.message; } try { typed[i] = ss[i]; o += "store"; } catch (e) { o += e.message; } return o;)JAI", R"JAI(Cannot initialize 'c' (declared Color) with intCannot assign 'int' to element of type 'Color'Cannot assign 'int' to element of type 'Color')JAI"},
			});
		});

		// an element assigned to a var, an enum local, an element, a field or a map value, passed, compared and written
		test("an_element_stored_into_a_slot_keeps_its_enum", [this]() {
			hold({
				{"into a var", R"JAI(var x; x = anys[i]; return probe(x);)JAI", nullptr},
				{"a typed element into a var", R"JAI(var x = 5; x = typed[i]; return probe(x);)JAI", nullptr},
				{"a map value into a var", R"JAI(var x = 5; x = m["k"]; return probe(x);)JAI", nullptr},
				{"a var into a var", R"JAI(var y = anys[i]; var x = 5; x = y; return probe(x);)JAI", nullptr},
				{"into an auto", R"JAI(auto x = anys[1]; x = anys[i]; return probe(x);)JAI", nullptr},
				{"into an enum local", R"JAI(Color x = Color::red; x = anys[i]; return probe(x);)JAI", nullptr},
				{"into an int local", R"JAI(int x = 7; x = anys[i]; return probe(x);)JAI", R"JAI(int,1,1,notcolor,nodecl,nostore,true,1,true,1,sw)JAI"},
				{"into an enum element", R"JAI(typed[i] = anys[i]; return probe(typed[0]);)JAI", nullptr},
				{"into an enum element at a constant", R"JAI(typed[0] = anys[0]; return probe(typed[0]);)JAI", nullptr},
				{"a map value into an enum element", R"JAI(typed[i] = m["k"]; return probe(typed[0]);)JAI", nullptr},
				{"pushed into an enum array", R"JAI(typed.push(anys[i]); return probe(typed[1]);)JAI", nullptr},
				{"into a var element", R"JAI(anys[1] = anys[0]; return probe(anys[1]);)JAI", nullptr},
				{"a typed element into a var element", R"JAI(anys[1] = typed[i]; return probe(anys[1]);)JAI", nullptr},
				{"into an enum field", R"JAI(h.color = Color::red; h.color = anys[i]; return probe(h.color);)JAI", nullptr},
				{"into a var field", R"JAI(h.any = 3; h.any = anys[i]; return probe(h.any);)JAI", nullptr},
				{"a typed element into a var field", R"JAI(h.any = 3; h.any = typed[i]; return probe(h.any);)JAI", nullptr},
				{"into an enum map value", R"JAI(tm["z"] = anys[i]; return probe(tm["z"]);)JAI", nullptr},
				{"a typed element into a var map value", R"JAI(m["z"] = typed[i]; return probe(m["z"]);)JAI", nullptr},
				{"in a method", R"JAI(return h.inside_store(0) + h.inside_list_store(0);)JAI", nullptr, 2},
				{"as an argument", R"JAI(return probe(anys[i]) + probe(typed[i]) + probe(m["k"]) + probe(elem(anys, i));)JAI", nullptr, 4},
				{"compared", R"JAI(return to_string(anys[i] == Color::green) + to_string(typed[i] == Color::green) + to_string(anys[i] == typed[i]);)JAI", R"JAI(truetruetrue)JAI"},
				{"into json", R"JAI(var x = anys[i]; array<var> o = [x, anys[i]]; return to_json(o);)JAI", R"JAI([{"$type":"Color","$val":1},{"$type":"Color","$val":1}])JAI"},
			});
		});

		// range-for and counted loops whose locals take elements
		test("a_loop_over_elements_keeps_each_enum", [this]() {
			hold({
				{"for var over array<Color>", R"JAI(for (var e : typed) { return probe(e); } return "";)JAI", nullptr},
				{"for auto over array<Color>", R"JAI(for (auto e : typed) { return probe(e); } return "";)JAI", nullptr},
				{"for var over array<var>", R"JAI(for (var e : anys) { return probe(e); } return "";)JAI", nullptr},
				{"for auto over array<var>", R"JAI(for (auto e : anys) { return probe(e); } return "";)JAI", nullptr},
				{"for var& over array<var>", R"JAI(for (var& e : anys) { return probe(e); } return "";)JAI", nullptr},
				{"for over a map", R"JAI(for (auto [kk, vv] : m) { return probe(vv); } return "";)JAI", nullptr},
				{"for var, the last kept", R"JAI(var last = 0; for (var e : es) { last = e; } return probe(last);)JAI", nullptr},
				{"for auto, the last kept", R"JAI(var last = 0; for (auto e : es) { last = e; } return probe(last);)JAI", nullptr},
				{"for var over array<Color>, the last kept", R"JAI(var last = 0; for (var e : ts) { last = e; } return probe(last);)JAI", nullptr},
				{"for auto over array<Color>, the last kept", R"JAI(var last = 0; for (auto e : ts) { last = e; } return probe(last);)JAI", nullptr},
				{"for const auto&, the last kept", R"JAI(var last = 0; for (const auto& e : es) { last = e; } return probe(last);)JAI", nullptr},
				{"for var, copied into a var", R"JAI(var last = 0; for (var e : es) { var c = e; last = c; } return probe(last);)JAI", nullptr},
				{"counted by comparison", R"JAI(int n = 0; for (var e : es) { if (e == Color::green) { n += 1; } } for (int j = 0; j < 3; ++j) { if (es[j] == Color::red) { n += 10; } if (ts[j] == Color::red) { n += 100; } } return to_string(n);)JAI", R"JAI(221)JAI"},
				{"a var takes each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = es[j]; } return probe(last);)JAI", nullptr},
				{"a var takes each enum element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = ts[j]; } return probe(last);)JAI", nullptr},
				{"a var declared from each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = es[j]; last = e; } return probe(last);)JAI", nullptr},
				{"a var declared from each enum element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = ts[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an auto declared from each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { auto e = es[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an auto declared from each enum element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { auto e = ts[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an enum local takes each var element", R"JAI(Color last = Color::red; for (int j = 0; j < 3; ++j) { last = es[j]; } return probe(last);)JAI", nullptr},
				{"an enum declared from each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { Color e = es[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an int declared from each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { int e = es[j]; last = e; } return reflect::type_of(last) + to_string(last);)JAI", R"JAI(int1)JAI"},
				{"a float declared from each var element", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { float e = es[j]; last = e; } return reflect::type_of(last) + to_string(last);)JAI", R"JAI(float1.0)JAI"},
				{"a conditional of elements", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = j < 2 ? es[j] : ts[j]; last = e; } return probe(last);)JAI", nullptr},
				{"a while", R"JAI(var last = 0; int j = 0; while (j < 3) { var e = es[j]; last = e; ++j; } return probe(last);)JAI", nullptr},
				{"a while storing", R"JAI(int j = 0; var e = 0; while (j < 1) { e = anys[j]; ++j; } return probe(e);)JAI", nullptr},
				{"nested loops", R"JAI(var last = 0; for (int a = 0; a < 2; ++a) { for (int j = 0; j < 3; ++j) { var e = es[j]; last = e; } } return probe(last);)JAI", nullptr},
				{"a call in the body", R"JAI(string o = ""; for (int j = 2; j < 3; ++j) { var e = es[j]; o += probe(e); var t = ts[j]; o += probe(t); } return o;)JAI", nullptr, 2},
				{"summed", R"JAI(var total = 0; for (int j = 0; j < 3; ++j) { var e = es[j]; total += e; total += ts[j]; } return reflect::type_of(total) + to_string(total);)JAI", R"JAI(int2)JAI"},
				{"elements of every kind", R"JAI(array<var> mix = [1, 2.5, Color::green, true, 7]; string o = ""; for (int j = 0; j < 5; ++j) { var e = mix[j]; o += reflect::type_of(e) + " "; } return o;)JAI", R"JAI(int float Color bool int )JAI"},
				{"a var taking ints and enums in turn", R"JAI(array<var> mix = [1, Color::green, 7, Color::green]; string o = ""; var last = 0; for (int j = 0; j < 4; ++j) { last = mix[j]; o += reflect::type_of(last) + " "; } return o;)JAI", R"JAI(int Color int Color )JAI"},
				{"an enum ahead of ints", R"JAI(array<var> mix = [Color::green, 7, 8, 9]; int n = 0; var last = 0; for (int j = 0; j < 4; ++j) { var e = mix[j]; last = e; n += e; } return reflect::type_of(last) + to_string(n);)JAI", R"JAI(int25)JAI"},
				{"ints ahead of an enum", R"JAI(array<var> mix = [7, 8, 9, Color::green]; int n = 0; var last = 0; for (int j = 0; j < 4; ++j) { var e = mix[j]; last = e; n += e; } return reflect::type_of(last) + to_string(n);)JAI", R"JAI(Color25)JAI"},
				{"a swap of vars", R"JAI(var a = es[2]; var b = es[0]; for (int j = 0; j < 3; ++j) { var t = a; a = b; b = t; } return probe(b);)JAI", nullptr},
				{"a sort's swap over array<var>", R"JAI(array<var> o = [Color::green, Color::red, Color::green]; for (int j = 0; j + 1 < 3; ++j) { if (o[j] > o[j + 1]) { var t = o[j]; o[j] = o[j + 1]; o[j + 1] = t; } } return probe(o[2]) + probe(o[1]);)JAI", nullptr, 2},
				{"a sort's swap over array<Color> through a var", R"JAI(array<Color> o = [Color::green, Color::red, Color::green]; for (int j = 0; j + 1 < 3; ++j) { if (o[j] > o[j + 1]) { var t = o[j]; o[j] = o[j + 1]; o[j + 1] = t; } } return probe(o[2]) + probe(o[1]);)JAI", nullptr, 2},
				{"a sort's swap over array<Color> through an auto", R"JAI(array<Color> o = [Color::green, Color::red, Color::green]; for (int j = 0; j + 1 < 3; ++j) { if (o[j] > o[j + 1]) { auto t = o[j]; o[j] = o[j + 1]; o[j + 1] = t; } } return probe(o[2]) + probe(o[1]);)JAI", nullptr, 2},
				{"in a method", R"JAI(return h.loop_last() + h.loop_last_typed() + h.loop_field();)JAI", nullptr, 3},
			});
		});

		// an enum local a counted loop declares, passed to a call as its slot holds it
		test("a_loops_enum_local_passes_its_enum_to_a_call", [this]() {
			hold({
				{"an enum declared from each enum element, passed", R"JAI(string o = ""; for (int j = 0; j < 3; ++j) { Color x = ts[j]; o += to_string(x) + ","; } return o;)JAI", R"JAI(red,red,green,)JAI"},
				{"a copy of it, passed", R"JAI(string o = ""; for (int j = 0; j < 3; ++j) { Color x = ts[j]; Color y = x; o += to_string(y); } return o;)JAI", R"JAI(redredgreen)JAI"},
				{"passed to a var parameter", R"JAI(string o = ""; for (int j = 2; j < 3; ++j) { Color x = ts[j]; o += probe(x); } return o;)JAI", nullptr},
			});
		});

		// elements stored into arrays, maps and fields from a loop
		test("a_loops_stores_keep_each_enum", [this]() {
			hold({
				{"a var element takes each var element", R"JAI(array<var> o = [1, 1, 1]; for (int j = 0; j < 3; ++j) { o[j] = es[j]; } return probe(o[2]);)JAI", nullptr},
				{"a var element takes each enum element", R"JAI(array<var> o = [1, 1, 1]; for (int j = 0; j < 3; ++j) { o[j] = ts[j]; } return probe(o[2]);)JAI", nullptr},
				{"an enum element takes each var element", R"JAI(array<Color> o = [Color::red, Color::red, Color::red]; for (int j = 0; j < 3; ++j) { o[j] = es[j]; } return probe(o[2]);)JAI", nullptr},
				{"an enum element takes a var local", R"JAI(array<Color> o = [Color::red, Color::red, Color::red]; for (int j = 0; j < 3; ++j) { var e = es[j]; o[j] = e; } return probe(o[2]);)JAI", nullptr},
				{"a var element takes a var local", R"JAI(array<var> o = [1, 1, 1]; for (int j = 0; j < 3; ++j) { var e = ts[j]; o[j] = e; } return probe(o[2]);)JAI", nullptr},
				{"pushed into a var array", R"JAI(array<var> o = []; for (int j = 0; j < 3; ++j) { o.push(es[j]); } array<var> p = []; for (int j = 0; j < 3; ++j) { p.push(ts[j]); } return probe(o[2]) + probe(p[2]);)JAI", nullptr, 2},
				{"pushed into an enum array", R"JAI(array<Color> o = []; for (int j = 0; j < 3; ++j) { o.push(es[j]); } return probe(o[2]);)JAI", nullptr},
				{"a var local pushed into a var array", R"JAI(array<var> o = []; for (int j = 0; j < 3; ++j) { var e = ts[j]; o.push(e); } return probe(o[2]);)JAI", nullptr},
				{"a var local pushed into an enum array", R"JAI(array<Color> o = []; for (int j = 0; j < 3; ++j) { var e = es[j]; o.push(e); } return probe(o[2]);)JAI", nullptr},
				{"a var local pushed into an untyped array", R"JAI(var o = []; for (int j = 0; j < 3; ++j) { var e = es[j]; o.push(e); } return probe(o[2]);)JAI", nullptr},
				{"a var map value takes each var element", R"JAI(map<int, var> o = {0: 1, 1: 1, 2: 1}; for (int j = 0; j < 3; ++j) { o[j] = es[j]; } return probe(o[2]);)JAI", nullptr},
				{"a var map value takes a var local", R"JAI(map<int, var> o = {0: 1, 1: 1, 2: 1}; for (int j = 0; j < 3; ++j) { var e = ts[j]; o[j] = e; } return probe(o[2]);)JAI", nullptr},
				{"an enum map value takes each var element", R"JAI(map<int, Color> o = {}; for (int j = 0; j < 3; ++j) { o[j] = es[j]; } return probe(o[2]);)JAI", nullptr},
				{"a var field takes each var element", R"JAI(h.any = 3; for (int j = 0; j < 3; ++j) { h.any = es[j]; } return probe(h.any);)JAI", nullptr},
				{"an enum field takes each var element", R"JAI(h.color = Color::red; for (int j = 0; j < 3; ++j) { h.color = es[j]; } return probe(h.color);)JAI", nullptr},
				{"a var field takes a var local", R"JAI(h.any = 3; for (int j = 0; j < 3; ++j) { var e = ts[j]; h.any = e; } return probe(h.any);)JAI", nullptr},
			});
		});

		// map values, fields, results, globals and constants read in a loop
		test("a_loop_reading_other_places_keeps_each_enum", [this]() {
			hold({
				{"a var map's value", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = ims[j]; } return probe(last);)JAI", nullptr},
				{"a var declared from a var map's value", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = ims[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an enum map's value", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = tms[j]; } return probe(last);)JAI", nullptr},
				{"a var declared from an enum map's value", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = tms[j]; last = e; } return probe(last);)JAI", nullptr},
				{"a var field", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = h.any; } return probe(last);)JAI", nullptr},
				{"an enum field", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = h.color; } return probe(last);)JAI", nullptr},
				{"a var declared from a var field", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = h.any; last = e; } return probe(last);)JAI", nullptr},
				{"a var declared from an enum field", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = h.color; last = e; } return probe(last);)JAI", nullptr},
				{"a field's var array", R"JAI(h.anys = es; var last = 0; for (int j = 0; j < 3; ++j) { last = h.anys[j]; } return probe(last);)JAI", nullptr},
				{"a call's enum result", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = give(); } return probe(last);)JAI", nullptr},
				{"a call's var result", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = give_var(); } return probe(last);)JAI", nullptr},
				{"a var declared from a call's result", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = give(); last = e; var u = give_var(); last = u; } return probe(last);)JAI", nullptr},
				{"a call's element result", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = elem(es, j); } return probe(last);)JAI", nullptr},
				{"a method's result", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = h.get(); var e = h.gett(); last = e; } return probe(last);)JAI", nullptr},
				{"a var global", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = GV; } return probe(last);)JAI", nullptr},
				{"an enum global", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = GC; } return probe(last);)JAI", nullptr},
				{"a var declared from a global", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = GV; last = e; var c = GC; last = c; } return probe(last);)JAI", nullptr},
				{"a global var array", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = GES[j]; } return probe(last);)JAI", nullptr},
				{"a global enum array", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = GTS[j]; last = e; } return probe(last);)JAI", nullptr},
				{"an enum constant", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = Color::green; } return probe(last);)JAI", nullptr},
				{"a var declared from an enum constant", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = Color::green; last = e; } return probe(last);)JAI", nullptr},
				{"a cast", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { last = cast<Color>(1); } return probe(last);)JAI", nullptr},
				{"a parallel body's captured arrays", R"JAI(array<string> o = ["", "", ""]; parallel_for (auto& s : o) { var e = es[2]; var t = ts[2]; try { Color c = e; Color d = t; s = "kept"; } catch (err) { s = "lost"; } } return o[0] + o[2];)JAI", R"JAI(keptkept)JAI"},
			});
		});

		// overloads, parameters, results, getters, by-reference writes, bare fields, captures, builtin reads and callbacks
		test("calls_and_methods_pass_and_return_the_enum", [this]() {
			hold({
				{"an overload over the enum and int", R"JAI(var x = anys[i]; var y = typed[i]; return f2(x) + f2(y) + f2(anys[i]) + f2(typed[i]) + f2(anys[1]) + f2(m["k"]);)JAI", R"JAI(ColorColorColorColorintColor)JAI"},
				{"an overload in a loop", R"JAI(string o = ""; for (int j = 0; j < 3; ++j) { var e = es[j]; o += f2(e) + f2(es[j]) + f2(ts[j]); } return o;)JAI", R"JAI(ColorColorColorColorColorColorColorColorColor)JAI"},
				{"through an identity function", R"JAI(var x = id(anys[i]); var y = id(typed[i]); var z = first_of(anys); var w = pick_of(typed, 0); return probe(x) + probe(y) + probe(z) + probe(w);)JAI", nullptr, 4},
				{"through an identity function in a loop", R"JAI(var last = 0; var l2 = 0; var l3 = 0; for (int j = 0; j < 3; ++j) { last = id(es[j]); var e = id(ts[j]); l2 = e; l3 = pick_of(ts, j); } return probe(last) + probe(l2) + probe(l3);)JAI", nullptr, 3},
				{"a return's conversion", R"JAI(var x = as_var(typed[i]); var z = elem_color(anys, i); return probe(x) + probe(z);)JAI", nullptr, 2},
				{"a typed declaration from a call", R"JAI(int x = give(); float y = give(); Color z = give_var(); var w = give(); int a = give_var(); return reflect::type_of(x) + reflect::type_of(y) + to_string(y) + probe(z) + probe(w) + reflect::type_of(a);)JAI", R"JAI(intfloat1.0Color,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swint)JAI"},
				{"a typed declaration from a call in a loop", R"JAI(var last = 0; var l2 = 0; for (int j = 0; j < 3; ++j) { int x = give(); last = x; Color z = elem_color(es, j); l2 = z; } return reflect::type_of(last) + probe(l2);)JAI", R"JAI(intColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,sw)JAI"},
				{"a by-reference callee writes the enum", R"JAI(var x = 5; set_enum(x); var y = 5; set_from(y, es); return probe(x) + probe(y);)JAI", nullptr, 2},
				{"a by-reference callee writes the enum in a loop", R"JAI(var x = 5; var y = 5; int n = 0; for (int j = 0; j < 3; ++j) { n += j; set_enum(x); set_from(y, es); } return probe(x) + probe(y) + to_string(n);)JAI", R"JAI(Color,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,sw3)JAI"},
				{"a getter", R"JAI(Box b; b.any = anys[i]; b.color = typed[i]; var x = b.get_any(); var y = b.get_color(); return probe(x) + probe(y);)JAI", nullptr, 2},
				{"a getter in a loop", R"JAI(Box b; b.any = anys[0]; b.color = typed[0]; var last = 0; var l2 = 0; for (int j = 0; j < 3; ++j) { last = b.get_any(); var e = b.get_color(); l2 = e; } return probe(last) + probe(l2);)JAI", nullptr, 2},
				{"a method storing bare fields", R"JAI(Box b; return b.fill(es, 2) + b.fill_loop(es) + b.fill_this(es) + b.read_loop();)JAI", nullptr, 8},
				{"a static field", R"JAI(Box::shared = anys[i]; var x = Box::shared; for (int j = 0; j < 3; ++j) { Box::shared = es[j]; } return probe(x) + probe(Box::shared);)JAI", nullptr, 2},
				{"captured by a lambda", R"JAI(var x = anys[i]; auto a = [=]() { return probe(x); }; auto b = [&]() { return probe(x); }; auto c = [x]() { var y = x; return probe(y); }; return a() + b() + c();)JAI", nullptr, 3},
				{"a call's result stored into elements", R"JAI(array<var> ov = [1, 1, 1]; ov[i] = give_var(); ov[1] = elem(es, 2); ov[2] = id(es[2]); array<Color> ot = [Color::red, Color::red]; ot[i] = give_var(); ot[1] = elem(es, 2); return probe(ov[0]) + probe(ov[1]) + probe(ov[2]) + probe(ot[0]) + probe(ot[1]);)JAI", nullptr, 5},
				{"a call's result pushed", R"JAI(array<var> pv = []; pv.push(give()); pv.push(give_var()); pv.push(elem(es, 2)); array<Color> pt = []; pt.push(give()); pt.push(give_var()); pt.push(id(es[2])); return probe(pv[0]) + probe(pv[1]) + probe(pv[2]) + probe(pt[0]) + probe(pt[1]) + probe(pt[2]);)JAI", nullptr, 6},
				{"a call's result stored into map values", R"JAI(map<int, var> om = {}; om[i] = give_var(); om[1] = elem(es, 2); map<int, Color> otm = {}; otm[i] = give_var(); otm[1] = id(es[2]); return probe(om[0]) + probe(om[1]) + probe(otm[0]) + probe(otm[1]);)JAI", nullptr, 4},
				{"a call's result stored in a loop", R"JAI(array<var> ov = [1, 1, 1]; array<Color> ot = [Color::red, Color::red, Color::red]; array<var> pv = []; for (int j = 0; j < 3; ++j) { ov[j] = elem(es, j); ot[j] = id(es[j]); pv.push(give_var()); } return probe(ov[2]) + probe(ot[2]) + probe(pv[2]);)JAI", nullptr, 3},
				{"builtin reads", R"JAI(var a = anys.first(); var b = typed.last(); var c = es.back(); var d = ts.back(); var e = es.front() == Color::red; array<var> pp = [Color::green]; var p = pp.pop(); return probe(a) + probe(b) + probe(c) + probe(d) + to_string(e) + probe(p);)JAI", R"JAI(Color,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swtrueColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,sw)JAI"},
				{"builtin reads in a loop", R"JAI(var last = 0; var l2 = 0; for (int j = 0; j < 3; ++j) { last = es.back(); var e = ts.last(); l2 = e; } return probe(last) + probe(l2);)JAI", nullptr, 2},
				{"a callback's parameter", R"JAI(var seen = ""; es.for_each([&](var v) { seen += reflect::type_of(v); }); ts.for_each([&](Color c) { var v = c; seen += reflect::type_of(v); }); return seen;)JAI", R"JAI(ColorColorColorColorColorColor)JAI"},
				{"map methods", R"JAI(var a = m.get("k"); auto vs = m.values(); var b = vs[0]; auto ks = tms.keys(); var c = tm.get("k"); return probe(a) + probe(b) + probe(c);)JAI", nullptr, 3},
			});
		});

		// copies, references, parallel writes, arithmetic, compares, a switch, text, and vars and loops whose values change kind
		test("other_consumers_see_the_enum_or_its_number", [this]() {
			hold({
				{"container copies", R"JAI(array<var> c1 = anys; var c2 = anys; array<Color> c3 = typed; Holder h2 = h; var x = c1[i]; var y = c2[i]; var z = c3[i]; var w = h2.any; var u = h2.anys[i]; return probe(x) + probe(y) + probe(z) + probe(w) + probe(u);)JAI", nullptr, 5},
				{"a reference store", R"JAI(var& r = anys[1]; r = typed[0]; var& q = es[0]; q = es[2]; return probe(anys[1]) + probe(es[0]);)JAI", nullptr, 2},
				{"a reference store in a loop", R"JAI(array<var> o = [1, 1, 1]; for (var& e : o) { e = es[2]; } array<Color> t2 = [Color::red, Color::red, Color::red]; for (auto& e : t2) { e = es[2]; } int j = 0; for (var& e : o) { e = ts[j]; ++j; } return probe(o[2]) + probe(t2[0]);)JAI", nullptr, 2},
				{"a parallel body's element writes", R"JAI(array<var> o = [1, 1, 1]; parallel_for (auto& e : o) { e = es[2]; } array<Color> t2 = [Color::red, Color::red, Color::red]; parallel_for (auto& e : t2) { e = es[2]; } return probe(o[0]) + probe(t2[2]);)JAI", nullptr, 2},
				{"math over the element", R"JAI(var a = math::abs(anys[i]); var b = math::max(anys[i], typed[i]); var c = anys[i] * typed[i]; var d = anys[i] < typed[i]; var e = !anys[i]; return reflect::type_of(a) + reflect::type_of(b) + reflect::type_of(c) + to_string(c) + to_string(d) + to_string(e);)JAI", R"JAI(intintint1falsefalse)JAI"},
				{"math in a loop", R"JAI(var t = 0; var u = 0.0; for (int j = 0; j < 3; ++j) { var e = es[j]; t += e * 2; u += math::sqrt(ts[j]); t = t + es[j]; } return reflect::type_of(t) + to_string(t) + reflect::type_of(u) + to_string(u);)JAI", R"JAI(int3float1.0)JAI"},
				{"compare jumps", R"JAI(string o = ""; for (int j = 0; j < 3; ++j) { var e = es[j]; if (e == Color::green) { o += "g"; } else if (e == 0) { o += "0"; } if (es[j] < ts[2]) { o += "<"; } if (e != ts[j]) { o += "!"; } while (e > 5) { o += "?"; } } return o;)JAI", R"JAI(0<0<g)JAI"},
				{"a switch over the element", R"JAI(string o = ""; for (int j = 0; j < 3; ++j) { switch (es[j]) { case Color::green: o += "g"; break; case Color::red: o += "r"; break; default: o += "?"; } var e = ts[j]; switch (e) { case Color::green: o += "G"; break; default: o += "R"; } } return o;)JAI", R"JAI(rRrRgG)JAI"},
				{"a destructured pair", R"JAI(auto [a, b] = anys; return probe(a) + reflect::type_of(b);)JAI", R"JAI(Color,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swint)JAI"},
				{"a string of them", R"JAI(var x = anys[i]; return `${x} ${anys[i]} ${typed[i]}` + to_string(anys[i]) + format("{} {}", x, typed[i]) + to_json(anys) + to_json(typed) + to_json(m);)JAI", R"JAI(green green greengreengreen green[{"$type":"Color","$val":1},1][1]{"k":{"$type":"Color","$val":1}})JAI"},
				{"an enum then another kind in one var", R"JAI(var x = anys[i]; x = 2.5; var y = anys[i]; y = "s"; var z = 7; z = anys[i]; z = 8; var w = anys[i]; w = anys[1]; return reflect::type_of(x) + reflect::type_of(y) + reflect::type_of(z) + reflect::type_of(w);)JAI", R"JAI(floatstringintint)JAI"},
				{"an enum then another kind in a loop", R"JAI(array<var> mix = [Color::green, 2.5, 7, Color::red, true]; string o = ""; var x = 0; for (int j = 0; j < 5; ++j) { x = mix[j]; o += reflect::type_of(x); var y = mix[j]; o += reflect::type_of(y); auto z = mix[j]; o += reflect::type_of(z); } return o;)JAI", R"JAI(ColorColorColorfloatfloatfloatintintintColorColorColorboolboolbool)JAI"},
				{"a hot loop over a var array of both", R"JAI(array<var> mix = []; for (int j = 0; j < 200; ++j) { if (j % 50 == 49) { mix.push(Color::green); } else { mix.push(j); } } int ints = 0; int enums = 0; var last = 0; int sum = 0; for (int j = 0; j < 200; ++j) { var e = mix[j]; sum += e; if (reflect::type_of(e) == "Color") { enums += 1; last = e; } else { ints += 1; } } return to_string(ints) + " " + to_string(enums) + " " + to_string(sum) + " " + reflect::type_of(last);)JAI", R"JAI(196 4 19408 Color)JAI"},
				{"a hot loop without the reflection", R"JAI(array<var> mix = []; for (int j = 0; j < 200; ++j) { if (j % 50 == 49) { mix.push(Color::green); } else { mix.push(j); } } var last = 0; int sum = 0; array<var> out = []; for (int j = 0; j < 200; ++j) { var e = mix[j]; sum += e; last = e; out.push(e); } string o = ""; for (int j = 48; j < 51; ++j) { o += reflect::type_of(out[j]); } return to_string(sum) + reflect::type_of(last) + o;)JAI", R"JAI(19408ColorintColorint)JAI"},
				{"a hot loop over an enum array", R"JAI(array<Color> cs = []; for (int j = 0; j < 200; ++j) { cs.push(j % 2 == 0 ? Color::red : Color::green); } int greens = 0; var last = 0; array<Color> out = []; for (int j = 0; j < 200; ++j) { var e = cs[j]; if (e == Color::green) { greens += 1; } last = e; out.push(e); out[j] = cs[j]; } return to_string(greens) + probe(last) + probe(out[199]);)JAI", R"JAI(100Color,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,swColor,green,amb,color,decl,store,true,{"$type":"Color","$val":1},true,green,sw)JAI"},
			});
		});

		// chars, bools, ints and floats through the same reads
		test("elements_of_other_kinds_keep_their_kinds", [this]() {
			hold({
				{"a char and a bool element", R"JAI(array<char> cs = ['a']; var c = cs[i]; array<var> cv = ['b', true]; var c2 = cv[i]; var b2 = cv[i + 1]; array<bool> bs = [true]; var b = bs[i]; return reflect::type_of(c) + to_string(c) + reflect::type_of(c2) + to_string(c2) + reflect::type_of(b2) + to_string(b2) + reflect::type_of(b) + to_string(b);)JAI", R"JAI(characharbbooltruebooltrue)JAI"},
				{"a char and a bool stored", R"JAI(array<var> cv = ['b', true]; array<char> cs = ['a']; cs[i] = cv[i]; array<bool> bs = [false]; bs[i] = cv[i + 1]; return to_string(cs[0]) + to_string(bs[0]);)JAI", R"JAI(btrue)JAI"},
				{"a char and a bool in a loop", R"JAI(array<var> cv = ['b', true, 'c', false]; string o = ""; var last = 0; for (int j = 0; j < 4; ++j) { var e = cv[j]; last = e; o += reflect::type_of(last); } return o;)JAI", R"JAI(charboolcharbool)JAI"},
				{"plain ints and floats", R"JAI(array<var> pv = [5, 2.5]; var a = pv[i]; var b = pv[i + 1]; int c = pv[i]; float d = pv[i]; var last = 0; for (int j = 0; j < 2; ++j) { last = pv[j]; } return probe(a) + reflect::type_of(b) + reflect::type_of(c) + reflect::type_of(d) + to_string(d) + reflect::type_of(last);)JAI", R"JAI(int,5,1,notcolor,nodecl,nostore,false,5,false,5,noswfloatintfloat5.0float)JAI"},
			});
		});

		// the same reads outside a function
		test("the_top_level_keeps_an_elements_enum", [this]() {
			hold({
				{"a var from an element", R"JAI(var x = anys[i]; var y = typed[i]; var z = m["k"]; result = probe(x) + probe(y) + probe(z);)JAI", nullptr, 3},
				{"an element stored", R"JAI(var x = 5; x = anys[i]; typed[i] = anys[i]; h.color = anys[i]; result = probe(x) + probe(typed[0]) + probe(h.color);)JAI", nullptr, 3},
				{"a loop", R"JAI(var last = 0; for (int j = 0; j < 3; ++j) { var e = es[j]; last = e; } var last2 = 0; for (int j = 0; j < 3; ++j) { last2 = ts[j]; } var last3 = 0; for (var e : es) { last3 = e; } result = probe(last) + probe(last2) + probe(last3);)JAI", nullptr, 3},
				{"top-level stores and loops", R"JAI(var x = 5; x = typed[i]; var last = 0; for (int j = 0; j < 3; ++j) { last = es[j]; } var l2 = 0; for (int j = 0; j < 3; ++j) { var e = ts[j]; l2 = e; h.any = es[j]; } var l3 = 0; for (int j = 0; j < 3; ++j) { l3 = ims[j]; } var l4 = 0; for (auto e : ts) { l4 = e; } array<Color> o = [Color::red, Color::red, Color::red]; for (int j = 0; j < 3; ++j) { o[j] = es[j]; } result = probe(x) + probe(last) + probe(l2) + probe(h.any) + probe(l3) + probe(l4) + probe(o[2]);)JAI", nullptr, 7},
			}, true);
		});

		// an enum member, an enum element, an enum field, an enum result and a body's var that only compares read may run as ints, and an enum
		// member passed to a call boxes with its enum
		test("an_enum_read_only_by_compares_and_one_passed_to_a_call", [this]() {
			static constexpr const char* k_program = R"JAI(enum Color { red, green }
class Holder { Color color = Color::green; }
function give() -> Color { return Color::green; }
function take(int c) -> int { return c; }
function name_of(var v) -> int { return reflect::type_of(v) == "Color" ? 1 : 0; }
function is_green(Color c) -> int { return c == Color::green ? 1 : 0; }
function count() -> int {
	array<Color> cs = [Color::red, Color::green, Color::green];
	Holder h;
	int n = 0;
	for (int j = 0; j < 300; ++j) {
		if (cs[j % 3] == Color.green) { n += 1; }
		if (h.color == Color.green) { n += 10; }
		if (give() == Color.green) { n += 100; }
		if (Color.red != cs[0]) { n += 1000; }
		n += take(Color.green) * 10000;
		n += name_of(Color.green) * 100000;
		n += is_green(Color.green) * 1000000;
		var c = cs[j % 3];
		if (c == Color.green) { n += 10000000; }
	}
	return n;
}
count();
)JAI";
			auto run_on = [](backend_type which, bool proofs) -> std::string {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(which);
				if (!proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				jai::stdlib::register_all(*e);
				try { return e->execute(k_program).to_string(); } catch (const std::exception& ex) { return std::string("throw: ") + ex.what(); }
			};
			const std::string reference = run_on(backend_type::interpreter, true);
			check_eq(std::string("2333033200"), reference, "the interpreter");
			check_eq(reference, run_on(backend_type::vm, true), "the vm");
			check_eq(reference, run_on(backend_type::vm, false), "the vm, no proofs");
		});
	}
};

}

using enum_element_read_tests = jai::foundry::tests::enum_element_read_tests;
FOUNDRY_REGISTER(enum_element_read_tests)
