// A reference to a string element (`const string& s = names[i];`, `string&`, `auto&`, a range-for's `for (const string& s : names)`) is
// an alias cell of a block that borrows the element's string: compared, pushed, appended and passed on without a copy and without leaving
// the block. It reads the element as it is after anything that could replace it, a removed element raises as the general form raises,
// and the value spelling beside it keeps the text it copied. Every case holds both backends to one text, proofs on and off, and under
// injected misses where the build has them.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class string_alias_tests : public suite {
public:
	string_alias_tests() : suite("String Element Alias") {}

	struct outcome { std::string text; };
	using setup_fn = std::function<void(engine&)>;

	static outcome run_on(bool vm, const std::string& script, bool proofs, uint32_t miss_every = 0, const setup_fn& setup = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		if (setup) { setup(*e); }
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void both(const std::string& script, const std::string& expected, const std::string& what, const setup_fn& setup = {}) {
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(false, script, proofs, 0, setup);
			const outcome vm = run_on(true, script, proofs, 0, setup);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(interp.text, vm.text, tag + ": both backends");
			check_answer(expected, vm.text, tag + ": the value");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u, 7u }) { check_eq(interp.text, run_on(true, script, proofs, every, setup).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	static constexpr const char* k_names = R"JAI(
array<string> NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
)JAI";

	enum class arm { interpreter, vm, vm_no_proofs, vm_reference };

	static outcome run_arm(arm a_which, const std::string& a_script, uint32_t a_miss_every, const setup_fn& a_setup) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == arm::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == arm::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == arm::vm_no_proofs) { e->type_proofs(false); }
		stdlib::register_all(*e);
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		if (a_setup) { a_setup(*e); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	static std::string replaced(std::string a_text, const std::string& a_from, const std::string& a_to) {
		for (size_t at = a_text.find(a_from); at != std::string::npos; at = a_text.find(a_from, at + a_to.size())) { a_text.replace(at, a_from.size(), a_to); }
		return a_text;
	}

	// the interpreter's result, which holds `a_expected`, on the vm with and without proofs, on vm-reference and under injected misses
	outcome everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what, const setup_fn& a_setup = {}) {
		const std::string reference = run_arm(arm::interpreter, a_script, 0, a_setup).text;
		check(reference.find(a_expected) != std::string::npos, a_what + " (interpreter): " + reference + " holds " + a_expected);
		const outcome vm = run_arm(arm::vm, a_script, 0, a_setup);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run_arm(arm::vm_no_proofs, a_script, 0, a_setup).text, a_what + " (vm, no proofs)");
		check_eq(reference, run_arm(arm::vm_reference, a_script, 0, a_setup).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run_arm(arm::vm, a_script, every, a_setup).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
		return vm;
	}

	struct change { const char* what; const char* code; const char* expected; };
	static constexpr const char* k_moved = "";
	static constexpr const char* k_removed = "Reference to a removed array element";

	void forge_tests() override {
		test("each_spelling_compares_in_the_block", [this]() {
			// one function per spelling, each its own run so the counters are its own: the reference is compared with a literal and never leaves the block
			const struct { const char* name; const char* decl; } spellings[] = {
				{ "by_auto", "auto& ch = NAMES[i & 7];" }, { "by_string", "string& ch = NAMES[i & 7];" }, { "by_const", "const string& ch = NAMES[i & 7];" },
			};
			for (const auto& sp : spellings) {
				const std::string script = std::string(k_names) + "function " + sp.name + "(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { " + sp.decl +
					" if (ch != \"\") { s = s + 1; } if (ch == \"bb\") { s = s + 10; } } return s; }\n" + sp.name + "(200);\n";
				both(script, "400", sp.name);
			}
		});

		test("a_field_table_in_a_method_and_a_local_table", [this]() {
			both(R"JAI(
class Canvas {
public:
	array<string> glyph = [];
	int w = 16;
	Canvas() { for (int i = 0; i < 64; ++i) { glyph.push((i % 5) == 0 ? "" : ((i % 3) == 0 ? "#" : "é")); } }
	int inked(int row) { int s = 0; for (int x = 0; x < w; ++x) { int cell = row * w + x; const string& ch = glyph[cell]; if (ch != "") { s = s + 1; } if (ch == "é") { s = s + 100; } } return s; }
}
function local_table(int n) -> int {
	array<string> names = ["x", "", "yy", ""];
	int s = 0;
	for (int i = 0; i < n; ++i) { const string& ch = names[i & 3]; if (ch == "") { s = s + 1; } }
	return s;
}
function run() -> string { Canvas c = Canvas(); int s = 0; for (int r = 0; r < 4; ++r) { s = s + c.inked(r); } return to_string(s) + " " + to_string(local_table(40)); }
run();
)JAI", "", "a field table and a local table");
		});

		test("pushed_and_appended_from_the_block", [this]() {
			// the compositor's shape: the reference compared and pushed into a local array, pushed into an array of any, and appended as a
			// piece of a text
			const struct { const char* name; const char* body; } shapes[] = {
				{ "parts_of", R"JAI(function parts_of(int n) -> string {
	array<string> parts = [];
	for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; if (ch != "") { parts.push(ch); } else { parts.push(" "); } }
	return parts.join("") + ":" + to_string(parts.size());
}
parts_of(200);)JAI" },
				{ "mixed", R"JAI(function mixed(int n) -> string {
	array<var> any = [];
	for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; any.push(ch); any.push(i); }
	return to_string(any.size()) + to_string(any[2]) + to_string(any[3]);
}
mixed(200);)JAI" },
				{ "joined", R"JAI(function joined(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; out += ch; out += "."; }
	return out;
}
joined(200);)JAI" },
			};
			for (const auto& shape : shapes) {
				both(std::string(k_names) + shape.body, "", shape.name);
			}
			// an untyped alias that is pushed keeps the general form's declaration: one text on both backends
			both(std::string(k_names) + R"JAI(
function untyped(int n) -> string {
	array<string> parts = [];
	for (int i = 0; i < n; ++i) { auto& ch = NAMES[i & 7]; if (ch != "") { parts.push(ch); } }
	return parts.join("-");
}
untyped(12);
)JAI", "", "an untyped alias pushed");
		});

		test("the_element_replaced_shows_through_and_the_copy_keeps_its_text", [this]() {
			// a callee and a host function replace the element while the reference is live: the reference reads the new text, the value
			// spelling beside it the text it copied; then the whole table is assigned: its elements are gone, and the reference to one raises
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_poke", [raw](script_int i) -> script_int { if (i == 9) { raw->execute("NAMES[1] = \"host\";"); } return 0; });
			};
			both(std::string(k_names) + R"JAI(
function poke(int i) -> int {
	if (i == 3) { NAMES[3] = "three"; }
	if (i == 12) { NAMES = ["A", "B", "C", "D", "E", "F", "G", "H"]; }
	array<int> keep = [i];
	return keep[0] * 0;
}
function by_reference(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int z = poke(i) + host_poke(i); if (ch != "") { out += ch; } out += to_string(z); out += ","; }
	return out;
}
function by_value(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) { string ch = NAMES[i & 7]; int z = poke(i) + host_poke(i); if (ch != "") { out += ch; } out += to_string(z); out += ","; }
	return out;
}
function run() -> string {
	string a = by_reference(12);
	NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
	try { a += by_reference(16); } catch (e) { a += e; }
	NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
	return a + " | " + by_value(16);
}
run();
)JAI", "", "the element replaced", setup);
		});

		test("a_removed_element_raises_as_the_general_form_raises", [this]() {
			// the table emptied, and shrunk past the element, by a callee while the reference is live: its next read raises the reference's
			// own text; the copy beside it keeps its text
			both(std::string(k_names) + R"JAI(
function shrink(int i, int at, bool all) -> int {
	if (i == at) { if (all) { NAMES = []; } else { while (NAMES.size() > 2) { NAMES.pop(); } } }
	array<int> keep = [i];
	return keep[0] * 0;
}
function walk(int n, int at, bool all, bool copy) -> string {
	string out = "";
	int i = 0;
	try {
		if (copy) { for (i = 0; i < n; ++i) { string ch = NAMES[i & 7]; int z = shrink(i, at, all); if (ch != "") { out += ch; } out += to_string(z); } }
		else { for (i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int z = shrink(i, at, all); if (ch != "") { out += ch; } out += to_string(z); } }
		out += " ok";
	} catch (err) { out += " raised at " + to_string(i) + ": " + to_string(err); }
	return out;
}
function run() -> string {
	string a = walk(12, 5, true, false);
	NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
	string b = walk(12, 6, false, false);
	NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
	string c = walk(12, 5, true, true);
	NAMES = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
	return a + " | " + b + " | " + c + " | " + walk(12, 6, false, true);
}
run();
)JAI", "", "a removed element");
		});

		test("passed_to_a_call_by_value_and_by_reference", [this]() {
			// the reference as an argument: a by-value parameter takes the text, a reference parameter binds the element and a store through
			// it lands in the table, which the reference reads afterwards
			both(std::string(k_names) + R"JAI(
function width(string s) -> int { array<int> keep = [s.size()]; return keep[0]; }
function mark(string& s, int i) -> int { if (i == 4) { s = "marked"; } array<int> keep = [i]; return keep[0] * 0; }
function read_only(const string& s) -> int { array<int> keep = [s == "bb" ? 5 : 1]; return keep[0]; }
function by_value(int n) -> int { int t = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int w = width(ch); t = t + w; } return t; }
function by_reference(int n) -> string { string out = ""; for (int i = 0; i < n; ++i) { string& ch = NAMES[i & 7]; int z = mark(ch, i); if (ch != "") { out += ch; } out += to_string(z); } return out; }
function by_const_reference(int n) -> int { int t = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int w = read_only(ch); t = t + w; } return t; }
to_string(by_value(24)) + " " + by_reference(12) + " " + to_string(by_const_reference(24)) + " " + NAMES[4];
)JAI", "", "passed to a call");
		});

		test("a_host_function_that_replaces_the_element_it_was_passed", [this]() {
			// a host function takes the reference's text and replaces the table's element before it reads its argument: the argument is
			// the text the call was made with, and the reference reads the element afterwards
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_width", [raw](std::string text, script_int i) -> script_int {
					if (i == 3) { raw->execute("NAMES[3] = \"replaced by the host\";"); }
					return static_cast<script_int>(text.size());
				});
			};
			both(std::string(k_names) + R"JAI(
function walk(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int w = host_width(ch, i); out += to_string(w); if (ch != "") { out += ch; } out += ","; }
	return out;
}
walk(12);
)JAI", "", "a host function that replaces the element", setup);
		});

		test("a_store_through_the_reference_writes_the_element", [this]() {
			// an assignment and an append through `string&` and `auto&` write the table's element; the reference reads what it wrote
			both(std::string(k_names) + R"JAI(
function assign(int n) -> string { string out = ""; for (int i = 0; i < n; ++i) { string& ch = NAMES[i & 7]; if (i == 3) { ch = "set"; } if (ch != "") { out += ch; } } return out; }
function append(int n) -> string { string out = ""; for (int i = 0; i < n; ++i) { auto& ch = NAMES[i & 7]; if (ch == "e") { ch += "!"; } out += ch; } return out; }
assign(12) + " " + append(12) + " " + NAMES[3] + NAMES[4];
)JAI", "", "a store through the reference");
		});

		test("a_range_for_over_strings", [this]() {
			// the loop variable by each reference spelling and by value: compared, pushed, appended; a store through `string&` writes the element
			both(std::string(k_names) + R"JAI(
function count_const() -> int { int s = 0; for (const string& name : NAMES) { if (name != "") { s = s + 1; } if (name == "gg") { s = s + 10; } } return s; }
function count_auto() -> int { int s = 0; for (auto& name : NAMES) { if (name != "") { s = s + 1; } } return s; }
function gather() -> string { array<string> kept = []; for (const string& name : NAMES) { if (name != "") { kept.push(name); } } return kept.join("+"); }
function text() -> string { string out = ""; for (const string& name : NAMES) { out += name; out += "/"; } return out; }
function stamp() -> string { for (string& name : NAMES) { if (name == "") { name = "_"; } } return NAMES.join(""); }
to_string(count_const()) + " " + to_string(count_auto()) + " " + gather() + " " + text() + " " + stamp();
)JAI", "", "a range-for over strings");
		});

		test("strings_in_a_table_of_any_and_a_table_that_is_not_strings", [this]() {
			// an `auto&` over an array<var> whose elements are strings, ints and arrays by turns; a `string&` over an element that is no string
			// raises the declaration's text
			both(R"JAI(
array<var> MIXED = ["a", 2, "", [1, 2], "ee", 3.5, "g", true];
function texts(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) { auto& v = MIXED[i & 7]; if (v == "a" || v == "ee") { out += "s"; } else { out += "."; } }
	return out;
}
function typed(int n) -> string {
	string out = "";
	int i = 0;
	try { for (i = 0; i < n; ++i) { string& s = MIXED[i * 4]; out += s; } out += " ok"; } catch (err) { out += " raised at " + to_string(i) + ": " + to_string(err); }
	return out;
}
texts(16) + " | " + typed(2) + " | " + typed(1);
)JAI", "", "a table of any");
		});

		test("a_statement_the_block_does_not_take_while_the_reference_is_live", [this]() {
			// a boundary statement (a map store) between the declaration and the reference's reads, replacing the element on one iteration:
			// the block parks with the reference bound and resumes reading the element as the statement left it
			both(std::string(k_names) + R"JAI(
map<string, int> SEEN = {};
function walk(int n) -> string {
	string out = "";
	for (int i = 0; i < n; ++i) {
		const string& ch = NAMES[i & 7];
		SEEN[to_string(i)] = i;
		if (i == 5) { NAMES[5] = "five"; }
		if (ch != "") { out += ch; }
		out += ",";
	}
	return out + to_string(SEEN.size());
}
walk(16);
)JAI", "", "a boundary statement");
		});

		test("a_worker_reads_and_pushes_through_the_reference", [this]() {
			// a parallel item function binds references to the program's table: its compares read the shared strings and its pushes take
			// copies of their own
			both(std::string(k_names) + R"JAI(
function item(int v) -> int {
	array<string> mine = [];
	int s = 0;
	for (int i = 0; i < 8; ++i) { const string& ch = NAMES[(i + v) & 7]; if (ch != "") { mine.push(ch); s = s + 1; } }
	return s * 100 + mine.size() + mine[0].size();
}
function run() -> string { array<int> in = [0, 1, 2, 3, 4, 5, 6, 7]; array<int> out = parallel_transform(in, item); string r = ""; for (int i = 0; i < out.size(); ++i) { r += to_string(out[i]) + ","; } return r; }
run();
)JAI", "", "a worker");
		});

		test("the_size_of_a_string_reference_and_a_loop_headed_by_a_string_size", [this]() {
			// s.size() on each spelling reads the cell's string, and an inner loop whose bound is a string local's size reads its own cell: blocks
			// that never miss
			both(std::string(k_names) + R"JAI(
string TEXT = "abcdefghijklmnopqrstuvwxyz";
function const_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; s = s + ch.size(); } return s; }
function ref_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { string& ch = NAMES[i & 7]; s = s + ch.size(); s = s + ch.size(); } return s; }
function auto_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { auto& ch = NAMES[i & 7]; s = s + ch.size(); s = s + ch.size(); s = s + ch.size(); } return s; }
function range_size() -> int { int s = 0; for (const string& ch : NAMES) { s = s + ch.size(); } return s; }
function size_head(int n) -> int { int s = 0; string t = TEXT; for (int r = 0; r < n; ++r) { for (int i = 0; i < t.size(); ++i) { s = s + i; } } return s; }
function width(const string& a) -> int { return a.size(); }
function call_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { string& ch = NAMES[i & 7]; s += width(ch); } return s; }
function decl_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; int w = ch.size(); s = s + w; } return s; }
function plus_size(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[i & 7]; s += ch.size(); } return s; }
to_string(const_size(40)) + " " + to_string(ref_size(40)) + " " + to_string(auto_size(40)) + " " + to_string(range_size()) + " " + to_string(size_head(5)) + " " +
	to_string(call_size(40)) + " " + to_string(decl_size(40)) + " " + to_string(plus_size(40));
)JAI", "55 110 165 11 1625 55 55 55", "a string's size");
		});

		test("a_declared_string_over_an_untyped_table_runs_on_the_general_form_after_one_miss", [this]() {
			// `string& x = U[i]` over a table of any: every binding is the declaration's (its referent is checked there), so the loop misses
			// at its first binding and the general form runs it for the rest of the call (without the refusal: 34 misses, the short-entry valve's)
			both(R"JAI(
var U = ["a", "bb", "", "dddd", "e", "", "gg", "h"];
function width(const string& s) -> int { return s.size(); }
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { string& x = U[i & 7]; s += width(x); if (x == "bb") { s += 100; } } return s; }
to_string(walk(400)) + " " + to_string(walk(400));
)JAI", "", "a declared string over an untyped table");
		});

		test("code_the_block_does_not_run_replaces_the_element_under_a_live_reference", [this]() {
			// every way code the block does not run can come between the binding and a read (a door call, a raw-entered callee's own call, a
			// host scalar entry that changes the table, a statement the block parks for, a miss by the injection lever and its re-entry), with
			// the change made once, at the fourth run: the reference reads what the general form reads, through a compare, an append and a push
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_change", [raw](script_int i) -> script_int { if (i == 3) { raw->execute("change_now();"); } return i; });
			};
			const std::string tables = R"JAI(
array<string> NAMES = ["a", "bb", "ccc", "dddd"];
array<string> OTHER = ["w", "x", "y", "z"];
array<string> PUSHED = [""];
int PUSHED_N = 0;
function change_now() { CHANGE; }
function change(int i) -> int { switch (i) { case 3: CHANGE; break; default: break; } return i; }
function through(int n) -> int { for (int k = 0; k < 2; ++k) { if (k == 1) { return change(n); } } return 0; }
class Changer { int calls = 0; function change(int i) { calls += 1; switch (i) { case 3: CHANGE; break; default: break; } } }
)JAI";
			struct way { const char* what; const char* call; };
			const way ways[] = {
				{"a door call", "int a = change(i);"}, {"a raw call's own call", "int a = through(i);"},
				{"a host function's call", "int a = host_change(i);"}, {"a statement the block parks for", "c.change(i); int a = i;"},
			};
			// an untyped alias that is pushed is passed on and keeps the general declaration: auto& pushes nothing
			struct spelling { const char* what; const char* head; const char* tail; const char* push; };
			const spelling spellings[] = {
				{"const string&", "for (int i = 0; i < 8; ++i) { const string& ch = NAMES[1];", "}", " PUSHED.push(ch);"},
				{"string&", "for (int i = 0; i < 8; ++i) { string& ch = NAMES[1];", "}", " PUSHED.push(ch);"},
				{"auto&", "for (int i = 0; i < 8; ++i) { auto& ch = NAMES[1];", "}", " if (ch != \"\") { PUSHED_N += 1; }"},
				{"a range-for's const string&", "int i = 0; for (const string& ch : NAMES) {", "i += 1; }", " PUSHED.push(ch);"},
			};
			const change changes[] = {
				{"the element replaced", "NAMES[1] = \"replaced\"", ""}, {"another element replaced", "NAMES[2] = \"other\"", ""},
				{"an erase below it", "NAMES.erase(0)", k_moved}, {"an insert below it", "NAMES.insert(0, \"first\")", k_moved},
				{"its erase", "NAMES.erase(1)", k_removed}, {"the table replaced", "NAMES = OTHER", k_removed},
				{"the table cleared and filled", "NAMES.clear(); NAMES.push(\"p\"); NAMES.push(\"q\")", k_removed}, {"a push", "NAMES.push(\"pushed\")", ""},
			};
			for (const way& w : ways) {
				for (const spelling& s : spellings) {
					const std::string body = std::string(tables) + "function run() -> string { Changer c = Changer(); string out = \"\"; int t = 0; " + s.head + " " + w.call +
						" if (ch == \"bb\") { t += 1; } out += ch;" + s.push + " t += a; t += ch.size() * 100; " + s.tail + " return out + \"/\" + to_string(t); }\n"
						"string r = \"\"; try { r = run(); } catch (err) { r = \"raised: \" + to_string(err); } r + \"|\" + to_string(PUSHED.size()) + \"|\" + PUSHED[PUSHED.size() - 1] + \"|\" + to_string(PUSHED_N);\n";
					for (const change& ch : changes) {
						const std::string script = replaced(body, "CHANGE", ch.code);
						const std::string tag = std::string(w.what) + ", " + s.what + ", " + ch.what;
						everywhere(script, s.tail[0] == '}' ? ch.expected : "", tag, setup);   // a range-for's variable names another element each run
					}
				}
			}
		});

		test("a_string_element_retyped_under_a_live_reference_misses_before_it_is_read_as_text", [this]() {
			// an untyped table's string element becomes a number, a table or an instance under `auto&` (and a range-for's): the block's next
			// read of the reference misses onto the general form, which reads the element as it is now; the next iteration enters again
			const std::string body = R"JAI(
class Box { int n = 5; }
var NAMES = ["a", "bb", "ccc", "dddd"];
function change(int i) -> int { switch (i) { case 3: CHANGE; break; case 5: NAMES[1] = "back"; break; default: break; } return i; }
function run() -> string { int t = 0; for (int i = 0; i < 8; ++i) { auto& ch = NAMES[1]; int a = change(i); if (ch == "bb") { t += 1; } if (ch == "back") { t += 100; } t += a * 1000; } return to_string(t); }
function run_range() -> string { int t = 0; int i = 0; for (auto& ch : NAMES) { int a = change(i); if (ch == "ccc") { t += 10; } if (ch == "back") { t += 100; } i += 1; } return to_string(t); }
string r = ""; try { r = run() + " " + run_range(); } catch (err) { r = "raised: " + to_string(err); } r;
)JAI";
			const change changes[] = {
				{"a number", "NAMES[1] = 7", ""}, {"a table", "NAMES[1] = [1, 2]", ""}, {"an instance", "NAMES[1] = Box()", ""}, {"null", "NAMES[1] = null", ""},
			};
			for (const change& ch : changes) {
				everywhere(replaced(body, "CHANGE", ch.code), ch.expected, std::string("retyped to ") + ch.what);
			}
		});

		test("a_store_into_the_aliased_table_by_the_block_or_a_graft_keeps_the_loop_off_the_block", [this]() {
			// the loop itself, or a leaf the block would graft, stores into the table a string alias borrows from, named as the alias names it:
			// the reference reads the stored element
			const std::string body = R"JAI(
array<string> NAMES = ["a", "bb", "ccc", "dddd"];
function put(int i) -> int { if (i == 3) { NAMES[1] = "grafted"; } return 1; }
function own(int n) -> string { string out = ""; for (int i = 0; i < n; ++i) { const string& ch = NAMES[1]; if (i == 3) { NAMES[1] = "own"; } if (ch == "bb") { out += "="; } out += ch; } return out; }
function leaf(int n) -> string { string out = ""; int t = 0; for (int i = 0; i < n; ++i) { const string& ch = NAMES[1]; t += put(i); if (ch == "bb") { out += "="; } out += ch; } return out + to_string(t); }
own(8) + " " + leaf(8) + " " + NAMES[1];
)JAI";
			everywhere(body, "", "a store into the aliased table");
		});
	}
};

}
using string_alias_tests = jai::foundry::tests::string_alias_tests;
FOUNDRY_REGISTER(string_alias_tests)
