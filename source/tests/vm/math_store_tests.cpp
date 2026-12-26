// A math value stored to a name with no frame slot (a receiver field by its bare name, a program global) takes its temp form, as `this.x =
// ...` and a local do, and the name's store reads the temp: a loop holding such a statement runs in its block (the math row and a move onto
// the environment value), and the general path evaluates the arguments and raises as before. Each case holds the VM (proofs on and off, the
// reference mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class math_store_tests : public suite {
public:
	math_store_tests() : suite("Math Stores") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	struct outcome { std::string text; };

	static outcome run_on(form a_form, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void agrees(const std::string& a_script, const std::string& a_what, const std::string& a_expected) {
		const outcome interp = run_on(form::interpreter, a_script);
		check_eq(a_expected, interp.text, a_what + ": the interpreter");
		const outcome vm = run_on(form::vm, a_script);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_script, every).text, a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_math_value_stored_to_a_slotless_name_runs_in_the_block", [this]() {
			// a receiver field by its bare name (int and float, a nested pair, a unary, a float row and itrunc), the same through this.name, a
			// var field and program globals
			agrees(R"JAI(
int G = 0;
float GF = 0.0;
class E {
public:
	int x = 0; float f = 0.5; var v = 1;
	int fields(int n) { int t = 0; for (int i = 0; i < n; ++i) { x = math::max(-9, math::min(9, i - 5)); t += x; f = math::sqrt(f + i); t += math::itrunc(f); } return t; }
	int selfs(int n) { int t = 0; for (int i = 0; i < n; ++i) { this.x = math::max(-9, math::min(9, i - 5)); t += x; } return t; }
	int vars(int n) { int t = 0; for (int i = 0; i < n; ++i) { v = math::abs(i - 3); t += v; } return t; }
}
int globals(int n) { int t = 0; for (int i = 0; i < n; ++i) { G = math::min(i * 2, 7); GF = math::pow(1.5, i % 3); t += G; } return t; }
function run() -> string { E e; return `${e.fields(6)} ${e.x} ${e.f} ${e.selfs(5)} ${e.vars(5)} ${e.v} ${globals(5)} ${G} ${GF}`; }
run();
)JAI", "math values stored to slot-less names", "-7 0 2.7366023927992424 -15 7 1 19 7 1.5");
		});

		test("the_store_keeps_its_order_its_conversions_and_its_texts", [this]() {
			// an argument whose call writes the field ahead of the field's own read (C++17 argument order), an int field taking a float math value
			// (the field's declared type converts or raises as the general store does), a typed field over a var, and int abs of the minimum
			agrees(R"JAI(
class E {
public:
	int x = 0; int hits = 0; float g = 0.0;
	int bump() { x = x + 100; hits = hits + 1; return 3; }
	int order(int n) { int t = 0; for (int i = 0; i < n; ++i) { x = math::max(bump(), x - 1); t += x; } return t; }
	var w = "start";
	string kinds(int n) { string t = to_string(w); for (int i = 0; i < n; ++i) { w = math::max(i, 2.5); t += " " + to_string(w); } return t; }
	float widen(int n) { float t = 0.0; for (int i = 0; i < n; ++i) { g = math::max(i, 2); t += g; } return t; }
}
function run() -> string {
	E e; string out = `${e.order(4)} ${e.x} ${e.hits}`;
	out += " " + e.kinds(5);
	out += " " + to_string(e.widen(5)) + " " + to_string(e.g);
	try { for (int i = 0; i < 3; ++i) { e.x = math::abs(-9223372036854775807 - 1 + i); } } catch (err) { out += " raised: " + err; }
	return out;
}
run();
)JAI", "order, conversions and texts", "990 396 4 start 2.5 2.5 2.5 3 4 13.0 4.0 raised: Integer overflow in math::abs");
		});

		test("the_forms_that_stay_general", [this]() {
			// math::clamp (no pair composition matches its kernel for lo > hi or a NaN), a vector constructor and a math store outside any loop
			agrees(R"JAI(
class E {
public:
	int x = 0; math::vec2 p = math::vec2(0, 0);
	int clamps(int n) { int t = 0; for (int i = 0; i < n; ++i) { x = math::clamp(i - 3, -2, 2); t += x; } return t; }
	float vecs(int n) { float t = 0.0; for (int i = 0; i < n; ++i) { p = math::vec2(i, i * 2); t += p.y; } return t; }
}
int G = 0;
int once(int a) { G = math::max(-9, math::min(9, a)); return G; }
function run() -> string { E e; return `${e.clamps(7)} ${e.vecs(4)} ${math::clamp(5, 3, 1)} ${math::clamp(0, 3, 1)} ${once(40)}`; }
run();
)JAI", "the forms that stay general", "0 12.0 1 3 9");
		});
	}
};

}
using math_store_tests = jai::foundry::tests::math_store_tests;
FOUNDRY_REGISTER(math_store_tests)
