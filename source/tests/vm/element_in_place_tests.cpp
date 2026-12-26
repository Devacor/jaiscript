// An array element's field read (`a[i].f`) and an element copy (`a[i] = a[j]`, `a[i] = v`) as rows that work where the array keeps its
// elements: an inline element's cells, a boxed element's instance. Every case holds the interpreter, the vm (inline and boxed), the
// vm-reference backend and the vm with a row declined every nth time (where the build carries the lever) to one stated text, and asks
// the vm's counters how many reads and copies the rows took.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_in_place_tests : public suite {
public:
	element_in_place_tests() : suite("Element In Place") {}

	enum class which { interp, vm, vm_boxed, vm_reference };

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_boxed) { detail::engine_access::inline_elements(*e, false); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { e->execute(script); }
		catch (const std::exception& ex) { *out << "raised: " << ex.what() << "\n"; }
		return out->str();
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script, 0), label + ": vm");
		check_eq(oracle, run(which::vm_boxed, script, 0), label + ": vm boxed");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("element_field_reads_in_loops_take_the_row_on_both_layouts", [this]() {
			// every container form (a local, a bare field, a by-reference parameter, a member container), every index form (a slot, a
			// literal, a computed index, a chain, an element of another array) and every destination (a declaration, a store, a compare, a
			// compound, an argument, a return)
			all(R"JAI(
class P { int a = 0; float b = 0.0; bool on = false; P(int x) { a = x; b = x * 0.5; on = x % 2 == 0; } }
class Bag { array<P> items; }
class H {
	array<P> items;
	int take(int x) { return x; }
	int first(int k) { for (int n = 0; n < 1; ++n) { return items[k].a; } return -1; }
	int reads(array<P>& r, Bag& bag, array<int>& idx) {
		int s = 0;
		for (int k = 0; k + 2 < items.size(); ++k) {
			int v = items[k].a;
			s = s + v;
			s += items[k + 1].a;
			if (items[k].a < items[k + 1].a) { ++s; }
			if (items[k].on) { s += 100; }
			float fb = items[2].b + items[k * 2 % 5 + 1].b;
			s += int(fb);
			s += take(items[k].a);
			s += r[k].a + bag.items[k + 1].a + items[idx[k]].a;
			s += first(k);
		}
		return s;
	}
}
H h;
Bag bag;
array<P> loc;
array<int> idx;
for (int i = 0; i < 9; ++i) { h.items.push(P(i)); bag.items.push(P(i * 3)); loc.push(P(i + 7)); idx.push(8 - i); }
print("{}", h.reads(loc, bag, idx));
int t = 0;
for (int k = 0; k < 8; ++k) { t += loc[k].a; int w = loc[k + 1].a; t = t + w; }
print("{}", t);
)JAI", "701\n176\n", "reads");
		});

		test("element_field_reads_outside_loops_take_the_row", [this]() {
			all(R"JAI(
class P { int a = 0; P(int x) { a = x; } }
class H {
	array<P> items;
	int reads(int k) {
		int s = items[k].a;
		s = s + items[k + 1].a;
		return s + items[0].a;
	}
}
H h;
for (int i = 0; i < 5; ++i) { h.items.push(P(i * 10)); }
print("{} {}", h.reads(1), h.reads(3));
)JAI", "30 70\n", "outside loops");
		});

		test("a_boxed_class_of_counted_fields_reads_in_place", [this]() {
			// a string field keeps the class boxed: the read copies the field, never the element's handle
			all(R"JAI(
class N { string name = ""; int n = 0; N(string s, int k) { name = s; n = k; } }
array<N> ns = [N("a", 1), N("bb", 2), N("ccc", 3)];
string all = "";
int total = 0;
for (int k = 0; k < ns.size(); ++k) { all += ns[k].name; total += ns[k].n; }
print("{} {} {}", all, total, ns[1].name.size());
)JAI", "abbccc 6 2\n", "counted fields");
		});

		test("element_copies_and_instance_stores_copy_in_place", [this]() {
			// a binary heap's moves (`items[i] = items[parent]`, `items[i] = last`, `items[i] = item`), int and float element copies, a copy
			// between two arrays of one class and a self copy
			all(R"JAI(class E { int priority = 0; int cell = 0; E(int p, int c) { priority = p; cell = c; } }
class Heap {
	array<E> items;
	void push(int priority, int cell) {
		E item = E(priority, cell);
		items.push(item);
		int i = items.size() - 1;
		while (i > 0) {
			int parent = (i - 1) / 2;
			if (items[parent].priority <= priority) { break; }
			items[i] = items[parent];
			i = parent;
		}
		items[i] = item;
	}
	E pop() {
		E top = items[0];
		E last = items.pop();
		int count = items.size();
		if (count > 0) {
			int i = 0;
			while (true) {
				int child = 2 * i + 1;
				if (child >= count) { break; }
				if (child + 1 < count && items[child + 1].priority < items[child].priority) { ++child; }
				if (last.priority <= items[child].priority) { break; }
				items[i] = items[child];
				i = child;
			}
			items[i] = last;
		}
		return top;
	}
}
Heap h;
int seed = 7;
for (int k = 0; k < 60; ++k) { seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF; h.push(seed % 1000, k); }
string out = "";
int sum = 0;
while (!h.items.empty()) { E e = h.pop(); sum = sum * 31 % 1000003 + e.priority * 7 + e.cell; }
print("{}", sum);
array<int> a = [5, 6, 7, 8];
array<float> fl = [0.5, 1.5, 2.5];
for (int k = 0; k < 3; ++k) { a[k] = a[k + 1]; fl[k] = fl[2 - k]; }
print("{} {} {} {} {} {} {}", a[0], a[1], a[2], a[3], fl[0], fl[1], fl[2]);
array<E> b = [E(1, 1), E(2, 2), E(3, 3)];
array<E> c = [E(9, 9), E(8, 8), E(7, 7)];
for (int k = 0; k < 3; ++k) { b[k] = c[2 - k]; b[k] = b[k]; }
print("{} {} {}", b[0].priority, b[1].cell, b[2].priority);
)JAI", "207751\n6 7 8 8 2.5 1.5 2.5\n7 8 9\n", "copies");
		});

		test("a_blocks_element_copy_declined_at_its_load_goes_on_in_the_block", [this]() {
			// a typed block's element copy runs from its load's miss path and stays in the block: a load the lever declines does the same
			all(R"JAI(class E { int priority = 0; int cell = 0; E(int p, int c) { priority = p; cell = c; } }
array<E> b = [E(1, 1), E(2, 2), E(3, 3)];
array<E> c = [E(9, 9), E(8, 8), E(7, 7)];
for (int k = 0; k < 3; ++k) { b[k] = c[2 - k]; b[k] = b[k]; }
print("{} {} {}", b[0].priority, b[1].cell, b[2].priority);
int s = 0;
for (int k = 0; k < 3; ++k) { b[k] = c[k]; s += k; b[2 - k] = b[k]; s += b[k].priority; }
print("{} {} {} {}", b[0].priority, b[1].cell, b[2].priority, s);
)JAI", "7 8 9\n7 8 7 27\n", "block copies");
		});

		test("a_copy_in_place_is_seen_through_references_receivers_and_field_references", [this]() {
			// an element reference, a field reference and a running method's this see the copied fields; a class with a copy constructor and
			// an operator= keeps the operator's calls
			all(R"JAI(class E { int v = 0; E(int x) { v = x; } int me(array<E>& a, int j) { a[0] = a[j]; return v; } }
array<E> items = [E(1), E(2), E(3), E(4)];
E& r = items[0];
int& f = items[2].v;
E keep = E(40);
for (int k = 1; k < 3; ++k) { items[0] = items[k]; print("{} {}", r.v, items[0].v); }
for (int k = 0; k < 1; ++k) { items[2] = items[3]; items[3] = keep; }
print("{} {} {}", f, items[3].v, keep.v);
for (int k = 0; k < 2; ++k) { print("{}", items[0].me(items, 3)); }
class K { int v = 0; K(int x) { v = x; } K(const K& o) { v = o.v; print("copy {}", v); } K& operator=(const K& o) { v = o.v + 100; print("assign {}", o.v); return this; } }
array<K> ks = [K(1), K(2)];
for (int k = 0; k < 2; ++k) { ks[k] = ks[1 - k]; }
print("{} {}", ks[0].v, ks[1].v);
)JAI", "2 2\n3 3\n4 40 40\n40\n40\nassign 2\nassign 102\n102 202\n", "seen");
		});

		test("a_loop_read_over_a_slot_or_a_bare_field_at_a_plain_index_takes_its_place", [this]() {
			// the lane's inline row, in loops no block takes (an open loop that copies an element): the array a local or a bare field, the
			// index a local, a constant, a typed temp or one plus or minus step of them; int, float and bool fields
			all(R"JAI(
class P { int a = 0; float b = 0.0; bool on = false; P(int x) { a = x; b = x * 0.5; on = x % 2 == 0; } }
class H {
	array<P> items;
	int reads() {
		int s = 0;
		int one = 1;
		int count = items.size();
		int k = 1;
		while (true) {
			if (k + 1 >= count) { break; }
			s += items[k].a;
			s += items[k + 1].a - items[k - 1].a;
			s += items[k + one].a + items[k - one].a;
			s += items[0].a + items[3].a;
			int child = 2 * k % count;
			if (child + 1 < count && items[child + 1].a < items[child].a) { ++s; }
			if (items[k].on) { s += 100; }
			float fb = items[k].b + items[k - 1].b;
			s += int(fb * 2.0);
			items[0] = items[0];
			++k;
		}
		return s;
	}
}
int local_reads() {
	array<P> loc;
	for (int i = 0; i < 9; ++i) { loc.push(P(i + 7)); }
	int t = 0;
	int k = 0;
	while (true) {
		if (k >= 8) { break; }
		t += loc[k].a;
		int w = loc[k + 1].a;
		t = t + w;
		if (loc[8 - k].on) { ++t; }
		loc[0] = loc[0];
		++k;
	}
	return t;
}
H h;
for (int i = 0; i < 9; ++i) { h.items.push(P(i * 3 % 7)); }
print("{}", h.reads());
print("{}", local_reads());
)JAI", "522\n180\n", "places");
		});

		test("a_place_whose_values_are_not_the_common_ones_reads_through_the_general_row", [this]() {
			// a string field, an index out of range or negative, a step that overflows, a float index, an array that turned boxed (a
			// subclass stored) and a reference container all keep their meaning
			all(R"JAI(
class N { string name = ""; int n = 0; N(string s, int k) { name = s; n = k; } }
class B { int x = 1; }
class D : B { int y = 2; D() { x = 5; } }
int sum(array<B>& r) { int s = 0; int k = 0; while (true) { if (k >= r.size()) { break; } s += r[k].x; r[0] = r[0]; ++k; } return s; }
string names() {
	array<N> ns = [N("a", 1), N("bb", 2), N("ccc", 3)];
	string all = "";
	int total = 0;
	int k = 0;
	while (true) { if (k >= 3) { break; } all += ns[k].name; total += ns[k].n; ns[0] = ns[0]; ++k; }
	return all + " " + to_string(total);
}
int mixed() {
	array<B> bs = [B(), B(), B()];
	int s = 0;
	int k = 0;
	while (true) { if (k >= 3) { break; } s += bs[k].x; bs[0] = bs[0]; ++k; }
	bs[1] = D();
	k = 0;
	while (true) { if (k >= 3) { break; } s += bs[k].x; bs[0] = bs[0]; ++k; }
	return s * 100 + sum(bs);
}
int edges(int big, var fi) {
	array<B> few = [B(), B()];
	int r = 0;
	int k = 1;
	try { while (true) { if (k >= 3) { break; } r += few[k + big].x; few[0] = few[0]; ++k; } } catch (e) { print("caught {}", e); }
	k = 0;
	try { while (true) { if (k >= 2) { break; } r += few[k - 1].x; few[0] = few[0]; ++k; } } catch (e) { print("caught {}", e); }
	try { while (true) { r += few[fi].x; few[0] = few[0]; } } catch (e) { print("caught {}", e); }
	k = 0;
	while (true) { if (k >= 3) { break; } r += few[k].x; few[0] = few[0]; ++k; }
	return r;
}
print("{}", names());
print("{}", mixed());
print("{}", edges(0x7FFFFFFFFFFFFFFF, 1.0));
)JAI", "abbccc 6\n1007\ncaught Integer overflow in '+'\ncaught Array index -1 out of bounds for array of size 2\ncaught Array index must be an integer\nraised: Array index 2 out of bounds for array of size 2\n", "place declines");
		});

		test("reads_the_row_cannot_serve_keep_their_meaning", [this]() {
			// a subclass element answers its own field through the general path (the row's class is another), an index out of range raises
			// its text
			all(R"JAI(
class B { int x = 1; }
class D : B { int y = 2; D() { x = 5; } }
array<B> bs = [B(), D(), B(), D()];
int s = 0;
for (int k = 0; k < bs.size(); ++k) { s += bs[k].x; }
print("{}", s);
array<B> few = [B()];
int r = 0;
for (int k = 0; k < 3; ++k) { r += few[k].x; }
print("{}", r);
)JAI", "12\nraised: Array index 1 out of bounds for array of size 1\n", "declines");
		});

		test("elements_of_every_buffer_copy_and_read_beside_each_other", [this]() {
			const std::string script = R"JAI(
class P { int a = 0; P(int x) { a = x; } }
class S { string name = ""; int n = 0; S(string s, int k) { name = s; n = k; } }
function rows() -> string {
	array<string> words = ["a", "bb", "ccc", "dddd", "e"];
	array<shared_ptr<P>> handles = [];
	map<int, P> table = {};
	array<var> mixed = [1, 2, 3, 4, 5];
	array<S> boxed = [];
	array<int> ints = [5, 4, 3, 2, 1];
	array<P> ps = [];
	for (int i = 0; i < 5; ++i) {
		handles.push(make_shared<P>(i * 2));
		table[i] = P(i * 3);
		boxed.push(S("s" + to_string(i), i));
		ps.push(P(i + 10));
	}
	int n = 0;
	for (int i = 0; i + 1 < 5; ++i) {
		words[i] = words[i + 1];
		n += words[i].size();
		handles[i] = handles[i + 1];
		shared_ptr<P> h = handles[i];
		handles[i + 1] = h;
		n += handles[i].a;
		n += table[i].a;
		P q = P(i);
		table[i] = q;
		mixed[i] = mixed[i + 1];
		boxed[i] = boxed[i + 1];
		n += boxed[i].n;
		ints[i] = ints[i + 1];
		ps[i] = ps[i + 1];
		P r = P(i + 20);
		ps[i + 1] = r;
		n += ps[i].a;
	}
	return to_string(n) + " " + words[0] + " " + to_string(mixed[0]) + " " + to_string(ints[0]) + " " + to_string(ps[0].a) + " " + to_string(handles[4].a);
}
int by_reference(array<string>& rw, array<shared_ptr<P>>& rh, array<P>& rp) {
	int n = 0;
	for (int i = 0; i + 1 < rw.size(); ++i) {
		rw[i] = rw[i + 1];
		n += rw[i].size();
		rh[i] = rh[i + 1];
		n += rh[i].a;
		rp[i] = rp[i + 1];
		n += rp[i].a;
	}
	return n;
}
print(rows());
array<string> w2 = ["x", "yy", "zzz"];
array<shared_ptr<P>> h2 = [make_shared<P>(1), make_shared<P>(2), make_shared<P>(3)];
array<P> p2 = [P(4), P(5), P(6)];
print(by_reference(w2, h2, p2));
)JAI";
			all(script, "108 bb 2 4 11 8\n21\n", "admission");
		});
	}
};

}

using element_in_place_tests = jai::foundry::tests::element_in_place_tests;
FOUNDRY_REGISTER(element_in_place_tests)
