// An auto local over a function's result holds what the run returns: when an import, a later unit or a reload binds the function's
// name to one of another result type, a reference bound to the local (T&, const T&, a T& or const T& parameter, grafted or not) is
// admitted at its binding exactly as without proofs, on the interpreter, the vm and its reference mode, proofs on and off, under miss
// periods where the build injects them.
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

class auto_rebind_admission_tests : public suite {
public:
	auto_rebind_admission_tests() : suite("Auto Rebind Admission") {}

	enum class mode { interp, vm, reference };
	struct step { std::string path; std::string source; };   // an empty path executes the source as a plain unit

	static std::string run_on(mode m, const std::vector<step>& steps, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string result;
		for (const step& s : steps) {
			try { result += (s.path.empty() ? e->execute(s.source) : e->execute_file_source(s.path, s.source)).to_string(); }
			catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
			result += ";";
		}
		return result;
	}

	static std::string unit_file(const char* name, const char* source) {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / name;
		std::ofstream(p, std::ios::binary | std::ios::trunc) << source;
		return p.generic_string();
	}

	void three(const std::vector<step>& steps, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			const std::string interp = run_on(mode::interp, steps, proofs);
			check_eq(expected, interp, tag + ": the interpreter");
			check_eq(interp, run_on(mode::vm, steps, proofs), tag + ": the vm");
			check_eq(interp, run_on(mode::reference, steps, proofs), tag + ": the reference mode");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp, run_on(mode::vm, steps, proofs, every), tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	static std::string imported(const std::string& rebind, const char* body) {
		return std::string("string g() { return \"zz\"; }\nstring zp = \"") + rebind + "\";\nimport(zp);\n" + body;
	}

	void forge_tests() override {
		const std::string rebind = unit_file("jai_auto_rebind_int_g.jai", "int g() { return 1234; }\n");
		const char* admission = "throw:Cannot initialize 'r' (declared string&) with int;";
		const char* parameter = "throw:Cannot pass int to parameter 's' of 'p' (declared string&);";

		test("a_reference_bound_to_an_auto_over_a_rebound_function_is_admitted", [=, this]() {
			three({ { "", imported(rebind, "function run() { auto v3 = g(); string& r = v3; return r; }\nrun();\n") } }, admission, "string& r = v3");
			three({ { "", imported(rebind, "function run() { auto v3 = g(); string& r = v3; return \"bound\"; }\nrun();\n") } }, admission, "string& r = v3, never read");
			three({ { "", imported(rebind, "function run() { auto v3 = g(); const string& r = v3; return r; }\nrun();\n") } }, admission, "const string& r = v3");
			three({ { "", imported(rebind, "function run() { auto v3 = g(); auto v4 = v3; string& r = v4; return r; }\nrun();\n") } }, admission, "an auto over that auto");
		});

		test("a_reference_parameter_bound_to_an_auto_over_a_rebound_function_is_admitted", [=, this]() {
			three({ { "", imported(rebind, "string p(string& s) { return s; }\nfunction run() { auto v3 = g(); return p(v3); }\nrun();\n") } }, parameter, "p(string& s)");
			three({ { "", imported(rebind, "string p(const string& s) { return s; }\nfunction run() { auto v3 = g(); return p(v3); }\nrun();\n") } },
			      "throw:Cannot pass int to parameter 's' of 'p' (declared string&);", "p(const string& s)");
			three({ { "", imported(rebind, "string p(string& s) { return s; }\nfunction run() { string out = \"\"; for (int i = 0; i < 3; ++i) { auto v3 = g(); out += p(v3); } return out; }\nrun();\n") } },
			      parameter, "p(string& s) in a loop");
			three({ { "", imported(rebind, "int p(string& s) { return s.size(); }\nfunction run() { auto v3 = g(); return p(v3); }\nrun();\n") } }, parameter, "a grafted p(string& s)");
			three({ { "", imported(rebind, "void p(string& s) { print(s); }\nfunction run() { auto v3 = g(); p(v3); return 0; }\nrun();\n") } }, parameter, "a grafted void p(string& s)");
		});

		test("a_later_unit_or_a_reload_rebinds_the_function", [=, this]() {
			const char* use = "function run() { auto v3 = g(); string& r = v3; return r; }\nfunction run_p() { auto v3 = g(); return p(v3); }\nstring p(string& s) { return s; }\n";
			three({ { "", std::string("string g() { return \"zz\"; }\n") + use + "run();" }, { "", "int g() { return 1234; }" }, { "", "run();" }, { "", "run_p();" } },
			      std::string("zz;null;") + admission + parameter, "a later unit");
			// the program's closure check refuses a reload that declares g's result int under use's string& bindings; a var result loads
			three({ { "jai_auto_rebind_g.jai", "string g() { return \"zz\"; }" }, { "jai_auto_rebind_use.jai", std::string(use) + "run();" },
			        { "jai_auto_rebind_g.jai", "int g() { return 1234; }" }, { "", "run();" }, { "", "run_p();" } },
			      "null;zz;throw:static check failed:\n"
			      "jai_auto_rebind_use.jai:1:41: error: cannot initialize 'r' declared 'string&' with 'int': stringify it with to_string(x) or `${x}`\n"
			      "    function run() { auto v3 = g(); string& r = v3; return r; }\n"
			      "                                            ^\n"
			      "jai_auto_rebind_use.jai:2:46: error: argument 1 of 'p': cannot bind 'int' to 's' declared 'string&' (declared at 3:8)\n"
			      "    function run_p() { auto v3 = g(); return p(v3); }\n"
			      "                                                 ^\n"
			      ";zz;zz;", "a reload of g's unit the closure refuses");
			three({ { "jai_auto_rebind_g.jai", "string g() { return \"zz\"; }" }, { "jai_auto_rebind_use.jai", std::string(use) + "run();" },
			        { "jai_auto_rebind_g.jai", "var g() { return 1234; }" }, { "", "run();" }, { "", "run_p();" } },
			      std::string("null;zz;null;") + admission + parameter, "a reload of g's unit to a var result");
		});

		test("an_auto_over_a_literal_a_typed_local_or_a_construction_keeps_its_proof", [this]() {
			three({ { "", R"JAI(
class Box { int n = 3; }
int bump(int& x) { x += 1; return x; }
int size_of(Box& b) { return b.n; }
function run() {
	auto a = 4; int& ra = a;
	int k = 5; auto b = k * 2; int& rb = b;
	auto box = Box();
	int total = 0;
	for (int i = 0; i < 3; ++i) { total += bump(a) + bump(b) + size_of(box); }
	return total + ra + rb;
}
run();
)JAI" } }, "83;", "literal, typed local, construction");
		});
	}
};

}

using auto_rebind_admission_tests = jai::foundry::tests::auto_rebind_admission_tests;
FOUNDRY_REGISTER(auto_rebind_admission_tests)
