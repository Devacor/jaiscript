// A field initializer whose value set_initialized_field keeps as it is (a value of the declared scalar or string kind, a null or a handle
// stamped exactly the declared shared_ptr<T>, a null or a scalar into a var field) is written into the field's slot by a row the
// instance's class and method epoch key. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the
// vm again with a row declined every nth time where the build carries the lever, and asks the vm's counters how many stores the rows wrote.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace {
struct init_probe : jai::script_extensible {
	virtual ~init_probe() = default;
	int64_t hp = 3;
};
}

namespace jai::foundry::tests {

class field_init_rows_tests : public suite {
public:
	field_init_rows_tests() : suite("Field Init Rows") {}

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
		test("a_level_with_computed_fields_initializes_each_in_order", [this]() {
			// DeltaBlue's Variable: literals beside a container and a program-scope handle, so every field initializes in order; an
			// initializer reads an earlier field and logs, the stored null keeps its stamp, the handle its holders
			all(R"JAI(class Strength { int s = 0; Strength(int a) { s = a; } }
shared_ptr<Strength> WEAKEST = make_shared<Strength>(6);
array<string> log = [];
function note(string what, int v) -> int { log.push(what + to_string(v)); return v; }
class Variable {
	int value = 0;
	array<int> constraints = [];
	shared_ptr<Strength> walk_strength = WEAKEST;
	shared_ptr<Strength> none = null;
	int mark = note("mark", value + 1);
	float weight = 1.5;
	bool stay = true;
	string name = "";
	var any = 4;
	var empty = null;
	Variable(string a) { name = a; }
}
function main() -> string {
	string out = "";
	for (int i = 0; i < 3; ++i) {
		shared_ptr<Variable> v = make_shared<Variable>("v" + to_string(i));
		out += to_string(v.value) + to_string(v.constraints.size()) + to_string(v.walk_strength.s) + to_string(v.none == null) + to_string(v.mark)
			+ to_string(v.weight) + to_string(v.stay) + v.name + to_string(v.any) + to_string(v.empty == null) + " ";
	}
	for (auto& x : log) { out += x + " "; }
	return out + to_string(WEAKEST.use_count()) + " " + reflect::type_of(make_shared<Variable>("x").none);
}
main();)JAI", "006true11.5truev04true 006true11.5truev14true 006true11.5truev24true mark1 mark1 mark1 1 object", "levels");
		});

		test("values_the_row_does_not_keep_take_the_general_store", [this]() {
			// a subclass handle into a base field keeps its class, a float into an int field through a var raises the field's text, a
			// container and an enum stay the general store's
			all(R"JAI(class Base { int k() { return 1; } }
class Derived : Base { int k() override { return 2; } }
enum Color { red, green }
var sneaky = 2.5;
class Holder {
	shared_ptr<Base> b = make_shared<Derived>();
	Color c = Color::green;
	array<int> xs = [1, 2];
}
class Bad { int n = sneaky; }
function main() -> string {
	string out = "";
	for (int i = 0; i < 2; ++i) { shared_ptr<Holder> h = make_shared<Holder>(); out += to_string(h.b.k()) + reflect::type_of(h.b) + to_string(h.xs.size()) + " "; }
	try { shared_ptr<Bad> bad = make_shared<Bad>(); out += to_string(bad.n); } catch (e) { out += "" + e; }
	return out;
}
main();)JAI", "2Derived2 2Derived2 Cannot assign float to field 'n' of Bad (declared int)", "general");
		});

		test("a_reload_between_constructions_follows_the_new_layout", [this]() {
			auto sequence = [](engine& e) {
				e.execute(R"JAI(class Node { int id = 0; }
shared_ptr<Node> shared = make_shared<Node>();
class Box { int a = 1; shared_ptr<Node> n = shared; float w = 0.5; array<int> pad = []; }
function make() -> string { shared_ptr<Box> b = make_shared<Box>(); return to_string(b.a) + to_string(b.n == shared) + to_string(b.w); }
0;)JAI");
				std::string out;
				for (int i = 0; i < 3; ++i) { out += e.execute("make();").to_string() + " "; }
				e.execute("class Box { float w = 0.25; array<int> pad = []; shared_ptr<Node> n = shared; int a = 7; }");
				for (int i = 0; i < 3; ++i) { out += e.execute("make();").to_string() + " "; }
				e.execute("class Box { var a = 9; array<int> pad = []; var n = null; string w = \"w\"; }");
				for (int i = 0; i < 2; ++i) { out += e.execute("make();").to_string() + " "; }
				return out;
			};
			all(sequence, "1true0.5 1true0.5 1true0.5 7true0.25 7true0.25 7true0.25 9falsew 9falsew ", "reloads");
		});

		test("a_script_level_over_a_host_class", [this]() {
			const std::string script = R"JAI(class Node { int id = 0; }
class Layered : Probe { int extra = 2; array<int> list = []; shared_ptr<Node> n = null; Layered() : super() {} }
function main() -> string {
	string out = "";
	for (int i = 0; i < 3; ++i) { shared_ptr<Layered> l = make_shared<Layered>(); out += to_string(l.extra) + to_string(l.hp) + to_string(l.n == null); }
	return out;
}
main();)JAI";
			auto sequence = [script](engine& e) {
				dynamic_binder<init_probe>(e, "Probe").constructor<>().property("hp", &init_probe::hp).build();
				return e.execute(script).to_string();
			};
			all(sequence, "23true23true23true", "host");
		});
	}
};

}

using field_init_rows_tests = jai::foundry::tests::field_init_rows_tests;
FOUNDRY_REGISTER(field_init_rows_tests)
