#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <filesystem>
#include <fstream>
#include <string>

namespace jai::foundry::tests {

// A later run (the REPL's next line, a hot reload, another unit) that declares an enum's name as a class, or a class's as an enum
class enum_class_kind_change_tests : public suite {
public:
	enum_class_kind_change_tests() : suite("Enum Class Kind Change") {}

	static std::shared_ptr<engine> fresh() {
		auto e = make_engine();
		stdlib::register_all(*e);
		e->jaibite_cache(false);
		return e;
	}
	static std::string outcome(engine& e, const std::string& src) {
		try { return e.execute(src).to_string(); }
		catch (const static_check_error& ex) { return std::string("load: ") + ex.what(); }
		catch (const std::exception& ex) { return std::string("raise: ") + ex.what(); }
	}
	static std::string file_outcome(engine& e, const std::string& path) {
		try { return e.execute_file(path).value().to_string(); }
		catch (const static_check_error& ex) { return std::string("load: ") + ex.what(); }
		catch (const std::exception& ex) { return std::string("raise: ") + ex.what(); }
	}
	void expect_load_error(const std::string& got, const std::string& text, const std::string& what) {
		check_true(got.starts_with("load: static check failed") && got.find(text) != std::string::npos, what + ": expected a load error with \"" + text + "\", got: " + got);
	}

	void forge_tests() override {
		test("an_enum_a_later_run_declares_as_a_class_is_a_load_error", [this]() {
			auto e = fresh();
			check_eq(std::string("1"), outcome(*e, "enum Dir { north, east } Dir d = Dir.east; cast<int>(d);"), "the enum");
			expect_load_error(outcome(*e, "class Dir { int v = 1; }"), "'Dir' was declared an enum; a reload cannot make it a class", "the class");
			expect_load_error(outcome(*e, "[[warn_mode]]; class Dir { int v = 1; }"), "'Dir' was declared an enum; a reload cannot make it a class", "a warn region");
			check_eq(std::string("1"), outcome(*e, "Dir d = Dir.east; cast<int>(d);"), "the enum is as it was");
		});

		test("a_class_a_later_run_declares_as_an_enum_is_a_load_error", [this]() {
			auto e = fresh();
			check_eq(std::string("1"), outcome(*e, "class Dir { int v = 1; } Dir d = Dir(); d.v;"), "the class");
			expect_load_error(outcome(*e, "enum Dir { north, east }"), "'Dir' was declared a class; a reload cannot make it an enum", "the enum");
			check_eq(std::string("1"), outcome(*e, "Dir d = Dir(); d.v;"), "the class is as it was");
		});

		test("a_hot_reload_that_changes_the_kind_is_refused", [this]() {
			namespace fs = std::filesystem;
			const fs::path dir = jai::foundry::test_temp_directory() / "jai_enum_class_kind_change";
			fs::create_directories(dir);
			const std::string path = (dir / "dir.jai").generic_string();
			auto e = fresh();
			std::ofstream(path, std::ios::binary | std::ios::trunc) << "enum Dir { north, east }\ncast<int>(Dir.east);\n";
			check_eq(std::string("1"), file_outcome(*e, path), "the first load");
			std::ofstream(path, std::ios::binary | std::ios::trunc) << "class Dir { int v = 1; }\nDir d = Dir();\nd.v;\n";
			expect_load_error(file_outcome(*e, path), "'Dir' was declared an enum; a reload cannot make it a class", "the reload");
			std::error_code ec;
			fs::remove_all(dir, ec);
		});

		test("a_redefinition_of_the_same_kind_and_another_scopes_name_load", [this]() {
			auto e = fresh();
			check_eq(std::string("1"), outcome(*e, "enum Dir { north, east }\ncast<int>(Dir.east);"), "an enum");
			check_eq(std::string("2"), outcome(*e, "enum Dir { north, south, east }\ncast<int>(Dir.east);"), "the enum again");
			check_eq(std::string("2"), outcome(*e, "namespace ns { class Dir { int v = 2; } }\nns::Dir d = ns::Dir();\nd.v;"), "a namespace's class of the name");
			auto f = fresh();
			check_eq(std::string("1"), outcome(*f, "class Dir { int v = 1; }\nDir d = Dir();\nd.v;"), "a class");
			check_eq(std::string("3"), outcome(*f, "class Dir { int v = 3; }\nDir d = Dir();\nd.v;"), "the class again");
		});
	}
};

}
using enum_class_kind_change_tests = jai::foundry::tests::enum_class_kind_change_tests;
FOUNDRY_REGISTER(enum_class_kind_change_tests)
