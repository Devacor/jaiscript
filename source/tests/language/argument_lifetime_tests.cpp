#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <tuple>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A by-value argument is captured when it is evaluated and is its parameter from then on: after a later argument replaced
// every other holder, the parameter is the value's only owner, whatever kind of callable takes it. Each call below passes
// a handle read from a cell and then an argument whose evaluation gives the cell a new one.
class argument_lifetime_tests : public suite {
public:
	argument_lifetime_tests() : suite("Argument Lifetime") {}

	void expect_result(const std::string& a_program, const std::string& a_expected) {
		for (int variant = 0; variant < 2; ++variant) {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			if (variant == 1) {
				eng->type_proofs(false);
			}
			std::string got;
			try {
				got = eng->execute(a_program).as_string();
			} catch (const std::exception& e) {
				got = std::string("threw: ") + e.what();
			}
			check_eq(a_expected, got, variant == 0 ? "default engine" : "proofs off");
		}
	}

	void forge_tests() override {
		test("a_captured_handle_counts_its_parameter_alone_on_every_call_path", [this]() {
			expect_result(R"JAI(
				class Leaf { int n = 0; }
				class Cell { shared_ptr<Leaf> leaf = null; Cell() { leaf = new Leaf(); } }
				array<shared_ptr<Cell>> cells = [];
				function shake() -> int { for (auto& c : cells) { c.leaf = new Leaf(); } return 0; }
				function seen(shared_ptr<Leaf> l, int z) -> int { return l.use_count(); }
				function seen_var(var l, var z) { return l.use_count(); }
				function seen_default(shared_ptr<Leaf> l, int z = shake()) -> int { return l.use_count(); }
				function seen_try(shared_ptr<Leaf> l, int z) -> int { try { return l.use_count(); } catch (e) { return -1; } }
				coroutine int co(shared_ptr<Leaf> l, int z) { yield l.use_count(); yield l.use_count(); }
				class Taker {
					int got = 0;
					Taker() {}
					Taker(shared_ptr<Leaf> l, int z) { got = l.use_count(); }
					int method(shared_ptr<Leaf> l, int z) { return l.use_count(); }
					static int fixed(shared_ptr<Leaf> l, int z) { return l.use_count(); }
					coroutine int steps(shared_ptr<Leaf> l, int z) { yield l.use_count(); yield l.use_count(); }
					int operator()(shared_ptr<Leaf> l, int z) { return l.use_count(); }
				}
				class Sub : Taker { Sub(shared_ptr<Leaf> l, int z) : super(l, z) { got = got * 10 + l.use_count(); } }
				cells.push(new Cell());
				shared_ptr<Cell> one = cells[0];
				Taker t = Taker();
				string OUT = "";
				function row(string label, int v) { OUT += label + " " + to_string(v) + ";"; }
				row("function", seen(one.leaf, shake()));
				row("var", seen_var(one.leaf, shake()));
				row("default", seen_default(one.leaf));
				row("try", seen_try(one.leaf, shake()));
				row("method", t.method(one.leaf, shake()));
				row("static", Taker::fixed(one.leaf, shake()));
				row("constructor", Taker(one.leaf, shake()).got);
				row("new", (new Taker(one.leaf, shake())).got);
				Taker declared = Taker(one.leaf, shake());
				row("declared", declared.got);
				row("derived", Sub(one.leaf, shake()).got);
				auto lam = [](shared_ptr<Leaf> l, int z) { return l.use_count(); };
				row("lambda", lam(one.leaf, shake()));
				int k = 1;
				auto lamk = [k](shared_ptr<Leaf> l, int z) { return l.use_count() * k; };
				row("capturing lambda", lamk(one.leaf, shake()));
				var fv = seen;
				row("function value", fv(one.leaf, shake()));
				row("call operator", t(one.leaf, shake()));
				var c = co(one.leaf, shake());
				row("coroutine", c.next() * 10 + c.next());
				var cm = t.steps(one.leaf, shake());
				row("coroutine method", cm.next() * 10 + cm.next());
				for (auto& e : cells) { row("loop element", seen(e.leaf, shake())); }
				row("temporary", seen(new Leaf(), shake()));
				shared_ptr<Leaf> held = one.leaf;
				row("held local", seen(held, shake()));
				row("element", seen(cells[0].leaf, shake()));
				OUT;
			)JAI", "function 1;var 1;default 1;try 1;method 1;static 1;constructor 1;new 1;declared 1;derived 21;lambda 1;capturing lambda 1;function value 1;call operator 1;coroutine 11;coroutine method 11;loop element 1;temporary 1;held local 2;element 1;");
		});

		// the handle dies where its parameter lets go of it (an assignment in the body, the frame's exit after its locals, a coroutine's
		// end), never held past that by the call
		test("a_captured_handle_dies_where_its_parameter_releases_it", [this]() {
			expect_result(R"JAI(
				string LOG = "";
				class Token { string name = ""; Token() {} Token(string n) { name = n; } ~Token() { LOG = LOG + "~" + name + ";"; } }
				class Cell { shared_ptr<Token> leaf = null; Cell(string n) { leaf = new Token(n); } }
				class Wrap { int v = 0; Wrap(int a) { v = a; LOG = LOG + "wrap;"; } }
				array<shared_ptr<Cell>> cells = [];
				int GEN = 0;
				function shake() -> int { GEN = GEN + 1; cells[0].leaf = new Token("n" + to_string(GEN)); return 0; }
				function drops(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; }
				function reassigns(shared_ptr<Token> p, int z) { p = new Token("fresh"); LOG = LOG + "assigned;"; }
				function with_local(shared_ptr<Token> p, int z) { Token local = Token("local"); LOG = LOG + "body;"; }
				function converts(shared_ptr<Token> p, int z) -> Wrap { LOG = LOG + "body;"; return 5; }
				function throws(shared_ptr<Token> p, int z) { Token local = Token("local"); throw "boom"; }
				function caller_throws() { Token t = Token("callerlocal"); throws(cells[0].leaf, shake()); }
				class Taker {
					shared_ptr<Token> kept = null;
					Taker() {}
					Taker(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; }
					void method(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; }
					static void fixed(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; }
					coroutine int steps(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; yield 1; LOG = LOG + "resumed;"; yield 2; }
					void keeps(shared_ptr<Token> p, int z) { kept = p; LOG = LOG + "kept;"; }
				}
				coroutine int co(shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; yield 1; LOG = LOG + "resumed;"; yield 2; }
				coroutine int co_holds(shared_ptr<Token> p, int z) { LOG = LOG + "first;"; yield 1; LOG = LOG + "second;"; yield 2; }
				function mark(string label) { LOG = LOG + "|" + label + ": "; }
				cells.push(new Cell("n0"));
				Taker t = Taker();
				mark("drops"); drops(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("reassigns"); reassigns(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("local"); with_local(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("converts"); Wrap w = converts(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("throws"); try { caller_throws(); } catch (e) { LOG = LOG + "caught;"; }
				mark("constructor"); Taker made = Taker(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("method"); t.method(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("static"); Taker::fixed(cells[0].leaf, shake()); LOG = LOG + "returned;";
				auto lam = [](shared_ptr<Token> p, int z) { p = null; LOG = LOG + "dropped;"; };
				mark("lambda"); lam(cells[0].leaf, shake()); LOG = LOG + "returned;";
				mark("coroutine"); { var c = co(cells[0].leaf, shake()); LOG = LOG + "made;"; c.next(); LOG = LOG + "yielded;"; c.next(); LOG = LOG + "yielded;"; }
				mark("coroutine method"); { var c = t.steps(cells[0].leaf, shake()); LOG = LOG + "made;"; c.next(); LOG = LOG + "yielded;"; c.next(); LOG = LOG + "yielded;"; }
				mark("coroutine holds"); { var c = co_holds(cells[0].leaf, shake()); LOG = LOG + "made;"; c.next(); LOG = LOG + "yielded;"; c.next(); LOG = LOG + "yielded;"; c.next(); LOG = LOG + "done;"; } LOG = LOG + "left;";
				mark("coroutine never resumed"); { var c = co_holds(cells[0].leaf, shake()); LOG = LOG + "made;"; } LOG = LOG + "left;";
				mark("keeps"); t.keeps(cells[0].leaf, shake()); LOG = LOG + "returned;"; t.kept = null; LOG = LOG + "released;";
				LOG;
			)JAI",
				"|drops: ~n0;dropped;returned;"
				"|reassigns: ~n1;assigned;~fresh;returned;"
				"|local: body;~local;~n2;returned;"
				"|converts: body;wrap;~n3;returned;"
				"|throws: ~local;~n4;~callerlocal;caught;"
				"|constructor: ~n5;dropped;returned;"
				"|method: ~n6;dropped;returned;"
				"|static: ~n7;dropped;returned;"
				"|lambda: ~n8;dropped;returned;"
				"|coroutine: made;~n9;dropped;yielded;resumed;yielded;"
				"|coroutine method: made;~n10;dropped;yielded;resumed;yielded;"
				"|coroutine holds: made;first;yielded;second;yielded;~n11;done;left;"
				"|coroutine never resumed: made;~n12;left;"
				"|keeps: kept;returned;~n13;released;");
		});

		// a by-value class argument read from storage is copied once, when the call binds its parameters after every argument was
		// evaluated (its copy constructor sees the object as the later arguments left it), and that copy is the parameter: one copy
		// constructor call, the body sees that copy, one destructor at the callee's exit after its later parameters'. The parameters bind
		// in order, a conversion among them. A class without a copy constructor is copied where it is evaluated
		test("a_class_argument_is_copied_once_and_that_copy_is_its_parameter", [this]() {
			expect_result(R"JAI(
				string LOG = "";
				class Token { string name = ""; Token() {} Token(string n) { name = n; }
					Token(const Token& o) { name = o.name + "'"; LOG = LOG + "copy(" + o.name + ");"; }
					~Token() { LOG = LOG + "~" + name + ";"; } }
				class Plain { string name = ""; Plain() {} Plain(string n) { name = n; } ~Plain() { LOG = LOG + "~" + name + ";"; } }
				class Wrap { int v = 0; Wrap(int a) { v = a; LOG = LOG + "wrap;"; } ~Wrap() { LOG = LOG + "~wrap;"; } }
				class Box { Token t = Token("t0"); Plain q = Plain("q0"); }
				Box BOX = Box();
				int GEN = 0;
				function shake() -> int { GEN = GEN + 1; BOX.t = Token("t" + to_string(GEN)); BOX.q = Plain("q" + to_string(GEN)); LOG = LOG + "shaken;"; return 7; }
				function quiet() -> int { LOG = LOG + "quiet;"; return 7; }
				function converting(Token p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; }
				function defaulted(Token p, int z, Wrap w = Wrap(3)) { LOG = LOG + "body(" + p.name + ");"; }
				function plain_int(Token p, int z) { LOG = LOG + "body(" + p.name + ");"; }
				function plain_class(Plain p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; }
				function plain_defaulted(Plain p, int z, Wrap w = Wrap(3)) { LOG = LOG + "body(" + p.name + ");"; }
				function alone(Token p) { LOG = LOG + "body(" + p.name + ");"; }
				function conversion_first(Wrap w, Token p) { LOG = LOG + "body(" + p.name + ");"; }
				class Taker { Taker() {}
					Taker(Token p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; }
					void method(Token p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; }
					static void fixed(Token p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; }
				}
				function mark(string label) { LOG = LOG + "|" + label + ": "; }
				Taker taker = Taker();
				auto lambda = [](Token p, Wrap w) { LOG = LOG + "body(" + p.name + ");"; };
				LOG = "";
				mark("converting"); converting(BOX.t, shake()); LOG = LOG + "returned;";
				mark("defaulted"); defaulted(BOX.t, shake()); LOG = LOG + "returned;";
				mark("int"); plain_int(BOX.t, shake()); LOG = LOG + "returned;";
				mark("quiet"); plain_int(BOX.t, quiet()); LOG = LOG + "returned;";
				mark("alone"); alone(BOX.t); LOG = LOG + "returned;";
				mark("conversion first"); conversion_first(7, BOX.t); LOG = LOG + "returned;";
				mark("no copy constructor"); plain_class(BOX.q, shake()); LOG = LOG + "returned;";
				mark("no copy constructor, defaulted"); plain_defaulted(BOX.q, shake()); LOG = LOG + "returned;";
				mark("constructor"); { Taker made = Taker(BOX.t, shake()); LOG = LOG + "returned;"; }
				mark("method"); taker.method(BOX.t, shake()); LOG = LOG + "returned;";
				mark("static"); Taker::fixed(BOX.t, shake()); LOG = LOG + "returned;";
				mark("lambda"); lambda(BOX.t, shake()); LOG = LOG + "returned;";
				LOG;
			)JAI",
				"|converting: ~t1;~q1;shaken;copy(t1);wrap;body(t1');~wrap;~t1';returned;"
				"|defaulted: ~t2;~q2;shaken;copy(t2);wrap;body(t2');~wrap;~t2';returned;"
				"|int: ~t3;~q3;shaken;copy(t3);body(t3');~t3';returned;"
				"|quiet: quiet;copy(t3);body(t3');~t3';returned;"
				"|alone: copy(t3);body(t3');~t3';returned;"
				"|conversion first: wrap;copy(t3);body(t3');~t3';~wrap;returned;"
				"|no copy constructor: ~t4;~q4;shaken;wrap;body(q3);~wrap;~q3;returned;"
				"|no copy constructor, defaulted: ~t5;~q5;shaken;wrap;body(q4);~wrap;~q4;returned;"
				"|constructor: ~t6;~q6;shaken;copy(t6);wrap;body(t6');~wrap;~t6';returned;"
				"|method: ~t7;~q7;shaken;copy(t7);wrap;body(t7');~wrap;~t7';returned;"
				"|static: ~t8;~q8;shaken;copy(t8);wrap;body(t8');~wrap;~t8';returned;"
				"|lambda: ~t9;~q9;shaken;copy(t9);wrap;body(t9');~wrap;~t9';returned;");
			expect_result(R"JAI(
				string LOG = "";
				class Token { string name = ""; Token() {} Token(string n) { name = n; }
					Token(const Token& o) { name = o.name + "'"; LOG = LOG + "copy(" + o.name + ");"; }
					~Token() { LOG = LOG + "~" + name + ";"; } }
				class Wrap { int v = 0; Wrap(int a) { v = a; LOG = LOG + "wrap;"; } ~Wrap() { LOG = LOG + "~wrap;"; } }
				class Box { Token t = Token("t0"); }
				Box BOX = Box();
				array<Token> ARR = [Token("e0")];
				function three(Wrap w, Token a, Token b) { LOG = LOG + "body(" + a.name + "," + b.name + ");"; }
				function arrays(Wrap w, array<Token> xs) { LOG = LOG + "body(" + xs[0].name + ");"; }
				function two_tokens(Token a, Token b) { LOG = LOG + "body(" + a.name + "," + b.name + ");"; }
				function quiet() -> int { LOG = LOG + "quiet;"; return 7; }
				function mark(string label) { LOG = LOG + "|" + label + ": "; }
				LOG = "";
				mark("storage and a temporary after a conversion"); three(7, BOX.t, Token("fresh")); LOG = LOG + "returned;";
				mark("an array after a conversion"); arrays(7, ARR); LOG = LOG + "returned;";
				mark("two storage arguments"); two_tokens(BOX.t, BOX.t); LOG = LOG + "returned;";
				mark("a temporary and storage"); two_tokens(Token("fresh"), BOX.t); LOG = LOG + "returned;";
				LOG;
			)JAI",
				"|storage and a temporary after a conversion: wrap;copy(t0);body(t0',fresh);~fresh;~t0';~wrap;returned;"
				"|an array after a conversion: wrap;copy(e0);body(e0');~e0';~wrap;returned;"
				"|two storage arguments: copy(t0);copy(t0);body(t0',t0');~t0';~t0';returned;"
				"|a temporary and storage: copy(t0);body(fresh,t0');~t0';~fresh;returned;");
		});
		// A temporary a part of which a T& parameter binds lives to the end of the statement (C++ [class.temporary]); one a by-value parameter reads dies with
		// that read
		test("a_part_of_a_temporary_reaches_a_reference_parameter", [this]() {
			expect_result(R"JAI(
				string LOG = "";
				class P {
					int a = 1; int n = 0; string s = "one"; array<int> xs = [5, 6];
					P() {} P(int k) { n = k; a = k; }
					~P() { if (n != 0) { LOG += `~${n};`; } }
				}
				class Q { P p = P(7); array<P> ps = [P(8)]; }
				class H {
					array<P> c = [P(), P()]; map<string, P> m = {{"k", P()}}; Q q = Q();
					array<P> all() { return c; } map<string, P> named() { return m; } Q whole() { return q; } auto some() { return c; } var any() { return c; }
				}
				array<P> two() { return [P(1), P(2)]; } map<string, P> named() { return {{"k", P(4)}}; } Q whole() { return Q(); } array<array<P>> rows() { return [[P(3)]]; }
				int read(const int& v) { LOG += "read;"; return v; }
				int only_read(int& v) { LOG += "only_read;"; return v; }
				int taken(int v) { LOG += "taken;"; return v; }
				string louder(string& v) { v += "!"; return v; }
				int k = 0; H w; auto lam = [](const int& v) { return v; }; function f = read;
				class T { int got = 0; T() {} T(const int& v) { got = v; } int m(const int& v) { return v; } static int s(int& v) { return v; } }
				T t;
				LOG = "";
				LOG += `|element: `; LOG += `=${read(two()[0].a)}`;
				LOG += `|element, computed: `; LOG += `=${read(two()[k + 1].a)}`;
				LOG += `|entry: `; LOG += `=${read(named()["k"].a)}`;
				LOG += `|field of a field: `; LOG += `=${read(whole().p.a)}`;
				LOG += `|element of a row: `; LOG += `=${read(rows()[0][0].a)}`;
				LOG += `|T&: `; LOG += `=${only_read(two()[1].a)}`;
				LOG += `|by value: `; LOG += `=${taken(two()[0].a)}`;
				LOG += `|element of a field: `; LOG += `=${read(two()[0].xs[1])}`;
				LOG += "|";
				for (int i = 0; i < 2; ++i) {
					LOG += `${read(w.all()[1].a)} ${only_read(w.all()[k].a)} ${read(w.named()["k"].a)} ${read(w.whole().p.a)} ${read(w.whole().ps[0].a)} ${read(w.some()[0].a)} ${read(w.any()[0].a)} `;
					LOG += `${louder(w.all()[0].s)} ${louder(w.all()[k + 1].s)} ${louder(w.named()["k"].s)} ${w.c[0].s} `;
					LOG += `${lam(w.all()[0].a)} ${f(w.all()[0].a)} ${T(w.all()[0].a).got} ${t.m(w.all()[0].a)} ${T::s(w.all()[0].a)};`;
				}
				int through(H& h) { int s = 0; for (int i = 0; i < 3; ++i) { s += read(h.all()[i % 2].a) + only_read(h.named()["k"].a); } return s; }
				LOG = LOG + `${through(w)} ${through(w)}`;
				LOG;
			)JAI",
				"|element: read;=1~2;~1;"
				"|element, computed: read;=2~2;~1;"
				"|entry: read;=4~4;"
				"|field of a field: read;=7~8;~7;"
				"|element of a row: read;=3~3;"
				"|T&: only_read;=2~2;~1;"
				"|by value: taken;=1~2;~1;"
				"|element of a field: read;=6~2;~1;"
				"|read;only_read;read;read;read;read;read;1 1 1 7 8 1 1 ~8;~7;~8;~7;one! one! one! one read;1 1 1 1 1;read;only_read;read;read;read;read;read;1 1 1 7 8 1 1 ~8;~7;~8;~7;"
				"one! one! one! one read;1 1 1 1 1;6 6");
		});
		test("a_temporary_a_part_of_which_a_reference_parameter_binds_outlives_the_call", [this]() {
			expect_result(R"JAI(
				string LOG = "";
				class P { int a = 1; int n = 0; P() {} P(int k) { n = k; a = k; } P& self() { return this; } ~P() { if (n != 0) { LOG += `~${n};`; } } }
				class Q { P p = P(7); P o = P(8); Q& self() { return this; } }
				Q whole() { return Q(); } P one(int k) { return P(k); } array<P> two() { return [P(1), P(2)]; }
				int read(const int& v) { LOG += "read;"; return v; }
				int sum(const int& x, int y, const int& z) { LOG += "sum;"; return x * 100 + y * 10 + z; }
				int mixed(int v, const int& r) { LOG += "mixed;"; return v * 10 + r; }
				int named(const P& p) { LOG += "named;"; return p.a; }
				int rests(const int& v, int w = 3) { LOG += "rests;"; return v + w; }
				int pick(int v) { LOG += "int;"; return v; } int pick(string s) { return 0; } int pick(const int& v, int w) { LOG += "two;"; return v + w; }
				class T { int got = 0; T() {} T(const int& v) { LOG += "made;"; got = v; } int m(const int& v) { LOG += "m;"; return v; } static int s(const int& v) { LOG += "s;"; return v; } }
				class U : T { U() : T(one(5).a) { LOG += "body;"; } U(int k) : this(one(k).a, 1) { LOG += "body;"; } U(const int& v, int w) { LOG += "to;"; got = v + w; } }
				T t; auto lam = [](const int& v) { LOG += "lam;"; return v; };
				namespace N { int read(const int& v) { LOG += "N;"; return v; } }
				void row(string name, int v) { LOG += `${name}=${v};`; }
				void rows() {
					LOG = ""; row("constructor", (new T(one(1).a))->got);
					row("called", T(one(2).a).got);
					T made(one(3).a); row("declared", made.got);
					row("method", t.m(one(4).a));
					row("static", T::s(one(5).a));
					row("lambda", lam(one(6).a));
					row("namespace", N::read(one(1).a));
					U u; row("base", u.got);
					U d(4); row("delegated", d.got);
					row("three", sum(one(1).a, one(2).a, one(3).a));
					row("a value beside", mixed(one(1).a, one(2).a));
					row("an object", named(whole().p));
					row("a default", rests(one(1).a));
					row("overloads", pick(one(1).a, 1));
					row("by value", pick(one(1).a));
					row("nested", read(one(read(one(1).a) + 1).a));
					if (read(one(1).a) == 1 && read(one(2).a) == 2) { LOG += "branch;"; }
					int n = 0; for (int i = 0; i < read(one(2).a); ++i) { n += i; LOG += "pass;"; }
					row("loop", n);
					auto inner = []() { return read(one(9).a); }; row("returned", inner());
					try { read(one(1).a) + read(two()[5].a); } catch (e) { LOG += "caught;"; }
				}
				rows(); string first = LOG; rows(); first == LOG ? LOG : "first " + first + " then " + LOG;
			)JAI",
				"made;constructor=1;~1;made;called=2;~2;made;~3;declared=3;m;method=4;~4;s;static=5;~5;lam;lambda=6;~6;N;namespace=1;~1;made;~5;body;base=5;to;~4;body;delegated=5;"
				"sum;three=123;~3;~2;~1;mixed;a value beside=12;~2;~1;named;an object=7;~8;~7;rests;a default=4;~1;two;overloads=2;~1;int;by value=1;~1;read;read;nested=2;~2;~1;"
				"read;read;~2;~1;branch;read;~2;pass;read;~2;pass;read;~2;loop=1;read;~9;returned=9;read;~2;~1;~1;caught;");
		});

		// share() gives a handle of its own, a temporary: what the callee does to every other holder leaves its parameter the object, counted once
		// for the temporary, on every form of call. A T& result is the variable itself. A compound's temporary ends after the operator's result
		test("a_returned_handle_keeps_its_object_through_the_call", [this]() {
			expect_result(R"JAI(
				string LOG = "";
				class P { int n = 5; ~P() { LOG += "~;"; } }
				class R { ~R() { LOG += "~R;"; } }
				shared_ptr<P> gone; weak_ptr<P> seen;
				shared_ptr<P> share() { return gone; }
				shared_ptr<P>& stands() { return gone; }
				void drop() { gone = null; LOG += "drop;"; }
				int rest() { LOG += "rest;"; return 0; }
				int count() { if (auto h = seen.lock()) { return int(h.use_count()) - 1; } return 0; }
				int read(const P& o) { drop(); return o.n; }
				int taken(P& o) { drop(); return o.n; }
				int counted(const P& o) { return count(); }
				int both(const P& a, P& b) { drop(); return a.n * 10 + b.n; }
				int on(const P& o) { return read(o); }
				class T {
					int got = 0;
					T() {}
					T(const P& o) { got = count() * 10; drop(); got += o.n; }
					int m(const P& o) { drop(); return o.n; }
					int w(P& o) { drop(); return o.n; }
					int c(const P& o) { return count(); }
					static int s(const P& o) { drop(); return o.n; }
					int operator+(const P& o) { drop(); return o.n; }
					int operator-(P& o) { drop(); return o.n; }
					int operator*(const P& o) { return count(); }
					int operator[](const P& o) { int c = count(); drop(); return c * 10 + o.n; }
					int operator()(const P& o) { int c = count(); drop(); return c * 10 + o.n; }
					R operator+=(const P& o) { drop(); got = o.n; return R(); }
					void operator-=(P& o) { drop(); got = o.n; }
					void operator*=(const P& o) { got = count(); }
				}
				class U : T { U() : T(share()) {} }
				class H { T t; }
				T t; H h; array<T> ts = [T()];
				string row(string name, function<int()> f) {
					string first = ""; string others = "";
					for (int k = 0; k < 5; ++k) {
						gone = make_shared<P>(); seen = gone; LOG = ""; string answer = "";
						try { answer = to_string(f()); } catch (e) { answer = to_string(e); }
						if (k == 0) { first = `${answer};${LOG}`; } else if (`${answer};${LOG}` != first) { others += ` not ${answer};${LOG}`; }
					}
					return `${name}=${first}${others}|`;
				}
				string s = "";
				s += row("function", []() { return read(share()) + rest(); });
				s += row("T&", []() { return taken(share()) + rest(); });
				s += row("method", []() { return t.m(share()) + rest(); });
				s += row("method T&", []() { return t.w(share()) + rest(); });
				s += row("static", []() { return T::s(share()) + rest(); });
				s += row("constructor", []() { return T(share()).got + rest(); });
				s += row("declared", []() { T made(share()); return made.got + rest(); });
				s += row("new", []() { return (new T(share()))->got + rest(); });
				s += row("base", []() { U u; return u.got + rest(); });
				s += row("+", []() { return (t + share()) + rest(); });
				s += row("- T&", []() { return (t - share()) + rest(); });
				s += row("[]", []() { return t[share()] + rest(); });
				s += row("()", []() { return t(share()) + rest(); });
				s += row("+=", []() { t += share(); return t.got + rest(); });
				s += row("-= T&", []() { t -= share(); return t.got + rest(); });
				s += row("field +=", []() { h.t += share(); return h.t.got + rest(); });
				s += row("element +=", []() { ts[0] += share(); return ts[0].got + rest(); });
				s += row("in a var", []() { var f = read; return f(share()) + rest(); });
				s += row("lambda", []() { auto f = [](const P& o) { drop(); return o.n; }; return f(share()) + rest(); });
				s += row("callback", []() { return array::map([1], [](int i) { return read(share()); })[0] + rest(); });
				s += row("two", []() { return both(share(), share()) + rest(); });
				s += row("handed on", []() { return on(share()) + rest(); });
				s += row("conditional", []() { return read(t.got > -100 ? share() : make_shared<P>()) + rest(); });
				s += row("counted", []() { return counted(share()) * 100 + t.c(share()) * 10 + t * share(); });
				s += row("counted *=", []() { t *= share(); int a = t.got; h.t *= share(); ts[0] *= share(); return a * 100 + h.t.got * 10 + ts[0].got; });
				s += "a T& result: ";
				s += row("function", []() { return read(stands()) + rest(); });
				s += row("method", []() { return t.m(stands()) + rest(); });
				s += row("constructor", []() { return T(stands()).got + rest(); });
				s += row("+", []() { return (t + stands()) + rest(); });
				s += row("+=", []() { t += stands(); return t.got + rest(); });
				s += row("counted", []() { return counted(stands()) * 100 + t.c(stands()) * 10 + t * stands(); });
				s += row("counted *=", []() { t *= stands(); int a = t.got; h.t *= stands(); ts[0] *= stands(); return a * 100 + h.t.got * 10 + ts[0].got; });
				s;
			)JAI",
				"function=5;drop;~;rest;|T&=5;drop;~;rest;|method=5;drop;~;rest;|method T&=5;drop;~;rest;|static=5;drop;~;rest;|constructor=25;drop;~;rest;|"
				"declared=25;drop;~;rest;|new=25;drop;~;rest;|base=25;drop;~;rest;|+=5;drop;~;rest;|- T&=5;drop;~;rest;|[]=25;drop;~;rest;|()=25;drop;~;rest;|"
				"+==5;drop;~R;~;rest;|-= T&=5;drop;~;rest;|field +==5;drop;~R;~;rest;|element +==5;drop;~R;~;rest;|in a var=5;drop;~;rest;|lambda=5;drop;~;rest;|"
				"callback=5;drop;~;rest;|two=55;drop;~;rest;|handed on=5;drop;~;rest;|conditional=5;drop;~;rest;|counted=222;|counted *==222;|"
				"a T& result: function=Reference to a destroyed object;~;drop;|method=Reference to a destroyed object;~;drop;|"
				"constructor=Reference to a destroyed object;~;drop;|+=Reference to a destroyed object;~;drop;|+==Reference to a destroyed object;~;drop;|counted=111;|"
				"counted *==111;|");
		});

		test("a_subscripts_temporary_is_its_by_value_parameter", [this]() {
			expect_result(R"JAI(
				int copies = 0;
				class P { int n = 5; P() {} P(const P& o) { ++copies; n = o.n; } }
				P make() { P p; return p; }
				class T { int operator[](P o) { return o.n; } int operator()(P o) { return o.n; } int m(P o) { return o.n; } }
				int run() { T t; P p; int n = 0; for (int i = 0; i < 4; ++i) { n += t[make()] + t(make()) + t.m(make()); } int made = copies; n += t[p]; return made * 100 + copies * 10 + n; }
				to_string(run());
			)JAI", "75");
		});

		// a handle a T& names, a handle's object, a class value and a var's, each replaced by the argument behind it: every turn reads what the variable holds then
		test("a_reference_over_a_variable_a_later_argument_replaces_reads_what_it_holds_at_the_call", [this]() {
			const std::pair<const char*, const char*> kinds[] = { {"shared_ptr<V>&", "gh"}, {"V&", "gh"}, {"V&", "gv"}, {"V&", "held"}, {"V&", "value"} };
			const std::string variables = "V gv = V(-2); shared_ptr<V> gh = make_shared<V>(-3); var held = make_shared<V>(-4); var value = V(-5); ";
			const std::string replaces = "gv = V(k); gh = make_shared<V>(k); held = make_shared<V>(k); value = V(k); return k; }";
			for (const auto& [parameter, variable] : kinds) {
				for (const char* const constant : {"", "const "}) {
					for (const char* const keeps : {"kept.push(gh); kept.push(held); ", ""}) {   // without it nothing else holds the object from before
						for (const char* const call : {"first", "m.first"}) {
							for (const bool made : {false, true}) {   // a class value returned
								const std::string first = std::string(made ? "V" : "int") + " first(" + constant + parameter + " v, int k) { return " + (made ? "V(v.x)" : "v.x") + "; }";
								const std::string loop = std::string("M m; string s = \"\"; for (int k = 0; k < 6; ++k) { ") + (made ? "V r" : "int r") + " = " + call + "(" + variable + ", renew(k)); s += `${" +
								                         (made ? "r.x" : "r") + "} `; } return s; } run();";
								const std::string text = "class V { int x = -1; V() {} V(int v) { x = v; } } array<var> kept; " + first + " class M { " + first + " } ";
								expect_result(text + variables + "int renew(int k) { " + keeps + replaces + " string run() { " + loop, "0 1 2 3 4 5 ");
								expect_result(text + "string run() { " + variables + "auto renew = [&](int k) -> int { " + keeps + replaces + "; " + loop, "0 1 2 3 4 5 ");
							}
						}
					}
				}
			}
		});

		test("an_array_a_later_argument_replaces_is_the_one_its_variable_holds_at_the_call", [this]() {
			for (const char* const constant : {"", "const "}) {
				const std::string takers = std::string("int reads(") + constant + "array<int>& p, int k) { return p[0]; } int passes(" + constant + "array<int>& p, int k) { return reads(p, 3); } ";
				const std::string text = takers + "class M { " + takers + "} int put(array<int>& p, int k) { p = [k]; return k; } array<int> held = [-2]; int renew(int k) { held = [k]; return k; } ";
				for (const char* const call : {"passes", "m.passes", "reads"}) {
					const auto turns = [call](const char* variable, const char* later) {
						return std::string("M m; string s = \"\"; for (int k = 0; k < 6; ++k) { s += `${") + call + "(" + variable + ", " + later + ")} `; } return s; } ";
					};
					expect_result(text + "string run() { array<int> a = [-1]; " + turns("a", "put(a, k)") + "run();", "0 1 2 3 4 5 ");
					expect_result(text + "string run() { array<int> a = [-1]; auto again = [&a](int k) -> int { a = [k]; return k; }; " + turns("a", "again(k)") + "run();", "0 1 2 3 4 5 ");
					expect_result(text + "string run() { " + turns("held", "renew(k)") + "run();", "0 1 2 3 4 5 ");
					expect_result(text + "string over(array<int>& a) { " + turns("a", "put(a, k)") + "array<int> b = [-1]; over(b);", "0 1 2 3 4 5 ");
				}
			}
		});

		test("an_element_given_to_an_overloaded_method_is_what_stands_there_at_the_call", [this]() {
			const std::tuple<const char*, const char*, const char*, const char*> kinds[] = { {"int", "-1", "k", "p"}, {"V", "V(-1)", "V(k)", "p.x"}, {"array<int>", "[-1]", "[k]", "p[0]"} };
			for (const auto& [type, before, after, read] : kinds) {
				for (const char* const constant : {"", "const "}) {
					const std::string text = std::string("class V { int x = 0; V() {} V(int v) { x = v; } } class Z { } class H { ") + type + " f = " + before + "; } class M { int o(" + constant + type + "& p, int k) { return " + read +
					                         "; } int o(Z p, int k) { return -9; } int own(array<H>& hs, int k) { return o(hs[k % 2].f, put(hs[k % 2].f, k)); } } int put(" + type + "& p, int k) { p = " + after + "; return k; } ";
					const auto run = [&text](const std::string& holds, const std::string& call) {
						return text + "string run() { M m; " + holds + " string s = \"\"; for (int k = 0; k < 6; ++k) { s += `${" + call + "} `; } return s; } run();";
					};
					expect_result(run(std::string("array<") + type + "> as = [" + before + ", " + before + "];", "m.o(as[k % 2], put(as[k % 2], k))"), "0 1 2 3 4 5 ");
					expect_result(run("array<H> hs = [H(), H()];", "m.o(hs[k % 2].f, put(hs[k % 2].f, k))"), "0 1 2 3 4 5 ");
					expect_result(run("array<H> hs = [H(), H()];", "m.own(hs, k)"), "0 1 2 3 4 5 ");
				}
			}
		});

		test("a_handle_from_an_element_is_its_parameters_type", [this]() {
			expect_result(R"JAI(
				class A { int n = 0; A() {} A(int v) { n = v; } }
				class B : A { B() {} B(int v) : A(v) {} }
				class H { shared_ptr<B> f = make_shared<B>(3); }
				string f(shared_ptr<A> x) { x = make_shared<A>(x.n + 1); return `${x.n}`; }
				class P { string m(shared_ptr<A> x) { x = make_shared<A>(x.n + 1); return `${x.n}`; } }
				string calls() {
					string s = "";
					shared_ptr<B> l = make_shared<B>(3); var v = l; H h; P p; shared_ptr<B>& r = l;
					array<shared_ptr<B>> as = [l]; array<var> vs = [l]; map<string, shared_ptr<B>> m = {"a": l}; map<string, var> mv = {"a": l};
					for (int i = 0; i < 3; ++i) {
						s += f(l) + f(v) + f(h.f) + f(r) + f(as[0]) + f(as[i % 1]) + f(vs[0]) + f(m["a"]) + f(mv["a"]) + f(make_shared<B>(3)) + " ";
						s += p.m(l) + p.m(v) + p.m(h.f) + p.m(r) + p.m(as[0]) + p.m(as[i % 1]) + p.m(vs[0]) + p.m(m["a"]) + p.m(mv["a"]) + p.m(make_shared<B>(3)) + " ";
					}
					return s + `${as[0].n}${m["a"].n}${l.n}`;
				}
				calls();
			)JAI", "4444444444 4444444444 4444444444 4444444444 4444444444 4444444444 333");
		});
	}
};

}

using argument_lifetime_tests = jai::foundry::tests::argument_lifetime_tests;
FOUNDRY_REGISTER(argument_lifetime_tests)
