// A free function grafted into a method body reads its program-scope names in the program's scope (`::name`), as the call a method
// makes reads them (Dynamic Name Reach): a field, a static, a getter or a method of the caller's class named like one does not take
// it, and the graft runs in the method's block. Where the call reads through its callers (a method that ran a scoped include, a free
// function, a lambda) the graft is as it was. Every case holds both backends to one text, proofs on and off, and under injected misses.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class program_scope_graft_tests : public suite {
public:
	program_scope_graft_tests() : suite("Program Scope Grafts") {}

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

	// the script's value on the interpreter (vm false), the vm or the vm reference, under a budget so a loop that never ends fails
	static outcome run_three(bool vm, bool reference, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		if (reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		e->execution_budget(5.0);
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void three(const std::string& script, const std::string& expected, const std::string& what) {
		check_eq(expected, run_three(false, false, script).text, what + ": interpreter");
		check_eq(expected, run_three(true, false, script).text, what + ": vm");
		check_eq(expected, run_three(true, true, script).text, what + ": vm reference");
	}

	static std::string include_file() {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / "jai_program_scope_graft_inc_levels.jai";
		std::ofstream(p, std::ios::binary | std::ios::trunc) << "int LEVELS = 100;\n";
		return p.generic_string();
	}

	static constexpr const char* k_leaves = R"JAI(
int LEVELS = 4;
function level(int v) -> int { return v == 0 ? 0 : (v - 1) % LEVELS + 1; }
function mix(int h, int v) -> int { return ((h ^ v) * 31) & 255; }
function noise(int k, int t) -> int { int a = mix(k * 7 + 1, t); return mix(a, k) & 7; }
)JAI";

	void forge_tests() override {
		test("a_member_named_like_the_global_does_not_take_it", [this]() {
			// a field, an inherited field, a static, a getter and a method of the caller's class carry the names the grafted leaves read and
			// call: the leaves read the program's, and each method's loop is a block that runs
			both(std::string(k_leaves) + R"JAI(
class Plain {
public:
	array<int> into = [];
	Plain() { for (int i = 0; i < 64; ++i) { into.push(i); } }
	int stamp(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (level(into[i & 63]) >= 2) { s = s + 1; } } return s; }
	int dry(int n) { int s = 0; for (int i = 0; i < n; ++i) { int v = noise(43, i); if ((v & 3) == 0) { s = s + 1; } } return s; }
}
class Field : Plain { public: int LEVELS = 100; int mix(int h, int v) { return 0; } int stamp2(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(into[i & 63]) + noise(7, i); } return s; } }
class Stat : Plain { public: static int LEVELS = 100; int stamp2(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(into[i & 63]); } return s; } }
class Get : Plain { public: int _get_LEVELS() { return 100; } int stamp2(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(into[i & 63]); } return s; } }
class Deep : Field { public: int stamp3(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(into[i & 63]); } return s; } }
function run() -> string {
	Plain p = Plain(); Field f = Field(); Stat st = Stat(); Get g = Get(); Deep d = Deep();
	return to_string(p.stamp(200)) + " " + to_string(p.dry(200)) + " " + to_string(f.stamp(200)) + " " + to_string(f.stamp2(200)) + " " + to_string(st.stamp2(200)) + " " + to_string(g.stamp2(200)) + " " + to_string(d.stamp3(200)) + " " + to_string(d.dry(200));
}
run();
)JAI", "", "a member named like the global");
		});

		test("the_global_changed_while_the_block_runs", [this]() {
			// a callee assigns the global between iterations, a host function assigns it, and the block's reads follow
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_levels", [raw](script_int i) -> script_int { if (i == 50) { raw->execute("LEVELS = 2;"); } return 0; });
			};
			both(std::string(k_leaves) + R"JAI(
function bump(int i) -> int { if (i == 20) { LEVELS = 3; } if (i == 40) { LEVELS = 7; } array<int> keep = [i]; return keep[0] * 0; }
class Grid {
public:
	array<int> into = [];
	int LEVELS = 100;
	Grid() { for (int i = 0; i < 64; ++i) { into.push(i); } }
	string walk(int n) {
		string out = "";
		for (int i = 0; i < n; ++i) { int l = level(into[i & 63]); int z = bump(i) + host_levels(i); out += to_string(l + z) + ","; }
		return out;
	}
}
function run() -> string { Grid g = Grid(); return g.walk(64) + " " + to_string(LEVELS); }
run();
)JAI", "", "the global changed while the block runs", setup);
		});

		test("a_qualified_callee_follows_what_the_name_holds", [this]() {
			// `::f(...)` written by hand and made by a graft: the site's cached callee answers while the program's binding holds that function;
			// the name declared again, by a callee's callee and twice by the loop's own, is called as it then is
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("declare_step", [raw](script_int by) -> script_int {
					raw->execute("function step(int v) -> int { array<int> k = [v, " + std::to_string(by) + "]; return k[0] * k[1]; }");
					return 0;
				});
			};
			both(std::string(k_leaves) + R"JAI(
function step(int v) -> int { array<int> k = [v, 1]; return k[0] + k[1]; }
function swap(int i) -> int { if (i == 15) { return declare_step(2); } return 0; }
function outer(int v) -> int { return step(v) + level(v); }
class Caller {
public:
	int step = 1000;
	string by_hand(int n) { string out = ""; for (int i = 0; i < n; ++i) { int a = ::step(i); int z = swap(i); if (i == 30) { z = declare_step(3); } if (i == 45) { z = declare_step(5); } out += to_string(a + z) + ","; } return out; }
}
class Grafted {
public:
	string through(int n) { string out = ""; for (int i = 0; i < n; ++i) { int a = outer(i); out += to_string(a) + ","; } return out; }
}
function free_hand(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + ::step(i); } return s; }
function run() -> string {
	Caller c = Caller(); Grafted g = Grafted();
	string a = c.by_hand(60);
	return a + " | " + g.through(12) + " | " + to_string(free_hand(40));
}
run();
)JAI", "", "a qualified callee", setup);
		});

		test("where_the_call_reads_through_its_callers_the_graft_is_as_it_was", [this]() {
			// open_question_scoped_include_reach and open_question_namespace_reach: a method that ran a scoped include, a namespace function
			// and a lambda call the same leaf; each prints what its kept call prints
			both(std::string(k_leaves) + "string P = \"" + include_file() + "\";\n" + R"JAI(
class Inc {
public:
	int with_include(int n) { include(P); int s = 0; for (int i = 0; i < n; ++i) { s = s + level(i); } return s; }
	int without(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(i); } return s; }
}
namespace shop { int LEVELS = 9; function total(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(i); } return s; } }
function through_lambda(int n) -> int { int LEVELS = 50; auto l = [n]() { int s = 0; for (int i = 0; i < n; ++i) { s = s + level(i); } return s; }; return l(); }
function item(int v) -> int { return level(v) * 10 + v; }
class Par { public: int LEVELS = 100; int total() { array<int> in = [1, 2, 3, 4, 5, 6]; array<int> out = parallel_transform(in, item); int s = 0; for (int i = 0; i < out.size(); ++i) { s = s + out[i]; } return s; } }
function run() -> string {
	Inc a = Inc(); Par p = Par();
	return to_string(a.with_include(40)) + " " + to_string(a.without(40)) + " " + to_string(shop::total(40)) + " " + to_string(through_lambda(40)) + " " + to_string(p.total());
}
run();
)JAI", "", "where the call reads through its callers");
		});
		// `::g` and a bare `g` naming the same global are one binding, whichever spelling reads or writes
		test("a_global_spelled_both_ways_in_a_block_is_one_binding", [this]() {
			const std::pair<const char*, const char*> spellings[] = {
				{"::g < 2", "g = g + 1;"}, {"::g < 2", "g += 1;"}, {"::g < 2", "g++;"}, {"::g < 2 && g < 9", "g = g + 1;"},
				{"g < 2", "::g = ::g + 1;"}, {"::g < 2", "::g += 1;"}, {"::g < 2", "++::g;"},
			};
			for (const auto& [read, write] : spellings) {
				const std::string loop = std::string("int k = 0; while (") + read + " && k < 5) { " + write + " k += 1; }";
				const std::string open = std::string("while (") + read + ") { " + write + " }";
				const std::string shown = "\"g\" + to_string(g) + \" k\" + to_string(k)";
				const std::pair<std::string, std::string> places[] = {
					{"a function", "int g = 0;\nfunction f() -> string { " + loop + " return " + shown + "; }\nf();"},
					{"a method", "int g = 0;\nclass C { string m() { " + loop + " return " + shown + "; } }\nC c;\nc.m();"},
					{"a lambda", "int g = 0;\nauto l = []() { " + loop + " return " + shown + "; };\nl();"},
					{"the program's region", "int g = 0;\n" + loop + "\nfor (auto e : [1]) { }\n" + shown + ";"},
				};
				for (const auto& [where, script] : places) { three(script, "g2 k2", std::string(read) + " / " + write + " in " + where); }
				three("int g = 0;\nfunction f() -> int { " + open + " return g; }\nf();", "2", std::string(read) + " / " + write + ", no bound");
			}
		});

		test("a_bare_name_that_is_another_binding_than_the_global_keeps_its_own", [this]() {
			three("int g = 100;\nfunction f() -> string { int g = 0; int k = 0; while (::g < 102 && k < 5) { g = g + 1; k += 1; } return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\nf();",
			      "5 100 5", "a local shadowing the global");
			three("int g = 100;\nfunction f() -> string { int g = 0; int k = 0; while (g < 2 && k < 5) { ::g = ::g + 1; k += 1; } return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\nf();",
			      "0 105 5", "a local shadowing the global, the global written");
			three("int g = 100;\nfunction f() -> string { int g = 0; auto l = [&]() { int k = 0; while (::g < 102 && k < 5) { g = g + 1; k += 1; } return k; }; int k = l(); return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\nf();",
			      "5 100 5", "a captured enclosing local");
			three("int g = 100;\nclass D { int g = 0; string m() { int k = 0; while (::g < 102 && k < 5) { g = g + 1; k += 1; } return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); } }\nD d;\nd.m();",
			      "5 100 5", "a field named like the global");
			three("int g = 100;\nnamespace ns {\n\tint g = 0;\n\tfunction f() -> string { int k = 0; while (::g < 102 && k < 5) { g = g + 1; k += 1; } return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\n}\nns::f() + \" \" + to_string(ns::g);",
			      "5 100 5 5", "a namespace member named like the global");
			// a callee that only reads both spellings, called from a block (a raw entry reads the bare name alone, so such a callee takes none)
			three("int g = 100;\nnamespace ns {\n\tint g = 7;\n\tfunction peek(int k) -> int { int s = 0; for (int j = 0; j < 3; ++j) { s += ::g + g; } return s + k; }\n}\n"
			      "function plain(int k) -> int { int s = 0; for (int j = 0; j < 3; ++j) { s += ::g + g; } return s + k; }\n"
			      "function run() -> string { int s = 0; int t = 0; for (int i = 0; i < 50; ++i) { s += ns::peek(i); t += plain(i); } return to_string(s) + \" \" + to_string(t); }\nrun();",
			      "17275 31225", "a read-only callee of a block");
		});

		// a namespace's own `g` is another binding than `::g`, which the function's view tells the compile: the block holds the two in two cells
		// and runs the whole loop (the register's p8w probe)
		test("a_namespace_member_named_like_the_global_keeps_its_own_cell_in_the_block", [this]() {
			const std::string script = "int g = 100;\nnamespace ns {\n\tint g = 0;\n\tfunction f() -> string { int k = 0; while (::g < 102 && k < 1000) { g = g + 1; k += 1; } "
				"return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\n}\nns::f();";
			three(script, "1000 100 1000", "the namespace's g and the program's");
			run_three(true, false, script);
		});

		test("a_member_a_callees_import_declares_leaves_the_bare_name_the_programs_in_the_block", [this]() {
			// a callee's import declares `ns::g` while the block is parked at the call: the function's view of the namespace never takes a member
			// a later unit declares, so the bare `g` stays the program's global and the loop keeps its block (zoo row new09)
			namespace fs = std::filesystem;
			const fs::path dir = jai::foundry::test_temp_directory() / "jai_qualified_global_park";
			fs::create_directories(dir);
			std::ofstream(dir / "nsg.jai", std::ios::binary | std::ios::trunc) << "namespace ns { int g = 7; }\n";
			const std::string script = "int g = 0;\nfunction bring() { import \"" + (dir / "nsg.jai").generic_string() + "\"; }\nnamespace ns {\n"
				"\tfunction f() -> string { int k = 0; while (::g < 2 && k < 5) { g = g + 1; k += 1; bring(); } return to_string(g) + \" \" + to_string(::g) + \" \" + to_string(k); }\n}\n"
				"ns::f() + \" | \" + to_string(g) + \" \" + to_string(ns::g);";
			const outcome vm = run_three(true, false, script);
			check_eq(run_three(false, false, script).text, vm.text, "the vm reads the bare name as the interpreter does");
			check_eq(std::string("2 2 2 | 2 7"), vm.text, "the bare g stays the program's after the import");
			std::error_code ec;
			fs::remove_all(dir, ec);
		});
	}
};

}
using program_scope_graft_tests = jai::foundry::tests::program_scope_graft_tests;
FOUNDRY_REGISTER(program_scope_graft_tests)
