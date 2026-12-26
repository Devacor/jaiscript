// A host function every registration of which returns one scalar kind proves that kind where its result is read (the typed rows guard
// it at run time), and a graft's argument it proves keeps a record of the name: whatever rebinds the name (a later unit, an import run from
// inside a call, the same unit's own declaration, the host registering it again, before or during a run) leaves every result, error text
// and locked type what the unproven program gives. Each case holds the interpreter, the vm and its reference mode to one text, proofs on
// and off, and under miss periods where the build injects them.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class host_result_proof_tests : public suite {
public:
	host_result_proof_tests() : suite("Host Result Proofs") {}

	enum class mode { interp, vm, reference };
	struct outcome { std::string text; };
	struct step { std::string script; std::function<void(engine&)> host; };

	static void register_hosts(engine& e) {
		e.add_function("hlen", [](std::string s) -> int64_t { return static_cast<int64_t>(s.size()); });
		e.add_function("hname", [](int64_t k) -> std::string { return "n" + std::to_string(k); });
		e.add_function("hmix", [](std::string s) -> int64_t { return static_cast<int64_t>(s.size()); });
		e.add_function("hmix", [](int64_t k) -> std::string { return std::to_string(k); });
		engine* eng = &e;
		e.add_function("rebind_hlen", [eng]() -> int64_t {
			eng->add_function("hlen", [](std::string s) -> std::string { return "w" + s; });
			return 0;
		});
	}

	static outcome run_on(mode m, const std::vector<step>& steps, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		register_hosts(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		outcome result;
		for (const step& s : steps) {
			if (s.host) { s.host(*e); continue; }
			try { result.text += e->execute(s.script).to_string(); }
			catch (const std::exception& ex) { result.text += std::string("throw:") + ex.what(); }
			result.text += ";";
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
			const outcome interp = run_on(mode::interp, steps, proofs);
			const outcome vm = run_on(mode::vm, steps, proofs);
			const outcome reference = run_on(mode::reference, steps, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, interp.text, tag + ": the interpreter");
			check_eq(interp.text, vm.text, tag + ": the vm");
			check_eq(interp.text, reference.text, tag + ": the reference mode");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp.text, run_on(mode::vm, steps, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}
	void three(const std::string& script, const std::string& expected, const std::string& what) { three(std::vector<step>{ { script, {} } }, expected, what); }

	static constexpr const char* k_users = R"JAI(
int twice(int x) { return x * 2; }
int use(string s) { auto n = hlen(s); int r = n * 2 + 1; return r; }
)JAI";

	void forge_tests() override {
		test("a_host_result_takes_the_typed_rows_and_proves_a_receiver", [this]() {
			three(R"JAI(
int f(string s) { auto n = hlen(s); int r = n * 2 + 1; return r; }
int g(int k) { auto t = "<" + hname(k); int r = t.find("3") - 1; return r; }
int h(string s) { auto t = string::repeat(s, 3); int r = t.find("b") + 1; return r; }
f("abcd") * 10000 + g(3) * 100 + h("ab");
)JAI", "90102;", "hlen, a joined hname, string::repeat");
		});

		test("a_host_result_as_a_graft_argument_keeps_a_record_of_the_name", [this]() {
			const std::string unrelated = unit_file("jai_host_result_unrelated.jai", "int host_result_unrelated = 1;\n");
			three(std::string("string zp = \"") + unrelated + "\";\nimport(zp);\n" + k_users + R"JAI(
int once() { return twice(hlen("ab")); }
int run() { int acc = 0; for (int i = 0; i < 4; ++i) { acc += once(); } return acc; }
run();
)JAI", "16;", "a host call as a proven argument under an import");
		});

		test("an_import_run_inside_a_call_rebinds_the_name_mid_run", [this]() {
			const std::string other = unit_file("jai_host_result_other_kind.jai", "string hlen(string s) { return \"q\" + s; }\n");
			const std::string same = unit_file("jai_host_result_same_kind.jai", "int hlen(string s) { return 100; }\n");
			const char* body = R"JAI(
function swap() { import(zb); }
string run() {
	string out = "";
	int acc = 0;
	for (int i = 0; i < 4; ++i) {
		if (i == 2) { swap(); }
		try { acc += twice(hlen("ab")); } catch (e) { out += "[" + e + "]"; }
		try { acc += use("ab"); } catch (e) { out += "{" + e + "}"; }
	}
	return to_string(acc) + out;
}
run();
)JAI";
			three(std::string("string zb = \"") + other + "\";\n" + k_users + body,
			      "18[Cannot pass string to parameter 'x' of 'twice' (declared int)]{Invalid operands for * operator}"
			      "[Cannot pass string to parameter 'x' of 'twice' (declared int)]{Invalid operands for * operator};",
			      "an import declaring a string hlen");
			three(std::string("string zb = \"") + same + "\";\n" + k_users + body, "820;", "an import declaring an int hlen");
		});

		test("a_later_unit_rebinds_the_name", [this]() {
			const std::string run = std::string(k_users) + R"JAI(
int run() { int acc = 0; for (int i = 0; i < 3; ++i) { acc += twice(hlen("ab")) + use("ab"); } return acc; }
run();
)JAI";
			const char* again = R"JAI(string r = ""; try { r = to_string(run()); } catch (e) { r = e; } r;)JAI";
			three({ { run, {} }, { "string hlen(string s) { return \"z\"; }", {} }, { again, {} } },
			      "27;null;Cannot pass string to parameter 'x' of 'twice' (declared int);", "a later unit's string hlen");
			three({ { run, {} }, { "int hlen(string s) { return 50; }", {} }, { again, {} } }, "27;null;603;", "a later unit's int hlen");
		});

		test("the_units_own_declaration_takes_the_name", [this]() {
			three(R"JAI(
int use(string s) { auto n = hlen(s); int r = n * 2 + 1; return r; }
string a = to_string(use("ab"));
int hlen(string s) { return 100; }
a + " " + to_string(use("ab"));
)JAI", "5 201;", "the unit declares hlen after its use");
		});

		test("the_host_registering_the_name_again_takes_the_real_call", [this]() {
			const std::string run = std::string(k_users) + R"JAI(
string run() { string out = ""; for (int i = 0; i < 3; ++i) { try { out += to_string(twice(hlen("ab")) + use("ab")) + " "; } catch (e) { out += "{" + e + "} "; } } return out; }
run();
)JAI";
			const auto other_arity = [](engine& e) { e.add_function("hlen", [](std::string s, int64_t k) -> std::string { return s + std::to_string(k); }); };
			three({ { run, {} }, { {}, other_arity }, { "run();", {} }, { "auto t = hlen(\"ab\", 2); t + \"!\";", {} } },
			      "9 9 9 ;9 9 9 ;ab2!;", "another registration of another arity and result");
			three({ { run, {} }, { "rebind_hlen(); run();", {} } },
			      "9 9 9 ;{Cannot pass string to parameter 'x' of 'twice' (declared int)} {Cannot pass string to parameter 'x' of 'twice' (declared int)} "
			      "{Cannot pass string to parameter 'x' of 'twice' (declared int)} ;", "a registration made from inside the run");
		});

		test("disagreeing_registrations_prove_nothing", [this]() {
			three(R"JAI(
int f(string s) { auto n = hmix(s); int r = n * 2 + 1; return r; }
f("abc");
)JAI", "7;", "hmix registered with an int and a string result");
		});

		test("a_later_unit_declaring_into_the_hosts_namespace", [this]() {
			const std::string run = R"JAI(
int h(string s) { auto t = string::repeat(s, 3); int r = t.find("b") + 1; return r; }
h("ab");
)JAI";
			three({ { run, {} }, { "namespace string { int repeat(string s, int n) { return 7; } }", {} }, { "string r = \"\"; try { r = to_string(h(\"ab\")); } catch (e) { r = e; } r;", {} } },
			      "2;null;int has no member 'find';", "a script namespace string after the use");
		});
	}
};

}

using host_result_proof_tests = jai::foundry::tests::host_result_proof_tests;
FOUNDRY_REGISTER(host_result_proof_tests)
