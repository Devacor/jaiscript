#pragma once

// Differential fuzzing harness: runs one generated program on a pair of engines and compares final results, printed
// output, error text, and engine-alive-afterward. Any mismatch is a divergence. The pair is the tree-walking interpreter
// against the bytecode VM, or (--vm-reference) the optimized VM against the VM in engine::vm_reference_mode, where a
// divergence is a bug of an optimized lane. Fully deterministic: everything derives from an explicit uint64 seed.

#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <utility>
#include <vector>

namespace jai::fuzz {

	// Generated programs are not statically clean and the differential measures runtime parity: every unit the harness
	// executes opens a [[warn_mode]] region on its first line, so the checker reports and the load proceeds
	inline constexpr const char* k_warn_region_prefix = "[[warn_mode]]; ";

	// a segment its band means to fail the load runs strict, so the backends compare the checker's error, not warn mode's later one
	inline bool strict_label(const std::string& a_label) { return a_label == "generics-error"; }

	// a band that knows its rule prints this where a run broke it: agreement between the backends does not clear it
	inline constexpr const char* k_violation_marker = "ZR-VIOLATION";

	// the forms band's segments are valid programs, so an error every side raises is a finding too
	inline constexpr const char* k_forms_label = "forms";

	// Every segment either backend has finished: an isolated child's watchdog reads a hang as this standing still
	inline std::atomic<uint64_t> segments_finished{0};

	// ------------------------------------------------------------------
	// Deterministic RNG (splitmix64) - no random_device, no wall clock.
	// ------------------------------------------------------------------
	// Stafford mix13 finalizer: places each seed's stream at a pseudo-random
	// point of the splitmix orbit. (Seeding with seed*GAMMA aliases: seed N+1
	// would be seed N's stream shifted by a constant number of draws.)
	inline uint64_t mix64(uint64_t z) {
		z ^= z >> 33;
		z *= 0xFF51AFD7ED558CCDULL;
		z ^= z >> 33;
		z *= 0xC4CEB9FE1A85EC53ULL;
		z ^= z >> 33;
		return z;
	}

	struct fuzz_rng {
		uint64_t state;
		explicit fuzz_rng(uint64_t seed) : state(seed) {}
		uint64_t next() {
			uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
			return z ^ (z >> 31);
		}
		uint32_t below(uint32_t n) { return n == 0 ? 0 : static_cast<uint32_t>(next() % n); }
		bool chance(uint32_t percent) { return below(100) < percent; }
		int64_t range(int64_t lo, int64_t hi) { // inclusive
			return lo + static_cast<int64_t>(next() % static_cast<uint64_t>(hi - lo + 1));
		}
		template <typename T>
		const T& pick(const std::vector<T>& v) { return v[below(static_cast<uint32_t>(v.size()))]; }
	};

	// A generated program: one or more source segments executed sequentially on
	// the SAME engine (multiple segments exercise hot-reload / cross-execute state).
	struct program {
		uint64_t seed = 0;
		std::vector<std::string> segments;
		std::vector<std::string> labels;   // per segment: the band or generator part that wrote it (the census attributes by it)
		bool host_math_functions = false;   // host math functions by bare names exercise float-parameter conversion
		std::vector<std::pair<std::string, std::string>> files;   // (absolute path, text): units a segment imports, written before a run
		std::vector<std::pair<std::string, std::string>> twins;   // (name, text): spellings of segment 0 that must print what it prints (the compose band)
		std::string twin_drawn;                                    // the twin a run checks when it checks one

		std::string joined() const {
			std::string out;
			for (size_t i = 0; i < segments.size(); ++i) {
				if (i) out += "\n// --- next execute() on same engine ---\n";
				out += segments[i];
			}
			return out;
		}
	};

	// ------------------------------------------------------------------
	// Value description: deterministic deep serialization for comparison.
	// ------------------------------------------------------------------
	inline const char* type_tag(const script_value& v) {
		switch (v.type()) {
			case script_value_type::jai_null_type: return "null";
			case script_value_type::jai_bool_type: return "bool";
			case script_value_type::jai_int_type: return "int";
			case script_value_type::jai_float_type: return "float";
			case script_value_type::jai_char_type: return "char";
			case script_value_type::jai_string_type: return "string";
			case script_value_type::jai_array_type: return "array";
			case script_value_type::jai_map_type: return "map";
			case script_value_type::jai_function_type: return "function";
			case script_value_type::jai_object_type: return "object";
			case script_value_type::jai_reference_type: return "reference";
			case script_value_type::jai_weak_ptr_type: return "weak_ptr";
			case script_value_type::jai_vec2_type: return "math::vec2";
			case script_value_type::jai_vec3_type: return "math::vec3";
			case script_value_type::jai_vec4_type: return "math::vec4";
			case script_value_type::jai_color_type: return "math::color";
			case script_value_type::jai_ivec2_type: return "math::ivec2";
			case script_value_type::jai_ivec3_type: return "math::ivec3";
			default: return "unknown";
		}
	}

	// The oracle's value description: the FULL value streams into a hash (every element of
	// every array kind, every map entry, every nesting level), and the bounded text the
	// report shows is a prefix of the same stream. A difference past the display cap or the
	// depth cap still moves the hash, and a typed array describes element by element with its
	// kind (the old as_array() view raised on typed nodes and turned [1] and [2] into the same
	// error text - review R8). Description failures are part of the stream, never an equal.
	struct value_stream {
		std::string text;
		uint64_t hash = 1469598103934665603ull;
		size_t text_cap = 4096;
		void put(std::string_view piece) {
			for (unsigned char c : piece) { hash ^= c; hash *= 1099511628211ull; }
			if (text.size() < text_cap) { text.append(piece.substr(0, text_cap - text.size())); }
		}
	};

	inline const char* array_kind_tag(const script_array& node) {
		if (!node.is_typed()) return "var";
		switch (node.kind()) {
			case script_array::kind_t::i64: return "int";
			case script_array::kind_t::f64: return "float";
			case script_array::kind_t::b8: return "bool";
			case script_array::kind_t::c8: return "char";
			case script_array::kind_t::u8: return "uint8";
			case script_array::kind_t::i8: return "int8";
			case script_array::kind_t::str: return "string";
			case script_array::kind_t::obj: return "object";
			default: return script_array::is_vec_kind(node.kind()) ? math_type_name(script_array::vec_value_type(node.kind())) : "typed";
		}
	}

	inline void stream_value(const script_value& v, value_stream& out, int depth) {
		if (depth > 64) { out.put("<depth>"); return; }
		try {
			switch (v.type()) {
				case script_value_type::jai_reference_type:
					out.put("ref->");
					stream_value(v.deref(), out, depth + 1);
					return;
				case script_value_type::jai_array_type: {
					const script_array* node = v.deref().unchecked_array_node();
					out.put("array<"); out.put(array_kind_tag(*node)); out.put(">[");
					size_t i = 0;
					node->for_each(node->owner, [&](const script_value& elem) {
						if (i++) out.put(", ");
						stream_value(elem, out, depth + 1);
					});
					out.put("]");
					return;
				}
				case script_value_type::jai_map_type: {
					const auto& m = v.deref().unchecked_as_map();
					out.put("map{");
					size_t i = 0;
					for (const auto& kv : m) {
						if (i++) out.put(", ");
						stream_value(kv.first, out, depth + 1);
						out.put(": ");
						stream_value(kv.second, out, depth + 1);
					}
					out.put("}");
					return;
				}
				default:
					out.put(type_tag(v)); out.put(":"); out.put(v.to_string());
					return;
			}
		} catch (const std::exception& ex) {
			out.put("<describe-error: "); out.put(ex.what()); out.put(">");
		}
	}

	inline std::string describe_value(const script_value& v, int depth = 0) {
		value_stream out;
		stream_value(v, out, depth);
		char tail[32];
		std::snprintf(tail, sizeof(tail), " #%016llx", static_cast<unsigned long long>(out.hash));
		return out.text + tail;
	}

	// Every program-scope variable after a segment, by name (functions, the engine's own __ names and the host's globals left out):
	// a store a block lost shows here whether or not the program printed it, and after an uncaught raise too
	inline std::vector<std::string> describe_globals(jai::engine& a_engine) {
		std::vector<std::string> result;
		const auto program = detail::engine_access::get_global_environment(a_engine);
		if (!program) { return result; }
		// over the cells, copying nothing: a reference whose referent died raises where a copy is taken
		for (const auto& [name, cell] : program->get_all_variable_cells()) {
			const std::string text(name);
			if (!cell || text.starts_with("__") || detail::engine_access::host_global_registered(a_engine, text)) { continue; }
			try {
				if (cell->is_function()) { continue; }
				// the value, not its box: a global an alias shares holds a reference cell on one path and its value on another
				result.push_back(text + " = " + describe_value(cell->type() == script_value_type::jai_reference_type ? cell->deref() : *cell));
			} catch (const std::exception& ex) {
				result.push_back(text + " = <describe-error: " + ex.what() + ">");
			}
		}
		std::sort(result.begin(), result.end());
		return result;
	}

	// ------------------------------------------------------------------
	// Oracle: run a program on one backend, capture everything observable.
	// ------------------------------------------------------------------
	struct run_outcome {
		std::vector<std::string> segment_results; // "VALUE <desc>" or "ERROR <what>" and the script stack's frames, one a line
		std::vector<std::vector<std::string>> segment_globals;   // per segment: "name = <desc>" for every program-scope variable after it ran, by name
		std::string printed;                      // everything print() emitted, and every error the engine's script error handler heard
		std::vector<size_t> printed_marks;        // per segment: the printed text's length when it ended
		bool alive = false;                       // trivial follow-up execute succeeded
		bool budget_hit = false;                  // any segment raised a budget error
		uint64_t alias_binds = 0;                 // engine::parameter_alias_binds() after the run (gate coverage)
		uint64_t local_alias_binds = 0;           // engine::local_alias_binds() after the run (gate coverage)
		uint64_t lowered_locals = 0;              // engine::aggregate_lowered_locals() after the run (gate coverage)
	};

	inline bool g_register_vm = false;            // --regvm: every vm side runs its function bodies in register form, the reference one too, shaped by the seed
	// under it, by the seed: every loop in registers and no cell block in either form, each body translated again over what its loops held, or
	// each loop that closes run as a cell block at once
	inline jai::detail::engine_access::loops g_register_loops = jai::detail::engine_access::loops::when_hot;
	// and how much of a function its call takes in its place: none, the default, all of it, or all with every nth word left to the function's own code
	inline uint32_t g_inline_words = 60;
	inline uint32_t g_leaf_exit_every = 0;
	inline uint32_t g_register_slots = 0u;   // how many of a body's variables stand in registers, the rest below them; 0: as many as fit
	inline void register_shape(uint64_t seed) {
		constexpr uint32_t k_all = 1000000;
		using loops = jai::detail::engine_access::loops;
		g_register_loops = (seed & 1) == 0 && (seed & 2) != 0 ? loops::watched : loops::when_hot;
		const uint64_t taken = seed >> 2;
		g_inline_words = taken % 4 == 0 ? 0u : taken % 4 == 1 ? 60u : k_all;
		g_leaf_exit_every = taken % 4 == 3 ? static_cast<uint32_t>(1 + (taken >> 2) % 7) : 0u;
		g_register_slots = taken % 3 == 1 ? static_cast<uint32_t>(1 + (taken / 3) % 6) : 0u;
	}

	struct run_config {
		bool use_vm = false;
		bool vm_reference = false;                // engine::vm_reference_mode (the vm side of the --vm-reference pair)
		double budget_seconds = 0.25;             // 0: no clock, the run is bounded in steps
		size_t print_cap = 32 * 1024;
		// Memory bombs (e.g. seed 8356's exponential `s += s`) stall inside allocations
		// where the wall-clock budget's 1024-tick gate never accumulates; the cap makes
		// them terminate deterministically.
		size_t memory_cap_bytes = 64 * 1024 * 1024;
		uint64_t step_budget = 0;                 // engine::execution_step_budget: a clock-free bound (gates that must not depend on load)
		bool proofs = true;                       // engine::type_proofs (the proof differential gate flips it)
		bool param_alias = true;                  // engine::parameter_alias and engine::local_alias (the elision differential gate flips them)
		bool normalize = true;                    // the vm's normal form (the normalizer's differential gate flips it)
		int lowering = -1;                        // engine::aggregate_lowering: -1 the backend's default (interpreter boxed, vm lowered), else forced
		uint32_t miss_every = 0;                  // engine::cells_miss_every (the miss injection gate; a build with the lever)
		bool via_bite = false;                    // each segment parsed by a second engine and loaded from its jaibite's bytes (a runner's .cache)
		std::function<void(jai::engine&)> on_engine;                  // after the setup, before the first segment (the census)
		std::function<void(size_t, jai::engine&)> after_segment;       // after each segment's execute (the census)
		uint64_t steps() const { return step_budget != 0 || budget_seconds > 0 ? step_budget : 4096; }   // the longest zoo row takes at most 128
	};

	inline bool contains_ci(const std::string& hay, const std::string& needle) {
		auto lower = [](std::string s) { for (auto& c : s) c = static_cast<char>(::tolower(static_cast<unsigned char>(c))); return s; };
		return lower(hay).find(lower(needle)) != std::string::npos;
	}

	// Each file in place with its text: one already holding it stays untouched, another is written beside it and renamed over
	// it, so a run of the same seed in another process never reads a half-written unit
	inline void write_program_files(const program& p) {
		for (const auto& [path, text] : p.files) {
			std::error_code ec;
			const std::filesystem::path target(path);
			std::filesystem::create_directories(target.parent_path(), ec);
			{
				std::ifstream held(target, std::ios::binary);
				std::stringstream read;
				read << held.rdbuf();
				if (held && read.str() == text) { continue; }
			}
			// a name no other writer holds: the thread (one write at a time) and the moment (threads of two processes)
			const std::filesystem::path partial = target.string() + "." + std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id())) + "." +
			                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".part";
			{
				std::ofstream out(partial, std::ios::binary);
				out << text;
			}
			std::filesystem::rename(partial, target, ec);
			if (ec) { std::filesystem::remove(partial, ec); }
		}
	}

	// the library the runner registers (stdlib::register_all and register_web; no band reads an image): the bands use reflect::,
	// to_string and to_json as programs do; print stays the harness's, which keeps what a run prints
	inline void bind_library(jai::engine& a_engine) {
		jai::stdlib::register_all(a_engine);
		jai::stdlib::register_web(a_engine);
	}

	// Test-owned bindings, rather than incidental standard-library globals.
	inline void bind_host_math(jai::engine& a_engine) {
		a_engine.add_function("host_sqrt", [](script_float a_value) { return std::sqrt(a_value); });
		a_engine.add_function("host_abs", [](script_float a_value) { return std::fabs(a_value); });
		a_engine.add_function("host_floor", [](script_float a_value) { return std::floor(a_value); });
		a_engine.add_function("host_ceil", [](script_float a_value) { return std::ceil(a_value); });
	}

	// a via_bite run's author: parses and checks each segment into the bite the run's engine loads, bound as that engine is; it runs
	// each segment only so the next one's check sees its declarations, on the interpreter, so the bite's only vm is the run's
	inline std::shared_ptr<jai::engine> bite_author(const program& p, const run_config& cfg) {
		auto result = jai::engine::make();
		result->set_backend(jai::backend_type::interpreter);
		result->type_proofs(cfg.proofs);
		result->parameter_alias(cfg.param_alias);
		result->local_alias(cfg.param_alias);
		result->execution_budget(cfg.budget_seconds);
		result->execution_step_budget(cfg.steps());
		result->memory_cap(cfg.memory_cap_bytes);
		bind_library(*result);
		if (p.host_math_functions) bind_host_math(*result);
		jai::engine* raw = result.get();
		result->add_variadic_function("print", [raw](const std::vector<script_value>&) -> script_value { return script_value(std::monostate{}, raw); });
		return result;
	}

	inline const char* reload_dir_token() { return "\"@ZRDIR@\""; }

	inline void replace_all(std::string& a_text, const std::string& a_from, const std::string& a_to) {
		for (size_t at = a_text.find(a_from); at != std::string::npos; at = a_text.find(a_from, at + a_to.size())) { a_text.replace(at, a_from.size(), a_to); }
	}

	// The reload band's hosts, for a program that names them: file::write (the runner's), zr_exec (a reentrant execute of a text) and
	// zr_run_file (execute_file), the error text their result. The program's "@ZRDIR@" becomes a directory of this process's own (two
	// processes run one seed at once), emptied for each run. The segments as the run executes them.
	inline std::vector<std::string> bind_reload_hosts(const program& p, jai::engine& a_engine) {
		std::vector<std::string> result = p.segments;
		const std::string text = p.joined();
		if (text.find("@ZRDIR@") == std::string::npos && text.find("zr_exec(") == std::string::npos && text.find("zr_run_file(") == std::string::npos &&
		    text.find("file::write(") == std::string::npos) {
			return result;
		}
		static const std::string process_tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
		const std::filesystem::path dir = std::filesystem::temp_directory_path() / "jaiscript_fuzz" / ("zr_" + process_tag) / ("s" + std::to_string(p.seed));
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
		std::filesystem::create_directories(dir, ec);
		for (auto& segment : result) { replace_all(segment, reload_dir_token(), "\"" + dir.generic_string() + "/\""); }
		a_engine.jaibite_cache(false);   // a module is compiled from its text on every backend, never from a bite another run left
		jai::engine* raw = &a_engine;
		a_engine.add_function("file::write", [](const std::string& a_path, const std::string& a_content) -> bool {
			std::ofstream out(a_path, std::ios::binary | std::ios::trunc);
			out << a_content;
			return static_cast<bool>(out);
		});
		a_engine.add_function("zr_exec", [raw](const std::string& a_text) -> std::string {
			try { raw->execute(a_text); return ""; } catch (const std::exception& ex) { return ex.what(); }
		});
		a_engine.add_function("zr_run_file", [raw](const std::string& a_path) -> std::string {
			try { raw->execute_file(a_path); return ""; } catch (const std::exception& ex) { return ex.what(); }
		});
		return result;
	}

	inline run_outcome run_program(const program& p, const run_config& cfg) {
		run_outcome out;
		auto eng = jai::engine::make();
		std::vector<jai::jaibite> bites;   // the loaded bites live through the run and go before their engine
		bites.reserve(p.segments.size());
		eng->set_backend(cfg.use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
		eng->vm_reference_mode(cfg.vm_reference);
		if (cfg.use_vm && g_register_vm) {
			jai::detail::engine_access::register_vm(*eng, true);
			jai::detail::engine_access::register_loops(*eng, g_register_loops);
			jai::detail::engine_access::leaf_exit_every(*eng, g_leaf_exit_every);
			jai::detail::engine_access::register_slot_limit(*eng, g_register_slots);
			eng->inline_word_cutoff(g_inline_words);
		}
		// both backends run under one call-depth cap (the interpreter's): the documented defaults differ (256 / 250,000),
		// and the contract compared here is that equal caps raise the same catchable error at the same call
		eng->max_call_depth(jai::backend_type::vm, eng->max_call_depth(jai::backend_type::interpreter));
		eng->type_proofs(cfg.proofs);
		eng->parameter_alias(cfg.param_alias);
		eng->local_alias(cfg.param_alias);
		jai::detail::engine_access::normalize(*eng, cfg.normalize);
		if (cfg.lowering >= 0) eng->aggregate_lowering(cfg.lowering != 0);
		if (cfg.miss_every) eng->cells_miss_every(cfg.miss_every);
		eng->execution_budget(cfg.budget_seconds);
		eng->execution_step_budget(cfg.steps());
		eng->memory_cap(cfg.memory_cap_bytes);
		bind_library(*eng);
		if (p.host_math_functions) bind_host_math(*eng);
		if (!p.files.empty()) {
			eng->jaibite_cache(false);   // each backend reads the imported text itself, never the other's cache
			write_program_files(p);
		}
		const std::vector<std::string> segments = bind_reload_hosts(p, *eng);
		if (cfg.on_engine) cfg.on_engine(*eng);

		auto printed = std::make_shared<std::string>();
		const size_t cap = cfg.print_cap;
		jai::engine* raw = eng.get();
		eng->add_variadic_function("print", [printed, cap, raw](const std::vector<script_value>& args) -> script_value {
			if (printed->size() < cap) {
				std::string line;
				for (size_t i = 0; i < args.size(); ++i) {
					if (i) line += " ";
					line += args[i].to_string();
				}
				line += "\n";
				printed->append(line);
				if (printed->size() > cap) {
					printed->resize(cap);
					printed->append("<print-capped>");
				}
			}
			return script_value(std::monostate{}, raw);
		});
		// an error no script can catch (a destructor's) is behaviour too: it joins the printed text where it happened
		eng->set_script_error_handler([printed, cap](const std::string& message) {
			if (printed->size() < cap) { printed->append("[script error] " + message + "\n"); }
		});

		const std::shared_ptr<jai::engine> author = cfg.via_bite ? bite_author(p, cfg) : nullptr;
		std::vector<jai::jaibite> authored;   // a bite the author ran holds the code its declarations run later
		authored.reserve(p.segments.size());
		const bool trace = std::getenv("JAI_FUZZ_TRACE") != nullptr;   // triage: name each segment before it runs (a hang's location)
		for (const auto& seg : segments) {
			if (trace) { std::fprintf(stderr, "[trace] %s segment %zu\n", cfg.vm_reference ? "vm-ref" : cfg.use_vm ? "vm" : "interp", out.segment_results.size()); std::fflush(stderr); }
			std::string r;
			auto seg_start = std::chrono::steady_clock::now();
			try {
				const size_t index = static_cast<size_t>(&seg - segments.data());
				const std::string source = (index < p.labels.size() && strict_label(p.labels[index]) ? "" : k_warn_region_prefix) + seg;
				jai::jaibite* made = nullptr;
				if (author) {
					try { made = &authored.emplace_back(author->jaibite(source)); } catch (...) {}   // a source that does not parse leaves no bite
				}
				auto run_segment = [&]() -> script_value {
					if (!made || !made->valid() || !made->checked_clean()) return eng->execute(source);   // a source the check refuses leaves no bite to load
					std::optional<script_value> loaded;
					// a runner keeps no bite of a source whose load fails, so the fresh compile reports that failure (before any of it runs)
					try {
						bites.push_back(eng->jaibite_load_bytes(made->save_bytes()));
						loaded = eng->execute(bites.back());
					} catch (const jai::static_check_error&) {
						return eng->execute(source);
					}
					script_value result = *loaded;
					if (&seg != &segments.back()) {   // the next segment's check sees this one's declarations
						try { author->execute(*made); } catch (...) {}
					}
					return result;
				};
				script_value v = run_segment();
				r = "VALUE " + describe_value(v);
			} catch (const std::exception& ex) {
				r = std::string("ERROR ") + ex.what();
				if (contains_ci(r, "budget exceeded")) out.budget_hit = true;
				// Memory-cap accounting is approximate and backend-dependent (env/clone
				// charges differ), so the trip point differs too: skip, never a finding.
				if (contains_ci(r, "memory cap exceeded")) out.budget_hit = true;
				// the frames and lines are the error's text as much as its message (docs/site/embedding/12-debugging.html)
				const std::string stack = eng->format_stack_trace();
				if (!stack.empty()) { r += "\n" + stack; }
				while (!r.empty() && (r.back() == '\n' || r.back() == ' ')) { r.pop_back(); }
			}
			// A script can CATCH the budget error and keep going - then the two
			// backends print wall-clock-dependent amounts of output. Any segment
			// that consumed most of the budget is timing-sensitive: never a finding.
			double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - seg_start).count();
			if (cfg.budget_seconds > 0 && elapsed >= cfg.budget_seconds * 0.9) out.budget_hit = true;
			out.segment_globals.push_back(describe_globals(*eng));
			out.segment_results.push_back(std::move(r));
			segments_finished.fetch_add(1, std::memory_order_relaxed);
			out.printed_marks.push_back(printed->size());
			if (cfg.after_segment) cfg.after_segment(out.segment_results.size() - 1, *eng);
		}
		// whether the engine still runs code, not how fast: on a loaded machine the probe alone can outlast a short budget
		eng->execution_budget(0);
		eng->execution_step_budget(0);
		try {
			out.alive = (eng->execute("1 + 1").as_int() == 2);
			out.alias_binds = detail::engine_access::parameter_alias_binds(*eng);
			out.local_alias_binds = detail::engine_access::local_alias_binds(*eng);
			out.lowered_locals = detail::engine_access::aggregate_lowered_locals(*eng);
		} catch (...) {
			out.alive = false;
		}
		out.printed = *printed;
		return out;
	}

	// ------------------------------------------------------------------
	// Comparison
	// ------------------------------------------------------------------
	// interp and vm are the pair's two sides: with vm_reference_pair, interp holds the optimized vm and vm the reference vm
	// The verdict is three-way by default: the interpreter, the optimized vm and the vm in reference mode, the switches applying to the
	// first two (the reference vm runs every optimization off whatever they say). When two sides agree against the third, that side is
	// `odd`; vm-reference has been the wrong side too, so no pair alone names the culprit. vm_reference_pair keeps the old pair: the
	// optimized vm against the reference vm.
	struct compare_result {
		enum kind_t { agree, diverge, budget_skip } kind = agree;
		bool budget_suspect = false; // only one side hit the budget (possible hang divergence, wall-clock noise more likely)
		bool three_way = false;
		bool trace_only = false;     // the outcomes differ only in their error traces' frame lines
		std::string odd;             // the side the other two agree against: "interp", "vm", "vm-ref"; "all" when no two agree
		std::string diff;            // its first line: "  odd: <side>" and " trace-only" where that holds
		run_outcome interp;          // the left side (the optimized vm in a vm_reference_pair)
		run_outcome vm;              // the right side (the reference vm in a vm_reference_pair)
		run_outcome ref;             // the three-way verdict's reference vm
	};

	inline const char* left_label(bool vm_reference_pair) { return vm_reference_pair ? "vm" : "interp"; }
	inline const char* right_label(bool vm_reference_pair) { return vm_reference_pair ? "vm-ref" : "vm"; }

	inline std::string first_difference(const std::string& a, const std::string& b, const std::string& la, const std::string& lb) {
		size_t i = 0;
		while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
		auto excerpt = [i](const std::string& s) {
			size_t begin = i > 40 ? i - 40 : 0;
			std::string e = s.substr(begin, 120);
			for (auto& c : e) if (c == '\n') c = '|';
			return e;
		};
		auto padded = [](std::string s) { s.resize(6, ' '); return s; };
		return "at byte " + std::to_string(i) +
			"\n      " + padded(la) + "(len " + std::to_string(a.size()) + "): ..." + excerpt(a) +
			"\n      " + padded(lb) + "(len " + std::to_string(b.size()) + "): ..." + excerpt(b);
	}
	inline std::string first_difference(const std::string& a, const std::string& b, bool vm_reference_pair = false) {
		return first_difference(a, b, left_label(vm_reference_pair), right_label(vm_reference_pair));
	}

	// a frame line of an error result ("  at f (<script>:3)")
	inline bool trace_line(const std::string& line) {
		const size_t s = line.find_first_not_of(' ');
		return s != std::string::npos && line.compare(s, 3, "at ") == 0 && line.back() == ')';
	}
	inline std::string without_trace_lines(const std::string& text) {
		std::string result;
		size_t at = 0;
		while (at <= text.size()) {
			size_t end = text.find('\n', at);
			if (end == std::string::npos) end = text.size();
			const std::string line = text.substr(at, end - at);
			if (!trace_line(line)) { result += line; result += '\n'; }
			at = end + 1;
		}
		return result;
	}

	// everything a run shows, as one text (stripped: the trace lines left out)
	inline std::string outcome_text(const run_outcome& r, bool stripped) {
		std::string result;
		for (size_t i = 0; i < r.segment_results.size(); ++i) {
			result += "segment " + std::to_string(i) + ": " + (stripped ? without_trace_lines(r.segment_results[i]) : r.segment_results[i]) + "\n";
			if (i < r.segment_globals.size()) { for (const auto& g : r.segment_globals[i]) { result += "  " + g + "\n"; } }
		}
		result += "printed:\n" + (stripped ? without_trace_lines(r.printed) : r.printed);
		result += r.alive ? "\nalive" : "\nDEAD";
		return result;
	}

	// what differs between two runs, side labels la / lb
	inline std::string outcome_difference(const run_outcome& a, const run_outcome& b, const std::string& la, const std::string& lb) {
		auto padded = [](std::string s) { s += ":"; s.resize(8, ' '); return s; };
		std::string diff;
		for (size_t i = 0; i < a.segment_results.size() && i < b.segment_results.size(); ++i) {
			if (a.segment_results[i] != b.segment_results[i]) {
				diff += "  segment " + std::to_string(i) + " result:\n    " + padded(la) + a.segment_results[i] + "\n    " + padded(lb) + b.segment_results[i] + "\n";
			}
			if (i < a.segment_globals.size() && i < b.segment_globals.size() && a.segment_globals[i] != b.segment_globals[i]) {
				const auto& ga = a.segment_globals[i];
				const auto& gb = b.segment_globals[i];
				for (size_t k = 0; k < std::max(ga.size(), gb.size()); ++k) {
					const std::string x = k < ga.size() ? ga[k] : "<none>", y = k < gb.size() ? gb[k] : "<none>";
					if (x != y) { diff += "  segment " + std::to_string(i) + " globals:\n    " + padded(la) + x + "\n    " + padded(lb) + y + "\n"; break; }
				}
			}
		}
		if (a.printed != b.printed) { diff += "  printed output differs " + first_difference(a.printed, b.printed, la, lb) + "\n"; }
		if (a.alive != b.alive) { diff += "  engine-alive-after: " + la + "=" + (a.alive ? "yes" : "NO") + " " + lb + "=" + (b.alive ? "yes" : "NO") + "\n"; }
		return diff;
	}

	// texts of an exception no script error is made of: one that reached a script is a defect, whoever agrees on it
	inline constexpr std::string_view k_internal_texts[] = { "Internal error", "bad variant access", "bad_weak_ptr", "unknown exception", "invalid vector subscript", "invalid map<K, T> key", "invalid string position" };

	// an agreed run in which every side broke a rule: it printed the violation marker or an internal text, or failed a segment that must run
	inline void self_check(const program& p, compare_result& cr) {
		const auto internal = [](const std::string& text) {
			return std::any_of(std::begin(k_internal_texts), std::end(k_internal_texts), [&](std::string_view piece) { return text.find(piece) != std::string::npos; });
		};
		std::string lines;
		for (size_t i = 0; i < cr.interp.segment_results.size(); ++i) {
			const std::string& result = cr.interp.segment_results[i];
			const bool must_run = i < p.labels.size() && p.labels[i] == k_forms_label;
			if (result.rfind("ERROR ", 0) == 0 && (must_run || internal(result))) { lines += "    segment " + std::to_string(i) + ": " + result + "\n"; }
		}
		if (cr.interp.printed.find(k_violation_marker) != std::string::npos || internal(cr.interp.printed)) {
			std::istringstream in(cr.interp.printed);
			for (std::string line; std::getline(in, line);) {
				if (line.find(k_violation_marker) != std::string::npos || internal(line)) { lines += "    " + line + "\n"; }
			}
		}
		if (lines.empty()) { return; }
		cr.kind = compare_result::diverge;
		cr.odd = "all";
		cr.diff = "  self-check: every side broke a rule the program checks\n" + lines;
	}

	// lowering: 0 each backend's default (the interpreter boxed against the vm lowered: the lowering's differential), 1 both boxed,
	// 2 both lowered (with the other two it pins lowered == boxed on both backends). vm_reference_pair: the optimized vm (the
	// switches as given) against the reference vm (every optimization off whatever the switches say), no interpreter
	inline compare_result compare_program(const program& p, double budget_seconds, bool proofs = true, bool param_alias = true, uint32_t miss_every = 0, int lowering = 0, bool vm_reference_pair = false, bool normalize = true) {
		compare_result cr;
		run_config interp_cfg;
		interp_cfg.use_vm = vm_reference_pair;
		interp_cfg.budget_seconds = budget_seconds;
		interp_cfg.proofs = proofs;
		interp_cfg.param_alias = param_alias;
		interp_cfg.normalize = normalize;
		interp_cfg.miss_every = miss_every;
		interp_cfg.lowering = lowering == 0 ? -1 : lowering == 2 ? 1 : 0;
		run_config vm_cfg = interp_cfg;
		vm_cfg.use_vm = true;
		vm_cfg.vm_reference = vm_reference_pair;
		cr.interp = run_program(p, interp_cfg);
		cr.vm = run_program(p, vm_cfg);
		cr.three_way = !vm_reference_pair;
		if (cr.three_way) {
			run_config ref_cfg = vm_cfg;
			ref_cfg.vm_reference = true;
			ref_cfg.miss_every = 0;
			cr.ref = run_program(p, ref_cfg);
		}
		const bool any_budget = cr.interp.budget_hit || cr.vm.budget_hit || (cr.three_way && cr.ref.budget_hit);
		if (any_budget) {
			// The budget is wall-clock: one side can time out while another squeaks
			// by, so budget programs are never findings. Flag one-sided hits for review.
			cr.kind = compare_result::budget_skip;
			cr.budget_suspect = !(cr.interp.budget_hit && cr.vm.budget_hit && (!cr.three_way || cr.ref.budget_hit));
			return cr;
		}
		const std::string li = left_label(vm_reference_pair), lv = right_label(vm_reference_pair);
		const std::string ti = outcome_text(cr.interp, false), tv = outcome_text(cr.vm, false);
		if (!cr.three_way) {
			if (ti == tv) { self_check(p, cr); return cr; }
			cr.kind = compare_result::diverge;
			cr.trace_only = outcome_text(cr.interp, true) == outcome_text(cr.vm, true);
			cr.diff = "  pair: " + li + " vs " + lv + (cr.trace_only ? " trace-only" : "") + "\n" + outcome_difference(cr.interp, cr.vm, li, lv);
			return cr;
		}
		const std::string tr = outcome_text(cr.ref, false);
		if (ti == tv && tv == tr) { self_check(p, cr); return cr; }
		cr.kind = compare_result::diverge;
		cr.trace_only = outcome_text(cr.interp, true) == outcome_text(cr.vm, true) && outcome_text(cr.vm, true) == outcome_text(cr.ref, true);
		if (ti == tv) cr.odd = "vm-ref";
		else if (ti == tr) cr.odd = "vm";
		else if (tv == tr) cr.odd = "interp";
		else cr.odd = "all";
		std::string diff = "  odd: " + cr.odd + (cr.trace_only ? " trace-only" : "") + "\n";
		if (cr.odd == "vm-ref") diff += outcome_difference(cr.vm, cr.ref, "vm", "vm-ref");
		else if (cr.odd == "interp") diff += outcome_difference(cr.interp, cr.vm, "interp", "vm");
		else diff += outcome_difference(cr.interp, cr.vm, "interp", "vm") + (cr.odd == "all" ? outcome_difference(cr.vm, cr.ref, "vm", "vm-ref") : std::string());
		cr.diff = diff;
		return cr;
	}

	// ------------------------------------------------------------------
	// Twins: a spelling of segment 0 that must print what segment 0 prints (the compose band writes them). A twin runs alone on the
	// optimized vm and is held to segment 0 of the three-way run (the frames' lines and the twin's own ZQ names left out: a twin moves
	// lines and declares its own); where the vm's twin differs, the interpreter's twin is held to the interpreter's segment 0 (a twin
	// that changes the interpreter's answer is a generator bug, "not-neutral") and the reference vm's to its own, which names the odd side.
	// ------------------------------------------------------------------
	struct twin_result {
		std::string name;
		std::string verdict;   // "agree", "differ", "not-neutral", "skip"
		std::string odd;       // with differ: "vm" (vm-reference holds) or "vm, vm-ref"
		std::string diff;      // the twin's header line ("  twin: <name>", the odd side) and what differs
	};

	inline std::string twin_view(const run_outcome& r) {
		if (r.segment_results.empty()) return "<none>";
		std::string result = without_trace_lines(r.segment_results[0]);
		if (!r.segment_globals.empty()) { for (const auto& g : r.segment_globals[0]) { if (g.rfind("ZQ", 0) != 0) result += "  " + g + "\n"; } }
		const size_t end = r.printed_marks.empty() ? r.printed.size() : r.printed_marks[0];
		return result + "printed:\n" + without_trace_lines(r.printed.substr(0, end));
	}

	inline twin_result check_twin(const program& p, const compare_result& cr, const std::string& name, const std::string& text, double budget_seconds,
	                              bool proofs = true, bool param_alias = true, int lowering = 0, bool normalize = true) {
		twin_result out;
		out.name = name;
		program q;
		q.seed = p.seed;
		q.files = p.files;
		q.segments = { text };
		q.labels = { "twin " + name };
		run_config cfg;
		cfg.budget_seconds = budget_seconds;
		cfg.proofs = proofs;
		cfg.param_alias = param_alias;
		cfg.normalize = normalize;
		cfg.lowering = lowering == 0 ? -1 : lowering == 2 ? 1 : 0;
		cfg.use_vm = true;
		const run_outcome vm = run_program(q, cfg);
		if (vm.budget_hit) { out.verdict = "skip"; return out; }
		const std::string mine = twin_view(cr.vm), theirs = twin_view(vm);
		if (mine == theirs) { out.verdict = "agree"; return out; }
		run_config interp_cfg = cfg;
		interp_cfg.use_vm = false;
		const run_outcome interp = run_program(q, interp_cfg);
		if (interp.budget_hit) { out.verdict = "skip"; return out; }
		if (twin_view(interp) != twin_view(cr.interp)) {
			out.verdict = "not-neutral";
			out.diff = "  twin: " + name + " not neutral: the interpreter's twin prints otherwise\n" +
			           "  printed differs " + first_difference(twin_view(cr.interp), twin_view(interp), "interp", "twin") + "\n";
			return out;
		}
		run_config ref_cfg = cfg;
		ref_cfg.vm_reference = true;
		const run_outcome ref = run_program(q, ref_cfg);
		out.verdict = "differ";
		out.odd = !ref.budget_hit && twin_view(ref) == twin_view(cr.ref) ? "vm" : "vm, vm-ref";
		out.diff = "  twin: " + name + " odd: " + out.odd + "\n  the vm's twin prints otherwise " + first_difference(mine, theirs, "vm", "twin") + "\n";
		return out;
	}

	// The bite twin: the program on the vm, each segment compiled from its source and from the bytes of the jaibite another engine made
	// of it (the path a runner's .cache takes); the two runs end alike and every chunk's manifest matches
	inline twin_result check_bite(const program& p, double budget_seconds, bool proofs = true, bool param_alias = true, int lowering = 0,
	                              bool normalize = true) {
		twin_result out;
		out.name = "bite";
		program q = p;
		q.twins.clear();
		std::string fresh_manifests, bite_manifests;
		auto sink_into = [](std::string& a_manifests) {
			return [&a_manifests](jai::engine& a_engine) {
				a_engine.disassembly_sink([&a_manifests](const std::string&, const std::string& a_manifest) { a_manifests += a_manifest + "\n"; });
			};
		};
		run_config cfg;
		cfg.budget_seconds = budget_seconds;
		cfg.proofs = proofs;
		cfg.param_alias = param_alias;
		cfg.normalize = normalize;
		cfg.lowering = lowering == 0 ? -1 : lowering == 2 ? 1 : 0;
		cfg.use_vm = true;
		cfg.on_engine = sink_into(fresh_manifests);
		const run_outcome fresh = run_program(q, cfg);
		run_config bite_cfg = cfg;
		bite_cfg.via_bite = true;
		bite_cfg.on_engine = sink_into(bite_manifests);
		const run_outcome loaded = run_program(q, bite_cfg);
		if (fresh.budget_hit || loaded.budget_hit) { out.verdict = "skip"; return out; }
		out.verdict = "differ";
		out.odd = "vm from its bite";
		if (outcome_text(fresh, false) != outcome_text(loaded, false)) {
			out.diff = "  twin: bite odd: vm from its bite\n" + outcome_difference(fresh, loaded, "fresh", "bite");
		} else if (fresh_manifests != bite_manifests) {
			out.diff = "  twin: bite odd: vm from its bite, listing only\n  the bite compiles otherwise " +
			           first_difference(fresh_manifests, bite_manifests, "fresh", "bite") + "\n";
		} else {
			out.verdict = "agree";
			out.odd.clear();
		}
		return out;
	}

	// ------------------------------------------------------------------
	// Metamorphic renaming: every generated name (a letter or two after an optional band prefix, then digits) gains a
	// suffix. Nothing the language defines may depend on a name's spelling, so the renamed program's outcome, with the
	// suffix taken back out, is the original's on the same backend.
	// ------------------------------------------------------------------
	inline const std::regex& generated_name_pattern() {
		static const std::regex pattern(R"(\b(u?[A-Za-z]{1,2}[0-9]+)\b)");
		return pattern;
	}

	inline program renamed(const program& p) {
		program out = p;
		for (auto& seg : out.segments) { seg = std::regex_replace(seg, generated_name_pattern(), "$1_r"); }
		return out;
	}

	inline std::string unrenamed(const std::string& text) {
		static const std::regex pattern(R"(\b(u?[A-Za-z]{1,2}[0-9]+)_r\b)");
		return std::regex_replace(text, pattern, "$1");
	}

	// A longer name moves every column after it: a location keeps its line and drops its column
	// (and a value's stream hash, taken over the names as the renamed program spelled them, string keys included)
	inline std::string without_columns(const std::string& text) {
		static const std::regex pattern(R"(:([0-9]+):([0-9]+))");
		static const std::regex hash(R"( #[0-9a-f]{16})");
		return std::regex_replace(std::regex_replace(text, pattern, ":$1:c"), hash, "");
	}

	// "" when the renamed run's outcome, names restored, is the original's
	inline std::string rename_difference(const run_outcome& original, const run_outcome& renamed_run) {
		std::string diff;
		for (size_t i = 0; i < original.segment_results.size() && i < renamed_run.segment_results.size(); ++i) {
			const std::string back = without_columns(unrenamed(renamed_run.segment_results[i]));
			const std::string mine = without_columns(original.segment_results[i]);
			if (mine != back) {
				diff += "  segment " + std::to_string(i) + " result:\n    original: " + mine + "\n    renamed:  " + back + "\n";
			}
		}
		for (size_t i = 0; i < original.segment_globals.size() && i < renamed_run.segment_globals.size(); ++i) {
			std::vector<std::string> back, mine;   // a longer name can sort elsewhere: compared as sets
			for (const auto& g : renamed_run.segment_globals[i]) back.push_back(without_columns(unrenamed(g)));
			for (const auto& g : original.segment_globals[i]) mine.push_back(without_columns(g));
			std::sort(back.begin(), back.end());
			std::sort(mine.begin(), mine.end());
			if (mine != back) { diff += "  segment " + std::to_string(i) + " globals differ\n"; }
		}
		const std::string printed = without_columns(unrenamed(renamed_run.printed));
		const std::string mine_printed = without_columns(original.printed);
		if (mine_printed != printed) { diff += "  printed output differs " + first_difference(mine_printed, printed) + "\n"; }
		if (original.alive != renamed_run.alive) { diff += "  engine-alive-after differs\n"; }
		return diff;
	}

	// Suppressions for known divergences, empty while none is open. An entry matches when every program needle appears in the
	// program text and every diff needle in the divergence summary; one list serves both pairs, and an entry's comment names the
	// side at fault (interp, vm, or an optimized vm lane against vm-ref). Fixing the divergence removes its entry.
	// A program needle starting "re:" is a regular expression (ECMAScript) searched in the program text. The diff's first line names
	// the odd side and whether only trace lines differ ("  odd: vm trace-only"), so an entry keys on its side through a diff needle.
	struct suppression {
		std::string id;
		std::string zoo;    // the repro that pins the defect
		std::string odd;    // the side at fault
		std::vector<std::string> program_needles;
		std::vector<std::string> diff_needles;
	};

	inline const std::vector<suppression>& known_suppressions() {
		static const std::vector<suppression> list = {
			// TEMPORARY, every entry: each names an open defect, its zoo row and its fix lane, and goes when that fix lands.
		};
		return list;
	}

	inline bool program_needle_found(const std::string& text, const std::string& needle) {
		if (needle.rfind("re:", 0) == 0) { return std::regex_search(text, std::regex(needle.substr(3))); }
		return text.find(needle) != std::string::npos;
	}

	inline std::string match_suppression(const program& p, const std::string& diff) {
		std::string text = p.joined();
		for (const auto& s : known_suppressions()) {
			bool ok = true;
			for (const auto& n : s.program_needles) {
				if (!program_needle_found(text, n)) { ok = false; break; }
			}
			if (ok) {
				for (const auto& n : s.diff_needles) {
					if (diff.find(n) == std::string::npos) { ok = false; break; }
				}
			}
			if (ok) return s.id;
		}
		return {};
	}

	// ------------------------------------------------------------------
	// Minimizer: greedy structural reduction over source lines. Candidate
	// programs that go parse-invalid simply stop diverging and are rejected,
	// so structural validity is enforced by the oracle itself.
	// ------------------------------------------------------------------
	using diverges_fn = std::function<bool(const program&)>;

	namespace detail_min {
		inline std::vector<std::string> split_lines(const std::string& s) {
			std::vector<std::string> lines;
			std::string cur;
			for (char c : s) {
				if (c == '\n') { lines.push_back(cur); cur.clear(); }
				else cur += c;
			}
			if (!cur.empty()) lines.push_back(cur);
			return lines;
		}
		inline std::string join_lines(const std::vector<std::string>& lines) {
			std::string out;
			for (const auto& l : lines) { out += l; out += '\n'; }
			return out;
		}
		inline int brace_delta(const std::string& line) {
			int d = 0;
			bool in_str = false;
			char quote = 0;
			for (size_t i = 0; i < line.size(); ++i) {
				char c = line[i];
				if (in_str) {
					if (c == '\\') { ++i; continue; }
					if (c == quote) in_str = false;
				} else if (c == '"' || c == '\'') {
					in_str = true; quote = c;
				} else if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
					break;
				} else if (c == '{') ++d;
				else if (c == '}') --d;
			}
			return d;
		}
	}

	struct minimize_stats { int checks = 0; int reductions = 0; };

	inline program minimize(program p, const diverges_fn& still_diverges, minimize_stats& stats, int max_checks = 600) {
		using namespace detail_min;
		auto check = [&](const program& cand) -> bool {
			if (stats.checks >= max_checks) return false;
			++stats.checks;
			return still_diverges(cand);
		};

		// Pass 0: drop whole segments (keep at least one).
		bool changed = true;
		while (changed && p.segments.size() > 1) {
			changed = false;
			for (size_t i = 0; i < p.segments.size() && p.segments.size() > 1; ++i) {
				program cand = p;
				cand.segments.erase(cand.segments.begin() + i);
				if (i < cand.labels.size()) cand.labels.erase(cand.labels.begin() + i);
				if (check(cand)) { p = cand; ++stats.reductions; changed = true; break; }
			}
		}

		for (size_t seg = 0; seg < p.segments.size(); ++seg) {
			bool outer_changed = true;
			while (outer_changed && stats.checks < max_checks) {
				outer_changed = false;
				auto lines = split_lines(p.segments[seg]);

				// Pass 1: ddmin-style chunk removal.
				for (size_t chunk = lines.size() / 2 ? lines.size() / 2 : 1; chunk >= 1; chunk /= 2) {
					for (size_t start = 0; start + chunk <= lines.size();) {
						std::vector<std::string> reduced;
						reduced.insert(reduced.end(), lines.begin(), lines.begin() + start);
						reduced.insert(reduced.end(), lines.begin() + start + chunk, lines.end());
						program cand = p;
						cand.segments[seg] = join_lines(reduced);
						if (check(cand)) {
							p = cand;
							lines = reduced;
							++stats.reductions;
							outer_changed = true;
						} else {
							start += chunk;
						}
					}
					if (chunk == 1) break;
				}

				// Pass 2: brace-block removal and unwrap (header line ... matching close).
				for (size_t i = 0; i < lines.size(); ++i) {
					if (brace_delta(lines[i]) <= 0) continue;
					int depth = 0;
					size_t close = i;
					bool found = false;
					for (size_t j = i; j < lines.size(); ++j) {
						depth += brace_delta(lines[j]);
						if (depth <= 0 && j > i) { close = j; found = true; break; }
					}
					if (!found) continue;
					// (a) remove whole block
					{
						std::vector<std::string> reduced(lines.begin(), lines.begin() + i);
						reduced.insert(reduced.end(), lines.begin() + close + 1, lines.end());
						program cand = p;
						cand.segments[seg] = join_lines(reduced);
						if (check(cand)) { p = cand; lines = reduced; ++stats.reductions; outer_changed = true; continue; }
					}
					// (b) unwrap: drop header + close, keep interior
					{
						std::vector<std::string> reduced(lines.begin(), lines.begin() + i);
						reduced.insert(reduced.end(), lines.begin() + i + 1, lines.begin() + close);
						reduced.insert(reduced.end(), lines.begin() + close + 1, lines.end());
						program cand = p;
						cand.segments[seg] = join_lines(reduced);
						if (check(cand)) { p = cand; lines = reduced; ++stats.reductions; outer_changed = true; }
					}
				}

				// Pass 3: per-line literal simplification (big ints -> 1, strings -> "s").
				for (size_t i = 0; i < lines.size(); ++i) {
					std::string simplified = lines[i];
					bool any = false;
					// shrink multi-digit integer literals
					std::string rebuilt;
					for (size_t j = 0; j < simplified.size();) {
						if (isdigit(static_cast<unsigned char>(simplified[j]))) {
							size_t k = j;
							while (k < simplified.size() && isdigit(static_cast<unsigned char>(simplified[k]))) ++k;
							bool is_float = (k < simplified.size() && simplified[k] == '.');
							if (!is_float && k - j > 1) { rebuilt += "1"; any = true; }
							else rebuilt += simplified.substr(j, k - j);
							j = k;
						} else {
							rebuilt += simplified[j];
							++j;
						}
					}
					if (!any) continue;
					auto candidate_lines = lines;
					candidate_lines[i] = rebuilt;
					program cand = p;
					cand.segments[seg] = join_lines(candidate_lines);
					if (check(cand)) { p = cand; lines = candidate_lines; ++stats.reductions; outer_changed = true; }
				}
			}
			p.segments[seg] = join_lines(split_lines(p.segments[seg]));
		}
		return p;
	}

	// Ready-to-paste Foundry test skeleton for a minimized repro (vm_reference_pair: the optimized vm against the reference vm)
	inline std::string foundry_skeleton(const program& p, const std::string& diff, bool vm_reference_pair = false) {
		std::ostringstream os;
		os << "// Divergence repro, fuzz seed " << p.seed << "\n";
		os << "// Diff observed:\n";
		std::istringstream ds(diff);
		std::string line;
		while (std::getline(ds, line)) os << "//   " << line << "\n";
		os << "test(\"fuzz_seed_" << p.seed << "_divergence\", [this]() {\n";
		os << "\tstd::string out[2];\n";
		os << "\tint idx = 0;\n";
		os << "\tfor (bool " << (vm_reference_pair ? "reference" : "use_vm") << " : {false, true}) {\n";
		os << "\t\tauto e = jai::engine::make();\n";
		if (vm_reference_pair) {
			os << "\t\te->set_backend(jai::backend_type::vm);\n";
			os << "\t\te->vm_reference_mode(reference);\n";
		} else {
			os << "\t\te->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);\n";
		}
		os << "\t\te->max_call_depth(jai::backend_type::vm, e->max_call_depth(jai::backend_type::interpreter));\n";
		os << "\t\te->execution_budget(0);\n";
		for (size_t i = 0; i < p.segments.size(); ++i) {
			os << "\t\ttry { out[idx] += e->execute(R\"__jai(" << (i < p.labels.size() && strict_label(p.labels[i]) ? "" : k_warn_region_prefix) << "\n" << p.segments[i] << ")__jai\").to_string(); }\n";
			os << "\t\tcatch (const std::exception& ex) { out[idx] += std::string(\"ERROR: \") + ex.what(); }\n";
		}
		os << "\t\t++idx;\n";
		os << "\t}\n";
		os << "\tcheck_eq(out[0], out[1], \"" << (vm_reference_pair ? "vm reference parity" : "backend parity") << ", fuzz seed " << p.seed << "\");\n";
		os << "});\n";
		return os.str();
	}

} // namespace jai::fuzz
