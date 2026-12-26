#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <exception>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// An untyped parameter of a library array builtin's callback literal holds the receiver's elements: the checker gives its reads a proof
// kind the operand-class stamps take (the typed rows guard it), and nothing a program means or prints changes
class callback_parameter_proof_tests : public suite {
public:
	callback_parameter_proof_tests() : suite("Callback Parameter Proofs") {}

	std::string run(const std::string& source, bool proofs) {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		if (!proofs) { eng->type_proofs(false); }
		try { return eng->execute(source).to_string(); } catch (const std::exception& e) { return std::string("throw:") + e.what(); }
	}

	void same_with_and_without_proofs(const std::string& name, const std::string& expected, const std::string& source) {
		check_eq(expected, run(source, true), name + " (proofs on)");
		check_eq(expected, run(source, false), name + " (proofs off)");
	}

	void forge_tests() override {
		test("deduced_callback_results_keep_their_types", [this]() {
			same_with_and_without_proofs("map results", "a: Cannot push 'string' to array<bool>,b: Cannot push 'string' to array<int>,c: Cannot push 'float' to array<int>", R"(
				array<int> xs = [5, 3, 8];
				auto a = array::map(xs, x => x % 3 == 0);
				auto b = array::map(xs, x => x % 3);
				auto c = array::map(xs, (x, i) => x * i);
				string out = "";
				try { a.push("s"); out += "a takes a string,"; } catch (error e) { out += "a: " + e.message + ","; }
				try { b.push("s"); out += "b takes a string,"; } catch (error e) { out += "b: " + e.message + ","; }
				try { c.push(1.5); out += "c takes a float"; } catch (error e) { out += "c: " + e.message; }
				out;
			)");
		});
		test("what_the_proven_parameters_compute_is_what_the_dynamic_rows_compute", [this]() {
			same_with_and_without_proofs("sort", "83", R"(
				array<int> xs = [5, 3, 8, 1, 9, 2];
				array<int> sorted = array::sort(xs, (a, b) => a % 4 != b % 4 ? a % 4 < b % 4 : a < b);
				to_string(sorted[0]) + to_string(sorted[5]);
			)");
			same_with_and_without_proofs("reassigned", "3.5 float", R"(
				array<int> xs = [5, 3];
				array<var> r = array::map(xs, x => { x = x * 0.5; return x + 1; });
				to_string(r[0]) + " " + reflect::type_of(r[0]);
			)");
			same_with_and_without_proofs("written through a reference", "t!", R"(
				void make_text(var& v) { v = "t"; }
				array<int> xs = [5, 3];
				array<var> r = array::map(xs, x => { make_text(x); return x + "!"; });
				r[0];
			)");
			same_with_and_without_proofs("an accumulator is no element", "14.0", R"(
				array<int> xs = [5, 3, 8, 1, 9, 2];
				to_string(xs.reduce((s, x) => s + x * 0.5, 0.0));
			)");
			same_with_and_without_proofs("float elements", "0.25 2", R"(
				array<float> fs = [1.5, 0.25, 3.0];
				array<float> sorted = array::sort(fs, (a, b) => a * 2.0 < b * 2.0);
				to_string(sorted[0]) + " " + to_string(array::filter(fs, f => f / 2.0 > 0.5).size());
			)");
			same_with_and_without_proofs("overflow", "Integer overflow in '*'", R"(
				array<int> big = [4611686018427387904, 3];
				string text = "none";
				try { array<var> m = array::map(big, x => x * 4); } catch (error e) { text = e.message; }
				text;
			)");
			same_with_and_without_proofs("the other element builtins", "2 truetrue 68", R"(
				array<int> xs = [5, 3, 8, 1, 9, 2];
				int count = 0;
				xs.for_each((x, i) => { count += x * i; });
				to_string(xs.find_index(x => x - 8 == 0)) + " " + to_string(xs.some(x => x * 2 > 17)) + to_string(xs.every(x => x + 1 > 1)) + " " + to_string(count);
			)");
		});
	}
};

}

using callback_parameter_proof_tests = jai::foundry::tests::callback_parameter_proof_tests;
FOUNDRY_REGISTER(callback_parameter_proof_tests)
