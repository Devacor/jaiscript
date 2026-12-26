// An element alias declared in a loop a block runs (`var& row = T[k]`, `auto& e = es[k]`, `E& e = es[k]`, a range-for's by-reference
// variable) is the reference the declaration binds, whatever runs while it is live: a callee that erases or inserts below the element
// (the reference raises "moved"), removes it or empties the table (it raises "removed"), replaces the table (the reference stays with
// the old one), or replaces the element (it shows through). Every case holds the interpreter, the vm, the vm without proofs and the
// vm-reference backend to one result, the raised text included, and the vm again under the miss lever where the build has it.
// An element's temp (`T[k].x` read, `T[k].n += v` stored, no declaration) is no local: the general form gives it up at the instruction
// that reads it, so a block holds its alias through its last site and the next read indexes the table as it is then.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class block_alias_tests : public suite {
public:
	block_alias_tests() : suite("Block Aliases") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	struct outcome { std::string text; };

	static outcome run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); } catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	static std::string replaced(std::string a_text, const std::string& a_from, const std::string& a_to) {
		for (size_t at = a_text.find(a_from); at != std::string::npos; at = a_text.find(a_from, at + a_to.size())) { a_text.replace(at, a_from.size(), a_to); }
		return a_text;
	}

	// every backend gives the interpreter's result, which holds `expected` (a raised text, or the whole value)
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script).text;
		check(reference.find(a_expected) != std::string::npos, a_what + " (interpreter): " + reference + " holds " + a_expected);
		const outcome vm = run(backend::vm, a_script);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script).text, a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	struct change { const char* what; const char* code; const char* expected; };

	// `CHANGE` in the script is what the code under the alias does to the table once, the fourth time it runs
	void each_change(const std::string& a_script, const std::vector<change>& a_changes, const std::string& a_kind) {
		for (const change& c : a_changes) { same_everywhere(replaced(a_script, "CHANGE", c.code), c.expected, a_kind + ", " + c.what); }
	}

	static std::shared_ptr<engine> make(backend a_which) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	// the units run in order on one engine (a later one redefines what an earlier one compiled against); the last one's value
	static outcome run_units(backend a_which, const std::vector<std::string>& a_units, uint32_t a_miss_every = 0) {
		auto e = make(a_which);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { for (const std::string& unit : a_units) { result.text = e->execute(unit).to_string(); } } catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void units_same_everywhere(const std::vector<std::string>& a_units, const std::string& a_what) {
		const std::string reference = run_units(backend::interpreter, a_units).text;
		check(reference.rfind("throw:", 0) != 0, a_what + " runs on the interpreter: " + reference);
		const outcome vm = run_units(backend::vm, a_units);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run_units(backend::vm_no_proofs, a_units).text, a_what + " (vm, no proofs)");
		check_eq(reference, run_units(backend::vm_reference, a_units).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run_units(backend::vm, a_units, every).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	static constexpr const char* k_moved = "";
	static constexpr const char* k_removed = "Reference to a removed array element";

	void forge_tests() override {
		test("an_alias_of_a_row_is_the_reference_through_a_callee", [this]() {
			const std::string rows = R"JAI(
var T = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5]]; var U = [[10.0, 10.5], [20.0, 20.5], [30.0, 30.5], [40.0, 40.5]];
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
)JAI";
			const std::vector<change> changes = {
				{"an erase below it", "T.erase(0)", k_moved}, {"an insert below it", "T.insert(0, [9.0, 9.5])", k_moved}, {"its erase", "T.erase(1)", k_removed},
				{"the table cleared and filled", "T.clear(); T.push([8.0, 8.5]); T.push([7.0, 7.5])", k_removed}, {"the table replaced", "T = U", k_removed},
				{"the element replaced", "T[1] = [7.0, 7.5]", ""}, {"a reverse", "T.reverse()", ""}, {"a push", "T.push([5.0, 5.5])", ""}, {"an erase above it", "T.erase(3)", ""},
			};
			each_change(rows + R"JAI(
function run() -> float { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { var& row = T[1]; int a = change(i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; } return s + t; }
run();)JAI", changes, "a door call");
			// the callee entered raw calls the changer through its own door
			each_change(rows + R"JAI(
function through(int n) -> int { for (int k = 0; k < 2; ++k) { if (k == 1) { return change(n); } } return 0; }
function run() -> float { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { var& row = T[1]; int a = through(i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; } return s + t; }
run();)JAI", changes, "a raw call's own call");
			// a statement the block parks for
			each_change(R"JAI(
var T = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5]]; var U = [[10.0, 10.5], [20.0, 20.5], [30.0, 30.5], [40.0, 40.5]];
class Changer { int calls = 0; function change(int i) { calls += 1; switch (i) { case 3: CHANGE; break; default: break; } } }
function run() -> float { Changer c = Changer(); float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { var& row = T[1]; c.change(i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += i; t += i * 2; } return s + t; }
run();)JAI", changes, "a boundary statement");
			// the alias passed to the callee (the loop stays on the general form: a var& parameter given a var& alias)
			each_change(replaced(rows, "change(int i)", "change(var& held, int i)") + R"JAI(
function run() -> float { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { var& row = T[1]; int a = change(row, i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; } return s + t; }
run();)JAI", changes, "the alias as an argument");
		});

		test("an_alias_stays_with_a_table_another_owner_keeps", [this]() {
			same_everywhere(R"JAI(
var T = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5]]; var U = [[10.0, 10.5], [20.0, 20.5], [30.0, 30.5], [40.0, 40.5]];
function change(int i) -> int { switch (i) { case 1: T = U; break; default: break; } return i; }
function run() -> float { float s = 0.0; int t = 0; int i = 0; for (auto& unused : T) { var& row = T[i & 1]; int a = change(i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; i += 1; } return s + t; }
run();)JAI", "", "a range over the replaced table keeps it alive");
		});

		test("an_alias_of_a_class_value_is_the_reference_through_a_callee", [this]() {
			const std::string values = R"JAI(
class E { float x = 0.0; int n = 0; }
function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }
array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4)]; array<E> U = [mk(10.0, 10), mk(20.0, 20), mk(30.0, 30), mk(40.0, 40)];
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
)JAI";
			const std::vector<change> changes = {
				{"an erase below it", "T.erase(0)", k_moved}, {"an insert below it", "T.insert(0, mk(9.0, 9))", k_moved}, {"its erase", "T.erase(1)", k_removed},
				{"the table cleared and filled", "T.clear(); T.push(mk(8.0, 8)); T.push(mk(7.0, 7))", k_removed}, {"the table replaced", "T = U", k_removed},
				{"the element replaced", "T[1] = mk(7.0, 7)", ""}, {"a reverse", "T.reverse()", ""}, {"a push", "T.push(mk(5.0, 5))", ""}, {"an erase above it", "T.erase(3)", ""},
			};
			each_change(values + R"JAI(
function run() -> float { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { auto& e = T[1]; int a = change(i); float x = e.x; int n = e.n; s += x; t += n; t += a; } return s + t; }
run();)JAI", changes, "auto& over a class value");
			each_change(values + R"JAI(
function run() -> float { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { E& e = T[1]; int a = change(i); float x = e.x; int n = e.n; s += x; t += n; s += a; e.n += 1; } return s + t; }
run();)JAI", changes, "a class reference");
		});

		test("a_class_reference_only_its_frame_holds_judges_what_it_names", [this]() {
			// the callee stores another class into the element under a class reference only its own frame's slot holds: its next touch
			// raises, as every declared reference's does (docs/site/guide/03-value-semantics.html "A reference keeps its type")
			same_everywhere(R"JAI(
class A { int n = 1; } class B { int n = 4; }
array<var> items = [A()];
void replace(array<var>& input) { input[0] = B(); }
int collect(array<var>& input) { int total = 0; int size = input.size(); for (int i = 0; i < size; ++i) { A& item = input[i]; int before = item.n; replace(input); total += item.n; } return total; }
collect(items);)JAI", "Reference to an 'A' now names a 'B'", "a class reference over a replaced element");
			same_everywhere(R"JAI(
class A { int n = 1; } class B { int n = 4; }
array<var> items = [A(), A(), A(), A(), A(), A()];
void replace(array<var>& input, int at) { if (at == 4) { input[at] = B(); } }
int collect(array<var>& input) { int total = 0; int size = input.size(); for (int i = 0; i < size; ++i) { A& item = input[i]; int before = item.n; replace(input, i); total += item.n; total += before; } return total; }
string r = ""; try { r = to_string(collect(items)); } catch (e) { r = e; } r;)JAI", "Reference to an 'A' now names a 'B'", "a class reference over the fifth element replaced");
			same_everywhere(R"JAI(
class A { int n = 1; } class D : A { D() { n = 2; } }
array<var> items = [A(), A(), A(), A(), A(), A()];
void replace(array<var>& input, int at) { if (at % 2 == 1) { input[at] = D(); } }
int collect(array<var>& input) { int total = 0; int size = input.size(); for (int i = 0; i < size; ++i) { A& item = input[i]; int before = item.n; replace(input, i); total += item.n * 10; total += before; } return total; }
collect(items);)JAI", "96", "a class reference over elements replaced by a derived class");
		});

		test("a_class_reference_that_carries_its_type_judges_what_it_names", [this]() {
			// a range-for variable, and a class reference whose value reaches another binding: every touch judges the element it names now
			same_everywhere(R"JAI(
class A { int n = 1; } class B { int n = 4; }
array<var> items = [A(), A(), A()];
void replace(array<var>& input, int at) { input[at] = B(); }
int collect(array<var>& input) { int total = 0; int i = 0; for (A& item : input) { int before = item.n; replace(input, i); total += item.n; total += before; i += 1; } return total; }
collect(items);)JAI", "Reference to an 'A' now names a 'B'", "a range-for class variable over a replaced element");
			same_everywhere(R"JAI(
class A { int n = 1; } class B { int n = 4; }
array<var> items = [A(), A(), A()];
void replace(array<var>& input, int at) { input[at] = B(); }
int peek(A& a) { return a.n; }
int collect(array<var>& input) { int total = 0; for (int i = 0; i < 3; ++i) { A& item = input[i]; int before = peek(item); replace(input, i); total += item.n; total += before; } return total; }
collect(items);)JAI", "Reference to an 'A' now names a 'B'", "a class reference handed to a function, over a replaced element");
		});

		test("an_alias_into_a_field_table_is_the_reference_through_a_callee", [this]() {
			each_change(R"JAI(
class Holder { var rows = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5]]; }
var U = [[10.0, 10.5], [20.0, 20.5], [30.0, 30.5], [40.0, 40.5]];
function change(Holder& h, int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
function run() -> float { Holder h = Holder(); float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { var& row = h.rows[1]; int a = change(h, i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; } return s + t; }
run();)JAI", {
				{"an erase below it", "h.rows.erase(0)", k_moved}, {"an insert below it", "h.rows.insert(0, [9.0, 9.5])", k_moved}, {"its erase", "h.rows.erase(1)", k_removed},
				{"the table replaced", "h.rows = U", k_removed}, {"the element replaced", "h.rows[1] = [7.0, 7.5]", ""}, {"a push", "h.rows.push([5.0, 5.5])", ""},
			}, "a field's table");
		});

		test("an_alias_over_an_array_element_rebinds_by_its_row", [this]() {
			// an alias that admits any array and whose sites are all element sites (GLOOM's `auto& table = remaps[tint * 5 + level]`) rebinds by the
			// element row C_REBIND_ELEM, its index's fold lowered ahead of it; an element the row does not take runs C_REBIND, which misses onto the
			// general declaration
			auto listing_of = [](const std::string& a_script) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				std::string listing;
				e->disassembly_sink([&listing](const std::string& a_listing, const std::string&) { listing += a_listing; listing += "\n"; });
				try { e->execute(a_script); } catch (const std::exception&) {}
				return listing;
			};
			const std::string tables = R"JAI(
var remaps = [];
for (int t = 0; t < 3; ++t) { for (int l = 0; l < 5; ++l) { var row = []; for (int p = 0; p < 8; ++p) { row.push(t * 100 + l * 10 + p); } remaps.push(row); } }
function shade(int tint, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int level = i % 5; auto& table = remaps[tint * 5 + level]; s += table[i % 8]; table[(i + 1) % 8] += 1; } return s; }
function single(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 15; var& row = remaps[k]; s += row[0] + row[7]; } return s; }
function ranged() -> int { int s = 0; for (auto& row : remaps) { s += row[3]; row[2] = s; } return s; }
)JAI";
			for (const char* call : {"shade(2, 40);", "single(45);", "ranged() + ranged();"}) {
				const std::string script = tables + call;
				same_everywhere(script, "", call);
			}
			// off the row: an element that is no array, an index past the end, a fold that overflows, a table a callee replaces
			same_everywhere(tables + "remaps[7] = 5; single(45);", "", "an element that is no array");
			same_everywhere(tables + "single(45); remaps.erase(14); single(45);", "", "an index past the end");
			same_everywhere(tables + "shade(4611686018427387904, 3);", "", "a fold that overflows");
			same_everywhere(tables + R"JAI(
var other = [[1, 2, 3, 4, 5, 6, 7, 8]];
function swap(int i) -> int { if (i == 6) { remaps = other; } return i; }
function swapped(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 3; var& row = remaps[k]; int a = swap(i); s += row[0] + a; } return s; }
function guarded(int n) -> string { try { return to_string(swapped(n)); } catch (e) { return "caught|" + e; } }
guarded(12);)JAI", "", "a graft replacing the table");
		});

		test("an_instance_element_s_member_container_is_its_alias_s_site", [this]() {
			// `for (auto& ch : chunks) { ... ch.odist[ci] ... }` (GLOOM's column loops): each binding takes the element's field array as the
			// container of the alias's element sites, where every entry missed at its first binding
			const std::string chunks = R"JAI(
class Chunk { int x0 = 0; int x1 = 0; array<float> odist = []; Chunk(int a, int b) { x0 = a; x1 = b; for (int k = 0; k < b - a; ++k) { odist.push(k * 0.5 + a); } } }
array<Chunk> WS = [];
for (int i = 0; i < 6; ++i) { WS.push(Chunk(i * 3, i * 3 + 3)); }
array<float> OTHER = [9.0, 8.0, 7.0];
function columns() -> float { float s = 0.0; int x = 0; for (auto& ch : WS) { int cols = ch.x1 - ch.x0; for (int ci = 0; ci < cols; ++ci) { float d = ch.odist[ci]; s += d * x; x = x + 1; } } return s; }
function indexed() -> float { float s = 0.0; for (int i = 0; i < WS.size(); ++i) { auto& ch = WS[i]; s += ch.odist[0] + ch.odist[2]; ch.odist[1] = s; } return s; }
function relabel(int i) -> int { if (i == 2) { WS[3].odist = OTHER; } if (i == 4) { WS[5] = Chunk(1, 4); } return i; }
function changing() -> float { float s = 0.0; int i = 0; for (auto& ch : WS) { int a = relabel(i); s += ch.odist[1] * a + ch.x0; i += 1; } return s; }
)JAI";
			const std::string range = chunks + "columns() + columns();";
			same_everywhere(range, "", "a range variable's member container");
			const std::string alias = chunks + "indexed() + indexed();";
			same_everywhere(alias, "", "an element alias's member container read and stored");
			same_everywhere(chunks + "changing() + changing();", "", "a callee replacing the field and the element");
			same_everywhere(chunks + "WS[2].odist = []; columns();", "", "a field too short for its columns");
		});

		test("a_range_variable_by_reference_is_the_reference_through_a_callee", [this]() {
			const std::vector<change> changes = {
				{"an erase below it", "T.erase(0)", ""}, {"an insert below it", "T.insert(0, mk(9.0, 9))", ""}, {"its erase", "T.erase(3)", ""},
				{"the table cleared", "T.clear()", ""}, {"the table replaced", "T = U", ""}, {"the element replaced", "T[3] = mk(7.0, 7)", ""}, {"a push", "T.push(mk(5.0, 5))", ""},
			};
			const std::string values = R"JAI(
class E { float x = 0.0; int n = 0; }
function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }
array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4), mk(5.0, 5), mk(6.0, 6)]; array<E> U = [mk(10.0, 10), mk(20.0, 20), mk(30.0, 30), mk(40.0, 40)];
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
function small(float x) -> float { return x * 0.5; }
)JAI";
			each_change(values + R"JAI(
function run() -> float { float s = 0.0; int t = 0; int i = 0; for (auto& e : T) { int a = change(i); float x = e.x; int n = e.n; s += x; t += n; t += a; i += 1; } return s + t; }
run();)JAI", changes, "auto& over class values");
			each_change(values + R"JAI(
function run() -> float { float s = 0.0; int t = 0; int i = 0; for (E& e : T) { int a = change(i); float x = e.x; s += small(x); e.n += a; int n = e.n; t += n; i += 1; } return s + t; }
run();)JAI", changes, "a class reference variable");
			each_change(R"JAI(
var T = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5], [5.0, 5.5], [6.0, 6.5]]; var U = [[10.0, 10.5], [20.0, 20.5]];
function mk(float x, int n) -> var { return [x, x + 0.5]; }
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
function run() -> float { float s = 0.0; int t = 0; int i = 0; for (auto& row : T) { int a = change(i); float x0 = row[0]; float x1 = row[1]; s += x0; s += x1; s += x0 * x1; t += a; i += 1; } return s + t; }
run();)JAI", changes, "auto& over rows");
		});

		test("a_reference_declared_narrower_judges_what_it_names_at_every_kind_of_use", [this]() {
			// `Dog& d`, `int& r` and `shared_ptr<Dog>& h` over storage that can hold another type (a var, a var field, a var array's
			// element, an Animal array's element through dynamic_cast<Dog&>): once the storage holds one, a read, a store, a compound, a
			// call, an argument by reference or by value and a compare each raise at the touch
			struct place { const char* name; const char* setup; const char* replace; };
			struct use { const char* name; const char* code; };
			const place objects[] = {
				{"cell", "var pet = Dog(); Dog& d = pet;", "pet = Cat();"},
				{"field", "Box box = Box(); box.item = Dog(); Dog& d = box.item;", "box.item = Cat();"},
				{"var element", "var ps = [Dog(), Dog()]; Dog& d = ps[0];", "ps[0] = Cat();"},
				{"object element", "array<Animal> zs = [Dog(), Dog()]; Dog& d = dynamic_cast<Dog&>(zs[0]);", "zs[0] = Cat();"},
			};
			const use object_uses[] = {
				{"read", "int n = d.legs + i; log += to_string(n);"}, {"store", "d.legs = i; log += \"s\";"}, {"compound", "d.legs += 1; log += \"c\";"},
				{"call", "log += d.speak();"}, {"reference argument", "log += to_string(legs_of(d));"}, {"value argument", "log += to_string(legs_by_value(d));"},
				{"compare", "if (d.legs > 3) { log += \"g\"; } else { log += \"l\"; }"},
			};
			const place ints[] = {
				{"cell", "var v = 5; int& r = v;", "v = \"s\";"},
				{"field", "Box box = Box(); int& r = box.n;", "box.n = 2.5;"},
				{"var element", "var xs = [1, 2]; int& r = xs[0];", "xs[0] = \"s\";"},
			};
			const use int_uses[] = {
				{"read", "int x = r + i; log += to_string(x);"}, {"store", "r = i; log += \"s\";"}, {"typed", "r = r + 1; int x = r * 2; log += to_string(x);"},
				{"compound", "r += 2; log += \"c\";"}, {"increment", "++r; log += \"i\";"}, {"reference argument", "log += to_string(bump(r));"},
				{"value argument", "log += to_string(twice(r));"}, {"two arguments", "log += to_string(sum2(r, r));"},
				{"compare", "if (r > 3) { log += \"g\"; } else { log += \"l\"; }"},
			};
			const place handles[] = {
				{"cell", "var p = new Dog(); shared_ptr<Dog>& h = p;", "p = new Cat();"},
				{"field", "Box box = Box(); box.item = new Dog(); shared_ptr<Dog>& h = box.item;", "box.item = new Cat();"},
				{"var element", "var hs = [new Dog(), new Dog()]; shared_ptr<Dog>& h = hs[0];", "hs[0] = new Cat();"},
			};
			const use handle_uses[] = {
				{"read", "int n = h.legs + i; log += to_string(n);"}, {"store", "h.legs = i; log += \"s\";"}, {"call", "log += h.speak();"},
				{"value argument", "log += name_of(h);"}, {"null test", "if (h != null) { log += \"n\"; }"},
			};
			std::string script = R"JAI(
class Animal { int legs = 4; string name = "a"; Animal() {} function speak() -> string { return name; } }
class Dog : Animal { int bark = 1; Dog() { name = "d"; } }
class Cat : Animal { int purr = 2; Cat() { name = "c"; legs = 5; } }
class Box { var item = null; var n = 1; }
function legs_of(Animal& a) -> int { int n = a.legs + 0; return n; }
function legs_by_value(Animal a) -> int { return a.legs; }
function name_of(shared_ptr<Animal> a) -> string { return a.name; }
function bump(int& r) -> int { r = r + 1; return r; }
function twice(int v) -> int { return v * 2; }
function sum2(int a, int b) -> int { return a + b; }
string out = "";
)JAI";
			size_t shapes = 0;
			auto add = [&](const char* kind, const place& p, const use& u) {
				const std::string f = "f" + std::to_string(shapes++);
				script += "function " + f + "() -> string {\n\tstring log = \"" + kind + " " + p.name + " " + u.name + ":\"; " + p.setup + "\n\tint i = 0;\n\twhile (i < 4) {\n\t\ttry { if (i == 2) { " +
				          p.replace + " } " + u.code + " log += \",\"; } catch (err) { log += \"!\" + err + \",\"; }\n\t\ti += 1;\n\t}\n\treturn log + \"|\";\n}\nout += " + f + "();\n";
			};
			for (const place& p : objects) { for (const use& u : object_uses) { add("object", p, u); } }
			for (const place& p : ints) { for (const use& u : int_uses) { add("int", p, u); } }
			for (const place& p : handles) { for (const use& u : handle_uses) { add("handle", p, u); } }
			script += "out;";
			const std::string reference = run(backend::interpreter, script).text;
			size_t raised = 0;
			for (size_t at = reference.find(" now names "); at != std::string::npos; at = reference.find(" now names ", at + 1)) { ++raised; }
			check_eq(shapes * 2, raised, "every shape raises at its two uses after the replacement: " + reference);
			same_everywhere(script, " now names ", "narrowed references over replaced storage");
		});

		test("a_narrowed_element_reference_judges_what_it_names_in_a_loop_a_callee_and_a_call", [this]() {
			// `Dog& d = dynamic_cast<Dog&>(zoo[i])` holds while the element is a Dog (a subclass too) and raises at the first touch after
			// another class replaces it: in a loop's member read and store, at a method call, and inside a callee the reference was
			// passed to whose member sites last saw the replacing class
			same_everywhere(R"JAI(
class Animal { int legs = 4; string name = "a"; Animal() {} function speak() -> string { return name; } }
class Dog : Animal { int bark = 1; Dog() { name = "d"; } }
class Puppy : Dog { Puppy() { name = "p"; legs = 3; } }
class Cat : Animal { int purr = 2; Cat() { name = "c"; legs = 5; } }
class Gate { int n = 0; }
function narrowed(array<Animal>& zoo, int at, bool puppy) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Dog& d = dynamic_cast<Dog&>(zoo[at]);
	while (go != null) {
		try {
			if (i == 3) { if (puppy) { zoo[at] = Puppy(); } else { zoo[at] = Cat(); } }
			int n = d.legs + i;
			d.legs = n;
			log += to_string(n) + ",";
		} catch (err) { log += "!" + err + ","; }
		try { d.legs = 4; log += "s,"; } catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 6) { go = null; }
	}
	return log;
}
function swap_read(Animal& a, array<Animal>& zoo, int at) -> int { zoo[at] = Cat(); int n = a.legs + 0; return n; }
function swap_store(Animal& a, array<Animal>& zoo, int at) -> int { zoo[at] = Cat(); a.legs = 7; return zoo[at].legs; }
function through_parameters(array<Animal>& zoo) -> string {
	string log = "";
	Dog& d = dynamic_cast<Dog&>(zoo[1]);
	int i = 0;
	while (i < 3) {
		try { log += to_string(swap_read(zoo[2], zoo, 2)) + "/"; log += to_string(swap_store(zoo[2], zoo, 2)) + "/"; } catch (err) { log += "!" + err + ","; }
		i += 1;
	}
	try { log += to_string(swap_read(d, zoo, 1)) + ","; } catch (err) { log += "!" + err + ","; }
	try { log += to_string(swap_store(d, zoo, 1)) + ","; } catch (err) { log += "!" + err + ","; }
	return log;
}
function called(array<Animal>& zoo, int at) -> string {
	string log = ""; int i = 0;
	Dog& d = dynamic_cast<Dog&>(zoo[at]);
	while (i < 4) {
		try {
			if (i == 2) { zoo[at] = Cat(); }
			log += d.speak() + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1;
	}
	return log;
}
function over_a_var() -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	var pet = Dog();
	Dog& d = pet;
	while (go != null) {
		try {
			if (i == 2) { pet = Cat(); }
			int n = d.legs + i;
			d.legs = n;
			log += to_string(n) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 4) { go = null; }
	}
	return log;
}
array<Animal> zoo = [];
for (int i = 0; i < 6; ++i) { zoo.push(Dog()); }
zoo[2] = Cat();
string out = narrowed(zoo, 0, false) + "|" + narrowed(zoo, 3, true) + "|" + through_parameters(zoo) + "|" + called(zoo, 4) + "|" + over_a_var();
out;
)JAI", "4,s,5,s,6,s,!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',|4,s,5,s,6,s,6,s,8,s,9,s,|5/7/5/7/5/7/!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',|d,d,!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',|4,5,!Reference to a 'Dog' now names a 'Cat',!Reference to a 'Dog' now names a 'Cat',", "a narrowed reference over a replaced element");
		});

		test("an_element_is_read_and_written_on_both_sides_of_a_callee_that_erases", [this]() {
			// in its own statement, across statements and in a function taken in; a declared alias and a range variable stay locals
			const std::string source = R"JAI(
class E { float x = 0.0; int n = 0; bool on = true; }
array<E> T = [E(), E(), E(), E()]; array<int> LIVE = [1, 1, 1, 1];
function change(int i) -> int { switch (i) { case 3: T.erase(0); break; default: break; } return i; }
function temps(int k) -> float { float s = 0.0; for (int i = 0; i < k; ++i) { s += T[i & 1].x; int a = change(i); T[1].n += a; a = change(a); T[0].x = s; if (T[1].on) { s += a; } } return s; }
function declared(int k) -> float { float s = 0.0; for (int i = 0; i < k; ++i) { auto& e = T[i & 1]; int a = change(i); s += e.x + a; } return s; }
function ranged() -> float { float s = 0.0; int i = 0; for (auto& e : T) { int a = change(i); s += e.x + a; i += 1; } return s; }
function live(int m) -> bool { return m >= 0 && m < LIVE.size() && LIVE[m] >= 0; }
function nearest(int w) -> int { int best = -1; for (int k = 0; k < T.size(); ++k) { if (!T[k].on) { continue; } int m = T[k].n; if (!live(m) || LIVE[m] != w) { continue; } best = m; } return best; }
function near(int w) -> bool { if (w < 0) { return true; } return nearest(w) >= 0; }
)JAI";
			for (const char* call : {"temps(3)", "temps(4)", "declared(3)", "declared(4)", "ranged()"}) { same_everywhere(source + "to_string(" + call + ");", "", call); }
			same_everywhere(source + "for (int i = 0; i < 4; ++i) { T[i].n = i; } string s = \"\"; for (int r = 0; r < 9; ++r) { LIVE[r % 4] = r; s += `${near(r % 5)} `; } s;", "", "near");
		});

		test("an_element_temp_reads_its_table_again_after_a_callee", [this]() {
			const std::string values = R"JAI(
class E { float x = 0.0; int n = 0; }
function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }
array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4)]; array<E> U = [mk(10.0, 10), mk(20.0, 20), mk(30.0, 30), mk(40.0, 40)];
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
function guarded(int k) -> string { try { return to_string(run(k)); } catch (err) { return "caught|" + err + "|" + to_string(T.size()); } }
)JAI";
			const std::vector<change> changes = {
				{"an erase below it", "T.erase(0)", ""}, {"an insert below it", "T.insert(0, mk(9.0, 9))", ""}, {"its erase", "T.erase(1)", ""},
				{"the table cleared and filled", "T.clear(); T.push(mk(8.0, 8)); T.push(mk(7.0, 7))", ""}, {"the table replaced", "T = U", ""},
				{"the element replaced", "T[1] = mk(7.0, 7)", ""}, {"a reverse", "T.reverse()", ""}, {"a push", "T.push(mk(5.0, 5))", ""}, {"an erase above it", "T.erase(3)", ""},
				{"the table emptied", "T.clear()", "caught|"},
			};
			each_change(values + R"JAI(
function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; int n = T[1].n; int a = change(i); s += x; t += n; t += a; s += T[1].x; t += T[i & 1].n; } return s + t; }
guarded(8);)JAI", changes, "reads in the statements around a door call");
			each_change(values + R"JAI(
function run(int k) -> float { float s = 0.0; for (int i = 0; i < k; ++i) { float v = T[1].x + change(i) + T[1].n; s += v; s += T[i & 1].x; } return s; }
guarded(8);)JAI", changes, "reads on both sides of a call in one statement");
			each_change(values + R"JAI(
function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { T[1].n += 1; int a = change(i); T[1].x = s; T[i & 1].n += a; s += T[1].x + a; t += T[1].n; } return s + t; }
guarded(8);)JAI", changes, "stores in the statements around a door call");
			each_change(values + R"JAI(
function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { int a = change(T[1].n + i - T[1].n); if (T[1].n > 0 && change(a + 8) >= 0) { t += T[1].n; } s += T[i & 1].x + a; } return s + t; }
guarded(8);)JAI", changes, "reads in a call's argument and beside a call in a condition");
		});

		test("an_element_temp_is_nothing_a_miss_a_bail_a_return_or_a_raise_reads", [this]() {
			// the general form resumes past the temp's statement: after a boundary statement, in an arm the block leaves, at a return inside
			// the body, at a callee's raise a handler around the loop takes, at a raise of the body's own
			const std::string values = R"JAI(
class E { float x = 0.0; int n = 0; }
function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }
array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4)];
class Log { string text = ""; void note(int v) { text = text + to_string(v) + ","; } }
function change(int i) -> int { switch (i) { case 3: T.erase(0); break; case 6: T[1] = mk(9.5, 9); break; default: break; } return i; }
function fail(int i) -> int { if (i == 5) { throw "boom"; } return change(i); }
function wipe(int i) -> int { if (i == 7) { T.clear(); } return change(i); }
)JAI";
			same_everywhere(values + R"JAI(
function run(int k) -> string { Log log = Log(); float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; log.note(i); int a = change(i); s += x; t += T[1].n + a; } return log.text + to_string(s + t); }
run(9);)JAI", "", "a boundary statement after the temp's statement");
			same_everywhere(values + R"JAI(
function run(int k) -> string { string seen = ""; float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; int a = change(i); if (a == 4) { seen = seen + to_string(T[1].n) + "/"; } s += x; t += T[i & 1].n + a; } return seen + to_string(s + t); }
run(9);)JAI", "", "an arm the block leaves after the temp's statement");
			same_everywhere(values + R"JAI(
function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; int a = change(i); s += x; if (a == 6) { return s + T[1].x + t; } t += T[i & 1].n; } return s + t; }
run(9);)JAI", "", "a return inside the body after the temp's statement");
			same_everywhere(values + R"JAI(
function run(int k) -> string { float s = 0.0; int t = 0; try { for (int i = 0; i < k; ++i) { float x = T[1].x; int n = T[1].n; int a = fail(i); s += x; t += n + a; } } catch (err) { return "caught " + err + " " + to_string(s) + " " + to_string(t) + " " + to_string(T[1].x); } return "done"; }
run(9);)JAI", "caught boom", "a callee's raise a handler around the loop takes");
			same_everywhere(values + R"JAI(
function inner(int k) -> float { float s = 0.0; for (int i = 0; i < k; ++i) { float x = T[1].x; int a = fail(i); s += x + a + T[1].n; } return s; }
function run(int k) -> string { try { return to_string(inner(k)); } catch (err) { return "caught " + err + " " + to_string(T[1].x); } }
run(9);)JAI", "caught boom", "a callee's raise the caller takes");
			same_everywhere(values + R"JAI(
function run(int k) -> string { float s = 0.0; try { for (int i = 0; i < k; ++i) { float x = T[1].x; int a = wipe(i); s += x + a; s += T[1].n; } } catch (err) { return "caught " + to_string(s) + " " + to_string(T.size()); } return "done"; }
run(9);)JAI", "caught ", "the body's own raise at a later read");
		});

		test("an_element_temp_inside_a_graft_reads_its_table_again_after_the_kept_call", [this]() {
			// a leaf with a loop grafted into its caller (Gator Quest's player_near over nearest_player): the temps of `T[k].on` and `T[k].n` sit
			// ahead of a call the graft keeps, which a later unit redefines to change the table under the running block
			const std::string first = R"JAI(
class E { bool on = true; int n = 0; }
function mk(int n) -> E { E e = E(); e.n = n; return e; }
array<E> T = [mk(0), mk(1), mk(2), mk(3), mk(4), mk(5)]; array<int> LIVE = [1, 1, 0, 1, 0, 1, 1, 1, 1, 1]; int CALLS = 0;
function live(int m) -> bool { return m >= 0 && m < LIVE.size() && LIVE[m] >= 0; }
function nearest(int w) -> int { int best = -1; int sum = 0; for (int k = 0; k < T.size(); ++k) { if (!T[k].on) { continue; } int m = T[k].n; if (!live(m) || LIVE[m] != w) { continue; } sum += m; best = sum; } return best; }
function near(int w) -> bool { if (w < 0) { return true; } return nearest(w) >= 0; }
string out = ""; for (int r = 0; r < 6; ++r) { if (near(r & 1)) { out = out + "y"; } else { out = out + "n"; } }
out;)JAI";
			struct redefinition { const char* what; const char* code; };
			for (const redefinition& c : {redefinition{"an erase below it", "T.erase(0)"}, redefinition{"its erase", "T.erase(3)"}, redefinition{"the table replaced", "T = [mk(1), mk(3), mk(5), mk(7)]"},
			                              redefinition{"the element replaced", "T[3] = mk(9)"}, redefinition{"an element switched off", "T[4].on = false"}, redefinition{"the table emptied", "T.clear()"}}) {
				const std::string second = std::string("function live(int m) -> bool { CALLS += 1; switch (CALLS) { case 9: ") + c.code + R"JAI(; break; default: break; } return m >= 0 && m < LIVE.size() && LIVE[m] >= 0; }
string after = ""; for (int r = 0; r < 8; ++r) { try { if (near(r & 1)) { after = after + "y"; } else { after = after + "n"; } } catch (err) { after = after + "!" + err; } }
after + "|" + to_string(T.size()) + "|" + to_string(CALLS);)JAI";
				units_same_everywhere({first, second}, std::string("the kept call redefined: ") + c.what);
			}
		});

		test("an_element_temp_under_a_coroutine_a_debugger_and_a_destructor", [this]() {
			// a door call that resumes a coroutine which changes the table, and a block in a coroutine's body between its yields
			same_everywhere(R"JAI(
class E { float x = 0.0; int n = 0; }
function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }
array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4)];
coroutine changer() -> int { yield 1; T.erase(0); yield 2; T[1] = mk(9.5, 9); yield 3; T.push(mk(6.0, 6)); yield 4; T.reverse(); return 5; }
var co = changer();
function step(int i) -> int { if (i % 2 == 1 && !co.done()) { return co.next(); } return 0; }
function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; int n = T[1].n; int a = step(i); s += x + a; t += n; s += T[1].x; t += T[i & 1].n; } return s + t; }
coroutine walker(int rounds) -> float { float total = 0.0; for (int r = 0; r < rounds; ++r) { for (int i = 0; i < 4; ++i) { float x = T[1].x; int a = step(i + r); total += x + a + T[i & 1].n; } yield total; } return total; }
string out = to_string(run(10)); var w = walker(3); var w2 = walker(2);
for (int r = 0; r < 3; ++r) { out = out + "/" + to_string(w.next()); if (r < 2) { out = out + "/" + to_string(w2.next()); } }
out;)JAI", "", "a callee that resumes a coroutine, and a coroutine's own loop");
			// the door's callee arms a session and stops on its next line while the block stands at the call past the temp's statement: the
			// caller's locals read and written there are the loop's
			const std::string program =
				"class E { float x = 0.0; int n = 0; }\n"
				"function mk(float x, int n) -> E { E e = E(); e.x = x; e.n = n; return e; }\n"
				"array<E> T = [mk(1.0, 1), mk(2.0, 2), mk(3.0, 3), mk(4.0, 4)];\n"
				"function change(int i) -> int {\n"
				"  if (i == 4) { arm(); T.erase(0); }\n"
				"  return i;\n"
				"}\n"
				"function run(int k) -> float { float s = 0.0; int t = 0; for (int i = 0; i < k; ++i) { float x = T[1].x; t += T[1].n; int a = change(i); s += x + a; t += T[i & 1].n; } return s + t; }\n"
				"run(8);\n";
			auto stopped = [&program](backend a_which, bool a_write) {
				auto e = make(a_which);
				auto& dbg = e->debugger();
				std::string stops;
				dbg.set_on_stopped([&](const jai::debug::stop_info& a_stop) {
					stops += std::to_string(a_stop.line) + ":";
					for (const auto& v : dbg.list_locals(1)) { if (v.name == "s" || v.name == "t" || v.name == "i" || v.name == "x") { stops += " " + v.name + "=" + v.value; } }
					if (a_write) { dbg.set_variable(dbg.locals_reference(1), "t", "1000", 1); }
					stops += ";";
					dbg.set_enabled(false);
				});
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				e->add_function("arm", [d, raw]() { d->set_breakpoints("<script>", {6}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			for (const bool write : {false, true}) {
				const std::string label = write ? " (a local written at the stop)" : " (the locals read at the stop)";
				const std::string oracle = stopped(backend::interpreter, write);
				check(oracle.find("6: i=4") != std::string::npos, "the interpreter stops in the callee with the caller's locals" + label + ": " + oracle);
				check_eq(oracle, stopped(backend::vm, write), "vm" + label);
				check_eq(oracle, stopped(backend::vm_reference, write), "vm-reference" + label);
			}
			// the callee lets the table go: its elements die there, whatever the block read of them before the call
			same_everywhere(R"JAI(
string LOG = "";
class D { int n = 0; D(int v) { n = v; } ~D() { LOG = LOG + to_string(n) + ";"; } }
array<D> T = [D(1), D(2), D(3)];
function change(int i) -> int { if (i == 2) { T = [D(7), D(8), D(9)]; LOG = LOG + "|"; } return i; }
function run(int k) -> string { int t = 0; for (int i = 0; i < k; ++i) { t += T[1].n; int a = change(i); t += a; t += T[i % 3].n; } return to_string(t) + " " + LOG; }
run(5);)JAI", "|", "a callee replacing a table of destructible elements");
		});

		test("a_reference_a_callee_ends_raises_where_the_loop_reads_it", [this]() {
			// a reference declared ahead of the loop (a map's entry, a table's row, a field of a table's element) that a callee removes or moves:
			// the block's sites read through it only while it names storage, so the statements between the call and the next read run and the
			// read raises, and a loop that never reads it again raises nothing; a reference bound again at every pass names its new element
			const std::string classes = R"JAI(
class Holder { array<int> nums = [3, 1, 4, 1, 5, 9]; }
string LOG = "";
)JAI";
			struct shape { const char* what; const char* code; const char* expected; bool block; };
			const std::vector<shape> shapes = {
				{"a read through an erased map entry", R"JAI(
map<string, array<int>> M = {}; M["k"] = [5, 6, 7, 8]; M["j"] = [1];
int drop(int i) { if (i == 2) { M.erase("k"); } return i; }
int total() { int t = 0; array<int>& a = M["k"]; for (int i = 0; i < 4; ++i) { int d = drop(i); LOG = LOG + "x"; t += a[i] * (i + 1) + d; } return t; }
string go() { string r = ""; try { r = to_string(total()); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(M.size()); }
go();)JAI", "caught|Reference to a removed map entry|xxx|1", true},
				{"a read through a moved row", R"JAI(
array<array<int>> ROWS = [[1, 2, 3], [4, 5, 6, 7], [8]];
int change(int i) { if (i == 2) { ROWS.insert(0, [0]); } return i; }
int total(int r) { int t = 0; array<int>& row = ROWS[r]; for (int i = 0; i < 4; ++i) { int a = change(i); LOG = LOG + "x"; t += row[i] * (i + 1) + a; } return t; }
string go() { string r = ""; try { r = to_string(total(1)); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(ROWS.size()); }
go();)JAI", "66|xxxx|4", true},
				{"a read through a field of an erased element", R"JAI(
array<Holder> HS = [Holder(), Holder(), Holder()];
int drop(int i) { if (i == 2) { HS.erase(1); } return i; }
int total(int slot) { int t = 0; array<int>& a = HS[slot].nums; for (int i = 0; i < 5; ++i) { int d = drop(i); LOG = LOG + "x"; t += a[i] + d; } return t; }
string go() { string r = ""; try { r = to_string(total(1)); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(HS.size()); }
go();)JAI", "caught|Reference to a removed array element|xxx|2", true},
				{"a store through a moved row", R"JAI(
array<array<int>> ROWS = [[1, 2, 3, 4], [4, 5, 6, 7], [8]];
int change(int i) { if (i == 2) { ROWS.insert(0, [0]); } return i; }
int total(int r) { int t = 0; array<int>& row = ROWS[r]; for (int i = 0; i < 4; ++i) { int a = change(i); LOG = LOG + "x"; row[i] = a; t += a; } return t; }
string go() { string r = ""; try { r = to_string(total(1)); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(ROWS.size()); }
go();)JAI", "6|xxxx|4", true},
				{"a store through an erased map entry", R"JAI(
map<string, array<int>> M = {}; M["k"] = [5, 6, 7, 8]; M["j"] = [1];
int drop(int i) { if (i == 2) { M.erase("k"); } return i; }
int total() { int t = 0; array<int>& a = M["k"]; for (int i = 0; i < 4; ++i) { int d = drop(i); LOG = LOG + "x"; a[i] = d; t += d; } return t; }
string go() { string r = ""; try { r = to_string(total()); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(M.size()); }
go();)JAI", "caught|Reference to a removed map entry|xxx|1", true},
				{"a push of an element read through an erased row", R"JAI(
array<array<int>> ROWS = [[1, 2, 3, 4], [4, 5, 6, 7], [8]];
int change(int i) { if (i == 2) { ROWS.erase(1); } return i; }
int total(int r) { int t = 0; array<int> out = []; array<int>& row = ROWS[r]; for (int i = 0; i < 4; ++i) { int a = change(i); LOG = LOG + "x"; out.push(row[i]); t += a; } return t + out.size(); }
string go() { string r = ""; try { r = to_string(total(1)); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(ROWS.size()); }
go();)JAI", "caught|Reference to a removed array element|xxx|2", true},
				{"an erased map entry the loop never reads again", R"JAI(
map<string, array<int>> M = {}; M["k"] = [5, 6, 7, 8]; M["j"] = [1];
int drop(int i) { if (i == 2) { M.erase("k"); } return i; }
int total() { int t = 0; array<int>& a = M["k"]; for (int i = 0; i < 6; ++i) { if (i < 2) { t += a[i] * (i + 1); } int d = drop(i); LOG = LOG + "x"; t += d; } return t; }
string go() { string r = ""; try { r = to_string(total()); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(M.size()); }
go();)JAI", "32|xxxxxx|1", true},
				{"an erased row the loop never reads or writes again", R"JAI(
array<array<int>> ROWS = [[1, 2, 3, 4], [4, 5, 6, 7], [8]];
int change(int i) { if (i == 2) { ROWS.erase(1); } return i; }
int total(int r) { int t = 0; array<int>& row = ROWS[r]; for (int i = 0; i < 6; ++i) { if (i < 2) { row[i] = i + 10; t += row[i]; } int a = change(i); LOG = LOG + "x"; t += a; } return t; }
string go() { string r = ""; try { r = to_string(total(1)); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(ROWS.size()); }
go();)JAI", "36|xxxxxx|2", true},
				{"a row bound again at every pass, the table erased below it", R"JAI(
array<array<int>> ROWS = [[1, 2, 3, 4], [4, 5, 6, 7], [8, 9, 10, 11]];
int change(int i) { if (i == 2) { ROWS.erase(0); } return i; }
int total() { int t = 0; for (int i = 0; i < 5; ++i) { array<int>& row = ROWS[1]; t += row[i % 4]; int a = change(i); LOG = LOG + "x"; t += a; } return t; }
string go() { string r = ""; try { r = to_string(total()); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(ROWS.size()); }
go();)JAI", "44|xxxxx|2", true},
				{"an element alias bound at every pass, its element erased, a member container read after", R"JAI(
array<Holder> HS = [Holder(), Holder(), Holder()];
int drop(int i) { if (i == 2) { HS.erase(1); } return i; }
int count() { int n = 0; for (int i = 0; i < 5; ++i) { auto& b = HS[1]; int a = drop(i); LOG = LOG + "x"; n = n + b.nums[i] + a; } return n; }
string go() { string r = ""; try { r = to_string(count()); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(HS.size()); }
go();)JAI", "caught|Reference to a removed array element|xxx|2", false},
				{"a class element's alias bound at every pass, its element erased, its fields read after", R"JAI(
class E { float x = 0.5; int n = 3; }
array<E> T = [E(), E(), E(), E()];
int change(int i) { if (i == 3) { T.erase(1); } return i; }
string run() { float s = 0.0; int t = 0; for (int i = 0; i < 8; ++i) { auto& e = T[1]; int a = change(i); LOG = LOG + "x"; float x = e.x; int n = e.n; s += x; t += n; t += a; } return to_string(s + t); }
string go() { string r = ""; try { r = run(); } catch (e) { r = "caught|" + e; } return r + "|" + LOG + "|" + to_string(T.size()); }
go();)JAI", "caught|Reference to a removed array element|xxxx|3", true},
			};
			for (const shape& sh : shapes) { same_everywhere(classes + sh.code, sh.expected, sh.what); }
			// the callee reached through a host function that calls the script back
			auto through_host = [](backend a_which, uint32_t a_miss_every) {
				auto e = make(a_which);
				if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
				engine* raw = e.get();
				e->add_function("host_drop", [raw](int64_t i) { if (i == 2) { raw->execute("M.erase(\"k\"); ROWS.insert(0, [0]);"); } });
				outcome result;
				try {
					result.text = e->execute(R"JAI(
string LOG = "";
map<string, array<int>> M = {}; M["k"] = [5, 6, 7, 8]; M["j"] = [1];
array<array<int>> ROWS = [[1, 2, 3], [4, 5, 6, 7], [8]];
int total() { int t = 0; array<int>& a = M["k"]; for (int i = 0; i < 4; ++i) { host_drop(i); LOG = LOG + "x"; t += a[i] * (i + 1); } return t; }
int rows(int r) { int t = 0; array<int>& row = ROWS[r]; for (int i = 0; i < 4; ++i) { if (i < 2) { t += row[i]; } LOG = LOG + "y"; t += i; } return t; }
string go() { string r = ""; try { r = to_string(total()); } catch (e) { r = "caught|" + e; } r = r + "|" + to_string(rows(2)); return r + "|" + LOG + "|" + to_string(M.size()); }
go();)JAI").to_string();
				} catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
				return result;
			};
			const std::string reference = through_host(backend::interpreter, 0).text;
			check_eq(std::string("caught|Reference to a removed map entry|15|xxxyyyy|1"), reference, "a host callback's erase (interpreter)");
			const outcome vm = through_host(backend::vm, 0);
			check_eq(reference, vm.text, "a host callback's erase (vm)");
			check_eq(reference, through_host(backend::vm_no_proofs, 0).text, "a host callback's erase (vm, no proofs)");
			check_eq(reference, through_host(backend::vm_reference, 0).text, "a host callback's erase (vm-reference)");
			if (engine::miss_injection_available()) {
				for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, through_host(backend::vm, every).text, "a host callback's erase (vm, a miss every " + std::to_string(every) + ")"); }
			}
		});
	}
};

}

using block_alias_tests = jai::foundry::tests::block_alias_tests;
FOUNDRY_REGISTER(block_alias_tests)
