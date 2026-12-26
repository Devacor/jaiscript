// A bool function or method whose body is one return the checker proved grafts at a condition's leaf as that condition's branches: an if,
// a while or a for condition, its negation, the right side of && or || in a value or a condition, a ternary's condition. No result is
// declared, read or tested; the fallback branches on the real call's value. Every case holds the interpreter, the vm and the vm-reference
// backend to one stated text, the vm again with a row declined every nth time where the build carries the lever, and asks the listing
// whether the call grafted.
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

class graft_branch_tests : public suite {
public:
	graft_branch_tests() : suite("Graft Branch") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static std::string prelude() {
		return R"JAI(
string log = "";
class S { int v = 0; S(int a) { v = a; } ~S() { log += "~" + to_string(v) + " "; } }
bool weaker(shared_ptr<S> a, shared_ptr<S> b) { return a.v > b.v; }
bool odd(int x) { return x % 2 == 1; }
int calls = 0;
bool counted(int x) { calls = calls + 1; return x > 2; }
)JAI";
	}

	void forge_tests() override {
		test("a_bool_leaf_lands_as_its_conditions_branches", [this]() {
			const std::string script = prelude() + R"JAI(
function main() -> string {
	shared_ptr<S> a = make_shared<S>(3);
	shared_ptr<S> b = make_shared<S>(5);
	string out = "";
	if (weaker(a, b)) { out += "w"; } else { out += "s"; }
	if (!weaker(a, b)) { out += "n"; }
	int k = 0;
	while (odd(k) || k < 4) { k = k + 1; }
	out += to_string(k);
	for (int i = 0; !odd(i) || i < 3; ++i) { out += to_string(i); }
	bool both = k > 2 && odd(k);
	bool either = k > 9 || odd(k + 1);
	int t = odd(k) ? 1 : 2;
	int u = (k > 0 && weaker(b, a)) ? 3 : 4;
	out += " " + to_string(both) + to_string(either) + to_string(t) + to_string(u);
	return out + " " + to_string(a.use_count()) + to_string(b.use_count());
}
main() + " " + log;)JAI";
			all_steps({script}, "sn4012 falsetrue23 11 ~5 ~3 |", "the branches");
		});

		test("a_leaf_behind_a_short_circuit_runs_only_on_its_path", [this]() {
			const std::string script = prelude() + R"JAI(
function main() -> string {
	int hits = 0;
	for (int i = 0; i < 6; ++i) {
		bool a = i > 3 && counted(i);
		bool b = i < 2 || counted(i);
		int c = (i == 1 || counted(i)) ? 1 : 0;
		if (a) { ++hits; }
		if (b) { hits = hits + 10; }
		hits = hits + 100 * c;
	}
	return to_string(hits) + "," + to_string(calls);
}
main();)JAI";
			all_steps({script}, "452,11|", "the short circuits");
		});

		test("a_raise_in_the_leaf_leaves_through_its_frame", [this]() {
			// a null handle raises in the grafted body; the parameters die before the handler runs, as the call's frame would
			const std::string script = prelude() + R"JAI(
function main() -> string {
	shared_ptr<S> a = make_shared<S>(7);
	shared_ptr<S> n = null;
	string out = "";
	try { if (weaker(a, n)) { out += "w"; } } catch (e) { out += "caught:" + to_string(a.use_count()) + " "; }
	a = null;
	return out + log;
}
main();)JAI";
			all_steps({script}, "caught:1 ~7 |", "the raise");
		});

		test("a_leaf_the_branch_calls_grafts_a_level_down", [this]() {
			// a bool leaf landing as its condition's branches grafts the leaves its return's expression calls, two and three levels deep,
			// as a body's statement grafts its own; in a condition and as a value alike
			const std::string script = R"JAI(
int RNG = 1;
int step() { RNG = (RNG * 75 + 74) % 65537; return RNG; }
int bias(int n) { return n * 3 + 1; }
int pick(int n) { return bias(n) % 7; }
bool chance(int p) { return pick(p) < 4; }
bool lucky(int p) { return pick(p + step() % 2) < 3; }
function main() -> string {
	int hits = 0;
	int luck = 0;
	int kept = 0;
	for (int i = 0; i < 40; ++i) {
		if (chance(i)) { hits += 1; }
		bool c = chance(i + 1);
		if (c) { kept += 1; }
		if (lucky(i)) { luck += 1; }
	}
	return to_string(hits) + " " + to_string(kept) + " " + to_string(luck) + " " + to_string(RNG);
}
main();)JAI";
			all_steps({script}, "23 23 13 36199|", "nested leaves");
		});

		test("a_redefined_leaf_takes_the_real_call", [this]() {
			const std::vector<std::string> steps = {
				prelude() + "function probe(int x) -> int { if (odd(x)) { return 1; } return 0; }\nprobe(3);",
				"bool odd(int x) { return x % 2 == 0; }\nprobe(3);",
			};
			all_steps(steps, "1|0|", "the redefinition");
		});
	}
};

}

using graft_branch_tests = jai::foundry::tests::graft_branch_tests;
FOUNDRY_REGISTER(graft_branch_tests)
