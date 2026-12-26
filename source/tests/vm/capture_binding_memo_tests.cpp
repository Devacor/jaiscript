// An argument's capture asks how the callee binds its position, and a call site remembers the answer for a script method per class and
// method epoch. Each case moves what the answer depends on (the receiver's class, a redefinition, an overload added, a field that
// takes the name) under one call site, in the order a stale answer would show, and holds the interpreter, the vm and the vm-reference
// backend to one stated result.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class capture_binding_memo_tests : public suite {
public:
	capture_binding_memo_tests() : suite("Capture Binding Memo") {}

	enum class backend { interpreter, vm, vm_reference };

	static std::string run(backend which, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (which == backend::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	void same_everywhere(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		const std::string reference = run(backend::interpreter, steps);
		check_eq(expected, reference, what + " (interpreter)");
		check_eq(reference, run(backend::vm, steps), what + " (vm)");
		check_eq(reference, run(backend::vm_reference, steps), what + " (vm-reference)");
	}

	void forge_tests() override {
		// count(data, grow()): a by-value array parameter keeps the three elements data held when it was evaluated, a reference one sees four
		// (an override keeps the base's passing modes, so one site meets both modes through receivers of unrelated classes, or a reload)
		test("a_receiver_site_follows_its_receivers_class", [this]() {
			same_everywhere({ R"JAI(
class ByValue {
	array<int> data = [1, 2, 3];
	int grow() { data.push(9); return 0; }
	int count(array<int> a, int b) { return a.size(); }
}
class Sees {
	array<int> data = [1, 2, 3];
	int grow() { data.push(9); return 0; }
	int count(array<int>& a, int b) { return a.size(); }
}
function run(var o) -> int { o.data = [1, 2, 3]; return o.count(o.data, o.grow()); }
var by_value = new ByValue();
var by_reference = new Sees();
function rounds() -> string {
	string r = "";
	for (int i = 0; i < 3; ++i) { r = r + to_string(run(by_reference)) + "," + to_string(run(by_value)) + ";"; }
	return r;
}
rounds();)JAI" },
				"4,3;4,3;4,3;|", "receiver site, two classes");
		});

		test("a_sibling_site_follows_a_redefinition_and_an_added_overload", [this]() {
			const std::string head = "class Base {\n\tarray<int> data = [1, 2, 3];\n\tint grow() { data.push(9); return 0; }\n\tint run() { data = [1, 2, 3]; return count(data, grow()); }\n";
			same_everywhere({ head + "\tint count(array<int>& a, int b) { return a.size(); }\n}\nclass Leaf : Base { int pad = 0; }\nshared_ptr<Base> x = new Leaf();\n"
			                         "function twice() -> string { return to_string(x.run()) + \",\" + to_string(x.run()); }\ntwice();",
				head + "\tint count(array<int> a, int b) { return a.size() + 100; }\n}\nx = new Leaf();\ntwice();",
				head + "\tint count(array<int>& a, int b) { return a.size() + 200; }\n\tint count(array<int> a, string s) { return 0; }\n}\nx = new Leaf();\ntwice();",
				head + "\tint count(array<int> a, int b) { return a.size(); }\n}\nx = new Leaf();\ntwice();" },
				"4,4|103,103|204,204|3,3|", "sibling site, redefinitions");
		});

		// put(cur.v, retarget()): a reference parameter names the v of the object cur held when cur.v was evaluated
		test("a_receiver_site_follows_its_receivers_class_and_a_redefinition", [this]() {
			same_everywhere({ R"JAI(
class Box {
	int v = 1;
	int put(int a, int b) { return a; }
}
class RefBox { int put(int& a, int b) { a = a + 5; return a; } }
shared_ptr<Box> cur = null;
shared_ptr<Box> first = new Box();
shared_ptr<Box> spare = new Box();
function retarget() -> int { cur = spare; return 0; }
function through(var recv) -> int {
	cur = first; first.v = 1; spare.v = 50;
	return recv.put(cur.v, retarget());
}
var plain = new Box();
var ref = new RefBox();
function rounds() -> string {
	string r = "";
	for (int i = 0; i < 3; ++i) { r = r + to_string(through(plain)) + "," + to_string(through(ref)) + "," + to_string(first.v) + ";"; }
	return r;
}
rounds();)JAI",
				"class RefBox { int put(int a, int b) { return a + 100; } }\nref = new RefBox();\nrounds();",
				"class RefBox { int put(int& a, int b) { a = a + 5; return a; } }\nref = new RefBox();\nrounds();" },
				"1,6,6;1,6,6;1,6,6;|1,101,1;1,101,1;1,101,1;|1,6,6;1,6,6;1,6,6;|", "receiver site");
		});

		test("a_receiver_site_sees_a_callable_field_of_the_name", [this]() {
			same_everywhere({ R"JAI(
class Box {
	int v = 1;
	int put(int a, int b) { return a; }
}
class Holder {
	int v = 1;
	var put = null;
}
function take_ref(int& a, int b) -> int { a = a + 5; return a; }
shared_ptr<Box> cur = null;
shared_ptr<Box> first = new Box();
shared_ptr<Box> spare = new Box();
function retarget() -> int { cur = spare; return 0; }
function through(var recv) -> int {
	cur = first; first.v = 1; spare.v = 50;
	return recv.put(cur.v, retarget());
}
var box = new Box();
var holder = new Holder();
holder.put = take_ref;
function rounds() -> string {
	string r = "";
	for (int i = 0; i < 3; ++i) { r = r + to_string(through(box)) + "," + to_string(through(holder)) + "," + to_string(first.v) + ";"; }
	return r;
}
rounds();)JAI" },
				"1,6,6;1,6,6;1,6,6;|", "receiver site, a field of the name");
		});
	}
};

}

using capture_binding_memo_tests = jai::foundry::tests::capture_binding_memo_tests;
FOUNDRY_REGISTER(capture_binding_memo_tests)
