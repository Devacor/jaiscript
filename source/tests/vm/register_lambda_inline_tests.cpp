#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <map>
#include <string>
#include <vector>

// A lambda's body as its converted form runs it: the kinds and marks the checker left on it, the entry that makes no environment
// for the object it captured, and the leaf a call through the local that holds it runs
namespace jai::foundry::tests {
class register_lambda_inline_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_lambda_inline_tests() : suite("Register Lambda Leaves") {}

	void forge_tests() override {
		test("a_converted_body_keeps_the_kinds_the_checker_gave_it", [this]() {
			const outcome ran = agree({R"(
				class C { int n = 3; float r = 0.5; function<int(int)> held; function<float(float)> scaled;
					void hold() { int z = 2; held = [this, z](int a) { return a * n + z; }; }
					void scale() { float z = 2.0; scaled = [this, z](float a) { return a * r + z; }; }
					int ints(int k) { int s = 0; for (int i = 0; i < k; ++i) { s += held(i); } return s; }
					float floats(int k) { float s = 0.0; for (int i = 0; i < k; ++i) { s += scaled(1.0); } return s; }
				}
				C c; c.hold(); c.scale();
				`${c.ints(5)} ${c.floats(4)}`;
			)"});
			const std::string& body = ran.listings.at("<lambda>");
			check_true(body.find("THIS_GET_K ") != std::string::npos, "a field of a known kind is read as one: " + body);
			check_true(body.find("MUL_II ") != std::string::npos && body.find("MUL_FF ") != std::string::npos, "two known numbers multiply as such: " + body);
			check_eq(0ull, ran.exits, "every prediction was right");
		});

		test("an_auto_parameter_given_an_argument_of_no_known_type_is_a_var_in_a_lambda_with_captures", [this]() {
			const outcome ran = agree({R"(
				string taken(auto x) { x = "text"; return x; }
				string run() {
					int k = 1; var v = 5;
					auto plain = [](var w) { return taken(w + 1); };
					auto copies = [k](var w) { return taken(w + k); };
					auto shares = [&k](var w) { return taken(w + k); };
					return `${taken(v + 1)} ${plain(v)} ${copies(v)} ${shares(v)}`;
				}
				run();
			)"});
			check_eq(std::string("text text text text"), ran.answers[0]);
		});

		test("a_closure_over_this_and_a_local_names_what_a_method_names_wherever_it_is_called_from", [this]() {
			for (const char* head : heads) {
			const outcome ran = agree(spelled({R"(
				int n = 100; int outside(int a) { return a + n; }
				int each(function<int(int)> f, int k) { int s = 0; for (int i = 0; i < k; ++i) { s = s * 7 % 1000 + f(i); } return s; }
				class Base { int low = 4; int z; private: int hidden = 9; public: int bare() { int z = 1; auto f = [HOLD](int a) { return a + hidden + low + z; }; return each(f, 3); } }
				class C : Base {
					int n = 3; static int made = 0; array<int> xs = [5, 1, 4, 2, 3]; function<int(int)> held; private: int secret = 11; int own(int a) { return a + secret; } public:
					int fields() { int z = 2; return each([HOLD](int a) { n += a; this.n += z; return n + low; }, 4); }
					int calls() { int z = 2; return each([HOLD](int a) { return own(a) + this.own(z) + outside(a) + super::bare(); }, 3); }
					int statics() { int z = 2; return each([HOLD](int a) { made += z; C::made += 1; return made + n; }, 3); }
					int nested() { int z = 2; return each([HOLD](int a) { auto g = [this, a](int b) { return b * n + a + secret; }; return g(z) + g(a); }, 3); }
					int names_global() { int z = 2; return each([HOLD](int a) { return ::n + n + z; }, 2); }
					void hold() { int z = 2; held = [HOLD](int a) { n += z; return a * n; }; }
					int field(int k) { int s = 0; for (int i = 0; i < k; ++i) { s += held(i); } return s; }
					int same() { int z = 1; auto f = [HOLD]() { return this; }; return f().n + z; }
					string walk() { int z = 2; int seen = 0; auto f = [HOLD, &seen](int a) { seen += a * z + n; }; xs.for_each(f); xs.for_each(f); return `${seen}`; }
					string built() { int z = 2; auto up = [HOLD](int a) { return a * z + n; }; auto by = [HOLD](int a, int b) { return (a + n) % (z + 1) < (b + n) % (z + 1); }; return `${array::map(xs, up)} ${array::sort(xs, by)}`; }
					string inner() { int z = 2; string r = ""; xs.for_each([HOLD, &r](int a) { if (a > 3) { xs.for_each([this, a, &r](int b) { if (b < n) { r += `${a}${b} `; } }); } }); return r; }
				}
				class Other { int n = 1000; int low = 2000; int use(function<int(int)> f) { int r = f(1); return r + n; } }
				C c; c.hold(); C d = c; d.n = 50; Other o;
				`${c.fields()} ${c.calls()} ${c.statics()} ${c.nested()} ${c.names_global()} ${c.field(4)} ${c.held(2)} ${d.field(3)} ${c.n} ${d.n} ${c.same()} ${c.walk()} ${c.built()} ${c.inner()} ${o.use(c.held)} ${o.use(d.held)}`;
			)"}, head));
			check_true(ran.answers[0].rfind("raised: ", 0) != 0, std::string(head) + ", the program runs: " + ran.answers[0]);
			}
		});

		test("a_default_of_a_closure_over_this_reads_the_object", [this]() {
			for (const char* head : heads) { agree(spelled({R"(
				int n = 100; int outside(int a) { return a + n; }
				int each(function<int(int)> f, int k) { int s = 0; for (int i = 0; i < k; ++i) { s = s * 7 % 1000 + f(i); } return s; }
				class Base { int low = 4; int z; }
				class C : Base {
					int n = 3; static int made = 5; array<int> xs = [5, 1, 4]; private: int secret = 11; int own(int a) { return a + secret; } public:
					string all() {
						int z = 2;
						auto f = [HOLD](int a, int b = n) { return a * z + b; }; auto g = [HOLD](int a, int b = own(1)) { return a * z + b + n; };
						auto h = [HOLD](int a, int b = this.n + made) { n += 1; return a * z + b; }; auto k = [HOLD](int a, int b = outside(low)) { return a * z + b; };
						string r = `${f(1)} ${f(1, 2)} ${g(1)} ${h(1)} ${h(1)} ${k(1)} `;
						return r + `${each(f, 3)} ${each(g, 3)} ${each(h, 3)} ${array::map(xs, f)} ${array::map(xs, g)} ${array::map(xs, h)} ${n}`;
					}
				}
				C c;
				c.all();
			)"}, head)); }
		});

		test("a_builtin_calls_a_closure_over_this_through_its_door", [this]() {
			const std::string source = R"(
				class C { int n = 3; int z; int go(array<int>& xs) { int z = 2; int t = 0; xs.for_each([HOLD, &t](int a) { t += a * n + z; }); return t; } }
				C c; array<int> xs = [1, 2, 3, 4];
				c.go(xs);
			)";
			for (const char* head : heads) { for (const int way : {-1, static_cast<int>(loops::never)}) {
				const outcome ran = run(spelled({source}, head), way);
				check_eq(std::string("38"), ran.answers[0]);
				check_eq(4ull, ran.doors, std::string(head) + ", every call took the door, way " + std::to_string(way));
			} }
		});

		test("a_closure_over_this_leaves_the_caller_as_it_found_it_when_it_raises", [this]() {
			for (const char* head : heads) { agree(spelled({R"(
				class C { int n = 3; int z; array<int> xs = [1, 2, 3];
					int once(function<int(int)> f, int a) { try { return f(a); } catch (var e) { return -n; } }
					string run() { int z = 1; auto f = [HOLD](int a) { if (a > 1) { throw "no"; } return a + n + z; }; string r = "";
						for (int i = 0; i < 4; ++i) { r += `${once(f, i)} ${n} `; }
						try { xs.for_each([HOLD](int a) { n += z; if (a == 2) { throw "stop"; } }); } catch (var e) { r += `${n} `; }
						xs.for_each([HOLD](int a) { n += z; }); return r + `${n}`; }
				}
				C c;
				`${c.run()} ${c.n}`;
			)"}, head)); }
		});

		test("a_reload_of_the_class_reaches_the_closures_its_objects_hold", [this]() {
			for (const char* head : heads) { agree(spelled({
				R"(class C { int a = 1; int z; int n = 3; function<int(int)> held; void hold() { int z = 2; held = [HOLD](int x) { return x + n + z; }; } int go(int k) { int s = 0; for (int i = 0; i < k; ++i) { s += held(i); } return s; } }
				C c; c.hold(); array<int> xs = [1, 2];
				`${c.go(3)} ${c.held(1)} ${array::map(xs, c.held)}`;)",
				R"(class C { float early = 0.5; int n = 3; int z; int a = 1; function<int(int)> held; void hold() { int z = 20; held = [HOLD](int x) { return x + n + z; }; } int go(int k) { int s = 0; for (int i = 0; i < k; ++i) { s += held(i); } return s; } }
				c.n = 7;
				`${c.go(3)} ${c.held(1)} ${array::map(xs, c.held)}`;)",
				R"(c.hold();
				`${c.go(3)} ${c.held(1)} ${array::map(xs, c.held)}`;)"}, head)); }
		});

		test("the_object_a_closure_held_last_ends_when_the_closure_does", [this]() {
			for (const char* head : heads) { agree(spelled({R"(
				string log = "";
				class D { string s = ""; D(string t) { s = t; } ~D() { log += `~${s} `; } }
				class C { int n = 3; int z; string s = ""; C(string t) { s = t; } ~C() { log += `~${s} `; } function<int(int)> with(int y) { int z = y; D d = D("d" + s); return [HOLD, d](int a) { D in = D("in"); return a + n + z; }; } }
				int once(function<int(int)> f, int a) { int r = f(a); log += "back "; return r; }
				function<int(int)> made(string t) { shared_ptr<C> c = make_shared<C>(t); return c->with(2); }
				void run() {
					log += `${once(made("a"), 1)} `; log += `${made("b")(1)} `;
					{ auto f = made("c"); f(1); f = made("d"); log += "swapped "; f(2); } log += "end";
					array<int> xs = [1, 2]; xs.for_each(made("e"));
				}
				run();
				log;
			)"}, head)); }
		});

		test("a_closure_over_this_is_called_from_outside_as_from_the_script", [this]() {
			for (const char* head : heads) { for (int way = -2; way < 3; ++way) {
				auto e = make(way);
				e->execute(spelled({R"(int n = 100; class C { int n = 3; int z; private: int own = 5; public: function<int(int)> held; void hold() { int z = 2; held = [HOLD](int a) { n += 1; return a * z + n + own; }; } } C c; c.hold(); auto f = c.held;)"}, head).front());
				const auto held = e->get_variable("f").as_function();
				check_eq(int64_t{15}, held({e->make_value(int64_t{3})}).value().as_int(), "way " + std::to_string(way));
				check_eq(int64_t{16}, held({e->make_value(int64_t{3})}).value().as_int(), "way " + std::to_string(way));
				check_eq(int64_t{5}, e->execute("c.n").as_int(), "way " + std::to_string(way));
			} }
		});

		test("a_closure_that_names_a_field_holds_the_object_in_every_spelling", [this]() {
			const outcome ran = agree({R"(
				int g = 100; int bump(int x) { return x + g; }
				namespace N { int d = 7; int nf(int x) { return x * d; } }
				class B { int low = 5; static int count = 0; const int K = 9; int bm(int x) { return x + low; } int vm(int x) { return x + 1; } static int sm(int x) { return x + count; } private: int hid = 6; int own(int x) { return x * hid; } public: auto open() { return [&](int i) { return own(i) + hid; }; } }
				class C : B {
					int k = 1; float f = 0.5; string s = "s"; array<int> xs = [1, 2, 3]; function<int(int)> made = [this](int i) { return i + k; };
					override int vm(int x) { return x + 1000; }
					auto writes() { return [&](int i) { k += i; f += 1; s += "x"; xs.push(i); return k; }; }
					auto writes2() { return [=](int i) { k += i; f += 1; s += "y"; xs.push(i); return k; }; }
					auto writes3() { return [this](int i) { k += i; f += 1; s += "z"; xs.push(i); return k; }; }
					auto calls() { return [&](int i) { return bm(i) + vm(i) + sm(i) + bump(i) + N::nf(i); }; }
					auto calls2() { return [=](int i) { return this.bm(i) + this.vm(i) + B::sm(i) + bump(i) + N::d + K; }; }
					auto statics() { return [&](int i) { count += i; return count; }; }
					auto statics2() { return [this](int i) { count += i; return count; }; }
					auto statics3() { return [=](int i) { C::count += i; return C::count + k; }; }
					auto shadow(int k) { return [&](int i) { k += i; return k * 100 + this.k; }; }
					auto shadow2(int k) { return [=](int i) { return k * 100 + this.k + i; }; }
					auto nested() { int z = 2; return [&](int i) { auto in = [&](int j) { return j + k + z; }; return in(i) + k; }; }
					auto nested2() { return [=](int i) { auto in = [=](int j) { return j + k; }; return in(i) + k; }; }
					auto nested3() { return [this](int i) { auto in = [this](int j) { k += j; return k; }; return in(i) + k; }; }
					auto itself() { return [this]() { return this; }; }
					int recursive() { function<int(int)> r; r = [&](int i) { return i <= 0 ? k : 1 + r(i - 1); }; return r(3); }
					auto left_out() { return [&](int i = 5) { return i + k; }; }
					auto throws() { return [&](int i) { if (i > 2) { throw `bad ${k}`; } return k; }; }
					int walks() { int t = 0; xs.for_each([&](int x) { t += x * k; }); xs.for_each([this](int x) { k += x; }); xs.for_each([=](int x) { low += x; }); return t * 1000 + k + low; }
					auto held(shared_ptr<C> other) { return [=](int i) { return other.k * 1000 + k + i; }; }
				}
				string many(function<int(int)> f, int n) { string r = ""; for (int i = 0; i < n; ++i) { r += `${f(i)} `; } return r; }
				string run(C& c) {
					string r = many(c.writes(), 3) + many(c.writes2(), 3) + many(c.writes3(), 3) + `${c.f} ${c.s} ${c.xs} ` + many(c.calls(), 3) + many(c.calls2(), 3) + many(c.statics(), 3) + many(c.statics2(), 3) + many(c.statics3(), 3);
					r += many(c.shadow(4), 3) + many(c.shadow2(4), 3) + many(c.nested(), 3) + many(c.nested2(), 3) + many(c.nested3(), 3) + many(c.open(), 3) + many(c.made, 3) + `${c.recursive()} ${c.itself()().k} `;
					auto d = c.left_out(); r += `${d()} ${d(1)} ${c.walks()} `; auto t = c.throws(); for (int i = 0; i < 5; ++i) { try { r += `${t(i)} `; } catch (e) { r += `<${e}> `; } }
					shared_ptr<C> other = make_shared<C>(); other.k = 8; return r + many(c.held(other), 2);
				}
				C c; string first = run(c); C copy = c; copy.k = 50;
				`${first}\n${run(copy)}\n${c.k} ${copy.k} ${B::count}`;
			)"});
			check_true(ran.answers[0].rfind("raised: ", 0) != 0, "the program runs: " + ran.answers[0]);
		});

		// the object lives exactly as long as the closures that hold it, and its end comes before the end of what the closure captured beside it
		test("a_closure_holds_its_object_until_its_own_end_in_every_spelling", [this]() {
			const outcome ran = agree({R"(
				string log = "";
				class R { string n = ""; R(string a) { n = a; } ~R() { log += `~R${n} `; } }
				class P {
					string n = ""; int k = 3; function<int(int)> cb; P(string a) { n = a; } ~P() { log += `~P${n} `; }
					function<int(int)> hold(int w) {
						shared_ptr<R> r = make_shared<R>(n + "r"); shared_ptr<R> q = make_shared<R>(n + "q");
						switch (w) {
							case 0: return [this](int i) { return i + k; };
							case 1: return [&](int i) { return i + k; };
							case 2: return [=](int i) { return i + k; };
							case 3: return [=](int i) { return i + k + (r ? 1 : 0); };
							case 4: return [&](int i) { return i + k + (r ? 1 : 0) + (q ? 1 : 0); };
							case 5: return [this, r](int i) { return i + k + (r ? 1 : 0); };
							default: return [q, this, r](int i) { return i + k + (r ? 1 : 0) + (q ? 1 : 0); };
						}
					}
					void drops_itself(int w) {
						if (w == 0) { cb = [this](int i) { cb = nullptr; log += "still " + n + " "; return i + k; }; } else { cb = [&](int i) { cb = nullptr; log += "still " + n + " "; return i + k; }; }
					}
				}
				void go(int w) {
					log += `\n${w}: `; shared_ptr<P> p = make_shared<P>(`${w}`); auto f = p.hold(w); p = nullptr; log += "handle gone ";
					log += `${f(1) + f(2)} `; { auto g = f; log += `${g(5)} `; } log += "copy gone "; f = nullptr; log += "closure gone ";
					function<int(int)> a; function<int(int)> b; { P v = P(`${w}v`); a = v.hold(w); P u = P(`${w}u`); b = u.hold(w); v.k = 10; log += "leaving "; }
					log += `left ${a(1)} ${b(1)} `; b = nullptr; log += "b gone "; a = nullptr; log += "a gone "; log += `${P(`${w}t`).hold(w)(1)} `; log += "end";
				}
				void self(int w) { { P p = P(`self${w}`); p.drops_itself(w); log += `${p.cb(4)} ${p.cb ? "set" : "unset"} `; } { shared_ptr<P> p = make_shared<P>(`selves${w}`); p.drops_itself(w); auto f = p.cb; p = nullptr; log += `${f(4)} `; } log += "left"; }
				for (int w = 0; w < 7; ++w) { go(w); go(w); }
				self(0); self(1); self(0); self(1);
				log;
			)"});
			check_true(ran.answers[0].rfind("raised: ", 0) != 0, "the program runs: " + ran.answers[0]);
		});

		test("a_closure_whose_class_drops_the_field_it_names_answers_as_a_method_does", [this]() {
			const char* const calls = R"(string tried(function f) { try { return `${f()}`; } catch (e) { return `<${e}>`; } }
				string all() { string r = ""; for (int i = 0; i < 3; ++i) { r += tried([&]() -> int { return c.held(i); }) + tried([&]() -> int { return d.held(i); }) + tried([&]() -> string { return `${array::map([1, 2], c.held)}`; }) + tried([&]() -> int { auto f = c.held; return f(i); }) + " "; } return r; })";
			for (const char* list : { "[this]", "[=]", "[&]" }) { for (const char* over : { "", "int k = 1000; " }) {
				const std::string closure = std::string(list) + "(int x) { return x + k + n; }";
				agree({
					std::string(over) + "class B { int k = 3; int n = 4; function<int(int)> held; void hold() { held = " + closure + "; } } class D : B { int own = 1; override void hold() { held = " + closure + "; } } B c; D d; c.hold(); d.hold(); " + calls + " all();",
					"class B { int n = 4; function<int(int)> held; void hold() { held = " + std::string(list) + "(int x) { return x + n; }; } }",
					"all();", "c.hold(); all();", "d.hold(); all();",
					"class B { float k = 0.5; int n = 4; function<int(int)> held; void hold() { held = " + std::string(list) + "(int x) { return x + n + 1; }; } }",
					"all();", "d.hold(); c.hold(); all();"});
			} }
		});

		// a closure over the object outlives the block, the pass and the coroutine that made it, and still reads the program's names
		test("a_closure_over_this_outlives_the_scope_it_was_written_in", [this]() {
			const outcome ran = agree({R"(
				string log = ""; int g = 5; int twice(int a) { return a * 2 + g; }
				class P { int k = 3; private: int hid = 4; public: function<int(int)> cb; ~P() { log += "~"; }
					void block(int w) { if (w == 0) { int z = 1; cb = [this](int i) { log += "a"; return i + k + twice(i) + hid; }; } else { cb = [this, w](int i) { log += "b"; return i + k + w + twice(i); }; } }
					void loop() { for (int i = 0; i < 2; ++i) { cb = [=](int j) { log += "c"; return i + j + k + twice(j); }; } }
					void nested() { if (k > 0) { cb = [&](int i) { auto in = [this](int j) { log += "d"; return j + k + twice(j); }; return in(i) + g; }; } }
					coroutine steps(int a) { if (a > 0) { cb = [this](int i) { log += "e"; return i + k + twice(i) + hid; }; } yield 1; { cb = [&](int i) { log += "f"; return i + k + twice(i) + a; }; } yield 2; }
				}
				string t(P& p) { string r = ""; for (int i = 0; i < 3; ++i) { try { r += `${p.cb(i)} `; } catch (e) { r += `<${e}> `; } } return r; }
				string run() {
					P p; p.block(0); string r = t(p); p.block(1); r += t(p); p.loop(); r += t(p); p.nested(); r += t(p);
					{ auto co = p.steps(1); for (int i = 0; i < 3; ++i) { co.next(); r += t(p); } }
					r += t(p); { auto co = p.steps(1); co.next(); } return r + t(p);
				}
				string answers = run();
				answers + log;
			)"});
			check_eq(std::string("12 15 18 9 12 15 9 12 15 13 16 19 12 15 18 9 12 15 9 12 15 9 12 15 12 15 18 aaabbbcccdddeeefffffffffeee"), ran.answers[0]);
		});

		// a closure holds its object once, as a C++ lambda holding shared_from_this() does, whether it is converted or stands on an environment
		test("a_closure_over_this_counts_its_object_once", [this]() {
			const auto ran = agree({R"(
				class P { int k = 3;
					auto alone() { return [this](int i) { return i + k; }; } auto listed(int z) { return [this, z](int i) { return i + k + z; }; } auto copies(int z) { return [=](int i) { return i + k + z; }; } auto shares() { return [&](int i) { return i + k; }; }
					auto nested(int z) { return [this, z](int i) { auto in = [this](int j) { return j + k; }; return in(i) + z; }; } auto made(int z) { return [this, y = z + 1](int i) { return i + k + y; }; } auto inner() { return [this](int i) { auto in = [&](int j) { return j + k; }; return in(i); }; }
					auto parent() { int up(int i) { return i + k; } return up; } }
				string run() {
					string r = ""; shared_ptr<P> p = make_shared<P>();
					for (int i = 0; i < 2; ++i) {
						{ auto f = p.alone(); r += `${p.use_count()}${f(1)} `; auto g = f; r += `${p.use_count()} `; } { auto f = p.listed(1); r += `${p.use_count()}${f(1)} `; } { auto f = p.copies(1); r += `${p.use_count()}${f(1)} `; } { auto f = p.shares(); r += `${p.use_count()}${f(1)} `; }
						{ auto f = p.nested(1); r += `${p.use_count()}${f(1)} `; } { auto f = p.made(1); r += `${p.use_count()}${f(1)} `; } { auto f = p.inner(); r += `${p.use_count()}${f(1)} `; } { auto f = p.parent(); r += `${p.use_count()}${f(1)} `; }
						r += `${p.use_count()};`;
					}
					return r;
				}
				run();
			)"});
			check_eq(std::string("24 2 25 25 24 25 26 24 24 1;24 2 25 25 24 25 26 24 24 1;"), ran.answers[0]);
		});

		test("a_base_closure_reads_the_receiver_it_was_made_by", [this]() {
			agree({R"(
				[[warn_mode]];
				int w = 1000; int m(int a) { return a + 7; }
				class B { int b = 1; function<int()> by_copy() { return [=]() { return w + b; }; } function<int()> by_ref() { return [&]() { return w + m(b); }; } function<int()> only() { return [=]() { return w; }; } }
				class D : B { int w = 5; int m(int a) { return a * 100; } } class E : B { int b = 2; } class F : B { private: int w = 6; }
				string go(array<shared_ptr<B>>& all, int n) {
					string r = "";
					for (int i = 0; i < n; ++i) { for (int k = 0; k < 3; ++k) { try { shared_ptr<B> o = all[(i * 3 + k) % all.size()]; auto f = k == 0 ? o.by_copy() : k == 1 ? o.by_ref() : o.only(); r += `${f()} `; } catch (e) { r += `<${e}> `; } } }
					return r;
				}
				array<shared_ptr<B>> all = [make_shared<B>(), make_shared<D>(), make_shared<E>(), make_shared<F>()];
				go(all, 12);
			)"});
		});

		test("a_call_of_a_closure_over_this_is_an_ordinary_call", [this]() {
			for (const char* head : heads) {
				const outcome ran = run(spelled({R"(
					int doubled(int a) { return a * 2; }
					class C {
						int n = 3; int z; function<int(int)> held;
						int called(int k) { int z = 2; auto f = [HOLD](int a) { return a + n + z; }; int s = 0; for (int i = 0; i < k; ++i) { s = (s + f(i)) % 1009; } return s; }
						int makes(int k) { int z = 2; int s = 0; for (int i = 0; i < k; ++i) { auto f = [HOLD](int a) { return doubled(a) + n + z; }; s = (s + f(i)) % 1009; } return s; }
						int keeps(int k) { int z = 2; held = [HOLD](int a) { n = (n + a) % 7; return a + n + z; }; int s = 0; for (int i = 0; i < k; ++i) { s = (s + held(i)) % 1009; } return s; }
					}
					C c;
					`${c.called(200)} ${c.makes(200)} ${c.keeps(200)}`;
				)"}, head), static_cast<int>(loops::never));
				check_eq(std::string("720 440 919"), ran.answers[0], head);
				check_true(ran.general < 220, std::string(head) + ": " + std::to_string(ran.general) + " of 600 calls went the general way");   // the 200 of held: no row names a function a field holds
			}
		});
	}

private:
	// the capture lists that take the object: HOLD heads them in a program, and where `this` is alone in one the local z is the field z
	static constexpr const char* heads[] = { "this, z", "this", "=", "&" };
	static std::vector<std::string> spelled(std::vector<std::string> a_steps, const std::string& a_head) {
		for (std::string& step : a_steps) {
			const auto put = [&](const std::string& a_from, const std::string& a_to) { for (size_t at = 0; (at = step.find(a_from, at)) != std::string::npos; at += a_to.size()) { step.replace(at, a_from.size(), a_to); } };
			put("HOLD", a_head);
			if (a_head == "this") { put("int z = ", "z = "); }
		}
		return a_steps;
	}

	struct outcome {
		std::vector<std::string> answers;   // each step's value or error
		std::map<std::string, std::string> listings;   // the register bodies of each name, one behind the other
		unsigned long long exits = 0;
		unsigned long long doors = 0;   // builtins' callback calls through their session's door
		unsigned long long general = 0;   // calls made the general way
	};

	// -2: the interpreter, -1: the shipped VM, else registers, their loops run that way
	static std::shared_ptr<engine> make(int a_way) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		return e;
	}

	static outcome run(const std::vector<std::string>& a_steps, int a_way) {
		auto e = make(a_way);
		outcome result;
		e->disassembly_sink([&](const std::string& a_text, const std::string&) {
			if (a_text.rfind("== reg ", 0) == 0) { result.listings[a_text.substr(7, a_text.find(" (") - 7)] += a_text; }
		});
		for (const std::string& step : a_steps) {
			try { result.answers.push_back(e->execute(step).to_string()); }
			catch (const std::exception& error) { result.answers.push_back(std::string("raised: ") + error.what()); }
		}
		if (a_way >= -1) {
			result.exits = jai::detail::engine_access::cells_counters(*e).kind_exits;
			result.doors = jai::detail::engine_access::cells_counters(*e).planned_callbacks;
			result.general = jai::detail::engine_access::cells_counters(*e).general_named_calls;
		}
		return result;
	}

	// the same answers and errors on the interpreter, the shipped VM and each way a register body's loops run; what the way with its loops in registers did
	outcome agree(const std::vector<std::string>& a_steps) {
		const outcome expected = run(a_steps, -2);
		outcome result;
		for (int way = -1; way < 3; ++way) {
			outcome ran = run(a_steps, way);
			for (size_t i = 0; i < a_steps.size(); ++i) { check_eq(expected.answers[i], ran.answers[i], "way " + std::to_string(way) + ", step " + std::to_string(i) + ": " + a_steps[i]); }
			if (way == static_cast<int>(loops::never)) { result = std::move(ran); }
		}
		return result;
	}
};
}
using register_lambda_inline_tests = jai::foundry::tests::register_lambda_inline_tests;
FOUNDRY_REGISTER(register_lambda_inline_tests)
