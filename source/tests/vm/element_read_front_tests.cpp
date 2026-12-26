// A fused element read takes its container where it lives (a frame slot, a bare field's cell, a reference's referent) and its index
// as the int fold gives it, or the general read's ladder when it cannot. Both must read what the program spelled: the container
// before an index that replaces it, a field reassigned between two reads, a reference's referent, the texts of a missing element,
// a class's operator[], a string's character and a map's missing key. Each case holds the interpreter, the vm and the vm-reference
// backend to one stated text, with the proofs on and off, and the vm again with a row declined every nth time where the build carries
// the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_read_front_tests : public suite {
public:
	element_read_front_tests() : suite("Element Read Front") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run(which::interp, script, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run(which::vm, script, proofs), tag + ": vm");
			check_eq(oracle, run(which::vm_reference, script, proofs), tag + ": vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(oracle, run(which::vm, script, proofs, every), tag + ": a row declined every " + std::to_string(every)); }
			}
		}
	}

	void forge_tests() override {
		test("the_container_is_read_behind_an_index_that_replaces_it", [this]() {
			// a call written in the index replaces the field the read subscripts: the read takes the array the field holds once its index
			// ran, in a loop and outside one. A class's operator+ in the index is no written call: the read keeps the array evaluated first
			all(R"JAI(class N {
	int v = 0;
	N(int x) { v = x; }
	int operator+(int k) { shared.data = [70, 80, 90]; rd.data = [40, 50, 60]; return v + k; }
}
class Box {
	array<int> data = [1, 2, 3];
	int next() { data = [10, 20, 30]; return 1; }
	int by_call() { return data[next()]; }
	int in_loop() {
		int s = 0;
		for (int k = 0; k < 3; ++k) {
			data = [1, 2, 3];
			s = s * 100 + data[next()];
		}
		return s;
	}
}
Box shared;
class Reader {
	array<int> data = [4, 5, 6];
	int by_sum(N n) { data = [4, 5, 6]; return data[n + 1]; }
}
Reader rd;
function main() -> string {
	Box b;
	string out = to_string(b.by_call()) + " " + to_string(b.data[1]) + " " + to_string(b.in_loop()) + " ";
	N n = N(0);
	out += to_string(rd.by_sum(n)) + " " + to_string(rd.data[0]) + " ";
	shared.data = [4, 5, 6];
	out += to_string(shared.data[n + 1]) + " " + to_string(shared.data[1]);
	return out;
}
main();)JAI", "20 20 202020 5 40 5 80", "index replaces the container");
		});

		test("a_field_reassigned_between_reads", [this]() {
			// a bare field read, reassigned, read again (a value read, a declaration, a reference whose element outlives the reassignment),
			// in a method and through a method of another instance
			all(R"JAI(class Holder {
	array<int> data = [1, 2, 3];
	array<string> names = ["a", "b"];
	string reads() {
		int first = data[0];
		data = [9, 8];
		int second = data[0];
		int& old = data[1];
		data = [5, 6, 7];
		string gone = "";
		try { old += 100; } catch (e) { gone = "[" + e + "]"; }
		string name = names[1];
		names = ["x", "y", "z"];
		return to_string(first) + " " + to_string(second) + " " + gone + " " + to_string(data[1]) + " " + name + names[2];
	}
	int loop_reads() {
		int s = 0;
		for (int k = 0; k < 4; ++k) {
			s += data[k % 3];
			if (k == 1) { data = [100, 200, 300]; }
		}
		return s;
	}
}
function main() -> string {
	Holder h;
	string out = h.reads() + " ";
	Holder g;
	out += to_string(g.loop_reads()) + " " + to_string(g.data[2]);
	return out;
}
main();)JAI", "1 9 [Reference to a removed array element] 6 bz 403 300", "field reassigned");
		});

		test("a_reference_container_reads_its_referent", [this]() {
			// a reference parameter over two arrays in turn, its referent replaced through it between two reads, a var& parameter over an
			// array and a string, and an element reference of a class value bound from a field and read after the field's array changed
			all(R"JAI(class P { int v = 0; P(int x) { v = x; } }
class Code {
	array<P> code = [P(1), P(2), P(3)];
	int walk() {
		int s = 0;
		for (int pc = 0; pc < 3; ++pc) {
			const P& ins = code[pc];
			s = s * 10 + ins.v;
		}
		const P& kept = code[1];
		code[1] = P(7);
		return s * 10 + kept.v;
	}
}
function twice(array<int>& xs, int i) -> int { return xs[i] + xs[i]; }
function replace(array<int>& xs) -> int {
	int before = xs[0];
	xs = [7, 8];
	return before * 10 + xs[0];
}
function any_at(var& xs, int i) -> string { return to_string(xs[i]); }
function main() -> string {
	array<int> a = [1, 2, 3];
	array<int> b = [4, 5, 6];
	string out = to_string(twice(a, 1)) + " " + to_string(twice(b, 2)) + " " + to_string(replace(a)) + " " + to_string(a[1]) + " ";
	string word = "hey";
	out += any_at(b, 0) + any_at(word, 1) + " ";
	Code c;
	out += to_string(c.walk());
	return out;
}
main();)JAI", "4 12 17 8 4e 1237", "reference container");
		});

		test("missing_elements_raise_their_texts", [this]() {
			// out of bounds and a float index over a bare field, a reference parameter and a local, read and declared
			all(R"JAI(class Holder {
	array<int> data = [1, 2, 3];
	string far(int i) { try { return to_string(data[i]); } catch (e) { return "[" + e + "]"; } }
	string declared(int i) { try { int x = data[i]; return to_string(x); } catch (e) { return "[" + e + "]"; } }
	string half() { var h = 1.5; try { return to_string(data[h]); } catch (e) { return "[" + e + "]"; } }
}
function at(array<int>& xs, int i) -> string { try { return to_string(xs[i]); } catch (e) { return "[" + e + "]"; } }
function at_declared(array<int>& xs, int i) -> string { try { int x = xs[i]; return to_string(x); } catch (e) { return "[" + e + "]"; } }
function main() -> string {
	Holder h;
	array<int> local = [4, 5];
	string out = h.far(5) + " " + h.far(-1) + " " + h.declared(3) + " " + h.half() + " " + at(local, 2) + " " + at(local, -3) + " " + at_declared(local, 2) + " ";
	int k = 9;
	try { out += to_string(local[k]); } catch (e) { out += "[" + e + "]"; }
	return out;
}
main();)JAI", "[Array index 5 out of bounds for array of size 3] [Array index -1 out of bounds for array of size 3] "
			   "[Array index 3 out of bounds for array of size 3] [Array index must be an integer] [Array index 2 out of bounds for array of size 2] "
			   "[Array index -3 out of bounds for array of size 2] [Array index 2 out of bounds for array of size 2] [Array index 9 out of bounds for array of size 2]", "missing elements");
		});

		test("a_class_operator_subscript_runs", [this]() {
			// a class with operator[] as a local, a bare field and a reference parameter's referent, read and declared
			all(R"JAI(class Grid {
	array<int> cells = [1, 2, 3];
	int reads = 0;
	int operator[](int k) { reads++; return cells[k] * 10; }
}
class Owner {
	Grid g;
	int read(int k) { int x = g[k]; return x + g[k - 1]; }
}
function through(Grid& g, int k) -> int { return g[k]; }
function main() -> string {
	Grid g;
	int i = 2;
	int x = g[i];
	Owner o;
	return to_string(x) + " " + to_string(g[1]) + " " + to_string(o.read(2)) + " " + to_string(through(g, 0)) + " " + to_string(g.reads) + " " + to_string(o.g.reads);
}
main();)JAI", "30 20 50 10 3 2", "operator[]");
		});

		test("a_string_index_reads_its_character", [this]() {
			// a local, a bare field and a reference parameter's string, in range and out of it
			all(R"JAI(class Named {
	string name = "jai";
	string at(int i) { try { return to_string(name[i]); } catch (e) { return "[" + e + "]"; } }
}
function of(string& s, int i) -> string { char c = s[i]; return to_string(c); }
function main() -> string {
	string word = "script";
	int i = 2;
	Named n;
	string out = to_string(word[i]) + n.at(1) + n.at(7) + " " + of(word, 0);
	try { out += to_string(word[i * 10]); } catch (e) { out += " [" + e + "]"; }
	return out;
}
main();)JAI", "ra[String index 7 out of bounds for string of size 3] s [String index 20 out of bounds for string of size 6]", "string index");
		});

		test("a_scalar_key_map_read_of_a_missing_key", [this]() {
			// int and string keys over a local, a bare field and a reference parameter: a present key, a missing one read (it raises), and
			// get's default
			all(R"JAI(class Book {
	map<string, int> pages = {"a": 1, "b": 2};
	string read(string k) { try { return to_string(pages[k]); } catch (e) { return "[" + e + "]"; } }
}
function look(map<int, int>& m, int k) -> string { try { return to_string(m[k]); } catch (e) { return "[" + e + "]"; } }
function main() -> string {
	map<int, int> m = {1: 10, 2: 20};
	int k = 2;
	Book b;
	string out = to_string(m[k]) + " " + look(m, 1) + " " + look(m, 5) + " " + b.read("b") + " " + b.read("q") + " " + to_string(m.get(9, -1)) + " ";
	return out + to_string(m.size()) + " " + to_string(b.pages.size());
}
main();)JAI", "20 10 [Key 5 not found in map] 2 [Key \"q\" not found in map] -1 2 2", "map missing key");
		});
	}
};

}

using element_read_front_tests = jai::foundry::tests::element_read_front_tests;
FOUNDRY_REGISTER(element_read_front_tests)
