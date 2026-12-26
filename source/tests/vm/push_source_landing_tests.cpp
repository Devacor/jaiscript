// An element push's source table (`out.push(table[i])`) is read again at every landing, whatever names the receiver: a frame slot, an
// environment binding, a field of the frame's receiver or of another object. A callee that replaces the table leaves the block no node of
// the old one to read. Every case holds the VM (proofs on and off, the reference mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class push_source_landing_tests : public suite {
public:
	push_source_landing_tests() : suite("Push Source Landings") {}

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

	void agrees(const std::string& a_script, const std::string& a_what) {
		const outcome interp = run_on(form::interpreter, a_script);
		check(interp.text.rfind("throw:", 0) != 0, a_what + ": the script runs (" + interp.text + ")");
		const outcome vm = run_on(form::vm, a_script);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_script, every).text, a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	// what the callee does to the source at its sixth call: another table, a longer one, one built after the old one and a spare were let
	// go, the same table emptied and filled again. The loop names the source nowhere but in the push, so nothing else of the landing
	// reads it again
	static constexpr const char* k_swaps[] = {
		"T = [100, 200, 300, 400, 500, 600, 700, 800];",
		"T = [100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200];",
		"T = [9]; JUNK = [1, 1, 1, 1, 1, 1, 1, 1]; T = [7, 7, 7, 7, 7, 7, 7, 7];",
		"T.clear(); for (int j = 0; j < 40; ++j) { T.push(j * 11); }",
	};

	void forge_tests() override {
		test("a_receiver_field_takes_elements_of_a_program_table_a_callee_replaces", [this]() {
			for (const char* swap : k_swaps) {
				agrees(std::string(R"JAI(
array<int> T = [1, 2, 3, 4, 5, 6, 7, 8];
array<int> JUNK = [0];
int swap_in(int k) { array<int> s = [k, 1]; if (k == 5) { )JAI") + swap + R"JAI( } return s[0] + s[1]; }
class W {
public:
	array<int> out = [];
	int work(int n) { int acc = 0; for (int i = 0; i < n; ++i) { int q = i & 7; acc += swap_in(i); out.push(T[q]); acc += out.size(); } return acc; }
}
function run() -> string { W w; string text = to_string(w.work(14)); for (int k = 0; k < w.out.size(); ++k) { text = text + " " + to_string(w.out[k]); } return text; }
run();
)JAI", std::string("a receiver field, a program table: ") + swap);
			}
		});

		test("a_receiver_field_takes_elements_of_another_field_a_callee_replaces", [this]() {
			agrees(R"JAI(
class W {
public:
	array<int> out = [];
	array<int> from = [1, 2, 3, 4, 5, 6, 7, 8];
	int work(int n) { int acc = 0; for (int i = 0; i < n; ++i) { int q = i & 7; acc += swap_in(i); out.push(from[q]); acc += out.size(); } return acc; }
}
W w;
int swap_in(int k) { array<int> s = [k, 1]; if (k == 5) { w.from = [100, 200, 300, 400, 500, 600, 700, 800]; } return s[0] + s[1]; }
function run() -> string { string text = to_string(w.work(14)); for (int k = 0; k < w.out.size(); ++k) { text = text + " " + to_string(w.out[k]); } return text; }
run();
)JAI", "a receiver field, a field source");
		});

		test("a_local_receiver_and_a_program_receiver_read_their_source_again_too", [this]() {
			agrees(R"JAI(
array<int> T = [1, 2, 3, 4, 5, 6, 7, 8];
array<int> OUT = [];
int swap_in(int k) { array<int> s = [k, 1]; if (k == 5) { T = [100, 200, 300, 400, 500, 600, 700, 800]; } return s[0] + s[1]; }
int local_out(int n) { array<int> out = []; int acc = 0; for (int i = 0; i < n; ++i) { int q = i & 7; acc += swap_in(i); out.push(T[q]); acc += out[out.size() - 1]; } return acc; }
class W {
public:
	int pad = 3;
	int work(int n) { int acc = 0; for (int i = 0; i < n; ++i) { int q = i & 7; acc += swap_in(i); OUT.push(T[q]); acc += OUT.size(); } return acc; }
}
function run() -> string { W w; string text = to_string(local_out(14)); T = [1, 2, 3, 4, 5, 6, 7, 8]; text = text + " " + to_string(w.work(14)); for (int k = 0; k < OUT.size(); ++k) { text = text + " " + to_string(OUT[k]); } return text; }
run();
)JAI", "a local receiver and a program receiver");
		});
	}
};

}
using push_source_landing_tests = jai::foundry::tests::push_source_landing_tests;
FOUNDRY_REGISTER(push_source_landing_tests)
