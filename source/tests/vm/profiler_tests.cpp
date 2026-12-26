// The script profiler (engine::profile, core/profile_report.hpp). Samples are deterministic under engine_access::profile_every_poll:
// every due poll is a sample of weight 1 with no jitter, and due polls are a fact of the program and the backend (the one
// execution_step_budget counts). The vm samples; the interpreter accepts the switch and takes none. Host calls are counted exactly.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/profile_report.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/detail/host_time.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

struct profiler_probe {
	int64_t hits = 0;
	int64_t hit(int64_t by) { hits += by; return hits; }
};

// The counted work: under profile_every_poll the profiler reads its stretches off host_tick_skew, which nothing but a read of unit moves. A property's
// read is its reader's time, so it stands for straight code; a host function's call would be a row of its own
struct profiler_meter {
	engine* host = nullptr;
	script_int unit() const { return static_cast<script_int>(++detail::engine_access::execution_limits(*host).host_tick_skew & 1u); }
};

class profiler_tests : public suite {
public:
	profiler_tests() : suite("Script Profiler") {}

	static std::shared_ptr<engine> profiling_engine(bool vm = true) {
		auto e = make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->execution_budget(0.0);
		detail::engine_access::profile_every_poll(*e, true);
		return e;
	}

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
			result += path + " : " + std::to_string(n.samples) + " samples, " + std::to_string(n.self_ns) + " ns\n";
		}
		return result;
	}

	// the samples of outer(passes) and the functions it calls, none of them copied into its caller's words
	static profile_report metered(const std::string& functions, int passes = 40000) {
		auto e = profiling_engine();
		e->inline_word_cutoff(0);
		dynamic_binder<profiler_meter>(*e, "Meter").property("unit", &profiler_meter::unit, nullptr).build();
		e->add_global("m", profiler_meter{e.get()});
		return profiled(*e, functions + "\nouter(" + std::to_string(passes) + ");");
	}

	// the samples whose innermost row is the function named so
	static uint64_t self_samples(const profile_report& r, const std::string& name) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			if (r.functions()[r.tree()[i].function].name == name) { result += r.tree()[i].samples; }
		}
		return result;
	}

	// the samples with the function named so anywhere on their path
	static uint64_t total_samples(const profile_report& r, const std::string& name) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = r.tree()[at].parent) {
				if (r.functions()[r.tree()[at].function].name == name) {
					result += r.tree()[i].samples;
					break;
				}
			}
		}
		return result;
	}

	static const profile_function* function_named(const profile_report& r, const std::string& name) {
		for (const profile_function& f : r.functions()) {
			if (f.name == name) { return &f; }
		}
		return nullptr;
	}

	// a row with the path's names, outermost first, ending at the function
	static uint64_t path_samples(const profile_report& r, const std::vector<std::string>& names) {
		uint64_t result = 0;
		for (size_t i = 1; i < r.tree().size(); ++i) {
			std::vector<std::string> path;
			for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = r.tree()[at].parent) { path.insert(path.begin(), r.functions()[r.tree()[at].function].name); }
			if (path.size() >= names.size() && std::equal(names.begin(), names.end(), path.end() - static_cast<std::ptrdiff_t>(names.size()))) { result += r.tree()[i].samples; }
		}
		return result;
	}

	void forge_tests() override {
		test("a_loop_holds_a_sample_each_1024_ticks", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				int spin(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; }
					return s;
				}
				spin(10 * 1024);
			)");
			check_true(r.sampled(), shown(r));
			const uint64_t spin = self_samples(r, "spin");
			check_true(spin >= 9 && spin <= 11, shown(r));
			check_eq(r.samples(), r.sampled_ns());
		});

		test("a_short_loop_called_often_holds_its_samples", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				int body(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; }
					return s;
				}
				int total = 0;
				for (int r = 0; r < 64; ++r) { total += body(1000); }
			)");
			check_true(self_samples(r, "body") >= 55, shown(r));
			check_true(self_samples(r, "<script>") <= 8, shown(r));
		});

		// A pass is two ticks, the call and the back edge, whatever its body costs: a sample that stayed at its tick split a pass of 91 ns of the caller's
		// and 35 of the callee's about evenly. Here they are 13 reads and 5, whichever comes first
		test("a_caller_and_its_callee_share_a_pass_by_the_work_of_each", [this]() {
			const std::string five = "m.unit + m.unit + m.unit + m.unit + m.unit", thirteen = five + " + " + five + " + m.unit + m.unit + m.unit";
			for (const std::string& pass : {"s += " + thirteen + "; s += small(i);", "s += small(i); s += " + thirteen + ";"}) {
				const profile_report r = metered("int small(int x) { if (x < 0) { return small(0); } return x % 13 + " + five + "; }\n"
				                                 "int outer(int n) { int s = 0; for (int i = 0; i < n; ++i) { " + pass + " s = s % 1000003; } return s; }", 100000);
				const uint64_t outer = self_samples(r, "outer"), small = self_samples(r, "small");
				check_true(outer + small >= 180, pass + "\n" + shown(r));
				check_true(outer * 100 >= (outer + small) * 62 && outer * 100 <= (outer + small) * 82, pass + "\n" + shown(r));   // 72 of 100
			}
		});

		test("a_short_callee_holds_the_work_it_does", [this]() {
			const profile_report r = metered(R"(
				int leaf(int x) { if (x < 0) { return leaf(0); } return x % 13 + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit + m.unit; }
				int middle(int x) { if (x < 0) { return middle(0); } int a = m.unit + m.unit; int b = leaf(x); return a + b + m.unit + m.unit; }
				int outer(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + middle(i) + m.unit) % 1000003; } return s; }
			)");
			const uint64_t leaf = self_samples(r, "leaf"), middle = self_samples(r, "middle"), outer = self_samples(r, "outer");
			check_true(leaf >= 2 * middle && middle > outer, shown(r));
			check_eq(leaf, path_samples(r, {"outer", "middle", "leaf"}), shown(r));
		});

		test("a_callee_copied_with_its_vector_holds_its_own_work", [this]() {
			auto e = profiling_engine();
			dynamic_binder<profiler_meter>(*e, "Meter").property("unit", &profiler_meter::unit, nullptr).build();
			e->add_global("m", profiler_meter{e.get()});
			const profile_report r = profiled(*e, R"(
				using math::vec3; float leaf(vec3 p) { return p.x + m.unit + m.unit + m.unit + m.unit; }
				float outer(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { vec3 p = vec3(i & 7, 1.0, 2.0) * 0.5; s += leaf(p) + p.y + m.unit; } return s; }
				outer(40000);
			)");
			check_true(self_samples(r, "leaf") >= 2 * self_samples(r, "outer") && self_samples(r, "outer") > 0, shown(r));
			check_eq(self_samples(r, "leaf"), path_samples(r, {"outer", "leaf"}), shown(r));
		});

		test("a_builtin_s_callback_holds_its_own_work", [this]() {
			const profile_report r = metered(R"(
				void outer(int n) { array<int> a = []; for (int i = 0; i < n; ++i) { a.push(i); } a.for_each([](int x) { int k = x % 13 + m.unit; }); }
			)");
			check_true(path_samples(r, {"array.for_each", "<lambda>"}) >= 30, shown(r));
		});

		test("a_method_row_carries_its_class", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				class Mover {
					int x = 0;
					int run(int n) { for (int i = 0; i < n; ++i) { x = (x * 7 + i) % 10007; } return x; }
				}
				var m = Mover();
				m.run(8 * 1024);
			)");
			check_true(self_samples(r, "Mover.run") >= 6, shown(r));
		});

		test("a_lambda_row_is_placed_by_file_and_line", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				var spin = [](int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + i) % 977; } return s; };
				spin(6 * 1024);
			)");
			check_true(self_samples(r, "<lambda>") >= 4, shown(r));
			const profile_function* f = function_named(r, "<lambda>");
			check_true(f != nullptr && f->line != 0, shown(r));
		});

		test("host_functions_and_builtins_are_named_and_counted", [this]() {
			auto e = profiling_engine();
			e->add_function("work", [](script_int x) -> script_int { return x * 2; });
			const profile_report r = profiled(*e, R"(
				int s = 0;
				for (int i = 0; i < 300; ++i) { s += work(i); }
				array<int> a = [5, 3, 1];
				for (int i = 0; i < 7; ++i) { a.sort(); }
				string t = "a,b,c";
				for (int i = 0; i < 11; ++i) { s += t.split(",").size(); }
			)");
			const profile_function* work = function_named(r, "work");
			check_true(work != nullptr && work->kind == profile_kind::host, shown(r));
			if (work) { check_eq(uint64_t(300), work->calls); }
			const profile_function* sort = function_named(r, "array.sort");
			check_true(sort != nullptr && sort->kind == profile_kind::builtin, shown(r));
			if (sort) { check_eq(uint64_t(7), sort->calls); }
			const profile_function* split = function_named(r, "string.split");
			check_true(split != nullptr, shown(r));
			if (split) { check_eq(uint64_t(11), split->calls); }
		});

		test("script_a_host_call_runs_is_under_its_row", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				array<int> a = [];
				for (int i = 0; i < 4000; ++i) { a.push((i * 7919) % 4001); }
				a.sort([](int x, int y) { int k = 0; for (int j = 0; j < 8; ++j) { k += j; } return x < y; });
			)");
			check_true(path_samples(r, {"array.sort", "<lambda>"}) >= 1, shown(r));
			check_eq(uint64_t(0), path_samples(r, {"<script>", "<lambda>"}));
		});

		test("a_step_budget_keeps_the_cadence_and_the_program", [this]() {
			const std::string script = R"(
				int spin(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; } return s; }
				int total = 0;
				for (int r = 0; r < 100; ++r) { total += spin(500); }
				total;
			)";
			auto plain = profiling_engine();
			plain->execution_step_budget(30);
			std::string plain_text;
			try { plain_text = plain->execute(script).to_string(); } catch (const std::exception& ex) { plain_text = ex.what(); }
			auto profiled_engine = profiling_engine();
			profiled_engine->execution_step_budget(30);
			profiled_engine->profile(true);
			std::string profiled_text;
			try { profiled_text = profiled_engine->execute(script).to_string(); } catch (const std::exception& ex) { profiled_text = ex.what(); }
			profiled_engine->profile(false);
			check_eq(plain_text, profiled_text);
			const profile_report r = profiled_engine->profile_report();
			check_true(r.exact_cadence(), shown(r));
			check_true(r.samples() >= 25 && r.samples() <= 40, shown(r));
		});

		test("the_interpreter_accepts_the_switch_and_takes_no_samples", [this]() {
			if (!detail::interpreter_compiled()) { return; }
			auto e = profiling_engine(false);
			const profile_report r = profiled(*e, "int s = 0; for (int i = 0; i < 5000; ++i) { s += i; }");
			check_false(r.sampled());
			check_eq(std::string("interpreter"), r.backend());
			check_true(r.text().find("does not sample") != std::string::npos, r.text());
		});

		test("a_host_method_row_carries_its_class_and_its_calls", [this]() {
			auto e = profiling_engine();
			dynamic_binder<profiler_probe>(*e, "Probe").constructor<>().method("hit", &profiler_probe::hit).build();
			const profile_report r = profiled(*e, R"(
				var p = Probe();
				int s = 0;
				for (int i = 0; i < 250; ++i) { s += p.hit(1); }
			)");
			const profile_function* hit = function_named(r, "Probe.hit");
			check_true(hit != nullptr && hit->kind == profile_kind::host, shown(r));
			if (hit) { check_eq(uint64_t(250), hit->calls); }
		});

		test("a_host_call_s_own_time_is_its_row_s", [this]() {
			auto e = make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			e->execution_budget(0.0);
			engine* raw = e.get();
			// the coarse clock the profiler times host calls with runs 50 ms ahead inside each call: the row holds at least that
			e->add_function("nap", [raw]() -> script_int {
				detail::engine_access::execution_limits(*raw).host_tick_skew += static_cast<uint64_t>(50000000 / detail::k_host_tick_nanoseconds);
				return 1;
			});
			e->profile(true);
			e->execute("int s = 0; for (int i = 0; i < 3; ++i) { s += nap(); }");
			e->profile(false);
			const profile_report r = e->profile_report();
			const profile_function* nap = function_named(r, "nap");
			check_true(nap != nullptr, shown(r));
			if (nap) { check_eq(uint64_t(3), nap->calls); }
			uint64_t nap_ns = 0;
			for (size_t i = 1; i < r.tree().size(); ++i) {
				if (r.functions()[r.tree()[i].function].name == "nap") { nap_ns += r.tree()[i].self_ns; }
			}
			check_true(nap_ns >= 150000000, shown(r));
			check_true(r.text().find("nap (host)") != std::string::npos, r.text());
		});

		test("a_nested_execute_stands_under_the_host_call_that_ran_it", [this]() {
			auto e = profiling_engine();
			engine* raw = e.get();
			e->add_function("run_nested", [raw]() -> script_int {
				return raw->execute("int s = 0; for (int i = 0; i < 8192; ++i) { s = (s + i) % 977; } s;").as_int();
			});
			const profile_report r = profiled(*e, "run_nested();");
			check_true(path_samples(r, {"run_nested", "<script>"}) >= 6, shown(r));
		});

		test("a_coroutine_stands_above_its_resumer_and_takes_none_suspended", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				coroutine int gen(int n) {
					for (int i = 0; i < n; ++i) { int s = 0; for (int k = 0; k < 2048; ++k) { s = (s + k) % 977; } yield s; }
					return 0;
				}
				int drive() { auto c = gen(6); int t = 0; while (!c.done()) { t += c.next(); } return t; }
				drive();
			)");
			check_true(path_samples(r, {"drive", "gen"}) >= 8, shown(r));
		});

		test("a_deep_stack_keeps_its_ends", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, R"(
				int down(int d) {
					if (d == 0) { int s = 0; for (int i = 0; i < 8192; ++i) { s = (s + i) % 977; } return s; }
					return down(d - 1) + 1;
				}
				down(300);
			)");
			check_true(total_samples(r, "[...]") >= 6, shown(r));
			size_t deepest = 0;
			for (size_t i = 1; i < r.tree().size(); ++i) {
				size_t depth = 0;
				for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = r.tree()[at].parent) { ++depth; }
				deepest = std::max(deepest, depth);
			}
			check_true(deepest <= detail::k_profile_walk_outer + detail::k_profile_walk_inner + 4, shown(r));
		});

		test("a_parallel_region_s_workers_sample_under_its_caller", [this]() {
			auto e = profiling_engine();
			e->parallel_thread_count(1);
			const profile_report r = profiled(*e, R"(
				int f(int x) { int s = x; for (int i = 0; i < 4096; ++i) { s = (s * 31 + i) % 10007; } return s; }
				array<int> a = [1, 2, 3, 4, 5, 6, 7, 8];
				var out = parallel_transform(a, f);
			)");
			check_true(path_samples(r, {"[parallel worker]"}) + total_samples(r, "[parallel worker]") >= 20, shown(r));
			check_true(r.threads() >= 2, shown(r));
		});

		test("the_speedscope_document_of_a_fixed_profile", [this]() {
			auto state = std::make_shared<detail::profile_state>();
			state->sampler = true;
			state->polls = 1;
			const uint32_t main = state->intern("main", "a.jai", 3, profile_kind::script);
			const uint32_t work = state->intern("work", {}, 0, profile_kind::host);
			const uint32_t at_main = state->child(0, main);
			const uint32_t at_work = state->child(at_main, work);
			state->charge(at_main, main, 4, 300, false);
			state->charge_host(at_work, main, 5, 200);
			++state->functions[work].calls;
			const profile_report r = detail::build_profile_report({state}, 1000, "vm");
			check_eq(std::string("{\"$schema\":\"https://www.speedscope.app/file-format-schema.json\",\"exporter\":\"jaiscript\",\"name\":\"jaiscript profile\","
			                     "\"activeProfileIndex\":0,\"shared\":{\"frames\":[{\"name\":\"main\",\"file\":\"a.jai\",\"line\":3},{\"name\":\"work (host)\"}]},"
			                     "\"profiles\":[{\"type\":\"sampled\",\"name\":\"vm\",\"unit\":\"nanoseconds\",\"startValue\":0,\"endValue\":500,"
			                     "\"samples\":[[0],[0,1]],\"weights\":[300,200]}]}"),
			         r.speedscope());
			check_eq(uint64_t(1), r.samples());
			check_eq(uint64_t(500), r.sampled_ns());
			const std::string text = r.text();
			check_true(text.find("work (host)") != std::string::npos, text);
			check_true(text.find("main  a.jai:3") != std::string::npos, text);
			check_true(text.find("a.jai:5") != std::string::npos, text);
		});

		test("a_row_is_its_text_across_a_reload_and_a_jaibite", [this]() {
			const std::string source = "int spin(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + i) % 977; } return s; } spin(4096);";
			auto e = profiling_engine();
			e->profile(true);
			e->execute(source);
			e->execute(source);
			e->profile(false);
			const profile_report twice = e->profile_report();
			size_t rows = 0;
			for (const profile_function& f : twice.functions()) { rows += f.name == "spin" ? 1 : 0; }
			check_eq(size_t(1), rows);
			check_true(self_samples(twice, "spin") >= 6, shown(twice));
			const profile_function* from_source = function_named(twice, "spin");
			auto maker = profiling_engine();
			const std::vector<uint8_t> bytes = maker->jaibite(source).save_bytes();
			auto loader = profiling_engine();
			jai::jaibite bite = loader->jaibite_load_bytes(bytes);
			loader->profile(true);
			loader->execute(bite);
			loader->profile(false);
			const profile_report loaded = loader->profile_report();
			const profile_function* from_bite = function_named(loaded, "spin");
			check_true(from_source && from_bite, shown(loaded));
			if (from_source && from_bite) {
				check_eq(from_source->file, from_bite->file);
				check_eq(from_source->line, from_bite->line);
			}
		});

		test("sleep_is_a_row_of_its_own", [this]() {
			auto e = profiling_engine();
			const profile_report r = profiled(*e, "for (int i = 0; i < 3; ++i) { sleep(0.001); }");
			const profile_function* slept = function_named(r, "[sleep]");
			check_true(slept != nullptr && slept->kind == profile_kind::marker, shown(r));
			if (slept) { check_eq(uint64_t(3), slept->calls); }
		});

		test("a_profile_s_paths_and_names_are_capped", [this]() {
			detail::profile_state state;
			uint32_t last = 0;
			for (uint32_t i = 0; i < detail::k_profile_node_cap + 10; ++i) { last = state.child(last, state.intern("f" + std::to_string(i % 100), {}, 0, profile_kind::script)); }
			check_true(state.nodes.size() <= detail::k_profile_node_cap + 1);
			check_eq(std::string("[truncated]"), state.functions[state.nodes[last].function].name);
			detail::profile_state names;
			uint32_t other = 0;
			for (uint32_t i = 0; i < detail::k_profile_name_cap + 10; ++i) { other = names.intern("n" + std::to_string(i), {}, 0, profile_kind::script); }
			check_true(names.functions.size() <= detail::k_profile_name_cap + 1);
			check_eq(std::string("[other]"), names.functions[other].name);
		});

		test("the_switch_reads_back_and_a_new_profile_clears_the_last", [this]() {
			auto e = profiling_engine();
			check_false(e->profile());
			e->profile(true);
			check_true(e->profile());
			e->execute("int spin(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + i) % 977; } return s; } spin(4096);");
			e->profile(false);
			check_false(e->profile());
			const profile_report first = e->profile_report();
			check_true(self_samples(first, "spin") >= 2, shown(first));
			e->profile(true);
			e->execute("int other(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + i) % 977; } return s; } other(4096);");
			e->profile(false);
			const profile_report second = e->profile_report();
			check_eq(uint64_t(0), self_samples(second, "spin"));
			check_true(self_samples(second, "other") >= 2, shown(second));
			check_true(self_samples(first, "spin") >= 2, shown(first));
		});
	}
};

} // namespace jai::foundry::tests

using profiler_tests = jai::foundry::tests::profiler_tests;
FOUNDRY_REGISTER(profiler_tests)
