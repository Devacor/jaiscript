// `auto& t = a[i];` in a grafted body: the element's alias is declared in the graft as the callee's frame declares it, and in a block
// it is a rebind, the element the container of the sites through `t`. Every case holds both backends to one text, proofs on and off,
// and under injected misses where the build has them.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class graft_alias_tests : public suite {
public:
	graft_alias_tests() : suite("Graft Element Alias") {}

	struct outcome { std::string text; };

	static outcome run_on(bool vm, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void both(const std::string& script, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(false, script, proofs);
			const outcome vm = run_on(true, script, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(interp.text, vm.text, tag + ": both backends");
			check_answer(expected, vm.text, tag + ": the value");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(true, script, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	static constexpr const char* k_tables = R"JAI(
array<array<int>> TABLES = [];
array<int> PX = [];
function fill() {
	TABLES = []; PX = [];
	for (int t = 0; t < 4; ++t) { array<int> row = []; for (int p = 0; p < 16; ++p) { row.push((p * 7 + t * 3) & 15); } TABLES.push(row); }
	for (int i = 0; i < 64; ++i) { PX.push((i * 5) & 15); }
}
)JAI";

	void forge_tests() override {
		test("a_leaf_with_an_alias_grafts_into_a_block", [this]() {
			// a program-scope table and a class's own table: the leaf's call is no call in the loop, on the general form and in a block
			both(std::string(k_tables) + R"JAI(
function pick(int t, int p) -> int { auto& table = TABLES[t]; return table[p]; }
class Feel {
public:
	array<array<int>> remaps = [];
	Feel() { for (int t = 0; t < 4; ++t) { array<int> row = []; for (int p = 0; p < 16; ++p) { row.push((p * 5 + t) & 15); } remaps.push(row); } }
	int pick(int t, int p) { auto& table = remaps[t]; return table[p]; }
	int pass(int rounds) {
		int s = 0;
		for (int r = 0; r < rounds; ++r) { for (int i = 0; i < PX.size(); ++i) { PX[i] = pick(i & 3, PX[i]); s = s + PX[i]; } }
		return s;
	}
}
function pass(int rounds) -> int {
	int s = 0;
	for (int r = 0; r < rounds; ++r) { for (int i = 0; i < PX.size(); ++i) { PX[i] = pick((i + r) & 3, PX[i]); s = s + PX[i]; } }
	return s;
}
function straight() -> int { return pick(1, 3) * 100 + pick(2, 5); }
function run() -> string {
	fill();
	Feel f = Feel();
	return to_string(pass(6)) + " " + to_string(f.pass(6)) + " " + to_string(straight());
}
run();
)JAI", "", "a leaf with an alias");
		});

		test("the_alias_keeps_what_the_declaration_promises", [this]() {
			// the element is located once: the table replaced or grown by a later statement leaves the alias on the element it bound; a
			// store through the alias writes that element; an index out of range raises at the declaration; a null handle raises as the call does
			both(std::string(k_tables) + R"JAI(
function grow(int t) -> int { auto& row = TABLES[t]; TABLES.push([900, 901]); TABLES[t] = [500, 501, 502]; return row[1]; }
function put(int t, int p, int v) -> int { auto& row = TABLES[t]; row[p] = v; return row[p] + 1; }
function whole(int i, int v) -> int { auto& cell = PX[i]; cell = v; return cell * 2; }
function bump(int i) -> int { auto& cell = PX[i]; cell += 3; ++cell; return cell; }
function far(int t) -> int { auto& row = TABLES[t]; return row[0]; }
class Box {
public:
	array<array<int>> rows = [[1, 2, 3], [4, 5, 6]];
	int at(int r, int k) { auto& row = rows[r]; return row[k]; }
}
function run() -> string {
	fill();
	string out = to_string(grow(1)) + "," + to_string(TABLES.size()) + "," + to_string(TABLES[1][1]) + "|";
	fill();
	out += to_string(put(2, 3, 77)) + "," + to_string(TABLES[2][3]) + "|";
	out += to_string(whole(4, 9)) + "," + to_string(PX[4]) + "|" + to_string(bump(5)) + "," + to_string(PX[5]) + "|";
	int s = 0;
	for (int i = 0; i < 8; ++i) { s = s + put(i & 3, i, i * 3) + whole(i, i + 1) + bump(i + 8); }
	out += to_string(s) + "," + to_string(TABLES[3][7]) + "," + to_string(PX[7]) + "," + to_string(PX[15]) + "|";
	try { out += to_string(far(9)); } catch (err) { out += "far:" + to_string(err) + "|"; }
	try { for (int i = 0; i < 12; ++i) { s = s + far(i); } } catch (err) { out += "loop:" + to_string(err) + "|"; }
	shared_ptr<Box> box = new Box();
	out += to_string(box.at(1, 2)) + "|";
	for (int i = 0; i < 6; ++i) { s = s + box.at(i & 1, i % 3); }
	shared_ptr<Box> none = null;
	try { out += to_string(none.at(0, 0)); } catch (err) { out += "null:" + to_string(err) + "|"; }
	try { for (int i = 0; i < 3; ++i) { s = s + none.at(0, i); } } catch (err) { out += "nullloop:" + to_string(err) + "|"; }
	return out + to_string(s);
}
run();
)JAI", "", "the table replaced and grown after the bind, stores through the alias, an index out of range, a null handle");
		});

		test("typed_untyped_and_nested_elements", [this]() {
			// an untyped table and an untyped element, an element that is itself a table of tables, an alias of an instance element read
			// and written by member, and a subclass whose field is declared again with another element kind
			both(R"JAI(
class Cell { public: int v = 0; float w = 0.5; }
class Base { public: array<array<int>> rows = [[1, 2], [3, 4]]; var at(int r, int k) { auto& row = rows[r]; return row[k]; } }
class Wide : Base { public: array<array<float>> rows = [[0.5, 1.5], [2.5, 3.5]]; }
var LOOSE = [[1, 2, 3], [4.5, 5.5, 6.5], ["a", "b", "c"]];
array<array<array<int>>> DEEP = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]];
array<Cell> CELLS = [];
function loose(int r, int k) { auto& row = LOOSE[r]; return row[k]; }
function deep(int a, int b, int c) -> int { auto& plane = DEEP[a]; auto& row = plane[b]; return row[c]; }
function touch(int i, int d) -> int { auto& cell = CELLS[i]; cell.v = cell.v + d; return cell.v; }
function sum(var& o, int n) -> string { var s = 0; for (int i = 0; i < n; ++i) { s = s + o.at(i & 1, (i >> 1) & 1); } return to_string(s); }
function run() -> string {
	for (int i = 0; i < 4; ++i) { CELLS.push(Cell()); }
	string out = "";
	for (int r = 0; r < 3; ++r) { for (int k = 0; k < 3; ++k) { out += to_string(loose(r, k)) + ","; } }
	int s = 0;
	for (int i = 0; i < 8; ++i) { s = s + deep(i & 1, (i >> 1) & 1, (i >> 2) & 1) * (i + 1); }
	out += "|" + to_string(s) + "|";
	for (int i = 0; i < 12; ++i) { s = s + touch(i & 3, i); }
	out += to_string(s) + "," + to_string(CELLS[3].v) + "|";
	Base b = Base(); Wide w = Wide();
	for (int r = 0; r < 3; ++r) { out += sum(b, 4) + "," + sum(w, 4) + ";"; }
	return out;
}
run();
)JAI", "", "an untyped table, a table of tables of tables, an instance element, a field a subclass declares again");
		});

		test("the_declarations_the_graft_refuses_stay_calls", [this]() {
			// a declared referent, an alias of a name, of a member, of a nested element and of a call's result, and in a loop an alias named
			// as a whole value: each call stays a call and answers as it did
			both(std::string(k_tables) + R"JAI(
class Holder { public: array<int> data = [10, 20, 30, 40]; }
Holder H = Holder();
function rows() -> array<array<int>> { return TABLES; }
function declared(int t, int p) -> int { array<int>& row = TABLES[t]; return row[p]; }
function of_name(int p) -> int { auto& all = PX; return all[p]; }
function of_member(int p) -> int { auto& d = H.data; return d[p]; }
function of_nested(int t, int p) -> int { auto& cell = TABLES[t][p]; return cell + 1; }
function whole_value(int i) -> int { auto& cell = PX[i]; cell += 3; return cell; }
function whole(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + whole_value(i); } return s; }
function run() -> string {
	fill();
	int s = 0;
	for (int i = 0; i < 16; ++i) {
		s = s + declared(i & 3, i);
		s = s + of_name(i) * 2;
		s = s + of_member(i & 3);
		s = s + of_nested(i & 3, i);
	}
	return to_string(s) + " " + to_string(whole(16)) + " " + to_string(PX[7]);
}
run();
)JAI", "", "the refused declarations");
		});
	}
};

}
using graft_alias_tests = jai::foundry::tests::graft_alias_tests;
FOUNDRY_REGISTER(graft_alias_tests)
