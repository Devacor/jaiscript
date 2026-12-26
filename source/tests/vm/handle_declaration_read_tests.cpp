// A shared_ptr<T> or weak_ptr<T> declaration takes its initializer's handle as it is (it shares the referent, or raises: a class value
// never becomes a handle) and runs no user code taking it, so a subscript initializer reads the element without a reference holder,
// as an int, float, bool or char declaration's does. A declaration that copies (a class value, a container, auto, var) keeps the
// holder: it copies an lvalue and keeps a temporary. Every case holds the interpreter, the vm and the vm-reference backend to one
// stated text; the vm's listing shows which element reads are transient.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class handle_declaration_read_tests : public suite {
public:
	handle_declaration_read_tests() : suite("Handle Declaration Reads") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::string& script) {
		auto e = make_for(w);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
	}

	void forge_tests() override {
		test("a_handle_declaration_reads_its_element_as_a_value", [this]() {
			// a handle element into a shared_ptr<T> and a weak_ptr<T> declaration, from a local, a field and a map; holders after each; the
			// listing shows those reads transient and the auto and class-value declarations' reads minting
			const std::string script = R"JAI(array<string> log = [];
class C {
	int v = 0;
	C(int a) { v = a; }
	C(const C& o) { v = o.v + 100; log.push("copy" + to_string(o.v)); }
	~C() { log.push("die" + to_string(v)); }
}
class Box { array<shared_ptr<C>> hs = []; }
function main() -> string {
	array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2)];
	array<C> vals = [C(5)];
	map<string, shared_ptr<C>> m = {"a": make_shared<C>(3)};
	shared_ptr<Box> box = make_shared<Box>();
	box.hs = [make_shared<C>(4)];
	log = [];
	string out = "";
	for (int i = 0; i < 2; ++i) {
		shared_ptr<C> p = hs[i];
		weak_ptr<C> w = hs[1 - i];
		shared_ptr<C> q = m["a"];
		shared_ptr<C> r = box.hs[0];
		auto a = hs[0];
		C c = vals[0];
		out += to_string(p.v) + to_string(w.lock().v) + to_string(q.v) + to_string(r.v) + to_string(a.v) + to_string(c.v) + ":"
			+ to_string(p.use_count()) + to_string(q.use_count()) + to_string(r.use_count()) + " ";
	}
	for (auto& x : log) { out += x + " "; }
	return out;
}
main();)JAI";
			all(script, "12341105:322 21341105:222 copy5 die105 copy5 die105 ", "reads");
		});

		test("a_field_container_read_by_a_member_index_is_transient_into_a_handle", [this]() {
			// Richards' shape: a method's bare container field read at a member's value into a shared_ptr<T> and a weak_ptr<T> declaration
			// and into an auto one
			const std::string script = R"JAI(class C { int v = 0; C(int a) { v = a; } }
class Sched {
	array<shared_ptr<C>> blocks = [];
	string at(shared_ptr<C> key) {
		shared_ptr<C> t = blocks[key.v];
		weak_ptr<C> w = blocks[key.v - 1];
		auto a = blocks[key.v];
		return to_string(t.v) + to_string(w.lock().v) + to_string(a.v) + to_string(t.use_count());
	}
}
function main() -> string {
	shared_ptr<Sched> s = make_shared<Sched>();
	s.blocks = [make_shared<C>(0), make_shared<C>(1), make_shared<C>(2)];
	string out = "";
	for (int i = 1; i < 3; ++i) { out += s.at(s.blocks[i]) + " "; }
	return out;
}
main();)JAI";
			all(script, "1014 2124 ", "field reads");
		});

		test("a_temporary_container_dies_after_its_element_is_taken", [this]() {
			// the element of a temporary array: the array and its other elements die by the end of the declaration's statement, the
			// declared handle keeps its element, a null element declares a null
			all(R"JAI(array<string> log = [];
class C { int v = 0; C(int a) { v = a; } ~C() { log.push("die" + to_string(v)); } }
function make(int base) -> array<shared_ptr<C>> { return [make_shared<C>(base), make_shared<C>(base + 1), null]; }
function main() -> string {
	for (int i = 0; i < 2; ++i) {
		shared_ptr<C> p = make(10 * i)[0];
		log.push("declared" + to_string(p.v) + "/" + to_string(p.use_count()));
		shared_ptr<C> z = make(50)[2];
		log.push("null " + to_string(z == null));
	}
	string out = "";
	for (auto& x : log) { out += x + " "; }
	return out;
}
main();)JAI", "die1 declared0/1 die51 die50 null true die0 die11 declared10/1 die51 die50 null true die10 ", "temporaries");
		});

		test("a_callee_in_the_initializer_replaces_the_element_or_the_container", [this]() {
			// the index calls a function that replaces the element it reads, then one that replaces the whole container: the
			// declaration takes what the read finds after the index ran, the new container's element
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } }
array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2)];
function swap_first() -> int { hs[0] = make_shared<C>(7); return 0; }
function replace_all() -> int { hs = [make_shared<C>(8), make_shared<C>(9)]; return 1; }
function main() -> string {
	shared_ptr<C> p = hs[swap_first()];
	shared_ptr<C> q = hs[replace_all()];
	return to_string(p.v) + "," + to_string(q.v) + "," + to_string(p.use_count()) + "," + to_string(q.use_count());
}
main();)JAI", "7,9,1,2", "callees");
		});

		test("a_wrong_class_or_a_value_still_raises_its_text", [this]() {
			all(R"JAI(class C { int v = 1; }
class D { int v = 2; }
array<var> vs = [make_shared<D>(), C()];
function take(int i) -> string { try { shared_ptr<C> p = vs[i]; return to_string(p.v); } catch (e) { return "" + e; } }
take(0) + " | " + take(1);)JAI",
			    "Cannot initialize shared_ptr<C> with D: type must match or be a subclass | A C value does not become a handle: make_shared<C>(value) copies it into a new one", "refusals");
		});
	}
};

}

using handle_declaration_read_tests = jai::foundry::tests::handle_declaration_read_tests;
FOUNDRY_REGISTER(handle_declaration_read_tests)
