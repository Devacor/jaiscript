#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// An auto& over a const held in a var names it const: where the load cannot type the path, its write raises, and so does that of a function given it
// by reference, unless a handle stands on the way
class const_alias_tests : public suite {
public:
	const_alias_tests() : suite("Const Aliases") {}

	void forge_tests() override {
		struct row { const char* name; const char* held; const char* code; const char* shown; const char* said; };
		static const std::vector<row> table = {
			{ "a loop's element", "const var c = [1, 2];", "for (auto& x : c) { x = 3; }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a compound store", "const var c = [1, 2];", "for (auto& x : c) { x += 3; }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "an increment", "const var c = [1, 2];", "for (auto& x : c) { ++x; }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a const var parameter", "var c = [1, 2]; auto f = [](const var& p) { for (auto& x : p) { x = 3; } };", "f(c);", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a const auto parameter", "var c = [1, 2]; auto f = [](const auto& p) { auto& r = p; r[0] = 3; };", "f(c);", "c", "Cannot assign to 'r[0]': it is read-only ('r' is const)|[1, 2]" },
			{ "a name for the whole", "const var c = [1, 2];", "auto& r = c; r = 3;", "c", "refused at load" },
			{ "its element", "const var c = [1, 2];", "auto& r = c; r[0] = 3;", "c", "Cannot assign to 'r[0]': it is read-only ('r' is const)|[1, 2]" },
			{ "a builtin that writes", "const var c = [1, 2];", "auto& r = c; r.push(3);", "c", "Cannot call 'push' on 'r': 'r' is const and 'push' changes it|[1, 2]" },
			{ "a builtin that reads", "const var c = [1, 2];", "auto& r = c; s += to_string(r.size());", "c", "2|[1, 2]" },
			{ "a name for an element", "const var c = [1, 2];", "auto& e = c[1]; e = 3;", "c", "Cannot assign to 'e': it is read-only|[1, 2]" },
			{ "a field", "const var c = Pod();", "auto& e = c.v; e = 3;", "c.v", "Cannot assign to 'e': it is read-only|1" },
			{ "a name for a name", "const var c = [1, 2];", "auto& a = c; auto& b = a; b[0] = 3;", "c", "Cannot assign to 'b[0]': it is read-only ('b' is const)|[1, 2]" },
			{ "a loop over a name", "const var c = [1, 2];", "auto& r = c; for (auto& x : r) { x = 3; }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a loop 3 blocks down", "const var c = [1, 2];", "{ { { for (auto& x : c) { x = 3; } } } }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a loop 7 blocks down", "const var c = [1, 2];", "{ { { { { { { for (auto& x : c) { x = 3; } } } } } } } }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a loop 11 blocks down", "const var c = [1, 2];", "{ { { { { { { { { { { for (auto& x : c) { x = 3; } } } } } } } } } } } }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a loop in a loop", "const var c = [[1], [2]];", "for (auto& row : c) { for (auto& x : row) { x = 3; } }", "c", "Cannot assign to 'x': it is read-only|[[1], [2]]" },
			{ "a typed reference to it", "const var c = [1, 2];", "for (auto& x : c) { int& y = x; y = 3; }", "c", "Cannot bind 'y' (declared int&) to const 'x'; declare it const int& or auto&|[1, 2]" },
			{ "a map's values", "const var c = {\"k\": 1};", "for (auto& [k, v] : c) { v = 3; }", "c", "Cannot assign to 'v': it is read-only|{\"k\": 1}" },
			{ "a map's entry", "const var c = {\"k\": 1};", "for (auto& kv : c) { kv.second = 3; }", "c", "Cannot assign to 'kv.second': it is read-only ('kv' is const)|{\"k\": 1}" },
			{ "a map's handle", "const var c = {\"k\": new Pod()};", "for (auto& [k, v] : c) { v = 3; }", "c[\"k\"].v", "Cannot assign to 'v': it is read-only|1" },
			{ "an array's handle", "const var c = [new Pod()];", "for (auto& x : c) { x = 3; }", "c[0].v", "Cannot assign to 'x': it is read-only|1" },
			{ "a computed key", "const var c = [Pod(), Pod()];", "int i = 0; auto& e = c[i + 1].v; e = 3;", "c[1].v", "Cannot assign to 'e': it is read-only|1" },
			{ "a name's key", "const var c = [Pod(), new Pod()];", "int i = 0; auto& e = c[i].v; i = 1; e += 3;", "c[0].v", "Cannot assign to 'e': it is read-only|1" },
			{ "a loop over a computed element", "const var c = [[1], [2]];", "int i = 0; for (auto& x : c[i + 1]) { x = 3; }", "c", "Cannot assign to 'x': it is read-only|[[1], [2]]" },
			{ "a loop over a computed element's map", "const var c = [{\"k\": 1}];", "int i = 0; for (auto& [k, v] : c[i + 0]) { v = 3; }", "c", "Cannot assign to 'v': it is read-only|[{\"k\": 1}]" },
			{ "a name for a name for a computed element", "const var c = [Pod(), Pod()];", "int i = 0; auto& a = c[i + 1]; auto& e = a.v; ++e;", "c[1].v", "Cannot assign to 'e': it is read-only|1" },
			{ "a computed key, its name hidden", "const var c = [Pod(), Pod()];", "int i = 0; auto& e = c[i + 1].v; { var c = [new Pod(), new Pod()]; e = 3; }", "c[1].v", "Cannot assign to 'e': it is read-only|1" },
			{ "a builtin that writes a computed element's array", "const var c = [Pod(), Pod()];", "int i = 0; auto& e = c[i + 1].xs; e.push(3);", "c[1].xs", "Cannot call 'push' on 'e': 'e' is const and 'push' changes it|[1, 2]" },
			{ "a typed reference to a computed element", "const var c = [Pod(), Pod()];", "int i = 0; auto& e = c[i + 1].v; int& y = e; y = 3;", "c[1].v", "Cannot bind 'y' (declared int&) to const 'e'; declare it const int& or auto&|1" },
			{ "the last element of a name", "const var c = [new Pod(), Pod()];", "auto& r = c; auto& e = r.back(); e.v = 3;", "c[1].v", "Cannot assign to 'e.v': it is read-only ('e' is const)|1" },
			{ "a key of a name's map", "const var c = {\"k\": Pod()};", "auto& r = c; auto& e = r.get(\"k\", Pod()); e.v = 3;", "c[\"k\"].v", "Cannot assign to 'e.v': it is read-only ('e' is const)|1" },
			{ "a computed key read", "const var c = [Pod(), Pod()];", "int i = 0; auto& e = c[i + 1].v; s += to_string(e);", "c[1].v", "1|1" },
			{ "a name hides its path's", "const var c = Pod();", "auto& e = c.v; { var c = 1; e = 3; }", "c.v", "Cannot assign to 'e': it is read-only|1" },
			{ "its own method", "const var c = [Pod()];", "auto& e = c[0]; e.hit();", "c[0].v", "Cannot call 'hit' on 'e': 'e' is const and 'hit' writes its receiver (line 1)|1" },
			{ "a name for a name's part, its own method", "const var c = {\"k\": [Pod()]};", "auto& r = c; auto& e = r[\"k\"][0]; e.hit();", "c[\"k\"][0].v", "Cannot call 'hit' on 'e': 'e' is const and 'hit' writes its receiver (line 1)|1" },
			{ "a loop's element, its own method", "const var c = [Pod()];", "for (auto& x : c) { s += to_string(x.read()); x.hit(); }", "c[0].v", "1Cannot call 'hit' on 'x': 'x' is const and 'hit' writes its receiver (line 1)|1" },
			// a lambda that captures the name by reference
			{ "in a lambda", "const var c = [1, 2];", "auto& e = c[0]; auto f = [&]() { e = 3; }; f();", "c", "Cannot assign to 'e': it is read-only|[1, 2]" },
			{ "in a lambda that names it", "const var c = [1, 2];", "auto& e = c[0]; auto f = [&e]() { ++e; }; f();", "c", "Cannot assign to 'e': it is read-only|[1, 2]" },
			{ "in a lambda's lambda", "const var c = Pod();", "auto& r = c.xs; auto f = [&]() { auto g = [&]() { r[0] = 3; }; g(); }; f();", "c.xs", "Cannot assign to 'r[0]': it is read-only ('r' is const)|[1, 2]" },
			{ "in a lambda under a name that hides its path's", "const var c = Pod();", "auto& e = c.v; { var c = 1; auto f = [&]() { e = 3; }; f(); }", "c.v", "Cannot assign to 'e': it is read-only|1" },
			{ "in a lambda kept past the name", "const var c = Pod();", "function<void()> f; { auto& e = c.v; f = [&]() { e = 3; }; } f();", "c.v", "Cannot assign to 'e': it is read-only|1" },
			{ "a loop's element in a lambda", "const var c = [1, 2];", "for (auto& x : c) { auto f = [&]() { x = 3; }; f(); }", "c", "Cannot assign to 'x': it is read-only|[1, 2]" },
			{ "a builtin that writes in a lambda", "const var c = Pod();", "auto& r = c.xs; auto f = [&]() { r.push(3); }; f();", "c.xs", "Cannot call 'push' on 'r': 'r' is const and 'push' changes it|[1, 2]" },
			{ "its own method in a lambda", "const var c = [Pod()];", "auto& e = c[0]; auto f = [&]() { e.hit(); }; f();", "c[0].v", "Cannot call 'hit' on 'e': 'e' is const and 'hit' writes its receiver (line 1)|1" },
			{ "given on in a lambda", "const var c = [1, 2];", "auto& e = c[0]; auto f = [&]() { lam(e); }; f();", "c", "Cannot pass const 'e' to parameter 'x' of lambda: the lambda writes through it (line 2)|[1, 2]" },
			{ "one lambda, a const's element and a handle's", "const var c = [new Pod(), Pod()];", "for (int i = 1; i >= 0; --i) { auto& e = c[i].v; auto f = [&]() { e = 3; }; try { f(); } catch (x) { s += \"r\"; } }", "c[0].v + c[1].v", "r|4" },
			{ "read in a lambda", "const var c = [1, 2];", "auto& e = c[0]; auto f = [&]() { return e; }; s += to_string(f());", "c", "1|[1, 2]" },
			{ "a handle's field in a lambda", "const var c = new Pod();", "auto& e = c.v; auto f = [&]() { e = 3; }; f();", "c.v", "|3" },
			{ "a handle's own method in a lambda", "const var c = [new Pod()];", "for (auto& x : c) { auto f = [&]() { x.hit(); }; f(); }", "c[0].v", "|3" },
			{ "a plain var in a lambda", "var c = [1, 2];", "auto& e = c[0]; auto f = [&]() { e = 3; lam(c[1]); }; f();", "c", "|[3, 3]" },
			{ "a lambda's copy", "const var c = [1, 2];", "auto& e = c[0]; auto f = [e]() { e = 3; return e; }; s += to_string(f());", "c", "3|[1, 2]" },
			// past a handle the const owns nothing
			{ "a computed key's handle", "const var c = [Pod(), new Pod()];", "int i = 0; auto& e = c[i + 1].v; e = 3;", "c[1].v", "|3" },
			{ "a loop over a computed handle's array", "const var c = [Pod(), new Pod()];", "int i = 0; for (auto& x : c[i + 1].xs) { x = 3; }", "c[1].xs", "|[3, 3]" },
			{ "a name's last handle", "const var c = [Pod(), new Pod()];", "auto& r = c; auto& e = r.back(); e.v = 3;", "c[1].v", "|3" },
			{ "a fallback", "const var c = {\"k\": Pod()};", "Pod p; auto& r = c; auto& e = r.get(\"q\", p); e.v = 3; s += to_string(e.v);", "c[\"k\"].v", "3|1" },
			{ "an element's object", "const var c = [new Pod()];", "for (auto& x : c) { x.v = 3; }", "c[0].v", "|3" },
			{ "an entry's object", "const var c = {\"k\": new Pod()};", "for (auto& [k, v] : c) { v.v = 3; }", "c[\"k\"].v", "|3" },
			{ "a handle's field", "const var c = new Pod();", "auto& e = c.v; e = 3;", "c.v", "|3" },
			{ "a handle's array", "const var c = new Pod();", "auto& r = c.xs; for (auto& x : r) { x = 3; }", "c.xs", "|[3, 3]" },
			{ "a handle's array, bound anew", "const var c = new Pod();", "auto& r = c; auto& xs = r.xs; xs.push(3); xs[0] = 4;", "c.xs", "|[4, 2, 3]" },
			// neither a copy nor a plain variable is const
			{ "a copy", "const var c = [1, 2];", "for (auto x : c) { x = 3; s += to_string(x); }", "c", "33|[1, 2]" },
			{ "a var loop's copy", "const var c = [1, 2];", "for (var x : c) { x = \"t\"; s += x; }", "c", "tt|[1, 2]" },
			{ "a plain var", "var c = [1, 2];", "auto& r = c; for (auto& x : r) { x = 3; }", "c", "|[3, 3]" },
			{ "a call's result", "const var c = [1, 2];", "for (auto& x : array::slice(c, 0, 1)) { x = 3; s += to_string(x); }", "c", "3|[1, 2]" },
			// a name in between that hides the const's, and an index that moved on: the write is the one the path was bound for
			{ "a hiding name", "const var c = new Pod();", "auto& e = c.v; { var c = Pod(); e = 3; }", "c.v", "|3" },
			{ "a moved index", "const var c = [new Pod(), Pod()];", "int i = 0; auto& e = c[i].v; i = 1; e = 3;", "c[0].v", "|3" },
			// given to a T&: the function the call runs decides, whatever names it
			{ "an element given to a namespace's function", "const var c = [1, 2];", "auto& e = c[0]; N::put(e);", "c", "Cannot pass const 'e' to parameter 'x' of 'put': 'put' writes through it (line 2)|[1, 2]" },
			{ "an element given to a lambda", "const var c = [1, 2];", "auto& e = c[0]; lam(e);", "c", "Cannot pass const 'e' to parameter 'x' of lambda: the lambda writes through it (line 2)|[1, 2]" },
			{ "an element given to a function variable", "const var c = [1, 2];", "auto& e = c[0]; fv(e);", "c", "Cannot pass const 'e' to parameter 'x' of lambda: the lambda writes through it (line 2)|[1, 2]" },
			{ "an element given to a var's method", "const var c = [1, 2];", "auto& e = c[0]; own.set(e);", "c", "Cannot pass const 'e' to parameter 'x' of 'set': 'set' writes through it (line 2)|[1, 2]" },
			{ "an element given to a functor", "const var c = [1, 2];", "auto& e = c[0]; own(e);", "c", "Cannot pass const 'e' to parameter 'x' of '()': '()' writes through it (line 2)|[1, 2]" },
			{ "an element given to a constructor", "const var c = [1, 2];", "auto& e = c[0]; Own o(e);", "c", "Cannot pass const 'e' to parameter 'x' of 'Own': 'Own' writes through it (line 2)|[1, 2]" },
			{ "an element given to a base's constructor", "const var c = [1, 2];", "auto& e = c[0]; Of o(e);", "c", "Cannot pass const 'e' to parameter 'x' of 'Of': 'Of' writes through it (line 2)|[1, 2]" },
			{ "a loop's element given on", "const var c = [1, 2];", "for (auto& x : c) { lam(x); }", "c", "Cannot pass const 'x' to parameter 'x' of lambda: the lambda writes through it (line 2)|[1, 2]" },
			{ "a map's value given on", "const var c = {\"k\": 1};", "for (auto& [k, v] : c) { N::put(v); }", "c", "Cannot pass const 'v' to parameter 'x' of 'put': 'put' writes through it (line 2)|{\"k\": 1}" },
			{ "a map's entry's value given on", "const var c = {\"k\": 1};", "for (auto& kv : c) { lam(kv.second); }", "c", "Cannot pass 'kv.second' of const 'kv' to parameter 'x' of lambda: the lambda writes through it (line 2)|{\"k\": 1}" },
			{ "a typed map's entry's value given on", "const map<int, int> c = {{0, 1}};", "for (auto& kv : c) { fv(kv.second); }", "c", "Cannot pass 'kv.second' of const 'kv' to parameter 'x' of lambda: the lambda writes through it (line 2)|{0: 1}" },
			{ "a part of a name given on", "const var c = {\"k\": [1, 2]};", "auto& r = c[\"k\"]; lam(r[1]);", "c", "Cannot pass 'r[1]' of const 'r' to parameter 'x' of lambda: the lambda writes through it (line 2)|{\"k\": [1, 2]}" },
			{ "a name for a name given on", "const var c = {\"k\": [1, 2]};", "auto& a = c[\"k\"]; auto& b = a; N::more(b);", "c", "Cannot pass const 'b' to parameter 'a' of 'more': 'more' writes through it (line 2)|{\"k\": [1, 2]}" },
			{ "a conditional's arm given on", "const var c = [1, 2];", "auto& e = c[0]; int k = 5; bool b = true; lam(b ? e : k);", "c", "Cannot pass '(b ? e : k)' of const 'e' to parameter 'x' of lambda: the lambda writes through it (line 2)|[1, 2]" },
			{ "a computed key given on", "const var c = [Pod(), new Pod()];", "int i = 0; auto& e = c[i + 0].v; i = 1; lam(e);", "c[0].v", "Cannot pass const 'e' to parameter 'x' of lambda: the lambda writes through it (line 2)|1" },
			{ "an element given to what reads it", "const var c = [1, 2];", "auto& e = c[0]; s += to_string(N::read(e));", "c", "1|[1, 2]" },
			{ "a handle's field given on", "const var c = [new Pod()];", "for (auto& x : c) { lam(x.v); }", "c[0].v", "|3" },
			{ "a handle's array given on", "const var c = new Pod();", "auto& r = c.xs; N::more(r); lam(r[0]);", "c.xs", "|[3, 2, 3]" },
			{ "a conditional's arm behind a handle given on", "const var c = [new Pod()];", "auto& e = c[0].v; int k = 5; bool b = true; lam(b ? e : k);", "c[0].v", "|3" },
			{ "a computed key's handle given on", "const var c = [Pod(), new Pod()];", "int i = 0; auto& e = c[i + 1].v; i = -1; lam(e);", "c[1].v", "|3" },
			{ "a moved index given on", "const var c = [new Pod(), Pod()];", "int i = 0; auto& e = c[i].v; i = 1; lam(e);", "c[0].v", "|3" },
			{ "a hiding name given on", "const var c = new Pod();", "auto& e = c.v; { var c = Pod(); lam(e); }", "c.v", "|3" },
			{ "a plain var given on", "var c = [1, 2];", "auto& e = c[0]; lam(e);", "c", "|[3, 2]" },
			{ "a plain map's entry's array given on", "map<int, array<int>> c = {{0, [1]}};", "for (auto& kv : c) { lam(kv.second[0]); }", "c", "|{0: [3]}" },
		};
		for (const row& r : table) {
			test(r.name, [this, r]() {
				const std::string types = "class Pod { int v = 1; array<int> xs = [1, 2]; void hit() { v = 3; } int read() { return v; } }\n"
					"namespace N { void put(int& x) { x = 3; } int read(int& x) { return x; } void more(array<int>& a) { a.push(3); } } "
					"class Own { int got = 0; Own() {} Own(int& x) { got = x; x = 3; } void set(int& x) { x = 3; } void operator()(int& x) { x = 3; } } class Of : Own { Of(int& x) : Own(x) {} } "
					"auto lam = [](int& x) { x = 3; }; function<void(int&)> fv = lam; var own = Own();\n", held(r.held);
				const std::string run = std::string("string s = \"\"; try { ") + r.code + " } catch (e) { s += to_string(e); } ", shown = std::string("s + '|' + to_string(") + r.shown + ")";
				const auto said = [this](const std::string& source) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					try { return e->execute(source).to_string(); } catch (const std::exception& failure) { const std::string text = failure.what(); return text.find("error: cannot assign to const 'r'") != std::string::npos ? "refused at load" : "failed: " + text; }
				};
				check_eq(std::string(r.said), said(types + held + run + shown + ";"), "at program scope");
				check_eq(std::string(r.said), said(types + held + "string t() { " + run + "return " + shown + "; } t();"), "over a program variable");
				check_eq(std::string(r.said), said(types + "string t() { " + held + run + "return " + shown + "; } t();"), "over a local");
			});
		}
		// The program's and a namespace's names say what they are in every function, one ahead of the declaration too
		test("a_program_scope_name_for_a_part_of_a_const_answers_in_every_function", [this]() {
			const std::vector<std::string> programs = {
				"H auto& r = c.v; void f() { r = 3; }", "void f() { r = 3; } H auto& r = c.v;", "void f() { ++r; ++r; } H auto& r = c.v;",
				"void f() { put(r); } H auto& r = c.v;", "void f() { p.hit(); } H auto& p = c;", "void f() { int z = p + 2; } H auto& p = c;", "void f() { r = 3; } H auto& p = c; auto& r = p.v;",
				"class M { void g() { r = 3; } } void f() { M m; m.g(); } H auto& r = c.v;", "function<void()> f = [&]() { r = 3; }; H auto& r = c.v;",
				"void f(int r = 1) { ::r = 3; } H auto& r = c.v;", "namespace N { void g() { r = 3; } H auto& r = c.v; } void f() { N::g(); }",
				"namespace N { H auto& r = c.v; } namespace N { void g() { r = 3; } } void f() { N::g(); }", "namespace N { H auto& r = c.v; } void f() { N::r = 3; }",
				"namespace N { H auto& p = c; } void f() { put(N::p.v); }"
			};
			for (const auto& [held, want] : std::vector<std::pair<std::string, std::string>>{ {"const var c = Pod();", "refused 1"}, {"const Pod c;", "refused 1"}, {"var c = Pod();", "ran 3"}, {"Pod c;", "ran 3"}, {"const var c = new Pod();", "ran 3"} }) {
				for (std::string program : programs) {
					program.replace(program.find("H "), 1, held);
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					std::string got;
					try {
						got = e->execute("class Pod { int v = 1; void hit() { v = 3; } int operator+(int n) { v += n; return v; } } void put(int& x) { x = 3; }\n" + program +
							" string s = \"ran\"; try { f(); } catch (e) { s = \"refused\"; } `${s} ${" + (program.find("namespace") == std::string::npos ? "c.v" : "N::c.v") + "}`;").to_string();
					} catch (const std::exception& failure) { got = std::string(failure.what()).find("const") != std::string::npos ? "refused 1" : failure.what(); }
					check_eq(want, got, program);
				}
			}
		});
		// A lambda in the program's auto given as an element's callback stays what it is, unless some class's method of the name takes its callback by reference
		test("a_const_method_may_hand_the_programs_lambda_to_for_each", [this]() {
			const auto said = [this](const std::string& lambda, const std::string& more = "") {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				const std::string source = "string s = \"\"; auto f = " + lambda + "; class C { array<int> xs = [1, 2]; void each() { xs.for_each(f); } } " + more + "const C o = C(); o.each(); s + to_string(o.xs);";
				try { return e->execute(source).to_string(); } catch (const std::exception& failure) { return std::string(failure.what()).find("cannot call 'each' on 'o': 'o' is const") != std::string::npos ? std::string("refused") : failure.what(); }
			};
			for (const char* reads : {"[](int x) { s += to_string(x); }", "[](const int& x) { s += to_string(x); }", "[](int& x) { s += to_string(x); }"}) { check_eq(std::string("12[1, 2]"), said(reads), reads); }
			check_eq(std::string("refused"), said("[](int& x) { x = 3; }"));
			check_eq(std::string("refused"), said("[](int x) { s += to_string(x); }", "class R { void for_each(function<void(int)>& g) { g = [](int& x) { x = 3; }; } } R r; r.for_each(f); "));
		});
		// What the name was bound to last in its own frame decides, not what another frame of the function or an earlier turn bound
		test("a_name_bound_again_through_a_computed_key_answers_for_its_newest_binding", [this]() {
			for (const std::string store : { "e = 5", "five(e)", "fives += e" }) {
				const std::string types = "class Pod { int v = 1; }\nclass Five { void operator+=(int& x) { x = 5; } }\nFive fives; string s = \"\"; const var c = [Pod(), new Pod(), Pod()]; auto five = [](int& x) { x = 5; };\n";
				const auto said = [&](const std::string& source) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					return e->execute(types + source).to_string();
				};
				const std::string loop = "for (int i = 0; i < 3; ++i) { auto& e = c[i + 0].v; try { " + store + "; s += \"w\"; } catch (x) { s += \"r\"; } }", shown = " `${s} ${c[0].v} ${c[1].v} ${c[2].v}`";
				check_eq(std::string("rwr 1 5 1"), said(loop + shown + ";"), "a loop");
				check_eq(std::string("rwr 1 5 1"), said("string t() { " + loop + " return" + shown + "; } t();"), "a loop in a function");
				const std::string binds = "auto& e = c[i + 0].v; ", writes = "try { " + store + "; r += \"w\"; } catch (x) { r += \"r\"; } return r; }";
				const std::string deeper = "string f(int i, int j) { string r; " + binds + "if (j >= 0) { r = f(j, -1); } " + writes;
				check_eq(std::string("wr rw 1 5"), said(deeper + " s = f(0, 1); s += ` ${f(1, 0)}`; `${s} ${c[0].v} ${c[1].v}`;"), "a deeper frame of the function");
				const std::string left = "string f(int i, bool fails) { string r; " + binds + "if (fails) { throw \"x\"; } " + writes + " try { f(0, true); } catch (x) { s += x; }";
				check_eq(std::string("xwxr 1 5"), said(left + " s += f(1, false); try { f(1, true); } catch (x) { s += x; } s += f(0, false); `${s} ${c[0].v} ${c[1].v}`;"), "a frame an exception left");
				const std::string method = "class Q { string f(int i, int j) { string r; " + binds + "if (j >= 0) { r = f(j, -1); } " + writes + " } Q q;";
				check_eq(std::string("wr rw"), said(method + " `${q.f(0, 1)} ${q.f(1, 0)}`;"), "a method");
				check_eq(std::string("wrrw"), said("auto f = [](int i) { string r; " + binds + writes + "; `${f(1)}${f(0)}${f(2)}${f(1)}`;"), "a lambda");
				const std::string yields = "coroutine string f(int i) { string r; " + binds + "yield \"\"; try { " + store + "; r += \"w\"; } catch (x) { r += \"r\"; } yield r; } string deep(auto h, int j) { return j > 0 ? deep(h, j - 1) : h.next(); } ";
				check_eq(std::string("rwr 1 5 1"), said(yields + "auto a = f(0); auto b = f(1); auto d = f(2); a.next(); deep(b, 2); d.next(); s = deep(a, 1) + b.next() + deep(d, 3);" + shown + ";"), "coroutines that resume at other depths");
			}
		});
	}
};

} // namespace jai::foundry::tests

using const_alias_tests = jai::foundry::tests::const_alias_tests;
FOUNDRY_REGISTER(const_alias_tests)
