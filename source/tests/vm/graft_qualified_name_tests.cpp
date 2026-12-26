// A namespace's member named by its qualifier inside a grafted body (math::abs, string::to_upper, a user namespace's function or value)
// is no bare name: a sibling method using one grafts as a free function using one does, and the qualified name is resolved where the
// run resolves it for the call it replaces, in the engine's namespaces: a namespace function redefined between calls, a host function
// and a permission's verdict are the same from the grafted copy. A bare name the graft cannot resolve keeps the call with its stated
// rule. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined
// every nth time where the build carries the lever, and reads the vm's listing for which calls grafted.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class graft_qualified_name_tests : public suite {
public:
	graft_qualified_name_tests() : suite("Graft Qualified Names") {}

	enum class which { interp, vm, vm_reference };

	using setup_fn = std::function<void(engine&)>;

	static std::shared_ptr<engine> make_for(which w, const setup_fn& setup, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (setup) { setup(*e); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	// several executes on one engine: what each returns, joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, const setup_fn& setup, uint32_t miss_every = 0, std::string* listing = nullptr) {
		auto e = make_for(w, setup, miss_every);
		if (listing) { e->disassembly_sink([listing](const std::string& text, const std::string&) { *listing += text; *listing += "\n"; }); }
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		if (listing) { check_eq(run_steps(w, steps, setup, miss_every), values, "the listed run"); }
		return values;
	}

	std::string all(const std::vector<std::string>& steps, const std::string& expected, const std::string& label, const setup_fn& setup = {}) {
		const std::string oracle = run_steps(which::interp, steps, setup);
		check_eq(expected, oracle, label + ": expected");
		std::string listing;
		check_eq(oracle, run_steps(which::vm, steps, setup, 0, &listing), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps, setup), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, setup, every), label + ": a row declined every " + std::to_string(every)); }
		}
		return listing;
	}

	static bool has(const std::string& listing, const std::string& text) { return listing.find(text) != std::string::npos; }

	void forge_tests() override {
		test("a_sibling_method_using_math_grafts", [this]() {
			// A*'s distance: math::abs over the receiver's fields, called by bare name from a sibling, and min and max beside it
			const std::string l = all({R"JAI(
class Grid {
	int width = 7;
	int distance(int cell, int goal) { return math::abs(cell % width - goal % width) + math::abs(cell / width - goal / width); }
	int clamp_to(int v) { return math::max(0, math::min(v, width * width - 1)); }
	int total(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { s += distance(i * 5, 40) + clamp_to(i * 9 - 20); }
		return s;
	}
}
Grid g;
to_string(g.total(20));
)JAI"}, "819|", "math in a sibling");
			check_true(!has(l, "a bare name in a method the graft cannot resolve"), "no call is kept for its qualifier:\n" + l);
		});

		test("a_namespace_function_redefined_between_calls_is_the_grafted_copys", [this]() {
			// the grafted bodies call ns::bump by its qualifier, which the run resolves at each call (outside a loop, where the graft takes a call): the definition the second unit makes is
			// the one the third execute sees, as the method's own call sees it
			all({R"JAI(
namespace ns { int bump(int x) { return x + 1; } int base = 10; }
class C {
	int twice(int v) { return ns::bump(v) * 2 + ns::base; }
	int run() { int s = twice(0); s += twice(1); s += twice(2); return s; }
}
C c;
to_string(c.run());
)JAI", R"JAI(
namespace ns { int bump(int x) override { return x + 100; } }
ns::base = 1000;
0;
)JAI", "to_string(c.run());"}, "42|0|3606|", "redefined namespace function");
		});

		test("a_host_namespace_function_and_a_permission_are_the_same_from_the_graft", [this]() {
			// string::to_upper is the host's; crypto::sha256_file with the filesystem permission withdrawn raises the permission's text from the
			// grafted copy as from the method's frame
			all({R"JAI(
class T {
	bool loud(string s) { return string::to_upper(s) == "AB"; }
	int peek(string path) { return crypto::sha256_file(path).size(); }
	string run() {
		string out = "";
		if (loud("ab")) { out += "L"; }
		if (!loud("cd")) { out += "L"; }
		try { out += to_string(peek("nothing.txt")); } catch (e) { out += "[" + e + "]"; }
		return out;
	}
}
T t;
t.run();
)JAI"}, "LL[Insufficient permission: filesystem.]|", "host function and permission", [](engine& e) { e.disable(permissions::filesystem); });
		});

		test("an_unresolved_bare_name_keeps_the_call", [this]() {
			// a program-scope name the callee's class reads but the caller's class takes as its own member: the call stays, with the rule's text
			all({R"JAI(
int scale = 3;
class B { int f(int v) { return v * scale; } }
class A {
	int scale = 100;
	int run(B b) { int s = 0; for (int i = 0; i < 3; ++i) { s += b.f(i); } return s + scale; }
}
A a;
B b;
to_string(a.run(b));
)JAI"}, "109|", "unresolved bare name");
		});
	}
};

}

using graft_qualified_name_tests = jai::foundry::tests::graft_qualified_name_tests;
FOUNDRY_REGISTER(graft_qualified_name_tests)
