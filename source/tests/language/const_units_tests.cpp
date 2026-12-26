#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

#include <array>
#include <string>
#include <vector>

namespace jai::foundry::tests {

// A const one unit declares and another unit writes: refused at load where the load knows the const, raised at the write where a later unit
// made it one
class const_units_tests : public suite {
public:
	const_units_tests() : suite("Const Across Units") {}

	void forge_tests() override {
		struct row { const char* name; std::vector<const char*> units; const char* said; };
		// w writes, r reads in the writing unit; the last unit's value is compared, or the text of the first unit that fails
		static const std::vector<row> table = {
			// the load knows the const
			{ "an extern of a const", { "const int K = 2;", "extern int K; void w() { K = 5; }" }, "error: cannot assign to const 'K'" },
			{ "an extern above its own unit's const", { "extern int K; void w() { K = 5; } const int K = 2;" }, "error: cannot assign to const 'K'" },
			{ "an extern of a plain variable", { "int K = 2;", "extern int K; void w() { K = 5; }", "w(); K" }, "5" },
			{ "a namespace's const by its path", { "namespace N { const int K = 1; }", "void w() { N::K = 5; }" }, "error: cannot assign to const 'N::K'" },
			{ "a namespace's const in the namespace", { "namespace N { const int K = 1; }", "namespace N { void w() { K = 5; } }" }, "error: cannot assign to const 'K'" },
			{ "a const of the enclosing namespace", { "namespace N { const int K = 1; }", "namespace N::M { void w() { ++K; } }" }, "error: cannot assign to const 'K'" },
			{ "two blocks of one unit", { "namespace N { const int K = 1; } namespace N { void w() { K = 5; } }" }, "error: cannot assign to const 'K'" },
			{ "an extern of a namespace's const", { "namespace N { const int K = 1; }", "extern int N::K; void w() { N::K = 5; }" }, "error: cannot assign to const 'N::K'" },
			{ "a namespace's plain variable", { "namespace N { int K = 1; }", "void w() { N::K = 5; } namespace N { void v() { K += 1; } }", "w(); N::v(); N::K" }, "6" },
			{ "a local of the name", { "namespace N { const int K = 1; }", "namespace N { int w() { int K = 2; K = 5; return K; } }", "N::w() * 10 + N::K" }, "51" },
			{ "a const reference parameter", { "namespace N { const int K = 1; }", "int r(const int& x) { return x; }", "r(N::K)" }, "1" },
			{ "a reference parameter", { "namespace N { const int K = 1; }", "void put(int& x) { x = 9; } void w() { put(N::K); }" }, "error: 'put' writes through parameter 'x' (line 1); 'N::K' is const" },
			// a const array: its elements, its methods and a reference to it
			{ "an element", { "namespace N { const array<int> A = [1, 2]; }", "string s = \"\"; try { N::A[0] = 5; } catch (e) { s = e; } s + to_string(N::A)" }, "Cannot assign to 'N::A[0]': it is read-only ('N::A' is const)[1, 2]" },
			{ "an element of a const auto", { "namespace N { const auto A = [1, 2]; } string s = \"\"; try { N::A[0] = 5; } catch (e) { s = e; } s + to_string(N::A)" }, "Cannot assign to 'N::A[0]': it is read-only ('N::A' is const)[1, 2]" },
			{ "a method that writes", { "namespace N { const array<int> A = [1, 2]; }", "string s = \"\"; try { N::A.push(5); } catch (e) { s = \"raised\"; } s + to_string(N::A)" }, "raised[1, 2]" },
			{ "a method that reads", { "namespace N { const array<int> A = [1, 2]; }", "int n = 0; for (int i = 0; i < N::A.size(); ++i) { n += N::A[i]; } n" }, "3" },
			{ "what a const handle names", { "class V { int v = 1; } namespace N { const shared_ptr<V> h = new V(); }", "void w() { N::h->v = 5; } w(); N::h.v" }, "5" },
			// what a method hands back of it, of a class the writing unit does not declare
			{ "a part a method hands back", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const var K = P();", "void w() { K.self().s = \"x\"; }", k_try_w, "K.s" }, "Cannot assign to 'K.self(...).s': it is read-only ('K' is const)|a" },
			{ "a part a method hands back, called", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const var K = P();", "void w() { K.self().grow(); }", k_try_w, "K.n" }, "Cannot call 'grow' on 'K.self(...)': 'K' is const and 'grow' writes its receiver (line 1)|0" },
			{ "a part a method of a typed const hands back", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const P K = P();", "void w() { K.name() = \"x\"; }", k_try_w, "K.s" }, "Cannot assign to 'K.name(...)': it is read-only ('K' is const)|a" },
			{ "a name for a part a method hands back", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const var K = P();", "void w() { auto& t = K.self().xs; t.push(2); }", k_try_w, "to_string(K.xs)" }, "Cannot call 'push' on 't': 't' is const and 'push' changes it|[1]" },
			{ "a copy a method hands back", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const var K = P();", "void w() { K.copy().grow(); K.copy().xs.push(1); }", k_try_w, "to_string(K.xs)" }, "wrote|[1]" },
			{ "the object a const handle names, through a method", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } const var K = make_shared<P>();", "void w() { K.self().grow(); K.self().s = \"x\"; }", k_try_w, "K.s" }, "wrote|x" },
			{ "a part a method hands back of a const this unit declares", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "const P K = P(); void w() { K.self().s = \"x\"; }", k_try_w, "K.s" }, "Cannot assign to 'K.self(...).s': it is read-only ('K' is const)|a" },
			{ "a part a method hands back of a const this unit declares, called", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "const P K = P(); void w() { K.self().grow(); }", k_try_w, "K.n" }, "Cannot call 'grow' on 'K.self(...)': 'K' is const and 'grow' writes its receiver (line 1)|0" },
			{ "a part a method hands back of a const T&", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "P h; void put(const P& K) { K.name() = \"x\"; } void w() { put(h); }", k_try_w, "h.s" }, "Cannot assign to 'K.name(...)': it is read-only ('K' is const)|a" },
			{ "a part an operator() hands back of a const T&", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "P h; void put(const P& K) { K(1).s = \"x\"; } void w() { put(h); }", k_try_w, "h.s" }, "Cannot assign to 'K(...).s': it is read-only ('K' is const)|a" },
			{ "a name for a part a method hands back of a const T&", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "P h; void put(const P& K) { auto& t = K.self().xs; t.push(2); } void w() { put(h); }", k_try_w, "to_string(h.xs)" }, "Cannot call 'push' on 't': 't' is const and 'push' changes it|[1]" },
			{ "a part a method hands back of this unit's class over an earlier one", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "class Q : P { } const Q K = Q(); void w() { K.self().s = \"x\"; }", k_try_w, "K.s" }, "Cannot assign to 'K.self(...).s': it is read-only ('K' is const)|a" },
			{ "a part a method hands back of an earlier class's object in a const", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "class H { P p; } const H K = H(); void w() { K.p.self().s = \"x\"; }", k_try_w, "K.p.s" }, "Cannot assign to 'K.p.self(...).s': it is read-only ('K' is const)|a" },
			{ "a part an operator[] hands back of a const T&", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "P h; void put(const P& K) { K[0] = \"x\"; } void w() { put(h); }", k_try_w, "h.s" }, "Cannot assign to 'K[0]': it is read-only ('K' is const)|a" },
			{ "a copy a method hands back of a const this unit declares", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } P& operator()(int i) { return this; } string& operator[](int i) { return s; } }", "const P K = P(); void w() { K.copy().grow(); K.copy().xs.push(1); }", k_try_w, "to_string(K.xs) + K.s" }, "wrote|[1]a" },
			{ "what a method of a const hands back of no part of it", { "class V { int v = 1; } V HELD; array<int> CELLS = [1, 2]; class T { int k = 0; V& at() { return HELD; } int& operator[](int i) { return CELLS[i]; } }", "const T K = T(); void w() { K.at().v = 5; V& v = K.at(); v.v += 1; }", k_try_w, "HELD.v" }, "wrote|6" },
			{ "what an operator[] of a const hands back of no part of it", { "class V { int v = 1; } V HELD; array<int> CELLS = [1, 2]; class T { int k = 0; V& at() { return HELD; } int& operator[](int i) { return CELLS[i]; } }", "const T K = T(); void w() { K[0] = 5; int& x = K[1]; x = 6; }", k_try_w, "to_string(CELLS)" }, "wrote|[5, 6]" },
			// a later unit makes the name const
			{ "extern, then const", { "extern int K; void w() { K = 5; } int r() { return K; }", "const int K = 2;", k_try_w, "K * 10 + r()" }, "Cannot assign to 'K': it is read-only|22" },
			{ "extern, plain, then const", { "extern int K; void w() { K = 5; } int r() { return K; }", "int K = 1; int b() { return K; }", "const int K = 2;", k_try_w, "K * 100 + r() * 10 + b()" }, "Cannot assign to 'K': it is read-only|221" },
			{ "extern, const, then plain", { "extern int K; void w() { K = 5; } int r() { return K; }", "const int K = 2; int c() { return K; }", "int K = 1;", k_try_w, "K * 100 + r() * 10 + c()" }, "wrote|552" },
			{ "extern, then inline const", { "extern int K; void w() { K = 5; }", "inline const int K = 2;", k_try_w, "K" }, "Cannot assign to 'K': it is read-only|2" },
			{ "an extern array", { "extern array<int> K; void w() { K.push(5); }", "const array<int> K = [2];", k_try_w, "K.size()" }, "Cannot call 'push' on 'K': 'K' is const and 'push' changes it|1" },
			{ "an extern read before the later const", { "int K = 1;", "extern int K; void w() { K = 5; } int r() { return K; }", "const int K = 2;", k_try_w, "K * 10 + r()" }, "wrote|25" },
			{ "a namespace's variable by its path", { "namespace N { int K = 1; } void w() { N::K = 5; }", "namespace N { const int K = 2; int c() { return K; } }", k_try_w, "N::K * 10 + N::c()" }, "Cannot assign to 'N::K': it is read-only|22" },
			{ "a namespace's variable in the namespace", { "namespace N { int K = 1; void w() { K = 5; } int r() { return K; } } void w() { N::w(); }", "namespace N { const int K = 2; }", k_try_w, "N::K * 10 + N::r()" }, "Cannot assign to 'K': it is read-only|22" },
			{ "in a unit that declares nothing", { "namespace N { int K = 1; }", "void w() { N::K = 5; }", "namespace N { const int K = 2; }", k_try_w, "N::K" }, "Cannot assign to 'N::K': it is read-only|2" },
			{ "a namespace's array", { "namespace N { array<int> K = [1]; } void w() { N::K[0] = 5; }", "namespace N { const array<int> K = [2]; }", k_try_w, "to_string(N::K)" }, "Cannot assign to 'N::K[0]': it is read-only ('N::K' is const)|[2]" },
			{ "an extern of the namespace's", { "extern int N::K; void w() { N::K = 5; }", "namespace N { const int K = 2; }", k_try_w, "N::K" }, "Cannot assign to 'N::K': it is read-only|2" },
			{ "an extern in the namespace", { "namespace N { extern int K; void w() { K = 5; } } void w() { N::w(); }", "namespace N { const int K = 2; }", k_try_w, "N::K" }, "Cannot assign to 'K': it is read-only|2" },
			// a later unit's function writes through what the one before it took by value or read
			{ "a function that takes a T& now", { "int f(int x) { return x; } const var c = [1, 2]; void w() { f(c[0]); }", "w();", "int f(int& x) { x = 70; return x; }", k_try_w, "to_string(c)" }, "Cannot pass 'c[0]' of const 'c' to parameter 'x' of 'f': 'f' writes through it (line 1)|[1, 2]" },
			{ "a namespace's function that takes a T& now", { "namespace N { int f(int x) { return x; } } const var c = [1, 2]; void w() { N::f(c[0]); }", "w();", "namespace N { int f(int& x) { x = 70; return x; } }", k_try_w, "to_string(c)" }, "Cannot pass 'c[0]' of const 'c' to parameter 'x' of 'f': 'f' writes through it (line 1)|[1, 2]" },
			{ "a function a variable holds that writes now", { "int f(int& x) { return x; } const var c = [1, 2]; void w() { var g = f; g(c[0]); }", "w();", "int f(int& x) { x = 70; return x; }", k_try_w, "to_string(c)" }, "Cannot pass 'c[0]' of const 'c' to parameter 'x' of 'f': 'f' writes through it (line 1)|[1, 2]" },
			{ "a function of an earlier unit", { "namespace N { void f(int& x) { x = 70; } }", "const array<int> c = [1, 2]; void w() { N::f(c[0]); }" }, "error: 'N::f' writes through parameter 'x' (line 1); 'c' is const" },
			{ "a const a later unit declares", { "extern var K; void w() { var g = [](int& x) { x = 70; }; g(K[0]); }", "const var K = [2];", k_try_w, "to_string(K)" }, "Cannot pass 'K[0]' of const 'K' to parameter 'x' of lambda: the lambda writes through it (line 1)|[2]" },
			// and a later unit makes it plain again
			{ "a namespace's const, then plain", { "namespace N { const int K = 1; int r() { return K; } }", "namespace N { int K = 2; } void w() { N::K = 5; }", k_try_w, "N::K * 10 + N::r()" }, "wrote|55" },
			{ "plain, const, then plain", { "namespace N { int K = 1; } void w() { N::K = 5; }", "namespace N { const int K = 2; }", "namespace N { int K = 3; }", k_try_w, "N::K" }, "wrote|5" },
			// code that ran and was compiled before the change
			{ "a store through a method that wrote before", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } namespace N { var K = P(); }", "void w() { N::K.self().s = \"x\"; } w();", "namespace N { const var K = P(); }", k_try_w, "N::K.s" }, "Cannot assign to 'N::K.self(...).s': it is read-only ('N::K' is const)|a" },
			{ "a call through a method that wrote before", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } namespace N { var K = P(); }", "void w() { N::K.self().grow(); } w();", "namespace N { const var K = P(); }", k_try_w, "N::K.n" }, "Cannot call 'grow' on 'N::K.self(...)': 'N::K' is const and 'grow' writes its receiver (line 1)|0" },
			{ "a conditional's arm that wrote before", { "class P { string s = \"a\"; int n = 0; array<int> xs = [1]; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } } namespace N { var K = P(); var L = P(); } bool yes = true;", "void w() { (yes ? N::K : N::L).s = \"x\"; } w();", "namespace N { const var K = P(); }", k_try_w, "N::K.s" }, "Cannot assign to '(yes ? N::K : N::L).s': it is read-only ('N::K' is const)|a" },
			{ "a loop that wrote before", { "namespace N { int K = 1; void add(int n) { for (int i = 0; i < n; ++i) { K += 1; } } } void w() { N::add(3); } void hot() { for (int i = 0; i < 300; ++i) { w(); } }", "hot(); N::K",
			  "namespace N { const int K = 2; }", k_try_w, "N::K" }, "Cannot assign to 'K': it is read-only|2" },
		};
		for (const row& r : table) {
			test(r.name, [this, r]() {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				std::string said, tried;
				try {
					for (const char* unit : r.units) {
						said = e->execute(unit).to_string();
						if (unit == k_try_w) { tried = said + "|"; }
					}
					said = tried + said;
				} catch (const std::exception& failure) { said = failure.what(); }
				const std::string expected(r.said);
				const bool holds = expected.starts_with("error: ") ? said.find(expected) != std::string::npos : said == expected;
				check_true(holds, "wanted " + expected + "\ngot " + said);
			});
		}

		test("a_computed_includes_file_writes_no_const_of_the_blocks_around_it", []() {
			script_folder files("const_units_include");
			files.write("w.jai", "n = 5;\n");
			files.write("read.jai", "print(n);\n");
			files.write("own.jai", "int n = 2;\nn = 5;\nprint(n);\n");
			files.write("push.jai", "n.push(2);\n");
			files.write("field.jai", "n.v = 5;\n");
			files.write("lambda.jai", "auto g = [&n]() { n = 5; };\ng();\n");
			files.write("again.jai", "string q = \"w.jai\";\n{ include(q); }\n");
			const std::string declared = "class Pod { int v = 1; } string p = \"w.jai\"; ", refused = "error: cannot assign to const 'n'";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{ "{ const int n = 1; include(p); }", refused },
				{ "void f() { const int n = 1; include(p); } f();", refused },
				{ "void f(const int& n) { include(p); } f(4);", refused },
				{ "for (const n : [1, 2]) { include(p); }", refused },
				{ "{ const int m = 1; auto& n = m; include(p); }", refused },
				{ "{ const int n = 1; { { include(p); } } }", refused },
				{ "{ const int n = 1; var v = include(p); }", refused },
				{ "{ const int n = 1; auto l = [n]() { include(p); }; l(); }", refused },
				{ "p = \"lambda.jai\"; { const int n = 1; include(p); }", refused },
				{ "p = \"again.jai\"; { const int n = 1; include(p); }", refused },
				// the entry judged for one place is not another's
				{ "string s = \"\"; { int n = 1; include(p); s += to_string(n); } try { { const int n = 1; include(p); } } catch (e) { s += \" refused\"; } { int n = 1; include(p); s += to_string(n); } print(s);", "5 refused5" },
				{ "for (int i = 0; i < 4; ++i) { try { if (i % 2 == 0) { const int n = i; include(p); } else { int n = i; include(p); print(n); } } catch (e) { print(\"refused\"); } }", "refused\n5\nrefused\n5" },
				{ "{ const int n = 1; { int n = 2; include(p); print(n); } print(n); }", "5\n1" },
				{ "const int n = 1; { int n = 2; include(p); print(n); } print(n);", "5\n1" },
				{ "p = \"read.jai\"; { const int n = 1; include(p); }", "1" },
				{ "p = \"own.jai\"; { const int n = 1; { include(p); } print(n); }", "5\n1" },
				// a var's value is judged as it runs
				{ "p = \"push.jai\"; { const var n = [1]; try { include(p); } catch (e) { print(e); } print(n); }", "Cannot call 'push' on 'n': 'n' is const and 'push' changes it\n[1]" },
				{ "p = \"field.jai\"; { const var n = Pod(); try { include(p); } catch (e) { print(e); } print(n.v); }", "Cannot assign to 'n.v': it is read-only ('n' is const)\n1" },
				{ "p = \"field.jai\"; { const var n = new Pod(); include(p); print(n.v); }", "5" },
			}, [&](const auto& row) {
				const std::string got = files.run(declared + row.first);
				check_true(row.second == refused ? got.starts_with("ERROR static check failed:") && got.find(refused) != std::string::npos : got == row.second, got);
			});
		});

		test("a_const_of_an_imported_file_is_const_through_what_its_methods_hand_back", []() {
			script_folder files("const_units_parts");
			files.write("parts.jai", "class P { string s = \"a\"; int n = 0; P& self() { return this; } string& name() { return s; } void grow() { n += 1; } P copy() { return this; } }\nconst var K = P(); const P T = P();\n");
			check_each(std::vector<std::pair<std::string, std::string>>{
				{ "K.self().s = \"x\";", "Cannot assign to 'K.self(...).s': it is read-only ('K' is const)" },
				{ "K.self().grow();", "Cannot call 'grow' on 'K.self(...)': 'K' is const and 'grow' writes its receiver" },
				{ "T.self().s = \"x\";", "error: cannot assign to 'T.self(...).s': 'T' is const" },
				{ "T.name() = \"x\";", "error: cannot assign to 'T.name(...)': 'T' is const" },
				{ "K.copy().grow(); T.copy().grow();", "ran" },
			}, [&](const auto& row) {
				const std::string got = files.run("import \"parts.jai\"; try { " + row.first + " print(\"ran\"); } catch (e) { print(e); }");
				check_true(got.find(row.second) != std::string::npos, got);
			});
		});

		// a frame whose own write would turn: the declaration is refused and declares nothing, and the frame's write is to what the name was
		test("a_const_declared_while_a_frame_writes_the_name_is_refused", [this]() {
			const std::string undefined = "is declared extern but never defined (an 'inline' declaration creates it)";
			for (const auto& [before, between, write, after, said] : std::vector<std::array<std::string, 5>>{
			         { "namespace N { int K = 1; }", "int b() { return N::K; }", "N::K", "namespace N { const int K = 2; }", "7 7" },
			         { "int first = 0; extern int K;", "int K = 1; int b() { return K; }", "K", "const int K = 2;", "7 7" },
			         { "int first = 0; extern int K;", "", "K", "const int K = 2;", "'K' " + undefined },
			         { "int first = 0; extern int K;", "", "K", "inline const int K = 2;", "'K' " + undefined },
			         { "int first = 0; extern int N::K;", "", "N::K", "namespace N { const int K = 2; }", "'N::K' " + undefined } }) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				std::string refused;
				e->add_function("later", [&refused, &eng = *e, after]() {
					try { eng.execute(after); } catch (const std::exception& failure) { refused = failure.what(); }
				});
				e->execute(before + " void go() { later(); " + write + " = 7; }");
				if (!between.empty()) { e->execute(between); }
				const std::string where = after + (between.empty() ? "" : " after " + between);
				std::string got;
				try {
					e->execute("go();");
					got = std::to_string(e->execute(write).as_int()) + " " + std::to_string(e->execute("b()").as_int());
				} catch (const std::exception& failure) { got = failure.what(); }
				check_true(refused.find("Cannot change whether 'K' is const while 'go' runs") != std::string::npos, where + ": " + refused);
				check_true(got.starts_with(said), where + ": wanted " + said + "\ngot " + got);
				if (between.empty()) {   // the name is free: a plain declaration is the variable's first
					e->execute(write == "K" ? "int K = 3;" : "namespace N { int K = 3; }");
					check_eq(static_cast<script_int>(3), e->execute(write).as_int(), where);
				}
			}
		});
	}

private:
	static constexpr const char* k_try_w = "string said = \"wrote\"; try { w(); } catch (e) { said = to_string(e); } said";
};

} // namespace jai::foundry::tests

using const_units_tests = jai::foundry::tests::const_units_tests;
FOUNDRY_REGISTER(const_units_tests)
