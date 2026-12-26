// Seeded differential-fuzz smoke suite: every CI run fuzzes a little.
// Runs a fixed range of generator seeds through the same harness as
// jaiscript_fuzz and asserts zero divergences outside the suppressions of fuzz_harness.hpp.

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>

#include "fuzz/fuzz_census.hpp"
#include "fuzz/fuzz_error_census.hpp"
#include "fuzz/fuzz_generator.hpp"
#include "fuzz/fuzz_harness.hpp"
#include "fuzz/fuzz_jaibite.hpp"
#include "fuzz/fuzz_order_band.hpp"
#include "fuzz/fuzz_zoo.hpp"

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class fuzz_smoke_tests : public suite {
public:
	fuzz_smoke_tests() : suite("Differential Fuzz Smoke") {}

	void run_seed_range(uint64_t k_first_seed, uint64_t k_seed_count, bool proofs = true, fuzz::band_mode band = fuzz::band_mode::never,
	                    fuzz::band_mode math = fuzz::band_mode::never, int lowering = 0, fuzz::band_mode call_args = fuzz::band_mode::never,
	                    fuzz::band_mode blocks = fuzz::band_mode::never) {
			constexpr double k_budget_seconds = 0.1; // budget-skips cost 2x this; keeps the suite fast

			int divergences = 0;
			std::string first_report;
			for (uint64_t seed = k_first_seed; seed < k_first_seed + k_seed_count; ++seed) {
				fuzz::program p = fuzz::generate_program(seed, 3, band, math, call_args, blocks);
				fuzz::compare_result cr = fuzz::compare_program(p, k_budget_seconds, proofs, true, 0, lowering);
				if (cr.kind != fuzz::compare_result::diverge) continue;
				if (!fuzz::match_suppression(p, cr.diff).empty()) continue;
				// Rare path: some known shapes are only recognizable minimized
				// (e.g. eval-order divergences buried in printed-output noise).
				{
					fuzz::minimize_stats stats;
					fuzz::program reduced = fuzz::minimize(p, [&](const fuzz::program& cand) {
						return fuzz::compare_program(cand, k_budget_seconds, proofs, true, 0, lowering).kind == fuzz::compare_result::diverge;
					}, stats, 150);
					fuzz::compare_result mc = fuzz::compare_program(reduced, k_budget_seconds, proofs, true, 0, lowering);
					if (mc.kind == fuzz::compare_result::diverge && !fuzz::match_suppression(reduced, mc.diff).empty())
						continue;
				}
				++divergences;
				if (first_report.empty()) {
					first_report = "fuzz seed " + std::to_string(seed) +
						" diverged (repro: jaiscript_fuzz --seed " + std::to_string(seed) +
						" --max-depth 3 --minimize" + (proofs ? "" : " --no-proofs") +
						(band == fuzz::band_mode::always ? " --element-band" : "") + (math == fuzz::band_mode::always ? " --math-band" : "") +
							(call_args == fuzz::band_mode::always ? " --call-args-band" : "") + (blocks == fuzz::band_mode::always ? " --block-shapes" : "") +
							(lowering == 1 ? " --no-lowering" : lowering == 2 ? " --lowered-interp" : "") + ")\n" + cr.diff;
				}
			}
			check_eq(0, divergences, first_report.empty() ? "no divergences" : first_report);
	}

	void forge_tests() override {
		test("jaibite_mutator_is_deterministic_and_never_a_noop", [this]() {
			// Construction only: random malformed trees belong in isolated children,
			// never in the suite process. Safe to run before the validator is fixed.
			for (uint64_t seed = 0; seed < 16; ++seed) {
				const auto first = fuzz::make_jaibite_mutant(seed, 3);
				const auto again = fuzz::make_jaibite_mutant(seed, 3);
				check_true(first.bytes != first.original, "each seed counts an actual byte mutation");
				check_true(first.original == again.original, "valid original bytes are deterministic");
				check_true(first.bytes == again.bytes, "mutant bytes are deterministic");
				check_eq(first.source_seed, again.source_seed);
				check_eq(first.offset, again.offset);
				check_eq(first.operation, again.operation);
				for (bool use_vm : { false, true }) {
					const auto valid = fuzz::load_mutant_bytes(first.original, use_vm, true);
					check_true(valid.accepted, valid.loader_error + valid.unexpected_error);
					check_true(valid.stable_bytes, "valid generator bytes round-trip without rewriting");
					check_true(valid.alive, "engine remains usable after valid load");
				}
			}
		});

		// Oracle self-test (review R8): unequal values of every representation must describe
		// differently, including typed arrays (the old as_array() view raised on them and gave
		// [1] and [2] the same error text), entries past the display cap, and deep nesting
		test("oracle_tells_unequal_values_apart", [this]() {
			auto eng = jai::foundry::make_engine();
			auto d = [&](const char* src) { return fuzz::describe_value(eng->execute(src)); };
			check_ne(d("array<int> a = [1]; a;"), d("array<int> a = [2]; a;"), "typed int arrays");
			check_ne(d("array<float> a = [1.0]; a;"), d("array<float> a = [1.5]; a;"), "typed float arrays");
			check_ne(d("array<string> a = [\"x\"]; a;"), d("array<string> a = [\"y\"]; a;"), "typed string arrays");
			check_ne(d("array<bool> a = [true]; a;"), d("array<bool> a = [false]; a;"), "typed bool arrays");
			check_ne(d("array<int> a = [1]; a;"), d("var a = [1]; a;"), "typed vs var representation");
			check_ne(d("var a = []; for (int i = 0; i < 100; i++) { a.push(i); } a;"),
			         d("var a = []; for (int i = 0; i < 100; i++) { a.push(i); } a[99] = -1; a;"), "past the display cap");
			check_ne(d("var a = 1; for (int i = 0; i < 10; i++) { a = [a]; } a;"),
			         d("var a = 2; for (int i = 0; i < 10; i++) { a = [a]; } a;"), "deep nesting");
			check_ne(d("map<string, int> m = {\"a\": 1}; m;"), d("map<string, int> m = {\"a\": 2}; m;"), "maps");
			check_eq(d("array<int> a = [1, 2]; a;"), d("array<int> b = [1, 2]; b;"), "equal typed arrays describe alike");
			check_true(d("array<int> a = [7]; a;").find("array<int>[int:7]") != std::string::npos, "typed elements are spelled out");
		});

		test("the_oracle_compares_traces_globals_and_uncatchable_errors", [this]() {
			auto one = [](const char* src) { fuzz::program p; p.segments = { src }; return fuzz::run_program(p, fuzz::run_config{}); };
			const auto raised = one("function f(int a) -> int { return a / 0; }\nf(1);");
			check_true(raised.segment_results[0].find("at f (<script>:1)") != std::string::npos, "an error result carries its frames: " + raised.segment_results[0]);
			const auto kept = one("int G = 1;\nvar H = [2];\nfunction f() -> int { return 0; }\nG = 3;\nthrow \"x\";");
			check_eq(std::string("G = int:3"), kept.segment_globals[0][0].substr(0, 9), "the globals after an uncaught raise");
			check_eq(size_t(2), kept.segment_globals[0].size(), "functions are no globals");
			const auto logged = one("class D { ~D() { int z = 0; int y = 5 / z; } }\nfunction f() -> void { D d; }\nf();");
			check_true(logged.printed.find("[script error] Division by zero") != std::string::npos, "a destructor's run-time error joins the printed text: " + logged.printed);
		});

		test("reload_band_seeds_hold", [this]() {
			// a module the program edits mid-frame (an import of the rewritten file, a reentrant execute, execute_file) with live
			// instances: the backends agree on the run, its rejections and every instance, and the runs end with a value
			using fuzz::band_mode;
			const band_mode off = band_mode::never;
			std::string failed;
			int ran = 0;
			for (uint64_t seed = 1; seed <= 24; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, off, off, off, off, off, off, off, off, off, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				if (cr.kind == fuzz::compare_result::diverge && fuzz::match_suppression(p, cr.diff).empty()) { failed += "seed " + std::to_string(seed) + ":\n" + cr.diff; }
				for (size_t i = 0; i < p.labels.size() && i < cr.interp.segment_results.size(); ++i) {
					if (p.labels[i] == "hot-reload" && cr.interp.segment_results[i].rfind("VALUE ", 0) == 0) { ++ran; }
				}
			}
			check_true(ran >= 20, "reload band segments that end with a value: " + std::to_string(ran));
			check_eq(std::string(), failed, "reload band seeds");
		});
		test("forms_band_seeds_hold", [this]() {
			// kinds x sources x forms x contexts, strings against utf8_strings of longer characters, and switches: every segment runs to
			// its end and every cell prints the text its generator computed, on all three sides
			using fuzz::band_mode;
			const band_mode off = band_mode::never;
			std::string failed;
			int ran = 0;
			for (uint64_t seed = 1; seed <= 40; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, off, off, off, off, off, off, off, off, off, off, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				if (cr.kind == fuzz::compare_result::diverge && fuzz::match_suppression(p, cr.diff).empty()) { failed += "seed " + std::to_string(seed) + ":\n" + cr.diff; }
				for (size_t i = 0; i < p.labels.size() && i < cr.interp.segment_results.size(); ++i) {
					if (p.labels[i] == fuzz::k_forms_label && cr.interp.segment_results[i].rfind("VALUE ", 0) == 0) { ++ran; }
				}
			}
			check_true(ran >= 110, "forms segments that end with a value: " + std::to_string(ran));
			check_eq(std::string(), failed, "forms band seeds");
		});
		test("a_reload_refused_where_its_enum_is_declared_keeps_the_globals_declared_before_it", [this]() {
			// seed 710029: the second edit declares the module's const plain, then retypes yrE while the driver applies | to it; the
			// declaration raises and the globals before it stand (the hot-reload page), so the loop's write of yrk is taken
			using fuzz::band_mode;
			const band_mode off = band_mode::never;
			const fuzz::program p = fuzz::generate_program(710029, 3, off, off, off, off, off, off, off, off, off, band_mode::always);
			check_true(p.joined().find("int yrk = 3;\nenum_flags yrE") != std::string::npos, "the seed still draws the edit");
			const fuzz::compare_result cr = fuzz::compare_program(p, 0);
			check_true(cr.kind == fuzz::compare_result::agree, "seed 710029: " + cr.diff);
		});
		test("no_band_mostly_ends_in_an_error", [this]() {
			// a segment that ends in an error compares only that error, not what its band was written to run (a library the fuzz engine
			// lacks, a generator's own mistake). Every band on: the main program and the reload segment keep a deliberate share of each
			// raise (an int64 edge, an index out of bounds, a finished coroutine resumed), and the generics band's failing segments fail
			using fuzz::band_mode;
			const band_mode on = band_mode::always;
			std::map<std::string, fuzz::error_census::band_errors> bands;
			for (uint64_t seed = 1; seed <= 40; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, on, on, on, on, on, on, on, on);
				fuzz::error_census::tally(p, fuzz::error_census::interpreter_run(p, 0.5), bands);
			}
			std::string failed;
			for (const auto& [label, b] : bands) {
				if (label == "generics-error") continue;
				const double limit = label == "main" || label == "reload" ? 0.25 : 0.15;
				if (fuzz::error_census::share(b) <= limit) continue;
				failed += label + ": " + std::to_string(b.errors) + " of " + std::to_string(b.segments) + " segments end in an error, e.g. " +
				          (b.texts.empty() ? std::string() : b.texts.begin()->first) + "\n";
			}
			check_true(bands.size() > 20, "every band ran");
			check_eq(std::string(), failed, "bands ending in an error");
		});
		test("compose_band_seeds_hold_with_their_twins", [this]() {
			// every program carries the compose band; each twin it admits must print what its segment prints, on the interpreter too, and
			// the program loaded from its bites must end and compile as it does fresh
			using fuzz::band_mode;
			std::string failed;
			uint64_t twins = 0, bites = 0;
			for (uint64_t seed = 900; seed < 930; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, band_mode::never, band_mode::never, band_mode::never, band_mode::never, band_mode::never,
				                                               band_mode::never, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0.5);
				if (cr.kind == fuzz::compare_result::diverge && fuzz::match_suppression(p, cr.diff).empty()) { failed += "seed " + std::to_string(seed) + ":\n" + cr.diff; }
				if (cr.kind != fuzz::compare_result::agree) continue;
				for (const auto& [name, text] : p.twins) {
					const fuzz::twin_result tr = fuzz::check_twin(p, cr, name, text, 0.5);
					++twins;
					if (tr.verdict == "not-neutral") { failed += "seed " + std::to_string(seed) + ":\n" + tr.diff; }
					if (tr.verdict == "differ") {
						fuzz::program both = p;
						both.segments.insert(both.segments.begin(), text);
						if (fuzz::match_suppression(both, tr.diff).empty()) { failed += "seed " + std::to_string(seed) + ":\n" + tr.diff; }
					}
				}
				const fuzz::twin_result bite = fuzz::check_bite(p, 0.5);
				bites += bite.verdict == "agree" || bite.verdict == "differ";
				if (bite.verdict == "differ" && fuzz::match_suppression(p, bite.diff).empty()) { failed += "seed " + std::to_string(seed) + ":\n" + bite.diff; }
			}
			check_true(twins > 100, "the band's twins ran");
			check_true(bites > 20, "the bite twin ran");
			check_eq(std::string(), failed, "compose band seeds and twins");
		});

		test("zoo_rows_hold", [this]() {
			// every repro of a defect the fuzzer missed agrees three ways, meets its expectation, or fails as its open entry says
			const std::filesystem::path folder = std::string(JAISCRIPT_TESTS_SOURCE_ROOT) + "/source/tests/fuzz/zoo";
			if (!std::filesystem::exists(folder)) { return; }   // a release carries none of them
			const auto rows = fuzz::zoo::load(folder.string());
			check_true(rows.size() >= 100, "the zoo holds its rows");
			std::string failed;
			for (const auto& r : rows) {
				const fuzz::zoo::verdict v = fuzz::zoo::check(r);
				if (!v.ok) { failed += r.name + ": " + v.what + "\n"; }
			}
			check_eq(std::string(), failed, "zoo rows");
		});

		test("fixed_seeds_no_new_divergence", [this]() {
			// Seed count is budgeted to keep this suite fast; bump it as the
			// engines get faster. Seeds here are FIXED - failures reproduce with
			// jaiscript_fuzz --seed <N>.
			run_seed_range(0, 40);
		});
		test("typed_kind_seeds_no_new_divergence", [this]() {
			// A second fixed band: the generator now draws typed buffer declarations
			// (int/float/string/bool/char) half the time an array is declared
			run_seed_range(1000, 120);
		});
		test("element_argument_band_seeds_no_new_divergence", [this]() {
			// every program carries the element-argument band: mixed-kind element reads as several
			// operands of one call inside loops the vm closes into cell blocks
			run_seed_range(80, 120, true, fuzz::band_mode::always);   // 89, 97 and 192 caught the argument-zone miss
		});
		test("math_band_seeds_no_new_divergence", [this]() {
			// every program carries the math band: math::vec2/vec3/ivec2/ivec3 through every lvalue kind, in and out of functions
			run_seed_range(300, 60, true, fuzz::band_mode::never, fuzz::band_mode::always);
			run_seed_range(300, 30, false, fuzz::band_mode::never, fuzz::band_mode::always);
			// by default the interpreter runs boxed and the vm lowered (the lowering's differential); both lowered and both boxed too
			run_seed_range(300, 40, true, fuzz::band_mode::never, fuzz::band_mode::always, 2);
			run_seed_range(300, 40, true, fuzz::band_mode::never, fuzz::band_mode::always, 1);
		});
		test("regex_band_seeds_no_new_divergence", [this]() {
			// every program carries the regex band: generated patterns through every regex call, literal and built at run time
			using fuzz::band_mode;
			for (uint64_t seed = 500; seed < 560; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, band_mode::never, band_mode::never, band_mode::never, band_mode::never, band_mode::never, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				check_true(cr.kind == fuzz::compare_result::agree, "regex band seed " + std::to_string(seed) + (cr.kind == fuzz::compare_result::budget_skip ? " never ended" : ": " + cr.diff));
			}
		});
		test("flags_band_seeds_no_new_divergence", [this]() {
			// every program carries the flags band (fuzz_flags_band.hpp): its segment agrees across the backends and ends in a value, so a
			// band that stopped loading would fail here rather than agree on an error
			using fuzz::band_mode;
			for (uint64_t seed = 600; seed < 640; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, band_mode::never, band_mode::never, band_mode::never, band_mode::never, band_mode::never,
				                                               band_mode::never, band_mode::never, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				check_true(cr.kind != fuzz::compare_result::diverge, "flags band seed " + std::to_string(seed) + ": " + cr.diff);
				for (bool vm : { false, true }) {
					fuzz::run_config cfg;
					cfg.use_vm = vm;
					cfg.budget_seconds = 0;
					const fuzz::run_outcome out = fuzz::run_program(p, cfg);
					size_t at = 0;
					while (at < p.labels.size() && p.labels[at] != "flags") { ++at; }
					const std::string result = at < out.segment_results.size() ? out.segment_results[at] : std::string("missing");
					check_true(result.rfind("VALUE", 0) == 0, "flags band seed " + std::to_string(seed) + (vm ? " vm: " : " interpreter: ") + result);
				}
			}
		});
		test("values_band_seeds_no_new_divergence", [this]() {
			// every program carries the values band (fuzz_values_band.hpp) under the element band's switch: its segments agree across the
			// backends and the first ends in a value, so a band that stopped loading would fail here rather than agree on an error
			using fuzz::band_mode;
			for (uint64_t seed = 700; seed < 740; ++seed) {
				const fuzz::program p = fuzz::generate_program(seed, 3, band_mode::always);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				check_true(cr.kind == fuzz::compare_result::agree, "values band seed " + std::to_string(seed) + (cr.kind == fuzz::compare_result::budget_skip ? " never ended" : ": " + cr.diff));
				for (bool vm : { false, true }) {
					fuzz::run_config cfg;
					cfg.use_vm = vm;
					cfg.budget_seconds = 0;
					const fuzz::run_outcome out = fuzz::run_program(p, cfg);
					size_t at = 0;
					while (at < p.labels.size() && p.labels[at] != "values") { ++at; }
					const std::string result = at < out.segment_results.size() ? out.segment_results[at] : std::string("missing");
					check_true(result.rfind("VALUE", 0) == 0, "values band seed " + std::to_string(seed) + (vm ? " vm: " : " interpreter: ") + result);
				}
			}
		});
		test("leaf_band_seeds_no_new_divergence", [this]() {
			// the leaf band's texts (fuzz_leaf_band.hpp) alone: each agrees across the backends and ends in a value
			for (uint64_t seed = 0; seed < 60; ++seed) {
				fuzz::program p;
				p.seed = seed;
				p.segments = { fuzz::leaf_band(seed).emit() };
				p.labels = { "leaf" };
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				check_true(cr.kind != fuzz::compare_result::diverge, "leaf band seed " + std::to_string(seed) + ": " + cr.diff);
				const std::string result = cr.interp.segment_results.empty() ? std::string("missing") : cr.interp.segment_results[0];
				check_true(result.rfind("VALUE", 0) == 0, "leaf band seed " + std::to_string(seed) + ": " + result);
			}
		});
		test("refusal_band_seeds_no_new_divergence", [this]() {
			// the refusal band's texts (fuzz_refusal_band.hpp) alone: each agrees across the backends and ends in a value
			for (uint64_t seed = 0; seed < 100; ++seed) {
				fuzz::program p;
				p.seed = seed;
				p.segments = { fuzz::refusal_band(seed).emit() };
				p.labels = { "refusal" };
				const fuzz::compare_result cr = fuzz::compare_program(p, 0);
				check_true(cr.kind != fuzz::compare_result::diverge, "refusal band seed " + std::to_string(seed) + ": " + cr.diff);
				const std::string result = cr.interp.segment_results.empty() ? std::string("missing") : cr.interp.segment_results[0];
				check_true(result.rfind("VALUE", 0) == 0, "refusal band seed " + std::to_string(seed) + ": " + result);
			}
		});
		// Loops that never end, for their body sets the counter back, around loops a block closes: the generator ends its own (fuzz_generator.hpp's end_loop)
		static const char* const endless[] = {
			"function f() { for (int i = 0; i < 4; ++i) { for (int k = 0; k < 5; ++k) { i = (0 + ((3 * -85387) + 109)); string v = (\"b\" + to_string(i)); break; } } } f();",
			"function f() { for (int i = 0; i < 6; ++i) { i /= (91 + 3); auto v = (!false); continue; } } f();",
			"function f() { var m = {\"k0\": 1}; array<int> f = [1, 2, 3, 4, 5]; for (int i = 0; i < 5; ++i) { print(m); array<int> a = [-2, 13, 35, 7, -3]; int s = 4; for (int k = 0; k < 5; ++k) { s = (s + i % 97) % 100003; f[k] += 3; f[k] = (s + k) % 101; } "
			"print(s, f[2]); for (int j = 0; j < 6; j++) { int t = -1; for (int k = 0; k < 5; ++k) { t = math::min(t, a[k]); a[k] = (a[k] + a[k]) % 100003; } print(t, a[2]); i = (-((j * 0))); } } } f();"
		};
		test("a_budget_spent_inside_a_block_ends_the_run", [this]() {
			// a loop whose body is a closed inner loop ran past every budget on the vm while the interpreter raised at once; both backends must end the run with
			// the same outcome
			for (const char* text : endless) {
				fuzz::program p;
				p.segments.push_back(text);
				const fuzz::compare_result cr = fuzz::compare_program(p, 0.25);
				check_true(cr.kind == fuzz::compare_result::budget_skip, std::string(text) + ": " + cr.diff);
			}
		});
		test("an_endless_loop_ends_under_the_step_budget", [this]() {
			// an endless loop around a closed loop and a host call ran past the budget on the vm in most runs
			for (const char* text : endless) {
				fuzz::program p;
				p.segments.push_back(text);
				for (bool vm : { false, true }) {
					for (uint64_t steps : { 1ull, 7ull, 64ull }) {
						fuzz::run_config cfg;
						cfg.use_vm = vm;
						cfg.budget_seconds = 30.0;
						cfg.step_budget = steps;
						const fuzz::run_outcome out = fuzz::run_program(p, cfg);
						check_true(out.budget_hit && out.alive, std::string(text) + (vm ? " vm" : " interpreter") + " step budget " + std::to_string(steps));
					}
				}
			}
		});
		test("the_engine_alive_probe_is_not_held_to_the_programs_budget", [this]() {
			// a descheduled probe outran the 0.1 s budget on a loaded machine and read as a dead engine on one backend
			fuzz::program p;
			p.segments.push_back("1 + 1;");
			for (bool vm : { false, true }) {
				fuzz::run_config cfg;
				cfg.use_vm = vm;
				cfg.budget_seconds = 1e-9;
				const fuzz::run_outcome out = fuzz::run_program(p, cfg);
				check_true(out.budget_hit && out.alive, vm ? "vm" : "interpreter");
			}
		});
		test("call_args_band_seeds_no_new_divergence", [this]() {
			// every program carries the call-argument band: element reads of different typed arrays as the arguments of one kept call
			// in a counted loop (a block's copied read resolving another argument's array diverged in 239 of 500 band seeds)
			run_seed_range(0, 40, true, fuzz::band_mode::never, fuzz::band_mode::never, 0, fuzz::band_mode::always);
			run_seed_range(0, 20, false, fuzz::band_mode::never, fuzz::band_mode::never, 0, fuzz::band_mode::always);
		});
		test("block_shapes_seeds_no_new_divergence", [this]() {
			// every program carries the block shapes: the main program's statements inside a function among closable counted loops,
			// the math band with a lowered-math loop (repro: jaiscript_fuzz --seed <N> --max-depth 3 --block-shapes)
			run_seed_range(0, 40, true, fuzz::band_mode::never, fuzz::band_mode::never, 0, fuzz::band_mode::never, fuzz::band_mode::always);
			run_seed_range(500, 30, true, fuzz::band_mode::never, fuzz::band_mode::always, 0, fuzz::band_mode::never, fuzz::band_mode::always);
		});
		test("every_part_runs_in_registers", [this]() {
			// each part's programs make register bodies and none is refused (jaiscript_fuzz --census reports it per part): a part
			// that stays on the stack loop is blind to every bug that fires only in registers
			using fuzz::band_mode;
			struct row { const char* label; band_mode element, math, call_args, blocks; };
			const row rows[] = {
				{"main", band_mode::never, band_mode::never, band_mode::never, band_mode::always},
				{"element", band_mode::always, band_mode::never, band_mode::never, band_mode::never},
				{"math", band_mode::never, band_mode::always, band_mode::never, band_mode::always},
				{"call-args", band_mode::never, band_mode::never, band_mode::always, band_mode::never},
			};
			const auto holds = [this](const std::string& name, const fuzz::census::band_stats& b) {
				check_eq(uint64_t(40), b.segments, name + ": one segment per program");
				check_ge(b.in_registers, uint64_t(36), name + ": programs that made a register body");   // 40; a program the time budget stops early may make none
				check_true(b.refused_bodies.empty(), name + ": a refused body: " + (b.refused_bodies.empty() ? "" : b.refused_bodies.begin()->first));
			};
			for (const row& r : rows) { holds(r.label, fuzz::census::part_stats(r.label, 0, 40, r.element, r.math, r.call_args, r.blocks, 0.1)); }
			holds("order", fuzz::census::order_stats(0, 40, false, 0.1));
		});
		test("fixed_seeds_no_new_divergence_no_proofs", [this]() {
			// interp-vs-vm parity must hold in both proof states (docs/site/embedding/06-static-checking.html "Proofs")
			run_seed_range(0, 40, false);
		});
		test("order_band_seeds_hold_three_oracles", [this]() {
			// writing calls beside reads of what they write: the backends agree, the program agrees with its metamorphic variant, and
			// the output is the spec model's (repro: jaiscript_fuzz --order-band --seed <N>)
			int problems = 0;
			std::string first;
			for (uint64_t seed = 0; seed < 40; ++seed) {
				const std::string p = fuzz::order::order_seed_problem(seed, 0.1);
				if (p.empty()) continue;
				++problems;
				if (first.empty()) first = "order band seed " + std::to_string(seed) + "\n" + p;
			}
			check_eq(0, problems, first.empty() ? "no problems" : first);
		});
		test("an_argument_read_ahead_of_a_writing_sibling_holds_its_value", [this]() {
			// a math pair whose first argument a call in the second writes, inside a loop (repro: jaiscript_fuzz --order-args --seed 2051052)
			const fuzz::order::generated g = fuzz::order::generate(2051052, true);
			const fuzz::compare_result cr = fuzz::compare_program(g.original, 0.25);
			check_true(cr.kind != fuzz::compare_result::diverge, "order-args seed 2051052:\n" + cr.diff);
			if (g.model_ok && cr.kind == fuzz::compare_result::agree) { check_eq(g.expected, cr.vm.printed, "order-args seed 2051052: the model"); }
		});
	}
};

} // namespace jai::foundry::tests

using fuzz_smoke_tests = jai::foundry::tests::fuzz_smoke_tests;
FOUNDRY_REGISTER(fuzz_smoke_tests)
