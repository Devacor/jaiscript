// An engine's block pools belong to the thread its last top-level entry began on (engine::enter_on_this_thread): an engine built on
// one thread and run on another, or handed between threads while idle, recycles its blocks wherever it runs. Each case asks the
// pools themselves (detail::engine_pool_census): a release on the home thread parks its block and counts no foreign return, and a
// value the thread an engine left drops later is a foreign return, never a push onto a list another thread now pops.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <atomic>
#include <chrono>
#include <exception>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class pool_home_tests : public suite {
public:
	pool_home_tests() : suite("Pool Homes") {}

	enum class which { interp, vm, vm_reference };
	static constexpr which k_backends[] = { which::interp, which::vm, which::vm_reference };
	static constexpr size_t k_pools = static_cast<size_t>(detail::engine_pool::count);
	static constexpr const char* k_pool_names[k_pools] = { "references", "host holders", "vec nodes", "arrays", "maps", "strings", "instances" };
	static constexpr int k_held = 6;

	static std::string tag_of(which w) { return w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference"; }

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		e->execution_budget(0);
		return e;
	}

	static constexpr const char* k_program = R"JAI(
class Point { int x = 0; int y = 0; Point(int a, int b) { x = a; y = b; } }
coroutine var counter(int n) { for (int i = 0; i < n; ++i) { yield i; } }
function make_text(int i) -> string { return "text " + to_string(i); }
function make_row(int i) -> array<int> { array<int> row = []; row.push(i); row.push(i + 1); row.push(i + 2); return row; }
function make_table(int i) -> map<string, int> { map<string, int> table = {}; table["a"] = i; table["b"] = i + 1; return table; }
function churn(int n) -> int {
	int sum = 0;
	for (int i = 0; i < n; ++i) {
		string s = make_text(i);
		array<int> row = make_row(i);
		Point p(i, 2);
		math::vec3 v(1.0, 2.0, 3.0);
		var c = counter(2);
		map<string, int> table = make_table(i);
		sum += s.size() + row[1] + p.x + p.y + table["b"] - row[1];
	}
	return sum;
}
function read(string s, array<int> row, var p) -> string { return s + " " + to_string(row[0] + row[2]) + " " + to_string(p.x * 10 + p.y); }
0;
)JAI";

	// One value of every pooled kind, k_held times over, each held by the host alone
	struct held_values {
		std::vector<script_value> of[k_pools];
		bool empty() const { for (const auto& kind : of) { if (!kind.empty()) { return false; } } return true; }
	};

	static held_values mint(engine& e, int base) {
		held_values held;
		for (int i = 0; i < k_held; ++i) {
			const std::string n = std::to_string(base + i);
			held.of[static_cast<size_t>(detail::engine_pool::strings)].push_back(e.execute("make_text(" + n + ");"));
			held.of[static_cast<size_t>(detail::engine_pool::arrays)].push_back(e.execute("make_row(" + n + ");"));
			held.of[static_cast<size_t>(detail::engine_pool::maps)].push_back(e.execute("make_table(" + n + ");"));
			held.of[static_cast<size_t>(detail::engine_pool::instances)].push_back(e.execute("new Point(" + n + ", 3);"));
			held.of[static_cast<size_t>(detail::engine_pool::vec_nodes)].push_back(e.execute("math::vec3(1.0, 2.0, " + n + ".0);"));
			held.of[static_cast<size_t>(detail::engine_pool::host_holders)].push_back(e.execute("counter(3);"));
			held.of[static_cast<size_t>(detail::engine_pool::references)].push_back(
				script_value::make_element_reference(held.of[static_cast<size_t>(detail::engine_pool::arrays)].back().get_array_storage(), 1, &e, nullptr));
		}
		e.execute("0;");   // the engine's last result is none of them
		return held;
	}

	std::string read(engine& e, held_values& held, int i) {
		std::vector<script_value> args{ held.of[static_cast<size_t>(detail::engine_pool::strings)][i], held.of[static_cast<size_t>(detail::engine_pool::arrays)][i],
			held.of[static_cast<size_t>(detail::engine_pool::instances)][i] };
		auto described = e.execute("read;").as_function()(args);
		std::string result = described ? described.value().to_string() : std::string("error");
		result += " " + held.of[static_cast<size_t>(detail::engine_pool::references)][i].deref().to_string();
		return result;
	}

	static std::string expected_read(int n) {
		return "text " + std::to_string(n) + " " + std::to_string(2 * n + 2) + " " + std::to_string(n * 10 + 3) + " " + std::to_string(n + 1);
	}

	// Drops what the host holds, references first (each pins its array), and holds every pool to one of the two releases
	void drop(engine& e, held_values& held, bool at_home, const std::string& what) {
		static constexpr detail::engine_pool order[] = { detail::engine_pool::references, detail::engine_pool::arrays, detail::engine_pool::maps, detail::engine_pool::strings,
			detail::engine_pool::instances, detail::engine_pool::vec_nodes, detail::engine_pool::host_holders };
		for (detail::engine_pool pool : order) {
			const size_t k = static_cast<size_t>(pool);
			const size_t count = held.of[k].size();
			const detail::engine_pool_counts before = detail::engine_pool_census(e);
			held.of[k].clear();
			const detail::engine_pool_counts after = detail::engine_pool_census(e);
			const std::string at = what + ", " + k_pool_names[k];
			if (at_home) {
				check_eq(before.foreign[k], after.foreign[k], at + ": a release on the home thread is no foreign return");
				if (!JAI_ASAN_FREES_RECYCLED_BLOCKS) { check(after.parked[k] >= before.parked[k] + count, at + ": the released blocks are parked"); }
			} else {
				check_eq(before.foreign[k] + count, after.foreign[k], at + ": a release on the thread the engine left is a foreign return");
				check_eq(before.parked[k], after.parked[k], at + ": and parks nothing");
			}
		}
	}

	void no_foreign_returns(engine& e, const std::string& what) {
		const detail::engine_pool_counts counts = detail::engine_pool_census(e);
		for (size_t k = 0; k < k_pools; ++k) { check_eq(size_t(0), counts.foreign[k], what + ", " + k_pool_names[k] + ": no release was a foreign return"); }
	}

	static bool at_home(engine& e) { return detail::engine_access::pools_home_here(e); }

	// A failed check throws: it leaves through the calling thread
	template<typename Body>
	static void on_another_thread(Body&& body) {
		std::exception_ptr failure;
		std::thread other([&]() { try { body(); } catch (...) { failure = std::current_exception(); } });
		other.join();
		if (failure) { std::rethrow_exception(failure); }
	}

	void forge_tests() override {
		test("an_engine_built_on_one_thread_pools_on_the_thread_that_runs_it", [this]() {
			for (which w : k_backends) {
				for (bool first_run_here : { false, true }) {
					auto e = make_for(w);
					const std::string tag = tag_of(w) + (first_run_here ? ", first run where it was built" : ", only built here");
					if (first_run_here) {
						e->execute(k_program);
						e->execute("churn(20);");   // every pool exists, owned here
					}
					on_another_thread([&]() {
						if (!first_run_here) { e->execute(k_program); }
						const int64_t sum = e->execute("churn(50);").as_int();
						check_eq(int64_t(2940), sum, tag + ": the loop's sum");
						held_values held = mint(*e, 100);
						script_value& text = held.of[static_cast<size_t>(detail::engine_pool::strings)][0];
						check_true(script_value::string_box_pooled(text.unchecked_get_string_storage()), tag + ": a string made here takes a pooled box");
						script_value& point = held.of[static_cast<size_t>(detail::engine_pool::instances)][0];
						check(detail::instance_pooled_block_bytes(static_cast<class_instance*>(point.get_object_holder()->object())) != 0, tag + ": an instance made here takes a pooled block");
						check_eq(expected_read(103), read(*e, held, 3), tag + ": the values read whole");
						drop(*e, held, true, tag);
						no_foreign_returns(*e, tag);
						check_true(at_home(*e), tag + ": the entry made this thread the pools' home");
					});
				}
			}
		});

		test("an_engine_handed_through_three_threads_keeps_its_values_and_its_pools", [this]() {
			for (which w : k_backends) {
				auto e = make_for(w);
				const std::string tag = tag_of(w);
				e->execute(k_program);
				const int64_t sum = e->execute("churn(50);").as_int();
				held_values first = mint(*e, 100), second, third;
				on_another_thread([&]() {   // the first entry here is a host's call of a script function
					check_eq(expected_read(101), read(*e, first, 1), tag + ": second thread, the first thread's values");
					check_true(at_home(*e), tag + ": second thread, a host call is an entry");
					check_eq(sum, e->execute("churn(50);").as_int(), tag + ": second thread, the loop's sum");
					second = mint(*e, 200);
				});
				on_another_thread([&]() {   // and here an execute
					check_eq(sum, e->execute("churn(50);").as_int(), tag + ": third thread, the loop's sum");
					check_true(at_home(*e), tag + ": third thread, an execute is an entry");
					check_eq(expected_read(102), read(*e, first, 2), tag + ": third thread, the first thread's values");
					check_eq(expected_read(204), read(*e, second, 4), tag + ": third thread, the second thread's values");
					third = mint(*e, 300);
				});
				check_true(!at_home(*e), tag + ": the pools stay where the last entry began until the next one");
				check_eq(sum, e->execute("churn(50);").as_int(), tag + ": home again, the loop's sum");
				check_true(at_home(*e), tag + ": home again");
				check_eq(expected_read(105), read(*e, first, 5), tag + ": home again, the first thread's values");
				check_eq(expected_read(200), read(*e, second, 0), tag + ": home again, the second thread's values");
				check_eq(expected_read(303), read(*e, third, 3), tag + ": home again, the third thread's values");
				drop(*e, third, true, tag + ": the third thread's values");
				drop(*e, second, true, tag + ": the second thread's values");
				drop(*e, first, true, tag + ": the first thread's values");
				no_foreign_returns(*e, tag);
				check_eq(sum, e->execute("churn(50);").as_int(), tag + ": the engine runs on");
			}
		});

		test("a_value_dropped_on_the_thread_an_engine_left_is_a_foreign_return", [this]() {
			for (which w : k_backends) {
				const std::string tag = tag_of(w);
				std::shared_ptr<engine> e;
				held_values held;
				std::atomic<int> stage{0};
				int64_t sum = 0;
				std::exception_ptr failure;
				std::thread left([&]() {
					try {
						e = make_for(w);
						e->execute(k_program);
						sum = e->execute("churn(50);").as_int();
						held = mint(*e, 100);
						stage = 1;
						while (stage.load() != 2) { std::this_thread::yield(); }
						drop(*e, held, false, tag);   // the engine is idle and lives on another thread now
					} catch (...) {
						failure = std::current_exception();
					}
					stage = 3;
				});
				while (stage.load() != 1 && stage.load() != 3) { std::this_thread::yield(); }
				const int64_t moved_sum = stage.load() == 1 ? e->execute("churn(50);").as_int() : 0;
				stage = 2;
				left.join();
				if (failure) { std::rethrow_exception(failure); }
				check_eq(sum, moved_sum, tag + ": the engine runs on the thread it moved to");
				check_true(at_home(*e), tag + ": which is the pools' home");
				check_true(held.empty(), tag + ": every held value was dropped");
				check_eq(sum, e->execute("churn(50);").as_int(), tag + ": the engine runs on past the drops");
				held_values here = mint(*e, 400);
				check_eq(expected_read(402), read(*e, here, 2), tag + ": its own values read whole");
				drop(*e, here, true, tag + ": its own values");
			}
		});

		test("a_runs_resume_takes_the_pools_to_its_thread", [this]() {
			for (which w : k_backends) {
				const std::string tag = tag_of(w);
				auto e = make_for(w);
				std::chrono::nanoseconds now = std::chrono::seconds(10);
				e->time().source([&now] { return now; }, [&now] { return std::chrono::nanoseconds(1700000000000000000LL) + now; }, [&now](std::chrono::nanoseconds d) { now += d; });
				e->execute(k_program);
				const int64_t sum = e->execute("churn(50);").as_int();
				script_run run = e->start("sleep(1.0); string s = make_text(7); int n = churn(50); n + s.size();");
				check_true(run.state() == script_run::status::suspended, tag + ": the run waits in its sleep");
				on_another_thread([&]() { check_eq(sum, e->execute("churn(50);").as_int(), tag + ": the engine runs elsewhere while the run waits"); });
				check_true(!at_home(*e), tag + ": the pools went with it");
				const detail::engine_pool_counts before = detail::engine_pool_census(*e);
				now += std::chrono::seconds(1);
				check_true(run.resume() == script_run::status::completed, tag + ": the resume runs the rest");
				check_true(at_home(*e), tag + ": a resume is an entry");
				check_eq(sum + 6, run.result().value().as_int(), tag + ": the run's value");
				const detail::engine_pool_counts after = detail::engine_pool_census(*e);
				for (size_t k = 0; k < k_pools; ++k) { check_eq(before.foreign[k], after.foreign[k], tag + ", " + k_pool_names[k] + ": the resumed body's releases came home"); }
			}
		});

		// A math vector's node is counted: a push that copies its words lets the pushed value go. Every free node of a round's end is one of the start's
		test("a_pushed_math_vector_leaves_no_node_behind_whatever_holds_the_array", [this]() {
			if (JAI_ASAN_FREES_RECYCLED_BLOCKS) { return; }
			static constexpr const char* kinds[][2] = { { "math::vec2", "math::vec2(1.0, 2.0)" }, { "math::vec3", "math::vec3(1.0, 2.0, 3.0)" }, { "math::vec4", "math::vec4(1.0, 2.0, 3.0, 4.0)" },
				{ "math::ivec2", "math::ivec2(1, 2)" }, { "math::ivec3", "math::ivec3(1, 2, 3)" }, { "math::color", "math::color(0.25, 0.5, 0.75, 1.0)" } };
			static constexpr const char* pushes[][2] = {
				{ "a field", "Box b; for (int i = 0; i < 40; ++i) { b.d.push(MADE); } return b.d.size();" },
				{ "a field of this", "Box b; for (int i = 0; i < 40; ++i) { b.put(MADE); b.put_own(); } return b.d.size() / 2;" },
				{ "a local", "array<T> d; for (int i = 0; i < 40; ++i) { d.push(MADE); } return d.size();" },
				{ "a local that gives its words to another", "array<T> d; array<T> c = d; for (int i = 0; i < 40; ++i) { c = d; c.push(MADE); d = c; } return d.size();" },
				{ "a reference", "array<T> d; array<T>& r = d; for (int i = 0; i < 40; ++i) { r.push(MADE); } return d.size();" },
				{ "an element", "array<array<T>> d = [[]]; for (int i = 0; i < 40; ++i) { d[0].push(MADE); } return d[0].size();" },
				{ "a map's value", "map<string, array<T>> d; d[\"a\"] = []; for (int i = 0; i < 40; ++i) { d[\"a\"].push(MADE); } return d[\"a\"].size();" },
				{ "a called function's result", "Box b; for (int i = 0; i < 40; ++i) { b.d.push(make()); } return b.d.size();" },
				{ "a named value", "Box b; T v = MADE; for (int i = 0; i < 40; ++i) { b.d.push(v); } return b.d.size();" },
				{ "an element of another", "Box b; array<T> from = [MADE]; for (int i = 0; i < 40; ++i) { b.d.push(from[0]); } return b.d.size();" }
			};
			const auto filled = [](std::string text, const char* const (&kind)[2]) {
				for (size_t at = 0; (at = text.find("MADE", at)) != std::string::npos; at += std::string_view(kind[1]).size()) { text.replace(at, 4, kind[1]); }
				for (size_t at = 0; (at = text.find("<T>", at)) != std::string::npos; ++at) { text.replace(at + 1, 1, kind[0]); }
				for (size_t at = 0; (at = text.find("T v", at)) != std::string::npos; ++at) { text.replace(at, 1, kind[0]); }
				for (size_t at = 0; (at = text.find("T make", at)) != std::string::npos; ++at) { text.replace(at, 1, kind[0]); }
				return text;
			};
			for (which w : k_backends) {
				for (const auto& kind : kinds) {
					for (const auto& push : pushes) {
						auto e = make_for(w);
						e->execute(filled("class Box { array<T> d; void put(const T v) { d.push(v); } void put_own() { d.push(MADE); } }\nT make() { return MADE; }\nint go() { ", kind) + filled(push[1], kind) +
							filled(" }\nint stock() { array<var> held; for (int i = 0; i < 400; ++i) { held.push(MADE); } return held.size(); }\n0;", kind));
						const std::string at = tag_of(w) + ", " + kind[0] + " onto " + push[0];
						check_eq(int64_t(400), e->execute("stock();").as_int(), at);
						for (int i = 0; i < 3; ++i) { check_eq(int64_t(40), e->execute("go();").as_int(), at); }
						const size_t nodes = static_cast<size_t>(detail::engine_pool::vec_nodes);
						const size_t before = detail::engine_pool_census(*e).parked[nodes];
						check_true(before >= 100, at + ": the free nodes a leak would take");
						for (int i = 0; i < 3; ++i) { check_eq(int64_t(40), e->execute("go();").as_int(), at); }
						check_eq(before, detail::engine_pool_census(*e).parked[nodes], at + ": every node came back");
					}
				}
			}
		});
	}
};

}

using pool_home_tests = jai::foundry::tests::pool_home_tests;
FOUNDRY_REGISTER(pool_home_tests)
