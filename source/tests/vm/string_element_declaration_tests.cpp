// A string local a loop's body declares from an element of an array (`string ch = glyph[cell];`) is a load of the loop's block: the slot
// takes the element as the declaration lands it and the block's cell borrows the slot's node, so the loop neither parks at the statement
// nor misses there. Each case holds the VM (proofs on and off, the reference mode, injected misses) to the interpreter's text; the
// listings and the block counters say where the declaration runs.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class string_element_declaration_tests : public suite {
public:
	string_element_declaration_tests() : suite("String Element Declarations") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	struct outcome { std::string text; };

	static std::shared_ptr<engine> engine_for(form a_form, size_t a_workers = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_workers) { e->execution_budget(0); e->parallel_thread_count(a_workers); }
		return e;
	}

	static outcome run_on(form a_form, const std::string& a_script, uint32_t a_miss_every = 0, size_t a_workers = 0) {
		auto e = engine_for(a_form, a_workers);
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	outcome agrees(const std::string& a_script, const std::string& a_what, size_t a_workers = 0) {
		const outcome interp = run_on(form::interpreter, a_script, 0, a_workers);
		check(interp.text.rfind("throw:", 0) != 0, a_what + ": the script runs (" + interp.text + ")");
		const outcome vm = run_on(form::vm, a_script, 0, a_workers);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script, 0, a_workers).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script, 0, a_workers).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_script, every, a_workers).text, a_what + ": a miss every " + std::to_string(every)); }
		}
		return vm;
	}

	// how many holders each string of the program table T has once the script is done (the table's own, and nothing a frame left behind)
	static std::string holders_of_table(form a_form, const std::string& a_script) {
		auto e = engine_for(a_form);
		std::string result;
		try {
			const script_value table = e->execute(a_script);
			const script_array* node = table.deref().raw_storage_index() == script_value::TYPEID_ARRAY ? table.deref().unchecked_array_node() : nullptr;
			if (!node || node->kind() != script_array::kind_t::str) return "no string table";
			for (const auto& text : node->strs()) { result += std::to_string(text.use_count()) + " "; }
		} catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	void forge_tests() override {
		test("a_string_declared_from_an_array_element_runs_in_the_block", [this]() {
			agrees(R"JAI(
array<string> NAMES = ["ab", "", "cd", "", "ef", "g", "", "hij"];
class W {
	array<string> glyph = ["a", "", "bc", "", "d", "", "", "efg"];
	int w = 4;
	string field_rows(int n) { array<string> parts = []; for (int row = 0; row < n; ++row) { for (int x = 0; x < w; ++x) { int cell = row * w + x; string ch = glyph[cell & 7]; if (ch != "") { parts.push(ch); } else { parts.push("."); } } } return parts.join(""); }
}
string local_table(int n) { array<string> t = ["x", "", "yz", "w"]; array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = t[i & 3]; if (ch != "") { parts.push(ch); } } return parts.join("|"); }
string by_reference(array<string>& t, int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = t[i & 7]; if (ch == "") { continue; } parts.push(ch); } return parts.join("|"); }
string by_const_reference(const array<string>& t, int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = t[i & 7]; parts.push(ch); } return parts.join("|"); }
string by_value(array<string> t, int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = t[i & 7]; parts.push(ch); } return parts.join("|"); }
string unproven(var t, int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = t[i & 3]; parts.push(ch); } return parts.join("|"); }
string program_table(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = NAMES[i & 7]; parts.push(ch); } return parts.join("|"); }
string of_object(int n) { W o; array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = o.glyph[i & 7]; parts.push(ch); } return parts.join("|"); }
string spelled_const(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { const string ch = NAMES[(i + 1) & 7]; parts.push(ch); } return parts.join("|"); }
function run() -> string { W w; return w.field_rows(5) + " / " + local_table(9) + " / " + by_reference(NAMES, 9) + " / " + by_const_reference(NAMES, 9) + " / " + by_value(NAMES, 9) + " / " + unproven(NAMES, 9) + " / " + unproven("wxyz", 6) + " / " + program_table(9) + " / " + of_object(9) + " / " + spelled_const(5); }
run();
)JAI", "a string table of each kind");
		});

		test("the_declared_string_outlives_what_a_callee_does_to_the_table", [this]() {
			// the element replaced, the table emptied (the next read raises), grown, replaced whole, or an element rebuilt from another
			for (const char* change : { "T[2] = \"CC\";", "T.clear();", "for (int j = 0; j < 100; ++j) { T.push(\"g\" + to_string(j)); }", "T = [\"w\", \"x\", \"y\", \"z\"];", "T[(k + 1) & 3] = T[k & 3] + \"+\";" }) {
				agrees(std::string(R"JAI(
array<string> T = ["a", "b", "c", "d"];
int poke(int k) { if (k == 5) { )JAI") + change + R"JAI( } return k; }
string work(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; int k = poke(i); parts.push(ch); if (k == 7) { parts.push("!"); } } return parts.join(""); }
function run() -> string { string text = ""; try { text = work(12); } catch (e) { text = "raised: " + to_string(e); } return text + " " + to_string(T.size()); }
run();
)JAI", std::string("a callee changes the table: ") + change);
			}
		});

		test("an_element_that_is_no_string_is_the_general_declarations", [this]() {
			agrees(R"JAI(
string work(int n) { array<var> mixed = ["a", "bc", 5, "d", 2.5, true]; string out = ""; for (int i = 0; i < n; ++i) { string ch = mixed[i]; out += ch; out += "."; } return out; }
string all_text(int n) { array<var> names = ["x", "yy", ""]; array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = names[i % 3]; parts.push(ch); } return parts.join("-"); }
function run() -> string { string text = all_text(7) + " "; try { text = text + work(2); text = text + work(6); } catch (e) { text = text + " raised: " + to_string(e); } return text; }
run();
)JAI", "a var array");
		});

		test("the_slot_holds_the_string_once_and_gives_it_up_with_its_frame", [this]() {
			// every pass shares the element's node with the slot; a frame that returns, and one a callee's raise unwinds, leave each string with
			// the table's own holder and nothing else
			const std::string script = R"JAI(
array<string> T = [];
for (int k = 0; k < 4; ++k) { T.push("text " + to_string(k)); }
int poke(int k) { array<int> z = [1]; return z[k == 27 ? 5 : 0] + k; }
int work(int n) { int acc = 0; array<string> kept = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; acc += poke(i); if (ch != "text 1") { kept.push(ch); } } return acc + kept.size(); }
work(20);
try { work(40); } catch (e) { }
work(3);
T;
)JAI";
			const std::string interp = holders_of_table(form::interpreter, script);
			check_eq(std::string("1 1 1 1 "), interp, "the interpreter leaves each string with the table alone");
			check_eq(interp, holders_of_table(form::vm, script), "the vm");
			check_eq(interp, holders_of_table(form::vm_reference, script), "the vm's reference mode");
			agrees(R"JAI(
array<string> T = ["alpha", "beta", "gamma", "delta"];
int poke(int k) { array<int> z = [1]; return z[k == 7 ? 5 : 0] + k; }
int work(int n) { int acc = 0; array<string> kept = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; acc += poke(i); if (ch != "beta") { kept.push(ch); } } return acc + kept.size(); }
function run() -> string { string text = to_string(work(6)); try { text = text + " " + to_string(work(40)); } catch (e) { text = text + " raised: " + to_string(e); } return text + " " + to_string(work(3)) + " " + T.join(","); }
run();
)JAI", "a raise between the declaration and the scope's end");
		});

		test("a_coroutine_suspended_in_the_loop_finds_its_string", [this]() {
			agrees(R"JAI(
array<string> T = ["a", "bb", "", "ccc"];
coroutine string walk() { int i = 0; while (true) { string ch = T[i & 3]; i = i + 1; if (ch != "") { yield ch; } } }
string consume(int n) { auto g = walk(); string out = ""; for (int k = 0; k < n; ++k) { string got = g.next(); out += got; if (k == 4) { T[1] = "ZZ"; } } return out; }
coroutine int ticker() { int t = 0; while (true) { if (t == 5) { T[2] = "mid"; } yield t; t = t + 1; } }
string host(int n) { auto g = ticker(); array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; int t = g.next(); parts.push(ch); string late = T[(i + 1) & 3]; parts.push(late); if (t == 100) { parts.push("?"); } } return parts.join(","); }
function run() -> string { return consume(9) + " / " + host(9); }
run();
)JAI", "a generator's loop and a loop that resumes one");
		});

		test("a_write_to_the_declared_string_leaves_the_table_its_own", [this]() {
			agrees(R"JAI(
array<string> T = ["a", "b", "c", "d"];
string grow(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; ch += "x"; parts.push(ch); string twice = T[(i + 1) & 3]; twice = twice + "y"; parts.push(twice); } return parts.join(""); }
void bang(string& s) { s += "!"; }
string through(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; bang(ch); parts.push(ch); } return parts.join(""); }
int size_of(string s) { return s.size(); }
string by_value(int n) { array<string> parts = []; int total = 0; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; total += size_of(ch); parts.push(ch); } return parts.join("") + to_string(total); }
function run() -> string { return grow(6) + " / " + through(6) + " / " + by_value(6) + " / " + T.join(","); }
run();
)JAI", "an append, a concatenation and a callee's write through a reference");
		});

		test("every_other_declaration_stays_on_the_general_form", [this]() {
			agrees(R"JAI(
array<string> T = ["a", "b", "c", "d"];
map<int, string> M = {};
string as_var(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { var ch = T[i & 3]; parts.push(ch); } return parts.join(""); }
string captured(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = T[i & 3]; auto twice = [&]() { return ch + ch; }; parts.push(twice()); } return parts.join(""); }
string of_map(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = M[i & 3]; parts.push(ch); } return parts.join(""); }
string two_scopes(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { if (i & 1) { string odd = T[i & 3]; parts.push(odd); } else { string even = T[(i + 2) & 3]; parts.push(even); } } return parts.join(""); }
string of_text(string text, int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { string ch = text[i & 3]; parts.push(ch); } return parts.join(""); }
function run() -> string { for (int k = 0; k < 4; ++k) { M[k] = "m" + to_string(k); } return as_var(6) + " / " + captured(6) + " / " + of_map(6) + " / " + two_scopes(6) + " / " + of_text("pqrs", 6); }
run();
)JAI", "declarations the block does not take");
		});

		test("a_var_or_auto_declared_from_a_string_element_runs_in_the_block", [this]() {
			agrees(R"JAI(
array<string> T = ["ab", "", "cd", "ef"];
string as_var(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { var ch = T[i & 3]; parts.push(ch); } return parts.join("|"); }
string as_auto(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { auto ch = T[i & 3]; parts.push(ch); } return parts.join("|"); }
int var_cmp(array<string>& names, int n) { int acc = 0; for (int i = 0; i < n; ++i) { var s = names[i & 3]; if (s == "cd") { acc = acc + i; } } return acc; }
string all_text(int n) { array<var> m = ["a", "", "bc", "d"]; array<string> parts = []; for (int i = 0; i < n; ++i) { var v = m[i & 3]; parts.push(v); } return parts.join(","); }
function run() -> string { return as_var(9) + " / " + as_auto(9) + " / " + to_string(var_cmp(T, 9)) + " / " + all_text(6); }
run();
)JAI", "a var and an auto from a string element");
			agrees(R"JAI(
array<string> T = ["ab", "", "cd", "ef"];
int var_size(array<string>& names, int n) { int acc = 0; for (int i = 0; i < n; ++i) { var s = names[i & 3]; acc = acc + s.size() + i; } return acc; }
string mixed(int n) { array<var> m = ["a", 5, "bc", 2.5]; array<string> parts = []; for (int i = 0; i < n; ++i) { var v = m[i & 3]; parts.push(to_string(v)); } return parts.join(","); }
string written(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { var ch = T[i & 3]; ch += "x"; parts.push(ch); auto other = T[(i + 1) & 3]; other = other + "y"; parts.push(other); } return parts.join("") + " " + T.join(","); }
string retyped(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { var ch = T[i & 3]; if (i == 2) { ch = 7; } parts.push(to_string(ch)); } return parts.join(","); }
function run() -> string { return to_string(var_size(T, 9)) + " / " + mixed(6) + " / " + written(5) + " / " + retyped(5); }
run();
)JAI", "a var from a string element beside other kinds, written and retyped");
			for (const char* change : { "T[2] = \"CC\";", "T.clear();", "T = [\"w\", \"x\", \"y\", \"z\"];" }) {
				agrees(std::string(R"JAI(
array<string> T = ["a", "b", "c", "d"];
int poke(int k) { if (k == 5) { )JAI") + change + R"JAI( } return k; }
string work(int n) { array<string> parts = []; for (int i = 0; i < n; ++i) { var ch = T[i & 3]; int k = poke(i); auto late = T[(i + 1) & 3]; parts.push(ch); parts.push(late); } return parts.join(""); }
function run() -> string { string text = ""; try { text = work(12); } catch (e) { text = "raised: " + to_string(e); } return text + " " + to_string(T.size()); }
run();
)JAI", std::string("a callee changes the table under a var and an auto: ") + change);
			}
		});

		test("a_workers_lane_declares_its_own_copy", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				const outcome vm = agrees(R"JAI(
array<string> NAMES = ["ab", "", "cd", "e", "fgh", "i", "", "jk"];
function lane(int x) -> int {
	array<string> mine = ["ab", "qq", "", "i"];
	int total = 0;
	for (int i = 0; i < 24; ++i) { string ch = NAMES[(x + i) & 7]; if (ch != "") { total += 3; } string own = mine[(x + i) & 3]; if (own == ch) { total += 100; } if (own < ch) { total += 7; } }
	return total;
}
array<int> xs = [];
for (int i = 0; i < 32; ++i) { xs.push(i); }
int serial = 0;
for (int x : xs) { serial += lane(x); }
var out = parallel_transform(xs, lane);
int total = 0;
for (auto v : out) { total += v; }
to_string(total == serial) + " " + to_string(total);
)JAI", "a lane reads the program's table and its own (" + std::to_string(workers) + " workers)", workers);
				check(vm.text.rfind("true ", 0) == 0, "the lanes' total is the serial loop's: " + vm.text);
			}
		});
	}
};

}
using string_element_declaration_tests = jai::foundry::tests::string_element_declaration_tests;
FOUNDRY_REGISTER(string_element_declaration_tests)
