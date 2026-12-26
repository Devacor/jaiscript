// A method or function declared shared_ptr<T> whose every return yields null or a handle of that type read where it lives (a field,
// a parameter or a local declared so, a conditional between them) grafts at its call: the return lands in the result temp as the call's
// return hands its value back, and the statement reads the temp where the call stood. Every case holds the interpreter, the vm and the
// vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries the lever, and
// asks the listing or the guard's counters whether the graft was there.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class handle_result_graft_tests : public suite {
public:
	handle_result_graft_tests() : suite("Handle Result Graft") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	// several executes on one engine: what each returns, joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	static void counters_of(const std::string& script) {
		auto e = make_for(which::vm);
		try { e->execute(script); } catch (const std::exception&) {}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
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

	// a node whose destructor logs, and a pair whose methods return its fields
	static std::string pair_prelude() {
		return R"JAI(
string log = "";
class Node {
	int id = 0;
	Node(int a_id) { id = a_id; }
	~Node() { log += "~" + to_string(id) + " "; }
}
class Pair {
	shared_ptr<Node> a = null;
	shared_ptr<Node> b = null;
	int pick = 0;
	Pair(shared_ptr<Node> x, shared_ptr<Node> y) { a = x; b = y; }
	shared_ptr<Node> first() { return a; }
	shared_ptr<Node> chosen() { return pick == 0 ? a : b; }
	shared_ptr<Node> none() { return null; }
	string inside() {
		shared_ptr<Node> f = first();
		shared_ptr<Node> c = chosen();
		shared_ptr<Node> n = none();
		return to_string(f.use_count()) + "," + to_string(f == a) + "," + to_string(c.id) + "," + to_string(c.use_count()) + "," + to_string(n == null);
	}
}
function outside(shared_ptr<Pair> p) -> string {
	shared_ptr<Node> f = p.first();
	shared_ptr<Node> c = p.chosen();
	shared_ptr<Node> n = p.none();
	return to_string(f.use_count()) + "," + to_string(f == p.a) + "," + to_string(c.id) + "," + to_string(c.use_count()) + "," + to_string(n == null);
}
)JAI";
	}

	void forge_tests() override {
		test("a_field_a_conditional_and_null_are_the_calls_handle", [this]() {
			// the result's identity and count where a declaration takes it: one copy of the field's handle, null with nothing counted, from a
			// sibling's bare call and through a local receiver, each arm of the conditional
			const std::string script = pair_prelude() + R"JAI(
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Node> y = make_shared<Node>(2);
	shared_ptr<Pair> p = make_shared<Pair>(x, y);
	string out = p.inside() + " " + outside(p);
	p.pick = 1;
	out += " " + p.inside() + " " + outside(p);
	return out + " " + to_string(x.use_count()) + "," + to_string(y.use_count());
}
main() + " " + log;)JAI";
			all(script, "4,true,1,4,true 4,true,1,4,true 3,true,2,3,true 3,true,2,3,true 2,2 ~2 ~1 ", "the declarations");
			counters_of(script);
		});

		test("the_result_stands_where_the_call_stood", [this]() {
			// a member read's base, an argument, an operand of a compare, a var and an auto declaration, a statement that drops it
			const std::string script = pair_prelude() + R"JAI(
function same(shared_ptr<Node> n, shared_ptr<Node> m) -> bool { return n == m; }
int notes = 0;
function note(shared_ptr<Pair> p) -> int { notes = notes * 10 + p.a.use_count(); return notes; }
function three(shared_ptr<Node> n, int k, shared_ptr<Node> m) -> int { return n.id * 100 + k * 10 + m.id; }
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Node> y = make_shared<Node>(2);
	shared_ptr<Pair> p = make_shared<Pair>(x, y);
	string out = to_string(p.first().id) + "," + to_string(p.first().use_count()) + "," + to_string(p.chosen().id + p.first().id);
	out += " " + to_string(same(p.first(), x)) + "," + to_string(same(x, p.chosen())) + "," + to_string(three(p.first(), note(p), y));
	out += " " + to_string(p.first() == x) + "," + to_string(p.none() == null) + "," + to_string(p.first() == p.chosen()) + "," + to_string(null == p.first());
	p.first();
	p.none();
	var v = p.first();
	auto w = p.chosen();
	out += " " + to_string(v.use_count()) + "," + to_string(w == v);
	p.first().id = 7;
	p.chosen().id += 1;
	return out + " " + to_string(x.id) + "," + to_string(x.use_count());
}
main() + " " + log;)JAI";
			all(script, "1,4,2 true,true,132 true,true,true,false 4,true 8,4 ~2 ~8 ", "the positions");
		});

		test("an_argument_result_counts_as_the_calls_result_does", [this]() {
			// use_count seen from inside the callee the result is passed to, and by a later argument's call: the vm's own call is the
			// reference (what a by-value handle parameter itself adds to the count is its binder's, which the interpreter is not asked here)
			const std::string script = pair_prelude() + R"JAI(
function seen(shared_ptr<Node> n) -> int { return n.use_count(); }
int bumps = 0;
function bump(shared_ptr<Node> watched) -> int { bumps = bumps * 10 + watched.use_count(); return 1; }
function two(shared_ptr<Node> n, int k) -> int { return n.use_count() * 10 + k; }
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Node> y = make_shared<Node>(2);
	shared_ptr<Pair> p = make_shared<Pair>(x, y);
	string out = to_string(seen(p.first()));
	out += "," + to_string(two(p.chosen(), bump(x)));
	return out + "," + to_string(bumps) + "," + to_string(seen(x));
}
main();)JAI";
			const std::string kept = run(which::vm_reference, script);
			check_eq(std::string("3,31,4,3"), kept, "the call's own counts on the vm");
			check_eq(kept, run(which::vm, script), "the graft's counts");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(kept, run(which::vm, script, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("a_slot_of_the_callee_moves_out_as_a_dying_frames_does", [this]() {
			// the returned local leaves its slot before the frame's other locals die: a destructor running there counts the handle once.
			// A conditional over two locals copies, and both die after it; an early null leaves the local to die with the rest
			const std::string script = R"JAI(
string log = "";
class Node {
	int id = 0;
	Node(int a_id) { id = a_id; }
	~Node() { log += "~" + to_string(id) + " "; }
}
class Watch {
	shared_ptr<Node> seen = null;
	~Watch() { log += "watch:" + to_string(seen.use_count()) + " "; }
}
class Holder {
	shared_ptr<Node> spare = null;
	shared_ptr<Node> other = null;
	shared_ptr<Watch> w = null;
	shared_ptr<Node> give() {
		shared_ptr<Node> out = spare;
		shared_ptr<Watch> dying = w;
		w = null;
		return out;
	}
	shared_ptr<Node> either(int k) {
		shared_ptr<Node> one = spare;
		shared_ptr<Node> two = other;
		shared_ptr<Watch> dying = w;
		w = null;
		return k == 0 ? one : two;
	}
	shared_ptr<Node> early(int k) {
		shared_ptr<Node> out = spare;
		shared_ptr<Watch> dying = w;
		w = null;
		if (k > 0) { return null; }
		return out;
	}
	void refill(shared_ptr<Node> n) {
		w = make_shared<Watch>();
		w.seen = n;
	}
	string inside() {
		refill(spare);
		log += "A ";
		shared_ptr<Node> r = give();
		log += "B" + to_string(r.use_count()) + " ";
		refill(other);
		shared_ptr<Node> e = either(1);
		log += "C" + to_string(e.use_count()) + " ";
		return log;
	}
}
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Node> y = make_shared<Node>(2);
	shared_ptr<Holder> h = make_shared<Holder>();
	h.spare = x;
	h.other = y;
	h.refill(x);
	log += "a ";
	shared_ptr<Node> r = h.give();
	log += "b" + to_string(r.use_count()) + " ";
	h.refill(x);
	shared_ptr<Node> e = h.either(0);
	log += "c" + to_string(e.use_count()) + " ";
	h.refill(y);
	e = h.either(1);
	log += "d" + to_string(e.use_count()) + " ";
	h.refill(x);
	shared_ptr<Node> l = h.early(0);
	log += "e" + to_string(l.use_count()) + " ";
	h.refill(x);
	l = h.early(1);
	log += "f" + to_string(l == null) + " ";
	h.refill(x);
	log += to_string(h.give().id) + " ";
	log += "g ";
	h.inside();
	return log;
}
main();)JAI";
			all(script, "a watch:4 b3 watch:6 c4 watch:5 d3 watch:5 e4 watch:6 ftrue watch:5 1 g A watch:5 B4 watch:6 C4 ", "the frame's death");
		});

		test("a_last_handle_dies_where_the_calls_result_does", [this]() {
			// the result is the object's only handle: it dies when the statement drops it, at the end of the expression that read a
			// member of it, after the next operand's call, when the variable holding it is cleared, and after the store through it
			const std::string script = R"JAI(
string log = "";
class Node {
	int id = 0;
	Node(int a_id) { id = a_id; }
	~Node() { log += "~" + to_string(id) + " "; }
}
class Cell {
	shared_ptr<Node> held = null;
	shared_ptr<Node> take() { shared_ptr<Node> out = held; held = null; return out; }
	shared_ptr<Node> peek() { return held; }
}
function note(string s) -> int { log += s + " "; return 0; }
function main() -> string {
	shared_ptr<Cell> c = make_shared<Cell>();
	c.held = make_shared<Node>(1);
	log += "a ";
	c.take();
	log += "b ";
	c.held = make_shared<Node>(2);
	int id = c.take().id + note("after-read");
	log += "c" + to_string(id) + " ";
	c.held = make_shared<Node>(3);
	shared_ptr<Node> kept = c.take();
	log += "d ";
	kept = null;
	log += "e ";
	c.held = make_shared<Node>(4);
	c.peek();
	log += "f ";
	c.take().id = 9;
	log += "g ";
	return log;
}
main();)JAI";
			all(script, "a ~1 b after-read ~2 c2 d ~3 e f ~9 g ", "the only handle");
		});

		test("a_returned_result_is_no_tail_call", [this]() {
			// `return m();` with m grafted returns the result temp's value: no call stands in the return, so the next call compiled (a
			// function's call of itself, with work after it) is no tail call and the frame that made it stays to finish
			const std::string script = pair_prelude() + R"JAI(
class Relay {
	shared_ptr<Node> kept = null;
	shared_ptr<Node> peek() { return kept; }
	shared_ptr<Node> relay() { return peek(); }
}
function depth(int k) -> int { if (k == 0) { return 0; } int below = depth(k - 1); return below + 1; }
function main() -> string {
	shared_ptr<Relay> r = make_shared<Relay>();
	r.kept = make_shared<Node>(5);
	shared_ptr<Node> got = r.relay();
	return to_string(got.id) + "," + to_string(got.use_count()) + "," + to_string(depth(3));
}
main();)JAI";
			all(script, "5,2,3", "the return");
		});

		test("a_redefined_method_takes_the_real_call", [this]() {
			// the site grafted the first body; the class defined again with another body moves its method epoch and the guard sends the
			// call to the class's own method, for an instance made before the redefinition and for one made after it
			const std::vector<std::string> steps = {
				pair_prelude() + R"JAI(
shared_ptr<Node> x = make_shared<Node>(1);
shared_ptr<Node> y = make_shared<Node>(2);
shared_ptr<Pair> p = make_shared<Pair>(x, y);
function probe(shared_ptr<Pair> q) -> string { shared_ptr<Node> f = q.first(); return to_string(f.id) + ":" + to_string(f.use_count()); }
probe(p) + " " + probe(p);)JAI",
				R"JAI(
class Pair {
	shared_ptr<Node> a = null;
	shared_ptr<Node> b = null;
	int pick = 0;
	Pair(shared_ptr<Node> x, shared_ptr<Node> y) { a = x; b = y; }
	shared_ptr<Node> first() { return b; }
}
probe(p);)JAI",
				"p = make_shared<Pair>(x, y);\nprobe(p) + \" \" + probe(p);",
			};
			all_steps(steps, "1:3 1:3|2:3|2:3 2:3|", "the redefinition");
			run_steps(which::vm, steps, 0);
		});

		test("a_subclass_that_overrides_takes_the_real_call", [this]() {
			// a subclass defined after the site compiled, with its own body: the guard's row for that class sends it to the real call, the
			// base class's instances keep the graft, and the two alternate at the one site
			const std::vector<std::string> steps = {
				pair_prelude() + R"JAI(
shared_ptr<Node> x = make_shared<Node>(1);
shared_ptr<Node> y = make_shared<Node>(2);
shared_ptr<Pair> p = make_shared<Pair>(x, y);
function probe(shared_ptr<Pair> q) -> string { shared_ptr<Node> f = q.first(); return to_string(f.id) + ":" + to_string(f.use_count()); }
probe(p) + " " + probe(p);)JAI",
				R"JAI(
class Swap : Pair {
	Swap(shared_ptr<Node> x, shared_ptr<Node> y) : super(x, y) {}
	shared_ptr<Node> first() override { return b; }
}
shared_ptr<Pair> s = make_shared<Swap>(x, y);
probe(s) + " " + probe(p) + " " + probe(s) + " " + probe(p);)JAI",
			};
			all_steps(steps, "1:3 1:3|2:4 1:4 2:4 1:4|", "the override");
			run_steps(which::vm, steps, 0);
		});

		test("a_method_a_subclass_overrides_keeps_its_call", [this]() {
			// a receiver declared a class one of whose subclasses overrides the method: the site keeps the call; a receiver declared the
			// subclass, which nothing overrides, grafts
			const std::string script = pair_prelude() + R"JAI(
class Swap : Pair {
	Swap(shared_ptr<Node> x, shared_ptr<Node> y) : super(x, y) {}
	shared_ptr<Node> first() override { return b; }
}
function by_base(shared_ptr<Pair> q) -> int { shared_ptr<Node> f = q.first(); return f.id; }
function by_sub(shared_ptr<Swap> q) -> int { shared_ptr<Node> f = q.first(); return f.id; }
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Node> y = make_shared<Node>(2);
	shared_ptr<Pair> p = make_shared<Pair>(x, y);
	shared_ptr<Swap> s = make_shared<Swap>(x, y);
	return to_string(by_base(p)) + to_string(by_base(s)) + to_string(by_sub(s));
}
main();)JAI";
			all(script, "122", "the override");
		});

		test("a_return_that_converts_or_computes_keeps_its_call", [this]() {
			// a subclass's handle into a base result, a var field, a call in the return, a field of another handle type: each keeps the
			// call, and the call converts as it always did
			const std::string script = R"JAI(
class Base { int id = 1; }
class Derived : Base { Derived() { id = 2; } }
class Box {
	shared_ptr<Derived> narrow = null;
	shared_ptr<Base> wide = null;
	var loose = null;
	shared_ptr<Base> widened() { return narrow; }
	shared_ptr<Base> untyped() { return loose; }
	shared_ptr<Base> made() { return make_shared<Derived>(); }
	shared_ptr<Base> mixed(int k) { return k == 0 ? wide : narrow; }
	shared_ptr<Base> plain() { return wide; }
}
function main() -> string {
	shared_ptr<Box> b = make_shared<Box>();
	b.narrow = make_shared<Derived>();
	b.wide = make_shared<Base>();
	b.loose = b.narrow;
	shared_ptr<Base> w = b.widened();
	shared_ptr<Base> u = b.untyped();
	shared_ptr<Base> m = b.made();
	shared_ptr<Base> x = b.mixed(1);
	shared_ptr<Base> p = b.plain();
	return to_string(w.id) + to_string(u.id) + to_string(m.id) + to_string(x.id) + to_string(p.id) + to_string(w == b.narrow) + to_string(w.use_count());
}
main();)JAI";
			all(script, "22221true5", "the conversions");
		});

		test("a_loop_a_block_may_run_keeps_the_call", [this]() {
			// a counted loop whose call drops its result is a cell loop, and a handle's landing is no block instruction: the call stays
			// the block's; a loop a handle's null test heads runs on the general form, where the graft stands
			const std::string script = pair_prelude() + R"JAI(
class Link {
	shared_ptr<Link> next = null;
	int weight = 0;
	shared_ptr<Link> after() { return next; }
}
int calls = 0;
function nothing(int k) -> shared_ptr<Node> { calls += k; return null; }
function counted(int n) -> int {
	int total = 0;
	for (int i = 0; i < n; ++i) { nothing(i); total += 1; }
	return total;
}
function walked(shared_ptr<Link> head) -> int {
	int total = 0;
	shared_ptr<Link> at = head;
	while (at != null) { total += at.weight; at = at.after(); }
	return total;
}
function main() -> string {
	shared_ptr<Link> head = make_shared<Link>();
	shared_ptr<Link> tail = head;
	for (int i = 1; i <= 5; ++i) { shared_ptr<Link> made = make_shared<Link>(); made.weight = i; tail.next = made; tail = made; }
	shared_ptr<Node> none = nothing(3);
	return to_string(counted(4)) + "," + to_string(calls) + "," + to_string(walked(head)) + "," + to_string(none == null);
}
main();)JAI";
			all(script, "4,9,15,true", "the loops");
		});

		test("a_field_holding_another_stamp_returns_as_the_call_returns_it", [this]() {
			// a host writes the field past its declaration (set_field_unchecked): a handle stamped the subclass, then an int. The graft's
			// landing is the return's own conversion, so the result carries the stamp the call's result carries (a subclass declaration
			// reached through an untyped function's result judges the handle by the object it holds) and the int raises with the
			// return's text
			const std::string prelude = R"JAI(
class Base { int id = 1; }
class Derived : Base { Derived() { id = 2; } }
class Box {
	shared_ptr<Base> held = null;
	shared_ptr<Base> get() { return held; }
}
shared_ptr<Box> box = make_shared<Box>();
shared_ptr<Derived> d = make_shared<Derived>();
function as_base(shared_ptr<Box> b) -> string { try { shared_ptr<Base> r = b.get(); return to_string(r.id) + ":" + to_string(r.use_count()); } catch (e) { return "" + e; } }
function as_any(shared_ptr<Box> b) -> string { try { var r = b.get(); return reflect::type_of(r) + to_string(r.id); } catch (e) { return "" + e; } }
function pass(shared_ptr<Box> b) { return b.get(); }
function as_derived(shared_ptr<Box> b) -> string { try { shared_ptr<Derived> r = pass(b); return to_string(r.id); } catch (e) { return "" + e; } }
0;)JAI";
			auto sequence = [&](which w, uint32_t miss_every) {
				auto e = make_for(w, miss_every);
				std::string out;
				try {
					e->execute(prelude);
					auto instance = e->execute("box").as<jai::strong_ptr<jai::class_instance>>();
					const uint64_t held = detail::engine_access::symbolize(*e, "held");
					e->execute("box.held = d;");
					out += e->execute("as_base(box) + \" \" + as_derived(box) + \" \" + as_any(box);").to_string() + "|";
					instance->set_field_unchecked(held, e->execute("d"));
					out += e->execute("as_base(box) + \" \" + as_derived(box) + \" \" + as_any(box);").to_string() + "|";
					instance->set_field_unchecked(held, jai::script_value(int64_t(7), e.get()));
					out += e->execute("as_base(box) + \" \" + as_derived(box) + \" \" + as_any(box);").to_string() + "|";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string oracle = sequence(which::interp, 0);
			const std::string raised = "Cannot return int from 'get' (declared -> shared_ptr<Base>)";
			check_eq("2:3 2 Derived2|2:3 2 Derived2|" + raised + " " + raised + " " + raised + "|", oracle, "the oracle");
			check_eq(oracle, sequence(which::vm, 0), "the graft's landing");
			check_eq(oracle, sequence(which::vm, 0), "the graft's landing, counted");
			check_eq(oracle, sequence(which::vm_reference, 0), "the call");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, sequence(which::vm, every), "a row declined every " + std::to_string(every)); }
			}
		});
	}
};

}

using handle_result_graft_tests = jai::foundry::tests::handle_result_graft_tests;
FOUNDRY_REGISTER(handle_result_graft_tests)
