// A store in a loop into a map whose values are untyped (`map<int, var>`) is the general store's: replacing an entry that owns an instance
// runs its destructor, which reads or writes what the loop's block holds, after the block wrote back its cells, as in the interpreter. Each
// case holds the VM (proofs on and off, the reference mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class map_store_release_tests : public suite {
public:
	map_store_release_tests() : suite("Map Store Releases") {}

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

	outcome agrees(const std::string& a_script, const std::string& a_what, const std::string& a_expected) {
		const outcome interp = run_on(form::interpreter, a_script);
		check_eq(a_expected, interp.text, a_what + ": the interpreter");
		const outcome vm = run_on(form::vm, a_script);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_script, every).text, a_what + ": a miss every " + std::to_string(every)); }
		}
		return vm;
	}

	void forge_tests() override {
		test("a_destructor_the_store_runs_reads_what_the_loop_wrote", [this]() {
			// the entry's array holds the only handle to an instance whose destructor reads a global the loop writes each pass
			agrees(R"JAI(
int AT = -1;
string LOG = "";
class Boom { public: int id = 0; ~Boom() { LOG = LOG + "dtor at " + to_string(AT) + ";"; } }
int work(int n) {
	map<int, var> m = {};
	shared_ptr<Boom> s = make_shared<Boom>();
	m[3] = [s];
	s = null;
	int acc = 0;
	for (int i = 0; i < n; ++i) { AT = i; acc = acc + i; m[i & 3] = i; acc = acc + AT; }
	return acc;
}
int r = work(16);
LOG + to_string(r);
)JAI", "a destructor reading a global the block holds in a cell", "dtor at 3;240");
		});

		test("a_destructor_the_store_runs_writes_what_the_loop_reads", [this]() {
			// an array entry and a map entry each hold an instance whose destructor writes a global the loop reads right after the store
			agrees(R"JAI(
int BUMP = 0;
string LOG = "";
class Boom { public: int id = 0; ~Boom() { BUMP = 1000; LOG = LOG + "dtor;"; } }
int work(int n) {
	map<int, var> m = {};
	m[3] = [make_shared<Boom>()];
	m[1] = {7: make_shared<Boom>()};
	int acc = 0;
	for (int i = 0; i < n; ++i) { acc = acc + BUMP; m[i & 3] = i; acc = acc + BUMP + i; BUMP = BUMP + 1; }
	return acc;
}
int r = work(16);
LOG + to_string(r) + " " + to_string(BUMP);
)JAI", "a destructor writing a global the block reads", "dtor;dtor;29281 1013");
		});

		test("a_field_reference_whose_owner_the_store_lets_go", [this]() {
			// the owner of the field a reference names is held only by the entry's array: a guarded load through the field reference, and a member
			// container through it
			agrees(R"JAI(
int AT = -1;
string LOG = "";
class Canvas { public: array<int> px = [1, 2, 3, 4, 5, 6, 7, 8]; }
class Screen { public: Canvas page; ~Screen() { LOG = LOG + "dtor at " + to_string(AT) + ";"; } }
int direct(int n) {
	map<int, var> m = {}; shared_ptr<Screen> s = make_shared<Screen>(); m[3] = [s]; auto& a = s.page.px; s = null;
	int acc = 0;
	for (int i = 0; i < n; ++i) { AT = i; acc = acc + a[i & 7]; m[i & 3] = i; acc = acc + a[(i + 7) & 7]; }
	return acc;
}
int member(int n) {
	map<int, var> m = {}; shared_ptr<Screen> s = make_shared<Screen>(); m[3] = [s]; auto& c = s.page; s = null;
	int acc = 0;
	for (int i = 0; i < n; ++i) { AT = i; acc = acc + c.px[i & 7]; m[i & 3] = i; c.px[(i + 1) & 7] = i; acc = acc + c.px[(i + 7) & 7]; }
	return acc;
}
string out = "";
try { out = out + to_string(direct(16)); } catch (e) { out = out + "raised: " + e; }
out = out + " / ";
try { out = out + to_string(member(16)); } catch (e) { out = out + "raised: " + e; }
LOG + out;
)JAI", "a field reference's owner released by the store", "dtor at 3;dtor at 3;raised: Reference to a destroyed object / raised: Reference to a destroyed object");
		});

		test("a_store_over_scalar_and_string_entries", [this]() {
			agrees(R"JAI(
int work(int n) {
	map<int, var> m = {0: 1, 1: "one", 2: 2.5, 3: true};
	int acc = 0;
	for (int i = 0; i < n; ++i) { acc = acc + i; m[i & 3] = i; acc = acc + m.size(); }
	return acc + m[2];
}
work(16);
)JAI", "scalar and string entries", "198");
		});
	}
};

}
using map_store_release_tests = jai::foundry::tests::map_store_release_tests;
FOUNDRY_REGISTER(map_store_release_tests)
