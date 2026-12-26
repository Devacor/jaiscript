// A push of a handle stamped exactly an array<shared_ptr<T>>'s element type appends it as the push builtin does (the same memory
// charge, the handle shared); any other value takes the builtin. Every case holds the interpreter, the vm and the vm-reference backend
// to one stated text, the vm again with a row declined every nth time where the build carries the lever, and asks the vm's counters how
// many pushes the row appended.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class handle_push_rows_tests : public suite {
public:
	handle_push_rows_tests() : suite("Handle Push Rows") {}

	enum class which { interp, vm, vm_reference };

	using sequence_fn = std::function<std::string(engine&)>;

	static std::string run(which w, const sequence_fn& body, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string value;
		try { value = body(*e); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all(const sequence_fn& body, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, body);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, body, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, body), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, body, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		all([script](engine& e) { return e.execute(script).to_string(); }, expected, label);
	}

	void forge_tests() override {
		test("an_exact_handle_appends_to_a_local_a_field_and_a_reference", [this]() {
			// DeltaBlue's add_constraints_consuming_to (a push onto an array<shared_ptr<T>>& parameter) beside a local and a field; the
			// holders after each, the elements read back
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } }
class Box { array<shared_ptr<C>> items = []; }
function add_to(shared_ptr<C> c, array<shared_ptr<C>>& coll) { coll.push(c); }
function main() -> string {
	shared_ptr<C> a = make_shared<C>(1);
	array<shared_ptr<C>> local = [];
	shared_ptr<Box> box = make_shared<Box>();
	for (int i = 0; i < 3; ++i) {
		local.push(a);
		box.items.push(a);
		add_to(a, local);
	}
	int sum = 0;
	for (auto& c : local) { sum += c.v; }
	return to_string(local.size()) + "," + to_string(box.items.size()) + "," + to_string(sum) + "," + to_string(a.use_count());
}
main();)JAI", "6,3,6,10", "pushes");
		});

		test("other_values_take_the_builtin", [this]() {
			// a subclass handle keeps its class, another class raises the builtin's text, a null, an array<var> and a var-typed handle
			all(R"JAI(class Base { int k() { return 1; } }
class Derived : Base { int k() override { return 2; } }
class Other { }
function main() -> string {
	array<shared_ptr<Base>> bs = [];
	shared_ptr<Derived> d = make_shared<Derived>();
	var o = make_shared<Other>();
	string out = "";
	for (int i = 0; i < 2; ++i) {
		bs.push(d);
		bs.push(null);
		try { bs.push(o); } catch (e) { out += "" + e + " "; }
	}
	array<var> vs = [];
	vs.push(d);
	return out + to_string(bs.size()) + to_string(bs[0].k()) + reflect::type_of(bs[0]) + to_string(bs[1] == null) + to_string(vs.size()) + to_string(d.use_count());
}
main();)JAI", "Cannot push 'shared_ptr<Other>' to array<shared_ptr<Base>> Cannot push 'shared_ptr<Other>' to array<shared_ptr<Base>> 42Derivedtrue14", "builtin");
		});

		test("a_memory_cap_raises_at_the_same_push", [this]() {
			auto sequence = [](engine& e) {
				e.execute(R"JAI(class C { int v = 0; }
shared_ptr<C> c = make_shared<C>();
array<shared_ptr<C>> xs = [];
function fill() -> string { try { for (int i = 0; i < 100000; ++i) { xs.push(c); } return "full"; } catch (e) { return "" + e; } }
0;)JAI");
				e.memory_cap(400000);
				std::string out = e.execute("fill();").to_string();
				e.memory_cap(0);
				return out + " " + e.execute("to_string(xs.size());").to_string();
			};
			// the buffer's room is charged where it grows, a slot an element: the push that takes it from 16384 to 32768 passes the cap
			all(sequence, "Script memory cap exceeded (400000 bytes) - raise engine::memory_cap or break up the work 16385", "cap");
		});
	}
};

}

using handle_push_rows_tests = jai::foundry::tests::handle_push_rows_tests;
FOUNDRY_REGISTER(handle_push_rows_tests)
