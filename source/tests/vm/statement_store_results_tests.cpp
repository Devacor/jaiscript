// A store in statement position pushes no result: the compiler marks a member store whose value the statement drops (op_set_member
// takes no POP after it) and an increment's no-result flag is the executor's to honor. Every case holds the
// interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the
// build carries the lever; the vm's listing shows the marked stores.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class statement_store_results_tests : public suite {
public:
	statement_store_results_tests() : suite("Statement Store Results") {}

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
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static size_t count(const std::string& text, const std::string& what) {
		size_t n = 0;
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) { ++n; }
		return n;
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
		test("statement_member_stores_push_no_result", [this]() {
			// a stack value into a frame slot's instance, a call's result as the base, a this-field base, an increment of a bare field and
			// of a local, a member store as an expression's value, a last holder replaced by a statement store (its destructor at the store)
			const std::string script = R"JAI(array<string> log = [];
class Node {
	int n = 0;
	int id = 0;
	shared_ptr<Node> link = null;
	Node(int a) { id = a; }
	~Node() { log.push("die" + to_string(id)); }
}
function pick(shared_ptr<Node> p) -> shared_ptr<Node> { switch (0) { default: { return p; } } }
class Owner {
	int count = 7;
	shared_ptr<Node> keep = make_shared<Node>(1);
	int ticks = 0;
	string run(shared_ptr<Node> p, int rounds) {
		int local = 0;
		for (int i = 0; i < rounds; ++i) {
			p.n = count;
			pick(p).n = count + 1;
			keep.n = count + 2;
			++ticks;
			local++;
			int r = (p.n = count + i);
			p.link = make_shared<Node>(10 + i);
			log.push("at" + to_string(i) + ":" + to_string(r));
		}
		return to_string(p.n) + "," + to_string(keep.n) + "," + to_string(ticks) + "," + to_string(local);
	}
}
function main() -> string {
	shared_ptr<Owner> o = make_shared<Owner>();
	string out = o.run(make_shared<Node>(2), 3);
	for (auto& x : log) { out += " " + x; }
	return out;
}
main();)JAI";
			all(script, "9,9,3,3 at0:7 die10 at1:8 die11 at2:9 die2 die12", "stores");
		});
	}
};

}

using statement_store_results_tests = jai::foundry::tests::statement_store_results_tests;
FOUNDRY_REGISTER(statement_store_results_tests)
