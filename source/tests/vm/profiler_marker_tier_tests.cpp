// A profiler marker leaves the code around it in its tier: a loop that holds profile::count or a section's declaration still runs as a
// block (no boundary, no miss), a function that holds one is still grafted into its caller, and a marker costs its own test while
// the host is not profiling. Every case holds the interpreter, the vm, the vm without proofs and the vm-reference backend to one
// result, with the host profiling and without, and the vm again under the miss lever where the build has it; counts and entries are
// exact on every backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/profile_report.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class profiler_marker_tier_tests : public suite {
public:
	profiler_marker_tier_tests() : suite("Script Profiler Marker Tiers") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	struct outcome {
		std::string text;
		profile_report report;
	};

	static outcome run(backend a_which, const std::string& a_script, bool a_profile, uint32_t a_miss_every = 0, const std::string& a_then = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		engine* raw = e.get();
		e->add_function("profiling", [raw](bool on) { raw->profile(on); });
		detail::engine_access::profile_every_poll(*e, true);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		if (a_profile) { e->profile(true); }
		try {
			result.text = e->execute(a_script).to_string();
			if (!a_then.empty()) { result.text += " | " + e->execute(a_then).to_string(); }
		} catch (const std::exception& ex) {
			result.text = std::string("throw:") + ex.what();
		}
		if (a_profile) { e->profile(false); }
		result.report = e->profile_report();
		return result;
	}

	static int64_t counter(const profile_report& a_report, const std::string& a_name) {
		for (const profile_counter& c : a_report.counters()) {
			if (c.name == a_name) { return static_cast<int64_t>(c.count); }
		}
		return -1;
	}

	static int64_t entries(const profile_report& a_report, const std::string& a_name) {
		for (const profile_section& s : a_report.sections()) {
			if (s.name == a_name) { return static_cast<int64_t>(s.entries); }
		}
		return -1;
	}

	struct expected_marker {
		std::string name;
		int64_t value;
		bool section;
	};

	// One result on every backend, profiled or not; profiled, every marker's exact value on every backend. With `block`, the vm
	// runs the script's loops as blocks without a boundary or a miss, profiled or not
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::vector<expected_marker>& a_markers, const std::string& a_what,
	                     const std::string& a_then = {}) {
		for (const bool profiled : {false, true}) {
			const std::string tag = a_what + (profiled ? " (profiled" : " (not profiled");
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				const outcome got = run(which, a_script, profiled, 0, a_then);
				const std::string where = tag + ", backend " + std::to_string(static_cast<int>(which)) + ")";
				check_eq(a_expected, got.text, where);
				for (const expected_marker& m : a_markers) {
					check_eq(profiled ? m.value : int64_t(-1), m.section ? entries(got.report, m.name) : counter(got.report, m.name), where + " " + m.name);
				}
			}
			if (engine::miss_injection_available()) {
				for (const uint32_t every : {1u, 2u, 3u, 5u, 7u}) {
					const outcome got = run(backend::vm, a_script, profiled, every, a_then);
					const std::string where = tag + ", a miss every " + std::to_string(every) + ")";
					check_eq(a_expected, got.text, where);
					for (const expected_marker& m : a_markers) {
						check_eq(profiled ? m.value : int64_t(-1), m.section ? entries(got.report, m.name) : counter(got.report, m.name), where + " " + m.name);
					}
				}
			}
		}
	}

	void forge_tests() override {
		test("a_count_in_a_loop_leaves_the_loop_a_block", [this]() {
			same_everywhere(R"(
				int run(int n) {
					var s = 1;
					var i = 0;
					while (i < n) { s = (s * 31 + i) % 1000003; i = i + 1; profile::count("steps"); }
					return s;
				}
				run(3000);
			)", "876136", {{"steps", 3000, false}}, "a count at a while loop's end");
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) { profile::count("head"); s = (s * 31 + i) % 1000003; if (s % 2 == 0) { profile::count("even"); } }
					return s;
				}
				run(3000);
			)", "876136", {{"head", 3000, false}, {"even", 1480, false}}, "a count at a for loop's head and in a branch");
		});

		test("a_count_s_n_is_read_where_the_block_holds_it", [this]() {
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						s = (s * 31 + i) % 1000003;
						int low = s % 4;
						profile::count("fixed", 3);
						profile::count("low", low);
						profile::count("index", i);
					}
					return s;
				}
				run(2000);
			)", "418372", {{"fixed", 6000, false}, {"low", 3037, false}, {"index", 1999000, false}}, "n a literal, a local the body declares, the loop's index");
			// an expression lands in a compiler temp the row reads, a var's cell is tested for an int
			same_everywhere(R"(
				int twice(int x) { return x * 2; }
				int run(int n) {
					int s = 1;
					var loose = 2;
					for (int i = 0; i < n; ++i) {
						s = (s * 31 + i) % 1000003;
						profile::count("computed", s % 3 + 1);
						profile::count("held", loose);
					}
					return s;
				}
				run(500);
			)", "718330", {{"computed", 1029, false}, {"held", 1000, false}}, "n an expression, n a var");
		});

		test("a_name_that_is_no_literal_is_read_where_the_block_holds_it", [this]() {
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					string named = "named";
					for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; profile::count(named); }
					return s;
				}
				run(301);
			)", "578416", {{"named", 301, false}}, "a name in a local");
			// a name computed lands in a temp the row reads; a block does not move string constants into a cell, so the ternary's arms miss as
			// they do in any statement, and the counts are the general form's
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) { s = (s * 31 + i) % 1000003; profile::count(i % 2 == 0 ? "even" : "odd"); }
					return s;
				}
				run(301);
			)", "578416", {{"even", 151, false}, {"odd", 150, false}}, "a name computed");
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					string named = "phase";
					for (int i = 0; i < n; ++i) { auto m = profile::scoped(named); s = (s * 31 + i) % 1000003; }
					return s;
				}
				run(301);
			)", "578416", {{"phase", 301, true}}, "a section named by a local");
			const std::string script = R"(
				int run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { var named = i < 30 ? "early" : 5; s = s + i; profile::count(named); }
					return s;
				}
				run(100);
			)";
			for (const bool profiled : {false, true}) {
				const std::string reference = run(backend::interpreter, script, profiled).text;
				check_true(reference.find("profile::count expects a string name") != std::string::npos, reference);
				for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					const outcome got = run(which, script, profiled);
					check_eq(reference, got.text);
					check_eq(profiled ? int64_t(30) : int64_t(-1), counter(got.report, "early"));
				}
			}
		});

		test("a_count_s_n_that_is_no_int_raises_where_it_stands", [this]() {
			// in a frame the loop does not run as a block: n a var local and n a computed value, each the call's error at its line
			const std::string script = R"(
				int run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						var by = 1; if (i >= 40) { by = 1.5; }
						s = s + i;
						if (i < 50) { profile::count("held", by); } else { profile::count("computed", i < 60 ? 2 : "two"); }
						if (i == 0) { run(0); }
					}
					return s;
				}
				run(100);
			)";
			for (const bool profiled : {false, true}) {
				const std::string reference = run(backend::interpreter, script, profiled).text;
				check_true(reference.find("profile::count expects an int for n") != std::string::npos, reference);
				for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					const outcome got = run(which, script, profiled);
					check_eq(reference, got.text);
					check_eq(profiled ? int64_t(40) : int64_t(-1), counter(got.report, "held"));
				}
			}
		});

		test("a_switch_a_host_call_moves_inside_the_loop_counts_from_where_it_moved", [this]() {
			// off, a quiet count is a jump in its block; the host's switch rewrites it where the loop stands, so the pass that moves it counts
			// what follows the call
			const std::string script = R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						profile::count("before");
						if (i == 100) { profiling(true); }
						if (i == 200) { profiling(false); }
						s = (s * 31 + i) % 1000003;
						profile::count("after", 2);
						auto m = profile::scoped("pass");
					}
					return s;
				}
				run(300);
			)";
			for (const bool profiled : {false, true}) {
				for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					const outcome got = run(which, script, profiled);
					const std::string where = std::string(profiled ? "profiled" : "not profiled") + ", backend " + std::to_string(static_cast<int>(which));
					check_eq(std::string("438005"), got.text, where);
					check_eq(int64_t(100), counter(got.report, "before"), where);
					check_eq(int64_t(200), counter(got.report, "after"), where);
					check_eq(int64_t(100), entries(got.report, "pass"), where);
				}
			}
		});

		test("a_count_whose_n_is_no_int_raises_from_inside_a_block", [this]() {
			const std::string script = R"(
				int run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						var by = 1; if (i >= 40) { by = 1.5; }
						s = s + i;
						profile::count("odd", by);
					}
					return s;
				}
				run(100);
			)";
			for (const bool profiled : {false, true}) {
				const std::string reference = run(backend::interpreter, script, profiled).text;
				check_true(reference.find("profile::count expects an int for n") != std::string::npos, reference);
				for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					const outcome got = run(which, script, profiled);
					check_eq(reference, got.text);
					check_eq(profiled ? int64_t(40) : int64_t(-1), counter(got.report, "odd"));
				}
			}
		});

		test("a_function_that_holds_a_count_is_grafted", [this]() {
			const std::string script = R"(
				class Acc {
					int total = 0;
					void step(int x) { profile::count("steps"); total = (total * 31 + x) % 1000003; }
				}
				int leaf(int x) { profile::count("leaves", 2); return (x * 31 + 7) % 1000003; }
				int run(int n) {
					Acc a;
					int s = 1;
					for (int i = 0; i < n; ++i) { a.step(i); s = leaf(s + i); }
					return a.total + s;
				}
				run(3000);
			)";
			same_everywhere(script, "1068566", {{"steps", 3000, false}, {"leaves", 6000, false}}, "a method and a function, each holding a count, called from a loop");
		});

		test("a_section_s_declaration_leaves_the_loop_a_block", [this]() {
			same_everywhere(R"(
				int run(int n) {
					var s = 1;
					var i = 0;
					while (i < n) { auto m = profile::scoped("step"); s = (s * 31 + i) % 1000003; i = i + 1; }
					return s;
				}
				run(3000);
			)", "876136", {{"step", 3000, true}}, "an auto section a pass");
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						var outer = profile::scoped("outer");
						s = (s * 31 + i) % 1000003;
						if (s % 2 == 0) {
							auto inner = profile::scoped("inner");
							s = s + 1;
						}
					}
					return s;
				}
				run(2000);
			)", "364045", {{"outer", 2000, true}, {"inner", 1010, true}}, "a var section a pass and an auto one in a branch");
		});

		test("a_typed_section_s_declaration_leaves_the_loop_a_block", [this]() {
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						profile::section m = profile::scoped("step");
						s = (s * 31 + i) % 1000003;
					}
					return s;
				}
				run(3000);
			)", "876136", {{"step", 3000, true}}, "a profile::section declared a pass");
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						profile::section outer = profile::scoped("outer");
						s = (s * 31 + i) % 1000003;
						if (s % 2 == 0) {
							profile::section inner = profile::scoped("inner");
							s = s + 1;
						}
					}
					return s;
				}
				run(2000);
			)", "364045", {{"outer", 2000, true}, {"inner", 1010, true}}, "profile::section declared a pass and in a branch");
		});

		test("typed_sections_assigned_passed_returned_and_held_in_fields", [this]() {
			// every form a value of the type takes: a default declaration then an assignment, a parameter, a return, a field, a copy; the
			// copies share one section, which is entered once
			same_everywhere(R"(
				class Holder { profile::section held; }
				profile::section open(string name) { return profile::scoped(name); }
				void pause(profile::section s) { s.stop(); }
				void resume(profile::section& s) { s.start(); }
				int run(int n) {
					int s = 1;
					profile::section later;
					later.stop();
					Holder h;
					for (int i = 0; i < n; ++i) {
						later = profile::scoped("assigned");
						profile::section r = open("returned");
						pause(r);
						resume(r);
						h.held = r;
						Holder copy = h;
						profile::section shared = copy.held;
						s = (s * 31 + i) % 1000003;
					}
					return s;
				}
				run(400);
			)", "432153", {{"assigned", 400, true}, {"returned", 400, true}}, "assigned, passed, returned, held");
		});

		test("a_typed_section_in_a_coroutine_and_in_a_parallel_body", [this]() {
			same_everywhere(R"(
				coroutine int ticks(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						profile::section m = profile::scoped("tick");
						s = (s * 31 + i) % 1000003;
						if (i % 50 == 49) { yield s; }
					}
					return s;
				}
				int total = 0;
				auto c = ticks(200);
				for (int k = 0; k < 5; ++k) { total = total + c.next(); }
				total;
			)", "3316659", {{"tick", 200, true}}, "a coroutine's typed section");
			same_everywhere(R"(
				array<int> data = [1, 2, 3, 4, 5, 6, 7, 8];
				profile::section opened(int x) { return profile::scoped("escaped"); }
				array<int> sums = parallel_transform(data, (int x) => {
					int s = x;
					for (int i = 0; i < 100; ++i) { profile::section m = profile::scoped("body"); s = (s * 31 + i) % 1000003; }
					return s;
				});
				var kept = parallel_transform(data, opened);
				for (int i = 0; i < kept.size(); ++i) { profile::section k = kept[i]; k.stop(); k.start(); }
				int total = 0;
				for (int v : sums) { total = total + v; }
				total + kept.size();
			)", "4626286", {{"body", 800, true}, {"escaped", 8, true}}, "a parallel body's typed section and one it returns");
		});

		test("a_section_value_is_its_kind", [this]() {
			// identity: copies are one section; off every section is the one inert section, profiling each scoped() is its own
			const std::string script = R"(
				string kinds() {
					auto a = profile::scoped("a");
					auto b = a;
					profile::section c = profile::scoped("c");
					map<var, int> m;
					m[a] = 1;
					m[b] = 2;
					m[c] = 3;
					array<var> both = [a, c];
					return to_string(a == b) + " " + to_string(a == c) + " " + to_string(m.size()) + " " + to_string(a) + " " + to_string(both) + " " +
					       to_json(a) + " " + reflect::type_of(c);
				}
				kinds();
			)";
			for (const bool profiled : {false, true}) {
				const std::string expected = profiled ? "true false 2 <profile::section> [<profile::section>, <profile::section>] null profile::section"
				                                      : "true true 1 <profile::section> [<profile::section>, <profile::section>] null profile::section";
				for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					check_eq(expected, run(which, script, profiled).text, std::to_string(static_cast<int>(which)));
				}
			}
		});

		test("a_function_that_holds_a_section_is_grafted", [this]() {
			const std::string script = R"(
				class Acc {
					int total = 0;
					void step(int x) { auto m = profile::scoped("step"); total = (total * 31 + x) % 1000003; }
				}
				int run(int n) {
					Acc a;
					for (int i = 0; i < n; ++i) { a.step(i); }
					return a.total;
				}
				run(3000);
			)";
			same_everywhere(script, "220629", {{"step", 3000, true}}, "a method holding a section, called from a loop");
		});

		test("sections_ended_by_break_and_continue_leave_the_loop_a_block", [this]() {
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					int i = 0;
					while (i < n) {
						auto outer = profile::scoped("outer");
						i = i + 1;
						s = (s * 31 + i) % 1000003;
						if (s % 3 == 0) { continue; }
						auto inner = profile::scoped("inner");
						if (s % 1000 == 7) { break; }
						s = s + 1;
					}
					return s * 10000 + i;
				}
				run(3000);
			)", "9030072601", {{"outer", 2601, true}, {"inner", 1713, true}}, "sections ended by continue and break");
		});

		test("a_section_in_a_block_stops_starts_and_is_copied", [this]() {
			// the section's methods and a copy that outlives the pass are the general form's: the results and the entries hold
			same_everywhere(R"(
				int run(int n) {
					int s = 1;
					array<var> kept;
					for (int i = 0; i < n; ++i) {
						auto m = profile::scoped("pass");
						s = (s * 31 + i) % 1000003;
						if (i % 100 == 0) { m.stop(); m.start(); kept.push(m); }
					}
					return s + kept.size();
				}
				run(1000);
			)", "737317", {{"pass", 1000, true}}, "stop, start and a kept copy");
		});

		test("a_section_s_type_is_the_same_landed_and_declared", [this]() {
			const std::string script = R"(
				string kinds() {
					auto a = profile::scoped("a");
					var v = profile::scoped("v");
					auto copy = a;
					var held = v;
					return reflect::type_of(a) + " " + reflect::type_of(v) + " " + reflect::type_of(copy) + " " + reflect::type_of(held) + " " + to_string(a == copy) + " " + to_string(v == held);
				}
				kinds();
			)";
			const std::string reference = run(backend::interpreter, script, false).text;
			check_true(reference.find("profile::section") != std::string::npos && reference.find("true true") != std::string::npos, reference);
			for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) { check_eq(reference, run(which, script, false).text); }
		});

		test("a_marker_bound_again_is_the_call_from_a_block_and_from_a_graft", [this]() {
			// the loop compiled against the library's entries; a later unit declares its own into the namespace, and the same sites call them
			const std::string first = R"(
				class Acc {
					int total = 0;
					void step(int x) { profile::count("steps"); total = (total * 31 + x) % 1000003; }
				}
				int run(int n) {
					Acc a;
					int s = 1;
					for (int i = 0; i < n; ++i) { a.step(i); s = (s * 31 + i) % 1000003; profile::count("passes", 2); }
					return a.total + s;
				}
				run(300);
			)";
			const std::string then = R"(
				int calls = 0;
				namespace profile { void count(string name, int by = 1) { calls += by; } }
				int after = run(300);
				to_string(after) + " " + to_string(calls);
			)";
			for (const bool profiled : {false, true}) {
				const std::string reference = run(backend::interpreter, first, profiled, 0, then).text;
				check_eq(std::string("1168783 | 1168783 900"), reference);
				for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					const outcome got = run(which, first, profiled, 0, then);
					check_eq(reference, got.text);
					check_eq(profiled ? int64_t(300) : int64_t(-1), counter(got.report, "steps"));
					check_eq(profiled ? int64_t(600) : int64_t(-1), counter(got.report, "passes"));
				}
				if (engine::miss_injection_available()) {
					for (const uint32_t every : {1u, 3u}) { check_eq(reference, run(backend::vm, first, profiled, every, then).text); }
				}
			}
		});

		test("a_marker_bound_again_raises_with_the_grafted_function_s_frame", [this]() {
			// the method is copied into the loop that calls it; its marker, bound again, raises and the trace names the method
			const std::string first = R"(
				class Acc {
					int total = 0;
					void step(int x) { profile::count("steps"); total = (total * 31 + x) % 1000003; }
				}
				int run(int n) {
					Acc a;
					var held = [1, 2];
					for (int i = 0; i < n; ++i) { a.step(i); held.push(i); }
					return a.total;
				}
				run(30);
			)";
			const std::string then = R"(
				namespace profile { void count(string name) { if (name == "steps") { array<int> none; none[3] = 1; } } }
				run(30);
			)";
			for (const bool profiled : {false, true}) {
				const std::string reference = run(backend::interpreter, first, profiled, 0, then).text;
				check_eq(std::string("throw:Array index 3 out of bounds for array of size 0"), reference);
				for (const backend which : {backend::vm, backend::vm_no_proofs, backend::vm_reference}) { check_eq(reference, run(which, first, profiled, 0, then).text); }
				if (engine::miss_injection_available()) {
					for (const uint32_t every : {1u, 3u}) { check_eq(reference, run(backend::vm, first, profiled, every, then).text); }
				}
			}
		});

		test("a_section_in_a_coroutine_s_loop_and_in_a_parallel_body_s_loop", [this]() {
			same_everywhere(R"(
				coroutine int ticks(int n) {
					int s = 1;
					for (int i = 0; i < n; ++i) {
						auto m = profile::scoped("tick");
						s = (s * 31 + i) % 1000003;
						profile::count("ticks");
						if (i % 50 == 49) { yield s; }
					}
					return s;
				}
				int total = 0;
				auto c = ticks(200);
				for (int k = 0; k < 5; ++k) { total = total + c.next(); }
				total;
			)", "3316659", {{"tick", 200, true}, {"ticks", 200, false}}, "a coroutine's loop");
			same_everywhere(R"(
				array<int> data = [1, 2, 3, 4, 5, 6, 7, 8];
				array<int> sums = parallel_transform(data, (int x) => {
					int s = x;
					for (int i = 0; i < 100; ++i) { auto m = profile::scoped("body"); s = (s * 31 + i) % 1000003; profile::count("turns"); }
					return s;
				});
				int total = 0;
				for (int v : sums) { total = total + v; }
				total;
			)", "4626278", {{"body", 800, true}, {"turns", 800, false}}, "a parallel body's loop");
		});
	}
};

} // namespace jai::foundry::tests

using profiler_marker_tier_tests = jai::foundry::tests::profiler_marker_tier_tests;
FOUNDRY_REGISTER(profiler_marker_tier_tests)
