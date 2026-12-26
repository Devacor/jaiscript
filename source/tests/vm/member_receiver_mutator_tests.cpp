// A string or utf8_string mutator called on a member receiver (obj.field, this.field, a handle's field, an element's field, a member
// array's element) binds the member as its lvalue on every backend, the vm-reference mode's general call among them; container
// mutators beside them. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a
// row declined every nth time where the build carries the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class member_receiver_mutator_tests : public suite {
public:
	member_receiver_mutator_tests() : suite("Member Receiver Mutators") {}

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

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_string_mutator_writes_the_member_it_names", [this]() {
			// a value's field, a handle's field, this.field and a bare field in a method, an element's field, a nested chain, a member
			// array's element, a utf8_string field; a computed property stays a temporary
			all(R"JAI(class D { string s = "x"; utf8_string u = "ü"; string t = "y"; void m() { s.to_upper(); this.t.append("!"); this.u.append("u"); } string get() { return s; } }
class O { D d = D(); array<string> names = ["n"]; }
class P { string _n = "a"; string _get_n() { return _n; } }
function main() -> string {
	D v = D();
	v.s.append("1");
	v.u.append("v");
	shared_ptr<D> h = make_shared<D>();
	h.s.to_upper();
	h.m();
	array<D> ds = [D(), D()];
	ds[1].s.pad_left(3, '-');
	O o = O();
	o.d.s.append("o");
	o.d.m();
	o.names[0].to_upper();
	P p = P();
	p.n.to_upper();
	D w = D();
	string before = w.s;
	w.s.insert(0, ">");
	w.s.replace("x", "X");
	w.s.reverse();
	w.s.repeat(2);
	return v.s + v.u + "," + h.s + h.t + h.u + "," + ds[0].s + ds[1].s + "," + o.d.s + o.d.t + o.names[0] + "," + p.n + "," + before + w.s + w.get();
}
main();
)JAI", "x1üv,Xy!üu,x--x,XOy!N,a,xX>X>X>X>", "member receivers");
		});

		test("container_mutators_on_member_receivers", [this]() {
			all(R"JAI(class C {
	array<int> xs = [1, 2];
	map<string,int> m = {"a": 1};
	utf8_string u = "ü";
	void grow() { xs.push(9); this.xs.push(8); m.remove("a"); this.m.clear(); this.u.append("x"); }
}
C c = C();
c.xs.push(3);
c.xs.erase(0);
c.m.merge({"b": 2});
c.m.erase("a");
c.u.append("y");
shared_ptr<C> h = make_shared<C>();
h.xs.push(4);
h.m.merge({"c": 3});
h.grow();
array<C> arr = [C()];
arr[0].xs.push(5);
arr[0].m.merge({"d": 4});
arr[0].u.append("z");
to_string(c.xs) + " " + to_string(c.m) + " " + c.u + " | " + to_string(h.xs) + " " + to_string(h.m) + " " + h.u + " | " + to_string(arr[0].xs) + " " + to_string(arr[0].m) + " " + arr[0].u;
)JAI", "[2, 3] {\"b\": 2} üy | [1, 2, 4, 9, 8] {} üx | [1, 2, 5] {\"a\": 1, \"d\": 4} üz", "arrays, maps and a utf8 string");
		});
	}
};

}

using member_receiver_mutator_tests = jai::foundry::tests::member_receiver_mutator_tests;
FOUNDRY_REGISTER(member_receiver_mutator_tests)
