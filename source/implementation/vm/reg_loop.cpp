#include <jaiscript/vm/vm_backend.hpp>
#include <jaiscript/vm/reg_chunk.hpp>
#include <jaiscript/vm/reg_compiler.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/detail/integer_ops.hpp>
#include <jaiscript/detail/shared_word.hpp>
#include <jaiscript/detail/scalar_ops.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/cast_kernel.hpp>
#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/construction.hpp>
#include <jaiscript/detail/aggregate_init.hpp>
#include <jaiscript/detail/enum_value.hpp>
#include <jaiscript/detail/capture_ladder.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/cast_kernel.hpp>
#include <jaiscript/detail/enum_flags.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <jaiscript/detail/receiver_path.hpp>
#include <jaiscript/detail/host_member_access.hpp>
#include <jaiscript/detail/release_machine.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/function_overloads.hpp>
#include <jaiscript/detail/type_proofs.hpp>
#include <jaiscript/core/script_class.hpp>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>

namespace jai::vm {

namespace reg_detail {

	// Which orders each compare holds in: bit 0 less, 1 equal, 2 greater, 3 unordered; the row is reg_cmp, and under k_cmp_when_false its complement,
	// so a branch is taken by one lookup and no jump on the operator
	constexpr uint64_t k_cmp_orders = 0x1ull | 0x3ull << 4 | 0x2ull << 8 | 0xDull << 12 | 0x4ull << 16 | 0x6ull << 20 |
	                                  0xEull << 32 | 0xCull << 36 | 0xDull << 40 | 0x2ull << 44 | 0xBull << 48 | 0x9ull << 52;
	static_assert(static_cast<int>(reg_cmp::lt) == 0 && static_cast<int>(reg_cmp::le) == 1 && static_cast<int>(reg_cmp::eq) == 2 && static_cast<int>(reg_cmp::ne) == 3 &&
	              static_cast<int>(reg_cmp::gt) == 4 && static_cast<int>(reg_cmp::ge) == 5 && k_cmp_when_false == 8);

	JAI_FORCEINLINE bool eval_cmp_i(script_int a, script_int b, uint8_t op) noexcept {
		const unsigned order = static_cast<unsigned>(a >= b) + static_cast<unsigned>(a > b);
		return ((k_cmp_orders >> ((op & 0x0Fu) * 4 + order)) & 1) != 0;
	}

	JAI_FORCEINLINE bool eval_cmp_f(script_float a, script_float b, uint8_t op) noexcept {
		const bool less = a < b, not_less = a >= b;
		const unsigned order = static_cast<unsigned>(not_less) + static_cast<unsigned>(a > b) + 3u * static_cast<unsigned>(!(less | not_less));
		return ((k_cmp_orders >> ((op & 0x0Fu) * 4 + order)) & 1) != 0;
	}

	JAI_FORCEINLINE bool eval_cmp_sv(std::string_view a, std::string_view b, uint8_t op) noexcept {
		switch (static_cast<reg_cmp>(op)) {
			case reg_cmp::eq: return a == b;
			case reg_cmp::ne: return a != b;
			case reg_cmp::lt: return a < b;
			case reg_cmp::le: return a <= b;
			case reg_cmp::gt: return a > b;
			case reg_cmp::ge: return a >= b;
			default: return false;
		}
	}

	// a plain int, under the canonical stamp, a var's or none (vm_backend::int_plain): never an enum's value
	JAI_FORCEINLINE bool plain_int_word(uint64_t held, uint64_t int_hdr, uint64_t any_int_hdr) noexcept {
		return held == int_hdr || held == any_int_hdr || held == script_value::TYPEID_INT;
	}
	// A number as a float slot takes it: false for an enum's value and all else
	JAI_FORCEINLINE bool number_for_float(const script_value& v, uint64_t int_hdr, uint64_t any_int_hdr, script_float& out) noexcept {
		if (v.raw_storage_index() == script_value::TYPEID_FLOAT) { out = v.unchecked_float_payload(); return true; }
		if (!plain_int_word(v.header_word(), int_hdr, any_int_hdr)) { return false; }
		out = static_cast<script_float>(v.unchecked_int_payload());
		return true;
	}

	// The header a value under held goes on under where GUARD_KIND asks want of it, no value's word where it is not that. words: word_of_kind_
	JAI_FORCEINLINE uint64_t guarded_word(uint64_t held, uint8_t want, const uint64_t* words) noexcept {
		constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		const uint8_t kind = script_value::header_kind(held);
		const uint64_t of_var = words[k_guard_var] ^ kind;
		if (kind == script_value::TYPEID_NULL) { return want == k_guard_plain ? held : want == k_guard_var && (held == 0 || held == of_var) ? of_var : ~uint64_t{0}; }
		if (!((k_scalars >> kind) & 1u)) { return ~uint64_t{0}; }
		if (want == k_guard_plain || want == k_guard_scalar) { return held; }
		if (want == k_guard_var) { return held == words[kind] || held == of_var ? of_var : ~uint64_t{0}; }
		return want == kind && plain_int_word(held, words[kind], of_var) ? words[kind] : ~uint64_t{0};
	}

	// cell op= v for + - and *, an int over an int or a number over a float, under the stamp the cell holds (compound_scalar_in_place's rows). false: nothing written
	JAI_FORCEINLINE bool compound_number(script_value& cell, const script_value& v, uint32_t kind, uint64_t int_hdr, uint64_t any_int_hdr) noexcept {
		const size_t vk = v.raw_storage_index();
		if (plain_int_word(cell.header_word(), int_hdr, any_int_hdr) && vk == script_value::TYPEID_INT) {
			const script_int l = cell.unchecked_int_payload(), r = v.unchecked_int_payload();
			script_int out = 0;
			if (!(kind == compound_plus ? ints::try_add(l, r, out) : kind == compound_minus ? ints::try_sub(l, r, out) : ints::try_mul(l, r, out))) { return false; }
			cell.unchecked_set_payload_bits(out);
			return true;
		}
		if (cell.raw_storage_index() != script_value::TYPEID_FLOAT || (vk != script_value::TYPEID_FLOAT && vk != script_value::TYPEID_INT)) { return false; }
		const script_float l = cell.unchecked_float_payload(), r = vk == script_value::TYPEID_FLOAT ? v.unchecked_float_payload() : static_cast<script_float>(v.unchecked_int_payload());
		cell.unchecked_set_payload_bits(std::bit_cast<int64_t>(kind == compound_plus ? l + r : kind == compound_minus ? l - r : l * r));
		return true;
	}

	// One operator over two numbers or chars of no proven kind, a var's among them, each by its header word and bits: they own nothing, so no operand is
	// released and the result lands as it is. false: another operand or operator, or a fault
	JAI_FORCEINLINE bool numbers_combined(script_value& to, uint64_t left_word, int64_t left, uint64_t right_word, int64_t right, token_type how, uint64_t int_hdr, uint64_t any_int_hdr, uint64_t float_hdr) noexcept {
		// a value each: under /sdl MSVC refuses the tail call of a step that hands a local's address on
		const auto whole = [&](uint64_t word) { return plain_int_word(word, int_hdr, any_int_hdr) || script_value::header_kind(word) == script_value::TYPEID_CHAR; };   // by kind: a range-for's auto char carries no stamp
		const auto number = [](uint64_t word, int64_t bits) -> script_int { return script_value::header_kind(word) == script_value::TYPEID_CHAR ? bits & 0xFF : bits; };   // a mask: a cast to a byte makes MSVC keep the operand on the stack in parts
		const bool left_whole = whole(left_word), right_whole = whole(right_word);
		if (left_whole && right_whole) {
			const script_int l = number(left_word, left), r = number(right_word, right);
			const auto land = [&](script_int made) JAI_FORCEINLINE_LAMBDA { to.unchecked_land_word(made, int_hdr); return true; };
			const auto arith = [&](token_type op) JAI_FORCEINLINE_LAMBDA { script_int made; return detail::int_arith(op, l, r, made) == detail::scalar_fault::none && land(made); };
			switch (how) {
				case token_type::ampersand: return land(l & r);
				case token_type::pipe: return land(l | r);
				case token_type::caret: return land(l ^ r);
				case token_type::left_shift: { script_int made; return ints::try_shl(l, r, made) && land(made); }
				case token_type::right_shift: { script_int made; return ints::try_shr(l, r, made) && land(made); }
				case token_type::plus: return arith(token_type::plus);
				case token_type::minus: return arith(token_type::minus);
				case token_type::star: return arith(token_type::star);
				case token_type::slash: return arith(token_type::slash);
				case token_type::percent: return arith(token_type::percent);
				default: return false;
			}
		}
		const auto real = [&](uint64_t word) { return word == float_hdr || word == (any_int_hdr ^ script_value::TYPEID_INT ^ script_value::TYPEID_FLOAT) || word == script_value::TYPEID_FLOAT; };
		if ((!left_whole && !real(left_word)) || (!right_whole && !real(right_word))) { return false; }
		const script_float x = left_whole ? static_cast<script_float>(number(left_word, left)) : std::bit_cast<script_float>(left);
		const script_float y = right_whole ? static_cast<script_float>(number(right_word, right)) : std::bit_cast<script_float>(right);
		script_float made;
		switch (how) {
			case token_type::plus: made = x + y; break;
			case token_type::minus: made = x - y; break;
			case token_type::star: made = x * y; break;
			case token_type::slash: made = x / y; break;
			case token_type::percent: made = std::fmod(x, y); break;
			default: return false;
		}
		to.unchecked_land_word(std::bit_cast<int64_t>(made), float_hdr);
		return true;
	}

	// two ints under one header (plain, or one enum's values), which own nothing: no operand is released
	JAI_FORCEINLINE bool try_same_header_ints(const script_value& lv, const script_value& rv, uint8_t cmp_op, bool& out_res) noexcept {
		const uint64_t lhw = lv.header_word();
		if (lhw != rv.header_word() || script_value::header_kind(lhw) != script_value::TYPEID_INT) [[unlikely]] { return false; }
		out_res = eval_cmp_i(lv.unchecked_int_payload(), rv.unchecked_int_payload(), cmp_op);
		return true;
	}

	// custom: the engine holds an operator a host registered as a function, which may take an object beside any other operand
	JAI_FORCEINLINE bool try_fast_cmp(const script_value& lv, const script_value& rv, uint8_t cmp_op,
	                                  uint64_t int_hdr, uint64_t any_int_hdr, bool custom, bool& out_res) noexcept {
		const size_t li = lv.raw_storage_index();
		const size_t ri = rv.raw_storage_index();
		if (li == script_value::TYPEID_NULL || ri == script_value::TYPEID_NULL) {
			if (cmp_op != static_cast<uint8_t>(reg_cmp::eq) && cmp_op != static_cast<uint8_t>(reg_cmp::ne)) { return false; }
			const bool want_eq = cmp_op == static_cast<uint8_t>(reg_cmp::eq);
			if (li == ri) { out_res = want_eq; return true; }
			const script_value& other = li == script_value::TYPEID_NULL ? rv : lv;
			constexpr uint32_t k_never_null = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) |
			                                  (1u << script_value::TYPEID_CHAR) | (1u << script_value::TYPEID_STRING) | (1u << script_value::TYPEID_ARRAY) |
			                                  (1u << script_value::TYPEID_MAP);
			const size_t oi = li ^ ri ^ script_value::TYPEID_NULL;
			if (oi == script_value::TYPEID_OBJECT ? !custom && other.unchecked_object_handle() && other.unchecked_object_handle()->is_instance() : ((k_never_null >> oi) & 1u) != 0) {
				out_res = !want_eq;
				return true;
			}
			return false;
		}
		switch (li) {
			case script_value::TYPEID_INT: {
				const uint64_t lhw = lv.header_word(), rhw = rv.header_word();
				const bool plain = plain_int_word(lhw, int_hdr, any_int_hdr);
				if (lhw == rhw || (plain && plain_int_word(rhw, int_hdr, any_int_hdr))) [[likely]] {
					out_res = eval_cmp_i(lv.unchecked_int_payload(), rv.unchecked_int_payload(), cmp_op);
					return true;
				}
				if (!plain || ri != script_value::TYPEID_FLOAT) { return false; }
				out_res = eval_cmp_f(static_cast<script_float>(lv.unchecked_int_payload()), rv.unchecked_float_payload(), cmp_op);
				return true;
			}
			case script_value::TYPEID_FLOAT: {
				if (ri != script_value::TYPEID_FLOAT && !plain_int_word(rv.header_word(), int_hdr, any_int_hdr)) { return false; }
				const script_float r = ri == script_value::TYPEID_FLOAT ? rv.unchecked_float_payload() : static_cast<script_float>(rv.unchecked_int_payload());
				out_res = eval_cmp_f(lv.unchecked_float_payload(), r, cmp_op);
				return true;
			}
			case script_value::TYPEID_STRING: case script_value::TYPEID_CHAR: {
				if (ri != script_value::TYPEID_STRING && ri != script_value::TYPEID_CHAR) { return false; }
				if (li == script_value::TYPEID_CHAR && ri == script_value::TYPEID_CHAR) {
					out_res = eval_cmp_i(static_cast<script_int>(static_cast<unsigned char>(lv.unchecked_as_char())),
					                     static_cast<script_int>(static_cast<unsigned char>(rv.unchecked_as_char())), cmp_op);
					return true;
				}
				const char lc = li == script_value::TYPEID_CHAR ? lv.unchecked_as_char() : '\0', rc = ri == script_value::TYPEID_CHAR ? rv.unchecked_as_char() : '\0';
				out_res = eval_cmp_sv(li == script_value::TYPEID_CHAR ? std::string_view(&lc, 1) : lv.unchecked_as_string(),
				                      ri == script_value::TYPEID_CHAR ? std::string_view(&rc, 1) : rv.unchecked_as_string(), cmp_op);
				return true;
			}
			case script_value::TYPEID_BOOL:
				if (ri != script_value::TYPEID_BOOL || (cmp_op != static_cast<uint8_t>(reg_cmp::eq) && cmp_op != static_cast<uint8_t>(reg_cmp::ne))) { return false; }
				out_res = (cmp_op == static_cast<uint8_t>(reg_cmp::eq)) == (lv.unchecked_bool_payload() == rv.unchecked_bool_payload());
				return true;
			default:
				return false;
		}
	}

	JAI_FORCEINLINE void borrow_handle_bits(script_value& home, const script_value& receiver) noexcept {
		assert(home.raw_storage_index() == script_value::TYPEID_NULL && "a record's this is null between frames");
		std::memcpy(static_cast<void*>(&home), &receiver, sizeof(script_value));
	}

	template <class V>
	JAI_NOINLINE void truncate_detached(V& v, size_t n) {
		while (v.size() > n) {
			auto doomed = std::move(v.back());
			v.pop_back();
		}
	}

	JAI_FORCEINLINE size_t scalar_storage_of(script_value_type t) noexcept {
		switch (t) {
			case script_value_type::jai_int_type:   return script_value::TYPEID_INT;
			case script_value_type::jai_float_type: return script_value::TYPEID_FLOAT;
			case script_value_type::jai_bool_type:  return script_value::TYPEID_BOOL;
			case script_value_type::jai_char_type:  return script_value::TYPEID_CHAR;
			default:                                return SIZE_MAX;
		}
	}

	// remembers: not in a parallel body, whose threads share the table
	JAI_NOINLINE bool function_row_takes(const chunk::plan_table& table, size_t k, script_value& a, engine* eng, bool remembers) noexcept {
		if (table.kind[k] != script_value::TYPEID_FUNCTION || a.raw_storage_index() != script_value::TYPEID_FUNCTION) {
			return false;
		}
		const type_info_ptr target{const_cast<type_info*>(table.tag[k])};
		if (target->type_params.empty()) {
			a.set_type_info(target);
			return true;
		}
		if (!eng) { return false; }
		const script_callable_thunk* const thunk = a.unchecked_function_node().script;
		const bool plain = thunk && thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn;
		const chunk* const body = plain ? static_cast<const chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		const uint64_t serial = body && body->entry_plan.built && body->entry_plan.parameters == thunk->payload.fn->shared_parameters.get() &&
		                        body->entry_plan.return_type == thunk->payload.fn->return_type.get() ? body->entry_plan.serial : 0;
		if (!serial || table.function_taken[k] != serial) {
			auto conv = detail::signature_slot_conversion(a, target, eng);
			if (!conv || conv.value().v != detail::slot_conversion::verdict::identity) { return false; }
			if (remembers) { table.function_taken[k] = serial; }
		}
		a.set_type_info(target);
		return true;
	}

} // namespace reg_detail

// After a poll: the next one comes a few ticks early, by no fixed count. A pass whose ticks divide the period would be polled at one place every
// time, a call or a callee's loop, and its own loop never found hot. A step budget counts whole periods
void vm_backend::vary_next_poll() noexcept {
	if (limits_->step_budget != 0) { return; }
	const uint32_t early = (static_cast<uint32_t>(lean_polls_) * 0x9E3779B9u) >> 29;
	budget_tick_ = loop_tier_ == detail::engine_access::loops::watched ? k_at_once_tick + early / 2 : early;
}

const reg_chunk* vm_backend::left_form(const frame& f) const noexcept {
	return f.code->reg_forms.empty() ? f.code->reg_body.get() : f.code->reg_forms[f.standing.left].get();
}

// The frame goes on in the stack's form, the constants below its operands and its probes' words as the form it leaves laid them
void vm_backend::leave_form(frame& f, uint8_t how) noexcept {
	for (const uint8_t slot : f.reg->observed_slots) {   // a var's stamp again, here alone: a frame that stays in an observed form copies its slots with their headers
		const uint8_t kind = f.reg->slot_storage(slot);
		script_value& held = stack_.slots[f.window_base + slot];
		if (held.header_word() == word_of_kind_[kind]) { held.unchecked_land_word(held.unchecked_payload_bits(), word_of_kind_[k_var_stamp] ^ kind); }
	}
	const auto& forms = f.code->reg_forms;
	f.standing.left = 0;
	for (size_t row = 0; row < forms.size(); ++row) { if (forms[row].get() == f.reg) { f.standing.left = static_cast<uint8_t>(row); } }
	f.reg = nullptr;
	f.reg_pc = 0;
	f.standing.deopted = static_cast<uint8_t>(how | k_reg_laid);
	f.plain_accept = 0;
}

// leave_form for a frame that may stand under a running callee, whose plain return would go on in the registers
void vm_backend::drop_registers(frame& f, uint8_t how) noexcept {
	leave_form(f, how);
	for (size_t i = call_records_top_; i-- > 0;) {
		if (call_records_[i]->caller == &f) { call_records_[i]->f.plain_exit = 0; }
	}
}

// A slot a reference boxes: the frame that holds it as a register leaves its form
void vm_backend::deopt_reg_boxed_slot(const script_value& storage) noexcept {
	const script_value* base = stack_.slots;
	if (!base || &storage < base || &storage >= base + stack_.size()) { return; }
	const size_t idx = static_cast<size_t>(&storage - base);
	const size_t live_from = fiber_stacks_.empty() ? 0 : fiber_stacks_.back().frames_at;   // the frames below stand on another stack
	for (size_t i = frames_.size(); i-- > live_from;) {
		frame& f = *frames_[i];
		if (!f.reg || !f.window_backed || idx < f.slots_at() || idx >= f.window_base + f.reg->frame_slots) { continue; }
		if (idx < f.window_base) { return; }   // a far slot: each word that reads one asks what it holds
		if (std::find(f.reg->plain_slots.begin(), f.reg->plain_slots.end(), idx - f.window_base) != f.reg->plain_slots.end()) {
			drop_registers(f, static_cast<uint8_t>(f.standing.deopted + 1 < k_reg_box_limit ? f.standing.deopted + 1 : k_reg_stays));
		}
		return;
	}
}

namespace reg_detail {
	// A parameter, or a local whose declaration ran and whose scope is open (the debugger's rows)
	static bool slot_lives(const chunk& body, size_t slot, size_t ip) noexcept {
		return (body.region_parameters && std::any_of(body.region_parameters->begin(), body.region_parameters->end(), [&](const parameter& p) { return p.slot_index == slot; })) ||
		       std::any_of(body.debug_locals.begin(), body.debug_locals.end(), [&](const chunk::debug_local& row) { return row.slot == slot && row.first_ip <= ip && ip < row.end_ip; });
	}
}

// Each plain local of a frame that comes in past its first instruction, as the body's words take it: a cell only this frame holds gives its
// value back. False: something else holds one, or a slot the form keeps raw holds another kind: an auto the general form declared, or a var of
// an observed form's (under a var's stamp it is of its kind too). A null is that where the variable is in scope; the slot of a declaration not
// reached yet holds one too
bool vm_backend::reg_slots_plain(frame& f, const reg_chunk& rc) noexcept {
	const size_t registers_at = f.slots_at() + rc.far_slots;
	for (const uint8_t s : rc.plain_slots) {
		if (registers_at + s >= stack_.size()) { break; }
		script_value& held = stack_[registers_at + s];
		if (held.raw_storage_index() == script_value::TYPEID_REFERENCE) {
			script_value* const own = held.unique_cell_payload();
			if (!own) { return false; }
			script_value value = std::move(*own);
			held = std::move(value);
		}
		if (rc.slot_kinds[s] == reg_slot_kind::managed || held.header_word() == word_of_kind_[rc.slot_storage(s)]) { continue; }
		const bool observed = std::find(rc.observed_slots.begin(), rc.observed_slots.end(), s) != rc.observed_slots.end();
		if (observed && held.raw_storage_index() == rc.slot_storage(s) && kinds_held(held) != reg_observation::other) { continue; }
		if (!(observed ? value_stack::dtor_elidable(held) : held.raw_storage_index() == script_value::TYPEID_NULL) || reg_detail::slot_lives(*f.code, rc.far_slots + size_t{s}, f.ip)) { return false; }
	}
	return true;
}

// A poll: the innermost frames that stay out of their registers may ask again, whatever kept them out may be gone
void vm_backend::poll_reg_frames() noexcept {
	const size_t first = frames_.size() > 8 ? frames_.size() - 8 : 0;
	for (size_t i = first; i < frames_.size(); ++i) {
		frame& f = *frames_[i];
		if (f.reg) { f.standing.deopted = 0; }
		else if (f.standing.deopted & k_reg_stays) { f.standing.deopted = static_cast<uint8_t>((f.standing.deopted & k_reg_laid) | k_reg_polled); }
	}
}

// A frame out of its registers with nothing on its operands: the constants of the form it left go, and a try it opened cuts the stack that much lower
void vm_backend::drop_constants(frame& f, const reg_chunk& left) {
	const size_t slots_end = f.slots_at() + left.far_slots + left.frame_slots, constants = left.operand_base - left.frame_slots;
	for (try_record& open : try_records_) {
		if (open.owner == &f && open.stack_size >= slots_end + constants) { open.stack_size -= constants; }
	}
	stack_.truncate(slots_end);
	f.standing.deopted &= static_cast<uint8_t>(~k_reg_laid);
}

void vm_backend::attach_reg_frame(frame& f, const reg_chunk* form) {
	if (is_unwinding_) { return; }   // default-arg / param-binding throw parked f.ip at compiled's op_halt; let stack op_halt unwind
	if (debug_hook_) {   // a session stops at every statement, one whose words the translator dropped (`1;`) included
		f.standing.deopted |= k_reg_stays;
		return;
	}
	f.stand_on_slots();
	if (budget_tick_ == 0) [[unlikely]] { vary_next_poll(); }   // a call took it
	bool laid = (f.standing.deopted & k_reg_laid) != 0;
	const reg_chunk* rc = form ? form : laid ? left_form(f) : f.ip == 0 ? f.code->reg_body.get() : f.code->general_reg().get();
	assert(rc && rc->source.get() == f.code && f.window_backed);
	const size_t operands_at = f.window_base + rc->far_slots + rc->frame_slots;
	size_t constants = rc->operand_base - rc->frame_slots;
	if ((f.standing.deopted & k_reg_polled) && (stack_.size() != operands_at + (laid ? constants : 0) || pending_callees_.size() != f.pending_base)) {
		if (limits_->step_budget == 0 && budget_tick_ < 1023) { ++budget_tick_; }   // a loop whose passes divide the period would be polled at this place every time
		f.standing.deopted |= k_reg_stays;
		return;
	}
	if (laid && (rc->general || f.code->outdated) && (f.standing.deopted & k_reg_polled)) {   // a value of another kind sent it out of a form that takes none, or a const that moved: it comes back in the general one
		drop_constants(f, *rc);
		laid = false;
		rc = f.code->general_reg().get();
		constants = rc->operand_base - rc->frame_slots;
	}
	if (current_call_depth_ + static_cast<int>(rc->leaf_levels) > limits_->vm_call_depth_limit ||   // a leaf asks for no depth: where its call would be past the cap, the call stands
	    (parallel_worker_ && rc->home != this) ||
	    (!laid && f.ip < rc->typed_landings.size() && rc->typed_landings[f.ip]) ||   // a call's result the general form holds: no register form tests it here
	    ((f.ip != 0 || f.standing.deopted) && !reg_slots_plain(f, *rc))) {
		f.standing.deopted |= k_reg_stays;
		return;
	}
	for (const uint8_t s : rc->observed_slots) {
		script_value& held = stack_[f.window_base + rc->far_slots + s];
		if ((f.ip != 0 || laid) && held.raw_storage_index() != script_value::TYPEID_NULL) { held.unchecked_land_word(held.unchecked_payload_bits(), word_of_kind_[rc->slot_storage(s)]); }
	}
	f.standing.deopted &= k_reg_box_limit - 1;
	f.reg = rc;
	f.standing.far_slots = rc->far_slots;
	f.window_base += rc->far_slots;
	if (laid) {
		resume_reg_frame(f);
		return;
	}
	f.plain_accept = 0;
	f.window_live = rc->far_slots + rc->frame_slots;
	const size_t need = f.window_base + rc->frame_size;
	const size_t operands = f.ip != 0 && stack_.size() > operands_at ? stack_.size() - operands_at : 0;   // a coroutine's, parked over its slots
	if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
	stack_.fill_zero_to(need);
	if (constants) {
		for (size_t i = operands; i-- > 0;) {
			script_value& from = stack_[operands_at + i];
			script_value::unchecked_relocate(&stack_[operands_at + constants + i], &from);
			from.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		}
		if (f.ip != 0) {   // a try the frame opened in its stack form (a coroutine rebuilt at a yield): its catch cuts the stack above the constants
			for (try_record& open : try_records_) {
				if (open.owner == &f && open.stack_size >= operands_at) { open.stack_size += constants; }
			}
		}
	}
	if (f.ip == 0) {
		f.reg_pc = 0;
	} else {
		// Entry skipped ip 0 (e.g. bind_window_captures set f.ip = 1): run the constant prologue [0 .. pc_of_ip[0]) once.
		const uint32_t prologue_end = rc->pc_of_ip.empty() ? 0u : rc->pc_of_ip[0];
		if (prologue_end > 0) {
			script_value* dst_slots = stack_.data() + f.window_base;
			const script_value* kptr = rc->source->constants_ptr;
			for (uint32_t i = 0; i < prologue_end; ++i) {
				const reg_insn pi = rc->code[i];
				if (pi.op() == reg_op::r_load_i16) {
					dst_slots[pi.a()].unchecked_land_word(static_cast<int64_t>(pi.sbx()), word_of_kind_[script_value::TYPEID_INT]);
				} else if (pi.op() == reg_op::r_load_k_s) {
					const script_value& k = kptr[pi.bx()];
					dst_slots[pi.a()].unchecked_land_word(k.unchecked_payload_bits(), word_of_kind_[k.raw_storage_index()]);
				}
			}
		}
		const uint32_t mapped = f.ip < rc->pc_of_ip.size() ? rc->pc_of_ip[f.ip] : k_invalid_u32;
		f.reg_pc = mapped != k_invalid_u32 ? mapped : rc->body_words - 1;
	}
}

void vm_backend::resume_reg_frame(frame& f) {
	const reg_chunk& rc = *f.reg;
	if (f.ip == k_invalid_u32) [[unlikely]] {   // reg_run_word_again: the frame stands as the word found it
		f.ip = rc.source_ips[f.reg_pc];
		return;
	}
	// the general form's return left a call's result on top of the frame's operands: of another kind than its site predicted, the frame goes
	// on in that form
	if (const uint16_t land = f.ip < rc.typed_landings.size() ? rc.typed_landings[f.ip] : uint16_t{0}) {
		const uint8_t dst = static_cast<uint8_t>(land), want = static_cast<uint8_t>((land & ~reg_chunk::k_landing_value) >> 8);
		assert(stack_.size() == f.window_base + dst + size_t{1});
		if (!reg_kind_holds(stack_[f.window_base + dst].header_word(), want) && !reg_lands_named_value(f, static_cast<uint32_t>(f.ip), dst, want)) [[unlikely]] {
			++cells_counters_.kind_exits;
			reg_leave_registers(f, static_cast<uint32_t>(f.ip), static_cast<uint16_t>(dst - rc.operand_base + 1));
			return;
		}
	}
	f.window_live = rc.far_slots + rc.frame_slots;
	const size_t need = f.window_base + rc.frame_size;
	if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
	stack_.fill_zero_to(need);
	if (f.ip == 0) {
		f.reg_pc = 0;
	} else {
		const uint32_t mapped = f.ip < rc.pc_of_ip.size() ? rc.pc_of_ip[f.ip] : k_invalid_u32;
		f.reg_pc = mapped != k_invalid_u32 ? mapped : rc.body_words - 1;
	}
}

namespace reg_detail {
	void forget_call_site(reg_call_site& cs, reg_call_runtime& rt) noexcept {
		cs.cached_epoch = 0;
		cs.cached_cd = nullptr;
		cs.cached_reg = nullptr;
		cs.cached_fn = nullptr;
		cs.placed_for = nullptr;
		rt.kind = 0;
		rt.probed_cd = nullptr;
		rt.poly_count = 0;
		rt.field_free = false;
		rt.binds = false;
		rt.implicit_copy = false;
		rt.cached_body = nullptr;
		rt.cached_plan = nullptr;
		rt.cached_level = nullptr;
		rt.cached_identity = nullptr;
		rt.callee = {};
		rt.cached_class_epoch = 0;
		rt.cached_method_epoch = 0;
		rt.cached_field_slot = 0xFFFFFFFFu;
		for (auto& pe : rt.poly) { pe = reg_method_pic_entry{}; }
	}
}

void reg_chunk::retire_inline_site(reg_inline_site& s) noexcept {
	const int32_t off = static_cast<int32_t>(s.twin_pc) - static_cast<int32_t>(s.entry_pc + 1);
	detail::shared_word_release(code[s.entry_pc].raw, reg_insn::sj(reg_op::r_jmp, off).raw);
	s.invalidated = true;
	s.entry_word = 0;
	s.expected_cd = nullptr;
	for (const class_definition*& below : s.below_cd) { below = nullptr; }
	s.arg_cd[0] = nullptr;
	s.arg_cd[1] = nullptr;
}

// A copied leaf was left. At its count_at-th exit its entry goes by count_pc
void reg_chunk::leaf_left(reg_inline_site& s) noexcept {
	if (++s.exits != s.count_at || s.invalidated || !s.count_words) { return; }
	s.passes = 0;
	s.entry_word = code[s.entry_pc].raw;
	detail::shared_word_release(code[s.entry_pc].raw, reg_insn::sj(reg_op::r_jmp, static_cast<int32_t>(s.count_pc) - static_cast<int32_t>(s.entry_pc + 1)).raw);
}

void reg_chunk::leaf_kept(reg_inline_site& s) noexcept {
	s.count_at = s.exits * 2;
	detail::shared_word_release(code[s.entry_pc].raw, s.entry_word);
	s.entry_word = 0;
}

// A pass of a leaf that is counted. An exit costs about three times what a pass without one saves over the call: a leaf that a quarter of the counted
// passes left is a call from here on, and any other is counted again when it has been left twice as often
JAI_NOINLINE bool reg_chunk::count_leaf_pass(reg_inline_site& s) noexcept {
	constexpr uint32_t k_counted_passes = 64;
	if (s.invalidated || ++s.passes <= k_counted_passes) { return false; }
	if ((s.exits - s.count_at) * 4 >= k_counted_passes) {
		retire_inline_site(s);
		return true;
	}
	leaf_kept(s);
	return false;
}

static bool holds_class_answer(const reg_chunk& rc, size_t site) noexcept {
	const uint8_t kind = rc.call_runtime[site].kind;
	return kind == 2 || kind == 3 || ((kind == 1 || kind == 5) && rc.call_sites[site].cached_cd);
}

// What the chunk's sites found for a class forgotten (a sibling's or a receiver's method, a callable field's or a read field's slot):
// each asks again at its next run. Every other site keeps the tests it had (a free function's, a constructor's, a name's row). The
// count is of the sites that held an answer
size_t vm_backend::forget_class_sites(reg_chunk& rc) noexcept {
	size_t forgotten = 0;
	for (reg_call_runtime& rt : rc.call_runtime) { rt.probed_cd = nullptr; }
	for (reg_name_row& row : rc.name_rows) { if (row.statics || row.qualified) { row.forget(); } }   // a static of the name may have come or gone
	for (reg_place_arg& row : rc.place_args) {
		if (row.cd) { row.held = ~uint64_t{0}; }
		row.cd = nullptr;
	}
	if (!rc.inline_sites.empty()) {
		// Invalidate class-guarded inline sites first; count each only if its paired slow call_site is not also warm
		// (a polymorphic site that hit both its inline guard and its slow twin is still one logical call site).
		for (reg_inline_site& s : rc.inline_sites) {
			if (s.invalidated || !s.needs_class_guard) { continue; }
			bool twin_warm = false;
			for (size_t i = 0; i < rc.call_runtime.size(); ++i) {
				const uint32_t cpc = rc.call_runtime[i].call_pc;
				if (cpc < s.twin_pc || cpc >= rc.source_ips.size() || rc.source_ips[cpc] != s.call_source_ip) { continue; }
				twin_warm = holds_class_answer(rc, i);
				break;
			}
			rc.retire_inline_site(s);
			if (!twin_warm) { ++forgotten; }
		}
	}
	for (size_t i = 0; i < rc.call_sites.size(); ++i) {
		if (!holds_class_answer(rc, i)) { continue; }
		reg_detail::forget_call_site(rc.call_sites[i], rc.call_runtime[i]);
		++forgotten;
	}
	for (size_t i = 0; i < rc.ic_sites.size(); ++i) {
		reg_ic_site& site = rc.ic_sites[i];
		site.flags &= k_ic_written;   // a path the source op took over walks again
		if (!site.cached_cd) { continue; }
		site.cached_epoch = 0;
		site.cached_cd = nullptr;
		site.cached_slot = 0xFFFFFFFFu;
		rc.ic_runtime[i] = reg_ic_runtime{};
		++forgotten;
	}
	return forgotten;
}

// The site's row forgotten where it compares its callee's address (a function's, a constructor's)
void vm_backend::forget_site_row(reg_chunk* rc, uint32_t site) noexcept {
	if (!rc) { return; }
	for (size_t i = 0; i < rc->call_runtime.size(); ++i) {
		if (rc->call_runtime[i].site_idx == site && rc->call_runtime[i].cached_identity) { reg_detail::forget_call_site(rc->call_sites[i], rc->call_runtime[i]); }
	}
}

void vm_backend::forget_site_row(const chunk& body, uint32_t site) noexcept {
	if (body.reg_forms.empty()) { forget_site_row(body.reg_body.get(), site); }
	for (const std::shared_ptr<reg_chunk>& form : body.reg_forms) { forget_site_row(form.get(), site); }
}

// An outdated body's element arguments go by their places from here on (index_flag_value_argument): a frame still in it may call what was declared since,
// which may take one by reference. So do its members, whose source ops do already: no row answers for one
static void read_places_again(reg_chunk& rc) noexcept {
	const auto turn = [](reg_insn& word) {
		reg_op to = word.op();
		switch (to) {
		case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf: to = reg_op::r_arr_get_v; break;
		case reg_op::r_this_index_s: to = reg_op::r_this_index; break;
		case reg_op::r_deref_index_s: to = reg_op::r_deref_index; break;
		case reg_op::r_name_index_s: to = reg_op::r_name_index; break;
		case reg_op::r_held_index_s: to = reg_op::r_held_index; break;
		default: return;
		}
		detail::shared_word_release(word.raw, (word.raw & ~0xFFu) | static_cast<uint32_t>(to));
	};
	for (size_t row = 0; row < rc.ic_sites.size(); ++row) {
		if (!rc.ic_sites[row].place) { continue; }
		rc.ic_sites[row].cached_cd = nullptr;
		rc.ic_sites[row].component = k_no_component;
		rc.ic_runtime[row] = reg_ic_runtime{};
	}
	const chunk& source = *rc.source;
	for (size_t w = 0, before = 0; w < rc.code.size(); before = w, w += reg_op_two_words(rc.code[w].op()) ? 2 : 1) {
		const uint32_t at = rc.source_ips[w];
		if (at >= source.code.size() || source.code[at].op != opcode::op_index) { continue; }
		if (rc.code[w].op() == reg_op::r_arr_get_v && !(source.code[at].a & index_flag_transient_read)) { rc.word_notes[w] &= static_cast<uint8_t>(~index_flag_transient_read); }
		if (!(source.code[at].a & index_flag_value_argument)) { continue; }
		if (rc.code[w].op() != reg_op::r_arr_get_si && rc.code[w].op() != reg_op::r_arr_get_sf) { continue; }
		turn(rc.code[w]);
		turn(rc.code[before]);   // the fetch of its container
		for (auto& [held, fetch] : rc.held_words) { if (held == before) { turn(fetch); } }
	}
}

// No site enters an outdated body again, and no leaf runs the words of one (drop_outdated_code, whose bodies `outdated` lists by address: a site's
// callee may be a constructor's code of an earlier class epoch, freed by now, so nothing reads it here). The count is forget_class_sites' own, of
// the call sites a class change clears here, ahead of that walk
size_t vm_backend::forget_outdated_callees(reg_chunk& rc, const std::vector<const chunk*>& outdated) noexcept {
	size_t forgotten = 0;
	if (rc.source->outdated) { read_places_again(rc); }
	for (size_t i = 0; i < rc.call_runtime.size(); ++i) {
		const reg_call_runtime& rt = rc.call_runtime[i];
		if (rt.poly_count == 0 && !(rt.cached_body && (rc.source->outdated || std::binary_search(outdated.begin(), outdated.end(), rt.cached_body, std::less<const chunk*>())))) { continue; }   // an outdated body's own: the overload it entered may not be the one now
		forgotten += holds_class_answer(rc, i);
		reg_detail::forget_call_site(rc.call_sites[i], rc.call_runtime[i]);
	}
	// an outdated body gives up every leaf: its typed words take values, and the arguments go by their places from here on
	const auto stale = [own = rc.source->outdated](const auto& leaf) { return leaf.callee_chunk && (own || leaf.callee_chunk->outdated); };
	for (reg_inline_site& s : rc.inline_sites) {
		if (!stale(s) && std::none_of(s.nested.begin(), s.nested.end(), stale)) { continue; }
		if (!s.invalidated) { rc.retire_inline_site(s); }
		const auto leave = [&](uint32_t from, uint32_t count) {   // a frame that stands in a copied one goes on in the function's own code, whose reads are turned
			for (uint32_t w = from; w < from + count; ++w) {
				if ((rc.word_notes[w] & k_note_copied) && rc.copied_words[w].stands()) { detail::shared_word_release(rc.code[w].raw, reg_insn::abc(reg_op::r_leaf_exit, 0).raw); }
			}
		};
		if (s.copied) { leave(s.entry_pc + 1, s.end_pc - s.entry_pc - 1); leave(s.count_pc + 1, s.count_words); }
	}
	for (size_t i = 0; rc.source->outdated && i < rc.beginnings.size(); ++i) {   // a frame in it goes on in the source's code from the next of them on; a leaf's entry may be one
		uint32_t& word = rc.code[rc.beginnings[i].word].raw;
		detail::shared_word_release(word, (word & ~0xFFu) | static_cast<uint32_t>(reg_op::r_const_moved));
	}
	return forgotten;
}

void vm_backend::scrub_reg_caches(const chunk& body, bool leaves) noexcept {
	if (body.reg_forms.empty()) { scrub_reg_caches(body.reg_body.get(), leaves); }
	for (const std::shared_ptr<reg_chunk>& form : body.reg_forms) { scrub_reg_caches(form.get(), leaves); }
}

void vm_backend::scrub_reg_caches(reg_chunk* rc, bool leaves) noexcept {
	if (!rc) { return; }
	for (size_t i = 0; i < rc->call_sites.size(); ++i) { reg_detail::forget_call_site(rc->call_sites[i], rc->call_runtime[i]); }
	for (auto& cts : rc->ctor_sites) {
		cts.cached_epoch = 0;
		cts.cached_cd = nullptr;
		cts.cached_ctor_reg = nullptr;
	}
	for (auto& crt : rc->ctor_runtime) {
		crt.ctor_kind = 0;
		crt.implicit_copy = false;
		crt.cached_class_epoch = 0;
		crt.cached_method_epoch = 0;
		crt.cached_layout_gen = 0;
		crt.named = {};
		crt.cached_identity = nullptr;
		crt.cached_cd = nullptr;
		crt.cached_plan = nullptr;
		crt.cached_body = nullptr;
		crt.cached_reg = nullptr;
		crt.result_stamp = nullptr;
		crt.cached_bits = 0;
		crt.cached_hdr = 0;
		crt.agg_fields.clear();
	}
	for (auto& ic : rc->ic_sites) {
		ic.flags &= k_ic_written;
		ic.cached_epoch = 0;
		ic.cached_cd = nullptr;
		ic.cached_slot = 0xFFFFFFFFu;
	}
	for (auto& rows : rc->ic_runtime) { rows = reg_ic_runtime{}; }
	for (reg_name_row& row : rc->name_rows) { row.forget(); }
	for (auto& bs : rc->builtin_sites) {
		bs.cached_recv_typeid = 0xFFu;
		bs.cached_builtin = nullptr;
	}
	if (leaves && !rc->inline_sites.empty()) { invalidate_reg_inline_sites(*rc, false, 0, false); }
}

JAI_NOINLINE op_status vm_backend::reg_int_fault(frame& f, uint32_t source_ip, reg_insn word) {
	const reg_op op = word.op() == reg_op::r_add_ik_lt_ii || word.op() == reg_op::r_add_ik_lt_ik ? reg_op::r_add_ik : word.op();
	const bool by_zero = (op == reg_op::r_div_ii || op == reg_op::r_mod_ii) && stack_.data()[f.window_base + word.c()].unchecked_int_payload() == 0;
	f.ip = source_ip;
	const chunk* err_chunk = f.code;
	uint32_t err_ip = source_ip;
	if (reg_leaf_frame leaves[reg_chunk::k_leaf_levels]; f.reg && f.reg->leaf_frames_at(f.reg_pc, source_ip, leaves)) {
		err_chunk = leaves[0].code;
		err_ip = leaves[0].ip;
	}
	if (by_zero && op == reg_op::r_div_ii) { return raise_(make_error_code(runtime_error_code::division_by_zero), "Division by zero"); }
	if (by_zero) { return raise_(make_error_code(runtime_error_code::division_by_zero), "Modulo by zero"); }
	if (op == reg_op::r_shl_ii || op == reg_op::r_shr_ii) { return raise_(make_error_code(runtime_error_code::type_mismatch), ints::k_shift_range_text); }
	if (op == reg_op::r_neg_i) { return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), "Integer overflow in unary '-'"); }
	if (err_ip < err_chunk->code.size()) {
		if (const vm_instruction& src = err_chunk->code[err_ip]; src.op == opcode::op_compound_store) {
			return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), detail::compound_overflow_text(static_cast<int>(src.c & compound_kind_mask)));
		}
		if (op == reg_op::r_add_ik) {
			const vm_instruction& src = err_chunk->code[err_ip];
			if (src.op == opcode::op_incdec) {
				return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), (src.c & incdec_flag_increment) ? "Integer overflow in '++'" : "Integer overflow in '--'");
			}
			if (src.op == opcode::op_binary && static_cast<token_type>(src.a) == token_type::minus) {
				return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), "Integer overflow in '-'");
			}
			return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), "Integer overflow in '+'");
		}
	}
	const token_type tok = op == reg_op::r_add_ii ? token_type::plus
	                     : op == reg_op::r_sub_ii ? token_type::minus
	                     : op == reg_op::r_mul_ii ? token_type::star
	                     : token_type::slash;
	return raise_(make_error_code(runtime_error_code::invalid_numeric_operand), detail::int_overflow_text(tok));
}

namespace reg_detail {
	// the kinds whose two words are the whole value, a field that was never set (INVALID) left out
	inline constexpr uint32_t k_scalar_kinds = (1u << script_value::TYPEID_NULL) | (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) |
	                                           (1u << script_value::TYPEID_CHAR) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_PARALLEL_BORROW);
	static_assert(k_scalar_kinds == reg_ic_site{}.scalar_kinds, "reg_ic_site's default kinds are the scalar kinds");

	// the array a number is read out of: the value's own, or the shared one a parallel worker's borrow views (its bytes are copied, no count moves)
	JAI_FORCEINLINE const script_array* read_array(const script_value* cont) noexcept {
		if (cont && cont->raw_storage_index() == script_value::TYPEID_ARRAY) [[likely]] { return cont->unchecked_array_node(); }
		return cont && cont->raw_storage_index() == script_value::TYPEID_PARALLEL_BORROW ? cont->parallel_borrow_array() : nullptr;
	}

	// A subscript's read finds what it needs where this container lives
	JAI_FORCEINLINE bool subscripted(const script_value& container) noexcept {
		constexpr uint32_t taken = 1u << script_value::TYPEID_ARRAY | 1u << script_value::TYPEID_MAP | 1u << script_value::TYPEID_STRING | 1u << script_value::TYPEID_PARALLEL_BORROW;
		return ((taken >> container.raw_storage_index()) & 1u) != 0 && (container.raw_storage_index() != script_value::TYPEID_PARALLEL_BORROW || container.parallel_borrow_array());
	}

	// What size() counts of a container: an array's elements, a string's bytes, a map's entries. -1: no container
	JAI_NOINLINE script_int count_of(const script_value& container) noexcept {
		if (const script_array* const array = read_array(&container)) { return static_cast<script_int>(array->size()); }
		const size_t kind = container.raw_storage_index();
		return kind == script_value::TYPEID_STRING ? static_cast<script_int>(container.unchecked_as_string().size()) : kind == script_value::TYPEID_MAP ? static_cast<script_int>(container.unchecked_as_map().size()) : -1;
	}
	// The same with no call. -1: an array of bytes, of vecs or a worker's borrowed one too
	JAI_FORCEINLINE script_int count_at_hand(const script_value& container) noexcept {
		const size_t kind = container.raw_storage_index();
		if (kind == script_value::TYPEID_ARRAY) [[likely]] {
			const script_array& array = *container.unchecked_array_node();
			switch (array.kind()) {
				case script_array::kind_t::i64: return static_cast<script_int>(array.ints().size());
				case script_array::kind_t::f64: return static_cast<script_int>(array.floats().size());
				case script_array::kind_t::str: return static_cast<script_int>(array.strs().size());
				case script_array::kind_t::hetero: return static_cast<script_int>(array.values().size());
				case script_array::kind_t::obj: return static_cast<script_int>(array.is_inline() ? array.inline_count() : array.boxed_objs().size());
				default: return -1;
			}
		}
		return kind == script_value::TYPEID_STRING ? static_cast<script_int>(container.unchecked_as_string().size()) : kind == script_value::TYPEID_MAP ? static_cast<script_int>(container.unchecked_as_map().size()) : -1;
	}

	// The slot a place stands over, or the value a map keeps for the entry one names. nullptr: a place over a field or an array's element
	JAI_FORCEINLINE const script_value* placed_slot(const script_value& ref) noexcept {
		const script_value::reference_place* const place = ref.place_record();
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
		return place->local || place->entry ? ref.place_referent() : nullptr;   // through the place's tripwire
#else
		return place->local ? place->local : place->entry;
#endif
	}

	// No object of C++'s
	JAI_FORCEINLINE bool made_by_script(const script_value& v) noexcept {
		if (v.raw_storage_index() != script_value::TYPEID_OBJECT) { return true; }
		const auto& holder = v.unchecked_object_handle();
		return holder && holder->is_instance();
	}

	// What a REFERENCE names where naming it calls nothing and raises nothing: the slot or the map's entry a place stands over, or a holder's own cell.
	// nullptr: the dereference decides (a field's place, an element, a getter, a reference to a reference, a declared reference to a value not under
	// exactly its type, or to a handle)
	JAI_FORCEINLINE const script_value* quiet_referent(const script_value& ref) noexcept {
		const script_value* named = nullptr;
		if (ref.holds_place()) {
			named = placed_slot(ref);
		} else if (const auto* holder = ref.get_reference_holder(); holder && holder->has_cell && !holder->property) {
			named = holder->cell();
		}
		if (!named || named->raw_storage_index() == script_value::TYPEID_REFERENCE) { return nullptr; }
		if (const type_info* const stamped = ref.type_info_raw(); stamped && stamped->declared_referent) [[unlikely]] {
			const type_info* const declared = stamped->declared_referent;
			if (named->type_info_raw() != declared || declared->base_type == script_value_type::jai_shared_ptr_type ||
			    named->raw_storage_index() == script_value::TYPEID_NULL || named->raw_storage_index() == script_value::TYPEID_CPP_BOUND) { return nullptr; }
		}
		return named;
	}

	// The value an array keeps for its element. nullptr: a typed array, which keeps none, or the element is gone
	JAI_FORCEINLINE const script_value* kept_element(const script_array& node, size_t index) noexcept {
		return node.kind() == script_array::kind_t::hetero && index < node.values().size() ? &node.values()[index] : nullptr;
	}

	// An untyped array's element that is a number of a predicted kind: under want, the kind's own word, or under loose
	JAI_FORCEINLINE const script_value* kept_number(const script_array& node, size_t index, uint64_t want, uint64_t loose) noexcept {
		const script_value* const kept = kept_element(node, index);
		return kept && (kept->header_word() == want || kept->header_word() == loose) ? kept : nullptr;
	}

	// The value an array keeps for the element an undeclared place names, no reference itself. nullptr: another reference, or another way to it
	JAI_FORCEINLINE const script_value* placed_element(const script_value& ref) noexcept {
		const script_value::reference_place* const place = ref.holds_place() ? ref.place_record() : nullptr;
		if (!place || !place->elem_array || detail::ref_declared_type(ref)) { return nullptr; }
		const script_value* const named = kept_element(*place->elem_array, place->elem_index);
		return named && named->raw_storage_index() != script_value::TYPEID_REFERENCE ? named : nullptr;
	}

	// reference_holder::field_cell with its first test in line: the slot it found last, while the owner's class and shape stand
	JAI_FORCEINLINE const script_value* holder_field(const auto& rh) noexcept {
		const class_definition* const cd = rh.owner_instance->get_class_definition();
		if (cd && cd == rh.field_class && cd->field_shape_epoch() == rh.field_class_epoch && !rh.field_gone()) [[likely]] { return rh.owner_instance->field_slot_value(rh.field_slot); }
		return rh.field_cell();
	}

	// The value kept for what a reference to no array's element names, found as deref_target finds it with nothing run, raised or materialized: behind
	// a place, a cell, a map's entry, a field or an object's view. nullptr: what it names is gone, or it is a getter, a string's character or a component
	JAI_FORCEINLINE const script_value* kept_elsewhere(const script_value& ref) noexcept {
		if (ref.holds_place()) {
			const script_value* const slot = placed_slot(ref);
			if (slot) { return slot; }
			const script_value::reference_place& place = *ref.place_record();
			if (const script_value* const object = place.object()) { return object; }
			const class_definition* const cd = !place.instance || place.object_gone() ? nullptr : place.instance->get_class_definition();
			return cd && cd == place.field_class && cd->field_shape_epoch() == place.field_class_epoch ? place.instance->field_slot_value(place.field_slot) : ref.place_referent();
		}
		const auto* const rh = ref.get_reference_holder();
		if (!rh) { return nullptr; }
		if (rh->has_cell) { return rh->property ? nullptr : rh->cell(); }
		if (rh->has_map_key) { return rh->map_entry_value(); }
		if (rh->owner_instance) { return holder_field(*rh); }
		return rh->object_view && !rh->property && !rh->string_base && !rh->component_base && !rh->owner_gone() ? rh->cell() : nullptr;
	}
	// The same behind any reference: an array of values keeps its element, a typed one none
	JAI_FORCEINLINE const script_value* kept_referent(const script_value& ref) noexcept {
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		return node ? kept_element(*node, index) : kept_elsewhere(ref);
	}

	// Whether a declared reference holds an instance of class `cd` kept under `tag` (declared_referent_verdict). false: the dereference decides
	JAI_FORCEINLINE bool declared_class_admits(const type_info* declared, const class_definition* cd, const type_info* tag) noexcept {
		if (!declared) [[likely]] { return true; }
		if (!cd || declared->is_enum) [[unlikely]] { return false; }
		if (declared->base_type == script_value_type::jai_shared_ptr_type) {
			if (!tag || tag->base_type != script_value_type::jai_shared_ptr_type) { return false; }
			declared = declared->element_type().get();
			if (!declared || declared->base_type != script_value_type::jai_object_type) { return true; }
		} else if (declared->base_type != script_value_type::jai_object_type) {
			return false;
		}
		return declared->type_name.empty() || cd->get_type_id() == declared->id || cd->is_subtype_of(declared->type_name);
	}

	// Whether a declared reference holds this value. false: the dereference decides, an untyped container's elements among the rest
	JAI_FORCEINLINE bool declared_value_admits(const type_info* declared, const script_value& named) noexcept {
		if (!declared) [[likely]] { return true; }
		const size_t kind = named.raw_storage_index();
		if (kind == script_value::TYPEID_REFERENCE || kind == script_value::TYPEID_NULL || kind == script_value::TYPEID_CPP_BOUND) { return false; }
		if (kind == script_value::TYPEID_OBJECT) {
			const script_value::object_holder* const h = named.unchecked_object_handle().get();
			return declared_class_admits(declared, h && h->is_instance() ? h->unchecked_instance()->get_class_definition() : nullptr, named.type_info_raw());
		}
		if (declared->is_enum) { return kind == script_value::TYPEID_INT && declared->enum_owns(named.type_info_raw()); }
		if (named.type_info_raw() == declared) [[likely]] { return true; }
		switch (declared->base_type) {
		case script_value_type::jai_int_type: return kind == script_value::TYPEID_INT;
		case script_value_type::jai_float_type: return kind == script_value::TYPEID_FLOAT;
		case script_value_type::jai_bool_type: return kind == script_value::TYPEID_BOOL;
		case script_value_type::jai_char_type: return kind == script_value::TYPEID_CHAR;
		case script_value_type::jai_string_type: return kind == script_value::TYPEID_STRING;
		default: return false;
		}
	}

	// The script instance a reference names where it lives, held to the reference's declared type, with nothing run, raised or materialized: the field
	// cells an inline array keeps for its element, or an object's holder. cd null: the dereference decides
	struct ref_receiver {
		const class_definition* cd = nullptr;
		const script_value* cells = nullptr;
		uint32_t stride = 0;
		script_value::object_holder* holder = nullptr;
	};
	// The record of a place over an inline array's element, its cells still where they were when the place was made. nullptr: another reference
	JAI_FORCEINLINE const script_value::reference_place* placed_cells(const script_value& ref) noexcept {
		const script_value::reference_place* const place = ref.holds_place() ? ref.place_record() : nullptr;
		return place && place->elem_cells && place->elem_array && place->elem_array->elem_version == place->elem_version ? place : nullptr;
	}
	JAI_FORCEINLINE ref_receiver resolve_ref_receiver(const script_value& ref, const type_info** kept_as = nullptr) noexcept {
		if (const auto* const place = placed_cells(ref)) [[likely]] { return {place->elem_cd, place->elem_cells, place->elem_stride, nullptr}; }   // the bind held its class to the declared one
		const type_info* const declared = detail::ref_declared_type(ref);
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		if (node && node->is_inline()) {
			const class_definition* const cd = node->inline_class();
			if (index >= node->inline_count() || !declared_class_admits(declared, cd, nullptr)) { return {}; }
			return {cd, node->inline_element(index), node->inline_stride(), nullptr};
		}
		script_value::object_holder* holder = nullptr;
		const type_info* tag = nullptr;
		if (node && node->kind() == script_array::kind_t::obj) {
			if (index < node->boxed_objs().size()) {
				holder = node->boxed_objs()[index].handle.get();
				tag = node->boxed_objs()[index].tag.get();
			}
		} else if (const script_value* const named = node ? kept_element(*node, index) : kept_elsewhere(ref); named && named->raw_storage_index() == script_value::TYPEID_OBJECT) {
			holder = named->unchecked_object_handle().get();
			tag = named->type_info_raw();
		}
		if (!holder || !holder->is_instance()) { return {}; }
		const class_definition* const cd = holder->unchecked_instance()->get_class_definition();
		if (!declared_class_admits(declared, cd, tag)) { return {}; }
		if (kept_as) { *kept_as = tag; }
		return {cd, nullptr, 0, holder};
	}

	// the class whose object a value holds; null for any other value
	JAI_FORCEINLINE const class_definition* held_class(const script_value& v) noexcept {
		if (v.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		script_value::object_holder* const h = v.unchecked_object_handle().get();
		return h && h->is_instance() ? h->unchecked_instance()->get_class_definition() : nullptr;
	}

	// A `T&` return's reference to an element, a map entry or a field of the frame's own receiver, still there and declared T itself: what the return's
	// admission leaves as it is (detail::reference_binding_admits). Any other reference is asked there, one that names nothing raises there
	JAI_NOINLINE bool declared_reference_returns(const script_value& ref, const class_instance* receiver, const type_info* returns) noexcept {
		if (ref.holds_place() || !returns || returns->type_params.empty()) { return false; }
		const type_info* const referent = returns->type_params[0].get();
		const auto* const holder = ref.get_reference_holder();
		if (!referent || !holder || holder->container_element_type.get() != referent || referent->base_type == script_value_type::jai_any_type) { return false; }
		if (holder->container) { return holder->container_index < holder->container->size_inline(); }
		if (holder->has_map_key) {   // by the entry it remembers alone: finding the key may run its class's operators
			const script_map& map = *holder->container_map;
			return holder->view_state == holder->view_live && map.recalled({&map, holder->map_memo_gen, holder->map_memo_entry});
		}
		if (!receiver || holder->owner_instance != receiver || holder->elem_parent) { return false; }
		const class_definition* const cd = receiver->get_class_definition();
		return holder->field_class == cd && holder->field_class_epoch == cd->field_shape_epoch();
	}

	// The class of the value a leaf's T& argument names, a class T: asked where the value lives, and held to the argument's own type. A leaf stores over no
	// object but an inline array's, of that array's class, so the answer stands to its end. null: none is there, or the call decides (a var's own local, which a
	// leaf may store to under another name; a handle, whose object the parameter names and the leaf, which reads the argument itself, would not, unless it
	// asks it for members alone)
	JAI_NOINLINE const class_definition* named_class(const script_value& argument, bool members) noexcept {
		const type_info* kept_as = argument.is_reference() ? nullptr : argument.type_info_raw();
		const class_definition* const cd = argument.is_reference() ? resolve_ref_receiver(argument, &kept_as).cd : detail::var_slot(kept_as) ? nullptr : held_class(argument);
		return !members && kept_as && kept_as->base_type == script_value_type::jai_shared_ptr_type ? nullptr : cd;
	}

	// The cell of the site's field in the object a reference names, of any class the site has a row for. nullptr: the general read's
	JAI_NOINLINE const script_value* site_ref_field(const reg_chunk& rc, const script_value& ref, const reg_ic_site& site) noexcept {
		const ref_receiver of = resolve_ref_receiver(ref);
		if (!of.cd) { return nullptr; }
		uint32_t slot = UINT32_MAX;
		if (site.cached_cd == of.cd) [[likely]] {
			assert(site.cached_epoch == of.cd->method_epoch() && "a class changed under a warm site");
			slot = site.cached_slot;
		} else {
			const reg_ic_runtime& rows = rc.ic_runtime[static_cast<size_t>(&site - rc.ic_sites.data())];
			for (uint8_t i = 0; i < rows.poly_count; ++i) {
				if (rows.poly[i].cd == of.cd) { slot = rows.poly[i].slot; }
			}
		}
		if (of.cells) { return slot < of.stride ? of.cells + slot : nullptr; }
		return slot != UINT32_MAX ? of.holder->unchecked_instance()->field_slot_value(slot) : nullptr;
	}

	// What a reference lane_deref_silent admits names, or nullptr where naming it raises (its element or entry removed, its owner gone, a
	// declared type no longer held): the case's general form raises that at its own instruction, which no case here has named yet
	JAI_NOINLINE const script_value* silent_referent(const script_value& ref) noexcept {
		try { return &ref.deref(); } catch (...) { return nullptr; }
	}

	// An array's element as one word, its bits out: a typed array's number or bool, an untyped one's plain value. 0: another value, or none there
	JAI_FORCEINLINE uint64_t array_word(const script_array& array, size_t index, const uint64_t* word_of_kind, script_int& bits) noexcept {
		const script_array::kind_t kind = array.kind();
		if (kind == script_array::kind_t::i64) {
			if (index >= array.ints().size()) [[unlikely]] { return 0; }
			bits = array.ints()[index];
			return word_of_kind[script_value::TYPEID_INT];
		}
		if (kind == script_array::kind_t::f64) {
			if (index >= array.floats().size()) [[unlikely]] { return 0; }
			bits = std::bit_cast<script_int>(array.floats()[index]);
			return word_of_kind[script_value::TYPEID_FLOAT];
		}
		if (kind == script_array::kind_t::hetero) {
			if (index >= array.values().size()) [[unlikely]] { return 0; }
			const script_value& element = array.values()[index];
			if (!element.trivially_copies() || element.raw_storage_index() == script_value::TYPEID_REFERENCE) { return 0; }
			bits = element.unchecked_payload_bits();
			return element.header_word();
		}
		if (kind != script_array::kind_t::b8 || index >= array.bytes().size()) { return 0; }
		bits = array.bytes()[index] != 0;
		return word_of_kind[script_value::TYPEID_BOOL];
	}

	// read_scalar over a reference to a field, a map's entry or an array's element
	JAI_NOINLINE bool load_scalar_referent(script_value& dst, const script_value& ref, const uint64_t* word_of_kind, uint64_t want) noexcept {
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		if (node && detail::ref_declared_type(ref)) { return false; }
		if (script_int bits = 0; node) { return array_word(*node, index, word_of_kind, bits) == want && (dst.unchecked_land_word(bits, want), true); }
		const script_value* const named = kept_elsewhere(ref);
		if (!named || named->header_word() != want || !declared_value_admits(detail::ref_declared_type(ref), *named)) { return false; }
		dst.assign_trivial(*named);
		return true;
	}

	// The number or bool of the canonical word `want` a slot holds or its reference names, read into dst. false: nothing touched, the LOAD decides
	JAI_FORCEINLINE bool read_scalar(script_value& dst, const script_value& held, const uint64_t* word_of_kind, uint64_t want) noexcept {
		const script_value* named = &held;
		if (held.raw_storage_index() == script_value::TYPEID_REFERENCE) {
			named = quiet_referent(held);
			if (!named) { return load_scalar_referent(dst, held, word_of_kind, want); }
		}
		if (named->header_word() != want) { return false; }
		dst.assign_trivial(*named);
		return true;
	}

	// The LOAD of a slot holding `ref` into dst, which owns nothing: the copy of the value kept for the reference, or the value a typed array's
	// element stands for, read from its buffer with no view made. false: nothing touched, the dereference decides (a reference to a reference, a
	// value a declared reference does not hold)
	JAI_NOINLINE bool load_referent(script_value& dst, const script_value& ref, engine* eng, const uint64_t* word_of_kind) {
		const type_info* const declared = detail::ref_declared_type(ref);
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		if (script_int bits = 0; node && !declared) {
			if (const uint64_t word = array_word(*node, index, word_of_kind, bits)) {
				dst.unchecked_land_word(bits, word);
				return true;
			}
		}
		if (const script_value* const named = node ? kept_element(*node, index) : kept_elsewhere(ref)) {
			if (named->raw_storage_index() == script_value::TYPEID_REFERENCE || !declared_value_admits(declared, *named)) { return false; }
			script_value::unchecked_copy_over_trivial(&dst, *named);
			return true;
		}
		if (!node || !node->is_typed() || node->is_inline() || index >= node->size()) { return false; }
		script_value element = node->get(index, eng);
		if (!declared_value_admits(declared, element)) { return false; }
		script_value::unchecked_relocate(&dst, &element);
		element.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return true;
	}

	// container[index] by value as one word (array_word), or a string's byte. 0: another value, an index out of range, or a read whose source op gives a
	// reference
	JAI_FORCEINLINE uint64_t element_word(const script_value& container, size_t index, uint32_t flags, bool custom, const uint64_t* word_of_kind, script_int& bits) noexcept {
		if (const script_array* const node = read_array(&container)) [[likely]] {
			return (flags & index_flag_lvalue_shape) && (custom || !(flags & index_flag_transient_read)) ? 0 : array_word(*node, index, word_of_kind, bits);
		}
		if (container.raw_storage_index() != script_value::TYPEID_STRING || (flags & (index_flag_string_target | index_flag_lvalue_write))) { return 0; }
		const script_string& text = container.unchecked_as_string();
		if (index >= text.size()) [[unlikely]] { return 0; }
		bits = static_cast<unsigned char>(text[index]);
		return word_of_kind[script_value::TYPEID_CHAR];
	}

	JAI_FORCEINLINE bool copies_to_parameter(const script_value& kept) noexcept {
		if (kept.raw_storage_index() != script_value::TYPEID_OBJECT) { return kept.trivially_copies() || kept.raw_storage_index() == script_value::TYPEID_STRING; }
		const type_info* const stamp = kept.type_info_raw();
		return stamp && stamp->base_type == script_value_type::jai_shared_ptr_type;
	}

	// An element a by-value parameter takes as a copy that runs no code: a scalar, a null, a text or a shared_ptr handle. A class value's copy, and an
	// array's or a map's, is the bind's. kept: the element of an array of values
	JAI_FORCEINLINE bool copies_to_parameter(const script_array& node, const script_value* kept) noexcept {
		return kept ? copies_to_parameter(*kept) : node.kind() != script_array::kind_t::obj;
	}

	// An array's element that is a scalar, a null or a text, into dst, which owns nothing: its copy is the value on any path. false: another
	JAI_NOINLINE bool plain_element(script_value& dst, const script_array& node, size_t index, engine* eng) {
		const script_array::kind_t kind = node.kind();
		if (kind == script_array::kind_t::hetero) {
			const script_value& element = node.values()[index];
			if (!element.trivially_copies() && element.raw_storage_index() != script_value::TYPEID_STRING) { return false; }
			script_value::unchecked_copy_over_trivial(&dst, element);
			return true;
		}
		if (kind == script_array::kind_t::obj) { return false; }
		script_value element = node.get(index, eng);
		script_value::unchecked_relocate(&dst, &element);
		element.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return true;
	}

	// What a slot's LOAD copies out of a reference that names no slot, found with nothing raised: the value kept for it, or the one a typed
	// array's element reference materializes, which runs nothing. nullptr: the LOAD decides (a value a declared reference does not hold or would
	// materialize, a reference to a reference, a getter, a referent that is gone)
	JAI_NOINLINE const script_value* loaded_referent(const script_value& ref) noexcept {
		const type_info* const declared = detail::ref_declared_type(ref);
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		const script_value* named = node ? kept_element(*node, index) : kept_elsewhere(ref);
		if (!named && node && !declared && node->is_typed() && !(ref.holds_place() && node->kind() == script_array::kind_t::obj)) { named = silent_referent(ref); }
		return named && named->raw_storage_index() != script_value::TYPEID_REFERENCE && declared_value_admits(declared, *named) ? named : nullptr;
	}

	// What a slot's LOAD leaves, read where it is kept, with nothing run. nullptr: the LOAD decides
	JAI_FORCEINLINE const script_value* loaded_slot(const script_value& held) noexcept {
		if (held.raw_storage_index() != script_value::TYPEID_REFERENCE) [[likely]] { return &held; }
		const script_value* const quiet = quiet_referent(held);
		return quiet ? quiet : loaded_referent(held);
	}

	// The bytes of the text an array<string> keeps for the element a reference names, counted where it lives: a load would copy the handle. -1: another
	JAI_NOINLINE script_int text_element_size(const script_value& ref) noexcept {
		const type_info* const declared = detail::ref_declared_type(ref);
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		if (!node || node->kind() != script_array::kind_t::str || index >= node->strs().size() || (declared && declared->base_type != script_value_type::jai_string_type)) { return -1; }
		return static_cast<script_int>(node->strs()[index]->size());
	}

	// The object a reference names where it lives, held to its declared type. nullptr: the dereference decides, an inline array's element among the rest
	JAI_NOINLINE script_value::object_holder* named_object(const script_value& ref) noexcept { return resolve_ref_receiver(ref).holder; }

	// A leaf's receiver behind a reference: named_object's, or an inline element's view, which its array alone may hold: no word of a leaf makes another
	JAI_NOINLINE script_value::object_holder* named_receiver(const script_value& ref) {
		const ref_receiver of = resolve_ref_receiver(ref);
		if (!of.cells) { return of.holder; }
		size_t index = 0;
		const script_array* const node = ref.named_element(index);
		return node->inline_view_instance(index);
	}

	// The plan (a lean_entry_plan) a method's site keeps for the receiver's class. nullptr: a class it has not met, no object, or one with a field of the
	// method's name, which is called instead
	JAI_FORCEINLINE const void* kept_method_plan(const reg_call_site& cs, const reg_call_runtime& rt, const script_value::object_holder* h) noexcept {
		if (rt.kind != 3 || !h || !h->is_instance()) [[unlikely]] { return nullptr; }
		const class_instance* const inst = h->unchecked_instance();
		const class_definition* const cd = inst->get_class_definition();
		if (cd == cs.cached_cd) [[likely]] {
			assert(cs.cached_epoch == cd->method_epoch() && "a class changed under a warm site");
			return rt.field_free || !inst->has_field(cs.name_id) ? rt.cached_plan : nullptr;
		}
		for (uint8_t i = 0; i < rt.poly_count; ++i) {
			const reg_method_pic_entry& pe = rt.poly[i];
			if (pe.cd != cd) { continue; }
			assert(pe.epoch == cd->method_epoch() && "a class changed under a warm site");
			return pe.field_free || !inst->has_field(cs.name_id) ? pe.plan : nullptr;
		}
		return nullptr;
	}
	JAI_FORCEINLINE const void* kept_method_plan(const reg_call_site& cs, const reg_call_runtime& rt, const script_value& receiver) noexcept {
		return receiver.raw_storage_index() == script_value::TYPEID_OBJECT ? kept_method_plan(cs, rt, receiver.unchecked_object_handle().get()) : nullptr;
	}

	// Whether a call's site keeps an answer for the receiver's class: its method, or the slot of the field that holds the function
	JAI_FORCEINLINE bool receiver_kept(const reg_call_site& cs, const reg_call_runtime& rt, const script_value::object_holder* h) noexcept {
		return rt.kind == 5 ? h && h->is_instance() && h->unchecked_instance()->get_class_definition() == cs.cached_cd : kept_method_plan(cs, rt, h) != nullptr;
	}

	// arr[i].field over an array of objects, element `index` in range: the cell FIELD_GET_IC's site names where the array keeps the
	// element, its cells (an inline array of the site's class) or its instance (an array that holds its objects by handle, the instance of
	// the site's class). held: the register that alone may own the array, which then dies under the read while a landed element's handle
	// would outlive it. nullptr: the element's own read decides (no object there, another class, a field never set, a cell that holds a
	// reference)
	JAI_NOINLINE const script_value* site_field_of_element(const script_array& node, size_t index, const reg_ic_site& site, const script_value* held) noexcept {
		const script_value* cell = nullptr;
		if (node.is_inline()) {
			const class_definition* const cd = node.inline_class();
			if (!cd || site.cached_cd != cd || site.cached_slot >= node.inline_stride()) { return nullptr; }
			assert(site.cached_epoch == cd->method_epoch() && "a class changed under a warm site");
			cell = node.inline_element(index) + site.cached_slot;
			return cell->raw_storage_index() != script_value::TYPEID_INVALID ? cell : nullptr;
		}
		if (held && !(held->raw_storage_index() == script_value::TYPEID_ARRAY && held->unchecked_array_count() >= 2)) { return nullptr; }
		script_value::object_holder* const holder = node.boxed_objs()[index].handle.get();
		if (!holder || !holder->is_instance()) { return nullptr; }
		class_instance* const inst = holder->unchecked_instance();
		const class_definition* const cd = inst->get_class_definition();
		if (!cd || site.cached_cd != cd) { return nullptr; }
		assert(site.cached_epoch == cd->method_epoch() && site.cached_slot != 0xFFFFFFFFu && "a class changed under a warm site");
		cell = inst->field_slot_value(site.cached_slot);
		return cell && cell->raw_storage_index() != script_value::TYPEID_REFERENCE ? cell : nullptr;
	}

	// A field read whose receiver is of another class than its site holds: the cell at the slot the site's rows keep for that class.
	// nullptr: the site met no such class yet (the general read answers, and gives it a row). The site names its rows by its own place in
	// the chunk: the read keeps nothing more in hand for this
	JAI_NOINLINE const script_value* site_field_of_row(const reg_chunk& rc, const reg_ic_site& site, class_instance& inst, const class_definition* cd) noexcept {
		const reg_ic_runtime& rows = rc.ic_runtime[static_cast<size_t>(&site - rc.ic_sites.data())];
		for (uint8_t i = 0; i < rows.poly_count; ++i) {
			if (rows.poly[i].cd == cd) { return inst.field_slot_value(rows.poly[i].slot); }
		}
		return nullptr;
	}

	// The fields of an object of class `want` as r_inlined_arg names them; null: another class's, or fields that stand in no one run
	JAI_FORCEINLINE const script_value* inlined_object_fields(const script_value::object_holder* h, const class_definition* want, uint32_t min_slots) noexcept {
		const class_instance* const inst = h && h->is_instance() ? h->unchecked_instance() : nullptr;
		if (!inst || inst->get_class_definition() != want) [[unlikely]] { return nullptr; }
		uint32_t count = 0;
		const script_value* const fields = inst->field_cells(count);
		return count >= min_slots ? fields : nullptr;
	}

	// Resolve a reference argument for r_inlined_arg (inline element place/holder or object ref -> contiguous field array).
	// noexcept: any dead or mismatched reference returns nullptr and bails to twin_pc.
	// An argument taken ahead of a later one keeps what it evaluated to beside the reference the parameter binds: the leaf reads the reference
	JAI_NOINLINE const script_value* inlined_ref_fields(const script_value& arg, const class_definition* want, uint32_t min_slots) noexcept {
		const auto* const taken = detail::deferred_argument(arg);
		const script_value& ref = taken ? taken->argument_source->lvalue : arg;
		if (ref.raw_storage_index() != script_value::TYPEID_REFERENCE) { return nullptr; }
		const type_info* const declared = detail::ref_declared_type(ref);
		if (declared && (declared->base_type != script_value_type::jai_object_type || want->get_type_id() != declared->id)) { return nullptr; }
		size_t idx = 0;
		const script_array* const node = ref.named_element(idx);
		if (node && node->is_inline()) {
			if (idx < node->inline_count() && node->inline_class() == want && node->inline_stride() >= min_slots) {
				return node->inline_element(idx);
			}
			return nullptr;
		}
		return inlined_object_fields(named_object(ref), want, min_slots);
	}
}

namespace reg_detail {
	// MATH_F's rows off the loop, as a block's C_UNARY_F keeps its own off its switch
	static JAI_NOINLINE script_float unary_float(uint32_t fn, script_float x) noexcept {
		return detail::eval_scalar_unary(static_cast<detail::math_fn>(fn), x).f;
	}
	// TO_INT's ints but the truncation, which the loop makes; false: there is none
	static JAI_NOINLINE bool int_made(uint8_t how, const script_value& of, script_int& out) noexcept {
		if (how == k_int_abs) {
			const script_int x = of.unchecked_int_payload();
			out = x > 0 || x == INT64_MIN ? x : -x;
			return x != INT64_MIN;
		}
		const script_float x = of.unchecked_float_payload();
		const script_float whole = how == k_int_floor ? std::floor(x) : how == k_int_sign ? static_cast<script_float>((x > 0.0) - (x < 0.0)) : x;
		if (!detail::float_fits_script_int(whole)) { return false; }
		out = static_cast<script_int>(whole);
		return true;
	}
	// Field by field: a copy of the whole would wait for the stores
	static JAI_FORCEINLINE void read_number(const script_value& v, detail::scalar_num& n) noexcept {
		n.is_int = v.raw_storage_index() == script_value::TYPEID_INT;
		if (n.is_int) { n.i = v.unchecked_int_payload(); } else { n.f = v.unchecked_float_payload(); }
	}
	// MATH_MANY's rows but the four typed_words has over floats, the answer as its payload's bits and its kind
	static JAI_NOINLINE int64_t many_numbers(const reg_insn* pc, const script_value* slots, size_t& kind) noexcept {
		const uint32_t word = pc[1].raw, count = word >> k_many_count_shift;
		const detail::math_fn fn = static_cast<detail::math_fn>(word >> k_many_fn_shift & 0xFFu);
		const script_value* const third = slots + (word & 0xFFu);
		if (word & k_many_kept) {
			const script_value* const operands[] = { &slots[pc->b()], &slots[pc->c()], third };
			detail::scalar_num n[3];
			for (uint32_t i = 0; i < count; ++i) { read_number(*operands[i], n[i]); }
			const script_value& picked = *operands[detail::picked_operand(fn, n)];
			kind = picked.raw_storage_index();
			return picked.unchecked_payload_bits();
		}
		kind = (word & k_many_floats) ? script_value::TYPEID_FLOAT : script_value::TYPEID_INT;
		if (word & k_many_floats) {
			script_float x[detail::k_math_operands] = { slots[pc->b()].unchecked_float_payload(), slots[pc->c()].unchecked_float_payload() };
			for (uint32_t i = 2; i < count; ++i) { x[i] = third[i - 2].unchecked_float_payload(); }
			if (count == 2) {
				detail::scalar_num out;
				detail::eval_scalar_pair(fn, detail::scalar_num{false, 0, x[0]}, detail::scalar_num{false, 0, x[1]}, out);
				return std::bit_cast<int64_t>(out.f);
			}
			return std::bit_cast<int64_t>(detail::vec_component_value(fn, x));
		}
		const script_int x[3] = { slots[pc->b()].unchecked_int_payload(), slots[pc->c()].unchecked_int_payload(), third->unchecked_int_payload() };
		if (detail::math_picks(fn)) { return detail::vec_component_exact(fn, x); }
		detail::scalar_num out;
		detail::eval_scalar_pair(fn, detail::scalar_num{true, x[0], 0.0}, detail::scalar_num{true, x[1], 0.0}, out);
		return out.i;
	}
	static constexpr bool whole_components(uint8_t storage) noexcept { return storage == script_value::TYPEID_IVEC2 || storage == script_value::TYPEID_IVEC3; }
	// Whether the numbers in the registers named make a math value's components: ints and floats, and int32s alone where they are whole
	static JAI_FORCEINLINE bool make_components(const script_value* slots, uint32_t registers, bool whole, uint32_t count) noexcept {
		for (; count != 0; --count, registers >>= 8) {
			const script_value& number = slots[registers & 0xFFu];
			const size_t kind = number.raw_storage_index();
			if (kind == script_value::TYPEID_FLOAT ? whole : kind != script_value::TYPEID_INT || (whole && number.unchecked_int_payload() != static_cast<int32_t>(number.unchecked_int_payload()))) { return false; }
		}
		return true;
	}
	// Those numbers into a math value's words, each rounded once from its own kind; a color of three opaque
	static JAI_FORCEINLINE void write_components(const script_value* slots, uint32_t registers, uint8_t storage, uint32_t count, uint8_t* words, bool floats = false) noexcept {
		const bool whole = whole_components(storage);
		const auto write = [&words](const auto component) { std::memcpy(std::exchange(words, words + 4), &component, 4); };
		for (uint32_t left = count; left != 0; --left, registers >>= 8) {
			const script_value& number = slots[registers & 0xFFu];
			if (floats || number.raw_storage_index() == script_value::TYPEID_FLOAT) [[likely]] { write(detail::math::to_f32(number.unchecked_float_payload())); }
			else if (whole) { write(static_cast<int32_t>(number.unchecked_int_payload())); }
			else { write(detail::math::to_f32(number.unchecked_int_payload())); }
		}
		if (storage == script_value::TYPEID_COLOR && count == 3) { write(1.0f); }
	}
	// How many numbers VEC_PUT's site names
	static JAI_FORCEINLINE uint32_t put_count(const reg_ic_site& site) noexcept {
		return static_cast<uint32_t>(script_array::vec_stride(static_cast<script_array::kind_t>((site.expected_scalar_typeid & k_put_kind) - script_array::vec_storage_index(script_array::kind_t::hetero)))) - (site.expected_scalar_typeid & k_put_opaque ? 1 : 0);
	}
	static JAI_NOINLINE bool vec_make(script_value* slots, const reg_insn* pc, engine* eng) {
		uint32_t words[4];
		const uint32_t count = pc->c() & k_make_count;
		if (!make_components(slots, pc[1].raw, whole_components(pc->b()), count)) { return false; }
		write_components(slots, pc[1].raw, pc->b(), count, reinterpret_cast<uint8_t*>(words));
		slots[pc->a()] = script_value::make_vec(script_array::vec_value_type(static_cast<script_array::kind_t>(pc->b() - script_array::vec_storage_index(script_array::kind_t::hetero))), words, eng);
		return true;
	}
}

// SCALAR_V's rows, with nothing run and nothing raised: the source op's answer over operands that are plain scalars, into the first. false:
// the source op answers (an operand of another kind, or an error, which it raises in its own place)
JAI_NOINLINE bool vm_backend::reg_scalar_rows(script_value* at, uint32_t form, uint32_t row) {
	if ((form & ~k_scalar_count) == k_scalar_cast) {   // cast<int>, cast<float> or cast<bool> of an int, a float or a bool where it stands (exec_cast_temp's rows)
		script_value& v = at[0];
		const size_t from = v.raw_storage_index();
		int64_t out;
		if ((from != script_value::TYPEID_INT && from != script_value::TYPEID_FLOAT && from != script_value::TYPEID_BOOL) || (row == script_value::TYPEID_BOOL && detail::flags_type_of(v)) ||
		    !detail::cast_scalar_bits(from, from == script_value::TYPEID_BOOL ? (v.unchecked_bool_payload() ? 1 : 0) : v.unchecked_payload_bits(), row, out)) { return false; }
		v.unchecked_land_word(out, word_of_kind_[row]);
		return true;
	}
	if ((form & ~k_scalar_count) == k_scalar_unary) { return unary_in_place_out_of_line(at[0], row); }   // - and ~ as the general form's own first step takes them
	const uint32_t count = form & k_scalar_count;
	const script_value* args[8] = {};   // a math:: call over plain numbers: its scalar row (exec_math's), else the kernel itself
	for (uint32_t i = 0; i < count; ++i) {
		const size_t kind = at[i].raw_storage_index();
		if (kind != script_value::TYPEID_INT && kind != script_value::TYPEID_FLOAT) { return false; }
		args[i] = &at[i];
	}
	const detail::math_fn fn = static_cast<detail::math_fn>(row);
	detail::scalar_num n[3];
	for (uint32_t i = 0; i < count && i < 3; ++i) { reg_detail::read_number(at[i], n[i]); }
	if (detail::math_picks(fn) && detail::math_arity_accepts(fn, count)) {
		const script_value& picked = at[detail::picked_operand(fn, n)];
		at[0].unchecked_land_word(picked.unchecked_payload_bits(), word_of_kind_[picked.raw_storage_index()]);
		return true;
	}
	if (detail::scalar_num out; (count == 1 && detail::math_scalar_unary(fn) && detail::eval_scalar_unary_num(fn, n[0], out)) ||
	                            (count == 2 && detail::math_scalar_pair(fn) && detail::eval_scalar_pair(fn, n[0], n[1], out))) {
		at[0].unchecked_land_word(out.is_int ? out.i : std::bit_cast<int64_t>(out.f), word_of_kind_[out.is_int ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT]);
		return true;
	}
	auto result = detail::eval_math_intrinsic(fn, args, count, engine_);
	if (!result) { return false; }
	at[0] = std::move(result.value());
	return true;
}

// DYN_CAST over an object of a script class, with nothing run and nothing kept: the object's handle under the cast's target type where its
// class is the target's or derives from it (detail::instance_of_class's rule), else the target's null. false: the general cast answers (a
// host object, a class value that would become a handle to its copy, the last holder of an object turned away, whose release may run a
// destructor)
JAI_NOINLINE bool vm_backend::reg_dynamic_cast(frame& f, uint16_t node, script_value& v) {
	const cast_expr& cast = *static_cast<const cast_expr*>(f.code->nodes[node].get());
	const auto& holder = v.unchecked_object_handle();
	const class_definition* const seen = holder && holder->is_instance() ? holder->unchecked_instance()->get_class_definition() : nullptr;
	const type_info* const target = detail::cast_target_class(*cast.target);
	if (!seen || !target || target->is_enum) { return false; }
	if (seen->is_subtype_of(target->type_name)) {
		if (!cast.truth_read && !v.is_shared_ptr_type()) { return false; }
		v.set_type_info(cast.target);
		return true;
	}
	if (v.unchecked_object_count() < 2) { return false; }
	v = detail::cast_dynamic_null(cast, engine_);
	return true;
}

// An element of a typed array its place names, as the array gives it: the dereference has no value to name and would mint the place. false: no such
// element, an empty handle, or a declared reference, which its dereference holds to its type
bool vm_backend::element_through_place(const script_value& ref, script_value& to) {
	const script_value::reference_place* const place = ref.holds_place() ? ref.place_record() : nullptr;
	const script_array* const node = place ? place->elem_array : nullptr;
	if (!node || !node->is_typed() || place->elem_index >= node->size_inline() || detail::ref_declared_type(ref)) { return false; }
	if (node->kind() == script_array::kind_t::obj && !node->is_inline() && !node->boxed_objs()[place->elem_index].handle) { return false; }
	to = node->get(place->elem_index, engine_);
	return true;
}

JAI_NOINLINE op_status vm_backend::reg_deref_read(frame& f, uint32_t source_ip, uint8_t dst, uint8_t src) {
	f.ip = source_ip;
	const script_value& ref = stack_[f.window_base + src];
	if (ref.raw_storage_index() != script_value::TYPEID_REFERENCE) {
		if (dst != src) { stack_[f.window_base + dst] = ref; }
		return {};
	}
	const type_info* const stamped = ref.type_info_raw();
	if (dst != src && element_through_place(ref, stack_[f.window_base + dst])) { return {}; }
	if (!(stamped && stamped->declared_referent) && lane_deref_silent(ref)) {   // a declared reference's LOAD decides what it hands on
		const script_value& target = ref.deref();
		if (target.trivially_copies()) {
			script_value& d = stack_[f.window_base + dst];
			if (value_stack::dtor_elidable(d)) { d.assign_trivial(target); return {}; }
		}
		script_value copy(target);
		stack_[f.window_base + dst] = std::move(copy);
		return {};
	}
	// Cold reference kinds (property getter, string element, component, moved/removed element):
	// run the source op_load in place on a temporary stack top so exact getter/error behavior holds.
	const size_t saved = stack_.size();
	const vm_instruction& src_ins = f.code->code[source_ip];
	const op_status st = exec_load(f, src_ins);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	stack_[f.window_base + dst] = std::move(val);
	return {};
}

// FAR_GET of a slot of no declared kind, over a value that is no plain word: its LOAD. false: the source op's
JAI_NOINLINE bool vm_backend::reg_far_read(script_value& to, const script_value& from) noexcept {
	assert(value_stack::dtor_elidable(to));
	const script_value* const named = from.raw_storage_index() != script_value::TYPEID_REFERENCE ? &from : reg_detail::quiet_referent(from);
	if (named) { script_value::unchecked_copy_over_trivial(&to, *named); }
	return named != nullptr;
}

// The far slot at pc holds a cell: one only it holds gives its value back, as reg_slots_plain has it. false: something else shares it
JAI_NOINLINE bool vm_backend::reg_far_settle(frame& f, const reg_insn* pc) noexcept {
	script_value& held = stack_[f.window_base - (pc[1].raw & k_far_distance)];
	if (held.raw_storage_index() != script_value::TYPEID_REFERENCE) { return false; }
	script_value* const own = held.unique_cell_payload();
	if (!own) { return false; }
	script_value value = std::move(*own);
	held = std::move(value);
	return value_stack::dtor_elidable(held);
}

// FAR_GET or FAR_PUT over a cell something else holds, every operand at its position: the frame goes on at the source op
JAI_NOINLINE void vm_backend::reg_far_exit(frame& f, const reg_insn* pc) {
	++cells_counters_.kind_exits;
	reg_leave_registers(f, f.reg->source_ips[pc - f.reg->code.data()], static_cast<uint16_t>(pc[1].raw >> k_far_depth_shift));
}

JAI_NOINLINE op_status vm_backend::exec_reg_get_static(frame& f, uint8_t dst, uint32_t source_ip) {
	f.ip = source_ip;
	const vm_instruction& src_ins = f.code->code[source_ip];
	if (src_ins.op == opcode::op_const_folded) {
		stack_[f.window_base + dst] = f.code->constants[src_ins.a];
		return {};
	}
	const size_t saved = stack_.size();
	const op_status st = exec_get_static(f, src_ins);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	stack_[f.window_base + dst] = std::move(val);
	return {};
}

// op_this where the frame holds its receiver; any other frame's (a closure's, a coroutine's) is exec_this's own
JAI_NOINLINE op_status vm_backend::exec_reg_this(frame& f, uint8_t dst, uint32_t source_ip) {
	if (f.locals && f.locals->is_method && f.locals->this_object_ptr) [[likely]] {
		stack_[f.window_base + dst] = f.locals->get_this();
		return {};
	}
	f.ip = source_ip;
	const size_t saved = stack_.size();
	const op_status st = exec_this(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	stack_[f.window_base + dst] = std::move(val);
	return {};
}

// THIS_REF: a field of the frame's receiver, at its slot while the frame's layout holds, as push_this_field names it. false: nothing written
JAI_NOINLINE bool vm_backend::reg_this_reference(frame& f, const reg_insn* pc) {
	const reg_chunk& rc = *f.reg;
	const uint32_t at = static_cast<uint32_t>(pc - rc.code.data());
	const script_value* const cell = frame_this_field(f, pc->b() + 1u);
	if (!cell || cell->is_reference()) { return false; }
	const chunk* code = f.code;
	uint32_t ip = rc.source_ips[at];
	if (rc.word_notes[at] & k_note_copied) {
		reg_leaf_frame frames[reg_chunk::k_leaf_levels];
		if (!rc.leaf_frames(rc.inline_sites[rc.copied_words[at].site], at, frames)) { return false; }
		code = frames[0].code;
		ip = frames[0].ip;
	}
	const vm_instruction& named = code->code[ip];
	const uint64_t field_id = named.op == opcode::op_get_member ? static_cast<const member_expr*>(code->nodes[named.a].get())->member_id : code->symbols[named.b];
	stack_[f.window_base + pc->a()] = detail::field_reference_at(f.this_inst, pc->b(), field_id, *cell, engine_);
	return true;
}

// The exit of the guarded word the frame stands on
const reg_kind_exit& vm_backend::reg_exit_of(const frame& f) const {
	const std::vector<reg_kind_exit>& rows = f.reg->kind_exits;
	const auto found = std::lower_bound(rows.begin(), rows.end(), f.reg_pc, [](const reg_kind_exit& row, uint32_t pc) { return row.pc < pc; });
	assert(found != rows.end() && found->pc == f.reg_pc);
	if (found == rows.end() || found->pc != f.reg_pc) [[unlikely]] { throw runtime_error("Internal error: a guarded read in '" + f.code->function_name + "' has no exit"); }
	return *found;
}

// The word at pc is about to run a host's getter: the exit it has where containers evaluated ahead of it wait to be read
JAI_NOINLINE bool vm_backend::reg_getter_exit(frame& f, uint32_t pc) noexcept {
	const reg_chunk& code = *f.reg;
	f.reg_pc = pc;
	f.ip = code.source_ips[pc];
	reg_values_ahead(f);
	const auto behind = std::upper_bound(code.kind_exits.begin(), code.kind_exits.end(), pc, [](uint32_t at, const reg_kind_exit& row) { return at < row.pc; });
	const auto found = behind == code.kind_exits.begin() ? behind : behind - 1;
	if (found == code.kind_exits.end() || found->pc != pc || !found->getter) { return false; }
	++cells_counters_.kind_exits;
	reg_exit_pc_ = found->exit_pc;
	return true;
}

// The word the frame is at reads a member or a path through this slot
bool vm_backend::reg_leaves_ahead(frame& f, const script_value& slot) noexcept {
	return slot.raw_storage_index() == script_value::TYPEID_REFERENCE && !lane_deref_silent(slot) && reg_getter_exit(f, f.reg_pc);
}

// Where a guarded read's general form works: its word's register, or the read's own operand position where the word names a local
uint8_t vm_backend::reg_operand_position(const frame& f, uint8_t dst) const {
	const uint32_t operand_base = f.reg->operand_base;
	return dst >= operand_base ? dst : static_cast<uint8_t>(operand_base + reg_exit_of(f).depth - 1);
}

// A leaf's receiver of another class than its site's: one below it that answers the call with the leaf's own declaration, and keeps the fields
// the leaf names in the slots the leaf reads, runs the leaf too
JAI_NOINLINE bool vm_backend::reg_guard_subclass(frame& f, uint16_t site_index, const class_definition* cd) {
	const reg_inline_site& site = f.reg->inline_sites[site_index];
	if (!site.expected_cd) { return false; }
	for (const class_definition* const below : site.below_cd) { if (below == cd) { return true; } }
	if (site.classes_asked == reg_inline_site::k_classes_asked || reference_mode_) { return false; }
	reg_inline_site& row = warm_sites(f).inline_sites[site_index];
	++row.classes_asked;
	const auto room = std::find(std::begin(row.below_cd), std::end(row.below_cd), nullptr);
	if (room == std::end(row.below_cd) || !reg_inline_answers(row, cd)) { return false; }
	const vm_instruction& call = f.code->code[row.call_source_ip];
	if (call.op == opcode::op_class_operator && !operator_answers(*f.code, f.code->call_sites[call.b], cd, row.callee_name_id, *row.callee_decl)) { return false; }
	*room = cd;
	return true;
}

// The program variable an inlined leaf reads, found again after the program scope's serial moved; null: the slow twin's call reads it
JAI_NOINLINE const script_value* vm_backend::reg_inlined_name(frame& f, uint16_t row_index) {
	if (reference_mode_) { return nullptr; }
	environment& program = cached_global_env_ ? *cached_global_env_ : *environment_;
	reg_name_row& row = warm_sites(f).name_rows[row_index];
	const auto own = row.statics ? static_name_cell(*row.statics, row.symbol_id, false) : std::nullopt;
	row.kept = {own ? *own : program.declared_by_several_units(row.symbol_id) ? nullptr : program.get_value_ptr(row.symbol_id), program.local_epoch()};
	++cells_counters_.name_rows_filled;
	return row.kept.cell;
}

JAI_FORCEINLINE const script_value* vm_backend::reg_program_cell(frame& f, uint16_t row_index) {
	const reg_name_row& row = f.reg->name_rows[row_index];
	const environment* program = cached_global_env_;
	if (!program) [[unlikely]] { program = environment_.get(); }   // a parallel worker's: the running body's, the worker's root or its methods' scope, which share the chunk
	if (row.kept.scope_serial != program->local_epoch()) [[unlikely]] { return reg_inlined_name(f, row_index); }
	assert((!row.kept.cell || row.kept.cell == walked_name_cell(row, *program)) && "an inlined read's row holds another cell than its name");
	return row.kept.cell;
}

// An array an inlined leaf names, found where it lives with nothing run and kept in the leaf's register: nothing in a leaf moves a cell or binds
// another array to a name. false: what is there is another type's, or its elements are kept another way than the type's are
JAI_NOINLINE bool vm_backend::reg_inlined_array(frame& f, const reg_insn* pc, script_value* slots, class_instance* inst) {
	const uint32_t how = pc[1].raw, from = how & k_array_from;
	const uint16_t at = pc->bx();
	const script_value* cell = nullptr;
	if (from == k_array_name) {
		cell = reg_program_cell(f, at);
	} else if (from != k_array_reg) {
		cell = from == k_array_own_field ? frame_this_field(f, at + 1u) : inst->field_slot_value(at);
	} else if (slots[at].raw_storage_index() != script_value::TYPEID_REFERENCE) {
		cell = &slots[at];
	} else if (!detail::deferred_argument(slots[at])) {
		cell = reg_detail::loaded_referent(slots[at]);
	}
	if (!cell || cell->raw_storage_index() != script_value::TYPEID_ARRAY) { return false; }
	const uint32_t kind = (how >> k_array_kind_shift) & 0xFu;
	if (kind != k_elements_called && static_cast<uint32_t>(cell->unchecked_array_node()->kind()) != kind) { return false; }
	const type_info* const type = cell->type_info_raw();
	const type_info* const asked = f.reg->array_types[static_cast<uint16_t>(how)].get();
	const bool untyped = !type || !type->element_type() || type->element_type()->base_type == script_value_type::jai_any_type;
	if (type != asked && !(asked ? type && type->equals(*asked) : untyped || kind != static_cast<uint32_t>(script_array::kind_t::hetero))) { return false; }   // no type asked: a buffer's kind is its elements' type
	slots[pc->a()].unchecked_land_word(reinterpret_cast<int64_t>(cell), word_of_kind_[script_value::TYPEID_INT]);
	return true;
}

// An index past an array's end, raised at a leaf's word pc
void vm_backend::reg_element_fault(frame& f, const reg_insn* pc, uint64_t index, size_t size) {
	reg_sync(f, pc);
	(void)raise_from(detail::index_out_of_bounds_error(symbolizer_, detail::array_index_out_of_bounds_text, detail::array_index_out_of_bounds_slotless, static_cast<script_int>(index), size));
}

// A word whose own test failed (a compare over a value predicted a char): its exit
JAI_NOINLINE uint32_t vm_backend::reg_guard_exit(frame& f) {
	if (f.reg && !f.reg->inline_sites.empty()) {
		if (const reg_inline_site* is = f.reg->inline_site_at(f.reg_pc)) {
			if (const reg_insn asked = f.reg->code[f.reg_pc]; asked.op() == reg_op::r_guard_ref) {
				if (is->own_this) { reg_own_this(f, &stack_[f.window_base + is->own_this]); }   // asked behind the receiver's guard: the call itself starts under the frame's own `this`
				const auto* const method = static_cast<const lean_entry_plan*>(is->entry_plan.get());
				const std::vector<parameter>& ps = method ? method->decl->parameters : is->entered->parameters();
				take_back_references(ps, *is->callee_chunk, f.window_base + is->base, (asked.c() & k_ref_placed) ? asked.b() : ps.size());   // the placed ones are asked first
			}
			return is->twin_pc;
		}
	}
	++cells_counters_.kind_exits;
	return reg_exit_of(f).exit_pc;
}

// A guarded MOV_S over its kind under another type_info of the same type, as a converted map's values carry their map's, or over an operator's operand that is a
// reference to a value of the kind, which the operator reads through: no other kind to leave for
JAI_NOINLINE bool vm_backend::reg_mov_same_type(frame& f, const reg_insn& word) noexcept {
	const uint8_t kind = word.c() & k_mov_kind;
	script_value& from = stack_[f.window_base + word.b()];
	const bool through = (word.c() & k_mov_exit) && from.raw_storage_index() == script_value::TYPEID_REFERENCE && !from.holds_place();
	const script_value* const named = through ? reg_detail::loaded_referent(from) : &from;
	if (!named || named->raw_storage_index() != kind) { return false; }
	const type_info* const stamp = named->type_info_raw();
	const bool plain = through && (named->header_word() == word_of_kind_[kind] || ((word.c() & k_mov_any) && kinds_held(*named) != reg_observation::other));
	if (!plain && (!stamp || !stamp_of_kind_[kind] || !stamp->equals(*stamp_of_kind_[kind]))) { return false; }
	const int64_t bits = named->unchecked_payload_bits();
	if (through && word.b() >= f.operand_base) {
		if (!reference_ends_nothing(from)) { return false; }
		from = make_null();
	}
	stack_[f.window_base + word.a()].unchecked_land_word(bits, word_of_kind_[kind]);
	return true;
}

// A copied leaf's word whose own row missed: true where the callee's row of the word knows what this one's does not, which has it now. Asked again at
// the same word it says false: the row did not answer
bool vm_backend::reg_leaf_learns(frame& leaf) {
	reg_chunk& rc = const_cast<reg_chunk&>(*leaf.reg);
	reg_copied_word& copy = rc.copied_words[leaf.reg_pc];
	if (copy.learned || reference_mode_) {
		copy.learned = false;
		return false;
	}
	const reg_inline_site* site = &rc.inline_sites[copy.site];
	const reg_chunk* from = site->callee_reg.get();
	uint32_t pc = copy.pc;
	while (from->word_notes[pc] & k_note_copied) {
		const reg_copied_word& inner = from->copied_words[pc];
		pc = inner.pc;
		site = &from->inline_sites[inner.site];
		from = site->callee_reg.get();
	}
	const reg_insn origin = from->code[pc];
	const uint32_t row = rc.code[leaf.reg_pc].bx(), known = origin.op() == reg_op::r_place_arg ? from->place_args[origin.bx()].load.bx() : origin.bx();
	const auto* const method = static_cast<const lean_entry_plan*>(site->entry_plan.get());
	const std::shared_ptr<environment>* const closed_over = method ? &method->definition_env : site->entered ? &site->entered->closure_env : nullptr;
	const environment* const stands_in = closed_over && *closed_over ? closed_over->get() : detail::chain_root(environment_.get());
	const auto learn_name = [&](uint32_t to, uint32_t known_as) {
		reg_name_row& mine = rc.name_rows[to];
		const reg_name_row& theirs = from->name_rows[known_as];
		reg_kept_cell kept = theirs.kept;
		if (theirs.flags == k_name_cell && stands_in != environment_.get()) {   // the leaf's names stand in another scope than this body's: kept as a namespace's are
			if (!kept_cell(leaf, kept, *stands_in)) { return; }
			kept.rests |= k_rests_on_program;
			kept.scope_serial = ~environment_->local_epoch();
			kept.rests_on = rested_on(kept.rests);
		}
		if (!theirs.flags || (mine.flags == theirs.flags && mine.type_index == theirs.type_index && mine.kept.cell == kept.cell && mine.kept.scope_serial == kept.scope_serial &&
		                      mine.kept.rests_on == kept.rests_on)) { return; }
		mine.flags = theirs.flags;
		mine.type_index = theirs.type_index;
		mine.kept = kept;
		copy.learned = true;
	};
	switch (rc.code[leaf.reg_pc].op()) {
	case reg_op::r_get_name: case reg_op::r_set_name: case reg_op::r_name_index: case reg_op::r_name_index_s:
		learn_name(row, known);
		break;
	case reg_op::r_field_get_ic: case reg_op::r_field_path:
		if ((rc.ic_sites[row].flags & k_ic_root_name) == k_ic_root_name) { learn_name(rc.ic_sites[row].root, from->ic_sites[known].root); }
		for (uint32_t link = 0;; ++link) {
			reg_ic_site& mine = rc.ic_sites[row + link];
			const reg_ic_site& theirs = from->ic_sites[known + link];
			if (mine.flags & k_ic_general) { return copy.learned = false; }
			if (theirs.cached_cd && (mine.cached_cd != theirs.cached_cd || mine.cached_epoch != theirs.cached_epoch || mine.cached_slot != theirs.cached_slot)) {
				mine.cached_cd = theirs.cached_cd;
				mine.cached_epoch = theirs.cached_epoch;
				mine.cached_slot = theirs.cached_slot;
				copy.learned = true;
			}
			if (from->ic_runtime[known + link].poly_count > rc.ic_runtime[row + link].poly_count) {
				rc.ic_runtime[row + link] = from->ic_runtime[known + link];
				copy.learned = true;
			}
			if (!(mine.flags & k_ic_more)) { break; }
		}
		break;
	default:
		break;
	}
	class_sites_warm_ = class_sites_warm_ || copy.learned;
	return copy.learned;
}

// A var row's argument that is a plain scalar, under the var's stamp
JAI_FORCEINLINE bool vm_backend::land_var_scalar(const chunk::plan_table& table, size_t i, script_value& arg) noexcept {
	const uint64_t held = arg.header_word();
	const uint8_t kind = script_value::header_kind(held);
	constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
	if (table.kind[i] != chunk::plan_table::k_var || !table.tag[i] || !((k_scalars >> kind) & 1u) || held != word_of_kind_[kind]) { return false; }
	arg.unchecked_land_word(arg.unchecked_payload_bits(), table.word[i] ^ script_value::TYPEID_INT ^ kind);
	return true;
}

// The frame a copied leaf's call would have made, over the registers the leaf's words wrote, on the callee's own word this one stands for
vm_backend::frame& vm_backend::reg_leaf_push(dispatch_ctx& ctx, frame& caller) {
	const reg_chunk& rc = *caller.reg;
	const reg_copied_word& copy = rc.copied_words[caller.reg_pc];
	const reg_inline_site& site = rc.inline_sites[copy.site];
	const reg_call_site& cs = rc.call_sites[site.call_row];
	const reg_call_runtime& rt = rc.call_runtime[site.call_row];
	const reg_chunk* const callee_rc = site.callee_reg.get();
	chunk* const body = const_cast<chunk*>(site.callee_chunk.get());
	const auto* const method = static_cast<const lean_entry_plan*>(site.entry_plan.get());
	const chunk::function_plan& function = body->entry_plan;
	const chunk::plan_table& table = method ? method->table : function.table;
	assert(copy.stands() && rt.call_pc != k_invalid_u32 && "the rest of a leaf's return goes on where it runs");
	const size_t window = caller.window_base + site.base;
	script_value* slots = stack_.data() + caller.window_base;
	const bool called_on = site.kind == k_rinline_method;   // o.m(): the receiver stands below the arguments, as its call leaves it
	if (called_on) {
		reg_own_this(caller, &slots[site.own_this]);
		if (site.receiver != k_reg_none) {
			script_value receiver = (site.receiver == k_reg_field ? *frame_this_field(caller, site.recv_field + 1u) : slots[site.receiver]).deref_elements();
			stack_[window - 1] = std::move(receiver);
		}
	}
	caller.ip = rt.call_ip;   // a reference that settles below may box one of the caller's locals, and the caller leaves its registers there
	caller.reg_pc = rt.call_pc + 1;
	for (size_t s = 0; s < site.settles.size(); ++s) {
		const reg_insn word = site.settles[s];
		slots = stack_.data() + caller.window_base;   // the word before may have run a getter, a constructor or a destructor, whose script may move the stack
		if (word.op() == reg_op::r_mov_v) { script_value::unchecked_copy_over_trivial(&slots[word.a()], slots[word.b()]); }
		else if (word.op() == reg_op::r_guard_ref) {   // a T& parameter the leaf read where its argument lives
			script_value& bound = slots[word.a()];
			const script_value& named = slots[word.b() != k_reg_none ? word.b() : word.a()];
			if (named.is_reference() && !named.holds_place() && !lane_deref_silent(named)) {   // a host's property, judged ahead of the leaf: judged again here, its getter runs behind what the leaf ran
				bound = script_value(named);
				script_value::bind_view(bound);
				continue;
			}
			const parameter& p = (method ? method->decl->parameters : site.entered->parameters())[word.c()];
			if (word.b() != k_reg_none) { bound = make_null(); }
			else if (!bound.is_reference()) {
				script_value held = std::move(bound);
				held = detail::make_reference_argument_temporary(p, held, engine_);
				stack_[caller.window_base + word.a()] = std::move(held);
				continue;
			}
			[[maybe_unused]] const bool binds = bind_plain_reference(p, *body, caller, caller.code->call_sites[rt.site_idx], window, word.c(), table);
			assert(binds && "the leaf's guard asked it");
		} else if (word.op() == reg_op::r_vec_make) {   // the vector whose components the leaf read
			[[maybe_unused]] const bool made = reg_detail::vec_make(slots, &site.settles[s++], engine_);
			assert(made && "its numbers are known to make one");
		} else if (word.op() == reg_op::r_extended) {   // a receiver the caller's words kept no copy of so far
			const reg_extended_op& kept = rc.extended_ops[word.bx()];
			keep_receiver(caller, caller.code->code[kept.payload], slots[kept.r0]);
		} else { slots[word.a()].unchecked_land_word(word.op() == reg_op::r_load_b ? word.b() : word.sbx(), word_of_kind_[word.op() == reg_op::r_load_b ? script_value::TYPEID_BOOL : script_value::TYPEID_INT]); }
	}
	slots = stack_.data() + caller.window_base;
	script_value* const args = stack_.data() + window;
	for (size_t i = 0; i < cs.argc; ++i) { land_var_scalar(table, i, args[i]); }   // as the bind leaves it (reg_table_binds_slow)
	if (budget_tick_ < 1023) { ++budget_tick_; }
	assert(!has_return_value_);
	if (call_records_top_ == call_records_.size()) { call_records_.push_back(std::make_unique<call_record>()); }
	call_record& rec = *call_records_[call_records_top_++];
	const uint64_t shape = method ? method->serial : function.serial;
	if (rec.lean_shape != shape) {
		if (method) {
			if (static_cast<int64_t>(rec.lean_shape) <= 0) { shape_lean_record(rec); }
			rec.locals.function_name = method->name;
			rec.locals.scope_static = method->cls;
			rec.ast = method->decl.get();
		} else {
			if (static_cast<int64_t>(rec.lean_shape) >= 0) { shape_function_record(rec); }
			rec.locals.function_name = site.entered->name;
		}
		rec.lean_shape = shape;
		rec.return_type = method ? method->return_type : function.return_type;
		rec.return_conv_class = method ? method->return_conv : function.return_conv;
	}
	rec.f.unit = method ? method->unit : site.entered->unit;
	rec.reg_call = 2;
	rec.f.plain_exit = caller.reg != nullptr;   // a settled reference may have boxed one of the caller's locals
	rec.reg_land = cs.ret_land;
	rec.f.standing = {};
	rec.f.window_live = callee_rc->frame_slots;
	rec.caller = &caller;
	rec.f.pending_base = pending_callees_.size();
	rec.locals.scope_state = method ? uint8_t{0} : static_cast<uint8_t>(detail::member_scope_state::none);
	if (method) {
		reg_detail::borrow_handle_bits(*rec.locals.this_object_ptr, called_on ? args[-1] : *caller.locals->this_object_ptr);
		rec.this_borrowed = true;
		rec.locals.is_method = true;
		class_instance* const inst = rec.locals.this_object_ptr->unchecked_object_handle()->unchecked_instance();
		const class_definition* const cd = inst->get_class_definition();
		const bool binds = method->member_class && member_layout_same_out_of_line(*body, cd);
		rec.f.this_inst = binds ? inst : nullptr;
		rec.f.this_cd = cd;
		rec.f.this_gen = *layout_gen_;
		if (environment_.get() != method->definition_env.get()) { reg_switch_env(rec, method->definition_env); }
	} else {
		reg_switch_fn_env(rec, *site.entered, *body);
	}
	++current_call_depth_;
	rec.f.code = body;
	rec.f.reg = callee_rc;
	rec.f.reg_pc = copy.pc;
	rec.f.ip = callee_rc->source_ips[copy.pc];
	rec.f.window_base = window;
	rec.f.stack_base = called_on ? window - 1 : window;
	enter_unit(rec.f.unit);
	frames_.push_back(&rec.f);
	stack_.count = window + callee_rc->frame_size;
	reg_clear_held(rec.f);
	*ctx.fp = &rec.f;
	return rec.f;
}

// A copied leaf's receiver that stands at its position as an element's place, or as a reference whose end ends nothing: its object there, once its class is
// the leaf's. Any other reference is the call's
JAI_NOINLINE script_value::object_holder* vm_backend::reg_leaf_receiver(frame& f, script_value& recv, uint16_t site) {
	const bool placed = recv.holds_place();
	const script_value* const kept = placed || !reference_ends_nothing(recv) || detail::ref_declared_type(recv) ? nullptr : reg_detail::silent_referent(recv);
	const script_value::object_holder* const named = placed ? reg_detail::named_receiver(recv)
	                                               : kept && kept->raw_storage_index() == script_value::TYPEID_OBJECT ? kept->unchecked_object_handle().get() : nullptr;
	const class_definition* const cd = named && named->is_instance() ? named->unchecked_instance()->get_class_definition() : nullptr;
	if (!cd || (cd != f.reg->inline_sites[site].expected_cd && !reg_guard_subclass(f, site, cd))) { return nullptr; }
	script_value object = placed ? recv.deref_elements() : *kept;
	if (placed) { retire_elem_place_slot(recv); }
	recv = std::move(object);
	return recv.raw_storage_index() == script_value::TYPEID_OBJECT ? recv.unchecked_object_handle().get() : nullptr;
}

// Whether a copied leaf's T& parameter may name what its argument does, asked before anything of the leaf runs: a local is read where it is, any other
// argument becomes the parameter at its position. false: the call itself binds it, or raises
JAI_NOINLINE bool vm_backend::reg_leaf_reference(frame& f, const reg_insn* pc) {
	const reg_chunk& rc = *f.reg;
	const uint32_t at = static_cast<uint32_t>(pc - rc.code.data());
	const uint8_t k = pc->b(), kind = pc->c() & k_ref_kind;
	if (k == k_reg_none) { return false; }   // a parameter by value takes that kind alone
	const bool placed = (pc->c() & k_ref_placed) != 0, members = (pc->c() & k_ref_members) != 0;
	const script_value& named = stack_[f.window_base + pc->a()];
	if (kind == script_value::TYPEID_OBJECT && !placed && reg_detail::named_class(named, members)) { return true; }   // of the argument's declared class, which T takes
	// the leaf reads the argument where it is, without the parameter's type: its own storage has to hold it to that type, whatever is stored under another name
	const auto enforced = [&named] { return !named.is_reference() ? named.type_info_raw() : detail::ref_declared_type(named) ? nullptr : detail::ref_enforced_type(named); };
	if (kind && kind != script_value::TYPEID_OBJECT && !placed && named.is_reference()) {
		if (const script_value* const quiet = reg_detail::quiet_referent(named); quiet && quiet->raw_storage_index() == kind) {
			if (const type_info* const holds = enforced(); holds && !detail::var_slot(holds)) { return true; }
		}
	}
	if (rc.word_notes[at] & k_note_copied) { return false; }   // a leaf's leaf: the callee's own word asks
	const reg_inline_site& site = rc.inline_sites[rc.copied_words[at].site];
	const auto* const method = static_cast<const lean_entry_plan*>(site.entry_plan.get());
	const chunk::plan_table& table = method ? method->table : site.callee_chunk->entry_plan.table;
	if (const type_info* const referent = table.tag[k]; !placed && class_referent(referent)) {
		const class_definition* const cd = reg_detail::named_class(named, members);
		return cd && reg_detail::declared_class_admits(referent, cd, nullptr);
	}
	if (placed && (bind_row_element(table, k, stack_[f.window_base + pc->a()]) || bind_row_entry(table, k, stack_[f.window_base + pc->a()]))) { return true; }
	const call_site& call = f.code->call_sites[rc.call_runtime[site.call_row].site_idx];
	const parameter& p = (method ? method->decl->parameters : site.entered->parameters())[k];
	reg_clear_held(f);
	if (!placed) {
		if (const type_info* const declared = slot_declared_ref(*site.callee_chunk, p.slot_index)) {
			if (detail::ref_carries_type(declared, enforced(), engine_)) { return false; }
		}
		vm_instruction load;
		load.op = opcode::op_load;
		load.a = f.standing.far_slots + pc->a();
		return place_operand_admits(f, call, load, k, table);
	}
	f.reg_pc = at;
	f.ip = site.call_source_ip;
	class_instance* const receiver = site.own_this ? f.this_inst : nullptr;   // the argument is the caller's, read under the frame's own `this`
	if (receiver) { reg_own_this(f, &stack_[f.window_base + site.own_this]); }
	const bool binds = bind_plain_reference(p, *site.callee_chunk, f, call, f.window_base + site.base, k, table) && !is_unwinding_;   // the copy it lets go of may raise
	if (binds && receiver) {
		f.this_inst = receiver;
		f.this_cd = receiver->get_class_definition();
		f.this_gen = *layout_gen_;
	}
	return binds;
}

// The probes a copied leaf left out (copy_call), whose calls the frame that goes on at its word pc has still ahead of it: nothing the leaf ran since moves
// what they find, and one that finds no callee raises as the probe would have
op_status vm_backend::reg_leaf_probes(frame& f) {
	const reg_chunk& rc = *f.reg;
	const uint32_t pc = f.reg_pc;
	const uint32_t inside = (rc.word_notes[pc] & k_note_copied) ? rc.copied_words[pc].site : k_invalid_u32;
	for (uint16_t row = 0; row < rc.call_sites.size(); ++row) {
		const reg_call_runtime& rt = rc.call_runtime[row];
		if (!(rc.call_sites[row].flags & k_rcall_probed) || rt.leaf == k_no_leaf || rt.leaf == inside || pc <= rt.probe_pc || pc >= rc.inline_sites[rt.leaf].end_pc) { continue; }
		f.probe_words[rc.call_sites[row].callee_reg] = 0;
		if (exec_reg_probe_direct_slow(f, row) == op_status::failed) [[unlikely]] { return op_status::failed; }
		if (is_unwinding_) [[unlikely]] { return {}; }
	}
	f.ip = rc.source_ips[pc];
	return {};
}

// The frame goes on past words of its own code that a copied leaf ran as the loads they were copied from: the sites they load for take loaded values
JAI_NOINLINE void vm_backend::reg_leaf_loaded(const frame& f) noexcept {
	const reg_chunk& code = *f.reg;
	const auto calls = std::partition_point(code.place_args.begin(), code.place_args.end(), [&](const reg_place_arg& row) { return code.call_runtime[row.site].call_ip < f.ip; });
	for (auto row = calls; row != code.place_args.end(); ++row) {
		if (row->pc < f.reg_pc && code.call_sites[row->site].placed) { reg_unplace_args(code, row->site, f.window_base, 0); }
	}
}

// The word the frame is at may run a host's getter, and script with it, which may end an element or an object placed for a call ahead: the call takes
// the values the loads give, as it does where no word was placed
JAI_NOINLINE void vm_backend::reg_values_ahead(const frame& f) noexcept {
	const reg_chunk& code = *f.reg;
	for (const reg_place_arg& row : code.place_args) {
		if (row.made >= reg_place_arg::argument::handed_on && row.pc < f.reg_pc && f.ip < code.call_runtime[row.site].call_ip && code.call_sites[row.site].placed) {
			reg_unplace_args(code, row.site, f.window_base, f.reg_pc);
		}
	}
}

// The entry of a leaf given back is the jump to its call, which finds the callee the name has now
static bool stands_in_leaf(const reg_chunk& rc, uint32_t pc) noexcept {
	if (!(rc.word_notes[pc] & k_note_copied)) { return false; }
	const reg_inline_site& site = rc.inline_sites[rc.copied_words[pc].site];
	return !site.invalidated || site.entry_pc != pc;
}

// A copied leaf's word that does not go on where it runs: the frame the leaf's call would have made goes on at it in the callee's own code, and
// returns behind the call's word in the leaf's twin. The same frame: its row has the callee's answer now, and the word runs again
JAI_NOINLINE op_status vm_backend::reg_leaf_exit(dispatch_ctx& ctx, frame& leaf, bool rows) {
	const bool left = leaf.reg->code[leaf.reg_pc].op() == reg_op::r_leaf_exit;
	if (rows && !left && reg_leaf_learns(leaf)) { return {}; }
	++cells_counters_.leaf_exits;
	++leaf.reg->copied_words[leaf.reg_pc].exits;
	if (rows) {
		reg_chunk& rc = const_cast<reg_chunk&>(*leaf.reg);
		rc.leaf_left(rc.inline_sites[rc.copied_words[leaf.reg_pc].site]);
	}
	frame* at = &leaf;
	do {
		at = &reg_leaf_push(ctx, *at);
		if (!at->reg->place_args.empty()) { reg_leaf_loaded(*at); }
		if (at->reg->inline_sites.empty()) { continue; }
		if (reg_leaf_probes(*at) == op_status::failed) [[unlikely]] { return op_status::failed; }
		if (is_unwinding_) [[unlikely]] { return {}; }
	} while (stands_in_leaf(*at->reg, at->reg_pc));
	const reg_insn word = at->reg->code[at->reg_pc];
	size_t counted = static_cast<size_t>(word.op());
	if (word.op() == reg_op::r_extended) { counted = 256u + static_cast<size_t>(at->code->code[at->ip].op); }
	if (leaf_exit_counts_.empty()) { leaf_exit_counts_.resize(1024); }
	++leaf_exit_counts_[counted + (left ? 0 : 512)];
	return {};
}

// A guarded read's value from the general form: dst takes it where it is the canonical word of `want`. Any other value stays at the read's own
// operand position, where the general form reads it, and the loop takes the word's exit
JAI_NOINLINE void vm_backend::reg_land_guarded(frame& f, script_value& value, uint8_t dst, uint8_t want) {
	if (reg_kind_holds(value.header_word(), want)) [[likely]] {
		stack_[f.window_base + dst] = std::move(value);
		return;
	}
	const reg_kind_exit& row = reg_exit_of(f);
	stack_[f.window_base + f.reg->operand_base + row.depth - 1] = std::move(value);
	if (!is_unwinding_) {
		reg_exit_pc_ = row.exit_pc;
		++cells_counters_.kind_exits;
	}
}

// THIS_GET_K where the frame's layout does not answer, or the field holds another kind: the source's LOAD
JAI_NOINLINE op_status vm_backend::reg_guarded_load(frame& f, uint32_t source_ip, uint8_t dst, uint8_t want) {
	if (f.reg && !f.reg->inline_sites.empty()) {
		if (const reg_inline_site* is = f.reg->inline_site_at(f.reg_pc)) {
			reg_exit_pc_ = is->twin_pc;
			return {};
		}
	}
	f.ip = source_ip;
	const size_t saved = stack_.size();
	const op_status st = exec_load(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	reg_land_guarded(f, val, dst, want);
	return {};
}

// A typed element read's general form: the source's INDEX, whose value is the element itself where it is of the predicted kind (the general
// read may leave its reference)
JAI_NOINLINE op_status vm_backend::reg_guarded_index(frame& f, uint32_t source_ip, uint8_t dst, uint8_t arr_reg, uint8_t idx_reg, uint8_t want) {
	if (f.reg && !f.reg->inline_sites.empty()) {
		if (const reg_inline_site* is = f.reg->inline_site_at(f.reg_pc)) {
			script_value& lent = stack_[f.window_base + arr_reg];
			const script_value& at = stack_[f.window_base + idx_reg];
			const script_array* const node = lent.raw_storage_index() == script_value::TYPEID_ARRAY ? lent.unchecked_array_node() : nullptr;
			const bool outside = node && at.raw_storage_index() == script_value::TYPEID_INT && static_cast<uint64_t>(at.unchecked_int_payload()) >= node->size() &&
			                     node->kind() == (want == script_value::TYPEID_INT ? script_array::kind_t::i64 : script_array::kind_t::f64);
			if (outside) { reg_element_fault(f, f.reg->code.data() + f.reg_pc, static_cast<uint64_t>(at.unchecked_int_payload()), node->size()); }
			lent = make_null();
			if (outside) { return op_status::failed; }
			reg_exit_pc_ = is->twin_pc;
			return {};
		}
	}
	const auto holds = [&](const script_value& v) { return v.raw_storage_index() == want && (f.reg->observed() ? kinds_held(v) != reg_observation::other : v.header_word() == word_of_kind_[want]); };
	if (f.reg->observed()) {   // an untyped array's number, read where it lives
		const script_value& cont = stack_[f.window_base + arr_reg];
		const script_value& idx = stack_[f.window_base + idx_reg];
		const script_array* const array = reg_detail::read_array(cont.raw_storage_index() == script_value::TYPEID_REFERENCE ? named_container(cont) : &cont);
		if (array && array->kind() == script_array::kind_t::hetero && idx.raw_storage_index() == script_value::TYPEID_INT && static_cast<size_t>(idx.unchecked_int_payload()) < array->values().size()) {
			if (const script_value& element = array->values()[static_cast<size_t>(idx.unchecked_int_payload())]; holds(element)) {
				const int64_t bits = element.unchecked_payload_bits();
				reg_release_positions(f, f.reg->code.data() + f.reg_pc, arr_reg, k_reg_none, k_reg_none);
				if (!is_unwinding_) { stack_[f.window_base + dst].unchecked_land_word(bits, word_of_kind_[want]); }
				return {};
			}
		}
	}
	const uint8_t at = reg_operand_position(f, dst);
	const op_status st = exec_reg_arr_get_slow(f, source_ip, at, arr_reg, idx_reg);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value value = std::move(stack_[f.window_base + at]);
	if (value.raw_storage_index() == script_value::TYPEID_REFERENCE) {
		script_value named = value.deref();
		if (is_unwinding_) [[unlikely]] { return {}; }
		if (holds(named)) { value = std::move(named); }
	}
	if (holds(value)) { value.unchecked_land_word(value.unchecked_payload_bits(), word_of_kind_[want]); }
	reg_land_guarded(f, value, dst, want);
	return {};
}

// A kind exit's last word: the activation goes on in the general form at resume_ip, its operands at their positions up to depth
JAI_NOINLINE void vm_backend::reg_leave_registers(frame& f, uint32_t resume_ip, uint16_t depth) {
	const size_t operands_at = f.window_base + f.reg->operand_base;
	const size_t op_top = operands_at + depth;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_loop: managed value above a kind exit's depth");
	}
#endif
	// a place over a plain local stays one: the general form's calls take it as a place, minted where a bind keeps it
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = operands_at; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	f.ip = resume_ip;
	if (f.reg->observed() && !debug_hook_) [[unlikely]] { observed_form_left(f, *f.reg); }
	leave_form(f, f.standing.deopted | k_reg_stays);
	f.plain_exit = 0;
}

// CONST_MOVED at pc
JAI_NOINLINE void vm_backend::reg_leave_consts(frame& f, uint32_t pc) {
	const std::vector<reg_chunk::beginning>& at = f.reg->beginnings;
	const auto here = std::lower_bound(at.begin(), at.end(), pc, [](const reg_chunk::beginning& b, uint32_t word) { return b.word < word; });
	reg_leave_registers(f, here->ip, static_cast<uint16_t>(here->depth));
}

// EXT_DEOPT. One that names a container read plain goes back to that read, what stands from there on let go; a reference in its place is bound as its
// receiver_view binds it, and the exit's next words go on. false: they do
JAI_NOINLINE bool vm_backend::reg_exit_leaves(frame& f, const reg_extended_op& x) {
	size_t at = x.r0 == k_reg_none ? stack_.size() : f.window_base + x.r0;
	if (at < stack_.size() && stack_[at].is_reference()) {
		script_value::bind_view(stack_[at]);
		return false;
	}
	for (; at < stack_.size(); ++at) { if (!value_stack::dtor_elidable(stack_[at])) { stack_[at] = make_null(); } }
	reg_leave_registers(f, x.payload, x.aux);
	return true;
}

// Ahead of a late receiver_view, what an operator[] handed back by value: a reference to it, since going back to the read would run the operator again
void vm_backend::reg_name_result(const frame& f, uint32_t read_ip, script_value& result) {
	const vm_instruction& next = f.code->code[read_ip + 1];
	if (!result.is_reference() && next.op == opcode::op_capture_arg && ((next.c >> 2) & 7) == capture_form_receiver && next.a == receiver_view && (next.b & k_receiver_late)) {
		result = script_value::make_cell_reference(std::move(result), engine_);
	}
}

// R[dst], the result of the call in front of `after`, is a reference where only the value it names is read: that value, of the kind the site
// predicted, takes its place. A reference whose end may run a destructor, or whose value a getter makes, stays
JAI_NOINLINE bool vm_backend::reg_lands_named_value(const frame& f, uint32_t after, uint8_t dst, uint8_t want) {
	script_value& landed = stack_[f.window_base + dst];
	const uint16_t site = after < f.reg->typed_landings.size() ? f.reg->typed_landings[after] : uint16_t{0};
	if (landed.raw_storage_index() != script_value::TYPEID_REFERENCE || !(site & reg_chunk::k_landing_value) || static_cast<uint8_t>(site) != dst) { return false; }
	const auto* const holder = landed.holds_place() ? nullptr : landed.get_reference_holder();
	script_value named = make_null();
	if (!((holder && holder->has_cell) || reference_ends_nothing(landed)) || !reg_detail::load_referent(named, landed, engine_, word_of_kind_) ||
	    !reg_kind_holds(named.header_word(), want)) { return false; }
	reg_clear_value(landed);
	landed.assign_trivial(named);
	return true;
}

// A call that predicted its result's kind landed another in R[dst], the call's own operand position: the frame, which stands on the call
// (f.ip), goes on after it in the general form. false: it goes on in registers, with the value the result names
JAI_NOINLINE bool vm_backend::reg_result_exit(frame& f, uint8_t dst, uint8_t want) {
	if (reg_lands_named_value(f, static_cast<uint32_t>(f.ip + 1), dst, want)) { return false; }
	++cells_counters_.kind_exits;
	reg_leave_registers(f, static_cast<uint32_t>(f.ip + 1), static_cast<uint16_t>(dst - f.reg->operand_base + 1));
	return true;
}

// A call the general form ran to its end left its result in R[dst]: what a site that predicted `want` of it asks before its next word runs
JAI_NOINLINE void vm_backend::reg_result_landed(frame& f, uint8_t dst, uint8_t want) {
	if (!f.reg || reg_kind_holds(stack_[f.window_base + dst].header_word(), want)) { return; }
	reg_result_exit(f, dst, want);
}

#ifndef NDEBUG
// The cell a full lookup gives a row's name in `scope`: what every quick read is held against in a Debug build
const script_value* vm_backend::walked_name_cell(const reg_name_row& row, const environment& scope) const {
	if (row.node_index == k_invalid_u32 && (row.qualified || (row.kept.rests & k_rests_on_program))) { return row.kept.cell; }   // a copied leaf's: its callee's to ask, whose class may reach what this one cannot, or whose scope is another
	if (row.qualified) { return qualified_name_cell(*frames_.back(), row.qualified, false); }
	if (row.statics) { if (const auto own = static_name_cell(*row.statics, row.symbol_id, false)) { return *own; } }
	return scope.walked_cell(row.symbol_id);
}
#endif

// The one test of a kept cell, for every word that finds a variable, a function or a class by name from `scope`. No two scopes of an engine ever
// have one serial, so what two closures of one text share answers only the one it was kept for. null: stale, or nothing is kept
JAI_FORCEINLINE script_value* vm_backend::kept_cell(const frame& f, const reg_kept_cell& kept, const environment& scope) const noexcept {
	const uint64_t serial = scope.local_epoch();
	if (kept.scope_serial != serial && (kept.scope_serial != ~serial || ((kept.rests & k_rests_on_layout) && !frame_globals_hold(f)) ||
	    (kept.rests != k_rests_on_layout && kept.rests_on != rested_on(kept.rests)))) { return nullptr; }
	return kept.cell;
}

// Where the changes an answer rests on stand. Each count only grows, so a sum is the one it was only while both its counts are
JAI_FORCEINLINE uint64_t vm_backend::rested_on(uint8_t rests) const noexcept {
	const uint64_t scopes = (rests & k_rests_on_every) ? env_symbolizer_->env_epoch() : env_symbolizer_->program_epoch();
	return (rests & k_rests_on_definitions) ? scopes + *definition_epoch_ : scopes;
}

// Keeps the cell the frame's scope just gave a name. The program scope's serial moves with every binding it gains, so its answers rest on that
// alone; `rests` is what else the caller's own rule rests on
void vm_backend::keep_cell(reg_kept_cell& kept, uint64_t name_id, script_value* cell, uint8_t rests) noexcept {
	const environment& scope = *environment_;
	++cells_counters_.name_rows_filled;
	if (cached_global_env_ && cached_global_env_->declared_by_several_units(name_id)) {   // each unit's code finds its own cell from one scope
		rests |= k_rests_on_every;
	} else if (!scope.is_program_scope()) {   // a scope around it may gain the name, and an empty one is used again under the serial it had
		rests |= k_rests_on_every;
	} else if (scope.parent_raw()) {   // a namespace's: the program or the namespace around it may bind the name anew
		rests |= k_rests_on_program;
	}
	kept = {cell, rests ? ~scope.local_epoch() : scope.local_epoch(), rested_on(rests), rests};
}

JAI_FORCEINLINE script_value* vm_backend::reg_row_cell(const frame& f, const reg_name_row& row) const noexcept {
	script_value* const cell = kept_cell(f, row.kept, *environment_);
	assert((!cell || cell == walked_name_cell(row, *environment_)) && "a name row holds another cell than its name");
	return cell;
}

// The variable an argument names to a T& parameter where no slot of the caller holds it, shared as the bind that found it shared it. False: that
// bind's (bind_symbol_reference), which boxes the variable, asks a host's property and refuses a function's name
JAI_NOINLINE bool vm_backend::share_named_argument(const frame& caller, const call_site& site, size_t i, script_value& bound) const {
	if (i >= site.arg_cells.size()) { return false; }
	const script_value* const cell = kept_cell(caller, site.arg_cells[i], *environment_);
	if (!cell || cell->raw_storage_index() != script_value::TYPEID_REFERENCE || cell->holds_place()) { return false; }
	const auto* const holder = cell->get_reference_holder();
	if (!holder || holder->property || holder->component_base || (holder->plain_cell() && holder->cell()->raw_storage_index() == script_value::TYPEID_FUNCTION && engine_->function_cell(cell))) { return false; }
	bound = *cell;
	return true;
}

// The variable a chain of members starts from, as the bind of the chain finds it: `this`, a frame's slot, a field of the receiver by its bare name or a
// variable of the program whose cell the site keeps. null: the bind's to find
JAI_NOINLINE const script_value* vm_backend::chain_root(const frame& caller, const call_site& site, size_t i, const expression* root) const {
	if (root->get_type() == node_type::this_expr) { return caller.locals && caller.locals->is_method ? caller.locals->this_object_ptr.get() : nullptr; }
	const auto* const name = root->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(root) : nullptr;
	if (!name || name->binding.global_qualified) { return nullptr; }
	if (name->binding.slot_index != SIZE_MAX) { return frame_slot(caller, name->binding.slot_index); }
	const chunk::this_field_argument* const field = caller.code->this_field_of(site, i);
	if (field && field->root) { return frame_this_field(caller, field->root); }
	return i < site.arg_cells.size() ? kept_cell(caller, site.arg_cells[i], *environment_) : nullptr;
}

// Keeps the cell bind_symbol_reference found the name in, where the name is the environment's alone: the variable bound (null: a member of it was)
JAI_NOINLINE void vm_backend::keep_named_argument(const frame& caller, const call_site& site, size_t i, uint64_t name, const script_value* bound) {
	if (!sites_keep_rows(*caller.code) || (i < site.arg_global.size() && site.arg_global[i])) { return; }
	const bool plain = lean_plain_frame(caller);
	const auto& past = caller.code->this_global_uses;
	if (!plain && (!frame_globals_hold(caller) || std::find(past.begin(), past.end(), name) == past.end())) { return; }
	script_value* const cell = environment_->get_value_ptr(name);
	if (!cell || (bound && (cell->raw_storage_index() != script_value::TYPEID_REFERENCE || cell->holds_place() || cell->get_reference_holder() != bound->get_reference_holder()))) { return; }
	if (site.arg_cells.size() <= i) { site.arg_cells.resize(std::max(site.arg_symbols.size(), i + 1)); }
	keep_cell(site.arg_cells[i], name, cell, static_cast<uint8_t>((plain ? 0u : k_rests_on_layout) | (caller.code->statics.cls ? k_rests_on_definitions : 0u)));   // a static method's class loaded again may take the name
}

// The variable a name row found, where it lives: its own cell, or the one its references share. null: the row is stale or the source op reads it
JAI_FORCEINLINE const script_value* vm_backend::reg_name_value(const frame& f, const reg_name_row& row) const noexcept {
	const script_value* const cell = reg_row_cell(f, row);
	if (!cell) { return row.flags == k_name_field ? frame_this_field(f, row.type_index + 1u) : nullptr; }
	return cell->raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(*cell) : cell;
}

// The container (a parallel worker's: the shared array its borrow views) a name's variable holds, off the loop: a loop that reads one often keeps it (HELD_INDEX)
JAI_NOINLINE const script_value* vm_backend::reg_name_container(const frame& f, uint16_t row) const noexcept {
	const script_value* const cell = reg_name_value(f, f.reg->name_rows[row]);
	return cell && reg_detail::subscripted(*cell) ? cell : nullptr;
}

// The source LOAD's value in dst, whatever stands at the positions above it: a subscript's container is fetched behind its index
JAI_NOINLINE op_status vm_backend::reg_load(frame& f, uint32_t source_ip, uint8_t dst) {
	f.ip = source_ip;
	const size_t saved = stack_.size();
	const op_status st = exec_load(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	stack_[f.window_base + dst] = std::move(stack_.back());
	stack_.truncate(saved);
	return {};
}

// The cell of a qualified name, or of a static method's name found without the class's scope. null: the source op finds the name
script_value* vm_backend::reg_static_named(frame& f, uint32_t source_ip, uint16_t row_idx) {
	const reg_name_row& row = f.reg->name_rows[row_idx];
	script_value* named = row.qualified ? qualified_name_cell(f, row.qualified, false) : nullptr;
	const bool of_method = f.code->member_class != nullptr;   // a static an instance method names: its receiver's class takes the name as no other member while the frame's layout holds
	if (row.statics && (cached_global_env_ || parallel_worker_) && !f.code->needs_frame_env && (!of_method || frame_globals_hold(f))) {
		const auto own = static_name_cell(*row.statics, row.symbol_id, false);
		named = own ? *own : of_method ? nullptr : parallel_worker_ ? environment_->get_env_var_ptr(row.symbol_id) : env_store_cell(f, source_ip * 3, row.symbol_id);
		if (named && named->deref_elements().raw_storage_index() == script_value::TYPEID_FUNCTION) { named = nullptr; }   // a function's read may hand out a value of its ended scope
	}
	return named;
}

// A name's row keeps the cell the source op at source_ip has just read it from, or named, its static's
void vm_backend::reg_keep_name(frame& f, uint32_t source_ip, uint16_t row_idx, script_value* named) {
	if (reference_mode_) { return; }
	reg_name_row& row = warm_sites(f).name_rows[row_idx];
	if (row.qualified) {
		if (named) {
			row.flags = k_name_cell;
			keep_cell(row.kept, row.symbol_id, named, k_rests_on_program | k_rests_on_definitions);
		}
	} else if (source_ip < f.code->this_field_slots.size() && f.code->this_field_slots[source_ip] != 0 && frame_globals_hold(f)) {
		row.flags = k_name_field;
		row.type_index = static_cast<uint16_t>(f.code->this_field_slots[source_ip] - 1);
	} else if (cached_global_env_ || parallel_worker_) {
		const bool plain = named || lean_plain_frame(f);   // else a member body's name past its members (global_cell's rule): the cell, while each frame's layout holds
		if (plain || (source_ip < f.code->this_global_ips.size() && f.code->this_global_ips[source_ip] == f.code->code[source_ip].b + 1 && frame_globals_hold(f))) {
			if (script_value* cell = named ? named : parallel_worker_ ? worker_env_cell(f, source_ip * 3) : armed_env_cell(f, source_ip * 3)) {
				row.flags = k_name_cell;
				keep_cell(row.kept, row.symbol_id, cell, static_cast<uint8_t>((plain && !(named && f.code->member_class) ? 0u : k_rests_on_layout) | (row.statics ? k_rests_on_definitions : 0u)));
			}
		}
	}
	if (!f.reg->held_words.empty() && reg_name_container(f, row_idx)) { reg_hold_name(f, row_idx); }
}

JAI_NOINLINE op_status vm_backend::exec_reg_get_name_slow(frame& f, uint32_t source_ip, uint8_t dst, uint16_t row_idx) {
	const member_expr* const qualified = f.reg->name_rows[row_idx].qualified;
	script_value* const named = reg_static_named(f, source_ip, row_idx);
	if (!named) { reg_values_ahead(f); }
	if (named) {
		f.ip = source_ip;
		stack_[f.window_base + dst] = named->deref_elements();
	} else if (qualified) {
		if (const op_status st = exec_reg_get_static(f, dst, source_ip); st == op_status::failed || is_unwinding_) { return st; }
		reg_clear_held(f);   // a getter ran
	} else if (const op_status st = reg_load(f, source_ip, dst); st == op_status::failed || is_unwinding_) { return st; }
	if (const uint8_t want = f.reg->name_rows[row_idx].expected_scalar_typeid) {
		script_value val = std::move(stack_[f.window_base + dst]);
		reg_land_guarded(f, val, dst, want);
	}
	reg_keep_name(f, source_ip, row_idx, named);
	return {};
}

// What a bare name in a static method of cls is to a register row: a static field's cell, null where the source op alone reads or writes it (over
// the class's scope: another member, one out of reach, a store into a const), nothing where the environment answers. A static stores as a program's
// variable of its type does while the value it holds is of that type: a reload that gives it another keeps the value, which the next store converts.
// A worker reads its region's copy
std::optional<script_value*> vm_backend::static_name_cell(class_definition& cls, uint64_t name_id, bool writes) const {
	class_definition* owner = nullptr;
	script_value* const cell = cls.find_static_field_in_chain(name_id, &owner);
	if (!cell) { return cls.find_static_method_in_chain(name_id) || cls.find_cpp_base_class() ? std::optional<script_value*>(nullptr) : std::nullopt; }
	if (!detail::member_access_allowed(&cls, name_id, &cls)) { return nullptr; }
	if (parallel_worker_) { return writes || !parallel_method_pins_ ? nullptr : detail::region_static(*parallel_method_pins_, owner, name_id); }
	if (!writes) { return cell; }
	const type_info_ptr declared = owner->get_static_declared_type(name_id);
	const script_value* const shared = detail::static_shared_cell(*cell);
	const type_info* const held = (shared ? shared : cell)->type_info_raw();
	const bool stores = held && (!declared || declared->base_type == script_value_type::jai_any_type ? detail::var_slot(held) == static_cast<bool>(declared) : held->equals(*declared));
	return stores && !owner->is_const_static(name_id) ? cell : nullptr;
}

// The cell the environment gives a SET_NAME site's name where nothing ahead of the environment can take it (global_cell's rule; a member body lists
// the names past its members), kept in the site's row (keep_cell). null: the source op finds the name
JAI_NOINLINE script_value* vm_backend::reg_named_cell(frame& f, uint32_t source_ip, uint16_t row_idx) {
	const reg_name_row& held = f.reg->name_rows[row_idx];
	if (!cached_global_env_) { return nullptr; }
	if (script_value* const kept = reg_row_cell(f, held)) { return kept; }
	reg_name_row& row = warm_sites(f).name_rows[row_idx];
	uint8_t rests = 0;
	if (row.qualified) {
		rests = k_rests_on_program | k_rests_on_definitions;
	} else if (row.statics) {
		if (f.code->needs_frame_env || (f.code->member_class && !frame_globals_hold(f))) { return nullptr; }
		rests = f.code->member_class ? k_rests_on_layout | k_rests_on_definitions : k_rests_on_definitions;   // the class loaded again keeps other cells
	} else if (f.locals) { ensure_frame_member_scope(f, environment_.get()); }
	const auto own = row.qualified ? std::optional(qualified_name_cell(f, row.qualified, true)) : row.statics ? static_name_cell(*row.statics, row.symbol_id, true) : std::nullopt;
	if (!row.statics && !row.qualified && !lean_plain_frame(f)) {
		if (!frame_globals_hold(f)) { return nullptr; }   // this receiver's class may take the name; the next one's may not
		rests = k_rests_on_layout;   // a member body has a SET_NAME for no name of its members
	}
	script_value* const cell = own ? *own : row.statics && f.code->member_class ? nullptr : env_store_cell(f, source_ip * 3 + 2, row.symbol_id);
	if (!cell) { return nullptr; }
	row.flags = k_name_cell;
	keep_cell(row.kept, row.symbol_id, cell, rests);
	return cell;
}

// A write of C::n or ns::n as the bare name's: its own op names no slot and tells a store, a step and a postfix by other fields
static vm_instruction written_by_name(const vm_instruction& ins) {
	if (ins.op == opcode::op_set_static) { return {opcode::op_store, ins.a, k_invalid_u32}; }
	if (ins.op != opcode::op_member_compound) { return ins; }
	const uint32_t kind = ins.c & compound_kind_mask;
	if (!(ins.c & compound_flag_incdec)) { return {opcode::op_compound_store, ins.a, k_invalid_u32, kind}; }
	return {opcode::op_incdec, ins.a, k_invalid_u32, (kind == compound_plus ? incdec_flag_increment : 0) | ((ins.c & compound_flag_old_result) ? incdec_flag_postfix : 0)};
}

// The write of a variable that its word's own rows left (SET_NAME, STORE_V, SLOT_COMPOUND, STEP_V, REF_STORE): one found by name, one a closure or a
// reference shares, a number or a text where a reference names it, or text, a handle, a class value or a fresh container into a variable of its type. The rows the
// source op takes where the write calls nothing and converts no more than an int to a float, over the value where it stands. The words done, the
// statement's pop included; 0: nothing touched, the source op's
JAI_NOINLINE int vm_backend::reg_write_variable(frame& f, uint32_t source_ip, const reg_insn* pc) {
	const vm_instruction ins = written_by_name(f.code->code[source_ip]);
	const bool to_slot = pc->op() == reg_op::r_store_v || pc->op() == reg_op::r_ref_store;
	script_value* const slots = stack_.data() + f.window_base;
	script_value* cell = pc->op() == reg_op::r_set_name ? nullptr : &slots[to_slot ? pc->a() : pc->b()];
	if (reference_mode_ || (pc->op() == reg_op::r_store_v && pc->c()) || (parallel_worker_ && (!cell || cell->raw_storage_index() != script_value::TYPEID_REFERENCE))) {   // of what a worker's own local holds, a math value
		return !reference_mode_ && pc->op() == reg_op::r_slot_compound ? reg_math_compound(pc, slots[pc->b()], slots[pc->a()], pc->a(), pc->c()) : 0;
	}
	if (!cell && !(cell = reg_named_cell(f, source_ip, pc->bx()))) { return 0; }
	const uint8_t at = to_slot ? pc->b() : pc->a();
	const bool popped = pc[1].op() == reg_op::r_load_null && pc[1].a() == at;
	const int words = popped ? 2 : 1;
	script_value& v = stack_[f.window_base + at];
	bool element = false;
	if (cell->raw_storage_index() == script_value::TYPEID_REFERENCE) {
		script_value& named = *cell;
		cell = parallel_worker_ ? nullptr : named_cell(f, ins, named, v, element);
		if (!cell) { return reg_write_number(f, ins, named, v, !popped) ? words : 0; }
	}
	const uint64_t held = cell->header_word();
	const uint8_t kind = script_value::header_kind(held);
	const size_t vk = v.raw_storage_index();
	const uint64_t int_hdr = word_of_kind_[script_value::TYPEID_INT], float_hdr = word_of_kind_[script_value::TYPEID_FLOAT];
	if (ins.op == opcode::op_incdec) {
		const bool up = (ins.c & incdec_flag_increment) != 0;
		const bool takes_old = (ins.c & incdec_flag_postfix) != 0;
		if (reg_detail::plain_int_word(held, int_hdr, any_int_word_)) {
			const script_int old = cell->unchecked_int_payload();
			script_int stepped = 0;
			if (!(up ? ints::try_add(old, 1, stepped) : ints::try_sub(old, 1, stepped))) { return 0; }
			cell->unchecked_set_payload_bits(stepped);
			if (!popped) { v.unchecked_land_word(takes_old ? old : stepped, int_hdr); }
			return words;
		}
		if (kind != script_value::TYPEID_FLOAT) { return 0; }
		const script_float old = cell->unchecked_float_payload();
		const script_float stepped = old + (up ? 1.0 : -1.0);
		cell->unchecked_set_payload_bits(std::bit_cast<int64_t>(stepped));
		if (!popped) { v.unchecked_land_word(std::bit_cast<int64_t>(takes_old ? old : stepped), float_hdr); }
		return words;
	}
	if (ins.op == opcode::op_compound_store) {
		const uint32_t op = ins.c & compound_kind_mask;
		if (compound_scalar_in_place_out_of_line(*cell, v, op)) {
			if (!popped) { v.assign_trivial(*cell); }
			return words;
		}
		if (op != compound_plus || kind != script_value::TYPEID_STRING || (vk != script_value::TYPEID_STRING && vk != script_value::TYPEID_CHAR) || limits_->memory_tripped()) {
			return reg_math_compound(pc, *cell, v, at, op);
		}
		append_text_in_place(*cell, v, element || vk == script_value::TYPEID_CHAR);   // compound_append_string
		if (element) { cell->set_type_info(type_info_ptr{engine_->get_type_info_string()}); }
		if (popped) { v = make_null(); } else { v = *cell; }
		return words;
	}
	if (kind == script_value::TYPEID_REFERENCE || kind == script_value::TYPEID_CPP_BOUND || kind == script_value::TYPEID_WEAK_PTR) { return 0; }
	if (reg_store_scalar(*cell, v)) { return words; }
	if (held == float_hdr && reg_detail::plain_int_word(v.header_word(), int_hdr, any_int_word_)) {
		v.unchecked_land_word(std::bit_cast<int64_t>(static_cast<script_float>(v.unchecked_int_payload())), float_hdr);
		cell->unchecked_set_payload_bits(v.unchecked_payload_bits());
		return words;
	}
	const type_info* const tag = cell->type_info_raw();
	if (!tag) { return 0; }
	if (tag->base_type == script_value_type::jai_shared_ptr_type && !tag->dynamic_pointee) {   // a handle to the class it names, or null
		if (vk == script_value::TYPEID_NULL) { v.set_type_info(cell->get_type_info()); }
		else if (!detail::shared_handle_binds_in_place(v, cell->get_type_info())) { return 0; }
	} else if (tag->base_type == script_value_type::jai_any_type && !tag->dynamic_slot) {   // a var that holds no object takes text or null
		if ((vk != script_value::TYPEID_STRING && vk != script_value::TYPEID_NULL) || detail::slot_value_assign_candidate(*cell)) { return 0; }
		detail::var_stamp(v, cell->get_type_info(), engine_);
	} else if (v.type_info_raw() != tag || detail::var_slot(tag) || (vk != script_value::TYPEID_STRING && !detail::math::is_kind(vk) && !(popped && detail::container_moves_in(v)))) {
		if (!popped || !detail::assign_object(*cell, v)) { return 0; }   // but text, a vector, or a container nothing else holds, of the variable's own type
		const script_value assigned = std::move(v);   // off the stack: its destructor may grow it
		return words;
	}
	script_value stored = popped ? std::move(v) : script_value(v);   // off the stack: the old value's destructor may grow it, or write this variable
	*cell = std::move(stored);
	return words;
}

// target op= right, a math value where it stands, with nothing the compound's general form would run or raise. takes: right's position is let go.
// false: nothing touched
JAI_NOINLINE bool vm_backend::compound_math_in_place(script_value& target, script_value& right, uint32_t kind, bool takes) const {
	const token_type op = compound_kind_token(kind);
	if (!detail::math::is_kind(target.raw_storage_index()) || kind > compound_slash || (operator_table_ && operator_table_->entry(detail::binary_op_slot(op)))) { return false; }
	const script_value* value = &right;
	if (right.raw_storage_index() == script_value::TYPEID_REFERENCE) {   // a local's; what a position's names may end with it
		value = takes ? nullptr : reg_detail::quiet_referent(right);
		if (!value) { return false; }
	}
	uint32_t words[detail::math::k_max_dims] = {0, 0, 0, 0};
	if (!detail::math::components(detail::math::bop_of(op), target, *value, words)) { return false; }
	if (takes) { right = make_null(); }   // ahead of the write: of p += p it held the target's own node
	target.unchecked_set_vec_words(words, engine_);
	return true;
}

// node[at] op= right, where the element is one
JAI_NOINLINE bool vm_backend::compound_math_element(script_array& node, size_t at, script_value& right, uint32_t kind, bool takes) const {
	if (at >= node.size()) { return false; }
	if (!node.is_typed()) { return compound_math_in_place(node.values()[at], right, kind, takes); }
	if (!script_array::is_vec_kind(node.kind())) { return false; }
	script_value element = node.get(at, engine_);
	if (!compound_math_in_place(element, right, kind, takes)) { return false; }
	node.set_vec_words(at, element.unchecked_vec_node().words);
	return true;
}

// target op= right, right at the position `at`: the words done, the statement's pop included; 0: nothing touched
JAI_NOINLINE int vm_backend::reg_math_compound(const reg_insn* pc, script_value& target, script_value& right, uint8_t at, uint32_t kind) const {
	const bool popped = pc[1].op() == reg_op::r_load_null && pc[1].a() == at;
	if (!compound_math_in_place(target, right, kind, true)) { return 0; }
	if (!popped) { right = target; }
	return popped ? 2 : 1;
}

// A word's operand on the stack for its source op: taken from its position (copied, where the op's other operand is the same one), or a slot's copy
JAI_NOINLINE void vm_backend::push_operand(const frame& f, uint8_t reg, bool copied) {
	script_value& held = stack_[f.window_base + reg];
	if (reg < f.reg->operand_base || copied) {
		stack_.push_back(held);
		return;
	}
	if (held.holds_place()) [[unlikely]] { held.mint_place(); }
	stack_.push_back(std::move(held));
}

JAI_NOINLINE op_status vm_backend::exec_reg_bin_vv_slow(frame& f, uint32_t source_ip, uint8_t dst, uint8_t lhs, uint8_t rhs, uint32_t) {
	f.ip = source_ip;
	const size_t saved = stack_.size();
	push_operand(f, lhs, lhs == rhs);
	push_operand(f, rhs, false);
	const op_status st = exec_binary(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	stack_[f.window_base + dst] = std::move(val);
	return {};
}

// VEC_VV: + - * / of math values and numbers read where they are, the result in the node of an operand that ends here, else in one of its own.
// false: nothing touched, BIN_VV's general form does it
JAI_NOINLINE bool vm_backend::reg_vector_binary(const reg_insn* pc, script_value* slots, uint32_t operand_base) const {
	namespace math = detail::math;
	const token_type op = static_cast<token_type>(pc[1].raw);
	if (operator_table_ && operator_table_->entry(detail::binary_op_slot(op))) { return false; }
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
	const auto operand = [&](uint8_t reg) -> const script_value* {   // what a position's reference names may end with it
		const script_value& held = slots[reg];
		return held.raw_storage_index() != script_value::TYPEID_REFERENCE ? &held : reg < operand_base ? reg_detail::quiet_referent(held) : nullptr;
	};
	const script_value* const l = operand(b);
	const script_value* const r = operand(c);
	if (!l || !r || !math::owns_arithmetic(l->raw_storage_index(), r->raw_storage_index())) { return false; }
	uint32_t words[math::k_max_dims] = {0, 0, 0, 0};
	const auto kind = math::components(math::bop_of(op), *l, *r, words);
	if (!kind) { return false; }
	const uint64_t stamped = ret_word_of_conv_[static_cast<size_t>(detail::math_return_conv(script_value::math_index_of(kind.value())))];
	const auto ends = [&](uint8_t reg) { return reg >= operand_base && b != c && slots[reg].header_word() == stamped && !slots[reg].unchecked_vec_node_shared(); };
	script_value result = make_null();
	if (ends(b) || ends(c)) {
		result = std::move(slots[ends(b) ? b : c]);
		result.unchecked_set_vec_words(words, engine_);
	} else {
		result = script_value::make_vec(kind.value(), words, engine_);
	}
	for (const uint8_t reg : {b, c}) {
		if (reg >= operand_base && !value_stack::dtor_elidable(slots[reg])) { slots[reg] = make_null(); }
	}
	slots[a] = std::move(result);
	return true;
}

// l + r where a side is a text and the other a text or a char: read where they are, joined in the storage of what goes away with it: an unshared left
// operand of its own position, else the text of the variable or field the words behind the join store it in, else a box of its own in R[dst]. The words
// done, that store's included; the right operand's position is the loop's to release. 0: nothing touched
JAI_NOINLINE int vm_backend::reg_join_texts(frame& f, const reg_insn* pc, uint8_t dst, uint8_t lhs, uint8_t rhs, uint32_t operand_base, uint32_t words) {
	if ((operator_table_ && operator_table_->any()) || limits_->memory_tripped()) { return 0; }
	script_value* const slots = stack_.data() + f.window_base;
	char chars[2];
	const auto text_of = [](const script_value& held, char& c, std::string_view& out) {
		if (held.raw_storage_index() == script_value::TYPEID_STRING) { out = held.unchecked_as_string(); return true; }
		if (held.raw_storage_index() != script_value::TYPEID_CHAR) { return false; }
		c = held.unchecked_as_char();
		out = {&c, 1};
		return true;
	};
	std::string_view l, r;
	if (!text_of(slots[lhs], chars[0], l) || !text_of(slots[rhs], chars[1], r)) { return 0; }

	const reg_insn* const next = pc + words;
	script_value* into = nullptr;
	if (next->op() == reg_op::r_decl_v) {
		if (next->a() == dst && f.reg->landings[next->c()].text) { into = &slots[next->b()]; }
	} else if ((next->op() == reg_op::r_store_v || next->op() == reg_op::r_this_set_v) && next[1].op() == reg_op::r_load_null && next[1].a() == dst) {   // a join may end the code: only a store surely has a word behind it
		if (next->op() == reg_op::r_store_v && next->b() == dst && !next->c()) { into = &slots[next->a()]; }
		else if (next->op() == reg_op::r_this_set_v && next->a() == dst) { into = frame_this_field(f, next->bx() + 1u); }
	}
	if (into && (parallel_worker_ || into->header_word() != word_of_kind_[script_value::TYPEID_STRING])) { into = nullptr; }
	const int done = static_cast<int>(words + (!into ? 0 : next->op() == reg_op::r_decl_v ? 1 : 2));

	script_value& left = slots[lhs];
	const bool own = lhs >= operand_base && lhs != rhs && left.raw_storage_index() == script_value::TYPEID_STRING && left.unchecked_string_handle().unique();
	if (into && !own && into->unchecked_string_handle().unique()) {
		script_string& out = *into->unchecked_get_string_storage();
		const auto within = [&out](std::string_view t) { return t.data() >= out.data() && t.data() <= out.data() + out.size(); };
		if (!within(r) && (!within(l) || into == &left)) {
			if (into != &left) { out.assign(l); }
			out.append(r);
			detail::memory_note_text(*limits_, *into);
			if (!value_stack::dtor_elidable(slots[dst])) { slots[dst] = make_null(); }
			return done;
		}
	}
	script_value joined = make_null();
	if (own) {
		joined = std::move(left);
		joined.unchecked_get_string_storage()->append(r);
		detail::memory_note_text(*limits_, joined);
		joined.set_type_info(type_info_ptr{ti_string_});
	} else {
		script_string out;
		out.reserve(l.size() + r.size());
		out.append(l).append(r);
		joined = script_value(std::move(out), engine_);
	}
	(into ? *into : slots[dst]) = std::move(joined);
	if (into && !value_stack::dtor_elidable(slots[dst])) { slots[dst] = make_null(); }
	return done;
}

// A generic compare off the loop's own row (two ints under one header): the kinds' own answers, then the source op over copies of the operands
JAI_NOINLINE op_status vm_backend::exec_reg_cmp_vv(frame& f, uint32_t source_ip, uint8_t lhs, uint8_t rhs, uint8_t cmp_op, bool& out_res) {
	const script_value& l = stack_[f.window_base + lhs];
	const script_value& r = stack_[f.window_base + rhs];
	if (reg_detail::try_fast_cmp(l, r, cmp_op, word_of_kind_[script_value::TYPEID_INT], any_int_word_, has_custom_binary_ops_, out_res)) { return {}; }
	if (l.raw_storage_index() == script_value::TYPEID_OBJECT && r.raw_storage_index() == script_value::TYPEID_OBJECT &&
	    (cmp_op == static_cast<uint8_t>(reg_cmp::eq) || cmp_op == static_cast<uint8_t>(reg_cmp::ne))) {   // two handles: one object, or two of classes with no comparison of their own
		const int verdict = fused_cmp_handles(l, r, cmp_op == static_cast<uint8_t>(reg_cmp::eq) ? token_type::equal_equal : token_type::bang_equal);
		if (verdict >= 0) {
			out_res = verdict == 3;
			return {};
		}
	}
	reg_clear_held(f);
	f.ip = source_ip;
	const vm_instruction& src_ins = f.code->code[source_ip];
	if (src_ins.op == opcode::op_case_eq) {
		auto eq = language_equal(l, r);
		if (!eq) { return raise_from(eq); }
		out_res = eq.value();
		return {};
	}
	const size_t saved = stack_.size();
	push_operand(f, lhs, lhs == rhs);
	push_operand(f, rhs, false);
	const op_status st = exec_binary(f, src_ins);
	if (st == op_status::failed || is_unwinding_) { return st; }
	out_res = stack_.back().raw_storage_index() == script_value::TYPEID_BOOL
	              ? stack_.back().unchecked_bool_payload()
	              : is_truthy(stack_.back());
	stack_.truncate(saved);
	return {};
}

// The class a field read's site compares for this receiver (the instance in hand or the one a reference names where it lives, an inline
// array's element), with nothing run, raised or materialized: null where the read's general form alone finds the receiver
JAI_NOINLINE const class_definition* vm_backend::reg_site_receiver_class(const script_value& obj) noexcept {
	if (obj.raw_storage_index() == script_value::TYPEID_OBJECT) {
		script_value::object_holder* const holder = obj.unchecked_object_handle().get();
		return holder && holder->is_instance() ? holder->unchecked_instance()->get_class_definition() : nullptr;
	}
	return obj.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::resolve_ref_receiver(obj).cd : nullptr;
}

// The C++ member a member site's row names (chunk::member_ic_entry::host), in the object in hand or the one a quiet reference names: its lane and its
// address. Null: the general read's or store's (no such row yet, another class or layout, a script's field, a class value no storage may hold)
JAI_FORCEINLINE const detail::host_member_lane* vm_backend::reg_host_member(const frame& f, uint32_t source_ip, const script_value& object, bool stores, void*& address) {
	const std::vector<chunk::member_ic_entry>* const rows = member_ic_rows(*f.code);
	if (!rows || source_ip >= rows->size()) { return nullptr; }
	const chunk::member_ic_entry& row = (*rows)[source_ip];
	const detail::host_member_lane* const lane = row.host.lane;
	if (!lane || !row.cd || row.slot != UINT32_MAX) { return nullptr; }
	const script_value* const named = object.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(object) : &object;
	if (!named || named->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
	script_value::object_holder* const holder = named->unchecked_object_handle().get();
	if (!holder || !holder->is_instance() || (stores && named == &object && holder->object_use_count() < 2)) { return nullptr; }   // as reg_member_store_cell
	const class_instance* const inst = holder->unchecked_instance();
	if (inst->get_class_definition() != row.cd || row.epoch != row.cd->method_epoch()) { return nullptr; }
	address = detail::host_member_hit_address(inst, row.host);
	return address ? lane : nullptr;
}
JAI_NOINLINE bool vm_backend::reg_host_member_read(const frame& f, uint32_t source_ip, const script_value& object, script_value& read) {
	void* address = nullptr;
	const detail::host_member_lane* const lane = reg_host_member(f, source_ip, object, false, address);
	if (!lane || !detail::host_member_serves(*lane, address)) { return false; }
	const vm_instruction& source = f.code->code[source_ip];
	if (source.op != opcode::op_get_member || static_cast<const member_expr*>(f.code->nodes[source.a].get())->place_read) { return false; }   // that read hands back the member's reference
	read = lane->read(address, engine_);
	return true;
}
JAI_NOINLINE bool vm_backend::reg_host_member_store(const frame& f, uint32_t source_ip, const script_value& object, const script_value& value) {
	void* address = nullptr;
	const detail::host_member_lane* const lane = parallel_worker_ ? nullptr : reg_host_member(f, source_ip, object, true, address);
	return lane && lane->write && lane->write(address, value);
}

JAI_NOINLINE op_status vm_backend::exec_reg_field_get_slow(frame& f, uint32_t source_ip, uint8_t dst, uint16_t ic_idx) {
	f.ip = source_ip;
	const reg_ic_site& site = f.reg->ic_sites[ic_idx];
	uint8_t obj_reg = site.obj_reg;
	if (!reference_mode_ && !debug_hook_) {
		script_value& object = stack_[f.window_base + obj_reg];
		const bool operand = obj_reg >= f.reg->operand_base;   // which goes with the read
		if (script_value read = make_null(); (!operand || (!object.holds_place() && object.unchecked_droppable())) && reg_host_member_read(f, source_ip, object, read)) {
			if (operand) { object.unchecked_drop_if_shared(); }
			if (site.expected_scalar_typeid) {
				reg_land_guarded(f, read, dst, site.expected_scalar_typeid);
			} else {
				if (stack_[f.window_base + dst].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[f.window_base + dst]); }
				stack_[f.window_base + dst] = std::move(read);
			}
			return {};
		}
	}
	const uint64_t classes_at = layout_serial();
	// the class the general read's row holds as this read starts: a row the read leaves on that class may be an earlier read's, so it
	// answers the site only for the class this read's own receiver has, which is asked for here where the site does not hold it already
	const bool fills = !reference_mode_;
	const class_definition* const row_class = fills && source_ip < f.code->member_ic.size() ? f.code->member_ic[source_ip].cd : nullptr;
	const class_definition* const receiver_class = row_class && row_class != site.cached_cd ? reg_site_receiver_class(stack_[f.window_base + obj_reg]) : nullptr;
	if (site.flags & k_ic_through) {   // the slot's LOAD into the read's own position, then the read of that
		if (reg_leaves_ahead(f, stack_[f.window_base + obj_reg])) { return {}; }
		const uint8_t at = site.expected_scalar_typeid ? reg_operand_position(f, dst) : dst;
		const op_status loaded = reg_deref_read(f, source_ip - 1, at, obj_reg);
		if (loaded == op_status::failed || is_unwinding_) { return loaded; }
		f.ip = source_ip;
		obj_reg = at;
	}
	const size_t saved = stack_.size();
	const uint32_t op_base = f.reg->operand_base;
	if (obj_reg >= op_base) {
		script_value& ov = stack_[f.window_base + obj_reg];
		if (ov.holds_place()) [[unlikely]] { ov.mint_place(); }
		stack_.push_back(std::move(ov));
	} else {
		const script_value& ov = stack_[f.window_base + obj_reg];
		if (script_value element = make_null(); element_through_place(ov, element)) { stack_.push_back(std::move(element)); } else { stack_.push_back(ov); }
	}
	const op_status st = exec_get_member_at_out_of_line(f, f.code->code[source_ip], source_ip);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	if (site.expected_scalar_typeid) { reg_land_guarded(f, val, dst, site.expected_scalar_typeid); }
	else {
		if (stack_[f.window_base + dst].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[f.window_base + dst]); }
		stack_[f.window_base + dst] = std::move(val);
	}
	// the row answers the site where this read made it (it names another class than it did) or met it (the receiver's class, as that
	// class stands), with no class changed while the read ran
	if (fills && f.reg && layout_serial() == classes_at && source_ip < f.code->member_ic.size()) {
		const chunk::member_ic_entry& entry = f.code->member_ic[source_ip];
		if (entry.cd && entry.slot != UINT32_MAX && (entry.cd != row_class || (entry.cd == receiver_class && entry.epoch == receiver_class->method_epoch()))) {
			reg_chunk& sites = warm_sites(f);
			reg_ic_site& mut = sites.ic_sites[ic_idx];
			reg_ic_runtime& rows = sites.ic_runtime[ic_idx];
			uint8_t row = rows.poly_count;
			for (uint8_t i = 0; i < rows.poly_count; ++i) {
				if (rows.poly[i].cd == entry.cd) { row = i; break; }
			}
			if (mut.cached_cd && mut.cached_cd != entry.cd && row < reg_ic_runtime::k_max_poly) {   // the site keeps the class it met first; this one takes a row
				rows.poly[row] = reg_field_pic_entry{entry.cd, entry.slot};
				if (row == rows.poly_count) { ++rows.poly_count; }
			} else {
				mut.cached_cd = entry.cd;
				mut.cached_epoch = entry.epoch;
				mut.cached_slot = entry.slot;
			}
		}
	}
	return {};
}

namespace reg_detail {
	// reg_path_walk's answers that are no value (never dereferenced): a row's own answer stands in the way of the walk; the path ends at a reg_path_place
	JAI_FORCEINLINE const script_value* path_stuck() noexcept { return reinterpret_cast<const script_value*>(uintptr_t{1}); }
	JAI_FORCEINLINE const script_value* path_placed() noexcept { return reinterpret_cast<const script_value*>(uintptr_t{2}); }
	// reg_path_end's, where its caller asks for elements: element `at` of the array `node` of a reg_path_place
	JAI_FORCEINLINE const script_value* path_element() noexcept { return reinterpret_cast<const script_value*>(uintptr_t{3}); }
	JAI_FORCEINLINE bool path_found_value(const script_value* end) noexcept { return reinterpret_cast<uintptr_t>(end) > 3; }
}

// The end of a path that is no value of its own: element `at` of an array (node, held by the value `held`), byte `at` of the text `held`, or the
// component of a vector, which is that element of a buffer or the value `held` is
struct vm_backend::reg_path_place {
	const script_array* node;   // the walk writes them where it ends at a place
	const script_value* held;
	size_t at;
	int component;
	bool entry = false;   // the walk's value is an entry of the map `held`

	void ends(const script_array* a_node, const script_value* a_held, size_t a_at) noexcept {
		node = a_node;
		held = a_held;
		at = a_at;
		component = -1;
	}

	// the component a member row names in a vector of the kind (r g b a are any vector's, a color's alone). false: none, or the path goes on
	JAI_FORCEINLINE bool find_component(script_array::kind_t kind, const reg_ic_site& link) noexcept {
		component = kind == script_array::kind_t::rgba ? static_cast<uint8_t>(link.component - k_color_component) : link.component & (k_color_component - 1);
		return !(link.flags & k_ic_more) && static_cast<size_t>(component) < script_array::vec_stride(kind);
	}
	JAI_FORCEINLINE bool find_component(const script_value& vector, const reg_ic_site& link) noexcept {
		node = nullptr;
		held = &vector;
		const size_t kind = vector.raw_storage_index();
		return detail::math::is_kind(kind) && find_component(static_cast<script_array::kind_t>(kind - script_array::vec_storage_index(script_array::kind_t::hetero)), link);
	}
	// the same in the vector a reference names where it lives. false: also a reference its dereference decides
	JAI_NOINLINE bool find_component_behind(const script_value& ref, const reg_ic_site& link) noexcept {
		if (const script_array* const array = ref.named_element(at); array && array->is_typed()) {
			node = array;
			return script_array::is_vec_kind(array->kind()) && at < array->size() && find_component(array->kind(), link);
		}
		const script_value* named = reg_detail::quiet_referent(ref);
		if (!named) { named = reg_detail::loaded_referent(ref); }
		return named && find_component(*named, link);
	}
	bool whole() const noexcept { return node ? script_array::vec_integral(node->kind()) : held->unchecked_vec_node().integral; }
	// the component's four bytes, in a vector no other value shares
	JAI_FORCEINLINE uint8_t* own_word() const {
		const size_t c = static_cast<size_t>(component);
		return node ? const_cast<script_array*>(node)->vec_word_at(at, c) : const_cast<script_value*>(held)->unchecked_own_vec_word(c);
	}
	// the number there as a value's two words, its header 0 where the element is none
	JAI_FORCEINLINE uint64_t number(const uint64_t* word_of_kind, int64_t& bits) const noexcept {
		if (component < 0) { return node ? reg_detail::array_word(*node, at, word_of_kind, bits) : reg_detail::element_word(*held, at, 0, false, word_of_kind, bits); }
		bits = detail::math::component_bits(node ? node->vec_word(at, static_cast<size_t>(component)) : held->unchecked_vec_node().words[component], whole());
		return word_of_kind[whole() ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT];
	}
	// a component's, or an int's or a float's over one of its kind in an array of them. false: nothing written
	JAI_FORCEINLINE bool put_number(size_t kind, int64_t bits) const noexcept {
		script_array* const array = const_cast<script_array*>(node);
		if (component >= 0) {
			uint32_t word = 0;
			if (!detail::math::component_word(whole(), kind, bits, word)) { return false; }
			std::memcpy(own_word(), &word, sizeof word);
			return true;
		}
		if (!array) { return false; }
		if (array->kind() == script_array::kind_t::i64 && kind == script_value::TYPEID_INT && at < array->ints().size()) { array->ints()[at] = bits; return true; }
		if (array->kind() == script_array::kind_t::f64 && kind == script_value::TYPEID_FLOAT && at < array->floats().size()) { array->floats()[at] = std::bit_cast<script_float>(bits); return true; }
		return false;
	}
};

// Where a path of fields, elements and map entries ends, each object of the class its row holds: the field, or (place) a vector's component, or, where the
// caller asks for elements, an array's element, its index not held to the array's size yet. It runs, raises,
// copies and counts nothing. Null: reg_path_walk, which knows every other link, decides
JAI_FORCEINLINE const script_value* vm_backend::reg_path_end(const script_value& root, const script_value* slots, const reg_ic_site* link, reg_path_place& place, bool elements) const noexcept {
	const script_value* from = &root;
	script_value::object_holder* holder = nullptr;
	if (root.raw_storage_index() == script_value::TYPEID_REFERENCE) {
		const auto* const element = (link->flags & k_ic_index) ? nullptr : reg_detail::placed_cells(root);
		if (element) {
			if (link->cached_cd != element->elem_cd || link->cached_slot >= element->elem_stride) { return nullptr; }
			from = element->elem_cells + link->cached_slot;
			if (!(link->flags & k_ic_more)) { return from; }
			++link;
		} else {
			from = reg_detail::quiet_referent(root);
			if (!from) {
				holder = (link->flags & k_ic_index) ? nullptr : reg_detail::named_object(root);
				if (!holder) { return nullptr; }
			}
		}
	}
	for (;; ++link, holder = nullptr) {
		if (holder) {   // the element a reference names, which its array keeps boxed
		} else if (link->flags & k_ic_index) {
			if (from->raw_storage_index() != script_value::TYPEID_ARRAY || has_custom_binary_ops_) {
				from = from->raw_storage_index() == script_value::TYPEID_MAP && (link->flags & k_ic_more) && !has_custom_binary_ops_ ? reg_path_entry(*from, slots, *link, nullptr) : nullptr;
				if (!from) { return nullptr; }
				continue;
			}
			const script_array* const node = from->unchecked_array_node();
			size_t at = static_cast<size_t>(link->member_id);
			if (!(link->flags & k_ic_index_const)) {
				const script_value& key = slots[link->member_id];
				if (key.raw_storage_index() != script_value::TYPEID_INT) { return nullptr; }
				at = static_cast<size_t>(key.unchecked_int_payload());
			}
			if (!node) { return nullptr; }
			if (!(link->flags & k_ic_more)) {
				if (!elements) { return nullptr; }
				place.node = node;
				place.at = at;
				return reg_detail::path_element();
			}
			if (node->kind() != script_array::kind_t::obj) {
				if (!node->is_typed()) {
					if (at >= node->values().size()) { return nullptr; }
					from = &node->values()[at];
					continue;
				}
				++link;
				if (!script_array::is_vec_kind(node->kind()) || !node->has_vec(at) || !place.find_component(node->kind(), *link)) { return nullptr; }
				place.node = node;
				place.at = at;
				return reg_detail::path_placed();
			}
			++link;
			if (at >= node->size_inline()) { return nullptr; }
			if (node->is_inline()) {
				if (!link->cached_cd || link->cached_cd != node->inline_class() || link->cached_slot >= node->inline_stride()) { return nullptr; }
				from = node->inline_element(at) + link->cached_slot;
				if (!(link->flags & k_ic_more)) { return from; }
				continue;
			}
			holder = node->boxed_objs()[at].handle.get();
		} else if (from->raw_storage_index() == script_value::TYPEID_OBJECT) {
			holder = from->unchecked_object_handle().get();
		} else {
			return place.find_component(*from, *link) ? reg_detail::path_placed() : nullptr;
		}
		if (!holder || !holder->is_instance()) { return nullptr; }
		class_instance* const inst = holder->unchecked_instance();
		const class_definition* const cd = inst->get_class_definition();
		if (!cd || link->cached_cd != cd) { return nullptr; }
		assert(link->cached_epoch == cd->method_epoch() && link->cached_slot != 0xFFFFFFFFu && "a class changed under a warm site");
		from = inst->field_slot_value(link->cached_slot);
		if (!from || !(link->flags & k_ic_more)) { return from; }
	}
}

// The key a path's first link found at a position is a number, or anything else that owns nothing: the word may leave it there
JAI_FORCEINLINE static bool path_key_stays(const script_value* slots, const reg_ic_site& first) noexcept {
	return !first.keyed() || slots[first.member_id].trivially_copies();
}

// A path's root stands in no position the word lets go of, or one that owns nothing
JAI_FORCEINLINE bool vm_backend::reg_path_root_stays(const frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& first) const noexcept {
	return (first.flags & k_ic_root_name) || first.obj_reg < f.operand_base || value_stack::dtor_elidable(slots[first.obj_reg]);
}

// A map's entry under a key whose lookup runs no script (map_lane_takes), nothing inserted. null: none, or a key the map's type may refuse
JAI_FORCEINLINE const script_map::value_type* vm_backend::reg_entry(const script_map& map, const script_value& key) const {
	const size_t kind = key.raw_storage_index();
	const script_map::value_type* const hit = kind == script_value::TYPEID_INT ? map.int_entry(key) : kind == script_value::TYPEID_STRING ? map.text_entry(key) : nullptr;
	return hit ? hit : reg_entry_any(map, key);
}
JAI_NOINLINE const script_map::value_type* vm_backend::reg_entry_any(const script_map& map, const script_value& key) const {
	if (!map_lane_takes(key)) { return nullptr; }
	const script_map::value_type* const hit = map.lookup(key);
	return hit && !detail::map_hit_asks_key(hit->first, key) ? hit : nullptr;
}

// The entry a path's subscript names in a map, or (placed) the byte the last one names in a text. Null: the source op's
JAI_NOINLINE const script_value* vm_backend::reg_path_entry(const script_value& container, const script_value* slots, const reg_ic_site& link, reg_path_place* place) const {
	const bool in_map = container.raw_storage_index() == script_value::TYPEID_MAP, last = !(link.flags & k_ic_more);
	const script_map::value_type* hit = nullptr;
	if (link.component == k_text_key) {
		if (in_map) { hit = container.unchecked_as_map().lookup(*reinterpret_cast<const script_map::spelled_key*>(static_cast<uintptr_t>(link.member_id))); }
	} else {
		const script_value literal = link.flags & k_ic_index_const ? script_value(static_cast<script_int>(link.member_id), engine_) : make_null();
		const script_value* const key = link.flags & k_ic_index_const ? &literal : reg_detail::loaded_slot(slots[link.member_id]);
		if (!key) { return nullptr; }
		if (in_map) {
			hit = reg_entry(container.unchecked_as_map(), *key);
		} else if (container.raw_storage_index() == script_value::TYPEID_STRING && last && place && key->raw_storage_index() == script_value::TYPEID_INT) {
			place->ends(nullptr, &container, static_cast<size_t>(key->unchecked_int_payload()));
			return reg_detail::path_placed();
		}
	}
	if (!hit) { return nullptr; }
	if (place && last) {
		place->entry = true;
		place->held = &container;
	}
	return &hit->second;
}

// A path's last value where it is kept. The root is what stands in hand or what a reference names where it lives (an inline array's element by its
// cells); a member row's object is the instance the row before it reached, of the class the row found a slot for, or a vector; a subscript row's
// container lends its element or entry, an array of class values the element's field, which the member row after it names. Nothing runs, raises or is
// counted, and nothing is copied but an element a worker's array has yet to fill (script_array::object_slot). reg_detail::path_placed(): the last link names no value of its own, and place says where it ends (an element's index is
// not held to its array's size yet). Null: the source op's (a link that names nothing, an end the caller gives no place for). reg_detail::path_stuck():
// a member row's object is of another class than the row holds (stuck, where it is given: that row, and the class), or a subscript row met an
// operator[] (stuck: that row, and no class)
JAI_FORCEINLINE const script_value* vm_backend::reg_path_walk(const script_value& root, const script_value* slots, const reg_ic_site* link, reg_path_place* place,
                                                              const reg_ic_site** stuck, const class_definition** stuck_class) const {
	const script_value* from = &root;        // what a row reads its container, its object or its vector from
	const script_value* field = nullptr;     // a member row's field, where a reference or an array of class values named it
	script_value::object_holder* holder = nullptr;   // or the object it is a field of
	if (root.raw_storage_index() == script_value::TYPEID_REFERENCE) {
		if (link->flags & k_ic_index) {
			from = reg_detail::loaded_slot(root);
			if (!from) { return nullptr; }
		} else {
			const reg_detail::ref_receiver of = reg_detail::resolve_ref_receiver(root);
			holder = of.holder;
			if (of.cells) {
				if (link->cached_cd != of.cd || link->cached_slot >= of.stride) {
					if (stuck) { *stuck = link; *stuck_class = of.cd; }
					return reg_detail::path_stuck();
				}
				assert(link->cached_epoch == of.cd->method_epoch() && "a class changed under a warm site");
				field = of.cells + link->cached_slot;
			} else if (!holder) {
				return place && link->component != k_no_component && place->find_component_behind(root, *link) ? reg_detail::path_placed() : nullptr;
			}
		}
	}
	for (;;) {
		if (link->flags & k_ic_index) {
			const size_t container = from->raw_storage_index();
			if (container != script_value::TYPEID_ARRAY || has_custom_binary_ops_) [[unlikely]] {
				if (container == script_value::TYPEID_OBJECT || has_custom_binary_ops_) {
					if (stuck) { *stuck = link; }
					return reg_detail::path_stuck();
				}
				from = reg_path_entry(*from, slots, *link, place);
				if (!from || !(link->flags & k_ic_more)) { return from; }
				++link;
				continue;
			}
			const script_array* const node = from->unchecked_array_node();
			script_int index = static_cast<script_int>(link->member_id);
			if (!(link->flags & k_ic_index_const)) {
				const script_value* const held = reg_detail::loaded_slot(slots[link->member_id]);
				if (!held || held->raw_storage_index() != script_value::TYPEID_INT) { return nullptr; }
				index = held->unchecked_int_payload();
			} else if (link->component == k_text_key) {
				return nullptr;
			}
			const size_t at = static_cast<size_t>(index);   // a negative one is past every array's end
			if (!node) { return nullptr; }
			if (!(link->flags & k_ic_more)) {
				if (!place) { return nullptr; }
				place->ends(node, from, at);
				return reg_detail::path_placed();
			}
			++link;
			if (!node->is_typed()) {
				if (at >= node->values().size()) { return nullptr; }
				from = &node->values()[at];
				continue;
			}
			if (node->kind() != script_array::kind_t::obj) {
				if (!place || !script_array::is_vec_kind(node->kind()) || at >= node->size() || !place->find_component(node->kind(), *link)) { return nullptr; }
				place->node = node;
				place->at = at;
				return reg_detail::path_placed();
			}
			if (at >= node->size_inline() || (link->flags & k_ic_index)) { return nullptr; }
			if (node->is_inline()) {
				const class_definition* const cd = node->inline_class();
				if (!cd || link->cached_cd != cd || link->cached_slot >= node->inline_stride()) {
					if (stuck) { *stuck = link; *stuck_class = cd; }
					return cd ? reg_detail::path_stuck() : nullptr;
				}
				field = node->inline_element(at) + link->cached_slot;
			} else {
				holder = node->object_slot(at).handle.get();
				if (!holder) { return nullptr; }
			}
		} else if (!field && !holder) {
			if (from->raw_storage_index() != script_value::TYPEID_OBJECT) { return place && place->find_component(*from, *link) ? reg_detail::path_placed() : nullptr; }
			holder = from->unchecked_object_handle().get();
			if (!holder) { return nullptr; }
		}
		if (!field) {
			if (!holder->is_instance()) { return nullptr; }
			class_instance* const inst = holder->unchecked_instance();
			const class_definition* const cd = inst->get_class_definition();
			if (!cd || link->cached_cd != cd) {
				if (stuck) { *stuck = link; *stuck_class = cd; }
				return cd ? reg_detail::path_stuck() : nullptr;
			}
			assert(link->cached_epoch == cd->method_epoch() && link->cached_slot != 0xFFFFFFFFu && "a class changed under a warm site");
			field = inst->field_slot_value(link->cached_slot);
			if (!field) { return nullptr; }
		}
		if ((link->flags & (k_ic_more | k_ic_cut)) != k_ic_more) { return field; }
		from = field;
		field = nullptr;
		holder = nullptr;
		++link;
	}
}

// FIELD_PATH's fast path whole, out of the loop: the walk, and the last field's value landed in the word's register as FIELD_GET_IC lands
// one (a typed row its own word alone, any other row a scalar's two words or a counted copy), the root let go where it stood at a position.
// 0: nothing touched, the source op's. 1: landed. 2: landed, and the root it let go may have run a destructor
JAI_NOINLINE int vm_backend::reg_field_path_any(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	if (site.flags & k_ic_general) [[unlikely]] { return 0; }
	const script_value* const root = reg_path_root(f, slots, site);
	if (!root) [[unlikely]] { return 0; }
	reg_path_place place;
	const script_value* field = reg_path_walk(*root, slots, &site, &place, nullptr, nullptr);
	if (field == reg_detail::path_stuck()) [[unlikely]] { field = reg_path_warmed(f, pc, *root, slots, place); }
	if (!field) [[unlikely]] { return 0; }
	return field == reg_detail::path_placed() ? reg_path_land_placed(f, pc, slots, site, place) : reg_path_land(f, pc, slots, site, field, field->unchecked_payload_bits(), field->header_word());
}

// The same where reg_path_end knows the path and a number or a bool stands there, apart from reg_field_path_any, whose registers it would save and restore
JAI_NOINLINE bool vm_backend::reg_field_path_lean(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	const script_value* const root = site.flags & k_ic_general ? nullptr : reg_path_root(f, slots, site);
	reg_path_place place;
	const script_value* const field = root ? reg_path_end(*root, slots, &site, place) : nullptr;
	if (field) [[likely]] {
		const bool component = field == reg_detail::path_placed();
		int64_t bits = component ? 0 : field->unchecked_payload_bits();
		const uint64_t hdr = component ? place.number(word_of_kind_, bits) : field->header_word();
		if (hdr == word_of_kind_[site.expected_scalar_typeid] || ((site.scalar_kinds >> script_value::header_kind(hdr)) & 1u)) [[likely]] {
			if (path_key_stays(slots, site) && (reg_path_root_stays(f, pc, slots, site) || slots[site.obj_reg].unchecked_drop_if_shared())) [[likely]] {
				assert(value_stack::dtor_elidable(slots[pc->a()]));
				slots[pc->a()].unchecked_land_word(bits, hdr);
				return true;
			}
		}
	}
	return false;
}
JAI_NOINLINE int vm_backend::reg_field_path(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	return reg_field_path_lean(f, pc, slots, site) ? 1 : reg_field_path_any(f, pc, slots, site);
}

// FIELD_GET_IC's object is a vector, or the one a reference names: its component, as reg_field_path_any lands it
JAI_NOINLINE int vm_backend::reg_component_read(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	const script_value& object = slots[site.obj_reg];
	reg_path_place place;
	const bool found = object.raw_storage_index() == script_value::TYPEID_REFERENCE ? place.find_component_behind(object, site) : place.find_component(object, site);
	return found ? reg_path_land_placed(f, pc, slots, site, place) : 0;
}

// A path's end that is a place of its own: a number there as its two words, any other element as a value
JAI_FORCEINLINE int vm_backend::reg_path_land_placed(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const reg_path_place& place) {
	int64_t bits = 0;
	if (const uint64_t hdr = place.number(word_of_kind_, bits)) [[likely]] { return reg_path_land(f, pc, slots, site, nullptr, bits, hdr); }
	return place.component < 0 && place.node && place.at < place.node->size() ? reg_path_land_element(f, pc, slots, site, *place.node, place.at) : 0;
}
JAI_NOINLINE int vm_backend::reg_path_land_element(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_array& node, size_t at) {
	if (!node.is_typed()) { return reg_path_land(f, pc, slots, site, &node.values()[at], node.values()[at].unchecked_payload_bits(), node.values()[at].header_word()); }
	const script_value made = node.get(at, engine_);
	return reg_path_land(f, pc, slots, site, &made, made.unchecked_payload_bits(), made.header_word());
}

namespace reg_detail {
	// VEC_WORDS' components, out of a vector's words into slots that own nothing
	JAI_FORCEINLINE void land_components(script_value* slots, uint32_t land, const uint8_t* words, const uint64_t* word_of_kind) noexcept {
		const bool whole = (land & k_words_integral) != 0;
		const uint64_t hdr = word_of_kind[whole ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT];
		script_value* to = slots + (land & 0xFF);
		words += ((land >> k_words_first_shift) & 3) * 4;
		for (uint32_t left = (land >> k_words_count_shift) & 7; left != 0; --left, ++to, words += 4) {
			uint32_t word;
			std::memcpy(&word, words, 4);
			to->unchecked_land_word(detail::math::component_bits(word, whole), hdr);
		}
	}
	// The words of element `at` of an array of vectors under that storage index. null: another array, or no such element
	JAI_FORCEINLINE const uint8_t* element_words(const script_array* node, size_t at, size_t kind) noexcept {
		if (!node || script_array::vec_storage_index(node->kind()) != kind) { return nullptr; }
		const size_t width = script_array::vec_stride(node->kind()) * 4;
		return at < UINT32_MAX && (at + 1) * width <= node->bytes().size() ? node->bytes().data() + at * width : nullptr;
	}
	JAI_FORCEINLINE const uint8_t* words_of(const script_value& vector) noexcept { return reinterpret_cast<const uint8_t*>(vector.unchecked_vec_node().words); }
	// A site's root, or the field its first link names, where that is a vector of that storage kind
	JAI_FORCEINLINE const script_value* linked_vector(const script_value* at, const reg_ic_site& site, size_t kind) noexcept {
		if (at && site.node_index != k_invalid_u32) {
			const script_value::object_holder* const holder = at->raw_storage_index() == script_value::TYPEID_OBJECT ? at->unchecked_object_handle().get() : nullptr;
			class_instance* const inst = holder && holder->is_instance() ? holder->unchecked_instance() : nullptr;
			at = inst && site.cached_cd && inst->get_class_definition() == site.cached_cd ? inst->field_slot_value(site.cached_slot) : nullptr;
		}
		return at && at->raw_storage_index() == kind ? at : nullptr;
	}
	// A reference to a map's entry
	JAI_FORCEINLINE bool names_entry(const script_value& ref) noexcept {
		if (ref.raw_storage_index() != script_value::TYPEID_REFERENCE) { return false; }
		if (ref.holds_place()) { return ref.place_record()->entry != nullptr; }
		const auto* const holder = ref.get_reference_holder();
		return holder && holder->has_map_key;
	}
}

// VEC_WORDS where the vector lives, as FIELD_PATH answers. What most reads name comes first, in a function that calls nothing
JAI_NOINLINE int vm_backend::reg_vec_words(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	const uint32_t land = site.scalar_kinds;
	const script_value* const plain = land & (k_words_managed | k_words_walked | k_words_integral) ? nullptr : reg_vec_near<false>(f, slots, site, (land >> k_words_kind_shift) & 0xFF);
	if (!plain) [[unlikely]] { return reg_vec_words_walked(f, pc, slots, site); }
	reg_detail::land_components(slots, land & ~k_words_integral, reg_detail::words_of(*plain), word_of_kind_);
	return 1;
}

// The same where a site's root is a register or a field of `this`; a worker's store leaves a reference to reg_vec_put_walked. null: reg_vec_found
template <bool Stores>
JAI_FORCEINLINE const script_value* vm_backend::reg_vec_near(const frame& f, const script_value* slots, const reg_ic_site& site, size_t kind) const noexcept {
	const uint16_t root = site.flags & k_ic_root_name;
	if ((site.flags & k_ic_index) || (root && root != k_ic_root_field)) { return nullptr; }
	const script_value* at = root ? frame_this_field(f, site.root + 1u) : &slots[site.obj_reg];
	if (at && at->raw_storage_index() == script_value::TYPEID_REFERENCE) { at = Stores && parallel_worker_ ? nullptr : reg_detail::quiet_referent(*at); }
	return reg_detail::linked_vector(at, site, kind);
}

// The words of the vector of that storage kind a site's root is or its first link leads to; `at` is its value, null where an array keeps it. null: another, or
// a store into the shared array a worker's borrow views
template <bool Stores>
JAI_FORCEINLINE const uint8_t* vm_backend::reg_vec_found(const frame& f, const script_value* slots, const reg_ic_site& site, size_t kind, const script_value*& at) const noexcept {
	at = reg_path_root(f, slots, site);
	if (at && at->raw_storage_index() == script_value::TYPEID_REFERENCE) { at = reg_detail::quiet_referent(*at); }
	if (at && (site.flags & k_ic_index)) {
		const script_value* const key = site.flags & k_ic_index_const ? nullptr : &slots[site.member_id];
		const bool indexes = !has_custom_binary_ops_ && (!key || key->raw_storage_index() == script_value::TYPEID_INT) && site.component != k_text_key;
		const script_array* const node = indexes && (!Stores || at->raw_storage_index() == script_value::TYPEID_ARRAY) ? reg_detail::read_array(at) : nullptr;
		at = nullptr;
		return node ? reg_detail::element_words(node, static_cast<size_t>(key ? key->unchecked_int_payload() : static_cast<script_int>(site.member_id)), kind) : nullptr;
	}
	at = reg_detail::linked_vector(at, site, kind);
	return at ? reg_detail::words_of(*at) : nullptr;
}

// The same at the end of any path
const uint8_t* vm_backend::reg_vec_walked(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site, size_t kind, const script_value*& at) {
	if (site.flags & k_ic_general) [[unlikely]] { return nullptr; }
	at = reg_path_root(f, slots, site);
	if (!at) [[unlikely]] { return nullptr; }
	reg_path_place place;
	place.node = nullptr;
	if (site.node_index != k_invalid_u32) {
		const script_value& root = *at;
		at = reg_path_walk(root, slots, &site, &place, nullptr, nullptr);
		if (at == reg_detail::path_stuck()) [[unlikely]] { at = reg_path_warmed(f, pc, root, slots, place); }
		if (!at) [[unlikely]] { return nullptr; }
		if (at == reg_detail::path_placed()) {
			if (place.component >= 0 || !place.node) [[unlikely]] { return nullptr; }
			at = place.node->is_typed() || place.at >= place.node->size() ? nullptr : &place.node->values()[place.at];
		} else if (place.entry && parallel_worker_ && pc->op() == reg_op::r_vec_put) [[unlikely]] {
			return nullptr;
		}
	}
	if (at && at->raw_storage_index() == script_value::TYPEID_REFERENCE) {
		place.node = at->named_element(place.at);
		at = place.node && place.node->is_typed() ? nullptr : reg_detail::loaded_slot(*at);
	}
	return !at ? reg_detail::element_words(place.node, place.at, kind) : at->raw_storage_index() == kind ? reg_detail::words_of(*at) : nullptr;
}

// VEC_PUT. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_vec_put(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site) {
	const uint8_t kind = site.expected_scalar_typeid & k_put_kind;
	const script_value* const plain = site.expected_scalar_typeid & k_put_floats ? reg_vec_near<true>(f, slots, site, kind) : nullptr;
	if (!plain || plain->unchecked_vec_node_shared()) [[unlikely]] { return reg_vec_put_walked(f, pc, slots, site); }
	reg_detail::write_components(slots, site.scalar_kinds, kind, reg_detail::put_count(site), const_cast<uint8_t*>(reg_detail::words_of(*plain)), true);
	return true;
}
JAI_NOINLINE bool vm_backend::reg_vec_put_walked(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site) {
	if (parallel_worker_ && ((site.flags & k_ic_root_name) == k_ic_root_name || (!(site.flags & k_ic_root_name) && reg_detail::names_entry(slots[site.obj_reg])))) [[unlikely]] { return false; }
	const uint8_t kind = site.expected_scalar_typeid & k_put_kind;
	const uint32_t count = reg_detail::put_count(site);
	if (!reg_detail::make_components(slots, site.scalar_kinds, reg_detail::whole_components(kind), count)) [[unlikely]] { return false; }
	const script_value* at = nullptr;
	const uint8_t* words = reg_vec_found<true>(f, slots, site, kind, at);
	if (!words) [[unlikely]] { words = reg_vec_walked(f, pc, slots, site, kind, at); }
	if (!words) [[unlikely]] { return false; }
	if (at && at->unchecked_vec_node_shared()) [[unlikely]] {
		const_cast<script_value*>(at)->unshare_vec_node(engine_);
		words = reg_detail::words_of(*at);
	}
	reg_detail::write_components(slots, site.scalar_kinds, kind, count, const_cast<uint8_t*>(words));   // no buffer between: it would be read back wider than it was written
	return true;
}

JAI_NOINLINE int vm_backend::reg_vec_words_walked(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site) {
	const uint32_t land = site.scalar_kinds;
	const size_t kind = (land >> k_words_kind_shift) & 0xFF;
	const script_value* at = nullptr;
	if (!(land & (k_words_managed | k_words_walked))) {
		if (const uint8_t* const found = reg_vec_found<false>(f, slots, site, kind, at)) {
			reg_detail::land_components(slots, land, found, word_of_kind_);
			return 1;
		}
	}
	at = site.flags & k_ic_more ? reg_path_root(f, slots, site) : nullptr;
	reg_path_place place;
	if (at) { at = reg_path_end(*at, slots, &site, place, true); }
	const uint8_t* words = !at || at == reg_detail::path_placed() ? nullptr : at == reg_detail::path_element() ? reg_detail::element_words(place.node, place.at, kind) :
	                       at->raw_storage_index() == kind ? reg_detail::words_of(*at) : nullptr;
	if (!words) { words = reg_vec_walked(f, pc, slots, site, kind, at); }
	if (!words) [[unlikely]] { return 0; }
	uint8_t held[16];
	if (land & k_words_managed) [[unlikely]] {   // what a slot lets go may run a destructor
		std::memcpy(held, words, script_array::vec_stride(static_cast<script_array::kind_t>(kind - script_array::vec_storage_index(script_array::kind_t::hetero))) * 4);
		for (uint32_t k = 0; k < ((land >> k_words_count_shift) & 7); ++k) { reg_clear_slot(slots[(land & 0xFF) + k], f, pc); }
	}
	reg_detail::land_components(slots, land, land & k_words_managed ? held : words, word_of_kind_);
	return ((site.flags & k_ic_root_name) || site.obj_reg < f.operand_base) && !site.keyed() ? 1 : reg_path_lets_go(f, pc, site);
}

// script_value::unchecked_drop_if_shared over a map's handle, which its callers in the loop leave to the release out of line
static bool drop_map_if_shared(script_value& held) noexcept {
	if (held.raw_storage_index() != script_value::TYPEID_MAP) { return false; }
	strong_ptr<script_map>& map = held.unchecked_get_map_storage();
	if (!detail::another_owner_keeps(map)) { return false; }
	map.drop_shared();
	held.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	return true;
}

// The positions a path's operands stand at, given up: a computed key, then its root. 1; 2 where that may have run a destructor
JAI_FORCEINLINE int vm_backend::reg_path_lets_go(frame& f, const reg_insn* pc, const reg_ic_site& first) {
	int let_go = 1;
	const auto end = [&](size_t r) {
		script_value& held = stack_[f.window_base + r];
		if (value_stack::dtor_elidable(held) || held.unchecked_drop_if_shared() || drop_map_if_shared(held)) { return; }
		if (held.holds_place()) {
			auto* const rec = held.place_record();
			if (rec->counts() && rec->elem_pos == f.window_base + r) { value_stack::retire_elem_place_fast(*rec); }
			held.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			return;
		}
		if (held.raw_storage_index() != script_value::TYPEID_STRING) { let_go = 2; }
		reg_clear_slot(held, f, pc);
	};
	if (first.keyed()) { end(static_cast<size_t>(first.member_id)); }
	if (!is_unwinding_ && !(first.flags & k_ic_root_name) && first.obj_reg >= f.operand_base) { end(first.obj_reg); }
	return let_go;
}

// What the walk found (a number's words alone have no `field`) into the word's register, and the root's position let go. 1; 2 where that ran a destructor;
// 0: nothing touched, the source op's
JAI_FORCEINLINE int vm_backend::reg_path_land(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_value* field, int64_t bits, uint64_t hdr) {
	const size_t kind = script_value::header_kind(hdr);
	const bool words = hdr == word_of_kind_[site.expected_scalar_typeid] || ((site.scalar_kinds >> kind) & 1u);
	if (!words && (kind == script_value::TYPEID_REFERENCE || kind == script_value::TYPEID_INVALID || !field ||
	               (site.expected_scalar_typeid && (site.expected_scalar_typeid != k_path_container || (kind != script_value::TYPEID_ARRAY && kind != script_value::TYPEID_MAP))))) { return 0; }
	const uint8_t a = pc->a(), obj_r = site.obj_reg;
	if (((site.flags & k_ic_root_name) || obj_r < f.operand_base) && !site.keyed()) {   // a local's slot, or no register's: nothing to let go, and the register is empty or a raw local
		assert(value_stack::dtor_elidable(slots[a]));
		if (words) { slots[a].unchecked_land_word(bits, hdr); }
		else { script_value::unchecked_copy_over_trivial(&slots[a], *field); }
		return 1;
	}
	return reg_path_land_over_root(f, pc, slots, site, words ? nullptr : field, bits, hdr);
}

// The same where the root or the first link's key stands at a position, which the value's own register may be: the value is taken first, they are let go under it.
// A container on its way to a store or a subscript leaves a root nothing else holds to the source op, whose reference keeps it until that is done
JAI_NOINLINE int vm_backend::reg_path_land_over_root(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_value* field, int64_t bits, uint64_t hdr) {
	const uint8_t a = pc->a();
	if (site.expected_scalar_typeid == k_path_container && !(site.flags & k_ic_root_name) && site.obj_reg >= f.operand_base) {
		script_value& root = slots[site.obj_reg];
		if (!value_stack::dtor_elidable(root) && !root.holds_place() && !root.unchecked_drop_if_shared() && !drop_map_if_shared(root)) { return 0; }
	}
	script_value taken = make_null();
	if (!field) { taken.unchecked_land_word(bits, hdr); }
	else { script_value::unchecked_copy_over_trivial(&taken, *field); }
	const int landed = reg_path_lets_go(f, pc, site);
	if (is_unwinding_) [[unlikely]] { return landed; }
	slots = stack_.data() + f.window_base;
	assert(value_stack::dtor_elidable(slots[a]));
	script_value::unchecked_relocate(&slots[a], &taken);
	taken.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	return landed;
}

// The chunk the word at pc is a word of: a copied leaf's, its callee's
const chunk& vm_backend::reg_source_of(const frame& f, const reg_insn* pc) noexcept {
	const reg_chunk* rc = f.reg;
	for (size_t at = static_cast<size_t>(pc - rc->code.data()); rc->word_notes[at] & k_note_copied;) {
		const reg_copied_word& copy = rc->copied_words[at];
		rc = rc->inline_sites[copy.site].callee_reg.get();
		at = copy.pc;
	}
	return *rc->source;
}

// A path whose walk stopped at a member row its object's class does not match: that row takes the class's slot when the general read's own
// row for the link is that class's as the class stands (the source op filled it at an earlier miss), and the walk starts over: the field,
// once every row answers. Where the general read's row says it answers that class by its ladder every time (an accessor, a member that is
// not public, a host member, no field), or the walk stopped at a subscript row over a container the row never reads, the path is the source's
// instructions' from there on (k_ic_general, k_ic_cut). Null: the source op's, this time
JAI_NOINLINE const script_value* vm_backend::reg_path_warmed(frame& f, const reg_insn* pc, const script_value& root, const script_value* slots, reg_path_place& place) {
	if (reference_mode_) { return nullptr; }
	const reg_ic_site& first = f.reg->ic_sites[pc->bx()];
	const chunk& source = reg_source_of(f, pc);
	const std::vector<chunk::member_ic_entry>& rows = source.member_ic;
	size_t links = 1;
	while ((&first)[links - 1].flags & k_ic_more) { ++links; }
	reg_ic_site* const mine = &warm_sites(f).ic_sites[static_cast<size_t>(&first - f.reg->ic_sites.data())];
	const size_t instructions = source.code.size();
	const auto leave = [mine, instructions](size_t link) -> const script_value* {
		mine->flags |= k_ic_general;
		while (link && ((mine[link - 1].flags & k_ic_index) || mine[link - 1].node_index >= instructions)) { --link; }   // the walk ends at a member alone, and one instruction may read several links
		if (link) { mine[link - 1].flags |= k_ic_cut; }
		return nullptr;
	};
	for (size_t tries = 0; tries < links; ++tries) {
		const reg_ic_site* stuck = nullptr;
		const class_definition* cd = nullptr;
		const script_value* const field = reg_path_walk(root, slots, &first, &place, &stuck, &cd);
		if (field != reg_detail::path_stuck()) { return field; }
		const size_t at = static_cast<size_t>(stuck - &first);
		if (!cd) { return leave(at); }
		if (stuck->node_index >= rows.size()) { return nullptr; }
		uint32_t slot = UINT32_MAX;
		const vm_instruction& read = source.code[stuck->node_index % instructions];
		auto* const member = read.op == opcode::op_get_member ? static_cast<member_expr*>(source.nodes[read.a].get()) : nullptr;
		if (member && member->place_read && !stuck->place) {   // a store's: the source op makes a reference and fills no row
			slot = member_read_slot_probe(source, const_cast<class_definition*>(cd), member);
		} else {
			const chunk::member_ic_entry& row = rows[stuck->node_index];
			if (row.cd != cd || row.epoch != cd->method_epoch()) { return nullptr; }
			slot = row.slot;
		}
		if (slot == UINT32_MAX) { return leave(at); }
		mine[at].cached_cd = cd;
		mine[at].cached_epoch = cd->method_epoch();
		mine[at].cached_slot = slot;
	}
	return nullptr;
}

// Where a store path's root lives: its frame slot, the receiver, the receiver's field or the cell its name was found at. Null: none is known
JAI_FORCEINLINE const script_value* vm_backend::reg_path_root(const frame& f, const script_value* slots, const reg_ic_site& first) const noexcept {
	const uint16_t kind = first.flags & k_ic_root_name;
	if (!kind) { return &slots[first.obj_reg]; }
	if (kind == k_ic_root_field) { return frame_this_field(f, first.root + 1u); }
	if (kind == k_ic_root_this) { return f.locals && f.locals->is_method && f.locals->this_object_ptr ? &f.locals->get_this() : nullptr; }
	const reg_name_row& row = f.reg->name_rows[first.root];   // GET_NAME's rows
	return row.flags == k_name_field ? frame_this_field(f, row.type_index + 1u) : reg_row_cell(f, row);
}

// node[at] = value, an array that keeps its elements in storage of its own: a value of that kind, an int into a float array, an object of exactly the
// class whose fields it keeps inline. false: nothing touched
static bool put_own_kind(script_array& node, uint64_t at, const script_value& value);

// entry op= right, a map's entry and a right side of the engine's own int or float stamp: what the source op's store leaves. false: nothing touched
bool vm_backend::reg_entry_compound(script_value& entry, const script_value& right, uint8_t kind) {
	const uint64_t int_hdr = word_of_kind_[script_value::TYPEID_INT], hdr = entry.header_word();
	return (right.raw_storage_index() == script_value::TYPEID_FLOAT || reg_detail::plain_int_word(right.header_word(), int_hdr, any_int_word_)) &&
	       (hdr == int_hdr || hdr == word_of_kind_[script_value::TYPEID_FLOAT]) && compound_scalar_in_place_out_of_line(entry, right, kind);
}

// A path's store or compound where its end is no field: a number computed there, or a value the array keeps in a form of its own or one that ends no
// object. The rest is the statement's own words'
JAI_FORCEINLINE bool vm_backend::reg_path_place_store(const reg_path_place& place, script_value& v, uint8_t how, bool popped) {
	if (how != k_path_store) {
		int64_t bits = 0;
		const uint64_t held = place.number(word_of_kind_, bits);
		if (held != word_of_kind_[script_value::TYPEID_INT] && held != word_of_kind_[script_value::TYPEID_FLOAT]) {
			return place.component < 0 && place.node && compound_math_element(const_cast<script_array&>(*place.node), place.at, v, how, popped);
		}
		if (place.component < 0 && !place.node->is_typed()) { return compound_scalar_in_place_out_of_line(const_cast<script_value&>(place.node->values()[place.at]), v, how); }
		script_value number = make_null();
		number.unchecked_land_word(bits, held);
		return compound_scalar_in_place_out_of_line(number, v, how) && place.put_number(number.raw_storage_index(), number.unchecked_payload_bits());
	}
	if (place.put_number(v.raw_storage_index(), v.unchecked_payload_bits())) [[likely]] { return true; }
	if (place.component >= 0 || !place.node || place.at >= place.node->size()) { return false; }
	script_array& node = const_cast<script_array&>(*place.node);
	if (node.is_typed() ? !put_own_kind(node, place.at, v)
	                    : node.values()[place.at].raw_storage_index() == script_value::TYPEID_OBJECT || !reg_store_kept_element(*place.held, node, place.at, v)) { return false; }
	if (popped && !value_stack::dtor_elidable(v) && !v.unchecked_drop_if_shared()) { v = make_null(); }
	return true;
}

// The walk to the last link's field, element or component, and the store there where it runs nothing and raises nothing. 2: stored, and the value's
// position holds the last of an object
JAI_FORCEINLINE int vm_backend::reg_field_path_store(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& first) {
	const script_value* const root = reg_path_root(f, slots, first);
	if (!root) [[unlikely]] { return false; }
	reg_path_place place;
	const script_value* found = reg_path_walk(*root, slots, &first, &place, nullptr, nullptr);
	if (found == reg_detail::path_stuck()) [[unlikely]] { found = reg_path_warmed(f, pc, *root, slots, place); }
	if (!found) [[unlikely]] { return false; }
	script_value& v = slots[pc->a()];
	const bool popped = pc->a() >= f.operand_base;
	if (found == reg_detail::path_placed()) { return reg_path_place_store(place, v, first.expected_scalar_typeid, popped); }
	script_value& cell = const_cast<script_value&>(*found);
	if (place.entry && parallel_worker_) [[unlikely]] { return false; }
	if (first.expected_scalar_typeid != k_path_store) {
		return place.entry ? reg_entry_compound(cell, v, first.expected_scalar_typeid)
		                   : compound_scalar_in_place_out_of_line(cell, v, first.expected_scalar_typeid) || compound_math_in_place(cell, v, first.expected_scalar_typeid, popped);
	}
	if (const uint64_t hdr = v.header_word(); hdr == cell.header_word()) [[likely]] {   // what the field holds already names the value's kind and stamp
		constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		if ((k_scalars >> script_value::header_kind(hdr)) & 1u) [[likely]] {
			cell.unchecked_set_payload_bits(v.unchecked_payload_bits());
			return true;
		}
		if (script_value::header_kind(hdr) == script_value::TYPEID_STRING) {
			if (popped) { cell = std::move(v); } else { cell = v; }
			return true;
		}
	}
	if (place.entry) {
		if (!entry_takes_as_is(*place.held, cell, v)) { return false; }
		if (popped) { cell = std::move(v); } else { cell = v; }
		return true;
	}
	if (!reg_field_path_convert(f, pc, cell, v, first)) { return false; }
	return popped && v.raw_storage_index() == script_value::TYPEID_OBJECT && !v.unchecked_drop_if_shared() ? 2 : 1;
}

// FIELD_PATH_SET whole, out of the loop: the store runs nothing, and then the positions its path stood at are let go. 1; 2 where that ran a destructor;
// 0: nothing touched, the statement's own words do it
JAI_NOINLINE int vm_backend::reg_field_path_set_any(frame& f, const reg_insn* pc, script_value* slots) {
	const reg_ic_site& first = f.reg->ic_sites[pc->bx()];
	if ((first.flags & k_ic_general) || reference_mode_) [[unlikely]] { return 0; }
	const int stored = reg_field_path_store(f, pc, slots, first);
	if (!stored || first.flags >= k_ic_left) [[unlikely]] {
		uint16_t& flags = warm_sites(f).ic_sites[static_cast<size_t>(&first - f.reg->ic_sites.data())].flags;
		if (stored) { flags -= k_ic_left; }
		else if (flags >= k_ic_left_most) { flags |= k_ic_general; }
		else { flags += k_ic_left_step; }
	}
	if (stored == 2) {
		reg_clear_slot(slots[pc->a()], f, pc);
		if (first.keyed() && !is_unwinding_) { (void)reg_path_lets_go(f, pc, first); }
		return 2;
	}
	return !stored ? 0 : first.keyed() ? reg_path_lets_go(f, pc, first) : 1;
}

// Whether a store path's last field is declared a float, by the store row of its link: a var's field may hold a float's word too
JAI_FORCEINLINE bool vm_backend::reg_path_declares_float(const frame& f, const reg_insn* pc, const reg_ic_site& first) const noexcept {
	const reg_ic_site* last = &first;
	while (last->flags & k_ic_more) { ++last; }
	const std::vector<chunk::member_ic_entry>& rows = reg_source_of(f, pc).member_ic;
	if (last->node_index >= rows.size()) { return false; }
	const chunk::member_ic_entry& row = rows[last->node_index];
	return row.cd == last->cached_cd && row.epoch == last->cached_epoch && row.scalar_kind == script_value::TYPEID_FLOAT;
}

// A vector's component = v, or += -= *= v. false: nothing written
JAI_FORCEINLINE bool vm_backend::reg_component_store(const reg_path_place& place, const script_value& v, uint8_t how) const noexcept {
	if (how != k_path_store && how > compound_star) { return false; }
	const bool whole = place.whole();
	size_t kind = v.raw_storage_index();
	int64_t bits = v.unchecked_payload_bits();
	uint8_t* const own = place.own_word();
	uint32_t word = 0;
	if (how != k_path_store) {
		std::memcpy(&word, own, sizeof word);
		const int64_t held = detail::math::component_bits(word, whole);
		if (kind == script_value::TYPEID_FLOAT && !whole) [[likely]] {
			const script_float l = std::bit_cast<script_float>(held), r = v.unchecked_float_payload();
			bits = std::bit_cast<int64_t>(how == compound_plus ? l + r : how == compound_minus ? l - r : l * r);
		} else {
			script_value number = make_null();
			number.unchecked_land_word(held, word_of_kind_[whole ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT]);
			if (!reg_detail::compound_number(number, v, how, word_of_kind_[script_value::TYPEID_INT], any_int_word_)) { return false; }
			kind = number.raw_storage_index();
			bits = number.unchecked_payload_bits();
		}
	}
	if (!detail::math::component_word(whole, kind, bits, word)) { return false; }
	std::memcpy(own, &word, sizeof word);
	return true;
}

// The element of an array of ints or of floats = v of that kind, or += -= *= v. false: nothing written. Apart from reg_field_path_set, whose registers it would take
JAI_NOINLINE bool vm_backend::reg_element_store(const script_array* node, size_t at, const script_value& v, uint8_t how) const noexcept {
	reg_path_place place;
	place.ends(node, nullptr, at);
	if (how == k_path_store) { return place.put_number(v.raw_storage_index(), v.unchecked_payload_bits()); }
	int64_t bits = 0;
	const uint64_t held = place.number(word_of_kind_, bits);
	if (!held || how > compound_star) { return false; }
	script_value number = make_null();
	number.unchecked_land_word(bits, held);
	return reg_detail::compound_number(number, v, how, word_of_kind_[script_value::TYPEID_INT], any_int_word_) && place.put_number(number.raw_storage_index(), number.unchecked_payload_bits());
}

// The same where reg_path_end knows the path and a number or a bool goes into a field of its kind, or an int into a float: apart from
// reg_field_path_set_any, whose registers it would save and restore
JAI_NOINLINE bool vm_backend::reg_field_path_set_lean(frame& f, const reg_insn* pc, script_value* slots) {
	const reg_ic_site& first = f.reg->ic_sites[pc->bx()];
	const bool counts = (first.flags & k_ic_general) || first.flags >= k_ic_left;   // reg_field_path_set_any's, which counts what it leaves and what it makes
	const script_value* const root = counts || reference_mode_ ? nullptr : reg_path_root(f, slots, first);
	reg_path_place place;
	script_value* const cell = root && (!first.keyed() || (path_key_stays(slots, first) && reg_path_root_stays(f, pc, slots, first))) ? const_cast<script_value*>(reg_path_end(*root, slots, &first, place, true)) : nullptr;
	if (cell == reg_detail::path_placed()) {
		if (reg_component_store(place, slots[pc->a()], first.expected_scalar_typeid)) { return true; }
	} else if (reg_detail::path_found_value(cell)) [[likely]] {
		constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		const script_value& v = slots[pc->a()];
		const uint8_t how = first.expected_scalar_typeid;
		const uint64_t hdr = v.header_word(), int_hdr = word_of_kind_[script_value::TYPEID_INT];
		if (how != k_path_store) {
			if (how <= compound_star && reg_detail::compound_number(*cell, v, how, int_hdr, any_int_word_)) { return true; }
		} else if (hdr == cell->header_word() && ((k_scalars >> script_value::header_kind(hdr)) & 1u)) [[likely]] {
			cell->unchecked_set_payload_bits(v.unchecked_payload_bits());
			return true;
		} else if (hdr == int_hdr && cell->header_word() == word_of_kind_[script_value::TYPEID_FLOAT] && reg_path_declares_float(f, pc, first)) {
			cell->unchecked_set_float_payload(static_cast<script_float>(v.unchecked_int_payload()));
			return true;
		}
	} else if (cell == reg_detail::path_element() && reg_element_store(place.node, place.at, slots[pc->a()], first.expected_scalar_typeid)) {
		return true;
	}
	return false;
}
JAI_NOINLINE int vm_backend::reg_field_path_set(frame& f, const reg_insn* pc, script_value* slots) {
	return reg_field_path_set_lean(f, pc, slots) ? 1 : reg_field_path_set_any(f, pc, slots);
}

// The store into `cell` of a value under another header, by what the field is declared (the store row of the path's last link): a var's scalar as it is,
// an int into a float, a handle, a class value into one
JAI_NOINLINE bool vm_backend::reg_field_path_convert(frame& f, const reg_insn* pc, script_value& cell, const script_value& value, const reg_ic_site& first) {
	const reg_ic_site* last = &first;
	while (last->flags & k_ic_more) { ++last; }
	const chunk& source = reg_source_of(f, pc);
	if (last->node_index >= source.member_ic.size()) { return false; }
	const chunk::member_ic_entry& row = source.member_ic[last->node_index];
	if (row.cd != last->cached_cd || row.epoch != last->cached_epoch) { return false; }
	const size_t kind = value.raw_storage_index();
	if (row.scalar_kind == chunk::member_ic_entry::k_handle_field) { return &source == f.code && reg_store_handle(f, last->node_index, cell, value); }
	if (row.scalar_kind == chunk::member_ic_entry::k_var_field) {
		constexpr uint32_t k_taken = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		if (!((k_taken >> kind) & 1u) || !value_stack::dtor_elidable(cell)) { return false; }
		cell.unchecked_land_word(value.unchecked_payload_bits(), value.header_word());
		return true;
	}
	if (row.scalar_kind == script_value::TYPEID_FLOAT && value.header_word() == word_of_kind_[script_value::TYPEID_INT] && cell.header_word() == word_of_kind_[script_value::TYPEID_FLOAT]) {
		cell.unchecked_set_float_payload(static_cast<script_float>(value.unchecked_int_payload()));
		return true;
	}
	if (!row.scalar_type) { return detail::assign_object(cell, value); }
	if (kind != row.scalar_kind || cell.header_word() != word_of_kind_[kind]) { return false; }   // a scalar of the field's kind under a var's stamp
	cell.unchecked_set_payload_bits(value.unchecked_payload_bits());
	return true;
}

// FIELD_PATH and VEC_WORDS where a row does not answer: the source's instructions over the root at its position (or its LOAD first) or over what the walk reaches at a cut, a link
// after a link, the last one's value landed as FIELD_GET_IC's slow path lands one
JAI_NOINLINE op_status vm_backend::exec_reg_field_path_slow(frame& f, uint8_t dst, uint16_t ic_idx) {
	const reg_ic_site& site = f.reg->ic_sites[ic_idx];
	const bool words = site.expected_scalar_typeid == k_path_words;
	const uint8_t typed = words || site.expected_scalar_typeid == k_path_container ? uint8_t{0} : site.expected_scalar_typeid;
	const size_t saved = stack_.size();
	const reg_ic_site* link = &site;
	script_value reached = make_null();
	if ((site.flags & k_ic_general) && !reference_mode_) {
		const reg_ic_site* last = &site;
		while ((last->flags & (k_ic_more | k_ic_cut)) == k_ic_more) { ++last; }
		const script_value* const slots = stack_.data() + f.window_base;
		const script_value* const root = (last->flags & k_ic_cut) ? reg_path_root(f, slots, site) : nullptr;
		reg_path_place place;
		const script_value* const found = root ? reg_path_walk(*root, slots, &site, &place, nullptr, nullptr) : nullptr;
		if (found == reg_detail::path_placed()) {
			if (place.node && place.component < 0 && place.at < place.node->size()) { reached = place.node->get(place.at, engine_); }
		} else if (found && found != reg_detail::path_stuck()) {
			reached = *found;
		}
		if (reached.raw_storage_index() == script_value::TYPEID_REFERENCE) { reached = make_null(); }
		if (reached.raw_storage_index() != script_value::TYPEID_NULL) { link = last + 1; }
	}
	const bool from_slot = (site.flags & k_ic_root_name) || site.obj_reg < f.reg->operand_base;
	if (link != &site) {
		if (!from_slot) { push_operand(f, site.obj_reg, false); }
		if (site.keyed()) { push_operand(f, static_cast<uint8_t>(site.member_id), false); }
		stack_.truncate(saved);
		if (is_unwinding_) { return {}; }
		stack_.push_back(std::move(reached));
	} else if (from_slot) {
		if (!(site.flags & k_ic_root_name) && reg_leaves_ahead(f, stack_[f.window_base + site.obj_reg])) { return {}; }
		f.ip = site.root_ip;
		if (const op_status loaded = exec_pushed_read(f, site.root_ip); loaded == op_status::failed || is_unwinding_) { return loaded; }
		if ((site.flags & k_ic_root_name) == k_ic_root_name) { reg_keep_name(f, site.root_ip, site.root, reg_static_named(f, site.root_ip, site.root)); }
	} else {
		push_operand(f, site.obj_reg, false);
	}
	const uint32_t instructions = static_cast<uint32_t>(f.code->code.size());
	for (; link->node_index != k_invalid_u32; ++link) {
		const uint32_t ip = link->node_index % instructions;
		const vm_instruction& ins = f.code->code[ip];
		op_status st{};
		f.ip = ip;
		if (ins.op == opcode::op_index) {
			if (link->keyed()) { push_operand(f, static_cast<uint8_t>(link->member_id), false); }
			else if (link->flags & k_ic_index_const) {
				if (link->component == k_text_key) { push_constant(*f.code, f.code->code[ip - 1].a); }
				else { stack_.push_back(script_value(static_cast<script_int>(link->member_id), engine_)); }   // a const's number the source reads by its name
			} else if (st = exec_load(f, f.code->code[ip - 1]); st == op_status::failed || is_unwinding_) { return st; }
			st = exec_index(f, ins);
		} else if (ins.op == opcode::op_get_member) {
			st = exec_get_member_at_out_of_line(f, ins, ip);
		} else {
			st = exec_get_member_path(f, ins);
			link += link->node_index / instructions;   // its other links' rows
		}
		if (st == op_status::failed || is_unwinding_) { return st; }
		if (!(link->flags & k_ic_more)) { break; }
	}
	assert(stack_.size() == saved + 1);
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	if (words) {
		const vm_instruction& lands = f.code->code[f.reg->source_ips[f.reg_pc]];
		const auto put = [&](size_t k, script_value word) { stack_[f.window_base + (site.scalar_kinds & 0xFF) + k] = std::move(word); };
		if (!detail::land_words(val.deref(), lands.b, put, engine_)) {
			stack_[f.window_base + dst] = std::move(val);
			reg_exit_pc_ = reg_guard_exit(f);
		}
		return {};
	}
	reg_name_result(f, link->node_index % instructions, val);
	if (typed && val.raw_storage_index() == script_value::TYPEID_REFERENCE && !f.code->outdated) {   // an element's
		script_value named = val.deref();
		if (is_unwinding_) [[unlikely]] { return {}; }
		if (reg_kind_holds(named.header_word(), typed)) { val = std::move(named); }
	}
	if (typed) { reg_land_guarded(f, val, dst, typed); }
	else {
		if (stack_[f.window_base + dst].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[f.window_base + dst]); }
		stack_[f.window_base + dst] = std::move(val);
	}
	return {};
}

// ARR_COMPOUND's += of a text or a char as a statement onto a text its array or map alone holds: appended where it stands, the right side's position let
// go. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_append_text(const frame& f, const reg_insn* pc, const strong_ptr<script_string>& text) {
	const uint32_t aux = pc[1].raw;
	script_value& right = stack_.slots[f.window_base + pc->a()];
	if (((aux >> 8) & compound_kind_mask) != compound_plus || (aux & k_arr_compound_step) || pc[2].op() != reg_op::r_load_null || pc[2].a() != static_cast<uint8_t>(aux) ||
	    parallel_worker_ || limits_->memory_armed() || !text.unique()) { return false; }
	if (right.raw_storage_index() == script_value::TYPEID_STRING) { text->append(right.unchecked_as_string()); }
	else if (right.raw_storage_index() == script_value::TYPEID_CHAR) { text->push_back(right.unchecked_as_char()); }
	else { return false; }
	if (pc->a() >= f.operand_base) { right = make_null(); }
	return true;
}

// text += a text or a char as a statement, onto the text its variable alone holds: appended where it stands, the right side let go. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_text_added(const script_value* text, script_value& right) {
	if (!text || text->header_word() != word_of_kind_[script_value::TYPEID_STRING] || limits_->memory_armed()) { return false; }
	const strong_ptr<script_string>& own = text->unchecked_string_handle();
	if (!own.unique()) { return false; }
	if (right.raw_storage_index() == script_value::TYPEID_CHAR) {
		own->push_back(right.unchecked_as_char());
		right.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return true;
	}
	if (right.raw_storage_index() != script_value::TYPEID_STRING) { return false; }
	own->append(right.unchecked_as_string());
	right = make_null();
	return true;
}

// ARR_COMPOUND over a map: the int or float its entry holds computed there, the entry found by the map store's lookup with nothing inserted. As
// reg_arr_compound returns; 0, nothing touched: a missing key, a key that is an object or that the map's key type may refuse, an entry or a right
// side that is no plain number, a result of another kind, an overflow, a parallel worker's store
JAI_NOINLINE int vm_backend::reg_map_compound(frame& f, const reg_insn* pc, script_value* slots, const script_value& map) {
	const uint8_t b = pc->b(), c = pc->c();
	const uint32_t aux = pc[1].raw;
	if (parallel_worker_ || has_custom_binary_ops_) { return 0; }
	const script_map::value_type* const hit = reg_entry(map.unchecked_as_map(), slots[c]);
	if (!hit) { return 0; }
	script_value& entry = const_cast<script_value&>(hit->second);
	const bool text = entry.raw_storage_index() == script_value::TYPEID_STRING;
	if (text ? !reg_append_text(f, pc, entry.unchecked_string_handle()) : !reg_entry_compound(entry, slots[pc->a()], (aux >> 8) & compound_kind_mask)) { return 0; }
	const uint64_t hdr = entry.header_word();
	const int64_t bits = text ? 0 : entry.unchecked_payload_bits();
	int stored = 1;
	const uint32_t operand_base = f.operand_base;
	if (c >= operand_base && !value_stack::dtor_elidable(slots[c])) { slots[c] = make_null(); }   // a text
	if (b >= operand_base) {
		script_value& held = slots[b];
		if (held.raw_storage_index() == script_value::TYPEID_MAP && detail::another_owner_keeps(held.unchecked_get_map_storage())) {
			held = make_null();   // another owner keeps the map: a count, and nothing runs
		} else {
			reg_clear_slot(held, f, pc);
			slots = stack_.data() + f.window_base;
			stored = 2;
		}
	}
	slots[static_cast<uint8_t>(aux)].unchecked_land_word(bits, text ? uint64_t{script_value::TYPEID_NULL} : hdr);
	return stored;
}

// ARR_COMPOUND whole, out of the loop. in_place: + - * of a plain int or float into the element of an int or a float buffer where it lives (an
// int buffer takes an int, a float buffer either; ++ and -- step by one) or into a map's entry (reg_map_compound), the stored element's two words
// at the first operand's position and the container's position let go: 1 stored; 2 stored, and the container it let go may have run a destructor.
// 0: nothing computed (another container or buffer, an index out of range, an overflow, another kind of right side), and the three operands stand
// at their positions for the source op
JAI_NOINLINE int vm_backend::reg_arr_compound(frame& f, const reg_insn* pc, script_value* slots, bool in_place) {
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
	const uint32_t aux = pc[1].raw;
	const uint8_t at = static_cast<uint8_t>(aux);
	do {   // one pass: a break is the source op's
		if (!in_place) { break; }
		const script_value* cont = &slots[b];
		if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
		const script_value& idxv = slots[c];
		if (!cont || cont->raw_storage_index() != script_value::TYPEID_ARRAY || idxv.raw_storage_index() != script_value::TYPEID_INT || has_custom_binary_ops_) {
			const int stored = cont && cont->raw_storage_index() == script_value::TYPEID_MAP ? reg_map_compound(f, pc, slots, *cont) : 0;
			if (!stored) { break; }
			return stored;
		}
		script_array& arr = *const_cast<script_array*>(cont->unchecked_array_node());
		const script_int sidx = idxv.unchecked_int_payload();
		const uint32_t kind = (aux >> 8) & compound_kind_mask;
		const uint64_t vh = slots[a].header_word();
		const uint64_t int_hdr = word_of_kind_[script_value::TYPEID_INT], float_hdr = word_of_kind_[script_value::TYPEID_FLOAT];
		int64_t bits = 0;
		uint64_t hdr = 0;
		if (arr.kind() == script_array::kind_t::f64) {
			if (sidx < 0 || static_cast<size_t>(sidx) >= arr.floats().size() || (vh != float_hdr && vh != int_hdr)) { break; }
			script_float& cell = arr.floats()[static_cast<size_t>(sidx)];
			const script_float r = (aux & k_arr_compound_step) ? 1.0 : vh == float_hdr ? slots[a].unchecked_float_payload() : static_cast<script_float>(slots[a].unchecked_int_payload());
			cell = kind == compound_plus ? cell + r : kind == compound_minus ? cell - r : cell * r;
			bits = std::bit_cast<int64_t>(cell);
			hdr = float_hdr;
		} else if (arr.kind() == script_array::kind_t::i64) {
			if (sidx < 0 || static_cast<size_t>(sidx) >= arr.ints().size() || vh != int_hdr) { break; }
			script_int& cell = arr.ints()[static_cast<size_t>(sidx)];
			const script_int r = (aux & k_arr_compound_step) ? 1 : slots[a].unchecked_int_payload();
			script_int out = 0;
			if (!(kind == compound_plus ? ints::try_add(cell, r, out) : kind == compound_minus ? ints::try_sub(cell, r, out) : ints::try_mul(cell, r, out))) { break; }
			cell = out;
			bits = out;
			hdr = int_hdr;
		} else {
			const size_t index = static_cast<size_t>(sidx);
			const script_value* const kept = reg_detail::kept_element(arr, index);
			if (kept ? kept->raw_storage_index() != script_value::TYPEID_STRING || !reg_append_text(f, pc, kept->unchecked_string_handle())
			         : arr.kind() != script_array::kind_t::str || index >= arr.strs().size() || !reg_append_text(f, pc, arr.strs()[index])) {
				const bool statement = !(aux & k_arr_compound_step) && pc[2].op() == reg_op::r_load_null && pc[2].a() == at;
				if (!statement || !compound_math_element(arr, index, slots[a], kind, a >= f.operand_base)) { break; }
			}
			hdr = script_value::TYPEID_NULL;
		}
		int stored = 1;   // the right side and the index hold scalars now: only the container's position holds something to let go
		if (b >= f.operand_base) {
			script_value& held = slots[b];
			if (!value_stack::dtor_elidable(held) && !held.unchecked_drop_if_shared()) {
				reg_clear_slot(held, f, pc);
				slots = stack_.data() + f.window_base;
				stored = 2;
			}
		}
		slots[at].unchecked_land_word(bits, hdr);
		return stored;
	} while (false);
	const bool value_first = (aux & k_arr_compound_value_first) != 0;
	const uint8_t value_at = static_cast<uint8_t>(at + (value_first ? 0 : 2)), container_at = static_cast<uint8_t>(at + (value_first ? 1 : 0));
	if (a != value_at) { slots[value_at] = slots[a]; }
	if (b != container_at) { slots[container_at] = slots[b]; }
	if (c != container_at + 1) { slots[container_at + 1] = slots[c]; }
	return 0;
}

// `o.f op= v` on the plain int or float field the MEMBER_COMPOUND's store row names, computed where the field lives: the object in hand or the
// one a quiet reference names, the field still holding what the read before it took, both sides under their canonical stamps. The field's cell,
// or null: the source op's (a row not yet made, another class, an accessor, a var or handle field, an overflow, a zero divisor)
JAI_NOINLINE script_value* vm_backend::reg_member_compound(frame& f, uint32_t source_ip, const script_value& object, const script_value& current, const script_value& right, uint32_t kind) {
	const script_value* named = &object;
	if (named->raw_storage_index() == script_value::TYPEID_REFERENCE) {
		named = reg_detail::quiet_referent(*named);
		if (!named) { return nullptr; }
	}
	if (named->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
	script_value::object_holder* const holder = named->unchecked_object_handle().get();
	if (!holder || !holder->is_instance()) { return nullptr; }
	class_instance* const inst = holder->unchecked_instance();
	const class_definition* const cd = inst->get_class_definition();
	const std::vector<chunk::member_ic_entry>* const rows = member_ic_rows(*f.code);
	if (!cd || !rows || source_ip >= rows->size()) { return nullptr; }
	const chunk::member_ic_entry& row = (*rows)[source_ip];
	if (row.cd != cd || row.epoch != cd->method_epoch() || row.slot == UINT32_MAX || !row.scalar_type) { return nullptr; }
	script_value* const cell = inst->field_slot_value(row.slot);
	const uint64_t held = current.header_word();
	if (!cell || cell->header_word() != held || (held != word_of_kind_[script_value::TYPEID_INT] && held != word_of_kind_[script_value::TYPEID_FLOAT]) ||
	    cell->unchecked_payload_bits() != current.unchecked_payload_bits()) { return nullptr; }
	const uint64_t given = right.header_word();
	if (given != word_of_kind_[script_value::TYPEID_INT] && given != word_of_kind_[script_value::TYPEID_FLOAT]) { return nullptr; }
	return compound_scalar_in_place_out_of_line(*cell, right, kind) ? cell : nullptr;
}

// `o.f = v` on the int, float or bool field the SET_MEMBER's store row names, where it already holds v's kind under v's stamp: the field's cell in the
// object in hand or the one a quiet reference names. A field declared var that holds no object, reference or text takes a number, a bool or a
// char as it is (the row's var row): its header is written here, and its cell handed back the same way. Null: the source op's (a row not yet
// made, another class, an accessor, another kind or stamp)
JAI_NOINLINE script_value* vm_backend::reg_member_store_cell(frame& f, uint32_t source_ip, const script_value& object, const script_value& value) {
	const script_value* named = &object;
	if (named->raw_storage_index() == script_value::TYPEID_REFERENCE) {
		named = reg_detail::quiet_referent(*named);
		if (!named) { return nullptr; }
	}
	if (named->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
	script_value::object_holder* const holder = named->unchecked_object_handle().get();
	if (!holder || !holder->is_instance()) { return nullptr; }
	// an object in hand that nothing else holds may be a class value no storage holds (a call's result), whose store raises
	// (detail::class_temporary_member_store): the source op asks. One another holder keeps is never that
	if (named == &object && holder->object_use_count() < 2) { return nullptr; }
	class_instance* const inst = holder->unchecked_instance();
	const class_definition* const cd = inst->get_class_definition();
	const std::vector<chunk::member_ic_entry>* const rows = member_ic_rows(*f.code);
	if (!cd || !rows || source_ip >= rows->size()) { return nullptr; }
	const chunk::member_ic_entry& row = (*rows)[source_ip];
	if (row.cd != cd || row.epoch != cd->method_epoch() || row.slot == UINT32_MAX) { return nullptr; }
	script_value* const cell = inst->field_slot_value(row.slot);
	if (!cell) { return nullptr; }
	if (row.scalar_kind == chunk::member_ic_entry::k_var_field) {
		constexpr uint32_t k_taken = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		if (!((k_taken >> value.raw_storage_index()) & 1u) || !value_stack::dtor_elidable(*cell)) { return nullptr; }
		cell->unchecked_land_word(value.unchecked_payload_bits(), value.header_word());
		return cell;
	}
	if (!row.scalar_type || cell->header_word() != value.header_word() || value.raw_storage_index() != row.scalar_kind || cell->type_info_raw() != row.scalar_type) { return nullptr; }
	return cell;
}

// A statement's `r = v;` through a reference local: an element where its array keeps it (reg_ref_store_element), else STORE's reference rows
// (store_ref_alias_var: a var's cell, a field or a local declared a handle or a scalar) over the value at its position, as the store that leaves
// no result runs them, and the position left empty. false: nothing touched, the source's STORE
JAI_NOINLINE bool vm_backend::reg_ref_store(frame& f, uint32_t source_ip, uint8_t at) {
	if (stack_[f.window_base + at].raw_storage_index() == script_value::TYPEID_REFERENCE) { return false; }
	f.ip = source_ip;
	const vm_instruction& ins = f.code->code[source_ip];
	if (!reg_ref_store_element(f, ins.b, stack_[f.window_base + at]) &&
	    !store_ref_alias_var(f, vm_instruction{opcode::op_store, ins.a, ins.b, ins.c | store_flag_no_result}, stack_[f.window_base + at])) { return false; }
	if (script_value& left = stack_[f.window_base + at]; !value_stack::dtor_elidable(left)) { left = make_null(); }   // a value the store copied (a class value)
	return true;
}

// A statement's `field = value;` on a method's bare field, a handle or a class value: STORE's row for it (store_this_field_object), which the store that
// leaves no result takes. false: the source's STORE does it all
JAI_NOINLINE bool vm_backend::reg_this_store_object(frame& f, uint32_t source_ip, uint8_t at) {
	reg_clear_held(f);
	if (!f.this_inst || stack_[f.window_base + at].holds_place()) { return false; }
	f.ip = source_ip;
	script_value value = std::move(stack_[f.window_base + at]);   // off the stack: the old object's destructor may grow it
	if (store_this_field_object(f, f.code->code[source_ip], value)) { return true; }
	stack_[f.window_base + at] = std::move(value);
	return false;
}

// CAPTURE_ARG over a handle, a null, a scalar or a text the probed function takes by value: its capture is the value as it stands
// (detail::capture_argument's by-value rows). false: the source op's (a reference, a class value or a container, another callee)
JAI_NOINLINE bool vm_backend::reg_capture_settled(const frame& f, const vm_instruction& capture, uint8_t form, const script_value& v) noexcept {
	const uint64_t word = form & k_capture_probed ? f.probe_words[form >> k_capture_word_shift] : 0;
	if ((word & k_probe_word_ctor) != k_probe_word_fn) { return false; }
	const auto& params = reinterpret_cast<const script_defined_function*>(static_cast<uintptr_t>(word & ~k_probe_word_tag))->parameters();
	if (capture.b >= params.size() || params[capture.b].is_reference) { return false; }
	const type_info* const stamp = v.type_info_raw();
	return !detail::capture_candidate(v, form & k_capture_kind_mask) ||
	       (v.raw_storage_index() == script_value::TYPEID_OBJECT && stamp && stamp->base_type == script_value_type::jai_shared_ptr_type);
}

// A constructor prologue's FIELD_INIT with its value in a register: moved out of a position, copied from a slot or a constant
JAI_NOINLINE op_status vm_backend::reg_field_init(frame& f, uint32_t source_ip, uint8_t value) {
	f.ip = source_ip;
	push_operand(f, value, false);
	return exec_field_init(f, f.code->code[source_ip]);
}

JAI_NOINLINE op_status vm_backend::exec_reg_arr_get_slow(frame& f, uint32_t source_ip, uint8_t dst, uint8_t arr_reg, uint8_t idx_reg) {
	f.ip = source_ip;
	const size_t saved = stack_.size();
	push_operand(f, arr_reg, arr_reg == idx_reg);
	push_operand(f, idx_reg, false);
	const op_status st = exec_index(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	script_value val = std::move(stack_.back());
	stack_.truncate(saved);
	reg_name_result(f, source_ip, val);
	stack_[f.window_base + dst] = std::move(val);
	return {};
}

JAI_NOINLINE op_status vm_backend::exec_reg_ret_s(dispatch_ctx& ctx, uint32_t source_ip, uint8_t reg_idx, bool& entry_done) {
	frame& f = **ctx.fp;
	f.ip = source_ip;
	entry_done = false;
	script_value val = make_null();
	val.assign_trivial(stack_[f.window_base + reg_idx]);
	const type_info_ptr* return_type = &f.return_type;
	auto conv = static_cast<return_conv>(f.return_conv_class);
	const bool is_entry = call_records_top_ == ctx.records_base;
	if (call_records_top_ > 0) {
		call_record& rec = *call_records_[call_records_top_ - 1];
		if (&rec.f == &f) {
			return_type = &rec.return_type;
			conv = static_cast<return_conv>(rec.return_conv_class);
		}
	}
	const uint64_t hdr = val.header_word();
	const bool identity = (conv == return_conv::none)
	                   || (conv == return_conv::unclassified && !*return_type)
	                   || (conv == return_conv::prim_int && hdr == word_of_kind_[script_value::TYPEID_INT])
	                   || (conv == return_conv::prim_float && hdr == word_of_kind_[script_value::TYPEID_FLOAT])
	                   || (conv == return_conv::prim_bool && hdr == word_of_kind_[script_value::TYPEID_BOOL]);
	if (!identity) {
		auto converted = convert_return_at_site(std::move(val), *return_type, conv, f.code->function_name);
		if (!converted) { return raise_from(converted); }
		if (is_unwinding_) [[unlikely]] { return {}; }
		val = std::move(converted.value());
	}
	if (is_entry) {
		entry_done = true;
		return entry_return_finish(f, std::move(val), return_mode_converted);
	}
	return return_with_result(*ctx.fp, std::move(val), return_mode_converted);
}

JAI_NOINLINE op_status vm_backend::exec_reg_ret_v(dispatch_ctx& ctx, uint32_t source_ip, uint8_t reg_idx, uint8_t mode, bool do_convert, bool& entry_done) {
	frame& f = **ctx.fp;
	f.ip = source_ip;
	entry_done = false;
	script_value& ret_src = stack_[f.window_base + reg_idx];
	if (call_records_top_ == ctx.records_base && return_value_ && ret_src.raw_storage_index() != script_value::TYPEID_REFERENCE) {   // an entry's own return, as a builtin's callback ends: a value nothing changes goes out as it stands
		const vm_instruction& source = f.code->code[source_ip];
		const uint64_t want = ret_word_of_conv_[f.return_conv_class];
		if ((!(do_convert ? source.b : source.c) || detail::return_value_plain(ret_src)) &&
		    (want == 0 || want == ret_src.header_word() || (f.return_conv_class == static_cast<uint8_t>(return_conv::unclassified) && !f.return_type))) {
			*return_value_ = std::move(ret_src);
			has_return_value_ = true;
			entry_done = true;
			return {};
		}
	}
	if (ret_src.holds_place()) [[unlikely]] { ret_src.mint_place(); }
	script_value val = std::move(ret_src);
	if (do_convert) {
		const vm_instruction& conv_ins = f.code->code[source_ip];
		if (conv_ins.b && !detail::return_value_plain(val)) {
			materialize_return(f, val, conv_ins.b, conv_ins.c);
		}
		const type_info_ptr* return_type = &f.return_type;
		auto conv = static_cast<return_conv>(f.return_conv_class);
		if (call_records_top_ > 0) {
			call_record& rec = *call_records_[call_records_top_ - 1];
			if (&rec.f == &f) {
				return_type = &rec.return_type;
				conv = static_cast<return_conv>(rec.return_conv_class);
			}
		}
		if (conv != return_conv::none && !(conv == return_conv::unclassified && !*return_type)) {
			auto converted = convert_return_at_site(std::move(val), *return_type, conv, f.code->function_name);
			if (!converted) { return raise_from(converted); }
			if (is_unwinding_) [[unlikely]] { return {}; }
			val = std::move(converted.value());
		}
		f.ip = source_ip + 1;
	} else {
		const vm_instruction& src_ins = f.code->code[source_ip];
		if (src_ins.c && return_materializes_out_of_line(val)) {
			materialize_return(f, val, src_ins.c, k_invalid_u32);
		}
	}
	if (call_records_top_ == ctx.records_base) {
		entry_done = true;
		return entry_return_finish(f, std::move(val), mode);
	}
	return return_with_result(*ctx.fp, std::move(val), mode);
}

// A handle or a null whose function returns a shared_ptr<T>, where the return's conversion only gives it that type: T's own pointee, a
// subclass, any null. false: nothing touched, the conversion decides
JAI_NOINLINE bool vm_backend::reg_handle_returns(script_value& v, const type_info_ptr& declared) {
	if (v.raw_storage_index() == script_value::TYPEID_NULL) {
		v.set_type_info(declared);
		return true;
	}
	if (detail::shared_handle_binds_in_place(v, declared)) { return true; }
	if (!lean_upcast_admits(declared, v)) { return false; }
	detail::keep_handle_slot_type(v, declared);
	return true;
}

// A parallel worker fills and reads the rows of the register chunks it translated itself: no other thread reaches those
bool vm_backend::reg_rows_own(const reg_chunk& code) const noexcept { return !parallel_worker_ || code.home == this; }

// The function a direct site of kind 5 calls: what its local or the field its bare name is holds, or the cell the local names (a captured name's).
// null: another callee, the general probe's
JAI_NOINLINE const script_value* vm_backend::reg_value_callee(const frame& f, const reg_call_site& cs, const reg_call_runtime& rt) const noexcept {
	const script_value* const held = rt.cached_field_slot == k_invalid_u32 ? &stack_[f.window_base + cs.recv_reg] : frame_this_field(f, rt.cached_field_slot + 1u);
	if (!held || held->raw_storage_index() == script_value::TYPEID_FUNCTION) [[likely]] { return held; }
	if (held->raw_storage_index() != script_value::TYPEID_REFERENCE || held->holds_place()) { return nullptr; }
	const auto* const holder = held->get_reference_holder();
	const script_value* const named = holder ? holder->cell() : nullptr;
	return named && holder->has_cell && !holder->property && named->raw_storage_index() == script_value::TYPEID_FUNCTION ? named : nullptr;
}

// The cell a direct site's callee was just found in, kept for its row where the site calls a script function, a class or a host function with a lane: as its probe answers,
// before an argument moves the scopes
void vm_backend::reg_keep_callee(frame& f, uint16_t cs_idx) noexcept {
	if (!f.reg || !reg_rows_own(*f.reg) || reference_mode_) { return; }
	const reg_call_runtime& rt = f.reg->call_runtime[cs_idx];
	const call_site& site = f.code->call_sites[rt.site_idx];
	if ((!reg_called(f, site).fn && !site.ctor_identity && !site.ic_host_target && !site.overload_rows) || site.callee.slot != k_invalid_u32 || kept_cell(f, rt.callee, *environment_)) { return; }
	script_value* const cell = reg_callee_cell(f, site, rt.probe_ip);
	if (!cell && !rt.callee.cell) { return; }
	reg_kept_cell& callee = warm_sites(f).call_runtime[cs_idx].callee;
	callee = {};
	if (cell) { keep_cell(callee, f.reg->call_sites[cs_idx].name_id, cell, site.callee.namespace_cell != k_invalid_u32 ? k_rests_on_program | k_rests_on_definitions : 0); }
}

JAI_NOINLINE op_status vm_backend::exec_reg_probe_direct_slow(frame& f, uint16_t cs_idx) {
	const reg_call_runtime& rt = f.reg->call_runtime[cs_idx];
	f.ip = rt.probe_ip;
	const op_status st = exec_probe_callee(f, f.code->code[rt.probe_ip]);
	if (st != op_status::failed && !is_unwinding_) { reg_keep_callee(f, cs_idx); }
	(void)reg_callee_unscoped(f, f.code->call_sites[rt.site_idx]);
	return st;
}

// A call site keeps the callee it found where no member scope can answer its name. A static's plain frame took its class's scope for one op no
// row answers (chunk::static_body::names_fields): its code names the class's members itself, so the scope goes back here, but where the class outgrew it
bool vm_backend::reg_callee_unscoped(frame& f, const call_site& site) noexcept {
	if (!f.locals) { return true; }
	if (f.locals->is_method) { return site.callee.this_global && frame_globals_hold(f); }
	if (f.code->outgrown()) { scope_running_static(f); }
	else if (f.code->statics.plain_in) { f.locals->scope_state = f.code->statics.names_fields() ? uint8_t{0} : static_cast<uint8_t>(detail::member_scope_state::none); }
	return !frame_scope_active(f);
}

// The site calls the function a field of the class holds: it keeps the field's slot
void vm_backend::reg_keep_function_field(frame& f, uint16_t cs_idx, class_definition* cd) {
	const call_site& site = f.code->call_sites[f.reg->call_runtime[cs_idx].site_idx];
	const uint32_t slot = member_read_slot_probe(*f.code, cd, static_cast<member_expr*>(f.code->nodes[site.member_node].get()));
	if (slot == UINT32_MAX) { return; }
	reg_chunk& sites = warm_sites(f);
	reg_call_site& cs = sites.call_sites[cs_idx];
	reg_call_runtime& rt = sites.call_runtime[cs_idx];
	cs.cached_cd = cd;
	cs.cached_epoch = cd->method_epoch();
	cs.cached_reg = nullptr;
	cs.cached_fn = nullptr;
	rt.kind = 5;
	rt.cached_field_slot = slot;
	rt.cached_body = nullptr;
	rt.cached_plan = nullptr;
	rt.cached_level = nullptr;
	rt.cached_identity = nullptr;
}

// A method leaves the receiver where it stands, a function its field holds takes its place (exec_probe_member)
JAI_NOINLINE op_status vm_backend::exec_reg_probe_member_slow(frame& f, uint16_t cs_idx, uint8_t recv_reg) {
	const reg_call_runtime& rt = f.reg->call_runtime[cs_idx];
	const size_t at = f.window_base + recv_reg;
	const script_value* named = &stack_[at];
	if (named->raw_storage_index() == script_value::TYPEID_REFERENCE) { named = lane_deref_silent(*named) ? reg_detail::silent_referent(*named) : nullptr; }
	const auto* const holder = named && named->raw_storage_index() == script_value::TYPEID_OBJECT ? named->unchecked_object_handle().get() : nullptr;
	class_definition* const cd = holder && holder->is_instance() ? holder->unchecked_instance()->get_class_definition() : nullptr;
	const auto take = [&](script_value function) {
		if (stack_[at].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[at]); }
		stack_[at] = std::move(function);
	};
	if (cd && cd == rt.probed_cd) { return {}; }
	f.ip = rt.probe_ip;
	if (cd && rt.kind == 5 && cd == f.reg->call_sites[cs_idx].cached_cd && !parallel_worker_) {
		if (const script_value* const held = holder->unchecked_instance()->field_slot_value(rt.cached_field_slot); held && held->raw_storage_index() == script_value::TYPEID_FUNCTION) {
			if (f.code->call_sites[rt.site_idx].takes_function) { take(*held); }
			return {};
		}
	}
	const size_t saved = stack_.size();
	const uint64_t classes_at = layout_serial();
	stack_.push_back(stack_[f.window_base + recv_reg]);
	const op_status st = exec_probe_member(f, f.code->code[rt.probe_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	if (stack_.back().raw_storage_index() == script_value::TYPEID_FUNCTION) {
		if (cd && rt.kind == 0 && detail::script_callable_of(stack_.back(), engine_) && !debug_hook_ && !reference_mode_ && !parallel_worker_ && layout_serial() == classes_at) { reg_keep_function_field(f, cs_idx, cd); }
		script_value function = std::move(stack_.back());
		stack_.truncate(saved);
		take(std::move(function));
		return {};
	}
	stack_.truncate(saved);
	if (cd && !reference_mode_ && layout_serial() == classes_at && reg_method_of(cd, f.reg->call_sites[cs_idx].name_id)) {
		warm_sites(f).call_runtime[cs_idx].probed_cd = cd;
	}
	return {};
}

// A call that returned in place lands its result: a fused POP drops it, a fused CALL_TEMP moves it to its slot, and one whose site predicted
// its kind (ret_land's high byte, reg_call_site::ret_land) is tested where it stands. A frame that left its register form inside the call
// (what the call ran bound a reference to one of its locals, which boxed it) stands after the call as the general form leaves it, and its
// way back (resume_reg_frame) asks the result's kind. Inlined in its six callers, none of them the loop: a builtin's, whose own wrapper asks the
// kind, passes a bare register and keeps no kind test
JAI_FORCEINLINE void vm_backend::reg_land_returned_call(frame& f, uint32_t call_ip, uint8_t post_op, uint16_t ret_land) {
	if (post_op == 1) {
		exec_discard_top();
	} else if (post_op == 2) {
		frame_slot_set(f, f.standing.far_slots + static_cast<uint8_t>(ret_land), std::move(stack_.back()));
		stack_.pop_back();
	}
	if (!f.reg) [[unlikely]] {
		if (!is_unwinding_) { f.ip = call_ip + (post_op ? 2u : 1u); }
	} else if (ret_land > k_reg_none && !is_unwinding_) {
		reg_result_landed(f, static_cast<uint8_t>(ret_land), static_cast<uint8_t>(ret_land >> 8));
	}
}

// A tail call of the running body from this frame is the general call's: its splice reuses the frame's record (call_parked_script), which
// a frame pushed here would not. The call's own parked callee is taken by then
JAI_NOINLINE bool vm_backend::reg_self_tail_call_splices(const frame& f, size_t args_base, const script_defined_function::converted_captures* next) const {
	if (call_records_top_ == 0) { return false; }
	const call_record& rec = *call_records_[call_records_top_ - 1];
	return &f == &rec.f && record_takes_tail_splice(rec, rec.f.pending_base, args_base, next);
}

// `return f(args);` in f, its callee the site's: the frame goes on as the next activation, let go and bound as the general splice does it
// (tail_splice_frame): the innermost loops first, then slot by slot from the first, each new value in place before the old one dies.
// Nothing has changed where the answer is not again
JAI_NOINLINE vm_backend::reg_tail vm_backend::reg_self_tail_call(frame& f, uint16_t cs_idx, uint8_t arg_base, bool parked, const reg_insn* pc) {
	if (!reg_self_tail_call_splices(f, f.window_base + arg_base, f.captures)) { return reg_tail::push; }
	call_record& rec = *call_records_[call_records_top_ - 1];
	const reg_chunk& rc = *f.reg;
	const size_t argc = rc.call_sites[cs_idx].argc;
	const chunk::function_plan& plan = f.code->entry_plan;
	const chunk::plan_table& table = plan.table;
	if (argc != table.argc || rec.return_type.get() != plan.return_type || rec.locals.boxed_cells || pending_callees_.size() != f.pending_base + parked ||
	    budget_tick_ >= 1023 || call_memory_tripped()) { return reg_tail::general; }
	const size_t params = f.slots_at(), args = f.window_base + arg_base;
	const std::vector<uint32_t>& sources = f.code->call_sites[rc.call_runtime[cs_idx].site_idx].arg_slots;
	uint32_t passed_on = 0;   // a T& parameter that is its own argument goes on naming what it names
	script_value room = make_null();
	for (size_t i = 0; i < argc; ++i) {
		script_value& a = stack_[args + i];
		if (table.kind[i] == chunk::plan_table::k_place) {
			if (i >= sources.size() || sources[i] != i || a.is_reference() || !stack_[params + i].is_reference()) { return reg_tail::general; }
			passed_on |= 1u << i;
			continue;
		}
		const uint64_t held = a.header_word();
		if (held != table.word[i] && held != table.bare[i] && (object_for_row(table, i, a, room) || !plan_row_takes(table, i, a)) &&   // an object's row marks the next record, and this one goes on
		    !reg_detail::function_row_takes(table, i, a, engine_, !parallel_worker_)) { return reg_tail::general; }
	}
	reg_sync(f, pc);
	if (parked) { pending_callees_.pop_back(); }
	++budget_tick_;
	f.unit = rc.call_sites[cs_idx].cached_fn->unit;
	enter_unit(f.unit);
	if (rec.f.side_bases_saved) {
		if (iter_states_.size() > f.iter_base) [[unlikely]] { release_loops(f, f.iter_base); }
	}
	auto let_go = [&](size_t at) {
		script_value& v = stack_[at];
		if (!value_stack::dtor_elidable(v)) {
			if (!v.unchecked_drop_if_shared()) { reg_clear_value(v); }
		}
		stack_[at].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	};
	for (size_t i = 0; i < argc; ++i) {
		if ((passed_on >> i) & 1u) {
			let_go(args + i);
			continue;
		}
		script_value& to = stack_[params + i];
		script_value& from = stack_[args + i];
		if (value_stack::dtor_elidable(to)) { script_value::unchecked_relocate(&to, &from); }
		else if (to.unchecked_drop_if_shared()) { script_value::unchecked_relocate(&to, &from); }
		else {
			to = std::move(from);
			continue;
		}
		from.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	}
	for (size_t at = params + argc, end = f.window_base + rc.frame_slots; at < end; ++at) { let_go(at); }
	for (size_t at = args, end = f.window_base + rc.operand_base; at-- > end;) { let_go(at); }   // a switch's subject under the call
	rec.locals.alias_marked = false;
	f.ip = 0;
#ifdef JAISCRIPT_VM_STATS
	++cells_counters_.reg_tail_calls;
#endif
	return reg_tail::again;
}

// A string's, an array's or a map's method from the registry, called over the registers; `called` false: nothing touched, the receiver holds another kind
JAI_NOINLINE op_status vm_backend::reg_builtin_direct(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg, bool& called) {
	const reg_builtin_site& bs = caller_rc->builtin_sites[bs_idx];
	const reg_builtin_runtime& brt = caller_rc->builtin_runtime[bs_idx];
	called = false;
	if (debug_hook_ || reference_mode_ || parallel_worker_) { return {}; }
	const call_site& site = f.code->call_sites[brt.site_idx];
	f.ip = brt.source_ip;   // the receiver's dereference may raise
	const size_t held = stack_[f.window_base + bs.recv_reg].deref_elements().raw_storage_index();
	const builtin_method* direct = nullptr;
	if (brt.receiver_rule == 1 && held == script_value::TYPEID_STRING) { direct = builtins_.string_by_index[brt.method]; }
	else if (brt.receiver_rule == 2 && held == script_value::TYPEID_ARRAY) { direct = builtins_.array_by_index[brt.method]; }
	else if (brt.receiver_rule == 3 && held == script_value::TYPEID_MAP) { direct = builtins_.map_by_index[brt.method]; }
	else if (const script_value* const variable = brt.receiver_rule == 6 ? frame_slot(static_cast<const frame&>(f), site.receiver_slot) : nullptr; variable && variable->raw_storage_index() == script_value::TYPEID_STRING) { direct = builtins_.string_by_index[site.bi_string]; }
	else if (brt.receiver_rule > 3 && brt.inline_op == 0) { direct = open_receiver_builtin(site, held, brt.receiver_rule, f.code->code[brt.source_ip]); }
	if (!direct) { return {}; }
	called = true;
	const op_status st = reg_call_registry(f, *direct, site, bs, arg_reg, caller_rc->operand_base + brt.recv_depth, caller_rc->operand_base, caller_rc->frame_size, brt.receiver_rule);
	if (st == op_status::failed || is_unwinding_ || switch_to_) { return st; }
	reg_land_returned_call(f, brt.source_ip, brt.post_op, bs.ret_dst);
	return {};
}

// A builtin call the loop's own forms did not take: a method with no in-place form goes to the registry at once, any other through the tiers
JAI_NOINLINE op_status vm_backend::exec_reg_call_builtin_slow(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg) {
	if (caller_rc->builtin_sites[bs_idx].expected_scalar_typeid) { return exec_reg_call_builtin_typed(f, caller_rc, bs_idx, arg_reg); }
	const uint8_t iop = caller_rc->builtin_runtime[bs_idx].inline_op;
	if (iop == 14 || iop == 18) {
		const push_append done = reg_push(f, *caller_rc, bs_idx, arg_reg);
		if (done != push_append::declined) { return done == push_append::failed ? op_status::failed : op_status{}; }
	}
	if (iop == 0 || iop == 14 || iop == 18) {
		bool called = false;
		const op_status st = reg_builtin_direct(f, caller_rc, bs_idx, arg_reg, called);
		if (called) { return st; }
	}
	return exec_reg_call_builtin_tiers(f, caller_rc, bs_idx, arg_reg);
}

// The same call for a site that predicted its result's kind: every tier leaves the result in the site's register, where it is tested; a
// script method's frame (switch_to_) lands its own
JAI_NOINLINE op_status vm_backend::exec_reg_call_builtin_typed(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg) {
	const reg_builtin_runtime& brt = caller_rc->builtin_runtime[bs_idx];
	const reg_builtin_site& bs = caller_rc->builtin_sites[bs_idx];
	bool called = false;
	op_status st{};
	if (brt.inline_op == 0) { st = reg_builtin_direct(f, caller_rc, bs_idx, arg_reg, called); }
	if (!called) { st = exec_reg_call_builtin_tiers(f, caller_rc, bs_idx, arg_reg); }
	if (st != op_status::failed && !is_unwinding_ && !switch_to_) { reg_result_landed(f, bs.ret_dst, bs.expected_scalar_typeid); }
	return st;
}

// A map's entry under a key of no refused kind, for its has and get: `entry` null where the map has none. false: the method asks the key,
// a class's too, whose operators may move the registers the caller holds
JAI_NOINLINE bool vm_backend::reg_map_entry(const script_value& map, const script_value& key, uint8_t receiver_rule, const script_map::value_type*& entry) const {
	if (script_map::lookup_may_run_script(key)) { return false; }
	const type_info* const declared = map.type_info_raw();
	if (receiver_rule != 3 && (detail::map_miss_asks_key(declared, key) || (receiver_rule != 7 && detail::map_declares_enum_key(declared)))) { return false; }
	entry = map.unchecked_as_map().lookup(key);
	return true;
}

// One more object for an array of class values, ahead of the element *at names (null: behind the last). A temporary nothing else holds
// moves in where neither a copy nor a death of it could be observed; any other is copied. false: nothing is touched
JAI_NOINLINE bool vm_backend::reg_add_object(const script_value& array, script_value& value, bool temporary, const script_value* at) {
	script_array* const node = const_cast<script_value&>(array).unchecked_get_array_storage().get();
	const type_info* const declared = array.type_info_raw();
	const type_info_ptr element = declared ? declared->element_type() : nullptr;
	if (!node || node->kind() != script_array::kind_t::obj || !element || limits_->memory_tripped()) { return false; }
	if (!detail::same_type_payload(value, element.get()) &&   // a subclass's, or one a var held
	    (value.raw_storage_index() != script_value::TYPEID_OBJECT || value.is_shared_ptr_type() || !detail::container_element_compatible(value, element, engine_))) { return false; }
	const auto& holder = value.unchecked_object_handle();
	if (!holder || !holder->is_instance() || holder->bound_object()) { return false; }
	const class_instance* const object = holder->unchecked_instance();
	const class_definition* const cls = object->get_class_definition();
	if (!cls || !cls->is_script_class() || cls->nocopy() || (temporary ? cls->value_tree_copies_observably() : cls->value_tree_runs_copy_constructor())) { return false; }
	const bool taken = temporary && detail::result_object_is_sole(value);
	if (!taken && object->native()) { return false; }
	size_t index = node->size();
	if (at) {
		if (at->raw_storage_index() != script_value::TYPEID_INT || static_cast<uint64_t>(at->unchecked_as_int()) > index) { return false; }
		index = static_cast<size_t>(at->unchecked_as_int());
		if (node->size() - index >= detail::k_work_grain || limits_->memory_armed()) { return false; }   // the builtin spends work and room on it
	}
	if (node->is_inline() && (!at || node->inline_watched() || !node->inline_admits(value))) { return false; }
	script_value stored = make_null();
	if (!node->is_inline()) {
		detail::deep_copy_work work;
		stored = taken ? std::move(value) : script_value::make_class_object(*cls, object->deep_copy_level(work, 0), engine_);
		stored.set_type_info(element);
	}
	if (at && node->live_elem_refs) [[unlikely]] { node->views_inserted_at(index); }
	if (node->is_inline()) { return node->inline_insert(index, value); }
	node->push(std::move(stored));
	if (at) { node->rotate_last_to(index); }
	return true;
}

// push(v), and insert(i, v) of a class value, that the loop does not take itself, with the positions they stood in let go. declined: nothing is touched
JAI_NOINLINE vm_backend::push_append vm_backend::reg_push(frame& f, const reg_chunk& rc, uint16_t bs_idx, uint8_t arg_reg) {
	const reg_builtin_site& site = rc.builtin_sites[bs_idx];
	const reg_builtin_runtime& runtime = rc.builtin_runtime[bs_idx];
	script_value* const slots = stack_.data() + f.window_base;
	const uint8_t value_reg = static_cast<uint8_t>(arg_reg + site.argc - 1);
	const auto readable = [this](const script_value& v) { return v.raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(v); };
	if (debug_hook_ || reference_mode_ || parallel_worker_ || site.ret_dst != k_reg_none || !(runtime.valid_kinds & 2u) || !readable(slots[site.recv_reg]) ||
	    !readable(slots[value_reg]) || !readable(slots[arg_reg])) { return push_append::declined; }
	const script_value& array = slots[site.recv_reg].deref_elements();
	if (array.raw_storage_index() != script_value::TYPEID_ARRAY) { return push_append::declined; }
	f.ip = runtime.source_ip;
	const auto position = [&rc](uint8_t r) { return r >= rc.operand_base && r < rc.frame_size; };
	script_value& value = const_cast<script_value&>(slots[value_reg].deref());
	push_append done = site.argc == 1 ? typed_push_append(array, value) : push_append::declined;
	if (done == push_append::declined && reg_add_object(array, value, position(value_reg) && &value == &slots[value_reg], site.argc == 1 ? nullptr : &slots[arg_reg].deref())) {
		done = push_append::appended;
	}
	if (done != push_append::appended) { return done; }
	for (const uint8_t r : { value_reg, arg_reg, site.recv_reg }) {
		script_value& held = stack_[f.window_base + r];
		if (!position(r) || value_stack::dtor_elidable(held) || held.unchecked_drop_if_shared()) { continue; }
		reg_clear_value(held);
		if (is_unwinding_) { break; }
	}
	return done;
}

// The last element of an array no reference watches, moved out of it: a text, a handle, an object, an untyped value. An inline class value makes the object it becomes
static script_value take_last_element(script_array& node, engine* eng) {
	if (node.is_inline()) { return node.inline_pop_value(eng); }
	script_value last = node.kind() == script_array::kind_t::hetero ? std::move(node.values().back()) : node.get(node.size() - 1, eng);   // a class value's leaving asks who else holds it
	node.pop_back();
	return last;
}

// x = xs.pop() of an element the loop does not land itself, out of an array something else keeps, into the site's register. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_pop_element(const frame& f, const reg_builtin_site& site, const script_value& array) {
	script_value* const slots = stack_.data() + f.window_base;
	const strong_ptr<script_array>& node = array.unchecked_get_array_storage();
	if (site.ret_dst == k_reg_none || site.expected_scalar_typeid || parallel_worker_ || reference_mode_ || !node || node->empty() || node->inline_watched()) { return false; }
	script_value& receiver = slots[site.recv_reg];
	script_value& landing = slots[site.ret_dst];
	const bool counted = &receiver == &array && site.recv_reg >= f.reg->operand_base;   // the position's own count, which the call gives up
	if ((counted && !detail::another_owner_keeps(node)) || (!value_stack::dtor_elidable(landing) && !(counted && &landing == &receiver))) { return false; }
	script_value last = take_last_element(*node, engine_);
	if (counted) { receiver.unchecked_drop_if_shared(); }
	script_value::unchecked_relocate(&landing, &last);
	last.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	return true;
}

JAI_NOINLINE op_status vm_backend::exec_reg_call_builtin_tiers(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg) {
	const reg_builtin_site& bs = caller_rc->builtin_sites[bs_idx];
	const reg_builtin_runtime& brt = caller_rc->builtin_runtime[bs_idx];
	f.ip = brt.source_ip;
	if (!debug_hook_ && !reference_mode_ && !parallel_worker_) {
		script_value* slots = stack_.data() + f.window_base;
		const uint32_t op_base = caller_rc->operand_base;
		const uint32_t f_size = caller_rc->frame_size;
		const uint8_t ret_dst = bs.ret_dst;
		const uint8_t recv_reg = bs.recv_reg;
		auto clear_pos = [&](uint8_t r) JAI_FORCEINLINE_LAMBDA {   // in line in the two landings below: each call of this helper made three more
			if (r >= op_base && r < f_size) {
				script_value& v = slots[r];
				if (value_stack::dtor_elidable(v)) [[likely]] {
				} else if (v.unchecked_drop_if_shared()) {   // the receiver's copy of a held array
				} else {
					reg_clear_value(v);
					slots = stack_.data() + f.window_base;
				}
			}
		};
		auto land_word = [&](int64_t bits, uint64_t hdr) {
			if (bs.argc == 2) {
				clear_pos(static_cast<uint8_t>(arg_reg + 1));
				if (is_unwinding_) { return; }
				clear_pos(arg_reg);
				if (is_unwinding_) { return; }
			} else if (bs.argc == 1) {
				clear_pos(arg_reg);
				if (is_unwinding_) { return; }
			}
			if (ret_dst == k_reg_none) {
				clear_pos(recv_reg);
				return;
			}
			if (ret_dst != recv_reg) {
				clear_pos(recv_reg);
				if (is_unwinding_) { return; }
			}
			script_value& d = slots[ret_dst];
			if (!value_stack::dtor_elidable(d)) {
				reg_clear_value(d);
				if (is_unwinding_) { return; }
				slots = stack_.data() + f.window_base;
			}
			slots[ret_dst].unchecked_land_word(bits, hdr);
		};
		auto land_val = [&](script_value&& res) {
			if (bs.argc == 2) {
				clear_pos(static_cast<uint8_t>(arg_reg + 1));
				if (is_unwinding_) { return; }
				clear_pos(arg_reg);
				if (is_unwinding_) { return; }
			} else if (bs.argc == 1) {
				clear_pos(arg_reg);
				if (is_unwinding_) { return; }
			}
			clear_pos(recv_reg);
			if (is_unwinding_) { return; }
			if (ret_dst != k_reg_none) {
				if (value_stack::dtor_elidable(slots[ret_dst])) [[likely]] {
					script_value::unchecked_relocate(&slots[ret_dst], &res);
					res.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				} else {
					if (slots[ret_dst].holds_place()) [[unlikely]] { retire_elem_place_slot(slots[ret_dst]); }
					slots[ret_dst] = std::move(res);
				}
			} else if (!value_stack::dtor_elidable(res)) {
				f.ip = brt.source_ip;
				res = make_null();
			}
		};
		const script_value& raw_recv = slots[recv_reg];
		if (raw_recv.raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(raw_recv)) {
			const script_value& recv = raw_recv.deref_elements();
			const size_t kind = recv.raw_storage_index();
			const uint8_t kb = kind == script_value::TYPEID_ARRAY ? 2u
			                 : kind == script_value::TYPEID_STRING ? 1u
			                 : kind == script_value::TYPEID_MAP ? 4u : 0u;
			if (brt.valid_kinds & kb) {
				uint8_t iop = brt.inline_op;
				if (iop == 4 && kind == script_value::TYPEID_MAP) { iop = 9; }
				const uint64_t int_hdr = word_of_kind_[script_value::TYPEID_INT];
				const uint64_t float_hdr = word_of_kind_[script_value::TYPEID_FLOAT];
				const uint64_t bool_hdr = word_of_kind_[script_value::TYPEID_BOOL];
				if (iop == 11 && kind == script_value::TYPEID_ARRAY) {
					script_array* const node = const_cast<script_value&>(recv).unchecked_get_array_storage().get();
					if (node && !node->empty()) {
						if (!node->live_elem_refs) {
							const auto ak = node->kind();
							if (ak == script_array::kind_t::i64) { const int64_t b = node->ints().back(); node->ints().pop_back(); land_word(b, int_hdr); return {}; }
							if (ak == script_array::kind_t::f64) { const int64_t b = std::bit_cast<int64_t>(node->floats().back()); node->floats().pop_back(); land_word(b, float_hdr); return {}; }
							if (ak == script_array::kind_t::b8) { const int64_t b = node->bytes().back() ? 1 : 0; node->bytes().pop_back(); land_word(b, bool_hdr); return {}; }
							if (ak == script_array::kind_t::c8) { const int64_t b = static_cast<int64_t>(static_cast<char>(node->bytes().back())); node->bytes().pop_back(); land_word(b, word_of_kind_[script_value::TYPEID_CHAR]); return {}; }
						}
						script_value res = make_null();
						if (node->is_inline() && !node->inline_watched()) {
							if (node->live_elem_refs) [[unlikely]] { node->views_removed_from(node->size() - 1); }
							res = node->inline_pop_value(engine_);
						} else {
							res = node->get(node->size() - 1, engine_);
							if (node->live_elem_refs) [[unlikely]] { node->views_removed_from(node->size() - 1); }
							node->pop_back();
						}
						land_val(std::move(res));
						return {};
					}
				} else if (iop == 1 || iop == 2) {
					const size_t count = kind == script_value::TYPEID_ARRAY ? recv.unchecked_array_node()->size()
					                   : kind == script_value::TYPEID_STRING ? recv.unchecked_as_string().size()
					                   : recv.unchecked_as_map().size();
					land_word(iop == 1 ? static_cast<int64_t>(count) : (count == 0 ? 1 : 0), iop == 1 ? int_hdr : bool_hdr);
					return {};
				} else if ((iop == 15 || iop == 16) && kind == script_value::TYPEID_ARRAY) {
					const script_array* const node = recv.unchecked_array_node();
					if (node && !node->empty()) {
						const size_t idx = iop == 15 ? node->size() - 1 : 0;
						const auto ak = node->kind();
						if (ak == script_array::kind_t::i64) { land_word(node->ints()[idx], int_hdr); return {}; }
						if (ak == script_array::kind_t::f64) { land_word(std::bit_cast<int64_t>(node->floats()[idx]), float_hdr); return {}; }
						if (ak == script_array::kind_t::b8) { land_word(node->bytes()[idx] ? 1 : 0, bool_hdr); return {}; }
						if (ak == script_array::kind_t::c8) { land_word(static_cast<int64_t>(static_cast<char>(node->bytes()[idx])), word_of_kind_[script_value::TYPEID_CHAR]); return {}; }
						if (ak == script_array::kind_t::u8) { land_word(static_cast<int64_t>(node->bytes()[idx]), int_hdr); return {}; }
						if (ak == script_array::kind_t::i8) { land_word(static_cast<int64_t>(static_cast<int8_t>(node->bytes()[idx])), int_hdr); return {}; }
						if (ak == script_array::kind_t::str) { land_val(script_value(node->strs()[idx], engine_)); return {}; }
						if (ak == script_array::kind_t::hetero) {
							const script_value& elem = node->values()[idx];
							const size_t ek = elem.raw_storage_index();
							if (ek != script_value::TYPEID_OBJECT && ek != script_value::TYPEID_ARRAY &&
							    ek != script_value::TYPEID_MAP && ek != script_value::TYPEID_REFERENCE) {
								if (elem.trivially_copies()) { land_word(elem.unchecked_payload_bits(), elem.header_word()); }
								else { land_val(script_value(elem)); }
								return {};
							}
						}
					}
				} else if (iop == 17 && kind == script_value::TYPEID_ARRAY) {
					script_array* const node = const_cast<script_value&>(recv).unchecked_get_array_storage().get();
					if (node && node->kind() != script_array::kind_t::obj && node->kind() != script_array::kind_t::hetero) {
						if (node->live_elem_refs) [[unlikely]] { node->views_removed_from(0); }
						node->clear();
						land_word(0, 0);
						return {};
					}
				} else if ((iop == 9 || iop == 10) && kind == script_value::TYPEID_MAP) {
					const script_value& raw_key = slots[arg_reg];
					if ((raw_key.raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(raw_key)) &&
					    (iop == 9 || slots[arg_reg + 1].raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(slots[arg_reg + 1]))) {
						const script_map::value_type* found = nullptr;
						if (reg_map_entry(recv, raw_key.deref(), brt.receiver_rule, found)) {
							if (iop == 9) { land_word(found ? 1 : 0, bool_hdr); return {}; }
							const script_value& got = found ? found->second : slots[arg_reg + 1].deref();
							const size_t gk = got.raw_storage_index();
							if (gk != script_value::TYPEID_OBJECT && gk != script_value::TYPEID_ARRAY &&
							    gk != script_value::TYPEID_MAP && gk != script_value::TYPEID_REFERENCE) {
								if (got.trivially_copies()) { land_word(got.unchecked_payload_bits(), got.header_word()); }
								else { land_val(script_value(got)); }
								return {};
							}
						}
					}
				} else if (kind == script_value::TYPEID_STRING && ((iop >= 3 && iop <= 8) || iop == 12)) {
					const bool args_ok = (bs.argc == 0 || slots[arg_reg].raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(slots[arg_reg])) &&
					                     (bs.argc < 2 || slots[arg_reg + 1].raw_storage_index() != script_value::TYPEID_REFERENCE || lane_deref_silent(slots[arg_reg + 1]));
					if (args_ok) {
						std::optional<script_value> result;
						builtin_text_row(iop, recv, f.window_base + arg_reg, bs.argc, result);
						if (result) {
							land_val(std::move(*result));
							return {};
						}
					}
				}
			}
		}
	}
	const size_t recv_pos = caller_rc->operand_base + brt.recv_depth;
	const size_t base = f.window_base + recv_pos;
	if (bool called = false; brt.receiver_rule >= 1 && brt.receiver_rule <= 3) {
		const op_status st = reg_builtin_direct(f, caller_rc, bs_idx, arg_reg, called);
		if (called) { return st; }
	}
	if (bs.recv_reg != recv_pos) { stack_[base] = stack_[f.window_base + bs.recv_reg]; }
	if (bs.argc == 1 && arg_reg != recv_pos + 1) { stack_[base + 1] = stack_[f.window_base + arg_reg]; }
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = base; i < base + 1 + bs.argc; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = base + 1 + bs.argc;
	f.ip = brt.source_ip;
	const vm_instruction& ins = f.code->code[brt.source_ip];
	const op_status st = exec_call_builtin(f, ins);
	if (st == op_status::failed || is_unwinding_ || switch_to_) { return st; }
	reg_land_returned_call(f, brt.source_ip, brt.post_op, bs.ret_dst);
	return {};
}

void vm_backend::reg_sync(frame& f, const reg_insn* pc) noexcept {
	f.reg_pc = static_cast<uint32_t>(pc - f.reg->code.data());
	f.ip = f.reg->source_ips[f.reg_pc];
}

// the releases a case makes that may run script (a destructor)
JAI_NOINLINE void vm_backend::reg_clear_slot(script_value& v, frame& f, const reg_insn* pc) {
	if (v.raw_storage_index() == script_value::TYPEID_STRING) {   // its end runs nothing
		v = make_null();
		return;
	}
	reg_sync(f, pc);
	const bool ends_nothing = v.holds_place() && v.place_record()->ends_nothing();
	if (v.holds_place()) [[unlikely]] { retire_elem_place_slot(v); }
	v = make_null();
	if (!ends_nothing) { reg_clear_held(f); }
}

// The field read off the reference at position `from`, which the read lets go first: R[to], a local, keeps its value where a destructor raises
JAI_NOINLINE void vm_backend::reg_land_off(frame& f, const reg_insn* pc, uint8_t to, const script_value& field, uint8_t from) {
	script_value taken = make_null();
	script_value::unchecked_copy_over_trivial(&taken, field);
	reg_clear_slot(stack_[f.window_base + from], f, pc);
	if (!is_unwinding_) { stack_[f.window_base + to] = std::move(taken); }
}

// What ran may have moved or ended a container's cell: every register that keeps one names nothing, and its next read finds it again
JAI_NOINLINE void vm_backend::reg_clear_held(frame& f) noexcept {
	if (!f.reg) { return; }
	script_value* const held = stack_.data() + f.window_base + f.reg->held_base;
	for (size_t n = f.reg->held_from.size(); n-- > 0;) { held[n].unchecked_land_word(0, word_of_kind_[script_value::TYPEID_INT]); }
}

// The cell of the container register h keeps, found as its fetch finds it, with nothing run. nullptr: what is there is no array or string kept in a
// cell, and the fetch is its own word again
JAI_NOINLINE const script_value* vm_backend::reg_hold(frame& f, const reg_insn* pc) {
	const script_value* const cell = reg_hold(f, pc->b());
	if (!cell) { reg_unhold(*f.reg, static_cast<uint32_t>(pc - f.reg->code.data())); }
	return cell;
}

JAI_NOINLINE const script_value* vm_backend::reg_hold(frame& f, uint8_t h) {
	assert(h - f.reg->held_base < f.reg->held_from.size() && "an inlined leaf's array: a hooked loop takes the leaf's twin at its entry");
	script_value* const slots = stack_.data() + f.window_base;
	const reg_insn from = f.reg->held_from[h - f.reg->held_base];
	const script_value* cell = nullptr;
	if (from.op() == reg_op::r_this_index) { cell = frame_this_field(f, from.b() + 1u); }
	else if (from.op() == reg_op::r_name_index) { cell = reg_name_value(f, f.reg->name_rows[from.bx()]); }
	else {
		const script_value& kept = slots[from.b()];
		cell = kept.raw_storage_index() != script_value::TYPEID_REFERENCE ? &kept : detail::ref_declared_type(kept) ? nullptr : reg_detail::kept_referent(kept);
	}
	if (!cell || !reg_detail::subscripted(*cell)) { return nullptr; }
	slots[h].unchecked_land_word(reinterpret_cast<int64_t>(cell), word_of_kind_[script_value::TYPEID_INT]);
	return cell;
}

JAI_NOINLINE void vm_backend::reg_unhold(const reg_chunk& code, uint32_t pc) noexcept {
	for (const auto& [at, fetch] : code.held_words) {
		if (at == pc) { detail::shared_word_release(const_cast<uint32_t&>(code.code[pc].raw), fetch.raw); }
	}
}

// The name's variable was just found: the register that keeps it finds it by the same answer, and the fetches given back before that keep it again
JAI_NOINLINE void vm_backend::reg_hold_name(frame& f, uint16_t row_idx) noexcept {
	reg_chunk& code = warm_sites(f);
	const reg_name_row found = code.name_rows[row_idx];
	for (size_t h = 0; h < code.held_from.size(); ++h) {
		if (code.held_from[h].op() != reg_op::r_name_index) { continue; }
		reg_name_row& kept = code.name_rows[code.held_from[h].bx()];
		if (kept.symbol_id != found.symbol_id) { continue; }
		kept.flags = found.flags;
		kept.kept = found.kept;
		if (found.flags == k_name_field) { kept.type_index = found.type_index; }
		for (const auto& [at, fetch] : code.held_words) {
			if ((fetch.op() != reg_op::r_name_index && fetch.op() != reg_op::r_name_index_s) || code.name_rows[fetch.bx()].symbol_id != found.symbol_id) { continue; }
			const reg_insn keeps = reg_insn::abc(fetch.op() == reg_op::r_name_index_s ? reg_op::r_held_index_s : reg_op::r_held_index, fetch.a(), static_cast<uint8_t>(code.held_base + h));
			detail::shared_word_release(code.code[at].raw, keeps.raw);
		}
	}
}

// JAI_REG_RELEASE_POS over three registers in turn, off the loop: what each holds where it is an operand position (k_reg_none is none)
JAI_NOINLINE void vm_backend::reg_release_positions(frame& f, const reg_insn* pc, uint8_t first, uint8_t second, uint8_t third) {
	for (const uint8_t r : { first, second, third }) {
		if (r < f.operand_base || r >= f.reg->frame_size) { continue; }
		script_value& held = stack_[f.window_base + r];
		if (value_stack::dtor_elidable(held)) { continue; }
		reg_clear_slot(held, f, pc);
		if (is_unwinding_) [[unlikely]] { return; }
	}
}

JAI_NOINLINE void vm_backend::reg_assign_slot(script_value& d, const script_value& val, frame& f, const reg_insn* pc) {
	if (d.raw_storage_index() == script_value::TYPEID_STRING) {
		d = val;
		return;
	}
	reg_sync(f, pc);
	const bool ends_nothing = d.holds_place() && d.place_record()->ends_nothing();
	if (d.holds_place()) [[unlikely]] { retire_elem_place_slot(d); }
	d = val;
	if (!ends_nothing) { reg_clear_held(f); }
}

JAI_NOINLINE void vm_backend::reg_take_slot(script_value& d, script_value& val, frame& f, const reg_insn* pc) {
	if (d.raw_storage_index() == script_value::TYPEID_STRING) {
		d = std::move(val);
		return;
	}
	reg_sync(f, pc);
	const bool ends_nothing = d.holds_place() && d.place_record()->ends_nothing();
	if (d.holds_place()) [[unlikely]] { retire_elem_place_slot(d); }
	d = std::move(val);
	if (!ends_nothing) { reg_clear_held(f); }
}

// The slot at pos names arr[index] by a place, whatever the array keeps for its elements: the slot is empty, or names another element by a place of its
// own. false: nothing touched, and a holder is the reference, the one the slot has where it can move
bool vm_backend::reg_bind_element(size_t pos, const script_array* arr, size_t index, type_info* element_type) {
	script_value& slot = stack_.slots[pos];
	script_value::reference_place* const own = slot.holds_place() && slot.place_record()->is_element() && slot.place_record()->elem_pos == pos ? slot.place_record() : nullptr;
	if (!own && !value_stack::dtor_elidable(slot)) {
		if (pos < places_.minted_elem_top) { place_record_at(pos).elem_minted.reset(); }   // a mint left the record a share of the slot's holder, which moves only where nothing shares it
		return false;
	}
	if (arr->inline_watched() || element_binding_missed()) { return false; }
	if (own && own->elem_array == arr && own->elem_declared == element_type) {
		point_elem_place(*own, *arr, index);
		return true;
	}
	strong_ptr<script_array> pin = detail::strong_from_object(const_cast<script_array*>(arr));
	if (!pin) { return false; }
	type_info* const stamp = script_value::element_reference_type(*arr, index, *engine_);
	const strong_ptr<script_array> left = own ? value_stack::take_elem_place(*own) : strong_ptr<script_array>();   // the array named before, let go of last
	bind_elem_place_at(pos, pin.release(), index, element_type, stamp, slot, /*bound_now*/ true);
	return true;
}

// `T& x = m[k]` as reg_rename_element has `T& x = a[i]`
bool vm_backend::reg_rename_entry(const frame& f, const reg_insn* pc, const script_value* lent, const script_value& cont) noexcept {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t slot = pc[1].a() & 0x7Fu, b = pc->b(), base = static_cast<uint8_t>(f.operand_base);
	script_value& read = slots[b];
	script_value& key = slots[pc->c()];
	script_value::reference_place& own = *slots[slot].place_record();
	const vm_instruction& decl = f.code->code[f.reg->source_ips[pc + 1 - f.reg->code.data()]];
	const type_info* const map_type = cont.type_info_raw();
	if (own.entry_map != &cont.unchecked_as_map() || own.elem_pos != f.window_base + slot || own.elem_decl_code != f.code || own.elem_decl_node != decl.a || decl.op != opcode::op_decl_ref_value ||
	    own.elem_declared != (map_type ? map_type->value_type().get() : nullptr) || detail::ref_declared_type(lent ? *lent : read) || element_binding_missed()) { return false; }
	const script_map::value_type* const hit = reg_entry(*own.entry_map, key);
	if (!hit || hit->second.raw_storage_index() == script_value::TYPEID_REFERENCE) { return false; }
	if (!lent && b >= base && !value_stack::dtor_elidable(read) && (&cont != &read || !drop_map_if_shared(read))) { return false; }   // the map's handle at its position
	if (pc->c() >= base && !value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { key = make_null(); }   // a text
	own.entry = &hit->second;
	slots[slot].set_type_info(type_info_ptr{detail::engine_access::get_type_info_reference(*engine_, hit->second.type_info_raw())});
	return true;
}

// Whether a place moves from an element of `left` to one of `array` with the name's stamp and what its declaration judged as they are: both keep their
// elements alike, and `left` has an owner besides its references, so nothing ends
static bool elem_place_moves(script_array* left, const script_array& array) noexcept {
	const script_array::kind_t kind = array.kind();
	return left && left->kind() == kind && kind != script_array::kind_t::hetero && left->is_inline() == array.is_inline() && (kind != script_array::kind_t::obj || (array.is_inline() && left->inline_tag() == array.inline_tag())) &&
	       !array.inline_watched() && detail::cb_from_object(left)->strong_count > left->live_elem_refs;
}

// `T& x = a[i]` whose name still names the element the declaration bound last, of that array or of one like it: it names another, in place of the read and of
// the declaration behind it, whose word (reg_insn::names_element) names the slot. false: nothing touched, reg_element_read does it
JAI_NOINLINE bool vm_backend::reg_rename_element(const frame& f, const reg_insn* pc, const script_value* lent) noexcept {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t slot = pc[1].a() & 0x7Fu;
	const script_value& held = slots[slot];
	const script_value& at = slots[pc->c()];
	script_value& read = slots[pc->b()];
	const script_value* cont = lent ? lent : &read;
	if (!held.holds_place()) { return false; }
	if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
	if (!cont) { return false; }
	if (cont->raw_storage_index() != script_value::TYPEID_ARRAY) { return cont->raw_storage_index() == script_value::TYPEID_MAP && reg_rename_entry(f, pc, lent, *cont); }
	if (at.raw_storage_index() != script_value::TYPEID_INT) { return false; }
	const script_array& array = *cont->unchecked_array_node();
	const size_t index = static_cast<size_t>(at.unchecked_int_payload());
	script_value::reference_place& own = *held.place_record();
	const vm_instruction& decl = f.code->code[f.reg->source_ips[pc + 1 - f.reg->code.data()]];
	const type_info* const array_type = cont->type_info_raw();
	const bool moves = own.elem_array != &array;
	if ((moves ? !own.elem_bound || !elem_place_moves(own.elem_array, array) : own.elem_version != array.elem_version) || index >= array.size_inline() || own.elem_pos != f.window_base + slot ||
	    own.elem_decl_code != f.code || own.elem_decl_node != decl.a || decl.op != opcode::op_decl_ref_value ||
	    own.elem_declared != (array_type && !array_type->type_params.empty() ? array_type->type_params[0].get() : nullptr) || element_binding_missed()) { return false; }
	if (!lent && pc->b() >= f.operand_base && !value_stack::dtor_elidable(read) && !read.unchecked_drop_if_shared()) { return false; }
	if (moves) {
		script_array* const left = std::exchange(own.elem_array, const_cast<script_array*>(&array));
		detail::cb_from_object(own.elem_array)->add_strong();
		own.elem_bound = false;
		bind_elem_place(own);
		point_elem_place(own, array, index);
		left->drop_elem_ref();
		--left->elem_places;
		detail::cb_from_object(left)->drop_strong();
		return true;
	}
	own.elem_index = index;
	own.elem_cells = array.is_inline() ? const_cast<script_array&>(array).inline_element(index) : nullptr;
	return true;
}

JAI_NOINLINE bool vm_backend::reg_bind_elem_decl(frame& f, const vm_instruction& decl_ins, const script_array* arr, size_t index, type_info* element_type) {
	if (!f.window_backed || reference_mode_ || !engine_) [[unlikely]] {
		return false;
	}
	const auto* const decl = static_cast<const variable_decl*>(f.code->nodes[decl_ins.a].get());
	if (decl->slot_index >= f.window_live) [[unlikely]] { return false; }
	const size_t pos = f.slots_at() + decl->slot_index;
	type_info* const referent = decl->type && !decl->type->type_params.empty() ? decl->type->type_params[0].get() : nullptr;
	const bool other = referent && element_type != referent;
	const bool by_class = other && (decl_ins.c & 2) && referent->base_type == script_value_type::jai_object_type;   // B& over an array<D>: D's own type is what a store asks
	if (!detail::element_declaration_settled(referent, decl_ins.c, *arr, element_type) || ((decl_ins.c & 1) && other && !by_class) ||
	    !reg_bind_element(pos, arr, index, element_type)) { return false; }
	script_value::reference_place* const rec = stack_.slots[pos].place_record();
	rec->elem_decl_code = f.code;
	rec->elem_decl_node = decl_ins.a;
	return true;
}

JAI_NOINLINE bool vm_backend::reg_bind_elem_operand(frame& f, const reg_insn* pc, uint8_t a, uint8_t b, uint8_t c, bool lent, const script_array* arr, size_t eidx, type_info* element_type) {
	if (arr->inline_watched() || reference_mode_) [[unlikely]] {
		return false;
	}
	const uint32_t op_base = f.reg->operand_base;
	script_value* slots = stack_.data() + f.window_base;
	if (!lent && b >= op_base && (slots[b].raw_storage_index() != script_value::TYPEID_ARRAY || slots[b].unchecked_array_count() < 2)) [[unlikely]] {
		return false;
	}
	type_info* const ref_stamp = script_value::element_reference_type(*arr, eidx, *engine_);
	strong_ptr<script_array> pin = detail::strong_from_object(const_cast<script_array*>(arr));
	auto release_pos = [&](uint8_t r) {
		if (r >= op_base) {
			script_value& v = slots[r];
			if (value_stack::dtor_elidable(v)) [[likely]] {
			} else if (v.unchecked_drop_if_shared()) {
			} else {
				reg_clear_slot(v, f, pc);
				slots = stack_.data() + f.window_base;
			}
		}
	};
	if (!lent && b != a) { release_pos(b); if (is_unwinding_) [[unlikely]] { return true; } }
	if (c != a && (lent || c != b)) { release_pos(c); if (is_unwinding_) [[unlikely]] { return true; } }
	script_value& dst_slot = slots[a];
	if (!value_stack::dtor_elidable(dst_slot)) {
		if (dst_slot.unchecked_drop_if_shared()) [[likely]] {
		} else {
			reg_clear_slot(dst_slot, f, pc);
			if (is_unwinding_) [[unlikely]] { return true; }
			slots = stack_.data() + f.window_base;
		}
	}
	bind_elem_place_at(f.window_base + a, pin.release(), eidx, element_type, ref_stamp, slots[a]);
	return true;
}

JAI_FORCEINLINE vm_backend::named_handle vm_backend::handle_of(const script_value& handle) const noexcept {
	if (handle.raw_storage_index() != script_value::TYPEID_OBJECT || !worker_may_count(handle)) { return {}; }
	return { handle.type_info_raw(), handle.unchecked_object_handle().get() };
}

JAI_FORCEINLINE vm_backend::named_handle vm_backend::handle_of_element(const script_array& array, size_t index) const noexcept {
	if (array.kind() == script_array::kind_t::obj) {
		if (array.is_inline() || index >= array.boxed_objs().size()) { return {}; }
		const auto& slot = array.boxed_objs()[index];
		return { slot.tag.get(), slot.handle.get() };
	}
	const script_value* const handle = reg_detail::kept_element(array, index);
	return handle ? handle_of(*handle) : named_handle{};
}

// The handle a reference stands for, kept by something besides the reference. None: argument_names_object decides
vm_backend::named_handle vm_backend::handle_behind(const script_value& reference) const noexcept {
	named_handle result;   // the one it hands back, as object_for_row's
	if (!worker_may_count(reference)) { return result; }
	size_t index = 0;
	if (const script_array* const node = reference.named_element(index)) {
		if (detail::cb_from_object(const_cast<script_array*>(node))->get_strong_count() < 2) { return result; }
		result = handle_of_element(*node, index);
	} else {
		if (const auto* const holder = reference.holds_place() ? nullptr : reference.get_reference_holder();
		    holder && (holder->property || holder->argument_source || made_for_argument(*holder) || (holder->has_cell && reference.held_reference().use_count() == 1))) { return result; }
		if (reference.holds_place() && reference.place_record()->entry && detail::cb_from_object(reference.place_record()->entry_map)->get_strong_count() < 2) { return result; }
		if (const script_value* const handle = reg_detail::kept_elsewhere(reference)) { result = handle_of(*handle); }
	}
	const type_info* const declared = detail::ref_declared_type(reference);
	if (declared && declared != result.type) { result = {}; }
	return result;
}

// The object a T& row names through the handle an argument's reference stands for, as the row's last bind did (row_names_object)
script_value::object_holder* vm_backend::row_object(const chunk::plan_table& table, size_t k, const script_value& argument) const noexcept {
	if (!table.place_elem_cd[k]) { return nullptr; }
	const named_handle handle = handle_behind(argument);
	return row_names_object(table, k, handle.type, handle.object) ? handle.object : nullptr;
}

// The same for a value the caller keeps, and for an element of an array it keeps
script_value::object_holder* vm_backend::row_handle_object(const chunk::plan_table& table, size_t k, const script_value& value) const noexcept {
	const named_handle handle = handle_of(value);
	return row_names_object(table, k, handle.type, handle.object) ? handle.object : nullptr;
}

script_value::object_holder* vm_backend::row_element_object(const chunk::plan_table& table, size_t k, const script_array& array, size_t index) const noexcept {
	const named_handle handle = handle_of_element(array, index);
	return row_names_object(table, k, handle.type, handle.object) ? handle.object : nullptr;
}

JAI_NOINLINE bool vm_backend::reg_bind_place_args(const chunk::plan_table& table, const std::vector<parameter>& ps, const chunk& callee_body,
                                                  frame& caller, const call_site& site, size_t args_base, size_t argc) {
	if (argc != table.argc || (site.binding & table.asks)) {
		if (has_live_elem_places()) {
			for (size_t i = 0; i < argc; ++i) { if (stack_[args_base + i].holds_place()) { return false; } }
		}
		return bind_plain_references(ps, callee_body, caller, site, args_base, argc, &table);
	}
	script_value* args = stack_.data() + args_base;
	uint32_t holder_ref_mask = 0;
	uint32_t local_place_mask = 0;
	uint32_t object_mask = 0;
	script_value::object_holder* objects[chunk::plan_table::k_parameters];
	// local_takes_place's, past the local's own word, and a site that names every argument's slot and symbol
	const bool locals_place = caller.window_backed && !reference_mode_ && site.arg_slots.size() >= argc && site.arg_symbols.size() >= argc;
	size_t i = 0;   // the parameters ahead of it take their arguments
	for (; i < argc; ++i) {
		if (table.kind[i] != chunk::plan_table::k_place) {
			const uint64_t held = args[i].header_word();
			if (held != table.word[i] && held != table.bare[i] &&
			    !plan_row_takes(table, i, args[i]) &&
			    !reg_detail::function_row_takes(table, i, args[i], engine_, !parallel_worker_)) {
				break;
			}
			continue;
		}
		const script_value& a = args[i];
		if (a.raw_storage_index() != script_value::TYPEID_REFERENCE) {
			// the caller's plain local under the word the row last placed one under (bind_plain_references' remembered row): a class
			// referent's instance is the row's class
			if (!locals_place || site.arg_symbols[i] == UINT64_MAX || site.arg_slots[i] >= caller.window_live) {
				break;
			}
			const script_value& local = stack_[caller.slots_at() + site.arg_slots[i]];
			const bool refers = local.raw_storage_index() == script_value::TYPEID_REFERENCE;
			if (script_value::object_holder* const object = refers ? row_object(table, i, local) : row_handle_object(table, i, local);
			    object && a.raw_storage_index() == script_value::TYPEID_OBJECT && a.unchecked_object_handle().get() == object) {   // the value read is still the handle there
				objects[i] = object;
				object_mask |= 1u << i;
				continue;
			}
			if (refers) {   // the caller's own reference, handed on in place of the value its name's load read
				if (local.holds_place() && (value_stack::dtor_elidable(a) || args[i].unchecked_drop_if_shared())) {
					script_value::pass_place_on(args[i], local);
					if (bind_row_element(table, i, args[i]) || bind_row_entry(table, i, args[i]) || row_hands_object_on(table, i, args[i])) { continue; }
				}
				break;
			}
			if (!row_places(table, i, local) || (caller.reg && caller.reg->observed() && holds_observed(caller, local))) {
				break;
			}
			local_place_mask |= 1u << i;
			continue;
		}
		const bool names_storage = (i < site.arg_lvalue_nodes.size() && site.arg_lvalue_nodes[i] != k_invalid_u32) || i >= site.arg_symbols.size() || site.arg_symbols[i] == UINT64_MAX;
		if (names_storage && (bind_row_element(table, i, args[i]) || bind_row_entry(table, i, args[i]))) { continue; }
		if (script_value::object_holder* const object = names_storage ? row_object(table, i, a) : nullptr) {
			objects[i] = object;
			object_mask |= 1u << i;
			continue;
		}
		if (a.holds_place()) {
			if (!names_storage || !bind_plain_reference(ps[i], callee_body, caller, site, args_base, i, table)) {
				break;
			}
			args = stack_.data() + args_base;
			continue;
		}
		const auto* holder = a.get_reference_holder();
		if (!holder || holder->argument_source || !names_storage ||
		    detail::binds_handle_object(table.tag[i], a) ||
		    (table.tag[i] && !detail::reference_binding_admits(table.tag[i], a, engine_))) {
			break;
		}
		args = stack_.data() + args_base;   // a host's getter may have moved the stack
		holder_ref_mask |= 1u << i;
	}
	if (i == argc) [[likely]] {
		for (i = 0; i < argc; ++i) {   // by position: a value that ends here may run a destructor, whose script may move the stack
			if (object_mask & (1u << i)) {
				script_value& a = stack_[args_base + i];   // what it holds has another owner: a count given back
				if (!a.holds_place() && !a.unchecked_drop_if_shared()) { a = make_null(); }
				bind_row_object(table, i, stack_[args_base + i], objects[i], args_base + i);
			} else if (local_place_mask & (1u << i)) {
				script_value& a = stack_[args_base + i];   // the local's value, which the local keeps: a count given back
				a.unchecked_drop_if_shared();
				bind_local_place_as(a, stack_[caller.slots_at() + site.arg_slots[i]], args_base + i, table.place_tag[i]);
			} else if (holder_ref_mask & (1u << i)) {
				script_value& a = stack_[args_base + i];
				script_value::bind_view(a);
				if (type_info* declared = slot_declared_ref(callee_body, ps[i].slot_index)) {
					detail::ref_declare(a, declared, engine_);
				}
			}
		}
		return !is_unwinding_;   // as bind_plain_references answers
	}
	if (bind_plain_references(ps, callee_body, caller, site, args_base, argc, &table)) { return true; }
	take_back_references(ps, callee_body, args_base, i);
	return false;
}

// The storage of a variable others share, which holds the reference they share; null: no such variable, or its name row is stale
JAI_FORCEINLINE const script_value* vm_backend::reg_shared_variable(const frame& f, const reg_place_arg& row, const script_value& held) const noexcept {
	const script_value* const variable = row.name == reg_place_arg::k_no_name ? &held : reg_row_cell(f, f.reg->name_rows[row.name]);
	return variable && variable->raw_storage_index() == script_value::TYPEID_REFERENCE && !variable->holds_place() && variable->get_reference_holder() &&
	       variable->get_reference_holder()->plain_cell() ? variable : nullptr;
}

// The object such an argument names: the one of the handle the local holds, or its reference stands for, where both are of the last bind's types
script_value::object_holder* vm_backend::reg_named_object(const reg_place_arg& row, const script_value& slot) const noexcept {
	const named_handle handle = slot.raw_storage_index() == script_value::TYPEID_REFERENCE ? handle_behind(slot) : handle_of(slot);
	return handle.object && reinterpret_cast<uintptr_t>(handle.type) == row.held && handle.object->is_instance() && handle.object->unchecked_instance()->get_class_definition() == row.cd
	       ? handle.object : nullptr;
}

// Whether the place a local holds over an element or an object is handed on as the last bind handed one on
bool vm_backend::reg_hands_on(const reg_place_arg& row, const script_value& slot) const noexcept {
	if (slot.header_word() != row.shared || !slot.holds_place()) { return false; }
	const script_value::reference_place& place = *slot.place_record();
	if (reinterpret_cast<uintptr_t>(place.elem_declared) != row.held || place.local || place.instance || place.entry) { return false; }
	if (place.elem_array) { return place.elem_bound && class_of_place(place) == row.cd && (row.cd || element_as_declared(place)); }
	const script_value* const object = place.names_object() ? place.object() : nullptr;
	return object && row.cd && reg_detail::held_class(*object) == row.cd;
}

// PLACE_ARG's payload where the local is a reference, or a handle whose object the argument names: the reference counted, its place, the object's
JAI_NOINLINE int64_t vm_backend::reg_shared_argument(const frame& f, const reg_place_arg& row, const script_value& held, size_t position) noexcept {
	if (row.made == reg_place_arg::argument::handed_on) { return reg_hands_on(row, held) ? held.unchecked_payload_bits() : 0; }
	if (row.made == reg_place_arg::argument::object) {
		script_value::object_holder* const object = reg_named_object(row, held);
		if (!object) { return 0; }
		bind_object_place(stack_[position], object, reinterpret_cast<const type_info*>(static_cast<uintptr_t>(row.held))->element_type().get(), position, nullptr);
		return stack_[position].unchecked_payload_bits();
	}
	const script_value* const variable = reg_shared_variable(f, row, held);
	if (!variable || variable->header_word() != row.shared) { return 0; }
	const auto* const holder = variable->get_reference_holder();
	if (holder->cell()->header_word() != row.held || (row.cd && reg_detail::held_class(*holder->cell()) != row.cd)) { return 0; }
	detail::cb_from_object(const_cast<script_value*>(variable)->get_reference_holder())->add_strong();
	return variable->unchecked_payload_bits();
}

// PLACE_ARG's payload: the place the bind makes over the local, or the one the local (a T& parameter) holds over another such local, handed on.
// 0: the variable, its type or its object's class is not what the site's last bind placed
JAI_FORCEINLINE int64_t vm_backend::reg_argument_place(const frame& f, const reg_place_arg& row, script_value& held, size_t position) {
	if (row.shared) { return reg_shared_argument(f, row, held, position); }
	script_value* named = &held;
	if (held.header_word() == row.placed) {
		if (!held.holds_place() || !held.place_record()->local) { return 0; }
		named = held.place_record()->local;
	}
	if (named->header_word() != row.held || (row.cd && reg_detail::held_class(*named) != row.cd)) { return 0; }
	return named != &held ? held.unchecked_payload_bits() : static_cast<int64_t>(reinterpret_cast<uintptr_t>(&local_place_record(held, position)) | 1);
}

// An argument that shares a variable is the variable's value, as the load of its name gives it. One an object row converts stays: its constructor's T&
// binds the variable
JAI_NOINLINE void vm_backend::reg_shared_value(script_value& a, bool object_row) noexcept {
	const auto* const holder = a.get_reference_holder();
	if (!holder || !holder->plain_cell() || holder->argument_source || (object_row && (holder->cell()->raw_storage_index() != script_value::TYPEID_OBJECT || holder->cell()->is_shared_ptr_type()))) { return; }
	script_value read = *holder->cell();
	a = std::move(read);
}

// The same for a place over an element, an entry or a field that holds no object, array or map
JAI_NOINLINE void vm_backend::reg_placed_value(script_value& a) noexcept {
	script_value room = make_null();
	const script_value* const read = argument_read(a, room).value;
	if (!read || (parallel_worker_ && !read->trivially_copies())) { return; }   // a worker counts no outside value's owners
	const size_t held = read->raw_storage_index();
	if (held == script_value::TYPEID_REFERENCE || held == script_value::TYPEID_CPP_BOUND || held == script_value::TYPEID_ARRAY || held == script_value::TYPEID_MAP ||
	    (held == script_value::TYPEID_OBJECT && !read->is_shared_ptr_type())) { return; }
	script_value taken = *read;
	retire_elem_place_slot(a);
	a = std::move(taken);
}

// The same for one that hands its local's place on, or names the object of the local's handle
JAI_NOINLINE void vm_backend::reg_named_value(script_value& a, const script_value& slot) noexcept {
	retire_elem_place_slot(a);
	a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	if (slot.raw_storage_index() != script_value::TYPEID_REFERENCE) {
		script_value::unchecked_copy_over_trivial(&a, slot);
	} else if (!reg_detail::load_referent(a, slot, engine_, word_of_kind_)) {
		if (auto value = detail::ref_checked_deref(slot)) { a = std::move(value.value()); }
	}
}

// The site's PLACE_ARG words are the loads they stand for again, and what those ahead of the word at `ran` placed is the value the load gives, as
// nothing ran since
JAI_NOINLINE void vm_backend::reg_unplace_args(const reg_chunk& code, uint16_t cs_idx, size_t window_base, size_t ran) noexcept {
	reg_call_site& cs = const_cast<reg_call_site&>(code.call_sites[cs_idx]);
	assert(cs.placed && cs.placings);
	cs.placed_for = nullptr;
	cs.placed = false;
	--cs.placings;
	for (size_t at = cs.place_args; at < code.place_args.size() && code.place_args[at].site == cs_idx; ++at) {
		const reg_place_arg& row = code.place_args[at];
		if (code.code[row.pc].op() != reg_op::r_place_arg) { continue; }
		script_value& a = stack_[window_base + row.load.a()];
		if (row.pc < ran && a.holds_place() && a.place_record()->local) { script_value::unchecked_copy_over_trivial(&a, *a.place_record()->local); }
		else if (row.pc < ran && row.made >= reg_place_arg::argument::handed_on && a.holds_place()) { reg_named_value(a, stack_[window_base + row.local]); }
		else if (row.pc < ran && row.shared && a.raw_storage_index() == script_value::TYPEID_REFERENCE && !a.holds_place()) { reg_shared_value(a); }
		detail::shared_word_release(const_cast<uint32_t&>(code.code[row.pc].raw), row.load.raw);
	}
}

// What the bind made of a local that holds a place over an element or an object, or that names a handle, for the word to make again. False: another place
bool vm_backend::reg_place_named(reg_place_arg& row, const chunk::plan_table& table, size_t k, const script_value& slot, script_value& a) const noexcept {
	const bool handed_on = slot.unchecked_payload_bits() == a.unchecked_payload_bits();
	if (handed_on ? !bind_row_element(table, k, a) && !row_hands_object_on(table, k, a) : !a.place_record()->names_object() || !table.place_elem_cd[k]) { return false; }
	row.made = handed_on ? reg_place_arg::argument::handed_on : reg_place_arg::argument::object;
	row.shared = slot.header_word();
	row.placed = a.header_word();
	row.cd = table.place_elem_cd[k];
	row.held = reinterpret_cast<uintptr_t>(handed_on ? a.place_record()->elem_declared : table.place_elem_declared[k]);
	if (handed_on) { return reg_hands_on(row, slot); }
	const script_value* const object = a.place_record()->object();
	return object && reg_named_object(row, slot) == object->unchecked_object_handle().get() &&   // whose type the row's is, then, and no mark of a local's
	       table.place_elem_declared[k]->base_type == script_value_type::jai_shared_ptr_type;
}

// The bind made every T& argument a place, or the reference a variable shares: the words that load them make them so from here on, for this callee's
// table. False: an argument is neither, or its place is over a field or an entry, and the site stays as it is
bool vm_backend::reg_place_args(const frame& f, reg_chunk& code, uint16_t cs_idx, const chunk::plan_table& table, const chunk& callee_body, size_t args_base) noexcept {
	reg_call_site& cs = code.call_sites[cs_idx];
	size_t at = cs.place_args;
	uint32_t first = k_invalid_u32;   // the first word to place
	for (size_t k = 0; k < cs.argc; ++k) {
		const bool loaded = (cs.placed_args >> k) & 1u;
		if (table.kind[k] == chunk::plan_table::k_place) {
			script_value& a = stack_[args_base + k];
			if (!loaded || a.raw_storage_index() != script_value::TYPEID_REFERENCE) { return false; }
			reg_place_arg& row = code.place_args[at];
			const script_value& slot = stack_[f.window_base + row.local];
			const bool placed = a.holds_place();
			if (placed && !a.place_record()->local) {
				if (row.name != reg_place_arg::k_no_name || reference_mode_ || !reg_place_named(row, table, k, slot, a)) { return false; }
				first = (std::min)(first, row.pc);
				++at;
				continue;
			}
			const script_value* const variable = placed || !f.window_backed || reference_mode_ ? nullptr : reg_shared_variable(f, row, slot);
			if (placed ? row.name != reg_place_arg::k_no_name : !variable || variable->get_reference_holder() != a.get_reference_holder()) { return false; }
			const script_value& named = placed ? *a.place_record()->local : *variable->get_reference_holder()->cell();
			// one handed on keeps the stamp it came with: the row takes it where a new place over the local has the same
			if (placed && &named != &slot && (slot.header_word() != a.header_word() || !named.type_info_raw() || named.type_info_raw()->cached_reference_type != a.type_info_raw())) { return false; }
			if (!placed && named.raw_storage_index() == script_value::TYPEID_FUNCTION) { return false; }   // a function's name, which a later cell of the row may hold, is no lvalue
			row.made = placed ? reg_place_arg::argument::place : reg_place_arg::argument::shared;
			row.shared = placed ? 0 : variable->header_word();
			row.cd = class_referent(table.tag[k]) ? reg_detail::held_class(named) : nullptr;
			if (class_referent(table.tag[k]) && (!row.cd || !row.cd->is_script_class() || row.cd->is_cpp_class() || row.cd->wrapped_object_has_layer(*named.unchecked_object_handle()->unchecked_instance()))) {
				row.cd = nullptr;
				return false;
			}
			row.held = named.header_word();
			row.placed = a.header_word();
			const type_info* const held = named.type_info_raw();
			if (&named != &slot && rows_own(callee_body) && held && !detail::var_slot(held) && held->cached_reference_type == a.type_info_raw()) {   // the bind of the caller's own local remembers itself
				remember_local_place(table, k, named, a);
			}
			first = (std::min)(first, row.pc);
		}
		at += loaded;
	}
	// a later argument, a T& or a name bound to a host's property, is read by its getter, which may have called back here: the call it is read for has loaded values
	for (size_t i = frames_.size(); i-- > 0;) {
		const frame& waiting = *frames_[i];
		if (&waiting != &f && waiting.reg == &code && waiting.reg_pc >= first && waiting.ip < code.call_runtime[cs_idx].call_ip) { return false; }
	}
	at = cs.place_args;
	for (size_t k = 0; k < cs.argc; ++k) {
		if (!((cs.placed_args >> k) & 1u)) { continue; }
		reg_place_arg& row = code.place_args[at];
		if (table.kind[k] == chunk::plan_table::k_place) {
			row.load = code.code[row.pc];
			assert(f.window_base + row.load.a() == args_base + k && row.load.op() != reg_op::r_place_arg);
			detail::shared_word_release(code.code[row.pc].raw, reg_insn::abx(reg_op::r_place_arg, row.load.a(), static_cast<uint16_t>(at)).raw);
		}
		++at;
	}
	cs.placed_for = &table;
	return cs.placed = true;
}

// The variable a T& argument names: the local its place is over, or the one others share. nullptr: an element, an entry or an object
static const script_value* argument_variable(const script_value& a) noexcept {
	if (a.holds_place()) { return a.place_record()->local; }
	const auto* const holder = a.get_reference_holder();
	return holder && holder->plain_cell() ? holder->cell() : nullptr;
}

// Whether the places the site's words made for another callee, and make from here on, are those this one's rows bind: an override's, whose parameters are its own
bool vm_backend::reg_places_serve(const chunk::plan_table& table, const reg_chunk& code, const reg_call_site& cs, script_value* args) noexcept {
	size_t at = cs.place_args;
	for (size_t k = 0; k < cs.argc; ++k) {
		const reg_place_arg* const row = (cs.placed_args >> k) & 1u ? &code.place_args[at++] : nullptr;
		if ((row && code.code[row->pc].op() == reg_op::r_place_arg) != (table.kind[k] == chunk::plan_table::k_place)) { return false; }
		if (table.kind[k] != chunk::plan_table::k_place) { continue; }
		script_value& a = args[k];
		if (a.raw_storage_index() != script_value::TYPEID_REFERENCE || (class_referent(table.tag[k]) && !row->cd)) { return false; }
		const script_value* const variable = argument_variable(a);
		if (variable ? !row_places(table, k, *variable) || a.type_info_raw() != table.place_tag[k] : !bind_row_element(table, k, a) && !row_hands_object_on(table, k, a)) { return false; }
		if (a.header_word() != row->placed) { return false; }   // an element's own stamp
	}
	return true;
}

// JAI_REG_BIND_ARGS for a callee with T& parameters, where the site's words may place them from here on or did so for another callee
JAI_NOINLINE bool vm_backend::reg_bind_site_args(const chunk::plan_table& table, const std::vector<parameter>& ps, const chunk& callee_body, frame& caller, const call_site& site,
                                                 size_t args_base, uint16_t cs_idx) {
	reg_chunk& code = warm_sites(caller);   // the bind may box a local, and the frame leaves the registers
	reg_call_site& cs = code.call_sites[cs_idx];
	if (cs.placed) {
		if (table.argc == cs.argc && !(site.binding & table.asks) && reg_places_serve(table, code, cs, stack_.data() + args_base)) {
			cs.placed_for = &table;
			return reg_table_binds_slow(table, stack_.data() + args_base, cs.argc, (site.binding & call_site::class_operand) != 0);
		}
		reg_unplace_args(code, cs_idx, caller.window_base, SIZE_MAX);
	}
	const bool bound = has_live_elem_places() || table.place_remembered ? reg_bind_place_args(table, ps, callee_body, caller, site, args_base, cs.argc)
	                                                                    : bind_plain_references(ps, callee_body, caller, site, args_base, cs.argc, &table);
	if (bound && cs.placings && !reg_place_args(caller, code, cs_idx, table, callee_body, args_base)) { --cs.placings; }
	return bound;
}

// the plan a construction of argc arguments enters its constructor by: the constructor's, or its form's where it leaves parameters out
JAI_NOINLINE const vm_backend::lean_entry_plan* vm_backend::reg_constructor_plan(const std::shared_ptr<script_class_definition>& cls, const std::shared_ptr<function_decl>& ctor,
                                                                              const std::shared_ptr<environment>& definition_env, size_t argc) {
	const std::shared_ptr<function_decl> entered = entered_declaration(ctor, argc, &ctor->location);
	if (!entered) { return nullptr; }
	const script_method_dispatch* dispatch = nullptr;
	try { dispatch = constructor_dispatch(cls, entered, definition_env).dispatch; } catch (...) { return nullptr; }
	(void)detail::return_conv_of(*entered);
	const lean_entry_plan* const plan = entry_plan_of_out_of_line(*dispatch, entered.get());
	return plan ? plan : plan_lean_entry(*dispatch, entered);
}

// what a site keeps for the class as it stands: a method's plan, its overload rows, or null
static const void* reg_method_kept(const reg_call_site& cs, const reg_call_runtime& rt, const class_definition* cd) noexcept {
	if (rt.kind != 3) { return nullptr; }
	const uint64_t epoch = cd->method_epoch();
	if (cs.cached_cd == cd) { return cs.cached_epoch == epoch ? rt.cached_plan : nullptr; }
	for (uint8_t i = 0; i < rt.poly_count; ++i) { if (rt.poly[i].cd == cd) { return rt.poly[i].epoch == epoch ? rt.poly[i].plan : nullptr; } }
	return nullptr;
}

// the plan a register call of argc arguments enters the method by, its form's where the call leaves parameters out; null where the bind or the
// plan needs the general call every time
const vm_backend::lean_entry_plan* vm_backend::reg_method_plan(const call_site& site, const script_method_dispatch& dispatch, const lean_entry_plan* plan, size_t argc, bool settled) {
	if (plan->backend == this && plan->decl && plan->decl->parameters.size() > argc) { plan = shorter_method_plan(dispatch, plan->decl, argc, settled); }
	if (!plan || plan->backend != this || plan->table.argc != argc || (plan->table.has_place && plan->decl->vm_lean_bind != 3) || !plan->definition_env ||
	    !enters_in_registers(*plan->body)) { return nullptr; }
	// the general operation refuses the operand, or gives a value the parameter may write
	if ((site.binding & call_site::class_operand) && plan->table.has_place && !plan->decl->parameters[0].is_const && operand_by_value(plan->table.tag[0])) { return nullptr; }
	return plan;
}

// The site's rows whose method of cls has the body take register calls from here on. afresh: the class is new to the site, which may have forgotten it
// for a layout that moved. false: none does
bool vm_backend::reg_ready_methods(const call_site& site, const script_method_dispatch& dispatch, const class_definition* cls, const chunk& callee_body, size_t argc, bool afresh) {
	bool result = false;
	for (overload_site_rows::row& row : site.overload_rows->rows) {
		if (row.cls != cls || row.cls_epoch != cls->method_epoch()) { continue; }   // an older row's plan went with its dispatcher
		if (afresh) { row.enters = nullptr; }
		if (row.enters) {
			result = true;
			continue;
		}
		if (!row.plan) { row.plan = plan_lean_entry(dispatch, row.decl); }
		const auto* plan = static_cast<const lean_entry_plan*>(row.plan);
		plan = plan && plan->body.get() == &callee_body && row.taken.size() == argc ? reg_method_plan(site, dispatch, plan, argc, /*settled=*/true) : nullptr;
		if (!plan) { continue; }
		ready_overload_row(row, plan->table, plan);
		row.binds = plan->member_class && member_layout_same_out_of_line(*plan->body, cls);
		result = true;
	}
	return result;
}

// A call of a method several overloads of which take the count: the plan its arguments take. Null: the general call resolves
JAI_NOINLINE const vm_backend::lean_entry_plan* vm_backend::reg_take_method(const call_site& site, const class_definition* cls, size_t args_base, size_t argc, bool& binds) {
	const overload_site_rows::row* const row = overload_row_for(site, nullptr, cls, stack_.data() + args_base, argc);
	if (!row) { return nullptr; }
	binds = row->binds;
	return static_cast<const lean_entry_plan*>(row->enters);
}

// A call entered the class's method, whose body is callee_body: its site keeps it, the first class in the site itself and the next ones in its
// table, unless the bind or the plan needs the general call every time or a class changed since classes_at
void vm_backend::reg_keep_method(frame& f, uint16_t cs_idx, uint8_t kind, const class_definition* cd, chunk* callee_body, uint64_t classes_at) {
	const call_site& site = f.code->call_sites[f.reg->call_runtime[cs_idx].site_idx];
	const size_t argc = f.reg->call_sites[cs_idx].argc;
	const uint64_t epoch = cd->method_epoch();
	const bool own = site.mic_cd == cd;
	const call_site::mic_entry* const row = own ? nullptr : mic_held_row(site, cd);
	if ((!own && !row) || (own ? site.mic_epoch : row->epoch) != epoch) { return; }
	const script_method_dispatch* const md = own ? site.mic_dispatch : row->dispatch;
	if (!md) { return; }
	if (layout_serial() != classes_at) { return; }
	reg_method_pic_entry kept{ cd, epoch, nullptr, nullptr, nullptr, md->cls.get(), own ? site.mic_field_free : row->field_free, false };
	const std::shared_ptr<function_decl>* decl = own ? &site.mic_resolved : &row->resolved;
	overload_site_rows* const overloads = kind == 3 && !*decl && sites_keep_rows(*f.code) ? site.overload_rows.get() : nullptr;
	if (overloads && overloads->epoch == *definition_epoch_ &&
	    std::any_of(overloads->rows.begin(), overloads->rows.end(), [cd, epoch](const overload_site_rows::row& r) { return r.cls == cd && r.cls_epoch == epoch; })) {
		const bool held = reg_method_kept(f.reg->call_sites[cs_idx], f.reg->call_runtime[cs_idx], cd) == overloads;
		if (!reg_ready_methods(site, *md, cd, *callee_body, argc, /*afresh=*/!held) || held) { return; }
		kept.plan = overloads;   // the arguments choose (reg_take_method)
	} else {
		const void* planned = own ? site.mic_plan : nullptr;
		if (row >= site.mic_poly && row < site.mic_poly + call_site::k_mic_poly) { planned = site.mic_poly_plan[row - site.mic_poly]; }
		const auto* plan = static_cast<const lean_entry_plan*>(planned);
		if (!plan) {
			if (!*decl) { decl = md->resolved_memo && md->resolved_memo_epoch == md->cls->method_epoch() && md->resolved_memo_argc == argc ? md->resolved_memo : nullptr; }
			plan = decl ? plan_lean_entry(*md, *decl) : nullptr;
		}
		plan = plan && plan->body.get() == callee_body ? reg_method_plan(site, *md, plan, argc, !site.overload.expired()) : nullptr;
		if (!plan) { return; }
		callee_body = plan->body.get();
		kept.reg = callee_body->reg_body.get();
		kept.body = callee_body;
		kept.plan = plan;
		kept.binds = plan->member_class && member_layout_same_out_of_line(*callee_body, cd);
	}
	reg_chunk& sites = warm_sites(f);
	reg_call_site& cs = sites.call_sites[cs_idx];
	reg_call_runtime& rt = sites.call_runtime[cs_idx];
	if (rt.kind != kind || !cs.cached_cd || cs.cached_cd == cd) {
		cs.cached_cd = cd;
		cs.cached_epoch = epoch;
		cs.cached_reg = kept.reg;
		cs.cached_fn = nullptr;
		rt.kind = kind;
		rt.field_free = kept.field_free;
		rt.binds = kept.binds;
		rt.cached_body = kept.body;
		rt.cached_plan = kept.plan;
		rt.cached_level = kept.level;
		rt.cached_identity = nullptr;
		return;
	}
	uint8_t slot = 0;
	while (slot < rt.poly_count && rt.poly[slot].cd != cd) { ++slot; }
	if (slot == reg_call_runtime::k_max_poly) { return; }
	rt.poly[slot] = kept;
	if (slot == rt.poly_count) { ++rt.poly_count; }
}

// the cell a named callee's probe just answered from: the name's lookup row, a `::name`'s program binding or a qualified name's row
script_value* vm_backend::reg_callee_cell(frame& f, const call_site& site, uint32_t probe_ip) {
	const environment* const stood = environment_.get();
	const uint64_t epoch = env_symbolizer_->env_epoch();
	if (site.callee.load_flags & load_flag_global_only) { return site.program_binding_epoch == epoch ? const_cast<script_value*>(site.program_binding) : nullptr; }
	if (site.callee.namespace_cell == k_invalid_u32) {
		const env_lookup_cache_entry* const e = parallel_worker_ ? worker_armed_entry(f, probe_ip * 3)
			: probe_ip * 3 < f.code->env_lookup_cache.size() ? &f.code->env_lookup_cache[probe_ip * 3] : nullptr;
		return e && e->fast_env == stood && e->fast_serial == epoch ? e->fast_ptr : nullptr;
	}
	const chunk::namespace_cell& row = f.code->namespace_cells[site.callee.namespace_cell];
	if (row.cell && !parallel_worker_) { return const_cast<script_value*>(row.cell); }
	const class_definition* const own = f.code->member_class ? f.code->member_class : f.code->access_class;
	return row.binding && row.binding_env == stood && row.binding_epoch == epoch && row.binding_definitions == *definition_epoch_ &&
	       (!row.granted || row.granted == own) ? const_cast<script_value*>(row.callee) : nullptr;
}

// A direct site's row (kind 1, 4) stands: its callee's name still finds the cell it was kept from, and that holds the function the site pins
JAI_FORCEINLINE bool vm_backend::reg_callee_stands(const frame& f, const reg_call_runtime& rt) const noexcept {
	const script_value* const cell = kept_cell(f, rt.callee, *environment_);
	assert((!cell || (f.code->call_sites[rt.site_idx].callee.load_flags & (load_flag_global_only | load_flag_namespace_cell)) ||
	        cell == environment_->walked_cell(f.code->symbols[f.code->call_sites[rt.site_idx].callee.symbol])) && "a call's row holds another cell than its callee's name");
	assert((!cell || !parallel_worker_ || const_cast<vm_backend*>(this)->reg_called(f, f.code->call_sites[rt.site_idx]).identity == rt.cached_identity) &&
	       "a worker's row compares the address of a function its site does not hold, which another function may have by now");
	return cell && cell->raw_storage_index() == script_value::TYPEID_FUNCTION && &cell->unchecked_as_function() == rt.cached_identity;
}

// The member of the overload set a site's call entered, whose body is callee_body; null: no row of the site's holds it
static const script_defined_function* overload_member_entered(const call_site& site, const script_function* set, const chunk& body) {
	const overload_site_rows* const kept = site.overload_rows.get();
	if (!kept || kept->set.get() != set) { return nullptr; }
	const auto row = std::find_if(kept->rows.begin(), kept->rows.end(), [&body](const overload_site_rows::row& r) { return r.fn && r.fn->backend_body_cache.get() == &body; });
	return row != kept->rows.end() ? row->fn : nullptr;
}

// An overload set's call: the member its arguments take is the site's callee from here on, entered as a lone function is. probed: its probe's tag, then
// what one of the member's own would say. false: the general call selects
JAI_NOINLINE bool vm_backend::reg_take_overload(frame& f, uint16_t cs_idx, size_t args_base, uint64_t& probed) {
	const reg_call_runtime& rt = f.reg->call_runtime[cs_idx];
	const reg_call_site& cs = f.reg->call_sites[cs_idx];
	const overload_site_rows::row* const row = overload_row_for(f.code->call_sites[rt.site_idx], static_cast<const script_function*>(rt.cached_identity), nullptr, stack_.data() + args_base, cs.argc);
	if (!row || !row->enters || row->enters != row->fn->backend_body_cache.get()) { return false; }
	if (cs.cached_fn != row->fn) {
		auto* const body = static_cast<chunk*>(row->fn->backend_body_cache.get());
		reg_chunk& code = warm_sites(f);
		reg_call_site& taken = code.call_sites[cs_idx];
		taken.cached_fn = row->fn;
		taken.cached_reg = body->reg_body.get();
		taken.cached_cd = body->statics.cls;
		code.call_runtime[cs_idx].cached_body = body;
	}
	probed = (probed & k_probe_word_parked) | row->stands;
	return true;
}

// The site's row for a class called by its name, from the construction the general call just made: `entered` is the constructor's body, whose
// frame stands, or null once it ran
JAI_NOINLINE void vm_backend::reg_keep_constructor(frame& f, uint16_t cs_idx, const environment& stood, const chunk* entered) {
	const reg_call_site& cs_c = f.reg->call_sites[cs_idx];
	const reg_call_runtime& rt_c = f.reg->call_runtime[cs_idx];
	const call_site& site = f.code->call_sites[rt_c.site_idx];
	// a site that predicted its result's kind keeps no constructor: one's object lands unasked
	if (reference_mode_ || debug_hook_ || cs_c.ret_want() ||
	    site.callee.slot != k_invalid_u32 || !site.staged_argument_slots.empty() ||
	    (site.callee.load_flags & load_flag_type_ctor) || !site.ctor_identity || !site.ctor_thunk ||
	    !site.ctor_cls || site.ctor_cls_key != site.ctor_cls.get() || !site.ctor_cls->abstract_text().empty()) { return; }
	const script_value* const cell = kept_cell(f, rt_c.callee, stood);
	if (!cell || cell->raw_storage_index() != script_value::TYPEID_FUNCTION || &cell->unchecked_as_function() != site.ctor_identity) { return; }
	const auto* thunk = static_cast<const script_callable_thunk*>(site.ctor_thunk);
	const std::shared_ptr<function_decl>* picked = nullptr;
	size_t taking = 0;
	for (const auto& candidate : site.ctor_cls->get_constructor_asts()) {
		if (arity_accepts(candidate->parameters, cs_c.argc)) { picked = &candidate; ++taking; }
	}
	const lean_entry_plan* plan = taking != 1 || site.ctor_cls->constructor_is_private(picked->get()) ? nullptr : reg_constructor_plan(site.ctor_cls, *picked, thunk->payload.definition_env(), cs_c.argc);
	chunk* callee_body = plan ? plan->body.get() : nullptr;
	if (!callee_body || plan->backend != this || (entered && entered != callee_body && plan->decl == *picked) || plan->table.argc != cs_c.argc || (plan->table.has_place && plan->decl->vm_lean_bind != 3) ||
	    (!frameless_constructor(*plan, *site.ctor_cls) && (!enters_in_registers(*callee_body) || callee_body->needs_frame_env))) {
		plan = nullptr;
		callee_body = nullptr;
	}
	const bool implicit_copy = cs_c.argc == 1 && site.ctor_cls->picks_implicit_copy();
	if ((!plan && !implicit_copy) || !reg_callee_unscoped(f, site)) { return; }
	reg_chunk& sites = warm_sites(f);
	reg_call_site& cs = sites.call_sites[cs_idx];
	reg_call_runtime& rt = sites.call_runtime[cs_idx];
	cs.cached_cd = site.ctor_cls.get();
	cs.cached_reg = plan ? callee_body->reg_body.get() : nullptr;
	cs.cached_fn = nullptr;
	rt.kind = 4;
	rt.implicit_copy = implicit_copy;
	rt.cached_body = callee_body;
	rt.cached_plan = plan;
	rt.cached_level = nullptr;
	rt.cached_identity = site.ctor_identity;
	rt.cached_class_epoch = engine_ ? engine_->class_definition_epoch() : 0;
	rt.cached_method_epoch = site.ctor_cls->method_epoch();
}

JAI_NOINLINE op_status vm_backend::exec_reg_call_direct_slow(frame& f, const reg_chunk* caller_rc, uint16_t cs_idx, uint8_t arg_base) {
	const reg_call_site& cs_c = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt_c = caller_rc->call_runtime[cs_idx];
	if (reg_call_again(f, rt_c.call_ip, rt_c.kind != 0)) { return reg_run_word_again(f); }
	if ((cs_c.flags & k_rcall_probed) && f.probe_words[cs_c.callee_reg] != 0) { reg_probe_word_to_pending(f, rt_c.site_idx, f.probe_words[cs_c.callee_reg]); }
	if (cs_c.placed) { reg_unplace_args(*caller_rc, cs_idx, f.window_base, SIZE_MAX); }
	const uint64_t classes_at = layout_serial();
	const environment* const stood = environment_.get();
	const size_t op_top = f.window_base + arg_base + cs_c.argc;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_loop: managed value leaked above call args");
	}
#endif
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = f.window_base + arg_base; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	if (!(cs_c.flags & k_rcall_probed)) {
		// a host function whose lane the site keeps: where its name still finds that function, the lane takes the arguments where they are
		if (const call_site& site = f.code->call_sites[rt_c.site_idx]; site.ic_host_target && cached_global_env_ && !(site.callee.load_flags & load_flag_type_ctor)) {
			const bool scope_ok = !f.locals || (!f.locals->is_method ? !frame_scope_active(f) : (site.callee.this_global && frame_globals_hold(f)));
			const script_value* const cell = scope_ok ? kept_cell(f, rt_c.callee, *stood) : nullptr;
			f.ip = rt_c.call_ip;
			if (op_status st{}; cell && cell->raw_storage_index() == script_value::TYPEID_FUNCTION && &cell->unchecked_as_function() == site.ic_identity && call_host_site(site, cs_c.argc, st)) {
				if (st != op_status::failed && !is_unwinding_) { reg_land_returned_call(f, rt_c.call_ip, rt_c.post_op, cs_c.ret_land); }
				return st;
			}
		}
		++cells_counters_.general_named_calls;
		f.ip = rt_c.probe_ip;
		const op_status pst = exec_probe_callee(f, f.code->code[rt_c.probe_ip]);
		if (pst == op_status::failed || is_unwinding_) { return pst; }
		reg_keep_callee(f, cs_idx);
	} else {
		++cells_counters_.general_named_calls;
	}
	f.ip = rt_c.call_ip;
	const op_status st = exec_call_from_scratch(f, f.code->code[rt_c.call_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	if (switch_to_) {
		if (f.reg && reg_rows_own(*f.reg) && !reference_mode_ && !debug_hook_) {   // a frame of its own, or this one spliced
			chunk* callee_body = switch_to_->code;
			const call_site& site = f.code->call_sites[rt_c.site_idx];
			reg_callee called = reg_called(f, site);
			const script_defined_function* const member = !called.fn && called.identity && sites_keep_rows(*f.code) ? overload_member_entered(site, called.identity, *callee_body) : nullptr;
			if (member) { called.fn = member; called.argc = cs_c.argc; }
			const script_defined_function* entered = called.fn;   // what the site's next call enters: the function, or its form where the call leaves parameters out
			if (entered && called.argc == cs_c.argc && entered->parameters().size() != cs_c.argc && entered->backend_body_cache.get() == callee_body) {
				entered = entered_function(*called.fn, cs_c.argc);
				callee_body = entered ? plain_frame_first_body(*entered, static_cast<chunk*>(entered->backend_body_cache.get())) : nullptr;
			}
			if (callee_body && enters_in_registers(*callee_body) && reg_rows_own(*callee_body->reg_body) && !callee_body->needs_frame_env) {
				reg_chunk& sites = warm_sites(f);
				reg_call_site& cs = sites.call_sites[cs_idx];
				reg_call_runtime& rt = sites.call_runtime[cs_idx];
				if (site.callee.this_slot) {
					if (!parallel_worker_) {   // which would count the function of an object it shares
						rt.kind = 5;
						rt.cached_field_slot = site.callee.this_slot - 1;
					}
				} else if (called.fn && called.identity && called.argc == cs_c.argc &&
				    site.callee.slot == k_invalid_u32 && !(site.callee.load_flags & load_flag_type_ctor) &&
				    entered->backend_body_cache.get() == callee_body && entered->program_lifetime() && code_answers_access(*callee_body, *entered)) {
					if (!callee_body->entry_plan.built) { plan_function_entry(*entered, *callee_body); }
					const chunk::function_plan& plan = callee_body->entry_plan;
					if (plan.built && plan.capture_count == 0 && plan.table.argc == cs_c.argc &&
					    plan.parameters == entered->shared_parameters.get() && plan.return_type == entered->return_type.get() &&
					    !entered->captures_this && (!plan.table.has_place || plain_frame_plan_out_of_line(*entered, *callee_body) == 3)) {
						const script_value* const cell = kept_cell(f, rt_c.callee, *stood);
						const bool scope_ok = reg_callee_unscoped(f, site);
						if (scope_ok && cell && cell->raw_storage_index() == script_value::TYPEID_FUNCTION && &cell->unchecked_as_function() == called.identity) {
							cs.cached_fn = called.fn;
							cs.cached_reg = callee_body->reg_body.get();
							cs.cached_cd = callee_body->statics.cls;
							rt.kind = 1;
							const uint8_t stands = reg_fn_stands(*called.fn, stood) && !callee_body->statics.names_fields() ? k_probe_word_stands : 0;
							for (overload_site_rows::row* row = member ? site.overload_rows->rows.data() : nullptr; row && row != site.overload_rows->rows.data() + site.overload_rows->rows.size(); ++row) {
								if (row->fn != member) { continue; }
								ready_overload_row(*row, plan.table, callee_body);
								row->stands = stands;
							}
							rt.probe_tag = static_cast<uint8_t>(member ? k_probe_word_ctor : k_probe_word_fn | stands);
							cs.flags = static_cast<uint16_t>(member ? cs.flags | k_rcall_overloads : cs.flags & ~k_rcall_overloads);
							rt.cached_body = callee_body;
							rt.cached_identity = called.identity;
							rt.cached_plan = member ? static_cast<const void*>(called.identity) : called.fn;
							rt.cached_level = nullptr;
						}
					}
				} else if (f.this_inst && f.this_cd && site.callee.slot == k_invalid_u32 && !(site.callee.load_flags & load_flags_unscoped)) {
					reg_keep_method(f, cs_idx, 2, f.this_cd, callee_body, classes_at);
				} else if (site.callee.slot != k_invalid_u32 && site.callee.slot - size_t{f.standing.far_slots} < f.reg->frame_slots &&   // a far one's wraps
				           !(site.callee.load_flags & (load_flag_type_ctor | load_flag_global_only | load_flag_namespace_cell))) {
					cs.recv_reg = static_cast<uint8_t>(site.callee.slot - f.standing.far_slots);
					rt.kind = 5;
				}
			}
		}
		if (f.reg && switch_to_ != &f && call_records_top_ > 0) {
			const call_record& pushed = *call_records_[call_records_top_ - 1];
			if (&pushed.f == switch_to_ && pushed.ctor_frame && pushed.ctor_exit == ctor_exit_context && !pushed.ctor_result_stamp) {
				reg_keep_constructor(f, cs_idx, *stood, switch_to_->code);
			}
		}
		return {};
	}
	if (const script_function* const constructed = f.code->call_sites[rt_c.site_idx].ctor_identity; f.reg && constructed &&
	    (rt_c.kind == 0 || (rt_c.kind == 4 && (rt_c.cached_identity != constructed || rt_c.cached_class_epoch != engine_->class_definition_epoch())))) {
		reg_keep_constructor(f, cs_idx, *stood, nullptr);
	}
	reg_land_returned_call(f, rt_c.call_ip, rt_c.post_op, cs_c.ret_land);
	return {};
}

// asked in line, so a construction no push follows makes no call: the push, or the first word of its receiver's read
JAI_FORCEINLINE static bool push_may_follow(const reg_chunk& rc, uint32_t reg_pc) {
	const reg_op op = rc.code[reg_pc].op();
	return op == reg_op::r_call_builtin || op == reg_op::r_recv || op == reg_op::r_this_get_v || op == reg_op::r_get_name || op == reg_op::r_field_get_ic || op == reg_op::r_field_path ||
	       op == reg_op::r_extended;
}

// The receiver of the built-in call at reg_pc, or of the one behind the words that read it (a field, a name, members of either), which
// reg_pc moves to: found where it lives, so those words need not run. null: they are another expression's, or read theirs some other way
JAI_NOINLINE const script_value* vm_backend::reg_receiver_ahead(const frame& f, uint32_t& reg_pc) {
	const reg_chunk& rc = *f.reg;
	const script_value* const slots = stack_.data() + f.window_base;
	const script_value* found = nullptr;
	for (uint8_t into = k_reg_none;; ++reg_pc) {
		const reg_insn word = rc.code[reg_pc];
		switch (word.op()) {
		case reg_op::r_call_builtin: {
			const uint8_t receiver = rc.builtin_sites[word.bx()].recv_reg;
			return !found ? &slots[receiver] : into == receiver ? found : nullptr;
		}
		case reg_op::r_recv:
			found = word.c() & k_recv_field ? frame_this_field(f, word.b() + 1u) : &slots[word.b()];
			if (found && found->raw_storage_index() == script_value::TYPEID_REFERENCE) { found = reg_detail::quiet_referent(*found); }
			break;
		case reg_op::r_this_get_v: found = frame_this_field(f, word.bx() + 1u); break;
		case reg_op::r_get_name: found = reg_name_value(f, rc.name_rows[word.bx()]); break;
		case reg_op::r_extended:
			if (rc.extended_ops[word.bx()].subop != reg_ext_op::ext_this || !f.locals || !f.locals->is_method || !f.locals->this_object_ptr) { return nullptr; }
			found = &f.locals->get_this();
			break;
		case reg_op::r_field_get_ic: case reg_op::r_field_path: {
			const reg_ic_site& site = rc.ic_sites[word.bx()];
			if ((site.flags & k_ic_general) || site.keyed()) { return nullptr; }   // a computed key is not there yet
			if (!found || (site.flags & k_ic_root_name) || site.obj_reg != into) { found = reg_path_root(f, slots, site); }
			if (!found) { return nullptr; }
			found = reg_path_walk(*found, slots, &site, nullptr, nullptr, nullptr);
			if (found == reg_detail::path_stuck()) { return nullptr; }
			break;
		}
		default: return nullptr;
		}
		if (!found || found->raw_storage_index() == script_value::TYPEID_REFERENCE) { return nullptr; }
		into = word.a();
	}
}

// What follows a construction pushes the value it makes onto an inline array of exactly its class, and discards the call's result: the new
// element, made where the array keeps it from the class's plan, for the stores of a construction that runs no code (reg_enter_ctor_body's
// frameless one, a default or an aggregate one), and push_pc at the call. null: nothing is done, and the construction makes its object
JAI_NOINLINE script_value* vm_backend::reg_pushed_element(const frame& f, uint32_t& push_pc, uint8_t value_reg, uint8_t arg_base, size_t argc, const class_definition& cls) {
	const reg_chunk& rc = *f.reg;
	const script_value* const receiver = reg_receiver_ahead(f, push_pc);
	if (!receiver) { return nullptr; }
	const reg_insn push = rc.code[push_pc];
	if (push.a() != value_reg || value_reg != arg_base || value_reg < rc.operand_base) { return nullptr; }
	if (debug_hook_ || reference_mode_) { return nullptr; }   // as the push's own rows ask (exec_reg_call_builtin_tiers)
	const reg_builtin_site& bs = rc.builtin_sites[push.bx()];
	const reg_builtin_runtime& brt = rc.builtin_runtime[push.bx()];
	if (brt.inline_op != 14 || !(brt.valid_kinds & 2u) || bs.argc != 1 || bs.ret_dst != k_reg_none) { return nullptr; }
	script_value* const slots = stack_.data() + f.window_base;
	if (receiver->raw_storage_index() != script_value::TYPEID_ARRAY) { return nullptr; }
	script_array* const node = const_cast<script_value*>(receiver)->unchecked_get_array_storage().get();
	if (!node || node->kind() != script_array::kind_t::obj || !node->is_inline() || node->inline_watched() || node->inline_class() != &cls) { return nullptr; }
	for (size_t k = 0; k < argc; ++k) {
		if (!value_stack::dtor_elidable(slots[value_reg + k])) { return nullptr; }
	}
	const auto* const plan = cls.seeding_plan();
	if (!plan) { return nullptr; }
	// what the receiver is read off goes ahead of the push: where nothing else holds it its destructor runs there, in the read's own word
	if (bs.recv_reg >= rc.operand_base && !value_stack::dtor_elidable(slots[bs.recv_reg]) && !slots[bs.recv_reg].unchecked_drop_if_shared()) { return nullptr; }
	return node->inline_append_made(plan);
}

// The element's stores are made: the arguments go, and the frame goes on after the push
JAI_FORCEINLINE vm_backend::reg_ctor_outcome vm_backend::reg_element_pushed(frame& f, uint32_t push_pc, uint32_t next_reg_pc, size_t argc) {
	const reg_insn push = f.reg->code[push_pc];
	script_value* const slots = stack_.data() + f.window_base;
	for (size_t k = 0; k < argc; ++k) { slots[push.a() + k].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr); }
	++budget_tick_;
	++cells_counters_.elements_made_in_place;
	if (push_pc == next_reg_pc) { return reg_ctor_outcome::pushed; }
	f.reg_pc = push_pc + 1;
	return reg_ctor_outcome::entered_reg;   // the loop reads the frame's place again
}

// A finished construction's object in its register, under the handle's type where the site makes one; the object no register takes dies here
JAI_FORCEINLINE vm_backend::reg_ctor_outcome vm_backend::reg_land_constructed(frame& f, script_value& made, uint8_t ret_dst, type_info* result_stamp, uint32_t call_ip) {
	if (result_stamp && made.raw_storage_index() == script_value::TYPEID_OBJECT) { made.set_type_info(type_info_ptr{result_stamp}); }
	++budget_tick_;
	if (ret_dst == k_reg_none) {
		f.ip = call_ip;
		made = make_null();
		return is_unwinding_ ? reg_ctor_outcome::unwinding : reg_ctor_outcome::finished;
	}
	script_value& dst = stack_[f.window_base + ret_dst];
	if (value_stack::dtor_elidable(dst)) [[likely]] {
		script_value::unchecked_relocate(&dst, &made);
		made.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	} else {
		f.ip = call_ip;
		dst = std::move(made);
		if (is_unwinding_) [[unlikely]] { return reg_ctor_outcome::unwinding; }
	}
	return reg_ctor_outcome::finished;
}

// T(a) at a site that keeps T's implicit copy, a an object of exactly T: its copy, or a itself where nothing else holds it. slow: nothing touched
JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_construct_copy(frame& f, const class_definition& cls, uint8_t arg_base, uint8_t ret_dst, type_info* result_stamp, uint32_t call_ip, bool pop_pending) {
	script_value& a = stack_[f.window_base + arg_base];
	if (current_call_depth_ >= limits_->vm_depth_gate || budget_tick_ >= 1023 || call_memory_tripped() || detail::native_stack_low() || !field_argument(cls.get_type_info().get(), a, &cls)) { return reg_ctor_outcome::slow; }
	if (pop_pending) { pending_callees_.pop_back(); }
	script_value made = std::move(a);
	return reg_land_constructed(f, made, ret_dst, result_stamp, call_ip);
}

// Shared fast constructor entry for both class-name calls (r_call_direct rt.kind == 4) and op_new (r_construct ctor_kind == 1).
// Runs frameless scalar constructors in place or pushes a direct register constructor frame (rec.reg_call = true, rec.ctor_frame = true).
JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_enter_ctor_body(
	dispatch_ctx& ctx, frame& caller, script_class_definition& cls, const lean_entry_plan& plan,
	chunk* callee_body, const reg_chunk* callee_rc, const call_site* site, uint8_t arg_base, uint8_t argc,
	uint8_t ret_dst, uint32_t call_ip, uint32_t next_reg_pc, type_info* handle, type_info* result_stamp, bool pop_pending) {
	if (!site || current_call_depth_ >= register_depth_gate() || call_records_top_ >= call_records_.size() ||
	    budget_tick_ >= 1023 || call_memory_tripped() || detail::native_stack_low()) {
		return reg_ctor_outcome::slow;
	}
	const size_t args_base = caller.window_base + arg_base;
	if (argc == 1 && detail::is_instance_of_class(stack_[args_base], cls, true) && detail::copy_may_answer(cls, stack_[args_base])) { return reg_ctor_outcome::slow; }
	if (plan.table.has_place) {
		if (!callee_rc || !reg_bind_place_args(plan.table, plan.decl->parameters, *callee_body, caller, *site, args_base, argc)) {
			mint_argument_places(args_base, argc);
			return reg_ctor_outcome::slow;
		}
	} else if (!plan_table_binds_out_of_line(plan.table, stack_.data() + args_base, argc)) {
		if (argc != plan.table.argc) { return reg_ctor_outcome::slow; }
		script_value* const args = stack_.data() + args_base;
		for (size_t k = 0; k < argc; ++k) {
			const uint64_t held = args[k].header_word();
			if (held != plan.table.word[k] && held != plan.table.bare[k] &&
			    !plan_row_takes(plan.table, k, args[k]) &&
			    !reg_detail::function_row_takes(plan.table, k, args[k], engine_, !parallel_worker_)) {
				return reg_ctor_outcome::slow;
			}
		}
	}
	bool frameless = !debug_hook_ && frameless_constructor(plan, cls);
	for (size_t k = 0; frameless && k < plan.ctor_stores.size(); ++k) {
		const vm_compiler::ctor_field_store& store = plan.ctor_stores[k];
		frameless = store.value_class || store.param == k_invalid_u32 || stack_[args_base + store.param].raw_storage_index() == reg_detail::scalar_storage_of(store.declared->base_type);
	}
	if (uint32_t push_pc = next_reg_pc; frameless && !handle && !result_stamp && push_may_follow(*caller.reg, next_reg_pc)) {
		if (script_value* const cells = reg_pushed_element(caller, push_pc, ret_dst, arg_base, argc, cls)) {
			if (pop_pending) { pending_callees_.pop_back(); }
			for (const vm_compiler::ctor_field_store& store : plan.ctor_stores) {
				const script_value& v = store.param == k_invalid_u32 ? store.literal : stack_[args_base + store.param];
				cells[store.slot].unchecked_land_trivial(v.raw_storage_index(), v.unchecked_payload_bits(), store.declared.get());
			}
			++cells_counters_.frameless_constructions;
			return reg_element_pushed(caller, push_pc, next_reg_pc, argc);
		}
	}
	strong_ptr<class_instance> instance = cls.create_instance();
	class_instance* const inst = instance.get();
	frameless = frameless && frameless_fields(*inst, cls, plan.ctor_stores, stack_.data() + args_base);
	if (limits_->memory_tripped()) [[unlikely]] {
		inst->construction_pending(true);
		mint_argument_places(args_base, argc);
		return reg_ctor_outcome::slow;
	}
	if (frameless) {
		if (pop_pending) { pending_callees_.pop_back(); }
		for (size_t i = argc; i-- > 0;) {
			script_value& a = stack_[args_base + i];
			if (value_stack::dtor_elidable(a)) [[likely]] {
				a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			} else {
				if (a.holds_place()) { retire_elem_place_slot(a); }
				caller.ip = call_ip;
				a = make_null();
				if (is_unwinding_) [[unlikely]] { inst->construction_pending(true); return reg_ctor_outcome::unwinding; }
			}
		}
		script_value made = detail::constructed_this(cls, std::move(instance), handle, engine_);
		++cells_counters_.frameless_constructions;
		return reg_land_constructed(caller, made, ret_dst, result_stamp, call_ip);
	}
	if (!callee_rc) [[unlikely]] {
		inst->construction_pending(true);
		mint_argument_places(args_base, argc);
		return reg_ctor_outcome::slow;
	}
	if (pop_pending) { pending_callees_.pop_back(); }
	inst->construction_pending(true);
	script_value this_value = detail::constructed_this(cls, std::move(instance), handle, engine_);
	ctor_contexts_.push_back(ctor_context{&cls, inst, plan.definition_env, false});
	caller.ip = call_ip;
	caller.reg_pc = next_reg_pc;
	++budget_tick_;
	++cells_counters_.lean_constructions;
	assert(!has_return_value_);
	call_record& rec = *call_records_[call_records_top_++];
	if (rec.lean_shape != plan.serial) {
		if (static_cast<int64_t>(rec.lean_shape) <= 0) [[unlikely]] { shape_lean_record(rec); }
		rec.lean_shape = plan.serial;
		rec.return_type = plan.return_type;
		rec.return_conv_class = plan.return_conv;
		rec.locals.function_name = plan.name;
		rec.locals.scope_static = plan.cls;
		rec.ast = plan.decl.get();
		rec.f.unit = plan.unit;
	}
	rec.reg_call = 1;
	rec.reg_land = ret_dst;
	rec.f.plain_exit = 0;
	rec.caller = &caller;
	rec.f.pending_base = pending_callees_.size();
	rec.locals.scope_state = 0;
	assert(rec.locals.this_object_ptr->raw_storage_index() == script_value::TYPEID_NULL);
	script_value::unchecked_relocate(rec.locals.this_object_ptr.get(), &this_value);
	this_value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	rec.this_borrowed = false;
	rec.locals.is_method = true;
	rec.ctor_frame = true;
	rec.ctor_result_stamp = result_stamp;
	rec.ctor_exit = ctor_exit_context;
	if (environment_.get() != plan.definition_env.get()) { reg_switch_env(rec, plan.definition_env); }
	++current_call_depth_;
	rec.f.code = callee_body;
	rec.f.reg = callee_rc;
	rec.f.reg_pc = 0;
	rec.f.standing = {};
	rec.f.ip = 0;
	rec.f.window_base = args_base;
	rec.f.window_live = callee_rc->frame_slots;
	rec.f.stack_base = args_base;
	enter_unit(plan.unit);
	frames_.push_back(&rec.f);
	const class_definition* const cd = &cls;
	if (!plan.member_class) {
		rec.f.this_inst = nullptr;
	} else if (cd == plan.layout_cd && layout_gen_ && *layout_gen_ == plan.layout_gen) {
		rec.f.this_inst = inst;
		rec.f.this_cd = cd;
		rec.f.this_gen = plan.layout_gen;
	} else {
		bind_member_layout_out_of_line(rec.f, *callee_body, inst);
		if (rec.f.this_inst) {
			const_cast<lean_entry_plan&>(plan).layout_cd = cd;
			const_cast<lean_entry_plan&>(plan).layout_gen = rec.f.this_gen;
		}
	}
	stack_.count = args_base + argc;
	stack_.fill_zero_short_to(args_base + callee_rc->frame_size);
	size_t lit_ip = 0;
	if (lit_ip < callee_body->code.size() && callee_body->code[lit_ip].op == opcode::op_ctor_scope) { ++lit_ip; }
	if (!debug_hook_ && inst->seeded_from_plan() && lit_ip < callee_body->code.size() &&
	    callee_body->code[lit_ip].op == opcode::op_ctor_literals &&
	    lit_ip + 1 < callee_rc->pc_of_ip.size() && callee_rc->pc_of_ip[lit_ip + 1] < callee_rc->code.size()) {
		const uint32_t prologue_end = callee_rc->pc_of_ip[0];
		if (prologue_end > 0 && prologue_end < callee_rc->code.size()) {
			script_value* const dst_slots = stack_.data() + args_base;
			const script_value* const kptr = callee_rc->source->constants_ptr;
			for (uint32_t i = 0; i < prologue_end; ++i) {
				const reg_insn pi = callee_rc->code[i];
				if (pi.op() == reg_op::r_load_i16) {
					dst_slots[pi.a()].unchecked_land_word(static_cast<int64_t>(pi.sbx()), word_of_kind_[script_value::TYPEID_INT]);
				} else if (pi.op() == reg_op::r_load_k_s) {
					const script_value& k = kptr[pi.bx()];
					dst_slots[pi.a()].unchecked_land_word(k.unchecked_payload_bits(), word_of_kind_[k.raw_storage_index()]);
				}
			}
		}
		rec.f.ip = lit_ip + 1;
		rec.f.reg_pc = callee_rc->pc_of_ip[lit_ip + 1];
	}
	*ctx.fp = &rec.f;
	return reg_ctor_outcome::entered_reg;
}

JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_call_direct_ctor(
	dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc, uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc) {
	const reg_call_site& cs = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt = caller_rc->call_runtime[cs_idx];
	const call_site& site = f.code->call_sites[rt.site_idx];
	bool callee_ok = false;
	bool pending = false;   // the probe left a pending entry, not its word
	if (cs.flags & k_rcall_probed) {
		uint64_t& word = f.probe_words[cs.callee_reg];
		if (word == (reinterpret_cast<uintptr_t>(rt.cached_identity) | k_probe_word_ctor)) {
			callee_ok = true;
		} else {
			if (word != 0) { reg_probe_word_to_pending(f, rt.site_idx, word); }
			pending = true;
			if (!pending_callees_.empty()) {
				const pending_callee& pc_entry = pending_callees_.back();
				const script_function* ctor_fn = pc_entry.pin ? pc_entry.pin.get() : pc_entry.host_fn;
				callee_ok = !pc_entry.fn && !pc_entry.staged_slots && ctor_fn == rt.cached_identity;
			}
		}
	} else {
		const bool scope_ok = reg_callee_unscoped(f, site);
		callee_ok = scope_ok && reg_callee_stands(f, rt);
	}
	if (!callee_ok || !engine_ || engine_->class_definition_epoch() != rt.cached_class_epoch ||
	    !cs.cached_cd || cs.cached_cd->method_epoch() != rt.cached_method_epoch ||
	    site.ctor_cls_key != cs.cached_cd || !site.ctor_cls) {
		return reg_ctor_outcome::slow;
	}
	if (rt.cached_plan && rt.cached_body) {
		type_info* const handle = std::exchange(handle_construction_, nullptr);
		const reg_ctor_outcome out = reg_enter_ctor_body(ctx, f, *site.ctor_cls, *static_cast<const lean_entry_plan*>(rt.cached_plan),
		                                                 rt.cached_body, cs.cached_reg, &site, arg_base, cs.argc, cs.ret_dst(),
		                                                 rt.call_ip, next_reg_pc, handle, nullptr, pending);
		if (out != reg_ctor_outcome::slow || !rt.implicit_copy) { return out; }
	}
	return rt.implicit_copy ? reg_construct_copy(f, *cs.cached_cd, arg_base, cs.ret_dst(), nullptr, rt.call_ip, pending) : reg_ctor_outcome::slow;
}

// The class a construction's site was kept for is the one its name still finds, and has the constructors it had
bool vm_backend::reg_class_stands(const frame& f, const reg_ctor_runtime& rt) const noexcept {
	const call_site& site = f.code->call_sites[rt.site_idx];
	const script_value* const named = kept_cell(f, rt.named, *environment_);
	return named && named->raw_storage_index() == script_value::TYPEID_FUNCTION && &named->unchecked_as_function() == rt.cached_identity &&
	       engine_ && engine_->class_definition_epoch() == rt.cached_class_epoch && rt.cached_cd && rt.cached_cd->method_epoch() == rt.cached_method_epoch &&
	       site.ctor_cls_key == rt.cached_cd && site.ctor_cls;
}

// Native r_construct (op_new): handles cached script constructors (frameless or register-body),
// literal-default no-ctor classes, plain positional aggregates (e.g. Entry/Event), and cold fallback + warming.
JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_exec_construct(
	dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc, uint16_t ct_idx, uint8_t arg_base, uint32_t next_reg_pc) {
	const reg_ctor_site& cs_c = caller_rc->ctor_sites[ct_idx];
	const reg_ctor_runtime& rt_c = caller_rc->ctor_runtime[ct_idx];
	const size_t args_base = f.window_base + arg_base;
	if (!reference_mode_ && !debug_hook_ && rt_c.ctor_kind != 0) {
		if (rt_c.ctor_kind != 3) {
			const call_site& site = f.code->call_sites[rt_c.site_idx];
			if (reg_class_stands(f, rt_c)) [[likely]] {
				script_class_definition& cls = *site.ctor_cls;
				if (rt_c.ctor_kind == 1 && rt_c.cached_plan && rt_c.cached_body) {
					const reg_ctor_outcome out = reg_enter_ctor_body(
						ctx, f, cls, *static_cast<const lean_entry_plan*>(rt_c.cached_plan),
						rt_c.cached_body, rt_c.cached_reg, &site, arg_base, cs_c.argc, cs_c.ret_dst,
						rt_c.source_ip, next_reg_pc, rt_c.result_stamp, rt_c.result_stamp, false);
					if (out != reg_ctor_outcome::slow) { return out; }
				} else if (rt_c.ctor_kind == 2 && cs_c.argc == 0 && current_call_depth_ < limits_->vm_depth_gate &&
				           budget_tick_ < 1023 && !call_memory_tripped() && !detail::native_stack_low()) {
					if (uint32_t push_pc = next_reg_pc; !rt_c.result_stamp && push_may_follow(*f.reg, next_reg_pc) && reg_pushed_element(f, push_pc, cs_c.ret_dst, arg_base, 0, cls)) { return reg_element_pushed(f, push_pc, next_reg_pc, 0); }
					strong_ptr<class_instance> instance = cls.create_instance();
					if (detail::defaults_stand(*instance, cls, *engine_) && !limits_->memory_tripped()) [[likely]] {
						script_value made = detail::constructed_this(cls, std::move(instance), rt_c.result_stamp, engine_);
						return reg_land_constructed(f, made, cs_c.ret_dst, rt_c.result_stamp, rt_c.source_ip);
					}
					instance->construction_pending(true);
				} else if (rt_c.ctor_kind == 4 && layout_gen_ && *layout_gen_ == rt_c.cached_layout_gen &&
				           current_call_depth_ < limits_->vm_depth_gate && budget_tick_ < 1023 &&
				           !call_memory_tripped() && !detail::native_stack_low() &&
				           cs_c.argc == rt_c.agg_fields.size() &&
				           !(cs_c.argc == 1 && stack_[args_base].raw_storage_index() == script_value::TYPEID_OBJECT)) {
					script_value* const args = stack_.data() + args_base;
					bool args_ok = true;
					for (size_t k = 0; k < cs_c.argc; ++k) {
						const reg_agg_field& af = rt_c.agg_fields[k];
						script_value& a = args[k];
						if (af.object_field || a.raw_storage_index() == script_value::TYPEID_REFERENCE) {
							if (!field_argument(af.object_field ? af.declared : nullptr, a)) { args_ok = false; break; }
							if (af.object_field) { continue; }
						}
						const size_t ak = a.raw_storage_index();
						if (af.any_field) {
							if (!a.trivially_copies() && ak != script_value::TYPEID_STRING && ak != script_value::TYPEID_FUNCTION) {
								args_ok = false; break;
							}
						} else if (af.expected_word != 0) {
							if (a.header_word() != af.expected_word &&
							    (af.expected_word != word_of_kind_[script_value::TYPEID_FLOAT] || !typed_scalar_takes(a, script_value::TYPEID_FLOAT, true))) { args_ok = false; break; }
						} else if (af.storage_kind == script_value::TYPEID_STRING) {
							if (ak != script_value::TYPEID_STRING) { args_ok = false; break; }
						} else if (af.storage_kind == script_value::TYPEID_FUNCTION) {
							if (ak != script_value::TYPEID_FUNCTION) { args_ok = false; break; }
							if (a.type_info_raw() != af.declared && af.declared && !af.declared->type_params.empty()) {
								auto conv = detail::signature_slot_conversion(a, type_info_ptr{af.declared}, engine_);
								if (!conv || conv.value().v != detail::slot_conversion::verdict::identity) { args_ok = false; break; }
							}
						} else if (af.storage_kind == script_value::TYPEID_OBJECT) {
							if (!detail::shared_handle_binds_in_place(a, type_info_ptr{af.declared})) { args_ok = false; break; }
						} else {
							args_ok = false; break;
						}
					}
					if (args_ok) [[likely]] {
						uint32_t push_pc = next_reg_pc;
						if (script_value* const cells = rt_c.result_stamp || !push_may_follow(*f.reg, next_reg_pc) ? nullptr : reg_pushed_element(f, push_pc, cs_c.ret_dst, arg_base, cs_c.argc, cls)) {
							for (size_t k = 0; k < cs_c.argc; ++k) { cells[rt_c.agg_fields[k].slot].unchecked_land_word(args[k].unchecked_payload_bits(), rt_c.agg_fields[k].expected_word); }
							return reg_element_pushed(f, push_pc, next_reg_pc, cs_c.argc);
						}
						strong_ptr<class_instance> instance = cls.create_instance();
						const bool seeded = instance->seeded_from_plan();
						if ((seeded || rt_c.agg_whole) && !limits_->memory_tripped()) [[likely]] {
							class_instance* const inst = instance.get();
							for (size_t k = 0; k < cs_c.argc; ++k) {
								const reg_agg_field& af = rt_c.agg_fields[k];
								script_value& a = args[k];
								if (!seeded) {
									if (!af.any_field && !a.trivially_copies()) { a.set_type_info(type_info_ptr{af.declared}); }
									inst->field_slot_write(af.slot, std::move(a));
									a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
									continue;
								}
								script_value* const cell = inst->field_slot_value(af.slot);
								if (a.trivially_copies()) {
									const uint64_t hdr = af.expected_word ? af.expected_word : a.header_word();
									if (value_stack::dtor_elidable(*cell)) [[likely]] {
										cell->unchecked_land_word(a.unchecked_payload_bits(), hdr);
									} else {
										*cell = a;
									}
									a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
								} else {
									if (value_stack::dtor_elidable(*cell)) [[likely]] {
										script_value::unchecked_relocate(cell, &a);
										a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
									} else {
										*cell = std::move(a);
										a.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
									}
									if (!af.any_field && af.declared) { cell->set_type_info(type_info_ptr{af.declared}); }
								}
							}
							script_value made = detail::constructed_this(cls, std::move(instance), rt_c.result_stamp, engine_);
							return reg_land_constructed(f, made, cs_c.ret_dst, rt_c.result_stamp, rt_c.source_ip);
						}
						instance->construction_pending(true);
					}
				}
				if (rt_c.implicit_copy) {
					if (const reg_ctor_outcome out = reg_construct_copy(f, cls, arg_base, cs_c.ret_dst, rt_c.result_stamp, rt_c.source_ip, false); out != reg_ctor_outcome::slow) { return out; }
				}
			}
		}
	}

	if (reg_call_again(f, rt_c.source_ip, rt_c.ctor_kind == 1)) { return reg_exec_construct(ctx, f, caller_rc, ct_idx, arg_base, next_reg_pc); }
	// Cold / slow path: execute source op_new in place, then warm ctor_runtime if eligible
	const size_t op_top = args_base + cs_c.argc;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_loop: managed value leaked above construct args");
	}
#endif
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = args_base; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	f.ip = rt_c.source_ip;
	const vm_instruction& ins = f.code->code[rt_c.source_ip];
	++cells_counters_.general_named_calls;
	const auto* const expr = static_cast<const new_expr*>(f.code->nodes[ins.a].get());
	const bool warms = !reference_mode_ && !debug_hook_ && engine_ && expr && expr->type;
	const bool is_handle = warms && expr->type->base_type == script_value_type::jai_shared_ptr_type;
	const type_info* const made_type = !warms || rt_c.site_idx == k_invalid_u32 ? nullptr
		: is_handle ? expr->type->element_type().get() : expr->type->base_type == script_value_type::jai_object_type && !expr->type->is_enum ? expr->type.get() : nullptr;
	const environment& stood = *environment_;
	if (made_type && !kept_cell(f, rt_c.named, stood)) {   // before the construction, whose frame may stand in its class's scope
		if (script_value* const cell = new_class_cell(f, ins, *made_type)) { keep_cell(warm_sites(f).ctor_runtime[ct_idx].named, f.code->call_sites[rt_c.site_idx].new_symbol, cell); }
	}
	const op_status st = exec_new(f, ins);
	if (st == op_status::failed) [[unlikely]] { return reg_ctor_outcome::failed; }
	if (is_unwinding_) [[unlikely]] {
		return switch_to_ ? reg_ctor_outcome::slow : reg_ctor_outcome::unwinding;
	}

	// Warm ctor_runtime for subsequent hits
	if (f.reg && warms) {
		reg_ctor_runtime& rt = warm_sites(f).ctor_runtime[ct_idx];
		if (expr->type->is_enum && cs_c.argc == 0 && !switch_to_ && stack_.size() > args_base) {
			const script_value& produced = stack_.back();
			if (produced.trivially_copies()) {
				rt.ctor_kind = 3;
				rt.cached_class_epoch = engine_->class_definition_epoch();
				rt.cached_bits = produced.unchecked_payload_bits();
				rt.cached_hdr = produced.header_word();
			}
		} else if (const script_value* const named = made_type ? kept_cell(f, rt.named, stood) : nullptr) {
			const call_site& site = f.code->call_sites[rt.site_idx];
			if (site.ctor_identity && site.ctor_thunk && site.ctor_cls && site.ctor_cls_key == site.ctor_cls.get() &&
			    site.ctor_cls->abstract_text().empty() && named->raw_storage_index() == script_value::TYPEID_FUNCTION &&
			    &named->unchecked_as_function() == site.ctor_identity) {
				const auto* thunk = static_cast<const script_callable_thunk*>(site.ctor_thunk);
				const auto& cls = site.ctor_cls;
				const auto& ctors = cls->get_constructor_asts();
				rt.implicit_copy = cs_c.argc == 1 && cls->picks_implicit_copy();
				bool kept = false;
				const auto keep = [&](uint8_t kind) {
					kept = true;
					rt.ctor_kind = kind;
					rt.cached_class_epoch = engine_->class_definition_epoch();
					rt.cached_method_epoch = cls->method_epoch();
					rt.cached_identity = site.ctor_identity;
					rt.cached_cd = cls.get();
					rt.result_stamp = is_handle ? expr->type.get() : nullptr;
				};
				if (!ctors.empty()) {
					const std::shared_ptr<function_decl>* picked = nullptr;
					size_t taking = 0;
					for (const auto& candidate : ctors) {
						if (arity_accepts(candidate->parameters, cs_c.argc)) { picked = &candidate; ++taking; }
					}
					if (taking == 1 && picked && !cls->constructor_is_private(picked->get())) {
						const lean_entry_plan* const plan = reg_constructor_plan(cls, *picked, thunk->payload.definition_env(), cs_c.argc);
						chunk* const callee_body = plan ? plan->body.get() : nullptr;
						if (plan && plan->backend == this && callee_body &&
						    (frameless_constructor(*plan, *cls) || (enters_in_registers(*callee_body) && !callee_body->needs_frame_env)) &&
						    plan->table.argc == cs_c.argc && (!plan->table.has_place || plan->decl->vm_lean_bind == 3)) {
							keep(1);
							rt.cached_plan = plan;
							rt.cached_body = callee_body;
							rt.cached_reg = callee_body->reg_body.get();
						}
					}
				} else if (cs_c.argc == 0) {
					const auto* const defaults = cls->instance_plan().empty() ? detail::default_plan_of(*cls, *engine_) : nullptr;
					if (defaults ? defaults->native : !cls->base_needs_construction() && cls->chain_initializers_all_literal() && !cls->instance_plan().empty()) {
						keep(2);
					}
				} else if (layout_gen_ && cls->get_parent_classes().empty() && !cls->find_cpp_base_class()) {
					std::vector<uint64_t> fids;
					const bool planned = !cls->instance_plan().empty() && cls->chain_initializers_all_literal();
					if (detail::collect_aggregate_fields(*cls, fids) && (planned ? cs_c.argc <= fids.size() : cs_c.argc == fids.size())) {
						std::vector<reg_agg_field> built;
						built.reserve(cs_c.argc);
						bool ok = true;
						for (size_t k = 0; k < cs_c.argc; ++k) {
							const uint32_t slot = cls->field_slot(fids[k]);
							if (slot == class_definition::k_no_field_slot) { ok = false; break; }
							type_info_ptr decl = cls->get_field_declared_type(fids[k]);
							reg_agg_field af;
							af.slot = slot;
							af.declared = decl.get();
							if (!decl || decl->base_type == script_value_type::jai_any_type) {
								af.any_field = 1;
							} else if (decl->is_enum && decl->enum_value_type) {
								af.storage_kind = script_value::TYPEID_INT;
								af.expected_word = script_value::kind_stamp_word(script_value::TYPEID_INT, decl->enum_value_type);
							} else if (decl->base_type == script_value_type::jai_int_type) {
								af.storage_kind = script_value::TYPEID_INT;
								af.expected_word = word_of_kind_[script_value::TYPEID_INT];
							} else if (decl->base_type == script_value_type::jai_float_type) {
								af.storage_kind = script_value::TYPEID_FLOAT;
								af.expected_word = word_of_kind_[script_value::TYPEID_FLOAT];
							} else if (decl->base_type == script_value_type::jai_bool_type) {
								af.storage_kind = script_value::TYPEID_BOOL;
								af.expected_word = word_of_kind_[script_value::TYPEID_BOOL];
							} else if (decl->base_type == script_value_type::jai_char_type) {
								af.storage_kind = script_value::TYPEID_CHAR;
								af.expected_word = word_of_kind_[script_value::TYPEID_CHAR];
							} else if (decl->base_type == script_value_type::jai_string_type) {
								af.storage_kind = script_value::TYPEID_STRING;
							} else if (decl->base_type == script_value_type::jai_function_type) {
								af.storage_kind = script_value::TYPEID_FUNCTION;
							} else if (decl->base_type == script_value_type::jai_shared_ptr_type) {
								af.storage_kind = script_value::TYPEID_OBJECT;
							} else if (decl->base_type == script_value_type::jai_object_type || decl->base_type == script_value_type::jai_array_type || decl->base_type == script_value_type::jai_map_type) {
								af.object_field = 1;
							} else {
								ok = false; break;
							}
							built.push_back(af);
						}
						if (ok) {
							keep(4);
							rt.agg_whole = cs_c.argc == fids.size();
							rt.cached_layout_gen = *layout_gen_;
							rt.agg_fields = std::move(built);
						}
					}
				}
				if (rt.implicit_copy && !kept) { keep(5); }
			}
		}
	}

	if (switch_to_) { return reg_ctor_outcome::slow; }
	reg_land_returned_call(f, rt_c.source_ip, rt_c.post_op, cs_c.ret_dst);
	if (is_unwinding_) [[unlikely]] { return reg_ctor_outcome::unwinding; }
	if (!f.reg) [[unlikely]] { return reg_ctor_outcome::slow; }
	const size_t need = f.window_base + caller_rc->frame_size;
	if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
	stack_.fill_zero_short_to(need);
	return reg_ctor_outcome::finished;
}

int vm_backend::register_depth_gate() const noexcept { return std::min(limits_->vm_depth_gate, limits_->vm_call_depth_limit - static_cast<int>(reg_chunk::k_leaf_chain)); }

// The record index below which a plain call asks neither the depth gate nor the pool: a call and a return move the depth and the record top
// together, so it holds while this loop runs; whatever else moves one of them (a native entry, a parked run, the pool's release) starts a
// loop or clears it. false: the general call passes the gate or grows the pool
JAI_NOINLINE bool vm_backend::call_gate_refill() noexcept {
	const int room = register_depth_gate() - current_call_depth_;
	const size_t pool = call_records_.size();
	if (room <= 0 || call_records_top_ >= pool) {
		call_gate_ = 0;
		return false;
	}
	call_gate_ = std::min(pool, call_records_top_ + static_cast<size_t>(room));
	return true;
}

// A clock poll that is due, or a record the pool has not made yet, met here: the call's word runs again, the way its site is warm for. The general call
// meets both itself, but makes a holder of every place it is given, and a range's variable then names the rest of its elements by that. The
// poll is a script callee's alone: a host function's call counts no tick, so it would take each one its loop's back edge is due, and no loop around it be found hot
JAI_NOINLINE bool vm_backend::reg_call_again(frame& f, uint32_t call_ip, bool script_callee) {
	const bool due = script_callee && budget_tick_ >= 1023, full = call_records_top_ >= call_records_.size();
	if (debug_hook_ || !(due || full)) { return false; }
	f.ip = call_ip;
	if (due) {
		if (execution_limit_exhausted_slow() || debug_hook_) { return false; }   // raised, or a session let in, where the general call does it
		if (budget_tick_ == 0) { vary_next_poll(); } else { --budget_tick_; }   // a tick the profiler set is the next one's: the word that runs again counts this call
	}
	if (full) { call_records_.push_back(std::make_unique<call_record>()); }
	return true;
}

// What a call's cold function answers for its word to run again: a switch to the frame it is in, at the word itself
op_status vm_backend::reg_run_word_again(frame& f) noexcept {
	f.ip = k_invalid_u32;
	switch_to_ = &f;
	return {};
}

// A probe's word made the pending entry the general call takes: the callee the probe fixed, as the probe's own push left it. A function's and
// a constructor's word name what their site pins or retired; a method's names the class it was found at. A method's or a static's word that a
// class change marked makes the entry vm_backend::look_up_at_call would, its value what the later arguments bind as
JAI_NOINLINE void vm_backend::reg_probe_word_to_pending(const frame& f, uint32_t site, uint64_t& word) {
	const uint64_t bits = word;
	pending_callee& entry = pending_callees_.emplace_back();
	if ((bits & k_probe_word_tag) == k_probe_word_tag) {
		entry.value = static_callee(*reinterpret_cast<const script_defined_function*>(static_cast<uintptr_t>(bits & ~k_probe_word_tag)));
		entry.native_entry = this;
	} else if ((bits & k_probe_word_ctor) == k_probe_word_ctor) {
		entry.host_fn = reinterpret_cast<const script_function*>(static_cast<uintptr_t>(bits & ~k_probe_word_tag));
	} else if (bits & k_probe_word_fn) {
		entry.fn = reinterpret_cast<const script_defined_function*>(static_cast<uintptr_t>(bits & ~k_probe_word_tag));
	} else {
		class_definition& level = *reinterpret_cast<class_definition*>(static_cast<uintptr_t>(bits & ~k_probe_word_tag));
		const call_site& probed = f.code->call_sites[site];
		const uint64_t name = f.code->symbols[probed.callee.symbol];
		const bool kept = probed.mic_dispatch && probed.mic_dispatch->cls.get() == &level && probed.mic_cd->method_epoch() == probed.mic_epoch;
		const script_value* const own = kept ? &probed.mic_method : method_value_of(parallel_worker_ ? f.this_cd : &level, name);
		entry.value = own ? *own : script_value::make_invalid(engine_);
		if (bits & k_probe_word_stands) { entry.native_entry = this; } else { entry.method = detail::method_dispatch_of(entry.value); }
	}
	word = 0;
}

// The pending entry a direct site's word stands for, pushed for one general op that reads it; the word stays for its call. false: the
// site's probe left the entry itself
JAI_NOINLINE bool vm_backend::lend_probe_word(frame& f, uint32_t site) {
	const reg_chunk* const rc = f.reg;
	if (!rc) { return false; }
	for (size_t i = 0; i < rc->call_runtime.size(); ++i) {
		const reg_call_runtime& rt = rc->call_runtime[i];
		if (rt.site_idx != site || rt.call_pc == k_invalid_u32) { continue; }
		const reg_call_site& cs = rc->call_sites[i];
		if (!(cs.flags & k_rcall_probed) || cs.callee_reg > k_reg_probe_words) { return false; }
		uint64_t& word = f.probe_words[cs.callee_reg];
		const uint64_t bits = word;
		if (bits == 0) { return false; }
		reg_probe_word_to_pending(f, site, word);
		word = bits;
		return true;
	}
	return false;
}

// A frame that left its register form (k_reg_laid) keeps its probes' words: the general probe of a direct site clears its word (take
// false), and the general call takes the word its probe left before the frame changed form (take true)
JAI_NOINLINE void vm_backend::deopted_probe_word(frame& f, uint32_t site, bool take) {
	const reg_chunk* const rc = f.code ? left_form(f) : nullptr;
	if (!rc) { return; }
	for (size_t i = 0; i < rc->call_runtime.size(); ++i) {
		const reg_call_runtime& rt = rc->call_runtime[i];
		if (rt.site_idx != site || rt.call_pc == k_invalid_u32) { continue; }
		const reg_call_site& cs = rc->call_sites[i];
		if (!(cs.flags & k_rcall_probed) || cs.callee_reg > k_reg_probe_words) { return; }
		uint64_t& word = f.probe_words[cs.callee_reg];
		if (word == 0) { return; }
		if (take) { reg_probe_word_to_pending(f, site, word); }
		else { word = 0; }
		return;
	}
}

JAI_NOINLINE void vm_backend::reg_switch_env(call_record& rec, const std::shared_ptr<environment>& target) noexcept {
	rec.prev_env = std::move(environment_);
	if (rec.own_scope.get() != target.get()) { rec.own_scopes.take(rec.own_scope, target); }
	environment_ = std::move(rec.own_scope);
	rec.env_untouched = false;
	rec.lean = false;
	rec.f.plain_exit = rec.f.plain_exit && environment_->is_program_scope() ? k_scoped_exit : 0;
}

// A frame that changed its environment returns: its caller's stands again, and the record keeps a program scope for its next call
JAI_NOINLINE void vm_backend::reg_leave_env(call_record& rec) noexcept {
	if (environment_->is_program_scope()) { rec.own_scope = std::move(environment_); }
	environment_ = std::move(rec.prev_env);
	rec.env_untouched = true;
	rec.lean = true;
}

bool vm_backend::reg_fn_stands(const script_defined_function& fn, const environment* env) noexcept { return fn.closure_env ? fn.closure_env.get() == env : fn.stands_in(env); }

JAI_NOINLINE void vm_backend::reg_switch_fn_env(call_record& rec, const script_defined_function& fn, const chunk& body) {
	rec.locals.scope_state = body.entry_plan.form.scope_state;
	if (reg_fn_stands(fn, environment_.get())) { return; }
	if (fn.closure_env) { reg_switch_env(rec, fn.closure_env); }
	else if (fn.reads_program_scope()) { reg_switch_env(rec, environment::chain_root(environment_)); }
	else { reg_switch_env(rec, fn.lexical_parent(environment_)); }
}

void vm_backend::bind_reg_captures(frame& f, const script_defined_function& fn, const reg_chunk* callee_rc,
                                   size_t window_base, uint32_t capture_first, uint32_t capture_count) noexcept {
	const chunk* const body = f.code;
	if (!capture_count || !fn.converted() || fn.captures_storage.size() != capture_count ||
	    !body || body->code.size() <= 1 || body->code[0].op != opcode::op_bind_captures ||
	    1 >= callee_rc->pc_of_ip.size() || callee_rc->pc_of_ip[1] >= callee_rc->code.size()) {
		f.ip = 0;
		f.reg_pc = 0;
		return;
	}
	script_value* const dst_slots = stack_.data() + window_base;
	const uint32_t prologue_end = callee_rc->pc_of_ip[0];
	if (prologue_end > 0) {
		const script_value* const kptr = callee_rc->source->constants_ptr;
		for (uint32_t i = 0; i < prologue_end; ++i) {
			const reg_insn pi = callee_rc->code[i];
			if (pi.op() == reg_op::r_load_i16) {
				dst_slots[pi.a()].unchecked_land_word(static_cast<int64_t>(pi.sbx()), word_of_kind_[script_value::TYPEID_INT]);
			} else if (pi.op() == reg_op::r_load_k_s) {
				const script_value& k = kptr[pi.bx()];
				dst_slots[pi.a()].unchecked_land_word(k.unchecked_payload_bits(), word_of_kind_[k.raw_storage_index()]);
			}
		}
	}
	script_value* const cap_slots = dst_slots + capture_first;
	for (uint32_t k = 0; k < capture_count; ++k) {
		script_value::unchecked_copy_over_trivial(&cap_slots[k], fn.captures_storage.at(k));
	}
	f.ip = 1;
	f.reg_pc = callee_rc->pc_of_ip[1];
}

// A function whose frame needs no scope of its own: its receiver, if it captured one, is an object, and it reads no name through a method's environment
JAI_FORCEINLINE bool vm_backend::enters_by_plan(const script_defined_function& fn) noexcept {
	if (fn.captures_this) {
		if (!fn.converted() || fn.captured_this.raw_storage_index() != script_value::TYPEID_OBJECT) { return false; }
		const auto& holder = fn.captured_this.unchecked_object_handle();
		if (!holder || !holder->is_instance()) { return false; }
	}
	return !fn.closure_env || (!fn.closure_env->is_method_env() && !fn.closure_env->is_static_method_env());
}

// The script function of a builtin's callback that a call enters by its plan, found under the definitions that stand; no code: each call goes by
// the function value
JAI_NOINLINE void vm_backend::find_callee(builtin_callee& callee, size_t argc) {
	callee.definitions = *definition_epoch_;
	callee.code = nullptr;
	if (reference_mode_ || parallel_worker_ || frames_.empty() || detail::native_stack_low()) { return; }
	const auto* const thunk = static_free_twin(&callee.callable)->unchecked_function_node().script;
	if (!thunk || thunk->eng != engine_ || thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn || !enters_by_plan(*thunk->payload.fn)) { return; }
	const script_defined_function& fn = *thunk->payload.fn;
	chunk* body = static_cast<chunk*>(fn.backend_body_cache.get());
	if (!body || body->outdated) { body = body_chunk_of(fn).get(); }   // kept by the function
	if (body->needs_frame_env || !code_answers_access(*body, fn)) { return; }
	if (!body->entry_plan.built) { plan_function_entry(fn, *body); }
	const chunk::function_plan& plan = body->entry_plan;
	if (!plan.built || plan.table.argc != argc || plan.parameters != fn.shared_parameters.get() || plan.return_type != fn.return_type.get()) { return; }
	callee.function = &fn;
	callee.code = body;
	callee.definitions = *definition_epoch_;
}

// A planned function's frame in register form over the arguments bound in its window: what each entry writes alike. The caller's environment gives
// way where the function was written elsewhere, and comes back at the pop
JAI_FORCEINLINE vm_backend::call_record& vm_backend::push_reg_function_frame(frame& caller, const script_defined_function& fn, chunk* body, strong_ptr<script_function_node>* pin,
                                                                             size_t frame_base, size_t args_base, size_t argc) {
	const chunk::function_plan& plan = body->entry_plan;
	const reg_chunk* const callee_rc = body->reg_body.get();
	++budget_tick_;
	assert(!has_return_value_);
	call_record& rec = *call_records_[call_records_top_++];
	if (rec.lean_shape != plan.serial) {
		if (static_cast<int64_t>(rec.lean_shape) >= 0) [[unlikely]] { shape_function_record(rec); }
		rec.lean_shape = plan.serial;
		rec.return_type = plan.return_type;
		rec.return_conv_class = plan.return_conv;
	}
	rec.f.plain_exit = 0;
	rec.caller = &caller;
	rec.f.pending_base = pending_callees_.size();
	rec.locals.function_name = fn.name;
	if (pin) { rec.direct_pin = std::move(*pin); }
	if (fn.captures_this) {
		if (environment_->parent_raw()) {
			rec.env_untouched = false;
			rec.lean = false;
			rec.prev_env = std::move(environment_);
			environment_ = fn.lexical_parent(rec.prev_env);
		}
		rec.locals.scope_state = 0;
		rec.locals.scope_floor = nullptr;
		rec.locals.scope_this = nullptr;
		rec.locals.scope_static = fn.access_class;
		if (!rec.locals.this_object_ptr) {
			rec.locals.this_object_ptr = std::make_unique<script_value>(fn.captured_this);
		} else {
			*rec.locals.this_object_ptr = fn.captured_this;
		}
		rec.this_borrowed = false;
		rec.locals.is_method = true;
	} else if (fn.closure_env && (fn.closure_env.get() != environment_.get() || !fn.program_lifetime())) {
		rec.env_untouched = false;
		rec.lean = false;
		rec.locals.scope_state = 0;
		rec.locals.scope_static = nullptr;
		rec.prev_env = std::move(environment_);
		environment_ = fn.closure_env;
		rec.f.entry_env = environment_;
	} else if (fn.closure_env || fn.stands_in(environment_.get())) {
		rec.locals.scope_state = plan.form.scope_state;
		rec.locals.scope_static = nullptr;
	} else {
		rec.env_untouched = false;
		rec.lean = false;
		rec.locals.scope_state = plan.form.scope_state;
		rec.locals.scope_static = nullptr;
		rec.prev_env = std::move(environment_);
		environment_ = fn.lexical_parent(rec.prev_env);
	}
	++current_call_depth_;
	rec.f.code = body;
	rec.f.reg = callee_rc;
	rec.f.standing = {};
	rec.f.window_base = args_base;
	rec.f.window_live = callee_rc->frame_slots;
	rec.f.stack_base = frame_base;
	rec.f.unit = fn.unit;
	enter_unit(fn.unit);
	frames_.push_back(&rec.f);
	rec.f.captures = fn.captures_ptr();
	if (fn.captures_this && body->member_class) {
		bind_member_layout_out_of_line(rec.f, *body, fn.captured_this.unchecked_object_handle()->unchecked_instance());
	} else {
		rec.f.this_inst = nullptr;
	}
	stack_.count = args_base + argc;
	stack_.fill_zero_short_to(args_base + callee_rc->frame_size);
	if (plan.capture_count) [[unlikely]] {
		bind_reg_captures(rec.f, fn, callee_rc, args_base, plan.capture_first, plan.capture_count);
	} else {
		rec.f.ip = 0;
		rec.f.reg_pc = 0;
	}
	return rec;
}

// Unified register-form entry for any script_defined_function value (plain function, lambda, closure, converted closure).
// Used by r_call_val (op_call), r_call_method callable-field calls (rt.kind == 5), and r_call_direct local-slot calls (rt.kind == 5).
JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_enter_script_function(
	dispatch_ctx& ctx, frame& caller, const reg_chunk* /*caller_rc*/,
	const script_value& callee_val, size_t frame_base, size_t args_base,
	size_t argc, uint16_t ret_land, uint32_t call_ip, uint32_t next_reg_pc,
	const call_site& site, bool drop_shared_frame_base, bool pop_pending_callee, bool tail_site, bool slot_keeps, uint32_t cs_idx) {
	if (callee_val.raw_storage_index() != script_value::TYPEID_FUNCTION) { return reg_ctor_outcome::slow; }
	const auto* thunk = callee_val.unchecked_function_node().script;
	if (!thunk || thunk->eng != engine_ ||
	    thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn) {
		return reg_ctor_outcome::slow;
	}
	const script_defined_function& fn = *thunk->payload.fn;
	if (!enters_by_plan(fn)) { return reg_ctor_outcome::slow; }
	chunk* const body = static_cast<chunk*>(fn.backend_body_cache.get());
	if (!body || !enters_in_registers(*body) || body->needs_frame_env ||
	    !code_answers_access(*body, fn)) {
		return reg_ctor_outcome::slow;
	}
	if (tail_site && body == caller.code && reg_self_tail_call_splices(caller, args_base, fn.captures_ptr())) { return reg_ctor_outcome::slow; }
	if (!body->entry_plan.built) { plan_function_entry(fn, *body); }
	const chunk::function_plan& plan = body->entry_plan;
	if (!plan.built || plan.table.argc != argc ||
	    plan.parameters != fn.shared_parameters.get() || plan.return_type != fn.return_type.get()) {
		return reg_ctor_outcome::slow;
	}
	if (plan.table.has_place && plain_frame_plan_out_of_line(fn, *body) != 3) {
		return reg_ctor_outcome::slow;
	}
	if (current_call_depth_ >= register_depth_gate() ||
	    call_records_top_ >= call_records_.size() || budget_tick_ >= 1023 || call_memory_tripped()) {
		return reg_ctor_outcome::slow;
	}
	const bool kept = slot_keeps && !plan.table.has_place && !debug_hook_;   // the caller's own variable, which nothing the call runs reaches, outlives it
	strong_ptr<script_function_node> pin;
	if (!kept) { pin = detail::strong_from_object(const_cast<script_function_node*>(&callee_val.unchecked_function_node())); }
	const bool places = plan.table.has_place && cs_idx != k_invalid_u32 && caller.reg->call_sites[cs_idx].placings;   // the site's words place them from here on
	const bool bound = !plan.table.has_place
		? reg_table_binds(plan.table, stack_.data() + args_base, argc, false)
		: places ? reg_bind_site_args(plan.table, fn.parameters(), *body, caller, site, args_base, static_cast<uint16_t>(cs_idx))
		: reg_bind_place_args(plan.table, fn.parameters(), *body, caller, site, args_base, argc);
	if (!bound) { return reg_ctor_outcome::slow; }
	if (places && caller.reg) {
		reg_call_site& placed = const_cast<reg_call_site&>(caller.reg->call_sites[cs_idx]);
		if (placed.placed_for == &plan.table) { placed.cached_epoch = plan.serial; }   // a later body's plan may stand at the table's address
	}
	if (drop_shared_frame_base) {
		stack_[frame_base].unchecked_drop_shared_object();
	}
	if (pop_pending_callee) {
		pending_callees_.pop_back();
	}
	caller.ip = call_ip;
	caller.reg_pc = next_reg_pc;
	call_record& rec = push_reg_function_frame(caller, fn, body, kept ? nullptr : &pin, frame_base, args_base, argc);
	rec.reg_call = 1;
	rec.reg_land = ret_land;
	if (kept && caller.reg && rec.env_untouched && !fn.captures_this && plan.form.scope_state == static_cast<uint8_t>(detail::member_scope_state::none)) {   // as a named function's frame: the loop's own return leaves it
		rec.reg_call = 2;
		rec.f.plain_exit = 1;
	}
	*ctx.fp = &rec.f;
	return reg_ctor_outcome::entered_reg;
}

// The result of a callback that ran in the chain alone, from the register its return's word names, and the frame's end: a plain return's, but for the
// caller, who is the builtin
JAI_FORCEINLINE script_value vm_backend::take_callback_result(call_record& rec) {
	frame& f = rec.f;
	const reg_insn* const pc = f.reg->code.data() + f.reg_pc;
	script_value result = make_null();
	if (pc->op() == reg_op::r_ret_s || pc->op() == reg_op::r_ret_v) { result = std::move(stack_[f.window_base + pc->a()]); }
	f.return_type = nullptr;
	f.return_conv_class = 0;
	if (rec.locals.is_method || !reg_release_owned(f)) [[unlikely]] {
		reg_sync(f, pc);
		pop_script_frame_core(rec);
		return result;
	}
	stack_.count = f.stack_base;
	if (f.stack_base < stack_.minted_elem_top) [[unlikely]] { retire_minted_elem_places(f.stack_base); }
	--current_call_depth_;
	--call_records_top_;
	frames_.pop_back();
	frame_unit_sync();
	return result;
}

// a by-value row over the argument that stands in its slot, taken as the row's
JAI_FORCEINLINE bool vm_backend::reg_row_binds(const chunk::plan_table& table, size_t i, script_value& arg) noexcept {
	if (table.kind[i] == chunk::plan_table::k_place) { return true; }   // placed for this table (reg_call_site::placed_for)
	if (arg.holds_place()) {
		if (arg.place_record()->local) { script_value::unchecked_copy_over_trivial(&arg, *arg.place_record()->local); }   // placed for another callee of the site
		else if (table.kind[i] != chunk::plan_table::k_object) { reg_placed_value(arg); }   // one an object row converts stays: its constructor's T& binds the element
	}
	else if (arg.raw_storage_index() == script_value::TYPEID_REFERENCE) { reg_shared_value(arg, (table.object_rows >> i) & 1u); }
	if (land_var_scalar(table, i, arg)) { return true; }
	const uint64_t held = arg.header_word();
	const uint8_t kind = script_value::header_kind(held);
	if (held == table.word[i] || held == table.bare[i]) { return true; }
	const bool object = kind == script_value::TYPEID_OBJECT && ((table.object_rows >> i) & 1u) && !arg.is_shared_ptr_type();   // no other row takes one
	return object ? object_row_takes(table, i, arg) : plan_row_takes(table, i, arg) || reg_detail::function_row_takes(table, i, arg, engine_, !parallel_worker_);
}

JAI_FORCEINLINE bool vm_backend::reg_table_binds(const chunk::plan_table& table, script_value* args, size_t argc, bool operand) noexcept {
	for (size_t i = 0; i < argc; ++i) {
		if (operand && args[i].raw_storage_index() == script_value::TYPEID_NULL && table.kind[i] != chunk::plan_table::k_var) { return false; }   // a null beside an operator is the general operation's
		if (!reg_row_binds(table, i, args[i])) { return false; }
	}
	return true;
}

// a by-value argument that is no plain scalar, pushed: a handle (true) of the builtin's own moves, anything else is copied
JAI_FORCEINLINE bool vm_backend::push_callback_value(script_value& a, bool owned) {
	const bool handle = a.raw_storage_index() == script_value::TYPEID_OBJECT && a.is_shared_ptr_type();
	if (handle && owned) { stack_.push_back(std::move(a)); } else { stack_.push_back(a); }
	return handle;
}

// The arguments on the stack from base on, each its parameter: looked at once, as it is pushed, where its row takes it as it is or a var takes a
// scalar, a string or a handle
JAI_FORCEINLINE bool vm_backend::bind_callback_arguments(const script_defined_function& function, const chunk& body, const callback_arguments& args, size_t base) {
	const chunk::plan_table& table = body.entry_plan.table;
	uint32_t open = 0;
	if (!args.references && !table.has_place) {
		for (size_t i = 0; i < args.count; ++i) {
			script_value& a = *args.values[i];
			const uint64_t held = a.header_word();
			if (value_stack::dtor_elidable(a)) {
				stack_.push_bits(a);
				if (held == table.word[i] || held == table.bare[i] || land_var_scalar(table, i, stack_.back())) { continue; }
			} else {
				const bool handle = push_callback_value(a, (args.owned >> i) & 1u);
				if (held == table.word[i] || held == table.bare[i]) { continue; }
				if (table.kind[i] == chunk::plan_table::k_var && table.tag[i] && (handle || script_value::header_kind(held) == script_value::TYPEID_STRING)) {
					detail::var_stamp(stack_.back(), type_info_ptr{const_cast<type_info*>(table.tag[i])}, engine_);
					continue;
				}
			}
			open |= 1u << i;
		}
		if (!open) { return true; }
	}
	return bind_callback_rest(function, body, args, base, open);
}

// The rows open: over arguments that all stand; with a T& position none is pushed yet, its place is made as it is, and every row is open. False:
// nothing changed that the call by the function value would see
JAI_NOINLINE bool vm_backend::bind_callback_rest(const script_defined_function& function, const chunk& body, const callback_arguments& args, size_t base, uint32_t open) {
	const chunk::plan_table& table = body.entry_plan.table;
	bool bound = true;
	if (!open) {
		for (size_t i = 0; bound && i < args.count; ++i) {
			if (table.kind[i] == chunk::plan_table::k_place || ((args.references >> i) & 1u)) {
				bound = bind_callback_reference(function, body, args, i, base + i);
			} else {
				push_callback_value(*args.values[i], (args.owned >> i) & 1u);
				open |= 1u << i;
			}
		}
	}
	const bool stand = bound;
	for (uint32_t left = open; bound && left; left &= left - 1) {
		const size_t i = static_cast<size_t>(std::countr_zero(left));
		bound = reg_row_binds(table, i, stack_[base + i]);
	}
	if (bound || (stand && table.proven_over && decide_bound_aliases(table, function, stack_.data() + base) &&
	              reg_table_binds_slow(table, stack_.data() + base, args.count, false))) {
		return true;
	}
	for (size_t i = 0; base + i < stack_.size(); ++i) {   // a handle that moved left its variable empty, as an element's place finds its own
		if ((((args.owned & ~args.references) >> i) & 1u) && !args.values[i]->header_word() && !value_stack::dtor_elidable(stack_[base + i])) { *args.values[i] = std::move(stack_[base + i]); }
	}
	stack_.truncate(base);
	return false;
}

// a pooled record's frame as the entry of a nested loop, whose return doors read the frame's own return type and leave the pop to who pushed it
JAI_FORCEINLINE void vm_backend::become_entry(call_record& rec) noexcept {
	rec.reg_call = 0;
	rec.f.plain_accept = 0;
	rec.f.return_type = rec.return_type;
	rec.f.return_conv_class = rec.return_conv_class;
}

JAI_FORCEINLINE void vm_backend::leave_entry(call_record& rec) {
	if (is_unwinding_ && !trace_captured_) [[unlikely]] { capture_stack_trace(); }
	has_return_value_ = false;
	rec.f.return_type = nullptr;
	rec.f.return_conv_class = 0;
	pop_script_frame_core(rec);
}

JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_call_slot_fn(
	dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
	uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc) {
	const reg_call_site& cs = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt = caller_rc->call_runtime[cs_idx];
	const size_t args_base = f.window_base + arg_base;
	if (cs.flags & k_rcall_probed) {
		if (pending_callees_.empty()) { return reg_ctor_outcome::slow; }
		const script_value& pv = pending_callees_.back().value;
		if (pv.raw_storage_index() != script_value::TYPEID_FUNCTION) { return reg_ctor_outcome::slow; }
		return reg_enter_script_function(ctx, f, caller_rc, pv, args_base, args_base,
		                                 cs.argc, cs.ret_land, rt.call_ip, next_reg_pc,
		                                 f.code->call_sites[rt.site_idx], false, true, (cs.flags & k_rcall_tail) != 0, false, cs_idx);
	}
	const script_value* const callee = reg_value_callee(f, cs, rt);
	if (!callee) { return reg_ctor_outcome::slow; }
	return reg_enter_script_function(ctx, f, caller_rc, *callee, args_base, args_base,
	                                 cs.argc, cs.ret_land, rt.call_ip, next_reg_pc,
	                                 f.code->call_sites[rt.site_idx], false, false, (cs.flags & k_rcall_tail) != 0, callee == stack_.data() + f.window_base + cs.recv_reg, cs_idx);
}

JAI_NOINLINE op_status vm_backend::reg_exec_closure(frame& f, uint16_t proto_idx, uint8_t dst_reg, uint32_t source_ip) {
	const closure_proto& proto = f.code->closure_protos[proto_idx];
	if (!reference_mode_ && !parallel_worker_ && !proto.namespace_view &&
	    proto.lambda && !proto.lambda->null_chain && !environment_->parent_raw()) [[likely]] {
		const bool has_default = proto.default_capture != static_cast<uint8_t>(lambda_expr::capture_default::none);
		const auto kept_for_receiver = [&]() {
			const class_definition* const receiver = f.locals && f.locals->is_method && f.this_inst ? f.this_inst->get_class_definition() : nullptr;
			return receiver && detail::capture_check_kept_for(*proto.lambda,
			    detail::capture_check_key{receiver, class_definition_epoch_ ? *class_definition_epoch_ : 0, layout_gen_ ? *layout_gen_ : 0});
		};
		// a default capture takes nothing where the lambda names nothing around it, or the names were last found to be the program's (default_capture_takes_nothing)
		const auto takes_nothing = [&]() {
			if (!has_default) { return proto.lambda->capture_list_verified; }
			return proto.used_variables.empty() || (proto.convert_state != 1 && ((proto.lambda->capture_list_verified && f.locals && !f.locals->is_method) || kept_for_receiver()));
		};
		// Fast path 1: capture-free closure already minted in mint_cache
		if (!proto.captures_this && !proto.uses_instance && proto.captures.empty() && proto.outer_slot_plan.empty() &&
		    proto.lambda->mint_cache && takes_nothing() &&
		    proto.lambda->mint_cache->unit == current_unit() &&
		    proto.lambda->mint_cache->access_class == written_in_class(f)) {
			script_value& into = stack_[f.window_base + dst_reg];
			script_value& last = proto.lambda->minted_value;
			const bool keeps = !limits_->memory_armed();   // a charge is one value's, from its making to its end
			if (keeps && last.raw_storage_index() == script_value::TYPEID_FUNCTION) {   // two living closures are never one function
				const bool lands_on_it = into.raw_storage_index() == script_value::TYPEID_FUNCTION && &into.unchecked_function_node() == &last.unchecked_function_node();
				if (last.unchecked_function_count() == (lands_on_it ? 2u : 1u)) {
					if (!lands_on_it) { into = last; }
					return {};
				}
			}
			script_callable payload;
			payload.kind = script_callable::kind_type::function;
			payload.fn = proto.lambda->mint_cache;
			script_value made = script_value::make_function(script_callable_thunk{engine_, std::move(payload)}, engine_);
			if (keeps) { last = made; }
			into = std::move(made);
			return {};
		}
		// Fast path 2: warmed converted closure (inline captures, single function allocation)
		if (proto.convert_state == 1 && proto.converted && f.locals && f.window_backed &&
		    !proto.lambda->names_class_static) {
			const closure_proto::converted_form& form = *proto.converted;
			const class_definition* const written_in = written_in_class(f);
			const bool verified = (has_default ? form.all_used_in_ids || (proto.lambda->capture_list_verified && !f.locals->is_method) : proto.lambda->capture_list_verified) || kept_for_receiver();
			const bool this_ok = !form.captures_this ||
				(form.member_class == written_in && f.locals->is_method && f.locals->this_object_ptr &&
				 f.locals->this_object_ptr->raw_storage_index() == script_value::TYPEID_OBJECT);
			if (verified && this_ok && form.unit_id == current_unit().id &&
			    form.outer_slot_end <= f.window_live && form.body_chunk->access_class == written_in && !form.body_chunk->outdated) [[likely]] {
				auto converted = std::make_shared<script_defined_function>(
					"<lambda>", form.shared_params, proto.lambda->return_type, proto.body,
					proto.lambda->local_count, form.has_reference_parameters);
				converted->unit = current_unit();
				converted->saved_source = proto.lambda->saved_source;
				converted->access_class = const_cast<class_definition*>(written_in);
				converted->backend_body_cache = form.body_chunk;
				converted->backend_return_conv.store(form.return_conv, std::memory_order_relaxed);
				converted->backend_lean_bind.store(form.lean_bind, std::memory_order_relaxed);
				converted->backend_frame_plan.store(form.frame_plan, std::memory_order_relaxed);
				converted->backend_lean_kinds.store(form.lean_kinds, std::memory_order_relaxed);
				if (form.captures_this) {
					converted->captured_this = f.locals->get_this().deref();
					converted->captures_this = true;
				}
				converted->is_converted = true;
				converted->captures_storage.ids = form.ids;
				converted->captures_storage.by_ref_mask = form.by_ref_mask;
				if (form.by_ref_mask) { note_shared_cells(f, proto); }
				script_value* const wslots = stack_.data() + f.slots_at();
				const size_t n = form.outer_slots.size();
				for (size_t k = 0; k < n; ++k) {
					script_value& source = wslots[form.outer_slots[k]];
					if (form.by_reference[k]) {
						converted->captures_storage.push_back(share_env_ref(source));
						continue;
					}
					if (source.raw_storage_index() != script_value::TYPEID_REFERENCE) [[likely]] {
						const size_t sk = source.raw_storage_index();
						if (form.read_only[k] &&
						    (sk == script_value::TYPEID_INT || sk == script_value::TYPEID_FLOAT ||
						     sk == script_value::TYPEID_BOOL || sk == script_value::TYPEID_CHAR ||
						     sk == script_value::TYPEID_STRING || sk == script_value::TYPEID_NULL)) [[likely]] {
							converted->captures_storage.push_back(source);
							continue;
						}
						script_value copy = detail::clone_for_capture(source);
						const size_t ck = copy.raw_storage_index();
						const bool plain = form.read_only[k] &&
						    (ck == script_value::TYPEID_INT || ck == script_value::TYPEID_FLOAT ||
						     ck == script_value::TYPEID_BOOL || ck == script_value::TYPEID_CHAR ||
						     ck == script_value::TYPEID_STRING || ck == script_value::TYPEID_NULL);
						converted->captures_storage.push_back(plain ? std::move(copy) : script_value::make_cell_reference(std::move(copy), engine_));
						continue;
					}
					script_value copy = detail::clone_for_capture(source.deref());
					const size_t ck = copy.raw_storage_index();
					const bool plain = form.read_only[k] &&
					    (ck == script_value::TYPEID_INT || ck == script_value::TYPEID_FLOAT ||
					     ck == script_value::TYPEID_BOOL || ck == script_value::TYPEID_CHAR ||
					     ck == script_value::TYPEID_STRING || ck == script_value::TYPEID_NULL);
					converted->captures_storage.push_back(plain ? std::move(copy) : script_value::make_cell_reference(std::move(copy), engine_));
				}
				script_callable payload;
				payload.kind = script_callable::kind_type::function;
				payload.fn = std::move(converted);
				stack_[f.window_base + dst_reg] = script_value::make_function(script_callable_thunk{engine_, std::move(payload)}, engine_);
				if (!f.reg) [[unlikely]] {
					stack_.count = f.window_base + dst_reg + 1;
					f.ip = source_ip + 1;
				}
				return {};
			}
		}
	}
	// Cold / first-mint / general closure fallback
	const size_t op_top = f.window_base + dst_reg;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_exec_closure: managed value leaked above dst_reg");
	}
#endif
	stack_.count = op_top;
	f.ip = source_ip;
	const op_status st = exec_closure(f, f.code->code[source_ip]);
	if (st == op_status::failed || is_unwinding_) { return st; }
	if (!f.reg) [[unlikely]] {
		f.ip = source_ip + 1;
		return {};
	}
	const size_t need = f.window_base + f.reg->frame_size;
	if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
	stack_.fill_zero_short_to(need);
	return {};
}

JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_call_method_field(
	dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
	uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc) {
	const reg_call_site& cs = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt = caller_rc->call_runtime[cs_idx];
	const size_t frame_base = f.window_base + cs.recv_reg;
	const script_value& rv = stack_[frame_base];
	if (rv.raw_storage_index() == script_value::TYPEID_FUNCTION && (cs.flags & k_rcall_probed)) {   // the probe took it
		return reg_enter_script_function(ctx, f, caller_rc, rv, frame_base, f.window_base + arg_base, cs.argc, cs.ret_land, rt.call_ip, next_reg_pc, f.code->call_sites[rt.site_idx], false);
	}
	if ((rv.raw_storage_index() != script_value::TYPEID_OBJECT && !reg_receiver_named(cs, rt, stack_[frame_base])) || rv.unchecked_object_count() < 2) {
		return reg_ctor_outcome::slow;
	}
	script_value::object_holder* const h = rv.unchecked_object_handle().get();
	if (!h || !h->is_instance()) { return reg_ctor_outcome::slow; }
	class_instance* const inst = h->unchecked_instance();
	const class_definition* const cd = inst->get_class_definition();
	if (cd != cs.cached_cd || rt.cached_field_slot == 0xFFFFFFFFu) {
		return reg_ctor_outcome::slow;
	}
	assert(cd->method_epoch() == cs.cached_epoch && "a class changed under a warm site");
	const script_value* const fv = inst->field_slot_value(rt.cached_field_slot);
	if (!fv || fv->raw_storage_index() != script_value::TYPEID_FUNCTION) {
		return reg_ctor_outcome::slow;
	}
	return reg_enter_script_function(ctx, f, caller_rc, *fv, frame_base, f.window_base + arg_base,
	                                 cs.argc, cs.ret_land, rt.call_ip, next_reg_pc,
	                                 f.code->call_sites[rt.site_idx], true);
}

JAI_NOINLINE vm_backend::reg_ctor_outcome vm_backend::reg_exec_call_val(
	dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
	uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc) {
	const reg_call_site& cs = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt = caller_rc->call_runtime[cs_idx];
	const size_t frame_base = f.window_base + cs.recv_reg;
	if (!debug_hook_ && !reference_mode_ && !parallel_worker_) {
		const script_value& raw_callee = stack_[frame_base];
		const script_value* cv = &raw_callee;
		if (cv->raw_storage_index() == script_value::TYPEID_REFERENCE && lane_deref_silent(*cv)) {
			cv = &cv->deref();
		}
		if (cv->raw_storage_index() == script_value::TYPEID_FUNCTION) {
			const reg_ctor_outcome entered = reg_enter_script_function(
				ctx, f, caller_rc, *cv, frame_base, f.window_base + arg_base,
				cs.argc, cs.ret_land, rt.call_ip, next_reg_pc,
				f.code->call_sites[rt.site_idx], false, false, false, false, cs_idx);
			if (entered == reg_ctor_outcome::entered_reg) [[likely]] { return entered; }
			if (reg_call_again(f, rt.call_ip, cv->unchecked_function_node().script != nullptr)) { return reg_exec_call_val(ctx, f, caller_rc, cs_idx, arg_base, next_reg_pc); }
		}
	}
	if (cs.placed) { reg_unplace_args(*caller_rc, cs_idx, f.window_base, SIZE_MAX); }
	const size_t op_top = f.window_base + arg_base + cs.argc;
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = frame_base; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	f.ip = rt.call_ip;
	const op_status st = exec_call(f, f.code->code[rt.call_ip]);
	if (st == op_status::failed) [[unlikely]] { return reg_ctor_outcome::failed; }
	if (is_unwinding_) [[unlikely]] { return switch_to_ ? reg_ctor_outcome::slow : reg_ctor_outcome::unwinding; }
	if (switch_to_) { return reg_ctor_outcome::slow; }
	reg_land_returned_call(f, rt.call_ip, rt.post_op, cs.ret_land);
	return is_unwinding_ ? reg_ctor_outcome::unwinding : reg_ctor_outcome::slow;
}

// The bound C++ method the site met before (call_site::nat_hit), on the object in hand or the one a quiet reference names, over the arguments where they
// stand; its result stands in their place. Nothing: the general call's (a class not met yet, a script's method, a shape the method's body declines)
JAI_NOINLINE std::optional<op_status> vm_backend::reg_call_host_method(frame& f, uint32_t call_ip, size_t op_top) {
	const vm_instruction& source = f.code->code[call_ip];
	if (source.op != opcode::op_call_method || parallel_worker_ || debug_hook_ || reference_mode_ || profile_) { return std::nullopt; }
	const call_site& site = f.code->call_sites[source.b];
	if (!site.nat_cd || !site.nat_hit.entry || !site.nat_field_free || site.in_place_check ||
	    (site.receiver_symbol != UINT64_MAX && !(f.code->builtin_indexed && site.bi_string == builtin_method_registries::k_no_builtin))) { return std::nullopt; }
	const size_t args_base = op_top - source.a;
	const script_value& given = stack_[args_base - 1];
	const script_value* const receiver = given.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(given) : &given;
	if (!receiver || receiver->raw_storage_index() != script_value::TYPEID_OBJECT) { return std::nullopt; }
	script_value::object_holder* const holder = receiver->unchecked_object_handle().get();
	if (!holder || !holder->is_instance()) { return std::nullopt; }
	class_instance* const inst = holder->unchecked_instance();
	class_definition* const cd = inst->get_class_definition();
	if (cd != site.nat_cd || site.nat_stamp != (cd->is_script_class() ? cd->method_epoch() : cd->native_stamp()) || site.nat_shape != cd->field_shape_epoch()) { return std::nullopt; }
	void* const self = detail::host_method_self(inst, site.nat_hit);
	if (!self) { return std::nullopt; }
	f.ip = call_ip;
	stack_.count = op_top;
	script_value out = make_null();
	try {
		JAI_CENSUS(call_native_lane);
		const host_site_call run{*this, args_base - 1};
		if (!(*static_cast<const class_definition::native_entry*>(site.nat_hit.entry))(self, *receiver, stack_.data() + args_base, source.a, out)) { return std::nullopt; }
	} catch (...) {
		return call_threw(args_base - 1);
	}
	stack_.truncate(args_base - 1);
	stack_.push_back(std::move(out));
	return op_status{};
}

JAI_NOINLINE op_status vm_backend::exec_reg_call_method_slow(frame& f, const reg_chunk* caller_rc, uint16_t cs_idx, uint8_t arg_base) {
	const reg_call_site& cs_c = caller_rc->call_sites[cs_idx];
	const reg_call_runtime& rt_c = caller_rc->call_runtime[cs_idx];
	if (reg_call_again(f, rt_c.call_ip, rt_c.kind != 0)) { return reg_run_word_again(f); }
	if (rt_c.kind == 5) { ++cells_counters_.general_named_calls; }
	if (cs_c.placed) { reg_unplace_args(*caller_rc, cs_idx, f.window_base, SIZE_MAX); }
	const size_t op_top = f.window_base + arg_base + cs_c.argc;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_loop: managed value leaked above method call args");
	}
#endif
	if (rt_c.kind == 0 && !has_live_elem_places()) {
		if (const std::optional<op_status> called = reg_call_host_method(f, rt_c.call_ip, op_top)) {
			if (*called == op_status::failed || is_unwinding_) { return *called; }
			reg_land_returned_call(f, rt_c.call_ip, rt_c.post_op, cs_c.ret_land);
			return {};
		}
	}
	const uint64_t classes_at = layout_serial();
	class_definition* field_probe_cd = nullptr;
	uint64_t field_probe_epoch = 0;
	if (rt_c.kind == 0 && !debug_hook_ && !reference_mode_ && !parallel_worker_) {
		const script_value* rv = &stack_[f.window_base + cs_c.recv_reg];
		if (rv->raw_storage_index() == script_value::TYPEID_REFERENCE) { rv = reference_ends_nothing(*rv) ? reg_detail::silent_referent(*rv) : nullptr; }
		if (rv && rv->raw_storage_index() == script_value::TYPEID_OBJECT) {
			if (auto* h = rv->unchecked_object_handle().get(); h && h->is_instance()) {
				field_probe_cd = h->unchecked_instance()->get_class_definition();
				if (field_probe_cd) { field_probe_epoch = field_probe_cd->method_epoch(); }
			}
		}
	}
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = f.window_base + cs_c.recv_reg; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	f.ip = rt_c.call_ip;
	const vm_instruction& source = f.code->code[rt_c.call_ip];
	const vm_instruction ins = source.op == opcode::op_call_builtin ? vm_instruction{opcode::op_call_method, source.a, source.b, 0} : source;
	const bool operates = ins.op == opcode::op_class_operator;
	op_status st{};
	if (operates) {
		st = exec_class_operator(f, ins);
		if (st == op_status::failed || is_unwinding_) { return st; }
		if (f.ip != rt_c.call_ip) {   // a compound's general form stored its result itself: on behind the store
			++f.ip;
			switch_to_ = &f;
			return {};
		}
	} else if (!debug_hook_ && !reference_mode_) {
		if (frame* callee = enter_lean_method_call(f, ins)) {
			switch_to_ = callee;
		}
	}
	if (!operates && !switch_to_) {
		st = exec_call_method_general(f, ins);
		if (st == op_status::failed || is_unwinding_) { return st; }
	}
	if (switch_to_) {
		if (f.reg && !reference_mode_ && !debug_hook_ && switch_to_ != &f && call_records_top_ > 0 && !(operates && has_custom_binary_ops_)) {
			chunk* const callee_body = switch_to_->code;
			call_record& pushed = *call_records_[call_records_top_ - 1];
			if (&pushed.f == switch_to_ && callee_body && enters_in_registers(*callee_body) &&
			    !callee_body->needs_frame_env &&
			    !pushed.ctor_frame && !pushed.ctor_exit && !pushed.ctor_result_stamp &&
			    pushed.locals.is_method && pushed.locals.this_object_ptr &&
			    pushed.locals.this_object_ptr->raw_storage_index() == script_value::TYPEID_OBJECT) {
				const strong_ptr<script_value::object_holder>& h = pushed.locals.this_object_ptr->unchecked_object_handle();
				if (h && h->is_instance()) {
					const class_definition* const cd = h->unchecked_instance()->get_class_definition();
					if (cd && !cd->has_native_methods() && !(cd->is_cpp_class() && !cd->get_parent_classes().empty())) {
						reg_keep_method(f, cs_idx, 3, cd, callee_body, classes_at);
					}
				}
			} else if (&pushed.f == switch_to_ && !pushed.locals.is_method && !pushed.ctor_frame &&
			           field_probe_cd && layout_serial() == classes_at && field_probe_cd->method_epoch() == field_probe_epoch) {
				reg_keep_function_field(f, cs_idx, field_probe_cd);
			}
		}
		return {};
	}
	reg_land_returned_call(f, rt_c.call_ip, rt_c.post_op, cs_c.ret_land);
	return {};
}

JAI_NOINLINE op_status vm_backend::exec_reg_ret_void(dispatch_ctx& ctx, uint32_t source_ip, bool& entry_done) {
	frame& f = **ctx.fp;
	f.ip = source_ip;
	entry_done = false;
	if (call_records_top_ == ctx.records_base) {
		entry_done = true;
		return entry_return_finish(f, make_null(), 0);
	}
	return return_with_result(*ctx.fp, make_null(), 0);
}

// A yield: the frame parks with its operands over its slots and no register form, the layout whatever reads, saves or clones a suspended
// coroutine knows; its resume attaches it again (attach_reg_frame)
JAI_NOINLINE op_status vm_backend::exec_reg_yield(frame& f, uint32_t source_ip, uint8_t depth) {
	assert(f.reg->operand_base == f.reg->frame_slots && "a coroutine's body keeps no loop constant: its operands park over its slots as they stand");
	f.ip = source_ip;
	stack_.count = f.window_base + f.reg->operand_base + depth;
	const uint32_t far_slots = std::exchange(f.standing.far_slots, 0u);
	f.window_base -= far_slots;
	const bool failed = exec_yield_dispatch(f, f.code->code[source_ip]) == op_status::failed;
	if (failed || is_unwinding_) [[unlikely]] {   // the frame's handler goes on in its registers
		f.window_base += far_slots;
		f.standing.far_slots = far_slots;
		return failed ? op_status::failed : op_status{};
	}
	f.reg = nullptr;
	return {};
}

JAI_NOINLINE op_status vm_backend::exec_reg_halt(dispatch_ctx& ctx, uint32_t source_ip, bool& entry_done) {
	frame& f = **ctx.fp;
	f.ip = source_ip;
	entry_done = false;
	if (call_records_top_ == ctx.records_base) {
		entry_done = true;
		return {};
	}
	return fall_off_script_frame(*ctx.fp);
}

// Execute one escaped general-form stack op IN PLACE on a register frame.
// Precondition: caller wrote all live operands into [window_base + operand_base .. + aux - 1].
// The frame the loop runs next holds registers (attached here when its body has a register form); false: the dispatcher takes it
JAI_NOINLINE bool vm_backend::reg_frame_active(dispatch_ctx& ctx) {
	frame* const fr = *ctx.fp;
	if (!fr->reg && fr->standing.deopted < k_reg_stays && fr->window_backed && fr->code && fr->code->reg_body) { attach_reg_frame(*fr); }
	if (fr->reg) [[likely]] { return true; }
	reg_trampoline_ = true;
	return false;
}

// A register call's return: the record and its window go, and ret_val lands where the caller's call put its result
JAI_NOINLINE vm_backend::reg_return vm_backend::reg_pop_to_caller(dispatch_ctx& ctx, call_record& rec, script_value& ret_val, bool trivial_scalar, bool is_void, const reg_insn* pc) {
	reg_sync(rec.f, pc);   // its locals die at the return
	const uint8_t dst_reg = static_cast<uint8_t>(rec.reg_land), want = static_cast<uint8_t>(rec.reg_land >> 8);
	frame* const caller = rec.caller;
	const size_t sb = rec.f.stack_base;
	const bool own_environment = !rec.env_untouched;
	if (own_environment) [[unlikely]] { reg_leave_env(rec); }
	if (rec.ctor_frame) [[unlikely]] {
		assert(!rec.this_borrowed && rec.ctor_exit == ctor_exit_context && rec.locals.is_method);
		script_value::unchecked_relocate(&ret_val, rec.locals.this_object_ptr.get());
		rec.locals.this_object_ptr->unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		rec.locals.is_method = false;
		detail::construction_completed(ret_val);
		if (rec.ctor_result_stamp && ret_val.raw_storage_index() == script_value::TYPEID_OBJECT) {
			ret_val.set_type_info(type_info_ptr{rec.ctor_result_stamp});
		}
		ctor_contexts_.pop_back();
		rec.ctor_exit = 0;
		rec.ctor_result_stamp = nullptr;
		rec.ctor_frame = false;
		trivial_scalar = false;
		is_void = false;
	} else if (rec.locals.is_method) {
		if (rec.this_borrowed) {
			rec.locals.this_object_ptr->unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			rec.this_borrowed = false;
		} else {
			release_record_receiver(*rec.locals.this_object_ptr);
		}
		rec.locals.is_method = false;
	}
	if (rec.f.side_bases_saved) [[unlikely]] {
		pop_frame_side_state(rec.f);
	} else if (stack_.size() > sb) {
		stack_.truncate_window(sb);
	}
	if (pending_callees_.size() > rec.f.pending_base) [[unlikely]] {
		reg_detail::truncate_detached(pending_callees_, rec.f.pending_base);
	}
	if (own_environment && rec.f.entry_env) [[unlikely]] { rec.f.entry_env = nullptr; }
	rec.f.captures = nullptr;
	release_record_pin(rec);
	rec.f.this_inst = nullptr;
	--current_call_depth_;
	frames_.pop_back();
	frame_unit_sync();
	--call_records_top_;
	*ctx.fp = caller;
	if (is_unwinding_) [[unlikely]] { return reg_return::unwinding; }
	if (!caller->reg) [[unlikely]] {
		land_call_result(*caller, std::move(ret_val));
		reg_trampoline_ = true;
		return reg_return::trampoline;
	}
	stack_.fill_zero_short_to(caller->window_base + caller->reg->frame_size);
	if (dst_reg == k_reg_none) {
		if (!value_stack::dtor_elidable(ret_val)) [[unlikely]] {
			ret_val = make_null();
			if (is_unwinding_) [[unlikely]] { return reg_return::unwinding; }
		}
		return reg_return::resumed;
	}
	script_value& landed = stack_[caller->window_base + dst_reg];
	if (value_stack::dtor_elidable(landed)) [[likely]] {
		if (trivial_scalar) {
			landed.assign_trivial(ret_val);
		} else {
			script_value::unchecked_relocate(&landed, &ret_val);
			ret_val.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		}
	} else {
		if (landed.holds_place()) [[unlikely]] { retire_elem_place_slot(landed); }
		if (is_void) { landed = make_null(); } else { landed = std::move(ret_val); }
		if (is_unwinding_) [[unlikely]] { return reg_return::unwinding; }
	}
	if (want && !reg_kind_holds(stack_[caller->window_base + dst_reg].header_word(), want) && reg_result_exit(*caller, dst_reg, want)) [[unlikely]] {   // the caller's call predicted another kind
		reg_trampoline_ = true;
		return reg_return::trampoline;
	}
	return reg_return::resumed;
}

JAI_NOINLINE void vm_backend::reg_clear_value(script_value& v) {
	if (v.holds_place()) [[unlikely]] { retire_elem_place_slot(v); }
	v = make_null();
}

#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
void vm_backend::assert_other_registers_trivial(const frame& f) const noexcept {
	const std::vector<uint8_t>& managed = f.reg->managed_slots;
	for (size_t at = f.window_base; at < stack_.size(); ++at) {
		if (value_stack::dtor_elidable(stack_[at]) || std::find(managed.begin(), managed.end(), at - f.window_base) != managed.end()) { continue; }
		std::fprintf(stderr, "a return's unlisted register %zu of %zu holds storage %zu\n", at - f.window_base, static_cast<size_t>(f.reg->frame_size), static_cast<size_t>(stack_[at].raw_storage_index()));
		std::abort();
	}
}
#endif

// The slots of a returning frame that may own a value, last first, then what stands below its window: what a count alone releases goes here, and so
// does a place, which owns nothing. false: a release that may run code is left, to reg_release_window. Apart from the loop, which keeps its registers
JAI_NOINLINE bool vm_backend::reg_release_owned(const frame& f) noexcept {
	script_value* const cells = stack_.data();
	const auto goes = [cells](script_value& s) {
		if (value_stack::dtor_elidable(s) || s.unchecked_drop_if_shared()) { return true; }
		if (!s.holds_place()) { return false; }
		script_value::reference_place* const place = s.place_record();
		if (place->counts() && place->elem_pos == static_cast<size_t>(&s - cells)) [[unlikely]] { value_stack::retire_elem_place_fast(*place); }
		s.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return true;
	};
	script_value* const window = cells + f.window_base;
	for (const uint8_t slot : f.reg->managed_slots) { if (!goes(window[slot])) { return false; } }
	for (script_value* below = window; below != cells + f.stack_base;) { if (!goes(*--below)) { return false; } }
	return true;
}

JAI_NOINLINE void vm_backend::reg_release_window(frame& f, const reg_insn* pc) {
	reg_sync(f, pc);   // its locals die at the return
	for (size_t at = f.stack_base; at < stack_.size(); ++at) {   // a debugger's evaluation in a destructor would box the caller's local a place names, and the caller goes on in its registers
		if (stack_[at].holds_place() && !stack_[at].place_record()->counts()) { stack_[at].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr); }
	}
	stack_.truncate_window(f.stack_base);
}

JAI_NOINLINE bool vm_backend::reg_table_binds_slow(const chunk::plan_table& table, script_value* args, size_t argc, bool operand) noexcept {
	return reg_table_binds(table, args, argc, operand);
}

JAI_NOINLINE void vm_backend::reg_land_words(script_value* landed, int64_t bits, uint64_t header) {
	script_value result = make_null();
	result.unchecked_land_word(bits, header);
	if (landed) {
		if (landed->holds_place()) [[unlikely]] { retire_elem_place_slot(*landed); }
		*landed = std::move(result);
	}
}

// The step of a loop ITER_INIT armed (iter_state::cursor_table): the loop variable names the next element by a place, or takes a number's copy. false:
// nothing touched (a due poll, the slot holds a holder or a value of its own, a copy that is no word)
bool vm_backend::reg_iter_array(frame& f, iter_state& state, const iter_proto& proto) {
	script_array* const table = state.cursor_table;
	const size_t index = state.index, at = f.slots_at() + proto.slot;
	if (state.owner != &f || limits_->memory_tripped() || element_binding_missed()) [[unlikely]] { return false; }
	script_value& slot = stack_.slots[at];
	if (state.value_binds) {
		script_int bits = 0;
		uint64_t word = value_stack::dtor_elidable(slot) ? reg_detail::array_word(*table, index, word_of_kind_, bits) : 0;
		if (!word) { return false; }
		if (state.untyped_table) {
			if (!untyped_element_lands(proto, *table, index)) { return false; }
			if (proto.element_type) { word = script_value::kind_stamp_word(script_value::header_kind(word), proto.element_type.get()); }
		}
		slot.unchecked_land_word(bits, word);
		++cells_counters_.range_for_copy_binds;
	} else if (script_value::reference_place* const own = slot.holds_place() ? slot.place_record() : nullptr;
	           own && own->elem_array == table && own->elem_pos == at && own->elem_version == table->elem_version) [[likely]] {
		own->elem_index = index;
		if (own->elem_cells) { own->elem_cells = table->inline_element(index); }
	} else {
		type_info* const constraint = state.cursor_constraint.get();
		const type_info* const declared = proto.element_type.get();
		if (detail::range_for_declared(declared) && !(class_referent(declared) ? detail::element_declaration_settled(declared, 2, *table, constraint) : constraint == declared)) { return false; }
		if (!reg_bind_element(at, table, index, constraint)) { return false; }
	}
	++budget_tick_;
	state.index = index + 1;
	cells_counters_.iter_cursor_rows += !state.value_binds;
	return true;
}

// A region's walk goes on to its next element, which the worker's place says from here on, as exec_parallel_advance does between two runs
op_status vm_backend::note_walked_element(const iter_state& state) {
	const size_t element = parallel_schedule_->run_first + state.index;
	if (parallel_schedule_->index == element) { return {}; }
	if (detail::memory_body_starts(*limits_)) [[unlikely]] { return raise_from(detail::raise_memory_cap(*limits_)); }
	parallel_schedule_->index = element;
	return {};
}

// Such a walk's armed step, behind its note: reg_iter_step's answers
JAI_NOINLINE int vm_backend::reg_iter_noted(frame& f, iter_state& state, const iter_proto& proto, int done) {
	script_array* const table = state.container->get_array_storage().get();
	if (state.index >= table->size_inline()) { return done; }
	if (note_walked_element(state) == op_status::failed) [[unlikely]] { return -2; }
	state.cursor_table = table;
	state.value_binds = !proto.is_reference;
	const bool stepped = reg_iter_array(f, state, proto);
	state.cursor_table = nullptr;
	state.value_binds = false;
	if (!stepped) { return -1; }
	return budget_tick_ > 1023 && execution_limit_exhausted() && raise_from(execution_limit_failure()) == op_status::failed ? -2 : 2;   // behind the step, as reg_iter_step's
}

// A range-for's step with its branch decided, the words the loop goes on by: 2 the loop variable took the next element, more where the step bound
// a map binding's names too, the exit's when the range is done; -1 nothing touched, the source op runs, -2 it raised. A string's next char (its
// length read now: the body may shorten it), or an array's or a map's next element. Out of the loop, as the declaration below is: their locals cost
// every other op a spill
JAI_NOINLINE int vm_backend::reg_iter_step(frame& f, const reg_insn* pc, uint32_t source_ip) {
	const vm_instruction& step = f.code->code[source_ip];
	const int done = 2 + pc[1].sbx();
	iter_state& state = iter_states_.back();
	if (!state.is_string) {
		if (state.cursor_table) [[likely]] {
			if (state.index >= state.cursor_table->size_inline()) {
				cells_counters_.iter_cursor_rows += !state.value_binds;
				return done;
			}
			if (reg_iter_array(f, state, f.code->iter_protos[step.a])) {   // a poll that is due runs behind the step: the general one would name the rest of the elements by a holder
				if (budget_tick_ <= 1023) [[likely]] { return 2; }
				f.ip = source_ip;
				return execution_limit_exhausted() && raise_from(execution_limit_failure()) == op_status::failed ? -2 : 2;
			}
		}
		f.ip = source_ip;
		if (step.lean && state.cursor_table && iter_cursor_step(f, step)) { return f.ip == source_ip + 2 ? 2 : done; }
		if (state.coroutine || parallel_worker_ || reference_mode_) { return state.notes_by_rows ? reg_iter_noted(f, state, f.code->iter_protos[step.a], done) : -1; }
		int8_t verdict = -1;   // an array's or a map's general step, its answer taken here: it enters no frame
		if (exec_iter_next(f, step, &verdict) == op_status::failed) { return -2; }
		assert(!switch_to_);
		if (is_unwinding_) [[unlikely]] { return 2; }
		if (verdict < 0) {   // a step that pushes its answer (iter_next_untyped's)
			verdict = stack_.back().unchecked_as_bool() ? 1 : 0;
			stack_.pop_back();
		}
		if (!verdict) { return done; }
		const iter_state& stepped = iter_states_.back();
		return stepped.is_map && stepped.bound_values ? static_cast<int>(f.reg->pc_of_ip[source_ip + 6]) - static_cast<int>(pc - f.reg->code.data()) : 2;
	}
	if (state.char_word) [[likely]] {   // the loop's first char settled what its variable takes: the next one is its byte under that header
		const script_string& text = state.container->unchecked_as_string();
		if (state.index >= text.size()) { return done; }
		script_value& landing = stack_[f.slots_at() + f.code->iter_protos[step.a].slot];
		if (budget_tick_ >= 1023 || limits_->memory_tripped() || !value_stack::dtor_elidable(landing)) [[unlikely]] { return -1; }
		++budget_tick_;
		int64_t bits = 0;
		std::memcpy(&bits, &text[state.index], 1);   // a char's payload is its first byte
		++state.index;
		landing.unchecked_land_word(bits, state.char_word);
		return 2;
	}
	const iter_proto& proto = f.code->iter_protos[step.a];
	const type_info* const declared = proto.element_type.get();
	const bool as_char = declared && declared->base_type == script_value_type::jai_char_type && !declared->is_enum;
	const bool as_var = declared && declared->base_type == script_value_type::jai_any_type;
	if (state.is_utf8 || proto.is_reference || proto.slot >= f.window_live || (declared && !as_char && !as_var && declared->base_type != script_value_type::jai_null_type)) { return -1; }
	script_value& slot = stack_[f.slots_at() + proto.slot];
	if (!value_stack::dtor_elidable(slot)) [[unlikely]] { return -1; }   // what the last pass put there dies before the string is asked
	const script_string& text = state.container->unchecked_as_string();
	if (state.index >= text.size()) { return done; }
	if (budget_tick_ >= 1023 || limits_->memory_tripped()) [[unlikely]] { return -1; }
	++budget_tick_;
	script_value element(static_cast<script_char>(text[state.index]), engine_);
	++state.index;
	if (as_char) { element.set_type_info(proto.element_type); } else if (as_var) { detail::var_stamp(element, proto.element_type, engine_); }
	state.char_word = element.header_word();
	slot.assign_trivial(element);
	return 2;
}

// A range-for's ITER_INIT over the range at its operand position, and its ITER_POP: the source op's own work, with no stack op around it
// (neither leaves a value, and neither moves the frame's ip but to the next instruction). And a call's receiver kept while its arguments run
// (keep_receiver), and a parallel_for's chunk loop on the register its word names: its counter's step, its element's value
JAI_NOINLINE op_status vm_backend::reg_iter_edge(frame& f, const reg_extended_op& x) {
	f.ip = x.payload;
	const vm_instruction& ins = f.code->code[x.payload];
	if (ins.op == opcode::op_capture_arg) {
		script_value* const top = &stack_[f.window_base + x.r0];
		if (ins.a == receiver_holds) {
			if (!top->is_null()) { return {}; }
			stack_.push_back(*top);
			const op_status raised = capture_receiver(f, ins);
			if (raised != op_status::failed) { stack_.pop_back(); }
			return raised;
		}
		keep_receiver(f, ins, *top);
		return {};
	}
	if (x.subop == reg_ext_op::ext_source_op) {
		if (ins.op == opcode::op_iter_pop) { return exec_iter_pop(f, ins); }
		const size_t at = f.window_base + f.reg->code[f.reg_pc].a();
		return ins.op == opcode::op_parallel_advance ? exec_parallel_advance(stack_[at]) : exec_parallel_element(at, ins);
	}
	script_value& range = stack_[f.window_base + x.r0];
	if (range.holds_place()) [[unlikely]] { range.mint_place(); }
	stack_.push_back(std::move(range));
	return exec_iter_init(f, ins);
}

// A map binding's ITER_ENTRY: the half the source op reads lands in R[x.dst], and the frame's ip stays on the op; where the loop's step bound
// the name already the op pushes nothing and leaves the ip on the declaration it skips
JAI_NOINLINE op_status vm_backend::reg_iter_entry(frame& f, const reg_extended_op& x) {
	f.ip = x.payload;
	const size_t saved = stack_.size();
	const op_status st = exec_iter_entry(f, f.code->code[x.payload]);
	if (st == op_status::failed || is_unwinding_ || stack_.size() == saved) { return st; }
	script_value half = std::move(stack_.back());
	stack_.truncate(saved);
	if (stack_[f.window_base + x.dst].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[f.window_base + x.dst]); }
	stack_[f.window_base + x.dst] = std::move(half);
	return {};
}

// A value already under the declared type, which its declaration takes as it is (exec_decl_var's rows): a script object or an array no
// name holds (`lvalue` false), a shared_ptr<T> handle, its null, an enum's value
static bool lands_stamped(const script_value& v, const type_info* declared, bool lvalue) noexcept {
	if (!declared) { return false; }
	const size_t vi = v.raw_storage_index();
	if (declared->is_enum) { return vi == script_value::TYPEID_INT && declared->enum_value_type && v.type_info_raw() == declared->enum_value_type; }
	if (declared->base_type == script_value_type::jai_shared_ptr_type) {
		return declared->element_type() && (vi == script_value::TYPEID_NULL || (vi == script_value::TYPEID_OBJECT && v.type_info_raw() == declared));
	}
	if (lvalue || v.type_info_raw() != declared) { return false; }
	if (vi == script_value::TYPEID_ARRAY) { return declared->base_type == script_value_type::jai_array_type && declared->element_type(); }
	if (vi != script_value::TYPEID_OBJECT || declared->base_type != script_value_type::jai_object_type || declared->type_name.empty()) { return false; }
	const auto& holder = v.unchecked_object_handle();
	return holder && holder->is_instance() && !holder->bound_object();
}

// A value its declaration takes as it is. An auto takes a handle or a script object as a declaration that spells its type does: what a var holds
// loses the var's mark, an array's or a map's elements are deduced, and the object a host lends is copied
static bool declares_as_is(const variable_decl& decl, const script_value& v, bool lvalue) noexcept {
	if (!lvalue && v.raw_storage_index() == script_value::TYPEID_MAP && decl.type && decl.type->base_type == script_value_type::jai_map_type) {
		return v.type_info_raw() == decl.type.get() || detail::map_holds_declared(v.unchecked_as_map(), *decl.type);
	}
	if ((decl.decl_fast_flags & variable_decl::decl_fast_slot_store) != variable_decl::decl_fast_slot_store) { return lands_stamped(v, decl.type.get(), lvalue); }
	if (variable_decl::lands_as_is(v, v.raw_storage_index(), decl.type.get())) { return true; }
	const type_info* const held = v.type_info_raw();
	if (decl.type && decl.type->base_type == script_value_type::jai_any_type) {   // a var takes an array or a map no type has stamped as its own (var_stamp)
		const bool array = v.raw_storage_index() == script_value::TYPEID_ARRAY;
		if (lvalue || (!array && v.raw_storage_index() != script_value::TYPEID_MAP)) { return false; }
		const auto any = [](const type_info_ptr& t) { return !t || t->base_type == script_value_type::jai_any_type || t->base_type == script_value_type::jai_null_type; };
		return !held || held == decl.type.get() || (!held->dynamic_slot && held->base_type == (array ? script_value_type::jai_array_type : script_value_type::jai_map_type) &&
		                                            (array ? any(held->element_type()) : any(held->key_type()) && any(held->value_type())));
	}
	return decl.auto_spelled && !decl.type && held && v.raw_storage_index() == script_value::TYPEID_OBJECT && !held->dynamic_pointee && !held->dynamic_slot &&
	       !detail::borrows_host_object(v) && lands_stamped(v, held, lvalue);
}

// A by-value return of an object, a container or a math value its function's type takes as it is: out of its own local, a temporary itself, or the copy of what
// something else holds. declined: nothing touched, materialize_return and the conversion decide
JAI_NOINLINE vm_backend::reg_return vm_backend::reg_return_object(dispatch_ctx& ctx, call_record& rec, const reg_insn* pc, const vm_instruction& source) {
	const returned how = reg_return_moves(rec, pc, source);
	if (how == returned::declined) { return reg_return::declined; }
	script_value result = std::move(stack_[rec.f.window_base + pc->a()]);   // off the stack, which a copy constructor may grow
	if (how == returned::copies) {
		reg_sync(rec.f, pc);
		result = clone_for_assignment(result);
		if (is_unwinding_) [[unlikely]] { return reg_return::unwinding; }
	}
	return reg_pop_to_caller(ctx, rec, result, false, false, pc);
}

// Which of them it is; out of its own local (moves), the local has let go of it
JAI_NOINLINE vm_backend::returned vm_backend::reg_return_moves(call_record& rec, const reg_insn* pc, const vm_instruction& source) {
#ifdef JAISCRIPT_VM_COVERAGE
	return returned::declined;   // the census counts what materialize_return sees
#else
	frame& f = rec.f;
	script_value& held = stack_[f.window_base + pc->a()];
	const type_info* const declared = rec.return_type.get();
	const auto conv = static_cast<return_conv>(rec.return_conv_class);
	const bool as_is = conv == return_conv::none || (conv >= return_conv::check && ((detail::same_type_payload(held, declared) && !detail::takes_declared_stamp(held, declared)) ||
	                                                                                 lands_stamped(held, declared, false)));
	if (!as_is || detail::borrows_host_object(held)) { return returned::declined; }
	const uint32_t operand_class = pc->c() != 0 ? source.b : source.c;
	const bool parameter = operand_class == detail::return_operand_parameter;
	script_value* const local = (operand_class == detail::return_operand_ident || parameter) && pc->c() != 0 && source.c != k_invalid_u32 && f.locals
	                          ? detail::return_own_slot_payload(frame_slot(f, source.c), held) : nullptr;
	if (local && parameter && detail::move_runs_copy_constructor(held)) { return returned::declined; }   // its return copies
	if (local) {
		*local = make_null();
		detail::value_local_leaves(held, true);   // the object outlives its local
		return returned::moves;
	}
	return detail::return_operand_copies(static_cast<uint8_t>(operand_class), held) ? returned::copies : returned::moves;
#endif
}

// `T x = v` over a managed local, v a value T holds as it is (text: a string local, which any string is), moved into its slot; false: nothing touched
bool vm_backend::reg_declare(frame& f, uint32_t source_ip, script_value& v, bool lvalue, uint8_t to, bool text) {
	if (!text || v.header_word() != word_of_kind_[script_value::TYPEID_STRING]) {
		const auto* const decl = static_cast<const variable_decl*>(f.code->nodes[f.code->code[source_ip].a].get());
		if (!declares_as_is(*decl, v, lvalue)) { return false; }
		if (decl->type) { v.set_type_info(decl->type); }
	}
	f.ip = source_ip;
	script_value& slot = stack_[f.window_base + to];
	if (value_stack::dtor_elidable(slot)) [[likely]] {
		script_value::unchecked_relocate(&slot, &v);
		v.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	} else {
		slot = std::move(v);
	}
	return true;
}

// An array or a map literal on its operands' positions, which it leaves its value at the first of
JAI_NOINLINE void vm_backend::reg_literal(frame& f, const reg_insn* pc) {
	const reg_extended_op& x = f.reg->extended_ops[pc->bx()];
	const vm_instruction& ins = f.code->code[x.payload];
	f.ip = x.payload;
	f.reg_pc = static_cast<uint32_t>(pc - f.reg->code.data());
	const size_t first = f.window_base + f.reg->operand_base;
	stack_.count = first + x.aux;
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = first; i < stack_.count; ++i) { if (stack_[i].holds_place()) { stack_[i].mint_place(); } }
	}
	if (ins.op == opcode::op_map) { exec_map(f, ins); } else { exec_array(f, ins); }
	stack_.fill_zero_short_to(f.window_base + f.reg->frame_size);
}

JAI_NOINLINE bool vm_backend::reg_decl_as_is(frame& f, uint32_t source_ip, reg_insn word) {
	f.ip = source_ip;
	script_value& v = stack_[f.window_base + word.a()];
	reg_landing& landing = f.reg->landings[word.c()];
	const uint64_t came = v.header_word();
	if (!reg_declare(f, source_ip, v, f.code->code[source_ip].c != 0, word.b(), landing.text)) { return false; }
	if (!word.c()) { return true; }
	const script_value& landed = stack_[f.window_base + word.b()];
	const type_info* const stamp = landed.type_info_raw();
	const bool handle = stamp && stamp->base_type == script_value_type::jai_shared_ptr_type && !stamp->dynamic_slot && !stamp->dynamic_pointee;
	landing.lands = landed.header_word();
	if (came == 0 && handle) { landing.lands ^= script_value::TYPEID_NULL ^ script_value::TYPEID_OBJECT; }
	landing.word = came == 0 && handle ? landing.lands : came;
	landing.handle = handle && script_value::header_kind(landing.word) == script_value::TYPEID_OBJECT;
	return true;
}

// A REFERENCE in a container or receiver register: what it names, or nullptr where the general form reads it: naming it could run code, or its
// stamp holds an untyped container's elements to a declared type one at a time
JAI_FORCEINLINE const script_value* vm_backend::named_container(const script_value& ref) noexcept {
	if (const script_value* quiet = reg_detail::quiet_referent(ref)) [[likely]] { return quiet; }
	if (const type_info* stamped = ref.type_info_raw(); stamped && stamped->declared_referent) [[unlikely]] { return reg_detail::loaded_referent(ref); }
	size_t index = 0;
	if (const script_array* const node = ref.named_element(index)) {
		if (const script_value* const kept = reg_detail::kept_element(*node, index); kept && kept->raw_storage_index() != script_value::TYPEID_REFERENCE) [[likely]] { return kept; }
	}
	return lane_deref_silent(ref) ? reg_detail::silent_referent(ref) : nullptr;
}

// A warm call's argument (reg_chunk::element_arguments), and the callee its probe fixed takes that parameter by value: the element is read for its value,
// now. lent: the array where it lives, else it is in R[b]. false: the argument is the element's place
bool vm_backend::reg_argument_by_value(frame& f, uint32_t argument, uint8_t b, const script_value* lent) noexcept {
	if ((argument & 0xFFu) >= k_element_read) { return false; }   // no argument: a read alone, which reg_element_read asks, or a call's receiver
	const size_t position = (argument & 0xFFu) - 1;
	// a container only its position holds dies with the reference, once the call has bound it: seen where its other elements have destructors
	const auto outlives_the_read = [&]() {
		if (lent || b < f.reg->operand_base) { return true; }
		const script_value& held = stack_[f.window_base + b];
		if (held.raw_storage_index() == script_value::TYPEID_MAP) { return detail::another_owner_keeps(held.unchecked_get_map_storage()); }
		return held.raw_storage_index() == script_value::TYPEID_ARRAY && (held.unchecked_array_node()->kind() != script_array::kind_t::hetero || held.unchecked_array_count() >= 2);
	};
	const std::vector<parameter>* parameters = nullptr;
	if (argument & k_element_constructs) {
		const reg_ctor_runtime& rt = f.reg->ctor_runtime[(argument & ~k_element_constructs) >> 8];
		if ((rt.ctor_kind != 1 && rt.ctor_kind != 4) || reference_mode_ || !reg_class_stands(f, rt)) { return false; }
		if (rt.ctor_kind == 4) { return position < rt.agg_fields.size() && !rt.agg_fields[position].object_field && outlives_the_read(); }
		const auto* const plan = static_cast<const lean_entry_plan*>(rt.cached_plan);
		parameters = &plan->decl->parameters;
	} else {
		const reg_call_site& cs = f.reg->call_sites[argument >> 8];
		const reg_call_runtime& rt = f.reg->call_runtime[argument >> 8];
		const bool probed = (cs.flags & k_rcall_probed) != 0;   // else the call finds the callee, which nothing until then can change
		const auto stands = [&]() { return reg_callee_unscoped(f, f.code->call_sites[rt.site_idx]) && reg_callee_stands(f, rt); };
		const auto receiver = [&]() -> const script_value& {   // a member's: where the probe left it, or the local the call will read
			assert(probed || cs.callee_reg != k_reg_none);
			const script_value& held = stack_[f.window_base + (probed ? cs.recv_reg : cs.callee_reg)];
			const script_value* const named = held.raw_storage_index() == script_value::TYPEID_REFERENCE && lane_deref_silent(held) ? reg_detail::silent_referent(held) : nullptr;
			return named ? *named : held;
		};
		if (rt.kind == 1 && !(cs.flags & k_rcall_overloads)) {
			if (!probed ? stands() : (f.probe_words[cs.callee_reg] & ~k_probe_word_stands) == (reinterpret_cast<uintptr_t>(cs.cached_fn) | k_probe_word_fn)) { parameters = &cs.cached_fn->parameters(); }
		} else if (rt.kind != 0 && rt.kind != 1 && rt.kind != 5) {
			const void* plan = nullptr;
			if (rt.kind == 4) {
				if ((probed ? f.probe_words[cs.callee_reg] == (reinterpret_cast<uintptr_t>(rt.cached_identity) | k_probe_word_ctor) : stands()) && engine_->class_definition_epoch() == rt.cached_class_epoch &&
				    cs.cached_cd->method_epoch() == rt.cached_method_epoch) { plan = rt.cached_plan; }
			} else if (rt.kind == 2) {
				const uint64_t word = f.probe_words[cs.callee_reg];
				auto fixed = [&](const auto& row, const class_definition* cd, const class_definition* level) {
					return probed ? word == (reinterpret_cast<uintptr_t>(level) | k_probe_word_method) : f.this_inst && cd == f.this_cd && (row.field_free || !f.this_inst->has_field(cs.name_id));
				};
				if (cs.cached_cd && fixed(rt, cs.cached_cd, rt.cached_level)) { plan = rt.cached_plan; }
				for (uint8_t i = 0; !plan && i < rt.poly_count; ++i) { if (fixed(rt.poly[i], rt.poly[i].cd, rt.poly[i].level)) { plan = rt.poly[i].plan; } }
			} else {
				plan = reg_detail::kept_method_plan(cs, rt, receiver());
			}
			// an overload is chosen by the argument as it is
			if (plan && plan != f.code->call_sites[rt.site_idx].overload_rows.get()) { parameters = &static_cast<const lean_entry_plan*>(plan)->decl->parameters; }
		} else if (rt.kind == 5) {   // a function value: the entry its probe left, else what the local or the field holds
			const auto function_of = [this](const script_value* value) -> const script_defined_function* {
				const script_callable* const payload = value ? detail::script_callable_of(*value, engine_) : nullptr;
				return payload && payload->kind == script_callable::kind_type::function ? payload->fn.get() : nullptr;
			};
			const script_defined_function* called = nullptr;
			if (rt.probe_pc == k_invalid_u32) {   // a member's
				const script_value& of = receiver();
				const auto* const holder = of.raw_storage_index() == script_value::TYPEID_OBJECT ? of.unchecked_object_handle().get() : nullptr;
				called = function_of(of.raw_storage_index() == script_value::TYPEID_FUNCTION ? &of : reg_detail::receiver_kept(cs, rt, holder) ? holder->unchecked_instance()->field_slot_value(rt.cached_field_slot) : nullptr);
			} else if (!probed) {
				called = function_of(reg_value_callee(f, cs, rt));
			} else if (cs.callee_reg <= k_reg_probe_words && !f.probe_words[cs.callee_reg] && !pending_callees_.empty()) {
				pending_callee& entry = pending_callees_.back();
				if (!entry.value_function) { entry.value_function = function_of(&entry.value); }
				called = entry.value_function;
			}
			if (called) { parameters = &called->parameters(); }
		}
	}
	if (!parameters || position >= parameters->size()) { return false; }
	const parameter& taken = (*parameters)[position];
	if (taken.is_reference || taken.follows_argument || (taken.type && taken.type->base_type == script_value_type::jai_object_type && !taken.type->is_enum)) { return false; }   // a class value's copy is the bind's
	return outlives_the_read();
}

// A warm call's element argument in one step. -1: its callee takes the value. 1: R[a] is its place, the word done. 0: nothing touched, reg_element_read does it
JAI_NOINLINE int vm_backend::reg_element_argument(frame& f, const reg_insn* pc, uint32_t argument, const script_value* lent, const script_value& container, size_t index) {
	if (reg_argument_by_value(f, argument, pc->b(), lent)) { return -1; }
	if (((argument & 0xFFu) >= k_element_read && argument != k_element_place) || container.raw_storage_index() != script_value::TYPEID_ARRAY || detail::ref_declared_type(lent ? *lent : stack_[f.window_base + pc->b()])) { return 0; }
	const script_array* const array = container.unchecked_array_node();
	const type_info* const array_type = container.type_info_raw();
	type_info* const element_type = array_type && !array_type->type_params.empty() ? array_type->type_params[0].get() : nullptr;
	if (index >= array->size_inline()) { return 0; }
	reg_clear_held(f);
	return reg_bind_elem_operand(f, pc, pc->a(), pc->b(), pc->c(), lent != nullptr, array, index, element_type);
}

// The element a call's method or function field is found on, as its object, where the call's site keeps either for its class or the leaf in the call's place takes it: the
// receiver's register then holds what a local's would. false: the call reads its receiver through the element's place
bool vm_backend::reg_receiver_object(const frame& f, uint32_t cs_idx, const script_array& array, size_t index, script_value& object) {
	const reg_call_runtime& rt = f.reg->call_runtime[cs_idx];
	if (rt.kind != 3 && rt.kind != 5 && rt.leaf == k_no_leaf) { return false; }
	const bool viewed = array.is_inline();   // any other element's handle is counted only once the site takes its object's class
	if (viewed) { object = array.get(index, engine_); }
	const script_value* const kept = viewed ? &object : array.kind() == script_array::kind_t::hetero ? &array.values()[index] : nullptr;
	const script_value::object_holder* const h = kept ? (kept->raw_storage_index() == script_value::TYPEID_OBJECT ? kept->unchecked_object_handle().get() : nullptr)
	                                           : array.kind() == script_array::kind_t::obj ? array.boxed_objs()[index].handle.get() : nullptr;
	bool taken = reg_detail::receiver_kept(f.reg->call_sites[cs_idx], rt, h);
	if (!taken && rt.leaf != k_no_leaf && h && h->is_instance()) {
		const reg_inline_site& leaf = f.reg->inline_sites[rt.leaf];
		const class_definition* const cd = h->unchecked_instance()->get_class_definition();
		taken = cd == leaf.expected_cd || std::find(std::begin(leaf.below_cd), std::end(leaf.below_cd), cd) != std::end(leaf.below_cd);
	}
	if (taken && !viewed) { object = array.get(index, engine_); }
	return taken;
}

// A call's receiver left as a reference: where the site keeps the method or the function field for its class, its register takes the object, as a local's holds it.
// false: nothing touched, the call reads it through the reference
JAI_NOINLINE bool vm_backend::reg_receiver_named(const reg_call_site& cs, const reg_call_runtime& rt, script_value& receiver) {
	if (!reference_ends_nothing(receiver) || detail::ref_declared_type(receiver)) { return false; }
	const script_value* const named = reg_detail::silent_referent(receiver);
	if (!named || named->raw_storage_index() != script_value::TYPEID_OBJECT || !reg_detail::receiver_kept(cs, rt, named->unchecked_object_handle().get())) { return false; }
	script_value object(*named);
	receiver = std::move(object);
	return true;
}

// An element read's use (reg_chunk::element_arguments) takes an element of this storage kind by its handle and does nothing more with it
static JAI_FORCEINLINE bool read_only_use(uint32_t use, size_t kind) noexcept { return (use & 0xFFu) == k_element_read && (((use >> 8) >> kind) & 1u); }

// m[k] read for its value, under a key whose lookup runs no script, out of a map something else keeps: the value's count taken where the entry
// holds it, and what the positions held given up. false: nothing touched, the general read does it
JAI_NOINLINE bool vm_backend::reg_map_read(frame& f, const reg_insn* pc, const script_value* lent, uint32_t flags, uint32_t use) noexcept {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
	const script_value& named = lent ? *lent : slots[b];
	const script_value* const cont = named.raw_storage_index() == script_value::TYPEID_REFERENCE ? named_container(named) : &named;
	script_value& key = slots[c];
	if (!cont || cont->raw_storage_index() != script_value::TYPEID_MAP || (flags & index_flag_lvalue_write) || detail::ref_declared_type(named)) { return false; }
	const script_map::value_type* const hit = reg_entry(cont->unchecked_as_map(), key);
	if (!hit || hit->second.raw_storage_index() == script_value::TYPEID_REFERENCE) { return false; }
	const bool valued = ((flags & index_flag_transient_read) && !has_custom_binary_ops_) || read_only_use(use, hit->second.raw_storage_index());
	if (!valued && !((use & 0xFFu) != 0 && (use & 0xFFu) < k_element_read && reg_detail::copies_to_parameter(hit->second) && reg_argument_by_value(f, use, b, lent))) { return false; }
	const uint8_t base = f.reg->operand_base;
	if (a != b && a != c && !value_stack::dtor_elidable(slots[a])) { return false; }
	if (!lent && b >= base && !value_stack::dtor_elidable(slots[b]) && !slots[b].unchecked_drop_if_shared() && !drop_map_if_shared(slots[b])) { return false; }
	if (c >= base && !value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { key = make_null(); }   // a text
	script_value::unchecked_copy_over_trivial(&slots[a], hit->second);
	return true;
}

// m[k] predicted a plain number, out of a map wherever it stands: the entry's word in R[a]. false: nothing touched, the word's own route does it
JAI_NOINLINE bool vm_backend::reg_entry_number(const frame& f, uint32_t word, const script_value* lent, uint64_t want) noexcept {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t a = static_cast<uint8_t>(word >> 8), b = static_cast<uint8_t>(word >> 16), c = static_cast<uint8_t>(word >> 24), base = f.reg->operand_base;
	const script_value* cont = lent ? lent : &slots[b];
	if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
	if (!cont || cont->raw_storage_index() != script_value::TYPEID_MAP) { return false; }
	script_value& key = slots[c];
	const script_map::value_type* const hit = reg_entry(cont->unchecked_as_map(), key);
	if (!hit || hit->second.header_word() != want) { return false; }
	const int64_t bits = hit->second.unchecked_payload_bits();
	if (a != b && a != c && !value_stack::dtor_elidable(slots[a])) { return false; }
	if (!lent && b >= base && !value_stack::dtor_elidable(slots[b]) && !slots[b].unchecked_drop_if_shared() && !drop_map_if_shared(slots[b])) { return false; }
	if (c >= base && !value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { key = make_null(); }   // a text
	slots[a].unchecked_land_word(bits, want);
	return true;
}

// `T& u = m[k]`, the read and the declaration behind it (reg_insn::names_element): the name takes the entry's place, out of a map something else keeps,
// where the declaration has nothing left to judge. false: nothing touched, the two words do it
JAI_NOINLINE bool vm_backend::reg_bind_entry(frame& f, const reg_insn* pc, const script_value* lent, const script_value* cont) {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t b = pc->b(), c = pc->c(), base = static_cast<uint8_t>(f.operand_base);
	script_value& read = slots[b];
	script_value& key = slots[c];
	const vm_instruction& decl_ins = f.code->code[f.reg->source_ips[pc + 1 - f.reg->code.data()]];
	if (decl_ins.op != opcode::op_decl_ref_value || parallel_worker_ || reference_mode_ || detail::ref_declared_type(lent ? *lent : read)) { return false; }
	const bool held = !lent && b >= base && !value_stack::dtor_elidable(read);   // the map's handle at its position: another must keep the map
	const strong_ptr<script_map>& map = cont->unchecked_get_map_storage();
	if (!map->owner || element_binding_missed() || (held && (cont != &read || !detail::another_owner_keeps(map)))) { return false; }
	const type_info* const map_type = cont->type_info_raw();
	const type_info_ptr value_type = map_type ? map_type->value_type() : type_info_ptr{};
	const auto* const decl = static_cast<const variable_decl*>(f.code->nodes[decl_ins.a].get());
	const type_info* const referent = decl->type && !decl->type->type_params.empty() ? decl->type->type_params[0].get() : nullptr;
	const bool of_class = referent && referent->base_type == script_value_type::jai_object_type, as_kept = referent && value_type.get() == referent;
	const bool of_handle = of_class && value_type && value_type->base_type == script_value_type::jai_shared_ptr_type;   // U& over a handle names its object
	if (!as_kept && !of_handle && ((decl_ins.c & 3) || of_class)) { return false; }
	const script_map::value_type* const hit = reg_entry(*map, key);
	if (!hit || hit->second.raw_storage_index() == script_value::TYPEID_REFERENCE) { return false; }
	const uint8_t slot = pc[1].a() & 0x7Fu;
	if (of_handle) {
		if (!name_handle_object_in_place(slots[slot], decl_ins, referent, hit->second)) { return false; }
		reg_clear_held(f);
	} else {
		if (!value_stack::dtor_elidable(slots[slot])) {   // what the name was last: another reference, whose end runs nothing
			if (!reference_ends_nothing(slots[slot])) { return false; }
			if (slots[slot].holds_place()) { retire_elem_place_slot(slots[slot]); }
			slots[slot] = make_null();
		}
		reg_clear_held(f);
		script_value::reference_place& place = bind_entry_place_at(f.window_base + slot, map, hit->second, value_type.get(), slots[slot]);
		bind_entry_place(place);
		place.elem_decl_code = f.code;
		place.elem_decl_node = decl_ins.a;
	}
	if (held) { (void)drop_map_if_shared(read); }
	if (c >= base && !value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { key = make_null(); }   // a text
	return true;
}

// m[k] given to a call that takes it by reference (reg_chunk::element_arguments): the entry's place at the argument's position, out of a map something else
// keeps, no view of it until the callee binds it. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_bind_entry_operand(frame& f, const reg_insn* pc, const script_value* lent, const script_value& cont, uint32_t use, uint8_t flags) {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c(), base = f.reg->operand_base;
	script_value& read = slots[b];
	script_value& key = slots[c];
	const script_value& from = lent ? *lent : read;
	if ((use & 0xFFu) == 0 || (use & 0xFFu) >= k_element_read || a < base || (flags & (index_flag_lvalue_write | index_flag_transient_read)) || parallel_worker_ || reference_mode_ ||
	    !detail::subscript_base_is_lvalue((flags & index_flag_lvalue_shape) != 0, from) || detail::ref_declared_type(from)) { return false; }
	const strong_ptr<script_map>& map = cont.unchecked_get_map_storage();
	const bool held = !lent && b >= base && !value_stack::dtor_elidable(read);
	if (!map->owner || (held && (&cont != &read || !detail::another_owner_keeps(read.unchecked_get_map_storage()))) || (a != b && a != c && !value_stack::dtor_elidable(slots[a]))) { return false; }
	const script_map::value_type* const hit = reg_entry(*map, key);
	if (!hit || hit->second.raw_storage_index() == script_value::TYPEID_REFERENCE) { return false; }
	const type_info* const map_type = cont.type_info_raw();
	type_info* const value_type = map_type ? map_type->value_type().get() : nullptr;
	strong_ptr<script_map> pin = map;
	if (held) { (void)drop_map_if_shared(read); }
	if (c >= base && !value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { key = make_null(); }   // a text
	bind_entry_place_at(f.window_base + a, std::move(pin), hit->second, value_type, slots[a]);
	return true;
}

// arr[i].field, the element read at pc and the field by the word behind it: read where the element keeps it, no view made and no handle landed. A typed
// read's word is done here only over the word it names. nullptr: the two words do it
JAI_FORCEINLINE const script_value* vm_backend::reg_element_field(const reg_chunk& rc, const reg_insn* pc, const script_array& array, size_t index, const script_value* held) const noexcept {
	const reg_ic_site& site = rc.ic_sites[pc[1].bx()];
	if (site.obj_reg != pc->a() || (pc[1].a() != pc->a() && !site.expected_scalar_typeid)) { return nullptr; }
	const script_value* const field = reg_detail::site_field_of_element(array, index, site, held);
	return field && reg_kind_holds(field->header_word(), site.expected_scalar_typeid) ? field : nullptr;
}

// ARR_GET_V past the word its case reads (rows: outside the debugger's loop). In front, out of an array that stays, with nothing raised: a declaration
// from the element, its field read by value, an element its array keeps a count of read by value into a register that holds nothing
JAI_NOINLINE int vm_backend::reg_element_read(frame& f, const reg_insn* pc, const script_value* lent, bool rows, bool valued) {
	script_value* const slots = stack_.slots + f.window_base;
	const uint8_t a = pc->a(), b = pc->b();
	const script_value* cont = lent ? lent : &slots[b];
	const bool declared_reference = cont->raw_storage_index() == script_value::TYPEID_REFERENCE && detail::ref_declared_type(*cont);   // may hold its elements to a type
	if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
	const script_value& at = slots[pc->c()];
	if (rows && cont && cont->raw_storage_index() == script_value::TYPEID_MAP) {
		if (pc[1].names_element()) { return reg_bind_entry(f, pc, lent, cont) ? 2 : reg_element_read_general(f, pc, lent, rows, valued); }
		const size_t word = pc - f.reg->code.data();
		const uint32_t use = f.reg->element_argument(static_cast<uint32_t>(word));
		if (reg_map_read(f, pc, lent, f.reg->word_notes[word], use) || reg_bind_entry_operand(f, pc, lent, *cont, use, f.reg->word_notes[word])) { return 1; }
	}
	if (rows && cont && cont->raw_storage_index() == script_value::TYPEID_ARRAY && (lent || b < f.reg->operand_base) && at.raw_storage_index() == script_value::TYPEID_INT) [[likely]] {
		const script_array& array = *cont->unchecked_array_node();
		const size_t index = static_cast<size_t>(at.unchecked_int_payload());
		if (pc[1].op() == reg_op::r_decl_v && pc[1].a() == a && !declared_reference && index < array.size_inline() && reg_decl_element(f, pc + 1, array, index)) { return 2; }
		const uint8_t flags = f.reg->word_notes[pc - f.reg->code.data()];
		const bool by_value = !(flags & index_flag_lvalue_shape) || ((flags & index_flag_transient_read) && !has_custom_binary_ops_), copied = by_value || valued;
		const uint32_t use = copied ? 0u : f.reg->element_argument(static_cast<uint32_t>(pc - f.reg->code.data()));
		if (array.kind() == script_array::kind_t::obj) {
			if (by_value && pc[1].op() == reg_op::r_field_get_ic && index < array.size_inline()) {
				const script_value* const field = reg_element_field(*f.reg, pc, array, index, nullptr);
				script_value& to = slots[pc[1].a()];
				if (field && value_stack::dtor_elidable(to)) {
					script_value::unchecked_copy_over_trivial(&to, *field);
					return 2;
				}
			}
		} else if (array.kind() == script_array::kind_t::str && index < array.strs().size()) {
			if ((copied || read_only_use(use, script_value::TYPEID_STRING)) && value_stack::dtor_elidable(slots[a])) {
				script_value text(array.strs()[index], engine_);
				script_value::unchecked_relocate(&slots[a], &text);
				text.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				return 1;
			}
		} else if (const script_value* const kept = (copied || (use & 0xFFu) == k_element_read) && value_stack::dtor_elidable(slots[a]) ? reg_detail::kept_element(array, index) : nullptr;
		           kept && kept->raw_storage_index() != script_value::TYPEID_REFERENCE && (!valued || reg_detail::copies_to_parameter(array, kept)) && (copied || read_only_use(use, kept->raw_storage_index()))) {
			script_value::unchecked_copy_over_trivial(&slots[a], *kept);
			return 1;
		}
	}
	return reg_element_read_general(f, pc, lent, rows, valued);
}

// Every other read: the element copied, or its field read where it lives; `T& x = a[i]` and `T x = a[i]` declared from the element; its place, or a
// reference to it; else the source op. The words done, 0 where it failed; what it let go may have raised
JAI_NOINLINE int vm_backend::reg_element_read_general(frame& f, const reg_insn* pc, const script_value* lent, bool rows, bool valued) {
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
	const uint32_t word = static_cast<uint32_t>(pc - f.reg->code.data());
	const uint32_t at = f.reg->source_ips[word];
	f.reg_pc = word;
	f.ip = at;
	reg_clear_held(f);
	script_value* const slots = stack_.data() + f.window_base;
	auto end_position = [&](uint8_t r) {   // JAI_REG_RELEASE_POS. false: what it ended raised
		if (r < f.reg->frame_size) {
			script_value& held = stack_[f.window_base + r];
			if (!value_stack::dtor_elidable(held) && !held.unchecked_drop_if_shared()) { reg_clear_slot(held, f, pc); }
		}
		return !is_unwinding_;
	};
	auto let_go = [&](uint8_t r) JAI_FORCEINLINE_LAMBDA { return r < f.reg->operand_base || end_position(r); };   // a slot or a constant keeps what it holds
	auto land = [&](uint8_t to, script_value& value) {   // JAI_REG_LAND_VALUE
		script_value& landing = stack_[f.window_base + to];
		if (value_stack::dtor_elidable(landing) || landing.unchecked_drop_if_shared()) {
			script_value::unchecked_relocate(&landing, &value);
			value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		} else {
			reg_take_slot(landing, value, f, pc);
		}
	};
	const script_value* cont = lent ? lent : &slots[b];
	if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
	if (rows && cont && cont->raw_storage_index() == script_value::TYPEID_ARRAY && slots[c].raw_storage_index() == script_value::TYPEID_INT &&
	    static_cast<size_t>(slots[c].unchecked_int_payload()) < cont->unchecked_array_node()->size()) [[likely]] {
		const script_array& array = *cont->unchecked_array_node();
		const size_t index = static_cast<size_t>(slots[c].unchecked_int_payload());
		const vm_instruction& read = f.code->code[at];
		const vm_instruction& decl = f.code->code[at + 1];
		const bool shaped = detail::subscript_base_is_lvalue((read.a & index_flag_lvalue_shape) != 0, lent ? *lent : slots[b]), transient = (read.a & index_flag_transient_read) != 0;
		const auto named_type = [cont]() JAI_FORCEINLINE_LAMBDA -> type_info* {   // what the array declares its elements
			const type_info* const array_type = cont->type_info_raw();
			return array_type && !array_type->type_params.empty() ? array_type->type_params[0].get() : nullptr;
		};
		if (decl.op == opcode::op_decl_ref_value && shaped && !transient) {
			type_info* const element_type = named_type();
			const int words = static_cast<int>(f.reg->pc_of_ip[at + 2]) - static_cast<int>(word);
			if (reg_bind_elem_decl(f, decl, &array, index, element_type)) [[likely]] {
				if ((lent || let_go(b)) && (lent || c != b)) { let_go(c); }
				return words;
			}
			if (element_type && element_type->base_type == script_value_type::jai_shared_ptr_type) {
				const auto* const named = static_cast<const variable_decl*>(f.code->nodes[decl.a].get());
				if (f.window_backed && named->slot_index < f.window_live && named->type && !named->type->type_params.empty() &&
				    name_handle_object_in_place(stack_.slots[f.slots_at() + named->slot_index], decl, named->type->type_params[0].get(), array.get(index, engine_))) {
					if ((lent || let_go(b)) && (lent || c != b)) { let_go(c); }
					return words;
				}
			}
			const strong_ptr<script_array> node = const_cast<script_value*>(cont)->get_array_storage();
			if (bind_element_declaration(f, decl, node, index, element_type) == op_status::failed) [[unlikely]] { return 0; }
			if (!is_unwinding_ && let_go(b) && c != b) { let_go(c); }
			return words;
		}
		const script_value* const kept = array.kind() == script_array::kind_t::hetero ? &array.values()[index] : nullptr;
		if ((!shaped || (valued && reg_detail::copies_to_parameter(array, kept)) || (transient && !has_custom_binary_ops_)) && !(kept && kept->raw_storage_index() == script_value::TYPEID_REFERENCE)) {
			const script_value* const field = array.kind() == script_array::kind_t::obj && pc[1].op() == reg_op::r_field_get_ic
			                                ? reg_element_field(*f.reg, pc, array, index, lent || b < f.reg->operand_base ? nullptr : &slots[b]) : nullptr;
			const int words = field ? 2 : 1;
			script_value copy = make_null();
			if (field || kept) { script_value::unchecked_copy_over_trivial(&copy, field ? *field : *kept); }
			else { copy = array.is_inline() && pc[1].op() == reg_op::r_ret_v && pc[1].a() == a ? array.inline_copy_out(index, engine_) : array.get(index, engine_); }   // a return's own copy
			const uint8_t to = pc[words - 1].a();   // the field's own register, which a typed read's word may have named a local
			if ((b == to || let_go(b)) && (c == to || c == b || let_go(c))) { land(to, copy); }
			return words;
		}
		if (shaped && !transient && !detail::ref_declared_type(lent ? *lent : slots[b])) {
			type_info* const element_type = named_type();
			// a method's receiver, not out of a container only its position holds: that one dies with the reference, once the call has bound it
			const uint32_t receiver = f.reg->element_argument(word);
			if ((receiver & 0xFFu) == k_element_receiver && (lent || b < f.reg->operand_base || (slots[b].raw_storage_index() == script_value::TYPEID_ARRAY && slots[b].unchecked_array_count() >= 2) || reference_ends_nothing(slots[b]))) {
				if (script_value object = make_null(); reg_receiver_object(f, receiver >> 8, array, index, object)) {
					if ((b == a || let_go(b)) && (c == a || c == b || let_go(c))) { land(a, object); }
					return 1;
				}
			}
			if (decl.op == opcode::op_decl_var && pc[1].op() == reg_op::r_decl_v && pc[1].a() == a) {
				if (reg_decl_element(f, pc + 1, array, index)) {
					if (!is_unwinding_ && let_go(b) && c != b) { let_go(c); }
					return 2;
				}
				// over a scalar, a null or a text T converts: the declaration copies what its reference would name
				script_value copy = make_null();
				if (!array.is_inline() && reg_detail::plain_element(copy, array, index, engine_)) {
					reg_release_positions(f, pc, a, b, c);
					if (!is_unwinding_) { land(a, copy); }
					return 1;
				}
			}
			if (array.kind() == script_array::kind_t::obj && a >= f.reg->operand_base && f.reg->arr_wants_place(word) &&
			    reg_bind_elem_operand(f, pc, a, b, c, lent != nullptr, &array, index, element_type)) [[likely]] {
				return 1;
			}
			script_value reference = script_value::make_element_reference(const_cast<script_value*>(cont)->get_array_storage(), index, engine_, type_info_ptr(element_type));
			if ((b == a || let_go(b)) && (c == a || c == b || let_go(c))) { land(a, reference); }
			return 1;
		}
	}
	if (rows && cont && cont->raw_storage_index() == script_value::TYPEID_MAP && !detail::ref_declared_type(lent ? *lent : slots[b])) {
		// a map's entry under a key its lookup answers for: its value where the read is by value, or `T x = m[k]` declared from it
		const vm_instruction& read = f.code->code[at];
		const script_map::value_type* const hit = read.a & index_flag_lvalue_write ? nullptr : reg_entry(cont->unchecked_as_map(), slots[c]);
		if (hit && hit->second.raw_storage_index() != script_value::TYPEID_REFERENCE) {
			script_value copy = hit->second;
			if ((read.a & index_flag_transient_read) && !has_custom_binary_ops_) {
				if ((b == a || let_go(b)) && (c == a || c == b || let_go(c))) { land(a, copy); }
				return 1;
			}
			if (f.code->code[at + 1].op == opcode::op_decl_var && pc[1].op() == reg_op::r_decl_v && pc[1].a() == a && reg_declare(f, at + 1, copy, true, pc[1].b())) {
				if (!is_unwinding_ && let_go(b) && c != b) { let_go(c); }
				return 2;
			}
		}
	}
	if (lent) { script_value::unchecked_copy_over_trivial(&slots[b], *lent); }   // the fetch the first word stood for
	if (exec_reg_arr_get_slow(f, at, a, b, c) == op_status::failed) [[unlikely]] { return 0; }
	if (!is_unwinding_ && (b == a || let_go(b)) && c != a && c != b) { let_go(c); }
	return 1;
}

// ARR_GET_V of a copied leaf past the word its case reads: the element copied, `T& x = a[i]` bound to it, or the reference to it a T& return hands back,
// where none asks the callee's frame anything. The words done; -1: the callee's own word does it, the array at its position
JAI_NOINLINE int vm_backend::reg_leaf_element(frame& f, const reg_insn* pc, const script_value* lent) {
	const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
	script_value* const slots = stack_.data() + f.window_base;
	reg_sync(f, pc);
	const script_value* cont = lent ? lent : &slots[b];
	if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
	const bool names = pc[1].names_element();   // the caller's `T& x = f(i)`
	if (cont && cont->raw_storage_index() == script_value::TYPEID_MAP) {
		if (names && reg_bind_entry(f, pc, lent, cont)) { return 2; }
		if (reg_map_read(f, pc, lent, f.reg->word_notes[f.reg_pc], 0)) { return 1; }
	}
	reg_clear_held(f);
	if (cont && cont->raw_storage_index() == script_value::TYPEID_ARRAY && slots[c].raw_storage_index() == script_value::TYPEID_INT &&
	    static_cast<size_t>(slots[c].unchecked_int_payload()) < cont->unchecked_array_node()->size()) [[likely]] {
		const reg_chunk* code = f.reg;
		uint32_t at = f.reg_pc;
		size_t base = 0;   // the innermost callee's register 0
		do {
			const reg_inline_site& site = code->inline_sites[code->copied_words[at].site];
			at = code->copied_words[at].pc;
			base += site.base;
			code = site.callee_reg.get();
		} while (code->word_notes[at] & k_note_copied);
		const chunk& source = *code->source;
		const vm_instruction& read = source.code[code->source_ips[at]];
		const vm_instruction& decl_ins = source.code[code->source_ips[at] + 1];
		const script_array& array = *cont->unchecked_array_node();
		const size_t index = static_cast<size_t>(slots[c].unchecked_int_payload());
		const bool shaped = detail::subscript_base_is_lvalue((read.a & index_flag_lvalue_shape) != 0, lent ? *lent : slots[b]);
		const bool transient = ((read.a | f.reg->word_notes[f.reg_pc]) & index_flag_transient_read) != 0;   // the copy's own note: the caller reads the value alone
		const script_value* const kept = array.kind() == script_array::kind_t::hetero ? &array.values()[index] : nullptr;
		if (names && shaped && !transient) {
			const type_info* const array_type = cont->type_info_raw();
			if (reg_bind_elem_decl(f, f.code->code[f.reg->source_ips[f.reg_pc + 1]], &array, index, array_type && !array_type->type_params.empty() ? array_type->type_params[0].get() : nullptr)) {
				reg_release_positions(f, pc, b, c, k_reg_none);
				return 2;
			}
		}
		const uint32_t use = code->element_argument(at);
		const bool read_only = kept ? read_only_use(use, kept->raw_storage_index()) : array.kind() == script_array::kind_t::str && read_only_use(use, script_value::TYPEID_STRING);
		const bool valued = (!shaped || (transient && !has_custom_binary_ops_) || read_only) && !(kept && kept->raw_storage_index() == script_value::TYPEID_REFERENCE);
		if (valued || (shaped && !(read.a & index_flag_transient_read) && decl_ins.op == opcode::op_return_convert && !detail::ref_declared_type(lent ? *lent : slots[b]))) {
			const script_value* const field = valued && array.kind() == script_array::kind_t::obj && pc[1].op() == reg_op::r_field_get_ic
			                                ? reg_element_field(*f.reg, pc, array, index, lent || b < f.reg->operand_base ? nullptr : &slots[b]) : nullptr;
			script_value copy = make_null();
			if (!valued) {
				const type_info* const array_type = cont->type_info_raw();
				copy = script_value::make_element_reference(const_cast<script_value*>(cont)->get_array_storage(), index, engine_, array_type && !array_type->type_params.empty() ? array_type->type_params[0] : type_info_ptr{});
			} else if (field || kept) { script_value::unchecked_copy_over_trivial(&copy, field ? *field : *kept); } else { copy = array.get(index, engine_); }
			const int words = field ? 2 : 1;
			const uint8_t to = pc[words - 1].a();
			reg_release_positions(f, pc, to, b, c);
			script_value& landing = stack_[f.window_base + to];
			if (!is_unwinding_ && value_stack::dtor_elidable(landing)) {
				script_value::unchecked_relocate(&landing, &copy);
				copy.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			} else if (!is_unwinding_) { reg_take_slot(landing, copy, f, pc); }
			return words;
		}
		if (shaped && decl_ins.op == opcode::op_decl_ref_value) {
			const auto* const decl = static_cast<const variable_decl*>(source.nodes[decl_ins.a].get());
			type_info* const referent = decl->type && !decl->type->type_params.empty() ? decl->type->type_params[0].get() : nullptr;
			const type_info* const array_type = cont->type_info_raw();
			type_info* const element_type = array_type && !array_type->type_params.empty() ? array_type->type_params[0].get() : nullptr;
			if (decl->slot_index < code->frame_slots && value_stack::dtor_elidable(slots[base + decl->slot_index]) && !element_binding_missed() &&
			    detail::element_declaration_settled(referent, decl_ins.c, array, element_type)) {
				script_value& bound = slots[base + decl->slot_index];
				const bool restamped = (decl_ins.c & 1) && referent && element_type != referent && !((decl_ins.c & 2) && referent->base_type == script_value_type::jai_object_type);   // reg_bind_elem_decl's
				if (restamped || !f.window_backed || reference_mode_ || !reg_bind_element(f.window_base + base + decl->slot_index, &array, index, element_type)) {
					bound = script_value::make_element_reference(const_cast<script_value*>(cont)->get_array_storage(), index, engine_, type_info_ptr(element_type));
					if (decl_ins.c & 1) { detail::ref_declare(bound, referent, engine_); }
				}
				reg_release_positions(f, pc, b, c, k_reg_none);
				return 2;
			}
		}
	}
	if (lent) { script_value::unchecked_copy_over_trivial(&slots[b], *lent); }   // the fetch the first word stood for
	return -1;
}

// `T x = node[index]`, word its DECL_V, with no reference to the element made and no register between: a class value of exactly T gives a copy, or the
// element's own object to a local proven to only read it; any other element T holds as it is (a scalar, a null, a text, a handle) itself. false: nothing
// touched. What a copy constructor did may have raised
JAI_NOINLINE bool vm_backend::reg_decl_element(frame& f, const reg_insn* word, const script_array& node, size_t index) {
	const uint32_t source_ip = f.reg->source_ips[word - f.reg->code.data()];
	const auto* const decl = static_cast<const variable_decl*>(f.code->nodes[f.code->code[source_ip].a].get());
	script_value copy = make_null();
	if (node.kind() == script_array::kind_t::obj) {
		const obj_slot* const boxed = node.is_inline() ? nullptr : &node.boxed_objs()[index];
		const type_info* const tag = boxed ? boxed->tag.get() : node.inline_tag();
		const bool dynamic = decl->type && decl->type->base_type == script_value_type::jai_any_type;
		if ((decl->type ? !dynamic && decl->type.get() != tag : !decl->auto_spelled) || limits_->memory_tripped()) { return false; }
		if (!boxed) {
			copy = node.inline_copy_out(index, engine_);
			if (word->c() && !dynamic) { f.reg->landings[word->c()].copied = copy.header_word(); }
		} else {
			const script_value::object_holder* const kept = boxed->handle.get();
			const class_definition* const cls = kept && kept->is_instance() && !kept->bound_object() ? kept->unchecked_instance()->get_class_definition() : nullptr;
			if (!node.element_record() || !cls || cls->get_type_info().get() != tag) { return false; }
			copy = script_value(boxed->handle, boxed->tag, engine_);
			if (decl->alias_home && detail::local_alias_binds(*engine_, *decl, copy, !engine_->parallel_region_active())) {
				if (!parallel_worker_) { engine_->note_local_alias_bind(); }
				note_alias_slot(f, decl->slot_index);
			} else {
				reg_sync(f, word);
				copy = copy.clone();
				if (is_unwinding_) { return true; }
			}
		}
		if (dynamic) { detail::var_stamp(copy, decl->type, engine_); }
	} else {
		const script_value* const kept = reg_detail::kept_element(node, index);
		if (!kept) { copy = node.get(index, engine_); }
		const script_value& element = kept ? *kept : copy;
		const bool text = f.reg->landings[word->c()].text && element.header_word() == word_of_kind_[script_value::TYPEID_STRING];   // a string local, which any string is
		if (!text && !declares_as_is(*decl, element, true)) { return false; }
		if (kept) { script_value::unchecked_copy_over_trivial(&copy, *kept); }
		if (!text && decl->type) { copy.set_type_info(decl->type); }
		if (kept && word->c() && copy.header_word() == kept->header_word() && reg_detail::copies_to_parameter(*kept)) { f.reg->landings[word->c()].element = kept->header_word(); }
	}
	script_value& slot = stack_[f.window_base + word->b()];
	if (value_stack::dtor_elidable(slot) || slot.unchecked_drop_if_shared()) [[likely]] {
		script_value::unchecked_relocate(&slot, &copy);
		copy.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
	} else {
		reg_sync(f, word);
		slot = std::move(copy);
	}
	return true;
}

// A plain scalar, a null or a text over an untyped element that is no object, whose class could take the value in place; a handle, or its null,
// stamped with the element type itself. Each is the value the source's store leaves: a copy that shares, nothing converted. The handle it
// replaces may be its object's last, whose destructor runs with the array held; not ends: that store is left to the caller's general form
bool vm_backend::reg_store_kept_element(const script_value& container, script_array& node, size_t index, const script_value& value, bool ends) {
	constexpr uint32_t k_plain = 1u << script_value::TYPEID_NULL | 1u << script_value::TYPEID_INT | 1u << script_value::TYPEID_FLOAT | 1u << script_value::TYPEID_CHAR |
	                             1u << script_value::TYPEID_BOOL | 1u << script_value::TYPEID_STRING;
	constexpr uint32_t k_handles = 1u << script_value::TYPEID_OBJECT | 1u << script_value::TYPEID_NULL;
	if (node.kind() != script_array::kind_t::hetero) { return false; }
	script_value& element = node.values()[index];
	const uint32_t kinds = 1u << value.raw_storage_index() | 1u << element.raw_storage_index();
	const type_info* const tag = container.type_info_raw();
	const type_info* const declared = tag && !tag->type_params.empty() ? tag->type_params[0].get() : nullptr;
	if (!declared || declared->base_type == script_value_type::jai_any_type) {
		if (kinds & ~k_plain) { return false; }
	} else if (declared->base_type != script_value_type::jai_shared_ptr_type || value.type_info_raw() != declared || (kinds & ~k_handles)) {
		return false;
	}
	script_value kept = make_null();
	script_value::unchecked_copy_over_trivial(&kept, value);   // ahead of the old one's end: the two may be one element
	if (value_stack::dtor_elidable(element) || element.unchecked_drop_if_shared()) [[likely]] {
		script_value::unchecked_relocate(&element, &kept);
		kept.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return true;
	}
	if (element.raw_storage_index() == script_value::TYPEID_STRING) {
		element = std::move(kept);
		return true;
	}
	if (!ends) { return false; }
	const strong_ptr<script_array> pinned = const_cast<script_value&>(container).get_array_storage();
	element = std::move(kept);
	return true;
}

static bool put_own_kind(script_array& node, uint64_t at, const script_value& value) {
	const script_array::kind_t kind = node.kind();
	const size_t vk = value.raw_storage_index();
	bool own = false;
	switch (kind) {
	case script_array::kind_t::hetero: break;
	case script_array::kind_t::obj: return vk == script_value::TYPEID_OBJECT && node.is_inline() && node.inline_assign(at, value);
	case script_array::kind_t::i64: own = vk == script_value::TYPEID_INT; break;
	case script_array::kind_t::f64: own = vk == script_value::TYPEID_FLOAT || vk == script_value::TYPEID_INT; break;
	case script_array::kind_t::b8: own = vk == script_value::TYPEID_BOOL; break;
	case script_array::kind_t::c8: own = vk == script_value::TYPEID_CHAR; break;
	case script_array::kind_t::str:
		if (vk != script_value::TYPEID_STRING) { return false; }
		if (node.live_elem_refs) [[unlikely]] { node.release_element_views(); }
		node.strs()[at] = value.unchecked_string_handle();
		return true;
	case script_array::kind_t::u8: case script_array::kind_t::i8:
		own = vk == script_value::TYPEID_INT && detail::byte_element_fits(kind == script_array::kind_t::i8, value.unchecked_int_payload());
		break;
	default: own = vk == script_array::vec_storage_index(kind); break;
	}
	if (own) { node.set(at, value); }
	return own;
}

// `t = v;` where t names an element of such an array: what a[i] = v puts there, with no holder made, which would take the position of t's place
JAI_NOINLINE bool vm_backend::reg_ref_store_element(const frame& f, uint32_t slot, const script_value& value) const {
	const script_value* const named = frame_slot(f, slot);
	if (!named || named->raw_storage_index() != script_value::TYPEID_REFERENCE) { return false; }
	size_t index = 0;
	script_array* const node = const_cast<script_array*>(named->named_element(index));
	if (!node || !node->is_typed() || index >= node->size_inline() || (value.type_info_raw() && value.type_info_raw()->is_enum)) { return false; }
	const uint8_t fixed = slot_declared_kind(f, slot), kind = fixed ? fixed : detail::ref_declared_kind(*named);
	const type_info* const declared = fixed ? slot_declared_ref(f, slot) : detail::ref_declared_type(*named);
	const type_info* const element = named->holds_place() ? detail::place_enforced_type(named->place_record()) : named->get_reference_holder()->container_element_type.get();
	if (kind && (!declared || !element || detail::declared_ref_kind(element) != kind || (kind == 0xFF && declared->id != element->id))) { return false; }
	return put_own_kind(*node, index, value);
}

// container[at] = given, an array and any index: a value of the array's own kind, or an int into a float array
vm_backend::element_store_verdict vm_backend::reg_put_element(const script_value& container, uint64_t at, const script_value& given) {
	script_array& node = *const_cast<script_array*>(container.unchecked_array_node());
	const script_array::kind_t kind = node.kind();
	const script_value* value = &given;
	if (at >= node.size_inline()) [[unlikely]] { return element_store_verdict::declined; }
	if (value->raw_storage_index() == script_value::TYPEID_REFERENCE && kind != script_array::kind_t::obj) {
		if (!lane_deref_silent(*value)) { return element_store_verdict::declined; }
		value = &value->deref();
	}
	if (kind == script_array::kind_t::hetero || kind == script_array::kind_t::obj) { return reg_store_element(container, at, *value); }
	return put_own_kind(node, at, *value) ? element_store_verdict::stored : element_store_verdict::declined;
}

// map[key] = value; on the values where they stand, those of positions moved in. A copied leaf's word stores a scalar or a text over nothing but those (runs_nothing)
const reg_insn* vm_backend::reg_put_entry(const frame& f, const reg_insn* pc, const reg_insn* next, const script_value& map, script_value& key, script_value& value, bool copied) {
	bool handled = false;
	script_value* entry = nullptr;
	const script_value* const positions = stack_.data() + f.window_base + f.operand_base;
	if (!copied && map_entry_store(const_cast<script_value&>(map), key, value, &key >= positions, &value >= positions, handled) == op_status::failed) [[unlikely]] { return pc; }
	if (!handled && map_scalar_store(const_cast<script_value&>(map), key, value, handled, entry) == op_status::failed) [[unlikely]] { return pc; }
	return handled ? next : nullptr;
}

// A value where a register holds it, or the one a reference names with nothing called and nothing raised
static JAI_FORCEINLINE const script_value* quiet_value(const script_value& held) noexcept {
	return held.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(held) : &held;
}

// A variable's cell that holds another value than an object, or names one: false where telling takes more
bool vm_backend::holds_no_object(const script_value* cell) noexcept {
	const script_value* const value = cell ? quiet_value(*cell) : nullptr;
	return value && value->raw_storage_index() != script_value::TYPEID_OBJECT;
}

JAI_NOINLINE void vm_backend::reg_arr_set_operands(frame& f, const reg_insn* pc) {
	script_value* const slots = stack_.data() + f.window_base;
	const uint8_t at = static_cast<uint8_t>(pc[1].raw);
	if (pc->a() != at) { slots[at] = slots[pc->a()]; }
	if (pc->b() != at + 1) { slots[at + 1] = slots[pc->b()]; }
	if (pc->c() != at + 2) { slots[at + 2] = slots[pc->c()]; }
}

// this.f = an int, where f is declared a float: a var's field may hold a float's word too
JAI_NOINLINE bool vm_backend::reg_this_field_widens(const frame& f, uint32_t slot, script_value& cell, const script_value& v) const noexcept {
	const type_info* declared = nullptr;
	if (v.header_word() != word_of_kind_[script_value::TYPEID_INT] || cell.header_word() != word_of_kind_[script_value::TYPEID_FLOAT] ||
	    !f.this_cd->field_declared_type_raw(slot, declared) || declared != ti_float_) { return false; }
	cell.unchecked_set_float_payload(static_cast<script_float>(v.unchecked_int_payload()));
	return true;
}

// m[k] = a scalar over an entry that holds one of its kind and stamp: the payload alone. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_put_entry_scalar(frame& f, const reg_insn* pc, const script_map& map, script_value* slots) {
	const script_value& value = slots[pc->a()];
	if (!canonical_scalar_word(value.header_word())) { return false; }
	const script_map::value_type* const hit = reg_entry(map, slots[pc->c()]);
	if (!hit || hit->second.header_word() != value.header_word()) { return false; }
	store_canonical_scalar(const_cast<script_value&>(hit->second), value);
	const uint8_t base = static_cast<uint8_t>(f.operand_base);
	if (pc->b() >= base || pc->c() >= base) { reg_release_positions(f, pc, pc->c(), pc->b(), k_reg_none); }
	return true;
}

JAI_NOINLINE const reg_insn* vm_backend::reg_arr_set(frame& f, const reg_insn* pc, script_value* slots) {
	const script_value* const container = quiet_value(slots[pc->b()]);
	const script_value& index = slots[pc->c()];
	const script_value& value = slots[pc->a()];
	const bool statement = pc[2].raw == reg_insn::abc(reg_op::r_load_null, static_cast<uint8_t>(pc[1].raw)).raw;   // its pop behind it
	if (statement && container && container->raw_storage_index() == script_value::TYPEID_MAP && reg_put_entry_scalar(f, pc, container->unchecked_as_map(), slots)) { return pc + 3; }
	if (statement && container && container->raw_storage_index() == script_value::TYPEID_ARRAY && index.raw_storage_index() == script_value::TYPEID_INT) [[likely]] {
		script_array& node = *const_cast<script_array*>(container->unchecked_array_node());
		const uint64_t at = static_cast<uint64_t>(index.unchecked_int_payload());
		bool stored = false;
		if (node.kind() == script_array::kind_t::i64) {
			stored = value.raw_storage_index() == script_value::TYPEID_INT && at < node.ints().size();
			if (stored) { node.ints()[at] = value.unchecked_int_payload(); }
		} else if (node.kind() == script_array::kind_t::f64) {
			script_float number;
			stored = at < node.floats().size() && reg_detail::number_for_float(value, word_of_kind_[script_value::TYPEID_INT], any_int_word_, number);
			if (stored) { node.floats()[at] = number; }
		} else if (node.kind() == script_array::kind_t::b8) {
			stored = value.raw_storage_index() == script_value::TYPEID_BOOL && at < node.bytes().size();
			if (stored) { node.bytes()[at] = value.unchecked_bool_payload() ? 1 : 0; }
		}
		if (stored) [[likely]] {   // two scalars: only the container's position holds something to let go
			if (pc->b() >= f.operand_base && !slots[pc->b()].unchecked_drop_if_shared()) { reg_release_positions(f, pc, pc->b(), k_reg_none, k_reg_none); }
			return pc + 3;
		}
		if (reg_put_plain(f, pc, *container, at, value)) {
			reg_release_positions(f, pc, pc->c(), pc->b(), pc->a());
			return pc + 3;
		}
	}
	return reg_arr_set_any(f, pc, slots);
}

// node[at] = value lets nothing go that may run script, and puts no handle where another one stood: what a copied leaf may store, which reads a T& to a
// handle's object through the handle
static bool runs_nothing(const script_array& node, uint64_t at, const script_value& value) noexcept {
	constexpr uint32_t k_plain = reg_detail::k_scalar_kinds | 1u << script_value::TYPEID_STRING;
	if (node.kind() != script_array::kind_t::hetero) { return node.kind() != script_array::kind_t::obj || node.is_inline(); }   // an inline element's fields are scalars
	return at < node.size_inline() && !((1u << value.raw_storage_index() | 1u << node.values()[at].raw_storage_index()) & ~k_plain);
}

// node[at] = from's object, an array that keeps each element as an object of its own (detail::assign_object)
static bool assign_element_object(const script_array& node, uint64_t at, const script_value::object_holder* from) {
	return node.element_record() && detail::assign_object(node.boxed_objs()[at].handle.get(), from);
}

// container[at] = given, an array and any index, where nothing is asked, raised or run: the value into the storage the array keeps for it. false: nothing touched
JAI_NOINLINE bool vm_backend::reg_put_plain(const frame& f, const reg_insn* pc, const script_value& container, uint64_t at, const script_value& given) {
	script_array& node = *const_cast<script_array*>(container.unchecked_array_node());
	if (at >= node.size_inline()) { return false; }
	const script_value* const value = quiet_value(given);
	if (!value) { return false; }
	const bool boxed = node.kind() == script_array::kind_t::obj && !node.is_inline();
	if (node.is_typed() && !boxed) { return put_own_kind(node, at, *value); }
	const bool copied = pc->op() == reg_op::r_inlined_elem || (f.reg->word_notes[pc - f.reg->code.data()] & k_note_copied);
	if (copied && !runs_nothing(node, at, *value)) { return false; }
	if (!boxed) { return reg_store_kept_element(container, node, at, *value, false); }
	const type_info* const held = value->type_info_raw();
	return value->raw_storage_index() == script_value::TYPEID_OBJECT && held && held->base_type != script_value_type::jai_shared_ptr_type &&
	       assign_element_object(node, at, value->peek_object_holder());
}

JAI_NOINLINE const reg_insn* vm_backend::reg_arr_set_any(frame& f, const reg_insn* pc, script_value* slots) {
	const script_value* container = &slots[pc->b()];
	if (container->raw_storage_index() == script_value::TYPEID_REFERENCE) { container = named_container(*container); }
	script_value& index = slots[pc->c()];
	const reg_insn* next = nullptr;
	script_value& value = slots[pc->a()];
	const bool copied = (f.reg->word_notes[pc - f.reg->code.data()] & k_note_copied) != 0;
	reg_sync(f, pc);
	if (container && pc[2].raw == reg_insn::abc(reg_op::r_load_null, static_cast<uint8_t>(pc[1].raw)).raw) {
		if (container->raw_storage_index() == script_value::TYPEID_ARRAY && index.raw_storage_index() == script_value::TYPEID_INT) {
			const uint64_t at = static_cast<uint64_t>(index.unchecked_int_payload());
			reg_clear_held(f);
			const bool left = copied && !runs_nothing(*container->unchecked_array_node(), at, value);
			const element_store_verdict stored = left ? element_store_verdict::declined : reg_put_element(*container, at, value);
			if (stored == element_store_verdict::failed) [[unlikely]] { return pc; }
			if (stored == element_store_verdict::stored) { next = pc + 3; }
		} else if (container->raw_storage_index() == script_value::TYPEID_MAP) {
			next = reg_put_entry(f, pc, pc + 3, *container, index, value, copied);
			if (next == pc) [[unlikely]] { return pc; }
		}
	}
	if (!next) { reg_arr_set_operands(f, pc); }
	else if (!is_unwinding_) [[likely]] { reg_release_positions(f, pc, pc->c(), pc->b(), pc->a()); }
	return next;
}

// An element copied from an array to one of its kind, where the copy runs nothing: a scalar, a text, or a class value both keep inline (cells of
// scalars). False: nothing is written
static JAI_FORCEINLINE bool copies_element(script_array& to, uint64_t at, const script_array& from, uint64_t i) {
	if (from.kind() != to.kind()) { return false; }
	switch (to.kind()) {
	case script_array::kind_t::i64:
		if (at >= to.ints().size() || i >= from.ints().size()) { return false; }
		to.ints()[at] = from.ints()[i];
		return true;
	case script_array::kind_t::f64:
		if (at >= to.floats().size() || i >= from.floats().size()) { return false; }
		to.floats()[at] = from.floats()[i];
		return true;
	case script_array::kind_t::b8: case script_array::kind_t::c8: case script_array::kind_t::u8: case script_array::kind_t::i8:
		if (at >= to.bytes().size() || i >= from.bytes().size()) { return false; }
		to.bytes()[at] = from.bytes()[i];
		return true;
	case script_array::kind_t::str:
		if (at >= to.strs().size() || i >= from.strs().size()) { return false; }
		if (to.live_elem_refs) [[unlikely]] { to.release_element_views(); }
		to.strs()[at] = from.strs()[i];
		return true;
	default:
		if (!to.is_inline() || !from.is_inline() || to.inline_class() != from.inline_class() || at >= to.size_inline() || i >= from.size_inline()) { return false; }
		to.inline_assign_from_cells(at, from.inline_element(i));
		return true;
	}
}

// node[at] = source[i] of an element kept as a value or as an object of its class. Out of line: inlined, it costs every ELEM_PUT registers
JAI_NOINLINE bool vm_backend::reg_put_boxed(const frame& f, const reg_insn* pc, const script_value& into, uint64_t at, const script_array& source, uint64_t i) {
	const script_value* const kept = reg_detail::kept_element(source, i);
	if (kept && reg_put_plain(f, pc, into, at, *kept)) { return true; }
	const script_array& node = *into.unchecked_array_node();
	return node.element_record() && source.element_record() && !node.is_inline() && !source.is_inline() && at < node.size_inline() && i < source.size_inline() &&
	       pc->op() != reg_op::r_inlined_elem && !(f.reg->word_notes[pc - f.reg->code.data()] & k_note_copied) &&
	       assign_element_object(node, at, source.boxed_objs()[i].handle.get());
}

JAI_NOINLINE const reg_insn* vm_backend::reg_elem_put(frame& f, const reg_insn* pc, script_value* slots) {
	const uint32_t word = pc[1].raw;
	const auto kept_at = [&](uint8_t at, bool field, bool name) JAI_FORCEINLINE_LAMBDA -> const script_value* {
		if (field && name) {
			const script_value* const cell = reinterpret_cast<const script_value*>(slots[at].unchecked_payload_bits());
			return cell ? cell : reg_hold(f, at);
		}
		if (field || name) { return field ? frame_this_field(f, at + 1u) : reg_name_value(f, f.reg->name_rows[at]); }
		const script_value* const quiet = quiet_value(slots[at]);
		return quiet ? quiet : reg_detail::placed_element(slots[at]);
	};
	const script_value* const into = kept_at(static_cast<uint8_t>(word), (word & k_put_to_field) != 0, (word & k_put_to_name) != 0);
	if (into && into->raw_storage_index() == script_value::TYPEID_ARRAY && (pc->c() == k_reg_none || slots[pc->c()].raw_storage_index() == script_value::TYPEID_INT)) [[likely]] {
		script_array& node = *const_cast<script_array*>(into->unchecked_array_node());
		const uint64_t at = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(word >> k_put_offset_shift))) +
		                    (pc->c() == k_reg_none ? 0u : static_cast<uint64_t>(slots[pc->c()].unchecked_int_payload()));
		const reg_insn* const next = pc + 2 + ((word >> k_put_words_shift) & k_put_words_mask);
		if (word & k_put_element) {
			const script_value* const from = kept_at(pc->a(), (word & k_put_from_field) != 0, (word & k_put_from_name) != 0);
			if (from && from->raw_storage_index() == script_value::TYPEID_ARRAY && slots[pc->b()].raw_storage_index() == script_value::TYPEID_INT) {
				const script_array& source = *from->unchecked_array_node();
				const uint64_t i = static_cast<uint64_t>(slots[pc->b()].unchecked_int_payload());
				if (copies_element(node, at, source, i)) {
					if ((word & k_put_lets_go) && !slots[pc->a()].unchecked_drop_if_shared()) { reg_release_positions(f, pc, pc->a(), k_reg_none, k_reg_none); }
					return next;
				}
				if (!(word & k_put_lets_go) && reg_put_boxed(f, pc, *into, at, source, i)) { return next; }   // an array let go ends its elements ahead of the store
			}
		} else if (node.kind() == script_array::kind_t::i64) {
			if (slots[pc->a()].raw_storage_index() == script_value::TYPEID_INT && at < node.ints().size()) { node.ints()[at] = slots[pc->a()].unchecked_int_payload(); return next; }
		} else if (node.kind() == script_array::kind_t::f64) {
			if (script_float number; at < node.floats().size() && reg_detail::number_for_float(slots[pc->a()], word_of_kind_[script_value::TYPEID_INT], any_int_word_, number)) { node.floats()[at] = number; return next; }
		} else if (reg_put_plain(f, pc, *into, at, slots[pc->a()])) {
			if ((word & k_put_lets_go) && !slots[pc->a()].unchecked_drop_if_shared()) { reg_release_positions(f, pc, pc->a(), k_reg_none, k_reg_none); }
			return next;
		}
	}
	const reg_insn* const next = reg_elem_put_any(f, pc, slots);
	if (f.reg && !f.reg->held_from.empty()) { reg_clear_held(f); }
	return next;
}

// A site whose arrays, maps or values ELEM_PUT does not take stops asking: past the misses its word keeps, both its words are jumps to the ones behind
// them, which any walk over the code reads as such. Always nullptr
static JAI_NOINLINE const reg_insn* element_put_missed(const reg_insn* pc) noexcept {
	if (pc->op() != reg_op::r_elem_put) { return nullptr; }   // retired already
	uint32_t& word = const_cast<reg_insn*>(pc)[1].raw;
	if ((word >> k_put_misses_shift) != 0xFu) {
		word += 1u << k_put_misses_shift;
	} else {
		word = reg_insn::sj(reg_op::r_jmp, 0).raw;
		detail::shared_word_release(const_cast<reg_insn*>(pc)->raw, reg_insn::sj(reg_op::r_jmp, 1).raw);
	}
	return nullptr;
}

JAI_NOINLINE const reg_insn* vm_backend::reg_elem_put_any(frame& f, const reg_insn* pc, script_value* slots) {
	const uint32_t word = pc[1].raw;
	const uint8_t from_reg = pc->a();   // script the store runs may come here again and retire the site: its words are read ahead of it
	const bool leaf = pc->op() == reg_op::r_inlined_elem;   // no words follow that raise, and nothing here may run script
	const bool copied = leaf || (f.reg->word_notes[pc - f.reg->code.data()] & k_note_copied);
	const auto outside = [&](const reg_insn* at_word, uint64_t index, const script_array& node) -> const reg_insn* {
		if (!leaf) { return nullptr; }   // the words raise it: no miss of the site's
		reg_element_fault(f, at_word, index, node.size());
		return pc;
	};
	const auto kept_at = [&](uint8_t reg, bool field, bool name) -> const script_value* {
		if (leaf) { return reinterpret_cast<const script_value*>(slots[reg].unchecked_payload_bits()); }
		if (field && name) {   // found again as its fetch finds it, which takes a map too
			const reg_insn from = f.reg->held_from[reg - f.reg->held_base];
			field = from.op() == reg_op::r_this_index;
			name = from.op() == reg_op::r_name_index;
			if (name) { return reg_name_value(f, f.reg->name_rows[from.bx()]); }
			reg = from.b();
		}
		if (field) { return frame_this_field(f, reg + 1u); }
		if (name) { return reg_name_value(f, f.reg->name_rows[reg]); }
		const script_value* const quiet = quiet_value(slots[reg]);
		return quiet ? quiet : reg_detail::loaded_referent(slots[reg]);
	};
	const script_value* const container = kept_at(static_cast<uint8_t>(word), (word & k_put_to_field) != 0, (word & k_put_to_name) != 0);
	const script_value* value = &slots[from_reg];
	if (!container) { return word & k_put_to_name ? nullptr : element_put_missed(pc); }   // a stale name row is no miss: the words find the name again
	const reg_insn* const next = pc + 2 + ((word >> k_put_words_shift) & k_put_words_mask);
	reg_sync(f, leaf ? pc : next - 3);   // the store's own word, which an error or a destructor's trace names
	const int64_t offset = static_cast<int8_t>(word >> k_put_offset_shift);
	uint64_t at = static_cast<uint64_t>(offset);
	if (container->raw_storage_index() == script_value::TYPEID_MAP) {
		if ((word & k_put_element) || at || pc->c() == k_reg_none) { return element_put_missed(pc); }
		if (const reg_insn* const put = reg_put_entry(f, pc, next, *container, slots[pc->c()], slots[from_reg], copied); put != next) { return put ? put : element_put_missed(pc); }
		if (!leaf && pc->c() >= f.operand_base) {   // the words behind would let the key's position go
			script_value& key = stack_[f.window_base + pc->c()];   // the store may have run a destructor
			if (!value_stack::dtor_elidable(key) && !key.unchecked_drop_if_shared()) { reg_clear_slot(key, f, pc); }
		}
	} else {
		if (container->raw_storage_index() != script_value::TYPEID_ARRAY) { return element_put_missed(pc); }
		if (pc->c() != k_reg_none) {
			if (slots[pc->c()].raw_storage_index() != script_value::TYPEID_INT) { return element_put_missed(pc); }
			at += static_cast<uint64_t>(slots[pc->c()].unchecked_int_payload());
			if (leaf && offset != 0 && (static_cast<int64_t>(at) < slots[pc->c()].unchecked_int_payload()) != (offset < 0)) {
				(void)raise_(make_error_code(runtime_error_code::invalid_numeric_operand), detail::int_overflow_text(offset < 0 ? token_type::minus : token_type::plus));
				return pc;
			}
		}
		script_array& node = *const_cast<script_array*>(container->unchecked_array_node());
		script_value held = make_null();
		bool array_first = false;   // the array an element is read from stands at a position, which the words let go before the store: that may run script
		if (word & k_put_element) {
			const script_value* const from = kept_at(from_reg, (word & k_put_from_field) != 0, (word & k_put_from_name) != 0);
			if (!from && (word & k_put_from_name)) { return nullptr; }
			if (!from || from->raw_storage_index() != script_value::TYPEID_ARRAY || slots[pc->b()].raw_storage_index() != script_value::TYPEID_INT) { return element_put_missed(pc); }
			const script_array& source = *from->unchecked_array_node();
			const uint64_t i = static_cast<uint64_t>(slots[pc->b()].unchecked_int_payload());
			if (i >= source.size_inline()) { return outside(pc + 1, i, source); }
			if (at >= node.size_inline()) { return outside(pc, at, node); }
			value = nullptr;
			if (source.kind() == script_array::kind_t::hetero) {
				value = &source.values()[i];
			} else if (!copies_element(node, at, source, i)) {
				value = &(held = source.get(i, engine_));
			}
			if (value && (word & k_put_lets_go)) { array_first = !(runs_nothing(node, at, *value) && from->unchecked_array_count() >= 2); }
		} else if (at >= node.size_inline()) {
			return outside(pc, at, node);
		}
		if (value) {
			if (copied && !runs_nothing(node, at, *value)) { return nullptr; }
			script_value& position = slots[from_reg];
			const int64_t bits = position.unchecked_payload_bits();
			const uint64_t header = position.header_word();
			if (array_first && !position.unchecked_drop_if_shared()) { return element_put_missed(pc); }   // the statement's own array, or a reference to one: the words' own
			const element_store_verdict stored = reg_put_element(*container, at, *value);
			if (stored == element_store_verdict::failed) [[unlikely]] { return pc; }
			if (stored == element_store_verdict::declined) {
				if (array_first) {   // nothing ran, so its other owner has it still
					(void)detail::strong_from_object(reinterpret_cast<script_array*>(bits)).release();
					stack_[f.window_base + from_reg].unchecked_land_word(bits, header);
				}
				return element_put_missed(pc);
			}
		}
	}
	if ((word & k_put_lets_go) && !is_unwinding_) {
		script_value& position = stack_[f.window_base + from_reg];
		if (!value_stack::dtor_elidable(position) && !position.unchecked_drop_if_shared()) { reg_clear_slot(position, f, pc); }
	}
	return next;
}

// r_inlined_elem: the word it goes on at, itself where it raised, nullptr where it did nothing and the call does it all
JAI_NOINLINE const reg_insn* vm_backend::reg_inlined_element(frame& f, const reg_insn* pc, script_value* slots) {
	const uint32_t how = pc[1].raw, act = how >> k_elem_act_shift;
	if (act == k_elem_store) { return reg_elem_put(f, pc, slots); }
	const script_value& array = *reinterpret_cast<const script_value*>(slots[static_cast<uint8_t>(how)].unchecked_payload_bits());
	const script_array& node = *array.unchecked_array_node();
	if (act != k_elem_read) {
		const int64_t size = static_cast<int64_t>(node.size());
		slots[pc->a()].unchecked_land_word(act == k_elem_size ? size : size == 0, word_of_kind_[act == k_elem_size ? script_value::TYPEID_INT : script_value::TYPEID_BOOL]);
		return pc + 2;
	}
	const script_value& index = slots[pc->c()];
	if (index.raw_storage_index() != script_value::TYPEID_INT) { return nullptr; }
	const uint64_t at = static_cast<uint64_t>(index.unchecked_int_payload());
	if (at >= node.size_inline()) {
		reg_element_fault(f, pc, at, node.size());
		return pc;
	}
	const bool chars = node.kind() == script_array::kind_t::c8;
	int64_t bits = chars ? node.bytes()[at] : 0;
	const uint64_t hdr = chars ? word_of_kind_[script_value::TYPEID_CHAR] : reg_detail::element_word(array, at, 0, false, word_of_kind_, bits);
	if (!hdr) { return nullptr; }
	slots[pc->a()].unchecked_land_word(bits, hdr);
	return pc + 2;
}

// r_kill_regs past the slots that hold nothing to release
JAI_NOINLINE void vm_backend::reg_kill_slots(frame& f, uint8_t base, uint8_t count, uint8_t flags) {
	reg_clear_held(f);
	for (uint8_t n = count; n-- > 0;) {
		script_value& local = stack_[f.window_base + base + n];
		const uint32_t slot = f.standing.far_slots + base + n;
		if (flags && local.raw_storage_index() == script_value::TYPEID_OBJECT && local.unchecked_object_count() > 1) {   // a class value something else still holds
			kill_frame_slots(f, slot, k_kill_value_local | (flags & k_kill_regs_inlined_local ? k_kill_inlined_local : 0u));
		} else if (local.is_reference() && slot < f.window_live) {
			kill_frame_slot_out_of_line(f, slot);
		} else {
			if (local.holds_place()) { retire_elem_place_slot(local); }   // a copied leaf's, among the frame's positions
			const script_value dying = std::move(local);   // its destructor may reenter: the slot is null first
		}
	}
}

JAI_NOINLINE op_status vm_backend::exec_reg_stack_op(frame& f, uint32_t source_ip, uint16_t aux) {
	f.ip = source_ip;
	const size_t op_top = f.window_base + f.reg->operand_base + aux;
#ifndef NDEBUG
	for (size_t i = op_top; i < stack_.size(); ++i) {
		assert(value_stack::dtor_elidable(stack_.slots[i]) && "reg_loop: managed value leaked above operand depth");
	}
#endif
	if (has_live_elem_places()) [[unlikely]] {
		for (size_t i = f.window_base + f.reg->operand_base; i < op_top; ++i) {
			if (stack_[i].holds_place()) { stack_[i].mint_place(); }
		}
	}
	stack_.count = op_top;
	const vm_instruction& ins = f.code->code[source_ip];
	op_status st{};
	bool did_jump = false;
	switch (ins.op) {
		case opcode::op_const:             push_constant(*f.code, ins.a); break;
		case opcode::op_const_folded:
		case opcode::op_null:
		case opcode::op_true:
		case opcode::op_false:
		case opcode::op_dup:               exec_stack_trivial(f, ins); break;
		case opcode::op_pop:               exec_discard_top(); break;
		case opcode::op_to_bool:           exec_to_bool(); break;
		case opcode::op_deref_top:         exec_deref_top(f, ins); break;
		case opcode::op_load:              st = exec_load(f, ins); break;
		case opcode::op_store:
			// a statement's store is the store that leaves no result, with its pop done: its rows take the value where it stands
			if (!(ins.c & store_flag_no_result) && next_op_discards_result(f) && !debug_hook_ && !reference_mode_ && !parallel_worker_) {
				st = exec_store(f, vm_instruction{opcode::op_store, ins.a, ins.b, ins.c | store_flag_no_result});
				if (st != op_status::failed && !is_unwinding_) { ++f.ip; }
				break;
			}
			st = exec_store(f, ins);
			break;
		case opcode::op_compound_store:    st = exec_compound_store(f, ins); break;
		case opcode::op_incdec:            st = exec_incdec(f, ins); break;
		case opcode::op_decl_var:          st = exec_decl_var(f, ins); break;
		case opcode::op_decl_ref_ident:    st = exec_decl_ref_ident(f, ins); break;
		case opcode::op_decl_ref_value:    st = exec_decl_ref_value(f, ins); break;
		case opcode::op_destructure:       st = exec_destructure(f, ins); break;
		case opcode::op_binary:            st = exec_binary(f, ins); break;
		case opcode::op_unary:             st = exec_unary(f, ins); break;
		case opcode::op_math:              st = exec_math(f, ins); break;
		case opcode::op_vec_words:         exec_vec_words(f, ins); break;
		case opcode::op_array:             exec_array(f, ins); break;
		case opcode::op_map:               exec_map(f, ins); break;
		case opcode::op_index:             st = exec_index(f, ins); break;
		case opcode::op_get_member:        st = exec_get_member(f, ins); break;
		case opcode::op_get_member_path:   st = exec_get_member_path(f, ins); break;
		case opcode::op_set_member:
			st = exec_set_member(f, ins);
			if (st != op_status::failed && !(ins.b & set_member_flag_no_result) && !is_unwinding_ && next_op_discards_result(f)) {
				exec_discard_top();
				++f.ip;
			}
			break;
		case opcode::op_probe_callee:      st = exec_probe_callee(f, ins); break;
		case opcode::op_probe_member:      st = exec_probe_member(f, ins); break;
		case opcode::op_call_from_scratch:
			st = exec_call_from_scratch(f, ins);
			if (st != op_status::failed && !switch_to_ && !is_unwinding_ && next_op_discards_result(f)) {
				exec_discard_top();
				++f.ip;
			}
			break;
		case opcode::op_call:
			st = exec_call(f, ins);
			if (st != op_status::failed && !switch_to_ && !is_unwinding_ && next_op_discards_result(f)) {
				exec_discard_top();
				++f.ip;
			}
			break;
		case opcode::op_call_builtin:
			st = exec_call_builtin(f, ins);
			if (st != op_status::failed && !switch_to_ && !is_unwinding_ && next_op_discards_result(f)) {
				exec_discard_top();
				++f.ip;
			}
			break;
		case opcode::op_call_method:
			if (!debug_hook_ && !reference_mode_ && !parallel_worker_) {
				if (frame* callee = enter_lean_method_call(f, ins)) {
					switch_to_ = callee;
					return {};
				}
			}
			st = exec_call_method_general(f, ins);
			if (st != op_status::failed && !switch_to_ && !is_unwinding_ && next_op_discards_result(f)) {
				exec_discard_top();
				++f.ip;
			}
			break;
		case opcode::op_call_temp:         st = exec_call_temp(f, ins); break;
		case opcode::op_iter_next:
			if (!debug_hook_ && !reference_mode_ && !parallel_worker_) {   // with the loop's branch after it, taken in place
				st = exec_iter_next_branch(f, ins);
				did_jump = f.ip != source_ip;
				break;
			}
			st = exec_iter_next(f, ins);
			break;
		case opcode::op_kill_slot:
			if (ins.b) { kill_frame_slots(f, ins.a, ins.b); } else { kill_frame_slot_out_of_line(f, ins.a); }
			if (ins.c && !is_unwinding_) { f.ip = ins.c - 1; did_jump = true; }
			break;
		case opcode::op_func_decl:         st = declare_function(f, ins); break;
		case opcode::op_closure:           st = exec_closure(f, ins); break;
		case opcode::op_bind_captures:     st = exec_bind_captures(f, ins); break;
		case opcode::op_null_guard:
			if (exec_null_guard(ins.b != 0)) { f.ip = ins.a; did_jump = true; }
			break;
		case opcode::op_scope_push:        exec_scope_push(); break;
		case opcode::op_scope_pop:         pop_scopes_pooled(1); break;
		case opcode::op_scope_pop_n:       pop_scopes_pooled(ins.a); break;
		case opcode::op_error:             st = exec_error_op(f, ins); break;
		case opcode::op_implicit_return:   exec_implicit_return(); break;
		case opcode::op_capture_arg: {
			// an argument's capture reads the callee its call's probe fixed: the probe's word stands in as the pending entry for the op
			const bool lent = ((ins.c >> 2) & 7) == capture_form_probe && lend_probe_word(f, ins.a);
			st = exec_extended(f, ins);
			if (lent && st != op_status::failed && !switch_to_ && !is_unwinding_) { pending_callees_.pop_back(); }
			break;
		}
		default:                           st = exec_extended(f, ins); break;
	}
	if (st == op_status::failed || switch_to_ || is_unwinding_) { return st; }
	if (!did_jump) { ++f.ip; }
	return {};
}

// REC's frame as a register call pushes it: call_record::lean_shape says what the push leaves as it finds it. It names no instruction: every word that
// calls out of the loop names itself first (JAI_REG_SYNC_IP), as it has to after any word that did not. A Debug build gives the frame a place
// no code has, which what reads one refuses (reg_chunk::leaf_frames_at, reg_exit_of, JAI_REG_RELOAD)
#ifndef NDEBUG
#define JAI_REG_PUSHED(REC) \
	do { \
		assert(!(REC).f.side_bases_saved && "a planned record at rest"); \
		(REC).f.ip = (REC).f.reg_pc = k_invalid_u32; \
	} while (false)
#else
#define JAI_REG_PUSHED(REC) ((void)0)
#endif

// What a method's call site answers for a receiver of class cd: the row it kept first, else one of the others it met. form null: none it can enter
struct vm_backend::reg_method_target {
	const reg_chunk* form = nullptr;
	chunk* body = nullptr;
	const lean_entry_plan* plan = nullptr;
	const class_definition* level = nullptr;
	bool field_free = false, binds = false;
	JAI_FORCEINLINE reg_method_target(const reg_call_site& cs, const reg_call_runtime& rt, const class_definition* cd) noexcept {
		if (cd == cs.cached_cd) [[likely]] {
			assert(cs.cached_epoch == cd->method_epoch() && "a class changed under a warm site");
			form = cs.cached_reg;
			body = rt.cached_body;
			plan = static_cast<const lean_entry_plan*>(rt.cached_plan);
			level = rt.cached_level;
			field_free = rt.field_free;
			binds = rt.binds;
			return;
		}
		for (uint8_t i = 0; i < rt.poly_count; ++i) {
			const reg_method_pic_entry& pe = rt.poly[i];
			if (pe.cd != cd) { continue; }
			assert(pe.epoch == cd->method_epoch() && "a class changed under a warm site");
			form = pe.reg;
			body = pe.body;
			plan = static_cast<const lean_entry_plan*>(pe.plan);
			level = pe.level;
			field_free = pe.field_free;
			binds = pe.binds;
			return;
		}
	}
};

// A call the loop enters by itself: a record and the depth for it, no poll due, no cap passed
JAI_FORCEINLINE bool vm_backend::reg_call_room() noexcept {
	return (call_records_top_ < call_gate_ || call_gate_refill()) && budget_tick_ < 1023 && !call_memory_tripped();
}

// Whether nothing around the frame stands ahead of the program's function its call names
JAI_FORCEINLINE bool vm_backend::reg_free_name_reads_global(const frame& f, const reg_call_runtime& rt) const noexcept {
	return !f.locals || (!f.locals->is_method ? !frame_scope_active(f) : (f.code->call_sites[rt.site_idx].callee.this_global && frame_globals_hold(f)));
}

// Whether a function value's names read the scope that stands: a named function's, or a lambda's that holds no `this`
JAI_FORCEINLINE bool vm_backend::reg_function_stands(const script_defined_function& fn) const noexcept {
	return !fn.captures_this && (fn.closure_env ? fn.closure_env.get() == environment_.get() && fn.program_lifetime() : fn.stands_in(environment_.get()));
}

// A register call's frame over a script function whose arguments stand bound; the frame that runs from here
JAI_FORCEINLINE vm_backend::frame* vm_backend::reg_push_function(frame& f, const reg_chunk& form, const reg_entered& to, const reg_insn* pc, uint16_t land) {
	f.ip = to.call_ip;
	f.reg_pc = static_cast<uint32_t>(pc + 1 - form.code.data());   // the bind may have taken the caller out of its registers
	chunk* const callee_body = to.body;
	const reg_chunk* const callee_rc = callee_body->reg_body.get();
	const chunk::function_plan& plan = callee_body->entry_plan;
	++budget_tick_;
	assert(!has_return_value_);
	call_record& rec = *call_records_[call_records_top_++];
	if (rec.lean_shape != plan.serial) {
		if (static_cast<int64_t>(rec.lean_shape) >= 0) [[unlikely]] { shape_function_record(rec); }
		rec.lean_shape = plan.serial;
		rec.return_type = plan.return_type;
		rec.return_conv_class = plan.return_conv;
		rec.locals.function_name = to.fn.name;
	}
	rec.f.unit = to.fn.unit;   // the functions two runs make of one body share its plan
	rec.reg_call = 2;
	rec.f.plain_exit = f.reg != nullptr;   // the bind may have boxed one of the caller's locals
	rec.reg_land = land;
	rec.f.standing = {};
	rec.f.window_live = callee_rc->frame_slots;
	rec.caller = &f;
	rec.f.pending_base = pending_callees_.size();
	rec.locals.scope_state = static_cast<uint8_t>(detail::member_scope_state::none);
	if (!to.stands) [[unlikely]] { reg_switch_fn_env(rec, to.fn, *callee_body); }
	++current_call_depth_;
	rec.f.code = callee_body;
	rec.f.reg = callee_rc;
	assert((callee_body->code[0].op != opcode::op_bind_captures || to.fn.captures_ptr()) && "the captures of a function value, which function_frame binds");
	JAI_REG_PUSHED(rec);
	const size_t new_wb = f.window_base + to.arguments;
	rec.f.window_base = new_wb;
	rec.f.stack_base = f.window_base + to.base;
	rec.f.operand_base = callee_rc->operand_base;
	enter_unit(to.fn.unit);
	frames_.push_back(&rec.f);
	stack_.count = new_wb + to.argc;
	stack_.fill_zero_short_to(new_wb + callee_rc->frame_size);
	return &rec.f;
}

// The same over a script method's: its receiver where it stands, which the caller keeps through the call
JAI_FORCEINLINE vm_backend::frame* vm_backend::reg_push_method(frame& f, const reg_chunk& form, const reg_insn* pc, const reg_method_target& to, class_instance* inst, const script_value& receiver, size_t stack_base) {
	const reg_call_site& cs = form.call_sites[pc->bx()];
	const lean_entry_plan& plan = *to.plan;
	f.ip = form.call_runtime[pc->bx()].call_ip;
	f.reg_pc = static_cast<uint32_t>(pc + 1 - form.code.data());
	++budget_tick_;
	assert(!has_return_value_);
	call_record& rec = *call_records_[call_records_top_++];
	if (rec.lean_shape != plan.serial) {
		if (static_cast<int64_t>(rec.lean_shape) <= 0) [[unlikely]] { shape_lean_record(rec); }
		rec.lean_shape = plan.serial;
		rec.return_type = plan.return_type;
		rec.return_conv_class = plan.return_conv;
		rec.locals.function_name = plan.name;
		rec.locals.scope_static = plan.cls;
		rec.ast = plan.decl.get();
		rec.f.unit = plan.unit;
	}
	rec.reg_call = 2;
	rec.f.plain_exit = f.reg != nullptr;   // the bind may have boxed one of the caller's locals
	rec.f.standing = {};
	rec.f.window_live = to.form->frame_slots;
	rec.reg_land = cs.ret_land;
	rec.caller = &f;
	rec.f.pending_base = pending_callees_.size();
	rec.locals.scope_state = 0;
	if (environment_.get() != plan.definition_env.get()) [[unlikely]] { reg_switch_env(rec, plan.definition_env); }
	reg_detail::borrow_handle_bits(*rec.locals.this_object_ptr, receiver);
	rec.this_borrowed = true;
	rec.locals.is_method = true;
	++current_call_depth_;
	rec.f.code = to.body;
	rec.f.reg = to.form;
	assert(to.body->code[0].op != opcode::op_bind_captures);
	JAI_REG_PUSHED(rec);
	const size_t new_wb = f.window_base + pc->a();
	rec.f.window_base = new_wb;
	rec.f.stack_base = stack_base;
	rec.f.operand_base = to.form->operand_base;
	enter_unit(plan.unit);
	frames_.push_back(&rec.f);
	assert(to.binds == (plan.member_class && member_layout_same_out_of_line(*to.body, inst->get_class_definition())) && "a site binds as its class stands");
	if (to.binds) {   // decided when the site took its answer, which no class change outlives
		rec.f.this_inst = inst;
		rec.f.this_cd = inst->get_class_definition();
		rec.f.this_gen = *layout_gen_;
	} else {
		rec.f.this_inst = nullptr;
	}
	stack_.count = new_wb + cs.argc;
	stack_.fill_zero_short_to(new_wb + to.form->frame_size);
	return &rec.f;
}

// A plain register call's return (frame::plain_exit): the record and its window go and the result's two words land where the call put
// its result. What reg_pop_to_caller does for a frame that holds no environment, constructor, pin or side state. The caller's frame, which goes on
// at its reg_pc; nullptr: it is the running one and unwinds, or left its registers (reg_trampoline_)
JAI_FORCEINLINE vm_backend::frame* vm_backend::reg_leave_plain(frame& f, const reg_insn* pc, int64_t ret_bits, uint64_t ret_hdr) {
	static_assert(offsetof(call_record, f) == 0, "record_of takes a frame for its record");
	call_record& rec = record_of(f);
	frame* const caller = rec.caller;
	assert(&f == frames_.back() && rec.reg_call == 2 && !rec.f.side_bases_saved &&
	       !rec.locals.boxed_cells && caller->reg && pending_callees_.size() <= rec.f.pending_base && "a frame that broke the plain return kept plain_exit");
	const uint32_t land = rec.reg_land;
	if (rec.locals.is_method) {
		rec.locals.this_object_ptr->unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		rec.this_borrowed = false;
		rec.locals.is_method = false;
		rec.f.this_inst = nullptr;
	}
	const size_t window_top = stack_.size();
	const size_t stack_base = rec.f.stack_base;
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
	assert_other_registers_trivial(f);
#endif
	const bool released = reg_release_owned(f);
	if (!released) [[unlikely]] {
		reg_release_window(f, pc);
	} else {
		stack_.count = stack_base;
		if (stack_base < stack_.minted_elem_top) [[unlikely]] { retire_minted_elem_places(stack_base); }
	}
	--current_call_depth_;
	--call_records_top_;
	frames_.pop_back();
	frame_unit_sync();
	const reg_chunk* const form = caller->reg;
	caller->operand_base = form->operand_base;
	const size_t need = caller->window_base + form->frame_size;
	if (!released) [[unlikely]] {
		if (is_unwinding_) [[unlikely]] {
			reg_land_words(nullptr, ret_bits, ret_hdr);
			return nullptr;
		}
		stack_.fill_zero_short_to(need);
	} else if (need > window_top) {
		stack_.count = window_top;   // the slots below it stand released; what the caller's frame holds above was never this window's
		stack_.fill_zero_short_to(need);
	} else {
		stack_.count = need;
	}
	script_value* const slots = stack_.data() + caller->window_base;
	if (land < k_reg_none) {
		script_value& landed = slots[land];
		if (value_stack::dtor_elidable(landed)) [[likely]] {
			landed.unchecked_land_word(ret_bits, ret_hdr);
			return caller;
		}
		reg_land_words(&landed, ret_bits, ret_hdr);
	} else if (land == k_reg_none) {
		if ((value_stack::trivial_payload_mask >> (ret_hdr & 0xFFu)) & 1u) [[likely]] { return caller; }
		reg_land_words(nullptr, ret_bits, ret_hdr);
	} else {
		// the call predicted its result's kind: its own operand position, which the callee's window left empty, takes the result, and the
		// caller leaves the register form where the result is of another kind
		assert(value_stack::dtor_elidable(slots[land & 0xFFu]));
		slots[land & 0xFFu].unchecked_land_word(ret_bits, ret_hdr);
		if ((ret_hdr & mask_of_kind_[land >> 8]) == word_of_kind_[land >> 8]) [[likely]] { return caller; }
		if (!reg_result_exit(*caller, static_cast<uint8_t>(land), static_cast<uint8_t>(land >> 8))) { return caller; }
		reg_trampoline_ = true;
		return nullptr;
	}
	return is_unwinding_ ? nullptr : caller;
}
JAI_NOINLINE vm_backend::frame* vm_backend::reg_leave_plain_any(frame& f, const reg_insn* pc, int64_t bits, uint64_t header) { return reg_leave_plain(f, pc, bits, header); }

// GUARD_CLASS: whether the receiver runs the leaf made for its site's class, which then stands as the leaf's
JAI_FORCEINLINE bool vm_backend::reg_class_guarded(frame& f, const reg_insn* pc, script_value* slots) {
	const uint8_t a = pc->a();
	const reg_inline_site& is = f.reg->inline_sites[pc->bx()];
	class_instance* inst = f.this_inst;
	if (a != k_reg_none) {
		const script_value* const recv = a == k_reg_field ? frame_this_field(f, is.recv_field + 1u) : &slots[a];
		script_value::object_holder* h = nullptr;
		if (!recv) [[unlikely]] {
		} else if (recv->raw_storage_index() == script_value::TYPEID_OBJECT) [[likely]] {
			h = recv->unchecked_object_handle().get();
		} else if (recv->raw_storage_index() == script_value::TYPEID_REFERENCE) {
			h = is.own_this && a != k_reg_field && a >= f.operand_base ? reg_leaf_receiver(f, slots[a], pc->bx()) : reg_detail::named_receiver(*recv);
		}
		inst = h && h->is_instance() ? h->unchecked_instance() : nullptr;
	} else {
		assert((!inst || inst->get_class_definition() != f.this_cd || f.this_gen == *layout_gen_) && "a layout move left a frame bound");
	}
	if (!inst || (inst->get_class_definition() != is.expected_cd && !reg_guard_subclass(f, pc->bx(), inst->get_class_definition()))) [[unlikely]] { return false; }
	f.inline_inst = inst;
	if (is.own_this) {
		const uint64_t word = word_of_kind_[script_value::TYPEID_INT];
		slots[is.own_this].unchecked_land_word(reinterpret_cast<int64_t>(f.this_inst), word);
		slots[is.own_this + 1].unchecked_land_word(reinterpret_cast<int64_t>(f.this_cd), word);
		f.this_inst = inst;
		f.this_cd = inst->get_class_definition();
		f.this_gen = *layout_gen_;
	}
	return true;
}

// The typed words: raw scalars in, a raw scalar out. Each is written once, for run_reg_loop's switch and for the chain, where a word jumps straight to the next word's own
// function. false: nothing was done, and run_reg_loop raises the fault or takes the guard's exit
#if defined(JAI_MUST_TAIL) && defined(_MSC_VER) && !defined(__clang__)
#pragma optimize("t", on)   // MSVC refuses one of the jumps under /O1
#endif
struct typed_words {
	static JAI_FORCEINLINE script_int int_at(const script_value* slots, uint8_t r) { assert(slots[r].raw_storage_index() == script_value::TYPEID_INT); return slots[r].unchecked_int_payload(); }
	static JAI_FORCEINLINE script_float float_at(const script_value* slots, uint8_t r) { assert(slots[r].raw_storage_index() == script_value::TYPEID_FLOAT); return slots[r].unchecked_float_payload(); }
	static JAI_FORCEINLINE bool bool_at(const script_value* slots, uint8_t r) { assert(slots[r].raw_storage_index() == script_value::TYPEID_BOOL); return slots[r].unchecked_bool_payload(); }
	static JAI_FORCEINLINE bool land(script_value& to, int64_t bits, uint64_t kind) { assert(vm_backend::value_stack::dtor_elidable(to)); to.unchecked_land_word(bits, kind); return true; }

#define JAI_TYPED_WORD(NAME) static JAI_FORCEINLINE bool NAME(const reg_insn* pc, script_value* slots, const uint64_t* kinds, const script_value* consts)
#define JAI_TYPED_INT(VALUE) land(slots[pc->a()], (VALUE), kinds[script_value::TYPEID_INT])
#define JAI_TYPED_FLOAT(VALUE) land(slots[pc->a()], std::bit_cast<int64_t>(static_cast<script_float>(VALUE)), kinds[script_value::TYPEID_FLOAT])
#define JAI_TYPED_BOOL(VALUE) land(slots[pc->a()], (VALUE) ? 1 : 0, kinds[script_value::TYPEID_BOOL])
#define JAI_TYPED_CHECKED(NAME, TRY) JAI_TYPED_WORD(NAME) { script_int out; return ints::TRY(int_at(slots, pc->b()), int_at(slots, pc->c()), out) && JAI_TYPED_INT(out); }
	JAI_TYPED_WORD(mov_s) {
		const script_value& from = slots[pc->b()];
		if (const uint8_t how = pc->c()) {
			const uint8_t kind = how & k_mov_kind;
			const uint64_t held = from.header_word(), own = kinds[kind], var = kinds[vm_backend::k_var_stamp] ^ kind;
			if (held != own && !((how & k_mov_any) && (held == var || held == kind))) [[unlikely]] { return false; }
			return land(slots[pc->a()], from.unchecked_payload_bits(), own);
		}
		assert(vm_backend::value_stack::dtor_elidable(slots[pc->a()]));
		slots[pc->a()].assign_trivial(from);
		return true;
	}
	JAI_TYPED_WORD(load_i16) { return JAI_TYPED_INT(static_cast<int64_t>(pc->sbx())); }
	JAI_TYPED_WORD(load_b) { return JAI_TYPED_BOOL(pc->b()); }
	JAI_TYPED_WORD(load_k_s) { const script_value& k = consts[pc->bx()]; return land(slots[pc->a()], k.unchecked_payload_bits(), kinds[k.raw_storage_index()]); }
	JAI_TYPED_WORD(i2f) { return JAI_TYPED_FLOAT(int_at(slots, pc->b())); }
	JAI_TYPED_WORD(to_int) {
		const uint8_t how = pc->c();
		if (!how) { return detail::float_fits_script_int(float_at(slots, pc->b())) && JAI_TYPED_INT(static_cast<script_int>(float_at(slots, pc->b()))); }
		script_int out;
		return reg_detail::int_made(how, slots[pc->b()], out) && JAI_TYPED_INT(out);
	}
	JAI_TYPED_WORD(not_b) { return JAI_TYPED_BOOL(!bool_at(slots, pc->b())); }
	JAI_TYPED_CHECKED(add_ii, try_add)
	JAI_TYPED_CHECKED(sub_ii, try_sub)
	JAI_TYPED_CHECKED(mul_ii, try_mul)
	JAI_TYPED_CHECKED(shl_ii, try_shl)
	JAI_TYPED_CHECKED(shr_ii, try_shr)
	JAI_TYPED_WORD(div_ii) { script_int out; return int_at(slots, pc->c()) != 0 && ints::try_div(int_at(slots, pc->b()), int_at(slots, pc->c()), out) && JAI_TYPED_INT(out); }
	JAI_TYPED_WORD(mod_ii) { return int_at(slots, pc->c()) != 0 && JAI_TYPED_INT(ints::mod(int_at(slots, pc->b()), int_at(slots, pc->c()))); }
	JAI_TYPED_WORD(add_ik) { script_int out; return ints::try_add(int_at(slots, pc->b()), static_cast<script_int>(static_cast<int8_t>(pc->c())), out) && JAI_TYPED_INT(out); }
	JAI_TYPED_WORD(neg_i) { script_int out; return ints::try_neg(int_at(slots, pc->b()), out) && JAI_TYPED_INT(out); }
	JAI_TYPED_WORD(bit_and_ii) { return JAI_TYPED_INT(int_at(slots, pc->b()) & int_at(slots, pc->c())); }
	JAI_TYPED_WORD(bit_or_ii) { return JAI_TYPED_INT(int_at(slots, pc->b()) | int_at(slots, pc->c())); }
	JAI_TYPED_WORD(bit_xor_ii) { return JAI_TYPED_INT(int_at(slots, pc->b()) ^ int_at(slots, pc->c())); }
	JAI_TYPED_WORD(add_ff) { return JAI_TYPED_FLOAT(float_at(slots, pc->b()) + float_at(slots, pc->c())); }
	JAI_TYPED_WORD(sub_ff) { return JAI_TYPED_FLOAT(float_at(slots, pc->b()) - float_at(slots, pc->c())); }
	JAI_TYPED_WORD(mul_ff) { return JAI_TYPED_FLOAT(float_at(slots, pc->b()) * float_at(slots, pc->c())); }
	JAI_TYPED_WORD(div_ff) { return JAI_TYPED_FLOAT(float_at(slots, pc->b()) / float_at(slots, pc->c())); }
	JAI_TYPED_WORD(neg_f) { return JAI_TYPED_FLOAT(-float_at(slots, pc->b())); }
	JAI_TYPED_WORD(narrow_f) { return JAI_TYPED_FLOAT(static_cast<float>(float_at(slots, pc->b()))); }
	static JAI_NOINLINE void first_of_pair(const reg_insn* pc, script_value* slots, const uint64_t* kinds) {
		switch (reg_op_alone(pc->op())) {
		case reg_op::r_add_ff: add_ff(pc, slots, kinds, nullptr); break;
		case reg_op::r_sub_ff: sub_ff(pc, slots, kinds, nullptr); break;
		default: mul_ff(pc, slots, kinds, nullptr); break;
		}
	}
	// The math:: rows written here (of floats, but the narrowing of an int); false: another row
	static JAI_FORCEINLINE bool math_f_value(const reg_insn* pc, const script_value* slots, script_float& out) {
		const uint32_t fn = pc->c();
		if (fn == static_cast<uint32_t>(detail::math_fn::sqrt_)) { out = std::sqrt(float_at(slots, pc->b())); }
		else if (fn == k_math_f_of_int) { out = static_cast<float>(int_at(slots, pc->b())); }
		else { return false; }
		return true;
	}
	JAI_TYPED_WORD(math_f) {
		script_float out;
		if (!math_f_value(pc, slots, out)) { out = reg_detail::unary_float(pc->c(), float_at(slots, pc->b())); }
		return JAI_TYPED_FLOAT(out);
	}
	// The rows that call nothing, so the chain saves no registers for them, and jumps to _called for any other (std::sqrt calls out for a negative)
	JAI_TYPED_WORD(math_f_here) { script_float out; return pc->c() != static_cast<uint32_t>(detail::math_fn::sqrt_) && math_f_value(pc, slots, out) && JAI_TYPED_FLOAT(out); }
	JAI_TYPED_WORD(math_f_called) { return math_f(pc, slots, kinds, consts); }
	JAI_TYPED_WORD(math_many_here) {
		const uint32_t word = pc[1].raw, row = word >> k_many_fn_shift & 0xFFu;
		if (!(word & k_many_quick)) { return false; }
		const script_float x = float_at(slots, pc->b()), y = float_at(slots, pc->c());
		if (row == static_cast<uint32_t>(detail::math_fn::min_)) { return JAI_TYPED_FLOAT(detail::min_value(x, y)); }
		if (row == static_cast<uint32_t>(detail::math_fn::max_)) { return JAI_TYPED_FLOAT(detail::max_value(x, y)); }
		const script_float z = float_at(slots, static_cast<uint8_t>(word));
		return JAI_TYPED_FLOAT(row == static_cast<uint32_t>(detail::math_fn::lerp_) ? detail::lerp_value(x, y, z) : detail::clamp_value(x, y, z));
	}
	JAI_TYPED_WORD(math_many_called) {
		size_t kind;
		const int64_t bits = reg_detail::many_numbers(pc, slots, kind);
		return land(slots[pc->a()], bits, kinds[kind]);
	}
	static JAI_NOINLINE void math_many(const reg_insn* pc, script_value* slots, const uint64_t* kinds) { if (!math_many_here(pc, slots, kinds, nullptr)) { math_many_called(pc, slots, kinds, nullptr); } }

	// SIZE: the answer landed, and pc past the words behind it. nullptr: nothing is touched, and they do it. a_rare: with what takes a call to find, to count or to let go
	static JAI_FORCEINLINE const reg_insn* size_from(uint8_t a_from, bool a_rare, const reg_insn* pc, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		script_value& to = slots[pc->a()];
		const script_value* of = a_from == k_size_name ? vm->reg_name_value(*f, f->reg->name_rows[pc[1].bx()]) : a_from == k_size_field ? vm->frame_this_field(*f, pc->b() + 1u) : a_from == k_size_position ? &to : &slots[pc->b()];
		if (!of) [[unlikely]] { return nullptr; }
		script_int count = -1;
		if ((a_rare || a_from == k_size_reference) && of->raw_storage_index() == script_value::TYPEID_REFERENCE) {
			const script_value* const named = reg_detail::quiet_referent(*of);
			if (a_rare && !named) { count = reg_detail::text_element_size(*of); }
			of = a_rare && !named && count < 0 ? reg_detail::loaded_referent(*of) : named;
			if (!of && count < 0) [[unlikely]] { return nullptr; }
		}
		if (count < 0) { count = a_rare ? reg_detail::count_of(*of) : reg_detail::count_at_hand(*of); }
		if (count < 0) [[unlikely]] { return nullptr; }
		if (a_from == k_size_position && !to.unchecked_drop_if_shared()) {
			const size_t kind = to.raw_storage_index();
			if (!a_rare || (kind != script_value::TYPEID_STRING && (kind != script_value::TYPEID_MAP || to.unchecked_get_map_storage().unique()))) { return nullptr; }   // the last owner's release may run script
			to = vm->make_null();
		}
		if (pc->c() & k_size_empty) { land(to, count == 0, vm->word_of_kind_[script_value::TYPEID_BOOL]); }
		else { land(to, count, vm->word_of_kind_[script_value::TYPEID_INT]); }
		return pc + (a_from >= k_size_reference ? 3 : 2);
	}
	// the same whole: the word the loop goes on at
	static JAI_NOINLINE const reg_insn* size_by_call(const reg_insn* pc, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		const reg_insn* const next = size_from(pc->c() & k_size_from, true, pc, slots, vm, f);
		return next ? next : pc + 1;
	}

#ifndef JAI_MUST_TAIL
	static JAI_SAVES_NOTHING const reg_insn* chained_size(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) { return size_by_call(pc, slots, vm, f); }
#else
	using word_fn = const reg_insn* (JAI_SAVES_NOTHING*)(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f);
	struct word_table { word_fn of[256]; };   // a plain array: MSVC takes no call behind an operator[] for a jump
	static const word_table chain;
#define JAI_CHAINED(NAME) static JAI_SAVES_NOTHING const reg_insn* chained_##NAME(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f)
#define JAI_NEXT_WORD JAI_MUST_TAIL return chain.of[pc->raw & 0xFFu](pc, slots, vm, f)
	static JAI_SAVES_NOTHING const reg_insn* stop(const reg_insn* pc, script_value*, vm_backend*, vm_backend::frame*) { return pc; }   // the first word run_reg_loop does itself

	// A back edge's poll, but the full check of a memory cap that is passed, which run_reg_loop makes
	static JAI_FORCEINLINE bool goes_round(vm_backend* vm) {
		if (vm->budget_tick_ >= 1023 || vm->limits_->memory_used > vm->limits_->memory_limit || vm->debug_hook_) [[unlikely]] { return false; }
		++vm->budget_tick_;
		return true;
	}
	// An ARR_GET_S word's element, of the int or the float buffer kept in cont or in what it plainly names, or of an untyped array there. Held: cont is the cell a
	// loop keeps, no reference, and nothing stands at R[b]
	template <bool Ints, bool Held = false, bool Direct = Held>
	static JAI_FORCEINLINE bool read_number(const script_value* cont, uint32_t word, script_value* slots, const vm_backend* vm, const vm_backend::frame* f) {
		if constexpr (!Direct) {
			if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = reg_detail::quiet_referent(*cont); }
			if (!cont) [[unlikely]] { return false; }
		}
		if (cont->raw_storage_index() != script_value::TYPEID_ARRAY) [[unlikely]] { return false; }
		const script_array& array = *cont->unchecked_array_node();
		const uint8_t a = static_cast<uint8_t>(word >> 8), b = static_cast<uint8_t>(word >> 16);
		const script_value& at = slots[word >> 24];
		const size_t index = static_cast<size_t>(at.unchecked_payload_bits());
		if (at.raw_storage_index() != script_value::TYPEID_INT || !vm_backend::value_stack::dtor_elidable(slots[a])) [[unlikely]] { return false; }
		if constexpr (!Held) { if (b != a && b >= f->operand_base && !vm_backend::value_stack::dtor_elidable(slots[b])) [[unlikely]] { return false; } }
		constexpr size_t kind = Ints ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT;
		const uint64_t want = vm->word_of_kind_[kind];
		if constexpr (Ints) {
			if (array.kind() == script_array::kind_t::i64) [[likely]] { return index < array.ints().size() && land(slots[a], array.ints()[index], want); }
		} else {
			if (array.kind() == script_array::kind_t::f64) [[likely]] { return index < array.floats().size() && land(slots[a], std::bit_cast<int64_t>(array.floats()[index]), want); }
		}
		const script_value* const kept = reg_detail::kept_number(array, index, want, vm->loose_word(f->reg->observed(), kind));
		return kept && land(slots[a], kept->unchecked_payload_bits(), want);
	}
	// the same behind a fetch, whose next word says which of the two
	template <bool Held>
	static JAI_FORCEINLINE bool read_fetched(const script_value* cont, uint32_t word, script_value* slots, const vm_backend* vm, const vm_backend::frame* f) {
		return (word & 0xFFu) == static_cast<uint32_t>(reg_op::r_arr_get_si) ? read_number<true, Held>(cont, word, slots, vm, f) : read_number<false, Held>(cont, word, slots, vm, f);
	}
	// An ARR_GET_V word's element that is one plain word, out of R[b] or of the cell kept for its container; run_reg_loop reads any other
	static JAI_FORCEINLINE bool read_element(const script_value* kept, const reg_insn* word, script_value* slots, const vm_backend* vm, const vm_backend::frame* f) {
		const script_value& named = kept ? *kept : slots[word->b()];
		const script_value& at = slots[word->c()];
		const script_value* const cont = named.raw_storage_index() == script_value::TYPEID_REFERENCE ? vm_backend::named_container(named) : &named;
		if (!cont || at.raw_storage_index() != script_value::TYPEID_INT || !vm_backend::value_stack::dtor_elidable(slots[word->a()]) ||
		    (!kept && word->b() >= f->operand_base && !vm_backend::value_stack::dtor_elidable(named))) [[unlikely]] { return false; }
		script_int bits = 0;
		const uint64_t kind = reg_detail::element_word(*cont, static_cast<size_t>(at.unchecked_int_payload()), f->reg->word_notes[word - f->reg->code.data()] & k_note_flags, vm->has_custom_binary_ops_, vm->word_of_kind_, bits);
		return kind && land(slots[word->a()], bits, kind);
	}
#define JAI_CHAINED_STEP(NAME) JAI_CHAINED(NAME) { if (!NAME(pc, slots, vm->word_of_kind_, f->reg->source->constants_ptr)) [[unlikely]] { return pc; } ++pc; JAI_NEXT_WORD; }
#define JAI_CHAINED_TEST(NAME, HOLDS) \
	JAI_CHAINED(NAME) { \
		const uint8_t flags = pc->c(); \
		if (!(HOLDS)) { pc += 2; JAI_NEXT_WORD; } \
		if ((flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return pc; } \
		pc += 2 + pc[1].i32(); \
		JAI_NEXT_WORD; \
	}
#define JAI_CHAINED_LOOP(NAME, LIMIT) \
	JAI_CHAINED(NAME) { \
		script_int out; \
		if (!ints::try_add(int_at(slots, pc->a()), static_cast<script_int>(static_cast<int8_t>(pc->c())), out)) [[unlikely]] { return pc; } \
		const bool again = out < (LIMIT); \
		if (again && !goes_round(vm)) [[unlikely]] { return pc; } \
		land(slots[pc->a()], out, vm->word_of_kind_[script_value::TYPEID_INT]); \
		pc += 3 + (again ? pc[2].i32() : 0); \
		JAI_NEXT_WORD; \
	}
	JAI_CHAINED(jmp) { pc += 1 + pc->off(); JAI_NEXT_WORD; }
	JAI_CHAINED(loop_jmp) { if (!goes_round(vm)) [[unlikely]] { return pc; } pc += 1 + pc->off(); JAI_NEXT_WORD; }
	JAI_CHAINED(jtrue_b) { pc += bool_at(slots, pc->a()) ? 1 + pc->sbx() : 1; JAI_NEXT_WORD; }
	JAI_CHAINED(jfalse_b) { pc += bool_at(slots, pc->a()) ? 1 : 1 + pc->sbx(); JAI_NEXT_WORD; }
	JAI_CHAINED_TEST(cmp_jmp_ii, reg_detail::eval_cmp_i(int_at(slots, pc->a()), int_at(slots, pc->b()), flags))
	JAI_CHAINED_TEST(cmp_jmp_ik, reg_detail::eval_cmp_i(int_at(slots, pc->a()), static_cast<script_int>(static_cast<int8_t>(pc->b())), flags))
	JAI_CHAINED_TEST(cmp_jmp_ff, reg_detail::eval_cmp_f(float_at(slots, pc->a()), float_at(slots, pc->b()), flags))
	JAI_CHAINED_LOOP(add_ik_lt_ii, int_at(slots, pc[1].b()))
	JAI_CHAINED_LOOP(add_ik_lt_ik, static_cast<script_int>(static_cast<int8_t>(pc[1].b())))
	// The same out of a map, behind the array's test, which then keeps no frame for it. From: the word itself, or the fetch before it, whose cell is R[b]'s value or the held one
	enum class lent_by : uint8_t { none, fetch, held, slot };
	template <lent_by From>
	static JAI_FORCEINLINE const script_value* lent_cell(const reg_insn* pc, const script_value* slots) {
		return From == lent_by::none ? nullptr : From == lent_by::fetch ? &slots[pc->b()] : reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
	}
	static JAI_FORCEINLINE uint64_t number_wanted(uint32_t word, const vm_backend* vm) {
		return vm->word_of_kind_[(word & 0xFFu) == static_cast<uint32_t>(reg_op::r_arr_get_si) ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT];
	}
	template <lent_by From>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* entry_number_any(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		constexpr uint32_t words = From == lent_by::none ? 1 : 2;
		const uint32_t word = pc[words - 1].raw;
		if (!vm->reg_entry_number(*f, word, lent_cell<From>(pc, slots), number_wanted(word, vm))) { return pc; }
		pc += words;
		JAI_NEXT_WORD;
	}
	// an int key of a map in hand, with nothing to let go: no call
	template <lent_by From>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* entry_number(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		constexpr uint32_t words = From == lent_by::none ? 1 : 2;
		const uint32_t word = pc[words - 1].raw;
		const script_value* cont = From == lent_by::none ? &slots[static_cast<uint8_t>(word >> 16)] : lent_cell<From>(pc, slots);
		if (From == lent_by::fetch && cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = reg_detail::quiet_referent(*cont); }
		const script_value& key = slots[word >> 24];
		script_value& to = slots[static_cast<uint8_t>(word >> 8)];
		if (cont && cont->raw_storage_index() == script_value::TYPEID_MAP && key.raw_storage_index() == script_value::TYPEID_INT && vm_backend::value_stack::dtor_elidable(to) &&
		    (From != lent_by::none || static_cast<uint8_t>(word >> 16) < f->operand_base)) [[likely]] {
			const uint64_t want = number_wanted(word, vm);
			if (const script_map::value_type* const hit = cont->unchecked_as_map().int_entry(key); hit && hit->second.header_word() == want) [[likely]] {
				land(to, hit->second.unchecked_payload_bits(), want);
				pc += words;
				JAI_NEXT_WORD;
			}
		}
		JAI_MUST_TAIL return entry_number_any<From>(pc, slots, vm, f);
	}
	template <bool Ints>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* number_through(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // what R[b] names
		if (!read_number<Ints>(&slots[pc->b()], pc->raw, slots, vm, f)) { JAI_MUST_TAIL return entry_number_any<lent_by::none>(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	template <bool Ints>
	static JAI_SAVES_NOTHING const reg_insn* number_read(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const size_t kind = slots[pc->b()].raw_storage_index();
		if (kind == script_value::TYPEID_MAP) { JAI_MUST_TAIL return entry_number<lent_by::none>(pc, slots, vm, f); }
		if (kind != script_value::TYPEID_ARRAY || !read_number<Ints, false, true>(&slots[pc->b()], pc->raw, slots, vm, f)) [[unlikely]] { JAI_MUST_TAIL return number_through<Ints>(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	static constexpr word_fn chained_arr_get_si = &number_read<true>;   // no function around it: a plain return of its answer would be a call where nothing is optimized
	static constexpr word_fn chained_arr_get_sf = &number_read<false>;
	JAI_CHAINED(deref_index_s) { if (!read_fetched<false>(&slots[pc->b()], pc[1].raw, slots, vm, f)) { JAI_MUST_TAIL return entry_number<lent_by::fetch>(pc, slots, vm, f); } pc += 2; JAI_NEXT_WORD; }
	JAI_CHAINED(get_name) {   // a value that is one plain word, or an object's handle; run_reg_loop reads any other
		const reg_name_row& row = f->reg->name_rows[pc->bx()];
		const script_value* const from = vm->reg_name_value(*f, row);
		if (!from || !vm_backend::value_stack::dtor_elidable(slots[pc->a()])) [[unlikely]] { return pc; }
		if (row.expected_scalar_typeid ? from->header_word() != vm->word_of_kind_[row.expected_scalar_typeid] : !from->trivially_copies() && from->raw_storage_index() != script_value::TYPEID_OBJECT) [[unlikely]] { return pc; }
		script_value::unchecked_share_over_trivial(&slots[pc->a()], *from);
		++pc;
		JAI_NEXT_WORD;
	}
	// What a word lets go of where nothing runs for it: a value that owns nothing, or one more count of what something else keeps. false: nothing touched.
	// goes_quietly asks alone, where the work must follow before let_go
	static JAI_FORCEINLINE bool given_up(script_value& held) { return vm_backend::value_stack::dtor_elidable(held) || held.unchecked_drop_if_shared(); }
	static JAI_FORCEINLINE bool goes_quietly(const script_value& held) { return vm_backend::value_stack::dtor_elidable(held) || held.unchecked_droppable(); }
	static JAI_FORCEINLINE void let_go(script_value& held) {
		[[maybe_unused]] const bool gone = given_up(held);
		assert(gone && "a word lets go of what nothing else keeps: it goes over uncounted");
	}
	// The end of a text or a math vector runs nothing, its last owner's or not
	static JAI_NOINLINE void end_text(script_value& held) { const script_value dying = std::move(held); }
	static JAI_FORCEINLINE void let_text_go(script_value& held) { if (!given_up(held)) { end_text(held); } }
	// A step that may have run script stops the chain where the loop has something to ask. The word to go on at; nullptr: L_step_ran's
	static JAI_FORCEINLINE const reg_insn* went_on(const reg_insn* next, vm_backend* vm, vm_backend::frame* f) {
		if (f->reg->held_from.empty()) [[likely]] { return kept_on(next, vm, f); }
		if (!vm->is_unwinding_) { f->reg_pc = static_cast<uint32_t>(next - f->reg->code.data()); }
		return nullptr;
	}
	// The same behind an element's helper, which clears the registers that keep a container itself where something ran (L_element_done)
	static JAI_FORCEINLINE const reg_insn* kept_on(const reg_insn* next, vm_backend* vm, vm_backend::frame* f) {
		if (!vm->is_unwinding_ && !vm->debug_hook_ && !vm->switch_to_) [[likely]] { return next; }
		if (!vm->is_unwinding_) { f->reg_pc = static_cast<uint32_t>(next - f->reg->code.data()); }
		return nullptr;
	}
	static JAI_FORCEINLINE bool at_position(const vm_backend::frame* f, uint8_t r) { return r >= f->operand_base && r < f->reg->frame_size; }
	static JAI_FORCEINLINE bool position_goes_quietly(const script_value* slots, const vm_backend::frame* f, uint8_t r) { return !at_position(f, r) || goes_quietly(slots[r]); }
	static JAI_FORCEINLINE void let_position_go(script_value* slots, const vm_backend::frame* f, uint8_t r) { if (at_position(f, r)) { let_go(slots[r]); } }
	static JAI_FORCEINLINE bool scalar_word(uint64_t word) {
		constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		return ((k_scalars >> script_value::header_kind(word)) & 1u) != 0;
	}
	// past a store at pc whose value stands at R[r]: with the statement's pop behind it, which finds a scalar
	static JAI_FORCEINLINE const reg_insn* past_store(const reg_insn* pc, uint8_t r) { return pc + (pc[1].raw == reg_insn::abc(reg_op::r_load_null, r).raw ? 2 : 1); }

	// The field a FIELD_GET_IC's site names, of an object of the class it met last. nullptr: another class's, a reference's, or no object
	static JAI_FORCEINLINE const script_value* field_of(const script_value& object, const reg_ic_site& site) {
		if (object.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		script_value::object_holder* const holder = object.unchecked_object_handle().get();
		if (!holder || !holder->is_instance()) [[unlikely]] { return nullptr; }
		class_instance* const instance = holder->unchecked_instance();
		if (instance->get_class_definition() != site.cached_cd || !site.cached_cd) { return nullptr; }
		return instance->field_slot_value(site.cached_slot);
	}
	// One shared_ptr<T> over another, or over its null: under one stamp nothing converts, and no object is copied. moves: from is a position the statement is done with.
	// false: another kind of store, or the old handle is its object's last; nothing touched
	static JAI_FORCEINLINE bool handle_lands_over(script_value& to, script_value& from, bool moves) {
		constexpr uint32_t handles = 1u << script_value::TYPEID_OBJECT | 1u << script_value::TYPEID_NULL;
		uint64_t word = from.header_word();
		const uint64_t held = to.header_word();
		if (word == 0) {   // null itself: under the stamp of the handle it empties
			const type_info* const emptied = to.type_info_raw();
			if (!((handles >> script_value::header_kind(held)) & 1u) || !emptied || emptied->base_type != script_value_type::jai_shared_ptr_type || emptied->dynamic_slot || emptied->dynamic_pointee ||
			    !goes_quietly(to)) { return false; }
			let_go(to);
			to.unchecked_land_word(0, held ^ script_value::header_kind(held) ^ script_value::TYPEID_NULL);
			return true;
		}
		const type_info* const stamp = from.type_info_raw();
		if (((word ^ held) >> 8) != 0 || !((handles >> script_value::header_kind(word)) & (handles >> script_value::header_kind(held)) & 1u) || !stamp ||
		    stamp->base_type != script_value_type::jai_shared_ptr_type || &to == &from || !goes_quietly(to)) { return false; }
		let_go(to);   // another owner keeps the object, and so a field `from` is of it
		if (moves) {
			script_value::unchecked_relocate(&to, &from);
			from.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		} else { script_value::unchecked_share_over_trivial(&to, from); }
		return true;
	}
	// text == or != the constant LOAD_K_EQ at pc names, its left side: the word to go on at, nullptr where a poll is due
	static JAI_FORCEINLINE const reg_insn* text_tested(std::string_view text, const reg_insn* pc, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		const bool branches = pc[1].op() == reg_op::r_cmp_jmp_vv;
		const uint8_t flags = static_cast<uint8_t>(branches ? pc[1].c() : pc[2].raw);
		const bool holds = detail::text_same(text, f->reg->source->constants_ptr[pc->bx()].unchecked_as_string()) == ((flags & k_cmp_op_mask) == static_cast<uint8_t>(reg_cmp::eq));
		if (!branches) {
			if (!vm_backend::value_stack::dtor_elidable(slots[pc[1].a()])) [[unlikely]] { return nullptr; }
			land(slots[pc[1].a()], holds ? 1 : 0, vm->word_of_kind_[script_value::TYPEID_BOOL]);
			return pc + 3;
		}
		const bool jumps = holds != ((flags & k_cmp_when_false) != 0);
		if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return nullptr; }
		return pc + 3 + (jumps ? pc[2].i32() : 0);
	}
	static JAI_FORCEINLINE uint8_t tested_text(const reg_insn* pc) { return pc[1].op() == reg_op::r_cmp_jmp_vv ? pc[1].a() : pc[1].b(); }
	// The word behind a read of `kept` into position a, where it only looks at the value or stores it: done where the value lives, no handle taken and given
	// back. The word to go on at; nullptr: another word, and nothing is touched
	static JAI_FORCEINLINE const reg_insn* used_in_place(const script_value& kept, uint8_t a, const reg_insn* next, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		const size_t kind = kept.raw_storage_index();
		switch (next->op()) {
			case reg_op::r_cmp_jmp_null: {
				const bool null = kind == script_value::TYPEID_NULL;
				if (next->a() != a || !at_position(f, a) || (!null && (kind != script_value::TYPEID_OBJECT || vm->has_custom_binary_ops_ || !kept.unchecked_object_handle() || !kept.unchecked_object_handle()->is_instance()))) { return nullptr; }
				const uint8_t flags = next->c();
				const bool holds = null == ((flags & k_cmp_op_mask) == static_cast<uint8_t>(reg_cmp::eq)), jumps = holds != ((flags & k_cmp_when_false) != 0);
				if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return nullptr; }
				return next + 2 + (jumps ? next[1].i32() : 0);
			}
			case reg_op::r_load_k_eq:
				return kind == script_value::TYPEID_STRING && tested_text(next) == a && at_position(f, a) ? text_tested(kept.unchecked_as_string(), next, slots, vm, f) : nullptr;
			case reg_op::r_store_v:
				return next->b() == a && at_position(f, a) && next[1].raw == reg_insn::abc(reg_op::r_load_null, a).raw && handle_lands_over(slots[next->a()], const_cast<script_value&>(kept), false) ? next + 2 : nullptr;
			case reg_op::r_field_path_set: {
				const reg_ic_site& site = f->reg->ic_sites[next->bx()];
				if (next->a() != a || !at_position(f, a) || site.flags != 0 || site.expected_scalar_typeid != k_path_store || site.obj_reg >= f->operand_base || vm->reference_mode_) { return nullptr; }
				script_value* const cell = const_cast<script_value*>(field_of(slots[site.obj_reg], site));
				return cell && handle_lands_over(*cell, const_cast<script_value&>(kept), false) ? next + 2 + next[1].i32() : nullptr;
			}
			default: return nullptr;
		}
	}
	// Whether the word is one of those. Asked first, so that a plain read goes to its next word without the registers the uses take
	static JAI_FORCEINLINE bool may_use_in_place(reg_op op) { return op == reg_op::r_cmp_jmp_null || op == reg_op::r_load_k_eq || op == reg_op::r_store_v || op == reg_op::r_field_path_set; }

	JAI_CHAINED(mov_v) {
		const uint8_t a = pc->a(), b = pc->b(), how = pc->c();
		if (a != b && !((how & k_mov_keep) && !(how & k_mov_steal) && slots[b].is_reference())) {
			if (!vm_backend::value_stack::dtor_elidable(slots[a])) [[unlikely]] { return pc; }
			if (how & k_mov_steal) {
				if (slots[b].holds_place()) [[unlikely]] { return pc; }
				script_value::unchecked_relocate(&slots[a], &slots[b]);
				slots[b].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			} else {
				if (!script_value::unchecked_shares_in_line(slots[b].raw_storage_index())) { return pc; }
				script_value::unchecked_share_over_trivial(&slots[a], slots[b]);
			}
		}
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(mov_t) {
		if (!given_up(slots[pc->a()])) [[unlikely]] { return pc; }
		slots[pc->a()].assign_trivial(slots[pc->b()]);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(load_null) {
		script_value& d = slots[pc->a()];
		if (!given_up(d)) [[unlikely]] { return pc; }
		d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		++pc;
		JAI_NEXT_WORD;
	}
	// The last handle of an object of numbers, whose end runs nothing. false: nothing is touched
	static JAI_NOINLINE bool end_numbers(script_value& held) {
		if (held.raw_storage_index() != script_value::TYPEID_OBJECT || held.unchecked_object_count() != 1) { return false; }
		const script_value::object_holder* const holder = held.unchecked_object_handle().get();
		if (!holder->is_instance() || !holder->unchecked_instance()->ends_in_silence()) { return false; }
		const script_value dying = std::move(held);
		return true;
	}
	// A handle, not a class value: no rule of detail/value_locals.hpp asks about its object
	static JAI_FORCEINLINE bool counts_an_object(const script_value& held) {
		const type_info* const stamp = held.type_info_raw();
		return held.raw_storage_index() == script_value::TYPEID_OBJECT && stamp && stamp->base_type == script_value_type::jai_shared_ptr_type;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* kill_owned(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // one that ends anything else stops here, those above it gone: run_reg_loop goes over them again
		for (uint8_t n = pc->b(); n-- > 0;) {
			script_value& d = slots[pc->a() + n];
			if (!vm_backend::value_stack::dtor_elidable(d) && ((pc->c() && !counts_an_object(d)) || !d.unchecked_drop_if_shared()) && !end_numbers(d)) {
				if (pc->c() || d.raw_storage_index() != script_value::TYPEID_STRING) { return pc; }
				end_text(d);
			}
			d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		}
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(kill_regs) {
		for (uint8_t n = pc->b(); n-- > 0;) {
			script_value& d = slots[pc->a() + n];
			if (!vm_backend::value_stack::dtor_elidable(d) && ((pc->c() && !counts_an_object(d)) || !d.unchecked_drop_if_shared())) { JAI_MUST_TAIL return kill_owned(pc, slots, vm, f); }
			d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		}
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(load_k_v) {
		const script_value& constant = f->reg->source->constants_ptr[pc->bx()];
		const size_t kind = constant.raw_storage_index();
		script_value& to = slots[pc->a()];
		if (!vm_backend::value_stack::dtor_elidable(to)) [[unlikely]] { return pc; }
		if (kind == script_value::TYPEID_STRING && !vm->parallel_worker_) { to.unchecked_land_shared_text(constant, vm->word_of_kind_[script_value::TYPEID_STRING]); }
		else if (((vm_backend::value_stack::trivial_payload_mask >> kind) & 1u) && (kind == script_value::TYPEID_NULL || (constant.header_word() >> 9) != 0)) { to.assign_trivial(constant); }
		else { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(load_k_eq) {
		const uint8_t left = tested_text(pc);
		script_value& text = slots[left];
		const bool leaves = at_position(f, left);
		if (text.raw_storage_index() != script_value::TYPEID_STRING || (leaves && !text.unchecked_droppable())) { return pc; }
		const std::string_view view = text.unchecked_as_string();
		const bool answers_there = leaves && pc[1].op() != reg_op::r_cmp_jmp_vv && pc[1].a() == left;   // nothing stops that answer
		if (answers_there) { let_go(text); }   // another owner keeps the text
		const reg_insn* const next = text_tested(view, pc, slots, vm, f);
		if (!next) { return pc; }
		if (leaves && !answers_there) { let_go(text); }
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(c2i) {
		const script_value& from = slots[pc->b()];
		if (from.raw_storage_index() != script_value::TYPEID_CHAR) [[unlikely]] { return pc; }
		land(slots[pc->a()], static_cast<unsigned char>(from.unchecked_as_char()), vm->word_of_kind_[script_value::TYPEID_INT]);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(to_bool) {
		const script_value& from = slots[pc->b()];
		if (from.raw_storage_index() != script_value::TYPEID_BOOL || !vm_backend::value_stack::dtor_elidable(slots[pc->a()])) { return pc; }
		land(slots[pc->a()], from.unchecked_bool_payload() ? 1 : 0, vm->word_of_kind_[script_value::TYPEID_BOOL]);
		++pc;
		JAI_NEXT_WORD;
	}
	template <bool When>
	static JAI_SAVES_NOTHING const reg_insn* branch_on(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		script_value& asked = slots[pc->a()];
		if (asked.raw_storage_index() != script_value::TYPEID_BOOL) { return pc; }
		const bool jumps = asked.unchecked_bool_payload() == When;
		asked.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		pc += jumps ? 1 + pc->sbx() : 1;
		JAI_NEXT_WORD;
	}
	static constexpr word_fn chained_jtrue_v = &branch_on<true>;
	static constexpr word_fn chained_jfalse_v = &branch_on<false>;
	JAI_CHAINED(cmp_jmp_ck) {
		const uint8_t flags = pc->c();
		const script_value& left = slots[pc->a()];
		const bool of_enum = (flags & k_cmp_enum) != 0;
		if (left.raw_storage_index() != (of_enum ? script_value::TYPEID_INT : script_value::TYPEID_CHAR)) [[unlikely]] { return pc; }
		const bool jumps = of_enum ? reg_detail::eval_cmp_i(left.unchecked_int_payload(), static_cast<int8_t>(pc->b()), flags)
		                           : reg_detail::eval_cmp_i(static_cast<script_int>(static_cast<unsigned char>(left.unchecked_as_char())), static_cast<script_int>(pc->b()), flags);
		if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return pc; }
		pc += 2 + (jumps ? pc[1].i32() : 0);
		JAI_NEXT_WORD;
	}
	// two values neither of which is an int beside its like: texts, numbers of two kinds, a null beside anything
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* compare_any(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint8_t flags = pc->c(), a = pc->a(), b = pc->b();
		bool holds = false;
		if (!reg_detail::try_fast_cmp(slots[a], slots[b], flags & k_cmp_op_mask, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_, vm->has_custom_binary_ops_, holds) ||
		    !position_goes_quietly(slots, f, a) || !position_goes_quietly(slots, f, b) || (a != b && at_position(f, a) && at_position(f, b) && slots[a].unchecked_payload_bits() == slots[b].unchecked_payload_bits() && !vm_backend::value_stack::dtor_elidable(slots[a]) &&
		     (slots[a].raw_storage_index() != script_value::TYPEID_OBJECT || slots[a].unchecked_object_count() < 3))) { return pc; }
		const bool jumps = holds != ((flags & k_cmp_when_false) != 0);
		if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return pc; }
		let_position_go(slots, f, b);
		if (a != b) { let_position_go(slots, f, a); }
		pc += 2 + (jumps ? pc[1].i32() : 0);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(cmp_jmp_vv) {
		const uint8_t flags = pc->c();
		bool holds = false;
		if (!reg_detail::try_same_header_ints(slots[pc->a()], slots[pc->b()], flags & k_cmp_op_mask, holds)) { JAI_MUST_TAIL return compare_any(pc, slots, vm, f); }
		const bool jumps = holds != ((flags & k_cmp_when_false) != 0);
		if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return pc; }
		pc += 2 + (jumps ? pc[1].i32() : 0);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(cmp_jmp_null) {   // a handle: another owner keeps the object of one that stood at a position
		const uint8_t a = pc->a(), flags = pc->c();
		script_value& asked = slots[a];
		const size_t kind = asked.raw_storage_index();
		const bool null = kind == script_value::TYPEID_NULL, leaves = !null && at_position(f, a);
		if (!null && (kind != script_value::TYPEID_OBJECT || vm->has_custom_binary_ops_ || !asked.unchecked_object_handle() || !asked.unchecked_object_handle()->is_instance() ||
		              (leaves && asked.unchecked_object_count() < 2))) { return pc; }
		const bool holds = null == ((flags & k_cmp_op_mask) == static_cast<uint8_t>(reg_cmp::eq)), jumps = holds != ((flags & k_cmp_when_false) != 0);
		if (jumps && (flags & k_cmp_back_edge) && !goes_round(vm)) [[unlikely]] { return pc; }
		if (leaves) { asked.unchecked_drop_shared_object(); }
		pc += 2 + (jumps ? pc[1].i32() : 0);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(cmp_val) {
		const uint32_t meta = pc[1].raw;
		const uint8_t how = static_cast<uint8_t>(meta), kind = static_cast<uint8_t>(meta >> 8);
		const script_value &left = slots[pc->b()], &right = slots[pc->c()];
		bool holds = false;
		if (kind == k_cmp_kind_float) { holds = reg_detail::eval_cmp_f(left.unchecked_float_payload(), right.unchecked_float_payload(), how); }
		else if (kind == k_cmp_kind_int) { holds = reg_detail::eval_cmp_i(left.unchecked_int_payload(), right.unchecked_int_payload(), how); }
		else if (!reg_detail::try_same_header_ints(left, right, how, holds)) { return pc; }
		if (!vm_backend::value_stack::dtor_elidable(slots[pc->a()])) [[unlikely]] { return pc; }
		land(slots[pc->a()], holds ? 1 : 0, vm->word_of_kind_[script_value::TYPEID_BOOL]);
		pc += 2;
		JAI_NEXT_WORD;
	}
	static JAI_FORCEINLINE bool combined(const reg_insn* pc, script_value* slots, const vm_backend* vm, token_type how, uint64_t right_word, int64_t right) {
		const script_value& left = slots[pc->b()];
		return reg_detail::numbers_combined(slots[pc->a()], left.header_word(), left.unchecked_payload_bits(), right_word, right, how, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_,
		                                    vm->word_of_kind_[script_value::TYPEID_FLOAT]);
	}
#define JAI_ROW(NAME, TOKEN) \
	JAI_CHAINED(NAME##_vv) { \
		if (!combined(pc, slots, vm, token_type::TOKEN, slots[pc->c()].header_word(), slots[pc->c()].unchecked_payload_bits())) { return pc; } \
		++pc; \
		JAI_NEXT_WORD; \
	}
	JAI_ROW(add, plus) JAI_ROW(sub, minus) JAI_ROW(mul, star) JAI_ROW(div, slash)
#undef JAI_ROW
#define JAI_ROW(NAME, TOKEN) \
	JAI_CHAINED(NAME##_vk) { \
		if (!combined(pc, slots, vm, token_type::TOKEN, vm->word_of_kind_[script_value::TYPEID_INT], static_cast<int8_t>(pc->c()))) { return pc; } \
		++pc; \
		JAI_NEXT_WORD; \
	}
	JAI_ROW(add, plus) JAI_ROW(sub, minus)
#undef JAI_ROW
	JAI_CHAINED(bin_vv) {
		if (!combined(pc, slots, vm, static_cast<token_type>(pc[1].raw), slots[pc->c()].header_word(), slots[pc->c()].unchecked_payload_bits())) { return pc; }
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(deref_top) {
		if (pc->c() ? !slots[pc->a()].trivially_copies() : slots[pc->a()].raw_storage_index() == script_value::TYPEID_REFERENCE) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* this_field_used(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const script_value* const cell = vm->frame_this_field(*f, pc->bx() + 1u);
		if (const reg_insn* const next = used_in_place(*cell, pc->a(), pc + 1, slots, vm, f)) {
			pc = next;
			JAI_NEXT_WORD;
		}
		script_value::unchecked_share_over_trivial(&slots[pc->a()], *cell);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(this_get_v) {
		const script_value* const cell = vm->frame_this_field(*f, pc->bx() + 1u);
		if (!cell || !script_value::unchecked_shares_in_line(cell->raw_storage_index())) [[unlikely]] { return pc; }
		if (may_use_in_place(pc[1].op()) && !vm_backend::value_stack::dtor_elidable(*cell)) { JAI_MUST_TAIL return this_field_used(pc, slots, vm, f); }
		script_value::unchecked_share_over_trivial(&slots[pc->a()], *cell);
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* this_set_handle(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // over a handle
		script_value& value = slots[pc->a()];
		script_value* const cell = vm->frame_this_field(*f, pc->bx() + 1u);
		if (!cell || pc[1].raw != reg_insn::abc(reg_op::r_load_null, pc->a()).raw || !handle_lands_over(*cell, value, true)) { return pc; }
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(this_set_v) {   // over a scalar of the value's own kind and stamp, or a handle over a handle
		script_value& value = slots[pc->a()];
		script_value* const cell = vm->frame_this_field(*f, pc->bx() + 1u);
		if (!cell || value.header_word() != cell->header_word() || !scalar_word(value.header_word())) { JAI_MUST_TAIL return this_set_handle(pc, slots, vm, f); }
		cell->unchecked_set_payload_bits(value.unchecked_payload_bits());
		pc = past_store(pc, pc->a());
		JAI_NEXT_WORD;
	}
	// A variable's write its word's own rows left: what L_write_op does ahead of the source op
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* write_any(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint32_t at = static_cast<uint32_t>(pc - f->reg->code.data());
		if (f->reg->word_notes[at] & k_note_copied) { return pc; }
		f->reg_pc = at;
		f->ip = f->reg->source_ips[at];
		const int words = vm->reg_write_variable(*f, f->ip, pc);
		if (!words) { return pc; }
		if (!(pc = went_on(pc + words, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	// The variable the reference in a slot names, for a write that keeps the kind it holds. nullptr: write_any's
	static JAI_FORCEINLINE script_value* named_by_slot(const reg_insn* pc, uint8_t slot, script_value* slots, const vm_backend* vm, const vm_backend::frame* f) {
		if (slots[slot].raw_storage_index() != script_value::TYPEID_REFERENCE || vm->parallel_worker_ || (f->reg->word_notes[pc - f->reg->code.data()] & k_note_copied)) { return nullptr; }
		const script_value* const named = reg_detail::quiet_referent(slots[slot]);
		const uint8_t declared = vm->slot_declared_kind(*f, slot);
		return named && (!declared || declared == named->raw_storage_index()) ? const_cast<script_value*>(named) : nullptr;
	}
	static JAI_FORCEINLINE bool popped_next(const reg_insn* pc, uint8_t r) { return pc[1].raw == reg_insn::abc(reg_op::r_load_null, r).raw; }
	// ++cell and its kin, R[a] the result where the statement keeps one. The word to go on at; nullptr: no number, or a fault
	static JAI_FORCEINLINE const reg_insn* step_number(script_value& cell, const reg_insn* pc, uint8_t a, bool up, bool takes_old, script_value* slots, const vm_backend* vm) {
		const uint64_t word = cell.header_word();
		int64_t old = cell.unchecked_payload_bits(), stepped = 0;
		size_t kind = script_value::TYPEID_INT;
		if (reg_detail::plain_int_word(word, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_) || word == script_value::TYPEID_INT) [[likely]] {
			script_int made;
			if (!(up ? ints::try_add(old, 1, made) : ints::try_sub(old, 1, made))) { return nullptr; }
			stepped = made;
		} else if (script_value::header_kind(word) == script_value::TYPEID_FLOAT) {
			stepped = std::bit_cast<int64_t>(std::bit_cast<script_float>(old) + (up ? 1.0 : -1.0));
			kind = script_value::TYPEID_FLOAT;
		} else {
			return nullptr;
		}
		cell.unchecked_set_payload_bits(stepped);
		if (popped_next(pc, a)) { return pc + 2; }
		slots[a].unchecked_land_word(takes_old ? old : stepped, vm->word_of_kind_[kind]);
		return pc + 1;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* step_named(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		script_value* const cell = named_by_slot(pc, pc->b(), slots, vm, f);
		const reg_insn* const next = cell ? step_number(*cell, pc, pc->a(), (pc->c() & k_step_up) != 0, (pc->c() & k_step_old) != 0, slots, vm) : nullptr;
		if (!next) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(step_v) {
		const reg_insn* const next = step_number(slots[pc->b()], pc, pc->a(), (pc->c() & k_step_up) != 0, (pc->c() & k_step_old) != 0, slots, vm);
		if (!next) { JAI_MUST_TAIL return step_named(pc, slots, vm, f); }
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(set_name) {
		const reg_name_row& row = f->reg->name_rows[pc->bx()];
		const uint8_t a = pc->a(), write = row.expected_scalar_typeid;
		script_value* const cell = vm->reg_row_cell(*f, row);
		if (!cell || !write) [[unlikely]] { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
		script_value& value = slots[a];
		if (write == k_write_store) {
			const uint64_t word = value.header_word();
			if (word != cell->header_word() || !scalar_word(word)) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
			cell->unchecked_set_payload_bits(value.unchecked_payload_bits());
			pc += popped_next(pc, a) ? 2 : 1;
		} else if (write & k_write_step) {
			const reg_insn* const next = script_value::header_kind(cell->header_word()) != script_value::TYPEID_INT ? nullptr :
				step_number(*cell, pc, a, (write & incdec_flag_increment) != 0, (write & incdec_flag_postfix) != 0, slots, vm);
			if (!next) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
			pc = next;
		} else {
			if (!reg_detail::compound_number(*cell, value, write - k_write_compound, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_)) {
				if (write - k_write_compound != compound_plus || !popped_next(pc, a) || !vm->reg_text_added(cell, value)) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
				++pc;
			} else if (popped_next(pc, a)) { ++pc; } else { value.assign_trivial(*cell); }
			++pc;
		}
		JAI_NEXT_WORD;
	}
	// r = v past the numbers: a statement's store by the reference store's own rows
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* store_referent(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint32_t at = static_cast<uint32_t>(pc - f->reg->code.data());
		f->reg_pc = at;
		if (pc->c() || !popped_next(pc, pc->b()) || !vm->reg_ref_store(*f, f->reg->source_ips[at], pc->b())) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
		if (!(pc = went_on(pc + 2, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(ref_store) {
		const uint8_t b = pc->b();
		script_value* const cell = named_by_slot(pc, pc->a(), slots, vm, f);
		if (!cell) { JAI_MUST_TAIL return store_referent(pc, slots, vm, f); }
		script_value& value = slots[b];
		if (!pc->c()) {
			const uint64_t word = value.header_word();
			if (word != cell->header_word() || !scalar_word(word)) { JAI_MUST_TAIL return store_referent(pc, slots, vm, f); }
			cell->unchecked_set_payload_bits(value.unchecked_payload_bits());
			pc += popped_next(pc, b) ? 2 : 1;
		} else {
			if (pc->c() - 1 > compound_star || !reg_detail::compound_number(*cell, value, pc->c() - 1u, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_)) {
				if (pc->c() - 1u != compound_plus || !popped_next(pc, b) || !vm->reg_text_added(cell, value)) { JAI_MUST_TAIL return write_any(pc, slots, vm, f); }
				++pc;
			} else if (popped_next(pc, b)) { ++pc; } else { value.assign_trivial(*cell); }
			++pc;
		}
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* store_other(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		script_value& local = slots[pc->a()];
		script_value& value = slots[pc->b()];
		const uint64_t word = value.header_word(), held = local.header_word();
		if (at_position(f, pc->b()) && pc[1].raw == reg_insn::abc(reg_op::r_load_null, pc->b()).raw && handle_lands_over(local, value, true)) {
			pc += 2;
			JAI_NEXT_WORD;
		}
		const uint64_t any = vm->any_int_word_ ^ script_value::TYPEID_INT;   // a var's local: its own stamp over the new kind
		if ((held ^ script_value::header_kind(held)) != any || !scalar_word(held) || !scalar_word(word) || word != vm->word_of_kind_[script_value::header_kind(word)] ||
		    pc[1].raw != reg_insn::abc(reg_op::r_load_null, pc->b()).raw) { return pc; }
		local.unchecked_land_word(value.unchecked_payload_bits(), any | script_value::header_kind(word));
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(store_v) {
		script_value& local = slots[pc->a()];
		const script_value& value = slots[pc->b()];
		if (value.header_word() != local.header_word() || !scalar_word(value.header_word())) { JAI_MUST_TAIL return store_other(pc, slots, vm, f); }
		local.unchecked_set_payload_bits(value.unchecked_payload_bits());
		pc = past_store(pc, pc->b());
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(field_set_s) {   // o.f = a scalar of the field's own kind and stamp, the object behind it at the next position
		const uint8_t a = pc->a();
		const uint32_t source_ip = f->reg->source_ips[pc - f->reg->code.data()];
		if (!goes_quietly(slots[a + 1])) { return pc; }
		if (script_value* const cell = vm->reg_member_store_cell(*f, source_ip, slots[a + 1], slots[a])) { cell->unchecked_set_payload_bits(slots[a].unchecked_payload_bits()); }
		else if (past_store(pc, a) == pc + 1 || !vm->reg_host_member_store(*f, source_ip, slots[a + 1], slots[a])) { return pc; }   // a result the program uses is read back
		let_go(slots[a + 1]);
		pc = past_store(pc, a);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(decl_v) {
		script_value& from = slots[pc->a()];
		script_value& to = slots[pc->b()];
		const uint64_t word = f->reg->landings[pc->c()].word;
		if (!vm_backend::value_stack::dtor_elidable(to)) { return pc; }
		if (const uint64_t came = from.header_word(); came != word) {
			constexpr uint64_t emptied = script_value::TYPEID_OBJECT ^ script_value::TYPEID_NULL;   // a null handle, or null itself where handles have landed (reg_landing::handle)
			if (!f->reg->landings[pc->c()].handle || (came != 0 && (came ^ word) != emptied)) { return pc; }
			to.unchecked_land_word(0, word ^ emptied);
			++pc;
			JAI_NEXT_WORD;
		}
		if (!reg_detail::made_by_script(from)) { return pc; }
		to.unchecked_land_word(from.unchecked_payload_bits(), f->reg->landings[pc->c()].lands);
		from.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		++pc;
		JAI_NEXT_WORD;
	}
	// a range-for's first word and its last, and what a call's receiver keeps
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* iter_edge(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		f->reg_pc = static_cast<uint32_t>(pc - f->reg->code.data());
		if (vm->reg_iter_edge(*f, f->reg->extended_ops[pc->bx()]) == op_status::failed) [[unlikely]] {
			f->reg_pc = reg_chunk::k_step_failed;
			return nullptr;
		}
		if (!(pc = went_on(pc + 1, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	// shared_from_this() of an object a handle keeps; run_reg_loop makes a weak one, and raises for any other `this`
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* from_this(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_extended_op& x = f->reg->extended_ops[pc->bx()];
		script_value& to = slots[f->operand_base + x.aux];
		if (f->code->code[x.payload].a || !f->locals || !f->locals->is_method || !f->locals->this_object_ptr || !vm_backend::value_stack::dtor_elidable(to) ||
		    (f->reg->word_notes[pc - f->reg->code.data()] & k_note_copied)) { return pc; }
		const script_value& self = f->locals->get_this();
		if (self.raw_storage_index() != script_value::TYPEID_OBJECT || !self.is_shared_ptr_type()) { return pc; }
		script_value::unchecked_share_over_trivial(&to, self);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(extended) {
		const reg_extended_op& x = f->reg->extended_ops[pc->bx()];
		if (x.subop == reg_ext_op::ext_iter_init || x.subop == reg_ext_op::ext_source_op) { JAI_MUST_TAIL return iter_edge(pc, slots, vm, f); }
		if (x.subop != reg_ext_op::ext_stack_op) { return pc; }
		const opcode op = f->code->code[x.payload].op;
		if (op == opcode::op_from_this) { JAI_MUST_TAIL return from_this(pc, slots, vm, f); }
		if ((op != opcode::op_map && op != opcode::op_array) || (f->reg->word_notes[pc - f->reg->code.data()] & k_note_copied)) { return pc; }
		vm->reg_literal(*f, pc);
		if (!(pc = went_on(pc + 1, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}

	// The same where the object is a reference's, or of another class the site has met
	static JAI_FORCEINLINE const script_value* field_of_any(const script_value& of, const reg_ic_site& site, const vm_backend::frame* f) {
		const script_value* object = &of;
		if (of.raw_storage_index() == script_value::TYPEID_REFERENCE) {
			if (const auto* const place = reg_detail::placed_cells(of); place && site.cached_cd == place->elem_cd && site.cached_slot < place->elem_stride) { return place->elem_cells + site.cached_slot; }
			object = reg_detail::quiet_referent(of);
			if (!object) { return reg_detail::site_ref_field(*f->reg, of, site); }
		}
		if (object->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		script_value::object_holder* const holder = object->unchecked_object_handle().get();
		class_instance* const instance = holder && holder->is_instance() ? holder->unchecked_instance() : nullptr;
		const class_definition* const cls = instance ? instance->get_class_definition() : nullptr;
		if (!cls) { return nullptr; }
		return cls == site.cached_cd ? instance->field_slot_value(site.cached_slot) : reg_detail::site_field_of_row(*f->reg, site, *instance, cls);
	}
	// Into R[a], the object's position let go: a word the site takes. false: nothing is touched
	static JAI_FORCEINLINE bool land_field(uint8_t a, uint8_t object, const script_value* field, const reg_ic_site& site, script_value* slots, const vm_backend* vm, const vm_backend::frame* f) {
		if (!field) { return false; }
		const uint64_t word = field->header_word();
		const size_t kind = script_value::header_kind(word);
		const bool plain = word == vm->word_of_kind_[site.expected_scalar_typeid] || ((site.scalar_kinds >> kind) & 1u);
		if (!plain && (site.expected_scalar_typeid || kind == script_value::TYPEID_INVALID)) { return false; }
		if (!script_value::unchecked_shares_in_line(kind) || (object == a ? !goes_quietly(slots[a]) : !position_goes_quietly(slots, f, object))) { return false; }
		if (object == a) { let_go(slots[a]); } else { let_position_go(slots, f, object); }   // another owner keeps the object, and so the field
		script_value::unchecked_share_over_trivial(&slots[a], *field);
		return true;
	}
	// a scalar the site takes into a register that owns nothing, nothing let go
	static JAI_FORCEINLINE bool land_scalar_field(script_value& to, const script_value* field, const reg_ic_site& site, const vm_backend* vm) {
		if (!field) [[unlikely]] { return false; }
		const uint64_t word = field->header_word();
		if (!scalar_word(word) || (word != vm->word_of_kind_[site.expected_scalar_typeid] && !((site.scalar_kinds >> script_value::header_kind(word)) & 1u))) { return false; }
		assert(vm_backend::value_stack::dtor_elidable(to));
		to.unchecked_land_word(field->unchecked_payload_bits(), word);
		return true;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* field_used(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		const script_value* const field = field_of_any(slots[site.obj_reg], site, f);
		if (const reg_insn* const next = used_in_place(*field, pc->a(), pc + 1, slots, vm, f)) {
			pc = next;
			JAI_NEXT_WORD;
		}
		if (!land_field(pc->a(), site.obj_reg, field, site, slots, vm, f)) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* field_get_any(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		const script_value* const field = field_of_any(slots[site.obj_reg], site, f);
		if (field && site.obj_reg < f->operand_base) {
			if (land_scalar_field(slots[pc->a()], field, site, vm)) {
				++pc;
				JAI_NEXT_WORD;
			}
			if (!site.expected_scalar_typeid && may_use_in_place(pc[1].op())) { JAI_MUST_TAIL return field_used(pc, slots, vm, f); }
		}
		if (!land_field(pc->a(), site.obj_reg, field, site, slots, vm, f)) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* field_get_placed(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // through a reference
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		const script_value& ref = slots[site.obj_reg];
		const script_value* cell = nullptr;
		if (const auto* const place = reg_detail::placed_cells(ref)) {   // an element its array keeps in place
			cell = site.cached_cd == place->elem_cd && site.cached_slot < place->elem_stride ? place->elem_cells + site.cached_slot : nullptr;
		} else {
			const script_value* named = reg_detail::placed_element(ref);
			if (!named) { named = reg_detail::quiet_referent(ref); }
			cell = named ? field_of(*named, site) : nullptr;
		}
		if (!land_scalar_field(slots[pc->a()], cell, site, vm)) { JAI_MUST_TAIL return field_get_any(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(field_get_ic) {
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		if (site.obj_reg >= f->operand_base) { JAI_MUST_TAIL return field_get_any(pc, slots, vm, f); }
		const script_value& object = slots[site.obj_reg];
		if (object.raw_storage_index() == script_value::TYPEID_REFERENCE) { JAI_MUST_TAIL return field_get_placed(pc, slots, vm, f); }
		if (!land_scalar_field(slots[pc->a()], field_of(object, site), site, vm)) { JAI_MUST_TAIL return field_get_any(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* path_get(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const int landed = vm->reg_field_path_any(*f, pc, slots, f->reg->ic_sites[pc->bx()]);
		if (!landed) [[unlikely]] { return pc; }
		++pc;
		if (landed == 2) {
			if (!(pc = went_on(pc, vm, f))) { return pc; }
			slots = vm->stack_.data() + f->window_base;
		}
		JAI_NEXT_WORD;
	}
	// A path of keys and indices all written out, m["a"]["b"][0], from a root the word leaves where it stands
	static JAI_FORCEINLINE bool spells_path(const reg_ic_site& site, const vm_backend::frame* f) {
		return site.component == k_text_key && (site.flags & (k_ic_general | k_ic_keyed | k_ic_index | k_ic_index_const)) == (k_ic_index | k_ic_index_const) &&
		       ((site.flags & k_ic_root_name) || site.obj_reg < f->operand_base);
	}
	// Where it ends: the value its last container keeps, or in `numbers`, whose elements are no values, at an index not held to its size. Neither: a link
	// that names nothing, or no such path
	struct spelled_place {
		const script_value* value = nullptr;
		const script_array* numbers = nullptr;
		size_t at = 0;
	};
	static JAI_FORCEINLINE spelled_place spelled_end(const script_value* from, const reg_ic_site* link) {
		for (const reg_ic_site* l = link; l->flags & k_ic_more; ++l) {
			if ((l[1].flags & (k_ic_index | k_ic_index_const)) != (k_ic_index | k_ic_index_const)) { return {}; }
		}
		if (from && from->raw_storage_index() == script_value::TYPEID_REFERENCE) {
			const script_value* const named = reg_detail::quiet_referent(*from);
			from = named ? named : reg_detail::placed_element(*from);
		}
		for (; from; ++link) {
			if (link->component == k_text_key) {
				if (from->raw_storage_index() != script_value::TYPEID_MAP) { return {}; }
				const script_map::value_type* const hit = from->unchecked_as_map().lookup(*reinterpret_cast<const script_map::spelled_key*>(static_cast<uintptr_t>(link->member_id)));
				from = hit ? &hit->second : nullptr;
			} else {
				if (from->raw_storage_index() != script_value::TYPEID_ARRAY) { return {}; }
				const script_array& node = *from->unchecked_array_node();
				const size_t at = static_cast<size_t>(link->member_id);
				if (node.kind() != script_array::kind_t::hetero) { return link->flags & k_ic_more ? spelled_place{} : spelled_place{ nullptr, &node, at }; }
				from = at < node.values().size() ? &node.values()[at] : nullptr;
			}
			if (!(link->flags & k_ic_more)) { return { from }; }
		}
		return {};
	}
	static JAI_NOINLINE bool spelled_read(script_value& to, const script_value* root, const reg_ic_site& site, const vm_backend* vm) {
		const spelled_place end = spelled_end(root, &site);
		if (end.numbers) {
			script_int bits = 0;
			const uint64_t word = reg_detail::array_word(*end.numbers, end.at, vm->word_of_kind_, bits);
			if (!word || (word != vm->word_of_kind_[site.expected_scalar_typeid] && !((site.scalar_kinds >> script_value::header_kind(word)) & 1u))) { return false; }
			to.unchecked_land_word(bits, word);
			return true;
		}
		if (!end.value) { return false; }
		if (land_scalar_field(to, end.value, site, vm)) { return true; }
		const size_t kind = end.value->raw_storage_index();
		if (kind == script_value::TYPEID_REFERENCE || kind == script_value::TYPEID_INVALID || !script_value::unchecked_shares_in_line(kind) ||
		    (site.expected_scalar_typeid && (site.expected_scalar_typeid != k_path_container || (kind != script_value::TYPEID_ARRAY && kind != script_value::TYPEID_MAP)))) { return false; }
		assert(vm_backend::value_stack::dtor_elidable(to));
		script_value::unchecked_share_over_trivial(&to, *end.value);
		return true;
	}
	// A scalar over one of its kind and stamp, or op= a number
	static JAI_NOINLINE bool spelled_store(const script_value& value, const script_value* root, const reg_ic_site& site, const vm_backend* vm) {
		const spelled_place end = spelled_end(root, &site);
		const uint8_t how = site.expected_scalar_typeid;
		if (how != k_path_store && how > compound_star) { return false; }
		const uint64_t int_word = vm->word_of_kind_[script_value::TYPEID_INT];
		if (end.numbers) {
			script_array& node = const_cast<script_array&>(*end.numbers);
			const bool whole = node.kind() == script_array::kind_t::i64;
			script_int bits = 0;
			const uint64_t word = whole || node.kind() == script_array::kind_t::f64 ? reg_detail::array_word(node, end.at, vm->word_of_kind_, bits) : 0;
			if (!word) { return false; }
			if (how != k_path_store) {
				script_value number = vm->make_null();
				number.unchecked_land_word(bits, word);
				if (!reg_detail::compound_number(number, value, how, int_word, vm->any_int_word_)) { return false; }
				bits = number.unchecked_payload_bits();
			} else if (value.raw_storage_index() == (whole ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT)) {
				bits = value.unchecked_payload_bits();
			} else { return false; }
			if (whole) { node.ints()[end.at] = bits; } else { node.floats()[end.at] = std::bit_cast<script_float>(bits); }
			return true;
		}
		script_value* const kept = const_cast<script_value*>(end.value);
		if (!kept) { return false; }
		if (how != k_path_store) { return reg_detail::compound_number(*kept, value, how, int_word, vm->any_int_word_); }
		if (value.header_word() != kept->header_word() || !scalar_word(value.header_word())) { return false; }
		kept->unchecked_set_payload_bits(value.unchecked_payload_bits());
		return true;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* get_spelled(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		if (vm->has_custom_binary_ops_ || !spelled_read(slots[pc->a()], vm->reg_path_root(*f, slots, site), site, vm)) { JAI_MUST_TAIL return path_get(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(field_path) {
		if (spells_path(f->reg->ic_sites[pc->bx()], f)) { JAI_MUST_TAIL return get_spelled(pc, slots, vm, f); }
		if (!vm->reg_field_path_lean(*f, pc, slots, f->reg->ic_sites[pc->bx()])) { JAI_MUST_TAIL return path_get(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* path_put(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const int stored = vm->reg_field_path_set_lean(*f, pc, slots) ? 1 : vm->reg_field_path_set_any(*f, pc, slots);
		pc += 2 + (stored ? pc[1].i32() : 0);   // none: the statement's own words, which follow
		if (stored == 2) {
			if (!(pc = went_on(pc, vm, f))) { return pc; }
			slots = vm->stack_.data() + f->window_base;
		}
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* put_spelled(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		if (vm->has_custom_binary_ops_ || vm->reference_mode_ || !spelled_store(slots[pc->a()], vm->reg_path_root(*f, slots, site), site, vm)) { JAI_MUST_TAIL return path_put(pc, slots, vm, f); }
		pc += 2 + pc[1].i32();
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(field_path_set) {   // slot.field = a scalar of the field's own kind and stamp, or op= a number
		const reg_ic_site& site = f->reg->ic_sites[pc->bx()];
		script_value* const cell = site.flags == 0 && !vm->reference_mode_ ? const_cast<script_value*>(field_of(slots[site.obj_reg], site)) : nullptr;
		script_value& value = slots[pc->a()];
		if (!cell && spells_path(site, f)) { JAI_MUST_TAIL return put_spelled(pc, slots, vm, f); }
		if (!cell || site.obj_reg >= f->operand_base) { JAI_MUST_TAIL return path_put(pc, slots, vm, f); }
		if (site.expected_scalar_typeid == k_path_store && value.header_word() == cell->header_word() && scalar_word(value.header_word())) { cell->unchecked_set_payload_bits(value.unchecked_payload_bits()); }
		else if (site.expected_scalar_typeid == k_path_store && handle_lands_over(*cell, value, at_position(f, pc->a()))) {}
		else if (site.expected_scalar_typeid > compound_star || !reg_detail::compound_number(*cell, value, site.expected_scalar_typeid, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_)) { JAI_MUST_TAIL return path_put(pc, slots, vm, f); }
		pc += 2 + pc[1].i32();
		JAI_NEXT_WORD;
	}

	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* hold(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // an empty register is filled once an entry, then the word runs
		if (!vm->reg_hold(*f, pc)) { return pc; }
		JAI_NEXT_WORD;
	}
	// An element read as a place whose use takes its handle instead: one it only goes through, or the object a call finds its method on, where the site
	// keeps that method for its class (reg_receiver_object)
	static JAI_FORCEINLINE bool serves_by_handle(const script_value& kept, const reg_insn* word, const vm_backend::frame* f) {
		const uint32_t use = f->reg->element_argument(static_cast<uint32_t>(word - f->reg->code.data()));
		return read_only_use(use, kept.raw_storage_index()) || ((use & 0xFFu) == k_element_receiver && kept.raw_storage_index() == script_value::TYPEID_OBJECT && site_keeps(use >> 8, kept.unchecked_object_handle().get(), f));
	}
	static JAI_NOINLINE bool site_keeps(uint32_t site, const script_value::object_holder* object, const vm_backend::frame* f) {
		const reg_call_runtime& rt = f->reg->call_runtime[site];
		return (rt.kind == 3 || rt.kind == 5) && reg_detail::receiver_kept(f->reg->call_sites[site], rt, object);
	}
	// What a read goes on to with the value an array's element or a map's entry holds: its field, read where it lives; the local it declares; or its handle
	// in R[a]. word: the read. key: what the read lets go of beside its container, k_reg_none for an index. nullptr: nothing is touched
	static JAI_FORCEINLINE const reg_insn* take_kept(const script_value& kept, const reg_insn* word, uint8_t key, script_value* slots, vm_backend* vm, const vm_backend::frame* f, bool leaves) {
		const uint8_t a = word->a(), b = word->b();
		const uint8_t flags = f->reg->word_notes[word - f->reg->code.data()];
		const reg_insn* const next = word + 1;
		if (next->op() == reg_op::r_decl_v && next->a() == a && !leaves && key == k_reg_none) {
			script_value& local = slots[next->b()];
			if (kept.header_word() == f->reg->landings[next->c()].element && vm_backend::value_stack::dtor_elidable(local)) {
				script_value::unchecked_share_over_trivial(&local, kept);
				return next + 1;
			}
		}
		if ((flags & index_flag_lvalue_shape) && (!(flags & index_flag_transient_read) || vm->has_custom_binary_ops_) && (key != k_reg_none || !serves_by_handle(kept, word, f))) { return nullptr; }   // read as a place
		if (next->op() == reg_op::r_field_get_ic && !leaves && (key == k_reg_none || key == a)) {
			const reg_ic_site& site = f->reg->ic_sites[next->bx()];
			const script_value* const field = site.obj_reg == a ? field_of(kept, site) : nullptr;
			if (field && (next->a() == a || vm_backend::value_stack::dtor_elidable(slots[next->a()])) && (key == k_reg_none || given_up(slots[key])) && land_scalar_field(slots[next->a()], field, site, vm)) { return next + 1; }
		}
		if (!leaves && key == k_reg_none) {
			if (const reg_insn* const used = used_in_place(kept, a, next, slots, vm, f)) { return used; }
		}
		if (kept.raw_storage_index() == script_value::TYPEID_REFERENCE || !script_value::unchecked_shares_in_line(kept.raw_storage_index()) || (leaves && !slots[b].unchecked_droppable())) { return nullptr; }
		if (key != k_reg_none) { let_text_go(slots[key]); }
		if (leaves) { let_go(slots[b]); }
		script_value::unchecked_share_over_trivial(&slots[a], kept);
		return next;
	}
	// T x = a[i] over elements in line: the local's object is made of the element's cells. nullptr: nothing is touched
	static JAI_NOINLINE const reg_insn* copy_element(const script_array& array, size_t index, const reg_insn* word, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		const reg_insn* const decl = word + 1;
		script_value& to = slots[decl->b()];
		if (decl->a() != word->a() || f->reg->landings[decl->c()].copied != script_value::kind_stamp_word(script_value::TYPEID_OBJECT, array.inline_tag()) ||
		    !vm_backend::value_stack::dtor_elidable(to) || vm->limits_->memory_tripped()) { return nullptr; }
		script_value made = array.inline_copy_out(index, vm->engine_);
		script_value::unchecked_relocate(&to, &made);
		made.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		return decl + 1;
	}
	// An element an array keeps as a value, as an object or as a text, word's, out of cont. The word the loop goes on at; nullptr: run_reg_loop reads it, and nothing is touched
	static JAI_FORCEINLINE const reg_insn* take_element(const script_value& cont, const reg_insn* word, script_value* slots, vm_backend* vm, const vm_backend::frame* f, bool lent) {
		const uint8_t a = word->a(), b = word->b();
		const script_value& at = slots[word->c()];
		const bool leaves = !lent && b >= f->operand_base;   // the container's own position: something else keeps it
		if (at.raw_storage_index() != script_value::TYPEID_INT || (leaves && !cont.unchecked_droppable()) || (!(leaves && a == b) && !vm_backend::value_stack::dtor_elidable(slots[a]))) { return nullptr; }
		const script_array& array = *cont.unchecked_array_node();
		const size_t index = static_cast<size_t>(at.unchecked_int_payload());
		if (array.kind() == script_array::kind_t::hetero) { return index < array.values().size() ? take_kept(array.values()[index], word, k_reg_none, slots, vm, f, leaves) : nullptr; }
		const reg_insn* const next = word + 1;
		if (array.kind() != script_array::kind_t::obj || !array.is_inline() || leaves || index >= array.inline_count()) { return nullptr; }
		if (next->op() == reg_op::r_decl_v) { return copy_element(array, index, word, slots, vm, f); }
		if (next->op() != reg_op::r_field_get_ic) { return nullptr; }
		const reg_ic_site& site = f->reg->ic_sites[next->bx()];
		if (site.obj_reg != a || !site.cached_cd || site.cached_cd != array.inline_class() || site.cached_slot >= array.inline_stride() ||
		    (next->a() != a && !vm_backend::value_stack::dtor_elidable(slots[next->a()]))) { return nullptr; }
		return land_scalar_field(slots[next->a()], array.inline_element(index) + site.cached_slot, site, vm) ? next + 1 : nullptr;
	}
	// A text an array keeps: under m[texts[i]] looked up where it stands, no handle taken; else its handle
	static JAI_NOINLINE const reg_insn* text_element(const reg_insn* word, const script_value& cont, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint8_t a = word->a(), b = word->b(), flags = f->reg->word_notes[word - f->reg->code.data()];
		const script_value& at = slots[word->c()];
		const script_array& array = *cont.unchecked_array_node();
		const size_t index = static_cast<size_t>(at.unchecked_payload_bits());
		const bool leaves = &cont == &slots[b] && b >= f->operand_base;
		if (at.raw_storage_index() != script_value::TYPEID_INT || index >= array.strs().size() || (leaves && !cont.unchecked_droppable()) || (!(leaves && a == b) && !vm_backend::value_stack::dtor_elidable(slots[a])) ||
		    ((flags & index_flag_lvalue_shape) && (!(flags & index_flag_transient_read) || vm->has_custom_binary_ops_))) { return nullptr; }
		const strong_ptr<script_string>& text = array.strs()[index];
		const reg_insn* const next = word + 1;
		if ((next->op() == reg_op::r_arr_get_si || next->op() == reg_op::r_arr_get_sf) && next->c() == a && !leaves && at_position(f, a) && next->b() < f->operand_base) {
			const script_value& map = slots[next->b()];
			const uint64_t want = number_wanted(next->raw, vm);
			const script_map::value_type* const hit = map.raw_storage_index() == script_value::TYPEID_MAP ? map.unchecked_as_map().text_entry(std::string_view(*text)) : nullptr;
			if (hit && hit->second.header_word() == want && vm_backend::value_stack::dtor_elidable(slots[next->a()])) {
				land(slots[next->a()], hit->second.unchecked_payload_bits(), want);
				return next + 1;
			}
		}
		if (next->op() == reg_op::r_load_k_eq && !leaves && tested_text(next) == a && at_position(f, a)) {
			if (const reg_insn* const tested = text_tested(*text, next, slots, vm, f)) { return tested; }
		}
		if (leaves) { let_go(slots[b]); }
		slots[a].unchecked_land_text(text, vm->word_of_kind_[script_value::TYPEID_STRING]);
		return next;
	}
	// The value a map keeps under an int or a short text
	static JAI_NOINLINE const reg_insn* take_entry(const reg_insn* word, const script_value& cont, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		const uint8_t a = word->a(), b = word->b(), c = word->c();
		if ((&cont == &slots[b] && b >= f->operand_base) || (a != c && !vm_backend::value_stack::dtor_elidable(slots[a])) || (a == c && !at_position(f, c))) { return nullptr; }
		const script_value& key = slots[c];
		const size_t kind = key.raw_storage_index();
		const script_map& map = cont.unchecked_as_map();
		const script_map::value_type* const hit = kind == script_value::TYPEID_INT ? map.int_entry(key) : kind == script_value::TYPEID_STRING ? map.text_entry(key) : nullptr;
		if (!hit) { return nullptr; }
		return take_kept(hit->second, word, kind == script_value::TYPEID_STRING && at_position(f, c) ? c : k_reg_none, slots, vm, f, false);
	}
	// T& x = a[i], whose name moves on to another element
	template <lent_by From>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* element_renamed(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const word = From == lent_by::none ? pc : pc + 1;
		const script_value* const lent = From == lent_by::none ? nullptr : From == lent_by::fetch ? vm->frame_this_field(*f, pc->b() + 1u) : reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
		if (!vm->reg_rename_element(*f, word, lent)) { return pc; }
		pc = word + 2;
		JAI_NEXT_WORD;
	}
	template <lent_by From>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* element_kept(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const script_value* cont = From == lent_by::none || From == lent_by::slot ? &slots[pc->b()] : From == lent_by::fetch ? vm->frame_this_field(*f, pc->b() + 1u) : reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
		if (cont && cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = reg_detail::quiet_referent(*cont); }
		if (!cont) { return pc; }
		const reg_insn* const word = From == lent_by::none ? pc : pc + 1;
		const size_t kind = cont->raw_storage_index();
		const reg_insn* const next = kind == script_value::TYPEID_MAP ? take_entry(word, *cont, slots, vm, f)
		                           : kind != script_value::TYPEID_ARRAY ? nullptr
		                           : cont->unchecked_array_node()->kind() == script_array::kind_t::str ? text_element(word, *cont, slots, vm, f)
		                           : take_element(*cont, word, slots, vm, f, From != lent_by::none);
		if (!next) { return pc; }
		pc = next;
		JAI_NEXT_WORD;
	}

	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* put_any(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const next = vm->reg_arr_set(*f, pc, slots);
		if (!next) { return pc; }
		if (next == pc) [[unlikely]] {
			f->reg_pc = reg_chunk::k_step_failed;
			return nullptr;
		}
		if (!(pc = kept_on(next, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	// container[i] = v; a scalar into a buffer of its kind
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* put_element(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // a value over one, or a handle over another of the array's type
		const script_value& cont = slots[pc->b()];
		const script_value& at = slots[pc->c()];
		script_value& value = slots[pc->a()];
		const size_t index = static_cast<size_t>(at.unchecked_payload_bits());
		if (cont.raw_storage_index() != script_value::TYPEID_ARRAY || at.raw_storage_index() != script_value::TYPEID_INT || !position_goes_quietly(slots, f, pc->b())) { JAI_MUST_TAIL return put_any(pc, slots, vm, f); }
		script_array& array = const_cast<script_array&>(*cont.unchecked_array_node());
		if ((array.kind() == script_array::kind_t::i64 && value.raw_storage_index() == script_value::TYPEID_INT && index < array.ints().size()) ||
		    (array.kind() == script_array::kind_t::f64 && value.raw_storage_index() == script_value::TYPEID_FLOAT && index < array.floats().size())) {   // a row of g[y][x] = v
			if (value.raw_storage_index() == script_value::TYPEID_INT) { array.ints()[index] = value.unchecked_int_payload(); }
			else { array.floats()[index] = value.unchecked_float_payload(); }
			let_position_go(slots, f, pc->b());
			pc += 3;
			JAI_NEXT_WORD;
		}
		if (array.kind() != script_array::kind_t::hetero || index >= array.values().size() || (f->reg->word_notes[pc - f->reg->code.data()] & k_note_copied)) { JAI_MUST_TAIL return put_any(pc, slots, vm, f); }
		script_value& element = array.values()[index];
		const uint32_t kinds = 1u << value.raw_storage_index() | 1u << element.raw_storage_index();
		const type_info* const tag = cont.type_info_raw();
		const type_info* const declared = tag && !tag->type_params.empty() ? tag->type_params[0].get() : nullptr;
		const bool handles = declared && declared->base_type == script_value_type::jai_shared_ptr_type;
		if (handles ? value.type_info_raw() != declared || (kinds & ~(1u << script_value::TYPEID_OBJECT | 1u << script_value::TYPEID_NULL))
		            : (declared && declared->base_type != script_value_type::jai_any_type) || (kinds & ~(reg_detail::k_scalar_kinds | 1u << script_value::TYPEID_STRING))) { JAI_MUST_TAIL return put_any(pc, slots, vm, f); }
		if (!goes_quietly(element) || (at_position(f, pc->a()) ? false : !script_value::unchecked_shares_in_line(value.raw_storage_index()))) { JAI_MUST_TAIL return put_any(pc, slots, vm, f); }
		if (value.unchecked_payload_bits() == element.unchecked_payload_bits() && !vm_backend::value_stack::dtor_elidable(value)) {   // the element's own value again
			if (value.header_word() != element.header_word()) { JAI_MUST_TAIL return put_any(pc, slots, vm, f); }
			if (at_position(f, pc->a())) { let_go(value); }
		} else if (at_position(f, pc->a())) {
			let_go(element);
			script_value::unchecked_relocate(&element, &value);
			value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		} else {
			let_go(element);
			script_value::unchecked_share_over_trivial(&element, value);
		}
		let_position_go(slots, f, pc->b());
		pc += 3;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* put_any_entry(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const next = vm->reg_arr_set_any(*f, pc, slots);
		if (!next) { return pc; }
		if (next == pc) [[unlikely]] {
			f->reg_pc = reg_chunk::k_step_failed;
			return nullptr;
		}
		if (!(pc = kept_on(next, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* put_entry(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // m[k] = a scalar over one of its kind and stamp
		const uint8_t c = pc->c();
		script_value& key = slots[c];
		const script_value& value = slots[pc->a()];
		const size_t kind = key.raw_storage_index();
		const script_map& map = slots[pc->b()].unchecked_as_map();
		const script_map::value_type* const hit = kind == script_value::TYPEID_INT ? map.int_entry(key) : kind == script_value::TYPEID_STRING ? map.text_entry(key) : nullptr;
		if (!hit || hit->second.header_word() != value.header_word() || !scalar_word(value.header_word())) { JAI_MUST_TAIL return put_any_entry(pc, slots, vm, f); }
		if (at_position(f, c)) { let_text_go(key); }
		const_cast<script_value&>(hit->second).unchecked_set_payload_bits(value.unchecked_payload_bits());
		pc += 3;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(arr_set_v) {
		const script_value& cont = slots[pc->b()];
		const script_value& at = slots[pc->c()];
		const script_value& value = slots[pc->a()];
		if (pc[2].raw != reg_insn::abc(reg_op::r_load_null, static_cast<uint8_t>(pc[1].raw)).raw) { return pc; }   // no statement's
		if (cont.raw_storage_index() == script_value::TYPEID_ARRAY && at.raw_storage_index() == script_value::TYPEID_INT && pc->b() < f->operand_base) [[likely]] {
			script_array& array = const_cast<script_array&>(*cont.unchecked_array_node());
			const size_t index = static_cast<size_t>(at.unchecked_int_payload());
			if (array.kind() == script_array::kind_t::i64 && value.raw_storage_index() == script_value::TYPEID_INT && index < array.ints().size()) {
				array.ints()[index] = value.unchecked_int_payload();
				pc += 3;
				JAI_NEXT_WORD;
			}
			if (array.kind() == script_array::kind_t::f64 && value.raw_storage_index() == script_value::TYPEID_FLOAT && index < array.floats().size()) {
				array.floats()[index] = value.unchecked_float_payload();
				pc += 3;
				JAI_NEXT_WORD;
			}
		}
		if (cont.raw_storage_index() == script_value::TYPEID_MAP && pc->b() < f->operand_base) { JAI_MUST_TAIL return put_entry(pc, slots, vm, f); }
		JAI_MUST_TAIL return put_element(pc, slots, vm, f);
	}
	// m[k] op= a number, a statement's
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* compound_entry(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const script_value& held = slots[pc->b()];
		const script_map* const map = &(held.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(held) : &held)->unchecked_as_map();
		script_value& key = slots[pc->c()];
		const size_t kind = key.raw_storage_index();
		const script_map::value_type* const hit = kind == script_value::TYPEID_INT ? map->int_entry(key) : kind == script_value::TYPEID_STRING ? map->text_entry(key) : nullptr;
		if (!hit || vm->parallel_worker_ || !reg_detail::compound_number(const_cast<script_value&>(hit->second), slots[pc->a()], (pc[1].raw >> 8) & compound_kind_mask, vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_)) { return pc; }
		if (at_position(f, pc->c())) { let_text_go(key); }
		let_position_go(slots, f, pc->b());
		pc += 3;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(arr_compound) {   // a[i] op= a number, a statement's, into an int's or a float's own storage
		const uint32_t aux = pc[1].raw, kind = (aux >> 8) & compound_kind_mask;
		if (pc[2].raw != reg_insn::abc(reg_op::r_load_null, static_cast<uint8_t>(aux)).raw || kind > compound_star || vm->has_custom_binary_ops_ || !position_goes_quietly(slots, f, pc->b())) { return pc; }
		const script_value* cont = &slots[pc->b()];
		if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE && !at_position(f, pc->b())) { cont = reg_detail::quiet_referent(*cont); }
		if (!cont) { return pc; }
		if (cont->raw_storage_index() == script_value::TYPEID_MAP) { JAI_MUST_TAIL return compound_entry(pc, slots, vm, f); }
		const script_value &at = slots[pc->c()], &value = slots[pc->a()];
		if (cont->raw_storage_index() != script_value::TYPEID_ARRAY || at.raw_storage_index() != script_value::TYPEID_INT) { return pc; }
		script_array& array = const_cast<script_array&>(*cont->unchecked_array_node());
		const size_t index = static_cast<size_t>(at.unchecked_int_payload());
		const uint64_t int_word = vm->word_of_kind_[script_value::TYPEID_INT], word = value.header_word();
		if (array.kind() == script_array::kind_t::i64 && index < array.ints().size() && word == int_word) {
			const script_int right = (aux & k_arr_compound_step) ? 1 : value.unchecked_int_payload(), left = array.ints()[index];
			script_int out = 0;
			if (!(kind == compound_plus ? ints::try_add(left, right, out) : kind == compound_minus ? ints::try_sub(left, right, out) : ints::try_mul(left, right, out))) [[unlikely]] { return pc; }
			array.ints()[index] = out;
		} else if (array.kind() == script_array::kind_t::f64 && index < array.floats().size() && (word == int_word || word == vm->word_of_kind_[script_value::TYPEID_FLOAT])) {
			const script_float right = (aux & k_arr_compound_step) ? 1.0 : word == int_word ? static_cast<script_float>(value.unchecked_int_payload()) : value.unchecked_float_payload();
			script_float& cell = array.floats()[index];
			cell = kind == compound_plus ? cell + right : kind == compound_minus ? cell - right : cell * right;
		} else { return pc; }
		let_position_go(slots, f, pc->b());
		pc += 3;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(this_index) {
		const script_value* const cell = vm->frame_this_field(*f, pc->b() + 1u);
		if (pc[2].names_element()) { JAI_MUST_TAIL return element_renamed<lent_by::fetch>(pc, slots, vm, f); }
		if (!cell || !read_element(cell, pc + 1, slots, vm, f)) { JAI_MUST_TAIL return element_kept<lent_by::fetch>(pc, slots, vm, f); }
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(deref_index) {
		if (pc[2].names_element()) { return pc; }
		JAI_MUST_TAIL return element_kept<lent_by::slot>(pc, slots, vm, f);
	}
	JAI_CHAINED(arr_get_v) {
		if (pc[1].names_element()) { JAI_MUST_TAIL return element_renamed<lent_by::none>(pc, slots, vm, f); }
		if (!read_element(nullptr, pc, slots, vm, f)) { JAI_MUST_TAIL return element_kept<lent_by::none>(pc, slots, vm, f); }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(held_index) {
		const script_value* const cell = reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
		if (!cell) [[unlikely]] { JAI_MUST_TAIL return hold(pc, slots, vm, f); }
		if (pc[2].names_element()) { JAI_MUST_TAIL return element_renamed<lent_by::held>(pc, slots, vm, f); }
		if (!read_element(cell, pc + 1, slots, vm, f)) [[unlikely]] { JAI_MUST_TAIL return element_kept<lent_by::held>(pc, slots, vm, f); }
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(this_get_k) {   // a field that holds another kind is run_reg_loop's
		const script_value* const cell = vm->frame_this_field(*f, pc->b() + 1u);
		if (!cell || cell->header_word() != vm->word_of_kind_[pc->c()]) [[unlikely]] { return pc; }
		slots[pc->a()].assign_trivial(*cell);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(deref_k) {
		if (!reg_detail::read_scalar(slots[pc->a()], slots[pc->b()], vm->word_of_kind_, vm->word_of_kind_[pc->c()])) [[unlikely]] { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(held_index_s) {
		const script_value* const cell = reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
		if (!cell) [[unlikely]] { JAI_MUST_TAIL return hold(pc, slots, vm, f); }
		if (!read_fetched<true>(cell, pc[1].raw, slots, vm, f)) { JAI_MUST_TAIL return entry_number<lent_by::held>(pc, slots, vm, f); }
		pc += 2;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* size_rare(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		pc = size_by_call(pc, slots, vm, f);
		JAI_NEXT_WORD;
	}
	template <uint8_t From>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* size_at(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const next = size_from(From, false, pc, slots, vm, f);
		if (!next) [[unlikely]] { JAI_MUST_TAIL return size_rare(pc, slots, vm, f); }
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(size) {   // each place in a function of its own: none pays for the registers another needs
		const uint8_t from = pc->c() & k_size_from;
		if (from == k_size_slot) { JAI_MUST_TAIL return size_at<k_size_slot>(pc, slots, vm, f); }
		if (from == k_size_name) { JAI_MUST_TAIL return size_at<k_size_name>(pc, slots, vm, f); }
		if (from == k_size_field) { JAI_MUST_TAIL return size_at<k_size_field>(pc, slots, vm, f); }
		if (from == k_size_reference) { JAI_MUST_TAIL return size_at<k_size_reference>(pc, slots, vm, f); }
		JAI_MUST_TAIL return size_at<k_size_position>(pc, slots, vm, f);
	}
	// apart from the plain move, which would save and restore the registers this one takes
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* guarded_move(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		if (!mov_s(pc, slots, vm->word_of_kind_, nullptr)) [[unlikely]] { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(mov_s) {
		if (pc->c()) { JAI_MUST_TAIL return guarded_move(pc, slots, vm, f); }
		mov_s(pc, slots, vm->word_of_kind_, nullptr);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED_STEP(load_i16)
	JAI_CHAINED_STEP(load_b)
	JAI_CHAINED_STEP(load_k_s)
	JAI_CHAINED_STEP(i2f)
	JAI_CHAINED_STEP(to_int)
	JAI_CHAINED_STEP(not_b)
	JAI_CHAINED_STEP(add_ii)
	JAI_CHAINED_STEP(sub_ii)
	JAI_CHAINED_STEP(mul_ii)
	JAI_CHAINED_STEP(div_ii)
	JAI_CHAINED_STEP(mod_ii)
	JAI_CHAINED_STEP(add_ik)
	JAI_CHAINED_STEP(neg_i)
	JAI_CHAINED_STEP(bit_and_ii)
	JAI_CHAINED_STEP(bit_or_ii)
	JAI_CHAINED_STEP(bit_xor_ii)
	JAI_CHAINED_STEP(shl_ii)
	JAI_CHAINED_STEP(shr_ii)
	JAI_CHAINED_STEP(add_ff)
	JAI_CHAINED_STEP(sub_ff)
	JAI_CHAINED_STEP(mul_ff)
	JAI_CHAINED_STEP(div_ff)
	JAI_CHAINED_STEP(neg_f)
	JAI_CHAINED_STEP(narrow_f)
	// Two float words in one step: the first one's value lands and goes on to the second in a machine register
	static JAI_FORCEINLINE script_float add(script_float x, script_float y) { return x + y; }
	static JAI_FORCEINLINE script_float sub(script_float x, script_float y) { return x - y; }
	static JAI_FORCEINLINE script_float mul(script_float x, script_float y) { return x * y; }
	static JAI_FORCEINLINE script_float div(script_float x, script_float y) { return x / y; }
	static JAI_FORCEINLINE script_float narrow(script_float x, script_float) { return static_cast<float>(x); }
	// ---- A call and its return: the frame that runs is another's behind them, and run_reg_loop finds it there
	// The arguments where they stand, each its parameter's; false: run_reg_loop's binds
	static JAI_FORCEINLINE bool arguments_bind(const chunk::plan_table& table, const reg_call_site& cs, const call_site& source, script_value* args, vm_backend* vm) {
		if ((table.has_place && cs.placed_for != &table) || cs.argc != table.argc) { return false; }
		for (size_t i = 0; i < cs.argc; ++i) {
			const uint64_t held = args[i].header_word();
			if (held != table.word[i] && held != table.bare[i] && table.kind[i] != chunk::plan_table::k_place) [[unlikely]] {
				return vm->reg_table_binds_slow(table, args, cs.argc, (source.binding & call_site::class_operand) != 0);
			}
		}
		return true;
	}
#define JAI_CHAINED_ENTER(FRAME) \
	f = (FRAME); \
	slots = vm->stack_.data() + f->window_base; \
	pc = f->reg->code.data(); \
	JAI_NEXT_WORD
#define JAI_CHAINED_LEAVE(HOW, BITS, HEADER) \
	f = vm->HOW(*f, pc, BITS, HEADER); \
	if (!f) [[unlikely]] { return nullptr; } \
	slots = vm->stack_.data() + f->window_base; \
	pc = f->reg->code.data() + f->reg_pc; \
	JAI_NEXT_WORD
	// what a chain returns for the return of the callback it began with, whose reg_pc then names the return's word
	static constexpr reg_insn callback_left{};
	// The return of a frame under another exit than the plain one, its result standing: a callback's, or a pinned function's where another owner keeps the function
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* leave_other(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		if (f->plain_exit == vm_backend::k_callback_exit) {
			f->reg_pc = static_cast<uint32_t>(pc - f->reg->code.data());
			return &callback_left;
		}
		vm_backend::call_record& rec = vm_backend::record_of(*f);
		if (rec.direct_pin.use_count() < 2) { return pc; }
		rec.direct_pin.reset();
		rec.reg_call = 2;
		int64_t bits = 0;
		uint64_t header = 0;
		if (pc->op() == reg_op::r_ret_s || pc->op() == reg_op::r_ret_v) {
			script_value& value = slots[pc->a()];
			bits = value.unchecked_payload_bits();
			header = value.header_word();
			value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		}
		JAI_CHAINED_LEAVE(reg_leave_plain_any, bits, header);
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* call_own_method(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_chunk& form = *f->reg;
		const reg_call_site& cs = form.call_sites[pc->bx()];
		const reg_call_runtime& rt = form.call_runtime[pc->bx()];
		if (rt.kind != 2 || !f->this_inst || !f->this_cd || f->this_inst->get_class_definition() != f->this_cd) { return pc; }
		const vm_backend::reg_method_target to(cs, rt, f->this_cd);
		if (!to.form || ((cs.flags & k_rcall_probed) ? f->probe_words[cs.callee_reg] != (reinterpret_cast<uintptr_t>(to.level) | vm_backend::k_probe_word_method) : !to.field_free && f->this_inst->has_field(cs.name_id)) ||
		    vm->environment_.get() != to.plan->definition_env.get() || !f->locals || !f->locals->this_object_ptr || f->locals->this_object_ptr->raw_storage_index() != script_value::TYPEID_OBJECT ||
		    !vm->reg_call_room() || !arguments_bind(to.plan->table, cs, f->code->call_sites[rt.site_idx], slots + pc->a(), vm)) { return pc; }
		JAI_CHAINED_ENTER(vm->reg_push_method(*f, form, pc, to, f->this_inst, *f->locals->this_object_ptr, f->window_base + pc->a()));
	}
	JAI_CHAINED(call_direct) {
		const reg_chunk& form = *f->reg;
		const reg_call_site& cs = form.call_sites[pc->bx()];
		const reg_call_runtime& rt = form.call_runtime[pc->bx()];
		if (rt.kind == 2) { JAI_MUST_TAIL return call_own_method(pc, slots, vm, f); }
		if (rt.kind != 1) { JAI_MUST_TAIL return call_kept_function(pc, slots, vm, f); }
		if (!cs.cached_reg || (cs.flags & k_rcall_overloads) || ((cs.flags & k_rcall_tail) && cs.cached_reg == &form)) { return pc; }
		if (cs.flags & k_rcall_probed) {
			if (f->probe_words[cs.callee_reg] != (reinterpret_cast<uintptr_t>(rt.cached_plan) | rt.probe_tag)) { return pc; }
		} else if (!vm->reg_free_name_reads_global(*f, rt) || !vm->reg_callee_stands(*f, rt)) { return pc; }
		if (!vm->reg_call_room() || !arguments_bind(rt.cached_body->entry_plan.table, cs, f->code->call_sites[rt.site_idx], slots + pc->a(), vm)) { return pc; }
		JAI_CHAINED_ENTER(vm->reg_push_function(*f, form, {*cs.cached_fn, rt.cached_body, rt.call_ip, pc->a(), pc->a(), cs.argc, (rt.probe_tag & vm_backend::k_probe_word_stands) != 0}, pc, cs.ret_land));
	}
	// The frame of a call of the function value `callee`, begun at the caller's register `base`; nullptr, nothing touched: another callee than a script
	// function in register form whose names read the scope that stands
	static JAI_FORCEINLINE vm_backend::frame* function_frame(const script_value& callee, uint8_t base, const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		if (callee.raw_storage_index() != script_value::TYPEID_FUNCTION) { return nullptr; }
		const auto* const thunk = callee.unchecked_function_node().script;
		if (!thunk || thunk->eng != vm->engine_ || thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn) { return nullptr; }
		const script_defined_function& fn = *thunk->payload.fn;
		chunk* const body = static_cast<chunk*>(fn.backend_body_cache.get());
		if (!body || !enters_in_registers(*body) || body->needs_frame_env || !vm_backend::enters_by_plan(fn) || !vm_backend::code_answers_access(*body, fn) || !vm->reg_function_stands(fn)) { return nullptr; }
		const reg_call_site& cs = f->reg->call_sites[pc->bx()];
		const reg_call_runtime& rt = f->reg->call_runtime[pc->bx()];
		const chunk::function_plan& plan = body->entry_plan;
		if (!plan.built || plan.parameters != fn.shared_parameters.get() || plan.return_type != fn.return_type.get() || plan.form.scope_state != static_cast<uint8_t>(detail::member_scope_state::none) ||
		    (plan.table.has_place && (cs.cached_epoch != plan.serial || fn.backend_frame_plan.load(std::memory_order_relaxed) != 3)) ||
		    ((cs.flags & k_rcall_tail) && body == f->code) || !vm->reg_call_room() || !arguments_bind(plan.table, cs, f->code->call_sites[rt.site_idx], slots + pc->a(), vm)) { return nullptr; }
		vm_backend::frame* const result = vm->reg_push_function(*f, *f->reg, {fn, body, rt.call_ip, base, pc->a(), cs.argc, true}, pc, cs.ret_land);
		result->captures = fn.captures_ptr();
		result->reg_pc = 0;
		if (plan.capture_count) { vm->bind_reg_captures(*result, fn, result->reg, result->window_base, plan.capture_first, plan.capture_count); }
		return result;
	}
#define JAI_CHAINED_ENTER_VALUE(FRAME) \
	f = (FRAME); \
	slots = vm->stack_.data() + f->window_base; \
	pc = f->reg->code.data() + f->reg_pc; \
	JAI_NEXT_WORD
	JAI_CHAINED(call_val) {   // the callee at its own position, which keeps it through the call
		const uint8_t base = static_cast<uint8_t>(f->reg->call_sites[pc->bx()].recv_reg);
		vm_backend::frame* const entered = function_frame(slots[base], base, pc, slots, vm, f);
		if (!entered) { return pc; }
		JAI_CHAINED_ENTER_VALUE(entered);
	}
	// A direct call of what a local, a field of `this` or a captured variable holds
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* call_kept_function(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_call_site& cs = f->reg->call_sites[pc->bx()];
		const reg_call_runtime& rt = f->reg->call_runtime[pc->bx()];
		if (rt.kind != 5 || (cs.flags & k_rcall_probed)) { return pc; }
		bool own = rt.cached_field_slot == k_invalid_u32 && slots[cs.recv_reg].raw_storage_index() == script_value::TYPEID_FUNCTION;   // the caller's own variable, which nothing the call runs reaches
		const script_value* const callee = own ? &slots[cs.recv_reg] : vm->reg_value_callee(*f, cs, rt);
		vm_backend::frame* const entered = callee ? function_frame(*callee, pc->a(), pc, slots, vm, f) : nullptr;
		if (!entered) { return pc; }
		if (own && entered->code->entry_plan.table.has_place) {   // a T& of the callee's may name that variable
			const script_value* const placed = vm->stack_.data() + entered->window_base;
			for (size_t i = 0; i < cs.argc; ++i) { own = own && !(placed[i].holds_place() && placed[i].place_record()->local == callee); }
		}
		if (!own) {
			vm_backend::call_record& rec = vm_backend::record_of(*entered);
			rec.direct_pin = detail::strong_from_object(const_cast<script_function_node*>(&callee->unchecked_function_node()));
			rec.reg_call = 1;
			if (entered->plain_exit) { entered->plain_exit = vm_backend::k_pinned_exit; }
		}
		JAI_CHAINED_ENTER_VALUE(entered);
	}
	JAI_CHAINED(call_method) {
		const reg_chunk& form = *f->reg;
		const reg_call_site& cs = form.call_sites[pc->bx()];
		const reg_call_runtime& rt = form.call_runtime[pc->bx()];
		const script_value& receiver = slots[cs.recv_reg];
		if (rt.kind != 3 || (receiver.raw_storage_index() != script_value::TYPEID_OBJECT && !vm->reg_receiver_named(cs, rt, slots[cs.recv_reg]))) { return pc; }
		script_value::object_holder* const holder = receiver.unchecked_object_handle().get();
		if (!holder || !holder->is_instance()) { return pc; }
		class_instance* const inst = holder->unchecked_instance();
		const vm_backend::reg_method_target to(cs, rt, inst->get_class_definition());
		if (!to.form || (!to.field_free && inst->has_field(cs.name_id)) || !vm->reg_call_room() || !arguments_bind(to.plan->table, cs, f->code->call_sites[rt.site_idx], slots + pc->a(), vm)) { return pc; }
		JAI_CHAINED_ENTER(vm->reg_push_method(*f, form, pc, to, inst, receiver, f->window_base + cs.recv_reg));
	}
	// a method of the value in R[a] that the site knows: the call finds it again
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* probe_receiver(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_call_runtime& rt = f->reg->call_runtime[pc->bx()];
		const script_value& receiver = slots[pc->a()];
		if (!reg_detail::kept_method_plan(f->reg->call_sites[pc->bx()], rt, receiver)) {
			if (!rt.builtin_probe_kinds) { return pc; }
			const script_value* const named = receiver.raw_storage_index() != script_value::TYPEID_REFERENCE ? &receiver : vm_backend::lane_deref_silent(receiver) ? reg_detail::silent_referent(receiver) : nullptr;
			const size_t kind = named ? named->raw_storage_index() : script_value::TYPEID_NULL;
			if (!(rt.builtin_probe_kinds & (kind == script_value::TYPEID_ARRAY ? 2u : kind == script_value::TYPEID_STRING ? 1u : kind == script_value::TYPEID_MAP ? 4u : 0u))) { return pc; }
		}
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(probe_callee) {   // a free name's or an own method's, whose site is warm: the callee as it stands before the arguments run
		if (pc->a() != k_reg_none) { JAI_MUST_TAIL return probe_receiver(pc, slots, vm, f); }
		const reg_call_site& cs = f->reg->call_sites[pc->bx()];
		const reg_call_runtime& rt = f->reg->call_runtime[pc->bx()];
		if (cs.flags & k_rcall_parks) { return pc; }
		if (rt.kind == 1) {
			if (!vm->reg_callee_stands(*f, rt) || !vm->reg_free_name_reads_global(*f, rt)) { return pc; }
			f->probe_words[cs.callee_reg] = reinterpret_cast<uintptr_t>(rt.cached_plan) | rt.probe_tag;
		} else if (rt.kind == 2 && f->this_inst && f->this_cd && f->this_inst->get_class_definition() == f->this_cd) {
			const vm_backend::reg_method_target to(cs, rt, f->this_cd);
			if (!to.level || (!to.field_free && f->this_inst->has_field(cs.name_id))) { return pc; }
			f->probe_words[cs.callee_reg] = reinterpret_cast<uintptr_t>(to.level) | vm_backend::k_probe_word_method;
		} else { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(ret_s) {
		if (!(f->plain_exit & 1u)) { return pc; }   // 1, k_callback_exit or k_pinned_exit
		const vm_backend::call_record& rec = vm_backend::record_of(*f);
		const int64_t bits = slots[pc->a()].unchecked_payload_bits();
		const uint64_t header = slots[pc->a()].header_word(), want = vm->ret_word_of_conv_[rec.return_conv_class];
		if (want != 0 && header != want && (rec.return_conv_class != static_cast<uint8_t>(detail::return_conv::unclassified) || rec.return_type)) { return pc; }
		if (f->plain_exit != 1) { JAI_MUST_TAIL return leave_other(pc, slots, vm, f); }
		JAI_CHAINED_LEAVE(reg_leave_plain, bits, header);
	}
	// a plain frame's object by value that its local hands over, or that is a temporary itself
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* return_object(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		if (f->plain_exit != 1 || vm->reg_return_moves(vm_backend::record_of(*f), pc, f->code->code[f->reg->source_ips[pc - f->reg->code.data()]]) != vm_backend::returned::moves) { return pc; }
		script_value& value = slots[pc->a()];
		const int64_t bits = value.unchecked_payload_bits();
		const uint64_t header = value.header_word();
		value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		JAI_CHAINED_LEAVE(reg_leave_plain, bits, header);
	}
	// a handle or a null whose return only gives it its type
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* return_handle(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const vm_backend::call_record& rec = vm_backend::record_of(*f);
		script_value& value = slots[pc->a()];
		if (static_cast<detail::return_conv>(rec.return_conv_class) != detail::return_conv::prim_shared || !vm->reg_handle_returns(value, rec.return_type)) { return pc; }
		if (f->plain_exit != 1) { JAI_MUST_TAIL return leave_other(pc, slots, vm, f); }
		const int64_t bits = value.unchecked_payload_bits();
		const uint64_t header = value.header_word();
		value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		JAI_CHAINED_LEAVE(reg_leave_plain, bits, header);
	}
	// a `T&` return's reference as it stands
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* return_reference(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const vm_backend::call_record& rec = vm_backend::record_of(*f);
		script_value& value = slots[pc->a()];
		if (f->plain_exit != 1 || static_cast<detail::return_conv>(rec.return_conv_class) != detail::return_conv::ref || !reg_detail::declared_reference_returns(value, f->this_inst, rec.return_type.get())) { return pc; }
		const int64_t bits = value.unchecked_payload_bits();
		const uint64_t header = value.header_word();
		value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		JAI_CHAINED_LEAVE(reg_leave_plain, bits, header);
	}
	JAI_CHAINED(ret_v) {
		if (!(f->plain_exit & 1u)) { return pc; }   // 1, k_callback_exit or k_pinned_exit
		const vm_backend::call_record& rec = vm_backend::record_of(*f);
		script_value& value = slots[pc->a()];
		const size_t kind = value.raw_storage_index();
		if (kind == script_value::TYPEID_REFERENCE) { JAI_MUST_TAIL return return_reference(pc, slots, vm, f); }
		if (rec.method_result_anchor && kind == script_value::TYPEID_OBJECT && value.is_non_owning_object()) { return pc; }
		const vm_instruction& source = f->code->code[f->reg->source_ips[pc - f->reg->code.data()]];
		if ((pc->c() ? source.b : source.c) && !detail::return_value_plain(value) && !vm->reg_return_stands(*f, value, pc->c() ? source.c : k_invalid_u32)) { JAI_MUST_TAIL return return_object(pc, slots, vm, f); }
		const uint64_t header = value.header_word(), want = vm->ret_word_of_conv_[rec.return_conv_class];
		if (want != 0 && header != want && !(pc->c() == 0 && pc->b() == return_mode_converted) && (rec.return_conv_class != static_cast<uint8_t>(detail::return_conv::unclassified) || rec.return_type) &&
		    !(static_cast<detail::return_conv>(rec.return_conv_class) == detail::return_conv::prim_shared && kind == script_value::TYPEID_OBJECT && value.type_info_raw() == rec.return_type.get())) { JAI_MUST_TAIL return return_handle(pc, slots, vm, f); }
		if (f->plain_exit != 1) { JAI_MUST_TAIL return leave_other(pc, slots, vm, f); }
		const int64_t bits = value.unchecked_payload_bits();
		value.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
		JAI_CHAINED_LEAVE(reg_leave_plain, bits, header);
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* leave_with_nothing(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		if (!(f->plain_exit & 1u)) { return pc; }   // 1, k_callback_exit or k_pinned_exit
		const vm_backend::call_record& rec = vm_backend::record_of(*f);
		const auto conv = static_cast<detail::return_conv>(rec.return_conv_class);
		if (conv != detail::return_conv::none && (conv != detail::return_conv::unclassified || rec.return_type)) { return pc; }
		if (f->plain_exit != 1) { JAI_MUST_TAIL return leave_other(pc, slots, vm, f); }
		JAI_CHAINED_LEAVE(reg_leave_plain, 0, 0);
	}
	JAI_CHAINED(halt) { JAI_MUST_TAIL return leave_with_nothing(pc, slots, vm, f); }
	JAI_CHAINED(ret_void) { JAI_MUST_TAIL return leave_with_nothing(pc, slots, vm, f); }

	// ---- A copied leaf's guards
	JAI_CHAINED(guard_class) {
		pc += vm->reg_class_guarded(*f, pc, slots) ? 2 : 2 + pc[1].i32();
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(guard_kind) {
		const script_value& from = slots[pc->a()];
		if (from.header_word() == vm->word_of_kind_[pc->b()]) [[likely]] { slots[pc->c()].assign_trivial(from); }
		else {
			const uint64_t word = reg_detail::guarded_word(from.header_word(), pc->b(), vm->word_of_kind_);
			if (word == ~uint64_t{0}) { return pc; }
			slots[pc->c()].unchecked_land_word(from.unchecked_payload_bits(), word);
		}
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(guard_ref) {
		const uint8_t kind = pc->c() & static_cast<uint8_t>(~k_ref_members);
		if (!kind || slots[pc->a()].raw_storage_index() != kind) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(guard_probe) {
		if (!f->probe_words[pc->a()]) [[unlikely]] { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(leaf_base) {
		f->operand_base = pc->a();
		if (const uint8_t own = pc->b()) { vm_backend::reg_own_this(*f, &slots[own]); }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE bool capture_stands(const reg_insn* pc, script_value& taken, vm_backend* vm, vm_backend::frame* f) {
		const uint8_t form = pc->b();
		return (form & (k_capture_probed | k_capture_receiver)) == k_capture_receiver ? detail::receiver_path::stands(taken, (form & k_capture_receiver_any) != 0)
		                                                                             : vm->reg_capture_settled(*f, f->code->code[f->reg->source_ips[pc - f->reg->code.data()]], form, taken);
	}
	JAI_CHAINED(capture_arg) {
		if (((pc->b() & k_capture_place) || detail::capture_candidate(slots[pc->a()], pc->b() & k_capture_kind_mask)) && !capture_stands(pc, slots[pc->a()], vm, f)) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(inlined_field) {
		const uint8_t mode = pc->c(), from = mode >> 4, kind = mode & 0x0Fu;
		const script_value* const cell = from == 0u ? f->inline_inst->field_slot_value(pc->b()) : f->inline_args[from - 1u] + pc->b();
		if (!cell) [[unlikely]] { return pc; }
		if (kind <= script_value::TYPEID_BOOL) [[likely]] {
			if (cell->header_word() != vm->word_of_kind_[kind]) [[unlikely]] { return pc; }
			slots[pc->a()].assign_trivial(*cell);
			++pc;
			JAI_NEXT_WORD;
		}
		if (kind == k_ifield_arr_index) {
			if (!read_fetched<false>(cell, pc[1].raw, slots, vm, f)) { return pc; }
			pc += 2;
			JAI_NEXT_WORD;
		}
		const script_int count = reg_detail::count_of(*cell);
		if (count < 0) { return pc; }
		slots[pc->a()].unchecked_land_word(kind == k_ifield_size ? count : count == 0, vm->word_of_kind_[kind == k_ifield_size ? script_value::TYPEID_INT : script_value::TYPEID_BOOL]);
		++pc;
		JAI_NEXT_WORD;
	}

	// The names of a by-reference binding take the entry the loop stands on: the views the last pass bound re-aimed, or the first pass's. A key
	// whose end runs no code: the views alone hold the last one here
	static JAI_NOINLINE bool names_take_entry(vm_backend* vm, vm_backend::frame* f, vm_backend::iter_state& state, script_value& key, script_value& item) {
		const auto& entry = *state.map_it.standing_entry();
		if (!script_value::unchecked_shares_in_line(entry.first.raw_storage_index()) || entry.first.raw_storage_index() == script_value::TYPEID_OBJECT) { return false; }
		if (vm_backend::value_stack::dtor_elidable(key) && vm_backend::value_stack::dtor_elidable(item)) {
			vm->bind_entry_names(*f, state);
			return true;
		}
		return detail::reaim_map_entry_names(&key, &item, state.container->unchecked_get_map_storage(), entry.first, &entry.second, state.map_value_type);
	}
	// The next entry of a map binding's loop whose step binds the names: by value or, where the loop's proof holds, by reference their values
	// (vm_backend::iter_bind_entry_values), else by reference their views
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* iter_map_step(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
#ifndef JAISCRIPT_MISS_INJECTION
		vm_backend::iter_state& state = vm->iter_states_.back();
		script_value* const window = vm->stack_.data() + f->slots_at();
		script_value& key = window[state.key_decl->slot_index];
		script_value& item = window[state.item_decl->slot_index];
		if (state.owner != f || state.cursor_constraint || pc[1].op() != reg_op::r_jfalse_v || vm->budget_tick_ >= 1023 || vm->limits_->memory_tripped() ||
		    (state.value_binds ? !goes_quietly(key) || !goes_quietly(item) : !state.spelled_reference)) { return pc; }
		if (state.map_started) { ++state.map_it; }
		const auto* const entry = state.map_it.standing_entry();
		if (!entry) {
			state.map_started = true;
			state.bound_values = false;
			pc += 2 + pc[1].sbx();
			JAI_NEXT_WORD;
		}
		if (!state.value_binds) {
			if (!names_take_entry(vm, f, state, key, item)) {
				state.map_started = false;
				return pc;
			}
			state.map_started = true;
			state.bound_values = true;
			++vm->budget_tick_;
			const reg_insn* const words = f->reg->code.data();
			pc = words + f->reg->pc_of_ip[f->reg->source_ips[pc - words] + 6];
			JAI_NEXT_WORD;
		}
		const size_t key_kind = entry->first.raw_storage_index(), item_kind = entry->second.raw_storage_index();
		if (!script_value::unchecked_shares_in_line(key_kind) || !script_value::unchecked_shares_in_line(item_kind) ||
		    (!state.spelled_reference && (!variable_decl::lands_as_is(entry->first, key_kind, state.key_decl->type.get()) || !variable_decl::lands_as_is(entry->second, item_kind, state.item_decl->type.get()) || (f->reg->observed() && !vm->halves_stand(*f, state, *entry))))) {
			state.map_started = false;   // the general step goes on from this entry
			return pc;
		}
		state.map_started = true;
		state.bound_values = true;
		++vm->budget_tick_;
		let_go(key);
		script_value::unchecked_share_over_trivial(&key, entry->first);
		let_go(item);
		script_value::unchecked_share_over_trivial(&item, entry->second);
		if (!state.spelled_reference) {
			if (state.key_decl->type) { key.set_type_info(state.key_decl->type); }
			if (state.item_decl->type) { item.set_type_info(state.item_decl->type); }
			if (f->reg->observed()) { vm->hold_halves(*f, state); }
		}
		++(state.spelled_reference ? vm->cells_counters_.range_for_value_binds : vm->cells_counters_.range_for_copy_binds);
		const reg_insn* const words = f->reg->code.data();
		pc = words + f->reg->pc_of_ip[f->reg->source_ips[pc - words] + 6];
		JAI_NEXT_WORD;
#else
		return pc;
#endif
	}

	// ---- A builtin's method
	// has(k) and get(k, d) of a map whose answer is a word, a text or a handle. The word to go on at; nullptr: nothing is touched
	static JAI_NOINLINE const reg_insn* map_asked(const reg_insn* call, const script_value& map, const reg_builtin_site& site, const reg_builtin_runtime& row, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint8_t at = call->a();
		script_value& key = slots[at];
		const bool gets = row.inline_op == 10;
		script_value* const other = gets ? &key + 1 : nullptr;
		if (key.raw_storage_index() == script_value::TYPEID_REFERENCE || !position_goes_quietly(slots, f, at) ||
		    (gets && (site.argc != 2 || other->raw_storage_index() == script_value::TYPEID_REFERENCE || !position_goes_quietly(slots, f, static_cast<uint8_t>(at + 1))))) { return nullptr; }
		const script_map::value_type* entry = nullptr;
		if (!vm->reg_map_entry(map, key, row.receiver_rule, entry)) { return nullptr; }
		const script_value* const got = !gets ? nullptr : entry ? &entry->second : other;
		const uint64_t word = got ? got->header_word() : vm->word_of_kind_[script_value::TYPEID_BOOL];
		const uint8_t want = site.expected_scalar_typeid;
		if (want && (word & vm->mask_of_kind_[want]) != vm->word_of_kind_[want]) { return nullptr; }
		const bool counted = got && !got->trivially_copies();
		if (counted && got->raw_storage_index() != script_value::TYPEID_STRING && !(got->raw_storage_index() == script_value::TYPEID_OBJECT && got->is_shared_ptr_type())) { return nullptr; }
		if (site.ret_dst == k_reg_none || counted) {
			script_value held(std::monostate{}, nullptr);
			if (counted) { script_value::unchecked_share_over_trivial(&held, *got); }
			if (gets) { let_position_go(slots, f, static_cast<uint8_t>(at + 1)); }
			let_position_go(slots, f, at);
			let_position_go(slots, f, site.recv_reg);
			if (site.ret_dst != k_reg_none) {
				let_go(slots[site.ret_dst]);
				script_value::unchecked_relocate(&slots[site.ret_dst], &held);
				held.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			}
			return call + 1;
		}
		const int64_t bits = got ? got->unchecked_payload_bits() : entry ? 1 : 0;
		if (gets) { let_position_go(slots, f, static_cast<uint8_t>(at + 1)); }
		let_position_go(slots, f, at);
		let_position_go(slots, f, site.recv_reg);
		let_go(slots[site.ret_dst]);
		slots[site.ret_dst].unchecked_land_word(bits, word);
		return call + 1;
	}
	// push(v), pop() and back() of an array: a word, or a value it keeps as it stands
	static JAI_NOINLINE const reg_insn* array_asked(const reg_insn* call, const script_value& array, const reg_builtin_site& site, const reg_builtin_runtime& row, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		script_array* const node = const_cast<script_value&>(array).unchecked_get_array_storage().get();
		if (!node) { return nullptr; }
		const bool ints = node->kind() == script_array::kind_t::i64, floats = node->kind() == script_array::kind_t::f64;
		int64_t bits = 0;
		uint64_t word = 0;
		if (row.inline_op == 14) {
			script_value& value = slots[call->a()];
			const size_t kind = value.raw_storage_index();
			if (ints && kind == script_value::TYPEID_INT) {
				node->append_to(node->ints(), value.unchecked_int_payload());
			} else if (floats && (kind == script_value::TYPEID_FLOAT || kind == script_value::TYPEID_INT)) {
				node->append_to(node->floats(), kind == script_value::TYPEID_FLOAT ? value.unchecked_float_payload() : static_cast<script_float>(value.unchecked_int_payload()));
			} else {
				if (node->kind() == script_array::kind_t::obj || kind == script_value::TYPEID_REFERENCE ||   // a class value's copy may run script
				    vm->typed_push_append(array, value) != vm_backend::push_append::appended) { return nullptr; }
				if (at_position(f, call->a())) { let_text_go(value); }   // a math vector's words are copied: the position may be its last owner
			}
		} else if (row.inline_op == 11) {
			if (node->live_elem_refs) { return nullptr; }
			if (ints && !node->ints().empty() && (row.valid_kinds & k_builtin_lands_int)) {   // of the kind its site predicts, or of either where it predicts none
				bits = node->ints().back();
				node->ints().pop_back();
				word = vm->word_of_kind_[script_value::TYPEID_INT];
			} else if (floats && !node->floats().empty() && (row.valid_kinds & k_builtin_lands_float)) {
				bits = std::bit_cast<int64_t>(node->floats().back());
				node->floats().pop_back();
				word = vm->word_of_kind_[script_value::TYPEID_FLOAT];
			} else {
				return !ints && !floats && vm->reg_pop_element(*f, site, array) ? call + 1 : nullptr;
			}
		} else {
			if (!ints || node->ints().empty() || !(row.valid_kinds & k_builtin_lands_int)) { return nullptr; }
			bits = node->ints().back();
			word = vm->word_of_kind_[script_value::TYPEID_INT];
		}
		let_position_go(slots, f, site.recv_reg);
		if (site.ret_dst != k_reg_none) {
			let_go(slots[site.ret_dst]);
			slots[site.ret_dst].unchecked_land_word(bits, word);
		}
		return call + 1;
	}
	// Any other, called where the registry keeps it. The word to go on at; nullptr: L_step_ran's
	static JAI_NOINLINE const reg_insn* method_ran(const reg_insn* call, vm_backend* vm, vm_backend::frame* f) {
		f->reg_pc = static_cast<uint32_t>(call - f->reg->code.data());
		if (vm->exec_reg_call_builtin_slow(*f, f->reg, call->bx(), call->a()) == op_status::failed) [[unlikely]] {
			f->reg_pc = reg_chunk::k_step_failed;
			return nullptr;
		}
		if (!f->reg) [[unlikely]] {
			vm->reg_trampoline_ = !vm->is_unwinding_;
			return nullptr;
		}
		const size_t need = f->window_base + f->reg->frame_size;
		if (vm->stack_.size() > need) [[unlikely]] { vm->stack_.truncate(need); }
		vm->stack_.fill_zero_short_to(need);
		return went_on(call + 1, vm, f);
	}
	// Lent: the receiver is read where the RECV ahead of the call finds it
	template <bool Lent>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* method_called(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const call = Lent ? pc + 1 : pc;
		const reg_builtin_site& site = f->reg->builtin_sites[call->bx()];
		const reg_builtin_runtime& row = f->reg->builtin_runtime[call->bx()];
		const script_value* on = &slots[site.recv_reg];
		if constexpr (Lent) {
			on = pc->c() & k_recv_field ? vm->frame_this_field(*f, pc->b() + 1u) : reg_detail::quiet_referent(slots[pc->b()]);
			if (!on) { return pc; }
		}
		const size_t kind = on->raw_storage_index();
		const uint8_t op = row.inline_op;
		if (((op == 9 || op == 10) && kind == script_value::TYPEID_MAP && (row.valid_kinds & 4u)) ||
		    ((op == 14 || op == 11 || op == 15) && kind == script_value::TYPEID_ARRAY && (row.valid_kinds & 2u))) {
			const uint8_t to = site.ret_dst;
			if (position_goes_quietly(slots, f, site.recv_reg) &&
			    (to == k_reg_none || (to == site.recv_reg ? goes_quietly(slots[to]) : vm_backend::value_stack::dtor_elidable(slots[to])))) {
				if (const reg_insn* const next = kind == script_value::TYPEID_MAP ? map_asked(call, *on, site, row, slots, vm, f) : array_asked(call, *on, site, row, slots, vm, f)) {
					pc = next;
					JAI_NEXT_WORD;
				}
			}
		}
		const size_t proven = row.receiver_rule == 1 ? script_value::TYPEID_STRING : row.receiver_rule == 2 ? script_value::TYPEID_ARRAY : row.receiver_rule == 3 ? script_value::TYPEID_MAP : SIZE_MAX;
		if ((op != 0 && op != 14 && op != 18) || kind != proven || vm->parallel_worker_ || vm->reference_mode_) { return pc; }
		if constexpr (Lent) { script_value::unchecked_share_over_trivial(&slots[site.recv_reg], *on); }   // the fetch the first word stands for
		if (!(pc = method_ran(call, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	// push(v) and pop() of a list of numbers read where it lives, with room for what is pushed: nothing is called. Anything else is method_called's
	template <bool Lent>
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* number_list_asked(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const reg_insn* const call = Lent ? pc + 1 : pc;
		const reg_builtin_site& site = f->reg->builtin_sites[call->bx()];
		const reg_builtin_runtime& row = f->reg->builtin_runtime[call->bx()];
		const script_value* const on = !Lent ? &slots[site.recv_reg] : pc->c() & k_recv_field ? vm->frame_this_field(*f, pc->b() + 1u) : reg_detail::quiet_referent(slots[pc->b()]);
		const uint8_t to = site.ret_dst;
		if (!on || on->raw_storage_index() != script_value::TYPEID_ARRAY || (!Lent && at_position(f, site.recv_reg)) || (to != k_reg_none && !vm_backend::value_stack::dtor_elidable(slots[to]))) { JAI_MUST_TAIL return method_called<Lent>(pc, slots, vm, f); }
		script_array* const node = const_cast<script_value*>(on)->unchecked_get_array_storage().get();
		if (!node) { JAI_MUST_TAIL return method_called<Lent>(pc, slots, vm, f); }
		const auto kind = node->kind();
		int64_t bits = 0;
		uint64_t word = 0;
		if (row.inline_op == 14) {
			const script_value& value = slots[call->a()];
			if (kind == script_array::kind_t::i64 && value.raw_storage_index() == script_value::TYPEID_INT && node->ints().size() != node->ints().capacity()) {
				node->ints().push_back(value.unchecked_int_payload());
			} else if (kind == script_array::kind_t::f64 && value.raw_storage_index() == script_value::TYPEID_FLOAT && node->floats().size() != node->floats().capacity()) {
				node->floats().push_back(value.unchecked_float_payload());
			} else { JAI_MUST_TAIL return method_called<Lent>(pc, slots, vm, f); }
		} else if (kind == script_array::kind_t::i64 && !node->live_elem_refs && !node->ints().empty() && (row.valid_kinds & k_builtin_lands_int)) {
			bits = node->ints().back();
			node->ints().pop_back();
			word = vm->word_of_kind_[script_value::TYPEID_INT];
		} else if (kind == script_array::kind_t::f64 && !node->live_elem_refs && !node->floats().empty() && (row.valid_kinds & k_builtin_lands_float)) {
			bits = std::bit_cast<int64_t>(node->floats().back());
			node->floats().pop_back();
			word = vm->word_of_kind_[script_value::TYPEID_FLOAT];
		} else { JAI_MUST_TAIL return method_called<Lent>(pc, slots, vm, f); }
		if (to != k_reg_none) { slots[to].unchecked_land_word(bits, word); }
		pc = call + 1;
		JAI_NEXT_WORD;
	}
	static JAI_FORCEINLINE bool asks_a_list(const reg_builtin_runtime& row) { return (row.inline_op == 14 || row.inline_op == 11) && (row.valid_kinds & 2u); }
	JAI_CHAINED(recv) {
		if (asks_a_list(f->reg->builtin_runtime[pc[1].bx()])) { JAI_MUST_TAIL return number_list_asked<true>(pc, slots, vm, f); }
		JAI_MUST_TAIL return method_called<true>(pc, slots, vm, f);
	}
	JAI_CHAINED(call_builtin) {
		if (asks_a_list(f->reg->builtin_runtime[pc->bx()])) { JAI_MUST_TAIL return number_list_asked<false>(pc, slots, vm, f); }
		JAI_MUST_TAIL return method_called<false>(pc, slots, vm, f);
	}

	// ---- A range-for's step over an array, and what stands past the registers
	JAI_CHAINED(iter_step) {
		vm_backend::iter_state& state = vm->iter_states_.back();
		if (state.is_string || !state.cursor_table || pc[1].op() != reg_op::r_jfalse_v) {
			if (state.is_map && state.key_decl) { JAI_MUST_TAIL return iter_map_step(pc, slots, vm, f); }
			return pc;
		}
		if (state.index >= state.cursor_table->size_inline()) {
			vm->cells_counters_.iter_cursor_rows += !state.value_binds;
			pc += 2 + pc[1].sbx();
			JAI_NEXT_WORD;
		}
		if (vm->budget_tick_ >= 1023 || !vm->reg_iter_array(*f, state, f->code->iter_protos[f->code->code[f->reg->source_ips[pc - f->reg->code.data()]].a])) { return pc; }
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(loop_enter) {
		for (size_t h = f->reg->held_base, end = h + f->reg->held_from.size(); h != end; ++h) { land(slots[h], 0, vm->word_of_kind_[script_value::TYPEID_INT]); }
		++pc;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* switch_named(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {   // cases that name constants, or a table not yet built
		const script_value& subject = slots[pc->a()];
		const chunk::switch_table& source = f->code->switch_tables[pc->bx()];
		const size_t kind = subject.raw_storage_index();
		if ((kind != script_value::TYPEID_INT && kind != script_value::TYPEID_CHAR) || !vm->switch_table_ready(*f, source)) { return pc; }
		const uint32_t at = vm_backend::switch_case_of(source, kind == script_value::TYPEID_INT ? subject.unchecked_int_payload() : static_cast<script_int>(static_cast<unsigned char>(subject.unchecked_as_char())));
		const reg_switch_table& table = f->reg->switch_tables[pc->bx()];
		pc += 1 + (at != k_invalid_u32 ? table.targets[at] : table.default_rel);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(switch_i) {
		const script_value& subject = slots[pc->a()];
		const chunk::switch_table& source = f->code->switch_tables[pc->bx()];
		if (subject.raw_storage_index() != script_value::TYPEID_INT || !source.usable || !source.constant_keys || vm->parallel_worker_ || vm->has_custom_binary_ops_) { JAI_MUST_TAIL return switch_named(pc, slots, vm, f); }
		const uint32_t at = vm_backend::switch_case_of(source, subject.unchecked_int_payload());
		const reg_switch_table& table = f->reg->switch_tables[pc->bx()];
		pc += 1 + (at != k_invalid_u32 ? table.targets[at] : table.default_rel);
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(far_get) {
		const script_value& from = slots[-static_cast<std::ptrdiff_t>(pc[1].raw & k_far_distance)];
		script_value& to = slots[pc->a()];
		if (const uint8_t kind = pc->b()) {
			if (from.raw_storage_index() != kind) [[unlikely]] { return pc; }
			to.unchecked_land_word(from.unchecked_payload_bits(), vm->word_of_kind_[kind]);
		} else {
			if (!script_value::unchecked_shares_in_line(from.raw_storage_index()) || from.raw_storage_index() == script_value::TYPEID_REFERENCE) { return pc; }
			script_value::unchecked_share_over_trivial(&to, from);
		}
		pc += 2;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(far_put) {
		script_value& to = slots[-static_cast<std::ptrdiff_t>(pc[1].raw & k_far_distance)];
		if (!vm_backend::value_stack::dtor_elidable(to)) [[unlikely]] { return pc; }
		to.unchecked_land_word(slots[pc->a()].unchecked_payload_bits(), vm->word_of_kind_[pc->b()]);
		pc += 2;
		JAI_NEXT_WORD;
	}

	// ---- What a reference names, read by its value
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* deref_named(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		const uint8_t a = pc->a(), b = pc->b();
		script_value& ref = slots[b];
		const bool leaves = at_position(f, b);
		if (const script_value* const quiet = reg_detail::quiet_referent(ref)) {
			if (!leaves && b != a && pc[1].raw == reg_insn::abc(reg_op::r_load_null, a).raw && vm_backend::value_stack::dtor_elidable(slots[a])) {   // read for what the read may run, which is nothing
				slots[a].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				pc += 2;
				JAI_NEXT_WORD;
			}
			if (quiet->trivially_copies()) {
				const int64_t bits = quiet->unchecked_payload_bits();
				const uint64_t word = quiet->header_word();
				if ((b != a && !vm_backend::value_stack::dtor_elidable(slots[a])) || ((leaves || b == a) && !given_up(ref))) { return pc; }
				land(slots[a], bits, word);
				++pc;
				JAI_NEXT_WORD;
			}
			if (b == a || !vm_backend::value_stack::dtor_elidable(slots[a]) || !script_value::unchecked_shares_in_line(quiet->raw_storage_index()) || (leaves && !goes_quietly(ref))) { return pc; }
			if (!leaves) {
				if (const reg_insn* const next = used_in_place(*quiet, a, pc + 1, slots, vm, f)) {
					pc = next;
					JAI_NEXT_WORD;
				}
			}
			script_value::unchecked_share_over_trivial(&slots[a], *quiet);
			if (leaves) { let_go(ref); }
			++pc;
			JAI_NEXT_WORD;
		}
		if (b == a || leaves || pc[1].op() == reg_op::r_field_get_ic || !vm_backend::value_stack::dtor_elidable(slots[a]) || !reg_detail::load_referent(slots[a], ref, vm->engine_, vm->word_of_kind_)) { return pc; }
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(deref_v) {
		const uint8_t a = pc->a(), b = pc->b();
		const script_value& held = slots[b];
		if (held.raw_storage_index() == script_value::TYPEID_REFERENCE) { JAI_MUST_TAIL return deref_named(pc, slots, vm, f); }
		if (!held.trivially_copies() || !vm_backend::value_stack::dtor_elidable(slots[a])) { return pc; }
		slots[a].assign_trivial(held);
		++pc;
		JAI_NEXT_WORD;
	}

	// ---- An own field's ++ and op=, a local's op=, over numbers
	JAI_CHAINED(this_step) {
		script_value* const cell = vm->frame_this_field(*f, pc->b() + 1u);
		if (!cell || cell->header_word() != vm->word_of_kind_[script_value::TYPEID_INT]) [[unlikely]] { return pc; }
		const script_int old = cell->unchecked_int_payload();
		script_int stepped = 0;
		if (!((pc->c() & k_step_up) ? ints::try_add(old, 1, stepped) : ints::try_sub(old, 1, stepped))) [[unlikely]] { return pc; }
		cell->unchecked_set_payload_bits(stepped);
		const uint8_t a = pc->a();
		if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { pc += 2; }
		else {
			slots[a].unchecked_land_word((pc->c() & k_step_old) ? old : stepped, cell->header_word());
			++pc;
		}
		JAI_NEXT_WORD;
	}
	static JAI_FORCEINLINE const reg_insn* compound_onto(script_value* cell, const reg_insn* pc, script_value* slots, const vm_backend* vm) {
		const uint8_t a = pc->a();
		if (!cell || !reg_detail::compound_number(*cell, slots[a], pc->c(), vm->word_of_kind_[script_value::TYPEID_INT], vm->any_int_word_)) [[unlikely]] { return nullptr; }
		if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { return pc + 2; }
		slots[a].assign_trivial(*cell);
		return pc + 1;
	}
	static JAI_FORCEINLINE const reg_insn* text_onto(const script_value* cell, const reg_insn* pc, script_value* slots, vm_backend* vm, const vm_backend::frame* f) {
		return pc->c() == compound_plus && popped_next(pc, pc->a()) && !(f->reg->word_notes[pc - f->reg->code.data()] & k_note_copied) && vm->reg_text_added(cell, slots[pc->a()]) ? pc + 2 : nullptr;
	}
	JAI_CHAINED(this_compound) {
		script_value* const cell = vm->frame_this_field(*f, pc->b() + 1u);
		const reg_insn* next = compound_onto(cell, pc, slots, vm);
		if (!next && !(next = text_onto(cell, pc, slots, vm, f))) { return pc; }
		pc = next;
		JAI_NEXT_WORD;
	}
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* compound_named(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) {
		script_value* cell = &slots[pc->b()];
		const bool named = cell->raw_storage_index() == script_value::TYPEID_REFERENCE;
		if (named) { cell = named_by_slot(pc, pc->b(), slots, vm, f); }
		const reg_insn* next = named ? compound_onto(cell, pc, slots, vm) : nullptr;
		if (!next && !(next = text_onto(cell, pc, slots, vm, f))) {
			if (!named) { return pc; }   // a text's own row
			JAI_MUST_TAIL return write_any(pc, slots, vm, f);
		}
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(slot_compound) {
		const reg_insn* const next = compound_onto(&slots[pc->b()], pc, slots, vm);
		if (!next) { JAI_MUST_TAIL return compound_named(pc, slots, vm, f); }
		pc = next;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(place_arg) {
		const reg_place_arg& row = f->reg->place_args[pc->bx()];
		const int64_t place = vm->reg_argument_place(*f, row, slots[row.local], f->window_base + pc->a());
		if (!place) [[unlikely]] { return pc; }
		slots[pc->a()].unchecked_land_word(place, row.placed);
		++pc;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(value_leave) {
		vm->value_locals_leave(*f);
		if (!(pc = went_on(pc + 1, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}
	JAI_CHAINED(elem_put) {
		const reg_insn* const next = vm->reg_elem_put(*f, pc, slots);
		if (next == pc) [[unlikely]] {
			f->reg_pc = reg_chunk::k_step_failed;
			return nullptr;
		}
		if (!(pc = kept_on(next ? next : pc + 2, vm, f))) { return pc; }
		slots = vm->stack_.data() + f->window_base;
		JAI_NEXT_WORD;
	}

#define JAI_CHAINED_PAIR(FIRST, SECOND, AT) \
	JAI_CHAINED(FIRST##_##SECOND##_##AT) { \
		constexpr bool ahead = #AT[0] == 'b', rounds = #SECOND[0] == 'n'; \
		const uint64_t hdr = vm->word_of_kind_[script_value::TYPEID_FLOAT]; \
		const script_float made = FIRST(float_at(slots, pc->b()), float_at(slots, pc->c())); \
		land(slots[pc->a()], std::bit_cast<int64_t>(made), hdr); \
		const script_float other = rounds ? made : float_at(slots, ahead ? pc[1].c() : pc[1].b()); \
		land(slots[pc[1].a()], std::bit_cast<int64_t>(ahead ? SECOND(made, other) : SECOND(other, made)), hdr); \
		pc += 2; \
		JAI_NEXT_WORD; \
	}
	JAI_FLOAT_PAIRS(JAI_CHAINED_PAIR)
#define JAI_CHAINED_MATH(NAME, WORDS) \
	static JAI_NOINLINE JAI_SAVES_NOTHING const reg_insn* chained_##NAME##_called(const reg_insn* pc, script_value* slots, vm_backend* vm, vm_backend::frame* f) { NAME##_called(pc, slots, vm->word_of_kind_, nullptr); pc += (WORDS); JAI_NEXT_WORD; } \
	JAI_CHAINED(NAME) { if (!NAME##_here(pc, slots, vm->word_of_kind_, nullptr)) { JAI_MUST_TAIL return chained_##NAME##_called(pc, slots, vm, f); } pc += (WORDS); JAI_NEXT_WORD; }
	JAI_CHAINED_MATH(math_f, 1)
	JAI_CHAINED_MATH(math_many, 2)
#endif
};
#ifdef JAI_MUST_TAIL
constexpr typed_words::word_table typed_words::chain = [] {
	word_table result{};
	for (word_fn& row : result.of) { row = &stop; }
#define JAI_ROW(NAME) result.of[static_cast<size_t>(reg_op::r_##NAME)] = chained_##NAME;
	JAI_CHAINED_WORDS(JAI_ROW, JAI_ROW)
#undef JAI_ROW
#define JAI_ROW(FIRST, SECOND, AT) result.of[static_cast<size_t>(reg_op::r_##FIRST##_##SECOND##_##AT)] = &chained_##FIRST##_##SECOND##_##AT;
	JAI_FLOAT_PAIRS(JAI_ROW)
#undef JAI_ROW
	return result;
}();
#endif

// The entry's words from where its frame stands; what a chained step left, at `left` or where it named the loop's word; or what the exception being
// handled ends or a handler of the script's takes
JAI_NOINLINE op_status vm_backend::run_reg_callback_entry(frame& entry, size_t records_base, callback_from from, const reg_insn* left) {
	frame* fp = &entry;
	detail::host_time_pause host_paused(*limits_, *this);
	dispatch_ctx ctx{ &fp, records_base };
#if defined(__wasm__)
	volatile bool direct = true;   // LLVM's wasm backend emits an invalid br_table when the first run, threaded out of the loop, unwinds into its catch
	volatile callback_from next = from;
#else
	bool direct = true;
	callback_from next = from;
#endif
	for (;;) {
		const callback_from entered = next;
		next = callback_from::start;
		try {
			switch (entered) {
				case callback_from::start: break;
				case callback_from::throwing: entry.plain_exit = 0; throw;
				case callback_from::step:
					fp = frames_.back();
					entry.plain_exit = 0;
					if (left) { fp->reg_pc = static_cast<uint32_t>(left - fp->reg->code.data()); }
					else if (!reg_trampoline_ && (is_unwinding_ || fp->reg_pc == reg_chunk::k_step_failed)) {   // as run_reg_loop's L_step_ran
						if (is_unwinding_ ? !handle_throw_unwind(fp, records_base) : !handle_op_error(fp, records_base)) { return is_unwinding_ ? op_status{} : op_status::failed; }
						direct = false;
					}
					direct = direct && !reg_trampoline_ && !debug_hook_;
			}
			reg_trampoline_ = false;
			const op_status status = direct ? run_reg_loop<false>(ctx) : run_dispatch(fp, records_base);
			call_gate_ = 0;   // a loop above takes its own
			if (status == op_status::failed) [[unlikely]] { return status; }
			if (!reg_trampoline_) [[likely]] {
				return status;
			}
			direct = false;
		} catch (const script_exception& e) {
			if (!run_caught(fp, records_base, e)) { return {}; }
			direct = false;
		} catch (const std::exception& e) {
			if (!run_caught_native(fp, records_base, e)) { return {}; }
			direct = false;
		} catch (...) {
			run_escaping(fp, records_base);
			throw;
		}
	}
}

JAI_NOINLINE checked_result<script_value> vm_backend::finish_callback(call_record& rec, op_status status) {
	if (status == op_status::failed) [[unlikely]] {
		if (!trace_captured_) { capture_stack_trace(); }
		error_propagator failure = pending_error_;
		leave_entry(rec);
		return failure;
	}
	script_value result = has_return_value_ ? std::move(*return_value_) : make_null();
	leave_entry(rec);
	return result;
}

// A callback's frame, pushed: its words by themselves as far as they go (most callbacks return there), a loop of its own for the rest
JAI_FORCEINLINE checked_result<script_value> vm_backend::run_callback(call_record& rec) {
	frame& f = rec.f;
	const size_t at = call_records_top_ - 1;
	op_status status;
	try {
#ifdef JAI_MUST_TAIL
		if (f.plain_exit == k_callback_exit) {
			const reg_insn* const left = typed_words::chain.of[f.reg->code[f.reg_pc].raw & 0xFFu](f.reg->code.data() + f.reg_pc, stack_.data() + f.window_base, this, &f);
			if (left == &typed_words::callback_left) [[likely]] { return take_callback_result(rec); }
			status = run_reg_callback_entry(f, at + 1, callback_from::step, left);
		} else
#endif
		{ status = run_reg_callback_entry(f, at + 1, callback_from::start); }
	} catch (...) {
		if (call_records_top_ <= at) { throw; }
		try { status = run_reg_callback_entry(f, at + 1, callback_from::throwing); } catch (...) {
			if (call_records_top_ > at) { leave_entry(*call_records_[at]); }
			throw;
		}
	}
	return finish_callback(*call_records_[at], status);
}
JAI_NOINLINE checked_result<script_value> vm_backend::run_entered() { return run_callback(*call_records_[call_records_top_ - 1]); }

// The call after one that ran by its words alone: its frame still stands on its record as that call left it, no other push having written there
JAI_FORCEINLINE bool vm_backend::callback_stands(const builtin_callee& callee, const call_record& rec) const noexcept {
	const frame& f = rec.f;
	return f.plain_exit == k_callback_exit && f.code == callee.code && f.captures == callee.function->captures_ptr() && f.stack_base == stack_.size() && rec.caller == frames_.back() &&
	       rec.lean_shape == f.code->entry_plan.serial && f.pending_base == pending_callees_.size() && callee.definitions == *definition_epoch_ && !limits_->host_since && !is_unwinding_ &&
	       !has_return_value_ && !debug_hook_ && current_call_depth_ < limits_->vm_depth_gate && budget_tick_ < 1023 && !call_memory_tripped() && !pending_site_ctx_.site;
}

// One call of a builtin's callback: an ordinary call by the function's plan from the frame that called the builtin, its arguments copied to where
// the callee's slots stand. The first makes the frame; each one after it writes what a call uses up
checked_result<script_value> vm_backend::call_back(builtin_callee& callee, const callback_arguments& args) {
	const size_t at = call_records_top_;
	call_record* const rec = static_cast<call_record*>(callee.entered);
	if (!rec || at >= call_records_.size() || call_records_[at].get() != rec || !callback_stands(callee, *rec)) { return call_back_afresh(callee, args); }
	const chunk& body = *static_cast<const chunk*>(callee.code);
	const script_defined_function& function = *callee.function;
	frame& f = rec->f;
	const reg_chunk* const form = f.reg;
	const size_t base = f.stack_base;
	if (!bind_callback_arguments(function, body, args, base)) [[unlikely]] { return call_function_value(this, callee, args); }
	++cells_counters_.planned_callbacks;
	++budget_tick_;
	++current_call_depth_;
	call_records_top_ = at + 1;
	f.standing = {};
	f.window_live = form->frame_slots;
	f.operand_base = form->operand_base;
	f.return_type = rec->return_type;
	f.return_conv_class = rec->return_conv_class;
	f.this_inst = nullptr;
	enter_unit(f.unit);
	frames_.push_back(&f);
	stack_.count = base + args.count;
	stack_.fill_zero_short_to(base + form->frame_size);
	if (const chunk::function_plan& plan = body.entry_plan; plan.capture_count) {
		bind_reg_captures(f, function, form, base, plan.capture_first, plan.capture_count);
	} else {
		f.ip = 0;
		f.reg_pc = 0;
	}
	return run_callback(*rec);
}

vm_backend::host_entry vm_backend::enter_from_host(const script_defined_function& function, const callback_arguments& args) {
	if (reference_mode_ || parallel_worker_ || debug_hook_ || reflected_ || is_unwinding_ || has_return_value_ || limits_->cleanup_depth != 0 || !enters_by_plan(function)) { return host_entry::general; }
	chunk* body = static_cast<chunk*>(function.backend_body_cache.get());
	if (!body || body->outdated) [[unlikely]] { body = body_chunk_of(function).get(); }   // kept by the function
	if (body->needs_frame_env || !code_answers_access(*body, function)) { return host_entry::general; }
	if (!body->entry_plan.built) [[unlikely]] { plan_function_entry(function, *body); }
	const chunk::function_plan& plan = body->entry_plan;
	if (!plan.built || plan.table.argc != args.count || plan.table.follows_argument || plan.parameters != function.shared_parameters.get() ||
	    plan.return_type != function.return_type.get() || !enters_in_registers(*body) || detail::native_stack_low()) {
		return host_entry::general;
	}
	if (current_call_depth_ >= limits_->vm_depth_gate) {   // a fresh entry's first call
		if (auto blocked = pass_depth_gate()) [[unlikely]] {
			pending_error_ = *blocked;
			return host_entry::refused;
		}
	}
	if ((budget_tick_ >= 1023 || call_memory_tripped()) && execution_limit_exhausted_slow()) [[unlikely]] {
		pending_error_ = execution_limit_failure();
		return host_entry::refused;
	}
	const size_t base = stack_.size();
	if (!bind_callback_arguments(function, *body, args, base)) [[unlikely]] { return host_entry::general; }
	if (call_records_top_ == call_records_.size()) [[unlikely]] { call_records_.push_back(std::make_unique<call_record>()); }
	pending_site_ctx_ = pending_call_site{};
	++cells_counters_.planned_host_calls;
	call_record& rec = push_reg_function_frame(frames_.empty() ? host_frame_ : *frames_.back(), function, body, nullptr, base, base, args.count);
	become_entry(rec);
	rec.f.operand_base = rec.f.reg->operand_base;
	rec.f.plain_exit = rec.env_untouched && !limits_->host_since ? k_callback_exit : 0;
	return host_entry::entered;
}

checked_result<script_value> vm_backend::call_from_host(const script_callable& payload, script_value* args, size_t count) {
	if (payload.kind == script_callable::kind_type::function && count <= chunk::plan_table::k_parameters && !switch_to_) {
		detail::release_sync release_first(engine_);
		script_value* at[chunk::plan_table::k_parameters];
		for (size_t i = 0; i < count; ++i) { at[i] = args + i; }
		switch (enter_from_host(*payload.fn, {at, count})) {
			case host_entry::entered: return run_callback(*call_records_[call_records_top_ - 1]);
			case host_entry::refused: return pending_error_;
			case host_entry::general: break;
		}
	}
	return execution_backend::call_from_host(payload, args, count);
}

// what the plan does not take goes by the function value
JAI_NOINLINE checked_result<script_value> vm_backend::call_back_afresh(builtin_callee& callee, const callback_arguments& args) {
	callee.entered = nullptr;
	if (callee.definitions != *definition_epoch_ || (callee.code && !static_cast<const chunk*>(callee.code)->entry_plan.built)) [[unlikely]] { find_callee(callee, args.count); }
	chunk* const body = static_cast<chunk*>(callee.code);
	if (!body || is_unwinding_ || has_return_value_ || current_call_depth_ >= limits_->vm_depth_gate || debug_hook_) [[unlikely]] {   // a step over compares depths, so a session's callbacks all go one way
		return call_function_value(this, callee, args);
	}
	const script_defined_function& function = *callee.function;
	if (call_records_top_ == call_records_.size()) [[unlikely]] { call_records_.push_back(std::make_unique<call_record>()); }
	if ((budget_tick_ >= 1023 || call_memory_tripped()) && execution_limit_exhausted_slow()) [[unlikely]] { return execution_limit_failure(); }
	if (pending_site_ctx_.site) [[unlikely]] { pending_site_ctx_ = pending_call_site{}; }   // the builtin's call site, which is not its callback's
	const size_t base = stack_.size();
	if (!bind_callback_arguments(function, *body, args, base)) [[unlikely]] { return call_function_value(this, callee, args); }
	++cells_counters_.planned_callbacks;
	const size_t at = call_records_top_;
	frame& caller = *frames_.back();
	if (enters_in_registers(*body)) [[likely]] {
		call_record& rec = push_reg_function_frame(caller, function, body, nullptr, base, base, args.count);
		become_entry(rec);
		rec.f.operand_base = rec.f.reg->operand_base;
		rec.f.plain_exit = rec.env_untouched && !limits_->host_since ? k_callback_exit : 0;
		if (rec.f.plain_exit && !function.captures_this) { callee.entered = &rec; }
		return run_callback(rec);
	}
	op_status status;
	try {
		status = run_stack_callback(caller, function, body, base, args.count);
	} catch (...) {
		if (call_records_top_ > at) { leave_entry(*call_records_[at]); }
		throw;
	}
	return finish_callback(*call_records_[at], status);
}

// A hot body: watched, and translated again over what it held

namespace reg_detail {
	// the words of a loop, its instructions head to back, that take values of no proven kind: none where the checker has a type for each of its values
	static uint32_t general_words(const reg_chunk& form, uint32_t head, uint32_t back) noexcept {
		const std::vector<uint8_t>& kinds = form.source->static_kinds;
		const auto begin = kinds.begin() + std::min<size_t>(head, kinds.size()), end = kinds.begin() + std::min<size_t>(size_t{back} + 1, kinds.size());
		if (std::find(begin, end, static_kind_mixed) == end) { return 0; }
		uint32_t result = 0;
		for (uint32_t w = 0; w < form.body_words; w += reg_op_two_words(form.code[w].op()) ? 2 : 1) {
			if (form.source_ips[w] < head || form.source_ips[w] > back) { continue; }
			switch (form.code[w].op()) {
			case reg_op::r_add_vv: case reg_op::r_sub_vv: case reg_op::r_mul_vv: case reg_op::r_div_vv: case reg_op::r_add_vk: case reg_op::r_sub_vk: case reg_op::r_bin_vv:
			case reg_op::r_cmp_jmp_vv: case reg_op::r_store_v: case reg_op::r_step_v: case reg_op::r_slot_compound: case reg_op::r_arr_get_v: case reg_op::r_scalar_v:
				++result;
				break;
			case reg_op::r_cmp_val:
				if ((form.code[w + 1].raw >> 8 & 0xFFu) == k_cmp_kind_any) { ++result; }
				break;
			case reg_op::r_ref_store:
				if (form.code[w].c() == compound_slash + 1) { ++result; }
				break;
			default:
				break;
			}
		}
		return result;
	}

	// pc is where the instruction ip begins, or past the LOOP_ENTER a loop's own way back steps over
	static bool begins_at(const reg_chunk& form, uint32_t ip, uint32_t pc) noexcept {
		const uint32_t first = form.pc_of_ip[ip];
		return first == pc || (first + 1 == pc && form.code[first].op() == reg_op::r_loop_enter);
	}

	// The first instruction from `from` on that begins at the word pc with no operand waiting. Several may: the probe of a known callee has no word,
	// and the general form's call takes what it left
	static uint32_t instruction_at(const reg_chunk& form, const chunk& body, uint32_t pc, uint32_t from) {
		const std::vector<int32_t> depths = operand_depths(body);
		for (uint32_t ip = from; ip < form.pc_of_ip.size() && ip < depths.size(); ++ip) { if (depths[ip] == 0 && begins_at(form, ip, pc)) { return ip; } }
		return k_invalid_u32;
	}

	static bool watchable(const chunk& body, uint32_t limit) noexcept {
		return body.is_function_body && body.region_parameters && body.code.size() <= limit && body.yield_sites.empty() && !body.needs_frame_env && !body.shares_cells &&
		       std::none_of(body.code.begin(), body.code.end(), [](const vm_instruction& ins) {
			switch (ins.op) {
			case opcode::op_yield: case opcode::op_bind_captures: case opcode::op_ctor_scope: case opcode::op_ctor_base: case opcode::op_ctor_done: case opcode::op_ctor_again: case opcode::op_ctor_literals:
			case opcode::op_ctor_delegate: case opcode::op_field_init:
				return true;
			default:
				return false;
			}
		});
	}
} // namespace reg_detail

uint8_t vm_backend::kinds_held(const script_value& v) const noexcept {
	const uint64_t held = v.header_word();
	const size_t kind = v.raw_storage_index();
	uint8_t bit = reg_observation::other;
	switch (kind) {
	case script_value::TYPEID_INT: bit = reg_observation::an_int; break;
	case script_value::TYPEID_FLOAT: bit = reg_observation::a_float; break;
	case script_value::TYPEID_BOOL: bit = reg_observation::a_bool; break;
	case script_value::TYPEID_CHAR: bit = reg_observation::a_char; break;
	default: return bit;
	}
	if (held == word_of_kind_[kind]) { return bit; }
	return held == kind || held == (word_of_kind_[k_var_stamp] ^ kind) ? static_cast<uint8_t>(bit | reg_observation::loose) : uint8_t{reg_observation::other};   // an enum's value, a sized int
}

JAI_NOINLINE void vm_backend::note_seen(const reg_chunk& rc, const reg_extended_op& x, const script_value& held) const noexcept {
	if (parallel_worker_) { return; }
	uint8_t& row = rc.watched->left[x.payload];
	if (!x.aux) { row |= kinds_held(held); return; }
	const script_value* const container = held.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(held) : &held;
	const script_array* const elements = container ? reg_detail::read_array(container) : nullptr;
	if (!elements || (elements->kind() != script_array::kind_t::hetero && elements->kind() != script_array::kind_t::i64 && elements->kind() != script_array::kind_t::f64)) {
		row |= reg_observation::loose;
	}
}

#ifndef NDEBUG
bool vm_backend::observed_slots_stand(const frame& f) const noexcept {
	return std::none_of(f.reg->observed_slots.begin(), f.reg->observed_slots.end(), [&](uint8_t slot) {
		return stack_.slots[f.window_base + slot].header_word() == (word_of_kind_[k_var_stamp] ^ f.reg->slot_storage(slot));
	});
}
#endif

bool vm_backend::holds_observed(const frame& f, const script_value& slot) const noexcept {
	if (!f.reg || !f.reg->observed()) { return false; }
	const script_value* const slots = stack_.slots + f.window_base;
	return std::any_of(f.reg->observed_slots.begin(), f.reg->observed_slots.end(), [&](uint8_t held) { return slots + held == &slot; });
}

uint8_t vm_backend::observed_storage(const frame& f, size_t slot) const noexcept {
	if (!f.reg || !f.reg->observed()) { return script_value::TYPEID_NULL; }
	const auto& held = f.reg->observed_slots;
	const size_t raw = slot - f.standing.far_slots;
	return std::find(held.begin(), held.end(), raw) == held.end() ? static_cast<uint8_t>(script_value::TYPEID_NULL) : f.reg->slot_storage(static_cast<uint8_t>(raw));
}

// An activation left the observed form it ran, or could not enter it: a body that keeps doing so goes back to its general form
void vm_backend::observed_form_left(frame& f, const reg_chunk& form) noexcept {
	++cells_counters_.observed_leaves;
	chunk& body = *f.code;
	if (body.reg_body.get() != &form || parallel_worker_ || (engine_ && engine_->parallel_region_active())) { return; }
	if (++body.reg_body->leaves >= k_observed_leaves) { install_form(body, body.general_reg()); }
}

// A range's step the source op took (a string's, a map's) and its poll: its branch is still ahead, so the next run enters what this finds
JAI_NOINLINE void vm_backend::range_polled(frame& f, uint32_t step_ip) {
	const size_t ahead = std::exchange(f.ip, step_ip);
	observe_loop(f, k_invalid_u32);
	f.ip = ahead;
}

// f.ip is the back edge, or the range's step, and pc the word the frame goes on at in its form; none: the frame stays in the form it is in
JAI_NOINLINE bool vm_backend::observe_loop(frame& f, uint32_t pc) {
	const bool at_once = loop_tier_ == detail::engine_access::loops::watched;
	vary_next_poll();
	if (parallel_worker_ || debug_hook_ || reference_mode_ || !engine_ || engine_->parallel_region_active() || f.reg->observed()) { return false; }
	chunk& body = *f.code;
	const std::shared_ptr<reg_chunk> general = body.general_reg();
	if (general.get() != (f.reg->general ? f.reg->general : f.reg)) { return false; }   // compiled again since
	const vm_instruction& edge = body.code[f.ip];
	uint32_t head = 0, back = 0;
	if (edge.op == opcode::op_loop_back) { head = edge.a; back = static_cast<uint32_t>(f.ip); }
	else if (edge.op == opcode::op_iter_next && f.ip + 1 < body.code.size() && body.code[f.ip + 1].op == opcode::op_jump_if_false) { head = static_cast<uint32_t>(f.ip); back = body.code[f.ip + 1].a; }
	else { return false; }

	const bool current = body.reg_body.get() == f.reg, watching = current && f.reg->watched;
	if (current) {
		if (!watching) {
			if (general->watches >= k_watches) { return false; }
			if (general->polls++ == 0) { general->general_words = reg_detail::general_words(*general, 0, static_cast<uint32_t>(body.code.size())); }
		}
		const uint64_t price = (uint64_t{body.code.size()} * k_words_that_pay) << (3 * general->watches);
		const auto paid = [&](uint32_t words) { return words != 0 && (watching || at_once || uint64_t{general->polls} * 1024 * words >= price); };
		if (!paid(general->general_words)) { return false; }
		const uint32_t words = reg_detail::general_words(*general, head, back);
		if (words == 0) { general->polls = 0; }
		if (!paid(words)) { return false; }
		if (!watching && !reg_detail::watchable(body, k_observed_body_limit)) { general->watches = k_watches; return false; }
	}
	const uint32_t ip = pc == k_invalid_u32 ? head : reg_detail::instruction_at(*f.reg, body, pc, head);
	if (ip == k_invalid_u32) { return false; }

	if (current && !watching) {
		general->polls = 0;
		++general->watches;
		const reg_translation t = register_form(body, *body.region_parameters, false, reg_form::watching, nullptr);
		if (!t.code) { general->watches = k_watches; return false; }
		t.code->general = general.get();
		t.code->watched = std::make_shared<reg_observation>();
		t.code->watched->left.assign(body.code.size() + body.region_parameters->size(), 0);
		if (body.reg_forms.empty()) { body.reg_forms.push_back(general); }
		body.reg_forms.push_back(t.code);
		install_form(body, t.code);
	} else if (watching) {
		reg_observation seen = *f.reg->watched;
		seen.held.assign(body.local_count, 0);
		for (size_t s = 0; s < seen.held.size(); ++s) { if (reg_detail::slot_lives(body, s, ip)) { seen.held[s] = kinds_held(stack_[f.slots_at() + s]); } }
		const vm_compiler::code_scope runs_in(compiler_, environment_->is_program_scope() ? environment_.get() : nullptr);
		const reg_translation t = register_form(body, *body.region_parameters, true, reg_form::observed, &seen);
		if (t.code && reg_detail::general_words(*t.code, head, back) < reg_detail::general_words(*general, head, back)) {
			t.code->general = general.get();
			body.reg_forms.push_back(t.code);
			observed_forms_ = true;
			++cells_counters_.observed_forms;
			install_form(body, t.code);
			if (const auto& sink = engine_->disassembly_sink()) { sink(disassemble(*t.code, symbolizer_), std::string()); }
		} else {
			install_form(body, general);
		}
	}
	if (pc == k_invalid_u32) { return false; }
	const std::shared_ptr<reg_chunk> form = body.reg_body;
	const reg_chunk& before = *f.reg;
	const size_t edge_ip = std::exchange(f.ip, ip);
	if (!reg_slots_plain(f, *form)) {
		f.ip = edge_ip;
		if (form->observed()) { observed_form_left(f, *form); }
		return false;
	}
	reg_leave_registers(f, ip, 0);
	drop_constants(f, before);
	attach_reg_frame(f, form.get());
	if (form->observed() && f.reg) { ++cells_counters_.observed_entries; }
	return true;
}

// A debugger's hands on a variable an observed form holds by its kind: the activation goes on in the stack's form, where its call stands on a word
// that finds a frame with no registers. Any other word, and a frame on another stack, goes on over the register, which takes a value of its kind alone
void vm_backend::observed_slot_lent(frame& f, const script_value& held) noexcept {
	if (!holds_observed(f, held) || f.reg_pc >= f.reg->code.size()) { return; }
	switch (f.reg->code[f.reg_pc].op()) {
	case reg_op::r_call_direct: case reg_op::r_call_method: case reg_op::r_call_val: case reg_op::r_call_builtin: case reg_op::r_construct: case reg_op::r_extended:
		drop_registers(f, k_reg_stays);
		return;
	default:
		return;
	}
}

// A session's loop at the word pc: a frame in an observed form goes on in the stack's, from the first instruction with no operand on, and stops
// nowhere before it. What stops there reads and writes its variables as a var holds them
JAI_NOINLINE bool vm_backend::leave_for_session(frame& f, uint32_t pc) {
	const reg_chunk& form = *f.reg;
	const uint32_t ip = pc < form.pc_of_ip[0] ? 0 : pc < form.body_words ? reg_detail::instruction_at(form, *f.code, pc, 0) : k_invalid_u32;
	if (ip == k_invalid_u32) { return false; }
	reg_leave_registers(f, ip, 0);
	return true;
}

// =========================================================================
// Unified 4-Byte Register VM Dispatch Loop (Stage 1)
// =========================================================================
template <bool Hooked>
op_status vm_backend::run_reg_loop(dispatch_ctx& ctx) {
	frame* fr = *ctx.fp;
	const reg_chunk* rc = fr->reg;
	const reg_insn* code_base = rc->code.data();
	const reg_insn* pc = code_base + fr->reg_pc;
	const script_value* consts = rc->source->constants_ptr;
	script_value* slots = stack_.data() + fr->window_base;
	uint32_t operand_base = fr->operand_base = rc->operand_base;
	uint32_t pos_end = rc->frame_size;
	const uint64_t int_hdr = word_of_kind_[script_value::TYPEID_INT];
	const uint64_t float_hdr = word_of_kind_[script_value::TYPEID_FLOAT];
	const uint64_t bool_hdr = word_of_kind_[script_value::TYPEID_BOOL];
	// a var's int and float: plain numbers under the any stamp, which arithmetic reads as it reads the canonical ones
	const uint64_t any_int_hdr = any_int_word_;
	const uint64_t any_float_hdr = any_int_word_ ^ script_value::TYPEID_INT ^ script_value::TYPEID_FLOAT;

	// The locals a frame change loads. Not a lambda: what one captures by reference is given an address, and then the dispatch loads and
	// stores pc at every op
#define JAI_REG_RELOAD() \
	do { \
		fr = *ctx.fp; \
		rc = fr->reg; \
		code_base = rc->code.data(); \
		pc = code_base + fr->reg_pc; \
		assert(fr->reg_pc < rc->code.size() && "reg_loop: a frame resumed past its code"); \
		assert((fr->reg_pc == 0 || observed_slots_stand(*fr)) && "reg_loop: a frame in an observed form lost its slots' headers"); \
		consts = rc->source->constants_ptr; \
		slots = stack_.data() + fr->window_base; \
		operand_base = fr->operand_base = rc->operand_base; \
		pos_end = rc->frame_size; \
	} while (false)

	// The loop's locals over the running frame, at the word it goes on at
#define JAI_REG_FRAME(FRAME) \
	do { \
		fr = (FRAME); \
		*ctx.fp = fr; \
		rc = fr->reg; \
		code_base = rc->code.data(); \
		consts = rc->source->constants_ptr; \
		slots = stack_.data() + fr->window_base; \
		operand_base = fr->operand_base; \
		pos_end = rc->frame_size; \
	} while (false)
	// The chained words from pc on: they call and return by themselves, and the frame that runs may be another behind them, or this record again
	// for another function
#define JAI_REG_CHAIN(STEP) \
	do { \
		pc = STEP(pc, slots, this, fr); \
		if (!pc) [[unlikely]] { goto L_step_ran; } \
		fr = frames_.back(); \
		*ctx.fp = fr; \
		slots = stack_.data() + fr->window_base; \
		operand_base = fr->operand_base; \
		if (fr->reg != rc) { JAI_REG_FRAME(fr); } \
	} while (false)

	// a typed word in the switch: REFUSED is where the word that did nothing goes on
#define JAI_RUN_TYPED(NAME, REFUSED) \
		case reg_op::r_##NAME: \
			if (!typed_words::NAME(pc, slots, word_of_kind_, consts)) [[unlikely]] { REFUSED; } \
			++pc; \
			continue;
	// The loop's helpers are macros and lambdas that capture no local by reference: a local a closure names by reference is given an address, and
	// every op then stores pc and loads the frame's other registers again

	// Contract 22:0x: a native generic op consumes any operand register that is a position
	// (operand_base <= r < pos_end), releasing it after reading so positions above the live
	// depth stay trivially destructible.
	// A release or a landing that ran a destructor is where a throw can start: each asks there, so the case after it does not
#define JAI_REG_RELEASE(R) \
	do { \
		script_value& jai_released = slots[(R)]; \
		if (value_stack::dtor_elidable(jai_released)) [[likely]] { \
		} else if (jai_released.unchecked_drop_if_shared()) { \
		} else { \
			reg_clear_slot(jai_released, *fr, pc); \
			slots = stack_.data() + fr->window_base; \
			if (is_unwinding_) [[unlikely]] { goto L_unwind; } \
		} \
	} while (false)
#define JAI_REG_RELEASE_POS(R) \
	do { \
		const uint8_t jai_position = (R); \
		if (jai_position >= operand_base && jai_position < pos_end) { JAI_REG_RELEASE(jai_position); } \
	} while (false)
	// Fast write of a trivial 16-byte value into slots[DST], dropping a shared handle in slots[DST] inline.
#define JAI_REG_LAND_TRIVIAL(DST, VAL) \
	do { \
		script_value& jai_landing = slots[(DST)]; \
		if (value_stack::dtor_elidable(jai_landing)) [[likely]] { \
			jai_landing.assign_trivial((VAL)); \
		} else if (jai_landing.unchecked_drop_if_shared()) { \
			jai_landing.assign_trivial((VAL)); \
		} else { \
			reg_assign_slot(jai_landing, (VAL), *fr, pc); \
			slots = stack_.data() + fr->window_base; \
			if (is_unwinding_) [[unlikely]] { goto L_unwind; } \
		} \
	} while (false)
#define JAI_REG_LAND_WORD(DST, BITS, HDR) \
	do { \
		const uint8_t jai_landing_at = (DST); \
		script_value& jai_landing = slots[jai_landing_at]; \
		if (value_stack::dtor_elidable(jai_landing)) [[likely]] { \
			jai_landing.unchecked_land_word((BITS), (HDR)); \
		} else if (jai_landing.unchecked_drop_if_shared()) { \
			jai_landing.unchecked_land_word((BITS), (HDR)); \
		} else { \
			reg_clear_slot(jai_landing, *fr, pc); \
			slots = stack_.data() + fr->window_base; \
			slots[jai_landing_at].unchecked_land_word((BITS), (HDR)); \
			if (is_unwinding_) [[unlikely]] { goto L_unwind; } \
		} \
	} while (false)
	// VAL taken whole into slots[DST]
#define JAI_REG_LAND_VALUE(DST, VAL) \
	do { \
		script_value& jai_landing = slots[(DST)]; \
		if (value_stack::dtor_elidable(jai_landing)) [[likely]] { \
			script_value::unchecked_relocate(&jai_landing, &(VAL)); \
			(VAL).unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr); \
		} else if (jai_landing.unchecked_drop_if_shared()) { \
			script_value::unchecked_relocate(&jai_landing, &(VAL)); \
			(VAL).unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr); \
		} else { \
			reg_take_slot(jai_landing, (VAL), *fr, pc); \
			slots = stack_.data() + fr->window_base; \
			if (is_unwinding_) [[unlikely]] { goto L_unwind; } \
		} \
	} while (false)
	// the frame names the op at P: its word and the source instruction it stands for, which is the value
#define JAI_REG_SYNC_IP(P) \
	(fr->reg_pc = static_cast<uint32_t>((P) - code_base), static_cast<uint32_t>(fr->ip = rc->source_ips[fr->reg_pc]))

	// What a slot's LOAD copies, read where it is kept: the slot's own value, or what the reference it holds names (quietly, or
	// loaded_referent's). nullptr: the LOAD decides
	auto loaded_in_place = [](const script_value& held) JAI_FORCEINLINE_LAMBDA -> const script_value* {
		if (held.raw_storage_index() != script_value::TYPEID_REFERENCE) { return &held; }
		if (const script_value* const element = reg_detail::placed_element(held)) { return element; }
		if (const script_value* quiet = reg_detail::quiet_referent(held)) [[likely]] { return quiet; }
		return reg_detail::loaded_referent(held);
	};

	auto reg_table_binds = [this](const chunk::plan_table& table, const call_site& site, script_value* args, size_t argc) JAI_FORCEINLINE_LAMBDA -> bool {
		if (argc != table.argc) { return false; }
		for (size_t i = 0; i < argc; ++i) {
			const uint64_t held = args[i].header_word();
			if (held != table.word[i] && held != table.bare[i] && table.kind[i] != chunk::plan_table::k_place) [[unlikely]] { return reg_table_binds_slow(table, args, argc, (site.binding & call_site::class_operand) != 0); }
		}
		return true;
	};

	bool bound_rows;
	// its T& rows may move the stack: the caller's registers are found again
#define JAI_REG_BIND_ARGS(TABLE, PS, BODY, SITE, BASE, ARGC) \
	(!(TABLE).has_place || cs.placed_for == &(TABLE) \
	     ? reg_table_binds((TABLE), (SITE), stack_.data() + (BASE), (ARGC)) \
	     : (bound_rows = (cs.placings ? reg_bind_site_args((TABLE), (PS), (BODY), *fr, (SITE), (BASE), bx) \
	                      : has_live_elem_places() || (TABLE).place_remembered \
	                          ? reg_bind_place_args((TABLE), (PS), (BODY), *fr, (SITE), (BASE), (ARGC)) \
	                          : bind_plain_references((PS), (BODY), *fr, (SITE), (BASE), (ARGC), &(TABLE))), \
	        slots = stack_.data() + fr->window_base, bound_rows))

	// L_arr_get's container when THIS_INDEX or DEREF_INDEX found it where it lives (its register still empty). Each way in writes it: a value
	// the loop set at its top would cost every op a store, and a register
	const script_value* elem_cont;
	int64_t ret_bits;   // L_plain_return's result, from the return cases
	uint64_t ret_hdr;
	uint32_t bin_tok;   // L_bin_general's operator, right operand and width, from BIN_VV or an op of one operator whose own forms did not apply
	uint8_t bin_c;
	uint32_t bin_words;
	call_gate_ = 0;
	for (;;) JAI_INLINE_CALLS {
		if constexpr (Hooked) {
			if (!rc->inline_sites.empty()) {
				const uint32_t w = static_cast<uint32_t>(pc - code_base);
				for (const reg_inline_site& is : rc->inline_sites) {
					if (w == is.entry_pc) {
						pc = code_base + is.twin_pc;
						break;
					}
				}
			}
			if (!rc->copied_words.empty() && (rc->word_notes[pc - code_base] & k_note_copied) && rc->copied_words[pc - code_base].stands()) {
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				const op_status left = reg_leaf_exit(ctx, *fr, false);
				if (left == op_status::failed || is_unwinding_) [[unlikely]] {
					if (left == op_status::failed ? !handle_op_error(*ctx.fp, ctx.records_base) : !handle_throw_unwind(*ctx.fp, ctx.records_base)) { return is_unwinding_ ? op_status{} : left; }
					if ((*ctx.fp)->reg) { resume_reg_frame(**ctx.fp); }
					if (!reg_frame_active(ctx)) { return {}; }
				}
				JAI_REG_RELOAD();
				continue;
			}
			if (debug_hook_ && rc->observed()) {
				if (leave_for_session(*fr, static_cast<uint32_t>(pc - code_base))) {
					reg_trampoline_ = true;
					return {};
				}
			} else if (debug_hook_) {
				const uint32_t w = static_cast<uint32_t>(pc - code_base);
				fr->reg_pc = w;
				fr->ip = rc->source_ips[w];
				if (!debug_statement_boundary(*fr)) [[unlikely]] {
					if (!handle_op_error(*ctx.fp, ctx.records_base)) { return op_status::failed; }
					if ((*ctx.fp)->reg) { resume_reg_frame(**ctx.fp); }
					if (!reg_frame_active(ctx)) { return {}; }
					JAI_REG_RELOAD();
					continue;
				}
				if ((*ctx.fp) != fr || !(*ctx.fp)->reg) {
					if ((*ctx.fp)->reg) { resume_reg_frame(**ctx.fp); }
					if (!reg_frame_active(ctx)) { return {}; }
					JAI_REG_RELOAD();
					continue;
				}
				slots = stack_.data() + fr->window_base;
			}
		}

		const reg_insn* op_ahead = nullptr;   // L_stack_op: where the case goes on, its source instruction and the operand depth it runs at
		uint32_t op_ip = 0;
		uint16_t op_depth = 0;
#ifdef JAI_MUST_TAIL
		if constexpr (!Hooked) {
			JAI_REG_CHAIN(typed_words::chain.of[pc->raw & 0xFFu]);
		}
#endif
		// pc stays on the op until its case ends, and nothing else names it: a case that computes the next position before its last read of pc
		// keeps two pointers alive, and the dispatch then copies pc for it at every op
		switch (pc->op()) {
		// ---- Moves, constants & scope lifecycle ----
		JAI_RUN_TYPED(mov_s, goto L_mov_guard)
		case reg_op::r_mov_v: {
			const uint8_t a = pc->a(), b = pc->b();
			if (pc->c() & k_mov_steal) {
				if (a != b) {
					if (slots[b].holds_place()) [[unlikely]] { slots[b].mint_place(); }
					if (value_stack::dtor_elidable(slots[a])) [[likely]] {
						script_value::unchecked_relocate(&slots[a], &slots[b]);
						slots[b].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
					} else {
						reg_take_slot(slots[a], slots[b], *fr, pc);
						if (is_unwinding_) [[unlikely]] { goto L_unwind; }
						slots = stack_.data() + fr->window_base;
					}
				}
			} else if (a != b) {
				if ((pc->c() & k_mov_keep) && slots[b].is_reference()) [[unlikely]] { goto L_next; }
				if (value_stack::dtor_elidable(slots[a])) [[likely]] {
					script_value::unchecked_copy_over_trivial(&slots[a], slots[b]);
				} else {
					reg_assign_slot(slots[a], slots[b], *fr, pc);
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
				}
			}
			goto L_next;
		}
		JAI_RUN_TYPED(load_i16, )
		JAI_RUN_TYPED(load_b, )
		JAI_RUN_TYPED(load_k_s, )
		case reg_op::r_load_k_v:
		L_load_k_v: {
			const uint32_t bx = pc->bx();
			const script_value& tmpl = consts[bx];
			const size_t kind = tmpl.raw_storage_index();
			if (((value_stack::trivial_payload_mask >> kind) & 1u) && (kind == script_value::TYPEID_NULL || (tmpl.header_word() >> 9) != 0)) [[likely]] {
				JAI_REG_LAND_TRIVIAL(pc->a(), tmpl);
				goto L_next;
			}
			if (kind == script_value::TYPEID_STRING) [[likely]] {
				if (!parallel_worker_ && value_stack::dtor_elidable(slots[pc->a()])) [[likely]] {   // a worker counts no literal of the program's
					slots[pc->a()].unchecked_land_shared_text(tmpl, word_of_kind_[script_value::TYPEID_STRING]);
					goto L_next;
				}
				slots[pc->a()] = literal_string_value(*fr->code, bx, tmpl.get_storage().get<strong_ptr<script_string>>());
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				goto L_next;
			}
			const size_t saved = stack_.size();
			push_constant(*fr->code, bx);
			script_value val = std::move(stack_.back());
			stack_.truncate(saved);
			slots = stack_.data() + fr->window_base;
			slots[pc->a()] = std::move(val);
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			goto L_next;
		}
		case reg_op::r_load_null: {
			script_value& d = slots[pc->a()];
			if (value_stack::dtor_elidable(d)) [[likely]] {
				d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			} else if (!d.unchecked_drop_if_shared()) {
				reg_clear_slot(d, *fr, pc);
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
			}
			goto L_next;
		}
		case reg_op::r_kill_regs: {
			const uint8_t base = pc->a(), flags = pc->c();
			for (uint8_t n = pc->b(); n-- > 0;) {
				script_value& d = slots[base + n];
				if (value_stack::dtor_elidable(d)) [[likely]] {
					d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				} else if (!flags && d.holds_place()) {
					auto* const rec = d.place_record();
					if (rec->counts() && rec->elem_pos == fr->window_base + base + n) {
						// it holds nothing: the next pass's declaration names another element by it. A copied leaf's own go at its end, as its frame's do
						if (static_cast<uint32_t>(base + n) < operand_base && rec->elem_owned() && !(rc->word_notes[pc - code_base] & k_note_copied)) { continue; }
						value_stack::retire_elem_place_fast(*rec);
					}
					d.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				} else if (flags || !d.unchecked_drop_if_shared()) {
					JAI_REG_SYNC_IP(pc);
					reg_kill_slots(*fr, base, static_cast<uint8_t>(n + 1), flags);   // this slot and the rest below it
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
					break;
				}
			}
			goto L_next;
		}
		case reg_op::r_value_leave: {
			value_locals_leave(*fr);
			goto L_next;
		}

		// ---- Conversions ----
		JAI_RUN_TYPED(i2f, )
		case reg_op::r_c2i: {
			const script_value& from = slots[pc->b()];
			if (from.raw_storage_index() != script_value::TYPEID_CHAR) [[unlikely]] { goto L_guard_failed; }
			const script_int byte = static_cast<unsigned char>(from.unchecked_as_char());
			assert(value_stack::dtor_elidable(slots[pc->a()]));
			slots[pc->a()].unchecked_land_word(byte, int_hdr);
			++pc;
			continue;
		}
		JAI_RUN_TYPED(to_int, goto L_guard_failed)
		case reg_op::r_to_bool: {
			const uint8_t a = pc->a(), b = pc->b();
			bool res;
			if (slots[b].raw_storage_index() == script_value::TYPEID_BOOL) [[likely]] {
				res = slots[b].unchecked_bool_payload();
			} else {
				JAI_REG_SYNC_IP(pc);
				res = is_truthy(slots[b]);
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
			}
			if (b != a) { JAI_REG_RELEASE_POS(b); }
			JAI_REG_LAND_WORD(a, res ? 1 : 0, bool_hdr);
			goto L_next;
		}

		// ---- Proven-int arithmetic & bitwise (checked via jai::ints::try_*) ----
		JAI_RUN_TYPED(add_ii, goto L_int_fault)
		JAI_RUN_TYPED(sub_ii, goto L_int_fault)
		JAI_RUN_TYPED(mul_ii, goto L_int_fault)
		JAI_RUN_TYPED(div_ii, goto L_int_fault)
		JAI_RUN_TYPED(mod_ii, goto L_int_fault)
		JAI_RUN_TYPED(add_ik, goto L_int_fault)
		case reg_op::r_add_ik_lt_ii: {
			script_int out;
			if (!ints::try_add(slots[pc->a()].unchecked_int_payload(), static_cast<script_int>(static_cast<int8_t>(pc->c())), out)) [[unlikely]] {
				goto L_int_fault;
			}
			slots[pc->a()].unchecked_land_word(out, int_hdr);
			++pc;
			if constexpr (!Hooked) {
				if (out >= slots[pc->b()].unchecked_int_payload()) { pc += 2; continue; }
				if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
					++budget_tick_;
					pc += 2 + pc[1].i32();
				}
			}
			continue;   // still on the test: it runs as itself
		}
		case reg_op::r_add_ik_lt_ik: {
			script_int out;
			if (!ints::try_add(slots[pc->a()].unchecked_int_payload(), static_cast<script_int>(static_cast<int8_t>(pc->c())), out)) [[unlikely]] {
				goto L_int_fault;
			}
			slots[pc->a()].unchecked_land_word(out, int_hdr);
			++pc;
			if constexpr (!Hooked) {
				if (out >= static_cast<script_int>(static_cast<int8_t>(pc->b()))) { pc += 2; continue; }
				if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
					++budget_tick_;
					pc += 2 + pc[1].i32();
				}
			}
			continue;   // still on the test: it runs as itself
		}
		JAI_RUN_TYPED(neg_i, goto L_int_fault)
		JAI_RUN_TYPED(bit_and_ii, )
		JAI_RUN_TYPED(bit_or_ii, )
		JAI_RUN_TYPED(bit_xor_ii, )
		JAI_RUN_TYPED(shl_ii, goto L_int_fault)
		JAI_RUN_TYPED(shr_ii, goto L_int_fault)
		JAI_RUN_TYPED(not_b, )

		// ---- Proven-float arithmetic ----
		JAI_RUN_TYPED(add_ff, )
		JAI_RUN_TYPED(sub_ff, )
		JAI_RUN_TYPED(mul_ff, )
		JAI_RUN_TYPED(div_ff, )
		JAI_RUN_TYPED(neg_f, )
		JAI_RUN_TYPED(narrow_f, )
#define JAI_PAIR_CASE(FIRST, SECOND, AT) case reg_op::r_##FIRST##_##SECOND##_##AT:
		JAI_FLOAT_PAIRS(JAI_PAIR_CASE)
#undef JAI_PAIR_CASE
#ifdef JAI_MUST_TAIL
			if constexpr (!Hooked) {
				JAI_REG_CHAIN(typed_words::chain.of[pc->raw & 0xFFu]);
				continue;
			}
#endif
			typed_words::first_of_pair(pc, slots, word_of_kind_);   // a stop may stand ahead of the second, which runs as itself
			++pc;
			continue;

		// ---- Generic binary & value-producing compare ----
#define JAI_ROW(OP, TOKEN) case reg_op::OP: bin_tok = static_cast<uint32_t>(token_type::TOKEN); bin_c = pc->c(); bin_words = 1; goto L_bin_general;
		JAI_ROW(r_add_vv, plus)
		JAI_ROW(r_sub_vv, minus)
		JAI_ROW(r_mul_vv, star)
		JAI_ROW(r_div_vv, slash)
#undef JAI_ROW
#define JAI_ROW(OP, TOKEN) \
		case reg_op::OP: \
			bin_c = static_cast<uint8_t>(pc->a() + 1);   /* the literal's own operand position, above the depth */ \
			slots[bin_c].unchecked_land_word(static_cast<int8_t>(pc->c()), int_hdr); \
			bin_tok = static_cast<uint32_t>(token_type::TOKEN); \
			bin_words = 1; \
			goto L_bin_general;
		JAI_ROW(r_add_vk, plus)
		JAI_ROW(r_sub_vk, minus)
#undef JAI_ROW
		case reg_op::r_vector_vv:
			if constexpr (!Hooked) {
				if (reg_vector_binary(pc, slots, operand_base)) [[likely]] { goto L_past_pop; }
			}
			[[fallthrough]];
		case reg_op::r_bin_vv:
			bin_tok = pc[1].raw;
			bin_c = pc->c();
			bin_words = 2;
		L_bin_general: {
			const uint32_t tok = bin_tok;
			const uint8_t a = pc->a(), b = pc->b(), c = bin_c;
			if constexpr (!Hooked) {
				if (reg_detail::numbers_combined(slots[a], slots[b].header_word(), slots[b].unchecked_payload_bits(), slots[c].header_word(), slots[c].unchecked_payload_bits(), static_cast<token_type>(tok), int_hdr, any_int_hdr, float_hdr)) [[likely]] {
					pc += bin_words;
					continue;
				}
			}
			if constexpr (!Hooked) {
				if (tok == static_cast<uint32_t>(token_type::plus) && (slots[b].raw_storage_index() == script_value::TYPEID_STRING || slots[c].raw_storage_index() == script_value::TYPEID_STRING)) {
					if (const int words = reg_join_texts(*fr, pc, a, b, c, operand_base, bin_words)) [[likely]] {
						if (c != a) { JAI_REG_RELEASE_POS(c); }
						if (b != a && b != c) { JAI_REG_RELEASE_POS(b); }
						pc += words;
						goto L_slow_next;
					}
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (exec_reg_bin_vv_slow(*fr, JAI_REG_SYNC_IP(pc), a, b, c, tok) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (c != a) { JAI_REG_RELEASE_POS(c); }
			if (b != a && b != c) { JAI_REG_RELEASE_POS(b); }
			pc += bin_words;
			goto L_slow_next;
		}
		case reg_op::r_cmp_val: {
			const uint32_t meta = pc[1].raw;
			const uint8_t cmp_op = static_cast<uint8_t>(meta & 0xFFu);
			const uint8_t kind = static_cast<uint8_t>((meta >> 8) & 0xFFu);
			const uint8_t a = pc->a(), b = pc->b(), c = pc->c();
			bool res = false;
			if (kind == k_cmp_kind_int) {
				res = reg_detail::eval_cmp_i(slots[b].unchecked_int_payload(), slots[c].unchecked_int_payload(), cmp_op);
			} else if (kind == k_cmp_kind_float) {
				res = reg_detail::eval_cmp_f(slots[b].unchecked_float_payload(), slots[c].unchecked_float_payload(), cmp_op);
			} else if (!reg_detail::try_same_header_ints(slots[b], slots[c], cmp_op, res)) {
				if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
				if (exec_reg_cmp_vv(*fr, JAI_REG_SYNC_IP(pc), b, c, cmp_op, res) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				if (c != a) { JAI_REG_RELEASE_POS(c); }
				if (b != a && b != c) { JAI_REG_RELEASE_POS(b); }
			}
			JAI_REG_LAND_WORD(a, res ? 1 : 0, bool_hdr);
			pc += 2;
			continue;
		}

		// ---- Control flow & compare-and-branch ----
		case reg_op::r_jmp: {
			pc += 1 + pc->off();
			continue;
		}
		case reg_op::r_loop_jmp: {
			if constexpr (!Hooked) {
				if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
					++budget_tick_;
					pc += 1 + pc->off();
					continue;
				}
			}
			JAI_REG_SYNC_IP(pc);
			if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			pc += 1 + pc->off();
			if (budget_tick_ == 0 && observe_loop(*fr, static_cast<uint32_t>(pc - code_base))) {
				reg_trampoline_ = true;
				return {};
			}
			goto L_slow_next;
		}
		case reg_op::r_jtrue_b: {
			assert(slots[pc->a()].raw_storage_index() == script_value::TYPEID_BOOL);
			pc += slots[pc->a()].unchecked_bool_payload() ? 1 + pc->sbx() : 1;
			continue;
		}
		case reg_op::r_jfalse_b: {
			assert(slots[pc->a()].raw_storage_index() == script_value::TYPEID_BOOL);
			pc += !slots[pc->a()].unchecked_bool_payload() ? 1 + pc->sbx() : 1;
			continue;
		}
		case reg_op::r_jtrue_v: {
			if (slots[pc->a()].raw_storage_index() != script_value::TYPEID_BOOL) [[unlikely]] {
				JAI_REG_SYNC_IP(pc);
				reg_condition_to_bool(*fr, pc->a());
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
			}
			const bool t = slots[pc->a()].unchecked_bool_payload();
			slots[pc->a()].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			pc += t ? 1 + pc->sbx() : 1;
			continue;
		}
		case reg_op::r_jfalse_v: {
			if (slots[pc->a()].raw_storage_index() != script_value::TYPEID_BOOL) [[unlikely]] {
				JAI_REG_SYNC_IP(pc);
				reg_condition_to_bool(*fr, pc->a());
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
			}
			const bool t = slots[pc->a()].unchecked_bool_payload();
			slots[pc->a()].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
			pc += !t ? 1 + pc->sbx() : 1;
			continue;
		}
		case reg_op::r_cmp_jmp_ii: {
			const int32_t rel = pc[1].i32();
			const uint8_t flags = pc->c();
			assert(slots[pc->a()].raw_storage_index() == script_value::TYPEID_INT && slots[pc->b()].raw_storage_index() == script_value::TYPEID_INT);
			const bool res = reg_detail::eval_cmp_i(slots[pc->a()].unchecked_int_payload(), slots[pc->b()].unchecked_int_payload(), flags);
			if (res) {
				if (flags & k_cmp_back_edge) {
					if constexpr (!Hooked) {
						if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
							++budget_tick_;
							pc += 2 + rel;
							continue;
						}
					}
					JAI_REG_SYNC_IP(pc);
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + rel;
					goto L_loop_polled;
				}
				pc += 2 + rel;
				continue;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_cmp_jmp_ik: {
			const int32_t rel = pc[1].i32();
			const uint8_t flags = pc->c();
			assert(slots[pc->a()].raw_storage_index() == script_value::TYPEID_INT);
			const bool res = reg_detail::eval_cmp_i(slots[pc->a()].unchecked_int_payload(), static_cast<script_int>(static_cast<int8_t>(pc->b())), flags);
			if (res) {
				if (flags & k_cmp_back_edge) {
					if constexpr (!Hooked) {
						if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
							++budget_tick_;
							pc += 2 + rel;
							continue;
						}
					}
					JAI_REG_SYNC_IP(pc);
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + rel;
					goto L_loop_polled;
				}
				pc += 2 + rel;
				continue;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_cmp_jmp_ck: {
			const int32_t rel = pc[1].i32();
			const uint8_t flags = pc->c();
			const bool of_enum = (flags & k_cmp_enum) != 0;
			if (slots[pc->a()].raw_storage_index() != (of_enum ? script_value::TYPEID_INT : script_value::TYPEID_CHAR)) [[unlikely]] { goto L_guard_failed; }
			const bool res = of_enum ? reg_detail::eval_cmp_i(slots[pc->a()].unchecked_int_payload(), static_cast<int8_t>(pc->b()), flags)
			                         : reg_detail::eval_cmp_i(static_cast<script_int>(static_cast<unsigned char>(slots[pc->a()].unchecked_as_char())), static_cast<script_int>(pc->b()), flags);
			if (res) {
				if (flags & k_cmp_back_edge) {
					if constexpr (!Hooked) {
						if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
							++budget_tick_;
							pc += 2 + rel;
							continue;
						}
					}
					JAI_REG_SYNC_IP(pc);
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + rel;
					goto L_loop_polled;
				}
				pc += 2 + rel;
				continue;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_cmp_jmp_ff: {
			const int32_t rel = pc[1].i32();
			const uint8_t flags = pc->c();
			assert(slots[pc->a()].raw_storage_index() == script_value::TYPEID_FLOAT && slots[pc->b()].raw_storage_index() == script_value::TYPEID_FLOAT);
			const bool res = reg_detail::eval_cmp_f(slots[pc->a()].unchecked_float_payload(), slots[pc->b()].unchecked_float_payload(), flags);
			if (res) {
				if (flags & k_cmp_back_edge) {
					if constexpr (!Hooked) {
						if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
							++budget_tick_;
							pc += 2 + rel;
							continue;
						}
					}
					JAI_REG_SYNC_IP(pc);
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + rel;
					goto L_loop_polled;
				}
				pc += 2 + rel;
				continue;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_cmp_jmp_vv: {
			const int32_t rel = pc[1].i32();
			const uint8_t flags = pc->c();
			const uint8_t cmp_op = flags & k_cmp_op_mask;
			const uint8_t a = pc->a(), b = pc->b();
			bool res = false;
			if (!reg_detail::try_same_header_ints(slots[a], slots[b], cmp_op, res)) {
				if (!reg_detail::try_fast_cmp(slots[a], slots[b], cmp_op, int_hdr, any_int_hdr, has_custom_binary_ops_, res)) {
					if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
					if (exec_reg_cmp_vv(*fr, JAI_REG_SYNC_IP(pc), a, b, cmp_op, res) == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
				}
				JAI_REG_RELEASE_POS(b);
				if (a != b) { JAI_REG_RELEASE_POS(a); }
			}
			if (res != ((flags & k_cmp_when_false) != 0)) {
				if (flags & k_cmp_back_edge) {
					if constexpr (!Hooked) {
						if (budget_tick_ < 1023 && !limits_->memory_tripped() && !debug_hook_) [[likely]] {
							++budget_tick_;
							pc += 2 + rel;
							continue;
						}
					}
					JAI_REG_SYNC_IP(pc + 1);   // the back edge's own instruction
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + rel;
					goto L_loop_polled;
				}
				pc += 2 + rel;
				continue;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_cmp_jmp_null: {
			const uint8_t a = pc->a(), flags = pc->c();
			const size_t kind = slots[a].raw_storage_index();
			bool same = kind == script_value::TYPEID_NULL;
			if (same || (!has_custom_binary_ops_ && kind == script_value::TYPEID_OBJECT && slots[a].unchecked_object_handle() && slots[a].unchecked_object_handle()->is_instance())) [[likely]] {
				same = same == ((flags & k_cmp_op_mask) == static_cast<uint8_t>(reg_cmp::eq));
			} else {   // what is no object of a class: the general compare, over the null at its position
				if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
				slots[pc->b()].unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
				if (exec_reg_cmp_vv(*fr, JAI_REG_SYNC_IP(pc), a, pc->b(), flags & k_cmp_op_mask, same) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
			}
			JAI_REG_RELEASE_POS(a);
			if (same == ((flags & k_cmp_when_false) != 0)) {
				pc += 2;
				continue;
			}
			if (flags & k_cmp_back_edge) {
				if (Hooked || budget_tick_ >= 1023 || limits_->memory_tripped() || debug_hook_) [[unlikely]] {
					JAI_REG_SYNC_IP(pc + 1);
					if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					pc += 2 + pc[1].i32();
					goto L_loop_polled;
				}
				++budget_tick_;
			}
			pc += 2 + pc[1].i32();
			continue;
		}
		case reg_op::r_load_k_eq: {   // x == "text", x != "text" over a string or a char in x's register, whose bytes are compared there. Anything else is LOAD_K_V and the compare after it
			if constexpr (!Hooked) {
				const bool branches = pc[1].op() == reg_op::r_cmp_jmp_vv;
				const uint8_t left = branches ? pc[1].a() : pc[1].b(), flags = static_cast<uint8_t>(branches ? pc[1].c() : pc[2].raw);
				const script_string& text = consts[pc->bx()].unchecked_as_string();
				const size_t kind = slots[left].raw_storage_index();
				bool holds;
				if (kind == script_value::TYPEID_STRING) [[likely]] { holds = slots[left].unchecked_as_string() == text; }
				else if (kind == script_value::TYPEID_CHAR) { holds = text.size() == 1 && text[0] == slots[left].unchecked_as_char(); }
				else { goto L_load_k_v; }
				holds = holds == ((flags & k_cmp_op_mask) == static_cast<uint8_t>(reg_cmp::eq));
				JAI_REG_RELEASE_POS(left);
				if (!branches) {
					JAI_REG_LAND_WORD(pc[1].a(), holds ? 1 : 0, bool_hdr);
					pc += 3;
					continue;
				}
				if (holds == ((flags & k_cmp_when_false) != 0)) {
					pc += 3;
					continue;
				}
				if (flags & k_cmp_back_edge) {
					if (budget_tick_ >= 1023 || limits_->memory_tripped() || debug_hook_) [[unlikely]] {
						JAI_REG_SYNC_IP(pc + 2);   // the back edge's own instruction
						if (exec_loop_back_slow() == op_status::failed) [[unlikely]] { goto L_op_failed; }
						if (is_unwinding_) [[unlikely]] { goto L_unwind; }
						pc += 3 + pc[2].i32();
						goto L_loop_polled;
					}
					++budget_tick_;
				}
				pc += 3 + pc[2].i32();
				continue;
			}
			goto L_load_k_v;
		}
		case reg_op::r_switch_i: {
			int32_t to = 1;
			const uint16_t bx = pc->bx();
			const script_value& subj = slots[pc->a()];
			const size_t si = subj.raw_storage_index();
			if (si == script_value::TYPEID_INT || si == script_value::TYPEID_CHAR) {
				const chunk::switch_table& src_t = fr->code->switch_tables[bx];
				if (switch_table_ready(*fr, src_t)) [[likely]] {
					const script_int sv = si == script_value::TYPEID_INT
					                          ? subj.unchecked_int_payload()
					                          : static_cast<script_int>(static_cast<unsigned char>(subj.unchecked_as_char()));
					const uint32_t k = switch_case_of(src_t, sv);
					const reg_switch_table& rt = rc->switch_tables[bx];
					to += (k != k_invalid_u32) ? rt.targets[k] : rt.default_rel;
				}
			}
			pc += to;
			continue;
		}

		// ---- References, names, members & containers ----
		case reg_op::r_deref_index: {   // (*slot)[i] over the container the slot holds or names (loaded_in_place): ARR_GET_V reads it there. Anything else is DEREF_V
			if constexpr (!Hooked) {
				const script_value& held = slots[pc->b()];
				const script_value* const named = loaded_in_place(held);
				if (named && reg_detail::subscripted(*named)) [[likely]] {
					elem_cont = named;
					++pc;
					goto L_arr_get;
				}
			}
			goto L_deref_v;
		}
		case reg_op::r_deref_v:
		L_deref_v: {
			const uint8_t a = pc->a(), b = pc->b();
			const script_value& ref = slots[b];
			if (ref.trivially_copies()) {
				if (b != a) {
					const int64_t bits = ref.unchecked_payload_bits();
					const uint64_t hdr = ref.header_word();
					JAI_REG_RELEASE_POS(b);
					JAI_REG_LAND_WORD(a, bits, hdr);
				}
				goto L_next;
			}
			if constexpr (!Hooked) {   // x.field through a reference to an array's element: read where the element keeps it, no view made
				if (ref.raw_storage_index() == script_value::TYPEID_REFERENCE && pc[1].op() == reg_op::r_field_get_ic && b != a) {
					// a typed read's word is done here only over the word it names: any other value is its own to read, and to leave the register form by
					if (const reg_ic_site& read = rc->ic_sites[pc[1].bx()]; read.obj_reg == a && read.node_index != k_invalid_u32 && (pc[1].a() == a || read.expected_scalar_typeid)) {
						if (const script_value* field = site_field_of_element_reference(*fr->code, ref, rc->source_ips[pc + 1 - code_base]);
						    field && (field->header_word() & mask_of_kind_[read.expected_scalar_typeid]) == word_of_kind_[read.expected_scalar_typeid]) {
							assert(value_stack::dtor_elidable(slots[pc[1].a()]));
							if (b < operand_base) {
								script_value::unchecked_copy_over_trivial(&slots[pc[1].a()], *field);
							} else {
								reg_land_off(*fr, pc, pc[1].a(), *field, b);
								if (is_unwinding_) [[unlikely]] { goto L_unwind; }
								slots = stack_.data() + fr->window_base;
							}
							pc += 2;
							continue;
						}
					}
				}
			}
			// a place over a slot, a holder's own cell: read where it is (what it names is copied before the reference's own register is released)
			if (const script_value* const quiet = ref.raw_storage_index() == script_value::TYPEID_REFERENCE ? reg_detail::quiet_referent(ref) : nullptr) {
				if (quiet->trivially_copies()) [[likely]] {
					const int64_t bits = quiet->unchecked_payload_bits();
					const uint64_t hdr = quiet->header_word();
					if (b != a) { JAI_REG_RELEASE_POS(b); }
					JAI_REG_LAND_WORD(a, bits, hdr);
					goto L_next;
				}
				if (b != a && value_stack::dtor_elidable(slots[a])) [[likely]] {
					script_value::unchecked_copy_over_trivial(&slots[a], *quiet);
					JAI_REG_RELEASE_POS(b);
					goto L_next;
				}
			}
			if constexpr (!Hooked) {   // a field, a map's entry, an array's element: copied from where it is kept, the reference's own slot untouched
				if (ref.raw_storage_index() == script_value::TYPEID_REFERENCE && b != a && value_stack::dtor_elidable(slots[a]) && reg_detail::load_referent(slots[a], ref, engine_, word_of_kind_)) {
					JAI_REG_RELEASE_POS(b);
					goto L_next;
				}
			}
			if (const script_value* const named = ref.raw_storage_index() == script_value::TYPEID_REFERENCE && !ref.holds_place() && lane_deref_silent(ref)
			                                          ? reg_detail::silent_referent(ref) : nullptr) {
				const script_value& target = *named;
				if (target.trivially_copies()) [[likely]] {
					const int64_t bits = target.unchecked_payload_bits();
					const uint64_t hdr = target.header_word();
					if (b != a) { JAI_REG_RELEASE_POS(b); }
					JAI_REG_LAND_WORD(a, bits, hdr);
					goto L_next;
				}
				// an object, or what an undeclared reference materialized (a typed array's element): a declared reference's LOAD decides what it
				// hands on, the reference itself over an untyped container
				if (b != a && value_stack::dtor_elidable(slots[a]) && (target.raw_storage_index() == script_value::TYPEID_OBJECT || !detail::ref_declared_type(ref))) {
					script_value::unchecked_copy_over_trivial(&slots[a], target);
					JAI_REG_RELEASE_POS(b);
					goto L_next;
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (ref.raw_storage_index() == script_value::TYPEID_REFERENCE && !lane_deref_silent(ref) && reg_getter_exit(*fr, static_cast<uint32_t>(pc - code_base))) [[unlikely]] { goto L_kind_exit; }
			if (reg_deref_read(*fr, JAI_REG_SYNC_IP(pc), a, b) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (b != a) { JAI_REG_RELEASE_POS(b); }
			goto L_slow_step;
		}
		case reg_op::r_deref_index_s: {   // (*slot)[i] whose element is a proven scalar: ARR_GET_S reads it where the array lives. Anything else is DEREF_V
			if constexpr (!Hooked) {
				const script_value& held = slots[pc->b()];
				const script_value* const named = loaded_in_place(held);
				if (named && reg_detail::subscripted(*named)) [[likely]] {
					elem_cont = named;
					++pc;
					goto L_arr_get_s;
				}
			}
			goto L_deref_v;
		}
		case reg_op::r_this_index_s: {   // this.field[i], the same. Anything else is THIS_GET_V
			if constexpr (!Hooked) {
				if (const script_value* const cell = frame_this_field(*fr, pc->b() + 1u); cell && reg_detail::subscripted(*cell)) [[likely]] {
					elem_cont = cell;
					++pc;
					goto L_arr_get_s;
				}
			}
			goto L_this_fetch;
		}
		case reg_op::r_arr_get_si:
		case reg_op::r_arr_get_sf:
			elem_cont = nullptr;
		L_arr_get_s: {
			const uint32_t word = pc->raw;   // whole: a second read of the op alone would have the dispatch keep it at every instruction
			const uint8_t a = static_cast<uint8_t>(word >> 8), b = static_cast<uint8_t>(word >> 16), c = static_cast<uint8_t>(word >> 24);
			const bool ints = (word & 0xFFu) == static_cast<uint32_t>(reg_op::r_arr_get_si);
			const script_value* const lent = elem_cont;
			if constexpr (!Hooked) {
				const script_value* cont = lent ? lent : &slots[b];
				if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
				const script_value& idxv = slots[c];
				const script_array* const arr = reg_detail::read_array(cont);
				if (arr && idxv.raw_storage_index() == script_value::TYPEID_INT) [[likely]] {
					const script_int sidx = idxv.unchecked_int_payload();
					if (sidx >= 0) [[likely]] {
						const size_t idx = static_cast<size_t>(sidx);
						const script_array::kind_t k = arr->kind();
						if (ints) {
							if (k == script_array::kind_t::i64 && idx < arr->ints().size()) [[likely]] {
								const script_int val = arr->ints()[idx];
								if (b != a) { JAI_REG_RELEASE_POS(b); }
								JAI_REG_LAND_WORD(a, val, int_hdr);
								goto L_next;
							}
						} else if (k == script_array::kind_t::f64 && idx < arr->floats().size()) [[likely]] {
							const script_float val = arr->floats()[idx];
							if (b != a) { JAI_REG_RELEASE_POS(b); }
							JAI_REG_LAND_WORD(a, std::bit_cast<int64_t>(val), float_hdr);
							goto L_next;
						}
						const uint64_t want = ints ? int_hdr : float_hdr;
						if (const script_value* const kept = reg_detail::kept_number(*arr, idx, want, loose_word(rc->observed(), ints ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT))) {
							const int64_t bits = kept->unchecked_payload_bits();
							if (b != a) { JAI_REG_RELEASE_POS(b); }
							JAI_REG_LAND_WORD(a, bits, want);
							goto L_next;
						}
					}
				}
			}
			if constexpr (!Hooked) { if (reg_entry_number(*fr, word, lent, ints ? int_hdr : float_hdr)) { goto L_next; } }
			if (lent) { script_value::unchecked_copy_over_trivial(&slots[b], *lent); }   // the fetch the first word stood for
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (reg_guarded_index(*fr, JAI_REG_SYNC_IP(pc), a, b, c, static_cast<uint8_t>(ints ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT)) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }
			if (b != a) { JAI_REG_RELEASE_POS(b); }
			if (c != a && c != b) { JAI_REG_RELEASE_POS(c); }
			goto L_slow_step;
		}
		case reg_op::r_name_index: {   // NAME[i], as THIS_INDEX a field's. Anything else is GET_NAME
			if constexpr (!Hooked) {
				if (const script_value* const cell = reg_name_container(*fr, pc->bx())) [[likely]] {
					elem_cont = cell;
					++pc;
					goto L_arr_get;
				}
			}
			goto L_get_name;
		}
		case reg_op::r_name_index_s: {
			if constexpr (!Hooked) {
				if (const script_value* const cell = reg_name_container(*fr, pc->bx())) [[likely]] {
					elem_cont = cell;
					++pc;
					goto L_arr_get_s;
				}
			}
			goto L_get_name;
		}
		case reg_op::r_get_name:
		L_get_name: {
			const uint16_t bx = pc->bx();
			const reg_name_row& row = rc->name_rows[bx];
			if constexpr (!Hooked) {
				const script_value* const src = reg_name_value(*fr, row);
				if (src && src->raw_storage_index() != script_value::TYPEID_REFERENCE &&
				    (!row.expected_scalar_typeid || src->header_word() == word_of_kind_[row.expected_scalar_typeid])) [[likely]] {
					script_value& dst = slots[pc->a()];
					if (src->trivially_copies()) [[likely]] {
						JAI_REG_LAND_TRIVIAL(pc->a(), *src);
						goto L_next;
					}
					if (src->raw_storage_index() == script_value::TYPEID_OBJECT && value_stack::dtor_elidable(dst)) {
						script_value::unchecked_copy_shared_object(&dst, *src);
						goto L_next;
					}
					dst = *src;
					slots = stack_.data() + fr->window_base;
					goto L_next;
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (exec_reg_get_name_slow(*fr, JAI_REG_SYNC_IP(pc), pc->a(), bx) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }
			goto L_slow_step;
		}
		case reg_op::r_this_get_v: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				if (const script_value* cell = frame_this_field(*fr, pc->bx() + 1u)) [[likely]] {
					script_value& d = slots[a];
					assert(value_stack::dtor_elidable(d));
					script_value::unchecked_copy_over_trivial(&d, *cell);
					goto L_next;
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (reg_load(*fr, JAI_REG_SYNC_IP(pc), a) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			goto L_slow_step;
		}
		case reg_op::r_mov_t: {
			JAI_REG_LAND_TRIVIAL(pc->a(), slots[pc->b()]);
			goto L_next;
		}
		case reg_op::r_far_get: {
			const script_value& from = slots[-static_cast<std::ptrdiff_t>(pc[1].raw & k_far_distance)];
			script_value& to = slots[pc->a()];
			assert(value_stack::dtor_elidable(to));
			if (const uint8_t kind = pc->b()) {
				if (from.raw_storage_index() != kind && (!reg_far_settle(*fr, pc) || from.raw_storage_index() != kind)) [[unlikely]] { goto L_far_exit; }
				to.unchecked_land_word(from.unchecked_payload_bits(), word_of_kind_[kind]);
			} else if (from.trivially_copies()) {
				to.assign_trivial(from);
			} else if (!reg_far_read(to, from)) {
				op_ip = rc->source_ips[pc - code_base];
				op_depth = static_cast<uint16_t>(pc->a() - operand_base);
				op_ahead = pc + 2;
				goto L_stack_op;
			}
			pc += 2;
			continue;
		}
		case reg_op::r_far_put: {
			script_value& to = slots[-static_cast<std::ptrdiff_t>(pc[1].raw & k_far_distance)];
			if (!value_stack::dtor_elidable(to) && !reg_far_settle(*fr, pc)) [[unlikely]] { goto L_far_exit; }
			assert(slots[pc->a()].raw_storage_index() == pc->b());
			to.unchecked_land_word(slots[pc->a()].unchecked_payload_bits(), word_of_kind_[pc->b()]);
			pc += 2;
			continue;
		}
		case reg_op::r_deref_top: {
			const uint8_t a = pc->a();
			if (pc->c() ? slots[a].trivially_copies() : slots[a].raw_storage_index() != script_value::TYPEID_REFERENCE) [[likely]] {
				goto L_next;
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 1);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_this_ref:
			if constexpr (!Hooked) {
				if (reg_this_reference(*fr, pc)) [[likely]] { goto L_next; }
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(pc->a() - operand_base);
			op_ahead = pc + 1;
			goto L_stack_op;
		case reg_op::r_this_get_k: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				if (const script_value* cell = frame_this_field(*fr, pc->b() + 1u); cell && cell->header_word() == word_of_kind_[pc->c()]) [[likely]] {
					assert(value_stack::dtor_elidable(slots[a]));
					slots[a].assign_trivial(*cell);
					goto L_next;
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (reg_guarded_load(*fr, JAI_REG_SYNC_IP(pc), a, pc->c()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }
			goto L_slow_step;
		}
		case reg_op::r_deref_k: {
			const uint8_t a = pc->a();
			assert(value_stack::dtor_elidable(slots[a]));
			if constexpr (!Hooked) {
				if (reg_detail::read_scalar(slots[a], slots[pc->b()], word_of_kind_, word_of_kind_[pc->c()])) [[likely]] { goto L_next; }
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (reg_guarded_load(*fr, JAI_REG_SYNC_IP(pc), a, pc->c()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }
			goto L_slow_step;
		}
		case reg_op::r_field_init: {
			if (reg_field_init(*fr, JAI_REG_SYNC_IP(pc), pc->a()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			goto L_slow_step;
		}
		case reg_op::r_set_name: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				const reg_name_row& row = rc->name_rows[pc->bx()];
				if (script_value* const cell = reg_row_cell(*fr, row)) [[likely]] {
					script_value& v = slots[a];
					const uint8_t write = row.expected_scalar_typeid;
					const bool popped = pc[1].op() == reg_op::r_load_null && pc[1].a() == a;   // by the statement: a scalar's position needs no clearing
					if (write == k_write_store) {
						constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
						if (const uint64_t hdr = v.header_word(); hdr == cell->header_word() && ((k_scalars >> script_value::header_kind(hdr)) & 1u)) [[likely]] {
							cell->unchecked_set_payload_bits(v.unchecked_payload_bits());
							if (popped) { goto L_past_pop; }
							goto L_next;
						}
					} else if (write & k_write_step) {
						if (reg_detail::plain_int_word(cell->header_word(), int_hdr, any_int_hdr)) [[likely]] {
							const script_int old = cell->unchecked_int_payload();
							script_int stepped = 0;
							if ((write & incdec_flag_increment) ? ints::try_add(old, 1, stepped) : ints::try_sub(old, 1, stepped)) [[likely]] {
								cell->unchecked_set_payload_bits(stepped);
								if (!popped) { v.unchecked_land_word((write & incdec_flag_postfix) ? old : stepped, int_hdr); }
								if (popped) { goto L_past_pop; }
								goto L_next;
							}
						}
					} else if (write && reg_detail::compound_number(*cell, v, write - k_write_compound, int_hdr, any_int_hdr)) [[likely]] {
						if (!popped) { v.assign_trivial(*cell); }
						if (popped) { goto L_past_pop; }
						goto L_next;
					}
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + (rc->source->code[op_ip].op == opcode::op_incdec ? 0 : 1));
			op_ahead = pc + 1;
			goto L_write_op;
		}
		case reg_op::r_store_v: {
			const uint8_t b = pc->b();
			if constexpr (!Hooked) {
				script_value& local = slots[pc->a()];
				const script_value& v = slots[b];
				const uint64_t hdr = v.header_word();
				constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
				if (hdr == local.header_word() && ((k_scalars >> script_value::header_kind(hdr)) & 1u)) [[likely]] {
					local.unchecked_set_payload_bits(v.unchecked_payload_bits());
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == b) { goto L_past_pop; }
					goto L_next;
				}
				if (hdr == local.header_word() && script_value::header_kind(hdr) == script_value::TYPEID_STRING && !pc->c() && pc[1].op() == reg_op::r_load_null && pc[1].a() == b) {
					local = std::move(slots[b]);
					pc += 2;
					continue;
				}
				// a scalar into a var's local that holds one: its own stamp over the new kind (store_scalar_lane's var row)
				if (const uint64_t held = local.header_word(), any = any_int_hdr ^ script_value::TYPEID_INT; pc[1].op() == reg_op::r_load_null && pc[1].a() == b &&
				    (held ^ script_value::header_kind(held)) == any && ((k_scalars >> script_value::header_kind(held)) & 1u) &&
				    ((k_scalars >> script_value::header_kind(hdr)) & 1u) && hdr == word_of_kind_[script_value::header_kind(hdr)]) {
					local.unchecked_land_word(v.unchecked_payload_bits(), any | script_value::header_kind(hdr));
					pc += 2;
					continue;
				}
				if (reg_store_scalar(local, slots[b])) {   // a var's or an untagged local, or a scalar of the local's type under another stamp
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == b) { goto L_past_pop; }
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(b - operand_base + 1);
			op_ahead = pc + 1;
			goto L_write_op;
		}
		case reg_op::r_field_set_s: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				const script_value& v = slots[a];
				if (script_value* const cell = reg_member_store_cell(*fr, rc->source_ips[pc - code_base], slots[a + 1], v)) [[likely]] {
					cell->unchecked_set_payload_bits(v.unchecked_payload_bits());
					JAI_REG_RELEASE(a + 1);
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { goto L_past_pop; }
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 2);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_member_compound: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				const bool value_first = (pc->c() & k_member_value_first) != 0;
				const uint8_t object = static_cast<uint8_t>(a + (value_first ? 1 : 0));
				const script_value& current = slots[a + (value_first ? 2 : 1)];
				if (const script_value* const cell = reg_member_compound(*fr, rc->source_ips[pc - code_base], slots[object], current, slots[a + (value_first ? 0 : 2)], pc->b())) [[likely]] {
					const uint64_t hdr = cell->header_word();
					const int64_t bits = (pc->c() & k_member_old) ? current.unchecked_payload_bits() : cell->unchecked_payload_bits();
					JAI_REG_RELEASE(object);
					slots[a].unchecked_land_word(bits, hdr);   // the three positions hold scalars or nothing now
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { goto L_past_pop; }
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 3);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_recv: {   // this.field.m(...), (*slot).m(...), where typed_words::method_called did not take the call with it: THIS_GET_V or DEREF_V
			if (pc->c() & k_recv_field) { goto L_this_fetch; }
			goto L_deref_v;
		}
		case reg_op::r_size:   // read where the container lives, and the chained words after it; or the words behind it, which this one stands for
			if constexpr (Hooked) { ++pc; } else {
				JAI_REG_CHAIN(typed_words::chained_size);
			}
			continue;
		case reg_op::r_held_index: {
			elem_cont = Hooked ? nullptr : reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
			if (!elem_cont) [[unlikely]] {
				if (!(elem_cont = reg_hold(*fr, pc))) { continue; }   // the fetch is its own word from here on
			}
			++pc;
			goto L_arr_get;
		}
		case reg_op::r_held_index_s: {
			elem_cont = Hooked ? nullptr : reinterpret_cast<const script_value*>(slots[pc->b()].unchecked_payload_bits());
			if (!elem_cont) [[unlikely]] {
				if (!(elem_cont = reg_hold(*fr, pc))) { continue; }   // the fetch is its own word from here on
			}
			++pc;
			goto L_arr_get_s;
		}
		case reg_op::r_loop_enter: {
			for (size_t h = rc->held_base, end = h + rc->held_from.size(); h != end; ++h) { slots[h].unchecked_land_word(0, int_hdr); }
			++pc;
			continue;
		}
		case reg_op::r_this_index_t: {   // this.field[this.other]: the index's THIS_GET_V, the next word, done here when its field holds a plain int
			if constexpr (!Hooked) {
				const script_value* const cell = frame_this_field(*fr, pc->b() + 1u);
				const script_value* const at = cell ? frame_this_field(*fr, pc->c() + 1u) : nullptr;
				if (at && at->header_word() == int_hdr && reg_detail::subscripted(*cell)) [[likely]] {
					slots[pc[1].a()].unchecked_land_word(at->unchecked_int_payload(), int_hdr);   // a position above the depth: nothing to release
					elem_cont = cell;
					pc += 2;
					goto L_arr_get;
				}
			}
			goto L_this_fetch;
		}
		case reg_op::r_this_index: {   // this.field[i] over a field that holds a container: ARR_GET_V reads it there. Anything else is THIS_GET_V
			if constexpr (!Hooked) {
				if (const script_value* const cell = frame_this_field(*fr, pc->b() + 1u)) [[likely]] {
					if (cell->raw_storage_index() == script_value::TYPEID_ARRAY) [[likely]] {
						elem_cont = cell;
						++pc;
						goto L_arr_get;
					}
					if (reg_detail::subscripted(*cell)) {
						elem_cont = cell;
						++pc;
						goto L_arr_get;
					}
				}
			}
			goto L_this_fetch;
		}
		L_this_fetch: {   // THIS_GET_V R[A] = this_fields[B], which a THIS_INDEX word stands for when it does not read the element itself
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				if (const script_value* cell = frame_this_field(*fr, pc->b() + 1u)) [[likely]] {
					script_value& d = slots[a];
					assert(value_stack::dtor_elidable(d));
					script_value::unchecked_copy_over_trivial(&d, *cell);
					goto L_next;
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (reg_load(*fr, JAI_REG_SYNC_IP(pc), a) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			goto L_slow_step;
		}
		case reg_op::r_this_set_v: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				script_value* cell = frame_this_field(*fr, pc->bx() + 1u);
				if (const uint64_t hdr = slots[a].header_word(); cell && hdr == cell->header_word()) [[likely]] {   // what the field holds already names the value's kind and stamp
					constexpr uint32_t k_scalars = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
					if ((k_scalars >> script_value::header_kind(hdr)) & 1u) [[likely]] {   // a scalar's payload (an enum's value, a char): its position needs no pop
						cell->unchecked_set_payload_bits(slots[a].unchecked_payload_bits());
						if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { goto L_past_pop; }
						goto L_next;
					}
					if (script_value::header_kind(hdr) == script_value::TYPEID_STRING) {   // text: the field shares the value's bytes, or takes them where the statement drops the value
						const bool popped = pc[1].op() == reg_op::r_load_null && pc[1].a() == a;
						if (popped) { *cell = std::move(slots[a]); } else { *cell = slots[a]; }
						pc += popped ? 2 : 1;
						continue;
					}
				}
				if (slots[a].raw_storage_index() == script_value::TYPEID_OBJECT && pc[1].op() == reg_op::r_load_null && pc[1].a() == a && !(rc->word_notes[pc - code_base] & k_note_copied) && reg_this_store_object(*fr, JAI_REG_SYNC_IP(pc), a)) {
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }   // the last holder of the old object went
					slots = stack_.data() + fr->window_base;
					pc += 2;
					continue;
				}
				if (cell && reg_this_field_widens(*fr, pc->bx(), *cell, slots[a])) {
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { goto L_past_pop; }
					slots[a].assign_trivial(*cell);   // the assignment's value is what the field took
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 1);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_iter_step: {
			op_ip = JAI_REG_SYNC_IP(pc);
			if constexpr (!Hooked) {
				if (pc[1].op() == reg_op::r_jfalse_v) [[likely]] {
					const int words = reg_iter_step(*fr, pc, op_ip);
					if (words > 0) [[likely]] {
						if (is_unwinding_) [[unlikely]] { goto L_unwind; }
						slots = stack_.data() + fr->window_base;
						const reg_insn* const past = pc + 2 + pc[1].sbx();
						pc += words;
						if (budget_tick_ == 0 && pc != past) [[unlikely]] { goto L_loop_polled; }
						continue;
					}
					if (words == -2) [[unlikely]] { goto L_op_failed; }
				}
			}
			op_depth = static_cast<uint16_t>(pc->a() - operand_base);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_decl_v: {
			if constexpr (!Hooked) {
				script_value& from = slots[pc->a()];
				script_value& to = slots[pc->b()];
				if (from.header_word() == rc->landings[pc->c()].word && value_stack::dtor_elidable(to) && reg_detail::made_by_script(from)) [[likely]] {
					to.unchecked_land_word(from.unchecked_payload_bits(), rc->landings[pc->c()].lands);
					from.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			if constexpr (!Hooked) {
				if (reg_decl_as_is(*fr, op_ip, *pc)) [[likely]] {
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
					goto L_next;
				}
			}
			op_depth = static_cast<uint16_t>(pc->a() - operand_base + 1);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_this_step: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				script_value* cell = frame_this_field(*fr, pc->b() + 1u);
				if (cell && cell->header_word() == int_hdr) [[likely]] {
					const script_int old = cell->unchecked_int_payload();
					script_int stepped = 0;
					if ((pc->c() & k_step_up) ? ints::try_add(old, 1, stepped) : ints::try_sub(old, 1, stepped)) [[likely]] {
						cell->unchecked_land_word(stepped, int_hdr);
						if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { pc += 2; continue; }
						slots[a].unchecked_land_word((pc->c() & k_step_old) ? old : stepped, int_hdr);
						goto L_next;
					}
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_this_compound:
		case reg_op::r_slot_compound: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				if (script_value* cell = pc->op() == reg_op::r_this_compound ? frame_this_field(*fr, pc->b() + 1u) : &slots[pc->b()]) [[likely]] {
					const script_value& v = slots[a];
					const uint32_t kind = pc->c();
					if (reg_detail::compound_number(*cell, v, kind, int_hdr, any_int_hdr)) [[likely]] {
						if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { pc += 2; continue; }
						slots[a].assign_trivial(*cell);
						goto L_next;
					}
					const bool own_text = pc->op() == reg_op::r_slot_compound ? cell->raw_storage_index() == script_value::TYPEID_STRING : cell->header_word() == word_of_kind_[script_value::TYPEID_STRING];
					if (kind == compound_plus && own_text && !limits_->memory_tripped() &&
					           (v.raw_storage_index() == script_value::TYPEID_STRING || v.raw_storage_index() == script_value::TYPEID_CHAR)) {
						append_text_in_place(*cell, v, pc->op() == reg_op::r_this_compound || v.raw_storage_index() == script_value::TYPEID_CHAR);   // compound_append_string, field_cell_text_append
						const bool popped = pc[1].op() == reg_op::r_load_null && pc[1].a() == a;
						if (popped) { JAI_REG_RELEASE(a); } else { slots[a] = *cell; }
						if (is_unwinding_) [[unlikely]] { goto L_unwind; }
						pc += popped ? 2 : 1;
						continue;
					}
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 1);
			op_ahead = pc + 1;
			if (pc->op() == reg_op::r_slot_compound) { goto L_write_op; }
			goto L_stack_op;
		}
		case reg_op::r_field_get_ic: {
			const uint8_t a = pc->a();
			const reg_ic_site& site = rc->ic_sites[pc->bx()];   // the slow path reads the word's index again: the case keeps no register for it
			const uint8_t obj_r = site.obj_reg;   // the object's position: a, a local's slot, or a temporary a read into a local went through (released after the read)
			if constexpr (!Hooked) {
				const script_value* obj = &slots[obj_r];
				const script_value* field = nullptr;
				if (obj->raw_storage_index() == script_value::TYPEID_REFERENCE) {   // an inline array's element or a slot's object here, any other by one call
					const script_value& ref = *obj;
					const auto* const place = reg_detail::placed_cells(ref);
					obj = place ? nullptr : reg_detail::quiet_referent(ref);
					if (place && site.cached_cd == place->elem_cd && site.cached_slot < place->elem_stride) [[likely]] {
						assert(site.cached_epoch == place->elem_cd->method_epoch() && "a class changed under a warm site");
						field = place->elem_cells + site.cached_slot;
					} else if (!obj) {
						field = reg_detail::site_ref_field(*rc, ref, site);
					}
				}
				if (obj && obj->raw_storage_index() == script_value::TYPEID_OBJECT) {
					if (script_value::object_holder* const h = obj->unchecked_object_handle().get(); h && h->is_instance()) [[likely]] {
						class_instance* const inst = h->unchecked_instance();
						const class_definition* const cd = inst->get_class_definition();
						if (cd && site.cached_cd == cd) [[likely]] {
							assert(site.cached_epoch == cd->method_epoch() && site.cached_slot != 0xFFFFFFFFu && "a class changed under a warm site");
							field = inst->field_slot_value(site.cached_slot);
						} else if (cd) {   // no test of the site's own class here: the compare above keeps it in memory
							field = reg_detail::site_field_of_row(*rc, site, *inst, cd);
						}
					}
				}
				if (field) [[likely]] {
					const uint64_t hdr = field->header_word();
					const size_t kind = script_value::header_kind(hdr);
					if (hdr == word_of_kind_[site.expected_scalar_typeid] || ((site.scalar_kinds >> kind) & 1u)) [[likely]] {   // the word a typed site names, or any scalar
						const int64_t bits = field->unchecked_payload_bits();
						if (obj_r == a) {
							JAI_REG_LAND_WORD(a, bits, hdr);
						} else {
							assert(value_stack::dtor_elidable(slots[a]));
							JAI_REG_RELEASE_POS(obj_r);   // a temporary the read went through: R[a], a local, keeps its value where the destructor raises
							slots[a].unchecked_land_word(bits, hdr);
						}
						goto L_next;
					}
					if (kind != script_value::TYPEID_REFERENCE && kind != script_value::TYPEID_INVALID && !site.expected_scalar_typeid) [[likely]] {
						if (obj_r == a) {
							script_value copy = make_null();
							script_value::unchecked_copy_over_trivial(&copy, *field);
							JAI_REG_LAND_VALUE(a, copy);
						} else {
							assert(value_stack::dtor_elidable(slots[a]));
							script_value::unchecked_copy_over_trivial(&slots[a], *field);
							JAI_REG_RELEASE_POS(obj_r);
						}
						goto L_next;
					}
				}
			}
			if constexpr (!Hooked) {
				if (site.component != k_no_component) {
					if (const int landed = reg_component_read(*fr, pc, slots, site)) {
						if (landed == 1) [[likely]] { goto L_next; }
						slots = stack_.data() + fr->window_base;
						if (is_unwinding_) [[unlikely]] { goto L_unwind; }
						goto L_slow_step;
					}
				}
			}
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			if (exec_reg_field_get_slow(*fr, JAI_REG_SYNC_IP(pc), a, pc->bx()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }   // the value stands at the read's own position, which obj_r may be
			if (obj_r != a) { JAI_REG_RELEASE_POS(obj_r); }
			goto L_slow_step;
		}
		case reg_op::r_arr_get_v:
			elem_cont = nullptr;
		L_arr_get: {   // a number, a bool, a char or an untyped array's plain value is read here, every other element by reg_element_read
			const script_value* const lent = elem_cont;   // the array read where it lives: R[b] (which is R[a]) holds nothing, so nothing releases it
			bool valued = false;
			int words = 0;
			if constexpr (!Hooked) {
				const uint8_t a = pc->a(), b = pc->b();
				const script_value* cont = lent ? lent : &slots[b];
				if (cont->raw_storage_index() == script_value::TYPEID_REFERENCE) { cont = named_container(*cont); }
				const script_value& at = slots[pc->c()];
				if (cont && at.raw_storage_index() == script_value::TYPEID_INT) [[likely]] {
					const uint32_t word = static_cast<uint32_t>(pc - code_base);
					uint32_t flags = rc->word_notes[word] & k_note_flags;
					if (flags & index_flag_lvalue_shape) {
						if (const uint32_t argument = rc->element_argument(word)) {
							words = reg_element_argument(*fr, pc, argument, lent, *cont, static_cast<size_t>(at.unchecked_int_payload()));
							if (words > 0) { goto L_element_read; }
							if ((valued = words < 0)) { flags &= ~index_flag_lvalue_shape; }
						} else if (pc[1].op() == reg_op::r_decl_v && pc[1].a() == a && cont == (lent ? lent : &slots[b])) {   // a declaration copies the element: a plain word is its copy
							flags &= ~index_flag_lvalue_shape;
						}
					}
					script_int bits = 0;
					if (const uint64_t hdr = reg_detail::element_word(*cont, static_cast<size_t>(at.unchecked_int_payload()), flags, has_custom_binary_ops_, word_of_kind_, bits)) [[likely]] {
						if (b != a) { JAI_REG_RELEASE_POS(b); }
						JAI_REG_LAND_WORD(a, bits, hdr);
						goto L_next;
					}
				}
			}
			if constexpr (!Hooked) {
				if (pc[1].names_element() && reg_rename_element(*fr, pc, lent)) {
					++pc;
					goto L_next;
				}
			}
			words = rc->word_notes[pc - code_base] & k_note_copied ? reg_leaf_element(*fr, pc, lent) : reg_element_read(*fr, pc, lent, !Hooked, valued);
		L_element_read:
			if (words <= 0) [[unlikely]] {
				if (words) { goto L_leaf_exit; }
				goto L_op_failed;
			}
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			pc += words;
			goto L_kept_next;
		}
		case reg_op::r_arr_set_v: {   // a[i] = v where the element lives, else the source op on its operands' positions
			if constexpr (Hooked) { reg_arr_set_operands(*fr, pc); }
			else if ((op_ahead = reg_arr_set(*fr, pc, slots))) [[likely]] { goto L_element_done; }
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(static_cast<uint8_t>(pc[1].raw) - operand_base + 3);
			op_ahead = pc + 2;
			goto L_stack_op;
		}
		case reg_op::r_elem_put: {   // a[i] = v; or a[i] = b[j]; whole, over the arrays where they are kept. Anything else is the words after it
			if constexpr (!Hooked) {
				if ((op_ahead = reg_elem_put(*fr, pc, slots))) [[likely]] {
					if (op_ahead == pc) [[unlikely]] { goto L_op_failed; }
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
					pc = op_ahead;
					goto L_kept_next;
				}
			}
			pc += 2;
			continue;
		}

		// ---- Native Calls & Probes ----
		case reg_op::r_probe_callee: {
			const uint8_t a = pc->a();
			const uint16_t bx = pc->bx();
			const reg_call_site& cs = rc->call_sites[bx];
			const reg_call_runtime& rt = rc->call_runtime[bx];
			if (a == k_reg_none) {
				if constexpr (!Hooked) {
					if (rt.kind == 1 && reg_callee_stands(*fr, rt)) [[likely]] {
						const bool scope_ok = reg_free_name_reads_global(*fr, rt);
						if (scope_ok) [[likely]] {
							fr->probe_words[cs.callee_reg] = reinterpret_cast<uintptr_t>(rt.cached_plan) | rt.probe_tag;
							if (cs.flags & k_rcall_parks) [[unlikely]] { reg_probe_word_to_pending(*fr, rt.site_idx, fr->probe_words[cs.callee_reg]); }
							++pc;
							continue;
						}
					} else if (rt.kind == 4 && reg_callee_stands(*fr, rt) && engine_ && engine_->class_definition_epoch() == rt.cached_class_epoch &&
					           cs.cached_cd && cs.cached_cd->method_epoch() == rt.cached_method_epoch) [[likely]] {
						const bool scope_ok = reg_free_name_reads_global(*fr, rt);
						if (scope_ok) [[likely]] {
							fr->probe_words[cs.callee_reg] = reinterpret_cast<uintptr_t>(rt.cached_identity) | k_probe_word_ctor;
							if (cs.flags & k_rcall_parks) [[unlikely]] { reg_probe_word_to_pending(*fr, rt.site_idx, fr->probe_words[cs.callee_reg]); }
							++pc;
							continue;
						}
					} else if (rt.kind == 2 && fr->this_inst && fr->this_cd &&
					           fr->this_inst->get_class_definition() == fr->this_cd) [[likely]] {
						assert(fr->this_gen == *layout_gen_ && "a layout move left a frame bound");
						const reg_method_target to(cs, rt, fr->this_cd);
						if (to.level && (to.field_free || !fr->this_inst->has_field(cs.name_id))) [[likely]] {
							fr->probe_words[cs.callee_reg] = reinterpret_cast<uintptr_t>(to.level) | k_probe_word_method;
							if (cs.flags & k_rcall_parks) [[unlikely]] { reg_probe_word_to_pending(*fr, rt.site_idx, fr->probe_words[cs.callee_reg]); }
							++pc;
							continue;
						}
					} else if (rt.kind == 5) {
						if (const script_value* const callee = reg_value_callee(*fr, cs, rt)) [[likely]] {
							fr->probe_words[cs.callee_reg] = 0;
							pending_callees_.emplace_back().value = *callee;
							++pc;
							continue;
						}
					}
				}
				fr->probe_words[cs.callee_reg] = 0;   // the general probe leaves a pending entry
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				if (exec_reg_probe_direct_slow(*fr, bx) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				goto L_slow_step;
			}
			// Method or builtin receiver probe (op_probe_member b == 0)
			if constexpr (!Hooked) {
				if (rt.builtin_probe_kinds) {
					const script_value& raw_rv = slots[a];
					if (const script_value* const rv = raw_rv.raw_storage_index() != script_value::TYPEID_REFERENCE ? &raw_rv
					                                   : lane_deref_silent(raw_rv) ? reg_detail::silent_referent(raw_rv) : nullptr) [[likely]] {
						const size_t k = rv->raw_storage_index();
						const uint8_t kb = k == script_value::TYPEID_ARRAY ? 2u : k == script_value::TYPEID_STRING ? 1u : k == script_value::TYPEID_MAP ? 4u : 0u;
						if (rt.builtin_probe_kinds & kb) [[likely]] {
							++pc;
							continue;
						}
					}
				}
				if (reg_detail::kept_method_plan(cs, rt, slots[a])) [[likely]] {
					++pc;
					continue;
				}
			}
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			if (exec_reg_probe_member_slow(*fr, bx, a) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			goto L_slow_step;
		}
		case reg_op::r_call_direct: {
			const uint8_t arg_base = pc->a();
			const uint16_t bx = pc->bx();
			const reg_call_site& cs = rc->call_sites[bx];
			const reg_call_runtime& rt = rc->call_runtime[bx];
			if constexpr (!Hooked) {
				if (rt.kind == 1 && cs.cached_reg) [[likely]] {
					bool callee_ok = false;
					uint64_t probed = rt.probe_tag;   // the tag alone: a callee's address may hold the bit of k_probe_word_parked
					if (cs.flags & k_rcall_probed) {
						const uint64_t word = fr->probe_words[cs.callee_reg];
						callee_ok = word == (reinterpret_cast<uintptr_t>(rt.cached_plan) | rt.probe_tag);
						if (!word && !pending_callees_.empty() && ((cs.flags & k_rcall_overloads) ? pending_callees_.back().host_fn == rt.cached_identity : pending_callees_.back().fn == cs.cached_fn) &&
						    !pending_callees_.back().pin && !pending_callees_.back().staged_slots) [[unlikely]] {
							callee_ok = true;   // its probe left the pending entry
							probed = k_probe_word_parked;
						}
					} else {
						const bool scope_ok = reg_free_name_reads_global(*fr, rt);
						callee_ok = scope_ok && reg_callee_stands(*fr, rt);
					}
					if (cs.flags & k_rcall_overloads) [[unlikely]] {
						callee_ok = callee_ok && reg_take_overload(*fr, bx, fr->window_base + arg_base, probed);
					} else if ((cs.flags & k_rcall_tail) && cs.cached_reg == rc && callee_ok) [[unlikely]] {
						const reg_tail tail = reg_self_tail_call(*fr, bx, arg_base, (probed & k_probe_word_parked) != 0, pc);
						if (tail == reg_tail::again) {
							slots = stack_.data() + fr->window_base;
							if (is_unwinding_) [[unlikely]] { goto L_unwind; }   // an old value's destructor raised
							pc = code_base + (operand_base - rc->frame_slots);   // past the loop constants, which stand
							goto L_slow_next;
						}
						callee_ok = tail == reg_tail::push;
					}
					if (callee_ok && reg_call_room() &&
					    JAI_REG_BIND_ARGS(rt.cached_body->entry_plan.table, cs.cached_fn->parameters(), *rt.cached_body,
					                       fr->code->call_sites[rt.site_idx], fr->window_base + arg_base, cs.argc)) [[likely]] {
						if (probed & k_probe_word_parked) [[unlikely]] { pending_callees_.pop_back(); }
						JAI_REG_FRAME(reg_push_function(*fr, *rc, {*cs.cached_fn, rt.cached_body, rt.call_ip, pc->a(), pc->a(), cs.argc, (probed & k_probe_word_stands) != 0}, pc, cs.ret_land));
						pc = code_base;
						continue;
					}
				} else if (rt.kind == 2 && fr->this_inst && fr->this_cd &&
				           fr->this_inst->get_class_definition() == fr->this_cd) [[likely]] {
					assert(fr->this_gen == *layout_gen_ && "a layout move left a frame bound");
					const reg_method_target to(cs, rt, fr->this_cd);
					bool callee_ok = false, parked = false;
					if (!to.form) {
					} else if (cs.flags & k_rcall_probed) {
						const uint64_t probed = fr->probe_words[cs.callee_reg];
						callee_ok = probed == (reinterpret_cast<uintptr_t>(to.level) | k_probe_word_method);
						if (!probed && !pending_callees_.empty() && pending_callees_.back().method && pending_callees_.back().method->cls.get() == to.level && !pending_callees_.back().staged_slots) [[unlikely]] {
							callee_ok = true;   // its probe left the pending entry
							parked = true;
						}
					} else {
						callee_ok = to.field_free || !fr->this_inst->has_field(cs.name_id);
					}
					if (callee_ok && environment_.get() == to.plan->definition_env.get() &&
					    fr->locals && fr->locals->this_object_ptr &&
					    fr->locals->this_object_ptr->raw_storage_index() == script_value::TYPEID_OBJECT &&
					    reg_call_room() &&
					    JAI_REG_BIND_ARGS(to.plan->table, to.plan->decl->parameters, *to.body,
					                       fr->code->call_sites[rt.site_idx], fr->window_base + arg_base, cs.argc)) [[likely]] {
						if (parked) [[unlikely]] { pending_callees_.pop_back(); }
						JAI_REG_FRAME(reg_push_method(*fr, *rc, pc, to, fr->this_inst, *fr->locals->this_object_ptr, fr->window_base + arg_base));
						pc = code_base;
						continue;
					}
				} else if (rt.kind == 4) {
					const reg_ctor_outcome out = reg_call_direct_ctor(ctx, *fr, rc, bx, arg_base, static_cast<uint32_t>(pc + 1 - code_base));
					if (out == reg_ctor_outcome::entered_reg) [[likely]] { JAI_REG_RELOAD(); continue; }
					if (out == reg_ctor_outcome::finished) { slots = stack_.data() + fr->window_base; ++pc; continue; }
						if (out == reg_ctor_outcome::pushed) { pc += 2; continue; }
					if (out == reg_ctor_outcome::unwinding) [[unlikely]] { goto L_unwind; }
					if (out == reg_ctor_outcome::failed) [[unlikely]] { goto L_op_failed; }
				} else if (rt.kind == 5) {
					const reg_ctor_outcome out = reg_call_slot_fn(ctx, *fr, rc, bx, arg_base, static_cast<uint32_t>(pc + 1 - code_base));
					if (out == reg_ctor_outcome::entered_reg) [[likely]] { JAI_REG_RELOAD(); continue; }
					if (out == reg_ctor_outcome::unwinding) [[unlikely]] { goto L_unwind; }
					if (out == reg_ctor_outcome::failed) [[unlikely]] { goto L_op_failed; }
				}
			}
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			if (exec_reg_call_direct_slow(*fr, rc, bx, arg_base) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (switch_to_) { goto L_switched; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			{
				const size_t need = fr->window_base + pos_end;
				if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
				stack_.fill_zero_short_to(need);
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
			}
			goto L_slow_step;
		}
		case reg_op::r_call_method: {
			const uint8_t arg_base = pc->a();
			const uint16_t bx = pc->bx();
			const reg_call_site& cs = rc->call_sites[bx];
			const reg_call_runtime& rt = rc->call_runtime[bx];
			if constexpr (!Hooked) {
				if (rt.kind == 3) [[likely]] {
					const uint8_t recv_reg = cs.recv_reg;
					const script_value& rv = slots[recv_reg];
					if (rv.raw_storage_index() == script_value::TYPEID_OBJECT || reg_receiver_named(cs, rt, slots[recv_reg])) [[likely]] {
						script_value::object_holder* const h = rv.unchecked_object_handle().get();
						if (h && h->is_instance()) [[likely]] {
							class_instance* const inst = h->unchecked_instance();
							const class_definition* const cd = inst->get_class_definition();
							reg_method_target to(cs, rt, cd);
							if (!to.form && to.plan && (to.plan = reg_take_method(fr->code->call_sites[rt.site_idx], cd, fr->window_base + arg_base, cs.argc, to.binds))) [[unlikely]] {   // several overloads take the count
								to.body = to.plan->body.get();
								to.form = to.body->reg_body.get();
							}
							if (to.form && (to.field_free || !inst->has_field(cs.name_id)) &&
							    reg_call_room() &&
							    JAI_REG_BIND_ARGS(to.plan->table, to.plan->decl->parameters, *to.body,
							                       fr->code->call_sites[rt.site_idx], fr->window_base + arg_base, cs.argc)) [[likely]] {
								JAI_REG_FRAME(reg_push_method(*fr, *rc, pc, to, inst, slots[recv_reg], fr->window_base + recv_reg));
								pc = code_base;
								continue;
							}
						}
					}
				} else if (rt.kind == 5) {
					const reg_ctor_outcome out = reg_call_method_field(ctx, *fr, rc, bx, arg_base, static_cast<uint32_t>(pc + 1 - code_base));
					if (out == reg_ctor_outcome::entered_reg) [[likely]] { JAI_REG_RELOAD(); continue; }
				}
			}
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			if (exec_reg_call_method_slow(*fr, rc, bx, arg_base) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (switch_to_) { goto L_switched; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			{
				const size_t need = fr->window_base + pos_end;
				if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
				stack_.fill_zero_short_to(need);
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
			}
			goto L_slow_step;
		}
		case reg_op::r_construct: {
			const uint8_t arg_base = pc->a();
			const uint16_t bx = pc->bx();
			if constexpr (!Hooked) {
				const reg_ctor_runtime& rt = rc->ctor_runtime[bx];
				if (rt.ctor_kind == 3 && engine_ && engine_->class_definition_epoch() == rt.cached_class_epoch) [[likely]] {
					const uint8_t dst = rc->ctor_sites[bx].ret_dst;
					if (dst != k_reg_none) {
						JAI_REG_LAND_WORD(dst, rt.cached_bits, rt.cached_hdr);
					}
					goto L_next;
				}
			}
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			const reg_ctor_outcome out = reg_exec_construct(ctx, *fr, rc, bx, arg_base, static_cast<uint32_t>(pc + 1 - code_base));
			if (out == reg_ctor_outcome::entered_reg) [[likely]] { JAI_REG_RELOAD(); continue; }
			if (out == reg_ctor_outcome::finished) [[likely]] { slots = stack_.data() + fr->window_base; goto L_slow_step; }
			if (out == reg_ctor_outcome::pushed) { pc += 2; goto L_slow_next; }
			if (out == reg_ctor_outcome::unwinding) [[unlikely]] { goto L_unwind; }
			if (out == reg_ctor_outcome::failed) [[unlikely]] { goto L_op_failed; }
			if (switch_to_) { goto L_switched; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			{
				const size_t need = fr->window_base + pos_end;
				if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
				stack_.fill_zero_short_to(need);
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
			}
			goto L_slow_step;
		}
		case reg_op::r_call_val: {
			const uint8_t arg_base = pc->a();
			const uint16_t bx = pc->bx();
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			const reg_ctor_outcome out = reg_exec_call_val(ctx, *fr, rc, bx, arg_base, static_cast<uint32_t>(pc + 1 - code_base));
			if (out == reg_ctor_outcome::entered_reg) [[likely]] { JAI_REG_RELOAD(); continue; }
			if (out == reg_ctor_outcome::unwinding) [[unlikely]] { goto L_unwind; }
			if (out == reg_ctor_outcome::failed) [[unlikely]] { goto L_op_failed; }
			if (switch_to_) { goto L_switched; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			{
				const size_t need = fr->window_base + pos_end;
				if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
				stack_.fill_zero_short_to(need);
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
			}
			goto L_slow_step;
		}
		case reg_op::r_place_arg: {
			const uint8_t a = pc->a();
			const reg_place_arg& row = rc->place_args[pc->bx()];
			assert(value_stack::dtor_elidable(slots[a]) && fr->window_backed);
			const int64_t place = reg_argument_place(*fr, row, slots[row.local], fr->window_base + a);
			if (place) [[likely]] {
				slots[a].unchecked_land_word(place, row.placed);
				++pc;
			} else {
				reg_unplace_args(*rc, row.site, fr->window_base, static_cast<size_t>(pc - code_base));   // and the word is the load it was
			}
			continue;
		}
		case reg_op::r_capture_arg: {
			const uint8_t a = pc->a(), form = pc->b(), depth = pc->c();
			if constexpr (!Hooked) {
				if ((!(form & k_capture_place) && !detail::capture_candidate(slots[a], form & k_capture_kind_mask)) ||
				    ((form & (k_capture_probed | k_capture_receiver)) == k_capture_receiver ? detail::receiver_path::stands(slots[a], (form & k_capture_receiver_any) != 0)
				                                                                            : reg_capture_settled(*fr, fr->code->code[rc->source_ips[pc - code_base]], form, slots[a]))) [[likely]] {
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = depth;
			op_ahead = pc + 1;
			goto L_stack_op;   // a place it binds may box a local, and the frame leaves its registers
		}
		case reg_op::r_call_builtin: {   // what typed_words::method_called left
			const uint16_t bx = pc->bx();
			const uint8_t arg_reg = pc->a();
			if constexpr (!Hooked) {
				const uint8_t recv_reg = rc->builtin_sites[bx].recv_reg;
				if (const uint32_t method_pc = rc->builtin_runtime[bx].method_pc; method_pc && slots[recv_reg].raw_storage_index() == script_value::TYPEID_OBJECT) {
					pc = code_base + method_pc;
					continue;
				}
			}
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			if (exec_reg_call_builtin_slow(*fr, rc, bx, arg_reg) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (switch_to_) { goto L_switched; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			{
				const size_t need = fr->window_base + pos_end;
				if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
				stack_.fill_zero_short_to(need);
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
			}
			goto L_slow_step;
		}

		// ---- Returns & halt ----
		case reg_op::r_ret_s: {
			if constexpr (!Hooked) {
				const bool plain = fr->plain_exit == 1;
				if (plain || call_records_top_ > ctx.records_base) [[likely]] {
					call_record& rec = plain ? record_of(*fr) : *call_records_[call_records_top_ - 1];
					if (plain || (&rec.f == fr && rec.reg_call && rec.env_lazy && !rec.locals.boxed_cells && !rec.ctor_exit &&
					              !rec.ctor_frame && !rec.ctor_result_stamp && rec.caller->reg)) [[likely]] {
						const script_value& src_v = slots[pc->a()];
						const uint64_t hdr = src_v.header_word();
						const uint64_t want = ret_word_of_conv_[rec.return_conv_class];
						if (want == 0 || hdr == want || (rec.return_conv_class == static_cast<uint8_t>(return_conv::unclassified) && !rec.return_type)) [[likely]] {
							if (plain) [[likely]] {
								ret_bits = src_v.unchecked_payload_bits();
								ret_hdr = hdr;
								goto L_plain_return;
							}
							if (fr->plain_exit == k_scoped_exit) {
								ret_bits = src_v.unchecked_payload_bits();
								ret_hdr = hdr;
								goto L_scoped_return;
							}
							script_value ret_val = make_null();
							ret_val.assign_trivial(src_v);
							const reg_return popped = reg_pop_to_caller(ctx, rec, ret_val, true, false, pc);
							if (popped != reg_return::resumed) [[unlikely]] {
								if (popped == reg_return::trampoline) { return {}; }
								goto L_unwind;
							}
							JAI_REG_RELOAD();
							continue;
						}
					}
				} else {
					const script_value& src_v = slots[pc->a()];
					const uint64_t hdr = src_v.header_word();
					const auto conv = static_cast<return_conv>(fr->return_conv_class);
					const bool identity = (conv == return_conv::none)
					                   || (conv == return_conv::unclassified && !fr->return_type)
					                   || (conv == return_conv::prim_int && hdr == int_hdr)
					                   || (conv == return_conv::prim_float && hdr == float_hdr)
					                   || (conv == return_conv::prim_bool && hdr == bool_hdr);
					if (identity && return_value_ && value_stack::dtor_elidable(*return_value_)) [[likely]] {
						return_value_->assign_trivial(src_v);
						has_return_value_ = true;
						return {};
					}
				}
			}
			bool entry_done = false;
			if (exec_reg_ret_s(ctx, JAI_REG_SYNC_IP(pc), pc->a(), entry_done) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (entry_done) { return {}; }
			goto L_frame_returned;
		}
		case reg_op::r_ret_v: {
			if constexpr (!Hooked) {
				const bool plain = fr->plain_exit == 1;
				if (plain || call_records_top_ > ctx.records_base) [[likely]] {
					call_record& rec = plain ? record_of(*fr) : *call_records_[call_records_top_ - 1];
					if (plain || (&rec.f == fr && rec.reg_call && rec.env_lazy && !rec.locals.boxed_cells && !rec.ctor_exit &&
					              !rec.ctor_frame && !rec.ctor_result_stamp && rec.caller->reg)) [[likely]] {
						script_value& src_v = slots[pc->a()];
						const size_t ri = src_v.raw_storage_index();
						if (ri == script_value::TYPEID_REFERENCE) {
							if (plain && static_cast<return_conv>(rec.return_conv_class) == return_conv::ref && reg_detail::declared_reference_returns(src_v, fr->this_inst, rec.return_type.get())) {
								ret_bits = src_v.unchecked_payload_bits();
								ret_hdr = src_v.header_word();
								src_v.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
								goto L_plain_return;
							}
						} else if (!(rec.method_result_anchor && ri == script_value::TYPEID_OBJECT && src_v.is_non_owning_object())) [[likely]] {
							const uint32_t sip = rc->source_ips[pc - code_base];
							const vm_instruction& src_ins = fr->code->code[sip];
							if ((pc->c() != 0 ? src_ins.b : src_ins.c) && !detail::return_value_plain(src_v) && !reg_return_stands(*fr, src_v, pc->c() != 0 ? src_ins.c : k_invalid_u32)) {
								const reg_return popped = reg_return_object(ctx, rec, pc, src_ins);
								if (popped == reg_return::resumed) [[likely]] {
									JAI_REG_RELOAD();
									continue;
								}
								if (popped == reg_return::trampoline) { return {}; }
								if (popped == reg_return::unwinding) { goto L_unwind; }
							} else {
								const uint64_t hdr = src_v.header_word();
								const uint64_t want = ret_word_of_conv_[rec.return_conv_class];
								bool identity = want == 0 || hdr == want;
								if (!identity) {
									const auto conv = static_cast<return_conv>(rec.return_conv_class);
									identity = (rec.return_type ? (rec.return_type->is_enum && ri == script_value::TYPEID_INT && src_v.type_info_raw() == rec.return_type->enum_value_type)
									                            : conv == return_conv::unclassified)
									        || (conv == return_conv::prim_shared && ((ri == script_value::TYPEID_OBJECT && src_v.type_info_raw() == rec.return_type.get()) ||
									                                            reg_handle_returns(src_v, rec.return_type)))
									        || (pc->c() == 0 && pc->b() == return_mode_converted);
								}
								if (identity) [[likely]] {
									if (plain) [[likely]] {
										ret_bits = src_v.unchecked_payload_bits();
										ret_hdr = src_v.header_word();   // reg_handle_returns may have stamped it
										src_v.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
										goto L_plain_return;
									}
									if (fr->plain_exit == k_scoped_exit) {
										ret_bits = src_v.unchecked_payload_bits();
										ret_hdr = src_v.header_word();
										src_v.unchecked_land_trivial(script_value::TYPEID_NULL, 0, nullptr);
										goto L_scoped_return;
									}
									const bool trivial = src_v.trivially_copies();
									script_value ret_val = std::move(src_v);
									const reg_return popped = reg_pop_to_caller(ctx, rec, ret_val, trivial, false, pc);
									if (popped != reg_return::resumed) [[unlikely]] {
										if (popped == reg_return::trampoline) { return {}; }
										goto L_unwind;
									}
									JAI_REG_RELOAD();
									continue;
								}
							}
						}
					}
				}
			}
			bool entry_done = false;
			if (exec_reg_ret_v(ctx, JAI_REG_SYNC_IP(pc), pc->a(), pc->b(), pc->c() != 0, entry_done) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (entry_done) { return {}; }
			goto L_frame_returned;
		}
		case reg_op::r_ret_void: {
			if constexpr (!Hooked) {
				const bool plain = fr->plain_exit == 1;
				if (plain || call_records_top_ > ctx.records_base) [[likely]] {
					call_record& rec = plain ? record_of(*fr) : *call_records_[call_records_top_ - 1];
					const auto conv = static_cast<return_conv>(rec.return_conv_class);
					if (plain && (conv == return_conv::none || (conv == return_conv::unclassified && !rec.return_type))) [[likely]] {
						ret_bits = 0;
						ret_hdr = 0;
						goto L_plain_return;
					}
					if (&rec.f == fr && rec.reg_call && rec.env_lazy && !rec.locals.boxed_cells &&
					    (rec.ctor_frame ? (rec.ctor_exit == ctor_exit_context) : (!rec.ctor_exit && !rec.ctor_result_stamp)) &&
					    rec.caller->reg &&
					    (conv == return_conv::none || (conv == return_conv::unclassified && !rec.return_type))) [[likely]] {
						if (fr->plain_exit == k_scoped_exit) {
							ret_bits = 0;
							ret_hdr = 0;
							goto L_scoped_return;
						}
						script_value ret_val = make_null();
						const reg_return popped = reg_pop_to_caller(ctx, rec, ret_val, true, true, pc);
						if (popped != reg_return::resumed) [[unlikely]] {
							if (popped == reg_return::trampoline) { return {}; }
							goto L_unwind;
						}
						JAI_REG_RELOAD();
						continue;
					}
				}
			}
			bool entry_done = false;
			if (exec_reg_ret_void(ctx, JAI_REG_SYNC_IP(pc), entry_done) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (entry_done) { return {}; }
			goto L_frame_returned;
		}
		case reg_op::r_halt: {
			if constexpr (!Hooked) {
				const bool plain = fr->plain_exit == 1;
				if (plain || call_records_top_ > ctx.records_base) [[likely]] {
					call_record& rec = plain ? record_of(*fr) : *call_records_[call_records_top_ - 1];
					const auto conv = static_cast<return_conv>(rec.return_conv_class);
					if (plain && (conv == return_conv::none || (conv == return_conv::unclassified && !rec.return_type))) [[likely]] {
						ret_bits = 0;
						ret_hdr = 0;
						goto L_plain_return;
					}
					if (&rec.f == fr && rec.reg_call && rec.env_lazy && !rec.locals.boxed_cells &&
					    (rec.ctor_frame ? (rec.ctor_exit == ctor_exit_context) : (!rec.ctor_exit && !rec.ctor_result_stamp)) &&
					    rec.caller->reg &&
					    (conv == return_conv::none || (conv == return_conv::unclassified && !rec.return_type))) [[likely]] {
						if (fr->plain_exit == k_scoped_exit) {
							ret_bits = 0;
							ret_hdr = 0;
							goto L_scoped_return;
						}
						script_value ret_val = make_null();
						const reg_return popped = reg_pop_to_caller(ctx, rec, ret_val, true, true, pc);
						if (popped != reg_return::resumed) [[unlikely]] {
							if (popped == reg_return::trampoline) { return {}; }
							goto L_unwind;
						}
						JAI_REG_RELOAD();
						continue;
					}
				}
			}
			bool entry_done = false;
			if (exec_reg_halt(ctx, JAI_REG_SYNC_IP(pc), entry_done) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (entry_done) { return {}; }
			goto L_frame_returned;
		}

		case reg_op::r_yield: {
			assert(call_records_top_ == ctx.records_base);
			if (exec_reg_yield(*fr, JAI_REG_SYNC_IP(pc), pc->a()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			return {};
		}

		// ---- math:: over plain numbers ----
		JAI_RUN_TYPED(math_f, )
		case reg_op::r_math_many: typed_words::math_many(pc, slots, word_of_kind_); pc += 2; continue;
		case reg_op::r_vec_make: {
			if (!reg_detail::vec_make(slots, pc, engine_)) [[unlikely]] { goto L_guard_failed; }
			pc += 2;
			continue;
		}
		case reg_op::r_step_v: {   // exec_incdec's own rows for a slot: the step keeps the kind and the stamp the slot holds
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				script_value& cell = slots[pc->b()];
				const uint64_t hdr = cell.header_word();
				if (hdr == int_hdr || hdr == any_int_hdr || hdr == script_value::TYPEID_INT) [[likely]] {   // vm_backend::int_plain
					const script_int old = cell.unchecked_int_payload();
					script_int stepped = 0;
					if ((pc->c() & k_step_up) ? ints::try_add(old, 1, stepped) : ints::try_sub(old, 1, stepped)) [[likely]] {
						cell.unchecked_set_int_payload(stepped);
						if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { pc += 2; continue; }
						slots[a].unchecked_land_word((pc->c() & k_step_old) ? old : stepped, int_hdr);
						goto L_next;
					}
				} else if (script_value::header_kind(hdr) == script_value::TYPEID_FLOAT) {
					const script_float old = cell.unchecked_float_payload();
					const script_float stepped = old + ((pc->c() & k_step_up) ? 1.0 : -1.0);
					cell.unchecked_set_payload_bits(std::bit_cast<int64_t>(stepped));
					if (pc[1].op() == reg_op::r_load_null && pc[1].a() == a) { pc += 2; continue; }
					slots[a].unchecked_land_word(std::bit_cast<int64_t>((pc->c() & k_step_old) ? old : stepped), float_hdr);
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base);
			op_ahead = pc + 1;
			goto L_write_op;
		}
		case reg_op::r_dyn_cast: {
			const uint8_t a = pc->a();
			if constexpr (!Hooked) {
				if (slots[a].raw_storage_index() == script_value::TYPEID_OBJECT && reg_dynamic_cast(*fr, pc->bx(), slots[a])) [[likely]] {
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + 1);
			op_ahead = pc + 1;
			goto L_stack_op;
		}
		case reg_op::r_scalar_v: {
			const uint8_t a = pc->a(), form = pc->b();
			if constexpr (!Hooked) {
				if (reg_scalar_rows(&slots[a], form, pc->c())) [[likely]] {
					goto L_next;
				}
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(a - operand_base + (form & k_scalar_count));
			op_ahead = pc + 1;
			goto L_stack_op;
		}

		// ---- Paths, compound element stores & stores through a reference ----
		case reg_op::r_field_path: {   // a.b[i].c: the last link's field, found through what the links before it name, lands as FIELD_GET_IC's does
			if constexpr (!Hooked) {
				if (const int landed = reg_field_path(*fr, pc, slots, rc->ic_sites[pc->bx()])) [[likely]] {
					if (landed == 1) [[likely]] {
						goto L_next;
					}
					slots = stack_.data() + fr->window_base;   // the root it let go ran a destructor
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					goto L_slow_step;
				}
			}
		L_field_path_slow:
			if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
			reg_sync(*fr, pc);
			if (exec_reg_field_path_slow(*fr, pc->a(), pc->bx()) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			slots = stack_.data() + fr->window_base;
			if (reg_exit_pc_) [[unlikely]] { goto L_kind_exit; }
			goto L_slow_step;   // a root that stood at a position was moved to the source op: nothing is left to let go
		}
		case reg_op::r_vec_words: {
			if constexpr (!Hooked) {
				if (const int landed = reg_vec_words(*fr, pc, slots, rc->ic_sites[pc->bx()])) [[likely]] {
					if (landed == 1) [[likely]] { goto L_next; }
					slots = stack_.data() + fr->window_base;   // the root it let go ran a destructor
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					goto L_slow_step;
				}
			}
			goto L_field_path_slow;
		}
		case reg_op::r_vec_put: {
			if constexpr (!Hooked) {
				if (reg_vec_put(*fr, pc, slots, rc->ic_sites[pc->bx()])) [[likely]] {
					pc += 2 + pc[1].i32();
					continue;
				}
			}
			pc += 2;
			continue;
		}
		case reg_op::r_field_path_set: {   // a.b[i].c = v; or op= v; whole, where the last link's field lives. Anything else: the statement's own words, which follow
			if constexpr (!Hooked) {
				if (const int stored = reg_field_path_set(*fr, pc, slots)) [[likely]] {
					pc += 2 + pc[1].i32();
					if (stored == 1) [[likely]] { continue; }
					slots = stack_.data() + fr->window_base;   // the container it let go ran more than a count
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					goto L_slow_next;
				}
			}
			pc += 2;
			continue;
		}
		case reg_op::r_arr_compound: {   // a[i] op= v: + - * on a number in an int or a float buffer or in a map, where the element lives. Anything else is the source op
			const uint8_t at = static_cast<uint8_t>(pc[1].raw);
			if (const int stored = reg_arr_compound(*fr, pc, slots, !Hooked)) [[likely]] {
				const uint32_t words = pc[2].op() == reg_op::r_load_null && pc[2].a() == at ? 3 : 2;   // the statement's pop: a scalar's position needs none
				if (stored == 1) [[likely]] {
					pc += words;
					continue;
				}
				slots = stack_.data() + fr->window_base;   // the container it let go ran more than a count
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				pc += words;
				goto L_slow_next;
			}
			op_ip = rc->source_ips[pc - code_base];
			op_depth = static_cast<uint16_t>(at - operand_base + 3);
			op_ahead = pc + 2;
			goto L_stack_op;
		}
		case reg_op::r_ref_store: {   // r = v and r op= v through a reference local, x op= v past * on any: a statement's store by the reference store's own rows, the rest by L_write_op's
			const uint8_t b = pc->b();
			op_ip = rc->source_ips[pc - code_base];
			if constexpr (!Hooked) {
				if (!pc->c() && pc[1].op() == reg_op::r_load_null && pc[1].a() == b && reg_ref_store(*fr, op_ip, b)) [[likely]] {
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					slots = stack_.data() + fr->window_base;
					pc += 2;
					goto L_slow_next;
				}
			}
			op_depth = static_cast<uint16_t>(b - operand_base + 1);
			op_ahead = pc + 1;
			goto L_write_op;
		}

		// ---- Extended ops & stack-op escape ----
		case reg_op::r_closure: {
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			if (reg_exec_closure(*fr, pc->bx(), pc->a(), rc->source_ips[pc - code_base]) == op_status::failed) [[unlikely]] { goto L_op_failed; }
			if (is_unwinding_) [[unlikely]] { goto L_unwind; }
			if (!fr->reg) [[unlikely]] {
				reg_trampoline_ = true;
				return {};
			}
			slots = stack_.data() + fr->window_base;
			goto L_slow_step;
		}
		case reg_op::r_guard_class:
			pc += reg_class_guarded(*fr, pc, slots) ? 2 : 2 + pc[1].i32();
			continue;
		case reg_op::r_inlined_new:
			if (reg_inlined_construct(*fr, pc->bx(), pc->a())) [[likely]] {
				goto L_next;
			}
			goto L_guard_failed;
		case reg_op::r_inlined_array:
			if (reg_inlined_array(*fr, pc, slots, fr->inline_inst)) [[likely]] {
				pc += 2;
				continue;
			}
			goto L_guard_failed;
		case reg_op::r_inlined_elem:
			op_ahead = reg_inlined_element(*fr, pc, slots);
			if (!op_ahead) [[unlikely]] { goto L_guard_failed; }
			if (op_ahead == pc) [[unlikely]] { goto L_op_failed; }
			pc = op_ahead;
			continue;
		case reg_op::r_guard_kind:
			if (slots[pc->a()].header_word() == word_of_kind_[pc->b()]) [[likely]] {
				slots[pc->c()].assign_trivial(slots[pc->a()]);
				goto L_next;
			}
			if (const uint64_t word = reg_detail::guarded_word(slots[pc->a()].header_word(), pc->b(), word_of_kind_); word != ~uint64_t{0}) {
				slots[pc->c()].unchecked_land_word(slots[pc->a()].unchecked_payload_bits(), word);
				goto L_next;
			}
			goto L_guard_failed;
		case reg_op::r_leaf_exit:
			goto L_leaf_exit;
		case reg_op::r_leaf_count:
			cells_counters_.leaves_given_back += const_cast<reg_chunk*>(rc)->count_leaf_pass(const_cast<reg_inline_site&>(rc->inline_sites[pc->bx()]));
			goto L_next;
		case reg_op::r_guard_ref:
			if (const uint8_t kind = pc->c() & static_cast<uint8_t>(~k_ref_members); kind && slots[pc->a()].raw_storage_index() == kind) [[likely]] { goto L_next; }   // k_ref_placed is no kind: its bind answers
			if (!reg_leaf_reference(*fr, pc)) {
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				goto L_guard_failed;
			}
			slots = stack_.data() + fr->window_base;
			goto L_next;
		case reg_op::r_leaf_base:
			operand_base = pc->a();
			fr->operand_base = operand_base;
			if (const uint8_t own = pc->b()) { reg_own_this(*fr, &slots[own]); }
			goto L_next;
		case reg_op::r_guard_probe:
			if (fr->probe_words[pc->a()]) [[likely]] {
				++pc;
				continue;
			}
			goto L_guard_failed;
		case reg_op::r_inlined_set: {
			script_value* const cell = fr->inline_inst->field_slot_value(pc->b());
			const script_value& value = slots[pc->a()];
			if (cell && cell->header_word() == value.header_word()) [[likely]] {
				cell->unchecked_set_payload_bits(value.unchecked_payload_bits());
				goto L_next;
			}
			goto L_guard_failed;
		}
		case reg_op::r_inlined_name: {
			const reg_name_row& row = rc->name_rows[pc->bx()];
			const script_value* const cell = reg_program_cell(*fr, pc->bx());
			if (cell && cell->header_word() == word_of_kind_[row.expected_scalar_typeid]) [[likely]] {
				assert(value_stack::dtor_elidable(slots[pc->a()]));
				slots[pc->a()].assign_trivial(*cell);
				goto L_next;
			}
			goto L_guard_failed;
		}
		case reg_op::r_inlined_field: {
			const uint8_t mode = pc->c();
			const uint8_t src = mode >> 4;
			const uint8_t kind = mode & 0x0Fu;
			const script_value* const cell = src == 0u ? fr->inline_inst->field_slot_value(pc->b())
			                                           : (fr->inline_args[src - 1u] + pc->b());
			if (cell) [[likely]] {
				if (kind <= script_value::TYPEID_BOOL) [[likely]] {
					if (cell->header_word() == word_of_kind_[kind]) [[likely]] {
						assert(value_stack::dtor_elidable(slots[pc->a()]));
						slots[pc->a()].assign_trivial(*cell);
						goto L_next;
					}
				} else if (kind == k_ifield_arr_index) {
					if (cell->raw_storage_index() == script_value::TYPEID_ARRAY) [[likely]] {
						elem_cont = cell;
						++pc;
						goto L_arr_get_s;
					}
				} else if (const script_int count = reg_detail::count_of(*cell); count >= 0) [[likely]] {   // k_ifield_size, k_ifield_empty
					slots[pc->a()].unchecked_land_word(kind == k_ifield_size ? count : count == 0, kind == k_ifield_size ? int_hdr : bool_hdr);
					goto L_next;
				}
			}
			goto L_guard_failed;
		}
		case reg_op::r_inlined_arg: {
			const uint8_t a = pc->a();
			const uint8_t b = pc->b();
			const uint8_t mode = pc->c();
			const uint32_t arg_idx = mode & 1u;
			const uint32_t form = (mode >> 1) & 3u;
			const reg_inline_site& is = rc->inline_sites[pc[1].raw];
			const class_definition* const want = is.arg_cd[arg_idx];
			const uint32_t min_slots = is.arg_min_slots[arg_idx];
			const script_value* fields = nullptr;
			const script_value* const whole = form == 0u ? &slots[a] : form == 3u ? frame_this_field(*fr, b + 1u) : nullptr;
			if (want) [[likely]] {
				if (whole) {
					const script_value& v = *whole;
					if (v.raw_storage_index() == script_value::TYPEID_OBJECT) [[likely]] {
						fields = reg_detail::inlined_object_fields(v.unchecked_object_handle().get(), want, min_slots);
					} else if (v.raw_storage_index() == script_value::TYPEID_REFERENCE) {
						fields = reg_detail::inlined_ref_fields(v, want, min_slots);
					}
				} else if (form != 3u) {
					const script_value* cont = form == 1u ? fr->inline_inst->field_slot_value(b) : &slots[b];
					if (form == 2u && cont->raw_storage_index() == script_value::TYPEID_REFERENCE) {
						const script_value* const q = reg_detail::quiet_referent(*cont);
						cont = q ? q : reg_detail::silent_referent(*cont);
					}
					const script_value& iv = slots[a];
					if (cont && cont->raw_storage_index() == script_value::TYPEID_ARRAY && iv.raw_storage_index() == script_value::TYPEID_INT) [[likely]] {
						const script_array* const arr = cont->unchecked_array_node();
						const int64_t idx = iv.unchecked_int_payload();
						if (arr && idx >= 0) [[likely]] {
							const size_t uidx = static_cast<size_t>(idx);
							if (arr->is_inline()) {
								if (uidx < arr->inline_count() && arr->inline_class() == want && arr->inline_stride() >= min_slots) [[likely]] {
									fields = arr->inline_element(uidx);
								}
							} else if (arr->kind() == script_array::kind_t::obj && uidx < arr->boxed_objs().size()) {
								fields = reg_detail::inlined_object_fields(arr->boxed_objs()[uidx].handle.get(), want, min_slots);
							}
						}
					}
				}
			}
			if (fields) [[likely]] {
				fr->inline_args[arg_idx] = fields;
				pc += 2;
				continue;
			}
			++cells_counters_.leaf_exits;
			pc = code_base + is.twin_pc;
			continue;
		}
		case reg_op::r_extended: {
			const reg_extended_op& x = rc->extended_ops[pc->bx()];
			if (x.subop == reg_ext_op::ext_get_static) {
				const vm_instruction& src_ins = fr->code->code[x.payload];
				if (src_ins.op == opcode::op_const_folded) [[likely]] {
					const script_value& cv = fr->code->constants_ptr[src_ins.a];
					if (cv.trivially_copies()) [[likely]] {
						JAI_REG_LAND_TRIVIAL(x.dst, cv);
					} else {
						slots[x.dst] = cv;
						slots = stack_.data() + fr->window_base;
					}
					if (is_unwinding_) [[unlikely]] { goto L_unwind; }
					goto L_next;
				}
				if (exec_reg_get_static(*fr, x.dst, x.payload) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				consts = rc->source->constants_ptr;
				slots = stack_.data() + fr->window_base;
				goto L_slow_step;
			}
			if (x.subop == reg_ext_op::ext_stack_op) {
				op_ip = x.payload;
				op_depth = x.aux;
				op_ahead = pc + 1;
				goto L_stack_op;
			}
			if (x.subop == reg_ext_op::ext_name) {
				fr->ip = x.payload;
				const bool named = name_in_place(*fr, fr->code->code[x.payload]);
				if (x.dst != k_reg_none) { slots[x.dst].unchecked_land_word(named ? 1 : 0, bool_hdr); }   // else the code behind it reads the path
				else if (!named) {
					op_ip = x.payload;
					op_depth = x.aux;
					op_ahead = pc + 1;
					goto L_stack_op;
				}
				goto L_next;
			}
			if (x.subop == reg_ext_op::ext_deopt) {
				if (!reg_exit_leaves(*fr, x)) { goto L_next; }
				reg_trampoline_ = true;
				return {};
			}
			if (x.subop == reg_ext_op::ext_unnamed) {
				reg_exit_pc_ = x.payload;
				goto L_kind_exit;
			}
			if (x.subop == reg_ext_op::ext_this) {
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				if (exec_reg_this(*fr, x.dst, x.payload) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				goto L_slow_step;
			}
			if (x.subop == reg_ext_op::ext_iter_entry) {
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				if (reg_iter_entry(*fr, x) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				pc = fr->ip == x.payload ? pc + 1 : code_base + rc->pc_of_ip[fr->ip + 1];   // the step bound the name: its declaration is done too
				goto L_slow_next;
			}
			if (x.subop == reg_ext_op::ext_iter_init || x.subop == reg_ext_op::ext_source_op) {
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				if (reg_iter_edge(*fr, x) == op_status::failed) [[unlikely]] { goto L_op_failed; }
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }
				slots = stack_.data() + fr->window_base;
				goto L_slow_step;
			}
			if (x.subop == reg_ext_op::ext_note) {
				note_seen(*rc, x, slots[x.dst]);
				++pc;
				continue;
			}
			JAI_REG_SYNC_IP(pc);
			(void)raise_(make_error_code(runtime_error_code::unsupported_operation), "unhandled register VM extended op");
			goto L_op_failed;
		}

		case reg_op::r_const_moved:
			reg_leave_consts(*fr, static_cast<uint32_t>(pc - code_base));
			reg_trampoline_ = true;
			return {};

		default:   // the translator emits no op without a case; told so, the compiler checks no range at each dispatch
			assert(false && "unhandled register VM opcode");
#ifdef _MSC_VER
			__assume(0);
#else
			__builtin_unreachable();
#endif
		}

	// A word found a value of another kind than it names: its exit's words write the operands the general form reads, and the activation
	// leaves the register form (reg_kind_exits)
	L_far_exit:
		if (pc->c()) {
			reg_far_exit(*fr, pc);
			reg_trampoline_ = true;
			return {};
		}
	L_guard_failed:
		if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
		fr->reg_pc = static_cast<uint32_t>(pc - code_base);
		reg_exit_pc_ = reg_guard_exit(*fr);
	L_kind_exit:
		pc = code_base + reg_exit_pc_;
		reg_exit_pc_ = 0;
		continue;

	// A variable's write its word's rows left: the variable's other rows, else the source op
	L_write_op:
		if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
		if constexpr (!Hooked) {
			fr->reg_pc = static_cast<uint32_t>(pc - code_base);
			fr->ip = op_ip;
			if (const int words = reg_write_variable(*fr, op_ip, pc)) [[likely]] {
				if (is_unwinding_) [[unlikely]] { goto L_unwind; }   // the old value's destructor raised
				slots = stack_.data() + fr->window_base;
				pc += words;
				goto L_slow_next;
			}
		}
		goto L_stack_op;

	// An element's helper did its word's work and names the one to go on at, the word itself where it raised
	L_step_ran:   // a chained step ran more than a count: the frame names the word it goes on at (typed_words::went_on)
		if (frames_.back() != fr) {
			fr = frames_.back();
			*ctx.fp = fr;
		}
		if (reg_trampoline_) [[unlikely]] { return {}; }   // a result of another kind than its call predicted: the frame left its registers
		if (is_unwinding_) [[unlikely]] { goto L_unwind; }
		if (fr->reg_pc == reg_chunk::k_step_failed) [[unlikely]] { goto L_op_failed; }
		JAI_REG_FRAME(fr);
		pc = code_base + fr->reg_pc;
		goto L_slow_next;
	L_element_done:
		if (op_ahead == pc) [[unlikely]] { goto L_op_failed; }
		if (is_unwinding_) [[unlikely]] { goto L_unwind; }
		slots = stack_.data() + fr->window_base;
		pc = op_ahead;
		goto L_kept_next;

	// One source op on its operands' positions: the escape word's, and a native op's whose fast path missed
	L_stack_op: {
		if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
		fr->reg_pc = static_cast<uint32_t>(pc - code_base);
		const op_status st = exec_reg_stack_op(*fr, op_ip, op_depth);
		if (budget_tick_ == 0 && rc->source->code[op_ip].op == opcode::op_iter_next && st != op_status::failed && !is_unwinding_ && !switch_to_ && fr->reg) [[unlikely]] { range_polled(*fr, op_ip); }
		if (st == op_status::failed) [[unlikely]] { goto L_op_failed; }
		if (switch_to_) { goto L_switched; }
		if (is_unwinding_) [[unlikely]] { goto L_unwind; }
		if (!fr->reg) [[unlikely]] {
			reg_trampoline_ = true;
			return {};
		}
		// Restore full register window above stack op's outputs
		const size_t need = fr->window_base + rc->frame_size;
		if (stack_.size() > need) [[unlikely]] { stack_.truncate(need); }
		stack_.fill_zero_short_to(need);
		consts = rc->source->constants_ptr;
		slots = stack_.data() + fr->window_base;
		pc = fr->ip == op_ip + 1 ? op_ahead : code_base + rc->pc_of_ip[fr->ip];
		goto L_slow_next;
	}

	L_scoped_return:
		reg_leave_env(record_of(*fr));
	L_plain_return:
		assert(call_records_top_ > ctx.records_base);
		if (frame* const caller = reg_leave_plain_any(*fr, pc, ret_bits, ret_hdr)) [[likely]] {
			JAI_REG_FRAME(caller);
			pc = code_base + fr->reg_pc;
			continue;
		}
		goto L_step_ran;

	L_frame_returned:
		if ((*ctx.fp)->reg) {
			resume_reg_frame(**ctx.fp);
		}
		if (!reg_frame_active(ctx)) { return {}; }
		JAI_REG_RELOAD();
		goto L_slow_next;

	// A slow op that entered another frame: that frame runs from here (a tail call's splice reused this one, and its binding may have boxed a
	// local), or unwinds where the op raised as it entered (the splice's binding threw)
	L_switched: {
		frame* const next = switch_to_;
		switch_to_ = nullptr;
		*ctx.fp = next;
		if (is_unwinding_) [[unlikely]] { goto L_unwind; }
		if (next == fr && fr->reg) { resume_reg_frame(*fr); }
		if (!reg_frame_active(ctx)) { return {}; }
		JAI_REG_RELOAD();
		goto L_slow_next;
	}

	// A copied leaf's word goes on in the callee's own code, or runs again over the row it was given (reg_leaf_exit)
	L_leaf_exit:
		fr->reg_pc = static_cast<uint32_t>(pc - code_base);
		if (reg_leaf_exit(ctx, *fr, true) == op_status::failed) [[unlikely]] { goto L_op_failed; }
		if (is_unwinding_) [[unlikely]] { goto L_unwind; }
		if (*ctx.fp != fr) { JAI_REG_RELOAD(); }
		continue;

	L_mov_guard:
		if (reg_mov_same_type(*fr, *pc)) { goto L_next; }
		if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
		if (pc->c() & k_mov_exit) { goto L_guard_failed; }
		op_ip = rc->source_ips[pc - code_base];
		op_depth = static_cast<uint16_t>(pc->b() - operand_base + 1);
		op_ahead = pc + 1;
		goto L_stack_op;
	L_int_fault:
		if (rc->word_notes[pc - code_base] & k_note_copied) [[unlikely]] { goto L_leaf_exit; }
		(void)reg_int_fault(*fr, JAI_REG_SYNC_IP(pc), *pc);
	L_op_failed:
		if (!handle_op_error(*ctx.fp, ctx.records_base)) { return is_unwinding_ ? op_status{} : op_status::failed; }
		if ((*ctx.fp)->reg) { resume_reg_frame(**ctx.fp); }
		if (!reg_frame_active(ctx)) { return {}; }
		JAI_REG_RELOAD();
		goto L_slow_next;

	L_unwind:
		if (!handle_throw_unwind(*ctx.fp, ctx.records_base)) { return {}; }
		if ((*ctx.fp)->reg) { resume_reg_frame(**ctx.fp); }
		if (!reg_frame_active(ctx)) { return {}; }
		JAI_REG_RELOAD();
		goto L_slow_next;

	L_past_pop:   // a scalar was written: the statement's pop, the next word, has nothing to clear
		pc += 2;
		continue;
	L_next:   // shared: past some number of places that write pc MSVC keeps it in the frame, and every dispatch loads it. The lightest words step on
		++pc;   // their own, since this step loads registers again that they left standing
		continue;

	L_slow_step:   // shared for the same reason
		++pc;
		goto L_slow_next;

	// A slow path's way back to the loop, as L_slow_done is run_dispatch_loop's: a session that a host call or a sync point armed while it ran
	// takes the frame at pc, in the loop that stops at statements
	L_loop_polled:   // one loop pass in 1024 (a hooked loop comes here at every one), its test made and passed: a loop found hot goes on in the form its watch chose
		if (budget_tick_ == 0 && observe_loop(*fr, static_cast<uint32_t>(pc - code_base))) {
			reg_trampoline_ = true;
			return {};
		}
	L_slow_next:
		if (!rc->held_from.empty()) [[unlikely]] { reg_clear_held(*fr); }
	L_kept_next:   // nothing ran that could move a container's cell, or its helper cleared the registers itself
		if constexpr (!Hooked) {
			if (debug_hook_) [[unlikely]] {
				fr->reg_pc = static_cast<uint32_t>(pc - code_base);
				return run_reg_loop_hooked(ctx);
			}
		}
		continue;
	}
}

#undef JAI_REG_RELOAD
#undef JAI_REG_FRAME
#undef JAI_REG_CHAIN
#undef JAI_REG_RELEASE
#undef JAI_REG_RELEASE_POS
#undef JAI_REG_LAND_TRIVIAL
#undef JAI_REG_LAND_WORD
#undef JAI_REG_LAND_VALUE
#undef JAI_REG_SYNC_IP
#undef JAI_REG_BIND_ARGS
#undef JAI_REG_PUSHED

template op_status vm_backend::run_reg_loop<false>(dispatch_ctx& ctx);
template op_status vm_backend::run_reg_loop<true>(dispatch_ctx& ctx);

JAI_NOINLINE op_status vm_backend::run_reg_loop_hooked(dispatch_ctx& ctx) {
	return run_reg_loop<true>(ctx);
}

} // namespace jai::vm
