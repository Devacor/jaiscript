// Locals of an inline-eligible class: a local, an array's element and a call's result are one object to
// whoever looks, wherever its fields stand. Every program here runs twice, in registers and in the general form, and both print the
// expected text; under --backend=interpreter both runs are the interpreter's.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class inline_locals_tests : public suite {
public:
	inline_locals_tests() : suite("Inline Locals") {}

	static constexpr const char* k_entry = R"(
		class Entry {
			int priority = 0;
			int cell = 0;
			Entry(int a_priority, int a_cell) {
				priority = a_priority;
				cell = a_cell;
			}
		}
	)";

	static std::shared_ptr<engine> twin_engine(bool a_registers, std::shared_ptr<std::ostringstream> a_out) {
		auto eng = make_engine();
		if (!a_registers) { detail::engine_access::register_vm(*eng, false); }
		jai::stdlib::register_all(*eng);
		eng->set_output_stream(std::move(a_out));
		engine* raw = eng.get();
		eng->add_function("reload_entry", [raw]() { raw->execute("class Entry { int priority = 0; int cell = 0; int extra = 7; Entry(int a_priority, int a_cell) { priority = a_priority; cell = a_cell; } }"); });
		eng->add_function("reload_entry_body", [raw]() { raw->execute("class Entry { int priority = 0; int cell = 0; Entry(int a_priority, int a_cell) { priority = a_priority * 2; cell = a_cell; print(\"built\"); } }"); });
		return eng;
	}

	static std::string run_twin(const std::string& a_program, bool a_registers) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = twin_engine(a_registers, out);
		try {
			eng->execute(std::string(k_entry) + a_program);
		} catch (const std::exception& e) {
			*out << "raised: " << e.what() << "\n";
		}
		return out->str();
	}

	void check_twins(const std::string& a_program, const std::string& a_expected) {
		check_eq(a_expected, run_twin(a_program, true), "registers");
		check_eq(a_expected, run_twin(a_program, false), "general form");
	}

	static constexpr const char* k_heap = R"(
		class MinHeap {
			array<Entry> items;
			bool is_empty() { return items.empty(); }
			void push(int priority, int cell) {
				Entry item = Entry(priority, cell);
				items.push(item);
				int i = items.size() - 1;
				while (i > 0) {
					int parent = (i - 1) / 2;
					if (items[parent].priority <= priority) { break; }
					items[i] = items[parent];
					i = parent;
				}
				items[i] = item;
			}
			Entry pop() {
				Entry top = items[0];
				Entry last = items.pop();
				int count = items.size();
				if (count > 0) {
					int i = 0;
					while (true) {
						int child = 2 * i + 1;
						if (child >= count) { break; }
						if (child + 1 < count && items[child + 1].priority < items[child].priority) { ++child; }
						if (last.priority <= items[child].priority) { break; }
						items[i] = items[child];
						i = child;
					}
					items[i] = last;
				}
				return top;
			}
		}
	)";

	void forge_tests() override {
		test("the_heap_locals_keep_their_fields", [this]() {
			const std::string program = std::string(k_heap) + "MinHeap h; h.push(3, 1); h.push(1, 2); Entry e = h.pop(); print(e.cell);";
			check_twins(program, "2\n");
		});

		test("the_lane_reads_a_locals_field_into_its_temp", [this]() {
			const std::string program = std::string(k_heap) + R"(
				MinHeap h;
				int seed = 11;
				for (int k = 0; k < 80; ++k) {
					seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
					h.push(seed % 500, k);
				}
				int sum = 0;
				while (!h.is_empty()) {
					Entry e = h.pop();
					sum = (sum * 31 + e.priority * 7 + e.cell) & 0xFFFFFF;
				}
				print(sum);
			)";
			check_twins(program, "772376\n");
		});

		test("a_heap_of_locals_pushes_pops_and_returns_as_objects_do", [this]() {
			check_twins(std::string(k_heap) + R"(
				MinHeap h;
				int seed = 7;
				for (int k = 0; k < 60; ++k) {
					seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
					h.push(seed % 1000, k);
				}
				int sum = 0;
				string first = "";
				while (!h.is_empty()) {
					Entry e = h.pop();
					sum = (sum * 31 + e.priority * 7 + e.cell) & 0xFFFFFF;
					if (first.size() < 20) { first += to_string(e.priority) + ","; }
				}
				print(first, " ", sum);
			)", "54,81,86,86,87,112,116, 2998864\n");
		});

		test("a_local_pushed_into_an_array_of_another_kind_is_copied", [this]() {
			check_twins(R"(
				array<var> vs;
				Entry pushed() {
					Entry e = Entry(3, 30);
					vs.push(e);
					return e;
				}
				Entry r = pushed();
				print(r.priority, " ", vs[0].priority, " ", same_object(r, vs[0]));
			)", "3 3 false\n");
		});

		test("an_element_read_into_a_local_is_a_copy_and_a_store_copies_back", [this]() {
			check_twins(R"(
				array<Entry> items = [Entry(1, 10), Entry(2, 20)];
				int copied() {
					Entry top = items[0];
					items[0] = Entry(5, 50);
					items[1] = top;
					return top.priority * 100 + items[0].priority;
				}
				print(copied(), " ", items[1].cell, " ", same_object(items[0], items[1]));
			)", "105 10 false\n");
		});

		test("a_pop_whose_element_a_reference_names_keeps_its_errors", [this]() {
			check_twins(R"(
				array<Entry> items = [Entry(1, 10), Entry(2, 20)];
				int popped() {
					int& p = items[1].priority;
					Entry last = items.pop();
					p = 77;
					return last.priority;
				}
				try { print(popped()); } catch (e) { print("caught: ", e); }
				int bad_index() {
					Entry e = items[5];
					return e.priority;
				}
				try { print(bad_index()); } catch (e) { print("caught: ", e); }
				int bad_pop() {
					array<Entry> none;
					Entry e = none.pop();
					return e.priority;
				}
				try { print(bad_pop()); } catch (e) { print("caught: ", e); }
				int bad_store() {
					Entry e = Entry(1, 1);
					items[9] = e;
					return e.cell;
				}
				try { print(bad_store()); } catch (e) { print("caught: ", e); }
			)", "caught: Reference to a removed array element\ncaught: Array index 5 out of bounds for array of size 1\n"
			    "caught: Cannot pop from empty array\ncaught: Array index 9 out of bounds for array of size 1\n");
		});

		test("a_constructor_its_row_cannot_take_runs_as_written", [this]() {
			check_twins(R"(
				int widened(float f) {
					Entry e = Entry(4, 5);
					array<Entry> out;
					out.push(e);
					return out[0].cell;
				}
				print(widened(1.5));
				int converted(var t) {
					Entry e = Entry(t, 2);
					return e.priority;
				}
				print(converted(3));
				try { print(converted(true)); } catch (e) { print("caught: ", e); }
				try { print(converted(2.5)); } catch (e) { print("caught: ", e); }
			)", "5\n3\n1\ncaught: Cannot pass float to parameter 'a_priority' of 'Entry' (declared int)\n");
		});

		test("locals_survive_recursion_a_throw_and_a_loop", [this]() {
			check_twins(R"(
				array<Entry> items;
				int rec(int n) {
					Entry e = Entry(n, n * 2);
					if (n == 0) { return e.cell; }
					int below = rec(n - 1);
					return below + e.cell;
				}
				print(rec(8));
				int thrower(bool t) {
					Entry e = Entry(6, 60);
					if (t) { throw "boom"; }
					return e.cell;
				}
				try { print(thrower(false)); print(thrower(true)); } catch (e) { print("caught: ", e); }
				int looped() {
					int s = 0;
					for (int i = 0; i < 5; ++i) {
						Entry e = Entry(i, i * 3);
						items.push(e);
						s += e.cell;
					}
					return s + items.size();
				}
				print(looped());
			)", "72\n60\ncaught: boom\n35\n");
		});

		test("debug_locals_reads_a_local_of_the_class", [this]() {
			check_twins(R"(
				array<Entry> items;
				int seen() {
					Entry e = Entry(4, 40);
					var m = debug::locals();
					items.push(e);
					return e.priority + m["e"].cell + items[0].cell;
				}
				print(seen());
			)", "84\n");
		});

		test("a_reload_of_the_class_migrates_its_locals", [this]() {
			check_twins(R"(
				array<Entry> items;
				int migrated() {
					Entry e = Entry(4, 40);
					reload_entry();
					items.push(e);
					return e.priority + items[0].cell + reflect::get(items[0], "extra");
				}
				print(migrated());
				int after() {
					Entry e = Entry(1, 2);
					items.push(e);
					return items[1].cell + reflect::get(items[1], "extra");
				}
				print(after());
			)", "51\n9\n");
		});

		test("an_object_a_read_only_parameter_or_local_binds_keeps_its_place_when_the_frame_ends", [this]() {
			check_twins(R"(
				string show(array<var> all) {
					string s = "";
					for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "priority")); }
					return s;
				}
				Entry g1 = Entry(1, 0);
				Entry g2 = Entry(2, 0);
				array<Entry> arr = [Entry(100, 0)];
				int reads(Entry e) { return e.priority; }
				int binds() { Entry e = g1; return e.priority + reads(g2); }
				int sum = reads(g1) + binds();
				print(sum, show(reflect::instances("Entry")));
			)", "4 1 2 100\n");
		});

		test("an_inlined_callees_locals_that_outlive_it_move_to_the_registry_tail_as_its_frames_would", [this]() {
			check_twins(R"(
				string show(array<var> all) {
					string s = "";
					for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "priority")); }
					return s;
				}
				array<var> kept;
				Entry g0 = Entry(0, 0);
				int held(int base) {
					Entry y = Entry(base, 0);
					Entry z = Entry(base + 1, 0);
					kept = reflect::instances("Entry");
					return y.priority + z.priority;
				}
				Entry made(int base) {
					Entry e = Entry(base, 0);
					Entry f = Entry(base + 1, 0);
					kept.push(f);
					return e;
				}
				class Box {
					int base = 60;
					int held_here() {
						Entry y = Entry(base, 0);
						Entry z = Entry(base + 1, 0);
						kept.push(y);
						kept.push(z);
						return y.priority + z.priority;
					}
				}
				int outer() {
					int r = held(20);
					Entry m = made(40);
					Box b;
					int h = b.held_here();
					Entry after = Entry(50, 0);
					print("inside:", show(reflect::instances("Entry")));
					return r + m.priority + h + after.priority;
				}
				print(outer(), show(reflect::instances("Entry")));
			)", "inside: 0 21 20 41 60 61 40 50\n252 0 21 20 41 60 61\n");
		});

		test("a_block_that_ends_two_locals_at_once_relinks_the_ones_something_holds_and_nothing_else", [this]() {
			check_twins(R"(
				string show(array<var> all) {
					string s = "";
					for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "priority")); }
					return s;
				}
				array<var> kept;
				int both(int rounds) {
					int total = 0;
					for (int i = 0; i < rounds; ++i) {
						Entry a = Entry(10 * i + 1, i);
						Entry b = Entry(10 * i + 2, i);
						if (i == 1) { kept = reflect::instances("Entry"); }
						total += a.priority + b.priority + i;
					}
					return total;
				}
				Entry g = Entry(7, 7);
				print(both(3));
				print(show(reflect::instances("Entry")));
				print(show(kept));
			)", "72\n 7 12 11\n 7 11 12\n");
		});

		test("reflect_instances_lists_the_locals_of_the_running_code_after_the_standalone_objects", [this]() {
			check_twins(R"(
				string show(array<var> all) {
					string s = "";
					for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "priority")); }
					return s;
				}
				Entry g1 = Entry(1, 0);
				array<Entry> arr = [Entry(100, 0)];
				array<var> kept;
				int inner(int base) {
					Entry y = Entry(base + 2, 0);
					print("inner:", show(reflect::instances("Entry")));
					return y.priority;
				}
				Entry outer() {
					Entry x = Entry(10, 0);
					Entry w = arr[0];
					Entry g2 = Entry(2, 0);
					int r = inner(20);
					kept = reflect::instances("Entry");
					arr.push(g2);
					return x;
				}
				Entry made = outer();
				print("after:", show(reflect::instances("Entry")));
				Entry g3 = Entry(3, 0);
				print("later:", show(reflect::instances("Entry")), " ", made.priority, " ", kept.size());
			)", "inner: 1 10 100 2 22 100\nafter: 1 10 2 100 100 2\nlater: 1 10 2 100 3 100 2 10 5\n");
		});

		test("a_constructor_declaration_takes_its_arguments_at_its_calls_probe", [this]() {
			const std::string program = R"(
				int made(int a, int b) {
					Entry e = Entry(a, b);
					return e.priority * 10 + e.cell;
				}
				int seven = 0;
				for (int k = 0; k < 6; ++k) { seven += made(k, 7); }
				print(seven);
				int literal(int a) {
					Entry e = Entry(a, 9);
					return e.priority + e.cell;
				}
				print(literal(1), " ", literal(2));
				int converted(var t) {
					Entry e = Entry(t, 2);
					return e.priority;
				}
				print(converted(3), " ", converted(4));
				print(converted(true));
				try { print(converted(2.5)); } catch (e) { print("caught: ", e); }
			)";
			check_twins(program, "192\n10 11\n3 4\n1\ncaught: Cannot pass float to parameter 'a_priority' of 'Entry' (declared int)\n");
		});

		test("a_reload_that_gives_the_constructor_a_body_its_plan_cannot_take_runs_the_new_body", [this]() {
			const std::string program = R"(
				int made(int a, int b) {
					Entry e = Entry(a, b);
					return e.priority * 10 + e.cell;
				}
				print(made(1, 2), " ", made(3, 4), " ", made(5, 6));
				reload_entry_body();
				print(made(5, 6));
				print(made(7, 8));
			)";
			check_twins(program, "12 34 56\nbuilt\n106\nbuilt\n148\n");
		});

		test("a_reload_that_adds_an_initialized_field_takes_the_declaration_off_the_fused_row", [this]() {
			const std::string program = R"(
				int made(int a, int b) {
					Entry e = Entry(a, b);
					return e.priority * 10 + e.cell;
				}
				print(made(1, 2), " ", made(3, 4), " ", made(5, 6));
				reload_entry();
				print(made(5, 6), " ", made(7, 8));
				int with_extra(int a, int b) {
					Entry e = Entry(a, b);
					array<Entry> kept;
					kept.push(e);
					return e.cell + reflect::get(kept[0], "extra");
				}
				print(with_extra(1, 2), " ", with_extra(3, 4));
			)";
			check_twins(program, "12 34 56\n56 78\n9 11\n");
		});
		test("a_planned_construction_outside_a_loop_is_made_at_its_call", [this]() {
			const std::string program = R"(
				Entry make(int a, int b) { return Entry(a, b); }
				int via(int a, int b) { return make(a, b).cell + Entry(b, a).priority; }
				int total = 0;
				for (int k = 0; k < 5; ++k) { total += via(k, k + 1); }
				print(total);
				int converted(var t) { return Entry(t, 1).priority; }
				print(converted(3), " ", converted(true));
				try { print(converted(2.5)); } catch (e) { print("caught: ", e); }
				class Noisy {
					int v = 0;
					Noisy(int a_v) { v = a_v; }
					~Noisy() { print("gone ", v); }
				}
				int noisy(int a) { int r = Noisy(a).v; print("read ", r); return r; }
				print(noisy(4) + noisy(5));
			)";
			check_twins(program, "30\n3 1\ncaught: Cannot pass float to parameter 'a_priority' of 'Entry' (declared int)\ngone 4\nread 4\ngone 5\nread 5\n9\n");
		});

		test("a_reload_takes_a_planned_construction_off_its_row", [this]() {
			const std::string program = R"(
				int made(int a, int b) { return Entry(a, b).priority * 10 + Entry(b, a).cell; }
				print(made(1, 2), " ", made(3, 4));
				reload_entry_body();
				print(made(5, 6));
				reload_entry();
				int with_extra(int a) { return reflect::get(Entry(a, 1), "extra") + Entry(a, 2).cell; }
				print(made(7, 8), " ", with_extra(3));
			)";
			check_twins(program, "11 33\nbuilt\nbuilt\n105\n77 9\n");
		});
		test("a_calls_result_read_for_one_field_is_the_returned_locals", [this]() {
			const std::string program = R"(
				class Heap {
					array<Entry> items;
					Entry peek() { Entry top = items[0]; return top; }
				}
				int total(int n) {
					Heap h = Heap();
					h.items.push(Entry(3, 30));
					int sum = 0;
					for (int k = 0; k < n; ++k) { int c = h.peek().cell; int p = h.peek().priority; sum += c + p; }
					return sum;
				}
				print(total(6));
				Heap g;
				g.items.push(Entry(4, 40));
				Entry whole() { return g.peek(); }
				print(whole().cell);
			)";
			check_twins(program, "198\n40\n");
		});

		test("a_landed_result_waits_for_the_callees_destructors_and_a_reload_inside_the_callee_boxes", [this]() {
			const std::string program = R"(
				class Loud {
					int v = 0;
					Loud(int a_v) { v = a_v; }
					~Loud() { print("dtor ", v); }
				}
				class Heap {
					array<Entry> items;
					Entry take() { Loud l = Loud(7); Entry top = items[0]; return top; }
					Entry reloading() { Entry top = items[0]; reload_entry(); return top; }
				}
				int read() {
					Heap q = Heap();
					int c = 0;
					for (int k = 0; k < 3; ++k) { q.items.push(Entry(1, 2)); int v = q.take().cell; print("read ", v); c += v; }
					return c;
				}
				print(read());
				int reread() { Heap q = Heap(); q.items.push(Entry(1, 2)); q.items.push(Entry(1, 3)); int a = q.reloading().cell; int b = q.reloading().cell; return a * 10 + b; }
				print(reread());
				print(reread());
			)";
			check_twins(program, "dtor 7\nread 2\ndtor 7\nread 2\ndtor 7\nread 2\n6\n22\n22\n");
		});

		test("a_debugger_stop_inside_the_callee_sees_the_local_and_the_read_its_value", [this]() {
			const std::string program = std::string(k_entry) + R"(
				class Heap {
					array<Entry> items;
					Entry peek() {
						Entry top = items[0];
						return top;
					}
				}
				int total(int n) {
					Heap h = Heap();
					h.items.push(Entry(5, 50));
					int sum = 0;
					for (int k = 0; k < n; ++k) { if (k == 2) { arm(); } int c = h.peek().cell; sum += c; }
					return sum;
				}
				total(4);
			)";
			auto stopped = [&](bool a_registers) {
				auto out = std::make_shared<std::ostringstream>();
				auto e = twin_engine(a_registers, out);
				auto& dbg = e->debugger();
				std::string stops;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += std::to_string(s.line) + ":";
					for (const auto& v : dbg.list_locals(0)) { if (v.name == "top") { stops += " top=" + v.value; } }
					stops += ";";
					dbg.set_enabled(false);
				});
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				const int line = 1 + static_cast<int>(std::count(program.begin(), program.begin() + static_cast<std::ptrdiff_t>(program.find("return top;")), '\n'));
				e->add_function("arm", [d, line, raw]() { d->set_breakpoints("<script>", {line}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			const std::string general = stopped(false);
			check(general.find("200 ") == 0, "the general form's sum: " + general);
			check_eq(general, stopped(true), "the stop and the read alike in registers");
		});

		// A map key is the local's own object (an identity key is found again through the local), so a viewed local that keys a map hands
		// the map its view: the view takes its cells' values when its frame leaves. Each case runs again over a second map with the same
		// frame layout, whose cells land where the first call's were
		static constexpr const char* k_keys = R"(
			class P { int v = 0; P(int a) { v = a; } }
			class Q { int v = 0; Q(int a) { v = a; } int operator<=>(Q o) { return v - o.v; } }
			function values_of(var& m) -> string { array<string> parts = []; for (auto& [k, v] : m) { parts.push(to_string(k.v) + ":" + to_string(v)); } parts.sort(); string s = ""; for (string& p : parts) { s += p + " "; } return s; }
		)";

		test("a_viewed_local_that_keys_a_map_keeps_its_value_after_its_frame_leaves", [this]() {
			check_twins(std::string(k_keys) + R"(
				function untyped(var& m, int x) { P a = P(x); m[a] = x; }
				var u = {}; var u2 = {}; untyped(u, 4); untyped(u2, 77);
				print(values_of(u));
			)", "4:4 \n");
		});

		test("a_viewed_local_that_keys_a_typed_map_of_an_ordered_class_keeps_its_value", [this]() {
			check_twins(std::string(k_keys) + R"(
				function typed(map<Q, int>& m, int x) { Q a = Q(x); m[a] = x; Q b = Q(x + 1); m[b] = x + 1; }
				map<Q, int> t = {}; map<Q, int> t2 = {}; typed(t, 4); typed(t2, 77);
				print(values_of(t));
			)", "4:4 5:5 \n");
		});

		test("a_viewed_local_that_keys_a_map_by_identity_is_found_through_it_and_keeps_its_value", [this]() {
			check_twins(std::string(k_keys) + R"(
				function identity(var& m, int x) -> bool { P a = P(x); m[a] = x; return m.contains(a); }
				var d = {}; var d2 = {}; bool found = identity(d, 4); identity(d2, 77);
				print(to_string(found) + " " + values_of(d));
			)", "true 4:4 \n");
		});

		test("a_viewed_key_in_a_returned_map_a_merged_map_and_keys_keeps_its_value", [this]() {
			check_twins(std::string(k_keys) + R"(
				function returned(int x) -> var { Q a = Q(x); var m = {}; m[a] = x; return m; }
				function merged(var& m, int x) { Q a = Q(x); var local = {}; local[a] = x; m.merge(local); }
				function keys_out(int x) -> var { Q a = Q(x); var local = {}; local[a] = x; return local.keys(); }
				var r = returned(4); var r2 = returned(77);
				var g = {}; var g2 = {}; merged(g, 4); merged(g2, 77);
				var k = keys_out(5); var k2 = keys_out(77);
				print(values_of(r) + "| " + values_of(g) + "| " + to_string(k[0].v));
			)", "4:4 | 4:4 | 5\n");
		});

		test("a_viewed_key_outlives_its_block_and_its_loop_pass", [this]() {
			check_twins(std::string(k_keys) + R"(
				function in_block(var& m, int x) -> int { int g = 0; { P a = P(x); m[a] = x; } { P b = P(x + 50); g = b.v; } return g; }
				function in_loop(var& m, int x) { for (int i = x; i < x + 3; ++i) { Q a = Q(i); m[a] = i; } }
				var b = {}; var b2 = {}; int g = in_block(b, 4); in_block(b2, 77);
				var l = {}; var l2 = {}; in_loop(l, 4); in_loop(l2, 77);
				print(to_string(g) + " " + values_of(b) + "| " + values_of(l));
			)", "54 4:4 | 4:4 5:5 6:6 \n");
		});

		test("a_viewed_key_outlives_a_throw_out_of_its_frame", [this]() {
			check_twins(std::string(k_keys) + R"(
				function then_throw(var& m, int x) { P a = P(x); m[a] = x; if (x < 50) { throw "thrown"; } }
				function deeper(var& m, int x) { then_throw(m, x); }
				var e = {}; var e2 = {};
				try { then_throw(e, 4); } catch (x) { }
				then_throw(e2, 77);
				var f = {}; var f2 = {};
				try { deeper(f, 5); } catch (x) { }
				deeper(f2, 78);
				print(values_of(e) + "| " + values_of(f));
			)", "4:4 | 5:5 \n");
		});

		test("a_viewed_key_beside_a_lambda_that_captured_it_and_beside_its_copies_in_arrays", [this]() {
			// the map key shares the view; the lambda and the arrays hold copies: each keeps its own value after the frame leaves
			check_twins(std::string(k_keys) + R"(
				var G = null;
				function captured(var& m, int x) -> int { P a = P(x); m[a] = x; G = [a]() { return a.v; }; return a.v; }
				function into_values(var& m, array<P>& arr, int x) { P a = P(x); m[a] = x; arr.push(a); }
				function into_var(var& m, var& arr, int x) { P a = P(x); m[a] = x; arr.push(a); }
				var c = {}; var c2 = {}; captured(c, 4); var g4 = G(); captured(c2, 77);
				array<P> av = []; var v = {}; var v2 = {}; into_values(v, av, 5); into_values(v2, av, 77);
				var aw = []; var w = {}; var w2 = {}; into_var(w, aw, 6); into_var(w2, aw, 77);
				print(values_of(c) + "| " + to_string(g4) + " " + to_string(G()) + "| " + values_of(v) + to_string(av[0].v) + "| " + values_of(w) + to_string(aw[0].v));
			)", "4:4 | 4 77| 5:5 5| 6:6 6\n");
		});

		test("a_local_stored_into_a_container_is_a_copy_that_outlives_its_frame", [this]() {
			// a push, an element store, an array literal, a map value, a field and an insert copy the local: a write to the local after the
			// store, and the next call's cells over the same slots, reach none of them
			check_twins(std::string(k_keys) + R"(
				class Holder { P p = P(0); }
				function pushed(var& arr, int x) -> int { P a = P(x); arr.push(a); a.v = 0; return a.v; }
				function stored(array<P>& arr, int x) -> int { P a = P(x); arr[0] = a; a.v = 0; return a.v; }
				function literal(int x) -> var { P a = P(x); var arr = [a, a]; return arr; }
				function entry(var& m, int x) -> int { P a = P(x); m[x] = a; a.v = 0; return a.v; }
				function field(Holder& h, int x) -> int { P a = P(x); h.p = a; a.v = 0; return a.v; }
				function inserted(var& arr, int x) -> int { P a = P(x); arr.insert(0, a); a.v = 0; return a.v; }
				var pa = []; var pa2 = []; pushed(pa, 4); pushed(pa2, 77);
				array<P> sa = [P(0)]; array<P> sa2 = [P(0)]; stored(sa, 5); stored(sa2, 77);
				var la = literal(6); var la2 = literal(77);
				var em = {}; var em2 = {}; entry(em, 7); entry(em2, 77);
				Holder h = Holder(); Holder h2 = Holder(); field(h, 8); field(h2, 77);
				var ia = []; var ia2 = []; inserted(ia, 9); inserted(ia2, 77);
				print(to_string(pa[0].v) + " " + to_string(sa[0].v) + " " + to_string(la[0].v + la[1].v) + " " + to_string(em[7].v) + " " + to_string(h.p.v) + " " + to_string(ia[0].v));
			)", "4 5 12 7 8 9\n");
		});

		test("a_viewed_key_its_slot_names_through_a_reference_keeps_its_value_after_its_frame_leaves", [this]() {
			// a callee's capture of its reference parameter boxes the view into a shared cell the local's slot then names: a return in the
			// local's scope, a throw, the scope's own end and a loop's next pass each leave the key its value
			check_twins(std::string(k_keys) + R"(
				var G = null;
				function keep(P& p) { G = [&p]() { return p.v; }; }
				function keep_ordered(Q& q) { G = [&q]() { return q.v; }; }
				function returned(var& m, int x) -> int { P a = P(x); m[a] = x; keep(a); return a.v; }
				function thrown(map<Q, int>& m, int x) { Q a = Q(x); m[a] = x; keep_ordered(a); if (x < 50) { throw "thrown"; } }
				function fell_off(var& m, int x) { P a = P(x); keep(a); m[a] = x; }
				function looped(var& m, int x) -> int { int n = 0; for (int i = x; i < x + 3; ++i) { P a = P(i); m[a] = i; keep(a); if (i == x + 1) { continue; } n += a.v; } return n; }
				var u = {}; var u2 = {}; returned(u, 4); int g4 = G(); returned(u2, 77);
				map<Q, int> t = {}; map<Q, int> t2 = {};
				try { thrown(t, 5); } catch (e) { }
				int g5 = G(); thrown(t2, 78);
				var w = {}; var w2 = {}; fell_off(w, 6); int g6 = G(); fell_off(w2, 79);
				var l = {}; var l2 = {}; int n = looped(l, 7); int g7 = G(); looped(l2, 80);
				print(values_of(u) + to_string(g4) + " | " + values_of(t) + to_string(g5) + " | " + values_of(w) + to_string(g6) + " | " + values_of(l) + to_string(g7) + " " + to_string(n));
			)", "4:4 4 | 5:5 5 | 6:6 6 | 7:7 8:8 9:9 9 16\n");
		});

		test("a_viewed_key_a_reference_names_keeps_its_value_when_its_local_is_declared_again_after_a_caught_throw", [this]() {
			check_twins(std::string(k_keys) + R"(
				var H = [];
				function keep(P& p) { H.push([&p]() { return p.v; }); }
				function thrower(P& p) { keep(p); throw "thrown"; }
				function caught(var& m, int x) -> int { int n = 0; for (int i = x; i < x + 3; ++i) { try { P a = P(i); m[a] = i; keep(a); throw "thrown"; } catch (e) { n += 1; } } return n; }
				function caught_below(var& m, int x) -> int { int n = 0; int i = x; while (i < x + 3) { try { P a = P(i); m[a] = i; i += 1; thrower(a); } catch (e) { n += 1; } } return n; }
				var c = {}; var c2 = {}; int n = caught(c, 7); caught(c2, 80);
				var d = {}; var d2 = {}; n += caught_below(d, 4); caught_below(d2, 90);
				print(values_of(c) + to_string(H[0]()) + to_string(H[1]()) + to_string(H[2]()) + " | " + values_of(d) + to_string(H[6]()) + to_string(H[7]()) + to_string(H[8]()) + " " + to_string(n));
			)", "7:7 8:8 9:9 789 | 4:4 5:5 6:6 456 6\n");
		});
	}
};

} // namespace jai::foundry::tests

using inline_locals_tests = jai::foundry::tests::inline_locals_tests;
FOUNDRY_REGISTER(inline_locals_tests)
