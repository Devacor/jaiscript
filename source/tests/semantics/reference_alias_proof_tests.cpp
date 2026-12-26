// `auto& row = ROWS[i];` over a declared table of typed arrays: the reference has no type of its own, and its element reads prove as
// those of `array<int>& row = ROWS[i];` do (the checker's alias of a typed container, one level down). The proof only classes the
// reads; the typed rows guard the container at run time, so every program gives one text on the interpreter, the vm and the vm's
// reference mode, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class reference_alias_proof_tests : public suite {
public:
	reference_alias_proof_tests() : suite("Reference Alias Proofs") {}

	static std::string run_on(int mode, const std::string& script, bool proofs) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
		if (mode == 2) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		std::string result;
		try { result = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, run_on(0, script, proofs), tag + ": the interpreter");
			check_eq(expected, run_on(1, script, proofs), tag + ": the vm");
			check_eq(expected, run_on(2, script, proofs), tag + ": the vm's reference mode");
		}
	}

	static constexpr const char* k_rows = R"JAI(
array<array<int>> ROWS = [];
function fill() { ROWS = [[1, 2, 3, 4], [5, 6, 7, 8], [9, 10, 11, 12]]; }
)JAI";

	void forge_tests() override {
		test("an_untyped_reference_to_a_typed_tables_row_reads_typed", [this]() {
			everywhere(std::string(k_rows) + R"JAI(
function by_spelled(int n) -> int { array<int>& x = ROWS[1]; int s = 0; for (int i = 0; i < n; ++i) { s += x[i & 3]; } return s; }
function by_auto(int n) -> int { auto& x = ROWS[1]; int s = 0; for (int i = 0; i < n; ++i) { s += x[i & 3]; } return s; }
function by_var(int n) -> int { var& x = ROWS[1]; int s = 0; for (int i = 0; i < n; ++i) { s += x[i & 3]; } return s; }
function by_const_auto(int n) -> int { const auto& x = ROWS[1]; int s = 0; for (int i = 0; i < n; ++i) { s += x[i & 3]; } return s; }
function through_parameter(array<array<int>>& rows, int n) -> int { auto& x = rows[2]; int s = 0; for (int i = 0; i < n; ++i) { s += x[i & 3]; } return s; }
fill();
to_string(by_spelled(40)) + " " + to_string(by_auto(40)) + " " + to_string(by_var(40)) + " " + to_string(by_const_auto(40)) + " " + to_string(through_parameter(ROWS, 40))
)JAI", "260 260 260 260 420", "a row bound once");
		});

		test("the_row_a_callee_replaces_shows_through_and_a_removed_one_raises", [this]() {
			everywhere(std::string(k_rows) + R"JAI(
function swap(int i) { if (i == 5) { ROWS[1] = [100, 200, 300, 400]; } }
function replaced(int n) -> int { auto& x = ROWS[1]; int s = 0; for (int i = 0; i < n; ++i) { swap(i); s += x[i & 3]; } return s; }
function drop(int i) { if (i == 5) { ROWS.pop(); ROWS.pop(); } }
function removed(int n) -> string { auto& x = ROWS[1]; int s = 0; try { for (int i = 0; i < n; ++i) { drop(i); s += x[i & 3]; } } catch (e) { return to_string(s) + " " + e; } return to_string(s); }
fill();
string a = to_string(replaced(12));
fill();
a + " | " + removed(12)
)JAI", "1931 | 31 Reference to a removed array element", "a callee's effects");
		});

		test("an_untyped_table_and_a_table_of_maps_keep_their_reads", [this]() {
			// a var table declares nothing for its rows, and a map's value is not a proof source: both read as before
			everywhere(R"JAI(
var LOOSE = [[1, 2, 3, 4], [1.5, 2.5, 3.5, 4.5]];
array<map<string, int>> MAPS = [{"a": 3, "b": 4}];
function loose(int n) -> string { string out = ""; for (int k = 0; k < 2; ++k) { auto& x = LOOSE[k]; for (int i = 0; i < n; ++i) { out += to_string(x[i & 3]) + ","; } } return out; }
function maps(int n) -> int { auto& m = MAPS[0]; int s = 0; for (int i = 0; i < n; ++i) { s += m["a"] + m["b"]; } return s; }
loose(2) + " " + to_string(maps(10))
)JAI", "1,2,1.5,2.5, 70", "no proof where nothing is declared");
		});
	}
};

} // namespace jai::foundry::tests

using reference_alias_proof_tests = jai::foundry::tests::reference_alias_proof_tests;
FOUNDRY_REGISTER(reference_alias_proof_tests)
