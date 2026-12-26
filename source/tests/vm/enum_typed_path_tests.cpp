// Enum values on the VM's typed paths: an enum's value read by name (E.v and E::v) costs a constant where the backend can hold one and an
// environment cell in a block, whichever spelling reads it. Each case holds the VM (proofs on and off, the reference mode, injected misses)
// to the interpreter's text, across declarations that run again; the counters say where the reads run.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/registrar.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace enum_typed_host {
	enum class HostTag : int { alpha = 1, beta = 2, gamma = 3 };
	enum class HostMask : uint32_t { none = 0, read = 1, write = 2, exec = 4 };
	struct ctx {};
}
static jai::enum_registrar<enum_typed_host::HostTag, enum_typed_host::ctx> enumTypedHostTagReg("HostTag", {
	{"alpha", enum_typed_host::HostTag::alpha}, {"beta", enum_typed_host::HostTag::beta}, {"gamma", enum_typed_host::HostTag::gamma}
});
static jai::enum_registrar<enum_typed_host::HostMask, enum_typed_host::ctx> enumTypedHostMaskReg("HostMask", jai::enum_flags, {
	{"read", enum_typed_host::HostMask::read}, {"write", enum_typed_host::HostMask::write}, {"exec", enum_typed_host::HostMask::exec}
});

class enum_typed_path_tests : public suite {
public:
	enum_typed_path_tests() : suite("Enum Typed Paths") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference, general_form };
	struct outcome { std::string text; cell_counters counters; };
	using setup_fn = std::function<void(engine&)>;
	static constexpr const char* k_unit = "D:/virtual/enum_typed_path/unit.jai";

	static outcome run_on(form a_form, const std::vector<std::string>& a_steps, uint32_t a_miss_every = 0, const setup_fn& a_setup = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_form == form::general_form) { detail::engine_access::register_vm(*e, false); }   // the folds it counts are the stack loop's
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		if (a_setup) { a_setup(*e); }
		outcome result;
		for (const std::string& step : a_steps) {   // "file:" runs the step as the unit at k_unit, again each time it appears
			try { result.text += (step.rfind("file:", 0) == 0 ? e->execute_file_source(k_unit, step.substr(5)) : e->execute(step)).to_string(); }
			catch (const std::exception& ex) { result.text += std::string("throw:") + ex.what(); }
			result.text += "|";
		}
		result.counters = detail::engine_access::cells_counters(*e);
		return result;
	}

	outcome agrees(const std::vector<std::string>& a_steps, const std::string& a_expected, const std::string& a_what, const setup_fn& a_setup = {}) {
		const outcome interp = run_on(form::interpreter, a_steps, 0, a_setup);
		check_eq(a_expected, interp.text, a_what + ": the interpreter");
		const outcome vm = run_on(form::vm, a_steps, 0, a_setup);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_steps, 0, a_setup).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_steps, 0, a_setup).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_steps, every, a_setup).text, a_what + ": a miss every " + std::to_string(every)); }
		}
		const outcome general = run_on(form::general_form, a_steps, 0, a_setup);
		check_eq(interp.text, general.text, a_what + ": the general form");
		return general;
	}
	static constexpr const char* k_local_expected = "10,n,Dir|10,n|10,n|105,w,w,Dir,{\"$type\":\"Holder\",\"$val\":{\"kept\":3}}|wnwn|2,e,Dir|2,s|10,s,s,Dir,{\"$type\":\"Holder\",\"$val\":{\"kept\":2}}|";
	static constexpr const char* k_reordered_expected = "0|51,s|57,n|";
	static constexpr const char* k_removed_expected = "0|caught|map has no member or key 'e'|48,n|";
	static constexpr const char* k_flags_kind_expected = "0|52,s|60,n|";
	static constexpr const char* k_beside_expected = "36,11355,-18,21|";
	static constexpr const char* k_field_expected = "3,n|3,0|5,s,w|4,n|";
	static constexpr const char* k_same_expected = "0|48,n|48,n|";

	void forge_tests() override {
		test("an_enum_value_read_by_name_folds_in_a_function_and_follows_its_declaration", [this]() {
			const std::string declarations = R"JAI(enum Dir { n, e, s, w }
function dot(int k) -> int { int d = Dir.e; if (k > 1) { d = Dir.s; } return d + k * 10; }
function scoped(int k) -> int { int d = Dir::e; if (k > 1) { d = Dir::s; } return d + k * 10; }
function named(int k) -> string { Dir d = Dir.w; if (k > 1) { d = Dir.n; } return to_string(d); }
class Pick { int at(int k) { return k > 1 ? Dir.s : Dir.e; } }
function sum() -> string {
	int t = 0;
	Pick p;
	for (int i = 0; i < 40; ++i) { t += dot(i % 3) + scoped(i % 3) + p.at(i % 3); }
	string r = to_string(t);
	try { r += "," + to_string(dot(2)); } catch (err) { r += ",caught:" + to_string(err); }
	try { r += "," + to_string(scoped(2)); } catch (err) { r += ",caught:" + to_string(err); }
	return r + "," + named(0) + "," + named(2);
}
sum();)JAI";
			const outcome vm = agrees({ declarations, "sum();", "enum Dir { w, s, e, n } sum();", "enum Dir { n, w } sum();" },
			                          "939,22,22,w,n|939,22,22,w,n|981,21,21,w,n|throw:map has no member or key 'e'|", "folds, a reorder and a removal");
			check(vm.counters.enum_read_folds >= 2, "dot's two E.v reads are constants (" + std::to_string(vm.counters.enum_read_folds) + " folds)");
		});

		test("a_folded_enum_value_read_by_name_reads_the_enum_beside_a_namespace_of_its_name", [this]() {
			const std::string declarations = R"JAI(enum Dir { n, e }
function dot() -> int { return Dir.e; }
function scoped() -> int { return Dir::e; }
function both() -> string { string r = ""; try { r += to_string(dot()); } catch (err) { r += "caught:" + to_string(err); } return r + "," + to_string(scoped()); }
both() + both();)JAI";
			const outcome beside = agrees({ declarations, "namespace Dir { const int e = 9; } both();", "both();" }, "1,11,1|1,9|1,9|", "a namespace of the enum's name");
			check(beside.counters.enum_read_folds >= 1, "dot's E.v read is a constant before the namespace (" + std::to_string(beside.counters.enum_read_folds) + " folds)");
		});

		test("a_folded_enum_value_read_by_name_follows_a_function_or_variable_that_takes_the_enums_name", [this]() {
			// a function declared over the enum's name, and the enum's unit run again as a variable of the name under a running frame: the
			// constants the reads became check the name again and give the member read back, which raises as the interpreter's does
			const std::string declarations = "enum Ai { idle, chase = 5 }\nstring f() { try { return to_string(Ai.chase) + \"/\" + to_string(Ai::chase); } catch (e) { return \"caught:\" + e; } }\nf() + \"|\" + f();";
			const outcome function = agrees({ declarations, "function Ai() -> int { return 1; } f();" }, "chase/chase|chase/chase|caught:function has no member 'chase'|", "a function over the name");
			check(function.counters.enum_read_folds >= 1, "f's E.v read is a constant before the function (" + std::to_string(function.counters.enum_read_folds) + " folds)");
			auto unit = [](const std::string& a_declared) {
				return a_declared + "\nint tick(int i) { if (i == 1) { declare_again(); } return i; }\n"
				       "string run(int n) { string o = to_string(Ai.chase) + \",\"; int a = tick(n); o += to_string(Ai.chase) + \",\"; return o; }\n"
				       "string guarded(int n) { try { return run(n); } catch (e) { return \"caught:\" + e; } }\n0;";
			};
			const std::string again = unit("var Ai = 3;");
			const setup_fn reload = [again](engine& e) { engine* raw = &e; e.add_function("declare_again", [raw, again]() { raw->execute_file_source(k_unit, again); }); };
			const outcome variable = agrees({ "file:" + unit("enum Ai { idle, chase = 5 }"), "guarded(1);" }, "0|caught:int has no member 'chase'|", "the unit run again as a variable of the name", reload);
			check(variable.counters.enum_read_folds >= 1, "run's E.v read is a constant before the run again (" + std::to_string(variable.counters.enum_read_folds) + " folds)");
		});

		test("an_enum_value_read_by_name_in_a_function_a_method_declares_reads_the_member_a_derived_receiver_gives_the_name", [this]() {
			// the function's bare Op reaches the receiver's members (as the method's own does): D's field takes the name, B's receiver
			// leaves it to the enum, in either order of calls, and E::v names the enum for both
			const std::string declarations = R"JAI(enum Op { a, b, c, d }
class Shadow { int d = 40; }
class B {
	int dot() { int inner() { return Op.d; } return inner(); }
	int deeper() { int inner() { int inner2() { return Op.d; } return inner2(); } return inner(); }
	int cmp(int x) { int inner(int y) { if (y == Op.d) { return 1; } return 0; } return inner(x); }
	int scoped() { int inner() { return Op::d; } return inner(); }
}
class D : B { Shadow Op; }
B b; D d;
string base_first() { return `${b.dot()},${d.dot()},${b.deeper()},${d.deeper()},${b.cmp(3)}${d.cmp(3)}${d.cmp(40)},${b.scoped()},${d.scoped()};`; }
string derived_first() { return `${d.dot()},${b.dot()},${d.deeper()},${b.deeper()},${d.cmp(40)}${d.cmp(3)}${b.cmp(3)},${d.scoped()},${b.scoped()};`; }
)JAI";
			agrees({ declarations + "base_first() + base_first() + base_first();" }, "3,40,3,40,101,3,3;3,40,3,40,101,3,3;3,40,3,40,101,3,3;|", "the base receiver first");
			agrees({ declarations + "derived_first() + derived_first() + derived_first();" }, "40,3,40,3,101,3,3;40,3,40,3,101,3,3;40,3,40,3,101,3,3;|", "the derived receiver first");
		});

		test("an_enum_value_read_by_scope_in_a_lambda_names_the_enum_past_a_capture_of_its_name", [this]() {
			// C++ looks the name before :: up among namespaces and types only: a captured object or map of the enum's name is passed over
			const std::string declarations = R"JAI(enum Op { a, b, c, d }
class Shadow { int d = 40; }
auto by_value() { Shadow Op; return [Op]() { return cast<int>(Op::d); }; }
int by_reference() { Shadow Op; auto l = [&Op]() { return cast<int>(Op::d) + Op.d; }; return l(); }
auto a_map() { map<string, int> Op = {"d": 40}; return [Op]() { return cast<int>(Op::d) + Op["d"]; }; }
string run() { return `${by_value()()},${by_reference()},${a_map()()};`; }
)JAI";
			agrees({ declarations + "run() + run();" }, "3,43,43;3,43,43;|", "a capture of the enum's name");
		});

		test("a_functions_own_enum_read_by_scope_in_a_lambda_needs_no_capture", [this]() {
			// a local enum is a type: E::v in a lambda the function makes reads it with no capture, past a parameter of its name too (register O78)
			const std::string declarations = R"JAI(class Shadow { int d = 40; }
int plain() { enum Op { x, d = 7 } auto l = []() { return cast<int>(Op::d); }; return l(); }
int shadowed() { enum Op { x, d = 7 } auto l = [](Shadow Op) { return cast<int>(Op::d) + Op.d; }; return l(Shadow()); }
int nested() { enum Op { x, d = 7 } int inner() { return cast<int>(Op::d); } return inner(); }
int by_copy() { enum Op { x, d = 7 } auto l = [=]() { Op v = Op::d; return cast<int>(v); }; return l(); }
string run() { return `${plain()},${shadowed()},${nested()},${by_copy()};`; }
)JAI";
			agrees({ declarations + "run() + run();" }, "7,47,7,7;7,47,7,7;|", "a function's own enum");
			// the dot reads the enum's value table, a local the lambda captures: the refusal names the spelling that needs none
			const std::string dotted = run_on(form::interpreter, { "int f() { enum Op { x, d = 7 } auto l = []() { return cast<int>(Op.d); }; return l(); }" }).text;
			check(dotted.find("lambda capture list does not capture enclosing local 'Op'; Op::d reads the enum as a type without a capture, or name it or use [=] or [&]") != std::string::npos, dotted);
		});

		test("an_enum_value_read_with_either_spelling_in_a_loop_runs_in_the_block", [this]() {
			const std::string script = R"JAI(enum Dir { n, e, s, w }
function take(int d) -> int { return d * 2; }
function walk_scoped(int k) -> int { int d = Dir::n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir::n) { d = Dir::e; } else if (d == Dir::e) { d = Dir::s; } else { d = Dir::n; hits += 1; } } return hits; }
function walk_dot(int k) -> int { int d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; hits += 1; } } return hits; }
function args_scoped(int k) -> int { int t = 0; for (int i = 0; i < k; ++i) { t += take(Dir::w); } return t; }
function mixed(int k) -> int { int t = 0; for (int i = 0; i < k; ++i) { if (i % 2 == 0) { t += Dir::s; } else { t += Dir.w; } } return t; }
function summed(int k) -> int { int t = 0; for (int i = 0; i < k; ++i) { t = t + Dir::s; t -= Dir.e; } return t; }
to_string(walk_scoped(30)) + "," + to_string(walk_dot(30)) + "," + to_string(args_scoped(30)) + "," + to_string(mixed(30)) + "," + to_string(summed(30));)JAI";
			const outcome vm = agrees({ script, "to_string(walk_scoped(9)) + \",\" + to_string(args_scoped(2));" }, "10,10,180,75,30|3,12|", "both spellings in loops");
			// a loop no frame program takes (a string parameter): the block itself enters with the members' cells, a store into the int local taking
			// the number
			const outcome held = run_on(form::vm, { R"JAI(enum Dir { n, e, s, w }
function scoped(int k, string tag) -> int { int d = Dir::n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir::n) { d = Dir::e; } else if (d == Dir::e) { d = Dir::s; } else { d = Dir::n; hits += 1; } } return hits; }
function dot(int k, string tag) -> int { int d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; hits += 1; } } return hits; }
int t = 0; for (int r = 0; r < 4; ++r) { t += scoped(30, "a") + dot(30, "b"); } t;)JAI" });
			check_eq(std::string("80|"), held.text, "the loops' result");
		});

		test("a_call_taking_and_returning_an_enum_runs_in_its_loops_block", [this]() {
			// nxt's parameter and result are Dir's: a block's call enters it from cells of Dir, and an argument cast from an int (no cell of the
			// enum) or a result read as an int keep the general call
			const std::string script = R"JAI(enum Dir { n, e, s, w }
Dir nxt(Dir d) { if (d == Dir.n) { return Dir.e; } if (d == Dir.e) { return Dir.s; } return Dir.n; }
int turns(int k) { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { d = nxt(d); if (d == Dir.n) { hits += 1; } } return hits; }
string named(int k) { Dir d = Dir.w; for (int i = 0; i < k; ++i) { d = nxt(d); } return to_string(d) + "," + reflect::type_of(d); }
int plain(int k) { int n = 0; for (int i = 0; i < k; ++i) { n = n + cast<int>(nxt(cast<Dir>(i % 4))); } return n; }
to_string(turns(30)) + "|" + named(7) + "|" + to_string(plain(9));)JAI";
			agrees({ script, "to_string(turns(4)) + \"|\" + named(2);" }, "10|n,Dir|7|1|e,Dir|", "calls over an enum's values");
		});

		test("a_raw_call_after_a_statement_the_block_leaves_checks_its_own_enum_row", [this]() {
			// tint's call over Hue sits in a statement the block leaves to the general form (a boundary) and is dropped with it: classify's call,
			// then the block's first, checks its Dir argument against its own row and stays raw
			const std::string script = R"JAI(enum Dir { n, e, s, w }
enum Hue { red, green }
class TD { int res = 0; }
array<TD> DEFS = [];
for (int i = 0; i < 6; i++) { TD t; t.res = i % 3; DEFS.push(t); }
int tint(Hue h, int k) {
	int r = 0;
	int m = k % 4;
	switch (m) { case 0: r = k * 5 + k / 3; break; case 1: r = k + 2 - (k & 1); break; case 2: r = k - 1; fallthrough; case 3: r = r + 7 + k % 3; break; default: r = -k; break; }
	if (h == Hue.red) { r = r + 2; }
	return r * 2 + 1;
}
int classify(Dir d, int k) {
	int r = 0;
	int m = k % 4;
	switch (m) { case 0: r = k * 2 + k / 3; break; case 1: r = k + 7 - (k & 1); break; case 2: r = k - 3; fallthrough; case 3: r = r + 11 + k % 5; break; default: r = -k; break; }
	if (d == Dir.e) { r = r + 1; }
	return r * 3 + 1;
}
int drive(int n) {
	Dir d = Dir.e; Hue h = Hue.green; int t = 0;
	for (int i = 0; i < n; ++i) { TD td = DEFS[tint(h, i) % 6]; int a = i * 3 + 1; int b = a * a + i; int c = b - a * 2; t += classify(d, i); t += c % 5 + td.res; }
	return t;
}
to_string(drive(40));)JAI";
			agrees({ script }, "3605|", "a raw call after a boundary");
		});

		test("a_local_declared_an_enum_runs_in_the_block", [this]() {
			const std::string script = R"JAI(enum Dir { n, e, s, w }
class Holder { public: Dir kept = Dir.n; }
function walk(int k) -> string { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir::e) { d = Dir.s; } else { d = Dir.n; hits += 1; } } return to_string(hits) + "," + to_string(d) + "," + reflect::type_of(d); }
function turn(Dir d) -> Dir { if (d == Dir.n) { return Dir.e; } if (d == Dir.e) { return Dir.s; } return Dir.n; }
function calls(int k) -> string { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { d = turn(d); if (d == Dir.n) { hits += 1; } } return to_string(hits) + "," + to_string(d); }
function chosen(int k) -> string { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { switch (d) { case Dir.n: d = Dir.e; break; case Dir::e: d = Dir.s; break; default: d = Dir.n; hits += 1; break; } } return to_string(hits) + "," + to_string(d); }
function after(int k) -> string { Dir d = Dir.w; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.w) { d = Dir.s; } else { d = Dir.w; } t += d + 1; } var v = d; Holder h; h.kept = d; return to_string(t) + "," + `${d}` + "," + to_string(v) + "," + reflect::type_of(v) + "," + to_json(h); }
function shown(int k) -> string { Dir d = Dir.n; string o = ""; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.w; } else { d = Dir.n; } o += to_string(d); } return o; }
walk(30) + "|" + calls(30) + "|" + chosen(30) + "|" + after(30) + "|" + shown(4);)JAI";
			const outcome vm = agrees({ script, "walk(7) + \"|\" + chosen(8) + \"|\" + after(3);" }, k_local_expected, "enum locals in loops");
			const std::string held_declarations = R"JAI(enum Dir { n, e, s, w }
function walk(int k) -> int { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir::e) { d = Dir.s; } else { d = Dir.n; hits += 1; } } return hits; }
function chosen(int k) -> int { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { switch (d) { case Dir.n: d = Dir.e; break; case Dir::e: d = Dir.s; break; default: d = Dir.n; hits += 1; break; } } return hits; }
function turn(Dir d) -> Dir { if (d == Dir.n) { return Dir.e; } if (d == Dir.e) { return Dir.s; } return Dir.n; }
function calls(int k) -> int { Dir d = Dir.n; int hits = 0; for (int i = 0; i < k; ++i) { d = turn(d); if (d == Dir.n) { hits += 1; } } return hits; }
)JAI";
			for (const char* function : { "walk", "chosen", "calls" }) {
				const outcome held = run_on(form::vm, { held_declarations + "int t = " + function + "(30); t += " + function + "(30); t += " + function + "(30); t += " + function + "(30); t;" });
				check_eq(std::string("40|"), held.text, std::string(function) + ": the held loop's result");
			}
		});

		test("an_enum_declared_again_by_a_callee_under_an_enum_locals_block", [this]() {
			// the loop moves through n, `second`, s, a block whose cell holds the local; the host call at i == 5 runs the unit again with all its
			// functions, their loop through members the new enum has
			auto unit = [](const std::string& declared, const std::string& change, const std::string& second) {
				return "file:" + declared + R"JAI(
function run(int k) -> string { Dir d = Dir.n; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.)JAI" + second + R"JAI(; } else if (d == Dir.)JAI" + second + R"JAI() { d = Dir.s; } else { d = Dir.n; t += 1; } if (i == 5) { )JAI" + change + R"JAI( } t = t + i; int v = d; t = t + v; } return to_string(t) + "," + to_string(d); }
function guarded(int k) -> string { try { return run(k); } catch (err) { return "caught|" + to_string(err); } }
0;
)JAI";
			};
			const std::string first = "enum Dir { n, e, s, w }";
			struct again { const char* what; const char* declared; const char* second; const char* expected; };
			const again shapes[] = {
				{"reordered", "enum Dir { w, s, e, n }", "e", k_reordered_expected},
				{"a member removed", "enum Dir { n, s, w }", "w", k_removed_expected},
				{"the same members", "enum Dir { n, e, s, w }", "e", k_same_expected},
				{"declared enum_flags", "enum_flags Dir { n, e, s, w }", "e", k_flags_kind_expected},
			};
			for (const again& a : shapes) {
				const std::string reloaded = unit(a.declared, "", a.second).substr(5);
				const setup_fn reload = [reloaded](engine& e) { engine* raw = &e; e.add_function("declare_again", [raw, reloaded]() { raw->execute_file_source(k_unit, reloaded); }); };
				agrees({ unit(first, "declare_again();", "e"), "guarded(9);", "guarded(9);" }, a.expected, std::string("a reload under the block, ") + a.what, reload);
			}
		});
		test("an_enum_local_keeps_its_cell_beside_other_compiler_values", [this]() {
			// the read E.v lands in the compiler value an inlined call's result, a sum or a bit operation takes elsewhere in the body: the
			// move or compare after the read reads its cell, so the local's cell holds the enum whatever else that compiler value holds
			const std::string declarations = R"JAI(enum Dir { n, e, s, w }
function tick(int i) -> int { return i; }
function graft(int k) -> int { Dir d = Dir.n; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; } int a = tick(i); t += a; } return t; }
function arith(int k) -> int { Dir d = Dir.n; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; } int v = d; t = (t * 3 + v) % 1000003; } return t; }
function bnot(int k) -> int { Dir d = Dir.n; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; } t += ~d; } return t; }
function bitor(int k) -> int { Dir d = Dir.n; int t = 0; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else if (d == Dir.e) { d = Dir.s; } else { d = Dir.n; } t += d | Dir.s; } return t; }
)JAI";
			agrees({ declarations + "`${graft(9)},${arith(9)},${bnot(9)},${bitor(9)}`;" }, k_beside_expected, "enum locals beside other compiler values");
			for (const char* function : { "graft", "arith", "bnot", "bitor" }) {
				const std::vector<std::string> steps = { declarations + "int t = " + function + "(30); t += " + function + "(30); t += " + function + "(30); t += " + function + "(30); t;" };
				check_eq(run_on(form::interpreter, steps).text, run_on(form::vm, steps).text, function);
			}
		});
		test("an_enum_field_and_element_run_in_the_block", [this]() {
			// a field declared an enum read, compared and written, an int field holding an enum's values, a field copied through a local, and an
			// array of an enum's elements read into a local: each loop runs in its block, enters it at every call and misses nowhere
			const std::string declarations = R"JAI(enum Dir { n, e, s, w }
class Mob { public: Dir st = Dir.n; int hp = 0; }
array<Dir> TB = [Dir.n, Dir.e, Dir.s, Dir.e];
function fields(int k) -> string { Mob m; int hits = 0; for (int i = 0; i < k; ++i) { if (m.st == Dir.n) { m.st = Dir.e; } else if (m.st == Dir.e) { m.st = Dir.s; } else { m.st = Dir.n; hits += 1; } } return `${hits},${m.st}`; }
function int_field(int k) -> string { Mob m; int t = 0; for (int i = 0; i < k; ++i) { if (m.hp == Dir.n) { m.hp = Dir.e; } else if (m.hp == Dir.e) { m.hp = Dir.s; } else { m.hp = Dir.n; t += 1; } } return `${t},${m.hp}`; }
function copy(int k) -> string { Mob a; Mob b; b.st = Dir.s; int t = 0; for (int i = 0; i < k; ++i) { a.st = b.st; Dir x = a.st; if (x == Dir.s) { t += 1; b.st = Dir.w; } else { b.st = Dir.s; } } return `${t},${a.st},${b.st}`; }
function elements(int k) -> string { int hits = 0; Dir last = Dir.n; for (int i = 0; i < k; ++i) { Dir d = TB[i & 3]; if (d == Dir.e) { hits += 1; } last = d; } return `${hits},${last}`; }
)JAI";
			const outcome vm = agrees({ declarations + "`${fields(9)}|${int_field(9)}|${copy(9)}|${elements(9)}`;" }, k_field_expected, "enum fields and elements");
			for (const char* function : { "fields", "int_field", "copy", "elements" }) {
				const std::vector<std::string> steps = { declarations + "string t = " + function + "(30); t += " + function + "(30); t += " + function + "(30); t += " + function + "(30); t;" };
				check_eq(run_on(form::interpreter, steps).text, run_on(form::vm, steps).text, function);
			}
		});

		test("method_enum_reads_fold_and_revert_when_class_or_base_or_derived_adds_shadow", [this]() {
			// 1. E.v folds inside a class method, and falls back when a reload adds a shadowing member to the class itself
			const outcome self_shadow = agrees({
				R"JAI(
					enum Dir { n = 0, e = 1, s = 2, w = 3 }
					class Shadow { int e = 91; int s = 92; }
					class Picker {
						int x = 0;
						int pick(int k) { return k > 0 ? Dir.e : Dir.s; }
					}
					Picker p;
					to_string(p.pick(1)) + "," + to_string(p.pick(0)) + "," + to_string(p.pick(1));
				)JAI",
				"class Picker { int x = 0; Shadow Dir; int pick(int k) { return k > 0 ? Dir.e : Dir.s; } } to_string(p.pick(1)) + \",\" + to_string(p.pick(0));"
			}, "1,2,1|91,92|", "method fold reverts on self reload adding member");
			check(self_shadow.counters.enum_read_folds >= 2, "Picker::pick's E.v reads fold before reload (" + std::to_string(self_shadow.counters.enum_read_folds) + " folds)");

			// 2. Base reload adding a member named like the enum reverts the derived method's fold
			const outcome base_shadow = agrees({
				R"JAI(
					enum Dir { n = 0, e = 1, s = 2, w = 3 }
					class Shadow { int e = 77; }
					class BaseP { int keep = 0; }
					class DerP : BaseP {
						int pick() { return Dir.e; }
					}
					DerP d;
					to_string(d.pick()) + "," + to_string(d.pick());
				)JAI",
				"class BaseP { int keep = 0; Shadow Dir; } to_string(d.pick());"
			}, "1,1|77|", "derived method fold reverts when base adds shadowing member");
			check(base_shadow.counters.enum_read_folds >= 1, "DerP::pick's E.v read folds before base reload (" + std::to_string(base_shadow.counters.enum_read_folds) + " folds)");

			// 3. Derived class reload adding a member named like the enum reverts an inherited base method's fold
			const outcome derived_shadow = agrees({
				R"JAI(
					enum Dir { n = 0, e = 1, s = 2, w = 3 }
					class Shadow { int e = 88; }
					class BaseM {
						int pick() { return Dir.e; }
					}
					class DerM : BaseM { int y = 0; }
					DerM dm; BaseM bm;
					to_string(dm.pick()) + "," + to_string(bm.pick());
				)JAI",
				"class DerM : BaseM { int y = 0; Shadow Dir; } to_string(dm.pick()) + \",\" + to_string(bm.pick());"
			}, "1,1|88,1|", "base method fold reverts when derived class adds shadowing member");
			check(derived_shadow.counters.enum_read_folds >= 1, "BaseM::pick's E.v read folds before derived reload (" + std::to_string(derived_shadow.counters.enum_read_folds) + " folds)");
		});

		test("enum_comparisons_stamp_typed_int_while_enum_flags_bitwise_keeps_its_stamp", [this]() {
			const setup_fn bind_host = [](engine& e) {
				jai::bind_registrar(e, enum_typed_host::ctx{});
			};
			const std::string script = R"JAI(
				[[warn_mode]]
				enum Dir { n = 0, e = 1, s = 2, w = 3 }
				enum Hue { red = 0, green = 1, blue = 2 }
				enum_flags Perm { read, write, exec }
				int cmp_flags(Perm a, Perm b) {
					int r = 0;
					if (a == b) { r += 1; }
					if (a != b) { r += 2; }
					if (a < b) { r += 4; }
					if (a <= b) { r += 8; }
					if (a > b) { r += 16; }
					if (a >= b) { r += 32; }
					return r;
				}
				int cmp_host(HostTag a, HostTag b) {
					int r = 0;
					if (a == b) { r += 1; }
					if (a < b) { r += 2; }
					if (a == HostTag::beta) { r += 4; }
					return r;
				}
				string check_all() {
					Perm p = Perm::read | Perm::write;
					Perm q = p & Perm::read;
					Perm x = p ^ Perm::exec;
					HostMask hm = HostMask::read | HostMask::exec;
					var vd = Dir::e;
					var vh = Hue::green;
					Dir d = Dir::e;
					Hue h = Hue::green;
					int c_var = (vd == Dir::e ? 1 : 0) + (vd == 1 ? 2 : 0) + (vd == vh ? 4 : 0);
					int c_int = (d == 1 ? 1 : 0) + (1 == d ? 2 : 0) + (d < 2 ? 4 : 0) + (d == h ? 8 : 0);
					return to_string(cmp_flags(Perm::read, Perm::write)) + "," + to_string(cmp_flags(p, p)) + "," +
					       reflect::type_of(p) + "," + reflect::type_of(q) + "," + reflect::type_of(x) + "," +
					       to_string(p) + "," + to_string(hm) + "," + reflect::type_of(hm) + "," +
					       to_string(cmp_host(HostTag::beta, HostTag::gamma)) + "," +
					       to_string(c_var) + "," + to_string(c_int);
				}
				check_all();
			)JAI";
			agrees({ script }, "14,41,Perm,Perm,Perm,read|write,read|exec,HostMask,6,7,15|",
			                          "enum_flags, host enums, var, int and cross-enum compares", bind_host);
		});
	}
};

}

using enum_typed_path_tests = jai::foundry::tests::enum_typed_path_tests;
FOUNDRY_REGISTER(enum_typed_path_tests)
