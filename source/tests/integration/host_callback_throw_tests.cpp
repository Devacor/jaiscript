#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/signals/signal.hpp>
#include <jaiscript/signals/signal_impl.hpp>
#include <jaiscript/signals/signal_binding.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// A host object whose methods run a script callback through the throwing std::function flavor
struct callback_runner {
	void run(script_value a_callback) { convert_script_function<void()>(a_callback)(); }
	script_value run_value(script_value a_callback) {
		auto body = convert_script_function<script_value()>(a_callback);
		try {
			return body();
		} catch (...) {
			throw;
		}
	}
};

struct throwing_board {
	signal_emitter<void(int)> onTickedSignal;
	signal<void(int)> onTicked{ onTickedSignal };
};

// A script throw that leaves script through host code and comes back is caught by its type, as if the host were not there
class host_callback_throw_tests : public suite {
public:
	host_callback_throw_tests() : suite("Host Callback Throws") {}

	struct rig {
		std::shared_ptr<engine> eng;
		std::shared_ptr<throwing_board> board;
		std::vector<std::string> reported;
	};

	static constexpr const char* probes = R"JAI(
namespace Stock { class Short { string item = ""; Short(string s) { item = s; } } }
string typed(var body) {
	try { body(); return "no throw"; }
	catch (Stock::Short s) { return "typed " + s.item; }
	catch (int n) { return "int " + to_string(n); }
	catch (error e) { return "error " + e; }
	catch (e) { return "untyped " + reflect::type_of(e) + " " + to_string(e); }
}
string untyped(var body) {
	try { body(); return "no throw"; }
	catch (e) { return reflect::type_of(e) + " " + e.item + " line " + to_string(e.line); }
}
)JAI";

	std::unique_ptr<rig> make_rig() {
		auto r = std::make_unique<rig>();
		r->eng = make_engine();
		stdlib::register_all(*r->eng);
		r->eng->set_script_error_handler([raw = r.get()](const std::string& a_message) { raw->reported.push_back(a_message); });
		r->eng->add_function("call_through", [](script_value a_callback) { convert_script_function<void()>(a_callback)(); });
		r->eng->add_function("call_rethrow", [](script_value a_callback) {
			auto body = convert_script_function<void()>(a_callback);
			try {
				body();
			} catch (...) {
				throw;
			}
		});
		r->eng->add_function("call_int", [](script_value a_callback) -> int64_t { return convert_script_function<int64_t()>(a_callback)(); });
		r->eng->add_function("call_std", [](std::function<void()> a_callback) { a_callback(); });
		r->eng->add_function("call_swallow", [](script_value a_callback) -> bool {
			try {
				convert_script_function<void()>(a_callback)();
			} catch (const std::exception&) {
				return false;
			}
			return true;
		});
		dynamic_binder<callback_runner>(*r->eng, "CallbackHost")
			.constructor<>()
			.method("run", &callback_runner::run)
			.method("run_value", &callback_runner::run_value)
			.build();
		bind_signal_type<void(int)>(*r->eng, "SignalInt");
		dynamic_binder<throwing_board>(*r->eng, "ThrowingBoard")
			.property("onTicked", &throwing_board::onTicked)
			.property("onTickedEmitter", &throwing_board::onTickedSignal)
			.build();
		r->board = std::make_shared<throwing_board>();
		r->eng->add_global("board", r->eng->make_object(r->board));
		r->eng->add_function("fire", [board = r->board](int64_t a_value) { board->onTickedSignal.emit(static_cast<int>(a_value)); });
		r->eng->execute(probes);
		return r;
	}

	std::string run(rig& r, const std::string& a_source) {
		auto result = r.eng->execute(a_source);
		return result.is_string() ? result.as_string() : result.to_string();
	}

	struct throw_case {
		std::string path;
		std::string source;
		std::string expected;
	};

	// every path's result beside what it should be, one line each, so a failing run shows each path at once
	void check_paths(rig& r, const std::vector<throw_case>& a_cases) {
		std::string expected;
		std::string actual;
		for (const auto& c : a_cases) {
			expected += c.path + ": " + c.expected + "\n";
			actual += c.path + ": " + run(r, c.source) + "\n";
		}
		check_eq(expected, actual);
		check_true(r.reported.empty(), "nothing reaches the script error handler");
	}

	void forge_tests() override {
		test("a_class_thrown_through_a_host_function_is_caught_by_its_type", [this]() {
			auto r = make_rig();
			check_paths(*r, {
				{"no host between", "typed(() => { throw Stock::Short(\"direct\"); });", "typed direct"},
				{"a builtin's callback", "typed(() => { [1].for_each((int v) => { throw Stock::Short(\"builtin\"); }); });", "typed builtin"},
				{"add_function", "typed(() => { call_through(() => { throw Stock::Short(\"through\"); }); });", "typed through"},
				{"a host catch (...) { throw; }", "typed(() => { call_rethrow(() => { throw Stock::Short(\"rethrow\"); }); });", "typed rethrow"},
				{"a callback with a result", "typed(() => { int n = call_int(() => { throw Stock::Short(\"int\"); return 1; }); });", "typed int"},
				{"a std::function parameter", "typed(() => { call_std(() => { throw Stock::Short(\"std\"); }); });", "typed std"},
				{"a bound method", "typed(() => { CallbackHost h; h.run(() => { throw Stock::Short(\"method\"); }); });", "typed method"},
				{"a bound method that rethrows (db.transaction's shape)", "typed(() => { CallbackHost h; h.run_value(() => { throw Stock::Short(\"value\"); }); });", "typed value"},
				{"a thrown int", "typed(() => { call_through(() => { throw 41; }); });", "int 41"},
			});
		});

		test("a_throw_through_nested_host_calls_keeps_its_class_and_place", [this]() {
			auto r = make_rig();
			check_paths(*r, {
				{"three host calls deep", "typed(() => { call_through(() => { CallbackHost h; h.run_value(() => { call_rethrow(() => { throw Stock::Short(\"deep\"); }); }); }); });", "typed deep"},
				{"an untyped catch: the instance and its throw's place", "untyped(() => { call_through(() => { throw Stock::Short(\"place\"); }); });", "Stock::Short place line 1"},
				{"a bare rethrow of what came through", "typed(() => { try { call_through(() => { throw Stock::Short(\"again\"); }); } catch (Stock::Short s) { throw; } });", "typed again"},
			});
		});

		test("a_class_thrown_by_a_signal_receiver_is_caught_by_its_type", [this]() {
			auto r = make_rig();
			engine* raw = r->eng.get();
			run(*r, "board.onTicked.connect(\"thrower\", (int v) => { if (v < 3) { throw Stock::Short(\"signal \" + to_string(v)); } });");
			r->board->onTickedSignal.script_engine(raw);
			r->board->onTickedSignal.parameter_names({"v"});
			auto receiver = r->board->onTickedSignal.connect("text_thrower", std::string("throw Stock::Short(\"text \" + to_string(v));"));
			check_paths(*r, {
				{"an emit from script", "typed(() => { board.onTickedEmitter.emit(1); });", "typed signal 1"},
				{"an emit from a host function", "typed(() => { fire(2); });", "typed signal 2"},
				{"a text receiver", "typed(() => { board.onTickedEmitter.emit(3); });", "typed text 3"},
			});
		});

		test("a_class_thrown_by_a_nested_execute_or_a_loads_hooks_is_caught_by_its_type", [this]() {
			auto r = make_rig();
			engine* raw = r->eng.get();
			r->eng->add_function("host_eval", [raw](std::string a_source) { (void)raw->execute(a_source); });
			run(*r, "class Hooked { int hp = 1; void post_load(int version) { throw Stock::Short(\"post\"); } } "
				"class Built { int hp = 1; Built() { if (hp > 0) { hp = 2; } } } string built_text = to_json(Built()); "
				"class Refused { int hp = 1; Refused() { throw Stock::Short(\"ctor\"); } }");
			check_paths(*r, {
				{"a host function's execute", "typed(() => { host_eval(\"throw Stock::Short(\\\"eval\\\");\"); });", "typed eval"},
				{"post_load", "typed(() => { string text = to_json(Hooked()); Hooked h = from_json(text); });", "typed post"},
				{"the constructor a load runs", "typed(() => { Refused r = from_json(string::replace(built_text, \"Built\", \"Refused\")); });", "typed ctor"},
			});
		});

		test("a_host_that_swallows_the_throw_ends_it", [this]() {
			auto r = make_rig();
			check_paths(*r, {
				{"the script goes on", "typed(() => { if (call_swallow(() => { throw Stock::Short(\"gone\"); })) { throw 1; } });", "no throw"},
				{"a later throw is its own", "typed(() => { call_swallow(() => { throw Stock::Short(\"gone\"); }); call_through(() => { throw Stock::Short(\"after\"); }); });", "typed after"},
			});
		});

		// A handler's own exception survives a callback throw a host call inside it caught: a bare throw; rethrows the handler's, as
		// after C++'s inner catch, at every handler depth and in a handler that binds no variable
		test("a_handler_rethrows_its_own_exception_after_a_host_swallows_a_callback_throw", [this]() {
			auto r = make_rig();
			check_paths(*r, {
				{"a named handler", "typed(() => { try { throw Stock::Short(\"outer\"); } catch (Stock::Short s) { call_swallow(() => { throw Stock::Short(\"inner\"); }); throw; } });", "typed outer"},
				{"an unnamed handler", "typed(() => { try { throw Stock::Short(\"bare\"); } catch { call_swallow(() => { throw 7; }); throw; } });", "typed bare"},
				{"a run-time error's handler", "typed(() => { try { int z = 0; int q = 1 / z; } catch (error e) { call_swallow(() => { throw Stock::Short(\"inner\"); }); throw; } });", "error Division by zero"},
				{"nested handlers", "typed(() => { string got = \"\"; try { throw Stock::Short(\"a\"); } catch (Stock::Short a) { "
					"try { try { throw Stock::Short(\"b\"); } catch (Stock::Short b) { call_swallow(() => { throw Stock::Short(\"c\"); }); throw; } } catch (Stock::Short b) { got = b.item; } "
					"call_swallow(() => { throw Stock::Short(\"d\"); }); if (got == \"b\") { throw; } } });", "typed a"},
				{"a handler inside the callback", "typed(() => { try { throw Stock::Short(\"e\"); } catch (Stock::Short s) { call_swallow(() => { try { throw 1; } catch (int n) { throw Stock::Short(\"f\"); } }); throw; } });", "typed e"},
			});
		});

		test("an_uncaught_throw_through_a_host_call_reaches_the_host_with_its_text", [this]() {
			auto r = make_rig();
			auto what_of = [&](const std::string& a_source) {
				try {
					r->eng->execute(a_source);
				} catch (const std::exception& e) {
					return std::string(e.what());
				}
				return std::string("<no throw>");
			};
			const std::string direct = what_of("throw Stock::Short(\"u\");");
			check_eq(direct, what_of("call_through(() => { throw Stock::Short(\"u\"); });"), "add_function");
			check_eq(direct, what_of("CallbackHost h; h.run_value(() => { throw Stock::Short(\"u\"); });"), "a bound method");
			check_eq(std::string("typed ok"), run(*r, "typed(() => { call_through(() => { throw Stock::Short(\"ok\"); }); });"), "the engine is ready afterwards");
		});

		test("a_throw_from_another_engines_callback_arrives_as_its_text", [this]() {
			auto r = make_rig();
			auto other = make_engine();
			stdlib::register_all(*other);
			other->execute("class Remote { string item = \"r\"; } void remote() { throw Remote(); }");
			held_value remote = other->get_variable("remote");
			r->eng->add_function("call_other", [&remote]() { convert_script_function<void()>(remote)(); });
			check_eq(std::string("error Remote{item: \"r\"}"), run(*r, "typed(() => { call_other(); });"),
				"a value never crosses engines: the throw is a host error with its text");
		});
	}
};

}

using host_callback_throw_tests = jai::foundry::tests::host_callback_throw_tests;
FOUNDRY_REGISTER(host_callback_throw_tests)
