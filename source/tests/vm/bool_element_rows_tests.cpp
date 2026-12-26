// A bool buffer's element (array<bool>) is stored, landed in a declaration or a temp and appended by the typed rows int buffers
// have: a bool into the bool buffer as a byte, the element into a bool declaration as a bool. Every other pair (a number into a bool
// buffer, a bool into a number buffer, a number declaration of a bool element) is the kernel's conversion or text. Every case holds
// the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the
// build carries the lever, and asks the vm's counters how many elements the rows took.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class bool_element_rows_tests : public suite {
public:
	bool_element_rows_tests() : suite("Bool Element Rows") {}

	enum class which { interp, vm, vm_reference };

	using sequence_fn = std::function<std::string(engine&)>;

	static std::string run(which w, const sequence_fn& body, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string value;
		try { value = body(*e); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all(const sequence_fn& body, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run(which::interp, body, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run(which::vm, body, proofs, 0), tag + ": vm");
			check_eq(oracle, run(which::vm_reference, body, proofs), tag + ": vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, body, proofs, every), tag + ": a row declined every " + std::to_string(every)); }
			}
		}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		all([script](engine& e) { return e.execute(script).to_string(); }, expected, label);
	}

	void forge_tests() override {
		test("a_bool_buffer_stores_lands_and_appends_bools", [this]() {
			// the store, the declaration and the push on the dispatcher (straight-line statements: a loop here closes into a block, whose
			// cell rows hold bool buffers already), then a method over a bare field and a loop, with the elements read back; A*'s
			// `closed[cell] = true` and `if (closed[cell])`
			all(R"JAI(class Grid {
	array<bool> walls;
	int marked = 0;
	void fill(int n) { for (int i = 0; i < n; ++i) { walls.push(i % 3 == 0); } }
	void mark(int i) { walls[i] = true; ++marked; }
	bool wall(int i) { bool w = walls[i]; return w; }
}
function main() -> string {
	array<bool> closed(8, false);
	int c0 = 0;
	int c1 = 1;
	int c2 = 2;
	closed[c0] = true;
	closed[c2 + 2] = true;
	bool was = closed[c0];
	bool other = closed[c1];
	int count = 0;
	if (was && !other) { ++count; }
	if (closed[c2 + 2]) { ++count; }
	array<bool> pushed = [];
	pushed.push(was);
	pushed.push(other);
	pushed.push(closed[c2 + 2]);
	Grid g;
	g.fill(6);
	for (int k = 0; k < 3; ++k) {
		g.mark(k * 2 + 1);
		if (g.wall(k * 2 + 1)) { ++count; }
	}
	string s = "";
	for (bool b : closed) { s += b ? "1" : "0"; }
	for (bool b : pushed) { s += b ? "P" : "p"; }
	for (int i = 0; i < 6; ++i) { s += g.walls[i] ? "W" : "."; }
	return s + " " + to_string(count) + " " + to_string(g.marked) + " " + reflect::type_of(closed[0]);
}
main();)JAI", "10001000PpPWW.W.W 5 3 bool", "rows");
		});

		test("other_pairs_take_the_kernel", [this]() {
			// a number into a bool buffer, a bool into an int, float and byte buffer, number declarations of a bool element, a bool
			// declaration of an int element, an index outside the buffer, an untyped array's bool, a var& container, the assignment's
			// value, an element reference seeing the store
			all(R"JAI(function store_through(var& xs, int i) { xs[i] = false; }
function main() -> string {
	array<bool> flags(4, false);
	array<int> ints = [0, 1, 2];
	array<float> floats = [0.5, 1.5];
	array<uint8> bytes = [1, 2];
	string out = "";
	int i = 1;
	var one = 1;
	var yes = true;
	try { flags[i] = one; } catch (e) { out += "[" + e + "]"; }
	try { ints[i] = yes; } catch (e) { out += "[" + e + "]"; }
	try { floats[i] = yes; } catch (e) { out += "[" + e + "]"; }
	try { bytes[i] = yes; } catch (e) { out += "[" + e + "]"; }
	flags[i] = true;
	try { int n = flags[i]; out += "n" + to_string(n); } catch (e) { out += "[" + e + "]"; }
	try { float x = flags[i]; out += "x" + to_string(x); } catch (e) { out += "[" + e + "]"; }
	try { bool b = ints[i]; out += "b" + to_string(b); } catch (e) { out += "[" + e + "]"; }
	int far = 9;
	try { flags[far] = true; } catch (e) { out += "[" + e + "]"; }
	try { bool f = flags[far]; out += to_string(f); } catch (e) { out += "[" + e + "]"; }
	var loose = [true, 1, false];
	loose[0] = false;
	loose[1] = true;
	loose[2] = true;
	store_through(flags, i);
	bool r = (flags[2] = true);
	auto a = flags[2];
	bool& alias = flags[3];
	flags[3] = true;
	return out + " " + to_string(loose[0]) + reflect::type_of(loose[1]) + to_string(loose[2]) + " " + to_string(flags[1]) + to_string(r) +
	       reflect::type_of(a) + to_string(alias);
}
main();)JAI", "[Cannot assign 'bool' to element of type 'float']n1x1.0btrue[Array index 9 out of bounds for array of size 4][Array index 9 out of bounds for array of size 4] falsebooltrue falsetruebooltrue", "kernel");
		});

		test("a_memory_cap_raises_at_the_same_push", [this]() {
			auto sequence = [](engine& e) {
				e.execute(R"JAI(array<bool> xs = [];
function fill() -> string { try { for (int i = 0; i < 100000; ++i) { xs.push(i % 2 == 0); } return "full"; } catch (e) { return "" + e; } }
0;)JAI");
				e.memory_cap(100000);
				std::string out = e.execute("fill();").to_string();
				e.memory_cap(0);
				return out + " " + e.execute("to_string(xs.size());").to_string();
			};
			// the buffer's room is charged where it grows, a byte an element: the push that takes it from 65536 to 131072 passes the cap
			all(sequence, "Script memory cap exceeded (100000 bytes) - raise engine::memory_cap or break up the work 65537", "cap");
		});
	}
};

}

using bool_element_rows_tests = jai::foundry::tests::bool_element_rows_tests;
FOUNDRY_REGISTER(bool_element_rows_tests)
