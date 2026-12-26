// Inline elements: an array of an inline-eligible class keeps its elements' cells in its buffer in a VM
// engine. Every program here runs twice, inline and boxed (engine_access::inline_elements off), and both print the expected text: the
// layout is unobservable. Under --backend=interpreter both runs are boxed, which pins the boxed side of the same expectations.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class inline_elements_tests : public suite {
public:
	inline_elements_tests() : suite("Inline Elements") {}

	static std::shared_ptr<engine> twin_engine(bool a_inline, std::shared_ptr<std::ostringstream> a_out) {
		auto eng = make_engine();
		jai::stdlib::register_all(*eng);
		detail::engine_access::inline_elements(*eng, a_inline);
		eng->set_output_stream(std::move(a_out));
		return eng;
	}

	static std::string run_twin(const std::string& a_program, bool a_inline) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = twin_engine(a_inline, out);
		try {
			execute_units(*eng, a_program);
		} catch (const std::exception& e) {
			*out << "raised: " << e.what() << "\n";
		}
		return out->str();
	}

	void check_twins(const std::string& a_program, const std::string& a_expected) {
		check_eq(a_expected, run_twin(a_program, true), "inline");
		check_eq(a_expected, run_twin(a_program, false), "boxed");
	}

	static bool layout_inline(engine& a_engine, const std::string& a_array) {
		const script_value v = a_engine.execute(a_array);
		const script_value& array = v.deref();
		return array.raw_storage_index() == script_value::TYPEID_ARRAY && array.unchecked_array_node()->is_inline();
	}

	void forge_tests() override {
		test("an_array_of_scalar_fields_is_inline_on_the_vm_alone", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			eng->execute(R"(
				class P { int x = 0; float y = 0.0; bool b = false; char c = 'a'; int sum() { return x; } }
				class S { string name = ""; }
				class D { int x = 0; ~D() {} }
				class B { int x = 0; }
				class E : B { int z = 0; }
				class K { int x = 0; K() {} K(const K& o) { x = o.x; } }
				array<P> ps = [P()];
				array<S> ss = [S()];
				array<D> ds;
				array<B> bs = [B()];
				array<E> es = [E()];
				array<K> ks = [K()];
			)");
			const bool vm = eng->get_backend_type() == backend_type::vm;
			check_eq(vm, layout_inline(*eng, "ps"), "scalar fields");
			check(!layout_inline(*eng, "ss"), "a string field stays boxed");
			check(!layout_inline(*eng, "ds"), "a destructor stays boxed");
			check(!layout_inline(*eng, "bs"), "a class with a subclass stays boxed");
			check_eq(vm, layout_inline(*eng, "es"), "a leaf subclass of scalar fields");
			check(!layout_inline(*eng, "ks"), "a copy constructor stays boxed");
			auto off = twin_engine(false, out);
			off->execute("class P { int x = 0; } array<P> ps = [P()];");
			check(!layout_inline(*off, "ps"), "inline_elements off");
		});

		test("identity_copies_and_assignment_match_the_boxed_layout", [this]() {
			check_twins(R"(
class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } int sum() { return x + y; } }
array<P> a = [P(1, 2), P(3, 4), P(5, 6)];
print(same_object(a[0], a[0]), " ", same_object(a[0], a[1]));
auto& r1 = a[1];
auto& r2 = a[1];
r1.x = 30;
print(r2.x, " ", same_object(r1, r2), " ", a[1].sum());
auto& fx = a[2].x;
for (int i = 0; i < 40; ++i) { a.push(P(i, -i)); }
fx = 50;
r1.y = 40;
print(a[2].x, " ", a[1].y, " ", r2.sum(), " ", a.size());
P copy = a[1];
copy.x = -1;
print(copy.x, " ", a[1].x);
a[0] = a[2];
print(a[0].x, " ", a[0].y, " ", a[2].x);
a[2] = P(7, 8);
print(fx, " ", a[2].sum());
P last = a.pop();
print(last.x, " ", last.y, " ", a.size());
array<P> b = a;
b[0].x = 999;
print(a[0].x, " ", b[0].x);
int s = 0;
for (auto p : a) { p.x += 1; s += p.x; }
print(s, " ", a[0].x);
for (auto& p : a) { p.y += 1; }
print(a[0].y, " ", a[40].y);
)", "true false\n30 true 34\n50 40 70 43\n-1 30\n50 6 50\n7 15\n39 -39 42\n50 999\n870 50\n7 -36\n");
		});

		test("references_and_receivers_across_growth_insert_erase_sort_and_clear", [this]() {
			check_twins(R"(
class P {
	int x = 0;
	P(int a) { x = a; }
	void die(array<P>& all, int me) { all.erase(me); x += 1000; print("orphan ", x); }
	void grow(array<P>& all) { for (int i = 0; i < 20; ++i) { all.push(P(100 + i)); } x += 5; }
}
array<P> a;
for (int i = 0; i < 6; ++i) { a.push(P(i)); }
auto& r = a[3];
auto& below = a[1];
a[2].die(a, 2);
try { print(r.x); } catch (e) { print("caught ", e); }
print(below.x, " ", a.size(), " ", a[2].x);
a[0].grow(a);
print(a[0].x, " ", a.size(), " ", below.x);
a.insert(1, P(77));
try { print(below.x); } catch (e) { print("caught ", e); }
print(a[1].x, " ", a[2].x);
int removed = a.remove_if(p => p.x >= 100);
print(removed, " ", a.size());
a.reverse();
print(a[0].x, " ", a[a.size() - 1].x);
a.sort((p, q) => p.x < q.x);
print(a[0].x, " ", a[1].x, " ", a[a.size() - 1].x);
auto& keep = a[0];
a.clear();
try { print(keep.x); } catch (e) { print("caught ", e); }
print(a.size());
)", "orphan 1002\n3\n1 5 3\n5 25 1\n1\n77 1\n20 6\n5 5\n1 3 77\n"
				"caught Reference to a removed array element\n0\n");
		});

		test("a_this_a_closure_keeps_follows_its_element_and_outlives_its_removal", [this]() {
			check_twins(R"(
class C {
	int n = 0;
	C(int v) { n = v; }
	function<int()> getter() { return [this]() { return n; }; }
	function<void()> bump() { return [this]() { n += 1; }; }
}
array<C> cs = [C(1), C(2), C(3)];
auto g = cs[1].getter();
auto b = cs[1].bump();
b();
print(g(), " ", cs[1].n);
cs.push(C(4)); cs.push(C(5)); cs.push(C(6)); cs.push(C(7)); cs.push(C(8)); cs.push(C(9));
b();
print(g(), " ", cs[1].n);
cs[1] = C(40);
print(g(), " ", cs[1].n);
cs.erase(1);
b();
print(g(), " ", cs[1].n, " ", cs.size());
auto g0 = cs[0].getter();
cs = [];
print(g0());
)", "3 3\n4 4\n40 40\n41 3 8\n1\n");
		});

		test("a_subclass_value_demotes_the_array_keeping_its_references", [this]() {
			check_twins(R"(
class P { int x = 0; P() {} P(int v) { x = v; } int id() { return x; } }
class Q : P { int z = 3; Q() : P(9) {} int id() override { return x + z; } }
array<P> a = [P(1), P(2)];
auto& r = a[0];
auto& fx = a[1].x;
a.push(Q());
r.x = 10;
fx = 20;
print(a.size(), " ", a[0].x, " ", a[1].x, " ", a[2].id(), " ", same_object(r, a[0]));
a[1] = Q();
print(a[1].id(), " ", fx);
)", "3 10 20 12 true\n12 9\n");
		});

		test("a_reload_migrates_the_elements_of_an_inline_array", [this]() {
			check_twins(R"(
class W { int a = 1; int b = 2; }
array<W> ws = [W(), W(), W()];
ws[1].a = 10;
auto& r = ws[2];
r.b = 20;
auto held = reflect::instances("W");
@@ class W { int a = 1; int b = 2; int c = a + b; }
print(ws[0].c, " ", ws[1].c, " ", ws[2].c, " ", r.c);
ws.push(W());
print(ws[3].c, " ", ws.size(), " ", held.size());
)", "3 12 21 21\n3 4 3\n");
			check_twins(R"(
class W { int a = 1; int b = 2; int c = 3; }
array<W> ws = [W(), W()];
ws[0].c = 30;
auto& r = ws[1];
@@ class W { int a = 1; int c = 5; }
r.a = 7;
print(ws[0].a, " ", ws[0].c, " ", ws[1].a, " ", ws[1].c);
)", "1 30 7 3\n");
		});

		test("archives_write_and_read_inline_elements_as_boxed_ones", [this]() {
			check_twins(R"(
class E { int p = 0; float q = 0.5; bool r = true; char s = 'x'; }
array<E> a;
for (int i = 0; i < 3; ++i) { E e; e.p = i; e.q = i * 0.25; a.push(e); }
string j = to_json(a);
print(j);
array<E> b = from_json<array<E>>(j);
print(b.size(), " ", b[2].p, " ", b[2].q, " ", to_json(b) == j);
class Holder { array<E> items; int k = 4; }
Holder h;
h.items = a;
print(to_json(h));
)", "[{\"$type\":\"E\",\"$val\":{\"p\":0,\"q\":0.0,\"r\":true,\"s\":{\"$char\":120}}},{\"$type\":\"E\",\"$val\":{\"p\":1,\"q\":0.25,\"r\":true,\"s\":{\"$char\":120}}},"
				"{\"$type\":\"E\",\"$val\":{\"p\":2,\"q\":0.5,\"r\":true,\"s\":{\"$char\":120}}}]\n3 2 0.5 true\n"
				"{\"$type\":\"Holder\",\"$val\":{\"items\":[{\"$type\":\"E\",\"$val\":{\"p\":0,\"q\":0.0,\"r\":true,\"s\":{\"$char\":120}}},{\"$type\":\"E\",\"$val\":{\"p\":1,\"q\":0.25,\"r\":true,"
				"\"s\":{\"$char\":120}}},{\"$type\":\"E\",\"$val\":{\"p\":2,\"q\":0.5,\"r\":true,\"s\":{\"$char\":120}}}],\"k\":4}}\n");
		});

		test("enum_fields_are_int_cells_of_an_inline_element", [this]() {
			const std::string program = R"(
enum Kind { rock, paper, scissors }
class U { Kind kind = Kind::rock; int hp = 3; }
array<U> us;
for (int i = 0; i < 4; ++i) { U u; u.kind = i % 2 == 0 ? Kind::paper : Kind::scissors; u.hp = i; us.push(u); }
U& r = us[1];
us[1] = U{Kind::rock, 9};
print(r.kind == Kind::rock, " ", r.hp);
array<U> copy = us;
copy[0].kind = Kind::rock;
print(us[0].kind == Kind::paper, " ", copy[0].kind == Kind::rock);
us.sort((const U& a, const U& b) => a.hp > b.hp);
print(us[0].hp, " ", us[0].kind == Kind::rock, " ", same_object(r, us[0]));
int scissors = 0;
for (auto& u : us) { if (u.kind == Kind::scissors) { ++scissors; } }
print(scissors);
string j = to_json(us);
print(j);
array<U> back = from_json<array<U>>(j);
print(back.size(), " ", back[0].kind == Kind::rock, " ", to_json(back) == j);
U popped = us.pop();
print(popped.kind == Kind::paper, " ", popped.hp);
)";
			check_twins(program, "true 9\ntrue true\n9 true false\n1\n[{\"$type\":\"U\",\"$val\":{\"kind\":0,\"hp\":9}},{\"$type\":\"U\",\"$val\":{\"kind\":2,\"hp\":3}},{\"$type\":\"U\",\"$val\":{\"kind\":1,\"hp\":2}},{\"$type\":\"U\",\"$val\":{\"kind\":1,\"hp\":0}}]\n4 true true\ntrue 0\n");
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			eng->execute("enum Kind { rock, paper } class U { Kind kind = Kind::rock; int hp = 3; } array<U> us = [U()];");
			check_eq(eng->get_backend_type() == backend_type::vm, layout_inline(*eng, "us"), "an enum field keeps the class inline");
		});

		test("reflect_instances_lists_standalone_instances_then_each_arrays_elements", [this]() {
			check_twins(R"(
class E { int n = 0; E(int a) { n = a; } }
E a = E(1);
array<E> xs = [E(10), E(11)];
xs.push(E(12));
E b = E(2);
E popped = xs.pop();
array<E> ys = [E(20)];
auto& r = xs[0];
string s = "";
for (auto e : reflect::instances("E")) { s += to_string(e.n) + " "; }
print(s);
var all = reflect::instances("E");
print(same_object(all[3], xs[0]));
all[3].n = 100;
print(xs[0].n);
)", "1 2 12 10 11 20 \ntrue\n100\n");
			check_twins(R"(
class E { int n = 0; E(int a) { n = a; } }
array<E> xs = [E(1), E(2), E(3)];
var held = reflect::instances("E");
E late = E(4);
xs.erase(0);
xs.clear();
string s = "";
for (auto e : reflect::instances("E")) { s += to_string(e.n) + " "; }
print(s, held.size());
)", "4 1 3 2 3\n");
		});

		test("parallel_bodies_write_and_read_inline_elements", [this]() {
			check_twins(R"(
class P { int x = 0; float y = 0.0; P() {} P(int a) { x = a; } }
array<P> ps;
for (int i = 0; i < 100; ++i) { ps.push(P(i)); }
parallel_for (auto& p : ps) { p.x = p.x * 2; p.y = p.x * 0.5; }
int s = 0;
for (auto& p : ps) { s += p.x; }
print(s, " ", ps[99].y);
array<int> out = parallel_transform(ps, (P p) => p.x + 1);
print(out[0], " ", out[99]);
)", "9900 99.0\n1 199\n");
		});

		// Walked, zipped, folded or written by index, an array keeps its elements inline, and what the lanes made of them is gone with the region
		test("a_region_leaves_an_arrays_elements_inline", [this]() {
			for (const size_t workers : { size_t(1), size_t(4), size_t(8) }) {
				for (const bool inline_layout : { true, false }) {
					auto out = std::make_shared<std::ostringstream>();
					auto eng = twin_engine(inline_layout, out);
					eng->parallel_thread_count(workers);
					eng->execute(R"(
class P { int x = 0; float y = 0.0; P() {} P(int a) { x = a; } int twice() { return x * 2; } void grow(int k) { x += k; } P operator+(const P& o) { P r; r.x = x + o.x; r.y = y + o.y; return r; } }
array<P> walked; array<P> zipped; array<P> written;
for (int i = 0; i < 96; ++i) { walked.push(P(i)); zipped.push(P(i)); written.push(P(i)); }
P& seen = walked[5]; int& field = walked[6].x;
parallel_for (P& p : walked) { p.x += 1; p.grow(p.twice()); p.y = p.x; }
parallel_for (P& p, P& z : walked, zipped) { z = p; z.grow(1); }
parallel_for (int i = 0; i < 96; ++i) { written[i] = P(written[i].x + 1); }
P total = parallel_reduce(walked, P(), (P a, P b) => a + b, (P a, P b) => a + b);
string s = "";
for (int i = 0; i < 96; i += 19) { s += `${walked[i].x} ${walked[i].y} ${zipped[i].x} ${written[i].x} `; }
print(s, total.x, " ", seen.x, " ", field);
walked.push(P(7)); walked.erase(0); print(walked.size(), " ", walked[95].x, " ", seen.x);
)");
					const std::string what = std::string(inline_layout ? "inline " : "boxed ") + std::to_string(workers);
					check_eq(std::string("3 3.0 4 1 60 60.0 61 20 117 117.0 118 39 174 174.0 175 58 231 231.0 232 77 288 288.0 289 96 13968 18 21\n96 7 18\n"), out->str(), what);
					for (const char* const array : { "walked", "zipped", "written" }) {
						check_eq(inline_layout && eng->get_backend_type() == backend_type::vm, layout_inline(*eng, array), what + " " + array);
					}
				}
			}
		});

		// Refused at load as a worker's body may be, a change of a lane a node only borrows still leaves the array it borrowed from whole
		test("a_node_over_another_arrays_elements_never_frees_or_moves_them", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			eng->execute(R"(
class P { int x = 0; P() {} P(int a) { x = a; } }
array<int> ints; array<float> floats; array<bool> bools; array<string> texts; array<math::vec3> vecs; array<var> vars; array<P> objects;
void one_more(int i) {
	ints.push(i); floats.push(i * 0.5); bools.push(i % 2 == 0); texts.push(`text number ${i}, longer than a small buffer`); vecs.push(math::vec3(i, 0.0, 1.0)); vars.push(i); objects.push(P(i));
}
for (int i = 0; i < 8; ++i) { one_more(i); }
string all() {
	string s = "";
	for (int i = 0; i < ints.size(); ++i) { s += `${ints[i]} ${floats[i]} ${bools[i]} ${texts[i]} ${vecs[i].x} ${vars[i]} ${objects[i].x};`; }
	return s;
}
)");
			using change = std::pair<const char*, void (*)(script_array&, const script_array&, engine&)>;
			const change changes[] = {
				{ "nothing", [](script_array&, const script_array&, engine&) {} },
				{ "push", [](script_array& a_node, const script_array& a_owner, engine& a_engine) { for (size_t i = 0; i < 20; ++i) { a_node.push(a_owner.get(i % 8, &a_engine)); } } },
				{ "push_copies", [](script_array& a_node, const script_array& a_owner, engine& a_engine) { if (!a_node.is_inline()) { a_node.push_copies(20, a_owner.get(3, &a_engine)); } } },
				{ "append", [](script_array& a_node, const script_array& a_owner, engine&) { a_node.append_same_kind(a_owner); } },
				{ "reserve", [](script_array& a_node, const script_array&, engine&) { a_node.reserve(100); } },
				{ "clear", [](script_array& a_node, const script_array& a_owner, engine& a_engine) { a_node.clear(); a_node.push(a_owner.get(2, &a_engine)); } },
				{ "replace", [](script_array& a_node, const script_array&, engine&) { if (!a_node.is_typed()) { a_node.replace_values({}); } } },
				{ "permute", [](script_array& a_node, const script_array&, engine&) { if (a_node.is_inline()) { a_node.inline_permute({ 7, 6, 5, 4, 3, 2, 1, 0 }); } } },
				{ "demote", [](script_array& a_node, const script_array&, engine& a_engine) { a_node.demote_to_hetero(&a_engine); } },
				{ "assign", [](script_array& a_node, const script_array&, engine&) { a_node = script_array(); } }
			};
			const std::string before = eng->execute("all()").as_string();
			for (const auto& [what, make_change] : changes) {
				for (const char* const array : { "ints", "floats", "bools", "texts", "vecs", "vars", "objects" }) {
					const script_value owner = eng->get_variable(array);
					{
						const script_value own = script_value::make_array(type_info_ptr(nullptr), eng.get(), 0);
						script_array& node = *own.unchecked_get_array_storage();
						node.borrow_elements(*owner.deref().unchecked_array_node());
						check_eq(size_t(8), node.size(), std::string(what) + " " + array);
						make_change(node, *owner.deref().unchecked_array_node(), *eng);
						node.return_elements();
					}
					check_eq(before, eng->execute("all()").as_string(), std::string(what) + " " + array);
				}
			}
			eng->execute("one_more(8); print(all().size(), \" \", texts[8], \" \", objects[8].x, \" \", ints[8]);");
			check_eq(std::to_string(before.size() + std::string("8 4.0 true text number 8, longer than a small buffer 8.0 8 8;").size()) + " text number 8, longer than a small buffer 8 8\n", out->str());
		});

		test("workers_read_a_shared_inline_array_through_its_views", [this]() {
			// many workers take views of one array at once: a view a worker reads through is never re-pointed under it
			const std::string program = R"(
class Ob { int x = 0; int y = 0; int get() { return x + y; } }
array<Ob> obs;
for (int i = 0; i < 64; ++i) { Ob o; o.x = i; o.y = i * 1000; obs.push(o); }
function read_ref(const Ob& o) -> int { return o.x * 3 + o.y; }
array<int> work;
for (int i = 0; i < 4000; ++i) { work.push(i); }
int expect = 0;
for (int w : work) { int j = (w * 7) % 64; expect += obs[j].x + obs[j].get() + read_ref(obs[j]); }
int bad = 0;
for (int round = 0; round < 8; ++round) {
	array<int> got = parallel_transform(work, (int w) => obs[(w * 7) % 64].x + obs[(w * 7) % 64].get() + read_ref(obs[(w * 7) % 64]));
	int s = 0;
	for (int g : got) { s += g; }
	if (s != expect) { ++bad; }
}
print(expect, " ", bad);
)";
			for (const bool inline_layout : {true, false}) {
				auto out = std::make_shared<std::ostringstream>();
				auto eng = twin_engine(inline_layout, out);
				eng->execute(program);
				check_eq(std::string("252565840 0\n"), out->str(), inline_layout ? "inline" : "boxed");
				check_eq(inline_layout && eng->get_backend_type() == backend_type::vm, layout_inline(*eng, "obs"), "the region leaves the array's layout");
			}
		});

		test("a_blocks_element_copy_stays_in_the_block_under_the_miss_lever", [this]() {
			// a block's element copy runs from its load's miss path and goes on in the block: an injected miss at that load does the same
			const std::string program = R"(
class E { int priority = 0; int cell = 0; E(int p, int c) { priority = p; cell = c; } }
array<E> b = [E(1, 1), E(2, 2), E(3, 3)];
array<E> c = [E(9, 9), E(8, 8), E(7, 7)];
for (int k = 0; k < 3; ++k) { b[k] = c[2 - k]; b[k] = b[k]; }
print(b[0].priority, " ", b[1].cell, " ", b[2].priority);
int s = 0;
for (int k = 0; k < 3; ++k) { b[k] = c[k]; s += k; b[2 - k] = b[k]; s += b[k].priority; }
print(b[0].priority, " ", b[1].cell, " ", b[2].priority, " ", s);
)";
			const std::string expected = "7 8 9\n7 8 7 27\n";
			check_twins(program, expected);
			if (!engine::miss_injection_available()) { return; }
			for (const uint32_t every : {1u, 2u}) {
				auto out = std::make_shared<std::ostringstream>();
				auto eng = twin_engine(true, out);
				if (eng->get_backend_type() != backend_type::vm) { return; }
				eng->cells_miss_every(every);
				try { eng->execute(program); } catch (const std::exception& e) { *out << "raised: " << e.what() << "\n"; }
				check_eq(expected, out->str(), "an injected miss every " + std::to_string(every));
			}
		});

		test("receivers_through_element_references_and_member_reads_of_index_temps", [this]() {
			check_twins(R"(
class P {
	int x = 0;
	int v = 1;
	P(int a) { x = a; }
	int step(array<P>& all) { if (x == 2) { all.push(P(100)); all.push(P(101)); } x += v; return x; }
	void drop(array<P>& all, int me) { if (x % 3 == 0) { all.erase(me); } x += 1; }
}
array<P> ps;
for (int i = 0; i < 6; ++i) { ps.push(P(i)); }
int s = 0;
for (auto& p : ps) { s += p.step(ps); }
print(s, " ", ps.size());
for (int i = ps.size() - 1; i >= 0; --i) { ps[i].drop(ps, i); }
string t = "";
for (int i = 0; i < ps.size(); ++i) { t += to_string(ps[i].x) + " "; }
print(t);
int best = 0;
for (int i = 1; i < ps.size(); ++i) { if (ps[i].x > ps[best].x) { best = i; } }
print(best, " ", ps[best].x);
auto& r = ps[0];
ps.clear();
try { r.step(ps); } catch (e) { print("caught ", e); }
)", "224 8\n2 3 5 6 102 \n4 102\ncaught Reference to a removed array element\n");
		});

		test("a_sort_moves_each_element_with_its_object", [this]() {
			check_twins(R"(
class P {
	int x = 0;
	P(int a) { x = a; }
	int sorted_then(array<P>& all) { all.sort((a, b) => a.x < b.x); x += 100; return x; }
}
array<P> ps = [P(3), P(1), P(2)];
auto& r = ps[0];
print(ps[0].sorted_then(ps), " ", ps[0].x, " ", ps[1].x, " ", ps[2].x, " ", r.x);
array<P> qs = [P(5), P(4)];
qs.sort((a, b) => { if (a.x == 5) { qs.push(P(9)); } return a.x < b.x; });
print(qs.size(), " ", qs[0].x, " ", qs[1].x);
)", "103 1 2 103 1\n2 4 5\n");
		});

		test("a_reload_migrates_in_the_reflect_order_and_relays_the_arrays_out", [this]() {
			check_twins(R"(
int counter = 0;
int next() { counter += 1; return counter; }
class W { int a = 1; }
W w1;
array<W> ws = [W(), W()];
W w2;
@@ class W { int a = 1; int id = next(); }
print(w1.id, " ", w2.id, " ", ws[0].id, " ", ws[1].id);
)", "1 2 3 4\n");
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			execute_units(*eng, "class W { int a = 1; } array<W> ws = [W(), W()]; @@ class W { int a = 1; int b = 2; }");
			check_eq(eng->get_backend_type() == backend_type::vm, layout_inline(*eng, "ws"), "the reload relays the array out inline");
			check_eq(std::string("2"), eng->execute("to_string(ws[1].b)").as<std::string>());
		});

		test("a_walk_over_the_elements_keeps_a_bounded_set_of_views", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			eng->execute(R"(
				class P { int x = 0; int step() { x += 1; return x; } }
				array<P> ps;
				for (int i = 0; i < 1000; ++i) { ps.push(P()); }
				int s = 0;
				for (int r = 0; r < 3; ++r) { for (auto& p : ps) { s += p.step(); } }
				for (int i = 0; i < ps.size(); ++i) { s += ps[i].step(); }
			)");
			const script_value v = eng->execute("ps");
			const script_array* node = v.deref().unchecked_array_node();
			check(node->inline_view_count() <= 8, "views stay few: " + std::to_string(node->inline_view_count()));
			check_eq(std::string("4"), eng->execute("to_string(ps[999].x)").as<std::string>());
		});

		test("a_views_table_lies_in_its_own_cells_which_hold_its_fields_once_the_element_leaves", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			if (eng->get_backend_type() != backend_type::vm) { return; }
			using form = class_definition::slot_table_form;
			eng->execute(R"(
				class P { int x = 0; int y = 0; P(int a) { x = a; y = a * 2; } void set(int v) { x = v; } }
				array<P> ps = [P(1), P(2), P(3)];
			)");
			const script_value array = eng->execute("ps");
			const script_array* node = array.deref().unchecked_array_node();
			const uint32_t x = field_slot_of(*eng, *node, "x");
			const uint32_t y = field_slot_of(*eng, *node, "y");
			script_value view = node->get(1, eng.get());
			class_instance* object = view.unchecked_object_handle()->unchecked_instance();
			check(class_definition::inline_table_form(*object) == form::embedded, "a view's table lies in its own cells: no allocation");
			check(class_definition::inline_view_base(*object) == node->inline_element(1), "the base is the element's first cell");
			check(object->field_slot_value(y) == node->inline_element(1) + y, "a field read answers the buffer's cell");
			check_eq((int64_t)4, object->field_slot_value(y)->as_int());
			eng->execute("ps[1].set(50); reflect::set(ps[1], \"y\", 7);");
			check(class_definition::inline_table_form(*object) == form::embedded, "a store through the view keeps the table where it is");
			check_eq((int64_t)50, node->inline_element(1)[x].as_int());
			check_eq((int64_t)7, node->inline_element(1)[y].as_int());
			eng->execute("for (int i = 0; i < 200; ++i) { ps.push(P(i)); }");
			check(class_definition::inline_view_base(*object) == node->inline_element(1), "a growth rebases the view");
			eng->execute("ps.insert(0, P(9));");
			check(class_definition::inline_view_base(*object) == node->inline_element(2), "an insert below moves it up");
			eng->execute("ps.reverse();");
			check(class_definition::inline_view_base(*object) == node->inline_element(node->inline_count() - 3), "a reverse carries it");
			eng->execute("ps.reverse(); ps.erase(2);");
			check(class_definition::inline_table_form(*object) == form::in_place, "the element left: the object's cells are its own, in place");
			check(class_definition::inline_view_base(*object) == nullptr, "no view any more");
			check_eq((int64_t)50, object->field_slot_value(x)->as_int());
			check_eq((int64_t)7, object->field_slot_value(y)->as_int());
			eng->execute("ps[2].set(777);");
			check_eq((int64_t)50, object->field_slot_value(x)->as_int(), "the array's element is another object now");
			view = script_value(std::monostate{}, eng.get());
			script_value parked = node->get(0, eng.get());
			class_instance* reused = parked.unchecked_object_handle()->unchecked_instance();
			check(class_definition::inline_table_form(*reused) == form::embedded, "the next view lays its table in its own cells too");
			check_eq((int64_t)9, reused->field_slot_value(x)->as_int());
		});

		test("a_views_heap_table_follows_its_element_as_the_embedded_one_does", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			if (eng->get_backend_type() != backend_type::vm) { return; }
			using form = class_definition::slot_table_form;
			eng->execute(R"(
				class P { int x = 0; int y = 0; P(int a) { x = a; y = a * 2; } void set(int v) { x = v; } int sum() { return x + y; } }
				array<P> ps = [P(1), P(2), P(3)];
			)");
			const script_value array = eng->execute("ps");
			const script_array* node = array.deref().unchecked_array_node();
			const uint32_t x = field_slot_of(*eng, *node, "x");
			const uint32_t y = field_slot_of(*eng, *node, "y");
			script_value view = node->get(1, eng.get());
			class_instance* object = view.unchecked_object_handle()->unchecked_instance();
			class_definition::inline_view_spell_table(*object);
			check(class_definition::inline_table_form(*object) == form::spelled, "the table is on the heap");
			check(class_definition::inline_view_base(*object) == node->inline_element(1), "still the element's view");
			check(object->field_slot_value(y) == node->inline_element(1) + y, "a field read answers the buffer's cell");
			eng->execute("ps[1].set(50); reflect::set(ps[1], \"y\", 7);");
			check_eq((int64_t)50, node->inline_element(1)[x].as_int());
			check_eq((int64_t)7, node->inline_element(1)[y].as_int());
			check(same_view(*eng, *node, 1, view), "one object per element");
			eng->execute("for (int i = 0; i < 200; ++i) { ps.push(P(i)); }");
			check(class_definition::inline_view_base(*object) == node->inline_element(1), "a growth rebases every word");
			eng->execute("ps.insert(0, P(9));");
			const_cast<script_array*>(node)->swap_elements(2, 5);
			check(class_definition::inline_view_base(*object) == node->inline_element(5), "an insert and a swap carry it");
			eng->execute("ps.erase(5);");
			check(class_definition::inline_table_form(*object) == form::spelled, "evacuated over its own cells");
			check(class_definition::inline_view_base(*object) == nullptr, "no view any more");
			check_eq((int64_t)50, object->field_slot_value(x)->as_int());
			check_eq((int64_t)7, object->field_slot_value(y)->as_int());
			view = node->get(0, eng.get());
			object = view.unchecked_object_handle()->unchecked_instance();
			class_definition::inline_view_spell_table(*object);
			view = script_value(std::monostate{}, eng.get());   // unheld and spelled: the walk below re-points it element by element
			eng->execute("int s = 0; for (auto& p : ps) { s += p.sum(); } for (int i = 0; i < ps.size(); ++i) { s += ps[i].sum(); }");
			const script_value expected = eng->execute("int e = 0; for (P p : ps) { e += p.x + p.y; } e * 2");
			check_eq(expected.as_int(), eng->execute("s").as_int(), "a spelled view re-pointed reads each element");
		});

		test("an_elements_view_is_a_source_of_cell_copies_and_field_reads", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			if (eng->get_backend_type() == backend_type::vm) {
				eng->execute("class P { int x = 0; int y = 0; P(int a) { x = a; y = a * 2; } } array<P> ps = [P(1), P(2), P(3)];");
				const script_value array = eng->execute("ps");
				script_array* node = const_cast<script_array*>(array.deref().unchecked_array_node());
				const script_value view = node->get(2, eng.get());
				const class_instance& source = *view.unchecked_object_handle()->unchecked_instance();
				class_definition::inline_assign_cells(node->inline_element(0), source, node->inline_stride());
				check_eq(std::string("3 6 3 6"), eng->execute("to_string(ps[0].x) + \" \" + to_string(ps[0].y) + \" \" + to_string(ps[2].x) + \" \" + to_string(ps[2].y)").as<std::string>());
				class_definition::inline_assign_cells(node->inline_element(2), source, node->inline_stride());   // the element onto itself
				check_eq((int64_t)6, node->inline_element(2)[field_slot_of(*eng, *node, "y")].as_int());
			}
			check_twins(R"(
class P { int x = 0; int y = 0; P(int a) { x = a; y = a * 2; } }
array<P> ps = [P(1), P(2), P(3)];
array<P> qs = [P(7)];
auto& first = ps[0];
auto& last = ps[2];
first = last;
last.x = 30;
qs[0] = first;
P local = last;
ps[1] = local;
local.y = 0;
print(ps[0].x, " ", ps[0].y, " ", ps[1].x, " ", ps[1].y, " ", ps[2].x, " ", qs[0].x, " ", qs[0].y);
)", "3 6 30 6 30 3 6\n");
		});

		test("an_object_held_past_its_elements_removal_keeps_its_fields_on_every_removal_path", [this]() {
			check_twins(R"(
class P {
	int x = 0;
	P(int a) { x = a; }
	function<int()> peek() { return [this]() { return x; }; }
	function<void(int)> poke() { return [this](int v) { x = v; }; }
}
array<P> a = [P(1), P(2), P(3), P(4), P(5), P(6)];
auto g5 = a[5].peek(); auto s5 = a[5].poke();
P popped = a.pop();
s5(55);
print(g5(), " ", popped.x, " ", a.size());
auto g1 = a[1].peek(); auto s1 = a[1].poke();
a.erase(1);
s1(22);
print(g1(), " ", a[1].x);
auto g0 = a[0].peek(); auto s0 = a[0].poke();
int gone = a.remove_if(p => p.x == 1);
s0(11);
print(g0(), " ", a[0].x, " ", a.size(), " ", gone);
auto gl = a[a.size() - 1].peek();
a.resize(1);
print(gl(), " ", a.size());
auto gk = a[0].peek(); auto sk = a[0].poke();
auto& fx = a[0].x;
for (int i = 0; i < 40; ++i) { a.push(P(100 + i)); }
fx = 8;
print(gk(), " ", a[0].x, " ", a.size());
a = [P(100)];
sk(9);
print(gk(), " ", a[0].x);
auto gc = a[0].peek();
a.clear();
print(gc(), " ", a.size());
)", "55 55 5\n22 3\n11 3 3 1\n5 1\n8 8 41\n9 100\n100 0\n");
		});

		test("a_reference_walk_declared_the_elements_class_reads_no_element_it_does_not_use", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			if (eng->get_backend_type() == backend_type::vm) {
				eng->execute(R"(
					class P { int x = 0; P(int a) { x = a; } }
					array<P> ps;
					for (int i = 0; i < 100; ++i) { ps.push(P(i)); }
					int n = 0;
					for (P& p : ps) { n += 1; }
					for (const P& p : ps) { n += 1; }
					void walk(array<P>& a) { int m = 0; for (P& p : a) { m += 1; } for (const P& p : a) { m += 1; } }
				)");
				const script_value array = eng->execute("ps");
				const script_array* node = array.deref().unchecked_array_node();
				check(node->is_inline(), "inline");
				check(node->inline_view_count() <= 1, "binding the loop variable made no element's object but a block alias's memo: " + std::to_string(node->inline_view_count()));   // top-level loops take program slots and close as a function's do
				eng->execute("walk(ps);");
				check(node->inline_view_count() <= 1, "a block's alias fills its memo over one view at most: " + std::to_string(node->inline_view_count()));
			}
			check_twins(R"(
class B { int b = 1; }
class D : B { int d = 2; D(int v) { d = v; } }
class P { int x = 0; P(int a) { x = a; } int twice() { return x * 2; } void bump(P& other) { other.x += x; } }
array<P> ps = [P(1), P(2), P(3)];
int s = 0;
for (P& p : ps) { p.x += 10; s += p.twice(); }
for (const P& p : ps) { s += p.x; }
for (P& p : ps) { for (P& q : ps) { if (!same_object(p, q)) { p.bump(q); } } }
void walk(array<P>& a) { for (P& p : a) { p.x += 1; P& again = p; again.x += 1; } }
walk(ps);
array<D> ds = [D(5), D(6)];
for (B& b : ds) { b.b += 1; }
for (D& d : ds) { s += d.b + d.d; }
var loose = ps;
for (P& p : loose) { s += p.x; p.x = 0; }
print(s, " ", ps[0].x, " ", ps[1].x, " ", ps[2].x, " ", ds[1].b);
for (P& p : ps) {
	ps.erase(0);
	try { print(p.x); } catch (e) { print("caught ", e); }
	break;
}
for (P& p : ps) {
	P& held = p;
	ps.push(P(99));
	held.x += 1000;
	print(p.x, " ", ps.size());
	break;
}
)", "327 83 72 49 2\ncaught Reference to a removed array element\n1072 3\n");
		});

		test("a_reload_keeps_the_objects_something_holds_as_the_elements_objects", [this]() {
			check_twins(R"(
class W { int a = 1; int b = 2; }
array<W> ws = [W(), W(), W()];
ws[1].a = 10;
auto held = reflect::instances("W");
@@ class W { int a = 1; int b = 2; int c = a + b; }
reflect::set(held[1], "a", 70);
print(ws[1].a, " ", ws[1].c, " ", reflect::get(held[2], "c"), " ", same_object(held[0], ws[0]), " ", held.size());
ws.push(W());
reflect::set(held[0], "c", 5);
print(ws[0].c, " ", ws[3].c, " ", ws.size());
)", "70 12 3 true 3\n5 3 4\n");
		});
		test("an_insert_opens_its_place_and_reads_its_source_there", [this]() {
			check_twins(R"jai(class P { int x = 0; float y = 0.0; bool even = false; var any; P(int n) { x = n; y = n * 0.5; even = n % 2 == 0; } int twice() { return x * 2; } }
class Q { int x = 0; float y = 0.0; char c = 'q'; Q(int n) { x = n; } }
string all(const array<Q>& a) { string r = ""; for (const Q& p : a) { r += `${p.x} `; } return r; }
array<Q> a;
for (int i = 0; i < 12; ++i) { a.insert(i / 2, Q(i)); } print("middle ", all(a));
for (int i = 0; i < 9; ++i) { a.insert(a.size(), Q(100 + i)); a.insert(0, Q(200 + i)); } print("ends ", all(a));
Q kept = Q(50); a.insert(0, kept); kept.x = 51; a.insert(a.size(), kept); print("named ", all(a), kept.x);
Q& v = a[3]; const Q& w = a[12]; Q& last = a[a.size() - 1]; a.insert(0, Q(60)); v.x += 1000; print("views ", v.x, " ", w.x, " ", last.x, " ", a[4].x);
a.insert(4, Q(61)); print("views ", v.x, " ", w.x, " ", last.x, " ", a[5].x, " ", a[4].x); a.insert(20, Q(62)); last.x = 7; print("views ", v.x, " ", w.x, " ", a[a.size() - 1].x);
a.insert(0, a[2]); a.insert(3, a[a.size() - 1]); a.insert(a.size(), a[0]); a[0].x = 8; print("own element ", all(a));
for (int i = 0; i < 40; ++i) { a.insert(1, a[1]); a[1].x = i; a.insert(a.size(), a[a.size() / 2]); } print("own while it grows ", v.x, " ", w.x, " ", last.x, " ", a.size(), " ", all(a));
a.insert(5, v); v.x = 1; print("through a reference ", a[5].x, " ", v.x);
for (Q& e : a) { if (a.size() < 150) { a.insert(0, Q(1)); } } print("while looped ", a.size());
array<P> ps; for (int i = 0; i < 6; ++i) { ps.insert(i / 2, P(i)); } string r = ""; for (P& e : ps) { r += `${e.x} ${e.y} ${e.even} ${e.any == null} ${e.twice()}, `; } print("kinds ", r);
int shrink() { a.clear(); return 5; } try { a.insert(2, Q(shrink())); } catch (e) { print("! ", e, " ", a.size()); }
int fill() { for (int i = 0; i < 20; ++i) { a.push(Q(300 + i)); } return 6; } a.insert(0, Q(fill())); print("grown by its argument ", all(a));
int drop_front() { a.remove(0); return 9; } Q& f = a[4]; a.insert(4, Q(drop_front())); print("shifted by its argument ", f.x, " ", all(a));
auto closed = [&f]() { return f.x; }; a.insert(0, Q(10)); a.insert(0, f); print("captured ", closed(), " ", a[0].x); a.clear(); try { print(closed()); } catch (e) { print("! ", e); })jai", R"out(middle 1 3 5 7 9 11 10 8 6 4 2 0 
ends 208 207 206 205 204 203 202 201 200 1 3 5 7 9 11 10 8 6 4 2 0 100 101 102 103 104 105 106 107 108 
named 50 208 207 206 205 204 203 202 201 200 1 3 5 7 9 11 10 8 6 4 2 0 100 101 102 103 104 105 106 107 108 51 51
views 1206 5 51 1206
views 1206 5 51 1206 61
views 1206 5 7
own element 8 60 50 7 208 207 61 1206 205 204 203 202 201 200 1 3 5 7 9 11 10 8 62 6 4 2 0 100 101 102 103 104 105 106 107 108 7 208 
own while it grows 1206 5 7 118 8 39 38 37 36 35 34 33 32 31 30 29 28 27 26 25 24 23 22 21 20 19 18 17 16 15 14 13 12 11 10 9 8 7 6 5 4 3 2 1 0 60 50 7 208 207 61 1206 205 204 203 202 201 200 1 3 5 7 9 11 10 8 62 6 4 2 0 100 101 102 103 104 105 106 107 108 7 208 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 9 
through a reference 1206 1
while looped 150
kinds 1 0.5 false true 2, 3 1.5 false true 6, 5 2.5 false true 10, 4 2.0 true true 8, 2 1.0 true true 4, 0 0.0 true true 0, 
! Cannot insert at index 2 of an array of size 0 0
grown by its argument 6 300 301 302 303 304 305 306 307 308 309 310 311 312 313 314 315 316 317 318 319 
shifted by its argument 303 300 301 302 303 9 304 305 306 307 308 309 310 311 312 313 314 315 316 317 318 319 
captured 303 303
! Reference to a removed array element
)out");
		});
		// a field reference holds its object raw: the object goes where a pop, a push, an insert or a literal takes it, and the reference with it
		test("an_object_a_field_reference_names_moves_as_a_boxed_one_does", [this]() {
			check_twins(R"JAI(class Plain { public: int n = 1; float f = 2.5; Plain() {} Plain(int v) { n = v; } int& own() { return n; } int& by_this() { return this.n; } Plain& me() { return this; } Plain& with(int v) { n = v; return this; } bool operator<(const Plain& o) { return n < o.n; } }
class Two { public: Plain a; Plain b; } class Box { public: array<Plain> in; Plain last() { return in.pop(); } void put(Plain p) { in.push(p); } int& name(int i) { return in[i].own(); } }
void told(string what, function<string()> f) { string said = ""; try { said = f(); } catch (e) { said = "raises " + to_string(e); } print(what, ": ", said); }
string all(array<Plain>& a) { string s = "["; for (const auto& p : a) { s += `${p.n} `; } return s + "]"; }
array<Plain> three() { return [Plain(1), Plain(2), Plain(3)]; }
Plain give(Plain& from) { return from; } void eat(Plain p, int& x) { x = 70; }
void rows() {
	told("declared", []() { array<Plain> a = three(); int& x = a[2].own(); Plain out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("declared, this.", []() { array<Plain> a = three(); int& x = a[2].by_this(); Plain out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("auto", []() { array<Plain> a = three(); int& x = a[2].own(); auto out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("var", []() { array<Plain> a = three(); int& x = a[2].own(); var out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("const", []() { array<Plain> a = three(); int& x = a[2].own(); const Plain out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("const ref", []() { array<Plain> a = three(); int& x = a[2].own(); const Plain& out = a.pop(); x = 90; return `${out.n} ${all(a)}`; });
	told("stored over", []() { array<Plain> a = three(); int& x = a[2].own(); Plain out(7); out = a.pop(); try { x = 90; } catch (e) { return `raises ${out.n}`; } return `${out.n} ${all(a)}`; });
	told("pushed", []() { array<Plain> a = three(); array<Plain> b; int& x = a[2].own(); b.push(a.pop()); x = 90; return `${all(b)} ${all(a)}`; });
	told("pushed to many", []() { array<Plain> a = three(); array<Plain> b = three(); int& x = a[2].own(); int& y = b[1].own(); b.push(a.pop()); x = 90; y = 80; for (int i = 0; i < 40; ++i) { b.push(Plain(i)); } x += 1; y += 1; return `${b[3].n} ${b[1].n} ${b.size()}`; });
	told("pushed back", []() { array<Plain> a = three(); int& x = a[2].own(); a.push(a.pop()); x = 90; return all(a); });
	told("inserted", []() { array<Plain> a = three(); int& x = a[2].own(); a.insert(0, a.pop()); x = 90; return all(a); });
	told("inserted elsewhere", []() { array<Plain> a = three(); array<Plain> b = three(); int& x = a[2].own(); int& y = b[2].own(); b.insert(1, a.pop()); x = 90; y = 80; return `${all(b)} ${all(a)}`; });
	told("inserted at the end", []() { array<Plain> a = three(); array<Plain> b; int& x = a[2].own(); b.insert(0, a.pop()); x = 90; return all(b); });
	told("stored in an element", []() { array<Plain> a = three(); int& x = a[2].own(); int& y = a[0].own(); a[0] = a.pop(); y = 80; try { x = 90; } catch (e) { return "raises " + all(a); } return all(a); });
	told("literal", []() { array<Plain> a = three(); int& x = a[2].own(); int& y = a[1].own(); array<Plain> b = [a.pop(), a.pop()]; x = 90; y = 80; return `${all(b)} ${all(a)}`; });
	told("map entry", []() { array<Plain> a = three(); map<string, Plain> m; int& x = a[2].own(); m["k"] = a.pop(); x = 90; return `${m["k"].n} ${all(a)}`; });
	told("map insert", []() { array<Plain> a = three(); map<string, Plain> m = {{"k", Plain(5)}}; int& x = a[2].own(); m["k"] = a.pop(); try { x = 90; } catch (e) { return `raises ${m["k"].n}`; } return `${m["k"].n}`; });
	told("map literal", []() { array<Plain> a = three(); int& x = a[2].own(); map<string, Plain> m = {{"k", a.pop()}}; x = 90; return `${m["k"].n}`; });
	told("entry taken", []() { map<string, Plain> m = {{"k", Plain(5)}}; int& x = m["k"].own(); Plain out = m["k"]; m.erase("k"); try { x = 90; } catch (e) { return `raises ${out.n}`; } return `${out.n}`; });
	told("entry pushed", []() { map<string, Plain> m = {{"k", Plain(5)}}; array<Plain> b; int& x = m["k"].own(); b.push(m["k"]); x = 90; return `${m["k"].n} ${all(b)}`; });
	told("entry stored", []() { map<string, Plain> m = {{"k", Plain(5)}}; array<Plain> b = three(); int& x = m["k"].own(); int& y = b[1].own(); b[1] = m["k"]; m["j"] = b[1]; x = 90; y = 80; return `${m["k"].n} ${m["j"].n} ${all(b)}`; });
	told("removed", []() { array<Plain> a = three(); int& x = a[1].own(); int& y = a[2].own(); a.remove(1); y = 80; try { x = 90; } catch (e) { return "raises " + all(a); } return all(a); });
	told("erased, then pushed", []() { array<Plain> a = three(); int& x = a[1].own(); a.remove(1); a.push(Plain(4)); a.push(Plain(5)); try { x = 90; } catch (e) { return "raises " + all(a); } return all(a); });
	told("array assigned", []() { array<Plain> a = three(); array<Plain> b = [Plain(7), Plain(8), Plain(9)]; int& x = a[1].own(); int& y = b[1].own(); a = b; y = 80; try { x = 90; } catch (e) { return `raises ${all(a)} ${all(b)}`; } return `${all(a)} ${all(b)}`; });
	told("array copied", []() { array<Plain> a = three(); int& x = a[1].own(); array<Plain> b = a; x = 90; return `${all(a)} ${all(b)}`; });
	told("array returned", []() { Plain keep(6); auto f = []() -> array<Plain> { array<Plain> mine = three(); int& x = mine[1].own(); x = 60; return mine; }; array<Plain> b = f(); return all(b); });
	told("array taken by a field", []() { array<Plain> a = three(); int& x = a[1].own(); Box box; box.in = a; a.clear(); try { x = 90; } catch (e) { return `raises ${all(box.in)}`; } return all(box.in); });
	told("array in an array", []() { array<array<Plain>> rows = [three(), three()]; int& x = rows[1][2].own(); array<Plain> last = rows.pop(); x = 90; return `${all(last)} ${all(rows[0])}`; });
	told("array in an array, element", []() { array<array<Plain>> rows = [three(), three()]; int& x = rows[1][2].own(); Plain out = rows[1].pop(); x = 90; return `${out.n} ${all(rows[1])}`; });
	told("returned", []() { Box box; box.in = three(); int& x = box.name(2); Plain out = box.last(); x = 90; return `${out.n} ${all(box.in)}`; });
	told("argument", []() { Box box; array<Plain> a = three(); int& x = a[2].own(); box.put(a.pop()); try { x = 90; } catch (e) { return `raises ${all(box.in)}`; } return all(box.in); });
	told("argument seen", []() { array<Plain> a = three(); int& x = a[2].own(); eat(a.pop(), x); return all(a); });
	told("a field takes it", []() { array<Plain> a = three(); int& x = a[2].own(); Two t; t.a = a.pop(); try { x = 90; } catch (e) { return `raises ${t.a.n}`; } return `${t.a.n}`; });
	told("constructed", []() { array<Plain> a = three(); int& x = a[2].own(); Two t{a.pop(), Plain(6)}; x = 90; return `${t.a.n} ${t.b.n}`; });
	told("shared", []() { array<Plain> a = three(); int& x = a[2].own(); shared_ptr<Plain> h = make_shared<Plain>(a.pop()); try { x = 90; } catch (e) { return `raises ${h.n}`; } return `${h.n}`; });
	told("of a popped field", []() { array<Plain> a = three(); int& x = a[2].own(); int v = a.pop().n; try { x = 90; } catch (e) { return `raises ${v}`; } return `${v}`; });
	told("called on the popped", []() { array<Plain> a = three(); int& x = a[2].own(); int v = a.pop().own(); try { x = 90; } catch (e) { return `raises ${v}`; } return `${v}`; });
	told("copy pushed", []() { Plain p(4); int& x = p.n; array<Plain> b; b.push(p); x = 90; b.push(p); p.n = 5; return `${all(b)} ${x}`; });
	told("copy pushed, method", []() { Plain p(4); int& x = p.own(); array<Plain> b; b.push(p); x = 90; b.insert(0, p); return `${all(b)} ${p.n}`; });
	told("an element pushed", []() { array<Plain> a = three(); int& x = a[1].own(); array<Plain> b; b.push(a[1]); x = 90; a.push(a[1]); x = 91; a.insert(0, a[1]); return `${all(a)} ${all(b)} ${x}`; });
	told("made and named", []() { array<Plain> b; Plain p(4); int& x = p.own(); b.push(give(p)); x = 90; return `${all(b)} ${p.n}`; });
	told("two references", []() { array<Plain> a = three(); int& x = a[2].own(); int& y = a[2].by_this(); Plain out = a.pop(); x = 90; y += 1; return `${out.n} ${x}`; });
	told("pops in turn", []() { array<Plain> a = three(); int& x = a[2].own(); int& y = a[1].own(); int& z = a[0].own(); Plain p = a.pop(); Plain q = a.pop(); Plain r = a.pop(); a.push(Plain(4)); x = 90; y = 80; z = 70; return `${p.n} ${q.n} ${r.n} ${all(a)}`; });
	told("sorted after", []() { array<Plain> a = three(); array<Plain> b = [Plain(9), Plain(8)]; int& x = a[2].own(); b.push(a.pop()); b.sort(); x = 90; return all(b); });
	told("removed after", []() { array<Plain> a = three(); array<Plain> b; int& x = a[2].own(); b.push(a.pop()); b.pop(); try { x = 90; } catch (e) { return "raises " + all(b); } return "wrote"; });
	told("path stays", []() { array<Plain> a = three(); int& x = a[2].n; Plain out = a.pop(); try { x = 90; } catch (e) { return `raises ${out.n}`; } return `${out.n}`; });
	told("loop", []() { int s = 0; array<Plain> a = three(); array<Plain> b; for (int i = 0; i < 200; ++i) { int& x = a[a.size() - 1].own(); if (i % 2 == 0) { Plain out = a.pop(); x = i; s += out.n; a.push(out); } else { b.push(a.pop()); x = i; s += b[b.size() - 1].n; a.push(b.pop()); } } return `${s} ${all(a)}`; });
	told("instances", []() { array<Plain> a = three(); int& x = a[2].own(); Plain out = a.pop(); array<Plain> b; int& y = a[1].own(); b.push(a.pop()); string s = "["; for (var p : reflect::instances("Plain")) { s += `${p.n} `; } return s + "]"; });
}
rows(); rows();)JAI", R"OUT(declared: 90 [1 2 ]
declared, this.: 90 [1 2 ]
auto: 90 [1 2 ]
var: 90 [1 2 ]
const: 90 [1 2 ]
const ref: 90 [1 2 ]
stored over: raises 3
pushed: [90 ] [1 2 ]
pushed to many: 91 81 44
pushed back: [1 2 90 ]
inserted: [90 1 2 ]
inserted elsewhere: [1 90 2 80 ] [1 2 ]
inserted at the end: [90 ]
stored in an element: raises [80 2 ]
literal: [90 80 ] [1 ]
map entry: 90 [1 2 ]
map insert: raises 3
map literal: 90
entry taken: raises 5
entry pushed: 90 [5 ]
entry stored: 90 5 [1 80 3 ]
removed: raises [1 80 ]
erased, then pushed: raises [1 3 4 5 ]
array assigned: raises [7 8 9 ] [7 80 9 ]
array copied: [1 90 3 ] [1 2 3 ]
array returned: [1 60 3 ]
array taken by a field: raises [1 2 3 ]
array in an array: [1 2 90 ] [1 2 3 ]
array in an array, element: 90 [1 2 ]
returned: 90 [1 2 ]
argument: raises [3 ]
argument seen: [1 2 ]
a field takes it: raises 3
constructed: 90 6
shared: 90
of a popped field: raises 3
called on the popped: raises 3
copy pushed: [4 90 ] 5
copy pushed, method: [90 4 ] 90
an element pushed: [91 1 91 3 90 ] [2 ] 91
made and named: [4 ] 90
two references: 91 91
pops in turn: 90 80 70 [4 ]
sorted after: [90 8 9 ]
removed after: raises []
path stays: raises 3
loop: 19900 [1 2 199 ]
instances: [3 1 2 ]
declared: 90 [1 2 ]
declared, this.: 90 [1 2 ]
auto: 90 [1 2 ]
var: 90 [1 2 ]
const: 90 [1 2 ]
const ref: 90 [1 2 ]
stored over: raises 3
pushed: [90 ] [1 2 ]
pushed to many: 91 81 44
pushed back: [1 2 90 ]
inserted: [90 1 2 ]
inserted elsewhere: [1 90 2 80 ] [1 2 ]
inserted at the end: [90 ]
stored in an element: raises [80 2 ]
literal: [90 80 ] [1 ]
map entry: 90 [1 2 ]
map insert: raises 3
map literal: 90
entry taken: raises 5
entry pushed: 90 [5 ]
entry stored: 90 5 [1 80 3 ]
removed: raises [1 80 ]
erased, then pushed: raises [1 3 4 5 ]
array assigned: raises [7 8 9 ] [7 80 9 ]
array copied: [1 90 3 ] [1 2 3 ]
array returned: [1 60 3 ]
array taken by a field: raises [1 2 3 ]
array in an array: [1 2 90 ] [1 2 3 ]
array in an array, element: 90 [1 2 ]
returned: 90 [1 2 ]
argument: raises [3 ]
argument seen: [1 2 ]
a field takes it: raises 3
constructed: 90 6
shared: 90
of a popped field: raises 3
called on the popped: raises 3
copy pushed: [4 90 ] 5
copy pushed, method: [90 4 ] 90
an element pushed: [91 1 91 3 90 ] [2 ] 91
made and named: [4 ] 90
two references: 91 91
pops in turn: 90 80 70 [4 ]
sorted after: [90 8 9 ]
removed after: raises []
path stays: raises 3
loop: 19900 [1 2 199 ]
instances: [3 1 2 ]
)OUT");
			check_twins(R"(
class W { int a = 1; int b = 2; int& own() { return a; } }
array<W> ws = [W(), W(), W()];
int& x = ws[1].own();
W& e = ws[2];
@@ class W { int a = 1; int b = 2; int c = a + b; int& own() { return a; } }
x = 70; e.b = 9;
print(ws[1].a, " ", ws[1].c, " ", ws[2].b, " ", ws.size());
ws.push(W());
W last = ws.pop();
ws.remove(0);
x = 71;
print(ws[0].a, " ", ws[1].b, " ", last.c, " ", ws.size());
ws.remove(0);
try { x = 72; print("wrote"); } catch (e) { print(e); }
)", "70 3 9 3\n71 9 3 2\nReference to a destroyed object\n");
		});

		test("an_object_made_of_a_temporary_is_the_temporary_whose_field_a_reference_names", [this]() {
			check_twins(R"JAI(class P { public: int n = 1; P() {} P(int v) { n = v; } int& own() { return n; } }
class Two { public: P a; P b; }
array<P> three() { return [P(1), P(2), P(3)]; }
string copied() { array<P> a = three(); int& x = a[2].own(); P t(a.pop()); x = 90; return `${t.n}`; }
string shared() { array<P> a = three(); int& x = a[2].own(); shared_ptr<P> h = make_shared<P>(a.pop()); x = 90; return `${h.n}`; }
string aggregate() { array<P> a = three(); int& x = a[2].own(); Two t{a.pop(), P(6)}; x = 90; return `${t.a.n} ${t.b.n}`; }
string pushed() { array<P> a = three(); int& x = a[2].own(); array<shared_ptr<P>> h; h.push(make_shared<P>(a.pop())); x = 90; return `${h[0].n}`; }
string named() { P p(3); int& x = p.own(); shared_ptr<P> h = make_shared<P>(p); x = 90; return `${h.n} ${p.n}`; }
for (int i = 0; i < 4; ++i) { print(`${copied()} | ${shared()} | ${aggregate()} | ${pushed()} | ${named()}`); })JAI",
				"90 | 90 | 90 6 | 90 | 3 90\n90 | 90 | 90 6 | 90 | 3 90\n90 | 90 | 90 6 | 90 | 3 90\n90 | 90 | 90 6 | 90 | 3 90\n");
		});

		test("a_field_copies_an_argument_whose_field_a_reference_names", [this]() {
			// the parameter dies with the constructor, and the reference to its field with it: the field is never the parameter's own object
			check_twins(R"JAI(class P { int x = 0; int y = 0; P(int a, int b) : x(a), y(b) {} int& rx() { return x; } }
class Hold { P p; Hold(P v) : p(v) {} }
class Two { int n; P p; Two(int k, P v) : n(k), p(v) {} }
void told(function<string()> f) { try { print(f()); } catch (e) { print("raises ", e); } }
for (int i = 0; i < 3; ++i) {
	told([]() { array<P> a = [P(10, 1), P(20, 2)]; int& r = a[1].rx(); Hold h(a.pop()); h.p.x = 777; return `${h.p.x} ${r}`; });
	told([]() { array<P> a = [P(10, 1), P(20, 2)]; int& r = a[1].rx(); Two t(3, a.pop()); t.p.x = 777; return `${t.n} ${t.p.x} ${r}`; });
	told([]() { array<P> a = [P(10, 1), P(20, 2)]; Hold h(a.pop()); int& r = h.p.rx(); r = 5; return `${h.p.x} ${h.p.y}`; });
})JAI", "raises Reference to a destroyed object\nraises Reference to a destroyed object\n5 2\nraises Reference to a destroyed object\nraises Reference to a destroyed object\n5 2\n"
				"raises Reference to a destroyed object\nraises Reference to a destroyed object\n5 2\n");
		});

		test("an_array_boxes_only_for_an_object_a_reference_names", [this]() {
			auto out = std::make_shared<std::ostringstream>();
			auto eng = twin_engine(true, out);
			eng->execute(R"(
				class P { int x = 0; P() {} P(int v) { x = v; } int& own() { return x; } }
				array<P> from = [P(1), P(2), P(3), P(4)];
				array<P> plain; array<P> copied; array<P> named;
				P kept(5); int& k = kept.x; int& v = kept.own();
				plain.push(from.pop()); plain.insert(0, P(6)); plain.push(plain.pop());
				copied.push(kept); copied.insert(0, kept); copied.push(from[0]);
				int& last = from[2].own(); named.push(from.pop()); last = 30;
			)");
			const bool vm = eng->get_backend_type() == backend_type::vm;
			check_eq(vm, layout_inline(*eng, "from"), "an array popped of a named object");
			check_eq(vm, layout_inline(*eng, "plain"), "objects no reference names");
			check_eq(vm, layout_inline(*eng, "copied"), "copies of a named object");
			check(!layout_inline(*eng, "named"), "the named object itself");
			check_eq(std::string("30 2 4 6 5 5 1"), eng->execute("`${named[0].x} ${from.size()} ${plain[1].x} ${plain[0].x} ${copied[0].x} ${copied[1].x} ${copied[2].x}`").as<std::string>());
		});

		// an insert's element is converted as a push's: a temporary moves in and a named value is copied, by one copy constructor
		test("an_insert_takes_its_element_as_a_push_does", [this]() {
			check_twins(R"jai(using math::vec3;
string log = ""; int copies = 0; int dead = 0;
void show(string n) { print(n, log, copies, dead); log = ""; copies = 0; dead = 0; }
class P { int x = 0; string s; P(int n) { x = n; s = `p${n}`; } }
class C { int x = 0; C(int n) { x = n; } C(const C& o) { x = o.x; ++copies; } ~C() { ++dead; } }
class H { shared_ptr<P> p; int n = 0; H(int k) { n = k; p = make_shared<P>(k); } }
class E { int t = 0; int seq; function<void()> act; var any; }
class D : P { int more = 5; D(int n) : super(n) {} }
string all(const array<P>& a) { string r = ""; for (const P& p : a) { r += `${p.x}${p.s} `; } return r; }
array<P> a;
for (int i = 0; i < 12; ++i) { a.insert(i / 2, P(i)); } log += all(a); show("middle");
P kept = P(50); a.insert(0, kept); kept.x = 51; a.insert(a.size(), kept); log += all(a) + `${kept.x}`; show("named");
P& v = a[3]; const P& w = a[12]; a.insert(0, P(60)); v.x += 100; log += `${v.x} ${w.x} ${a[4].x} `; a.insert(4, P(61)); log += `${v.x} ${w.x} ${a[5].x} ${a[4].x} `; show("views");
a.insert(0, a[2]); a.insert(3, a[a.size() - 1]); a.insert(a.size(), a[0]); a[0].x = 7; log += all(a); show("own element");
for (int i = 0; i < 20; ++i) { a.insert(1, a[1]); a[1].x = i; } log += `${v.x} ${w.x} ${a.size()} ${a[1].x} ${a[20].x} `; show("own while it grows");
a.insert(2, D(9)); log += `${a[2].x} ${a.size()} `; show("subclass");
array<C> c; for (int i = 0; i < 4; ++i) { c.insert(0, C(i)); } C ck = C(9); c.insert(2, ck); for (const C& e : c) { log += `${e.x} `; } show("copy constructor");
c.clear(); show("cleared");
array<H> h; for (int i = 0; i < 5; ++i) { h.insert(i / 2, H(i)); } for (const H& e : h) { log += `${e.n}${e.p.x}${e.p.use_count()} `; } H one = h[1]; h.insert(0, one); log += `${one.p.use_count()} ${h[0].p.x} `; show("handles inside");
array<shared_ptr<P>> hp; for (int i = 0; i < 4; ++i) { hp.insert(0, make_shared<P>(i)); } auto sp = make_shared<P>(8); hp.insert(2, sp); hp.insert(1, nullptr); for (const auto& e : hp) { if (e) { log += `${e.x}${e.use_count()} `; } else { log += "null "; } } show("handles");
array<E> q; for (int i = 0; i < 6; ++i) { int k = i; E e; e.t = i; e.act = [k]() { log += `k${k} `; }; if (i % 2 == 0) { e.any = [i]; } q.insert(i % 3, e); } for (E& e : q) { e.act(); log += `${e.t} ${e.any == null} `; } show("events");
array<string> s; s.insert(0, "b"); s.insert(0, "a"); string t = "zz"; s.insert(1, t); t += "!"; s.insert(3, s[1]); s[1] += "?"; log += s.join(","); show("strings");
array<int> n; for (int i = 0; i < 6; ++i) { n.insert(i / 2, i); } n.insert(6, true); log += n.join(","); array<float> f; f.insert(0, 1); f.insert(0, 2.5); log += " " + f.join(","); show("numbers");
array<array<int>> nn; array<int> row = [1, 2]; nn.insert(0, row); row.push(3); nn.insert(0, [7, 8]); nn.insert(1, nn[1]); nn[1][0] = 100; for (const auto& r : nn) { log += r.join("/") + " "; } show("rows");
array<var> m; m.insert(0, 1); m.insert(0, "x"); m.insert(1, P(3)); m.insert(1, [1, 2]); P mp = P(4); m.insert(0, mp); mp.x = 40; log += `${m[0].x} ${m[1]} ${m[2]} ${m[3].x} ${m[4]} `; show("vars");
array<vec3> vs; for (int i = 0; i < 4; ++i) { vs.insert(i / 2, vec3(i, i + 1, i + 2)); } for (const auto& e : vs) { log += `${e.x}${e.z} `; } show("vectors");
for (int i = 0; i < 2; ++i) { try { a.insert(99, P(1)); } catch (e) { print("!", e); } try { a.insert(-1, P(1)); } catch (e) { print("!", e); } try { var bad = "text"; n.insert(0, bad); } catch (e) { print("!", e); } }
array<P> g; int shrink() { g.clear(); return 5; } g.push(P(1)); g.push(P(2)); try { g.insert(2, P(shrink())); } catch (e) { print("!", e, g.size()); }
for (P& e : a) { if (a.size() < 60) { a.insert(0, P(1)); } } log += `${a.size()}`; show("while looped");)jai", R"out(middle1p1 3p3 5p5 7p7 9p9 11p11 10p10 8p8 6p6 4p4 2p2 0p0 00
named50p50 1p1 3p3 5p5 7p7 9p9 11p11 10p10 8p8 6p6 4p4 2p2 0p0 51p50 5100
views105 0 105 105 0 105 61 00
own element7p1 60p60 50p50 51p50 1p1 3p3 61p61 105p5 7p7 9p9 11p11 10p10 8p8 6p6 4p4 2p2 0p0 51p50 1p1 00
own while it grows105 0 39 19 0 00
subclass9 40 00
copy constructor3 2 9 1 0 54
cleared05
handles inside111 331 441 221 001 3 3 00
handles31 null 21 82 11 01 00
eventsk3 3 true k4 4 false k5 5 true k0 0 false k1 1 true k2 2 false 00
stringsa,zz?,b,zz00
numbers1,3,5,4,2,0,1 2.5,1.000
rows7/8 100/2 1/2 00
vars4 x [1, 2] 3 1 00
vectors1.03.0 3.05.0 2.04.0 0.02.0 00
!Cannot insert at index 99 of an array of size 40
!Cannot insert at index -1 of an array of size 40
!Cannot insert 'string' into array<int>
!Cannot insert at index 99 of an array of size 40
!Cannot insert at index -1 of an array of size 40
!Cannot insert 'string' into array<int>
!Cannot insert at index 2 of an array of size 00
while looped6000
)out");
		});
	}

	static uint32_t field_slot_of(engine& a_engine, const script_array& a_node, std::string_view a_field) {
		return a_node.inline_class()->field_slot(detail::engine_access::get_symbolizer(a_engine)->intern(a_field));
	}

	static bool same_view(engine& a_engine, const script_array& a_node, size_t a_index, const script_value& a_view) {
		const script_value again = a_node.get(a_index, &a_engine);
		return again.unchecked_object_handle().get() == a_view.unchecked_object_handle().get();
	}
};

} // namespace jai::foundry::tests

using inline_elements_tests = jai::foundry::tests::inline_elements_tests;
FOUNDRY_REGISTER(inline_elements_tests)
