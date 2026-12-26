// A construction whose constructor's parameters take its arguments where they stand enters the constructor on a lean frame over the
// fresh instance, and `new T()` of a class that declares constructors enters its constructor in the loop. Every case holds the
// interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build
// carries the lever, and asks the vm's counters whether the lean entry ran.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class lean_constructor_tests : public suite {
public:
	lean_constructor_tests() : suite("Lean Constructor") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0, cell_counters* counters = nullptr) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		if (counters) { *counters = detail::engine_access::cells_counters(*e); }
		return value;
	}

	// the vm's count of constructions entered on a lean frame
	unsigned long long all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		cell_counters counted;
		check_eq(oracle, run(which::vm, script, 0, &counted), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
		return counted.lean_constructions;
	}
	// the vm's count of constructions whose constructor's stores were made with no frame
	unsigned long long all_frameless(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		cell_counters counted;
		check_eq(oracle, run(which::vm, script, 0, &counted), label + ": vm");
		cell_counters reference;
		check_eq(oracle, run(which::vm_reference, script, 0, &reference), label + ": vm-reference");
		check_eq(0ull, reference.frameless_constructions, label + ": the reference vm makes every construction on a frame");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
		return counted.frameless_constructions;
	}
	// each step executed in turn on one engine per backend (the vm again under the lever), the values joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}
	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}
	// a run started, resumed until it sleeps inside a construction, the host's redefinition executed, then the run finished on the simulated
	// clock, and a second script after it
	static std::string run_redefined_mid_construction(which w, const std::string& setup, const std::string& run_text, const std::string& redefinition,
	                                                  const std::string& after, uint32_t miss_every = 0) {
		using ns = std::chrono::nanoseconds;
		ns now = std::chrono::seconds(10);   // before the engine: its time source reads it until the engine is gone
		auto e = make_for(w, miss_every);
		e->execution_budget(0);
		e->time().source([&now] { return now; }, [&now] { return ns(1700000000000000000LL) + now; }, [&now](ns d) { now += d; });
		std::string out;
		try {
			e->execute(setup);
			script_run run = e->start(run_text);
			run.resume();
			e->execute(redefinition);
			while (!run.done()) {
				if (run.wake_at() > now) { now = run.wake_at(); }
				run.resume();
			}
			out += run.state() == script_run::status::completed ? run.result().value().to_string() : std::string("not completed");
			out += "|" + e->execute(after).to_string();
		} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	void forge_tests() override {
		test("arguments_where_they_stand_are_the_parameters", [this]() {
			// int, float, bool, char, string, var and handle parameters by new and by value; a write to the string parameter stays the
			// constructor's, the handle's holders after the loop, the result's class
			const unsigned long long lean = all(R"JAI(class Node { int id = 0; Node(int a_id) { id = a_id; } }
class Bill {
public:
	float depth = 0.0;
	int scx = 0;
	string art = "";
	bool lit = false;
	char tag = 'a';
	var extra = null;
	shared_ptr<Node> owner = null;
	int seen = 0;
	string art2 = "";
	Bill(float depth_, int scx_, string art_, bool lit_, char tag_, var extra_, shared_ptr<Node> owner_) {
		depth = depth_; scx = scx_; art = art_; lit = lit_; tag = tag_; extra = extra_; owner = owner_;
		seen = owner_.id;
		art_ += "!";
		art2 = art_;
	}
}
function main() -> string {
	shared_ptr<Node> n = make_shared<Node>(7);
	string a = "imp";
	string out = "";
	for (int i = 0; i < 3; ++i) {
		shared_ptr<Bill> b = new Bill(1.5, i, a, true, 'z', i * 2, n);
		Bill v = Bill(2.5, i + 10, a, false, 'y', "v", n);
		out += to_string(b.scx) + b.art + to_string(b.seen) + to_string(b.extra) + b.tag + to_string(v.scx) + v.art + to_string(v.seen) + v.extra + b.art2 + reflect::type_of(b) + ";";
	}
	return out + a + to_string(n.use_count());
}
main();
)JAI", "0imp70z10imp7vimp!Bill;1imp72z11imp7vimp!Bill;2imp74z12imp7vimp!Bill;imp1", "seven parameter kinds");
			check_true(lean >= 3, "the constructions by new entered lean: " + std::to_string(lean));
		});

		test("new_without_arguments_enters_the_constructor", [this]() {
			// a class that declares constructors, by new with no arguments: the body, a base's body, the destructors' order, a throw, a private
			// constructor and a missing one (their texts), an early return
			all(R"JAI([[warn_mode]];
string log = "";
class Base { int b = 1; Base() { b = 2; log += "B"; } ~Base() { log += "~B"; } }
class Plain { int a = 0; Plain() { a = 5; log += "P"; } int twice() { return a * 2; } }
class Kid : Base { int k = 0; Kid() : super() { k = b * 10; log += "K"; } ~Kid() { log += "~K"; } }
class Boom { int a = 0; Boom() { a = 1; throw "boom"; } ~Boom() { log += "~Boom"; } }
class Hidden { int a = 0; private: Hidden() { a = 1; } public: static shared_ptr<Hidden> make() { return new Hidden(); } }
class Needs { int a = 0; Needs(int v) { a = v; } }
class Early { int a = 0; Early() { a = 1; if (a == 1) { return; } a = 2; } }
function main() -> string {
	shared_ptr<Plain> p = new Plain();
	string out = to_string(p.a) + to_string(p.twice()) + reflect::type_of(p) + to_string(p.use_count()) + ",";
	{ shared_ptr<Kid> k = new Kid(); out += to_string(k.k) + to_string(k.b) + ","; }
	out += log + ",";
	try { shared_ptr<Boom> x = new Boom(); out += "no"; } catch (e) { out += "caught " + e + ","; }
	out += log + ",";
	try { shared_ptr<Hidden> h = new Hidden(); out += "no"; } catch (e) { out += e + ","; }
	out += to_string(Hidden::make().a) + ",";
	try { shared_ptr<Needs> q = new Needs(); out += "no"; } catch (e) { out += e + ","; }
	shared_ptr<Early> y = new Early();
	return out + to_string(y.a);
}
main();
)JAI", "510Plain1,202,PBK~K~B,caught boom,PBK~K~B,Cannot access private constructor of class 'Hidden',1,No constructor of 'Needs' takes (),1", "new T()");
		});

		test("many_nested_and_dispatched_constructions", [this]() {
			// five thousand constructions across the budget's polls, a var parameter's tag, constructions nested in a constructor, a base's
			// constructor calling a method its derived class overrides
			const unsigned long long lean = all(R"JAI(class P { int a = 0; var v = null; float f = 0.0; P(int a_, var v_, float f_) { a = a_; v = v_; f = f_; } }
class Tree { int d = 0; shared_ptr<Tree> left = null; shared_ptr<Tree> right = null; Tree(int depth) { d = depth; if (depth > 0) { left = new Tree(depth - 1); right = new Tree(depth - 1); } } int count() { int c = 1; if (left != null) { c += left.count() + right.count(); } return c; } }
class Base { int k = 0; Base(int v) { init(v); } void init(int v) { k = v; } }
class Derived : Base { int extra = 0; Derived(int v) : super(v) { extra = k + 1; } override void init(int v) { k = v * 100; } }
function main() -> string {
	int sum = 0;
	float fs = 0.0;
	string types = "";
	for (int i = 0; i < 5000; ++i) {
		shared_ptr<P> p = new P(i, i % 3 == 0 ? "s" : i, 0.5);
		sum += p.a;
		fs += p.f;
		if (i < 4) { types += reflect::type_of(p.v); }
	}
	shared_ptr<Tree> t = new Tree(6);
	shared_ptr<Derived> d = new Derived(3);
	return to_string(sum) + "," + to_string(fs) + "," + types + "," + to_string(t.count()) + "," + to_string(d.k) + "," + to_string(d.extra);
}
main();
)JAI", "12497500,2500.0,stringintintstring,127,3,4", "loop, tree, dispatch");
			check_true(lean >= 4000, "most of the loop's constructions entered lean: " + std::to_string(lean));
		});

		test("a_throwing_constructor_a_coroutine_and_a_lambda", [this]() {
			// a constructor that throws after storing a handle (the instance is no object: no destructor, the handle let go), constructions
			// inside a coroutine body and a lambda (environments not the class's)
			all(R"JAI(string log = "";
class Res { int id = 0; Res(int i) { id = i; log += "+" + to_string(i); } ~Res() { log += "-" + to_string(id); } }
class Risky { shared_ptr<Res> r = null; int n = 0; Risky(shared_ptr<Res> r_, int n_) { r = r_; n = n_; if (n_ % 2 == 1) { throw "odd " + to_string(n_); } } ~Risky() { log += "~R" + to_string(n); } }
class Bot { int x = 0; Bot(int x_) { x = x_; } int get() { return x; } }
coroutine int gen(int k) { for (int i = 0; i < k; ++i) { shared_ptr<Bot> b = new Bot(i * 3); yield b.get(); } return -1; }
function main() -> string {
	string out = "";
	for (int i = 0; i < 4; ++i) {
		shared_ptr<Res> r = make_shared<Res>(i);
		try { shared_ptr<Risky> k = new Risky(r, i); out += "ok" + to_string(k.n) + to_string(r.use_count()) + ";"; } catch (e) { out += e + to_string(r.use_count()) + ";"; }
	}
	auto h = gen(3);
	out += to_string(h.next()) + to_string(h.next()) + to_string(h.next());
	auto mk = [](int v) -> int { shared_ptr<Bot> b = new Bot(v); return b.get(); };
	out += "," + to_string(mk(41));
	return out + "," + log;
}
main();
)JAI", "ok02;odd 11;ok22;odd 31;036,41,+0~R0-0+1-1+2~R2-2+3-3", "throw, coroutine, lambda");
		});

		test("an_overloaded_constructor_takes_the_pick", [this]() {
			// a class with three constructors by value into an element, by name and by new: each picks as prepare_construction picks; a
			// tie raises the ambiguous call's text
			const unsigned long long lean = all(R"JAI(class Part {
public:
	int kind = 0;
	float x = 0.0;
	string tag = "";
	Part() { kind = -1; }
	Part(int kind_, float x_) { kind = kind_; x = x_; tag = "if"; }
	Part(string tag_, float x_) { tag = tag_; x = x_; }
}
function main() -> string {
	array<Part> pool = [Part(), Part()];
	int s = 0;
	for (int i = 0; i < 50; ++i) { pool[i & 1] = Part(i, 0.5); s += pool[i & 1].kind; }
	Part named = Part("nm", 1.5);
	shared_ptr<Part> h = new Part(7, 2.5);
	return to_string(s) + "," + pool[0].tag + to_string(pool[1].kind) + "," + named.tag + to_string(named.kind) + "," + h.tag + to_string(h.kind);
}
main();
)JAI", "1225,if49,nm0,if7", "overloads");
			check_true(lean >= 50, "the loop's constructions entered lean: " + std::to_string(lean));
			all(R"JAI([[warn_mode]];
class Amb { int a = 0; Amb(int p, float q) { a = 1; } Amb(float p, int q) { a = 2; } }
string out = "";
try { Amb a = Amb(1, 1); out += "no"; } catch (e) { out += e; }
out;
)JAI", "Ambiguous call to 'Amb' with (int, int): 'Amb(int, float)' and 'Amb(float, int)' match equally", "a tie");
		});

		test("a_three_level_chain_by_super", [this]() {
			// a three-level chain by super: each level's fields, the levels a loop builds, a class value of the middle level, the log's order
			all(R"JAI(string log = "";
class Root { int r = 0; Root(int a_r) { r = a_r; log += "R"; } ~Root() { log += "~R"; } }
class Mid : Root { int m = 0; float f = 0.0; Mid(int a_r, float a_f) : super(a_r * 2) { m = r + 1; f = a_f; log += "M"; } }
class Leaf : Mid { int l = 0; Leaf(int a_r, float a_f, int a_l) : super(a_r, a_f) { l = a_l + m; log += "L"; } }
function main() -> string {
	int s = 0;
	for (int i = 0; i < 200; ++i) { shared_ptr<Leaf> x = make_shared<Leaf>(i, 0.5, 3); s += x.l + x.r; }
	shared_ptr<Leaf> k = make_shared<Leaf>(4, 1.5, 7);
	Mid v = Mid(5, 2.5);
	return to_string(s) + "," + to_string(k.r) + to_string(k.m) + to_string(k.f) + to_string(k.l) + "," + to_string(v.r) + to_string(v.m) + "," + log.substr(0, 14) + "," + to_string(log.size());
}
main();
)JAI", "80400,891.516,1011,RML~RRML~RRML~,1005", "a three-level chain");
		});

		test("a_virtual_call_in_a_base_constructor_dispatches_as_the_base", [this]() {
			// a method the derived classes override, called from the base's constructor and from the middle's: each answers as the level
			// constructing; after construction the most derived class answers
			all(R"JAI(class Root { string seen = ""; Root(int a) { seen += name() + to_string(a); } string name() { return "root"; } }
class Mid : Root { Mid(int a) : super(a + 1) { seen += "|" + name(); } override string name() { return "mid"; } }
class Leaf : Mid { Leaf(int a) : super(a + 1) { seen += "|" + name(); } override string name() { return "leaf"; } }
function main() -> string {
	string out = "";
	for (int i = 0; i < 3; ++i) { shared_ptr<Leaf> x = make_shared<Leaf>(i); out += x.seen + ":" + x.name() + ";"; }
	shared_ptr<Root> as_root = make_shared<Leaf>(7);
	Mid m = Mid(9);
	return out + as_root.name() + "," + as_root.seen + "," + m.seen + ":" + m.name();
}
main();
)JAI", "root2|mid|leaf:leaf;root3|mid|leaf:leaf;root4|mid|leaf:leaf;leaf,root9|mid|leaf,root10|mid:mid", "virtual dispatch while a base constructs");
		});

		test("a_raise_in_a_base_constructor_destroys_what_it_built", [this]() {
			// the base stores members then raises: the members built so far go in order, the derived level never ran, the text is the
			// thrown one; a raise in the middle level after its base finished destroys the base's part; the handles let go
			all(R"JAI(string log = "";
class Res { int id = 0; Res(int i) { id = i; } ~Res() { log += "-" + to_string(id); } }
class Root { shared_ptr<Res> a = null; shared_ptr<Res> b = null; Root(shared_ptr<Res> a_a, int n) { a = a_a; b = make_shared<Res>(n * 10); if (n % 3 == 1) { throw "root " + to_string(n); } } ~Root() { log += "~Root"; } }
class Mid : Root { shared_ptr<Res> c = null; Mid(shared_ptr<Res> a_a, int n) : super(a_a, n) { c = make_shared<Res>(n * 100); if (n % 3 == 2) { throw "mid " + to_string(n); } } ~Mid() { log += "~Mid"; } }
class Leaf : Mid { int l = 0; Leaf(shared_ptr<Res> a_a, int n) : super(a_a, n) { l = n; log += "L" + to_string(n); } ~Leaf() { log += "~Leaf"; } }
function main() -> string {
	string out = "";
	for (int i = 0; i < 6; ++i) {
		shared_ptr<Res> r = make_shared<Res>(i);
		try { shared_ptr<Leaf> x = make_shared<Leaf>(r, i); out += "ok" + to_string(x.l) + to_string(r.use_count()) + ";"; } catch (e) { out += e + to_string(r.use_count()) + ";"; }
		log += "|";
	}
	return out + "," + log;
}
main();
)JAI", "ok02;root 11;mid 21;ok32;root 41;mid 51;,L0~Leaf~Mid-0~Root-0|-0-10|-1-200~Root-20|-2L3~Leaf~Mid-300~Root-30|-3-40|-4-500~Root-50|-5", "a raise while a base constructs");
		});

		test("bases_and_delegations_of_every_binding", [this]() {
			// a second base whose fields lay out elsewhere, a by-value class parameter (its copy constructor), an int into a float, a
			// default argument, a reference parameter, and a delegated-to constructor beside them
			all(R"JAI(string log = "";
class Box { int n = 0; Box() {} Box(const Box& o) { n = o.n; log += "copy "; } }
class L { int lv = 0; L(int p) { lv = p; } string side() { return "L"; } }
class R { int rv = 0; string rs = ""; R(int q) { rv = q; rs = side(); } string side() { return "R"; } }
class M : L, R { int m = 0; M(int p, int q) : L(p), R(q * 2) { m = lv + rv; } override string side() { return "M"; } }
class Holds { Box b = Box(); float f = 0.0; int d = 0; Holds(Box a_b, float a_f, int a_d = 4) { b = a_b; f = a_f; d = a_d; } }
class Takes : Holds { Takes(Box x, int i) : super(x, i) {} }
class Bumps { Bumps(int& a) { a += 5; } }
class Two { int a = 0; int b = 0; Two(int x) : Two(x, x + 1) { b += 100; } Two(int x, int y) { a = x; b = y; } }
class Kid : Bumps { int seen = 0; Kid(int v) : super(v) { seen = v; } }
function main() -> string {
	M mm = M(3, 4);
	Box bx = Box();
	bx.n = 6;
	shared_ptr<Takes> t = make_shared<Takes>(bx, 2);
	Kid k = Kid(1);
	string twos = "";
	for (int i = 0; i < 3; ++i) { Two w = Two(i); twos += to_string(w.a) + "/" + to_string(w.b) + " "; }
	return to_string(mm.lv) + to_string(mm.rv) + mm.rs + to_string(mm.m) + mm.side() + "," + to_string(t.b.n) + to_string(t.f) + to_string(t.d) + "," + to_string(k.seen) + "," + twos + "," + log;
}
main();
)JAI", "38R11M,62.04,6,0/101 1/102 2/103 ,copy copy ", "bases and delegations");
		});

		test("literal_initializers_restamp_after_base_arguments", [this]() {
			// every level's literal initializers (an int into a float field, a string, a char, a bool, a var, a null handle) stamped again
			// once a base's arguments ran, read with their types; a second construction after the first changed its own fields
			all(R"JAI(class P { int x = 0; }
class Root { int r = 3; float f = 2; string s = "root"; char c = 'q'; bool b = true; var v = 9; shared_ptr<P> p = null; Root(int a) { r += a; } }
class Mid : Root { float m = 1; string t = "mid"; Mid(int a) : super(a * 2) { m += r; } }
class Leaf : Mid { int l = 5; Leaf(int a) : super(a + 1) { l += r; f += 0.5; s += "!"; } }
function describe(shared_ptr<Leaf> x) -> string {
	return to_string(x.r) + reflect::type_of(x.f) + to_string(x.f) + x.s + to_string(x.c) + to_string(x.b) + reflect::type_of(x.v) + to_string(x.v) +
		to_string(x.p == null) + to_string(x.m) + x.t + to_string(x.l);
}
function main() -> string {
	shared_ptr<Leaf> first = make_shared<Leaf>(1);
	first.s = "changed";
	first.v = "now a string";
	string out = describe(first) + ";";
	for (int i = 0; i < 3; ++i) { out += describe(make_shared<Leaf>(i)) + ";"; }
	return out + describe(first);
}
main();
)JAI", "7float2.5changedqtruestringnow a stringtrue8.0mid12;5float2.5root!qtrueint9true6.0mid10;7float2.5root!qtrueint9true8.0mid12;9float2.5root!qtrueint9true10.0mid14;7float2.5changedqtruestringnow a stringtrue8.0mid12", "literal stamps after base arguments");
		});

		test("a_reload_restamps_its_new_literals", [this]() {
			// the chain constructed, the base redefined with other literals (an int field now a float, which the derived int field's sum
			// then refuses), then the derived class, each step constructing again: every construction stamps the definitions it runs under
			all_steps({
				R"JAI(class Root { int r = 3; string s = "a"; Root(int a) { r += a; } } class Leaf : Root { int l = 1; Leaf(int a) : super(a) { l += r; } } Leaf x = Leaf(1); to_string(x.r) + x.s + to_string(x.l);)JAI",
				R"JAI(class Root { float r = 30; string s = "b"; Root(int a) { r += a; } } Leaf y = Leaf(2); to_string(y.r) + y.s + to_string(y.l) + reflect::type_of(y.r);)JAI",
				R"JAI(class Leaf : Root { int l = 100; Leaf(int a) : super(a) { l += 1; } } Leaf z = Leaf(3); to_string(z.r) + z.s + to_string(z.l);)JAI",
				R"JAI(Leaf w = Leaf(4); to_string(w.r) + w.s + to_string(w.l);)JAI",
			}, "4a5|throw:Cannot assign float to field 'l' of Leaf (declared int)|33.0b101|34.0b101|", "a reload between constructions");
		});

		test("a_class_redefined_mid_construction", [this]() {
			// a construction suspended inside its base's constructor while the host redefines the derived class's literals: the run finishes
			// as the interpreter finishes it, and a construction after it takes the new definitions
			const std::string setup = R"JAI(class Root { int r = 1; Root(int a) { sleep(0.1); r += a; } }
class Leaf : Root { int l = 7; string s = "old"; Leaf(int a) : super(a) { l += r; } })JAI";
			const std::string run_text = R"JAI(Leaf x = Leaf(5); to_string(x.r) + x.s + to_string(x.l);)JAI";
			const std::string redefinition = R"JAI(class Leaf : Root { int l = 70; string s = "new"; Leaf(int a) : super(a) { l += r; } })JAI";
			const std::string after = R"JAI(Leaf y = Leaf(1); to_string(y.r) + y.s + to_string(y.l);)JAI";
			const std::string oracle = run_redefined_mid_construction(which::interp, setup, run_text, redefinition, after);
			check_eq(std::string("6new76|2new72"), oracle, "a redefinition mid-construction: expected");
			check_eq(oracle, run_redefined_mid_construction(which::vm, setup, run_text, redefinition, after), "vm");
			check_eq(oracle, run_redefined_mid_construction(which::vm_reference, setup, run_text, redefinition, after), "vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) {
					check_eq(oracle, run_redefined_mid_construction(which::vm, setup, run_text, redefinition, after, every), "a row declined every " + std::to_string(every));
				}
			}
		});

		test("a_constructor_that_only_stores_its_parameters_constructs_with_no_frame", [this]() {
			// T(args) as an argument, a store's value, a push and a method's return, new T(args) and new T(), a field's initializer and a
			// field's default: the instance its class's plan seeds, then the body's stores in order (a bare field, this.y, a literal)
			const unsigned long long frameless = all_frameless(R"JAI(class V {
	float x = 0.0;
	float y = 0.0;
	int n = 3;
	bool b = false;
	V() {}
	V(float a_x, float a_y) { x = a_x; this.y = a_y; b = true; }
	V plus(V o) { return V(x + o.x, y + o.y); }
}
class Holder { V p; V q = V(1.5, 2.5); }
function show(V v) -> string { return to_string(v.x) + "/" + to_string(v.y) + "/" + to_string(v.n) + to_string(v.b); }
function main() -> string {
	V acc = V(0.0, 0.0);
	array<V> list = [];
	for (int i = 0; i < 40; ++i) {
		acc = acc.plus(V(0.5, 1.0));
		list.push(V(i * 1.0, 2.0));
	}
	shared_ptr<V> h = new V(3.0, 4.0);
	shared_ptr<V> e = new V();
	Holder k;
	return show(acc) + "," + show(list[39]) + "," + to_string(h.x + h.y) + reflect::type_of(h) + to_string(h.use_count()) + "," + to_string(e.n) + to_string(e.b) + "," +
	       show(k.p) + "," + show(k.q) + "," + to_string(list.size());
}
main();
)JAI", "20.0/40.0/3true,39.0/2.0/3true,7.0V1,3false,0.0/0.0/3false,1.5/2.5/3true,40", "planned constructions");
			check_true(frameless >= 120, "the loop's constructions were made with no frame: " + std::to_string(frameless));
		});

		test("a_construction_the_store_rule_does_not_take_runs_its_constructor_frame", [this]() {
			// a base, an initializer that runs code, a statement beside the stores, a string field, a store read
			// back: each constructs on its frame as written; the plain class, of floats or of ints, and a field stored twice (the last store stands) take the row
			const unsigned long long frameless = all_frameless(R"JAI([[warn_mode]];
string log = "";
float seed() { log += "s"; return 0.25; }
class Plain { float a = 0.0; float b = 0.0; Plain(float a_, float b_) { a = a_; b = b_; } }
class Base { float r = 1.0; }
class Derived : Base { float a = 0.0; Derived(float a_) { a = a_; } }
class Seeded { float a = seed(); float b = 0.0; Seeded(float b_) { b = b_; } }
class Logged { float a = 0.0; Logged(float a_) { a = a_; log += "L"; } }
class Named { string s = ""; float a = 0.0; Named(string s_, float a_) { s = s_; a = a_; } }
class Twice { float a = 0.0; Twice(float a_, float b_) { a = a_; a = b_; } }
class Reads { float a = 0.0; float b = 0.0; Reads(float a_) { a = a_; b = a; } }
function main() -> string {
	float t = 0.0;
	for (int i = 0; i < 3; ++i) {
		t += Plain(1.0, 2.0).a + Plain(1.0, 2.0).b + Plain(1, 2).a + Plain(1, 2).b + Derived(4.0).a + Derived(4.0).r + Seeded(5.0).a + Seeded(5.0).b;
		t += Logged(6.0).a + Named("n", 7.0).a + Twice(8.0, 9.0).a + Reads(10.0).a + Reads(10.0).b;
	}
	return to_string(t) + "," + log;
}
main();
)JAI", "174.75,ssLssLssL", "constructions on frames");
			check_true(frameless >= 10 && frameless <= 15, "only Plain and Twice take the row, each after its first sight: " + std::to_string(frameless));
		});

		test("a_redefined_constructor_or_class_constructs_by_its_new_definition", [this]() {
			// a class redefined between constructions: a body that stops being plain stores, then plain stores over a new field order
			all_steps({
				R"JAI(class R { float a = 0.0; R(float v) { a = v; } } float t = 0.0; for (int i = 0; i < 3; ++i) { t += R(2.0).a; } t;)JAI",
				R"JAI(class R { float a = 0.0; float b = 9.0; R(float v) { b = v; a = v * 2.0; } } R r = R(3.0); to_string(r.a) + to_string(r.b);)JAI",
				R"JAI(class R { float b = 1.0; float a = 0.0; R(float v) { a = v; } } float u = 0.0; for (int i = 0; i < 3; ++i) { R r = R(4.0); u += r.a * 10.0 + r.b; } u;)JAI",
			}, "6.0|6.03.0|123.0|", "a reload between constructions");
		});

		test("a_breakpoint_in_a_constructor_the_row_takes_stops_at_every_construction", [this]() {
			for (const backend_type type : {backend_type::interpreter, backend_type::vm}) {
				auto eng = jai::foundry::make_default_engine();
				eng->set_backend(type);
				stdlib::register_all(*eng);
				auto& dbg = eng->debugger();
				std::mutex m;
				std::condition_variable cv;
				int stops = 0;
				dbg.set_on_stopped([&](const jai::debug::stop_info&) {
					std::lock_guard<std::mutex> lk(m);
					++stops;
					cv.notify_all();
				});
				dbg.set_breakpoints("<script>", {3});
				dbg.set_enabled(true);
				const std::string src =
					"class P {\n" // 1
					"    float a = 0.0;\n" // 2
					"    P(float v) { a = v; }\n" // 3 (breakpoint)
					"}\n" // 4
					"float t = 0.0;\n" // 5
					"for (int i = 0; i < 3; ++i) { P p = P(1.5); t += p.a; }\n" // 6
					"t;\n"; // 7
				std::thread script([&] { eng->execute(src); });
				int seen = 0;
				for (int k = 0; k < 3; ++k) {
					bool got = false;
					{
						std::unique_lock<std::mutex> lk(m);
						got = cv.wait_for(lk, std::chrono::minutes(10), [&] { return stops > k; });
					}
					if (!got) { break; }
					++seen;
					dbg.resume();
				}
				dbg.detach();
				script.join();
				check_eq(3, seen, type == backend_type::vm ? "vm: three stops" : "interpreter: three stops");
			}
		});
	}
};

}

using lean_constructor_tests = jai::foundry::tests::lean_constructor_tests;
FOUNDRY_REGISTER(lean_constructor_tests)
