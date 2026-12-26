// An element alias's source table is read where it stands when the alias is bound again, judged or checked: a block parked across code
// it does not run keeps no address into storage that code can move. The value stack moves when a callee's frames outgrow it (256 slots
// first, then at every doubling), the iteration states when a callee's range-for grows them, and a table leaves its frame slot for a
// cell when a callee binds it by reference. Every case holds the VM (proofs on and off, the reference mode, injected misses) to the
// interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class alias_source_tests : public suite {
public:
	alias_source_tests() : suite("Alias Sources") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	static std::string run_on(form a_form, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// every form agrees with the interpreter
	void agrees(const std::string& a_script, const std::string& a_what) {
		const std::string interp = run_on(form::interpreter, a_script);
		check(interp.rfind("throw:", 0) != 0, a_what + ": the script runs (" + interp + ")");
		check_eq(interp, run_on(form::vm, a_script), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_script), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_script), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_on(form::vm, a_script, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	// a function whose frame holds `a_locals` slots: one call of it moves the value stack once the stack is smaller
	static std::string wide(const std::string& a_name, int a_locals) {
		std::string body = "int v0 = a + 1;";
		for (int j = 1; j < a_locals; ++j) { body += " int v" + std::to_string(j) + " = v" + std::to_string(j - 1) + " + 1;"; }
		return "int " + a_name + "(int a) { " + body + " return v" + std::to_string(a_locals - 1) + "; }\n";
	}
	// three relocations, at the third, sixth and ninth pass of the caller's loop
	static std::string wides() { return wide("w300", 300) + wide("w700", 700) + wide("w1500", 1500); }
	static constexpr const char* k_grow = "int grow(int k) { array<int> s = [k, 1]; if (k == 2) { return w300(k) - 300; } if (k == 5) { return w700(k) - 700; } if (k == 8) { return w1500(k) - 1500; } return s[0] + s[1]; }\n";
	static constexpr const char* k_table = "[[1, 2, 3, 4], [5, 6, 7, 8], [9, 10, 11, 12], [13, 14, 15, 16]]";
	static constexpr const char* k_sum = "for (int k = 0; k < 4; ++k) { acc += t[k][0] * (k + 1) + t[k][1]; }";

	void forge_tests() override {
		test("a_boundary_statements_callee_moves_the_stack_under_an_alias_of_a_local_table", [this]() {
			agrees(wides() + R"JAI(
int big(int a) { switch (a) { case 2: return w300(a) - 300; case 5: return w700(a) - 700; case 8: return w1500(a) - 1500; default: return a + 2; } }
int work(int n) { array<array<int>> t = )JAI" + k_table + R"JAI(; int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += big(i == 20 ? 1 : i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12);
)JAI", "a boundary statement");
		});

		test("a_door_callee_moves_the_stack_under_an_alias_of_a_local_table", [this]() {
			agrees(wides() + k_grow + R"JAI(
int work(int n) { array<array<int>> t = )JAI" + k_table + R"JAI(; int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12);
)JAI", "a door callee");
		});

		test("a_table_passed_by_value_is_a_frame_slot_too", [this]() {
			agrees(wides() + k_grow + R"JAI(
array<array<int>> SOURCE = )JAI" + k_table + R"JAI(;
int work(int n, array<array<int>> t) { int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12, SOURCE) + SOURCE[0][0];
)JAI", "a by-value table");
		});

		test("a_callee_that_takes_the_table_by_reference_moves_it_out_of_its_slot", [this]() {
			// binding the table to a reference parameter may box it in place: the slot then holds the reference and the array sits in its cell
			for (const char* forms : { "array<array<int>> t|array<array<int>>& a", "var t|var& a", "auto t|array<array<int>>& a" }) {
				const std::string both(forms);
				const std::string local = both.substr(0, both.find('|')), parameter = both.substr(both.find('|') + 1);
				agrees("int touch(" + parameter + R"JAI(, int k) { array<int> s = [k, 1]; if (k == 100) { a[0][0] = 5; } return s[0] + s[1]; }
int work(int n) { )JAI" + local + " = " + k_table + R"JAI(; int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += touch(t, i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12);
)JAI", "a table passed by reference (" + local + ")");
			}
		});

		test("a_table_that_is_no_frame_slot_keeps_the_cell_its_resolution_found", [this]() {
			// a field of a local instance (its base is a frame slot, the table is not), a field of the receiver, a program table and a table the
			// caller's slot holds behind a reference parameter: the stack moves under each, and a callee takes the instance by reference
			for (const char* rows : { "array<array<int>> rows", "var rows" }) {
				agrees(wides() + k_grow + "class Holder { public: " + rows + " = " + k_table + R"JAI(; }
int touch(Holder& h, int k) { array<int> s = [k, 1]; if (k == 100) { h.rows[0][0] = 5; } return s[0] + s[1]; }
int work(int n) { Holder h = Holder(); int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = h.rows[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	for (int i = 0; i < n; ++i) { var& r = h.rows[i & 3]; acc += r[i & 3]; acc += touch(h, i); r[0] = r[0] + 1; acc += r[1]; }
	for (int k = 0; k < 4; ++k) { acc += h.rows[k][0] * (k + 1) + h.rows[k][1]; }
	return acc; }
work(12);
)JAI", std::string("a field of a local instance (") + rows + ")");
			}
			agrees(wides() + k_grow + "array<array<int>> G = " + k_table + ";\nclass W { public: array<array<int>> rows = " + k_table + R"JAI(;
	int work(int n) { int acc = 0;
		for (int i = 0; i < n; ++i) { var& r = rows[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
		for (int i = 0; i < n; ++i) { var& r = G[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
		for (int k = 0; k < 4; ++k) { acc += rows[k][0] * (k + 1) + rows[k][1] + G[k][0] * (k + 2) + G[k][1]; }
		return acc; } }
W w;
w.work(12);
)JAI", "a field of the receiver and a program table");
			agrees(wides() + k_grow + R"JAI(
int work(int n, array<array<int>>& t) { int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
int outer() { array<array<int>> t = )JAI" + k_table + R"JAI(; int a = work(12, t); return a + t[0][0]; }
outer();
)JAI", "the caller's table behind a reference parameter");
		});

		test("a_raw_callee_chain_moves_the_stack_with_no_landing", [this]() {
			// chain is a frame program that enters itself raw: its frames move the stack and no general code runs, so the caller's block has no
			// landing; the string statement of the eighth pass leaves the block, and the general form then reads the alias from its slot
			std::string chain = "int chain(int n, int a) { int v0 = a + 1;";
			for (int j = 1; j < 40; ++j) { chain += " int v" + std::to_string(j) + " = v" + std::to_string(j - 1) + " + 1;"; }
			chain += " if (n == 0) { return v39 - 40; } int below = chain(n - 1, v39 - 40); return below; }\n";
			agrees(chain + R"JAI(
int work(int n) { array<array<int>> t = )JAI" + k_table + R"JAI(; int acc = 0; string note = "";
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; int d = 1; if (i == 2) { d = 24; } acc += chain(d, i); if (i == 7) { note = note + "x"; } r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc + note.size(); }
work(12);
)JAI", "a raw chain");
		});

		test("a_callees_range_for_grows_the_iteration_states_under_a_by_reference_range_variable", [this]() {
			agrees(R"JAI(
array<int> few = [1, 2];
int nest(int k) { array<int> s = [k, 0]; int total = 0;
	if (s[0] == 1) { for (int a : few) { for (int b : few) { for (int c : few) { for (int d : few) { for (int e : few) { for (int f : few) { for (int g : few) { for (int h : few) { total += a + b + c + d + e + f + g + h; } } } } } } } } }
	return total + s[0]; }
int work(int n) { array<array<int>> t = )JAI" + std::string(k_table) + R"JAI(; int acc = 0; int i = 0;
	for (auto& r : t) { acc += r[i & 3]; acc += nest(i); r[0] = r[0] + 1; acc += r[1]; i = i + 1; }
	)JAI" + k_sum + R"JAI( return acc; }
work(4);
)JAI", "a by-reference range");
		});

		test("a_string_alias_of_a_local_table_borrows_its_text_across_a_moved_stack", [this]() {
			agrees(wides() + k_grow + R"JAI(
int work(int n) { array<string> names = ["ab", "cde", "f", "ghij"]; int acc = 0;
	for (int i = 0; i < n; ++i) { const string& s = names[i & 3]; acc += s.size(); acc += grow(i); acc += s.size() * 2; }
	return acc; }
work(12);
)JAI", "a string alias");
		});

		// the declared referent is admitted against the element type the table declares, read from the table's value at each new binding
		auto declared_reference_over = [this](const std::string& a_table) {
			agrees(wides() + k_grow + R"JAI(
int work(int n) { )JAI" + a_table + " = " + k_table + R"JAI(; int acc = 0;
	for (int i = 0; i < n; ++i) { array<int>& r = t[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12);
)JAI", "a declared array reference over " + a_table);
		};
		test("a_reference_declared_an_array_judges_its_element_by_the_table_it_names_now", [declared_reference_over]() { declared_reference_over("array<array<int>> t"); });
		// a var table declares no element type: the admission reads the stamp of whatever the kept address holds
		test("a_reference_declared_an_array_over_a_var_table_reads_the_table_it_names_now", [declared_reference_over]() { declared_reference_over("var t"); });

		test("a_coroutines_frame_and_a_generator_resumed_under_a_parked_block", [this]() {
			// the same loop in a coroutine's frame, whose own stack its callee moves; and a block parked on a call that resumes a generator
			// whose frames move the generator's stack
			agrees(wides() + k_grow + R"JAI(
coroutine int gen(int n) { array<array<int>> t = )JAI" + k_table + R"JAI(; int acc = 0;
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += grow(i); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( yield acc; yield acc + 1; }
int total = 0;
for (auto v : gen(12)) { total += v; }
total;
)JAI", "a coroutine's frame");
			agrees(wides() + k_grow + R"JAI(
coroutine int ticks() { int k = 0; while (true) { yield grow(k); k = k + 1; } }
int work(int n) { array<array<int>> t = )JAI" + k_table + R"JAI(; int acc = 0; auto g = ticks();
	for (int i = 0; i < n; ++i) { var& r = t[i & 3]; acc += r[i & 3]; acc += g.next(); r[0] = r[0] + 1; acc += r[1]; }
	)JAI" + k_sum + R"JAI( return acc; }
work(12);
)JAI", "a generator resumed under a block");
		});
	}
};

}
using alias_source_tests = jai::foundry::tests::alias_source_tests;
FOUNDRY_REGISTER(alias_source_tests)
