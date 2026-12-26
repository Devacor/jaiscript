// The vm's script profiler (detail/profiler.hpp): a sample at the budget poll's due half once a millisecond of script time has
// passed, the stack it stands on folded into the state's call tree, and the host calls' rows while profiling
#include <jaiscript/vm/vm_backend.hpp>
#include <jaiscript/vm/reg_chunk.hpp>
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/detail/profile_markers.hpp>
#include <jaiscript/detail/host_time.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <algorithm>
#include <string>

namespace jai::vm {

namespace {
	// a body the engine wrote around script (a parallel region's chunk loop): its time is its caller's row's
	bool profile_internal_chunk(const chunk& a_code) { return a_code.function_name.rfind("__jai_", 0) == 0; }

	detail::profile_frame_key profile_chunk_key(const chunk& a_code, bool a_top_level) {
		detail::profile_frame_key result;
		if (a_top_level || !a_code.is_function_body) {
			result.name = "<script>";
			for (const ast_node* stmt : a_code.stmt_nodes) {
				if (stmt) {
					result.file = stmt->location.filename;
					break;
				}
			}
			return result;
		}
		result.name = a_code.function_name.empty() ? std::string("<lambda>") : a_code.function_name;
		if (a_code.member_class) { result.name = a_code.member_class->get_name() + "." + result.name; }
		if (const source_location* entry = detail::body_entry_location(a_code.owner_body.get())) {
			result.file = entry->filename;
			result.line = static_cast<uint32_t>(entry->line);
		}
		return result;
	}
}

void vm_backend::profile_attach(std::shared_ptr<detail::profile_state> a_state) {
	if (profile_ && profile_->waiting.looks != 0) { profile_charge_waiting(); }
	profile_release();
	if (a_state) {
		a_state->sampler = true;
		a_state->owner = this;
		if (a_state->last_tick == 0) { a_state->last_tick = detail::profile_clock_now(); }
	}
	profile_ = std::move(a_state);
}

// the state's sections ask their edges of its owner: not of a backend that has let go of it
void vm_backend::profile_release() noexcept {
	if (profile_ && profile_->owner == this) { profile_->owner = nullptr; }
}

uint32_t vm_backend::profile_chunk_row(detail::profile_state& a_state, const chunk& a_code, bool a_top_level) const {
	detail::profile_state::chunk_memo& memo = a_state.chunk_rows[&a_code];
	if (memo.code && memo.code == a_code.code.data() && memo.size == a_code.code.size()) { return memo.function; }
	const detail::profile_frame_key key = profile_chunk_key(a_code, a_top_level);
	memo.code = a_code.code.data();
	memo.size = a_code.code.size();
	memo.function = a_state.intern(key.name, key.file, key.line, profile_kind::script);
	return memo.function;
}

// The stack as the state's path, from its root: every frame, the inlined leaves its instruction stands in, and the rows opened above
// it (a host call in progress, a running section); a deep stack keeps its outermost and innermost frames. leaf and line: the innermost
// script function and the line it stands at. a_returns: the innermost frame is at its return, where its instruction may be an earlier call's
// (a register return writes none), so it stands in no inlined leaf and its line is the function's
uint32_t vm_backend::profile_walk(detail::profile_state& a_state, uint32_t& a_leaf, uint32_t& a_line, bool a_returns) const {
	uint32_t result = a_state.root;
	a_leaf = 0;
	a_line = 0;
	const size_t count = frames_.size();
	const bool capped = count > detail::k_profile_walk_outer + detail::k_profile_walk_inner;
	for (size_t i = 0; i < count; ++i) {
		if (capped && i == detail::k_profile_walk_outer) {
			result = a_state.child(result, a_state.intern("[...]", {}, 0, profile_kind::marker));
			i = count - detail::k_profile_walk_inner;
		}
		const frame& fr = *frames_[i];
		if (fr.code && !profile_internal_chunk(*fr.code)) {
			const chunk& code = *fr.code;
			const uint32_t function = profile_chunk_row(a_state, code, fr.top_level);
			result = a_state.child(result, function);
			a_leaf = function;
			const bool returns = a_returns && i + 1 == count;
			const size_t ip = fr.ip;
			const ast_node* stmt = !returns && ip < code.stmt_nodes.size() ? code.stmt_nodes[ip] : nullptr;
			a_line = stmt ? static_cast<uint32_t>(stmt->location.line) : a_state.functions[function].line;
			for (const auto& section : a_state.running) {   // a running section stands above the frame that opened it
				if (section->frame == &fr && section->code == &code && section->dropped.load(std::memory_order_relaxed) == 0) {
					result = a_state.child(result, a_state.sections[section->row].function);
				}
			}
			reg_leaf_frame leaves[reg_chunk::k_leaf_levels];
			for (size_t k = fr.reg && !returns ? fr.reg->leaf_frames_at(fr.reg_pc, fr.ip, leaves) : 0; k-- > 0;) {
				const uint32_t inlined = profile_chunk_row(a_state, *leaves[k].code, false);
				result = a_state.child(result, inlined);
				a_leaf = inlined;
				const ast_node* const at = leaves[k].statement();
				a_line = at ? static_cast<uint32_t>(at->location.line) : a_state.functions[inlined].line;
			}
		}
		for (const detail::profile_state::open_row& row : a_state.open) {
			if (row.opener == i + 1 && row.running) { result = a_state.child(result, row.function); }
		}
	}
	return result;
}

// A section's edge (scoped, stop, start, its death) is a look at the clock: the time since the backend's last look joins the time
// since the last sample, which the polls sample. A stretch of the interval or more that no poll fell in (native code no row names) is
// charged here instead, to the stack as it stands: it ends on this side of the edge, so a section holds it or does not by where it
// ran, and it is late as the same stretch is at a poll. The budget tick is not touched: its cadence is the unprofiled program's
void vm_backend::profile_section_edge(detail::profile_section_record* a_opening) {
	if (!profile_) { return; }
	detail::profile_state& p = *profile_;
	const int64_t now = detail::profile_clock_now();
	int64_t gap = now > p.last_tick ? detail::profile_ticks_to_ns(now - p.last_tick) : 0;
	p.last_tick = now;
	const int64_t paid = std::min(gap, p.debt_ns);
	gap -= paid;
	p.debt_ns -= paid;
	p.script_ns += static_cast<uint64_t>(gap);
	p.acc_ns += gap;
	if (frames_.empty()) { return; }
	const frame& top = *frames_.back();
	if (a_opening && top.code) {
		a_opening->frame = &top;
		a_opening->code = top.code;
	}
	if (p.waiting.looks != 0) {
		profile_look(p, false);
		p.waiting.since = profile_stretch_now(p);
	}
	if (!p.every_poll && gap < p.interval_ns) { return; }
	uint32_t leaf = 0, line = 0;
	const uint32_t node = profile_walk(p, leaf, line);
	p.acc_ns -= gap;
	p.charge(node, leaf, line, p.every_poll ? 1 : static_cast<uint64_t>(gap), !p.every_poll);
}

void vm_backend::profile_path(std::vector<detail::profile_frame_key>& a_out) const {
	for (size_t i = 0; i < frames_.size(); ++i) {
		const frame* fr = frames_[i];
		if (!fr->code || profile_internal_chunk(*fr->code)) { continue; }
		a_out.push_back(profile_chunk_key(*fr->code, fr->top_level));
		reg_leaf_frame leaves[reg_chunk::k_leaf_levels];
		for (size_t k = fr->reg ? fr->reg->leaf_frames_at(fr->reg_pc, fr->ip, leaves) : 0; k-- > 0;) { a_out.push_back(profile_chunk_key(*leaves[k].code, false)); }
	}
}

// A host entry while profiling: one outside any host call this backend's script made starts the clock afresh (the host's own time
// between entries is not the script's) and keeps the tick it inherited, so the polls fall inside short entries in proportion to their
// ticks; under a step budget every entry starts its ticks at zero, as it does unprofiled
JAI_NOINLINE void vm_backend::profile_entry(int64_t a_now) {
	detail::profile_state& p = *profile_;
	if (limits_->step_budget != 0) { budget_tick_ = 0; }
	if (p.host_depth == 0) {
		p.last_tick = a_now;
		p.waiting.since = profile_stretch_now(p);
		p.host_rows.clear();
		p.last_host_row = UINT32_MAX;
	}
}

JAI_NOINLINE void vm_backend::profile_poll_look() {
	if (profile_->waiting.looks != 0 && !frames_.empty()) { profile_look(*profile_, false); }
}

JAI_NOINLINE void vm_backend::profile_poll() {
	detail::profile_state& p = *profile_;
	const int64_t now = limits_->sampled_now;
	int64_t gap = now > p.last_tick ? detail::profile_ticks_to_ns(now - p.last_tick) : 0;
	p.last_tick = now;
	++p.polls;
	if (debug_hook_) { p.debugger_armed = true; }
	const int64_t paid = std::min(gap, p.debt_ns);   // what the host calls were charged since the last poll is not the script's
	gap -= paid;
	p.debt_ns -= paid;
	p.script_ns += static_cast<uint64_t>(gap);
	profile_sample(p, gap);
	p.waiting.since = profile_stretch_now(p);
}

uint64_t vm_backend::profile_stretch_now(const detail::profile_state& a_state) const noexcept {
	return a_state.every_poll ? limits_->host_tick_skew : detail::profile_stretch_clock();
}

// A look while a sample waits: the stretch since the last look belongs to the stack as it stands, which at a call's entry is still the caller's and at a
// return the callee's, and takes the sample from the stretches before it as often as it is of them all. Who calls it reads the clock again when it is
// done, so what a look costs is no stretch's
void vm_backend::profile_look(detail::profile_state& a_state, bool a_returns) {
	detail::profile_state::waiting_sample& waiting = a_state.waiting;
	const uint64_t now = profile_stretch_now(a_state);
	const uint64_t stretch = now > waiting.since ? now - waiting.since : 0;
	waiting.seen += stretch;
	if (stretch != 0 && a_state.random() % waiting.seen < stretch) { waiting.node = profile_walk(a_state, waiting.function, waiting.line, a_returns); }
}

// The stack is cut at from while its mirror of the minted places does not hold (vm_backend::retire_minted_elem_places): a waiting sample raises it, so
// that every return comes here
JAI_NOINLINE void vm_backend::profile_return(size_t from) noexcept {
	const bool waits = profile_ && profile_->waiting.looks != 0;
	const bool returns = waits && !frames_.empty() && !frames_.back()->top_level && from <= frames_.back()->stack_base;   // else operands a statement leaves
	if (returns) { try { profile_look(*profile_, true); } catch (...) {} }
	stack_.minted_elem_top = places_.minted_elem_top;
	if (from < places_.minted_elem_top) { retire_minted_elem_places(from); }
	if (waits) { stack_.minted_elem_top = SIZE_MAX; }
	if (returns) { profile_->waiting.since = profile_stretch_now(*profile_); }
}

// Every due poll adds its gap to the time since the last sample; past the interval a sample is due, and waits for the looks that choose its stack.
// Then the next due poll takes a random phase. A step budget keeps the cadence exact instead: the sample is charged where it fell
void vm_backend::profile_sample(detail::profile_state& a_state, int64_t a_gap_ns) {
	detail::profile_state& p = a_state;
	p.acc_ns += a_gap_ns;
	const bool late = !p.every_poll && a_gap_ns >= p.interval_ns;
	if (p.waiting.looks != 0) {
		p.waiting.late |= late;
		if (--p.waiting.looks != 0 && (p.every_poll || p.acc_ns < p.waiting.until_ns)) {
			budget_tick_ = 1023;
			stack_.minted_elem_top = SIZE_MAX;
		} else {
			profile_charge_waiting();
			budget_tick_ = detail::profile_state::k_sample_looks + p.phase();
		}
		return;
	}
	if ((!p.every_poll && p.acc_ns < p.interval_ns) || frames_.empty()) { return; }
	uint32_t leaf = 0, line = 0;
	const uint32_t node = profile_walk(p, leaf, line);
	if (limits_->step_budget != 0) {
		p.exact_cadence = true;
		p.charge(node, leaf, line, p.every_poll ? 1 : static_cast<uint64_t>(p.acc_ns), late);
		p.acc_ns = 0;
		return;
	}
	p.waiting = detail::profile_state::waiting_sample{detail::profile_state::k_sample_looks, late, node, leaf, line, p.acc_ns + p.interval_ns};
	budget_tick_ = 1023;
	stack_.minted_elem_top = SIZE_MAX;
}

void vm_backend::profile_charge_waiting() {
	detail::profile_state& p = *profile_;
	p.charge(p.waiting.node, p.waiting.function, p.waiting.line, p.every_poll ? 1 : static_cast<uint64_t>(p.acc_ns), p.waiting.late);
	p.waiting.looks = 0;
	p.acc_ns = 0;
	stack_.minted_elem_top = places_.minted_elem_top;
}

// The call site of the call instruction a frame stands at
const call_site* vm_backend::profile_site_at(const frame& a_frame) const {
	if (!a_frame.code) { return nullptr; }
	const chunk& code = *a_frame.code;
	for (size_t ip = a_frame.ip; ip < code.code.size() && ip <= a_frame.ip + 1; ++ip) {
		const vm_instruction& ins = code.code[ip];
		if (ins.op == opcode::op_call_from_scratch) { return ins.b < code.call_sites.size() ? &code.call_sites[ins.b] : nullptr; }
	}
	return nullptr;
}

// a builtin method's name: its receiver kind and the name its registry holds it under
std::string vm_backend::profile_builtin_name(const void* a_method) const {
	const std::pair<const std::unordered_map<uint64_t, builtin_method>*, const char*> registries[] = {
		{&builtins_.array_methods, "array"}, {&builtins_.map_methods, "map"}, {&builtins_.string_methods, "string"}, {&builtins_.utf8_methods, "utf8_string"},
		{&builtins_.weak_ptr_methods, "weak_ptr"}, {&builtins_.shared_ptr_methods, "shared_ptr"}};
	for (const auto& [registry, receiver] : registries) {
		for (const auto& [id, method] : *registry) {
			if (&method == a_method) { return std::string(receiver) + "." + std::string(symbolizer_->get_string(id)); }
		}
	}
	return "[builtin]";
}

uint32_t vm_backend::profile_host_row(detail::profile_state& a_state, const host_call_key& a_key) const {
	const detail::profile_state::host_key key{a_key.site, a_key.detail, a_key.kind};
	if (a_state.last_host_row != UINT32_MAX && a_state.last_host_key == key) { return a_state.last_host_row; }
	uint32_t result;
	if (auto it = a_state.host_rows.find(key); it != a_state.host_rows.end()) {
		result = it->second;
	} else {
		std::string name;
		profile_kind kind = profile_kind::host;
		if (a_key.kind == k_profile_sleep) {
			name = "[sleep]";
			kind = profile_kind::marker;
		} else {
			const chunk* code = a_key.code ? a_key.code : frames_.empty() ? nullptr : frames_.back()->code;
			const call_site* site = a_key.site;
			if (code && site && !(site >= code->call_sites.data() && site < code->call_sites.data() + code->call_sites.size())) { code = nullptr; }
			std::string member;
			std::string callee;
			if (code && site) {
				if (site->member_node != k_invalid_u32 && site->member_node < code->nodes.size()) {
					member = static_cast<const member_expr*>(code->nodes[site->member_node].get())->member;
				}
				if (site->call_node != k_invalid_u32 && site->call_node < code->nodes.size()) {
					const expression* written = detail::written_operand(static_cast<const call_expr*>(code->nodes[site->call_node].get())->callee.get());
					if (written && written->get_type() == node_type::identifier_expr) { callee = static_cast<const identifier_expr*>(written)->name; }
					else if (written && written->get_type() == node_type::member_expr) { callee = static_cast<const member_expr*>(written)->member; }
				}
			}
			switch (a_key.kind) {
			case k_profile_host_method:
				name = (a_key.detail ? static_cast<const class_definition*>(a_key.detail)->get_name() : std::string("?")) + "." + (member.empty() ? callee : member);
				break;
			case k_profile_builtin:
				name = profile_builtin_name(a_key.detail);
				kind = profile_kind::builtin;
				break;
			default:
				name = callee.empty() ? (member.empty() ? std::string("[native]") : member) : callee;
				break;
			}
		}
		result = a_state.intern(name, {}, 0, kind);
		a_state.host_rows.emplace(key, result);
	}
	a_state.last_host_key = key;
	a_state.last_host_row = result;
	return result;
}

JAI_NOINLINE checked_result<script_value> vm_backend::profiled_host_invoke(const call_site& a_site, const script_value* a_args, size_t a_argc) {
	profile_host_scope scope(*this, host_call_key{&a_site, nullptr, nullptr, k_profile_host_function});
	return a_site.ic_host_invoke(a_site.ic_host_target, a_args, a_argc);
}

JAI_NOINLINE bool vm_backend::profiled_host_scalar(const call_site& a_site, const int64_t* a_words, int64_t* a_result) {
	profile_host_scope scope(*this, host_call_key{&a_site, nullptr, nullptr, k_profile_host_function});
	scope.counted = a_site.ic_host_scalar(a_site.ic_host_target, a_words, a_result);
	return scope.counted;
}

// the direct entry exec_call_from_scratch_general tries at its call instruction, whose site names the call
JAI_NOINLINE bool vm_backend::profiled_host_direct(const script_function& a_callee, const script_value* a_args, size_t a_argc,
                                                   std::optional<checked_result<script_value>>& a_out) {
	const call_site* site = frames_.empty() ? nullptr : profile_site_at(*frames_.back());
	profile_host_scope scope(*this, host_call_key{site, site ? nullptr : &a_callee, nullptr, k_profile_host_function});
	scope.counted = a_callee.target<engine::overload_dispatch>()->try_direct(a_args, a_argc, a_out);
	return scope.counted;
}

// a builtin's row is keyed by its registry entry, which names it
JAI_NOINLINE checked_result<script_value> vm_backend::profiled_builtin(const builtin_method& a_method, const builtin_method_context& a_ctx, script_value& a_self,
                                                                       const std::vector<script_value>& a_args) {
	profile_host_scope scope(*this, host_call_key{nullptr, &a_method, nullptr, k_profile_builtin});
	return a_method(a_ctx, a_self, a_args);
}

JAI_NOINLINE bool vm_backend::profiled_native_entry(const call_site& a_site, const class_definition* a_class, const class_definition::native_entry& a_entry,
                                                    void* a_self, const script_value& a_receiver, script_value* a_args, size_t a_argc, script_value& a_out) {
	profile_host_scope scope(*this, host_call_key{&a_site, a_class, nullptr, k_profile_host_method});
	scope.counted = a_entry(a_self, a_receiver, a_args, a_argc, a_out);
	return scope.counted;
}

JAI_NOINLINE checked_result<script_value> vm_backend::profiled_sleep(const script_value& a_seconds) {
	profile_host_scope scope(*this, host_call_key{nullptr, nullptr, nullptr, k_profile_sleep});
	return engine_->sleep_builtin(a_seconds);
}

vm_backend::profile_host_scope::profile_host_scope(vm_backend& a_vm, const host_call_key& a_key) : vm(a_vm), state(a_vm.profile_) {
	detail::profile_state& p = *state;
	function = vm.profile_host_row(p, a_key);
	open_index = p.open.size();
	p.open.push_back(detail::profile_state::open_row{function, vm.frames_.size(), true});
	++p.host_depth;
	script_at_open = p.script_ns;
	if (p.waiting.looks != 0) { stretch_at_open = vm.profile_stretch_now(p); }
	since_ticks = detail::host_ticks_now(*vm.limits_);
}

// The call's coarse-clock ticks less the script its callbacks ran (the polls inside counted that) are the row's own, charged under the
// stack as it stands with the row still open, and owed by the next polls' gaps. A marker's call (profile_state::marker_called) is
// neither counted nor charged
vm_backend::profile_host_scope::~profile_host_scope() {
	const uint64_t ticks = detail::host_ticks_now(*vm.limits_) - since_ticks;
	detail::profile_state& p = *state;
	const bool marker = p.marker_host_depth != 0 && p.marker_host_depth == p.host_depth;
	if (marker) { p.marker_host_depth = 0; }
	try {
		if (counted && !marker) { ++p.functions[function].calls; }
		const int64_t own = static_cast<int64_t>(ticks) * detail::k_host_tick_nanoseconds - static_cast<int64_t>(p.script_ns - script_at_open);
		if (!marker && own > 0 && !p.every_poll && open_index < p.open.size()) {
			uint32_t leaf = 0, line = 0;
			const uint32_t node = vm.profile_walk(p, leaf, line);
			p.charge_host(node, leaf, line, static_cast<uint64_t>(own));
			p.debt_ns += own;
		}
	} catch (...) {
	}
	if (p.waiting.looks != 0) {   // the host's time is no stretch of the script's
		const uint64_t now = vm.profile_stretch_now(p);
		p.waiting.since = p.waiting.since < stretch_at_open ? p.waiting.since + (now - stretch_at_open) : now;
	}
	--p.host_depth;
	if (open_index < p.open.size()) { p.open.resize(open_index); }
}

} // namespace jai::vm
