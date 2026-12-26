// docs/site/guide/07-classes.html "Copy constructors and assignment": a store into an element of an array<T> of a script class
// keeps the element's object and runs T's operator= when an overload takes the value, else the implicit copy assignment, a
// sibling class re-classing the object in place. The VM takes these stores without an element reference (the object element
// row of the fused store); every expected output is the interpreter's, which takes the general store.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class element_copy_assign_tests : public suite {
public:
	element_copy_assign_tests() : suite("Element Copy Assign") {}

	std::string printed(const std::string& a_program) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = make_engine();
		jai::stdlib::register_all(eng);
		eng->set_output_stream(out);
		eng->execute(a_program);
		return out->str();
	}

	void forge_tests() override {
		test("an_element_from_an_element_keeps_its_object", [this]() {
			// a member array copied element to element in a method, the expression value, self-assignment, a local source, a loop
			check_eq(std::string(R"~(3 30 30 same=true
moved 30
self 3 30
from local 9 90 local 91
loop 3 30 9 90
independent 7 30
result copy 7 8
)~"), printed(R"~(class Entry { int priority = 0; int cell = 0; Entry(int p, int c) { priority = p; cell = c; } }
class Heap {
	array<Entry> items;
	void up(int i, int parent) { items[i] = items[parent]; }
	int moved(int i, int parent) { return (items[i] = items[parent]).cell; }
}
Heap h;
h.items.push(Entry(1, 10));
h.items.push(Entry(2, 20));
h.items.push(Entry(3, 30));
Entry& r = h.items[0];
h.up(0, 2);
print("{} {} {} same={}", r.priority, r.cell, h.items[0].cell, same_object(r, h.items[0]));
print("moved {}", h.moved(1, 0));
h.items[2] = h.items[2];
print("self {} {}", h.items[2].priority, h.items[2].cell);
Entry local = Entry(9, 90);
h.items[1] = local;
local.cell = 91;
print("from local {} {} local {}", h.items[1].priority, h.items[1].cell, local.cell);
array<Entry> xs = [Entry(4, 40), Entry(5, 50)];
for (int i = 0; i < 2; ++i) { xs[i] = h.items[i]; }
print("loop {} {} {} {}", xs[0].priority, xs[0].cell, xs[1].priority, xs[1].cell);
xs[0].cell = 7;
print("independent {} {}", xs[0].cell, h.items[0].cell);
Entry e = (xs[1] = xs[0]);
e.cell = 8;
print("result copy {} {}", xs[1].cell, e.cell);
)~"));
		});

		test("a_user_operator_runs_once_and_no_copy_constructor_runs", [this]() {
			// operator= on each store, self-assignment included; the implicit copy assignment never copy-constructs
			check_eq(std::string(R"~(assign2->1  | 20 2
self assign2->2  | 20
 | 2 2
bcopy2  | 2
)~"), printed(R"~(string log = "";
class A {
	int v = 0;
	A(int x) { v = x; }
	A(const A& o) { v = o.v; log += "copy" + to_string(o.v) + " "; }
	void operator=(const A& o) { log += "assign" + to_string(o.v) + "->" + to_string(v) + " "; v = o.v * 10; }
}
class B {
	int v = 0;
	B(int x) { v = x; }
	B(const B& o) { v = o.v; log += "bcopy" + to_string(o.v) + " "; }
	~B() { log += "~B" + to_string(v) + " "; }
}
array<A> as = [A(1), A(2)];
log = "";
as[0] = as[1];
print("{} | {} {}", log, as[0].v, as[1].v);
log = "";
as[1] = as[1];
print("self {} | {}", log, as[1].v);
array<B> bs = [B(1), B(2)];
log = "";
bs[0] = bs[1];
print("{} | {} {}", log, bs[0].v, bs[1].v);
log = "";
B taken = bs[0];
print("{} | {}", log, taken.v);
log = "";
)~"));
		});

		test("handle_fields_share_and_the_replaced_object_dies_at_the_store", [this]() {
			// a handle member is shared (use_count), the replaced one dies inside the store, a string member is unshared at its first write
			check_eq(std::string(R"~(~P1 after | n=5 s=two id=2 uses=3
strings two! two
mid ~P2 
)~"), printed(R"~(string log = "";
class P { int id = 0; P(int x) { id = x; } ~P() { log += "~P" + to_string(id) + " "; } }
class H { int n = 0; shared_ptr<P> p; string s = "x"; }
array<H> hs;
hs.push(H());
hs.push(H());
hs[0].p = make_shared<P>(1);
hs[1].p = make_shared<P>(2);
hs[1].n = 5;
hs[1].s = "two";
shared_ptr<P> keep = hs[1].p;
log = "";
hs[0] = hs[1];
log += "after ";
print("{}| n={} s={} id={} uses={}", log, hs[0].n, hs[0].s, hs[0].p.id, keep.use_count());
hs[0].s += "!";
print("strings {} {}", hs[0].s, hs[1].s);
log = "";
hs[1].p = nullptr;
keep = nullptr;
log += "mid ";
hs[0] = H();
print("{}", log);
)~"));
		});

		test("a_sibling_class_reclasses_the_element_in_place", [this]() {
			// the levels the element loses die first, the slot reads the new class, references keep the object
			check_eq(std::string(R"~(~Tiger ~Cat ~Animal | Cat lives=9 same=true
Cat Cat
~Cat ~Animal Animal
caught Cannot assign 'Animal' to element of type 'Cat'
)~"), printed(R"~(string log = "";
class Animal { int legs = 4; ~Animal() { log += "~Animal "; } }
class Cat : Animal { int lives = 9; ~Cat() { log += "~Cat "; } }
class Tiger : Animal { int stripes = 30; ~Tiger() { log += "~Tiger "; } }
array<Animal> zoo = [Tiger(), Animal()];
Animal& first = zoo[0];
log = "";
zoo[0] = Cat();
log += "| ";
print("{}{} lives={} same={}", log, reflect::type_of(zoo[0]), cast<Cat&>(zoo[0]).lives, same_object(first, zoo[0]));
log = "";
zoo[1] = zoo[0];
print("{}{} {}", log, reflect::type_of(zoo[1]), reflect::type_of(zoo[0]));
log = "";
zoo[0] = Animal();
print("{}{}", log, reflect::type_of(zoo[0]));
array<Cat> cats = [Cat()];
var other = Animal();
try { cats[0] = other; print("stored {}", reflect::type_of(cats[0])); } catch (e) { print("caught {}", e); }
log = "";
)~"));
		});

		test("a_source_reached_through_the_targets_own_member", [this]() {
			// the source is the object a handle member of the target names, and the copy drops that handle
			check_eq(std::string(R"~(~2 | v=2 next=3
outer 7 7
~5 | v=5 next=true
)~"), printed(R"~(string log = "";
class Node { int v = 0; shared_ptr<Node> next; ~Node() { log += "~" + to_string(v) + " "; } }
array<Node> ns;
ns.push(Node());
ns[0].v = 1;
ns[0].next = make_shared<Node>();
ns[0].next.v = 2;
ns[0].next.next = make_shared<Node>();
ns[0].next.next.v = 3;
log = "";
ns[0] = ns[0].next;
log += "| ";
print("{}v={} next={}", log, ns[0].v, ns[0].next.v);
class Outer { array<Node> inner; }
Outer o;
o.inner.push(Node());
o.inner.push(Node());
o.inner[1].v = 7;
o.inner[0] = o.inner[1];
print("outer {} {}", o.inner[0].v, o.inner[1].v);
log = "";
ns.push(Node());
ns[1].v = 4;
ns[1].next = make_shared<Node>();
ns[1].next.v = 5;
Node& via = ns[1].next;
log = "";
ns[1] = via;
log += "| ";
print("{}v={} next={}", log, ns[1].v, ns[1].next == nullptr);
log = "";
)~"));
		});

		test("a_destructor_that_reshapes_the_array_during_the_store", [this]() {
			// the replaced member destructor pops and pushes the array mid-store: the element that took 9 is gone, a fresh one stands in its place
			check_eq(std::string(R"~(boom1 size2 | 2 5 0
boom2 size2 2 0
)~"), printed(R"~(string log = "";
class Item { int v = 0; shared_ptr<Bomb> b; }
array<Item> items;
class Bomb { int id = 0; ~Bomb() { log += "boom" + to_string(id) + " "; items.pop(); items.push(Item()); log += "size" + to_string(items.size()) + " "; } }
items.push(Item());
items.push(Item());
items[0].b = make_shared<Bomb>();
items[0].b.id = 1;
items[1].v = 5;
log = "";
items[0] = items[1];
log += "| ";
print("{}{} {} {}", log, items.size(), items[0].v, items[1].v);
items[1].b = make_shared<Bomb>();
items[1].b.id = 2;
Item src = Item();
src.v = 9;
log = "";
items[1] = src;
print("{}{} {}", log, items.size(), items[1].v);
log = "";
)~"));
		});

		test("a_parallel_body_copies_elements_and_refuses_a_reclass", [this]() {
			// index writes and zipped references in parallel_for; a re-class is refused there
			check_eq(std::string(R"~(sum 5997000
sum2 4000000
caught an assignment that changes an object's class is not admitted in a parallel body
)~"), printed(R"~(class Entry { int priority = 0; int cell = 0; }
class Wide : Entry { int extra = 1; }
array<Entry> src;
array<Entry> out;
for (int i = 0; i < 2000; ++i) { Entry e = Entry(); e.priority = i; e.cell = i * 2; src.push(e); out.push(Entry()); }
int n = src.size();
parallel_for (int i = 0; i < n; i++) { out[i] = src[i]; }
int sum = 0;
for (int i = 0; i < n; ++i) { sum += out[i].priority + out[i].cell; }
print("sum {}", sum);
parallel_for (auto& o, auto& s : out, src) { o = s; o.cell += 1; }
sum = 0;
for (int i = 0; i < n; ++i) { sum += out[i].cell; }
print("sum2 {}", sum);
array<Entry> mixed = [Entry(), Entry()];
array<Entry> wides = [Wide(), Wide()];
try { parallel_for (int i = 0; i < 2; i++) { mixed[i] = wides[i]; } print("mixed {}", reflect::type_of(mixed[0])); } catch (e) { print("caught {}", e); }
)~"));
		});

		test("stores_no_class_row_takes_keep_the_general_row", [this]() {
			// a converting store, a handle value, operator=(int), a var element
			check_eq(std::string(R"~(caught Cannot assign 'int' to element of type 'C'
converted 1
from handle 6 7
operator int 8
var element 3
)~"), printed(R"~(class C { int v = 0; C(int x) { v = x; } C() {} }
class Q { int v = 0; void operator=(int x) { v = x * 2; } }
array<C> cs = [C(1), C(2)];
var five = 5;
try { cs[0] = five; } catch (e) { print("caught {}", e); }
print("converted {}", cs[0].v);
shared_ptr<C> h = make_shared<C>(6);
cs[1] = h;
h.v = 7;
print("from handle {} {}", cs[1].v, h.v);
array<Q> qs = [Q()];
qs[0] = 4;
print("operator int {}", qs[0].v);
array<var> vs = [C(1)];
vs[0] = C(3);
print("var element {}", vs[0].v);
)~"));
		});

		test("a_reload_between_copies", [this]() {
			// a reload that reorders and adds fields moves the slots; one that adds operator= makes the next store run it
			auto out = std::make_shared<std::ostringstream>();
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			eng->set_output_stream(out);
			eng->execute("class Entry { int priority = 0; int cell = 0; } array<Entry> xs = [Entry(), Entry()]; xs[1].priority = 3; xs[1].cell = 4; xs[0] = xs[1]; print(xs[0].priority, \" \", xs[0].cell);");
			eng->execute("class Entry { int tag = 7; int cell = 0; int priority = 0; }");
			eng->execute("xs[1].tag = 8; xs[1].cell = 5; xs[0] = xs[1]; print(xs[0].priority, \" \", xs[0].cell, \" \", xs[0].tag);");
			eng->execute("class Entry { int tag = 7; int cell = 0; int priority = 0; void operator=(const Entry& o) { cell = o.cell + 100; } }");
			eng->execute("xs[0] = xs[1]; print(xs[0].priority, \" \", xs[0].cell, \" \", xs[0].tag);");
			check_eq(std::string("3 4\n3 5 8\n3 105 8\n"), out->str());
		});
	}
};

} // namespace jai::foundry::tests

using element_copy_assign_tests = jai::foundry::tests::element_copy_assign_tests;
FOUNDRY_REGISTER(element_copy_assign_tests)
