// A grafted call whose function an import, a later unit or a reload binds again to one returning a class value or a handle: the
// fallback's result lands where the call's would (a declaration, a store, an argument, a discarded statement) and is taken, never
// copied, and dies when the call's result would, on the interpreter, the vm and its reference mode, proofs on and off, under miss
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

class graft_rebind_result_tests : public suite {
public:
	graft_rebind_result_tests() : suite("Graft Rebind Result") {}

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

	// D's copy constructor logs c and its destructor d: a taken result logs no c and one d
	static constexpr const char* k_value_g = "class D { int n = 1; D() {} D(const D& o) { n = o.n; LOG += \"c\"; } ~D() { LOG += \"d\"; } }\nD g() { return D(); }\n";
	static constexpr const char* k_handle_g = "class D { int n = 1; D() {} D(const D& o) { n = o.n; LOG += \"c\"; } ~D() { LOG += \"d\"; } }\nshared_ptr<D> g() { return make_shared<D>(); }\n";
	static constexpr const char* k_array_g = "class D { int n = 1; D() {} D(const D& o) { n = o.n; LOG += \"c\"; } ~D() { LOG += \"d\"; } }\narray<D> g() { array<D> a; a.push(D()); return a; }\n";
	static constexpr const char* k_uses = "void h(var x) { LOG += \"h\"; }\nvoid h2(var x, var y) { LOG += \"2\"; }\nclass H { var f = 0; }\nvar gv = 0;\n";

	static std::string imported(const std::string& rebind, const std::string& body) {
		return std::string("string LOG = \"\";\nint g() { return 5; }\n") + k_uses + "string zp = \"" + rebind + "\";\nimport(zp);\n" + body + "\nrun();\nLOG;\n";
	}

	void forge_tests() override {
		const std::string value_g = unit_file("jai_graft_rebind_value_g.jai", k_value_g);
		const std::string handle_g = unit_file("jai_graft_rebind_handle_g.jai", k_handle_g);
		const std::string array_g = unit_file("jai_graft_rebind_array_g.jai", k_array_g);

		test("a_rebound_class_value_result_is_taken_where_the_call_lands", [=, this]() {
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { auto v = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idide;", "auto v = g() in a loop");
			three({ { "", imported(value_g, "function run() { auto v = g(); LOG += \"i\"; }") } }, "id;", "auto v = g()");
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { var v = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idide;", "var v = g() in a loop");
			three({ { "", imported(value_g, "function run() { var v = 0; for (int i = 0; i < 2; ++i) { v = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idied;", "v = g() into a local");
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { gv = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idie;", "gv = g() into a global");
			three({ { "", imported(value_g, "function run() { gv = g(); LOG += \"i\"; }") } }, "i;", "gv = g()");
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { h(g()); LOG += \"i\"; } LOG += \"e\"; }") } }, "hdihdie;", "h(g()) in a loop");
			three({ { "", imported(value_g, "function run() { h(g()); LOG += \"i\"; }") } }, "hdi;", "h(g())");
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "didie;", "g(); in a loop");
			three({ { "", imported(value_g, "function run() { g(); LOG += \"i\"; }") } }, "di;", "g();");
			three({ { "", imported(value_g, "function run() { for (int i = 0; i < 2; ++i) { h2(g(), g()); LOG += \"i\"; } LOG += \"e\"; }") } }, "2ddi2ddie;", "h2(g(), g()) in a loop");
			three({ { "", imported(value_g, "function run() { H o; for (int i = 0; i < 2; ++i) { o.f = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idied;", "o.f = g() in a loop");
		});

		test("a_rebound_handle_result_is_taken_where_the_call_lands", [=, this]() {
			three({ { "", imported(handle_g, "function run() { for (int i = 0; i < 2; ++i) { auto v = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "idide;", "auto v = g() in a loop");
			three({ { "", imported(handle_g, "function run() { for (int i = 0; i < 2; ++i) { h(g()); LOG += \"i\"; } LOG += \"e\"; }") } }, "hdihdie;", "h(g()) in a loop");
			three({ { "", imported(handle_g, "function run() { for (int i = 0; i < 2; ++i) { g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "didie;", "g(); in a loop");
		});

		// g's own push copies its element (cd); the array it returns moves through the reference and into the argument
		test("a_rebound_container_result_is_taken_where_the_call_lands", [=, this]() {
			three({ { "", imported(array_g, "function run() { var v = 0; var& r = v; for (int i = 0; i < 2; ++i) { r = g(); LOG += \"i\"; } LOG += \"e\"; }") } }, "cdicddied;", "r = g() through a reference in a loop");
			three({ { "", imported(array_g, "function run() { for (int i = 0; i < 2; ++i) { h(g()); LOG += \"i\"; } LOG += \"e\"; }") } }, "cdhdicdhdie;", "h(g()) in a loop");
		});

		test("a_later_unit_or_a_reload_rebinds_the_function", [=, this]() {
			const std::string use = std::string("string LOG = \"\";\n") + k_uses +
				"function run() { for (int i = 0; i < 2; ++i) { auto v = g(); LOG += \"i\"; } h(g()); g(); LOG += \"e\"; return LOG; }\n";
			three({ { "", "int g() { return 5; }\n" + use + "run();" }, { "", k_value_g }, { "", "LOG = \"\"; run();" } }, "iihe;null;ididhdde;", "a later unit");
			three({ { "jai_graft_rebind_g.jai", "int g() { return 5; }" }, { "jai_graft_rebind_use.jai", use + "run();" },
			        { "jai_graft_rebind_g.jai", k_value_g }, { "", "LOG = \"\"; run();" } },
			      "null;iihe;null;ididhdde;", "a reload of g's unit");
		});
	}
};

}

using graft_rebind_result_tests = jai::foundry::tests::graft_rebind_result_tests;
FOUNDRY_REGISTER(graft_rebind_result_tests)
