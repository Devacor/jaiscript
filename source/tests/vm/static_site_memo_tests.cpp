// A static member read (ns::f, C::f, C::x) resolves its class variable through its own lookup row and remembers a site it found
// unfoldable until a declaration moves the fold epoch: a function redefined, a namespace reopened, a static reassigned, a class of
// the same name in another scope, a host static beside a script one all read as the interpreter reads them.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class static_site_memo_tests : public suite {
public:
	static_site_memo_tests() : suite("Static Site Memo") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	// several executes on one engine: what each returns, joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	static std::string listing(const std::string& script) {
		auto e = make_for(which::vm);
		std::string out;
		e->disassembly_sink([&out](const std::string& text, const std::string&) { out += text; out += "\n"; });
		try { e->execute(script); } catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	static void counters_of(const std::string& script) {
		auto e = make_for(which::vm);
		try { e->execute(script); } catch (const std::exception&) {}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("redefinitions_between_two_calls", [this]() {
			all_steps({
				R"JAI(namespace N { int f(int v) { return v + 1; } } class K { static int s(int v) { return v * 2; } static int x = 1; } function g(int i) -> int { return N::f(i) + K::s(i) * 10 + K::x * 100; } g(1);)JAI",
				R"JAI(namespace N { int f(int v) override { return v + 5; } } g(1);)JAI",
				R"JAI(class K { static int s(int v) { return v * 3; } static int x = 1; } g(1);)JAI",
				R"JAI(K::x = 7; g(1);)JAI",
				R"JAI(class K { static int s(int v) { return v * 3; } static int x = 4; } g(1);)JAI",
			}, "122|126|136|736|736|", "namespace function overridden, class redefined, static reassigned, class reloaded (a static keeps its value)");
		});

		test("a_class_of_the_same_name_in_a_namespace", [this]() {
			all(R"JAI(class K { static string who() { return "g"; } }
namespace N {
	class K { static string who() { return "n"; } }
	class User { static string ask() { return K::who(); } }
}
function glob() -> string { return K::who(); }
string out = "";
for (int i = 0; i < 3; ++i) { out += glob() + N::User::ask() + N::K::who(); }
out;)JAI", "gnngnngnn", "the enclosing scope's class");
		});

		test("a_host_static_beside_a_script_static", [this]() {
			all(R"JAI(class Str { static string repeat(string s, int n) { return "<" + s + to_string(n) + ">"; } }
function both(int i) -> string { return Str::repeat("a", i) + string::repeat("b", i); }
string out = "";
for (int i = 0; i < 3; ++i) { out += both(i) + "|"; }
out;)JAI", "<a0>|<a1>b|<a2>bb|", "Str::repeat and string::repeat");
		});

		test("a_site_found_unfoldable_once_per_fold_epoch", [this]() {
			const std::vector<std::string> steps = {
				R"JAI(namespace N { int v = 1; int w = 2; } function g(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += N::v + N::w; } return s; } g(100);)JAI",
				R"JAI(g(100);)JAI",
				R"JAI(namespace M { int h() { return 0; } } g(100);)JAI",
				R"JAI(class C { static const int K = 7; } function k(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += C::K; } return s; } k(10);)JAI",
				R"JAI(class C { static const int K = 8; } k(10);)JAI",
			};
			all_steps(steps, "300|300|300|70|80|", "folds and refusals");
			run_steps(which::vm, { steps[0], steps[1] }, 0);
			run_steps(which::vm, { steps[0], steps[1], steps[2] }, 0);
		});
	}
};

}

using static_site_memo_tests = jai::foundry::tests::static_site_memo_tests;
FOUNDRY_REGISTER(static_site_memo_tests)
