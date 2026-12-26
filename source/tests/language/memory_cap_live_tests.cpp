// engine::memory_cap counts the bytes a script's values hold now: a payload (a string, an array, a map, an instance, a function, a
// coroutine's state) is charged where it is made and where it grows, and its release gives back what it was charged. Each case holds
// the interpreter, the vm and the vm-reference backend to one stated text: a loop that makes and drops values runs under a cap far
// below what it makes in all, a value that keeps growing meets the cap with its text, and a catch that lets go continues.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <optional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class memory_cap_live_tests : public suite {
public:
	memory_cap_live_tests() : suite("Memory Cap Live") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, size_t cap, size_t workers = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		e->memory_cap(cap);
		return e;
	}

	static std::string text(which w, size_t cap, const std::string& script, size_t workers = 0) {
		auto e = make_for(w, cap, workers);
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(size_t cap, const std::string& script, const std::string& expected, const std::string& what, size_t workers = 0) {
		check_eq(expected, text(which::interp, cap, script, workers), what + ": interpreter");
		check_eq(expected, text(which::vm, cap, script, workers), what + ": vm");
		check_eq(expected, text(which::vm_reference, cap, script, workers), what + ": vm-reference");
	}

	static std::string cap_text(size_t cap) {
		return "Script memory cap exceeded (" + std::to_string(cap) + " bytes) - raise engine::memory_cap or break up the work";
	}

	void forge_tests() override {
		// A block scope's declaration holds its value for one pass: the loop holds one small array at a time however it is spelled
		test("a_loop_that_declares_and_drops_an_array_holds_one_at_a_time_in_every_spelling", [this]() {
			const size_t cap = 128 * 1024;
			all(cap, "var n = 0; while (n < 100000) { var x = [1]; n += 1; } n;", "100000", "program scope");
			all(cap, "var r = 0; try { var n = 0; while (n < 100000) { var x = [1]; n += 1; } r = n; } catch (e) { r = e; } r;", "100000",
				"program-scope try");
			all(cap, "int f() { var n = 0; while (n < 100000) { var x = [1]; n += 1; } return n; } f();", "100000", "function");
			all(cap, "var n = 0; for (int i = 0; i < 100000; ++i) { string s = \"a piece past the small buffer \" + to_string(i); n += 1; } n;",
				"100000", "a string per pass");
		});

		test("an_array_cleared_and_regrown_stays_under_the_cap", [this]() {
			all(64 * 1024, R"(
				var a = [];
				for (int round = 0; round < 2000; ++round) {
					for (int i = 0; i < 200; ++i) { a.push(i); }
					a.clear();
				}
				var b = [];
				for (int round = 0; round < 2000; ++round) {
					for (int i = 0; i < 200; ++i) { b.push("item " + to_string(i)); }
					b = [];
				}
				to_string(a.size()) + " " + to_string(b.size());
			)", "0 0", "clear and reassignment");
		});

		test("a_growing_array_meets_the_cap_and_a_catch_that_lets_go_continues", [this]() {
			const size_t cap = 64 * 1024;
			all(cap, R"(
				var a = [];
				string msg = "none";
				try { while (true) { a.push("xxxxxxxxxx"); } } catch (e) { msg = e; a = []; }
				var b = [];
				for (int i = 0; i < 500; ++i) { b.push(i); }
				msg + " | " + to_string(b.size());
			)", cap_text(cap) + " | 500", "grow, catch, let go, grow again");
		});

		test("objects_made_and_dropped_stay_under_the_cap", [this]() {
			all(64 * 1024, R"(
				class Node { int x = 0; string label = ""; shared_ptr<Node> next = null; }
				int made = 0;
				for (int i = 0; i < 100000; ++i) { shared_ptr<Node> n = new Node(); n.x = i; n.label = "node " + to_string(i); made += 1; }
				made;
			)", "100000", "made and dropped");
		});

		test("closures_that_keep_each_pass_alive_meet_the_cap", [this]() {
			const size_t cap = 64 * 1024;
			all(cap, R"(
				var kept = [];
				string msg = "none";
				try { for (int i = 0; ; ++i) { string s = "pass " + to_string(i); kept.push([s]() { return s; }); } } catch (e) { msg = e; kept = []; }
				msg;
			)", cap_text(cap), "captured strings");
		});

		test("a_string_built_and_discarded_stays_under_the_cap", [this]() {
			all(32 * 1024, R"(
				int total = 0;
				for (int round = 0; round < 5000; ++round) {
					string s = "start";
					for (int k = 0; k < 20; ++k) { s += " and a little more"; }
					total += s.size();
				}
				total;
			)", std::to_string(5000 * (5 + 20 * 18)), "appends");
		});

		test("a_map_filled_erased_and_refilled_stays_under_the_cap", [this]() {
			all(64 * 1024, R"(
				var m = {};
				for (int round = 0; round < 500; ++round) {
					for (int k = 0; k < 100; ++k) { m[k] = "value " + to_string(k); }
					for (int k = 0; k < 100; ++k) { m.erase(k); }
				}
				var n = {};
				for (int round = 0; round < 500; ++round) {
					for (int k = 0; k < 100; ++k) { n["key " + to_string(k)] = k; }
					n = {};
				}
				to_string(m.size()) + " " + to_string(n.size());
			)", "0 0", "erase and reassignment");
		});

		test("coroutines_started_and_finished_stay_under_the_cap", [this]() {
			all(64 * 1024, R"(
				coroutine int count_to(int n) { for (int i = 0; i < n; ++i) { yield i; } return n; }
				int total = 0;
				for (int round = 0; round < 3000; ++round) {
					var c = count_to(3);
					total += c.next(); total += c.next(); total += c.next(); total += c.next();
				}
				total;
			)", std::to_string(3000 * 6), "finished in a loop");
		});

		// Each body counts what it holds against the allowance left when the region starts, so the result does not depend on how many
		// workers share the bodies
		test("parallel_bodies_that_allocate_and_free_agree_at_every_worker_count", [this]() {
			const std::string script = R"(
				array<int> out = [];
				for (int i = 0; i < 64; ++i) { out.push(0); }
				parallel_for (int i = 0; i < 64; i++) {
					int total = 0;
					for (int k = 0; k < 400; ++k) { string s = "piece " + to_string(i * 1000 + k); total += s.size(); }
					out[i] = total;
				}
				int sum = 0;
				for (int v : out) { sum += v; }
				sum;
			)";
			const std::string expected = text(which::interp, 0, script);
			for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
				all(48 * 1024, script, expected, std::to_string(workers) + " workers", workers);
			}
		});

		// What a region's bodies keep in the program's values counts while the region runs: bodies that each keep an array under the
		// allowance raise once together they keep more than it, at every worker count, and the program goes on after the catch
		test("parallel_bodies_that_keep_what_they_build_meet_the_cap_at_every_worker_count", [this]() {
			const size_t cap = 256 * 1024;
			const std::string script = R"(
				array<array<int>> out = [];
				for (int i = 0; i < 256; ++i) { out.push([]); }
				string msg = "none";
				try { parallel_for (int i = 0; i < 256; i++) { array<int> t = []; for (int k = 0; k < 2000; ++k) { t.push(k); } out[i] = t; } }
				catch (e) { msg = e; }
				for (int i = 0; i < 256; ++i) { out[i] = []; }
				array<int> after = [];
				for (int k = 0; k < 1000; ++k) { after.push(k); }
				msg + " | " + to_string(after.size());
			)";
			for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
				all(cap, script, cap_text(cap) + " | 1000", std::to_string(workers) + " workers", workers);
			}
		});

		// An object that dies in a body gives its charge back there, as in a plain loop: a region that makes far more than the cap in all
		// runs under it, and two thousand that each replace what the last left add no more than the copy each worker keeps of a text literal it read
		test("the_objects_a_parallel_body_drops_are_not_counted_till_the_region_ends", [this]() {
			const std::string leaf = R"(class Leaf { int id = 0; string name = ""; Leaf(int i) { id = i; name = "a name past the small buffer " + to_string(100 + i % 100); } } )";
			const std::string body = "for (int k = 0; k < 2000; ++k) { Leaf gone = Leaf(k); shared_ptr<Leaf> also = make_shared<Leaf>(gone.id); total += also.id % 7; }";
			const std::string script = leaf + "array<int> out = []; for (int i = 0; i < 64; ++i) { out.push(0); } parallel_for (int& o : out) { int total = 0; " + body +
				" o = total; } int sum = 0; for (int v : out) { sum += v; } sum;";
			for (size_t workers : { size_t(1), size_t(8) }) {
				const std::string at = std::to_string(workers) + " workers";
				all(256 * 1024, script, "383680", at, workers);
				for (which w : { which::interp, which::vm, which::vm_reference }) {
					auto e = make_for(w, size_t(1) << 32, workers);
					e->add_function("mem", [raw = e.get()]() { return static_cast<int64_t>(detail::engine_access::execution_limits(*raw).memory_used); });
					const int64_t added = e->execute(leaf + R"(
						array<shared_ptr<Leaf>> kept = [];
						for (int i = 0; i < 24; ++i) { kept.push(make_shared<Leaf>(i)); }
						void round() { parallel_for (shared_ptr<Leaf>& h : kept) { for (int k = 0; k < 4; ++k) { Leaf gone = Leaf(k); } h = make_shared<Leaf>(h.id); } }
						round();
						round();
						int before = mem();
						for (int i = 0; i < 2000; ++i) { round(); }
						mem() - before;
					)").as_int();
					const size_t literals = workers == 1 ? 0 : workers * detail::string_charge(std::string("a name past the small buffer ").size());   // a worker's comes with the first chunk it takes
					check_true(added >= 0 && added <= static_cast<int64_t>(literals), at + ", 2000 regions that replace the last one's objects add " + std::to_string(added) + ": " +
					           (w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference"));
				}
			}
		});

		// A host holds a value past its engine, and the engine's own globals die after its count closes: their charges go back to an
		// account that outlives the engine until the last of them (run under ASAN)
		test("a_value_held_past_its_engine_and_the_globals_release_after_the_count_closes", [this]() {
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				std::optional<held_value> kept;
				{
					auto e = make_for(w, 1024 * 1024);
					kept = e->hold(e->execute(R"(
						class Box { string label = "a box with a label past the small buffer"; }
						var m = {"text": "a value past the small buffer", "list": [1, 2, 3], "box": new Box()};
						for (int i = 0; i < 100; ++i) { m["list"].push("item " + to_string(i)); }
						var f = [m]() { return m["text"]; };
						[m, "a string past the small buffer of a box", [4, 5, 6], f];
					)"));
					check_true(kept->is_array(), "the result is an array");
				}
				check_true(!kept->valid(), "the held value outlived its engine");
				kept.reset();
			}
		});

		// A chain of instances linked through their fields grows the count by each block: it meets the cap, and letting the chain go
		// lets the script go on making instances
		test("a_linked_list_of_instances_meets_the_cap_and_letting_it_go_continues", [this]() {
			const size_t cap = 64 * 1024;
			all(cap, R"(
				class Node { int value = 0; shared_ptr<Node> next = null; }
				shared_ptr<Node> head = null;
				int linked = 0;
				string msg = "none";
				try { while (true) { shared_ptr<Node> n = new Node(); n.value = linked; n.next = head; head = n; linked += 1; } }
				catch (e) { msg = e; head = null; }
				int made = 0;
				for (int i = 0; i < 20000; ++i) { shared_ptr<Node> n = new Node(); n.next = new Node(); made += 1; }
				msg + " | " + (linked > 100 && linked < 2000 ? "bounded" : "linked " + to_string(linked)) + " | " + to_string(made);
			)", cap_text(cap) + " | bounded | 20000", "a list, let go, then made and dropped");
		});

		// One builtin call that builds far past the cap from a text under it, with no loop or call around it to compare the count: the
		// builtin's own work hand-overs compare it, so the parse stops inside the call and its result is never stored
		test("a_builtin_that_builds_past_the_cap_stops_inside_the_call", [this]() {
			const size_t cap = 256 * 1024;
			all(cap, R"(
				string text = "[";
				for (int i = 0; i < 60000; ++i) { text += "[],"; }
				text += "[]]";
				var parsed = null;
				string msg = "none";
				try { parsed = from_json(text); } catch (e) { msg = e; }
				msg + " | " + to_string(parsed == null);
			)", cap_text(cap) + " | true", "a parse of nested arrays");
		});

		// A chain of closures, each holding the one before it, grows the count by each function: it meets the cap
		test("a_chain_of_closures_meets_the_cap", [this]() {
			const size_t cap = 64 * 1024;
			all(cap, R"(
				var f = []() { return 0; };
				int linked = 0;
				string msg = "none";
				try { while (true) { var g = f; f = [g]() { return g() + 1; }; linked += 1; } }
				catch (e) { msg = e; f = []() { return 0; }; }
				msg + " | " + (linked > 50 && linked < 2000 ? "bounded" : "linked " + to_string(linked)) + " | " + to_string(f());
			)", cap_text(cap) + " | bounded | 0", "closures, then let go");
		});

		// A payload made before the cap is armed holds no charge: dropping it gives nothing back, and its next growth charges all it holds
		// A captured object's arrays of numbers and of inline elements are read where the program keeps them: no worker holds a copy
		test("a_region_copies_no_array_of_numbers_a_captured_object_holds", [this]() {
			const auto program = [](const std::string& element, const std::string& made, const std::string& read) {
				return "using math::vec3;\nclass Cell { float h = 1.0; int n = 2; }\nclass Strip { array<" + element + "> xs; }\n"
				       "class Field { array<Strip> strips = [Strip(), Strip()]; map<string, Strip> named = {\"a\": Strip()}; }\nField field;\n"
				       "for (int i = 0; i < 60000; ++i) { field.strips[1].xs.push(" + made + "); field.named[\"a\"].xs.push(" + made + "); }\n"
				       "array<int> got = [0, 0, 0, 0, 0, 0, 0, 0];\n"
				       "parallel_for (int& g : got) { g = int(field.strips[1].xs[59999]" + read + " + field.named[\"a\"].xs.last()" + read + "); }\nto_string(got)";
			};
			const std::string expected = "[4, 4, 4, 4, 4, 4, 4, 4]";
			all(size_t{ 6 } << 20, program("int", "2", ""), expected, "ints", 8);
			all(size_t{ 6 } << 20, program("float", "2.0", ""), expected, "floats", 8);
			all(size_t{ 6 } << 20, program("vec3", "vec3(1.0, 2.0, 3.0)", ".y"), expected, "math vectors", 8);
			for (const which w : { which::vm, which::vm_reference }) {   // the interpreter keeps each of these as an object of its own
				check_eq(expected, text(w, size_t{ 16 } << 20, program("Cell", "Cell()", ".n"), 8), "inline elements");
			}
		});

		test("a_cap_armed_mid_run_counts_what_grows_from_then_on", [this]() {
			const size_t cap = 64 * 1024;
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				const std::string tag = w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference";
				auto e = make_for(w, 0);
				e->execute("var big = []; for (int i = 0; i < 50000; ++i) { big.push(i); } var small = [1, 2, 3];");
				e->memory_cap(cap);
				check_eq(std::string("3"), e->execute("var t = []; for (int i = 0; i < 1000; ++i) { t.push(i); } t = []; to_string(small.size());").to_string(),
					tag + ": what was made before the cap is not counted");
				check_eq(std::string("0"), e->execute("big = []; small = []; var u = []; for (int i = 0; i < 1000; ++i) { u.push(i); } u = []; to_string(big.size());").to_string(),
					tag + ": dropping it gives back nothing it was not charged");
				check_eq(cap_text(cap), e->execute(R"(
					var grow = [];
					string msg = "none";
					try { while (true) { grow.push(1); } } catch (err) { msg = err; grow = []; }
					msg;
				)").to_string(), tag + ": the cap still meets real growth");
			}
		});

		// Class values made and dropped in a loop leave the count where it started on every backend, the VM's general construction too
		// (its registers and the reference mode): the dispatcher the VM keeps for a constructor is the engine's, not the script's
		test("class_values_made_and_dropped_leave_the_count_where_it_started", [this]() {
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				const std::string tag = w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference";
				auto e = make_for(w, size_t(1) << 32);
				engine* raw = e.get();
				e->add_function("mem", [raw]() { return static_cast<int64_t>(detail::engine_access::execution_limits(*raw).memory_used); });
				std::string result;
				try {
					result = e->execute(R"(
						class P { int a = 0; float b = 0.0; P(int x, float y) { a = x; b = y; } }
						int f(int n) { int base = mem(); int s = 0; for (int i = 0; i < n; ++i) { P p = P(i, 0.5); s += p.a; } return mem() - base + s * 0; }
						to_string(f(50));
					)").to_string();
				} catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				check_eq(std::string("0"), result, tag);
			}
		});
	}
};

}

using memory_cap_live_tests = jai::foundry::tests::memory_cap_live_tests;
FOUNDRY_REGISTER(memory_cap_live_tests)
