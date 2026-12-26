// A statement store or a typed move of an int, float or bool into a frame slot that holds a value of the same kind under the
// same stamp writes the payload, as every row of the full store leaves it. Each duty the store has is held to the program's
// text: a local a lambda captured by reference, a program-scope name, a coroutine's local across its yields, a parallel body's
// own locals, an enum's value (its table rows), a var slot whose kind changes, an int into a float slot, a store whose result
// is read. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, with the proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class scalar_store_row_tests : public suite {
public:
	scalar_store_row_tests() : suite("Scalar Store Rows") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& script, bool proofs) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run(which::interp, script, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run(which::vm, script, proofs), tag + ": vm");
			check_eq(oracle, run(which::vm_reference, script, proofs), tag + ": vm-reference");
		}
	}

	void forge_tests() override {
		test("stores_and_moves_of_each_kind", [this]() {
			// int, float and bool locals stored from calls, from other locals and from builtins, in a loop the call keeps general, with
			// the store's result read once
			all(R"JAI(class Sink { int n = 0; void touch() { n++; } }
function main() -> string {
	Sink s;
	array<int> z;
	map<string, int> m = {"a": 1};
	int i = 0;
	int x = 0;
	int y = 3;
	float f = 0.5;
	float g = 1.5;
	bool b = false;
	bool c = true;
	int chained = 0;
	while (i < 4) {
		s.touch();
		z.push(i);
		z.pop();
		x = y;
		y = i * 2;
		f = g;
		g = g + 1.0;
		b = c;
		c = m.contains("a") && i % 2 == 0;
		x = chained = i + 10;
		i++;
	}
	return to_string(x) + " " + to_string(y) + " " + to_string(f) + " " + to_string(g) + " " + to_string(b) + " " + to_string(c) + " " + to_string(chained);
}
main();)JAI", "13 6 4.5 5.5 true false 13", "kinds");
		});

		test("element_reads_and_builtin_results_stored", [this]() {
			// int, float and bool elements and map results stored into locals of their kinds (the typed move after an element read, the
			// store after a builtin call), in a loop the call keeps general
			all(R"JAI(class Sink { int n = 0; void touch() { n++; } }
function main() -> string {
	Sink s;
	array<int> z;
	array<int> ints = [3, 1, 4, 1, 5];
	array<float> floats = [0.5, 1.25, 2.0, 3.5, 4.75];
	array<bool> flags = [true, false, false, true, true];
	map<string, int> counts = {"a": 7, "b": 8};
	map<string, float> weights = {"a": 0.25};
	int x = 0;
	float f = 0.0;
	bool b = false;
	int n = 0;
	float w = 0.0;
	bool has = false;
	string out = "";
	for (int i = 0; i < 5; ++i) {
		s.touch();
		z.push(i);
		z.pop();
		x = ints[i];
		f = floats[i];
		b = flags[i];
		n = counts.get(i % 2 == 0 ? "a" : "b", 0);
		w = weights.get("a", 1.0);
		has = counts.contains(i < 2 ? "a" : "q");
		out += to_string(x) + "/" + to_string(f) + "/" + to_string(b) + "/" + to_string(n) + "/" + to_string(w) + "/" + to_string(has) + " ";
	}
	return out;
}
main();)JAI", "3/0.5/true/7/0.25/true 1/1.25/false/8/0.25/true 4/2.0/false/7/0.25/false 1/3.5/true/8/0.25/false 5/4.75/true/7/0.25/false ", "element and builtin results");
		});

		test("a_local_a_lambda_captured_by_reference", [this]() {
			// the outer function stores the local after the lambda took it by reference; the lambda reads and writes it
			all(R"JAI(function main() -> string {
	int counter = 1;
	float scale = 2.0;
	auto bump = [&]() { counter = counter + 10; scale = scale * 2.0; };
	string out = "";
	for (int k = 0; k < 3; ++k) {
		counter = k;
		scale = 1.5;
		bump();
		out += to_string(counter) + "/" + to_string(scale) + " ";
	}
	return out;
}
main();)JAI", "10/3.0 11/3.0 12/3.0 ", "captured");
		});

		test("a_program_scope_name_and_a_coroutine_local", [this]() {
			// a global stored inside a function and at program scope; a coroutine's locals stored between its yields
			all(R"JAI(int total = 0;
float level = 0.0;
function add(int v) { total = v; level = 1.5; }
coroutine int steps(int n) {
	int at = 0;
	bool odd = false;
	for (int i = 0; i < n; ++i) {
		at = i * 3;
		odd = i % 2 == 1;
		yield odd ? at : -at;
	}
}
string out = "";
add(4);
out += to_string(total) + " " + to_string(level) + " ";
total = 9;
level = 2.5;
for (int v : steps(4)) { out += to_string(v) + " "; }
out += to_string(total) + " " + to_string(level);
out;)JAI", "4 1.5 0 3 -6 9 9 2.5", "global and coroutine");
		});

		test("a_parallel_body_stores_its_own_locals", [this]() {
			// each body's locals are its own; the results are written to distinct elements
			all(R"JAI(function main() -> string {
	array<int> out = [0, 1, 2, 3, 4, 5, 6, 7];
	parallel_for (auto& x : out) {
		int a = 0;
		int b = x;
		a = b;
		b = a * a;
		x = b;
	}
	return out.join(",");
}
main();)JAI", "0,1,4,9,16,25,36,49", "parallel");
		});

		test("enum_var_and_converting_stores_keep_their_rows", [this]() {
			// an enum-stamped int (its table rows), a var slot whose kind changes, an int into a float slot, a char
			all(R"JAI(enum Color { red, green, blue }
function main() -> string {
	Color c = Color::red;
	Color d = Color::blue;
	c = d;
	int n = 5;
	n = c;
	var v = 1;
	v = 2;
	v = 2.5;
	v = true;
	float f = 1.0;
	f = n;
	string first = to_string(f);
	int k = 3;
	f = k;
	char ch = 'a';
	char dh = 'z';
	ch = dh;
	return to_string(c) + " " + to_string(n) + " " + to_string(v) + " " + reflect::type_of(v) + " " + first + " " + to_string(f) + " " + reflect::type_of(f) + " " + to_string(ch);
}
main();)JAI", "blue 2 true bool 2.0 3.0 float z", "enum var converting");
		});
	}
};

}

using scalar_store_row_tests = jai::foundry::tests::scalar_store_row_tests;
FOUNDRY_REGISTER(scalar_store_row_tests)
