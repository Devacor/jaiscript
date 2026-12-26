#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// The variable or function a bare name in a parallel region is: the one the serial loop finds there, or a refusal at the region's start
class parallel_region_names_tests : public suite {
public:
	parallel_region_names_tests() : suite("Parallel Region Names") {}

	void forge_tests() override {
		test("a_member_ahead_of_the_programs_variable", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; const int base = 4; int add(int a) { return a + bias + base; }\n";
			const std::string body = "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias; } return out; }";
			for (const std::string member : { "int bias = 1000;", "static int bias = 1000;", "static const int bias = 1000;", "private: int bias = 1000; public:", "var bias = 1000;" }) {
				same(program + "class J { " + member + " " + body + " } J j = J(); j.go()", "[1000, 1001, 1002, 1003]");
				same(program + "class Low { int pad = 1; " + (member[0] == 'p' ? "int bias = 1000;" : member) + " } class J : Low { " + body + " } J j = J(); j.go()", "[1000, 1001, 1002, 1003]");
			}
			same(program + "class J { " + body + " } class Sub : J { int bias = 1000; } J j = J(); Sub s = Sub(); `${j.go()} ${s.go()} ${j.go()}`",
			     "[3, 4, 5, 6] [1000, 1001, 1002, 1003] [3, 4, 5, 6]");
			same(program + "class J { static int bias = 1000; static " + body + " } J::go()", "[1000, 1001, 1002, 1003]");
			for (const char* list : { "[this]", "[=]", "[&]" }) {
				same(program + "class J { int bias = 1000; array<int> go() { return parallel_transform(rows, " + list + "(int r) { return r + bias; }); } } J j = J(); j.go()", "[1000, 1001, 1002, 1003]");
			}
			same(program + "class J { int bias = 1000; array<int> go() { auto g = [this]() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias; } return out; }; return g(); } } J j = J(); j.go()",
			     "[1000, 1001, 1002, 1003]");
			same(program + "class J { int bias = 1000; int go() { return parallel_reduce(rows, 0, [this](int t, int r) { return t + r + bias; }, [](int a, int b) { return a + b; }); } } J j = J(); j.go()", "4006");
		});

		test("a_member_array_the_region_writes", [this]() {
			same("array<int> rows = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0]; class J { array<int> out = [9, 9, 9, 9]; void go() { parallel_for (int r : rows) { out[r] = r; } } } J j = J(); j.go(); `${out} ${j.out}`",
			     "[0, 0, 0, 0] [0, 1, 2, 3]");
			same("array<int> rows = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0]; class J { static array<int> out = [9, 9, 9, 9]; void go() { parallel_for (int r : rows) { out[r] = r; } } } J j = J(); j.go(); `${out} ${J::out}`",
			     "[0, 0, 0, 0] [0, 1, 2, 3]");
			same("array<int> rows = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0]; namespace N { array<int> out = [9, 9, 9, 9]; void go() { parallel_for (int r : rows) { out[r] = r; } } } N::go(); `${out} ${N::out}`",
			     "[0, 0, 0, 0] [0, 1, 2, 3]");
		});

		// the body reads one variable of the name, a function it calls reads the program's
		test("a_called_function_reads_the_programs_variable", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 10; int deep(int a) { return a + bias; } int add(int a) { return deep(a); }\n";
			same(program + "array<int> go() { int bias = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias; } return out; } go()", "[11, 12, 13, 14]");
			same(program + "array<int> go(int bias) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias; } return out; } go(1)", "[11, 12, 13, 14]");
			same(program + "array<int> go() { int bias = 1; return parallel_transform(rows, [bias](int r) { return add(r) + bias; }); } go()", "[11, 12, 13, 14]");
			same(program + "array<int> go() { int bias = 1; return parallel_transform(rows, [=](int r) { return add(r) + bias; }); } go()", "[11, 12, 13, 14]");
			same(program + "int go() { int bias = 1; return parallel_reduce(rows, 0, [bias](int t, int r) { return t + add(r) + bias; }, [](int a, int b) { return a + b; }); } go()", "50");
			same(program + "class J { int bias = 1; array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias; } return out; } } J j = J(); j.go()", "[11, 12, 13, 14]");
			same(program + "namespace N { int bias = 1; array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias; } return out; } } N::go()", "[11, 12, 13, 14]");
			// a method the region calls reads the program's too, and so does the function it calls
			same(program + "class P { int v = 0; void put(int r) { v = add(r) + bias; } } array<int> go() { int bias = 1; array<P> ps = [P(), P(), P()]; parallel_for (auto& p, int r : ps, [0, 1, 2]) { p.put(r); p.v += bias + add(0); } return [ps[0].v, ps[1].v, ps[2].v]; } go()",
			     "[31, 32, 33]");
			// containers: each side its own array, map and string
			same("array<int> rows = [0, 1, 2, 3]; array<int> t = [5, 6, 7, 8]; map<string, int> m = {\"k\": 100}; string w = \"p\"; string at(int i) { return `${t[i] + m[\"k\"]}${w}`; }\n"
			     "array<string> go() { array<int> t = [1, 2, 3, 4]; map<string, int> m = {\"k\": 1000}; string w = \"q\"; array<string> out = [\"\", \"\", \"\", \"\"]; parallel_for (int r : rows) { out[r] = `${at(r)} ${t[r] + m[\"k\"]}${w}`; } return out; } go()",
			     "[\"105p 1001q\", \"106p 1002q\", \"107p 1003q\", \"108p 1004q\"]");
		});

		// an array the body writes by index beside another of the name a called function reads whole; the one array is refused
		test("a_written_array_beside_the_programs", [this]() {
			same("array<int> rows = [0, 1, 2, 3]; array<int> out = [7, 8]; int held() { return out[0] + out.size(); } array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = held() + r; } return out; } `${go()} ${out}`",
			     "[9, 10, 11, 12] [7, 8]");
			refused("array<int> rows = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0]; int held() { return out[0]; } parallel_for (int r : rows) { out[r] = held() + r; } out",
			        "parallel_for: array 'out' is written at 1:124 and read at 1:84 (a body touches only the slot it writes, out[r])");
		});

		// what the body and the code it calls both read is one value, whether another name sets the body apart or not: a generator's one stream an
		// element, an object read by its methods, and written by none
		test("shared_beside_a_name_of_the_bodys_own", [this]() {
			const auto rolls = [](const std::string& a_name) {
				return "random loot(5); array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; int bias = 3; int roll() { return loot.next_int(1, 1000000) + bias; } class P { int v = 0; void put() { v = bias; } }\n"
				       "string go() { int " + a_name + " = 2; array<P> ps = []; for (int r : rows) { ps.push(P()); } parallel_for (auto& p : ps) { p.put(); p.v += roll() + loot.next_int(1, 1000000) + " + a_name + "; } string s = \"\"; for (auto& p : ps) { s += `${p.v} `; } return s; }\n"
				       "go() + go() + `${loot.next_int(1, 1000000)}`";
			};
			const std::string expected = run(rolls("own"), -2, 1);
			check_true(expected.size() > 100, expected);
			for (const int workers : k_workers) {
				for (int way = -2; way < 3; ++way) { check_eq(expected, run(rolls("bias"), way, workers), name_of(way, workers)); }
			}
			const std::string box = "array<int> rows = [0, 1, 2, 3]; int bias = 10; class Box { int v = 1; int get() { return v; } int bump() { v += 1; return v; } } Box box = Box(); shared_ptr<Box> held = make_shared<Box>();\n";
			same(box + "int add(int a) { return a + bias + box.get() + held.get(); } array<int> go() { int bias = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias + box.get() + held.get(); } return out; } go()", "[15, 16, 17, 18]");
			refused(box + "int add(int a) { return a + bias + box.bump(); } array<int> go() { int bias = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias + box.get(); } return out; } go()", "parallel_for: method 'bump' of 'Box' writes its object, and captured 'box' is read-only (write a local copy, or the element) at 2:");
			refused(box + "int add(int a) { return a + bias + box.get(); } array<int> go() { int bias = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + bias + box.bump(); } return out; } go()", "parallel_for: method 'bump' of 'Box' writes its object, and captured 'box' is read-only (write a local copy, or the element) at 2:");
		});

		// the same statement, region after region: the variables hold new values each time, and an object of a subclass brings a member of the name
		test("region_after_region", [this]() {
			same(R"(
				array<int> rows = [0, 1, 2, 3]; int bias = 10; int add(int a) { return a + bias; }
				class J { int go() { int t = 0; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { int s = 0; for (int i = 0; i < 20; ++i) { s += add(r) + bias; } out[r] = s; } for (int x : out) { t += x; } return t; } }
				class Sub : J { int bias = 1000; }
				J j = J(); Sub s = Sub(); string all = "";
				for (int turn = 0; turn < 6; ++turn) { all += `${j.go()} ${s.go()} ${s.go()} `; bias += 1; s.bias += 100; }
				all)", twin);
			same(R"(
				array<int> rows = [0, 1, 2, 3]; int n = 10; int add(int a) { return a + n; }
				int go(int k) { int n = k; int t = 0; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) * n; } for (int x : out) { t += x; } return t; }
				string all = ""; for (int k = 0; k < 8; ++k) { all += `${go(k)} `; n += k; } all)", twin);
		});

		// a local of the body beside a program's variable of the name, a parameter the region does not read, a local of the name nobody else reads
		test("names_that_never_met", [this]() {
			same("array<int> rows = [0, 1, 2, 3]; int t = 10; int add(int a) { return a + t; } array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { int t = r; out[r] = add(t); } return out; } go()", "[10, 11, 12, 13]");
			same("array<int> rows = [0, 1, 2, 3]; int n = 10; int add(int a) { return a + n; } array<int> go(int n) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r); } return out; } go(5)", "[10, 11, 12, 13]");
			same("array<int> rows = [0, 1, 2, 3]; int bias = 10; array<int> go() { int bias = 1; return parallel_transform(rows, [bias](int a) { return a + bias; }); } go()", "[1, 2, 3, 4]");
			same("array<int> rows = [0, 1, 2, 3]; int bias = 10; array<int> go() { int bias = 1; auto g = [bias]() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias; } return out; }; return g(); } go()", "[1, 2, 3, 4]");
			same("array<int> rows = [0, 1, 2, 3]; int bias = 10; array<int> go(int n) { int bias = 7; { int more = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias + more + n; } return out; } } go(100)", "[108, 109, 110, 111]");
		});

		// a local named as a function the called code runs: the body reads its local, the called code calls its function
		test("a_local_named_as_a_called_function", [this]() {
			same(R"(
				array<int> rows = [0, 1, 2, 3]; int scale(int a) { return a * 100; } int add(int a) { return scale(a) + 1; }
				array<int> go(int scale) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + scale; } return out; }
				`${go(5)} ${go(6)} ${go(7)}`)", "[6, 106, 206, 306] [7, 107, 207, 307] [8, 108, 208, 308]");
			same(R"(
				array<int> rows = [0, 1, 2, 3]; int add(int a) { return a + int(to_string(a).size()); }
				array<int> go(int to_string) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = add(r) + to_string; } return out; }
				`${go(5)} ${go(6)}`)", "[6, 7, 8, 9] [7, 8, 9, 10]");
		});

		test("a_namespaces_variables", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; }\n";
			for (const std::string kind : { "int", "const int" }) {
				same(program + "namespace N { " + kind + " bias = 1000; array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias; } return out; } } N::go()", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; array<int> go() { return parallel_transform(rows, [](int r) { return r + bias; }); } } N::go()", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; int put(int r) { return r + bias; } array<int> go() { return parallel_transform(rows, put); } } N::go()", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; int put(int r) { return r + bias; } } parallel_transform(rows, N::put)", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; int step(int t, int r) { return t + r + bias; } int join(int a, int b) { return a + b; } } parallel_reduce(rows, 0, N::step, N::join)", "4006");
				same(program + "namespace M { " + kind + " bias = 1000; namespace N { array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = r + bias; } return out; } } } M::N::go()", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; class C { static array<int> go() { return parallel_transform(rows, [](int r) { return r + bias; }); } } } N::C::go()", "[1000, 1001, 1002, 1003]");
				same(program + "namespace N { " + kind + " bias = 1000; class C { int f = 1; void put(int r) { f = r + bias; } } } array<N::C> cs = [N::C(), N::C()]; parallel_for (auto& c : cs) { c.put(1); } `${cs[0].f} ${cs[1].f}`", "1001 1001");
			}
			same(program + "namespace N { int bias = 1000; array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r) + bias; } return out; } } N::go()", "[1003, 1004, 1005, 1006]");
		});

		// a lambda the program holds reads the variables it captured
		test("a_called_lambdas_own_captures", [this]() {
			same("array<int> rows = [0, 1, 2, 3]; int k = 5; var held = [k](int v) { return v + k; }; k = 7; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = held(r); } `${out} ${k}`", "[5, 6, 7, 8] 7");
			same("array<int> rows = [0, 1, 2, 3]; int k = 5; var held = [k](int v) { return v + k; }; k = 7; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = held(r) + k; } out", "[12, 13, 14, 15]");
			same("array<int> rows = [0, 1, 2, 3]; int k = 5; var held = [k](int v) { return v + k; }; array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = held(r); } return out; }\n"
			     "string s = `${go()}`; k = 8; held = [k](int v) { return v + k; }; s + `${go()}`", "[5, 6, 7, 8][8, 9, 10, 11]");
		});

		// what a worker may not call is refused at the region's start, never answered by the program's function of the name
		// a bare call of a method of the object the region stands in runs that object's method, as the serial loop does
		test("a_method_of_the_object_the_loop_stands_in", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; }\n";
			const std::string loop = "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; }";
			const std::string own = "int leaf(int a) { return a * 1000; }", far = "[0, 1000, 2000, 3000]";
			same(program + "class J { " + own + " " + loop + " } J j = J(); j.go()", far);
			same(program + "class Low { " + own + " } class J : Low { " + loop + " } J j = J(); j.go()", far);
			same("array<int> rows = [0, 1, 2, 3]; class J { " + own + " " + loop + " } auto j = make_shared<J>(); j.go()", far);
			same(program + "class J { " + own + " array<int> go() { return parallel_transform(rows, [this](int r) { return leaf(r); }); } } J j = J(); j.go()", far);
			same(program + "class J { " + own + " int go() { return parallel_reduce(rows, 0, [=](int t, int r) { return t + leaf(r); }, [](int a, int b) { return a + b; }); } } J j = J(); j.go()", "6000");
			// the function for an object of the loop's own class, the method of a class derived from it, whichever runs first
			const std::string classes = program + "class J { " + loop + " } class Sub : J { " + own + " } class Other : J { int leaf(int a) { return a * 10; } } J j; Sub s; Other o; ";
			same(classes + "`${j.go()} ${s.go()} ${o.go()} ${j.go()}`", "[3, 4, 5, 6] [0, 1000, 2000, 3000] [0, 10, 20, 30] [3, 4, 5, 6]");
			same(classes + "`${s.go()} ${j.go()} ${s.go()}`", "[0, 1000, 2000, 3000] [3, 4, 5, 6] [0, 1000, 2000, 3000]");
		});

		// the object itself: `this`, its fields and methods, handed on by const T&, whoever owns it
		test("the_object_the_loop_stands_in", [this]() {
			const std::string classes = R"JAI(class Leaf { float w = 1.0; Leaf() {} Leaf(const Yard& y, int i) { w = y.size * i; } float take(const Yard& y) { return y.size + w; } float any(var y) { return w; } }
float lit_by(const Yard& y, int i) { return y.look(i) * 2.0; }
class Yard { float size = 4.0; array<int> rows = [0, 1, 2, 3]; array<float> table = [1.0, 2.0, 3.0, 4.0]; map<string, float> named = {"a": 1.5}; string title = "y";
	array<Leaf> leaves = [Leaf(), Leaf(), Leaf(), Leaf()]; array<float> out = [0.0, 0.0, 0.0, 0.0]; Leaf one;
	float look(int i) { return table[i] * size; } float shape() { return 1.0; } float both(int i) { return look(i) + shape(); } int deep(int n) { return n == 0 ? rows.size() : deep(n - 1) + 1; }
	string text(int i) { return `${title}${i}`; } void grow() { size += 1.0; } void nest() { grow(); } float last() { return out[3]; }
	string go() { BODY return `${out} ${leaves[2].w} ${size} ${title}`; } }
class Wide : Yard { float extra = 7.0; float shape() override { return extra; } }
class Holder { Yard yard; Wide wide; }
)JAI";
			const std::string counted = "parallel_for (int i = 0; i < 4; ++i) { ", walked = "parallel_for (int i : rows) { ", leaves = "parallel_for (Leaf& l : leaves) { ";
			const auto with = [&](const std::string& body) { return std::string(classes).replace(classes.find("BODY"), 4, body); };
			for (const std::string& body : {
				counted + "out[i] = look(i) + this.look(i); }", walked + "out[i] = both(i); }", counted + "out[i] = this.size + size + this.table[i] + this.named[\"a\"]; }",
				counted + "out[i] = one.take(this) + i; }", counted + "out[i] = lit_by(this, i); }", counted + "leaves[i] = Leaf(this, i); }", leaves + "l.w = l.take(this) + shape(); }",
				counted + "float size = 1.0; out[i] = size + this.size; }", counted + "out[i] = this == null ? 1.0 : text(i).size(); }", counted + "out[i] = deep(3); }",
				counted + "float s = 0.0; for (float t : this.table) { s += t; } out[i] = s; }",
			}) {
				same(with(body) + "Yard y; Wide w; auto p = make_shared<Wide>(); array<Yard> ys = [Yard()]; Holder h; `${y.go()} ${w.go()} ${p.go()} ${ys[0].go()} ${h.yard.go()} ${h.wide.go()}`", "");
			}
			const std::string stays = "parallel_for: method '", captured = "' of 'Yard' writes its object, and captured 'this' is read-only (write a local copy, or the element)";
			for (const std::string made : { "Yard y; ", "auto y = make_shared<Yard>(); " }) {
				refused(with(counted + "grow(); }") + made + "y.go()", stays + "grow" + captured);
				refused(with(counted + "this.nest(); }") + made + "y.go()", stays + "nest" + captured);
				refused(with(counted + "this.size = 3.0; }") + made + "y.go()", "parallel_for: body writes enclosing state 'size'");
				refused(with(counted + "out[i] = last(); }") + made + "y.go()", "Read of an array the parallel loop writes (a body reads only its own element of it)");
			}
			// a handle handed on as a handle could write the object it owns
			for (const std::string body : { "out[i] = one.any(this); }", "auto h = this; h.size = 9.0; }" }) {
				refused(with(counted + body) + "auto y = make_shared<Yard>(); y.go()", "parallel_for: captured handle 'this' is read through its members and methods only (a worker reads its own view of the object)");
			}
		});

		// a body that names its object is copied without the loop it leaves
		test("a_turn_skipped_in_a_method", [this]() {
			const auto with = [](const std::string& a_body) {
				return "class J { float gain = 2.0; float m(float x) { return x * gain; } void put(array<float>& out) { parallel_for (int i = 0; i < 5; ++i) { " + a_body +
				       " } } } J j = J(); array<float> out = [9.0, 9.0, 9.0, 9.0, 9.0]; j.put(out); `${out}`";
			};
			same(with("if (i == 2) { continue; } out[i] = m(i);"), "[0.0, 2.0, 9.0, 6.0, 8.0]");
			same(with("switch (i) { case 1: continue; case 3: out[i] = m(10.0); break; default: out[i] = this.m(i); } out[i] += 0.5;"), "[0.5, 9.0, 4.5, 20.5, 8.5]");
			same(with("for (int k = 0; k < 4; ++k) { if (k == 1) { continue; } if (k == 3) { break; } out[i] += m(k); } if (i > 2) { continue; } out[i] = 0.0;"), "[0.0, 0.0, 0.0, 13.0, 13.0]");
			same(with("if (i == 4) { return; } out[i] = m(i);"), "[0.0, 2.0, 4.0, 6.0, 9.0]");
			same(with("for (int k = 0; k < 4; ++k) { if (i == 4 && k == 2) { return; } out[i] = m(k); }"), "[6.0, 6.0, 6.0, 6.0, 2.0]");
		});

		// each line once as a region's body and once as the plain loop's, in the code of a class: by an object, by a derived class's and by the first again
		test("the_bodies_of_a_class", [this]() {
			const std::vector<std::string> bodies = {
				"out[i] = m(i);", "out[i] = this.m(i);", "out[i] = v(i) + this.v(i);", "out[i] = deep(i);", "out[i] = total() + this.total();", "out[i] = hp + this.hp + gain * n + this.n;",
				"out[i] = st(i) + Base::st(i) + stf(i) + Base::stf(i);", "out[i] = made + sfac + Base::made + Base::sfac;", "out[i] = twice(i) + ::count + scale + own(i);", "out[i] = fixed + Base::fixed;",
				"float hp = 7.0; out[i] = hp + this.hp + m(hp);", "out[i] = hp; float hp = 5.0; out[i] += hp + this.hp;", "out[i] = touch(this) + m(i);",
				"Base me = this; me.hp += i; me.gain = 3.0; out[i] = me.hp + me.m(1.0) + hp + m(1.0);", "Base b = Base(); b.gain = i; out[i] = b.m(2.0) + m(2.0);", "out[i] = (i > 1 ? this : this).m(i);",
				"out[i] = xs[i] + this.xs[i] + xs.size() + this[i];", "Base o = Base(); o.hp = i; out[i] = this < o ? 1.0 : 2.0;", "out[i] = at.x + this.at.y + at.z * i; vec3 q = at * 2.0; out[i] += q.x;",
				"out[i] = name.size() + this.name.size() + (name == \"base\" ? 1.0 : 0.0);", "out[i] = part.w + this.part.w + part.weigh(i) + part.in.z + part.in.zed();",
				"float s = 0.0; for (int k = 0; k < 5; ++k) { s += m(k) + v(s) * 0.5 + st(k) + twice(k); } out[i] = s;", "float s = 0.0; for (float x : xs) { s += m(x); } out[i] = s;",
				"switch (i % 3) { case 0: out[i] = m(1.0); break; case 1: out[i] = hp; break; default: out[i] = this.v(2.0); }", "try { out[i] = div(i - 1); } catch (e) { out[i] = -1.0; }",
				"out[i] = `${m(i)} ${hp}`.size();", "var me = m(i); auto h = hp; out[i] = me + h;", "out[i] = i; if (hp > 0.0 && m(1.0) > 0.0) { out[i] += this.gain; }",
			};
			std::string methods, calls;
			for (size_t i = 0; i < bodies.size(); ++i) {
				const std::string name = "f" + std::to_string(i);
				methods += "string " + name + "() { array<float> out = array<float>(5, 0.0); parallel_for (int i = 0; i < 5; ++i) { " + bodies[i] + " } return `${out}`; }\n";
				calls += "s += `" + name + " ${b." + name + "()} ${c." + name + "()} ${b." + name + "()}\\n`; ";
			}
			same("using math::vec3; int count = 3; float scale = 2.0; float twice(float x) { return x * 2.0; } float own(float x) { return x + 1000.0; } float touch(const Base& b) { return b.hp + 1.0; }\n"
			     "class Inner { float z = 0.25; float zed() { return z; } } class Part { float w = 5.0; Inner in = Inner(); float weigh(float x) { return w * x; } }\n"
			     "class Base {\n"
			     "float hp = 1.0; float gain = 2.0; int n = 3; string name = \"base\"; vec3 at = vec3(1.0, 2.0, 3.0); array<float> xs = [1.0, 2.0, 3.0, 4.0, 5.0]; Part part = Part(); static int made = 7; static float sfac = 0.5;\n"
			     "const float fixed = 9.0; float m(float x) { return x * gain; } float v(float x) { return x + 1.0; } float deep(float x) { return m(x) + v(x) + sfac; } float div(int d) { return 10 / d; }\n"
			     "static float st(float x) { return x * 3.0; } static float stf(float x) { return x * sfac + made; } float total() { float s = 0.0; for (float x : xs) { s += x; } return s; }\n"
			     "float operator[](int i) { return xs[i] + gain; } bool operator<(const Base& o) { return hp < o.hp; }\n" + methods + "}\n"
			     "class Child : Base { float extra = 10.0; float v(float x) override { return x + extra; } }\n"
			     "Base b = Base(); Child c = Child(); string s = \"\"; for (int turn = 0; turn < 2; ++turn) { b.hp = turn + 1.0; c.extra += turn; Base::sfac += turn; count += turn; " + calls + "} s", twin);
		});

		// a captured value stands in the loop's frame: any count of them, of a type that changes from region to region, by reference and as the operand of anything
		test("captured_values_in_the_loops_frame", [this]() {
			for (const int count : { 3, 60, 250, 251, 300 }) {
				std::string declared, sum;
				for (int i = 0; i < count; ++i) {
					const std::string name = "k" + std::to_string(i);
					declared += "int " + name + " = " + std::to_string(i + 1) + "; ";
					sum += "s += " + name + "; ";
				}
				same("array<int> go() { " + declared + "array<int> out = [0, 0, 0]; parallel_for (int i = 0; i < 3; ++i) { int s = i; " + sum + "out[i] = s; } return out; } go()", twin);
			}
			same("string go(var v) { array<string> out = [\"\", \"\"]; parallel_for (int i = 0; i < 2; ++i) { var w = v; out[i] = `${v} ${w}`; } return `${out}`; }\n"
			     "go(1) + go(2.5) + go(\"text\") + go(null) + go([1, 2]) + go(true) + go(math::vec3(1.0, 2.0, 3.0)) + go(7)", twin);
			same("using math::vec3; float less(const float& a) { return a - 1.0; } float grown(float a) { a += 1.0; return a; } vec3 moved(vec3 a) { a.x = 9.0; return a; }\n"
			     "array<float> go(float n, vec3 v, array<float> xs) { array<float> out = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < 3; ++i) { const float& r = i > 1 ? n : v.y; const vec3& w = v; vec3 z = v; z.x = i;\n"
			     "const float& e = xs[1]; const auto& all = xs; float c = n; c *= 3.0; out[i] = r + w.z + z.x + v.x + e + all[2] + c + n + less(n) + grown(n) + n + moved(v).x + v.x; } return out; } `${go(1.5, vec3(1.0, 2.0, 3.0), [4.0, 5.0, 6.0])}`", twin);
			for (const auto& [body, text] : std::vector<std::pair<std::string, std::string>>{
				{ "n = i;", "parallel_for: body writes enclosing state 'n'" }, { "n += 1.0;", "parallel_for: body writes enclosing state 'n'" }, { "out[i] = m(i); hp = 2.0;", "parallel_for: body writes enclosing state 'hp'" },
			}) { refused("class J { float hp = 1.0; float m(float x) { return x * hp; } void go(float n) { array<float> out = [0.0, 0.0]; parallel_for (int i = 0; i < 2; ++i) { " + body + " } } } J j = J(); j.go(1.0); 0", text); }
		});

		// this.f where a bare f would name the same field: one rule for both, a write by the loop's index included
		test("a_field_named_through_this", [this]() {
			const auto grid = [](const std::string& body) {
				return "class Grid { array<float> lit = [1.0, 2.0, 3.0, 4.0]; array<float> out = [0.0, 0.0, 0.0, 0.0]; float size = 4.0; math::vec2 at = math::vec2(1.0, 2.0); map<string, float> named = {\"a\": 0.5}; "
				       "private: array<float> kept = [0.0, 0.0, 0.0, 0.0]; float gain(float k) { return k * size; } public: string go(float k, float size) { " + body + " return `${lit} ${out} ${kept} ${this.size}`; } }\n"
				       "class Wide : Grid { float extra = 1.0; } Grid g; Wide w; auto h = make_shared<Grid>(); `${g.go(2.0, 0.5)} ${w.go(2.0, 0.5)} ${h.go(2.0, 0.5)}`";
			};
			const std::string counted = "parallel_for (int i = 0; i < 4; ++i) { ";
			for (const std::string& body : {
				counted + "this.lit[i] = k * i; }", counted + "this.lit[i] = k * i; this.out[i] = this.lit[i] + this.size; }", counted + "this.kept[i] = k + this.gain(i) + this.size; }", counted + "this.lit[i] += this.size + size; }",
				counted + "float lit = 1.0; this.out[i] = lit + this.lit[i] * 10.0; }", counted + "out[i] = this.lit[3 - i] + this.at.y + this.kept[i] + this.named[\"a\"] + this.lit.size(); }",
				counted + "float s = 0.0; for (float v : this.lit) { s += v; } this.out[i] = s; }", std::string("parallel_for (float& lit : this.lit) { lit = lit + this.size; }"),
				counted + "for (int n = 0; n < 2; ++n) { float at = 0.5; this.out[i] += at + this.at.x; } }",
			}) { same(grid(body), ""); }
			// a field only a derived class has is no name of the statement's: the next object may lack it, where the program has a variable of the name
			const std::string late = "[[warn_mode]]; array<float> rows = [0.0, 0.0]; float extra = 100.0; class Low { string go() { array<float> out = [0.0, 0.0]; parallel_for (int i = 0; i < 2; ++i) { out[i] = this.extra + i; } return `${out}`; } } class High : Low { float extra = 5.0; }\n"
			                         "string tried(var v) { try { return v.go(); } catch (e) { return \"none\"; } } ";
			same(late + "`${tried(High())} ${tried(Low())} ${tried(High())}`", "[5.0, 6.0] none [5.0, 6.0]");
			refused(grid(counted + "this.size = 3.0; }"), "parallel_for: body writes enclosing state 'size'");
			refused(grid(counted + "this.size = size; }"), "parallel_for: member store reaches captured state 'this' (captured reads are read-only)");   // the body names the parameter too
			refused(grid(counted + "this.at = math::vec2(i, i); }"), "parallel_for: body writes enclosing state 'at'");
			refused(grid(counted + "this.lit[i] = this.lit[0]; }"), "parallel_for: array 'lit' is written at");
			refused(grid(counted + "this.lit[i] = lit[3 - i]; }"), "parallel_for: array 'lit' is written at");
			refused(grid(counted + "this.lit[0] = k; }"), "lit");
		});

		// a private member is for the class's own code, in a region as in a loop, whoever holds the object and whatever its class is known to be
		test("the_private_members_of_a_class", [this]() {
			const std::string classes = R"JAI([[warn_mode]];
class Unit {
	float x = 1.0;
	private: float hp = 10.0; static float RATE = 0.5; array<float> xs = [1.0, 2.0];
	float left(float by) { return hp - by; }
	void drain(float by) { hp = left(by); }
	bool operator<(const Unit& o) { return hp < o.hp; }
	float _get_half() { return hp * 0.5; }
	void _set_half(float v) { hp = v * 2.0; }
	public:
	void hit(float by) { drain(by * RATE); x = left(0.0); this.hp += 1.0; }
	float life() { return hp; }
	float other(Unit& o) { return o.hp + o.left(1.0) + o.xs[1]; }
	float any(var o) { return o.hp + o.left(1.0); }
	bool under(const Unit& o) { return this < o; }
	float half_of() { return this._get_half(); }
	static float of(Unit& u) { return u.left(2.0) + RATE; }
	static var reader() { return [](const Unit& u) { return u.hp + u.left(1.0); }; }
	float ordered(float k) { array<Unit> all = [Unit(), Unit(), Unit()]; all[0].hp = k; all[2].hp = 1.0; all.sort(); return all[0].hp + all[2].hp * 10.0; }
	string inside(array<Unit>& us) { array<float> o = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < us.size(); ++i) { o[i] = us[i].left(1.0) + left(i) + us[i].hp + us[i].xs[0] + RATE; } return `${o}`; }
	string stores(array<Unit>& us) { parallel_for (Unit& u : us) { u.hp = u.hp * 2.0; u.hp += hp; ++u.hp; u.xs[1] = u.hp; u.xs.push(3.0); } return `${us[2].hp} ${us[2].xs}`; }
	string sorts(array<Unit>& us) { array<float> o = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < us.size(); ++i) { array<Unit> two = [us[i], Unit()]; two[1].hp = 3.0; two.sort(); o[i] = two[0].hp; } return `${o}`; }
	string calls(array<Unit>& us) { array<float> o = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < us.size(); ++i) { o[i] = us[i].hp + outside(us[i]); } return `${o}`; }
	static string by_static(array<Unit>& us) { array<float> o = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < us.size(); ++i) { o[i] = us[i].hp + us[i].left(1.0) + RATE; } return `${o}`; }
	string transforms(array<Unit>& us) { return `${parallel_transform(us, [](Unit u) { return u.hp + u.left(1.0); })}`; }
}
class Tank : Unit { void ram() { drain(1.0); hit(2.0); this.hp = this.hp + 0.25; } string derived(array<Unit>& us) { array<float> o = [0.0, 0.0, 0.0]; parallel_for (int i = 0; i < 3; ++i) { o[i] = us[i].hp + this.hp + left(1.0); } return `${o}`; } }
class Pub { float x = 1.0; float hp = 50.0; float half = 25.0; float left(float by) { return 100.0 + by; } }
float outside(var o) { return o.hp; }
Unit one; auto h = make_shared<Unit>(); auto reads = Unit::reader(); Tank tank;
array<Unit> us = []; array<Tank> ts = []; array<shared_ptr<Unit>> hs = []; array<var> mixed = []; array<float> out = [];
void begin() { us = [Unit(), Unit(), Tank()]; ts = [Tank(), Tank()]; hs = [make_shared<Unit>(), make_shared<Tank>()]; mixed = [Pub(), Unit(), Pub()]; out = [0.0, 0.0, 0.0]; }
string lives() { string s = ""; for (Unit& u : us) { s += `${u.life()} ${u.x} `; } for (Tank& t : ts) { s += `${t.life()} `; } for (auto& p : hs) { s += `${p.life()} `; } return s + `${out}\n`; }
)JAI";
			const auto each = [&](const std::vector<std::string>& bodies) {   // what each leaves, or raises
				std::string result = classes + "string all = \"\";\n";
				for (size_t k = 0; k < bodies.size(); ++k) {
					result += "string run" + std::to_string(k) + "() { " + bodies[k] + " return lives(); }\nbegin(); try { all += run" + std::to_string(k) + "(); } catch (e) { all += to_string(e) + \"\\n\"; }\n";
				}
				return result + "all";
			};
			const std::string index = "parallel_for (int i = 0; i < 3; ++i) { ", units = "parallel_for (Unit& u : us) { ", held = index + "var m = mixed[i]; ";
			same(each({ units + "u.hit(4.0); }", index + "Unit v = us[i]; v.hit(4.0); out[i] = v.life() + us[i].life(); }", units + "u.x = Unit::of(u); }", units + "Unit v; v.hit(1.0); u.x = u.other(v) + u.any(v); }",
			            units + "Unit v; v.hit(3.0); u.x = u.under(v) ? 1.0 : 2.0; }", units + "u.x = u.half_of(); }", units + "u.x = u.ordered(4.0); }", "parallel_for (Tank& t : ts) { t.ram(); }", "parallel_for (auto& p : hs) { p.hit(4.0); }",
			            index + "out[i] = one.life() + h.life() + i; }", index + "out[i] = reads(us[i]); }", "return one.inside(us);", "return one.stores(us) + lives();", "return one.sorts(us);", "return Unit::by_static(us);", "return one.transforms(us);",
			            "return tank.derived(us);", index + "out[i] = i == 7 ? us[i].left(1.0) : 1.0; }" }), "");
			// code outside the class: beside a call that may reach the member, on an object of no declared class, a captured one, through a handle
			const std::string denied = "Cannot access private member '";
			const std::string answers = each({ index + "var m = mixed[i]; Unit u; u.hit(1.0); out[i] = m.left(1.0) + u.life(); }", held + "out[i] = m.left(1.0); }", held + "out[i] = m.hp; }", held + "m.hp = 2.0; out[i] = m.x; }", held + "m.hp += 2.0; out[i] = m.x; }",
			                                   held + "++m.hp; out[i] = m.x; }", held + "out[i] = m.half; }", units + "u.x = u.half_of(); var m = u; u.x = m.half; }", units + "u.x = u.half_of(); u.half = 3.0; }", index + "var m = mixed[1]; var n = mixed[1]; out[i] = m < n ? 1.0 : 2.0; }",
			                                   index + "out[i] = us[i].left(1.0); }", index + "out[i] = us[i].hp; }", index + "out[i] = us[i].half; }", index + "Unit v = us[i]; v.hp = 1.0; out[i] = 1.0; }", units + "u.xs[0] = 5.0; }", "parallel_for (auto& p : hs) { p.x = p.left(1.0); }",
			                                   index + "out[i] = one.hp; }", index + "out[i] = h.hp; }", index + "out[i] = one.half; }", index + "out[i] = one.left(2.0); }", index + "out[i] = one.life() + one.left(2.0); }", "return one.calls(us);",
			                                   index + "try { out[i] = mixed[i].hp; } catch (e) { out[i] = -1.0; } } out[1] == -1.0 ? out[0] : us[7].x;" });
			same(answers, "");
			const std::string serial_answer = run(serial(answers), -2, 1);
			size_t refusals = 0;
			for (size_t at = serial_answer.find(denied); at != std::string::npos; at = serial_answer.find(denied, at + 1)) { ++refusals; }
			check_eq(size_t{ 22 }, refusals, serial_answer);
		});

		test("a_captured_handle_for_a_const_reference", [this]() {
			const std::string classes = "class Yard { float size = 4.0; } class Leaf { float w = 1.0; Leaf() {} Leaf(const Yard& y) { w = y.size; } float take(const Yard& y) { return y.size + w; } } float width(const Yard& y) { return y.size; }\n"
			                            "auto y = make_shared<Yard>(); Leaf one; array<float> out = [0.0, 0.0]; ";
			for (const std::string value : { "one.take(y)", "width(y)", "Leaf(y).w" }) { same(classes + "parallel_for (int i = 0; i < 2; ++i) { out[i] = " + value + " + i; } out", ""); }
			refused(classes + "class Vine { float take(shared_ptr<Yard> y) { return y.size; } } auto v = one; parallel_for (int i = 0; i < 2; ++i) { var u = i == 0 ? Leaf() : Leaf(); out[i] = u.take(y); } out",
			        "parallel_for: captured handle 'y' is read through its members and methods only");
		});

		test("a_nearer_function_is_refused", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; }\n";
			const std::string loop = "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; }";
			const std::string unknown = "call target 'leaf' is not a function known at admission time at ";
			const std::string own = "int leaf(int a) { return a * 1000; }", of_class = "static " + own, far = "[0, 1000, 2000, 3000]";
			const std::string in_transform = " array<int> go() { return parallel_transform(rows, [this](int r) { return leaf(r); }); } } J j = J(); j.go()";
			const std::string in_reduce = " int go() { return parallel_reduce(rows, 0, [=](int t, int r) { return t + leaf(r); }, [](int a, int b) { return a + b; }); } } J j = J(); j.go()";
			// a static method of the class the loop is written in reads no object: a function of the class
			same(program + "class J { " + of_class + " " + loop + " } J j = J(); j.go()", far);
			same(program + "class J { " + of_class + " static " + loop + " } J::go()", far);
			same(program + "class J { private: " + of_class + " public: " + loop + " } J j = J(); j.go()", far);
			same(program + "class Low { " + of_class + " } class J : Low { " + loop + " } J j = J(); j.go()", far);
			same("array<int> rows = [0, 1, 2, 3]; class J { " + of_class + " " + loop + " } J j = J(); j.go()", far);
			same(program + "class J { " + of_class + in_transform, far);
			same(program + "class J { " + of_class + in_reduce, "6000");
			// a class that derives from it declares the name static: the receiver's member, which the code of the loop does not name
			refused(program + "class J { " + loop + " } class Sub : J { " + of_class + " } J j = J(); j.go(); Sub s = Sub(); s.go()", "parallel_for: static method 'leaf' of a derived class cannot be called by its bare name in a parallel body (name its class) at ");
			// a lambda the program holds and the body calls
			const std::string holder = program + "array<int> out = [0, 0, 0, 0]; var held = [](int v) { return v; }; class J { " + own + " void arm() { held = [this](int v) { return ";
			refused(holder + "leaf(v); }; } } J j; j.arm(); parallel_for (int r : rows) { out[r] = held(r); } out", "parallel_for: method 'leaf' of the enclosing class cannot be called by a lambda the body calls (call it in the body itself) at ");
			refused(holder + "this.leaf(v); }; } } J j; j.arm(); parallel_for (int r : rows) { out[r] = held(r); } out", "parallel_for: 'this' is not allowed in a lambda a parallel body calls at ");
			refused(program + "class J { function<int(int)> leaf = [](int a) { return a * 1000; }; " + loop + " } J j = J(); j.go()", "parallel_for: " + unknown);
			refused(program + "array<int> go() { auto leaf = [](int a) { return a * 1000; }; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; } go()", "parallel_for: " + unknown);
			refused(program + "array<int> go(function<int(int)> leaf) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; } go([](int a) { return a * 1000; })", "parallel_for: " + unknown);
			refused(program + "array<int> go() { auto leaf = [](int a) { return a * 1000; }; return parallel_transform(rows, [leaf](int r) { return leaf(r); }); } go()", "parallel_transform: " + unknown);
			same(program + "class J { int leaf(int a) { return a * 1000; } array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = ::leaf(r); } return out; } } J j = J(); j.go()", "[3, 4, 5, 6]");
		});

		// a class's static method is a function closed over its class: by its class's name anywhere, by its bare name in the class's code
		test("a_static_method_is_a_function_of_its_class", [this]() {
			const std::string program = R"JAI(int bias = 3; float twice(float x) { return x * 100.0; }
class Color { float r = 0.0; float g = 0.0; static float gain = 2.0; static const float STEP = 0.25;
	static float twice(float x) { return x * gain; }
	static float quarter(float x) { return twice(twice(x)) / 16.0 + STEP + bias; }
	static float mix(float a, float b) { return a + b; } static int mix(int a, int b, int c) { return a * 100 + b + c; }
	static float fade(float x, float by = gain) { return x * by; }
	static int fib(int n) { return n < 2 ? 1 : fib(n - 1) + fib(n - 2); }
	static void tint(Color& c, float v) { c.r = v; c.brighten(); }
	static float lum(const Color& c) { return c.r + c.g; }
	static Color made(float v) { Color c; c.r = v; return c; }
	static Color& same(Color& c) { return c; }
	void brighten() { r += twice(1.0); g = quarter(r); }
	float glow() { float t = 0.0; for (int i = 0; i < 3; i++) { t += Color::twice(r); } return t; }
}
class Shade : Color { static float deep(float x) { return twice(x) + 1.0; } }
namespace Art { float level = 3.0; float thin(float x) { return x * 50.0; } class Pen { static float wide(float x) { return x * level + thin(x) + Pen::thin(1.0); } static float thin(float x) { return x * 0.1; } } }
class Box<T> { static T plus(T a, T b) { return a + b; } }
class Outer { class In { static float up(float x) { return x + 1.0; } } static float lift(float x) { return In::up(x) + 1.0; } }
class Pal { Color sun; float lit() { return Color::lum(sun) + dim(sun); } static float dim(const Color& c) { return c.g * 0.5; } }
Pal pal; pal.sun.r = 5.0; pal.sun.g = 1.0;
class Cell { Color c; float x = 0.0; } array<Cell> cells; cells.resize(12); for (int i = 0; i < 12; i++) { cells[i].x = i * 0.5; }
)JAI";
			for (const char* body : {
				"x = Color::twice(x) + twice(x);",
				"x = Color::quarter(x); c.r = Color::mix(x, 1.0) + Color::mix(2, 3, 4);",
				"x = Color::fade(x) + Color::fade(x, 0.5) + Color::fib(6);",
				"Color::tint(c, x); c.brighten(); x = c.glow();",
				"c = Color::made(x); x = Color::lum(c) + Color::made(x).r + Color::lum(Color::made(2.0));",
				"Color::same(c).r = x; Color::same(c).brighten(); Color& k = Color::same(c); k.g += 1.0;",
				"x = Shade::twice(x) + Shade::deep(x); Shade s; Shade::tint(s, x); c.r = s.r;",
				"x = Art::Pen::wide(x) + Box<float>::plus(x, 1.0) + Outer::In::up(x) + Outer::lift(x);",
				"x = pal.lit() + Color::lum(pal.sun);",
				"Color mine = Color::made(x); Color::tint(mine, 2.0); array<Color> own = [mine, c]; Color::tint(own[1], 4.0); x = own[0].r + own[1].g + c.r;",
			}) {
				const std::string source = program + "parallel_for (Cell& e : cells) { Color& c = e.c; float& x = e.x; " + body + " } to_json(cells)";
				check_true(run(serial(source), -2, 1).rfind("[{", 0) == 0, std::string("the serial loop runs: ") + body);
				same(source, "");
			}
			same(program + "parallel_for (Cell e : cells) { Color::tint(e.c, 9.0); Color::same(e.c).r = 8.0; } to_json(cells)", "");
			same(program + "float seen(Cell e) { Color::tint(e.c, e.x); return e.c.r + Color::twice(e.x); } `${parallel_transform(cells, seen)} ${to_json(cells)}`", "");
		});
		// called often enough to be copied into its caller, from a free function's region, a method's and a static's; the statics change between two regions
		test("the_names_a_static_method_reads", [this]() {
			const std::string program = R"JAI(float outside = 3.0; float halved(float x) { return x * 0.5 + outside; }
class Low { static float rate = 1.5; static float shared(float x) { return x + rate; } }
namespace geo { float unit = 0.125; class G { static float k = 0.5; static float at(float x) { return x * k + unit; } static float twice(float x) { float s = x; for (int j = 0; j < 2; ++j) { s += at(x) + unit; } return s; } } }
class S : Low { static float gain = 2.0; static array<float> table = [0.5, 1.5, 2.5, 3.5]; float own = 1.0; array<float> out = array<float>(9, 0.0);
	static float leaf(float x) { return x * 0.5; }
	static float scaled(float x) { return x * gain + outside; }
	static float summed(float x) { float s = x; for (int j = 0; j < 3; ++j) { s += outside + gain; } return s; }
	static float look(int i) { return table[i & 3]; }
	static float looks(int i) { float s = 0.0; for (int j = 0; j < 3; ++j) { s += table[(i + j) & 3]; } return s; }
	static float chain(float x) { return leaf(x) + scaled(x) + S::leaf(x) + halved(x); }
	static float deep(float x, int d) { if (d <= 0) { return x * gain; } return deep(x * 0.5, d - 1) + outside; }
	static float by(float x, float y = gain) { return x * y; }
	static float up(float x) { return shared(x) + rate + Low::rate; }
	static float made(float x) { S s; s.own = x; return s.own + s.inside(x); }
	static float moved(float& x) { x += 0.5; return x; }
	static float over(float x) { return x * 0.5; } static float over(int x) { return float(x) * gain; }
	float inside(float x) { return leaf(x) + own + scaled(x); }
	static float open(float x) { return hidden(x) + limit; }
	string loop() { parallel_for (int i = 0; i < 9; ++i) { float s = 0.0; float t = 0.0; for (int k = 0; k < 20; ++k) { float x = float(k + i); s += OWN; } out[i] = s + t; } return `${out}`; }
	static string still() { array<float> out = array<float>(9, 0.0); parallel_for (int i = 0; i < 9; ++i) { float s = 0.0; float t = 0.0; for (int k = 0; k < 20; ++k) { float x = float(k + i); s += OWN; } out[i] = s + t; } return `${out}`; }
private:
	static float limit = 7.0; static float hidden(float x) { return x - 0.5; }
}
S one; array<float> all = array<float>(9, 0.0);
string free() { parallel_for (int i = 0; i < 9; ++i) { float s = 0.0; float t = 0.0; for (int k = 0; k < 20; ++k) { float x = float(k + i); s += FAR; } all[i] = s + t; } return `${all}`; }
string text = ""; for (int turn = 0; turn < 3; ++turn) { text += one.loop() + S::still() + free(); S::gain += 1.25; outside -= 0.5; Low::rate *= 2.0; S::table[1] += 1.0; geo::unit += 1.0; geo::G::k += 0.25; } text)JAI";
			const auto filled = [&](const std::string& own, const std::string& far) {
				std::string source = program;
				for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{ { "OWN", own }, { "FAR", far } }) {
					for (size_t at = source.find(from); at != std::string::npos; at = source.find(from, at + to.size())) { source.replace(at, from.size(), to); }
				}
				return source;
			};
			for (const auto& [own, far] : std::vector<std::pair<std::string, std::string>>{
				{ "leaf(x)", "S::leaf(x)" }, { "scaled(x)", "S::scaled(x)" }, { "summed(x)", "S::summed(x)" }, { "look(k) + looks(k + i)", "S::look(k) + S::looks(k + i)" },
				{ "chain(x)", "S::chain(x)" }, { "deep(x, 3)", "S::deep(x, 3)" }, { "by(x) + by(x, 0.25)", "S::by(x) + S::by(x, 0.25)" }, { "up(x) + shared(x)", "S::up(x) + S::shared(x)" },
				{ "made(x)", "S::made(x) + one.inside(x)" }, { "moved(t)", "S::moved(t)" }, { "over(x) + over(k)", "S::over(x) + S::over(k)" }, { "open(x) + hidden(x)", "S::open(x)" },
				{ "geo::G::at(x)", "geo::G::at(x) + geo::G::twice(x)" }, { "gain * x + S::gain", "S::gain * x + Low::rate" } }) {
				const std::string source = filled(own, far);
				check_true(run(serial(source), -2, 1).rfind("[", 0) == 0, "the serial loop runs: " + own + ": " + run(serial(source), -2, 1));
				same(source, "");
			}
		});
		test("a_static_methods_class_loaded_again", [this]() {
			const std::string low = "class Low { int pad = 1; }", high = "class S : Low { static int rate = 2; static int f(int a) { return a * rate + bias; } }";
			const std::string first = "array<int> rows = [0, 1, 2, 3]; int bias = 3;\n" + low + "\n" + high + "\n"
			                          "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { int s = 0; for (int k = 0; k < 10; ++k) { s += S::f(r + k); } out[r] = s; } return out; }";
			const std::vector<std::string> later = { "", "S::rate = 5;", "class Low { static int bias = 1000; }", "S::rate += 1; bias = 7;", low, "class S : Low { static int rate = 2; static int f(int a) { return a - rate; } }",
			                                         "class S : Low { static int bias = 40; static int f(int a) { int t = 0; for (int j = 0; j < 2; ++j) { t += a + bias; } return t; } }", high };
			const auto steps = [&](const std::string& a_first, int way, int workers) {
				auto e = make(way, workers);
				std::string all;
				e->execute(a_first);
				for (const auto& next : later) {
					try {
						if (!next.empty()) { e->execute(next); }
						for (int turn = 0; turn < 2; ++turn) { all += e->execute("`${go()}\n`").to_string(); }
					} catch (const std::exception& error) { all += error.what(); }
				}
				return all;
			};
			const std::string expected = steps(serial(first), -2, 1);
			check_true(expected.rfind("[120, 140, 160, 180]\n[120, 140, 160, 180]\n[255, ", 0) == 0, expected);
			for (const int workers : k_workers) {
				for (int way = -2; way < 3; ++way) { check_eq(expected, steps(first, way, workers), name_of(way, workers)); }
			}
		});
		test("a_static_method_that_writes_what_the_loop_shares_is_refused", [this]() {
			const std::string program = R"JAI(int bias = 3;
class Color { float r = 0.0; float g = 0.0; static int made = 0; static float gain = 2.0;
	static void count() { made += 1; }
	static float counted(float x) { count(); return x; }
	static void tint(Color& c, float v) { c.r = v; }
	static void deep(Color& c, float v) { tint(c, v); }
	static float peek(Color& c) { return c.r; }
	static Color& same(Color& c) { return c; }
	static void raise() { bias += 1; }
	static float pick(float x) { return x; } static coroutine int pick(int x) { yield x; }
	void brighten() { r += 1.0; }
	float tally() { count(); return r; }
}
void tint(Color& c, float v) { }
class Pal { Color sun; float wash(float x) { Color::tint(sun, x); return sun.r; } float soak(float x) { return Pal::dip(sun, x); } static float dip(Color& c, float x) { c.g = x; return x; } float soak2(float x) { return dip(sun, x); } }
Pal pal; Color cap;
class Cell { Color c; float x = 0.0; } array<Cell> cells; cells.resize(12);
)JAI";
			struct row { const char* body; const char* text; };
			for (const row& r : std::vector<row>{
				{ "Color::count();", "body writes enclosing state 'made'" },
				{ "e.x = Color::counted(e.x);", "body writes enclosing state 'made'" },
				{ "Color::raise();", "body writes enclosing state 'bias'" },
				{ "Color::tint(cap, 1.0);", "'cap'" },
				{ "Color::deep(cap, 1.0);", "'cap'" },
				{ "Color::same(cap).brighten();", "'cap'" },
				{ "Color::same(cap).r = 1.0;", "'cap'" },
				{ "Color& k = Color::same(cap); k.r = 2.0;", "'cap'" },
				{ "e.x = Color::peek(cap);", "'cap'" },
				{ "e.x = e.c.tally();", "method 'tally' was not admitted in this parallel body" },
				{ "e.x = pal.wash(e.x);", "method 'wash' of 'Pal' writes its object, and captured 'pal' is read-only" },
				{ "e.x = pal.soak(e.x);", "method 'soak' of 'Pal' writes its object, and captured 'pal' is read-only" },
				{ "e.x = pal.soak2(e.x);", "method 'soak2' of 'Pal' writes its object, and captured 'pal' is read-only" },
				{ "e.x = Color::pick(e.x);", "call target 'Color::pick' is not a plain function" },
			}) {
				refused(program + "parallel_for (Cell& e : cells) { " + r.body + " }", r.text);
			}
		});

		// the class a namespace holds is constructed by its path, and by the bare name its own code writes
		test("a_class_of_a_namespace_is_constructed", [this]() {
			const std::string program = R"JAI(int bias = 3;
namespace a {
	float level = 2.0;
	class Color { float r = 0.0; Color(float x) : r(x * level) {} Color(float x, float y) : r(x + y) {} static float half(float x) { return x * 0.5; } static Color make(float x) { return Color(x); } Color dim() { return Color(r * 0.5); } ~Color() { r = 0.0; } }
	class Plain { float r = 4.0; float g = 5.0; }
	float mk(float x) { Color c = Color(x); return c.r; }
	float mk2(float x) { return Color::half(x); }
	namespace b { class D { float r = 1.0; Color c = Color(1.0); D(float x) : r(x), c(x) {} } }
}
class Q { float q = 1.0; class Z { float z = 2.0; Z(float x) : z(x) {} } static float lift(float x) { return Z(x).z; } float through(float x) { return Z(x).z + a::Color(x).r; } }
class Box<T> { T held; Box(T x) : held(x) {} static T twice(T x) { return x + x; } }
void warm(a::Color& c, float x) { c.r += x; }
class S { float v = 0.0; a::Color c = a::Color(1.0); S(int i) : v(i) {} } array<S> ss; for (int i = 0; i < 24; ++i) { ss.push(S(i)); }
)JAI";
			for (const char* body : { "s.v = a::Color(s.v).r;", "a::Color c(s.v); s.v = c.r + 1.0;", "a::Color c = a::Color(s.v, 2.0); s.v = c.r + 1.0;", "s.v = a::mk(s.v) + a::mk2(s.v);",
			                          "s.v = a::b::D(s.v).r + a::b::D(s.v).c.r;", "s.v = Q::Z(s.v).z + Q::lift(s.v);", "s.v = Box<float>(s.v).held + Box<float>::twice(s.v);",
			                          "s.v = a::Color::half(s.v) + a::Color::make(s.v).r;", "a::Color c(s.v); s.v = c.dim().r;", "Q q; s.v = q.through(s.v);", "s.c = a::Color(s.v);",
			                          "array<a::Color> cs = [a::Color(s.v), a::Color(1.0, 2.0)]; cs.push(a::Color(3.0)); s.v = cs[0].r + cs[1].r + cs[2].r;", "a::Plain p = a::Plain(); a::Plain q = a::Plain(s.v); s.v = p.r + q.r + q.g;",
			                          "auto c = new a::Color(s.v); warm(c, 1.0); s.v = c.r;", "a::Color(s.v).dim(); warm(s.c, a::Color(s.v).r);" }) {
				const std::string source = program + "parallel_for (S& s : ss) { " + body + " } to_json(ss)";
				check_true(run(serial(source), -2, 1).rfind("[{", 0) == 0, std::string("the serial loop runs: ") + body);
				same(source, "");
			}
			const std::string writer = "int made = 0; namespace a { class Tick { int id = 0; Tick() { made += 1; id = made; } } class Grab { float g = 0.0; Grab(S& s) { s.v += 1.0; g = s.v; } } }\nS cap(1);\n";
			const std::string shape = "class S { float v = 0.0; S(int i) : v(i) {} } array<S> ss; for (int i = 0; i < 24; ++i) { ss.push(S(i)); }\n";
			refused(shape + writer + "parallel_for (S& s : ss) { s.v = a::Tick().id; }", "body writes enclosing state 'made' in the constructor of 'a::Tick'");
			refused(shape + writer + "parallel_for (S& s : ss) { s.v = a::Grab(cap).g; }", "'cap'");
			same(shape + writer + "parallel_for (S& s : ss) { s.v = a::Grab(s).g; } to_json(ss)", "");
		});

		// T& self() { return this; } hands on the object it is called on
		test("a_method_that_returns_its_object", [this]() {
			const std::string program = R"JAI(class Color { float r = 0.0; Color& self() { return this; } Color& warm(float v) { r += v; return this; } void bump() { r += 1.0; } float seen() { return r; }
	Color& again() { return self(); } Color& alias() { Color& c = this; return c; } float peek() { const Color& c = this; return c.r; }
	void bump_again() { again().bump(); } void bump_alias() { Color& c = this; c.r += 1.0; } }
class Loud : Color { float seen() override { r += 1.0; return r; } } void grow(Color& c) { c.r += 1.0; }
class Strip { Color c; float v = 0.0; array<Color> row = [Color(), Color()]; Strip& self() { return this; } Strip& add(float a) { v += a; return this; } Color& at(int i) { return row[i]; } Strip& twice() { return self().add(v); } }
array<Strip> ss; ss.resize(24); for (int i = 0; i < 24; ++i) { ss[i].v = i; } Color cap; cap.r = 2.0; Loud loud; array<Color> held; held.push(loud);
)JAI";
			for (const char* body : { "s.self().add(2.0);", "s.self().v = 3.0;", "s.add(1.0).add(2.0).c.warm(1.0).bump();", "s.self().at(1).warm(s.v).warm(1.0);", "Strip& t = s.self(); t.v += 1.0; t.at(0).r = t.v;",
			                          "s.twice();", "Strip own; own.self().add(4.0); s.v = own.self().v;", "s.v = cap.self().r + cap.self().seen();", "s.v = cap.again().r + cap.again().self().seen() + cap.self().again().r;", "Strip copy = s.self(); copy.v = 100.0; s.add(copy.v);", "const Color& c = cap.self(); s.v = c.r;" }) {
				const std::string source = program + "parallel_for (Strip& s : ss) { " + body + " } to_json(ss)";
				check_true(run(serial(source), -2, 1).rfind("[{", 0) == 0, std::string("the serial loop runs: ") + body);
				same(source, "");
			}
			for (const char* body : { "s.self().add(2.0);", "s.self().v = 3.0;", "s.add(1.0).c.r = 4.0;", "s.self().at(1).bump();", "Strip& t = s.self(); t.v = 5.0;" }) {   // the body's own copy
				same(program + "parallel_for (Strip s : ss) { " + body + " } to_json(ss)", "");
			}
			for (const char* body : { "cap.self().bump();", "cap.self().r = 1.0;", "cap.warm(1.0);", "Color& k = cap.self(); k.r = 1.0;", "cap.self().self().warm(2.0);",
			                          "cap.alias().bump();", "cap.again().r = 1.0;", "cap.bump_again();", "cap.bump_alias();", "grow(cap.self());" }) {
				refused(program + "parallel_for (Strip& s : ss) { " + body + " }", "'cap'");
			}
			// an operator hands its object on as well, and a write through what it hands back is no less a write
			const std::string operators = R"JAI(class Color { float r = 0.0; Color& operator<<(int k) { return this; } Color& operator[](int i) { return this; } Color& operator-() { return this; } Color& operator+(const Color& o) { Color& c = this; return c; }
	void bump() { r += 1.0; } void chain() { (this << 1).bump(); } void chain_up() { chain(); } void lend() { grow(this << 1); } }
void grow(Color& c) { c.r += 1.0; }
class Strip { float v = 0.0; } array<Strip> ss; ss.resize(24); Color cap;
)JAI";
			for (const char* body : { "(cap << 1).bump();", "(-cap).bump();", "cap[0].bump();", "(cap + cap).bump();", "cap.chain();", "cap.chain_up();", "cap.lend();" }) {
				check_true(run(operators + "for (Strip& s : ss) { " + body + " } `${cap.r}`", -2, 1) == "24.0", std::string("the serial loop writes: ") + body);
				refused(operators + "parallel_for (Strip& s : ss) { " + body + " }", "writes its object, and captured 'cap'");
			}
			refused(operators + "parallel_for (Strip& s : ss) { grow(cap << 1); }", "argument passes enclosing state 'cap' to reference parameter 'c' of 'grow', which writes it");
			refused(program + "parallel_for (Strip& s : ss) { s.v = loud.self().seen(); }", "method 'seen' of 'Loud' writes its object, and captured 'loud'");
			refused(program + "parallel_for (Strip& s : ss) { s.v = held[0].self().seen(); }", "method 'seen' of 'Loud' writes its object, and captured 'held'");
		});

		// a reference declared over `this` names the method's object: the element's or the body's own to write, a captured object's to read
		test("a_reference_declared_over_this", [this]() {
			const std::string program = R"JAI(void grow(Color& c) { c.r += 1.0; } float look(const Color& c) { return c.r; } auto raise = [](Color& c) { c.r += 1.0; }; class Keep { Keep(Color& c) { c.r += 1.0; } }
class Color { float r = 0.5; Color() {} Color(float v) { Color& c = this; c.r = v; } void bump() { r += 1.0; } Color& alias() { Color& c = this; return c; }
	float peek() { const Color& c = this; return c.r; } float peek_plain() { Color& c = this; return c.r; } float peek_auto() { auto& c = this; return look(c); } float peek_open() { var& c = this; return c.r; }
	float peek_twice() { Color& c = this; const Color& d = c; return d.r; } float read_open() { const var& c = this; return c.r + look(c); } float read_auto() { const auto& c = this; return c.peek(); }
	void lift() { Color& c = this; c.r += 1.0; } void lift_auto() { auto& c = this; c.bump(); } void lift_open() { var& c = this; c.r += 1.0; } void lift_given() { Color& c = this; grow(c); }
	void lift_twice() { Color& c = this; Color& d = c; d.bump(); } void lift_part() { Color& c = this; float& x = c.r; x += 1.0; } void replaced() { Color& c = this; c = Color(9.0); }
	Color& larger(Color& o) { return r > o.r ? this : o; } void lift_picked(bool b) { Color own; Color& c = b ? this : own; c.r += 1.0; } void lift_put(bool b) { Color own; grow(b ? this : own); }
	float peek_picked(bool b) { Color own(3.0); const Color& c = b ? this : own; return c.r; } float peek_picked_auto(bool b) { Color own(3.0); const auto& c = b ? this : own; return c.r; } float peek_picked_open(bool b) { Color own(3.0); const var& c = b ? own : this; return c.r; }
	float peek_deep(bool b) { Color own(3.0); const Color& c = b ? (b ? this : own) : own; return c.r; } float peek_beside(bool b) { const Color& c = b ? this : Color(3.0); return c.r; } float peek_given(bool b) { Color own(3.0); return look(b ? this : own); }
	float peek_handed(bool b) { Color own(3.0); const Color& c = b ? this : own.alias(); return c.r; } float peek_part(bool b) { const float& c = b ? r : 3.0; return c; }
	void lift_raised(bool b) { Color own; raise(b ? this : own); } void lift_kept(bool b) { Color own; Keep k(b ? this : own); }
	void hand_open() { const var& c = this; c.alias().bump(); } void hand_auto() { const auto& c = this; c.alias().r = 1.0; } }
class Strip { Color c; float v = 0.0; } array<Strip> ss; ss.resize(24); Color cap(2.0); array<Color> held = [Color(3.0)];
)JAI";
			const auto loop = [&](const std::string& a_body, const std::string& a_result) { return program + "parallel_for (Strip& s : ss) { " + a_body + " } `${" + a_result + "}`"; };
			for (const char* writes : { "lift", "lift_auto", "lift_open", "lift_given", "lift_twice", "lift_part", "replaced" }) {
				const std::string call = std::string(writes) + "();", expected = std::string_view(writes) == "replaced" ? "9.0" : "1.5";
				same(loop("s.c." + call, "ss[1].c.r"), expected);
				same(loop("Color own; own." + call + " s.v = own.r;", "ss[1].v"), expected);
				refused(loop("cap." + call, "0"), "method '" + std::string(writes) + "' of 'Color' writes its object, and captured 'cap'");
				refused(loop("held[0]." + call, "0"), "method '" + std::string(writes) + "' of 'Color' writes its object, and captured 'held'");
			}
			same(loop("s.c.alias().r = 7.0; s.v = s.c.peek() + s.c.peek_plain() + s.c.peek_auto() + s.c.peek_open() + s.c.peek_twice() + s.c.alias().r;", "ss[1].v"), "42.0");
			same(loop("s.v = cap.peek() + cap.peek_plain() + cap.peek_auto() + cap.peek_open() + cap.peek_twice() + cap.alias().r + held[0].peek();", "ss[1].v"), "15.0");
			same(loop("s.v = s.c.read_open() + s.c.read_auto() + cap.read_open() + cap.read_auto() + held[0].read_auto();", "ss[1].v"), "10.5");
			for (const char* writes : { "hand_open", "hand_auto" }) { refused(loop("cap." + std::string(writes) + "();", "0"), "method '" + std::string(writes) + "' of 'Color' writes its object, and captured 'cap'"); }
			for (const char* body : { "cap.alias().bump();", "cap.alias().r = 1.0;", "grow(cap.alias());", "Color& k = cap.alias(); k.r = 1.0;" }) { refused(loop(body, "0"), "'cap'"); }
			// a conditional picks it as it picks a field
			for (const char* writes : { "lift_picked", "lift_put", "lift_raised", "lift_kept" }) {
				same(loop("s.c." + std::string(writes) + "(true);", "ss[1].c.r"), "1.5");
				same(loop("s.c." + std::string(writes) + "(false);", "ss[1].c.r"), "0.5");
				refused(loop("cap." + std::string(writes) + "(true);", "0"), "method '" + std::string(writes) + "' of 'Color' writes its object, and captured 'cap'");
			}
			same(loop("Color own(3.0); own.larger(s.c).r = 7.0; s.v = own.r;", "ss[1].v"), "7.0");
			same(loop("Color own(0.25); own.larger(s.c).r = 7.0;", "ss[1].c.r"), "7.0");
			same(loop("Color own; s.v = s.c.peek_picked(true) + s.c.peek_picked(false) + cap.peek_picked(true) + cap.larger(own).r;", "ss[1].v"), "7.5");
			for (const char* reads : { "peek_picked", "peek_picked_auto", "peek_deep", "peek_beside", "peek_given", "peek_handed", "peek_part" }) {
				const std::string call = std::string(reads);
				same(loop("s.v = s.c." + call + "(true) + s.c." + call + "(false) + cap." + call + "(true) + held[0]." + call + "(true);", "ss[1].v"), "8.5");
			}
			same(loop("s.v = s.c.peek_picked_open(true) + s.c.peek_picked_open(false) + cap.peek_picked_open(false);", "ss[1].v"), "5.5");
			// a const T& beside a value reads both sides, a captured one included; one that a call may hand on is held to the call's rules
			same(loop("const Color& k = s.v == 0.0 ? cap : Color(5.0); s.v = k.r;", "ss[1].v"), "2.0");
			for (const char* body : { "Color own; cap.larger(own).r = 7.0;", "Color own; cap.larger(own).bump();", "Color own; grow(cap.larger(own));" }) { refused(loop(body, "0"), "'cap'"); }
		});

		// an operator's result names what the operator hands back, as a method's does: the element's or the body's own to write, a captured object's to read
		test("what_an_operator_hands_back", [this]() {
			const std::string program = R"JAI(class L { int n = 0; void bump() { n += 1; } int get() { return n; } }
L out; L other; void growl(L& l) { l.n += 1; }
class M { int x = 1; L leaf; array<L> ls = [L()]; M& self() { return this; } M& operator<<(int k) { return this; } L& operator+(int k) { return leaf; } L& operator-() { return leaf; } L& operator[](int i) { return ls[i]; }
	L operator*(int k) { return leaf; } L& operator/(int k) { return out; } L& operator%(L& o) { return o; } void bump() { x += 1; } int go() { (this + 1).n += 1; return leaf.n; } int at_own() { this[0].n += 1; return ls[0].n; } }
class G { L& operator[](int i) { return out; } } class V { L leaf; L operator[](int i) { return leaf; } }
class S { M m; G g; V v; int r = 0; M& operator<<(int k) { return m; } }
M cap; V cv; array<M> held = [M()]; array<S> ss; ss.resize(24);
)JAI";
			const auto loop = [&](const std::string& a_body, const std::string& a_result) { return program + "parallel_for (S& s : ss) { " + a_body + " } `${" + a_result + "}`"; };
			struct row { std::string body, result, expected; };
			for (const row& r : std::vector<row>{
				{ "(s.m + 1).n = 5;", "ss[1].m.leaf.n", "5" }, { "(s.m + 1).bump();", "ss[1].m.leaf.n", "1" }, { "growl(s.m + 1);", "ss[1].m.leaf.n", "1" }, { "L& q = s.m + 1; q.n = 5;", "ss[1].m.leaf.n", "5" },
				{ "s.m[0].n = 5;", "ss[1].m.ls[0].n", "5" }, { "s.m[0].bump();", "ss[1].m.ls[0].n", "1" }, { "growl(s.m[0]);", "ss[1].m.ls[0].n", "1" }, { "L& q = s.m[0]; q.n = 5;", "ss[1].m.ls[0].n", "5" },
				{ "(s << 1).x = 7;", "ss[1].m.x", "7" }, { "((s << 1) + 1).n = 5;", "ss[1].m.leaf.n", "5" }, { "(-s.m).n = 5;", "ss[1].m.leaf.n", "5" }, { "s.r = s.m.go() + s.m.at_own();", "ss[1].r", "2" },
				{ "M own; (own + 1).n = 5; own[0].n = 6; (own << 1).x = 7; s.r = own.leaf.n + own.ls[0].n + own.x;", "ss[1].r", "18" }, { "M own; (own + 1).bump(); L& q = -own; q.n += 1; s.r = own.leaf.n;", "ss[1].r", "2" },
				{ "s.r = (cap + 1).get() + cap[0].get() + (-cap).get() + (cap / 1).get() + (cap << 1).x + (cap + 1).n + cap[0].n + (held[0] << 1).x;", "ss[1].r", "2" }, { "const L& q = cap + 1; L c = cap[0]; c.n = 3; s.r = q.n + c.n;", "ss[1].r", "3" },
				{ "(cap * 1).bump(); s.r = (cap * 1).get();", "ss[1].r", "0" }, { "cv[0].bump(); s.v[0].bump(); s.r = cv[0].n + s.v[0].n;", "ss[1].r", "0" } }) {   // a value the operator returns
				same(loop(r.body, r.result), r.expected);
			}
			for (const auto& [body, text] : std::vector<std::pair<std::string, std::string>>{
				{ "(cap + 1).bump();", "writes its object, and captured 'cap'" }, { "cap[0].bump();", "writes its object, and captured 'cap'" }, { "(-cap).bump();", "writes its object, and captured 'cap'" }, { "((cap << 1) + 1).bump();", "writes its object, and captured 'cap'" },
				{ "(cap.self() + 1).bump();", "writes its object, and captured 'cap'" }, { "(held[0] + 1).bump();", "writes its object, and captured 'held'" }, { "cap.go();", "method 'go' of 'M' writes its object, and captured 'cap'" }, { "cap.at_own();", "method 'at_own' of 'M' writes its object, and captured 'cap'" },
				{ "(cap + 1).n = 5;", "body writes enclosing state 'cap'" }, { "(-cap).n += 1;", "body writes enclosing state 'cap'" }, { "((cap << 1) + 1).n = 5;", "body writes enclosing state 'cap'" }, { "cap[0].n = 5;", "captured state 'cap'" },
				{ "L& q = cap + 1; q.n = 5;", "reference declaration would alias enclosing state 'cap'" }, { "L& q = cap[0]; q.n = 5;", "reference declaration would alias enclosing state 'cap'" },
				{ "growl(cap + 1);", "argument passes enclosing state 'cap' to reference parameter 'l' of 'growl', which writes it" }, { "growl(cap[0]);", "argument passes enclosing state 'cap' to reference parameter 'l' of 'growl', which writes it" },
				{ "s.g[0].n = 5;", "body writes enclosing state 'out'" }, { "s.g[0].bump();", "writes its object, and captured 'out'" }, { "L& q = s.g[0]; q.n = 5;", "reference declaration would alias enclosing state 'out'" }, { "growl(s.g[0]);", "argument passes enclosing state 'out'" },
				{ "(s.m / 1).n = 5;", "body writes enclosing state 'out'" }, { "(s.m / 1).bump();", "writes its object, and captured 'out'" }, { "growl(s.m / 1);", "argument passes enclosing state 'out'" }, { "(s.m % other).bump();", "'other'" } }) {
				refused(loop(body, "0"), text);
			}
		});

		// a namespace's own function, by its bare name in the namespace's code and as N::f anywhere, beside the program's of the name or alone
		test("a_namespaces_functions", [this]() {
			const std::string rows = "array<int> rows = [0, 1, 2, 3];\n";
			const std::string loop = "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; }";
			for (const std::string program : { rows, rows + "int bias = 3; int leaf(int a) { return a + bias; }\n" }) {
				const std::string own = "int bias = 1000; int leaf(int a) { return a * 2 + bias; }";
				same(program + "namespace N { " + own + " " + loop + " } N::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace N { int leaf(int a) { return deep(a); } int bias = 1000; int deep(int a) { return a <= 0 ? bias : deep(a - 1) + 2; } " + loop + " } N::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace N { int bias = 1000; auto leaf = [](int a) { return a * 2 + bias; }; " + loop + " } N::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace N { " + own + " array<int> go() { return parallel_transform(rows, [](int r) { return leaf(r) + bias; }); } } N::go()", "[2000, 2002, 2004, 2006]");
				same(program + "namespace N { " + own + " array<int> go() { return parallel_transform(rows, leaf); } } N::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace N { " + own + " int step(int t, int r) { return t + leaf(r); } int join(int a, int b) { return a + b; } int go() { return parallel_reduce(rows, 0, step, join); } } N::go()", "4012");
				same(program + "namespace N { " + own + " class C { int f = 1; void put(int r) { f = leaf(r); } } } array<N::C> cs = [N::C(), N::C()]; parallel_for (auto& c : cs) { c.put(1); } `${cs[0].f} ${cs[1].f}`", "1002 1002");
				same(program + "namespace N { " + own + " class C { static " + loop + " } } N::C::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace M { " + own + " namespace N { " + loop + " } } M::N::go()", "[1000, 1002, 1004, 1006]");
				same(program + "namespace N { int bias = 1000; auto leaf = [](int a) { return a * 2 + bias; }; }\narray<int> all() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = N::leaf(r); } return out; } string s = `${all()}`; N::leaf = [](int a) { return a * 3; }; s + `${all()}`", "[1000, 1002, 1004, 1006][0, 3, 6, 9]");
				same(program + "namespace N { int leaf(int a) { return a + 1; } } namespace M { namespace N { int leaf(int a) { return a * 1000; } } array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = N::leaf(r) + ::N::leaf(r) + M::N::leaf(r); } return out; } } M::go()", "[1, 2002, 4003, 6004]");
				for (const std::string at : { "N", "M::N" }) {
					const std::string space = program + (at == "N" ? "namespace N { " + own + " }" : "namespace M { int bias = 5; namespace N { " + own + " } }") + "\n";
					same(space + "array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = " + at + "::leaf(r); } out", "[1000, 1002, 1004, 1006]");
					same(space + "int add(int a) { return " + at + "::leaf(a) + 1; } parallel_transform(rows, add)", "[1001, 1003, 1005, 1007]");
					same(space + "class C { int f = 1; void put(int r) { f = " + at + "::leaf(r); } } array<C> cs = [C(), C()]; parallel_for (auto& c : cs) { c.put(1); c.f += " + at + "::leaf(0); } `${cs[0].f} ${cs[1].f}`", "2002 2002");
				}
			}
		});

		// a worker tells the program's function of a name from a namespace's: called by the body and by the code it calls, or one as N::f
		test("a_namespaces_function_beside_the_programs", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; }\n";
			const std::string body = "array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = ";
			const std::string end = "; } return out; }";
			same(program + "namespace N { int shift = 1000; int leaf(int a) { return a * 2 + shift; } }\n" + body + "leaf(r) + N::leaf(r) + bias" + end + " go()", "[1006, 1009, 1012, 1015]");
			same(program + "namespace N { int shift = 1000; int leaf(int a) { return a * 2 + shift; } int far(int a) { return leaf(a) + 1; } }\n" + body + "leaf(r) + N::far(r) + bias" + end + " go()", "[1007, 1010, 1013, 1016]");
			same(program + "int add(int a) { return leaf(a) + bias; } namespace N { int shift = 1000; int leaf(int a) { return a * 2 + shift; } " + body + "leaf(r) + add(r) + ::bias" + end + " } N::go()", "[1009, 1012, 1015, 1018]");
			same(program + "namespace N { int leaf(int a) { return a * 1000; } int far(int a) { return leaf(a); } }\narray<int> go(int leaf) { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = N::far(r) + leaf; } return out; } go(7)", "[7, 1007, 2007, 3007]");
			// a builtin's name
			const std::string texts = "array<string> go() { array<string> out = [\"\", \"\", \"\", \"\"]; parallel_for (int r : rows) { out[r] = ";
			same("array<int> rows = [0, 1, 2, 3]; namespace N { string to_string(int a) { return `<${a}>`; } string far(int a) { return to_string(a); } }\n" + texts + "N::far(r) + to_string(r)" + end + " go()", "[\"<0>0\", \"<1>1\", \"<2>2\", \"<3>3\"]");
			same("array<int> rows = [0, 1, 2, 3]; string near(int a) { return to_string(a); } namespace N { string to_string(int a) { return `<${a}>`; } " + texts + "near(r) + to_string(r)" + end + " } N::go()", "[\"0<0>\", \"1<1>\", \"2<2>\", \"3<3>\"]");
			// what one of them is called with and gives back
			same(program + "namespace N { int more = 5; float far(int a, int b = more) { return a + b; } string text(string s, int a) { return `${s}${a}`; } void put(int& a, int b) { a = b * more; } int total(const array<int>& all) { int t = 0; for (int x : all) { t += x; } return t; } array<int> pair(int a) { return [a, more]; } }\n"
			     "array<string> go() { array<string> out = [\"\", \"\", \"\", \"\"]; parallel_for (int r : rows) { int k = 0; N::put(k, r); var p = N::pair(r); p[0] += 1; out[r] = `${N::far(r)} ${N::far(r, 1)} ${N::text(\"t\", k)} ${N::total(rows)} ${p}`; } return out; } go()", twin);
			same(program + "namespace N { int leaf(int a) { if (a == 2) { throw `no ${a}`; } return a; } }\n" + body + "N::leaf(r)" + end + " string s = \"\"; try { go(); } catch (e) { s = `${e}`; } s", twin);
		});

		test("two_functions_of_a_name", [this]() {
			const std::string text = "the region calls two functions named 'leaf' (a worker holds one function of a bare name: call one as its namespace's, or rename it)";
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int leaf(int a) { return a + 3; } int near(int a) { return leaf(a); } namespace N { int leaf(int a) { return a * 1000; } int far(int a) { return leaf(a); } int plain(int a) { return N::leaf(a); } }\n";
			const std::string body = "array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = ";
			refused(program + body + "near(r) + N::far(r); } out", "parallel_for: " + text);
			same(program + body + "near(r) + N::plain(r); } out", "[3, 1004, 2005, 3006]");
			refused(program + "int both(int r) { return near(r) + N::far(r); } parallel_transform(rows, both)", "parallel_transform: " + text);
			refused(program + "namespace N { array<int> go() { " + body + "leaf(r) + ::leaf(r); } return out; } } N::go()", "parallel_for: " + text);
			refused("namespace A { int leaf(int a) { return a + 1; } class C { int f = 0; void put(int a) { f = leaf(a); } } } namespace B { int leaf(int a) { return a + 2; } class C { int f = 0; void put(int a) { f = leaf(a); } } }\n"
			        "array<A::C> as = [A::C(), A::C()]; array<B::C> bs = [B::C(), B::C()]; parallel_for (auto& a, auto& b : as, bs) { a.put(1); b.put(1); } `${as[0].f} ${bs[0].f}`", text);
		});

		// the namespace's function declared again: the next region calls what the serial loop does
		test("a_reloaded_namespaces_function", [this]() {
			const std::string first = "array<int> rows = [0, 1, 2, 3]; int leaf(int a) { return a + 3; } namespace N { int leaf(int a) { return a * 1000; } array<int> go() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r); } return out; } }\n"
			                          "array<int> far() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = N::leaf(r); } return out; } int near(int a) { return leaf(a); } array<int> mine() { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = near(r); } return out; }";
			const std::vector<std::string> later = { "", "namespace N { int leaf(int a) override { return a * 7; } }", "int leaf(int a) { return a + 100; }", "namespace N { int bias = 5; int leaf(int a) override { return a + bias; } }" };
			const auto steps = [&](const std::string& a_first, int way, int workers) {
				auto e = make(way, workers);
				std::string all;
				e->execute(a_first);
				for (const auto& next : later) {
					if (!next.empty()) { e->execute(next); }
					for (int turn = 0; turn < 2; ++turn) { all += e->execute("`${N::go()} ${far()} ${mine()}\n`").to_string(); }
				}
				return all;
			};
			const std::string expected = steps(serial(first), -2, 1);
			for (const int workers : k_workers) {
				for (int way = -2; way < 3; ++way) { check_eq(expected, steps(first, way, workers), name_of(way, workers)); }
			}
		});

		// one class declared again with a member of the name: the next region finds it
		test("a_reloaded_base_takes_the_name", [this]() {
			const std::string program = "array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; }\n";
			const std::string judge = "class J : Low { string go() { try { array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = leaf(r) + bias; } return `${out}`; } catch (e) { return `${e}`; } } }\n";
			for (const int workers : k_workers) {
				for (int way = -2; way < 3; ++way) {
					auto e = make(way, workers);
					e->execute(program + "class Low { int pad = 1; }\n" + judge + "J j = J();");
					check_eq(std::string("[6, 7, 8, 9]"), e->execute("j.go()").to_string(), name_of(way, workers));
					e->execute("class Low { int pad = 1; int bias = 1000; }");
					check_eq(std::string("[1003, 1004, 1005, 1006]"), e->execute("j.go()").to_string(), name_of(way, workers));
					e->execute("class Low { int pad = 1; int leaf(int a) { return a * 1000; } }");
					check_eq(std::string("[3, 1003, 2003, 3003]"), e->execute("j.go()").to_string(), name_of(way, workers));
				}
			}
		});

		test("two_variables_of_a_name_in_the_called_code", [this]() {
			refused(R"(
				array<int> rows = [0, 1, 2, 3]; int k = 5; var held = [k](int v) { return v + k; }; k = 7; int add(int a) { return a + k; }
				array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = held(r) + add(r); } out)",
				"parallel_for: the code the body calls reads two variables named 'k' (a worker holds one variable of a name: rename one)");
			const std::string adder = "array<int> rows = [0, 1, 2, 3]; function<int(int)> make(int k) { return [k](int v) { return v + k; }; } var one = make(1); var ten = make(10); array<int> out = [0, 0, 0, 0];\n";
			same(adder + "parallel_for (int r : rows) { out[r] = ten(r); } string s = `${out}`; parallel_for (int r : rows) { out[r] = one(r); } s + `${out}`", "[10, 11, 12, 13][1, 2, 3, 4]");
			refused(adder + "parallel_for (int r : rows) { out[r] = one(r) * 100 + ten(r); } out", "parallel_for: the code the body calls reads two variables named 'k'");
			// a function that is the region's body and calls itself
			const std::string down = "array<int> rows = [0, 1, 2, 3]; int k = 100; var held = [k](int v) { return v + k; }; k = 1; int down(int n) { return n <= 0 ? k : down(n - 1) + k; }\n";
			same(down + "parallel_transform(rows, down)", "[1, 2, 3, 4]");
			refused(down + "int both(int n) { return n <= 0 ? held(0) : both(n - 1) + k; } parallel_transform(rows, both)", "parallel_transform: the code the body calls reads two variables named 'k'");
			refused("array<int> rows = [0, 1, 2, 3]; int bias = 3; int leaf(int a) { return a + bias; } namespace N { int bias = 1000; class C { int f = 1; void put(int r) { f = leaf(r) + bias; } } }\n"
			        "array<N::C> cs = [N::C(), N::C()]; parallel_for (auto& c : cs) { c.put(1); } cs[0].f",
			        "parallel_for: the code the body calls reads two variables named 'bias' (a worker holds one variable of a name: rename one)");
			refused("array<int> rows = [0, 1, 2, 3]; int bias = 3; array<int> go() { int bias = 1; array<int> out = [0, 0, 0, 0]; parallel_for (int r : rows) { out[r] = ::bias + bias; } return out; } go()",
			        "parallel_for: '::bias' names the program's 'bias' and the body also reads a nearer 'bias' (a worker holds one variable of a name: rename one)");
		});
	}

private:
	using loops = jai::detail::engine_access::loops;
	static constexpr int k_workers[] = { 1, 4, 8 };
	static constexpr const char* twin = "";   // the expected answer is the serial program's

	static std::string name_of(int a_way, int a_workers) {
		static const char* const names[] = { "the interpreter", "the vm", "register form, loops hot", "register form, loops never", "register form, loops at once" };
		return std::string(names[a_way + 2]) + ", " + std::to_string(a_workers) + " workers";
	}

	// a_way: -2 the interpreter, -1 the vm, else the register form with its loops that way
	static std::shared_ptr<engine> make(int a_way, int a_workers) {
		auto e = make_default_engine();
		e->set_backend(a_way == -2 ? backend_type::interpreter : backend_type::vm);
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->parallel_thread_count(static_cast<size_t>(a_workers));
		return e;
	}

	static std::string run(const std::string& a_source, int a_way, int a_workers) {
		auto e = make(a_way, a_workers);
		try {
			return e->execute(a_source).to_string();
		} catch (const std::exception& error) {
			return error.what();
		}
	}

	// the program with its regions as serial loops
	static std::string serial(std::string a_source) {
		for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{ { "parallel_for", "for" }, { "parallel_transform(", "array::map(" } }) {
			for (size_t at = a_source.find(from); at != std::string::npos; at = a_source.find(from, at + to.size())) { a_source.replace(at, from.size(), to); }
		}
		return a_source;
	}

	void same(const std::string& a_source, const std::string& a_expected) {
		const bool has_twin = a_source.find("parallel_reduce") == std::string::npos && a_source.find("(auto& p, int r :") == std::string::npos;
		const std::string expected = has_twin ? run(serial(a_source), -2, 1) : a_expected;
		if (!a_expected.empty()) { check_eq(a_expected, expected, "serial: " + a_source); }
		for (const int workers : k_workers) {
			for (int way = -2; way < 3; ++way) { check_eq(expected, run(a_source, way, workers), name_of(way, workers) + ": " + a_source); }
		}
	}

	void refused(const std::string& a_source, const std::string& a_text) {
		for (int way = -2; way < 3; ++way) {   // before any worker starts
			const std::string answer = run(a_source, way, 4);
			check_true(answer.find(a_text) != std::string::npos, name_of(way, 4) + ": " + answer + "\n" + a_source);
		}
	}
};
}
using parallel_region_names_tests = jai::foundry::tests::parallel_region_names_tests;
FOUNDRY_REGISTER(parallel_region_names_tests)
