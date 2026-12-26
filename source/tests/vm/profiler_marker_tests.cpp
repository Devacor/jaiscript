// The script profiler's markers: profile::scoped(name) (a profile::section: a row above the frame that opened it while it runs, an
// exact entry count and a stopwatch) and profile::count(name[, n]). Inert unless the host profiles. Counts and entries are exact on
// every backend; the vm's samples are counted under engine_access::profile_every_poll, where a section's edge is a sample too.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/profile_report.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <algorithm>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// a property read of a host object is no row of the profile: its time is native code no poll falls in
struct profiler_slow_thing {
	int64_t wait() const {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return 1;
	}
};

class profiler_marker_tests : public suite {
public:
	profiler_marker_tests() : suite("Script Profiler Markers") {}

	// the runner's backend: the vm (its compiled markers), the interpreter and vm-reference (the library's entries, called)
	static std::shared_ptr<engine> marker_engine() {
		auto e = make_engine();
		stdlib::register_all(*e);
		e->execution_budget(0.0);
		detail::engine_access::profile_every_poll(*e, true);
		return e;
	}

	static bool samples(const engine& e) { return e.get_backend_type() == backend_type::vm; }

	static profile_report profiled(engine& e, const std::string& script) {
		e.profile(true);
		e.execute(script);
		e.profile(false);
		return e.profile_report();
	}

	static std::string shown(const profile_report& r) {
		std::string result;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			const profile_node& n = r.tree()[i];
			std::string path;
			for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = r.tree()[at].parent) { path = r.functions()[r.tree()[at].function].name + (path.empty() ? "" : " > " + path); }
			result += path + " : " + std::to_string(n.samples) + " samples\n";
		}
		for (const profile_section& s : r.sections()) { result += "section " + s.name + " entries " + std::to_string(s.entries) + " sampled " + std::to_string(s.sampled_ns) + "\n"; }
		for (const profile_counter& c : r.counters()) { result += "counter " + c.name + " " + std::to_string(c.count) + "\n"; }
		return result;
	}

	static std::vector<std::string> path_of(const profile_report& r, size_t node) {
		std::vector<std::string> result;
		for (uint32_t at = static_cast<uint32_t>(node); at != 0; at = r.tree()[at].parent) { result.insert(result.begin(), r.functions()[r.tree()[at].function].name); }
		return result;
	}

	// the samples whose path ends with the names, outermost first
	static uint64_t path_samples(const profile_report& r, const std::vector<std::string>& names) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			const std::vector<std::string> path = path_of(r, i);
			if (path.size() >= names.size() && std::equal(names.begin(), names.end(), path.end() - static_cast<std::ptrdiff_t>(names.size()))) { result += r.tree()[i].samples; }
		}
		return result;
	}

	// the samples with the name anywhere on their path
	static uint64_t total_samples(const profile_report& r, const std::string& name) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			const std::vector<std::string> path = path_of(r, i);
			if (std::find(path.begin(), path.end(), name) != path.end()) { result += r.tree()[i].samples; }
		}
		return result;
	}

	// the samples with both names on their path, the first outside the second
	static uint64_t nested_samples(const profile_report& r, const std::string& outer, const std::string& inner) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			const std::vector<std::string> path = path_of(r, i);
			const auto at = std::find(path.begin(), path.end(), outer);
			if (at != path.end() && std::find(at + 1, path.end(), inner) != path.end()) { result += r.tree()[i].samples; }
		}
		return result;
	}

	static const profile_section* section_named(const profile_report& r, const std::string& name) {
		for (const profile_section& s : r.sections()) {
			if (s.name == name) { return &s; }
		}
		return nullptr;
	}

	static uint64_t entries(const profile_report& r, const std::string& name) {
		const profile_section* s = section_named(r, name);
		return s ? s->entries : 0;
	}

	static int64_t counter(const profile_report& r, const std::string& name) {
		for (const profile_counter& c : r.counters()) {
			if (c.name == name) { return static_cast<int64_t>(c.count); }
		}
		return -1;
	}

	static std::string outcome(engine& e, const std::string& script) {
		try {
			return e.execute(script).to_string();
		} catch (const std::exception& ex) {
			return std::string("error: ") + ex.what();
		}
	}

	static constexpr const char* k_spin = "int spin(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; } return s; }\n";

	void forge_tests() override {
		test("a_count_is_exact", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				for (int i = 0; i < 1000; ++i) {
					profile::count("hit");
					profile::count("bytes", 3);
				}
				string name = "com" + "puted";
				profile::count(name);
				profile::count(name);
			)");
			check_eq(int64_t(1000), counter(r, "hit"));
			check_eq(int64_t(3000), counter(r, "bytes"));
			check_eq(int64_t(2), counter(r, "computed"));
			check_true(r.text().find("counter") != std::string::npos, r.text());
			check_true(r.text().find("1,000  hit") != std::string::npos, r.text());
		});

		test("a_count_saturates_and_a_count_below_one_adds_nothing", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				int most = 9223372036854775807;
				profile::count("big", most);
				profile::count("big", most);
				profile::count("big", most);
				profile::count("none", 0);
				profile::count("none", -5);
			)");
			uint64_t big = 0;
			for (const profile_counter& c : r.counters()) {
				if (c.name == "big") { big = c.count; }
			}
			check_eq(UINT64_MAX, big);
			check_eq(int64_t(0), counter(r, "none"));
		});

		test("a_section_s_entries_are_exact", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				int work(int x) {
					auto s = profile::scoped("work");
					return x + 1;
				}
				int t = 0;
				for (int i = 0; i < 50; ++i) { t = work(t); }
			)");
			check_eq(uint64_t(50), entries(r, "work"));
			check_true(r.text().find("section") != std::string::npos, r.text());
			if (!samples(*e)) {
				check_false(r.sampled());
				check_eq(uint64_t(0), section_named(r, "work")->wall_ns);   // the interpreter reads no clock
			}
		});

		test("a_section_a_plain_exit_releases_closes_with_its_entries_and_time", [this]() {
			// a section local of a method and a function whose returns leave through their plain exits (a switch keeps each call
			// from a graft): each return closes it, so the entries are exact and the caller's own work after the call stands outside it; with
			// the profiler off the markers are inert
			const std::string script = std::string(k_spin) + R"(
				class Body { int n = 1; int step(shared_ptr<Body> me, int k) { switch (0) { default: { profile::section s = profile::scoped("step"); int r = spin(3 * 1024 + 5) + k + n; return r; } } } }
				int work(shared_ptr<Body> b, int x) { switch (0) { default: { profile::section s = profile::scoped("work"); return x + spin(3 * 1024 + 5); } } }
				int after(int x) { return spin(3 * 1024 + 5) + x; }
				function drive() -> int {
					shared_ptr<Body> b = make_shared<Body>();
					int t = 0;
					for (int i = 0; i < 40; ++i) { t = work(b, t) & 1023; t += b.step(b, i); t = after(t) & 1023; }
					return t;
				}
				drive();
			)";
			auto off = marker_engine();
			const std::string plain = outcome(*off, script);
			check_true(off->profile_report().sections().empty());
			auto e = marker_engine();
			e->profile(true);
			const std::string marked = outcome(*e, script);
			e->profile(false);
			check_eq(plain, marked);
			const profile_report r = e->profile_report();
			check_eq(uint64_t(40), entries(r, "work"), shown(r));
			check_eq(uint64_t(40), entries(r, "step"), shown(r));
			if (samples(*e)) {
				check_true(nested_samples(r, "work", "spin") >= 10, shown(r));
				check_true(nested_samples(r, "step", "spin") >= 10, shown(r));
				check_eq(uint64_t(0), nested_samples(r, "work", "after"), shown(r));
				check_eq(uint64_t(0), nested_samples(r, "step", "after"), shown(r));
				check_true(section_named(r, "work")->wall_ns > 0 && section_named(r, "step")->wall_ns > 0, shown(r));
			}
			// sampled at the profiler's interval the frames are plan frames (a poll at every tick declines the lanes)
			auto sampled = make_engine();
			stdlib::register_all(*sampled);
			sampled->execution_budget(0.0);
			sampled->profile(true);
			check_eq(plain, outcome(*sampled, script));
			sampled->profile(false);
			const profile_report at_interval = sampled->profile_report();
			check_eq(uint64_t(40), entries(at_interval, "work"), shown(at_interval));
			check_eq(uint64_t(40), entries(at_interval, "step"), shown(at_interval));
			check_eq(uint64_t(0), nested_samples(at_interval, "work", "after"), shown(at_interval));
			check_eq(uint64_t(0), nested_samples(at_interval, "step", "after"), shown(at_interval));
		});

		test("markers_are_inert_unless_the_host_profiles", [this]() {
			const std::string script = std::string(k_spin) + R"(
				int run() {
					auto s = profile::scoped("run");
					profile::count("runs");
					int a = spin(100);
					s.stop();
					s.stop();
					s.start();
					s.start();
					return a + spin(50);
				}
				run();
			)";
			auto off = marker_engine();
			const std::string plain = outcome(*off, script);
			check_true(off->profile_report().sections().empty());
			check_true(off->profile_report().counters().empty());
			auto on = marker_engine();
			on->profile(true);
			const std::string marked = outcome(*on, script);
			on->profile(false);
			check_eq(plain, marked);
			check_eq(uint64_t(1), entries(on->profile_report(), "run"));
			check_eq(int64_t(1), counter(on->profile_report(), "runs"));
		});

		test("a_running_section_is_a_row_above_the_frame_that_opened_it", [this]() {
			auto e = marker_engine();
			if (!samples(*e)) { return; }
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int work() {
					auto s = profile::scoped("physics");
					return spin(10 * 1024 + 7);
				}
				work();
			)");
			check_true(path_samples(r, {"work", "physics", "spin"}) >= 9, shown(r));
			check_eq(uint64_t(0), path_samples(r, {"work", "spin"}));
			const profile_section* physics = section_named(r, "physics");
			check_true(physics != nullptr, shown(r));
			if (physics) {
				check_eq(uint64_t(1), physics->entries);
				check_eq(total_samples(r, "physics"), physics->sampled_ns);   // every poll a sample of weight 1
			}
			bool section_row = false;
			for (const profile_function& f : r.functions()) { section_row = section_row || (f.name == "physics" && f.kind == profile_kind::section); }
			check_true(section_row, shown(r));
			check_true(r.text().find("physics (section)") != std::string::npos, r.text());
		});

		test("a_section_opened_in_an_inlined_function_stands_under_it", [this]() {
			auto e = marker_engine();
			if (!samples(*e)) { return; }
			const profile_report r = profiled(*e, R"(
				int leaf(int n) {
					auto s = profile::scoped("leafy");
					int t = 0;
					for (int i = 0; i < n; ++i) { t = (t * 31 + i) % 1000003; }
					return t;
				}
				int caller() {
					auto whole = profile::scoped("whole");
					return leaf(4 * 1024 + 3) + leaf(4 * 1024 + 3);
				}
				caller();
			)");
			check_eq(uint64_t(2), entries(r, "leafy"));
			check_true(path_samples(r, {"caller", "whole", "leaf", "leafy"}) >= 6, shown(r));
			check_eq(total_samples(r, "leafy"), nested_samples(r, "leaf", "leafy"));
		});

		test("a_section_dropped_on_another_thread_closes_where_it_was_dropped", [this]() {
			auto state = std::make_shared<detail::profile_state>();
			state->sampler = true;
			strong_ptr<detail::profile_section_record> kept = detail::profile_state::open_section(state, "kept");
			strong_ptr<detail::profile_section_record> moved = detail::profile_state::open_section(state, "moved");
			check_eq(size_t(2), state->running.size());
			std::thread other([&moved, &kept]() {
				kept->stop();    // another thread's stop does nothing
				moved.reset();   // and a death there is left for the state
			});
			other.join();
			check_eq(size_t(2), state->running.size());
			check_true(kept->running);
			state->reap_sections();
			check_eq(size_t(1), state->running.size());
			kept->stop();
			check_true(state->running.empty());
			kept->start();
			check_eq(size_t(1), state->running.size());
			state->end_sections();
			check_true(state->running.empty());
			kept->stop();   // inert past its state's epoch
			kept->start();
			check_true(state->running.empty());
			check_eq(uint64_t(1), state->sections[state->section_named("kept")].entries);
			check_eq(uint64_t(1), state->sections[state->section_named("moved")].entries);
		});

		test("a_marker_is_no_host_row", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				void f() {
					auto s = profile::scoped("quiet");
					profile::count("quiet");
					s.stop();
					s.start();
				}
				for (int i = 0; i < 10; ++i) { f(); }
				print(1);
			)");
			check_eq(uint64_t(10), entries(r, "quiet"));
			bool print_row = false;
			for (const profile_function& f : r.functions()) {
				print_row = print_row || f.name == "print";
				check_true(f.calls == 0 || f.name == "print", f.name);
			}
			check_eq(samples(*e), print_row);
		});

		test("a_long_stretch_no_poll_fell_in_is_charged_on_its_side_of_a_section_s_edge", [this]() {
			auto e = make_engine();
			if (!samples(*e)) { return; }
			stdlib::register_all(*e);
			e->execution_budget(0.0);
			dynamic_binder<profiler_slow_thing>(*e, "Slow")
				.constructor<>()
				.property("wait", [](const profiler_slow_thing& a_thing) -> script_int { return a_thing.wait(); }, [](profiler_slow_thing&, script_int) {})
				.build();
			// the interval is a millisecond and each read sleeps five: the stretch ends at the section's edge, which charges it
			const profile_report r = profiled(*e, R"(
				var slow = Slow();
				int inside() {
					auto s = profile::scoped("held");
					return slow.wait;
				}
				int outside() {
					int waited = slow.wait;
					auto s = profile::scoped("empty");
					return waited;
				}
				inside();
				outside();
			)");
			uint64_t held_ns = 0, outside_ns = 0;
			for (size_t i = 1; i < r.tree().size(); ++i) {
				const std::vector<std::string> path = path_of(r, i);
				if (path.size() >= 2 && path[path.size() - 2] == "inside" && path.back() == "held") { held_ns += r.tree()[i].self_ns; }
				if (path.back() == "outside") { outside_ns += r.tree()[i].self_ns; }
			}
			check_true(held_ns >= 4000000, shown(r));
			check_true(outside_ns >= 4000000, shown(r));
			check_true(section_named(r, "held")->sampled_ns >= 4000000, shown(r));
			check_true(section_named(r, "held")->wall_ns >= 4000000, shown(r));
			check_true(r.late_ns() >= 8000000, shown(r));
		});

		test("a_section_s_edges_are_sample_points", [this]() {
			auto e = marker_engine();
			if (!samples(*e)) { return; }
			// no poll falls inside the section: its close charges the stretch to it, its open charges what ran before to the frame alone
			const profile_report r = profiled(*e, R"(
				int draw() {
					auto s = profile::scoped("draw_all");
					int x = 1 + 2;
					return x;
				}
				draw();
			)");
			check_eq(uint64_t(1), path_samples(r, {"draw", "draw_all"}));
			check_eq(uint64_t(1), path_samples(r, {"<script>", "draw"}));
			check_eq(uint64_t(2), r.samples());
		});

		test("stop_and_start_take_the_section_off_and_onto_the_stack", [this]() {
			auto e = marker_engine();
			if (!samples(*e)) { return; }
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int inside(int n) { return spin(n); }
				int outside(int n) { return spin(n); }
				int work() {
					auto s = profile::scoped("load");
					int a = inside(4 * 1024 + 3);
					s.stop();
					s.stop();
					int b = outside(4 * 1024 + 3);
					s.start();
					s.start();
					int c = inside(4 * 1024 + 3);
					return a + b + c;
				}
				work();
			)");
			check_eq(uint64_t(1), entries(r, "load"));
			check_true(nested_samples(r, "load", "inside") >= 6, shown(r));
			check_eq(uint64_t(0), nested_samples(r, "load", "outside"));
			check_true(total_samples(r, "outside") >= 3, shown(r));
			check_eq(total_samples(r, "inside"), nested_samples(r, "load", "inside"));
		});

		test("sections_nest_and_an_outer_one_stopped_leaves_the_inner_one", [this]() {
			auto e = marker_engine();
			if (!samples(*e)) { return; }
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int both(int n) { return spin(n); }
				int inner_only(int n) { return spin(n); }
				int work() {
					auto outer = profile::scoped("outer");
					auto inner = profile::scoped("inner");
					int a = both(3 * 1024 + 5);
					outer.stop();
					return a + inner_only(3 * 1024 + 5);
				}
				work();
			)");
			check_true(path_samples(r, {"work", "outer", "inner", "both", "spin"}) >= 2, shown(r));
			check_true(path_samples(r, {"work", "inner", "inner_only", "spin"}) >= 2, shown(r));
			check_eq(uint64_t(0), nested_samples(r, "outer", "inner_only"));
		});

		test("a_raise_closes_the_section", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int risky(int n) {
					auto s = profile::scoped("risky");
					if (n > 0) { throw "no"; }
					return n;
				}
				int after(int n) { return spin(n); }
				int caught = 0;
				for (int i = 0; i < 3; ++i) {
					try { risky(1); } catch (e) { caught += 1; }
				}
				after(4 * 1024 + 3);
			)");
			check_eq(uint64_t(3), entries(r, "risky"));
			if (samples(*e)) {
				check_eq(uint64_t(0), nested_samples(r, "risky", "after"));
				check_true(total_samples(r, "after") >= 3, shown(r));
			}
		});

		test("a_suspended_coroutine_s_section_is_off_the_stack_and_its_stopwatch_runs", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int waiting(int n) { return spin(n); }
				int before(int n) { return spin(n); }
				int after(int n) { return spin(n); }
				coroutine int gen() {
					auto s = profile::scoped("co");
					int a = before(2 * 1024 + 3);
					yield a;
					int b = after(2 * 1024 + 3);
					return b;
				}
				int drive() {
					auto c = gen();
					int t = c.next();
					{
						auto w = profile::scoped("during");
						t += waiting(6 * 1024 + 3);
					}
					t += c.next();
					return t;
				}
				drive();
			)");
			check_eq(uint64_t(1), entries(r, "co"));
			check_eq(uint64_t(1), entries(r, "during"));
			if (samples(*e)) {
				check_true(nested_samples(r, "co", "before") >= 1, shown(r));
				check_true(nested_samples(r, "co", "after") >= 1, shown(r));
				check_eq(total_samples(r, "after"), nested_samples(r, "co", "after"));
				check_eq(uint64_t(0), nested_samples(r, "co", "waiting"));
				check_true(nested_samples(r, "during", "waiting") >= 5, shown(r));
				// the stopwatch covers the suspend: it began before `during` opened and stopped after it closed
				check_true(section_named(r, "co")->wall_ns >= section_named(r, "during")->wall_ns, shown(r));
			}
		});

		test("a_typed_section_is_the_one_its_copies_share_and_ends_with_the_last", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int inside(int n) { return spin(n); }
				int outside(int n) { return spin(n); }
				int later(int n) { return spin(n); }
				void pause(profile::section s) { s.stop(); }
				void resume(profile::section s) { s.start(); }
				int work() {
					int x = 0;
					{
						profile::section a = profile::scoped("typed");
						{ profile::section b = a; }
						x += inside(3 * 1024 + 5);
						pause(a);
						x += outside(3 * 1024 + 5);
						resume(a);
						x += inside(3 * 1024 + 5);
					}
					profile::section s;
					s = profile::scoped("assigned");
					x += inside(3 * 1024 + 5);
					s = profile::scoped("next");
					x += later(3 * 1024 + 5);
					return x;
				}
				work();
			)");
			check_eq(uint64_t(1), entries(r, "typed"));
			check_eq(uint64_t(1), entries(r, "assigned"));
			check_eq(uint64_t(1), entries(r, "next"));
			if (samples(*e)) {
				check_true(nested_samples(r, "typed", "inside") >= 4, shown(r));
				check_eq(uint64_t(0), nested_samples(r, "typed", "outside"));
				check_eq(uint64_t(0), nested_samples(r, "typed", "later"));
				check_true(nested_samples(r, "assigned", "inside") >= 2, shown(r));
				check_eq(uint64_t(0), nested_samples(r, "assigned", "later"));
				check_true(nested_samples(r, "next", "later") >= 2, shown(r));
			}
		});

		test("a_typed_section_s_stopwatch_runs_across_a_suspend", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				int waiting(int n) { return spin(n); }
				coroutine int gen() {
					profile::section s = profile::scoped("co");
					yield 1;
					return 2;
				}
				int drive() {
					auto c = gen();
					int t = c.next();
					{
						profile::section w = profile::scoped("during");
						t += waiting(6 * 1024 + 3);
					}
					t += c.next();
					return t;
				}
				drive();
			)");
			check_eq(uint64_t(1), entries(r, "co"));
			if (samples(*e)) {
				check_eq(uint64_t(0), nested_samples(r, "co", "waiting"));
				check_true(section_named(r, "co")->wall_ns >= section_named(r, "during")->wall_ns, shown(r));
			}
		});

		test("a_section_is_no_class_a_handle_or_a_condition", [this]() {
			auto e = marker_engine();
			const std::vector<std::pair<std::string, std::string>> refused = {
				{"shared_ptr<profile::section> s = profile::scoped(\"x\");", "profile::section is no class for a shared_ptr: a section already shares, every copy of it is the same section"},
				{"weak_ptr<profile::section> w;", "profile::section is no class for a weak_ptr: a section already shares, every copy of it is the same section"},
				{"auto p = make_shared<profile::section>();", "profile::section is no class for make_shared: a section already shares, every copy of it is the same section"},
				{"class Other : profile::section { int v = 1; }", "profile::section is a builtin type: no class derives from it"},
				{"namespace profile { class section { int v = 1; } }", "cannot declare class 'profile::section': profile::section is a builtin type"},
				{"auto s = profile::scoped(\"x\"); if (s) { print(1); }", "a profile::section is not a condition"},
				{"auto s = profile::scoped(\"x\"); s.resume();", "profile::section has no member 'resume'"},
				{"profile::section s = profile::scoped(\"x\"); s.stop(1);", "'profile::section.stop' expects 0 argument(s), got 1"},
				{"var s = profile::scoped(\"x\"); s.resume();", "profile::section has no member 'resume'"},
				{"var s = profile::scoped(\"x\"); s.start(2);", "start() takes no arguments"},
				{"var s = profile::scoped(\"x\"); if (s) { print(1); }", "a profile::section is not a condition"},
				{"var s = profile::scoped(\"x\"); s();", "Cannot call 's': it is a profile::section, not a function"},
			};
			for (const auto& [script, text] : refused) {
				const std::string got = outcome(*e, script);
				check_true(got.rfind("error", 0) == 0 && got.find(text) != std::string::npos, script + "\n" + got);
			}
			check_throws([&]() { auto other = make_engine(); held_value kept = e->execute("var s = profile::scoped(\"x\"); s;"); script_value moved = other->make_value(kept.value()); }, "a section crosses no engine");
		});

		test("a_handle_that_outlives_its_function_is_off_the_stack", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, std::string(k_spin) + R"(
				var make() { return profile::scoped("kept"); }
				int later(int n) { return spin(n); }
				int hold() {
					auto h = make();
					int a = later(4 * 1024 + 3);
					h.stop();
					return a;
				}
				hold();
			)");
			check_eq(uint64_t(1), entries(r, "kept"));
			if (samples(*e)) {
				check_eq(uint64_t(0), nested_samples(r, "kept", "later"));
				check_true(total_samples(r, "later") >= 3, shown(r));
			}
		});

		test("a_section_open_across_the_switch_is_inert", [this]() {
			auto e = marker_engine();
			engine* raw = e.get();
			e->add_function("profiling", [raw](bool on) { raw->profile(on); });
			const std::string text = outcome(*e, std::string(k_spin) + R"(
				int work() {
					auto before = profile::scoped("before");
					profiling(true);
					auto during = profile::scoped("during");
					profile::count("seen");
					int a = spin(2 * 1024 + 3);
					profiling(false);
					during.stop();
					during.start();
					before.stop();
					profile::count("seen");
					return a;
				}
				work();
			)");
			check_true(text.rfind("error", 0) != 0, text);
			const profile_report r = e->profile_report();
			check_eq(uint64_t(0), entries(r, "before"));
			check_eq(uint64_t(1), entries(r, "during"));
			check_eq(int64_t(1), counter(r, "seen"));
		});

		test("a_dropped_section_is_a_load_error", [this]() {
			auto e = marker_engine();
			const std::string text = outcome(*e, R"(
				int f() {
					profile::scoped("lost");
					return 1;
				}
				f();
			)");
			check_true(text.rfind("error", 0) == 0, text);
			check_true(text.find("profile::scoped") != std::string::npos, text);
		});

		test("a_marker_s_arguments_are_checked_whether_or_not_the_host_profiles", [this]() {
			for (const bool on : {false, true}) {
				auto e = marker_engine();
				if (on) { e->profile(true); }
				check_eq(std::string("error: profile::count expects a string name"), outcome(*e, "var n = 5; profile::count(n);").substr(0, 43));
				check_true(outcome(*e, "var n = 1.5; profile::count(\"x\", n);").find("profile::count expects an int for n") != std::string::npos);
				check_true(outcome(*e, "var n = 5; auto s = profile::scoped(n);").find("profile::scoped expects a string name") != std::string::npos);
				check_true(outcome(*e, "var f = profile::count; f();").find("profile::count expects 1 or 2 arguments (name, [n])") != std::string::npos);
				check_true(outcome(*e, "var f = profile::scoped; auto s = f(\"a\", \"b\");").find("profile::scoped expects exactly 1 argument (name)") != std::string::npos);
			}
		});

		test("a_marker_called_through_a_value_counts", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				var tally = profile::count;
				tally("via");
				tally("via", 4);
				var open = profile::scoped;
				auto s = open("valued");
				utf8_string wide = utf8_string("café");
				profile::count(wide);
			)");
			check_eq(int64_t(5), counter(r, "via"));
			check_eq(uint64_t(1), entries(r, "valued"));
			check_eq(int64_t(1), counter(r, "caf\xC3\xA9"));
		});

		test("a_script_s_own_profile_namespace_is_found_first", [this]() {
			auto e = marker_engine();
			e->profile(true);
			// the site runs the library's marker, then a later unit declares a count of its own: the same site calls it
			check_eq(std::string("1"), outcome(*e, "int tally() { profile::count(\"mine\"); return 1; } tally();"));
			check_eq(std::string("7"), outcome(*e, "int calls = 0; namespace profile { void count(string name) { calls += 7; } } tally(); calls;"));
			check_eq(std::string("14"), outcome(*e, "tally(); calls;"));
			e->profile(false);
			check_eq(int64_t(1), counter(e->profile_report(), "mine"));
		});

		test("marker_names_are_capped_and_cut", [this]() {
			auto e = marker_engine();
			const profile_report r = profiled(*e, R"(
				for (int i = 0; i < 4200; ++i) {
					profile::count("n" + to_string(i));
				}
				string long_name = "";
				for (int i = 0; i < 100; ++i) { long_name += "abcdefghij"; }
				profile::count(long_name);
			)");
			check_true(r.counters().size() <= detail::k_profile_name_cap + 1, std::to_string(r.counters().size()));
			check_eq(int64_t(4200 + 1 - static_cast<int64_t>(detail::k_profile_name_cap)), counter(r, "[other]"));
			size_t longest = 0;
			for (const profile_counter& c : r.counters()) { longest = std::max(longest, c.name.size()); }
			check_true(longest <= detail::k_profile_marker_name_bytes, std::to_string(longest));
			detail::profile_state state;
			state.count(std::string(255, 'a') + "\xC3\xA9", 1);
			check_eq(size_t(255), state.counters[0].name.size());   // cut at a character's start
			for (size_t i = 0; i < detail::k_profile_name_cap + 5; ++i) { state.section_named("s" + std::to_string(i)); }
			check_true(state.sections.size() <= detail::k_profile_name_cap + 1);
			check_eq(std::string("[other]"), state.sections.back().name);
		});

		test("a_parallel_body_s_markers_sum_over_its_workers", [this]() {
			for (const int workers : {1, 4}) {
				auto e = marker_engine();
				e->parallel_thread_count(static_cast<size_t>(workers));
				const profile_report r = profiled(*e, R"(
					array<int> values = [];
					for (int i = 0; i < 400; ++i) { values.push(i); }
					int step(int x) {
						auto s = profile::scoped("step");
						s.stop();
						s.start();
						profile::count("steps");
						profile::count("sum", x);
						return x + 1;
					}
					var out = parallel_transform(values, step);
				)");
				check_eq(int64_t(400), counter(r, "steps"));
				check_eq(int64_t(399 * 400 / 2), counter(r, "sum"));
				check_eq(uint64_t(400), entries(r, "step"));
			}
		});

		test("a_section_a_parallel_body_returns_ends_with_the_region", [this]() {
			for (const bool on : {false, true}) {
				auto e = marker_engine();
				e->parallel_thread_count(2);
				if (on) { e->profile(true); }
				const std::string text = outcome(*e, R"(
					array<int> values = [1, 2, 3, 4, 5, 6, 7, 8];
					var kept = parallel_transform(values, [](int x) { return profile::scoped("escaped"); });
					for (int i = 0; i < kept.size(); ++i) { kept[i].stop(); kept[i].start(); }
					kept.size();
				)");
				check_eq(std::string("8"), text);
				if (on) {
					e->profile(false);
					check_eq(uint64_t(8), entries(e->profile_report(), "escaped"));
				}
			}
		});

		test("a_step_budget_s_program_is_the_same_with_markers_profiled", [this]() {
			const std::string script = std::string(k_spin) + R"(
				int total = 0;
				for (int r = 0; r < 100; ++r) {
					auto s = profile::scoped("round");
					profile::count("rounds");
					total += spin(500);
				}
				total;
			)";
			auto plain = marker_engine();
			plain->execution_step_budget(30);
			const std::string plain_text = outcome(*plain, script);
			auto marked = marker_engine();
			marked->execution_step_budget(30);
			marked->profile(true);
			const std::string marked_text = outcome(*marked, script);
			marked->profile(false);
			check_eq(plain_text, marked_text);
			check_true(plain_text.rfind("error", 0) == 0, plain_text);
			check_eq(static_cast<int64_t>(entries(marked->profile_report(), "round")), counter(marked->profile_report(), "rounds"));
		});

		test("a_section_is_one_row_across_a_reload", [this]() {
			auto e = marker_engine();
			const std::string source = "int f(int x) { auto s = profile::scoped(\"same\"); return x; } f(1);";
			e->profile(true);
			e->execute(source);
			e->execute(source);
			e->profile(false);
			const profile_report r = e->profile_report();
			check_eq(size_t(1), r.sections().size());
			check_eq(uint64_t(2), entries(r, "same"));
		});

		test("a_report_taken_inside_a_section_holds_it", [this]() {
			auto e = marker_engine();
			engine* raw = e.get();
			uint64_t seen = 0;
			e->add_function("snapshot", [raw, &seen]() {
				const profile_report so_far = raw->profile_report();
				for (const profile_section& s : so_far.sections()) { seen += s.name == "open" ? s.entries : 0; }
			});
			profiled(*e, "void f() { auto s = profile::scoped(\"open\"); snapshot(); } f();");
			check_eq(uint64_t(1), seen);
		});

		test("the_report_s_marker_tables_of_a_fixed_profile", [this]() {
			detail::profile_state state;
			state.sampler = true;
			const uint32_t main = state.intern("main", "a.jai", 3, profile_kind::script);
			const uint32_t load = state.section_named("load");
			state.sections[load].entries = 2;
			state.sections[load].wall_ns = 3000000;
			const uint32_t at_main = state.child(0, main);
			const uint32_t at_load = state.child(at_main, state.sections[load].function);
			state.charge(at_main, main, 4, 1000000, false);
			state.charge(at_load, main, 5, 2500000, false);
			state.count("cache_miss", 18211);
			auto shared = std::shared_ptr<detail::profile_state>(&state, [](detail::profile_state*) {});
			const profile_report r = detail::build_profile_report({shared}, 4000000, "vm");
			check_eq(size_t(1), r.sections().size());
			check_eq(uint64_t(2500000), r.sections()[0].sampled_ns);
			const std::string text = r.text();
			check_true(text.find("   entries   wall ms  sampled ms  section\n         2       3.0         2.5  load\n") != std::string::npos, text);
			check_true(text.find("          count  counter\n         18,211  cache_miss\n") != std::string::npos, text);
			check_true(r.speedscope().find("{\"name\":\"load (section)\"}") != std::string::npos, r.speedscope());
		});
	}
};

} // namespace jai::foundry::tests

using profiler_marker_tests = jai::foundry::tests::profiler_marker_tests;
FOUNDRY_REGISTER(profiler_marker_tests)
