#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// An int handed to a float parameter is widened where the argument stands, by the same rows that bind every other argument: no general call, no
// frame for a constructor that needs none
class argument_widening_tests : public suite {
public:
	argument_widening_tests() : suite("Argument Widening") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& code, cell_counters* counters = nullptr) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		try { result = e->execute(code).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		if (counters) { *counters = detail::engine_access::cells_counters(*e); }
		return result;
	}

	void agrees(const std::string& code, const std::string& expected, const std::string& label) {
		for (const auto& [w, name] : std::vector<std::pair<which, std::string>>{{which::interp, "interpreter"}, {which::vm, "vm"}, {which::vm_reference, "vm-reference"}}) {
			check_eq(expected, run(w, code), label + ": " + name);
		}
	}

	void forge_tests() override {
		test("an_int_reaches_a_float_parameter_as_a_float", [this]() {
			agrees(R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) : x(a), y(b) {} float scaled(float k) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = x * k; } return s; } string told(V& o, float k) { string s; for (int j = 0; j < 1; ++j) { s = `${o.x} ${k}`; } o.y += k; return s; } }
				class F { float x = 0.0; F(float a) { if (a < 0.0) { x = 1.0; } x += a; } } class S : F { S(float a) : F(a) {} }
				class W { V at; float r = 0.0; W(const V& v, float k) : at(v) { r = k; } } class D { float x = 0.0; D(float a, float b = 0.5) { x = a + b; } } class P { float x = 0.0; float y = 0.0; }
				float lng(float k) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = k; } return s; } float dflt(float k, float m = 2.0) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = k * m; } return s; }
				float down(float k, int n) { if (n == 0) { return k; } return down(n, n - 1); } string kind(float k) { string s; for (int j = 0; j < 1; ++j) { s = `${k} ${reflect::type_name(k)}`; } return s; }
				void into(V& v, float k) { for (int j = 0; j < 1; ++j) { v.x = k; } } string cr(const float& k) { string s; for (int j = 0; j < 1; ++j) { s = `${k}`; } return s; }
				string run(int n) {
					string last; auto f = [](float k) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = k; } return s; }; array<int> ints = [3, 4]; map<string, int> named; named["k"] = 6; array<V> vs; array<P> ps;
					for (int i = 0; i < n; ++i) {
						int a = 7; var w = 8; int big = 9007199254740993; V v(a, 2); V u = V(w, ints[1]); F fr(a); S s(a); W two(v, a); D d(a); D e(a, 3); P p{a, 2}; shared_ptr<V> h = make_shared<V>(a, w); vs.push(V(a, i % 3)); ps.push(P{i % 3, a});
						string r = `${v} ${u} ${fr} ${s} ${two} ${d} ${e} ${p} ${h.x} ${h.y} ${vs[i]} ${ps[i]} ${a} ${w} ${ints} | `;
						r += `${v.scaled(a)} ${v.told(u, a)} ${u.y} ${lng(a)} ${lng(named["k"])} ${dflt(a)} ${dflt(a, w)} ${down(1, 5)} ${f(a)} ${kind(a)} ${kind(w)} ${kind(big)} ${cr(a)} | `; into(v, a + 1); r += `${v.x} ${array::map(ints, [](float q) { return q / 2.0; })} ${a / 2}`;
						if (i > 0 && i % 3 == 0 && r != last) { return `pass ${i}: ${r} after ${last}`; } if (i % 3 == 0) { last = r; }
					}
					return last;
				}
				run(60);
			)JAI",
			       "V{x: 7.0, y: 2.0} V{x: 8.0, y: 4.0} F{x: 7.0} S{x: 7.0} W{at: V{x: 7.0, y: 2.0}, r: 7.0} D{x: 7.5} D{x: 10.0} P{x: 7.0, y: 2.0} 7.0 8.0 V{x: 7.0, y: 0.0} P{x: 0.0, y: 7.0} 7 8 [3, 4] | 49.0 8.0 7.0 11.0 7.0 6.0 14.0 56.0 1.0 7.0 7.0 float 8.0 float 9007199254740992.0 float 7.0 | 8.0 [1.5, 2.0] 3", "an int for a float");
		});

		test("an_overload_for_the_int_is_chosen_before_a_float_one_takes_it", [this]() {
			agrees(R"JAI(
				[[warn_mode]];
				enum Color { Red, Green = 4 }
				class V { float x = 1.0; string on(V& v, int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; } string on(V& v, Color c) { string s; for (int j = 0; j < 1; ++j) { s = `color ${c}`; } return s; }
					string at(V& v, float k) { string s; for (int j = 0; j < 1; ++j) { s = `float ${k}`; } return s; } string at(V& v, int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; }
					string by(float k) { string s; for (int j = 0; j < 1; ++j) { s = `float ${k}`; } return s; } string by(int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; } }
				string on(V& v, int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; } string on(V& v, Color c) { string s; for (int j = 0; j < 1; ++j) { s = `color ${c}`; } return s; }
				string at(V& v, float k) { string s; for (int j = 0; j < 1; ++j) { s = `float ${k}`; } return s; } string at(V& v, int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; }
				string by(float k) { string s; for (int j = 0; j < 1; ++j) { s = `float ${k}`; } return s; } string by(int k) { string s; for (int j = 0; j < 1; ++j) { s = `int ${k}`; } return s; }
				class Q { string s; Q(float a) { s = `float ${a}`; } Q(int a) { s = `int ${a}`; } } class T { string s; T(float a, float b) { s = `floats ${a} ${b}`; } T(int a, float b) { s = `int ${a} ${b}`; } T(float a) { s = `one ${a}`; } }
				string go(int n) {
					V v; V w; array<var> all = [1, 2, Color::Green, 3, Color::Red, 5]; array<var> nums = [1.5, 2.5, 7, 3.5, 8, 9]; string r;
					for (int i = 0; i < n; ++i) { var a = all[i % 6]; var b = nums[i % 6]; r += `${v.on(w, a)},${on(w, a)},${v.at(w, b)},${at(w, b)},${v.by(b)},${by(b)},${Q(b).s},${T(b, 1).s},${T(b, b).s},${T(b).s};`; }
					return r;
				}
				go(12);
			)JAI",
			       "int 1,int 1,float 1.5,float 1.5,float 1.5,float 1.5,float 1.5,floats 1.5 1.0,floats 1.5 1.5,one 1.5;int 2,int 2,float 2.5,float 2.5,float 2.5,float 2.5,float 2.5,floats 2.5 1.0,floats 2.5 2.5,one 2.5;color Green,color Green,int 7,int 7,int 7,int 7,int 7,int 7 1.0,int 7 7.0,one 7.0;int 3,int 3,float 3.5,float 3.5,float 3.5,float 3.5,float 3.5,floats 3.5 1.0,floats 3.5 3.5,one 3.5;color Red,color Red,int 8,int 8,int 8,int 8,int 8,int 8 1.0,int 8 8.0,one 8.0;int 5,int 5,int 9,int 9,int 9,int 9,int 9,int 9 1.0,int 9 9.0,one 9.0;int 1,int 1,float 1.5,float 1.5,float 1.5,float 1.5,float 1.5,floats 1.5 1.0,floats 1.5 1.5,one 1.5;int 2,int 2,float 2.5,float 2.5,float 2.5,float 2.5,float 2.5,floats 2.5 1.0,floats 2.5 2.5,one 2.5;color Green,color Green,int 7,int 7,int 7,int 7,int 7,int 7 1.0,int 7 7.0,one 7.0;int 3,int 3,float 3.5,float 3.5,float 3.5,float 3.5,float 3.5,floats 3.5 1.0,floats 3.5 3.5,one 3.5;color Red,color Red,int 8,int 8,int 8,int 8,int 8,int 8 1.0,int 8 8.0,one 8.0;int 5,int 5,int 9,int 9,int 9,int 9,int 9,int 9 1.0,int 9 9.0,one 9.0;", "overloads");
		});

		test("an_argument_refused_behind_a_widened_int_is_the_one_the_error_names", [this]() {
			agrees(R"JAI(
				[[warn_mode]];
				class V { float x = 0.0; string s; V() {} V(float a, string b) { x = a; s = b; } } class M { float x = 0.0; void set(float a, int b) { x = a + b; } } class P { float x = 0.0; string s; }
				class O { string took; O(float a, int b) { took = `fi ${a} ${b}`; } O(int a, string b) { took = `is ${a} ${b}`; } O(float a, string b) { took = `fs ${a} ${b}`; } }
				float lng(float k, int n) { float s = 0.0; for (int j = 0; j < 1; ++j) { s += k + n; } return s; } float only(float k) { float s = 0.0; for (int j = 0; j < 1; ++j) { s += k; } return s; }
				string tried(var a, var b, int how) {
					try {
						if (how == 0) { V v(a, b); return `${v.x} ${v.s}`; } if (how == 1) { M m; m.set(a, b); return `${m.x}`; } if (how == 2) { return `${lng(a, b)}`; } if (how == 3) { O o(a, b); return o.took; }
						if (how == 4) { return `${only(a)}`; } P p{a, b}; return `${p.x} ${p.s}`;
					} catch (e) { return to_string(e); }
				}
				string go() { string r; for (int how = 0; how < 6; ++how) { for (int turn = 0; turn < 2; ++turn) { array<var> firsts = [7, 2.5, "t", 'c', true, null]; for (var a : firsts) { r += tried(a, "x", how) + ";" + tried(a, 3, how) + ";"; } } r += "\n"; } return r; }
				go();
			)JAI",
			       "7.0 x;Cannot pass int to parameter 'b' of 'V' (declared string);2.5 x;Cannot pass int to parameter 'b' of 'V' (declared string);Cannot pass string to parameter 'a' of 'V' (declared float);Cannot pass string to parameter 'a' of 'V' (declared float);Cannot pass char to parameter 'a' of 'V' (declared float);Cannot pass char to parameter 'a' of 'V' (declared float);1.0 x;Cannot pass int to parameter 'b' of 'V' (declared string);Cannot pass null to parameter 'a' of 'V' (declared float);Cannot pass null to parameter 'a' of 'V' (declared float);7.0 x;Cannot pass int to parameter 'b' of 'V' (declared string);2.5 x;Cannot pass int to parameter 'b' of 'V' (declared string);Cannot pass string to parameter 'a' of 'V' (declared float);Cannot pass string to parameter 'a' of 'V' (declared float);Cannot pass char to parameter 'a' of 'V' (declared float);Cannot pass char to parameter 'a' of 'V' (declared float);1.0 x;Cannot pass int to parameter 'b' of 'V' (declared string);Cannot pass null to parameter 'a' of 'V' (declared float);Cannot pass null to parameter 'a' of 'V' (declared float);\nCannot pass string to parameter 'b' of 'set' (declared int);10.0;Cannot pass string to parameter 'b' of 'set' (declared int);5.5;Cannot pass string to parameter 'a' of 'set' (declared float);Cannot pass string to parameter 'a' of 'set' (declared float);Cannot pass char to parameter 'a' of 'set' (declared float);Cannot pass char to parameter 'a' of 'set' (declared float);Cannot pass string to parameter 'b' of 'set' (declared int);4.0;Cannot pass null to parameter 'a' of 'set' (declared float);Cannot pass null to parameter 'a' of 'set' (declared float);Cannot pass string to parameter 'b' of 'set' (declared int);10.0;Cannot pass string to parameter 'b' of 'set' (declared int);5.5;Cannot pass string to parameter 'a' of 'set' (declared float);Cannot pass string to parameter 'a' of 'set' (declared float);Cannot pass char to parameter 'a' of 'set' (declared float);Cannot pass char to parameter 'a' of 'set' (declared float);Cannot pass string to parameter 'b' of 'set' (declared int);4.0;Cannot pass null to parameter 'a' of 'set' (declared float);Cannot pass null to parameter 'a' of 'set' (declared float);\nCannot pass string to parameter 'n' of 'lng' (declared int);10.0;Cannot pass string to parameter 'n' of 'lng' (declared int);5.5;Cannot pass string to parameter 'k' of 'lng' (declared float);Cannot pass string to parameter 'k' of 'lng' (declared float);Cannot pass char to parameter 'k' of 'lng' (declared float);Cannot pass char to parameter 'k' of 'lng' (declared float);Cannot pass string to parameter 'n' of 'lng' (declared int);4.0;Cannot pass null to parameter 'k' of 'lng' (declared float);Cannot pass null to parameter 'k' of 'lng' (declared float);Cannot pass string to parameter 'n' of 'lng' (declared int);10.0;Cannot pass string to parameter 'n' of 'lng' (declared int);5.5;Cannot pass string to parameter 'k' of 'lng' (declared float);Cannot pass string to parameter 'k' of 'lng' (declared float);Cannot pass char to parameter 'k' of 'lng' (declared float);Cannot pass char to parameter 'k' of 'lng' (declared float);Cannot pass string to parameter 'n' of 'lng' (declared int);4.0;Cannot pass null to parameter 'k' of 'lng' (declared float);Cannot pass null to parameter 'k' of 'lng' (declared float);\nis 7 x;fi 7.0 3;fs 2.5 x;fi 2.5 3;No constructor of 'O' takes (string, string);No constructor of 'O' takes (string, int);No constructor of 'O' takes (char, string);No constructor of 'O' takes (char, int);Ambiguous call to 'O' with (bool, string): 'O(int, string)' and 'O(float, string)' match equally;fi 1.0 3;No constructor of 'O' takes (null, string);No constructor of 'O' takes (null, int);is 7 x;fi 7.0 3;fs 2.5 x;fi 2.5 3;No constructor of 'O' takes (string, string);No constructor of 'O' takes (string, int);No constructor of 'O' takes (char, string);No constructor of 'O' takes (char, int);Ambiguous call to 'O' with (bool, string): 'O(int, string)' and 'O(float, string)' match equally;fi 1.0 3;No constructor of 'O' takes (null, string);No constructor of 'O' takes (null, int);\n7.0;7.0;2.5;2.5;Cannot pass string to parameter 'k' of 'only' (declared float);Cannot pass string to parameter 'k' of 'only' (declared float);Cannot pass char to parameter 'k' of 'only' (declared float);Cannot pass char to parameter 'k' of 'only' (declared float);1.0;1.0;Cannot pass null to parameter 'k' of 'only' (declared float);Cannot pass null to parameter 'k' of 'only' (declared float);7.0;7.0;2.5;2.5;Cannot pass string to parameter 'k' of 'only' (declared float);Cannot pass string to parameter 'k' of 'only' (declared float);Cannot pass char to parameter 'k' of 'only' (declared float);Cannot pass char to parameter 'k' of 'only' (declared float);1.0;1.0;Cannot pass null to parameter 'k' of 'only' (declared float);Cannot pass null to parameter 'k' of 'only' (declared float);\n7.0 x;Cannot assign int to field 's' of P (declared string);2.5 x;Cannot assign int to field 's' of P (declared string);Cannot assign string to field 'x' of P (declared float);Cannot assign string to field 'x' of P (declared float);Cannot assign char to field 'x' of P (declared float);Cannot assign char to field 'x' of P (declared float);1.0 x;Cannot assign int to field 's' of P (declared string);Cannot assign null to field 'x' of P (declared float);Cannot assign null to field 'x' of P (declared float);7.0 x;Cannot assign int to field 's' of P (declared string);2.5 x;Cannot assign int to field 's' of P (declared string);Cannot assign string to field 'x' of P (declared float);Cannot assign string to field 'x' of P (declared float);Cannot assign char to field 'x' of P (declared float);Cannot assign char to field 'x' of P (declared float);1.0 x;Cannot assign int to field 's' of P (declared string);Cannot assign null to field 'x' of P (declared float);Cannot assign null to field 'x' of P (declared float);\n", "refused");
		});

		test("a_call_and_a_construction_take_the_int_without_the_general_way", [this]() {
			const std::string head = "class V { float x = 0.0; float y = 0.0; V(float a, float b) : x(a), y(b) {} } class P { float x = 0.0; float y = 0.0; } "
			                         "float lng(float k) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = k; } return s; } float two(float k, float m = 2.0) { float s = 0.0; for (int j = 0; j < 1; ++j) { s = k * m; } return s; } ";
			cell_counters made;
			check_eq(std::string("60000.0"), run(which::vm, head + "float go() { float t = 0.0; for (int i = 0; i < 200; ++i) { V v(i, 2 * i); t += v.x + v.y; } return t + 300.0; } go();", &made));
			check_true(made.frameless_constructions > 150, "a construction from ints without a frame");
			cell_counters floats, ints;
			check_eq(std::string("59700.0"), run(which::vm, head + "float go() { float t = 0.0; for (int i = 0; i < 200; ++i) { float a = i; t += lng(a) + two(a); } return t; } go();", &floats));
			check_eq(std::string("59700.0"), run(which::vm, head + "float go() { float t = 0.0; for (int i = 0; i < 200; ++i) { t += lng(i) + two(i); } return t; } go();", &ints));
			check_eq(floats.general_named_calls, ints.general_named_calls, "an int takes the call a float takes");
		});
	}
};
}

using argument_widening_tests = jai::foundry::tests::argument_widening_tests;
FOUNDRY_REGISTER(argument_widening_tests)
