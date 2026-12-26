// Loops that end after a few passes at each of many calls, and then run long. Each program runs on the interpreter and the vm with the same
// result.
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

class trip_valve_tests : public suite {
public:
	trip_valve_tests() : suite("Trip Valve") {}

	static std::shared_ptr<engine> make(backend_type a_backend, const std::string& a_defs) {
		auto result = jai::foundry::make_default_engine();
		result->set_backend(a_backend);
		stdlib::register_all(*result);
		result->execute(a_defs);
		return result;
	}

	static std::string text_of(engine& a_engine, const std::string& a_call) {
		try {
			return a_engine.execute(a_call).to_string();
		} catch (const std::exception& e) {
			return std::string("raised: ") + e.what();
		}
	}

	// each call on both backends, in order on one engine each
	void run(const std::string& a_defs, const std::vector<std::string>& a_calls, const std::string& a_what) {
		auto interp = make(backend_type::interpreter, a_defs);
		auto vm = make(backend_type::vm, a_defs);
		for (const std::string& call : a_calls) {
			const std::string expected = text_of(*interp, call);
			check_eq(expected, text_of(*vm, call), a_what + ": " + call);
		}
	}

	void forge_tests() override {
		const std::string loops = R"(
			int walk(int n) { int s = 0; int i = 0; while (i < n) { s = (s * 31 + i) % 1000003; i++; } return s; }
			int counted(int n) { int s = 0; for (int k = 0; k < n; k++) { s = (s * 17 + k) % 1000003; } return s; }
			int short_runs(int calls, int n) { int s = 0; for (int r = 0; r < calls; r++) { s = (s + walk(n + r % 2) + counted(n + r % 2)) % 1000003; } return s; }
		)";
		test("a_loop_that_runs_short_then_long_then_short", [this, loops]() {
			run(loops, {"short_runs(400, 1);", "walk(5000) + counted(5000);", "walk(3) + counted(3);"}, "short, long, short");
		});
		test("a_loop_that_ran_short_many_times_raises_and_breaks", [this]() {
			const std::string defs = R"(
				array<int> a = [1, 2, 3, 4, 5, 6, 7, 8];
				int sum_to(int n) { int s = 0; int i = 0; while (i < n) { s = (s * 31 + a[i]) % 1000003; i++; } return s; }
				int until(int stop) { int s = 0; int i = 0; while (i < 8) { if (a[i] == stop) { break; } s = (s * 31 + a[i]) % 1000003; i++; } return s; }
				int warm(int calls, int n, int stop) { int s = 0; for (int r = 0; r < calls; r++) { s = (s + sum_to(n + r % 2) + until(stop + r % 2)) % 1000003; } return s; }
			)";
			run(defs, {"warm(300, 0, 1);", "warm(2, 7, 7);", "warm(1, 9, 9);", "warm(3, 1, 1);"}, "a raise after cooling");
		});
		test("a_reload_of_a_loop_that_ran_short_many_times", [this]() {
			const std::string path = "trip_valve_unit.jai";
			auto unit = [](int a_mul) { return "int walk(int n) { int s = 1; int i = 0; while (i < n) { s = (s * " + std::to_string(a_mul) + " + i) % 1000003; i++; } return s; }"; };
			auto vm = make(backend_type::vm, "");
			vm->execute_file_source(path, unit(31));
			vm->execute("int t = 0; for (int r = 0; r < 400; r++) { t += walk(1 + r % 2); }");
			vm->execute_file_source(path, unit(7));
			check_eq(std::string("50"), vm->execute("walk(2);").to_string(), "the reloaded body's result");
		});
		test("a_short_range_for_keeps_its_cursor_row", [this]() {
			const std::string defs = R"(
				class Item { int x = 0; int y = 0; Item(int a, int b) { x = a; y = b; } }
				array<Item> items = [Item(1, 2)];
				int scan() { int s = 0; for (auto& it : items) { s = s + it.x * 3 + it.y; } return s; }
				int many(int calls) { int s = 0; for (int r = 0; r < calls; r++) { s = (s + scan()) % 1000003; } return s; }
			)";
			run(defs, {"many(200);"}, "a range-for of one element");
			auto vm = make(backend_type::vm, defs);
			(void)vm->execute("many(200);");
		});
		test("a_short_swap_loop_keeps_its_element_copy_row", [this]() {
			const std::string defs = R"(
				class Pair { int a = 0; int b = 0; Pair(int x, int y) { a = x; b = y; } }
				array<Pair> ps = [Pair(1, 2), Pair(3, 4), Pair(5, 6), Pair(7, 8)];
				int swap_step(array<Pair>& arr, int n) {
					int acc = 0;
					for (int i = 0; i < n; ++i) {
						int j = (i + 1) & 3;
						acc = acc + i * 3 + j;
						Pair tmp = arr[i];
						arr[i] = arr[j];
						arr[j] = tmp;
						acc = acc + i + j * 2;
					}
					return acc;
				}
				int many(int calls) { int s = 0; for (int r = 0; r < calls; ++r) { s = (s + swap_step(ps, 1)) % 1000003; } return s + ps[0].a * 10 + ps[1].b; }
			)";
			run(defs, {"many(200);"}, "a swap of one pass");
			auto vm = make(backend_type::vm, defs);
			(void)vm->execute("many(200);");
		});
		test("a_heap_push_that_passes_its_elements_to_a_function_with_a_try", [this]() {
			const std::string defs = R"(
				class HeapNode { int prio = 0; int id = 0; HeapNode(int p, int i) { prio = p; id = i; } }
				function less_node(HeapNode a, HeapNode b) -> bool { try { return a.prio <= b.prio; } catch (e) { return false; } }
				class MiniHeap {
					array<HeapNode> items = [];
					void push(HeapNode n) {
						items.push(n);
						int i = items.size() - 1;
						while (i > 0) {
							int p = (i - 1) / 2;
							if (less_node(items[p], items[i])) { break; }
							HeapNode tmp = items[i];
							items[i] = items[p];
							items[p] = tmp;
							i = p;
						}
					}
				}
				MiniHeap h = MiniHeap();
			)";
			const std::string call = "for (int k = 12; k > 0; --k) { h.push(HeapNode(k, k * 3)); } to_string(h.items[0].prio) + \":\" + to_string(h.items[0].id);";
			run(defs, {call}, "a heap's push");
		});
	}
};

}

using trip_valve_tests = jai::foundry::tests::trip_valve_tests;
FOUNDRY_REGISTER(trip_valve_tests)
