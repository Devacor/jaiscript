#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// A write reaches a const by the arm a conditional or a ?? hands on, by a parallel_for's variable, by the first name of a binding over an array's
// elements and by a C++ method registered beside its class: each is refused, typed const at load and const var as it runs, and what only reads runs
class const_places_tests : public suite {
public:
	const_places_tests() : suite("Const Places") {}

	void forge_tests() override {
		struct row { const char* name; const char* held; const char* code; const char* said; };
		const auto said = [this](const std::string& declared, const std::string& code) {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string types =
				"class Pod { int v = 1; array<int> xs = [1]; void hit() { v = 3; } int read() { return v; } Pod& me() { return this; } }\n"
				"class Two { int first = 1; int second = 2; } class Pick { int n = 4; int value() { return n; } void value(int x) { n = x; } int ap(string t) { return n; } int ap(int x) { n = x; return n; } "
				"int d(string t) { return n; } int d(int x, int y = 1) { n = x; return n; } int operator()(string t) { return n; } int operator()(int x) { n = x; return n; } "
				"int asks() { return ap(\"a\"); } void sets() { ap(5); } } class Late : Pick { int more = 1; }\n"
				"void nine(array<int>& q) { q.push(9); } int count(array<int>& q) { return q.size(); } void hits(Pod& p) { p.v = 3; } void three(int& x) { x = 3; }\n"
				"string s = \"\"; bool yes = true; var n = null; random r(1); " + declared + " array<int> k = [5, 6]; Pod o; string was = to_json(c);\n";
			try {
				return e->execute(types + "try { " + code + " } catch (x) { s += x.message; } `${s}|${to_json(c) == was ? \"kept\" : to_json(c)}`;").to_string();
			} catch (const std::exception& x) {
				const std::string text = x.what();   // a load's: `static check failed:`, then file:line:column: error: text
				const size_t from = text.find("error: ");
				return "load: " + (from == std::string::npos ? text : text.substr(from + 7, text.find('\n', from) - from - 7));
			}
		};
		const auto each = [said](const std::vector<row>& table) {
			std::string failed;
			for (const row& c : table) {
				const std::string got = said(c.held, c.code);
				const std::string_view wanted = c.said;
				if (wanted == "load" ? !got.starts_with("load: ") : got != wanted) { failed += std::string(c.name) + ": " + c.held + " " + c.code + "\n  wanted " + c.said + "\n  got    " + got + "\n"; }
			}
			check_true(failed.empty(), failed);
		};

		test("a_write_through_an_arm_of_a_coalescing_is_refused_as_one_of_a_conditional", [each]() {
			each({
				{ "typed", "const array<int> c = [2, 1];", "(n ?? c).push(9);", "load: cannot call 'push' on '(n ?? c)': 'c' is const and 'push' changes it (declared at 4:77)" },
				{ "typed, the const first", "const array<int> c = [2, 1];", "(c ?? k).push(9);", "load" },
				{ "typed, a writable first", "const array<int> c = [2, 1];", "(k ?? c).push(9);", "load" },
				{ "typed, twice", "const array<int> c = [2, 1];", "(n ?? n ?? c).push(9);", "load" },
				{ "typed, an element", "const array<int> c = [2, 1];", "(n ?? c)[0] = 9;", "load: cannot assign to '(n ?? c)[0]': 'c' is const (declared at 4:77)" },
				{ "typed, a field", "const Pod c;", "(n ?? c).v = 9;", "load" },
				{ "typed, a method", "const Pod c;", "(n ?? c).hit();", "load" },
				{ "typed, a loop", "const array<int> c = [2, 1];", "for (auto& x : n ?? c) { x = 9; }", "load" },
				{ "typed, an argument", "const array<int> c = [2, 1];", "nine(n ?? c);", "load" },
				{ "typed, a C++ argument", "const array<int> c = [2, 1];", "r.shuffle(n ?? c);", "load" },
				{ "typed, in a conditional", "const array<int> c = [2, 1];", "(yes ? k : (n ?? c)).push(9);", "load" },
				{ "the ?? itself", "const array<int> c = [2, 1];", "(n ?? c) = [9];", "load: cannot assign to the result of '??': it is a temporary value" },
				{ "a builtin", "const var c = [2, 1];", "(n ?? c).push(9);", "Cannot call 'push' on '(n ?? c)': 'c' is const and 'push' changes it|kept" },
				{ "a builtin, the const first", "const var c = [2, 1];", "(c ?? k).sort();", "Cannot call 'sort' on '(c ?? k)': 'c' is const and 'sort' changes it|kept" },
				{ "a builtin, a writable first", "const var c = [2, 1];", "(k ?? c).push(9);", "Cannot call 'push' on '(k ?? c)': 'c' is const and 'push' changes it|kept" },
				{ "an element", "const var c = [2, 1];", "(n ?? c)[0] = 9;", "Cannot assign to '(n ?? c)[0]': it is read-only ('c' is const)|kept" },
				{ "an element's increment", "const var c = [2, 1];", "(n ?? c)[0]++;", "Cannot assign to '(n ?? c)[0]': it is read-only ('c' is const)|kept" },
				{ "a field", "const var c = Pod();", "(n ?? c).v += 9;", "Cannot assign to '(n ?? c).v': it is read-only ('c' is const)|kept" },
				{ "a field's array", "const var c = Pod();", "(n ?? c).xs.push(9);", "Cannot call 'push' on '(n ?? c).xs': 'c' is const and 'push' changes it|kept" },
				{ "a method", "const var c = Pod();", "(n ?? c).hit();", "Cannot call 'hit' on '(n ?? c)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "what a method hands back", "const var c = Pod();", "(n ?? c).me().v = 9;", "Cannot assign to '(n ?? c).me(...).v': it is read-only ('c' is const)|kept" },
				{ "a loop", "const var c = [2, 1];", "for (auto& x : n ?? c) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a typed loop", "const var c = [2, 1];", "for (int& x : n ?? c) { x = 9; }", "Cannot bind 'x' (declared int&) to an element of const 'c'; declare it const int& or auto&|kept" },
				{ "a const that holds null", "const var c = null;", "(c ?? k).push(9); s += to_json(k);", "[5,6,9]|kept" },
				{ "two consts, the first null", "const var none = null; const var c = [2, 1];", "(none ?? c).push(9);", "Cannot call 'push' on '(none ?? c)': 'none' is const and 'push' changes it|kept" },
				{ "a const's fields, the first null", "class H { var a = null; array<int> b = [1]; } const var c = H();", "(c.a ?? c.b).push(9);", "Cannot call 'push' on '(c.a ?? ...)': 'c' is const and 'push' changes it|kept" },
				// a conditional over a const var whose other arm is no such value
				{ "?: beside null", "const var c = [2, 1];", "(!yes ? n : c).push(9);", "Cannot call 'push' on '((!yes) ? n : c)': 'c' is const and 'push' changes it|kept" },
				{ "?: beside another class", "const var c = Pod();", "(yes ? c : Two()).hit();", "Cannot call 'hit' on '(yes ? c : Two(...))': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "?: beside null, a field", "const var c = Pod();", "(!yes ? n : c).v = 9;", "Cannot assign to '((!yes) ? n : c).v': it is read-only ('c' is const)|kept" },
				// what reads, what a handle holds and what is no const's
				{ "reads", "const array<int> c = [2, 1];", "s += to_json(n ?? c) + to_string((n ?? c)[0] + (n ?? c).size() + count(n ?? c)); for (int x : n ?? c) { s += to_string(x); }", "[2,1]621|kept" },
				{ "reads through a var", "const var c = Pod();", "s += to_string((n ?? c).read() + (n ?? c).xs[0]); for (const auto& x : (n ?? c).xs) { s += to_string(x); }", "21|kept" },
				{ "a copy", "const var c = [2, 1];", "auto q = n ?? c; q.push(9); s += to_json(q);", "[2,1,9]|kept" },
				{ "a handle", "const var c = new Pod();", "(n ?? c).v = 9; (n ?? c).hit();", "|{\"$id\":1,\"$type\":\"Pod\",\"$val\":{\"v\":3,\"xs\":[1]}}" },
				{ "a typed handle", "const shared_ptr<Pod> c = new Pod(); shared_ptr<Pod> none;", "(none ?? c)->v = 9;", "|{\"$id\":1,\"$type\":\"Pod\",\"$val\":{\"v\":9,\"xs\":[1]}}" },
				{ "no const", "var c = [2, 1];", "(n ?? c).push(9); (n ?? c)[0] = 7;", "|[7,1,9]" },
			});
		});

		test("of_two_const_arms_the_one_that_ran_is_judged", [each]() {
			static const char* const held = "class Odd { int v = 1; void hit() { v = 4; } Odd& me() { return this; } } class Calm { int v = 1; void hit() { } } class Fix { const var p = Pod(); const var q = Odd(); } class Sum { int v = 1; Sum& operator+=(int n) { v += n; return this; } Sum& operator++() { v += 1; return this; } } bool no = false; int i = 0; int asked = 0; bool ask() { asked += 1; return true; } int step() { asked += 1; return 1; } Pod make() { asked += 1; return Pod(); } const var c = Pod(); const var d = Odd(); const var h = new Pod(); const var calm = Calm(); const var cs = [Pod(), Pod()]; const var hs = [new Pod(), new Pod()]; class At { math::vec3 pos = math::vec3(1.0, 2.0, 3.0); } At at; const var ca = at; const var ha = make_shared<At>(at); void put(var& q) { q.v = 9; } void both(const var& p, const var& q) { (yes ? p : q).hit(); }";
			each({
				{ "of two classes", held, "(yes ? c : d).hit();", "Cannot call 'hit' on '(yes ? c : d)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "of two classes, the second", held, "(no ? c : d).hit(); s += to_string(d.v);", "Cannot call 'hit' on '(no ? c : d)': 'c' is const and 'hit' writes its receiver (line 4)|kept" },
				{ "of a ??", held, "(c ?? d).hit();", "Cannot call 'hit' on '(c ?? d)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "of a nested ??", held, "(n ?? c ?? d).hit();", "Cannot call 'hit' on '(n ?? ...)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "beside a handle", held, "(yes ? c : h).hit();", "Cannot call 'hit' on '(yes ? c : h)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "beside a handle, a store", held, "(yes ? c : h).v = 7;", "Cannot assign to '(yes ? c : h).v': it is read-only ('c' is const)|kept" },
				{ "beside a handle, an increment", held, "(yes ? c : h).v++;", "Cannot assign to '(yes ? c : h).v': it is read-only ('c' is const)|kept" },
				{ "beside a handle, a field's array", held, "(yes ? c : h).xs.push(7);", "Cannot call 'push' on '(yes ? c : h).xs': 'c' is const and 'push' changes it|kept" },
				{ "beside a handle, an argument", held, "put(yes ? c : h);", "Cannot pass '(yes ? c : h)' of const 'c' to parameter 'q' of 'put': 'put' writes through it (line 4)|kept" },
				{ "beside a handle, what a method hands back", held, "(yes ? c : h).me().hit();", "Cannot call 'hit' on '(yes ? c : h).me(...)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "beside a handle, a loop", held, "for (auto& x : (yes ? c.xs : h.xs)) { x = 7; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "beside a handle, a parallel_for", held, "parallel_for (auto& x : (yes ? c.xs : h.xs)) { x = 7; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a const var& parameter", held, "both(c, d);", "Cannot call 'hit' on '(yes ? p : q)': 'p' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a class's const", held, "(yes ? Fix::p : Fix::q).hit();", "Cannot call 'hit' on '(yes ? Fix::p : Fix::q)': 'Fix::p' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a computed key in the arm", held, "(yes ? cs[i + 1] : h).hit();", "Cannot call 'hit' on '(yes ? cs[...] : h)': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a computed key in the arm beside no const", held, "(yes ? cs[i + 1] : o).hit();", "Cannot call 'hit' on '(yes ? cs[...] : o)': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a computed key behind", held, "(yes ? cs : hs)[i + 1].hit();", "Cannot call 'hit' on '(yes ? cs : hs)[...]': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "an arm that is a conditional", held, "(no ? c : (no ? h : d)).hit(); s += to_string(d.v);", "Cannot call 'hit' on '(no ? c : (no ? h : d))': 'c' is const and 'hit' writes its receiver (line 4)|kept" },
				{ "the condition runs once, ahead", held, "try { (ask() ? c : d).hit(); } catch (x) { s += x.message; } s += to_string(asked);", "Cannot call 'hit' on '(ask(...) ? c : d)': 'c' is const and 'hit' writes its receiver (line 1)1|kept" },
				{ "rebinding the conditional", held, "(yes ? c : d) += 1;", "load" },
				{ "an increment of it", held, "++(yes ? c : d);", "load" },
				{ "a const T&", held, "const Pod& p = o; const auto& q = d; (yes ? p : q).hit();", "load" },
				{ "the handle", held, "(no ? c : h).hit(); (no ? c : h).v += 1; (no ? c : h).xs.push(7); put(no ? c : h); (no ? c : h).me().hit(); s += to_json(h.xs) + to_string(h.v);", "[1,7]3|kept" },
				{ "the handle in a loop", held, "for (int j = 0; j < 4; ++j) { try { (j % 2 == 0 ? h : c).v = 10 + j; s += to_string(h.v); } catch (x) { s += \"!\"; } }", "10!12!|kept" },
				{ "handles in both", held, "(yes ? h : hs[1]).hit(); (cs[0].v == 1 ? hs : cs)[i + 1].hit(); s += to_string(h.v) + to_string(hs[1].v);", "33|kept" },
				{ "an arm with a side effect, refused", held, "try { (yes ? cs[step()] : h).hit(); } catch (x) { s += x.message; } s += to_string(asked) + to_string(cs[1].v);", "Cannot call 'hit' on '(yes ? cs[...] : h)': 'cs' is const and 'hit' writes its receiver (line 1)11|kept" },
				{ "an arm with a side effect, run", held, "(yes ? hs[step()] : c).hit(); s += to_string(asked) + to_string(hs[1].v);", "13|kept" },
				{ "an arm with a side effect, not run", held, "(no ? cs[step()] : h).hit(); s += to_string(asked) + to_string(h.v);", "03|kept" },
				{ "a temporary's arm, run", held, "(no ? c : make()).hit(); (no ? c : Pod()).hit(); s += to_string(asked);", "1|kept" },
				{ "a temporary's arm, not run", held, "try { (yes ? c : make()).hit(); } catch (x) { s += x.message; } s += to_string(asked);", "Cannot call 'hit' on '(yes ? c : make(...))': 'c' is const and 'hit' writes its receiver (line 1)0|kept" },
				{ "beside no const's handle, not run", held, "var mh = new Pod(); (no ? c : mh).hit(); (no ? c : mh).v += 1; s += to_string(mh.v);", "4|kept" },
				{ "beside no const's handle, run", held, "var mh = new Pod(); (yes ? c : mh).hit();", "Cannot call 'hit' on '(yes ? c : mh)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "beside no const, not run", held, "(no ? c : o).v = 2;", "Cannot assign to '(no ? c : o).v': it is read-only ('c' is const)|kept" },
				{ "a typed array beside a var's, not run", held, "const var ns = [1]; (no ? ns : k)[0] = 2;", "Cannot assign to '(no ? ns : k)[0]': it is read-only ('ns' is const)|kept" },
				{ "beside a part of a call's result, not run", held, "(no ? c.xs : make().xs).push(1); s += to_string(asked);", "1|kept" },
				{ "a conditional that is an index", held, "(yes ? cs : hs)[yes ? 1 : 0].hit();", "Cannot call 'hit' on '(yes ? cs : hs)[...]': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a conditional that is an index alone", held, "cs[yes ? 1 : 0].hit();", "Cannot call 'hit' on 'cs[...]': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a conditional that is an index in an arm", held, "(yes ? cs[no ? 0 : 1] : h).hit();", "Cannot call 'hit' on '(yes ? cs[...] : h)': 'cs' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "a scalar's alias in an arm", held, "const var ns = [1]; auto& e = ns[0]; int m = 5; auto f = [](int& x) { x = 3; }; f(yes ? e : m);", "Cannot pass '(yes ? e : m)' of const 'e' to parameter 'x' of lambda: the lambda writes through it (line 5)|kept" },
				{ "keys of an earlier turn", held, "for (int j = 0; j < 4; ++j) { try { (j % 2 == 0 ? cs[j / 2] : hs[j / 2]).hit(); s += to_string(j); } catch (x) { s += \"!\"; } } s += to_string(hs[0].v) + to_string(hs[1].v) + to_string(cs[0].v);", "!1!3331|kept" },
				{ "a vector two objects share, the handle's", held, "(no ? ca.pos : ha.pos).x = 9.0; s += to_string(ha.pos.x) + to_string(ca.pos.x);", "9.01.0|kept" },
				{ "a vector two objects share, the const's", held, "(yes ? ca.pos : ha.pos).x = 9.0;", "Cannot assign to '(yes ? ca.pos : ha.pos).x': it is read-only ('ca' is const)|kept" },
				{ "a method that writes nothing", held, "(no ? c : calm).hit(); (yes ? calm : c).hit(); s += to_string((yes ? c : d).v);", "1|kept" },
				{ "a method that writes, of the other class", held, "(yes ? c : calm).hit();", "Cannot call 'hit' on '(yes ? c : calm)': 'c' is const and 'hit' writes its receiver (line 1)|kept" },
			});
		});

		test("a_parallel_for_over_a_const_is_refused_as_a_range_for", [each]() {
			each({
				{ "typed", "const array<int> c = [1, 2];", "parallel_for (int& x : c) { x = 9; }", "load: cannot bind 'x' (declared int&) to an element of const 'c'; declare it const int& or auto& (declared at 4:77)" },
				{ "typed, auto&", "const array<int> c = [1, 2];", "parallel_for (auto& x : c) { x = 9; }", "load: cannot assign to const 'x' (declared at 5:7)" },
				{ "typed, a field", "const Pod c;", "parallel_for (auto& x : c.xs) { x = 9; }", "load" },
				{ "typed, the second array", "const array<int> c = [1, 2];", "parallel_for (auto& w, int& x : k, c) { x = 9; }", "load" },
				{ "typed, an arm", "const array<int> c = [1, 2];", "parallel_for (int& x : n ?? c) { x = 9; }", "load" },
				{ "a const parameter", "array<int> c = [1, 2]; void f(const array<int>& q) { parallel_for (auto& x : q) { x = 9; } }", "f(c);", "load" },
				{ "T&", "const var c = [1, 2];", "parallel_for (int& x : c) { x = 9; }", "Cannot bind 'x' (declared int&) to an element of const 'c'; declare it const int& or auto&|kept" },
				{ "auto&", "const var c = [1, 2];", "parallel_for (auto& x : c) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a compound store", "const var c = [1, 2];", "parallel_for (auto& x : c) { x += 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a field of an element", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { p.v = 9; }", "Cannot assign to 'p.v': it is read-only ('p' is const)|kept" },
				{ "a method of an element", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { p.hit(); }", "Cannot call 'hit' on 'p': 'p' is const and 'hit' writes its receiver (line 1)|kept" },
				{ "an element's array", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { p.xs.push(9); }", "Cannot call 'push' on 'p.xs': 'p' is const and 'push' changes it|kept" },
				{ "an argument", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { hits(p); }", "Cannot pass const 'p' to parameter 'p' of 'hits': 'hits' writes through it (line 3)|kept" },
				{ "a name inside", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { auto& q = p.xs; q.push(9); }", "Cannot call 'push' on 'q': 'q' is const and 'push' changes it|kept" },
				{ "a loop inside", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { for (auto& x : p.xs) { x = 9; } }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a body that returns from a loop", "const var c = [Pod(), Pod()];", "parallel_for (auto& p : c) { for (int i = 0; i < 2; i++) { if (i == 1) { p.v = 9; return; } } }", "Cannot assign to 'p.v': it is read-only ('p' is const)|kept" },
				{ "a function's own", "var c = 1; string g() { const var q = Pod(); try { parallel_for (auto& x : q.xs) { x = 9; } } catch (x) { return x.message + to_json(q.xs); } return \"ran\"; }", "s += g();", "Cannot assign to 'x': it is read-only[1]|kept" },
				{ "the second array", "const var c = [1, 2];", "parallel_for (auto& w, auto& x : k, c) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a name for it", "const var c = [1, 2];", "auto& q = c; parallel_for (auto& x : q) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "an arm", "const var c = [1, 2];", "parallel_for (auto& x : yes ? c : k) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a computed element", "const var c = [[1], [2]];", "for (int i = 0; i < 1; i++) { parallel_for (auto& x : c[i + 1]) { x = 9; } }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a computed element, T&", "const var c = [[1], [2]];", "for (int i = 0; i < 1; i++) { parallel_for (int& x : c[i + 1]) { x = 9; } }", "Cannot bind 'x' (declared int&) to an element of const 'c'; declare it const int& or auto&|kept" },
				{ "a method that loops over its own", "class B { array<int> xs = [1]; void go() { parallel_for (auto& x : xs) { x = 9; } } } const var c = B();", "c.go();", "Cannot call 'go' on 'c': 'c' is const and 'go' writes its receiver (line 4)|kept" },
				// one loop over a const's array and a writable one
				{ "a const and a var in turn", "const var c = [1, 2]; void f(bool constant) { var q = [1]; auto& u = constant ? c : q; parallel_for (auto& x : u) { x = 9; } }", "f(true);", "Cannot assign to 'x': it is read-only|kept" },
				{ "a var parameter", "array<int> c = [1, 2]; void f(var& q) { parallel_for (auto& x : q) { x = 9; } }", "f(c);", "|[9,9]" },
				// what reads, what a handle holds and what is no const's
				{ "reads", "const array<int> c = [1, 2];", "parallel_for (auto& w, auto& x : k, c) { w = x; } parallel_for (auto& w, const int& x : k, c) { w += x; } parallel_for (auto& w, int x : k, c) { x += 1; w += x; } s += to_json(k);", "[4,7]|kept" },
				{ "reads through a var", "const var c = [1, 2];", "parallel_for (auto& w, auto& x : k, c) { w = x; } parallel_for (auto x : c) { x = 9; } parallel_for (const auto& x : c) { int y = x; } s += to_json(k);", "[1,2]|kept" },
				{ "a write no element reaches", "const var c = [1, 2];", "parallel_for (auto& x : c) { if (x > 5) { x = 9; } }", "|kept" },
				{ "no element", "const var c = array<int>();", "parallel_for (auto& x : c) { x = 9; }", "|kept" },
				{ "a handle's array", "const var c = new Pod();", "parallel_for (auto& x : c.xs) { x = 9; } parallel_for (int& x : c.xs) { x += 1; }", "|{\"$id\":1,\"$type\":\"Pod\",\"$val\":{\"v\":1,\"xs\":[10]}}" },
				{ "handles", "const array<shared_ptr<Pod>> c = [new Pod()];", "parallel_for (auto& p : c) { p->v = 9; }", "|[{\"$id\":1,\"$type\":\"Pod\",\"$val\":{\"v\":9,\"xs\":[1]}}]" },
				{ "handles in a var", "const var c = [new Pod(), new Pod()];", "parallel_for (auto& p : c) { p.v = 9; }", "|[{\"$id\":1,\"$type\":\"Pod\",\"$val\":{\"v\":9,\"xs\":[1]}},{\"$id\":2,\"$type\":\"Pod\",\"$val\":{\"v\":9,\"xs\":[1]}}]" },
				{ "no const", "var c = [1, 2];", "parallel_for (auto& x : c) { x = 9; }", "|[9,9]" },
			});
		});

		test("an_engine_cloned_from_the_program_refuses_what_the_program_refuses", [this]() {
			const auto with_library = [](engine& a_engine) { jai::stdlib::register_all(a_engine); };
			auto e = make_engine();
			e->on_clone(with_library);
			with_library(*e);
			e->execute("class Pod { array<int> xs = [1, 2]; } string f() { const var c = Pod(); const var d = [[1, 2]]; string s = \"\"; try { parallel_for (auto& x : c.xs) { x = 9; } } catch (x) { s += x.message; } "
			           "try { parallel_for (int& x : c.xs) { x = 9; } } catch (x) { s += \"|\" + x.message; } try { for (auto& [x, y] : d) { x = 9; } } catch (x) { s += \"|\" + x.message; } return s + to_string(c.xs[0]) + to_string(d[0][0]); }");
			const std::string refused = "Cannot assign to 'x': it is read-only|Cannot bind 'x' (declared int&) to an element of const 'c'; declare it const int& or auto&|Cannot assign to 'x': it is read-only11";
			check_eq(refused, e->clone()->execute("f()").to_string(), "a clone made before a run");
			check_eq(refused, e->execute("f()").to_string());
			check_eq(refused, e->clone()->execute("f()").to_string(), "a clone made after one");
		});

		test("the_overload_a_call_runs_decides_whether_it_writes_a_const", [each]() {
			each({
				{ "typed, by count", "const Pick c;", "c.value(7);", "load: cannot call 'value' on 'c': 'c' is const and 'value' writes its receiver (line 2) (declared at 4:71)" },
				{ "typed, by kind", "const Pick c;", "c.ap(7);", "load" },
				{ "typed, a default", "const Pick c;", "c.d(7);", "load" },
				{ "typed, a call operator", "const Pick c;", "c(7);", "load" },
				{ "typed, inherited", "const Late c;", "c.ap(7);", "load" },
				{ "typed, through a method", "const Pick c;", "c.sets();", "load" },
				{ "typed, a var argument", "const Pick c;", "var a = 7; c.ap(a);", "Cannot call 'ap' on 'c': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "typed, a var argument of a call operator", "const Pick c;", "var a = 7; c(a);", "Cannot call 'operator()' on 'c': 'c' is const and 'operator()' writes its receiver (line 2)|kept" },
				{ "typed, what only reads", "const Pick c;", "var a = \"a\"; s += to_string(c.value() + c.ap(\"a\") + c.ap(a) + c.d(a) + c(\"a\") + c(a) + c.asks());", "28|kept" },
				{ "by count", "const var c = Pick();", "c.value(7);", "Cannot call 'value' on 'c': 'c' is const and 'value' writes its receiver (line 2)|kept" },
				{ "by kind", "const var c = Pick();", "c.ap(7);", "Cannot call 'ap' on 'c': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "a var argument", "const var c = Pick();", "var a = 7; c.ap(a);", "Cannot call 'ap' on 'c': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "a default", "const var c = Pick();", "var a = 7; c.d(a);", "Cannot call 'd' on 'c': 'c' is const and 'd' writes its receiver (line 2)|kept" },
				{ "inherited", "const var c = Late();", "var a = 7; c.ap(a);", "Cannot call 'ap' on 'c': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "an inherited call operator", "const var c = Late();", "var a = 7; c(a);", "Cannot call 'operator()' on 'c': 'c' is const and 'operator()' writes its receiver (line 2)|kept" },
				{ "an element", "const var c = [Pick()];", "var a = 7; int i = 0; c[i].ap(a);", "Cannot call 'ap' on 'c[i]': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "an element's call operator", "const var c = [Pick()];", "var a = 7; c[0](a);", "Cannot call 'operator()' on 'c[0]': 'c' is const and 'operator()' writes its receiver (line 2)|kept" },
				{ "in a lambda", "const var c = Pick();", "var a = 7; auto f = [&c, a]() { c.ap(a); }; f();", "Cannot call 'ap' on 'c': 'c' is const and 'ap' writes its receiver (line 2)|kept" },
				{ "through a method", "const var c = Pick();", "c.sets();", "Cannot call 'sets' on 'c': 'c' is const and 'sets' writes its receiver (line 2)|kept" },
				{ "what only reads", "const var c = Pick();", "var a = \"a\"; s += to_string(c.value() + c.ap(\"a\") + c.ap(a) + c.d(a) + c(\"a\") + c(a) + c.asks());", "28|kept" },
				{ "the arguments run once, ahead of the refusal", "const var c = Pick();", "int calls = 0; auto next = [&calls]() { calls += 1; return 7; }; try { c.ap(next()); } catch (e) { s += to_string(calls); }", "1|kept" },
				{ "a handle's object", "const var c = [new Pick()];", "var a = 7; s += to_string(c[0].ap(a)); a = 4; c[0].ap(a);", "7|kept" },
				{ "reflect::invoke", "const var c = Pick();", "reflect::invoke(c, \"ap\", 7);", "Cannot pass const 'c' to a T& parameter of 'reflect::invoke': 'reflect::invoke' writes through it|kept" },
				{ "reflect::invoke, what only reads", "const var c = Pick();", "s += to_string(reflect::invoke(c, \"ap\", \"a\") + reflect::invoke(c, \"value\"));", "8|kept" },
				{ "reflect::bind", "const var c = Pick();", "auto f = reflect::bind(c, \"ap\"); s += to_string(f(\"a\")) + \" \"; f(7);", "4 Cannot pass const 'c' to a T& parameter of 'reflect::bind': 'reflect::bind' writes through it|kept" },
				{ "no const", "var c = Pick();", "var a = 7; c.ap(a); s += to_string(c.value()); c(4);", "7|kept" },
			});
		});

		test("the_first_name_over_an_array_is_judged_as_the_second", [each]() {
			each({
				{ "typed", "const array<array<int>> c = [[1, 2]];", "for (auto& [x, y] : c) { x = 9; }", "load: cannot assign to const 'x' (declared at 5:19)" },
				{ "typed, a class's first", "const array<Two> c = [Two()];", "for (auto& [x, y] : c) { x = 9; }", "load" },
				{ "typed, in a lambda", "const array<array<int>> c = [[1, 2]];", "for (auto& [x, y] : c) { auto f = [&x]() { x = 9; }; f(); }", "load" },
				{ "a var", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { x = 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "its second", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { y = 9; }", "Cannot assign to 'y': it is read-only|kept" },
				{ "a class's first", "const var c = [Two()];", "for (auto& [x, y] : c) { x += 9; }", "Cannot assign to 'x': it is read-only|kept" },
				{ "a class's first, by its name", "const var c = [Two()];", "for (auto& p : c) { p.first = 9; }", "Cannot assign to 'p.first': it is read-only ('p' is const)|kept" },
				{ "a builtin", "const var c = [[[1], [2]]];", "for (auto& [x, y] : c) { x.push(9); }", "Cannot call 'push' on 'x': 'x' is const and 'push' changes it|kept" },
				{ "an argument", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { three(x); }", "Cannot pass const 'x' to parameter 'x' of 'three': 'three' writes through it (line 3)|kept" },
				{ "a typed reference", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { int& z = x; z = 9; }", "Cannot bind 'z' (declared int&) to const 'x'; declare it const int& or auto&|kept" },
				{ "in a lambda", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { auto f = [&x]() { x = 9; }; f(); }", "Cannot assign to 'x': it is read-only|kept" },
				// a map's key says so whichever the container was
				{ "a map's key", "const var c = {\"a\": 1};", "for (auto& [q, v] : c) { q = \"z\"; }", "Cannot mutate 'q': map keys are read-only|kept" },
				{ "a map's key, by the entry", "const var c = {\"a\": 1};", "for (auto& e : c) { e.first = \"z\"; }", "Cannot mutate 'e.first': map keys are read-only|kept" },
				{ "a map's key, a typed reference", "const var c = {\"a\": 1};", "for (auto& [q, v] : c) { string& z = q; z = \"z\"; }", "Cannot alias 'q': map keys are read-only (copy it instead: var k = q, or take it as const T&)|kept" },
				{ "a var map's key", "var c = {\"a\": 1};", "for (auto& [q, v] : c) { q = \"z\"; }", "Cannot mutate 'q': map keys are read-only|kept" },
				// what reads, copies, what a handle holds and what is no const's
				{ "reads and copies", "const var c = [[1, 2]];", "for (auto& [x, y] : c) { s += to_string(x + y); } for (auto [x, y] : c) { x = 9; y = 8; s += to_string(x + y); }", "317|kept" },
				{ "handles", "const var c = [[new Pod(), new Pod()]];", "for (auto& [x, y] : c) { x.v = 9; s += to_string(c[0][0].v); x.v = 1; }", "9|kept" },
				{ "typed handles", "const array<shared_ptr<Two>> c = [new Two()];", "for (auto& [x, y] : c) { x = 9; y = 8; }", "|[{\"$id\":1,\"$type\":\"Two\",\"$val\":{\"first\":9,\"second\":8}}]" },
				{ "no const", "var c = [[1, 2]];", "for (auto& [x, y] : c) { x = 9; y = 8; }", "|[[9,8]]" },
			});
		});
	}
};

} // namespace jai::foundry::tests

using const_places_tests = jai::foundry::tests::const_places_tests;
FOUNDRY_REGISTER(const_places_tests)
