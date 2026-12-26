// A refusal raised on a worker after the body built objects (a C++ object it constructed, a script instance, a container of
// them) ends the region cleanly: every lane stops, what the lanes made is released on the thread that owns it, and the
// region reports its lowest element's text, round after round, on every backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
struct refusal_counter {
	int64_t v = 0;
	void bump() { ++v; }
	int64_t value() const { return v; }
	void reset() { v = 0; }
};
struct refusal_gauge {
	int64_t v = 0;
	void bump() { ++v; }
	void reset() { v = 0; }
};
}

class parallel_host_refusals_tests : public suite {
public:
	parallel_host_refusals_tests() : suite("Parallel Host Refusals") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, std::shared_ptr<refusal_counter> shared) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(8);
		dynamic_binder<refusal_counter>(*e, "Counter").constructor<>()
			.method("bump", &refusal_counter::bump).method("value", &refusal_counter::value).method("reset", &refusal_counter::reset, jai::serial)
			.property("v", &refusal_counter::v).build();
		dynamic_binder<refusal_gauge>(*e, "meter::Gauge").constructor<>().constructor<int64_t>()
			.method("bump", &refusal_gauge::bump).method("reset", &refusal_gauge::reset, jai::serial).build();
		e->add_function("log_it", [](int64_t) {}, jai::serial);
		e->add_function("shared_counter", [shared]() { return shared; });
		return e;
	}

	void forge_tests() override {
		test("a_refusal_after_the_body_built_objects_ends_the_region_cleanly", [this]() {
			struct form { const char* name; const char* body; const char* text; };
			static const form forms[] = {
				{ "a serial method of a C++ object the body made", "Counter c; c.bump(); c.reset();",
				  "C++ method 'reset' of 'Counter' is marked jai::serial and cannot be called in a parallel body" },
				{ "a serial method of a namespaced C++ class's object the body made", "auto g = meter::Gauge(); g.bump(); g.reset();",
				  "C++ method 'reset' of 'meter::Gauge' is marked jai::serial and cannot be called in a parallel body" },
				{ "a serial method after several objects", "Counter a; Counter b; array<int> keep = [1, 2]; b.bump(); a.reset();",
				  "C++ method 'reset' of 'Counter' is marked jai::serial and cannot be called in a parallel body" },
				{ "a non-const method on a shared object after a construction", "Counter c; c.bump(); var s = shared_counter(); s.bump();",
				  "C++ method 'bump' of 'Counter' changes an object this parallel body did not make (only its const methods may run on it)" },
				{ "a property store on a shared object after a construction", "Counter c; var s = shared_counter(); s.v = x;",
				  "C++ property 'v' of 'Counter' is stored on an object this parallel body did not make (only an object it made takes stores)" },
				{ "a script throw after constructions", "Counter c; c.bump(); Box b = Box(x); if (x >= 0) { throw \"stop\"; }", "stop" },
				{ "a refused operator after constructions", "Counter c; array<Counted> ks = [Counted(2), Counted(x)]; ks.sort();",
				  "body writes enclosing state 'calls' in operator '<' of 'Counted'" },
			};
			for (const form& f : forms) {
				for (which w : { which::interp, which::vm, which::vm_reference }) {
					const std::string tag = std::string(f.name) + (w == which::interp ? ": interpreter" : w == which::vm ? ": vm" : ": vm-reference");
					auto e = make_for(w, std::make_shared<refusal_counter>());
					e->execute("class Box { int v = 0; array<string> tags; Box() {} Box(int a) { v = a; tags = [\"t\" + to_string(a)]; } }\n"
					           "int calls = 0; class Counted { int v = 0; Counted() {} Counted(int a) { v = a; } bool operator<(const Counted& o) { calls = calls + 1; return v < o.v; } }\n"
					           "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); } string seen = \"\";");
					const std::string program = std::string("for (int round = 0; round < 30; ++round) { try { parallel_for (int x : xs) { ") + f.body +
					                            " } } catch (e) { seen = e; } }\nseen;";
					std::string got;
					try { got = e->execute(program).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_true(got.find(f.text) != std::string::npos, tag + " (" + got + ")");
				}
			}
		});
	}
};

}

using parallel_host_refusals_tests = jai::foundry::tests::parallel_host_refusals_tests;
FOUNDRY_REGISTER(parallel_host_refusals_tests)
