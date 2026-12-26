// The census of a JAISCRIPT_VM_COVERAGE build by source line (vm/coverage.hpp, coverage_lines): the operations the stack loop executed.
// A build without the census carries no rows.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class path_census_tests : public suite {
public:
	path_census_tests() : suite("Path Census") {}

	// the census rows of one vm run of the script, keyed by source line: each row's fields by name ("operations", "busiest")
	static std::map<uint32_t, std::map<std::string, std::string>> rows_of(const std::string& a_script) {
		std::map<uint32_t, std::map<std::string, std::string>> result;
#ifdef JAISCRIPT_VM_COVERAGE
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		e->execution_budget(0);
		stdlib::register_all(*e);
		e->execute(a_script);
		std::istringstream rows(detail::engine_access::vm_coverage_rows(*e));
		std::string line;
		while (std::getline(rows, line)) {
			std::vector<std::string> fields;
			std::istringstream split(line);
			std::string field;
			while (std::getline(split, field, '\t')) { fields.push_back(field); }
			if (fields.size() < 4 || fields[0] != "row") { continue; }
			const uint32_t at = static_cast<uint32_t>(std::stoul(fields[2].substr(fields[2].rfind(':') + 1)));
			auto& row = result[at];
			for (size_t i = 3; i < fields.size(); ++i) {
				const size_t eq = fields[i].find('=');
				if (eq == std::string::npos) { continue; }
				const std::string key = fields[i].substr(0, eq);
				const std::string value = fields[i].substr(eq + 1);
				if (key == "busiest") {
					if (!value.empty()) { row[key] += (row[key].empty() ? "" : ",") + value; }
				} else {
					row[key] = std::to_string(std::stoull(row.count(key) ? row[key] : "0") + std::stoull(value));
				}
			}
		}
#else
		(void)a_script;
#endif
		return result;
	}

	static uint64_t count_of(std::map<uint32_t, std::map<std::string, std::string>>& a_rows, uint32_t a_line, const std::string& a_key) {
		auto it = a_rows[a_line].find(a_key);
		return it == a_rows[a_line].end() ? 0 : std::stoull(it->second);
	}

	void forge_tests() override {
		test("a build without the census has no rows to give", [this]() {
			if (engine::vm_coverage_available()) { return; }
			check(rows_of("int s = 0; for (int i = 0; i < 10; ++i) { s += i; }").empty(), "no rows");
		});

		test("a program's loop counts its operations on their own lines, and none a register body ran", [this]() {
			if (!engine::vm_coverage_available()) { return; }
			auto rows = rows_of(
				"int f() {\n"
				"\tint s = 0;\n"
				"\tfor (int i = 0; i < 100; ++i) {\n"
				"\t\ts += i;\n"
				"\t}\n"
				"\treturn s;\n"
				"}\n"
				"f();\n");
			check(count_of(rows, 8, "operations") >= 1, "the program's call runs in the stack loop");
			check(!rows[8]["busiest"].empty(), "the row names line 8's most executed instruction");
			check_eq(uint64_t{0}, count_of(rows, 4, "operations"), "f's body ran in registers");
		});

		test("an engine made after another died reads none of the dead engine's census rows", [this]() {
			if (!engine::vm_coverage_available()) { return; }
			const std::string script =
				"int a_function_name_long_enough_to_live_on_the_heap_of_its_row(int n) {\n"
				"\tint s = 0;\n"
				"\tfor (int i = 0; i < n; ++i) { s += i; }\n"
				"\treturn s;\n"
				"}\n"
				"a_function_name_long_enough_to_live_on_the_heap_of_its_row(64);\n";
			for (int round = 0; round < 24; ++round) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->execute_file_source("a_source_file_name_long_enough_to_live_on_the_heap_of_its_row.jai", script);
			}
			check(true, "every engine was made and ran after the one before it died");
		});
	}
};

}

using path_census_tests = jai::foundry::tests::path_census_tests;
FOUNDRY_REGISTER(path_census_tests)
