// A nested element in a loop (`heap[a][b]` read or stored, the row an array the checker proved of values that own no instance) lands
// its row in an alias temp, as `a[i].m`'s element does, and the read or the store takes the temp as its container: a block takes the
// pair as an element alias's rebind and the access as its dependent, where the statement parked. Each case holds the VM (proofs on and
// off, the reference mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class nested_element_tests : public suite {
public:
	nested_element_tests() : suite("Nested Elements") {}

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
		test("a_nested_element_in_a_loop_runs_in_the_block", [this]() {
			// a local table (bytecode's GETARR and SETARR statements), the caller's table by reference, a program table, float and bool
			// rows, and the outer index as a tree, an element read and a literal
			agrees(R"JAI(
array<int> zeros(int n) { array<int> r = []; for (int i = 0; i < n; ++i) { r.push(0); } return r; }
array<array<int>> GRID = [[1, 2, 3, 4], [5, 6, 7, 8], [9, 10, 11, 12]];
string bytecode_like(int n) {
	array<array<int>> heap = [];
	heap.push(zeros(16)); heap.push(zeros(16));
	array<int> stack = zeros(64);
	int sp = 4; int acc = 0;
	for (int k = 0; k < n; ++k) {
		stack[sp] = k & 1; stack[sp + 1] = k & 15; stack[sp + 2] = k;
		heap[stack[sp]][stack[sp + 1]] = stack[sp + 2];
		stack[sp - 1] = heap[stack[sp]][stack[sp + 1]];
		acc = (acc * 31 + stack[sp - 1]) & 0xFFFFFF;
	}
	return to_string(acc) + " " + heap[1].join(",");
}
int by_reference(array<array<int>>& rows, int n) { int acc = 0; for (int i = 0; i < n; ++i) { int a = i % 3; int b = i & 3; rows[a][b] = rows[a][b] + i; acc = acc + rows[a][b]; } return acc; }
int program(int n) { int acc = 0; for (int i = 0; i < n; ++i) { int r = i % 3; GRID[r][i & 3] = i * 2; acc = acc + GRID[r][0] + GRID[r][i & 3]; } return acc; }
float floats(int n) { array<array<float>> f = [[0.5, 1.5, 2.5], [3.5, 4.5, 5.5]]; float acc = 0.0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = i % 3; f[a][b] = f[a][b] * 0.5 + i; acc = acc + f[a][b]; } return acc; }
int index_forms(int n) { array<array<int>> t = [[0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0]]; array<int> ix = [3, 1, 2, 0]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = i & 3; t[a][b * 2 + 1] = i; t[a][ix[b]] = i + 1; t[a][7] = b; acc = acc + t[a][b * 2 + 1] + t[a][ix[b]] + t[a][7]; } return acc; }
int bytes(int n) { array<array<bool>> on = [[true, false], [false, true]]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; on[a][b] = !on[a][b]; if (on[a][b]) { acc = acc + 1; } } return acc; }
function run() -> string { array<array<int>> rows = [[1, 1, 1, 1], [2, 2, 2, 2], [3, 3, 3, 3]]; return bytecode_like(40) + " / " + to_string(by_reference(rows, 30)) + " " + rows[2].join(",") + " / " + to_string(program(20)) + " / " + to_string(floats(9)) + " / " + to_string(index_forms(13)) + " / " + to_string(bytes(10)); }
run();

)JAI", "a nested element of each kind", "981012 0,33,0,35,0,37,0,39,0,25,0,27,0,29,0,31 / 663 31,54,45,37 / 635 / 48.375 / 175 / 5");
		});

		test("the_nested_access_keeps_its_order_and_its_texts", [this]() {
			// the value ahead of the row; the row replaced, emptied or grown by the value's own call, the table replaced by it; a door between
			// a read and a store of one pass that grows, replaces or writes the row through another name; the inner or the outer index out of
			// range on a read and on a store; a row a typed table refuses to be null or text (the assignment raises first); an untyped
			// table's null and text rows (the general form's texts); a coroutine suspended between two stores
			agrees(R"JAI(
array<string> LOG = [];
int note(string s, int v) { LOG.push(s); return v; }
int swap_row(array<array<int>>& t, int v) { t[1] = [9, 9, 9, 9, 9, 9]; return v; }
int clear_row(array<array<int>>& t, int v) { t[1].clear(); return v; }
int grow_row(array<array<int>>& t, int v) { for (int j = 0; j < 40; ++j) { t[1].push(j); } return v; }
int swap_table(array<array<int>>& t, int v) { t = [[7, 7, 7, 7], [6, 6, 6, 6]]; return v; }
int alias_row(array<array<int>>& t, int v) { var& other = t[1]; other[2] = 55; other.push(66); return v; }
string order(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; for (int i = 0; i < n; ++i) { int a = i & 1; int b = i & 3; t[a][b] = note("v", i + 5); } return t[0].join(",") + ";" + t[1].join(",") + " " + LOG.join(""); }
string value_swaps_row(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; for (int i = 0; i < n; ++i) { int b = i & 3; t[1][b] = swap_row(t, i + 1); } return t[1].join(","); }
string value_clears_row(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; string text = ""; try { for (int i = 0; i < n; ++i) { int b = i & 3; t[1][b] = (i == 2 ? clear_row(t, i) : i + 1); } } catch (e) { text = "raised: " + to_string(e); } return t[1].join(",") + " " + text; }
string value_swaps_table(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; for (int i = 0; i < n; ++i) { int b = i & 3; t[1][b] = swap_table(t, i + 1); } return t[0].join(",") + ";" + t[1].join(","); }
string door_between(int n) { array<array<int>> t = [[0, 0, 0, 0], [1, 2, 3, 4]]; int acc = 0; for (int i = 0; i < n; ++i) { int b = i & 3; int x = t[1][b]; if (i == 2) { grow_row(t, 0); } if (i == 3) { swap_row(t, 0); } if (i == 5) { alias_row(t, 0); } t[1][b] = x + 1; acc = acc + t[1][b] + t[1].size(); } return to_string(acc) + " " + t[1].join(","); }
string inner_out_of_range(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; string text = ""; try { for (int i = 0; i < n; ++i) { int b = i; t[1][b] = note("w", i); } } catch (e) { text = "raised: " + to_string(e); } return t[1].join(",") + " " + text; }
string outer_out_of_range(int n) { array<array<int>> t = [[0, 0, 0, 0], [0, 0, 0, 0]]; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i; t[a][1] = i + 1; } } catch (e) { text = "raised: " + to_string(e); } return t[1].join(",") + " " + text; }
string read_inner_out_of_range(int n) { array<array<int>> t = [[1, 2, 3, 4], [5, 6, 7, 8]]; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int b = i; acc = acc + t[1][b]; } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text; }
string read_outer_out_of_range(int n) { array<array<int>> t = [[1, 2, 3, 4], [5, 6, 7, 8]]; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i; acc = acc + t[a][2]; } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text; }
string null_row(int n) { array<array<int>> t = [[1, 2, 3, 4], [5, 6, 7, 8]]; var nr = null; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i & 1; acc = acc + t[a][1]; t[a][2] = i; if (i == 1) { t[1] = nr; } } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text + " " + t[1].join(","); }
string text_row(int n) { array<array<int>> t = [[1, 2, 3, 4], [5, 6, 7, 8]]; var nr = "abcd"; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i & 1; acc = acc + t[a][1]; t[a][2] = i; if (i == 1) { t[1] = nr; } } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text + " " + t[1].join(","); }
string untyped_rows(int n) { array<var> t = [[1, 2, 3, 4], [5, 6, 7, 8], null, "text"]; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i; t[a][1] = i; acc = acc + t[a][1]; } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text; }
string untyped_rows_text(int n) { array<var> t = [[1, 2, 3, 4], "text"]; int acc = 0; string text = ""; try { for (int i = 0; i < n; ++i) { int a = i; acc = acc + t[a][1]; } } catch (e) { text = "raised: " + to_string(e); } return to_string(acc) + " " + text; }
array<array<int>> CT = [[1, 2, 3, 4], [5, 6, 7, 8]];
coroutine int steps() { int i = 0; while (true) { int a = i & 1; CT[a][i & 3] = CT[a][i & 3] + 10; yield CT[a][i & 3]; i = i + 1; } }
string across_a_yield(int n) { auto g = steps(); int acc = 0; for (int k = 0; k < n; ++k) { acc = acc + g.next(); if (k == 2) { CT[1] = [0, 0, 0, 0]; } if (k == 4) { CT = [[3, 3, 3, 3], [4, 4, 4, 4]]; } } return CT[0].join(",") + ";" + CT[1].join(",") + " " + to_string(acc); }
function run() -> string { return order(3) + " / " + value_swaps_row(3) + " / " + value_clears_row(4) + " / " + value_swaps_table(3) + " / " + door_between(7) + " / " + inner_out_of_range(6) + " / " + outer_out_of_range(4) + " / " + read_inner_out_of_range(6) + " / " + read_outer_out_of_range(4) + " / " + untyped_rows(5) + " / " + untyped_rows_text(3) + " / " + across_a_yield(7) + " / " + null_row(4) + " / " + text_row(4); }
run();

)JAI", "order, mutations and raises through a nested element", "5,0,7,0;0,6,0,0 vvv / 9,9,3,9,9,9 /  raised: Array index 2 out of bounds for array of size 0 / 7,7,7,7;6,6,3,6 / 168 10,10,56,5,9,9,66 / 0,1,2,3 raised: Array index 4 out of bounds for array of size 4 / 0,2,0,0 raised: Array index 2 out of bounds for array of size 2 / 26 raised: Array index 4 out of bounds for array of size 4 / 10 raised: Array index 2 out of bounds for array of size 2 / 1 raised: Subscript can only be used on arrays, maps, or types with [] operator / 103 raised: Array index 2 out of bounds for array of size 2 / 3,3,13,3;4,14,4,4 98 / 8 raised: Cannot assign 'null' to element of type 'array<int>' 5,6,1,8 / 8 raised: Cannot assign 'string' to element of type 'array<int>' 5,6,1,8");
		});

		test("the_forms_that_stay_general", [this]() {
			// three levels, an array of maps, a map of arrays, a var table, a row of instances and an outer index that is a program global
			// and a nested access outside any loop
			agrees(R"JAI(
class P { public: int hp = 1; P(int h) { hp = h; } }
int three_levels(int n) { array<array<array<int>>> t = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; t[a][b][1] = t[a][b][0] + i; acc = acc + t[a][b][1]; } return acc; }
int array_of_maps(int n) { array<map<int, int>> t = [{0: 1, 1: 2}, {0: 3, 1: 4}]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; t[a][b] = t[a][b] + i; acc = acc + t[a][b]; } return acc; }
int map_of_arrays(int n) { map<int, array<int>> t = {0: [1, 2], 1: [3, 4]}; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; t[a][b] = t[a][b] + i; acc = acc + t[a][b]; } return acc; }
int var_table(int n) { var t = [[1, 2], [3, 4]]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; t[a][b] = t[a][b] + i; acc = acc + t[a][b]; } return acc; }
int instance_rows(int n) { array<array<P>> t = [[P(1), P(2)], [P(3), P(4)]]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = (i >> 1) & 1; t[a][b] = P(i); acc = acc + t[a][b].hp; } return acc; }
int global_index(int n) { array<array<int>> t = [[1, 2], [3, 4]]; int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; G_B = (i >> 1) & 1; t[a][G_B] = t[a][G_B] + i; acc = acc + t[a][G_B]; } return acc; }
int G_B = 0;
int straight(array<array<int>>& t) { t[1][0] = t[0][1] + 5; return t[1][0] + t[0][0]; }
function run() -> string { array<array<int>> s = [[1, 2], [3, 4]]; return to_string(three_levels(9)) + " " + to_string(array_of_maps(9)) + " " + to_string(map_of_arrays(9)) + " " + to_string(var_table(9)) + " " + to_string(instance_rows(9)) + " " + to_string(global_index(9)) + " " + to_string(straight(s)); }
run();

)JAI", "the forms that stay general", "69 67 67 67 36 67 8");
		});

		test("a_nested_access_in_a_loop_with_a_try_and_a_call", [this]() {
			// the same accesses in a loop without them
			agrees(R"JAI(
int find(array<int>& xs, int v) { int k = 0; for (int x : xs) { if (x == v) { return k; } ++k; } return -1; }
int open_nested(array<array<int>>& heap, int n) {
	array<int> keys = [1, 2, 3];
	int acc = 0;
	for (int i = 0; i < n; ++i) {
		try { acc = acc + 1; } catch (e) { acc = 0; }
		int a = i & 1; int b = i & 3;
		heap[a][b] = i + find(keys, b);
		acc = acc + heap[a][b];
	}
	return acc;
}
int closed_nested(array<array<int>>& heap, int n) { int acc = 0; for (int i = 0; i < n; ++i) { int a = i & 1; int b = i & 3; heap[a][b] = i; acc = acc + heap[a][b]; } return acc; }
function run() -> string { array<array<int>> h = [[0, 0, 0, 0], [0, 0, 0, 0]]; int r = open_nested(h, 9) + closed_nested(h, 9); return to_string(r) + " " + h[0].join(",") + ";" + h[1].join(","); }
run();

)JAI", "a loop a kept call leaves open", "84 8,0,6,0;0,5,0,7");
		});
	}
};

}
using nested_element_tests = jai::foundry::tests::nested_element_tests;
FOUNDRY_REGISTER(nested_element_tests)
