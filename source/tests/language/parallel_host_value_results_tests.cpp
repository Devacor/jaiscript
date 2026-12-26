// An object a C++ call hands a parallel body by value (a function, method or static method bound as returning T, the elements of
// a std::vector<T> or std::map<K, T> result, an object the host made with engine::make_object) is a fresh copy made on the thread
// that called: the body's own, so its non-const methods and property stores run and give the serial loop's result on every backend
// at one, two and eight workers. A handle proves nothing about who else holds the object and keeps the const-only rule.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
struct host_tally {
	int64_t v = 0;
	void bump() { ++v; }
	int64_t value() const { return v; }
	host_tally twin() const { return *this; }
	static host_tally fresh() { return host_tally{}; }
};
}

class parallel_host_value_results_tests : public suite {
public:
	parallel_host_value_results_tests() : suite("Parallel Host Value Results") {}

	enum class which { interp, vm, vm_reference };

	static std::string run_on(which w, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		dynamic_binder<host_tally>(*e, "Tally").constructor<>()
			.method("bump", &host_tally::bump).method("value", &host_tally::value).method("twin", &host_tally::twin)
			.static_method("fresh", &host_tally::fresh).property("v", &host_tally::v).build();
		engine* raw = e.get();
		const auto shared = std::make_shared<host_tally>();
		e->add_function("make_tally", []() { return host_tally{}; });
		e->add_function("made_tally", [raw]() { return raw->make_object<host_tally>(); });
		e->add_function("make_tallies", []() { return std::vector<host_tally>(3); });
		e->add_function("tally_table", []() { return std::map<std::string, host_tally>{ { "a", host_tally{} } }; });
		e->add_function("shared_tally", [shared]() { return shared; });
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// the statement at each worker count against its serial loop (workers 0), on every backend
	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		std::string serial = script;
		for (size_t at = serial.find("parallel_for"); at != std::string::npos; at = serial.find("parallel_for", at)) { serial.replace(at, 12, "for"); }
		check_eq(expected, run_on(which::interp, serial, 0), what + ": the serial loop");
		for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(which::interp, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(which::vm, script, workers), tag + ": vm");
			check_eq(expected, run_on(which::vm_reference, script, workers), tag + ": vm-reference");
		}
	}

	void forge_tests() override {
		test("an_object_a_host_call_hands_back_by_value_is_the_bodys_own", [this]() {
			const std::string xs = "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i % 5); }\n";
			const std::string total = "\nint total = 0; for (auto x : xs) { total += x; } total";
			everywhere(xs + "parallel_for (auto& x : xs) { auto t = make_tally(); for (int k = 0; k < x; ++k) { t.bump(); } t.v = t.v * 10; x = t.value(); }" + total,
			           "1260", "a function's result");
			everywhere(xs + "parallel_for (auto& x : xs) { make_tally().bump(); x = make_tally().value() + x; }" + total, "126", "a result used where it lands");
			everywhere(xs + "parallel_for (auto& x : xs) { Tally t; auto c = t.twin(); c.bump(); auto f = Tally::fresh(); f.bump(); x = c.value() + f.value() + t.value(); }" + total,
			           "128", "a method's and a static method's result");
			everywhere(xs + "parallel_for (auto& x : xs) { auto t = made_tally(); t.bump(); t.v = t.v + x; x = t.value(); }" + total, "190", "an object the host made");
			everywhere(xs + "parallel_for (auto& x : xs) { auto ts = make_tallies(); ts[1].bump(); ts[2].v = x; x = ts[1].value() + ts[2].value(); }" + total,
			           "190", "a vector's elements");
			everywhere(xs + "parallel_for (auto& x : xs) { auto m = tally_table(); m[\"a\"].bump(); x = m[\"a\"].value() + x; }" + total, "190", "a map's values");
		});

		test("a_handle_a_host_call_hands_back_keeps_the_const_rule", [this]() {
			const std::string program = "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }\nparallel_for (auto& x : xs) { x = shared_tally().value(); shared_tally().bump(); }\nxs[63]";
			for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					check_eq(std::string("throw:C++ method 'bump' of 'Tally' changes an object this parallel body did not make (only its const methods may run on it)"),
					         run_on(w, program, workers), "a shared_ptr result at " + std::to_string(workers));
				}
			}
		});
	}
};

}

using parallel_host_value_results_tests = jai::foundry::tests::parallel_host_value_results_tests;
FOUNDRY_REGISTER(parallel_host_value_results_tests)
