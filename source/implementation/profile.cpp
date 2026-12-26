// The script profiler's report: a session's per-backend states merged by text, its text tables and its speedscope document
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(_M_X64) || defined(_M_IX86)
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#endif

namespace jai {

namespace detail {

	int64_t profile_ticks_to_ns(int64_t a_ticks) noexcept {
		using period = std::chrono::steady_clock::period;
		if constexpr (period::num == 1 && period::den == 1000000000) {
			return a_ticks;
		} else {
			return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::duration(a_ticks)).count());
		}
	}

	int64_t profile_clock_now() noexcept { return std::chrono::steady_clock::now().time_since_epoch().count(); }

	uint64_t profile_stretch_clock() noexcept {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
		return __rdtsc();   // Windows' steady clock steps by 100 ns
#else
		return static_cast<uint64_t>(profile_clock_now());
#endif
	}

	namespace {
		std::string profile_function_key(std::string_view a_name, std::string_view a_file, uint32_t a_line, profile_kind a_kind) {
			std::string result;
			result.reserve(a_name.size() + a_file.size() + 16);
			result.append(a_name);
			result += '\x1f';
			result.append(a_file);
			result += '\x1f';
			result += std::to_string(a_line);
			result += '\x1f';
			result += static_cast<char>('0' + static_cast<int>(a_kind));
			return result;
		}
	}

	uint32_t profile_state::intern(std::string_view a_name, std::string_view a_file, uint32_t a_line, profile_kind a_kind) {
		std::string key = profile_function_key(a_name, a_file, a_line, a_kind);
		if (auto it = function_index.find(key); it != function_index.end()) { return it->second; }
		if (functions.size() >= k_profile_name_cap && a_kind != profile_kind::marker) {
			return intern("[other]", {}, 0, profile_kind::marker);
		}
		functions.push_back(function_row{std::string(a_name), std::string(a_file), a_line, a_kind, 0});
		const uint32_t result = static_cast<uint32_t>(functions.size() - 1);
		function_index.emplace(std::move(key), result);
		return result;
	}

	uint32_t profile_state::child(uint32_t a_parent, uint32_t a_function) {
		const uint64_t key = (static_cast<uint64_t>(a_parent) << 32) | a_function;
		if (auto it = children.find(key); it != children.end()) { return it->second; }
		if (nodes.size() >= k_profile_node_cap) {
			const uint32_t truncated = intern("[truncated]", {}, 0, profile_kind::marker);
			if (a_function == truncated || nodes[a_parent].function == truncated) { return a_parent; }
			const uint64_t truncated_key = (static_cast<uint64_t>(a_parent) << 32) | truncated;
			if (auto it = children.find(truncated_key); it != children.end()) { return it->second; }
			if (nodes.size() >= k_profile_node_cap + 4096) { return a_parent; }
			nodes.push_back(node_row{a_parent, truncated});
			return children.emplace(truncated_key, static_cast<uint32_t>(nodes.size() - 1)).first->second;
		}
		nodes.push_back(node_row{a_parent, a_function});
		return children.emplace(key, static_cast<uint32_t>(nodes.size() - 1)).first->second;
	}

	uint32_t profile_state::path(uint32_t a_from, const std::vector<profile_frame_key>& a_frames) {
		uint32_t result = a_from;
		for (const profile_frame_key& frame : a_frames) { result = child(result, intern(frame.name, frame.file, frame.line, frame.kind)); }
		return result;
	}

	void profile_state::charge(uint32_t a_node, uint32_t a_line_function, uint32_t a_line, uint64_t a_ns, bool a_late) {
		node_row& node = nodes[a_node];
		node.self_ns += a_ns;
		++node.samples;
		if (a_late) {
			node.late_ns += a_ns;
			late_ns += a_ns;
			++late_samples;
		}
		line_ns[(static_cast<uint64_t>(a_line_function) << 32) | a_line] += a_ns;
		sampled_ns += a_ns;
		++samples;
	}

	void profile_state::charge_host(uint32_t a_node, uint32_t a_line_function, uint32_t a_line, uint64_t a_ns) {
		nodes[a_node].self_ns += a_ns;
		if (a_line_function != UINT32_MAX) { line_ns[(static_cast<uint64_t>(a_line_function) << 32) | a_line] += a_ns; }
		sampled_ns += a_ns;
	}

	namespace {
		std::string_view profile_marker_name(std::string_view a_name) {
			if (a_name.size() <= k_profile_marker_name_bytes) { return a_name; }
			size_t cut = k_profile_marker_name_bytes;
			while (cut > 0 && (static_cast<unsigned char>(a_name[cut]) & 0xC0) == 0x80) { --cut; }
			return a_name.substr(0, cut);
		}

		profile_state::marker_memo& profile_memo_of(profile_state::marker_memo* a_memos, const void* a_site) {
			return a_memos[(reinterpret_cast<uintptr_t>(a_site) >> 4) % profile_state::k_marker_memos];
		}

		uint64_t profile_saturating_add(uint64_t a_sum, uint64_t a_by) { return a_by > UINT64_MAX - a_sum ? UINT64_MAX : a_sum + a_by; }
	}

	uint32_t profile_state::section_named(std::string_view a_name, const void* a_site) {
		const std::string_view name = profile_marker_name(a_name);
		marker_memo* memo = a_site ? &profile_memo_of(section_memos, a_site) : nullptr;
		if (memo && memo->site == a_site && memo->row < sections.size() && sections[memo->row].name == name) { return memo->row; }
		uint32_t result;
		if (auto it = section_index.find(name); it != section_index.end()) {
			result = it->second;
		} else if (sections.size() >= k_profile_name_cap && name != "[other]") {
			return section_named("[other]");
		} else {
			const uint32_t function = intern(name, {}, 0, name == "[other]" ? profile_kind::marker : profile_kind::section);
			sections.push_back(section_row{std::string(name), function, 0, 0});
			result = static_cast<uint32_t>(sections.size() - 1);
			section_index.emplace(std::string(name), result);
		}
		if (memo) { *memo = marker_memo{a_site, result}; }
		return result;
	}

	uint32_t profile_state::counter_named(std::string_view a_name, const void* a_site) {
		const std::string_view name = profile_marker_name(a_name);
		marker_memo* memo = a_site ? &profile_memo_of(counter_memos, a_site) : nullptr;
		if (memo && memo->site == a_site && memo->row < counters.size() && counters[memo->row].name == name) { return memo->row; }
		uint32_t result;
		if (auto it = counter_index.find(name); it != counter_index.end()) {
			result = it->second;
		} else if (counters.size() >= k_profile_name_cap && name != "[other]") {
			return counter_named("[other]");
		} else {
			counters.push_back(counter_row{std::string(name), 0});
			result = static_cast<uint32_t>(counters.size() - 1);
			counter_index.emplace(std::string(name), result);
		}
		if (memo) { *memo = marker_memo{a_site, result}; }
		return result;
	}

	void profile_state::count(std::string_view a_name, int64_t a_by, const void* a_site) {
		counter_row& row = counters[counter_named(a_name, a_site)];
		if (a_by > 0) { row.count = profile_saturating_add(row.count, static_cast<uint64_t>(a_by)); }
	}

	namespace {
		// a node no copy holds any more: its block parks on its state for the state's next section, on the state's thread; its state goes
		// last, since the node may be the state's last owner
		void profile_section_free(profile_section_record* a_record, control_block_base* a_cb) noexcept {
			std::shared_ptr<profile_state> state = std::move(a_record->state);
			a_record->~profile_section_record();
			if (a_cb->drop_weak() != 0 || a_cb->strong_count != 0) { return; }
			if (!JAI_ASAN_FREES_RECYCLED_BLOCKS && state && state->thread == std::this_thread::get_id() && state->parked_sections.size() < profile_state::k_parked_sections) {
#ifndef NDEBUG
				a_cb->magic = cb_magic_dead;
#endif
				state->parked_sections.push_back(static_cast<control_block<profile_section_record>*>(a_cb));
				return;
			}
			a_cb->dealloc_fn(a_cb);
		}

		strong_ptr<profile_section_record> profile_section_block(profile_state& a_state) {
			if (a_state.parked_sections.empty() || a_state.thread != std::this_thread::get_id()) { return make_strong<profile_section_record>(); }
			control_block<profile_section_record>* block = a_state.parked_sections.back();
			a_state.parked_sections.pop_back();
			block->strong_count = 1;
			block->weak_count = 1;
#ifndef NDEBUG
			block->magic = cb_magic_live;
#endif
			return adopt_pooled(new (block->storage) profile_section_record());
		}
	}

	profile_state::~profile_state() {
		for (control_block<profile_section_record>* block : parked_sections) {
#ifndef NDEBUG
			block->magic = cb_magic_live;
#endif
			block->dealloc_fn(block);
		}
	}

	strong_ptr<profile_section_record> profile_state::open_section(const std::shared_ptr<profile_state>& a_self, std::string_view a_name, const void* a_site) {
		profile_state& state = *a_self;
		strong_ptr<profile_section_record> result = profile_section_block(state);
		profile_section_record& record = *result;
		record.row = state.section_named(a_name, a_site);
		++state.sections[record.row].entries;
		record.state = a_self;
		record.epoch = state.epoch;
		record.running = true;
		state.thread = std::this_thread::get_id();
		if (state.sampler) {
			state.reap_sections();
			if (state.owner) {
				state.owner->profile_section_edge(&record);
			} else {
				state.last_tick = profile_clock_now();
			}
			record.since = state.last_tick;
			state.running.push_back(&record);
		}
		return result;
	}

	void profile_state::reap_sections() {
		std::shared_ptr<profile_state> held;   // a reaped node may hold the state's last count
		for (size_t i = 0; i < running.size();) {
			profile_section_record* record = running[i];
			const int64_t dropped = record->dropped.load(std::memory_order_acquire);
			if (dropped == 0) {
				++i;
				continue;
			}
			if (dropped > record->since) { sections[record->row].wall_ns += static_cast<uint64_t>(profile_ticks_to_ns(dropped - record->since)); }
			running.erase(running.begin() + static_cast<std::ptrdiff_t>(i));
			if (!held) { held = record->state; }
			profile_section_free(record, cb_from_object(record));
		}
	}

	void profile_state::end_sections() {
		std::vector<profile_section_record*> ended;
		ended.swap(running);
		++epoch;
		const int64_t now = ended.empty() ? 0 : profile_clock_now();
		std::shared_ptr<profile_state> held;   // a dropped node may hold the state's last count
		for (profile_section_record* record : ended) {
			const int64_t dropped = record->dropped.load(std::memory_order_acquire);
			const int64_t until = dropped != 0 ? dropped : now;
			if (until > record->since) { sections[record->row].wall_ns += static_cast<uint64_t>(profile_ticks_to_ns(until - record->since)); }
			record->running = false;
			if (dropped != 0) {
				if (!held) { held = record->state; }
				profile_section_free(record, cb_from_object(record));
			}
		}
	}

	bool profile_section_record::at_home() const {
		return state && epoch == state->epoch && state->thread == std::this_thread::get_id();
	}

	void profile_section_record::called() {
		if (at_home()) { state->marker_called(); }
	}

	// Stopped, the section is off the sampled stack and its stopwatch stands; the stretch it covered is charged with it still on the stack
	void profile_section_record::stop() {
		if (!running || !at_home()) { return; }
		running = false;
		if (!state->sampler) { return; }
		if (state->owner) {
			state->owner->profile_section_edge(nullptr);
		} else {
			state->last_tick = profile_clock_now();
		}
		if (state->last_tick > since) { state->sections[row].wall_ns += static_cast<uint64_t>(profile_ticks_to_ns(state->last_tick - since)); }
		std::vector<profile_section_record*>& open = state->running;
		for (size_t i = open.size(); i-- > 0;) {
			if (open[i] == this) {
				open.erase(open.begin() + static_cast<std::ptrdiff_t>(i));
				break;
			}
		}
	}

	void profile_section_record::start() {
		if (running || !at_home()) { return; }
		running = true;
		if (!state->sampler) { return; }
		if (state->owner) {
			state->owner->profile_section_edge(nullptr);
		} else {
			state->last_tick = profile_clock_now();
		}
		since = state->last_tick;
		state->running.push_back(this);
	}

	// The last copy's end closes the section where it stands. On another thread a running section stays on its state's list with the
	// clock in dropped, and the state closes it and frees the node (a parallel body dropping a section the engine's thread opened)
	void profile_section_record::last_release(profile_section_record* a_record, control_block_base* a_cb) noexcept {
		if (a_record->state && a_record->epoch == a_record->state->epoch) {
			if (a_record->state->thread == std::this_thread::get_id()) {
				a_record->stop();
			} else if (a_record->running && a_record->state->sampler) {
				a_record->dropped.store(profile_clock_now() | 1, std::memory_order_release);
				return;
			}
		}
		profile_section_free(a_record, a_cb);
	}

	struct profile_report_builder {
		static profile_report build(const std::vector<std::shared_ptr<profile_state>>& a_states, uint64_t a_wall_ns, std::string a_backend, int64_t a_now) {
			profile_report result;
			result.wall_ns_ = a_wall_ns;
			result.backend_ = std::move(a_backend);
			result.interval_ns_ = static_cast<uint64_t>(a_states.empty() ? k_profile_interval_ns : a_states.front()->interval_ns);
			result.tree_.push_back(profile_node{});
			std::unordered_map<std::string, uint32_t> function_index;
			std::unordered_map<uint64_t, uint32_t> node_index;
			std::unordered_map<uint64_t, uint64_t> line_ns;
			std::vector<uint32_t> function_map;
			std::vector<uint32_t> node_map;
			std::unordered_map<std::string, profile_section> sections;
			std::unordered_map<std::string, uint32_t> section_functions;
			std::unordered_map<std::string, uint64_t> counters;
			for (const auto& state : a_states) {
				if (!state) { continue; }
				const profile_state& s = *state;
				function_map.assign(s.functions.size(), 0);
				for (size_t i = 0; i < s.functions.size(); ++i) {
					const auto& f = s.functions[i];
					std::string key = profile_function_key(f.name, f.file, f.line, f.kind);
					auto it = function_index.find(key);
					if (it == function_index.end()) {
						result.functions_.push_back(profile_function{f.name, f.file, f.line, f.kind, 0});
						it = function_index.emplace(std::move(key), static_cast<uint32_t>(result.functions_.size() - 1)).first;
					}
					function_map[i] = it->second;
					result.functions_[it->second].calls += f.calls;
				}
				node_map.assign(s.nodes.size(), 0);
				for (size_t i = 1; i < s.nodes.size(); ++i) {
					const auto& n = s.nodes[i];
					const uint32_t parent = node_map[n.parent];
					const uint32_t function = function_map[n.function];
					const uint64_t key = (static_cast<uint64_t>(parent) << 32) | function;
					auto it = node_index.find(key);
					if (it == node_index.end()) {
						result.tree_.push_back(profile_node{parent, function, 0, 0, 0});
						it = node_index.emplace(key, static_cast<uint32_t>(result.tree_.size() - 1)).first;
					}
					node_map[i] = it->second;
					profile_node& merged = result.tree_[it->second];
					merged.self_ns += n.self_ns;
					merged.late_ns += n.late_ns;
					merged.samples += n.samples;
				}
				for (const auto& [key, ns] : s.line_ns) {
					const uint32_t function = function_map[static_cast<uint32_t>(key >> 32)];
					line_ns[(static_cast<uint64_t>(function) << 32) | (key & 0xFFFFFFFFu)] += ns;
				}
				for (const auto& section : s.sections) {
					profile_section& merged = sections[section.name];
					merged.name = section.name;
					merged.entries += section.entries;
					merged.wall_ns += section.wall_ns;
					section_functions[section.name] = function_map[section.function];
				}
				for (const auto& record : s.running) {
					const int64_t dropped = record->dropped.load(std::memory_order_acquire);
					const int64_t until = dropped != 0 ? dropped : a_now;
					if (until > record->since) { sections[s.sections[record->row].name].wall_ns += static_cast<uint64_t>(profile_ticks_to_ns(until - record->since)); }
				}
				for (const auto& counter : s.counters) {
					uint64_t& merged = counters[counter.name];
					merged = profile_saturating_add(merged, counter.count);
				}
				result.samples_ += s.samples;
				result.sampled_ns_ += s.sampled_ns;
				result.late_ns_ += s.late_ns;
				result.late_samples_ += s.late_samples;
				result.exact_cadence_ = result.exact_cadence_ || s.exact_cadence;
				result.debugger_armed_ = result.debugger_armed_ || s.debugger_armed;
				if (s.sampler) { ++result.threads_; }
			}
			result.sampled_ = result.samples_ != 0;
			// a section's sampled time: every path its row stands on
			for (size_t i = 1; i < result.tree_.size() && !sections.empty(); ++i) {
				if (result.tree_[i].self_ns == 0) { continue; }
				for (auto& [name, section] : sections) {
					const uint32_t function = section_functions[name];
					for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = result.tree_[at].parent) {
						if (result.tree_[at].function == function) {
							section.sampled_ns += result.tree_[i].self_ns;
							break;
						}
					}
				}
			}
			for (auto& [name, section] : sections) { result.sections_.push_back(std::move(section)); }
			std::sort(result.sections_.begin(), result.sections_.end(), [](const profile_section& a, const profile_section& b) { return a.name < b.name; });
			for (const auto& [name, count] : counters) { result.counters_.push_back(profile_counter{name, count}); }
			std::sort(result.counters_.begin(), result.counters_.end(), [](const profile_counter& a, const profile_counter& b) { return a.name < b.name; });
			for (const auto& [key, ns] : line_ns) { result.lines_.push_back(profile_line{static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(key & 0xFFFFFFFFu), ns}); }
			std::sort(result.lines_.begin(), result.lines_.end(), [](const profile_line& a, const profile_line& b) {
				return a.self_ns != b.self_ns ? a.self_ns > b.self_ns : a.function != b.function ? a.function < b.function : a.line < b.line;
			});
			return result;
		}
	};

	profile_report build_profile_report(const std::vector<std::shared_ptr<profile_state>>& a_states, uint64_t a_wall_ns, std::string a_backend, int64_t a_now) {
		return profile_report_builder::build(a_states, a_wall_ns, std::move(a_backend), a_now);
	}

	namespace {
		std::string profile_ms(uint64_t a_ns) {
			char text[32];
			std::snprintf(text, sizeof text, "%.1f", static_cast<double>(a_ns) / 1e6);
			return text;
		}

		std::string profile_percent(uint64_t a_part, uint64_t a_whole) {
			char text[32];
			std::snprintf(text, sizeof text, "%.1f", a_whole ? 100.0 * static_cast<double>(a_part) / static_cast<double>(a_whole) : 0.0);
			return text;
		}

		std::string profile_count_text(uint64_t a_count) {
			std::string digits = std::to_string(a_count);
			std::string result;
			for (size_t i = 0; i < digits.size(); ++i) {
				if (i != 0 && (digits.size() - i) % 3 == 0) { result += ','; }
				result += digits[i];
			}
			return result;
		}

		std::string profile_padded(const std::string& a_text, size_t a_width) {
			return a_text.size() >= a_width ? a_text : std::string(a_width - a_text.size(), ' ') + a_text;
		}

		std::string profile_shown_name(const profile_function& a_function) {
			switch (a_function.kind) {
			case profile_kind::host: return a_function.name + " (host)";
			case profile_kind::builtin: return a_function.name + " (builtin)";
			case profile_kind::section: return a_function.name + " (section)";
			default: return a_function.name;
			}
		}

		std::string profile_place(const profile_function& a_function) {
			if (a_function.file.empty()) { return {}; }
			const size_t slash = a_function.file.find_last_of("/\\");
			std::string result = slash == std::string::npos ? a_function.file : a_function.file.substr(slash + 1);
			if (a_function.line) { result += ':' + std::to_string(a_function.line); }
			return result;
		}

		std::string profile_json_text(const std::string& a_text) {
			std::string result;
			for (const char ch : a_text) {
				if (ch == '"' || ch == '\\') {
					result += '\\';
					result += ch;
				} else if (static_cast<unsigned char>(ch) < 0x20) {
					char escaped[8];
					std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(ch)));
					result += escaped;
				} else {
					result += ch;
				}
			}
			return result;
		}
	}

} // namespace detail

std::string profile_report::text(size_t top) const {
	using namespace detail;
	std::string result = "script profile (" + (backend_.empty() ? std::string("vm") : backend_) + "): ";
	if (!sampled_) {
		result += backend_ == "interpreter" ? "no samples: the interpreter backend does not sample\n" : "no samples\n";
	} else {
		result += profile_count_text(samples_) + " samples, " + profile_ms(sampled_ns_) + " ms sampled, " + profile_ms(interval_ns_) + " ms an interval";
		if (threads_ > 1) { result += ", " + std::to_string(threads_) + " threads in " + profile_ms(wall_ns_) + " ms"; }
		result += '\n';
		if (late_samples_) {
			result += "  " + profile_ms(late_ns_) + " ms late in " + profile_count_text(late_samples_) +
			          " samples: a poll gap longer than the interval (native code no row names, or a busy machine)\n";
		}
		if (exact_cadence_) { result += "  a step budget kept the polls' cadence: samples were charged where they fell, not to the callee they stood at\n"; }
		if (debugger_armed_) { result += "  a debugger was armed: the run took the hooked dispatcher\n"; }
	}
	std::vector<uint64_t> self(functions_.size(), 0), total(functions_.size(), 0), late(functions_.size(), 0);
	std::vector<uint32_t> seen;
	for (size_t i = 1; i < tree_.size(); ++i) {
		const profile_node& node = tree_[i];
		if (node.self_ns == 0) { continue; }
		self[node.function] += node.self_ns;
		late[node.function] += node.late_ns;
		seen.clear();
		for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = tree_[at].parent) {
			if (std::find(seen.begin(), seen.end(), tree_[at].function) == seen.end()) {
				seen.push_back(tree_[at].function);
				total[tree_[at].function] += node.self_ns;
			}
		}
	}
	std::vector<uint32_t> order;
	for (uint32_t i = 0; i < functions_.size(); ++i) {
		if (self[i] != 0 || total[i] != 0 || functions_[i].calls != 0) { order.push_back(i); }
	}
	std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return self[a] != self[b] ? self[a] > self[b] : total[a] != total[b] ? total[a] > total[b] : a < b; });
	if (!order.empty()) {
		result += "   self ms  self %  total %   late ms        calls  function\n";
		for (size_t k = 0; k < order.size() && k < top; ++k) {
			const uint32_t f = order[k];
			const profile_function& function = functions_[f];
			const bool native = function.kind == profile_kind::host || function.kind == profile_kind::builtin;
			std::string row = profile_padded(profile_ms(self[f]), 10) + profile_padded(profile_percent(self[f], sampled_ns_), 8) +
			                  profile_padded(profile_percent(total[f], sampled_ns_), 9) + profile_padded(profile_ms(late[f]), 10) +
			                  profile_padded(native ? profile_count_text(function.calls) : std::string(), 13) + "  " + profile_shown_name(function);
			const std::string place = profile_place(function);
			if (!place.empty()) { row += "  " + place; }
			result += row + '\n';
		}
	}
	if (!lines_.empty()) {
		result += "   self ms  self %  line\n";
		for (size_t k = 0; k < lines_.size() && k < top; ++k) {
			const profile_line& line = lines_[k];
			const profile_function& function = functions_[line.function];
			std::string place = profile_place(profile_function{std::string(), function.file, line.line});
			result += profile_padded(profile_ms(line.self_ns), 10) + profile_padded(profile_percent(line.self_ns, sampled_ns_), 8) + "  " +
			          (place.empty() ? std::string("?") : place) + "  " + profile_shown_name(function) + '\n';
		}
	}
	if (!sections_.empty()) {
		result += "   entries   wall ms  sampled ms  section\n";
		for (const profile_section& section : sections_) {
			result += profile_padded(profile_count_text(section.entries), 10) + profile_padded(profile_ms(section.wall_ns), 10) +
			          profile_padded(profile_ms(section.sampled_ns), 12) + "  " + section.name + '\n';
		}
	}
	if (!counters_.empty()) {
		result += "          count  counter\n";
		for (const profile_counter& counter : counters_) { result += profile_padded(profile_count_text(counter.count), 15) + "  " + counter.name + '\n'; }
	}
	return result;
}

std::string profile_report::speedscope() const {
	using namespace detail;
	std::string result = "{\"$schema\":\"https://www.speedscope.app/file-format-schema.json\",\"exporter\":\"jaiscript\",\"name\":\"jaiscript profile\","
	                     "\"activeProfileIndex\":0,\"shared\":{\"frames\":[";
	for (size_t i = 0; i < functions_.size(); ++i) {
		if (i) { result += ','; }
		const profile_function& function = functions_[i];
		result += "{\"name\":\"" + profile_json_text(profile_shown_name(function)) + "\"";
		if (!function.file.empty()) { result += ",\"file\":\"" + profile_json_text(function.file) + "\""; }
		if (function.line) { result += ",\"line\":" + std::to_string(function.line); }
		result += '}';
	}
	result += "]},\"profiles\":[{\"type\":\"sampled\",\"name\":\"" + profile_json_text(backend_.empty() ? std::string("vm") : backend_) +
	          "\",\"unit\":\"nanoseconds\",\"startValue\":0,\"endValue\":" + std::to_string(sampled_ns_) + ",\"samples\":[";
	std::string weights;
	std::vector<uint32_t> stack;
	bool first = true;
	for (size_t i = 1; i < tree_.size(); ++i) {
		if (tree_[i].self_ns == 0) { continue; }
		stack.clear();
		for (uint32_t at = static_cast<uint32_t>(i); at != 0; at = tree_[at].parent) { stack.push_back(tree_[at].function); }
		if (!first) {
			result += ',';
			weights += ',';
		}
		first = false;
		result += '[';
		for (size_t k = stack.size(); k-- > 0;) {
			result += std::to_string(stack[k]);
			if (k) { result += ','; }
		}
		result += ']';
		weights += std::to_string(tree_[i].self_ns);
	}
	result += "],\"weights\":[" + weights + "]}]}";
	return result;
}

} // namespace jai
