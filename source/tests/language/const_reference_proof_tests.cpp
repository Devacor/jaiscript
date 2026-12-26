// A const reference promises less than the copy it replaces (no write, checked at load), so wherever the read-only proofs take the copy
// they take the reference: a `const T&` local of a function leaves its by-value parameters' proof standing. The binds are counted
// (engine::parameter_alias_binds), and every program gives one text with the elision on and off, on both backends.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class const_reference_proof_tests : public suite {
public:
	const_reference_proof_tests() : suite("Const Reference Proofs") {}

	struct outcome { std::string text; uint64_t binds = 0; };

	static outcome run_on(bool vm, const std::string& script, bool alias) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->parameter_alias(alias);
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		result.binds = detail::engine_access::parameter_alias_binds(*e);
		return result;
	}

	// one text everywhere, and the number of parameter binds that shared their argument on each backend
	void binds(const std::string& script, const std::string& expected, uint64_t count, const std::string& what) {
		for (bool vm : { false, true }) {
			const std::string tag = what + (vm ? ": the vm" : ": the interpreter");
			const outcome off = run_on(vm, script, false);
			const outcome on = run_on(vm, script, true);
			check_eq(expected, off.text, tag + ", elision off");
			check_eq(expected, on.text, tag);
			check_eq(uint64_t(0), off.binds, tag + ", elision off: no bind shares");
			check_eq(count, on.binds, tag + ": binds that shared the argument");
		}
	}

	static constexpr const char* k_items = R"JAI(
class ItemDef { int price = 3; string name = "sword"; }
class Item { int code = 1; int level = 2; ItemDef own; }
array<ItemDef> ITEMS = [];
array<Item> WORN = [];
function fill() {
	ITEMS = []; WORN = [];
	for (int i = 0; i < 4; ++i) { ItemDef d; d.price = 3 + i; ITEMS.push(d); Item it; it.code = i; it.level = 10 * i; WORN.push(it); }
}
)JAI";

	void forge_tests() override {
		test("a_const_reference_local_to_another_object_keeps_the_parameter_proof", [this]() {
			// the copy and the const reference of the table's element read the same fields; the by-value parameter beside either is only read
			binds(std::string(k_items) + R"JAI(
function stat_copy(Item it, int code) -> int { ItemDef d = ITEMS[code]; return d.price + it.level; }
function stat_cref(Item it, int code) -> int { const ItemDef& d = ITEMS[code]; return d.price + it.level; }
fill();
int a = 0; int b = 0;
for (int i = 0; i < 8; ++i) { a += stat_copy(WORN[i & 3], i & 3); }
for (int i = 0; i < 8; ++i) { b += stat_cref(WORN[i & 3], i & 3); }
to_string(a) + " " + to_string(b)
)JAI", "156 156", 16, "a reference to a table's element");
		});

		test("a_const_reference_in_a_callee_keeps_its_callers_proof", [this]() {
			binds(std::string(k_items) + R"JAI(
function price_of(int code) -> int { const ItemDef& d = ITEMS[code]; return d.price; }
function worth(Item it) -> int { return price_of(it.code) * 2 + it.level; }
fill();
int s = 0;
for (int i = 0; i < 8; ++i) { s += worth(WORN[i & 3]); }
to_string(s)
)JAI", "192", 8, "a callee's reference");
		});

		test("a_const_reference_parameter_given_another_object_keeps_the_callers_proof", [this]() {
			// a table's element handed to a const T& parameter is read; handed to a T& the callee writes through, it is a write
			binds(std::string(k_items) + R"JAI(
function price(const ItemDef& d) -> int { return d.price; }
function bump(ItemDef& d) -> int { d.price += 1; return d.price; }
function worth(Item it) -> int { return price(ITEMS[it.code]) * 2 + it.level; }
function raised(Item it) -> int { return bump(ITEMS[it.code]) + it.level; }
fill();
int s = 0;
for (int i = 0; i < 8; ++i) { s += worth(WORN[i & 3]); }
int r = 0;
for (int i = 0; i < 4; ++i) { r += raised(WORN[i]); }
to_string(s) + " " + to_string(r)
)JAI", "192 82", 8, "a const reference parameter");
		});

		test("a_const_reference_to_the_parameter_itself_still_refuses", [this]() {
			// a reference to the parameter, or to an object inside it, is an alias of it: the proof is for a parameter nothing else names
			binds(std::string(k_items) + R"JAI(
function whole(Item it) -> int { const Item& r = it; return r.level; }
function part(Item it) -> int { const ItemDef& d = it.own; return d.price + it.level; }
fill();
int s = 0;
for (int i = 0; i < 8; ++i) { s += whole(WORN[i & 3]) + part(WORN[i & 3]); }
to_string(s)
)JAI", "264", 0, "an alias of the parameter");
		});

		test("a_const_reference_that_may_hold_a_destructor_refuses", [this]() {
			// a const reference of another type than its source holds a converted copy, and one that binds a temporary owns it: where
			// that value's death runs a destructor the proof cannot see past it, as with the copy
			binds(R"JAI(
string LOG = "";
class Noisy { int v = 1; ~Noisy() { LOG += "~"; } }
class Item { int level = 2; }
function make() -> Noisy { Noisy n; n.v = 5; return n; }
function held(Item it) -> int { const Noisy& n = make(); return n.v + it.level; }
array<Item> WORN = [Item(), Item()];
int s = 0;
for (int i = 0; i < 4; ++i) { s += held(WORN[i & 1]); }
to_string(s) + " " + LOG
)JAI", "28 ~~~~", 0, "a held temporary");
		});
	}
};

} // namespace jai::foundry::tests

using const_reference_proof_tests = jai::foundry::tests::const_reference_proof_tests;
FOUNDRY_REGISTER(const_reference_proof_tests)
