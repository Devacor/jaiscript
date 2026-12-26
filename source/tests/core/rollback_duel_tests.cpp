#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/stdlib/rollback.hpp>

#include <filesystem>
#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class rollback_duel_tests : public suite {
public:
    rollback_duel_tests() : suite("RollbackDuel") {}

    void forge_tests() override {
        test("rollback_duel --smoke reaches KO with exact whole-state parity across 6-frame rollbacks", [this]() {
            const std::filesystem::path script =
                std::filesystem::path(JAISCRIPT_TESTS_SOURCE_ROOT) / "examples" / "rollback_duel" / "rollback_duel.jai";
            check_true(std::filesystem::exists(script), "missing example: " + script.string());

            auto eng = make_engine();
            stdlib::register_all(*eng);
            stdlib::register_rollback(*eng);
            eng->add_include_path(script.parent_path().string());

            // Minimal console stubs so rollback_duel.jai's run_duel() type-checks identically to the runner
            eng->add_function("key_down", [](const std::string&) -> bool { return false; });
            eng->add_function("read_key", []() -> std::string { return {}; });
            eng->add_function("term_cols", []() -> script_int { return 120; });
            eng->add_function("term_rows", []() -> script_int { return 40; });

            script_value args = script_value::make_array(nullptr, eng.get());
            args.as_array().emplace_back(std::string("--smoke"), eng.get());
            eng->add_global("args", std::move(args));

            auto captured = std::make_shared<std::ostringstream>();
            eng->set_output_stream(captured);

            eng->execute_file(script.string());

            const std::string out = captured->str();
            check_true(out.find("ROLLBACK_DUEL smoke:") != std::string::npos, "output: " + out);
            check_true(out.find("rollbacks=4") != std::string::npos, "output: " + out);
            check_true(out.find("hits=10") != std::string::npos, "output: " + out);
            check_true(out.find("blocks=10") != std::string::npos, "output: " + out);
            check_true(out.find("sparks=20") != std::string::npos, "output: " + out);
            check_true(out.find("hitstun=45") != std::string::npos, "output: " + out);
            check_true(out.find("ko=1") != std::string::npos, "output: " + out);
            check_true(out.find("STATE_HASH=219347234") != std::string::npos, "output: " + out);
            check_true(out.find("match=1") != std::string::npos, "output: " + out);
        });
    }
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::rollback_duel_tests)
