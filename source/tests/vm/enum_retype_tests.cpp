// An enum declared again as the other kind (an enum as enum_flags, or the reverse) is a retype: | & ^ and ~ on its values mean another thing
// there, so code compiled against the old kind compiles again, and a declaration while a running frame's code relies on the old kind is
// refused. Each case holds the VM (proofs on and off, the reference mode) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class enum_retype_tests : public suite {
public:
	enum_retype_tests() : suite("Enum Retype") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	static constexpr const char* k_unit = "D:/virtual/enum_retype/enum.jai";

	// steps: a "file:" step runs its source as the enum's unit (the same file each time), any other runs as a script; the script's
	// declare_again() runs `again` as that unit
	static std::string run_on(form a_form, const std::vector<std::string>& a_steps, const std::string& a_again, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		engine* raw = e.get();
		e->add_function("declare_again", [raw, a_again]() { raw->execute_file_source(k_unit, a_again); });
		std::string result;
		for (const std::string& step : a_steps) {
			try { result += (step.rfind("file:", 0) == 0 ? e->execute_file_source(k_unit, step.substr(5)) : e->execute(step)).to_string(); }
			catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
			result += "|";
		}
		return result;
	}

	void agrees(const std::vector<std::string>& a_steps, const std::string& a_again, const std::string& a_expected, const std::string& a_what) {
		const std::string interp = run_on(form::interpreter, a_steps, a_again);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, run_on(form::vm, a_steps, a_again), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_steps, a_again), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_steps, a_again), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_on(form::vm, a_steps, a_again, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	// a program over real files in a fresh folder (@DIR@ in its text): write_text writes one, run_file runs one as execute_file does and
	// run_text a text as another unit's execute, each giving its error text
	static std::string run_files(form a_form, const std::string& a_program, uint32_t a_miss_every = 0) {
		namespace fs = std::filesystem;
		const fs::path dir = fs::temp_directory_path() / "jai_enum_retype_files";
		std::error_code ec;
		fs::remove_all(dir, ec);
		fs::create_directories(dir, ec);
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		e->jaibite_cache(false);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		engine* raw = e.get();
		e->add_function("write_text", [](const std::string& a_path, const std::string& a_text) { std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text; });
		e->add_function("run_file", [raw](const std::string& a_path) -> std::string {
			try { raw->execute_file(a_path); return ""; } catch (const std::exception& ex) { return ex.what(); }
		});
		e->add_function("run_text", [raw](const std::string& a_text) -> std::string {
			try { raw->execute(a_text); return ""; } catch (const std::exception& ex) { return ex.what(); }
		});
		std::string text = a_program;
		for (size_t at = text.find("@DIR@"); at != std::string::npos; at = text.find("@DIR@", at)) { text.replace(at, 5, dir.generic_string() + "/"); }
		std::string result;
		try { result = e->execute(text).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		e.reset();
		fs::remove_all(dir, ec);
		return result;
	}

	void files_agree(const std::string& a_program, const std::string& a_expected, const std::string& a_what) {
		const std::string interp = run_files(form::interpreter, a_program);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, run_files(form::vm, a_program), a_what + ": the vm");
		check_eq(interp, run_files(form::vm_unproven, a_program), a_what + ": the vm without proofs");
		check_eq(interp, run_files(form::vm_reference, a_program), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_files(form::vm, a_program, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	static constexpr const char* k_plain = "enum Dir { n, e, s, w }\n0;";
	static constexpr const char* k_flags = "enum_flags Dir { n, e, s, w }\n0;";

	void forge_tests() override {
		test("a_function_that_relies_on_the_kind_compiles_again", [this]() {
			// mix ran under one kind; the enum is declared the other way between its calls, and its next call takes the new kind's | and ~
			const std::string mix = "function mix(int k) -> string { Dir d = Dir.e; string o = \"\"; for (int i = 0; i < k; ++i) { o += to_string(d | Dir.s) + \"/\" + to_string(~d) + \",\"; } return o; }\n0;";
			agrees({ std::string("file:") + k_plain, mix, "mix(2);", "declare_again();", "mix(2);" }, k_flags, k_plain_then_flags, "an enum declared enum_flags between calls");
			agrees({ std::string("file:") + k_flags, mix, "mix(2);", "declare_again();", "mix(2);" }, k_plain, k_flags_then_plain, "an enum_flags declared a plain enum between calls");
		});
		test("a_declaration_of_the_other_kind_under_a_frame_that_relies_on_it_is_refused", [this]() {
			// run's own code applies | to the enum's values, and its frame runs when the unit declares the enum again as enum_flags
			const std::string run = "function tick(int i) -> int { if (i == 2) { declare_again(); } return i; }\n"
			                        "function run(int k) -> string { Dir d = Dir.n; string o = \"\"; for (int i = 0; i < k; ++i) { int a = tick(i); o += to_string(d | Dir.s) + to_string(a) + \",\"; } return o; }\n"
			                        "function guarded(int k) -> string { try { return run(k); } catch (err) { return \"caught|\" + to_string(err); } }\n0;";
			agrees({ std::string("file:") + k_plain, run, "guarded(4);", "guarded(4);" }, k_flags, k_refused, "a retype under a relying frame");
		});
		test("the_enums_own_module_declaring_it_again_under_a_frame_checked_before_it_is_refused", [this]() {
			// the program is checked before its module declares yrE, so run's | on yrE's values is typed without the enum; the module declaring
			// yrE again as enum_flags (an import run again, execute_file of the same file) is refused as another unit's declaration is. The path
			// is computed: a module the checker reads tells it the enum
			const std::string module = "string dir = \"@DIR@\";\nimport_recheck_interval(0);\nwrite_text(dir + \"e.jai\", \"enum yrE { ea, eb, ec }\\n\");\n";
			const std::string again = "write_text(dir + \"e.jai\", \"enum_flags yrE { ea, eb, ec }\\n// v2\\n\");";
			const std::string by_import = "try { " + again + " import(dir + \"e.jai\"); o += \"[ok]\"; } catch (e) { o += \"[\" + e + \"]\"; }";
			const std::string by_file = again + " o += \"[\" + run_file(dir + \"e.jai\") + \"]\";";
			auto program = [&](const std::string& a_first, const std::string& a_before, const std::string& a_redeclare, const std::string& a_use) {
				return module + a_first + "\n" + a_before + "string run(int n) { string o = \"\"; for (int i = 0; i < n; ++i) { if (i == 1) { " + a_redeclare + " } " + a_use +
				       " o += \",\"; } return o; }\nrun(3);";
			};
			const std::string imported = "import(dir + \"e.jai\");";
			// the never-run import tells the checker a run may declare names, as kr's import does
			const std::string ran = "run_file(dir + \"e.jai\"); if (dir == \"\") { import(dir + \"e.jai\"); }";
			files_agree(program(imported, "yrE yrev = yrE.ec;\n", by_import, "o += `${yrev | yrE.ea}`;"), k_own_refused, "a global, an import run again (kg)");
			files_agree(program(imported, "", by_import, "yrE d = yrE.ec; o += `${d | yrE.ea}`;"), k_own_refused, "a local, an import run again (kl)");
			files_agree(program(imported, "", by_import, "yrE d = yrE.ec; o += to_string(d | yrE.ea);"), k_own_refused, "to_string of the operation (kt)");
			files_agree(program(ran, "", by_file, "yrE d = yrE.ec; o += to_string(d | yrE.ea);"), k_own_refused, "a file execute_file runs again (kf)");
			files_agree(program(imported, "", by_file, "yrE d = yrE.ec; o += to_string(d | yrE.ea);"), k_own_refused, "an imported module execute_file runs (kr)");
			files_agree(program(imported, "", by_file, "yrE a = yrE.ec; yrE b = yrE.ea; o += to_string(a | b) + to_string(~a) + to_string(b ^ a);"), k_spelled_refused,
			            "names declared yrE, ~ and ^");
			files_agree(module + imported + "\nstring run(int n, yrE a, yrE b) { string o = \"\"; for (int i = 0; i < n; ++i) { if (i == 1) { " + by_file +
			            " } o += to_string(a | b) + to_string(~a) + \",\"; } return o; }\nrun(3, yrE.ec, yrE.ea);", k_parameters_refused, "parameters declared yrE");
			files_agree("string dir = \"@DIR@\";\nimport_recheck_interval(0);\nenum yrE { ea, eb, ec }\nstring run(int n) { string o = \"\"; for (int i = 0; i < n; ++i) { if (i == 1) { "
			            "try { write_text(dir + \"p.jai\", \"enum_flags yrE { ea, eb, ec }\\n\"); import(dir + \"p.jai\"); o += \"[ok]\"; } catch (e) { o += \"[\" + e + \"]\"; } "
			            "} yrE d = yrE.ec; o += to_string(d | yrE.ea) + \",\"; } return o; }\nrun(3);", k_own_refused, "another unit's declaration (kp)");
			const std::string by_text = "o += \"[\" + run_text(\"enum_flags yrE { ea, eb, ec }\\n\") + \"]\";";
			files_agree(program(imported, "", by_text, "yrE d = yrE.ec; o += to_string(d | yrE.ea);"), k_own_refused, "a module's enum, another unit's execute (ke)");
			files_agree("string dir = \"@DIR@\";\nimport_recheck_interval(0);\nenum yrE { ea, eb, ec }\nstring run(int n) { string o = \"\"; for (int i = 0; i < n; ++i) { if (i == 1) { " + by_text +
			            " } yrE d = yrE.ec; o += to_string(d | yrE.ea) + \",\"; } return o; }\nrun(3);", k_own_refused, "the program's enum, another unit's execute (kq)");
		});
		test("a_files_hook_remaps_live_values_of_a_renumbered_enum_by_name", [this]() {
			// previous holds the enum's member table as the run before left it: the hook maps each live value's number to its old name and
			// that name to its new number, in globals, an array and a field reflect reaches
			const std::string shape = "class Unit { public: Dir heading; }\nDir facing;\narray<Dir> path;\narray<Unit> units;\n";
			const std::string hook = "void hot_reload_migrate(map<string, var> previous) {\n"
			                         "    map<int, string> was = {};\n"
			                         "    for (auto [name, value] : previous[\"Dir\"]) { was[cast<int>(value)] = name; }\n"
			                         "    auto remap = [&](var d) -> Dir { return Dir[was[cast<int>(d)]]; };\n"
			                         "    facing = remap(facing);\n"
			                         "    for (auto& d : path) { d = remap(d); }\n"
			                         "    for (auto& u : units) {\n"
			                         "        for (auto f : reflect::fields(u)) { if (f[\"type\"] == \"Dir\") { reflect::set(u, f[\"name\"], remap(reflect::get(u, f[\"name\"]))); } }\n"
			                         "    }\n"
			                         "}\n";
			auto quoted = [](const std::string& a_text) {
				std::string result = "\"";
				for (const char c : a_text) { if (c == '"' || c == '\\') { result += '\\'; } if (c == '\n') { result += "\\n"; } else { result += c; } }
				return result + "\"";
			};
			auto program = [&](const std::string& a_second) {
				return "string dir = \"@DIR@\";\nimport_recheck_interval(0);\nwrite_text(dir + \"m.jai\", " + quoted("enum Dir { north, east, south, west }\n" + shape) + ");\n"
				       "import(dir + \"m.jai\");\nfacing = Dir.south;\npath = [Dir.east, Dir.west];\nUnit u;\nu.heading = Dir.west;\nunits.push(u);\n"
				       "write_text(dir + \"m.jai\", " + quoted(a_second) + ");\nimport(dir + \"m.jai\");\n"
				       "to_string(facing) + \" \" + to_string(path) + \" \" + to_string(units[0].heading) + \" \" + to_string(cast<int>(facing));";
			};
			files_agree(program("enum Dir { north, south, east, west }\n" + shape + hook), "south [east, west] west 1", "a reorder the hook remaps");
			files_agree(program("enum Dir { north, south, east, west }\n// reordered\n" + shape), "east [south, west] west 2", "a reorder no hook remaps");   // another length: a rewrite in the same file-time tick still reloads
			files_agree(program("enum_flags Dir { north, east, south, west }\n" + shape + hook), "south [east, west] west 4", "a plain enum the hook remaps as enum_flags");
		});
		test("a_frame_that_only_compares_the_values_lets_the_declaration_apply", [this]() {
			// walk's code compares and moves the enum's values only: the declaration applies under it, and the loop goes on with the new values
			const std::string walk = "function tick(int i) -> int { if (i == 2) { declare_again(); } return i; }\n"
			                         "function walk(int k) -> string { Dir d = Dir.n; string o = \"\"; for (int i = 0; i < k; ++i) { if (d == Dir.n) { d = Dir.e; } else { d = Dir.n; } int a = tick(i); o += to_string(d) + to_string(a) + \",\"; } return o; }\n0;";
			agrees({ std::string("file:") + k_plain, walk, "walk(4);", "walk(4);" }, k_flags, k_applied, "a retype under a frame that only compares");
		});
	}

	static constexpr const char* k_parameters_refused = "2-3,[Cannot retype 'yrE' from enum to enum_flags while 'run' runs]2-3,2-3,";
	static constexpr const char* k_spelled_refused ="2-32,[Cannot retype 'yrE' from enum to enum_flags while 'run' runs]2-32,2-32,";
	static constexpr const char* k_own_refused = "2,[Cannot retype 'yrE' from enum to enum_flags while 'run' runs]2,2,";
	static constexpr const char* k_plain_then_flags = "0|0|3/-2,3/-2,|null|e|s/n|s|w,e|s/n|s|w,|";
	static constexpr const char* k_flags_then_plain = "0|0|e|s/n|s|w,e|s/n|s|w,|null|3/-2,3/-2,|";
	static constexpr const char* k_refused = "0|0|caught|Cannot retype 'Dir' from enum to enum_flags while 'run' runs|caught|Cannot retype 'Dir' from enum to enum_flags while 'run' runs|";
	static constexpr const char* k_applied = "0|0|e0,n1,n2,e3,|e0,n1,e2,n3,|";
};

}

using enum_retype_tests = jai::foundry::tests::enum_retype_tests;
FOUNDRY_REGISTER(enum_retype_tests)
