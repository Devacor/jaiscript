#include <jaiscript/vm/reg_compiler.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/type_info.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/return_conv.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <jaiscript/vm/opcode.hpp>
#include <jaiscript/vm/vm_compiler.hpp>

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace jai::vm {

	bool stack_effect(const vm_instruction& ins, const chunk& c, uint32_t& pops, uint32_t& pushes);

	// The translator's number of a frame's slot: register r is slot r, and the far slots, the frame's first, follow the registers' (body_view)
	static size_t view_slot(size_t slot, uint32_t near_slots, uint32_t far_slots) {
		if (slot >= size_t{near_slots} + far_slots) { return slot; }
		return slot >= far_slots ? slot - far_slots : slot + near_slots;
	}

	namespace {

		// A kind is what the value is known to be: a constant's, a typed op's result, a raw slot's, or a read that leaves the register form where
		// it finds another (reg_kind_exits). char_kind is a char literal's alone, which every store and conversion takes as unknown. enum_kind
		// is an int under a stamp (k_kind_int_storage), as an enum's value is: it copies as its two words, and every store, conversion,
		// operator and return takes it as unknown, but an operator beside a number one that is a constant (promotes). null_kind is the null literal's a == or a != reads next, and no other op sees
		enum class vkind : uint8_t { unknown, int_kind, float_kind, bool_kind, char_kind, enum_kind, null_kind };

		// An operand-stack entry: written at its position, or still a local, an immediate or a proven compare the translator has
		// not written there yet
		struct operand {
			enum class where : uint8_t { position, local, imm, compare, field, name };   // field: this_fields[reg], name: name_rows[imm], fetched where it is materialized
			where at = where::position;
			vkind kind = vkind::unknown;
			uint8_t reg = 0;              // local: the local's register
			int64_t imm = 0;              // imm: an int that fits int16, a bool, or a char literal's byte or an enum constant's int (by_constant: ip is its CONST)
			bool by_constant() const { return at == where::imm && (kind == vkind::char_kind || kind == vkind::enum_kind); }   // its LOAD_K_V at its position, but where an operator takes the int it stands for
			reg_cmp cmp = reg_cmp::lt;    // compare: lhs cmp rhs over operands of operand_kind
			uint8_t lhs = 0;
			uint8_t rhs = 0;
			bool rhs_imm = false;         // rhs is the int8 immediate rhs_value
			int8_t rhs_value = 0;
			vkind operand_kind = vkind::unknown;
			uint32_t ip = 0;              // a local of no proven kind: the LOAD it stands for; compare: the op that compares
			bool through = false;         // local: a window slot its LOAD dereferences, which the member read after it reads through
			uint8_t maybe = 0;            // static_kind_char, static_kind_enum: what the checker predicts, whose compare against a literal of the kind reads its number, and tests that first
			bool captured = false;        // position: its CAPTURE_ARG may have put a place where the value of its kind stood
			bool literal_left = false;    // compare over operand_kind char or enum: the literal stood on the left
			uint32_t literal_ip = 0;      // and its CONST
			uint32_t fetched = k_invalid_u32;   // position: the DEREF_V, the GET_NAME or the ARR_GET_V that wrote it
			uint32_t keep = k_invalid_u32;      // position: a call's receiver whose receiver_keep, this row of extended_ops, has not run yet (keep_receivers)
			uint32_t view = k_invalid_u32;      // position: an element read plain ahead of its index, by its receiver_view (find_view)
			uint32_t pick = k_invalid_u32;      // position: the min, max or clamp over ints and floats that left it, of one kind or the other,
			size_t pick_exits = 0;              // and how many words could leave the form until then
			uint8_t seen = 0;             // no proven kind: what its instruction left while the body was watched (reg_observation::kinds)
			uint32_t made = k_invalid_u32;      // position: the VEC_MAKE that wrote it, over numbers that make one
		};

		// A word that leaves the register form where its guard fails, and the operand stack as it stands when the general form takes over
		struct exit_note {
			uint32_t pc = 0;
			uint32_t resume_ip = 0;
			uint32_t copy_of = k_invalid_u32;   // a rotated loop head's copy of the word: the exit of that note
			bool getter = false;
			std::vector<operand> entries;
		};

		struct jump_fixup {
			uint32_t word;        // the jump's word (sJ / AsBx) or a two-word compare's rel word
			uint32_t target_ip;
			uint8_t form;         // 0 sJ, 1 AsBx, 2 rel word
		};

		reg_cmp cmp_of(token_type t, bool& ok) {
			ok = true;
			switch (t) {
			case token_type::less: return reg_cmp::lt;
			case token_type::less_equal: return reg_cmp::le;
			case token_type::equal_equal: return reg_cmp::eq;
			case token_type::bang_equal: return reg_cmp::ne;
			case token_type::greater: return reg_cmp::gt;
			case token_type::greater_equal: return reg_cmp::ge;
			default: ok = false; return reg_cmp::lt;
			}
		}

		// a op b == b mirror(op) a: a literal on the left swaps sides (never a negation: a NaN fails both orders)
		reg_cmp mirrored(reg_cmp c) {
			switch (c) {
			case reg_cmp::lt: return reg_cmp::gt;
			case reg_cmp::le: return reg_cmp::ge;
			case reg_cmp::gt: return reg_cmp::lt;
			case reg_cmp::ge: return reg_cmp::le;
			default: return c;
			}
		}

		reg_op int_arith_of(token_type t) {
			switch (t) {
			case token_type::plus: return reg_op::r_add_ii;
			case token_type::minus: return reg_op::r_sub_ii;
			case token_type::star: return reg_op::r_mul_ii;
			case token_type::slash: return reg_op::r_div_ii;
			case token_type::percent: return reg_op::r_mod_ii;
			case token_type::ampersand: return reg_op::r_bit_and_ii;
			case token_type::pipe: return reg_op::r_bit_or_ii;
			case token_type::caret: return reg_op::r_bit_xor_ii;
			case token_type::left_shift: return reg_op::r_shl_ii;
			case token_type::right_shift: return reg_op::r_shr_ii;
			default: return reg_op::r_halt;
			}
		}

		reg_op float_arith_of(token_type t) {
			switch (t) {
			case token_type::plus: return reg_op::r_add_ff;
			case token_type::minus: return reg_op::r_sub_ff;
			case token_type::star: return reg_op::r_mul_ff;
			case token_type::slash: return reg_op::r_div_ff;
			default: return reg_op::r_halt;
			}
		}

		class translator {
		public:
			translator(const std::shared_ptr<const chunk>& source, const std::vector<parameter>* parameters, const reg_scalar_types& scalars, bool escapes,
			           const reg_inline_hooks* inliner, reg_form form, const reg_observation* seen, const std::vector<bool>& dropped, const chunk& view, uint32_t far_slots, bool holds_consts, bool long_branches) :
				src_(source), c_(view), far_(far_slots), holds_consts_(holds_consts), long_branches_(long_branches), parameters_(parameters), scalars_(scalars), escapes_(escapes), inliner_(inliner), watching_(form == reg_form::watching),
				seen_(form == reg_form::observed ? seen : nullptr), dropped_(dropped), kinds_(&source->static_kinds) {
			}

			// an observed translation's slot that takes two kinds after all: the next one leaves it general. k_invalid_u32: none
			uint32_t dropped_slot() const { return dropped_slot_; }
			// a branch over more words than its operand counts: the next translation jumps by a word of its own
			bool branches_too_far() const { return branches_too_far_; }

			reg_translation run() {
				reg_translation result;
				out_ = std::make_shared<reg_chunk>();
				out_->source = src_;
				if (!c_.is_function_body) { return refuse(result, "not a function body", k_invalid_u32); }
				if (!compute_depths(result)) { return result; }
				yields_ = std::any_of(c_.code.begin(), c_.code.end(), [](const vm_instruction& ins) { return ins.op == opcode::op_yield; });
				float_picks_.assign(c_.code.size(), false);
				all_slots_ = static_cast<uint32_t>(c_.local_count);
				frame_slots_ = all_slots_ - far_;
				if (far_) { ++max_depth_; }   // a far variable's compound works on a copy above its operands
				operand_base_ = frame_slots_;
				if (frame_slots_ + max_depth_ > k_reg_limit) { return refuse(result, "more registers than the limit", k_invalid_u32); }
				if (seen_) { read_seen_kinds(); }
				find_raw_slots();
				if (seen_) { assume_slots(); }
				end_ways();
				if (!pass(result)) { return result; }
				while (picks_land_) {   // a pick a float takes is one over floats, which makes its reader's own answer known
					picks_land_ = kconsts_wanted_ = false;
					kconsts_.clear();
					begin_again();
					if (!pass(result)) { return result; }
				}
				find_held_loops();
				if (kconsts_wanted_ || !held_loops_.empty()) {
					kconsts_wanted_ = false;
					kconsts_frozen_ = true;
					operand_base_ = frame_slots_ + static_cast<uint32_t>(kconsts_.size());
					begin_again();
					if (!pass(result)) { return result; }
				}
				for (const jump_fixup& f : fixups_) {
					uint32_t target = out_->pc_of_ip[f.target_ip];
					if (target < f.word && out_->code[target].op() == reg_op::r_loop_enter) { ++target; }   // the loop's own way back
					if (f.form == 2) {
						out_->code[f.word] = reg_insn::rel(static_cast<int32_t>(target) - static_cast<int32_t>(f.word + 1));
						continue;
					}
					const int32_t offset = static_cast<int32_t>(target) - static_cast<int32_t>(f.word + 1);
					reg_insn& w = out_->code[f.word];
					if (f.form == 0) { w = reg_insn::sj(w.op(), offset); }
					else {
						if (offset < INT16_MIN || offset > INT16_MAX) {
							branches_too_far_ = true;
							return refuse(result, "a short branch past its range", k_invalid_u32);
						}
						w = reg_insn::asbx(w.op(), w.a(), static_cast<int16_t>(offset));
					}
				}
				for (const auto& [word, index] : switch_fixups_) {
					const chunk::switch_table& table = c_.switch_tables[index];
					reg_switch_table& row = out_->switch_tables[index];
					auto rel = [&](uint32_t ip) { return static_cast<int32_t>(out_->pc_of_ip[ip]) - static_cast<int32_t>(word + 1); };
					row.targets.clear();
					for (const uint32_t target : table.targets) { row.targets.push_back(rel(target)); }
					row.default_rel = rel(table.no_match);
				}
				if (std::max({ out_->extended_ops.size(), out_->name_rows.size(), out_->ic_sites.size(), out_->call_sites.size(), out_->builtin_sites.size() }) > 0x10000) {
					return refuse(result, "more table rows than an operand names", k_invalid_u32);
				}
				out_->ic_runtime.assign(out_->ic_sites.size(), reg_ic_runtime{});
				out_->far_slots = far_;
				out_->frame_slots = frame_slots_;
				out_->operand_base = operand_base_;
				out_->frame_size = std::max(operand_base_ + max_depth_, inline_max_reg_);
				out_->operand_depth = out_->frame_size - operand_base_;
				out_->param_count = parameters_ ? static_cast<uint32_t>(parameters_->size()) : 0;
				hold_containers();
				join_loop_steps();
				join_float_words();
				out_->word_notes.assign(out_->code.size(), 0);
				for (uint32_t w = 0; w < out_->code.size(); ++w) {
					const reg_op op = out_->code[w].op();
					if (op == reg_op::r_arr_get_v || op == reg_op::r_arr_get_si || op == reg_op::r_arr_get_sf) {
						const uint32_t ip = out_->source_ips[w];
						out_->word_notes[w] = static_cast<uint8_t>((c_.code[ip].a | (container_shapes_read(ip) ? index_flag_lvalue_shape : 0u)) & k_note_flags);
					}
				}
				if (!copies_.empty()) { out_->copied_words.resize(out_->code.size()); }
				for (const copied_note& copy : copies_) {
					out_->word_notes[copy.pc] = copy.note;
					out_->copied_words[copy.pc] = { copy.word, copy.site };
				}
				out_->slot_kinds.assign(out_->frame_size, reg_slot_kind::managed);
				for (uint32_t r = out_->held_base; r < out_->frame_size; ++r) { out_->slot_kinds[r] = reg_slot_kind::scalar_int; }
				for (uint32_t s = 0; s < frame_slots_; ++s) {
					out_->slot_kinds[s] = raw_[s];
					if (plain_[s]) { out_->plain_slots.push_back(static_cast<uint8_t>(s)); }
					if (assumed(s)) { out_->observed_slots.push_back(static_cast<uint8_t>(s)); }
				}
				for (const kconst& k : kconsts_) { out_->slot_kinds[k.reg] = k.kind == vkind::float_kind ? reg_slot_kind::scalar_float : reg_slot_kind::scalar_int; }
				for (uint32_t r = frame_slots_; r-- > 0;) {   // a return is a statement: no operand stands at one
					if (out_->slot_kinds[r] == reg_slot_kind::managed) { out_->managed_slots.push_back(static_cast<uint8_t>(r)); }
				}
				result.code = std::move(out_);
				return result;
			}

		private:
			reg_translation& refuse(reg_translation& r, const char* why, uint32_t ip) {
				r.code.reset();
				r.refusal = why;
				r.refusal_ip = ip;
				return r;
			}

			bool fail(const char* why) { refusal_ = why; return false; }

			void begin_again() {
				auto next = std::make_shared<reg_chunk>();
#ifdef JAISCRIPT_REG_DEPTH_CHECK
				next->slot_notes = std::move(out_->slot_notes);
#endif
				out_ = std::move(next);
				out_->source = src_;
				fixups_.clear();
				switch_fixups_.clear();
				exits_.clear();
				twins_.clear();
				inline_max_reg_ = 0;
				inline_words_emitted_ = 0;
				settled_ = 0;
				stack_.clear();
			}

			// One translation of the body; the loop constants found so far take registers its prologue loads
			bool pass(reg_translation& result) {
				copies_.clear();
				words_copied_ = 0;
				for (const kconst& k : kconsts_) {
					if (k.constant == k_invalid_u32) { emit(reg_insn::asbx(reg_op::r_load_i16, k.reg, static_cast<int16_t>(k.bits)), 0); }
					else { emit(reg_insn::abx(reg_op::r_load_k_s, k.reg, static_cast<uint16_t>(k.constant)), 0); }
				}
				if (parameters_ && (watching_ || seen_)) { enter_parameters(); }
				out_->pc_of_ip.assign(c_.code.size(), k_invalid_u32);
				paired_cs_.assign(c_.code.size(), -1);
				paired_ct_.assign(c_.code.size(), -1);
				probe_word_until_.clear();
				skip_ip_ = k_invalid_u32;
				skip_until_ip_ = 0;
				path_end_ = 0;
				begins_.clear();
				arrivals_.assign(c_.code.size(), {});
				ways_in_ = jumps_in_;
				bool falls_in = false;   // the previous ip runs on into this one: a join here takes its lazy entries at their positions first
				for (uint32_t ip = 0; ip < c_.code.size(); ++ip) {
					if (falls_in && depth_at_[ip] >= 0 && targets_[ip]) {
						flush_all(ip);
						keep_receivers(ip);
						arrive(ip);
						if (ways_in_[ip] != k_invalid_u32) { ++ways_in_[ip]; }
					}
					out_->pc_of_ip[ip] = static_cast<uint32_t>(out_->code.size());
					falls_in = depth_at_[ip] >= 0 && !transfers_always(c_.code[ip].op);
					if (depth_at_[ip] < 0 || ip == skip_ip_ || ip < skip_until_ip_) { continue; }
					if (targets_[ip]) { enter_block(ip); }
					if (targets_[ip] && std::any_of(held_loops_.begin(), held_loops_.end(), [&](const auto& loop) { return loop.first == ip; })) { emit(reg_insn::abc(reg_op::r_loop_enter, 0), ip); }
					if (stack_.size() != static_cast<size_t>(depth_at_[ip])) { refuse(result, "the translator lost the operand depth", ip); return false; }
					if (holds_consts_) { begins_.push_back({ static_cast<uint32_t>(out_->code.size()), ip, last_op_word(), operands_stand() }); }
					if (ip >= path_end_) { store_through_path(ip); }
					if (watching_) { note_container(ip); }
					if (!watching_) { picks_read(ip); take_seen(ip); }
					if (!translate(ip)) { refuse(result, refusal_, ip); return false; }
					while (!begins_.empty() && (begins_.back().word > out_->code.size() || (begins_.back().word == out_->code.size() && begins_.back().ahead.raw != last_op_word().raw))) { begins_.pop_back(); }
					after_op(ip == path_first_ ? path_last_ : ip);
				}
				for (const beginning& at : begins_) { if (at.settled && (out_->beginnings.empty() || out_->beginnings.back().word != at.word)) { note_beginning(at.word, at.ip); } }
				write_exits();
				write_inline_twins();
				std::sort(out_->late_loads.begin(), out_->late_loads.end());   // as they are evaluated: the first that raises is the error
				assert(exits_.size() == out_->kind_exits.size() && "a guarded read among a twin's arguments has no exit");
				return true;
			}

			// A word that writes its frame's registers and nothing else where it does its work; one not named here counts as one that stores (copy_call)
			static bool writes_registers(reg_op op) {
				switch (op) {
				case reg_op::r_mov_s: case reg_op::r_mov_t: case reg_op::r_load_i16: case reg_op::r_load_b: case reg_op::r_load_k_s: case reg_op::r_load_k_v: case reg_op::r_load_null:
				case reg_op::r_kill_regs: case reg_op::r_i2f: case reg_op::r_to_int: case reg_op::r_c2i: case reg_op::r_not_b:
				case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii: case reg_op::r_add_ik: case reg_op::r_neg_i:
				case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii:
				case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff: case reg_op::r_neg_f: case reg_op::r_narrow_f:
				case reg_op::r_math_f: case reg_op::r_math_many: case reg_op::r_vec_make: case reg_op::r_step_v:
				case reg_op::r_bin_vv: case reg_op::r_vector_vv: case reg_op::r_add_vv: case reg_op::r_sub_vv: case reg_op::r_mul_vv: case reg_op::r_div_vv: case reg_op::r_add_vk: case reg_op::r_sub_vk:
				case reg_op::r_cmp_val: case reg_op::r_jmp: case reg_op::r_loop_jmp: case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_switch_i:
				case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ff: case reg_op::r_cmp_jmp_vv: case reg_op::r_cmp_jmp_ck: case reg_op::r_cmp_jmp_null: case reg_op::r_load_k_eq:
				case reg_op::r_get_name: case reg_op::r_this_get_v: case reg_op::r_this_get_k: case reg_op::r_deref_v: case reg_op::r_deref_k: case reg_op::r_deref_top: case reg_op::r_field_get_ic: case reg_op::r_field_path: case reg_op::r_vec_words:
				case reg_op::r_this_index: case reg_op::r_this_index_s: case reg_op::r_this_index_t: case reg_op::r_deref_index: case reg_op::r_deref_index_s:
				case reg_op::r_name_index: case reg_op::r_name_index_s: case reg_op::r_held_index: case reg_op::r_held_index_s: case reg_op::r_loop_enter: case reg_op::r_size:
				case reg_op::r_arr_get_v: case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf: case reg_op::r_slot_compound: case reg_op::r_store_v:
				case reg_op::r_guard_class: case reg_op::r_guard_kind: case reg_op::r_guard_probe: case reg_op::r_guard_ref: case reg_op::r_capture_arg: case reg_op::r_inlined_arg: case reg_op::r_inlined_array:   // a leaf's, whose twin clears (write_inline_twins)
				case reg_op::r_inlined_field: case reg_op::r_inlined_name: case reg_op::r_inlined_elem:
				case reg_op::r_leaf_exit: case reg_op::r_leaf_base: case reg_op::r_far_get: case reg_op::r_far_put:
					return true;
				default:
					return false;
				}
			}

			// A word that moves or ends no container's cell where it does its work: what else it may run goes by a slow path that clears the held registers
			// (reg_clear_held), or over the operand stack, which zeroes them
			static bool holds_still(reg_op op) {
				switch (op) {
				case reg_op::r_arr_set_v: case reg_op::r_elem_put: case reg_op::r_arr_compound: case reg_op::r_field_path_set: case reg_op::r_vec_put:
				case reg_op::r_this_set_v: case reg_op::r_this_step: case reg_op::r_this_compound: case reg_op::r_ref_store: case reg_op::r_inlined_set:
					return true;
				default:
					return writes_registers(op);
				}
			}

			// What a loop's subscript reads its container by, as a held register keeps it; HALT for another word
			static reg_insn held_fetch(reg_insn word) {
				switch (word.op()) {
				case reg_op::r_this_index: case reg_op::r_this_index_s: return reg_insn::abc(reg_op::r_this_index, 0, word.b());
				case reg_op::r_deref_index: case reg_op::r_deref_index_s: return reg_insn::abc(reg_op::r_deref_index, 0, word.b());
				case reg_op::r_name_index: case reg_op::r_name_index_s: return reg_insn::abx(reg_op::r_name_index, 0, word.bx());
				default: return reg_insn{};
				}
			}

			// The words from w to the next that stands by itself: a two-word op, or a SIZE over the words that do its work where it does not
			uint32_t words_at(uint32_t w) const {
				const reg_insn word = out_->code[w];
				return word.op() == reg_op::r_size ? reg_size_words(word) : reg_op_two_words(word.op()) ? 2 : 1;
			}

			// The words an instruction came out as, and what they say of a loop around it: one walk of the words serves every loop, which reads its own instructions
			struct ip_words {
				uint32_t first = k_invalid_u32, past = 0;   // those of the body
				bool moves = false, fetches = false;
			};
			std::vector<ip_words> words_by_ip() const {
				std::vector<ip_words> result(c_.code.size());
				for (uint32_t w = 0; w < twins_at_; w += words_at(w)) {
					if (out_->source_ips[w] >= result.size()) { continue; }
					ip_words& at = result[out_->source_ips[w]];
					const reg_insn word = out_->code[w];
					const reg_op op = word.op();
					const bool body = w < out_->body_words;
					const bool departs = op == reg_op::r_extended && (!body || out_->extended_ops[word.bx()].subop == reg_ext_op::ext_deopt);   // an exit's probe is on its way out
					at.moves = at.moves || (!departs && !holds_still(op));
					at.fetches = at.fetches || held_fetch(word).op() != reg_op::r_halt;
					if (!body) { continue; }
					at.first = std::min(at.first, w);
					at.past = w + words_at(w);
				}
				return result;
			}

			// The loop's words all hold still, and one of them fetches a container
			static bool loop_holds(const std::vector<ip_words>& words, uint32_t head, uint32_t last) {
				const auto from = words.begin() + head, past = words.begin() + last + 1;
				return std::none_of(from, past, [](const ip_words& at) { return at.moves; }) && std::any_of(from, past, [](const ip_words& at) { return at.fetches; });
			}

			// The loops entered by their heads alone that keep containers (loop_holds), each the widest: the next pass puts a LOOP_ENTER ahead of each
			void find_held_loops() {
				if (yields_ || loops_.empty()) { return; }
				const std::vector<ip_words> words = words_by_ip();
				std::vector<std::pair<uint32_t, uint32_t>> jumps(c_.code.size(), { k_invalid_u32, 0u });   // the first and the last instruction that jumps to each
				for (uint32_t ip = 0; ip < c_.code.size(); ++ip) {
					const opcode op = c_.code[ip].op;
					const bool jumps_out = op == opcode::op_jump || op == opcode::op_loop_back || op == opcode::op_jump_if_false || op == opcode::op_jump_if_true || op == opcode::op_null_guard;
					if (!jumps_out || c_.code[ip].a >= jumps.size()) { continue; }
					auto& [first, last] = jumps[c_.code[ip].a];
					first = std::min(first, ip);
					last = ip;
				}
				std::vector<std::pair<uint32_t, uint32_t>> loops;
				for (const auto& [head, back] : loops_) {
					const auto same = std::find_if(loops.begin(), loops.end(), [&](const auto& l) { return l.first == head; });
					if (same == loops.end()) { loops.push_back({ head, back }); }
					else { same->second = std::max(same->second, back); }
				}
				std::sort(loops.begin(), loops.end(), [](const auto& a, const auto& b) { return a.second - a.first > b.second - b.first; });
				for (const auto& loop : loops) {
					const auto [head, last] = loop;
					if (std::any_of(held_loops_.begin(), held_loops_.end(), [&](const auto& l) { return l.first <= head && last <= l.second; }) || !loop_holds(words, head, last)) { continue; }
					if (!std::all_of(jumps.begin() + head + 1, jumps.begin() + last + 1, [&](const auto& from) { return from.first >= loop.first && from.second <= loop.second; })) { continue; }
					held_loops_.push_back(loop);
				}
			}

			// Each container a held loop subscripts takes a register above the operand positions, and its fetches read that
			void hold_containers() {
				out_->held_base = out_->frame_size;
				if (held_loops_.empty()) { return; }
				const std::vector<ip_words> words = words_by_ip();
				std::vector<uint64_t> kept;   // a fetch by what it names: a variable by its symbol, which each LOAD has a row of its own for
				const auto held_in = [&](reg_insn fetch) {
					const uint64_t key = fetch.op() == reg_op::r_name_index ? out_->name_rows[fetch.bx()].symbol_id << 8 | static_cast<uint8_t>(fetch.op()) : fetch.raw;
					const size_t at = static_cast<size_t>(std::find(kept.begin(), kept.end(), key) - kept.begin());
					if (at == kept.size()) {
						if (out_->held_base + at >= k_reg_limit) { return k_reg_none; }
						kept.push_back(key);
						out_->held_from.push_back(fetch);
					}
					return static_cast<uint8_t>(out_->held_base + at);
				};
				for (const auto& [head, last] : held_loops_) {
					if (!loop_holds(words, head, last)) { continue; }
					uint32_t from = k_invalid_u32, past = 0;
					for (uint32_t ip = head; ip <= last; ++ip) { from = std::min(from, words[ip].first); past = std::max(past, words[ip].past); }
					for (uint32_t w = from; w < past; w += reg_op_two_words(out_->code[w].op()) ? 2 : 1) {
						if (out_->source_ips[w] < head || out_->source_ips[w] > last || out_->inline_site_at(w)) { continue; }
						const reg_insn word = out_->code[w];
						if (const reg_insn fetch = held_fetch(word); fetch.op() != reg_op::r_halt) {
							const uint8_t reg = held_in(fetch);
							if (reg == k_reg_none) { continue; }
							out_->held_words.push_back({ w, word });
							const bool typed = word.op() == reg_op::r_this_index_s || word.op() == reg_op::r_deref_index_s || word.op() == reg_op::r_name_index_s;
							out_->code[w] = reg_insn::abc(typed ? reg_op::r_held_index_s : reg_op::r_held_index, word.a(), reg);
						} else if (word.op() == reg_op::r_elem_put) {
							uint32_t& put = out_->code[w + 1].raw;
							const auto held_at = [&](uint8_t at, bool field, bool name) {
								if (!field && !name && (at >= frame_slots_ || !reference_slot_[at])) { return k_reg_none; }
								return held_in(name ? reg_insn::abx(reg_op::r_name_index, 0, at) : reg_insn::abc(field ? reg_op::r_this_index : reg_op::r_deref_index, 0, at));
							};
							if (const uint8_t reg = held_at(static_cast<uint8_t>(put), (put & k_put_to_field) != 0, (put & k_put_to_name) != 0); reg != k_reg_none) { put = (put & ~0xFFu) | k_put_to_held | reg; }
							if (const uint8_t reg = put & k_put_element ? held_at(word.a(), (put & k_put_from_field) != 0, (put & k_put_from_name) != 0) : k_reg_none; reg != k_reg_none) {
								put |= k_put_from_held;
								out_->code[w] = reg_insn::abc(reg_op::r_elem_put, reg, word.b(), word.c());
							}
						}
					}
				}
				out_->frame_size += static_cast<uint32_t>(kept.size());
			}

			// A counted loop's step and its `<` back edge run in one dispatch: both words stay, so a jump to the test (a `continue`) finds it as it was
			void join_loop_steps() {
				for (uint32_t w = 0; w + 1 < out_->body_words; w += reg_op_two_words(out_->code[w].op()) ? 2 : 1) {
					const reg_insn step = out_->code[w], test = out_->code[w + 1];
					if (step.op() != reg_op::r_add_ik || step.a() != step.b() || (test.op() != reg_op::r_cmp_jmp_ii && test.op() != reg_op::r_cmp_jmp_ik) || test.a() != step.a()) { continue; }
					if (test.c() != (static_cast<uint8_t>(reg_cmp::lt) | k_cmp_back_edge)) { continue; }
					out_->code[w] = reg_insn::abc(test.op() == reg_op::r_cmp_jmp_ii ? reg_op::r_add_ik_lt_ii : reg_op::r_add_ik_lt_ik, step.a(), step.b(), step.c());
				}
			}

			// A float + - * and the word behind it that takes its value run in one dispatch, both words staying as they were
			void join_float_words() {
#ifdef JAI_MUST_TAIL
				for (uint32_t w = 0; w + 1 < out_->body_words; w += reg_op_two_words(out_->code[w].op()) ? 2 : 1) {
					const reg_insn first = out_->code[w], next = out_->code[w + 1];
					const reg_op joined = float_pair(first.op(), next.op(), next.b() == first.a(), next.c() == first.a());
					if (joined == reg_op::r_op_count) { continue; }
					out_->code[w] = reg_insn::abc(joined, first.a(), first.b(), first.c());
					++w;   // the second one is no pair's first
				}
#endif
			}
			static reg_op float_pair(reg_op first, reg_op next, bool as_b, bool as_c) {
#define JAI_PAIR(FIRST, SECOND, AT) if (first == float_word(#FIRST) && next == float_word(#SECOND) && (#AT[0] == 'b' ? as_b : as_c && !as_b)) { return reg_op::r_##FIRST##_##SECOND##_##AT; }
				JAI_FLOAT_PAIRS(JAI_PAIR)
#undef JAI_PAIR
				return reg_op::r_op_count;
			}
			static constexpr reg_op float_word(std::string_view name) {
				return name == "add" ? reg_op::r_add_ff : name == "sub" ? reg_op::r_sub_ff : name == "mul" ? reg_op::r_mul_ff : name == "div" ? reg_op::r_div_ff : reg_op::r_narrow_f;
			}

			// The word at pc leaves the register form where its guard fails, for the general form to go on at resume_ip over the operand stack
			// as it stands here
			void note_exit(uint32_t pc, uint32_t resume_ip) { note_exit(pc, resume_ip, stack_); }
			void note_exit(uint32_t pc, uint32_t resume_ip, const std::vector<operand>& entries) {
				exit_note note;
				note.pc = pc;
				note.resume_ip = resume_ip;
				note.entries = entries;
				exits_.push_back(std::move(note));
			}

			// The word at pc reads through the slot's reference while a container evaluated ahead of it waits for its index, or a receiver for its keep: where the
			// reference names a host's property it leaves before the getter runs (vm_backend::reg_getter_exit), and the exit does what waits first. So does a read
			// written behind its LOAD, at read_ip, where the getter could change what was read since. A twin's words, behind the body, run the getter
			void note_getter(uint32_t pc, uint32_t resume_ip, size_t below, size_t slot, uint32_t read_ip) {
				if (!container_waits(below) && !keep_waits(slot) && (out_->body_words || !(read_again_[resume_ip] || reads_between(read_ip, resume_ip)))) { return; }
				note_exit(pc, resume_ip);
				exits_.back().getter = true;
			}
			// Anything but a literal and a plain local, which nothing else names. A receiver's step reads nothing
			bool reads_between(uint32_t from, uint32_t to) const {
				return from < to && std::any_of(c_.code.begin() + from + 1, c_.code.begin() + to, [&](const vm_instruction& ins) {
					return ins.op == opcode::op_load ? ins.a >= all_slots_ || !plain_[ins.a]
					    : ins.op != opcode::op_const && ins.op != opcode::op_unary && ins.op != opcode::op_binary && ins.op != opcode::op_math && ins.op != opcode::op_capture_arg;
				});
			}
			// What stands between a read that is still pending and `to` called nothing, stored nothing and counted nothing up: flush_all and keep_receivers write it ahead of those
			bool runs_again(uint32_t from, uint32_t to) const {
				return from <= to && std::none_of(c_.code.begin() + from, c_.code.begin() + to, [](const vm_instruction& ins) {
					switch (ins.op) {
					case opcode::op_call: case opcode::op_call_from_scratch: case opcode::op_call_method: case opcode::op_class_operator: case opcode::op_new: case opcode::op_format_call: case opcode::op_yield:
					case opcode::op_store: case opcode::op_compound_store: case opcode::op_incdec: case opcode::op_set_member: case opcode::op_set_static: case opcode::op_member_compound:
					case opcode::op_index_store: case opcode::op_index_compound_fused: case opcode::op_call_temp: return true;
					case opcode::op_call_builtin: return ins.a != 0 || ins.c >> 4 == 11;
					default: return false;
					}
				});
			}
			// Of the names a late keep passes only a T& parameter may be such a property (vm_compiler::calls_alone_run)
			bool keep_waits(size_t slot) const {
				return std::any_of(stack_.begin(), stack_.end(), [](const operand& e) { return e.keep != k_invalid_u32; }) &&
				       std::any_of(parameters_->begin(), parameters_->end(), [&](const parameter& p) { return p.is_reference && slot_of(p) == slot; });
			}
			bool container_waits(size_t below) const {
				return std::any_of(stack_.begin(), stack_.begin() + static_cast<std::ptrdiff_t>(below), [&](const operand& e) { return e.view != k_invalid_u32 || (fetch_pending(e) && waits_[e.ip]); });
			}

			// A reference's typed read that is a call's argument is its general one: a T& parameter takes the place behind it, and the call asks what any other takes
			void read_as_argument(operand& e) {
				if (e.at != operand::where::position || e.fetched == k_invalid_u32 || out_->code[e.fetched].op() != reg_op::r_deref_k) { return; }
				const reg_insn read = out_->code[e.fetched];
				out_->code[e.fetched] = reg_insn::abc(reg_op::r_deref_v, read.a(), read.b());
				std::erase_if(exits_, [&](const exit_note& note) { return note.pc == e.fetched; });
				e.kind = vkind::unknown;
			}

			// Each exit after the body: its lazy entries written to their positions, then the word that hands the activation over
			void write_exits() {
				out_->body_words = static_cast<uint32_t>(out_->code.size());
				std::vector<reg_kind_exit> written(exits_.size());
				for (size_t n = 0; n < exits_.size(); ++n) {
					exit_note& note = exits_[n];
					if (note.copy_of != k_invalid_u32) {
						written[n] = written[note.copy_of];
					} else {
						written[n].exit_pc = static_cast<uint32_t>(out_->code.size());
						written[n].depth = static_cast<uint32_t>(note.entries.size());
						const uint32_t at = out_->source_ips[note.pc];
						stack_.swap(note.entries);
						if (const auto pending = std::find_if(stack_.begin(), stack_.end(), fetch_pending); pending != stack_.end()) {   // the general form goes back to its LOAD
							assert(runs_again(pending->ip, note.resume_ip) && "an exit goes back over a call or a store");
							const size_t kept = static_cast<size_t>(pending - stack_.begin());
							if (stack_.size() - kept > 1) { emit(reg_insn::abc(reg_op::r_kill_regs, position(kept), static_cast<uint8_t>(stack_.size() - kept)), at); }
							note.resume_ip = pending->ip;
							stack_.resize(kept);
						}
						keep_receivers(at);
						const auto extended = [&](reg_ext_op subop, uint32_t payload, size_t depth, uint8_t container = k_reg_none) {
							reg_extended_op x;
							x.subop = subop;
							x.r0 = container;
							x.aux = static_cast<uint16_t>(depth);
							x.payload = payload;
							out_->extended_ops.push_back(x);
							emit(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(out_->extended_ops.size() - 1)), at);
						};
						for (size_t i = 0; i < stack_.size(); ++i) {   // back to a container's read ahead of what an operand above it may run
							if (const uint32_t view = std::exchange(stack_[i].view, k_invalid_u32); view != k_invalid_u32) { extended(reg_ext_op::ext_deopt, view - views_[view], i, position(i)); }
							materialize(i, at);
						}
						assert(exits_.size() == written.size() && "an exit's own words have no exit");
						for (size_t cs = 0; cs < out_->call_sites.size(); ++cs) {   // the general form's call takes the callee its probe finds
							if (out_->finds_callee_at_call(cs, note.resume_ip)) { extended(reg_ext_op::ext_stack_op, out_->call_runtime[cs].probe_ip, stack_.size()); }
						}
						extended(reg_ext_op::ext_deopt, note.resume_ip, stack_.size());
						stack_.clear();
					}
					written[n].pc = note.pc;
					written[n].getter = note.getter;
					out_->kind_exits.push_back(written[n]);
				}
				std::sort(out_->kind_exits.begin(), out_->kind_exits.end(), [](const reg_kind_exit& a, const reg_kind_exit& b) { return a.pc != b.pc ? a.pc < b.pc : a.getter < b.getter; });
			}

			// A copied leaf's entry while its passes are counted: the counting word, the words the leaf begins with again, up to where one does nothing of the
			// next's work, and on behind them
			void write_counted_entry(uint16_t index) {
				reg_inline_site& site = out_->inline_sites[index];
				const uint32_t ip = site.call_source_ip;
				site.count_pc = emit(reg_insn::abx(reg_op::r_leaf_count, 0, index), ip);
				uint32_t w = site.entry_pc;
				bool reaches = true;
				for (uint32_t until = w + 1; w < until;) {
					const reg_insn word = out_->code[w];
					const reg_op op = word.op();
					const uint32_t width = reg_op_two_words(op) ? 2 : 1;
					const uint32_t to = op == reg_op::r_guard_class ? site.twin_pc : op == reg_op::r_arr_get_v ? k_invalid_u32 : branch_of(*out_, w);
					const bool skips = op == reg_op::r_size || op == reg_op::r_elem_put;   // over the words that do its work where it does not
					if (skips) { until = std::max(until, to); }
					if (op == reg_op::r_this_index_t) { until = std::max(until, w + 3); }
					if (held_fetch(word).op() != reg_op::r_halt || (op == reg_op::r_arr_get_v && out_->code[w + 1].op() == reg_op::r_leaf_exit)) { until = std::max(until, w + 2); }
					const uint32_t at = emit(word, ip);
					if (width == 2) { emit_operand_word(out_->code[w + 1], ip); }
					if (to != k_invalid_u32 && !skips) {
						const int32_t off = static_cast<int32_t>(to) - static_cast<int32_t>(at + width);
						if (width == 2) { out_->code[at + 1] = reg_insn::rel(off); }
						else if (op == reg_op::r_jmp) { out_->code[at] = reg_insn::sj(op, off); }
						else {
							out_->code[at] = reg_insn::asbx(op, word.a(), static_cast<int16_t>(off));
							reaches = reaches && off >= INT16_MIN;
						}
					}
					if (const auto note = std::find_if(copies_.begin(), copies_.end(), [&](const copied_note& copy) { return copy.pc == w; }); note != copies_.end()) {
						copied_note again = *note;
						again.pc = at;
						copies_.push_back(again);
					}
					w += width;
				}
				emit(reg_insn::sj(reg_op::r_jmp, static_cast<int32_t>(w) - static_cast<int32_t>(out_->code.size() + 1)), ip);
				if (reaches) { site.count_words = w - site.entry_pc; }
			}

			// Out-of-line slow twins for register-inlined call sites: materialize any lazy operands/args,
			// execute the ordinary register call word, and jump back to the word after the inlined region.
			// So stands the method call of a CALL_BUILTIN whose receiver may be an object.
			void write_inline_twins() {
				twins_at_ = static_cast<uint32_t>(out_->code.size());
				const reg_inline_hooks* const saved_inliner = inliner_;
				const uint32_t saved_skip_ip = skip_ip_;
				const uint32_t saved_skip_until = skip_until_ip_;
				inliner_ = nullptr;
				skip_until_ip_ = 0;
				for (twin_note& note : twins_) {
					const uint32_t twin_pc = static_cast<uint32_t>(out_->code.size());
					(note.builtin_idx != k_invalid_u32 ? out_->builtin_runtime[note.builtin_idx].method_pc : out_->inline_sites[note.inline_idx].twin_pc) = twin_pc;
					if (note.guard_rel_word != k_invalid_u32) {
						out_->code[note.guard_rel_word] = reg_insn::rel(static_cast<int32_t>(twin_pc) - static_cast<int32_t>(note.guard_rel_word + 1));
					}
					stack_.swap(note.twin_stack);
					if (note.probe_ip != k_invalid_u32) {
						skip_ip_ = k_invalid_u32;
						skip_until_ip_ = 0;
						last_fetch_ = SIZE_MAX;
						prior_fetch_ = SIZE_MAX;
						last_writer_ = k_invalid_u32;
						out_->call_runtime[note.cs_idx].probe_pc = twin_pc;
						if (out_->call_sites[note.cs_idx].flags & k_rcall_probed) { emit(reg_insn::abx(reg_op::r_probe_callee, k_reg_none, note.cs_idx), note.probe_ip); }
						for (uint32_t k = note.probe_ip + 1; k < note.ip; ++k) {
							if (k == skip_ip_ || k < skip_until_ip_) { continue; }
							translate(k);
						}
						for (size_t k = stack_.size() - out_->call_sites[note.cs_idx].argc; k < stack_.size(); ++k) { read_as_argument(stack_[k]); }   // no exit follows a twin's words
						flush_all(note.ip);
						keep_receivers(note.ip);
						stack_.clear();
						const uint32_t call_pc = emit(reg_insn::abx(reg_op::r_call_direct, note.arg_base, note.cs_idx), note.ip);
						out_->call_runtime[note.cs_idx].call_pc = call_pc;
					} else {
						for (size_t i = 0; i < stack_.size(); ++i) {
							materialize(i, note.ip);
							for (const element_words& e : note.elements) {
								if (e.depth != i) { continue; }
								if (e.fetch.op() != reg_op::r_halt) { emit(e.fetch, e.fetch_ip); }
								mark_element(emit(e.read, e.ip), true, e.argument);
							}
							for (const made_vector& v : note.vectors) {
								if (v.word.a() != position(i)) { continue; }
								emit(v.word, v.ip);
								emit_operand_word(v.registers, v.ip);
							}
						}
						keep_receivers(note.ip);
						stack_.clear();
						const reg_op call_op = note.is_method ? reg_op::r_call_method : reg_op::r_call_direct;
						const uint32_t call_pc = emit(reg_insn::abx(call_op, note.arg_base, note.cs_idx), note.ip);
						out_->call_runtime[note.cs_idx].call_pc = call_pc;
					}
					if (std::any_of(held_loops_.begin(), held_loops_.end(), [&](const auto& loop) { return loop.first <= note.ip && note.ip <= loop.second; })) { emit(reg_insn::abc(reg_op::r_loop_enter, 0), note.ip); }
					const uint32_t jmp_pc = static_cast<uint32_t>(out_->code.size());
					if (const auto join = std::find_if(begins_.begin(), begins_.end(), [&](const beginning& at) { return at.word == note.join_pc; }); join != begins_.end()) { note_beginning(jmp_pc, join->ip); }
					emit(reg_insn::sj(reg_op::r_jmp, static_cast<int32_t>(note.join_pc) - static_cast<int32_t>(jmp_pc + 1)), note.ip);
					if (note.builtin_idx == k_invalid_u32 && out_->inline_sites[note.inline_idx].copied) { write_counted_entry(note.inline_idx); }
				}
				inliner_ = saved_inliner;
				skip_ip_ = saved_skip_ip;
				skip_until_ip_ = saved_skip_until;
			}

			// The words that read the constant a leaf's word w loads into a position, each an arithmetic word or a compare: an operand's one reader, or every
			// reader of a call's argument in the leaf inlined there, which reads its parameter as often as it names it. false: another word reads it, or may
			static bool leaf_constant_readers(const reg_chunk& leaf, const std::vector<bool>& joins, uint32_t w, std::vector<uint32_t>& readers) {
				const uint8_t at = leaf.code[w].a();
				uint32_t argument_until = 0;
				readers.clear();
				auto read = [&](uint32_t word) {   // true: its last reader
					readers.push_back(word);
					const reg_inline_site* const inlined = leaf.inline_sites.empty() ? nullptr : leaf.inline_site_at(word);
					if (inlined) { argument_until = inlined->end_pc; }
					return !inlined;
				};
				for (uint32_t next = w + 1; next < leaf.body_words && !joins[next]; ++next) {
					if (!readers.empty() && next >= argument_until) { return true; }
					const reg_insn ins = leaf.code[next].alone();
					switch (ins.op()) {
					case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii:
					case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii:
					case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff:
						if ((ins.b() == at || ins.c() == at) && read(next)) { return true; }
						if (ins.a() == at) { return !readers.empty(); }
						break;
					case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ff:
						return (ins.a() == at || ins.b() == at) && read(next);
					case reg_op::r_mov_s: case reg_op::r_i2f: case reg_op::r_add_ik: case reg_op::r_neg_i: case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_to_int: case reg_op::r_math_f: case reg_op::r_deref_k:
						if (ins.b() == at) { return false; }
						if (ins.a() == at) { return !readers.empty(); }
						break;
					case reg_op::r_load_i16: case reg_op::r_load_k_s: case reg_op::r_this_get_k:
						if (ins.a() == at) { return !readers.empty(); }
						break;
					default:
						return false;
					}
				}
				return false;
			}

			// A loop constant's register, by its kind and payload: k_reg_none (and the next pass gives it one) until the prologue loads it
			uint8_t kreg_of(vkind kind, int64_t bits, uint32_t constant, uint32_t ip) {
				if (!in_loop_[ip] || (constant != k_invalid_u32 && constant > 0xFFFF)) { return k_reg_none; }
				if (yields_) { return k_reg_none; }   // each resume would load them again, and the operands park over the slots
				for (const kconst& k : kconsts_) {
					if (k.kind == kind && k.bits == bits) { return k.reg; }
				}
				if (kconsts_frozen_ || frame_slots_ + max_depth_ + kconsts_.size() >= k_reg_limit) { return k_reg_none; }
				kconst k;
				k.kind = kind;
				k.bits = bits;
				k.constant = constant;
				k.reg = static_cast<uint8_t>(frame_slots_ + kconsts_.size());
				kconsts_.push_back(k);
				kconsts_wanted_ = true;
				return k_reg_none;
			}

			// Where a frame goes on when a class compound's general form stored the operator's result itself (class_compound::skip), k_invalid_u32: no such call
			uint32_t behind_compound(uint32_t ip) const {
				const class_compound* const compound = src_->call_sites[c_.code[ip].b].compound.get();
				return compound && compound->skip ? ip + 1 + compound->skip : k_invalid_u32;
			}

			// The operand depth before each ip, by walking every path from the entry (a join's depths must agree)
			bool compute_depths(reg_translation& result) {
				const uint32_t n = static_cast<uint32_t>(c_.code.size());
				depth_at_.assign(n, -1);
				targets_.assign(n, false);
				read_late_.assign(n, false);
				waits_.assign(n, false);
				jumps_in_.assign(n, 0);
				const auto jump_in = [&](uint32_t to, uint32_t from) {   // one from below, or by another op than a branch, leaves the join's kinds unknown
					uint32_t& jumps = jumps_in_[to];
					jumps = from < to && jumps != k_invalid_u32 ? jumps + 1 : k_invalid_u32;
				};
				std::vector<uint32_t> work{0};
				depth_at_[0] = 0;
				auto reach = [&](uint32_t ip, int32_t depth) {
					if (ip >= n) { return true; }
					if (depth_at_[ip] < 0) { depth_at_[ip] = depth; work.push_back(ip); return true; }
					return depth_at_[ip] == depth;
				};
				while (!work.empty()) {
					const uint32_t ip = work.back();
					work.pop_back();
					const vm_instruction& ins = c_.code[ip];
					const int32_t d = depth_at_[ip];
					uint32_t pops = 0, pushes = 0;
					if (!stack_effect(ins, c_, pops, pushes)) { refuse(result, "an op the translator has no stack effect for", ip); return false; }
					if (static_cast<int32_t>(pops) > d) { refuse(result, "an op pops below its frame", ip); return false; }
					const int32_t after = d - static_cast<int32_t>(pops) + static_cast<int32_t>(pushes);
					max_depth_ = std::max<uint32_t>(max_depth_, static_cast<uint32_t>(std::max(d, after)));
					if ((ins.op == opcode::op_loop_back || ins.op == opcode::op_jump) && ins.a <= ip) { loops_.push_back({ ins.a, ip }); }   // a range-for goes back by a JUMP
					switch (ins.op) {
					case opcode::op_jump:
					case opcode::op_loop_back:
						targets_[ins.a] = true;
						jump_in(ins.a, ip);
						if (!reach(ins.a, after)) { refuse(result, "a join whose depths differ", ip); return false; }
						continue;
					case opcode::op_jump_if_false:
						if (words_land(ip - 1)) { break; }   // the word that lands them leaves the register form where they are none
						[[fallthrough]];
					case opcode::op_jump_if_true:
					case opcode::op_null_guard:
					case opcode::op_try_push:
						targets_[ins.a] = true;
						jump_in(ins.a, ins.op == opcode::op_jump_if_false || ins.op == opcode::op_jump_if_true ? ip : k_invalid_u32);
						if (!reach(ins.a, after)) { refuse(result, "a join whose depths differ", ip); return false; }
						break;
					case opcode::op_index:
					case opcode::op_index_store:
						if (ins.b != 0) { read_late_[ip - ins.b - 1] = waits_[ip - ins.b - 1] = true; }
						break;
					case opcode::op_call_builtin:
						if (const uint32_t distance = src_->call_sites[ins.b].receiver_distance; distance != 0) { read_late_[ip - distance] = true; }
						break;
					case opcode::op_class_operator:
						if (const uint32_t to = behind_compound(ip); to != k_invalid_u32) {
							targets_[to] = true;
							jumps_in_[to] = k_invalid_u32;
						}
						break;
					case opcode::op_return:
					case opcode::op_halt:
					case opcode::op_throw:
					case opcode::op_error:
						continue;
					case opcode::op_switch_table: {
						const chunk::switch_table& table = c_.switch_tables[ins.b];
						for (const uint32_t target : table.targets) {
							targets_[target] = true;
							jumps_in_[target] = k_invalid_u32;
							if (!reach(target, after)) { refuse(result, "a join whose depths differ", ip); return false; }
						}
						targets_[table.no_match] = true;
						jumps_in_[table.no_match] = k_invalid_u32;
						if (!reach(table.no_match, after)) { refuse(result, "a join whose depths differ", ip); return false; }
						break;
					}
					default:
						break;
					}
					if (!reach(ip + 1, after)) { refuse(result, "a join whose depths differ", ip + 1); return false; }
				}
				for (uint32_t ip = 0; ip < n; ++ip) {   // a jump over what no way reaches: the code runs on
					const uint32_t to = c_.code[ip].a;
					if (c_.code[ip].op != opcode::op_jump || depth_at_[ip] < 0 || to <= ip + 1 || jumps_in_[to] != 1) { continue; }
					if (std::all_of(depth_at_.begin() + ip + 1, depth_at_.begin() + to, [](int32_t depth) { return depth < 0; })) {
						targets_[to] = false;
						jumps_in_[to] = 0;
					}
				}
				find_containers();
				in_loop_.assign(n, false);
				for (const auto& [head, back] : loops_) { for (uint32_t i = head; i <= back; ++i) { in_loop_[i] = true; } }
				return true;
			}

			// The element reads whose reference is only the container of the store or the subscript behind them, with an index between that runs nothing, or of the
			// loop behind them, which holds the array or the map itself: its handle does all it would
			void find_containers() {
				const uint32_t n = static_cast<uint32_t>(c_.code.size());
				container_only_.assign(n, false);
				views_.assign(n, 0);
				read_again_.assign(n, false);
				for (uint32_t ip = n; ip-- > 0;) {
					const vm_instruction& ins = c_.code[ip];
					uint32_t behind = 0;   // the instructions between the container's last and this one
					if (ins.op == opcode::op_iter_init && ip && !targets_[ip] && c_.code[ip - 1].op == opcode::op_index) { container_only_[ip - 1] = !(c_.code[ip - 1].a & (index_flag_lvalue_write | index_flag_transient_read)); }
					if (ins.op == opcode::op_index_store || ins.op == opcode::op_index) { behind = ins.a & index_flag_lvalue_shape ? ins.b : 0; }
					else if (ins.op == opcode::op_index_compound_fused && ins.b >> index_behind_shift) { behind = (ins.b >> index_behind_shift) + (ins.a & compound_flag_value_first ? 0 : 1); }
					if (behind && c_.code[ip - behind - 1].op == opcode::op_index && !(c_.code[ip - behind - 1].a & (index_flag_lvalue_write | index_flag_transient_read))) { container_only_[ip - behind - 1] = true; }
					if (ins.op == opcode::op_capture_arg && ((ins.c >> 2) & 7u) == capture_form_receiver && ins.a == receiver_view && (ins.b & k_receiver_late)) { find_view(ip); }
				}
			}
			// So is the element ahead of a late receiver_view, where nothing jumps in before the subscript or the store
			void find_view(uint32_t ip) {
				uint32_t user = ip, pops = 0, pushes = 0;
				do {
					if (++user >= c_.code.size() || targets_[user] || !stack_effect(c_.code[user], c_, pops, pushes)) { return; }
				} while (depth_at_[user] - static_cast<int32_t>(pops) >= depth_at_[ip]);
				const opcode use = c_.code[user].op;
				if (far_ || c_.code[ip - 1].op != opcode::op_index || (use != opcode::op_index && use != opcode::op_index_store && use != opcode::op_index_compound_fused)) { return; }
				container_only_[ip - 1] = true;
				views_[ip] = c_.code[ip].b & ~k_receiver_late;
				std::fill(read_again_.begin() + (ip - views_[ip]), read_again_.begin() + ip, true);
			}

			static bool plain_type(const type_info* t, const type_info* canonical) {
				return t && canonical && !t->is_enum && t->id == canonical->id && !t->dynamic_slot;
			}

			reg_slot_kind kind_of_declared(const type_info* t) {
				if (plain_type(t, scalars_.int_type)) { return reg_slot_kind::scalar_int; }
				if (plain_type(t, scalars_.float_type)) { return reg_slot_kind::scalar_float; }
				if (plain_type(t, scalars_.bool_type)) { return reg_slot_kind::scalar_bool; }
				return reg_slot_kind::managed;
			}

			// An auto locks to its first value's type (one the checker gives a type of its own, a var's among them, is as spelled)
			static bool locks_to_first_value(const variable_decl& decl) { return decl.auto_spelled && !decl.type; }

			// What the slot of the declaration at ip holds for good: its spelled type, or the type of an auto's first value. The checker's word for
			// that value may rest on names a later unit rebinds, so the declaration tests it
			reg_slot_kind kind_of_declaration(const variable_decl& decl, uint32_t ip) {
				if (!locks_to_first_value(decl)) { return kind_of_declared(decl.type.get()); }
				if (decl.inferred_type) { return kind_of_declared(decl.inferred_type.get()); }
				if (ip == 0 || c_.code[ip].b == 0 || targets_[ip]) { return reg_slot_kind::managed; }
				const vkind first = guarded_kind(ip - 1);
				return first == vkind::int_kind ? reg_slot_kind::scalar_int : first == vkind::float_kind ? reg_slot_kind::scalar_float : first == vkind::bool_kind ? reg_slot_kind::scalar_bool : reg_slot_kind::managed;
			}

			// A raw slot is the function's own plain int, float or bool local (DESIGN §6): every declaration of the slot (the slot
			// pass reuses slots across scopes) is one of the same kind, none escapes by reference, and no op of the body rebinds it
			// as a reference or reaches it through a cell
			// plain_: a slot only its own by-value declarations write, which nothing reaches by reference or through a cell, so the
			// stack's LOAD of it is a copy of the slot. raw_: a plain slot every declaration of which is the same plain int, float or bool
			void find_raw_slots() {
				raw_.assign(all_slots_, reg_slot_kind::managed);
				plain_.assign(all_slots_, false);
				char_slot_.assign(all_slots_, false);
				reference_slot_.assign(all_slots_, false);
				for (const uint32_t s : c_.reference_slots) { if (s < all_slots_) { reference_slot_[s] = true; } }
#ifdef JAISCRIPT_REG_DEPTH_CHECK
				out_->slot_notes.assign(all_slots_, 0);
				auto note = [&](size_t slot, uint8_t why) { if (slot < all_slots_ && !out_->slot_notes[slot]) { out_->slot_notes[slot] = why; } };
#else
				auto note = [](size_t, uint8_t) {};
#endif
				std::vector<uint8_t> seen(all_slots_, 0);   // 0 none, 1 candidate, 2 refused
				std::vector<uint8_t> typed(all_slots_, 0);  // 0 none, 1 one scalar kind so far, 2 not raw
				auto offer = [&](size_t slot, bool plain, reg_slot_kind k, uint8_t why) {
					if (slot >= all_slots_) { return; }
					if (temp_slot(slot)) { k = reg_slot_kind::managed; }
					if (!plain) { seen[slot] = 2; note(slot, why); return; }
					if (seen[slot] == 0) { seen[slot] = 1; }
					if (k == reg_slot_kind::managed) { typed[slot] = 2; }
					else if (typed[slot] == 0) { typed[slot] = 1; raw_[slot] = k; }
					else if (typed[slot] == 1 && raw_[slot] != k) { typed[slot] = 2; }
				};
				if (parameters_) {
					for (const parameter& p : *parameters_) {
						if (p.slot_index == SIZE_MAX) { continue; }
						const bool plain = !p.is_reference && !p.ref_escaping && !p.binds_capture && !p.declared_ref_escapes;
						offer(slot_of(p), plain, kind_of_declared(p.type.get()), 3);
						if (plain && slot_of(p) < all_slots_ && plain_type(p.type.get(), scalars_.char_type)) { char_slot_[slot_of(p)] = true; }
					}
				}
				for (const iter_proto& proto : c_.iter_protos) {   // a range-for's by-value variable: ITER_NEXT writes its element's copy (a typed one converted)
					if (proto.slot == SIZE_MAX) { continue; }
					const bool plain = !proto.is_reference && !proto.binds_map_entry;
					offer(proto.slot, plain, proto.element_type ? kind_of_declared(proto.element_type.get()) : reg_slot_kind::managed, proto.is_reference ? 8 : 9);
					if (plain && proto.slot < all_slots_ && plain_type(proto.element_type.get(), scalars_.char_type)) { char_slot_[proto.slot] = true; }
				}
				for (const vm_instruction& ins : c_.code) {
					switch (ins.op) {
					case opcode::op_closure: {
						if (ins.a < c_.closure_protos.size()) {
							const closure_proto& proto = c_.closure_protos[ins.a];
							const bool def_ref = proto.default_capture == static_cast<uint8_t>(lambda_expr::capture_default::by_reference);
							const auto shared = [&](size_t slot) {
								if (slot >= all_slots_) { return; }
								seen[slot] = 2;
								note(slot, 1);
							};
							if (def_ref) {
								for (const auto& [sym, slot] : proto.outer_slot_plan) { shared(slot); }
							}
							for (const auto& cap : proto.captures) {
								if (!cap.by_reference) { continue; }
								shared(cap.outer_slot);
								for (const auto& [sym, slot] : proto.outer_slot_plan) { if (sym == cap.symbol_id) { shared(slot); } }
							}
						} else {
							std::fill(seen.begin(), seen.end(), uint8_t{2});
							for (uint32_t s = 0; s < all_slots_; ++s) { note(s, 1); }
						}
						break;
					}
					case opcode::op_bind_captures: {
						const uint32_t end = ins.a + ins.b;
						for (uint32_t s = ins.a; s < end && s < all_slots_; ++s) {
							seen[slot_of(s)] = 2;
							note(slot_of(s), 1);
						}
						break;
					}
					case opcode::op_fresh_cell:
					case opcode::op_decl_share: {   // a static local's storage takes its own slot, no other
						offer(slot_of(*static_cast<const variable_decl*>(c_.nodes[ins.a].get())), false, reg_slot_kind::managed, 1);
						break;
					}
					case opcode::op_decl_var: {
						const auto* decl = static_cast<const variable_decl*>(c_.nodes[ins.a].get());
						const bool plain = !decl->ref_escaping && !decl->is_static && !decl->owning_reference() &&
						                   !(decl->type && decl->type->is_reference());
						offer(slot_of(*decl), plain, kind_of_declaration(*decl, static_cast<uint32_t>(&ins - c_.code.data())), 3);
						if (plain && !decl->auto_spelled && slot_of(*decl) < all_slots_ && plain_type(decl->type.get(), scalars_.char_type)) { char_slot_[slot_of(*decl)] = true; }
						break;
					}
					case opcode::op_vec_words: {
						const bool integral = detail::math::integral(static_cast<script_value_type>(ins.b & 0xFF)) || (ins.b & 0xFF) == static_cast<uint32_t>(script_value_type::jai_int_type);
						for (uint32_t k = 0; k < detail::words_landed(ins.b); ++k) { offer(slot_of(ins.a + k), true, integral ? reg_slot_kind::scalar_int : reg_slot_kind::scalar_float, 3); }
						break;
					}
					case opcode::op_decl_ref_value:
					case opcode::op_decl_ref_ident: {
						const auto* decl = static_cast<const variable_decl*>(c_.nodes[ins.a].get());
						offer(slot_of(*decl), false, reg_slot_kind::managed, 4);
						break;
					}
					case opcode::op_load:
						if (ins.a != k_invalid_u32 && (ins.c & load_flag_take)) { offer(ins.a, ins.c == load_flag_take, reg_slot_kind::managed, 5); }
						break;
					case opcode::op_call_temp:
						offer(ins.a, true, reg_slot_kind::managed, 0);
						break;
					case opcode::op_try_push:   // the unwinder writes the caught value
						if (ins.c != k_invalid_u32) { offer(ins.c, false, reg_slot_kind::managed, 3); }
						break;
					case opcode::op_destructure:
						for (const auto& [symbol, slot] : c_.destructure_protos[ins.a].names) { offer(slot, false, reg_slot_kind::managed, 3); }
						break;
					default:
						break;
					}
				}
				for (const uint32_t s : c_.operand_slots) { if (s < all_slots_) { seen[s] = 2; note(s, 1); } }
				for (uint32_t s = 0; s < all_slots_; ++s) {
					if (reference_slot_[s]) { seen[s] = 2; note(s, 6); }
					if (seen[s] == 0) { note(s, 7); }
					plain_[s] = seen[s] == 1;
					if (!plain_[s]) { char_slot_[s] = false; }
					if (!plain_[s] || typed[s] != 1) { raw_[s] = reg_slot_kind::managed; }
				}
			}

			// x = c ? a : b into a number's or a bool's slot, return c ? a : b, a jump onto a jump: the way that jumps there does the store, the
			// return or the jump itself, so its value is written where it goes. Last ways first: a jump's target has its own answer by then
			void end_ways() {
				ends_way_.assign(c_.code.size(), 0);
				std::vector<uint32_t> goes_to(c_.code.size(), k_invalid_u32);   // per op_jump: where its way comes to in the end, k_invalid_u32: nowhere
				for (uint32_t ip = static_cast<uint32_t>(c_.code.size()); ip-- > 0;) {
					const uint32_t to = c_.code[ip].a;
					if (c_.code[ip].op == opcode::op_jump) { goes_to[ip] = to; }
					if (c_.code[ip].op != opcode::op_jump || depth_at_[ip] < 0 || to <= ip || !targets_[to] || jumps_in_[to] == k_invalid_u32) { continue; }
					const vm_instruction& end = c_.code[to];
					const auto then = [&](opcode op) { return to + 1 < c_.code.size() && c_.code[to + 1].op == op && !targets_[to + 1]; };
					uint32_t behind = to + 1, next = k_invalid_u32;
					if (end.op == opcode::op_jump && end.a > to) {
						next = goes_to[to];
					} else if (end.op == opcode::op_return_convert && then(opcode::op_return)) {
						++behind;
					} else if (end.op == opcode::op_decl_var || end.op == opcode::op_store) {
						const size_t slot = written_slot(end);
						if (slot >= frame_slots_ || raw_[slot] == reg_slot_kind::managed || assumed(slot) || to + 2 >= c_.code.size()) { continue; }
						if (end.op == opcode::op_store && !(end.c & store_flag_no_result)) {
							if (!then(opcode::op_pop)) { continue; }
							++behind;
						}
						next = behind;
					} else if (end.op != opcode::op_return) {
						continue;
					}
					ends_way_[ip] = behind;
					goes_to[ip] = next;
					if (next != k_invalid_u32) {
						targets_[next] = true;
						if (jumps_in_[next] != k_invalid_u32) { ++jumps_in_[next]; }
					}
					if (--jumps_in_[to] == 0 && depth_at_[to - 1] >= 0 && !transfers_always(c_.code[to - 1].op)) { targets_[to] = false; }
				}
			}

			// A class, a shared_ptr<T> or an array<T> local: a temporary already under that type is its value (reg_decl_as_is)
			static bool lands_stamped(const variable_decl& decl) {
				if (!decl.type || decl.is_static || decl.site_kind != variable_decl::site_declaration) { return false; }
				const script_value_type t = decl.type->base_type;
				return (t == script_value_type::jai_object_type && !decl.type->type_name.empty()) ||
				       ((t == script_value_type::jai_shared_ptr_type || t == script_value_type::jai_array_type) && decl.type->element_type());
			}

			size_t slot_of(size_t source) const { return view_slot(source, frame_slots_, far_); }
			size_t slot_of(const variable_decl& decl) const { return slot_of(decl.slot_index); }
			size_t slot_of(const parameter& p) const { return slot_of(p.slot_index); }
			// the local each argument names, then those of a vector in components (call_expr::split_local)
			std::vector<uint32_t> argument_slots(uint32_t site_idx) const {
				const call_site& site = src_->call_sites[site_idx];
				std::vector<uint32_t> result = site.arg_slots;
				if (site.call_node < c_.nodes.size() && c_.nodes[site.call_node]->get_type() == node_type::call_expr) {
					for (const expression_ptr& argument : static_cast<const call_expr*>(c_.nodes[site.call_node].get())->arguments) {
						const auto* const split = argument->get_type() == node_type::call_expr ? static_cast<const call_expr*>(argument.get()) : nullptr;
						if (!split || !split->split_local) { continue; }
						for (const expression_ptr& part : split->arguments) {
							if (part->get_type() == node_type::identifier_expr) { result.push_back(static_cast<uint32_t>(static_cast<const identifier_expr*>(part.get())->binding.slot_index)); }
						}
					}
				}
				for (uint32_t& slot : result) { slot = static_cast<uint32_t>(slot_of(slot)); }
				return result;
			}
			uint32_t far_distance(size_t slot) const { return all_slots_ - static_cast<uint32_t>(slot); }   // below register 0
			// every slot from the first of these on is a compiler's temp, in the source's numbers
			bool temp_slot(size_t slot) const { return (slot < frame_slots_ ? slot + far_ : slot - frame_slots_) >= c_.first_temp_slot; }

			vkind kind_of_slot(uint32_t slot) const { return slot < frame_slots_ ? kind_held(slot) : vkind::unknown; }
			vkind kind_of_far_slot(size_t slot) const { return slot >= frame_slots_ && slot < all_slots_ ? kind_held(slot) : vkind::unknown; }
			vkind kind_held(size_t slot) const {
				switch (raw_[slot]) {
				case reg_slot_kind::scalar_int: return vkind::int_kind;
				case reg_slot_kind::scalar_float: return vkind::float_kind;
				case reg_slot_kind::scalar_bool: return vkind::bool_kind;
				default: return vkind::unknown;
				}
			}

			// What the checker predicts of the value ip leaves (chunk::static_kinds; where it predicts none, what a watched body left there), which no op may read as known: a plain int, float or bool
			// is a kind only behind a read that tests it (guarded_kind), a char only what a compare against a char literal tests
			static vkind kind_predicted(uint8_t row) {
				switch (row) {
				case static_kind_int: return vkind::int_kind;
				case static_kind_float: return vkind::float_kind;
				case static_kind_bool: return vkind::bool_kind;
				default: return vkind::unknown;
				}
			}
			vkind guarded_kind(uint32_t ip) const { return ip < kinds_->size() ? kind_predicted((*kinds_)[ip]) : vkind::unknown; }
			uint8_t predicted_code(uint32_t ip) const { return ip < kinds_->size() && ((*kinds_)[ip] == static_kind_char || (*kinds_)[ip] == static_kind_enum) ? (*kinds_)[ip] : uint8_t{0}; }
			bool holds_no_number(uint32_t ip) const { return ip < kinds_->size() && ((*kinds_)[ip] == static_kind_other || (*kinds_)[ip] == static_kind_math); }
			// guarded_kind, or an enum's value where the checker predicts one: what a member read and a call's landing can test
			vkind landed_kind(uint32_t ip) const {
				return ip < kinds_->size() && (*kinds_)[ip] == static_kind_enum ? vkind::enum_kind : guarded_kind(ip);
			}
			// the storage kind whose canonical word a guarded read lands, 0 for none
			static uint8_t typeid_of(vkind k) {
				switch (k) {
				case vkind::int_kind: return static_cast<uint8_t>(script_value::TYPEID_INT);
				case vkind::float_kind: return static_cast<uint8_t>(script_value::TYPEID_FLOAT);
				case vkind::bool_kind: return static_cast<uint8_t>(script_value::TYPEID_BOOL);
				case vkind::enum_kind: return k_kind_int_storage;
				default: return 0;
				}
			}
			static vkind storable(vkind k) { return k == vkind::char_kind || k == vkind::enum_kind ? vkind::unknown : k; }

			// The kind the checker predicts of the result a call at ip leaves at its operand position, which every landing of that result tests
			// (reg_chunk::typed_landings): none where the result goes elsewhere, where a jump comes in behind the call, or where what takes the T& it
			// hands back asks for the reference
			vkind predicted_result(uint32_t ip, uint8_t post_op) const {
				if (post_op != 0 || ip + 1 >= c_.code.size() || targets_[ip + 1]) { return vkind::unknown; }
				if (!hands_reference(ip)) { return landed_kind(ip); }
				const uint8_t row = (*kinds_)[ip] & ~static_kind_by_reference;
				return !reads_value_alone(ip, held_value::scalar) ? vkind::unknown : row == static_kind_enum ? vkind::enum_kind : kind_predicted(row);
			}
			bool hands_reference(uint32_t ip) const { return ip < kinds_->size() && ((*kinds_)[ip] & static_kind_by_reference); }
			// Whether the source op at ip takes a call's result as a handle's copy: `auto x = e` (a var where e may be null), `var x = e`,
			// `shared_ptr<T> x = e` or a by-value return
			bool takes_handle(uint32_t ip) const {
				if (ip >= c_.code.size() || targets_[ip]) { return false; }
				const vm_instruction& taker = c_.code[ip];
				if (taker.op == opcode::op_return_convert) { return taker.b != detail::return_operand_unclassified; }
				if (taker.op != opcode::op_decl_var || !taker.b) { return false; }
				const auto& decl = static_cast<const variable_decl&>(*c_.nodes[taker.a]);
				return decl.site_kind == variable_decl::site_declaration &&
				       (!decl.type || decl.type->base_type == script_value_type::jai_any_type || decl.type->base_type == script_value_type::jai_shared_ptr_type);
			}
			void push_result(uint32_t ip, uint8_t dst, vkind kind, bool value_alone = false) {
				operand e;
				e.kind = kind;
				e.maybe = kind == vkind::unknown ? predicted_code(ip) : uint8_t{0};
				stack_.push_back(e);
				if (kind != vkind::unknown) {
					if (out_->typed_landings.empty()) { out_->typed_landings.assign(c_.code.size(), 0); }
					out_->typed_landings[ip + 1] = static_cast<uint16_t>(dst | typeid_of(kind) << 8 | (value_alone || hands_reference(ip) ? reg_chunk::k_landing_value : 0));
				}
			}

			uint8_t position(size_t index) const { return static_cast<uint8_t>(operand_base_ + index); }

			// A word that fills an operand position and, whatever its operands hold, writes no slot
			bool only_fills(reg_insn w) const {
				const reg_op op = w.op();
				return w.a() >= operand_base_ &&
				       ((op >= reg_op::r_mov_s && op <= reg_op::r_load_null && !(op == reg_op::r_mov_v && w.c())) || (op >= reg_op::r_i2f && op <= reg_op::r_c2i) ||
				        (op >= reg_op::r_add_ii && op <= reg_op::r_narrow_f) || op == reg_op::r_far_get || op == reg_op::r_this_get_v || op == reg_op::r_this_get_k || op == reg_op::r_get_name ||
				        op == reg_op::r_deref_v || op == reg_op::r_deref_k || op == reg_op::r_field_get_ic);
			}

			uint32_t emit(reg_insn w, uint32_t ip) {
				assert((w.op() != reg_op::r_guard_probe || w.a() < k_reg_probe_words) && "a guard asks a word its call's probe holds");
				last_head_ = static_cast<uint32_t>(out_->code.size());
				if (!only_fills(w)) { settled_ = last_head_; }
				return emit_operand_word(w, ip);
			}
			// A slot the source's exit looks at (chunk::value_slot_list) may hold a class value: a raw one never does
			static bool holds_class_value(const chunk& source, const std::vector<reg_slot_kind>& kinds) {
				return std::any_of(source.value_slot_list.begin(), source.value_slot_list.end(), [&](uint32_t s) { return kinds[s] == reg_slot_kind::managed; });
			}
			// ahead of a return's word
			void emit_leave(uint32_t ip) {
				if (holds_class_value(c_, raw_)) { emit(reg_insn::abc(reg_op::r_value_leave, 0), ip); }
			}
			// A two-word op's second word: any bits, so no reader may take it for an instruction
			uint32_t emit_operand_word(reg_insn w, uint32_t ip) {
				out_->code.push_back(w);
				out_->source_ips.push_back(ip);
				return static_cast<uint32_t>(out_->code.size() - 1);
			}

			// A jump target: every path into it wrote its operands to their positions
			static bool transfers_always(opcode op) {
				switch (op) {
				case opcode::op_jump: case opcode::op_loop_back: case opcode::op_return: case opcode::op_halt: case opcode::op_throw: case opcode::op_error:
					return true;
				default:
					return false;
				}
			}

			void enter_block(uint32_t ip) {
				stack_.assign(static_cast<size_t>(depth_at_[ip]), operand{});
				last_writer_ = k_invalid_u32;
				const arrival& came = arrivals_[ip];
				if (ways_in_[ip] != k_invalid_u32 && came.ways == ways_in_[ip] && came.kinds.size() == stack_.size()) {
					for (size_t i = 0; i < stack_.size(); ++i) { stack_[i].kind = came.kinds[i]; }
				}
			}

			// A way into the join at ip, its operands at their positions: a position holds a number or a bool past the join where every way in left that kind
			void arrive(uint32_t ip) {
				arrival& came = arrivals_[ip];
				if (came.ways++ == 0) { came.kinds.assign(stack_.size(), vkind::unknown); }
				if (came.kinds.size() != stack_.size()) { came.kinds.clear(); }
				for (size_t i = 0; i < came.kinds.size(); ++i) {
					const vkind kind = !stack_[i].captured && (stack_[i].kind == vkind::int_kind || stack_[i].kind == vkind::float_kind || stack_[i].kind == vkind::bool_kind) ? stack_[i].kind : vkind::unknown;
					came.kinds[i] = came.ways == 1 || came.kinds[i] == kind ? kind : vkind::unknown;
				}
			}

			void materialize(size_t index, uint32_t ip) {
				operand& e = stack_[index];
				const uint8_t dst = position(index);
				switch (e.at) {
				case operand::where::position:
					return;
				case operand::where::field:
					fetched_at(e, ip);
					emit(reg_insn::abx(reg_op::r_this_get_v, dst, e.reg), e.ip);
					break;
				case operand::where::name:
					fetched_at(e, ip);
					emit(reg_insn::abx(reg_op::r_get_name, dst, static_cast<uint16_t>(e.imm)), e.ip);
					break;
				case operand::where::local:
					if (e.through) { fetched_at(e, ip); note_getter(emit(reg_insn::abc(reg_op::r_deref_v, dst, e.reg), e.ip), ip, index, e.reg, e.ip); }
					else if (e.kind == vkind::unknown) { emit(reg_insn::abc(reg_op::r_mov_v, dst, e.reg), e.ip); }
					else { emit(reg_insn::abc(reg_op::r_mov_s, dst, e.reg), ip); }
					break;
				case operand::where::imm:
					if (e.kind == vkind::bool_kind) { emit(reg_insn::abc(reg_op::r_load_b, dst, e.imm ? 1 : 0), ip); }
					else if (e.by_constant()) { emit(reg_insn::abx(reg_op::r_load_k_v, dst, static_cast<uint16_t>(c_.code[e.ip].a)), e.ip); }
					else { emit(reg_insn::asbx(reg_op::r_load_i16, dst, static_cast<int16_t>(e.imm)), ip); }
					break;
				case operand::where::compare: {
					uint8_t rhs = e.rhs;
					if (e.rhs_imm) {
						// a literal written on the left swapped sides: its own position is free, and the other operand holds the next one
						rhs = e.lhs == position(index + 1) ? dst : position(index + 1);
						emit(reg_insn::asbx(reg_op::r_load_i16, rhs, e.rhs_value), ip);
					}
					const uint8_t kind = e.operand_kind == vkind::float_kind ? k_cmp_kind_float : e.operand_kind == vkind::int_kind ? k_cmp_kind_int : k_cmp_kind_any;
					compare_in_literal(e);
					emit(reg_insn::abc(reg_op::r_cmp_val, dst, e.lhs, rhs), e.ip);
					emit_operand_word(reg_insn::word(static_cast<uint32_t>(kind) << 8 | static_cast<uint32_t>(e.cmp)), e.ip);
					e.kind = vkind::bool_kind;
					break;
				}
				}
				e.at = operand::where::position;
				last_writer_ = static_cast<uint32_t>(out_->code.size());
			}

			// x == "text", x != "text", whose words come next: the literal's LOAD_K_V, the last word written, compares a string where it is kept
			void compare_in_literal(const operand& e) {
				if (e.operand_kind != vkind::unknown || (e.cmp != reg_cmp::eq && e.cmp != reg_cmp::ne) || last_head_ + 1 != out_->code.size()) { return; }
				reg_insn& load = out_->code[last_head_];
				if (load.op() != reg_op::r_load_k_v || load.a() != e.rhs || e.lhs == e.rhs || c_.constants[load.bx()].raw_storage_index() != script_value::TYPEID_STRING) { return; }
				load = reg_insn::abx(reg_op::r_load_k_eq, load.a(), load.bx());
			}

			void flush_below(size_t top, uint32_t ip) {
				for (size_t i = 0; i < top; ++i) { materialize(i, ip); }
			}

			void flush_all(uint32_t ip) {
				flush_below(stack_.size(), ip);
				last_writer_ = k_invalid_u32;
			}

			// Every operand is at its position, and nothing an instruction ahead of here does is still to come
			bool operands_stand() const {
				return std::all_of(stack_.begin(), stack_.end(), [](const operand& e) { return e.at == operand::where::position && e.keep == k_invalid_u32 && e.view == k_invalid_u32; });
			}
			reg_insn last_op_word() const { return last_head_ < out_->code.size() ? out_->code[last_head_] : reg_insn{}; }
			void words_gone() { std::erase_if(begins_, [this](const beginning& at) { return at.word > out_->code.size(); }); }
			// The source's code can go on at ip from the word; not among the arguments of a call that finds its callee itself, which run nothing
			void note_beginning(uint32_t word, uint32_t ip) {
				for (size_t cs = 0; cs < out_->call_sites.size(); ++cs) { if (out_->finds_callee_at_call(cs, ip)) { return; } }
				out_->beginnings.push_back({ word, ip, static_cast<uint32_t>(depth_at_[ip]) });
			}

			// reg_chunk::element_arguments' entry for the ARR_GET_V at pc
			void element_goes_to(uint32_t pc, uint32_t use) {
				if (pc >= out_->element_arguments.size()) { out_->element_arguments.resize(pc + size_t{1}, 0); }
				out_->element_arguments[pc] = use;
			}

			// The words from the read of a method call's receiver to the call at ip run no code: what its arguments compute does not (member_expr::receiver_taken),
			// and no name among them may be a property's, whose getter would
			bool receiver_stays(uint32_t read, uint32_t ip) const {
				for (uint32_t k = out_->source_ips[read] + 1; k < ip; ++k) {
					const vm_instruction& ins = c_.code[k];
					if (ins.op == opcode::op_load && !(ins.a < all_slots_ ? plain_[ins.a] : this_field(k) != 0)) { return false; }
				}
				return !static_cast<const member_expr*>(c_.nodes[src_->call_sites[c_.code[ip].b].member_node].get())->receiver_taken;
			}

			// flush_all ahead of a call. An argument that is a plain name, read by a word after which nothing ran or wrote a slot: that word may
			// place it for a T& parameter (reg_place_arg)
			void flush_arguments(uint32_t ip, uint16_t cs_idx, uint32_t argc) {
				const size_t first = stack_.size() - argc;
				uint32_t loads[chunk::plan_table::k_parameters];
				std::fill(std::begin(loads), std::end(loads), k_invalid_u32);
				for (size_t i = 0; i < stack_.size(); ++i) {
					if (i >= first && i - first < std::size(loads)) { loads[i - first] = stack_[i].at == operand::where::local || stack_[i].at == operand::where::name ? static_cast<uint32_t>(out_->code.size()) : stack_[i].fetched; }
					materialize(i, ip);
				}
				last_writer_ = k_invalid_u32;
				reg_call_site& cs = out_->call_sites[cs_idx];
				const call_site& site = src_->call_sites[out_->call_runtime[cs_idx].site_idx];
				cs.place_args = static_cast<uint32_t>(out_->place_args.size());
				for (size_t k = 0; k < argc && k < std::size(loads) && k < site.arg_slots.size() && k < site.arg_symbols.size(); ++k) {
					if (loads[k] == k_invalid_u32 || loads[k] < settled_ || site.arg_symbols[k] == UINT64_MAX || out_->place_args.size() > 0xFFFFu) { continue; }
					const reg_insn load = out_->code[loads[k]];
					if (load.a() != position(first + k)) { continue; }
					if (load.op() == reg_op::r_get_name) {
						const reg_name_row& row = out_->name_rows[load.bx()];
						if (load.bx() == reg_place_arg::k_no_name || row.statics || row.qualified || row.symbol_id != site.arg_symbols[k] || site.arg_slots[k] != k_invalid_u32 ||
						    (k < site.arg_global.size() && site.arg_global[k])) { continue; }
						out_->place_args.push_back({ loads[k], cs_idx, 0, {}, load.bx() });
					} else {
						if (assumed(load.b())) { continue; }   // no place stands over one
						if ((load.op() != reg_op::r_mov_s && load.op() != reg_op::r_mov_v && load.op() != reg_op::r_deref_v) || load.b() != slot_of(site.arg_slots[k])) { continue; }
						out_->place_args.push_back({ loads[k], cs_idx, load.b() });
					}
					cs.placed_args |= static_cast<uint16_t>(1u << k);
					cs.placings = 0xFF;
				}
			}

			// Before a write to local reg: the entries still reading it take its current value at their positions
			void flush_reads_of(uint8_t reg, uint32_t ip) {
				for (size_t i = 0; i < stack_.size(); ++i) {
					const operand& e = stack_[i];
					if ((e.at == operand::where::local && e.reg == reg) ||
					    (e.at == operand::where::compare && (e.lhs == reg || (!e.rhs_imm && e.rhs == reg)))) {
						materialize(i, ip);
					}
				}
				last_writer_ = k_invalid_u32;
			}

			// The register an operand is read from (an immediate written to its position first)
			uint8_t read_reg(size_t index, uint32_t ip) {
				operand& e = stack_[index];
				if (e.at == operand::where::local) { return e.reg; }
				if (e.at == operand::where::imm && e.kind == vkind::int_kind) {
					if (const uint8_t k = kreg_of(vkind::int_kind, e.imm, k_invalid_u32, ip); k != k_reg_none) { return k; }
				}
				materialize(index, ip);
				return position(index);
			}

			// The register a number is read from as a float: a literal int is a constant of the body then
			uint8_t read_float(size_t index, uint32_t ip) {
				operand& e = stack_[index];
				if (e.kind != vkind::int_kind) { return read_reg(index, ip); }
				if (e.at == operand::where::imm && inliner_ && inliner_->add_constant) {
					const script_value number(static_cast<script_float>(e.imm), static_cast<engine*>(nullptr));
					if (const uint16_t row = inliner_->add_constant(number); row != 0xFFFFu) {
						const uint8_t held = kreg_of(vkind::float_kind, number.unchecked_payload_bits(), row, ip);
						if (held != k_reg_none) { return held; }
						emit(reg_insn::abx(reg_op::r_load_k_s, position(index), row), ip);
						e = operand{};
						e.kind = vkind::float_kind;
						return position(index);
					}
				}
				const uint8_t from = read_reg(index, ip);
				emit(reg_insn::abc(reg_op::r_i2f, position(index), from), ip);
				stack_[index] = operand{};
				stack_[index].kind = vkind::float_kind;
				return position(index);
			}

			// a member store's base is storage by its spelling (a name, a member, this, an element): never a class value no storage holds, whose
			// store raises (detail::class_temporary_member_store)
			static bool member_names_storage(const member_expr* member) {
				const expression* base = member->object.get();
				switch (base->get_type()) {
					case node_type::identifier_expr: case node_type::member_expr: case node_type::this_expr: return true;
					case node_type::binary_expr: return static_cast<const binary_expr*>(base)->op.type == token_type::left_bracket;
					default: return false;
				}
			}

			// Ahead of what may run code, of a jump and of a join. A receiver kept already stays as it is, so ways that meet may differ in it
			void keep_receivers(uint32_t ip) {
				for (operand& e : stack_) {
					if (const uint32_t row = std::exchange(e.keep, k_invalid_u32); row != k_invalid_u32) { emit_operand_word(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(row)), ip); }
				}
			}

			// An op between a receiver_keep that is late and its receiver_take_kept that runs no code and goes nowhere else; a call by its name or a method's
			// keeps the receivers itself where its callee is no copied leaf
			bool runs_no_code(const vm_instruction& ins) const {
				switch (ins.op) {
				case opcode::op_const: case opcode::op_null: case opcode::op_true: case opcode::op_false: case opcode::op_load: case opcode::op_this: case opcode::op_get_static:
				case opcode::op_get_member: case opcode::op_get_member_path: case opcode::op_index: case opcode::op_probe_callee: case opcode::op_call_from_scratch: case opcode::op_call_method:
					return true;
				case opcode::op_vec_words: return true;
				case opcode::op_scope_pop_n: return ins.a == 0;
				case opcode::op_unary: case opcode::op_binary: case opcode::op_math: {
					const std::ptrdiff_t operands = ins.op == opcode::op_unary ? 1 : ins.op == opcode::op_binary ? 2 : static_cast<std::ptrdiff_t>(ins.b);
					return std::all_of(stack_.end() - operands, stack_.end(), [](const operand& e) { return e.kind != vkind::unknown; });
				}
				case opcode::op_capture_arg:
					return ((ins.c >> 2) & 7u) == capture_form_receiver && (ins.a == receiver_keep || ins.a == receiver_take_kept || ins.a == receiver_replace);
				case opcode::op_pop: return ins.a == pop_liveness_read;
				case opcode::op_call_builtin: return (ins.c >> 4 == 1 || ins.c >> 4 == 2) && (ins.c & 15u) <= 3;   // the count of a container
				default:
					return false;
				}
			}

			// THIS_REF of a field its instruction names bare or as this.name
			bool this_reference(uint32_t ip) {
				const uint32_t field = this_field(ip);
				if (!field || field - 1 > 0xFF) { return escape(ip); }
				flush_all(ip);
				emit(reg_insn::abc(reg_op::r_this_ref, position(stack_.size()), static_cast<uint8_t>(field - 1)), ip);
				push_written(vkind::unknown);
				last_writer_ = k_invalid_u32;
				return true;
			}

			bool escape(uint32_t ip) {
				if (!escapes_) { return fail("an op with no register form"); }
				keep_receivers(ip);
				const vm_instruction& ins = c_.code[ip];
				uint32_t pops = 0, pushes = 0;
				stack_effect(ins, c_, pops, pushes);
				flush_all(ip);
				reg_extended_op x;
				x.subop = ins.op == opcode::op_decl_ref_ident || ins.op == opcode::op_decl_ref_path ? reg_ext_op::ext_name : reg_ext_op::ext_stack_op;
				if (ins.op == opcode::op_decl_ref_path) { x.dst = position(stack_.size()); }
				x.aux = static_cast<uint16_t>(depth_at_[ip]);
				x.payload = ip;
				out_->extended_ops.push_back(x);
				const size_t names = ins.op == opcode::op_decl_ref_value ? slot_of(*static_cast<const variable_decl*>(c_.nodes[ins.a].get())) : SIZE_MAX;
				const bool element = names < 0x80u && names < frame_slots_ && last_head_ + 1 == out_->code.size() && out_->code[last_head_].op() == reg_op::r_arr_get_v && out_->source_ips[last_head_] + 1 == ip &&
				                     (c_.code[ip - 1].a & (index_flag_lvalue_shape | index_flag_transient_read)) == index_flag_lvalue_shape;
				emit(reg_insn::abx(reg_op::r_extended, element ? static_cast<uint8_t>(0x80u | names) : uint8_t{0}, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
				++out_->stack_escapes;
				stack_.resize(stack_.size() - pops);
				for (uint32_t i = 0; i < pushes; ++i) { stack_.push_back(operand{}); }
				last_writer_ = k_invalid_u32;
				return true;
			}

			// A method call's receiver around its arguments (vm_backend::capture_receiver): what is known to stand at its position needs no word of
			// its own, an operand moved there or the word that reads it aimed there; the source op's own work decides the rest
			bool receiver_step(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				const size_t top = stack_.size() - 1;
				if (ins.a == receiver_reach) {
					const size_t held = top - ins.b;
					materialize(held, ip);
					operand handle;
					handle.at = operand::where::local;
					handle.reg = position(held);
					push(handle, ip);
					last_writer_ = k_invalid_u32;
					return true;
				}
				if (ins.a == receiver_replace) {
					const size_t receiver = top - 1 - ins.b;
					operand read = stack_[top];
					if (read.at == operand::where::position) {
						reg_insn* const last = last_writer_ == out_->code.size() ? &out_->code[last_head_] : nullptr;
						const bool a_static = last && last->op() == reg_op::r_extended && out_->extended_ops[last->bx()].subop == reg_ext_op::ext_get_static;
						if (a_static) { out_->extended_ops[last->bx()].dst = position(receiver); }
						if (a_static || (last && (last->op() == reg_op::r_field_get_ic || last->op() == reg_op::r_field_path || last->op() == reg_op::r_this_get_v || last->op() == reg_op::r_get_name || last->op() == reg_op::r_deref_v))) {
							*last = reg_insn{ (last->raw & ~0x0000FF00u) | (static_cast<uint32_t>(position(receiver)) << 8) };
						}
						else { emit(reg_insn::abc(reg_op::r_mov_v, position(receiver), position(top), k_mov_steal), ip); }
					}
					stack_.pop_back();
					stack_[receiver] = read;
					last_writer_ = k_invalid_u32;
					return true;
				}
				if (ins.a == receiver_keep) {
					if (!(ins.b & k_receiver_any) && stack_[top].kind != vkind::unknown) { return true; }   // a number the frame knows so
					if (out_->extended_ops.size() >= 0xFFFF) { return escape(ip); }
					materialize(top, ip);
					stack_[top].keep = static_cast<uint32_t>(out_->extended_ops.size());
					reg_extended_op x;
					x.subop = reg_ext_op::ext_source_op;
					x.r0 = position(top);
					x.payload = ip;
					out_->extended_ops.push_back(x);
					if (!(ins.b & k_receiver_late)) { keep_receivers(ip); }
					return true;
				}
				if (ins.a == receiver_take_kept) {
					operand& receiver = stack_[top - (ins.b & ~k_receiver_any)];
					const bool any = (ins.b & k_receiver_any) != 0;
					if (!any && receiver.kind != vkind::unknown) { return true; }
					receiver = operand{};
					if (stack_.size() > 0xFFu) { return escape(ip); }
					flush_all(ip);
					emit(reg_insn::abc(reg_op::r_capture_arg, position(top - (ins.b & ~k_receiver_any)), static_cast<uint8_t>(k_capture_place | k_capture_receiver | (any ? k_capture_receiver_any : 0)), static_cast<uint8_t>(stack_.size())), ip);
					return true;
				}
				if (ins.a != receiver_holds || out_->extended_ops.size() >= 0xFFFF) { return escape(ip); }
				flush_all(ip);
				reg_extended_op x;
				x.subop = reg_ext_op::ext_source_op;
				x.r0 = position(top);
				x.payload = ip;
				out_->extended_ops.push_back(x);
				emit(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
				last_writer_ = k_invalid_u32;
				return true;
			}

			// A compare reads its operands from positions just above its own, which the next push may take: it is written first
			void push(const operand& e, uint32_t ip) {
				if (!stack_.empty() && stack_.back().at == operand::where::compare) { materialize(stack_.size() - 1, ip); }
				stack_.push_back(e);
			}

			void push_written(vkind kind) {
				operand e;
				e.kind = kind;
				stack_.push_back(e);
				last_writer_ = static_cast<uint32_t>(out_->code.size());
			}

			bool reads(const operand& e, uint8_t reg) const {
				return (e.at == operand::where::local && e.reg == reg) ||
				       (e.at == operand::where::compare && (e.lhs == reg || (!e.rhs_imm && e.rhs == reg)));
			}

			// The value on top goes to local reg. The instruction that just wrote it writes the local instead, unless an entry below
			// still reads the local's old value (that entry is written to its position first, after the writer ran)
			void store_top_into(uint8_t reg, uint32_t ip) {
				const size_t top = stack_.size() - 1;
				operand e = stack_[top];
				const vkind slot = kind_of_slot(reg);
				bool older_readers = false;
				for (size_t i = 0; i < top; ++i) { older_readers = older_readers || reads(stack_[i], reg); }
				const bool writer_is_last = e.at == operand::where::position && last_writer_ == out_->code.size();
				if (older_readers) {
					for (size_t i = 0; i < top; ++i) { if (reads(stack_[i], reg)) { materialize(i, ip); } }
				}
				if (e.at == operand::where::local) {
					if (e.reg != reg) {
						if (slot == vkind::float_kind && e.kind == vkind::int_kind) { emit(reg_insn::abc(reg_op::r_i2f, reg, e.reg), ip); }
						else { emit(reg_insn::abc(reg_op::r_mov_s, reg, e.reg), ip); }
					}
				} else if (e.at == operand::where::imm) {
					if (slot == vkind::float_kind) {
						emit(reg_insn::asbx(reg_op::r_load_i16, reg, static_cast<int16_t>(e.imm)), ip);
						emit(reg_insn::abc(reg_op::r_i2f, reg, reg), ip);
					} else if (e.kind == vkind::bool_kind) { emit(reg_insn::abc(reg_op::r_load_b, reg, e.imm ? 1 : 0), ip); }
					else { emit(reg_insn::asbx(reg_op::r_load_i16, reg, static_cast<int16_t>(e.imm)), ip); }
				} else {
					const bool retarget = !older_readers && (e.at == operand::where::compare || writer_is_last);
					if (e.at == operand::where::compare) { materialize(top, ip); }
					if (retarget && slot == stack_[top].kind) {
						reg_insn& w = out_->code[last_head_];
						w = reg_insn{ (w.raw & ~0x0000FF00u) | (static_cast<uint32_t>(reg) << 8) };
					} else if (slot == vkind::float_kind && e.kind == vkind::int_kind) {
						emit(reg_insn::abc(reg_op::r_i2f, reg, position(top)), ip);
					} else {
						emit(reg_insn::abc(reg_op::r_mov_s, reg, position(top)), ip);
					}
				}
				stack_.pop_back();
				last_writer_ = k_invalid_u32;
			}

			// A bare field of a method's class at its compiled slot + 1 (0: the name's own walk)
			uint32_t this_field(uint32_t ip) const { return ip < c_.this_field_slots.size() ? c_.this_field_slots[ip] : 0; }

			// a bare field predicted a plain int, float or bool reads as THIS_GET_K (an index operand keeps THIS_GET_V for THIS_INDEX_T)
			bool checked_this_field(uint32_t ip) const {
				return this_field(ip) && guarded_kind(ip) != vkind::unknown && !(ip + 1 < c_.code.size() && c_.code[ip + 1].op == opcode::op_index);
			}

			// A value of unproven kind into a raw slot: MOV_S lands it when it holds the slot's kind, and the store or declaration itself runs
			// on the operand positions when it does not
			void store_guarded(uint8_t reg, vkind slot, uint32_t ip) {
				flush_all(ip);
				emit(reg_insn::abc(reg_op::r_mov_s, reg, position(stack_.size() - 1), typeid_of(slot) | (seen_ ? k_mov_any : 0)), ip);
				stack_.pop_back();
			}

			bool declares_scalar(uint32_t ip) const {
				if (c_.code[ip].op != opcode::op_decl_var) { return false; }
				const size_t slot = slot_of(*static_cast<const variable_decl*>(c_.nodes[c_.code[ip].a].get()));
				return slot < all_slots_ && kind_held(slot) != vkind::unknown;
			}

			// f()[i]: a place where f returned a T&, a value where it returned a container of its own, which reg_element_read sees
			bool container_shapes_read(uint32_t ip) const {
				return c_.code[ip].op == opcode::op_index && !(c_.code[ip].a & index_flag_lvalue_shape) && !element_valued(ip);
			}

			// ---- a body watched, and translated again over what it held (vm_backend::observe_loop) ----

			bool assumed(size_t slot) const { return slot < assumed_.size() && assumed_[slot]; }

			// the one number or bool seen, under whatever stamp
			static vkind kind_seen(uint8_t bits) {
				switch (bits & ~reg_observation::loose) {
				case reg_observation::an_int: return vkind::int_kind;
				case reg_observation::a_float: return vkind::float_kind;
				case reg_observation::a_bool: return vkind::bool_kind;
				default: return vkind::unknown;
				}
			}

			// A kind seen under its own stamp is predicted where the checker predicts none
			void read_seen_kinds() {
				seen_kinds_ = c_.static_kinds;
				seen_kinds_.resize(c_.code.size(), static_kind_none);
				for (uint32_t ip = 0; ip < seen_kinds_.size(); ++ip) {
					uint8_t& kind = seen_kinds_[ip];
					if (kind != static_kind_none && kind != static_kind_mixed) { continue; }
					switch (seen_->left[ip]) {
					case reg_observation::an_int: kind = static_kind_int; break;
					case reg_observation::a_float: kind = static_kind_float; break;
					case reg_observation::a_bool: kind = static_kind_bool; break;
					case reg_observation::a_char: kind = static_kind_char; break;
					default: break;
					}
				}
				kinds_ = &seen_kinds_;
			}

			// the slot a var's declaration, store, compound or step at ip writes
			size_t written_slot(const vm_instruction& ins) const {
				switch (ins.op) {
				case opcode::op_decl_var: return ins.b != 0 ? slot_of(*static_cast<const variable_decl*>(c_.nodes[ins.a].get())) : SIZE_MAX;
				case opcode::op_store: case opcode::op_compound_store: case opcode::op_incdec: return ins.b;
				default: return SIZE_MAX;
				}
			}

			// the debugger's row says from where on the declaration at ip holds a value: what a frame that comes into this form asks
			bool row_follows(size_t slot, uint32_t ip) const {
				return std::any_of(c_.debug_locals.begin(), c_.debug_locals.end(), [&](const auto& row) { return row.slot == slot && row.first_ip > ip && row.first_ip <= ip + 3; });
			}

			// A plain slot only vars (and autos of no type) declare, whose every write left one number or bool: a raw slot of that kind here. Each value of no proven kind
			// is taken as the kind before it is stored (hold_kind), and one of another kind leaves the register form with the store undone
			void assume_slots() {
				std::vector<uint8_t> held(all_slots_, 0);
				for (size_t s = 0; s < seen_->held.size() && s < held.size(); ++s) { held[slot_of(s)] = seen_->held[s]; }
				auto refuse_slot = [&](size_t slot) { if (slot < held.size()) { held[slot] |= reg_observation::other; } };
				if (parameters_) {
					for (size_t k = 0; k < parameters_->size(); ++k) {
						const parameter& p = (*parameters_)[k];
						if (slot_of(p) >= all_slots_) { continue; }
						if (p.declared_var() && !p.is_const) { held[slot_of(p)] |= seen_->left[c_.code.size() + k]; }
						else { refuse_slot(slot_of(p)); }
					}
				}
				for (const iter_proto& proto : c_.iter_protos) { refuse_slot(proto.slot); }
				for (uint32_t ip = 0; ip < c_.code.size(); ++ip) {
					const vm_instruction& ins = c_.code[ip];
					bool written = false;
					switch (ins.op) {
					case opcode::op_decl_var: {
						const auto* decl = static_cast<const variable_decl*>(c_.nodes[ins.a].get());
						written = ins.b != 0 && !decl->is_const && !decl->is_static && decl->type && decl->type->base_type == script_value_type::jai_any_type && row_follows(slot_of(*decl), ip);
						if (!written) { refuse_slot(slot_of(*decl)); }
						break;
					}
					case opcode::op_store:
						written = !(ins.c & (store_flag_ref_alias | store_flag_global_only));
						if (!written) { refuse_slot(ins.b); }
						break;
					case opcode::op_compound_store:
						written = !(ins.c & ~(compound_kind_mask | compound_flag_result_needed | compound_flag_no_result));
						if (!written) { refuse_slot(ins.b); }
						break;
					case opcode::op_incdec:
						written = !(ins.c & incdec_flag_global_only);
						if (!written) { refuse_slot(ins.b); }
						break;
					case opcode::op_load: if (ins.c != 0) { refuse_slot(ins.a); } break;
					case opcode::op_call_temp: refuse_slot(ins.a); break;
					case opcode::op_text_append: refuse_slot(c_.text_append_protos[ins.a].slot); break;
					case opcode::op_concat_store: refuse_slot(ins.b); break;
					case opcode::op_ref_return_bind: refuse_slot(ins.a); break;
					case opcode::op_cast: if (ins.b != 0) { return; } break;   // an operand the op finds by its name
					case opcode::op_closure:   // a captured slot's value goes with its header
						if (ins.a >= c_.closure_protos.size()) { return; }
						for (const auto& [symbol, slot] : c_.closure_protos[ins.a].outer_slot_plan) { refuse_slot(slot); }
						for (const auto& capture : c_.closure_protos[ins.a].captures) { refuse_slot(capture.outer_slot); }
						break;
					default: break;
					}
					if (written) { if (const size_t slot = written_slot(ins); slot < held.size()) { held[slot] |= seen_->left[ip]; } }
				}
				assumed_.assign(frame_slots_, false);
				for (uint32_t s = 0; s < frame_slots_; ++s) {
					if (temp_slot(s) || !plain_[s] || raw_[s] != reg_slot_kind::managed || (s < dropped_.size() && dropped_[s])) { continue; }
					const vkind kind = kind_seen(held[s]);
					if (kind == vkind::unknown) { continue; }
					raw_[s] = kind == vkind::int_kind ? reg_slot_kind::scalar_int : kind == vkind::float_kind ? reg_slot_kind::scalar_float : reg_slot_kind::scalar_bool;
					assumed_[s] = true;
				}
			}

			bool drop(uint32_t slot) {
				dropped_slot_ = slot;
				return fail("a slot of two kinds");
			}

			void enter_parameters() {
				for (size_t k = 0; k < parameters_->size(); ++k) {
					const size_t slot = slot_of((*parameters_)[k]);
					if (slot >= frame_slots_) { continue; }
					const uint8_t reg = static_cast<uint8_t>(slot);
					if (watching_) { if (plain_[slot] && raw_[slot] == reg_slot_kind::managed) { note_seen(reg, static_cast<uint32_t>(c_.code.size() + k), false, 0); } }
					else if (assumed(reg)) { note_exit(emit(reg_insn::abc(reg_op::r_mov_s, reg, reg, k_mov_exit | k_mov_any | typeid_of(kind_of_slot(reg))), 0), 0); }
				}
			}

			void note_seen(uint8_t reg, uint32_t row, bool container, uint32_t ip) {
				reg_extended_op x;
				x.subop = reg_ext_op::ext_note;
				x.dst = reg;
				x.aux = container ? 1 : 0;
				x.payload = row;
				out_->extended_ops.push_back(x);
				emit(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
				last_writer_ = k_invalid_u32;
				last_fetch_ = SIZE_MAX;
				prior_fetch_ = SIZE_MAX;
			}

			void note_container(uint32_t ip) {
				if (c_.code[ip].op != opcode::op_index || stack_.size() < 2 || guarded_kind(ip) != vkind::unknown || holds_no_number(ip)) { return; }
				const operand& e = stack_[stack_.size() - 2];
				if (e.at == operand::where::field || e.at == operand::where::name) { materialize(stack_.size() - 2, ip); }
				if (e.at == operand::where::position || e.at == operand::where::local) { note_seen(e.at == operand::where::local ? e.reg : position(stack_.size() - 2), ip, true, ip); }
			}

			// The value the op at ip left: noted in a watched body, what was noted of it in the translation over the notes, and in the general form what the checker predicts
			void after_op(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				if (const size_t slot = written_slot(ins); slot < frame_slots_) {
					if (watching_ && plain_[slot] && raw_[slot] == reg_slot_kind::managed) { note_seen(static_cast<uint8_t>(slot), ip, false, ip); }
					if (watching_) { return; }
				}
				uint32_t pops = 0, pushes = 0;
				stack_effect(ins, c_, pops, pushes);
				if (pushes == 0 || ins.op == opcode::op_iter_next || skip_ip_ == ip + 1 || skip_until_ip_ > ip + 1 || stack_.size() != static_cast<size_t>(depth_at_[ip]) - pops + pushes) { return; }
				operand& e = stack_.back();
				if (!watching_ && !seen_) {
					const vkind predicted = e.kind == vkind::unknown ? guarded_kind(ip) : vkind::unknown;
					e.seen = predicted == vkind::int_kind ? reg_observation::an_int : predicted == vkind::float_kind ? reg_observation::a_float : uint8_t{0};
					return;
				}
				if (e.kind != vkind::unknown || e.through || (e.at != operand::where::position && e.at != operand::where::local)) { return; }
				if (watching_) { if (!holds_no_number(ip)) { note_seen(e.at == operand::where::local ? e.reg : position(stack_.size() - 1), ip, false, ip); } }
				else { e.seen = seen_->left[ip]; }
			}

			// Operand index as a value of the kind, under a stamp that `how` admits: canonical at its own position, or the word's exit for the general form to run ip
			void take(size_t index, vkind kind, uint32_t ip, uint8_t how = k_mov_exit | k_mov_any) {
				if (stack_[index].at != operand::where::local || stack_[index].through) { materialize(index, ip); }
				const uint8_t from = stack_[index].at == operand::where::local ? stack_[index].reg : position(index);
				note_exit(emit(reg_insn::abc(reg_op::r_mov_s, position(index), from, how | typeid_of(kind)), ip), ip);
				stack_[index] = operand{};
				stack_[index].kind = kind;
				last_writer_ = index + 1 == stack_.size() ? static_cast<uint32_t>(out_->code.size()) : k_invalid_u32;
			}

			// In the general form a guard pays ahead of an operator whose word over values of no proven kind is slow: any but + - * /, which decode nothing, and a
			// compare, which decodes nothing where both stand under one stamp, as a var and a value of its kind do not
			bool guard_pays(const vm_instruction& ins) const {
				const token_type t = static_cast<token_type>(ins.a);
				const operand& l = stack_[stack_.size() - 2], & r = stack_.back();
				bool compares = false;
				cmp_of(t, compares);
				if (!compares) {
					const auto an_int = [](const operand& e) { return e.kind == vkind::int_kind || (e.kind == vkind::unknown && kind_seen(e.seen) == vkind::int_kind); };
					return float_arith_of(t) == reg_op::r_halt && int_arith_of(t) != reg_op::r_halt && an_int(l) && an_int(r);
				}
				if (l.kind == vkind::unknown && r.kind == vkind::unknown) { return false; }
				const operand& read = l.kind == vkind::unknown ? l : r;
				return read.at == operand::where::local && !read.through;
			}

			// math::clamp(x, 0, 1) over a float x is an int or a float, and an int that goes into a float, or beside one into an operator, is the float it
			// equals: there the pick is one over floats, in the next pass. A word between the two that may leave the form would show the kind
			bool picked(const operand& e) const { return e.pick != k_invalid_u32 && e.pick_exits == exits_.size(); }
			void lands_in_float(uint32_t pick) {
				if (float_picks_[pick]) { return; }
				float_picks_[pick] = picks_land_ = true;
				for (size_t i = 0; i < picks_of_picks_.size(); ++i) { if (picks_of_picks_[i].second == pick) { lands_in_float(picks_of_picks_[i].first); } }
			}
			void picks_read(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				const size_t count = ins.op == opcode::op_math ? ins.b : ins.op == opcode::op_binary ? 2 : 1;
				if (stack_.size() < count || std::none_of(stack_.end() - static_cast<std::ptrdiff_t>(count), stack_.end(), [&](const operand& e) { return picked(e); })) { return; }
				const operand& top = stack_.back();
				switch (ins.op) {
				case opcode::op_binary: {
					bool compares = false;
					cmp_of(static_cast<token_type>(ins.a), compares);
					if (ins.b != binary_shape_none || ins.c != 0 || (!compares && float_arith_of(static_cast<token_type>(ins.a)) == reg_op::r_halt)) { return; }
					const operand& left = stack_[stack_.size() - 2];
					if (picked(left) && top.kind == vkind::float_kind) { lands_in_float(left.pick); }
					if (picked(top) && left.kind == vkind::float_kind) { lands_in_float(top.pick); }
					return;
				}
				case opcode::op_compound_store:
					if (ins.b < all_slots_ && kind_held(ins.b) == vkind::float_kind && ((ins.c & compound_kind_mask) <= compound_star || (ins.c & compound_kind_mask) == compound_slash)) { lands_in_float(top.pick); }
					return;
				case opcode::op_store: case opcode::op_decl_var: {
					const size_t slot = written_slot(ins);
					if (slot >= all_slots_ || kind_held(slot) != vkind::float_kind || assumed(slot)) { return; }
					if (ins.op == opcode::op_store ? (ins.c & (store_flag_ref_alias | store_flag_global_only)) != 0 : locks_to_first_value(*static_cast<const variable_decl*>(c_.nodes[ins.a].get()))) { return; }
					lands_in_float(top.pick);
					return;
				}
				case opcode::op_math: {
					const detail::math_fn fn = static_cast<detail::math_fn>(ins.a);
					if (count == 1 ? !detail::float_unary_row(fn) || fn == detail::math_fn::abs_ : detail::math_picks(fn) || !(count == 2 ? detail::math_scalar_pair(fn) : detail::math_scalar_many(fn)) || wraps(fn)) { return; }
					for (size_t i = stack_.size() - count; i < stack_.size(); ++i) { if (picked(stack_[i])) { lands_in_float(stack_[i].pick); } }
					return;
				}
				default: return;
				}
			}
			static bool wraps(detail::math_fn fn) { return fn == detail::math_fn::wrap_add_ || fn == detail::math_fn::wrap_sub_ || fn == detail::math_fn::wrap_mul_; }

			// The operands of an operator that has typed words, where each is a number by proof, or by what the body's notes or the checker say, which a guard asks
			void take_seen(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				size_t count = 0;
				switch (ins.op) {
				case opcode::op_binary: count = ins.b == binary_shape_none && ins.c == 0 ? 2 : 0; break;
				case opcode::op_compound_store: count = ins.b < all_slots_ && kind_held(ins.b) != vkind::unknown ? 1 : 0; break;
				case opcode::op_math: count = ins.b; break;
				case opcode::op_cast: count = casts_value(ins) ? 1 : 0; break;
				case opcode::op_unary: count = static_cast<token_type>(ins.a) == token_type::minus || static_cast<token_type>(ins.a) == token_type::tilde ? 1 : 0; break;
				default: return;
				}
				if (count > stack_.size()) { return; }
				auto number = [](const operand& e) {
					const vkind k = e.kind == vkind::unknown ? kind_seen(e.seen) : e.kind;
					return k == vkind::int_kind || k == vkind::float_kind;
				};
				const size_t first = stack_.size() - count;
				for (size_t i = first; i < stack_.size(); ++i) { if (!number(stack_[i])) { return; } }
				if (!seen_ && ins.op == opcode::op_binary && !guard_pays(ins)) { return; }
				for (size_t i = first; i < stack_.size(); ++i) { if (stack_[i].kind == vkind::unknown) { take(i, kind_seen(stack_[i].seen), ip); } }
			}

			// The value on top goes to an assumed slot: of its kind by proof, or taken as it. A declaration of another kind, or a value that never
			// stood as that kind (an element's reference), gives the slot up
			bool hold_kind(uint32_t slot, bool declares, uint32_t ip) {
				const vkind held = kind_of_slot(slot);
				const operand& value = stack_.back();
				if (value.kind == held) { return true; }
				if (value.kind != vkind::unknown ? declares : value.seen && kind_seen(value.seen) != held) { return drop(slot); }
				take(stack_.size() - 1, held, ip);
				return true;
			}

			// the null literal at ip is the right side of a == or a != a branch reads, and nothing jumps between the three
			bool null_test_follows(uint32_t ip) const {
				if (ip + 2 >= c_.code.size() || targets_[ip + 1] || targets_[ip + 2]) { return false; }
				const vm_instruction& test = c_.code[ip + 1];
				const opcode next = c_.code[ip + 2].op;
				return test.op == opcode::op_binary && test.b == binary_shape_none && test.c == 0 && (next == opcode::op_jump_if_false || next == opcode::op_jump_if_true) &&
				       (static_cast<token_type>(test.a) == token_type::equal_equal || static_cast<token_type>(test.a) == token_type::bang_equal);
			}

			// the instruction after this LOAD is a plain member read of what it pushes (a path's root), and nothing jumps between the two
			bool member_read_follows(uint32_t ip) const {
				if (ip + 1 >= c_.code.size() || targets_[ip + 1]) { return false; }
				const vm_instruction& next = c_.code[ip + 1];
				if (next.op == opcode::op_get_member_path) { return path_in_registers(next); }
				return next.op == opcode::op_get_member && plain_member(next);
			}

			static bool fetch_pending(const operand& e) { return e.at == operand::where::field || e.at == operand::where::name || (e.at == operand::where::local && e.through); }
			// the words of what stands between its LOAD and ip come ahead of its fetch
			void fetched_at(const operand& e, uint32_t ip) { if (ip > e.ip + 1) { out_->late_loads.push_back({ e.ip, ip }); } }

			// A subscript's literal as a path's row reads it: a plain int, or a text by its constant until add_path makes its key
			bool path_literal(uint32_t constant, reg_ic_site& site) const {
				const script_value& literal = c_.constants[constant];
				const size_t kind = literal.raw_storage_index();
				if (kind != script_value::TYPEID_STRING && (kind != script_value::TYPEID_INT || (literal.type_info_raw() && !plain_type(literal.type_info_raw(), scalars_.int_type)))) { return false; }
				site.member_id = kind == script_value::TYPEID_STRING ? constant : static_cast<uint64_t>(literal.unchecked_as_int());
				site.component = kind == script_value::TYPEID_STRING ? k_text_key : k_no_component;
				site.flags |= k_ic_index | k_ic_index_const;
				return true;
			}

			// a.b[i].c over a root its own expression pushed, each subscript's index a frame slot, an int literal or a text: the path FIELD_PATH walks
			bool path_in_registers(const vm_instruction& ins) const {
				const member_path_proto& path = c_.member_path_protos[ins.b];
				if (path.root_slot != k_invalid_u32) { return false; }
				for (const member_path_proto::link& link : path.links) {
					if (!link.subscript) { continue; }
					reg_ic_site site;
					if (link.index.const_index != k_invalid_u32 ? !path_literal(link.index.const_index, site) : link.index.slot >= frame_slots_) { return false; }
				}
				return true;
			}

			// A subscript's index the path walk reads itself: a frame slot's or a literal
			bool path_index(const vm_instruction& ins, reg_ic_site& site) const {
				site.flags = k_ic_more;
				if (ins.op != opcode::op_load) { return path_literal(ins.a, site); }
				site.member_id = ins.a;
				site.flags |= k_ic_index;
				return ins.c == 0 && ins.a < frame_slots_;
			}

			// One word does these links' work in fewer steps than their own: two or more, or one whose key is a text, which it hashes once
			static bool path_alone(const std::vector<reg_ic_site>& rows) { return rows.size() > 1 || (!rows.empty() && rows.front().component == k_text_key); }

			// The subscript at ip as a path's first link: its key was computed into a position, over the container the path starts from
			bool path_keyed(uint32_t ip) const {
				const vm_instruction& ins = c_.code[ip];
				return ins.op == opcode::op_index && !(ins.a & (index_flag_lvalue_write | index_flag_index_first)) && ip + 1 < c_.code.size() && !targets_[ip + 1] &&
				       stack_.size() > 1 && stack_.back().at != operand::where::local && stack_.back().at != operand::where::imm;
			}
			static reg_ic_site keyed_link(uint32_t ip) {
				reg_ic_site site;
				site.node_index = ip;
				site.flags = k_ic_index | k_ic_keyed | k_ic_more;
				return site;
			}

			// What a path starts from, the operand at `at`: the variable or field a waiting fetch names, or the register it stands in
			void path_starts(reg_ic_site& first, size_t at, uint32_t ip) {
				const operand from = stack_[at];
				first.root_ip = from.ip;
				if (from.at == operand::where::field) {
					first.flags |= k_ic_root_field;
					first.root = from.reg;
				} else if (from.at == operand::where::name) {
					first.flags |= k_ic_root_name;
					first.root = static_cast<uint16_t>(from.imm);
				} else {
					first.obj_reg = read_reg(at, ip);
				}
			}

			uint16_t add_path(const std::vector<reg_ic_site>& rows) {
				const uint16_t first = static_cast<uint16_t>(out_->ic_sites.size());
				for (reg_ic_site row : rows) {
					if ((row.flags & k_ic_index) && row.component == k_text_key) {
						out_->spelled_keys.push_back(std::make_shared<const script_map::spelled_key>(c_.constants[row.member_id].unchecked_as_string()));
						row.member_id = reinterpret_cast<uintptr_t>(out_->spelled_keys.back().get());
					}
					out_->ic_sites.push_back(row);
				}
				return first;
			}

			// What a member's name is to a vector (reg_ic_site::component)
			static uint8_t component_named(const member_expr* member) {
				if (member->is_static) { return k_no_component; }
				const int component = detail::math::component_slot(member->member);
				return component < 0 ? k_no_component : static_cast<uint8_t>(component + (detail::math::channel_letter(member->member[0]) ? k_color_component : 0));
			}

			// GET_MEMBER_PATH's links as rows, the root's own first
			void path_rows(const vm_instruction& ins, uint32_t ip, std::vector<reg_ic_site>& rows) const {
				reg_ic_site site;
				const member_path_proto& path = c_.member_path_protos[ins.b];
				const size_t links = path.links.size();
				const expression* spelled[k_member_path_links];
				spelled[0] = static_cast<const expression*>(c_.nodes[ins.a].get());
				for (size_t k = 1; k < links; ++k) {
					spelled[k] = path.links[k - 1].subscript ? static_cast<const binary_expr*>(spelled[k - 1])->left.get() : static_cast<const member_expr*>(spelled[k - 1])->object.get();
				}
				for (size_t k = links; k-- > 0;) {
					const member_path_proto::link& link = path.links[k];
					site.node_index = static_cast<uint32_t>(ip + k * c_.code.size());
					site.flags = static_cast<uint16_t>(k ? k_ic_more : 0);
					site.component = k_no_component;
					if (!link.subscript) {
						site.member_id = static_cast<const member_expr*>(spelled[k])->member_id;
						site.component = component_named(static_cast<const member_expr*>(spelled[k]));
					} else if (link.index.const_index != k_invalid_u32) {
						(void)path_literal(link.index.const_index, site);
					} else {
						site.member_id = link.index.slot;
						site.flags |= k_ic_index;
					}
					rows.push_back(site);
				}
			}

			// The member a GET_MEMBER reads for its value; null for one that hands on a reference
			const member_expr* plain_member(const vm_instruction& ins) const {
				const auto* const member = static_cast<const member_expr*>(c_.nodes[ins.a].get());
				return ins.b == 0 && (!member->place_read || (ins.c & k_get_member_value)) ? member : nullptr;
			}

			// The links of a path from the instruction at ip on, as rows: plain member reads, and subscripts by a frame slot or a literal. The instruction
			// behind the last one; nothing jumps in between two. stored: ahead of a store, whose object's members are read by their place, and through the whole
			// path need no reference
			uint32_t path_links(uint32_t ip, std::vector<reg_ic_site>& rows, bool stored = false) const {
				for (const uint32_t first = ip; ip < c_.code.size() && (ip == first || !targets_[ip]);) {
					const vm_instruction& ins = c_.code[ip];
					reg_ic_site site;
					site.node_index = ip;
					site.flags = k_ic_more;
					if (ins.op == opcode::op_get_member) {
						const member_expr* const member = stored && ins.b == 0 ? static_cast<const member_expr*>(c_.nodes[ins.a].get()) : plain_member(ins);
						if (!member) { break; }
						site.member_id = member->member_id;
						site.component = component_named(member);
						site.place = !stored && member->place_read;
						rows.push_back(site);
						++ip;
					} else if (ins.op == opcode::op_get_member_path) {
						if (!path_in_registers(ins)) { break; }
						path_rows(ins, ip, rows);
						rows.back().flags |= k_ic_more;
						++ip;
					} else {
						if ((ins.op != opcode::op_load && ins.op != opcode::op_const) || !path_index(ins, site) || ip + 1 >= c_.code.size() || targets_[ip + 1] ||
						    c_.code[ip + 1].op != opcode::op_index || (c_.code[ip + 1].a & index_flag_lvalue_write)) { break; }
						site.node_index = ++ip;
						rows.push_back(site);
						++ip;
					}
				}
				return ip;
			}

			// The element the subscript at ip reads is taken for its value: ahead of a call (transient), or by the instruction behind it
			bool element_taken(uint32_t ip) const {
				if (ip + 1 >= c_.code.size() || targets_[ip + 1]) { return false; }
				const vm_instruction& next = c_.code[ip + 1];
				return (next.op == opcode::op_deref_top && next.a < deref_part) || declares_scalar(ip + 1) || (takes_number(next) && (guarded_kind(ip) == vkind::int_kind || guarded_kind(ip) == vkind::float_kind));
			}
			// A cast of the value on top; a cast<T&> takes its place
			bool casts_value(const vm_instruction& ins) const {
				if (ins.op != opcode::op_cast || ins.b != 0) { return false; }
				const auto* cast = static_cast<const cast_expr*>(c_.nodes[ins.a].get());
				return !cast->by_reference && !cast->implicit_ref && !cast->binding_ref;
			}
			// - ~, a cast to a value: over a number they take its value, over a class's object its operator takes the object where it lives
			bool takes_number(const vm_instruction& ins) const {
				const token_type t = static_cast<token_type>(ins.a);
				return ins.op == opcode::op_unary ? t == token_type::minus || t == token_type::tilde : casts_value(ins);
			}
			bool element_valued(uint32_t ip) const {
				return (c_.code[ip].a & index_flag_transient_read) || element_taken(ip);
			}
			// The kind predicted for it; unknown where the read may be asked for the element itself
			vkind element_kind(uint32_t ip) const {
				const vkind element = element_valued(ip) || ((c_.code[ip].a & index_flag_value_argument) && !c_.outdated) ? guarded_kind(ip) : vkind::unknown;
				const bool behind = element == vkind::unknown && seen_ && element_taken(ip) && (seen_->left[ip] & reg_observation::other);   // the element's reference, and a number behind it
				return behind ? kind_seen(seen_->left[ip + 1]) : element;
			}

			// words$ at ip lands in this frame's registers: where no slot is far
			bool words_land(uint32_t ip) const { return ip < c_.code.size() && c_.code[ip].op == opcode::op_vec_words && !far_; }

			// words$ at `to`, behind the links in rows from the instruction at ip on over the operand at `at`, or over that operand itself: one word lands the
			// components. A number is taken as its kind and stored. The instruction behind it
			uint32_t land_words(uint32_t ip, size_t at, std::vector<reg_ic_site>& rows, uint32_t to) {
				const uint32_t first = c_.code[to].a, code = c_.code[to].b;
				const auto kind = static_cast<script_value_type>(code & 0xFF);
				if (!detail::math::is_vec_type(kind)) {
					if (to != ip) { return 0; }
					if (stack_[at].kind != kind_of_slot(first)) { take(at, kind_of_slot(first), ip); }
					store_top_into(static_cast<uint8_t>(first), ip);
				} else {
					if (rows.empty()) {
						rows.emplace_back();
						rows.back().node_index = k_invalid_u32;
					}
					rows.back().flags &= static_cast<uint16_t>(~k_ic_more);
					const uint32_t count = static_cast<uint32_t>(detail::words_landed(code)), one = code >> 8;
					uint32_t land = first | static_cast<uint32_t>(script_array::vec_storage_index(script_array::vec_kind_of(kind))) << k_words_kind_shift |
					                (one ? one - 1 : 0) << k_words_first_shift | count << k_words_count_shift | (detail::math::integral(kind) ? k_words_integral : 0);
					for (uint32_t k = 0; k < count; ++k) {
						flush_reads_of(static_cast<uint8_t>(first + k), ip);
						if (raw_[first + k] == reg_slot_kind::managed) { land |= k_words_managed; }
					}
					const operand from = stack_[at];
					if (rows.front().keyed()) {
						rows.front().member_id = read_reg(at + 1, ip);
						if (fetch_pending(from)) { fetched_at(from, ip); }
					}
					path_starts(rows.front(), at, ip);
					if (rows.size() > 1 || (!(rows.front().flags & k_ic_root_name) && rows.front().obj_reg >= frame_slots_)) { land |= k_words_walked; }
					rows.front().expected_scalar_typeid = k_path_words;
					rows.front().scalar_kinds = land;
					const uint32_t pc = emit(reg_insn::abx(reg_op::r_vec_words, position(at), add_path(rows)), to);
					if (from.through) { note_getter(pc, ip, at, from.reg, from.ip); }
					stack_.resize(at);
					push_written(vkind::unknown);
					note_exit(pc, to);
					stack_.pop_back();
					last_writer_ = k_invalid_u32;
				}
				operand landed;
				landed.at = operand::where::imm;
				landed.kind = vkind::bool_kind;
				landed.imm = 1;
				stack_.push_back(landed);
				path_first_ = ip;
				path_last_ = to;
				return to + 1;
			}

			// A read's path (path_alone) from the instruction at ip on, over the root on top of the stack, or from the subscript there over its container and its key:
			// one word. The last link is a member or an element its own reader takes the value of; the instruction behind it. 0: the instruction's own word
			uint32_t read_through_path(uint32_t ip) {
				const bool keyed = path_keyed(ip);
				const size_t at = stack_.size() - (keyed ? 2 : 1);
				const operand from = stack_[at];
				std::vector<reg_ic_site> rows;
				if (keyed) {
					rows.push_back(keyed_link(ip));
				}
				if (const uint32_t to = path_links(keyed ? ip + 1 : ip, rows); words_land(to) && (to == ip || (!watching_ && !targets_[to])) && out_->ic_sites.size() + rows.size() < 0x10000) {
					if (const uint32_t behind = land_words(ip, at, rows, to)) { return behind; }
				}
				while (watching_ && !rows.empty() && rows.back().node_index % c_.code.size() != ip) { rows.pop_back(); }   // a watched body notes what each instruction leaves
				vkind read = vkind::unknown;
				uint32_t last = 0;
				bool container = false;
				for (; path_alone(rows); rows.pop_back()) {
					last = static_cast<uint32_t>(rows.back().node_index % c_.code.size());
					const vm_instruction& ins = c_.code[last];
					container = ins.op == opcode::op_index && container_only_[last];
					if (container) { break; }
					read = ins.op == opcode::op_index ? element_kind(last) : landed_kind(last);
					if (ins.op == opcode::op_get_member_path) { break; }
					if (ins.op == opcode::op_get_member || read != vkind::unknown || (ins.a & index_flag_transient_read)) { break; }
				}
				if (!path_alone(rows) || out_->ic_sites.size() + rows.size() > 0x10000) { return 0; }
				if (keyed && typeid_of(read) && rows.size() == 2 && stack_.back().kind == vkind::int_kind && std::none_of(rows.begin(), rows.end(), [](const reg_ic_site& row) { return row.component == k_text_key; })) { return 0; }   // an array's words read a number right behind its element faster
				rows.back().flags &= static_cast<uint16_t>(~k_ic_more);
				reg_ic_site& first = rows.front();
				if (keyed) {
					first.member_id = read_reg(at + 1, ip);
					if (fetch_pending(from)) { fetched_at(from, ip); }
				}
				path_starts(first, at, last);
				const uint8_t typed = typeid_of(read);
				first.expected_scalar_typeid = container ? k_path_container : typed;
				if (first.expected_scalar_typeid) { first.scalar_kinds = read == vkind::enum_kind ? 1u << script_value::TYPEID_INT : 0u; }
				const uint32_t pc = emit(reg_insn::abx(reg_op::r_field_path, position(at), add_path(rows)), last);
				if (from.through) { note_getter(pc, ip, at, from.reg, from.ip); }
				stack_.resize(at);
				push_written(read);
				if (typed) { note_exit(pc, last + 1); }
				else { stack_.back().maybe = predicted_code(last); }
				path_first_ = ip;
				path_last_ = last;
				return last + 1;
			}

			// What this LOAD pushes is the root of such a path
			bool path_follows(uint32_t ip) const {
				if (ip + 1 >= c_.code.size() || targets_[ip + 1]) { return false; }
				std::vector<reg_ic_site> rows;
				const uint32_t to = path_links(ip + 1, rows);
				return path_alone(rows) || (words_land(to) && !targets_[to]);
			}

			// A statement `<root>.a[i].b = v;` or `op= v;` from its first link on: the links' rows, the compound's kind, the literal a compound's right side
			// is (its value stands under the path otherwise) and the instruction after the statement
			struct path_store {
				std::vector<reg_ic_site> rows;
				uint32_t literal_ip = k_invalid_u32;
				uint32_t end_ip = 0;
				uint8_t kind = k_path_store;
			};

			bool path_store_ends(uint32_t ip, reg_ic_site site, path_store& out) const {
				const auto* member = static_cast<const member_expr*>(c_.nodes[c_.code[ip].a].get());
				site.node_index = ip;
				site.member_id = member->member_id;
				site.component = component_named(member);
				out.rows.push_back(site);
				out.end_ip = ip + 2;
				return !member->is_static && !member->null_safe && member_names_storage(member) && out.end_ip < c_.code.size() && !targets_[ip + 1] && c_.code[ip + 1].op == opcode::op_pop;
			}

			// false: another shape, or a jump into the statement
			bool path_store_at(uint32_t ip, path_store& out) const {
				if (ip >= c_.code.size() || targets_[ip]) { return false; }
				ip = path_links(ip, out.rows, true);
				const auto stands = [&](opcode op) { return ip < c_.code.size() && !targets_[ip] && c_.code[ip].op == op; };
				const auto compounds = [&](opcode op, uint32_t vm_instruction::* how) {   // the statement's op=, behind the literal its right side may be
					if (stands(opcode::op_const)) {
						const size_t literal = c_.constants[c_.code[ip].a].raw_storage_index();
						if (literal != script_value::TYPEID_INT && literal != script_value::TYPEID_FLOAT) { return false; }
						out.literal_ip = ip++;
					}
					if (!stands(op)) { return false; }
					const uint32_t flags = c_.code[ip].*how;
					out.kind = static_cast<uint8_t>(flags & compound_kind_mask);
					return !(flags & ~(compound_kind_mask | compound_flag_no_result | compound_flag_old_result | compound_flag_incdec | compound_flag_value_first)) &&
					       ((flags & compound_flag_value_first) != 0) == (out.literal_ip == k_invalid_u32);
				};
				reg_ic_site site;
				if (stands(opcode::op_dup)) {
					++ip;
					return stands(opcode::op_get_member) && plain_member(c_.code[ip++]) && compounds(opcode::op_member_compound, &vm_instruction::c) && path_store_ends(ip, site, out);
				}
				if (stands(opcode::op_set_member)) { return c_.code[ip].b == 0 && c_.code[ip].c == 0 && path_store_ends(ip, site, out); }
				if ((!stands(opcode::op_load) && !stands(opcode::op_const)) || !path_index(c_.code[ip], site)) { return false; }
				++ip;
				if (stands(opcode::op_index_store) ? !(c_.code[ip].a & index_flag_lvalue_shape) : !compounds(opcode::op_index_compound_fused, &vm_instruction::a) || !(c_.code[ip].b & index_flag_lvalue_shape)) { return false; }
				site.node_index = ip;
				site.flags &= static_cast<uint16_t>(~k_ic_more);
				out.rows.push_back(site);
				out.end_ip = ip + 2;
				++ip;
				return stands(opcode::op_pop) && out.end_ip < c_.code.size();
			}

			// What the instruction at ip pushes, as a path's root: a frame slot, the receiver or its field
			bool path_root(uint32_t ip, reg_ic_site& root) const {
				const vm_instruction& ins = c_.code[ip];
				if (ins.op == opcode::op_this && ins.a == 0) {
					root.flags = k_ic_root_this;
				} else if (ins.op != opcode::op_load || ins.c != 0) {
					return false;
				} else if (ins.a != k_invalid_u32) {
					if (ins.a >= frame_slots_) { return false; }
					root.obj_reg = static_cast<uint8_t>(ins.a);
				} else {
					const uint32_t field = this_field(ip);
					if (!field || field > 0x10000) { return false; }
					root.flags = k_ic_root_field;
					root.root = static_cast<uint16_t>(field - 1);
				}
				return true;
			}

			// The same of a program's variable: the row its own word makes, which comes right after
			bool name_root(uint32_t ip, reg_ic_site& root) const {
				const vm_instruction& ins = c_.code[ip];
				if (ins.op != opcode::op_load || ins.c != 0 || ins.a != k_invalid_u32 || ins.b >= c_.symbols.size()) { return false; }
				root.flags = k_ic_root_name;
				root.root = static_cast<uint16_t>(out_->name_rows.size());
				return true;
			}

			// The place the statement at ip stores the value on top in and does no more with: a variable, a bare field, or a path's end
			bool stored_place(uint32_t ip, path_store& out) const {
				const vm_instruction& ins = c_.code[ip];
				reg_ic_site root;
				if (ins.op != opcode::op_store) { return (path_root(ip, root) || name_root(ip, root)) && path_store_at(ip + 1, out) && out.kind == k_path_store && rooted(out, root); }
				if ((ins.c & (store_flag_global_only | store_flag_no_result)) || ip + 2 >= c_.code.size() || targets_[ip + 1] || c_.code[ip + 1].op != opcode::op_pop) { return false; }
				if (const uint32_t field = ins.b == k_invalid_u32 ? this_field(ip) : 0) {
					if (field > 0x10000) { return false; }
					root.flags = k_ic_root_field;
					root.root = static_cast<uint16_t>(field - 1);
				} else if (ins.b == k_invalid_u32) {
					if ((ins.c & store_flag_ref_alias) || !names_row(ip, ins.a)) { return false; }
					root.flags = k_ic_root_name;
					root.root = static_cast<uint16_t>(out_->name_rows.size());
				} else {
					if (ins.b >= frame_slots_ || raw_[ins.b] != reg_slot_kind::managed) { return false; }
					root.obj_reg = static_cast<uint8_t>(ins.b);
				}
				root.node_index = k_invalid_u32;
				out.rows.push_back(root);
				out.end_ip = ip + 2;
				return true;
			}
			static bool rooted(path_store& store, const reg_ic_site& root) {
				reg_ic_site& first = store.rows.front();
				first.obj_reg = root.obj_reg;
				first.flags |= root.flags;
				first.root = root.root;
				return true;
			}

			// Ahead of the constructor of a vector out of the numbers from stack_[at] on, in these registers, whose value the statement behind it stores and nothing
			// else reads: its components go where the vector lives, and the constructor and the statement follow for what that leaves to them
			void put_components(uint32_t ip, size_t at, script_value_type makes, uint32_t registers, bool floats) {
				uint32_t to = ip + 1;
				while (to < c_.code.size() && c_.code[to].op == opcode::op_jump && c_.code[to].a > to) { to = c_.code[to].a; }
				path_store store;
				if (far_ || watching_ || to >= c_.code.size() || !stored_place(to, store) || out_->ic_sites.size() + store.rows.size() > 0xFFFF) { return; }
				reg_ic_site& first = store.rows.front();
				for (size_t i = 0; i < at; ++i) { materialize(i, ip); }
				first.scalar_kinds = registers;
				first.expected_scalar_typeid = static_cast<uint8_t>(script_value::math_index_of(makes) | (stack_.size() - at < detail::math::dims(makes) ? k_put_opaque : 0) | (floats ? k_put_floats : 0));
				emit(reg_insn::abx(reg_op::r_vec_put, position(at), add_path(store.rows)), ip);
				fixups_.push_back({ emit_operand_word(reg_insn{0}, ip), store.end_ip, 2 });
				targets_[store.end_ip] = true;
			}

			// Ahead of a path's root, whose storage a name, a receiver or a field is, or of a subscript whose container and key are computed: a statement that stores
			// through the path takes one word, and its own words follow for what that leaves to them. Both ways meet at the instruction after the statement
			void store_through_path(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				reg_ic_site root;
				path_store store;
				const bool keyed = path_keyed(ip);
				if (keyed) {
					store.rows.push_back(keyed_link(ip));
				} else if (!path_root(ip, root) && !name_root(ip, root)) {
					return;
				}
				if (!path_store_at(ip + 1, store) || out_->ic_sites.size() + store.rows.size() > 0xFFFF) { return; }
				if (store.rows.size() == 1 && (store.rows.front().flags & k_ic_index) && !path_alone(store.rows)) { return; }   // a[i] = v alone has words of its own
				const bool literal = store.literal_ip != k_invalid_u32;
				const size_t below = stack_.size() - (keyed ? 2 : 0);   // the value, which its own evaluation left on top of what the statement stands over, and then the path's operands
				if (!literal && !below) { return; }
				for (size_t i = 0; i + (literal ? 0 : 1) < below; ++i) { materialize(i, ip); }
				reg_ic_site& first = store.rows.front();
				if (keyed) {
					first.member_id = read_reg(below + 1, ip);
					path_starts(first, below, ip);
				} else {
					first.obj_reg = root.obj_reg;
					first.flags |= root.flags;
					first.root = root.root;
				}
				if (literal && !translate(store.literal_ip)) { return; }
				const uint8_t value = read_reg(literal ? stack_.size() - 1 : below - 1, ip);
				if (literal) { stack_.pop_back(); }
				last_writer_ = k_invalid_u32;
				first.expected_scalar_typeid = store.kind;
				emit(reg_insn::abx(reg_op::r_field_path_set, value, add_path(store.rows)), ip);
				fixups_.push_back({ emit_operand_word(reg_insn{0}, ip), store.end_ip, 2 });
				targets_[store.end_ip] = true;
				path_end_ = store.end_ip;
			}

			// ---- the slots of a body of more than an operand names, below its registers ----

			// FAR_GET or FAR_PUT. A slot that shares its value leaves the form at the word, over the operands as they stand here
			void far_word(reg_op op, uint8_t reg, vkind kind, uint32_t slot, uint32_t ip) {
				if (kind != vkind::unknown && exits_.size() > 0x4000) { flush_below(stack_.size(), ip); }   // each row of the exits is one of a table an operand names
				const bool placed = std::all_of(stack_.begin(), stack_.end(), [](const operand& e) { return e.at == operand::where::position; });
				const uint32_t pc = emit(reg_insn::abc(op, reg, typeid_of(kind), placed ? 1 : 0), ip);
				emit_operand_word(reg_insn::word(far_distance(slot) | static_cast<uint32_t>(stack_.size()) << k_far_depth_shift), ip);
				if (kind != vkind::unknown && !placed) { note_exit(pc, ip); }
			}

			bool far_load(uint32_t ip) {
				const uint32_t slot = c_.code[ip].a;
				const vkind kind = kind_of_far_slot(slot);
				if (kind == vkind::unknown) { keep_receivers(ip); for (size_t i = 0; i < stack_.size(); ++i) { if (fetch_pending(stack_[i])) { materialize(i, ip); } } }   // its LOAD may run a getter
				far_word(reg_op::r_far_get, position(stack_.size()), kind, slot, ip);
				push_written(kind);
				stack_.back().maybe = kind == vkind::unknown ? predicted_code(ip) : uint8_t{0};
				return true;
			}

			// The number or bool on top goes to a far slot of its kind, or an int to a float's
			void far_store(uint32_t slot, vkind kind, bool result, uint32_t ip) {
				const uint8_t from = far_operand(kind, ip);
				far_word(reg_op::r_far_put, from, kind, slot, ip);
				if (!result) { stack_.pop_back(); }
				last_writer_ = k_invalid_u32;
			}

			// The register the number or bool on top is read from as a value of the kind
			uint8_t far_operand(vkind kind, uint32_t ip) {
				const size_t top = stack_.size() - 1;
				return kind == vkind::float_kind ? read_float(top, ip) : read_reg(top, ip);
			}

			// far op= value: + - * over two ints, those and / where the slot is a float's
			bool far_compound(uint32_t ip, uint32_t kind, bool result) {
				static constexpr token_type k_token[] = { token_type::plus, token_type::minus, token_type::star, token_type::slash };
				const uint32_t slot = c_.code[ip].b;
				const vkind far_kind = kind_of_far_slot(slot);
				if (!(far_kind == vkind::int_kind && kind <= compound_star) && !(far_kind == vkind::float_kind && (kind <= compound_star || kind == compound_slash))) { return escape(ip); }
				const size_t top = stack_.size() - 1;
				if (promotes(stack_[top])) { promote_chars(top, 1, ip); }
				if (stack_[top].kind != vkind::int_kind && (far_kind == vkind::int_kind || stack_[top].kind != vkind::float_kind)) { return escape(ip); }
				const uint8_t value = far_operand(far_kind, ip);
				far_word(reg_op::r_far_get, position(top + 1), far_kind, slot, ip);
				emit(reg_insn::abc(far_kind == vkind::int_kind ? int_arith_of(k_token[kind]) : float_arith_of(k_token[kind]), position(top), position(top + 1), value), ip);
				stack_[top] = operand{};
				stack_[top].kind = far_kind;
				far_word(reg_op::r_far_put, position(top), far_kind, slot, ip);
				if (!result) { stack_.pop_back(); }
				last_writer_ = k_invalid_u32;
				return true;
			}

			// A scope's end over far slots, in the source's numbers: nothing where each holds a number or a bool, else the source op
			bool kill_far(uint32_t ip, uint32_t below) {
				const uint32_t top = c_.code[ip].a;
				bool raw = true;
				for (uint32_t s = top - below; s <= top; ++s) {
					raw = raw && raw_[slot_of(s)] != reg_slot_kind::managed;
					if (s >= far_) { flush_reads_of(static_cast<uint8_t>(slot_of(s)), ip); }
				}
				return raw || escape(ip);
			}

			bool typed_store_fits(vkind slot, vkind value) const {
				return value == slot || (slot == vkind::float_kind && value == vkind::int_kind);
			}

			bool translate(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				const bool consumes_compare = ins.op == opcode::op_jump_if_false || ins.op == opcode::op_jump_if_true || ins.op == opcode::op_pop ||
				                              ins.op == opcode::op_store || ins.op == opcode::op_decl_var;
				if (!consumes_compare && !stack_.empty() && stack_.back().at == operand::where::compare) { materialize(stack_.size() - 1, ip); }
				if (!runs_no_code(ins)) { keep_receivers(ip); }
				if (const uint32_t behind = stack_.empty() ? 0 : read_through_path(ip)) {
					skip_until_ip_ = behind;
					return true;
				}
				switch (ins.op) {
				case opcode::op_const: {
					// push_constant keeps a stamped constant's bits (an enum's value, a strong type's) and makes an unstamped one canonical: only
					// the plain int, float and bool take the canonical forms, every other constant is LOAD_K_V's push_constant
					const script_value& k = c_.constants[ins.a];
					const type_info* stamp = k.type_info_raw();
					const size_t vi = !stamp || plain_type(stamp, scalars_.int_type) || plain_type(stamp, scalars_.float_type) || plain_type(stamp, scalars_.bool_type)
					                      ? k.raw_storage_index() : script_value::TYPEID_NULL;
					if (vi == script_value::TYPEID_INT && k.unchecked_as_int() >= INT16_MIN && k.unchecked_as_int() <= INT16_MAX) {
						operand e;
						e.at = operand::where::imm;
						e.kind = vkind::int_kind;
						e.imm = k.unchecked_as_int();
						stack_.push_back(e);
						return true;
					}
					if (vi == script_value::TYPEID_INT || vi == script_value::TYPEID_FLOAT) {
						const vkind kind = vi == script_value::TYPEID_INT ? vkind::int_kind : vkind::float_kind;
						if (const uint8_t reg = kreg_of(kind, k.unchecked_payload_bits(), ins.a, ip); reg != k_reg_none) {
							operand e;
							e.at = operand::where::local;
							e.kind = kind;
							e.reg = reg;
							stack_.push_back(e);
							return true;
						}
					}
					if (ins.a > 0xFFFF) { return escape(ip); }
					if (k.raw_storage_index() == script_value::TYPEID_NULL && !stack_.empty() && stack_.back().at != operand::where::imm && null_test_follows(ip)) {
						operand e;   // x == null, x != null ahead of a branch: the literal stays in the op
						e.at = operand::where::imm;
						e.kind = vkind::null_kind;
						stack_.push_back(e);
						return true;
					}
					const bool a_char = k.raw_storage_index() == script_value::TYPEID_CHAR && (!stamp || (stamp->base_type == script_value_type::jai_char_type && !stamp->is_enum && !stamp->dynamic_slot));
					if (a_char || (stamp && stamp->is_enum && !stamp->enum_flags && k.raw_storage_index() == script_value::TYPEID_INT && k.unchecked_as_int() >= INT16_MIN && k.unchecked_as_int() <= INT16_MAX)) {
						operand e;
						e.at = operand::where::imm;
						e.kind = a_char ? vkind::char_kind : vkind::enum_kind;
						e.imm = a_char ? static_cast<unsigned char>(k.unchecked_as_char()) : k.unchecked_as_int();
						e.ip = ip;
						stack_.push_back(e);
						return true;
					}
					if (vi == script_value::TYPEID_BOOL) {   // as op_true and op_false: a branch on it is decided here
						operand e;
						e.at = operand::where::imm;
						e.kind = vkind::bool_kind;
						e.imm = k.unchecked_as_bool() ? 1 : 0;
						stack_.push_back(e);
						return true;
					}
					if (vi == script_value::TYPEID_INT || vi == script_value::TYPEID_FLOAT) {
						emit(reg_insn::abx(reg_op::r_load_k_s, position(stack_.size()), static_cast<uint16_t>(ins.a)), ip);
						push_written(vi == script_value::TYPEID_INT ? vkind::int_kind : vkind::float_kind);
						return true;
					}
					emit(reg_insn::abx(reg_op::r_load_k_v, position(stack_.size()), static_cast<uint16_t>(ins.a)), ip);
					push_written(vkind::unknown);
					return true;
				}
				case opcode::op_get_static: {
					if (ins.c) { return read_name(ip, ins.c - 1, static_cast<const member_expr*>(c_.nodes[ins.a].get())); }
					// a static member's read (an enum's value, mostly): the runtime caches it per definition epoch, as the stack VM folds it;
					// it reads and writes no local, so the entries still reading locals stay as they are
					reg_extended_op x;
					x.subop = reg_ext_op::ext_get_static;
					x.dst = position(stack_.size());
					x.payload = ip;
					out_->extended_ops.push_back(x);
					emit(reg_insn::abx(reg_op::r_extended, x.dst, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
					push_written(vkind::unknown);
					return true;
				}
				case opcode::op_this: {
					if (ins.a) { return escape(ip); }   // this into a handle: the stack op's own test and text
					reg_extended_op x;
					x.subop = reg_ext_op::ext_this;
					x.dst = position(stack_.size());
					x.payload = ip;
					out_->extended_ops.push_back(x);
					emit(reg_insn::abx(reg_op::r_extended, x.dst, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
					push_written(vkind::unknown);
					return true;
				}
				case opcode::op_null:
					if (ins.a == k_receiver_position) {   // the receiver lands there after the arguments: no word
						push(operand{}, ip);
						last_writer_ = k_invalid_u32;
						return true;
					}
					emit(reg_insn::abc(reg_op::r_load_null, position(stack_.size())), ip);
					push_written(vkind::unknown);
					return true;
				case opcode::op_switch_table: {
					// the dispatch over the source's table; a subject the table cannot read runs the case tests that follow, which are the
					// whole switch on their own
					const chunk::switch_table& table = c_.switch_tables[ins.b];
					const vkind far_kind = kind_of_far_slot(table.subject.slot);
					if ((table.subject.slot >= frame_slots_ && far_kind != vkind::int_kind) || ins.b > 0xFFFF) { return true; }
					flush_all(ip);
					const uint8_t subject = far_kind == vkind::int_kind ? position(stack_.size()) : static_cast<uint8_t>(table.subject.slot);
					if (far_kind == vkind::int_kind) { far_word(reg_op::r_far_get, subject, far_kind, table.subject.slot, ip); }
					if (out_->switch_tables.size() <= ins.b) { out_->switch_tables.resize(ins.b + 1); }
					switch_fixups_.push_back({ emit(reg_insn::abx(reg_op::r_switch_i, subject, static_cast<uint16_t>(ins.b)), ip), ins.b });
					return true;
				}
				case opcode::op_true:
				case opcode::op_false: {
					operand e;
					e.at = operand::where::imm;
					e.kind = vkind::bool_kind;
					e.imm = ins.op == opcode::op_true ? 1 : 0;
					stack_.push_back(e);
					return true;
				}
				case opcode::op_load:
					if (ins.c == load_flag_take && ins.a < frame_slots_ && plain_[ins.a]) {
						const uint8_t slot = static_cast<uint8_t>(ins.a);
						flush_reads_of(slot, ip);
						emit(reg_insn::abc(reg_op::r_mov_v, position(stack_.size()), slot, k_mov_steal), ip);
						push_written(vkind::unknown);
						return true;
					}
					if (ins.c != 0) { return escape(ip); }
					if (ins.a >= frame_slots_ && ins.a < all_slots_) { return far_load(ip); }
					if (ins.a != k_invalid_u32 && ins.a < frame_slots_ && plain_[ins.a]) {
						operand e;
						e.at = operand::where::local;
						e.kind = kind_of_slot(ins.a);
						e.maybe = e.kind == vkind::unknown ? predicted_code(ip) : uint8_t{0};
						e.reg = static_cast<uint8_t>(ins.a);
						e.ip = ip;
						stack_.push_back(e);
						return true;
					}
					if (ins.a != k_invalid_u32 && ins.a < frame_slots_ && (member_read_follows(ip) || read_late_[ip] || path_follows(ip))) {   // the read takes the slot: no register holds the object
						operand e;
						e.at = operand::where::local;
						e.reg = static_cast<uint8_t>(ins.a);
						e.ip = ip;
						e.through = true;
						stack_.push_back(e);
						return true;
					}
					if (ins.a != k_invalid_u32 && ins.a < frame_slots_) {   // a window slot's LOAD copies it or dereferences what it holds, as DEREF_V does
						prior_fetch_ = last_fetch_;
						last_fetch_ = out_->code.size();
						const vkind read = container_waits(stack_.size()) ? vkind::unknown : guarded_kind(ip);
						const uint32_t load = emit(reg_insn::abc(read == vkind::unknown ? reg_op::r_deref_v : reg_op::r_deref_k, position(stack_.size()), static_cast<uint8_t>(ins.a), typeid_of(read)), ip);
						if (read == vkind::unknown) { note_getter(load, ip, stack_.size(), ins.a, ip); }
						push_written(read);
						if (read != vkind::unknown) { note_exit(load, ip + 1); }
						stack_.back().fetched = load;
						stack_.back().maybe = predicted_code(ip);
						return true;
					}
					if (const uint32_t field = ins.a == k_invalid_u32 && checked_this_field(ip) ? this_field(ip) : 0; field && field <= 0x100) {
						const uint32_t pc = emit(reg_insn::abc(reg_op::r_this_get_k, position(stack_.size()), static_cast<uint8_t>(field - 1), typeid_of(guarded_kind(ip))), ip);
						push_written(guarded_kind(ip));
						note_exit(pc, ip + 1);
						return true;
					}
					if (const uint32_t field = ins.a == k_invalid_u32 ? this_field(ip) : 0; field && field <= 0x100 &&
					    (read_late_[ip] || path_follows(ip) || (!stack_.empty() && stack_.back().at == operand::where::field && ip + 1 < c_.code.size() && c_.code[ip + 1].op == opcode::op_index && !targets_[ip + 1]))) {
						operand e;   // or this.field[this.other]'s index, which THIS_INDEX_T reads beside the container
						e.at = operand::where::field;
						e.reg = static_cast<uint8_t>(field - 1);
						e.ip = ip;
						stack_.push_back(e);
						return true;
					}
					if (const uint32_t field = ins.a == k_invalid_u32 ? this_field(ip) : 0; field && field <= 0x10000) {
						prior_fetch_ = last_fetch_;
						last_fetch_ = out_->code.size();
						emit(reg_insn::abx(reg_op::r_this_get_v, position(stack_.size()), static_cast<uint16_t>(field - 1)), ip);
						push_written(vkind::unknown);
						stack_.back().maybe = predicted_code(ip);
						return true;
					}
					if (ins.a == k_invalid_u32 && ins.b < c_.symbols.size()) { return read_name(ip, ins.b, nullptr); }
					return escape(ip);
				case opcode::op_get_member: {
					if (ins.b == k_get_member_this) { return this_reference(ip); }
					if (!plain_member(ins)) { return escape(ip); }   // a place read pushes the member's reference
					const size_t ti = stack_.size() - 1;
					reg_ic_site site;
					site.flags = stack_[ti].at == operand::where::local && stack_[ti].through ? k_ic_through : uint16_t{0};
					site.obj_reg = read_reg(ti, ip);
					site.member_id = static_cast<const member_expr*>(c_.nodes[ins.a].get())->member_id;
					site.component = component_named(static_cast<const member_expr*>(c_.nodes[ins.a].get()));
					site.node_index = ins.a;
					site.place = plain_member(ins)->place_read;
					const vkind read = landed_kind(ip);
					site.expected_scalar_typeid = typeid_of(read);
					if (site.expected_scalar_typeid) { site.scalar_kinds = read == vkind::enum_kind ? 1u << script_value::TYPEID_INT : 0u; }
					out_->ic_sites.push_back(site);
					const uint32_t pc = emit(reg_insn::abx(reg_op::r_field_get_ic, position(ti), static_cast<uint16_t>(out_->ic_sites.size() - 1)), ip);
					if (site.flags & k_ic_through) { note_getter(pc, ip, ti, site.obj_reg, ip); }
					stack_.pop_back();
					push_written(read);
					if (site.expected_scalar_typeid) { note_exit(pc, ip + 1); }
					else { stack_.back().maybe = predicted_code(ip); }
					return true;
				}
				case opcode::op_get_member_path: return escape(ip);   // read_through_path's
				case opcode::op_ref_return_bind: return this_reference(ip);
				case opcode::op_index: {
					if (ins.a & index_flag_lvalue_write) { return escape(ip); }
					const size_t ci = stack_.size() - 2, ii = stack_.size() - 1;
					// an element predicted a plain int or float, read for its value by its spelling: the typed read, which leaves the element itself
					const vkind element = element_kind(ip);
					const bool typed = element == vkind::int_kind || element == vkind::float_kind;
					// this.field[i], (*slot)[i]: the element is read where the container lives when it can, else the container's fetch comes first
					const operand held = stack_[ci];
					uint8_t container = position(ci), index = 0;
					if (!typed && held.at == operand::where::field && stack_[ii].at == operand::where::field) {   // this.field[this.other]: both fetches, and the read
						emit(reg_insn::abc(reg_op::r_this_index_t, container, held.reg, stack_[ii].reg), held.ip);
						index = read_reg(ii, ip);
					} else if (fetch_pending(held)) {
						index = read_reg(ii, ip);
						fetched_at(held, ip);
						if (held.at == operand::where::name) { emit(reg_insn::abx(typed ? reg_op::r_name_index_s : reg_op::r_name_index, container, static_cast<uint16_t>(held.imm)), held.ip); }
						const reg_op read = held.at == operand::where::field ? (typed ? reg_op::r_this_index_s : reg_op::r_this_index) : typed ? reg_op::r_deref_index_s : reg_op::r_deref_index;
						if (held.at != operand::where::name) {
							const uint32_t fetch = emit(reg_insn::abc(read, container, held.reg, index), held.ip);
							if (held.through) { note_getter(fetch, ip, ci, held.reg, held.ip); }
						}
					} else {
						container = read_reg(ci, ip);
						index = read_reg(ii, ip);
					}
					stack_.resize(ci);
					const uint32_t arr_pc = emit(reg_insn::abc(!typed ? reg_op::r_arr_get_v : element == vkind::int_kind ? reg_op::r_arr_get_si : reg_op::r_arr_get_sf, position(ci), container, index), ip);
					uint32_t argument = 0, call_ip = k_invalid_u32;
					const bool place = (ins.a & index_flag_lvalue_shape) && !(ins.a & index_flag_transient_read) && index_result_wants_place(ip, static_cast<int32_t>(ci), call_ip);
					if (place && call_ip != k_invalid_u32) {
						const vm_instruction& taker = c_.code[call_ip];
						const bool constructs = taker.op == opcode::op_new;
						const int32_t site = constructs ? construction_site(call_ip) : paired_cs_[call_ip];
						const int32_t position = static_cast<int32_t>(ci) - (depth_at_[call_ip] - static_cast<int32_t>(constructs ? taker.b : taker.a));
						if (site >= 0) { argument = static_cast<uint32_t>(site) << 8 | static_cast<uint32_t>(position + 1) | (constructs ? k_element_constructs : 0u); }
						else if (taker.op == opcode::op_class_operator && src_->call_sites[taker.b].operand_placed) { argument = k_element_place; }
					}
					if (container_only_[ip]) { argument = k_element_containers; }
					mark_element(arr_pc, place, argument);   // for every word: a cut's words are emitted again, and a typed argument's may turn ARR_GET_V (vm_backend::read_places_again)
					if (typed) {
						push_written(element);
						note_exit(arr_pc, ip + 1);
						return true;
					}
					push_written(vkind::unknown);
					stack_.back().fetched = arr_pc;
					stack_.back().maybe = element_valued(ip) ? predicted_code(ip) : uint8_t{0};   // any other lvalue-shaped read may leave the element's reference
					return true;
				}
				case opcode::op_index_store: {
					if (!(ins.a & index_flag_lvalue_shape)) { return escape(ip); }
					const size_t vi = stack_.size() - 3;
					flush_below(vi, ip);   // a store into a string boxes its variable, and the frame goes on in the general form
					const uint32_t ahead = put_element_ahead(ip, vi);
					if (fetch_pending(stack_[vi + 1])) { materialize(vi + 1, ip); }
					const uint8_t value = read_reg(vi, ip), container = read_reg(vi + 1, ip), index = read_reg(vi + 2, ip);
					stack_.resize(vi);
					emit(reg_insn::abc(reg_op::r_arr_set_v, value, container, index), ip);
					emit_operand_word(reg_insn{position(vi)}, ip);
					if (ahead != k_invalid_u32) { assert(out_->code.size() - ahead <= k_put_words_mask); out_->code[ahead].raw |= (static_cast<uint32_t>(out_->code.size()) - ahead) << k_put_words_shift; }   // through the statement's pop
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_index_compound_fused: {   // a[i] op= v: + - * in an int or a float buffer or a map's entry where the element lives, the source op behind it
					const uint32_t kind = ins.a & compound_kind_mask;
					const uint32_t dropped = c_.code[ip + 1].op == opcode::op_pop ? compound_flag_old_result : 0u;   // a[i]++; its old value is nobody's
					if (!(ins.b & index_flag_lvalue_shape) || kind > compound_star || (ins.a & ~(compound_kind_mask | compound_flag_value_first | compound_flag_incdec | dropped)) || stack_.size() < 3) {
						return escape(ip);
					}
					const size_t base = stack_.size() - 3;
					const bool value_first = (ins.a & compound_flag_value_first) != 0;
					const size_t vi = value_first ? base : base + 2, ci = value_first ? base + 1 : base;
					flush_below(base, ip);   // as op_index_store's
					const uint8_t value = read_reg(vi, ip), container = read_reg(ci, ip), index = read_reg(ci + 1, ip);
					stack_.resize(base);
					emit(reg_insn::abc(reg_op::r_arr_compound, value, container, index), ip);
					emit_operand_word(reg_insn{ position(base) | kind << 8 | (value_first ? k_arr_compound_value_first : 0u) | ((ins.a & compound_flag_incdec) ? k_arr_compound_step : 0u) }, ip);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_case_eq: {
					const size_t li = stack_.size() - 2, ri = stack_.size() - 1;
					const vkind code = compared_code(li, ri, ip);
					return compare(li, ri, reg_cmp::eq, code != vkind::unknown || stack_[li].kind != vkind::int_kind || stack_[ri].kind != vkind::int_kind ? code : vkind::int_kind, ip);
				}
				case opcode::op_scope_pop_n: return ins.a == 0 || escape(ip);
				case opcode::op_kill_slot: {
					// c != 0 jumps as the op_jump after it does, which is compiled in its own turn
					const uint32_t below = ins.b & k_kill_count_mask;
					if (far_ && ins.a < all_slots_ && below <= ins.a && ins.a - below < far_) { return kill_far(ip, below); }
					if (ins.a >= all_slots_ || below > ins.a) { return escape(ip); }
					const uint32_t last = ins.a - far_;
					const uint8_t value_local = (ins.b & k_kill_value_local ? k_kill_regs_value_local : 0) | (ins.b & k_kill_inlined_local ? k_kill_regs_inlined_local : 0);
					for (uint32_t n = 0; n <= below; ++n) { flush_reads_of(static_cast<uint8_t>(last - n), ip); }
					for (uint32_t n = 0; n <= below;) {   // the managed slots of the range, last first, a run at a time
						if (raw_[last - n] != reg_slot_kind::managed) { ++n; continue; }
						uint32_t run = 1;
						while (n + run <= below && raw_[last - n - run] == reg_slot_kind::managed) { ++run; }
						emit(reg_insn::abc(reg_op::r_kill_regs, static_cast<uint8_t>(last - n - run + 1), static_cast<uint8_t>(run), value_local), ip);
						n += run;
					}
					return true;
				}
				case opcode::op_store: {
					if (assumed(ins.b) && !hold_kind(ins.b, false, ip)) { return false; }
					const vkind slot = ins.b != k_invalid_u32 ? kind_of_slot(ins.b) : vkind::unknown;
					const vkind stored = storable(stack_.back().kind);
					if (slot != vkind::unknown && !(ins.c & (store_flag_ref_alias | store_flag_global_only)) &&
					    (stored == vkind::unknown || typed_store_fits(slot, stored))) {
						const uint8_t reg = static_cast<uint8_t>(ins.b);
						if (stored == vkind::unknown) { store_guarded(reg, slot, ip); }
						else { store_top_into(reg, ip); }
						if (!(ins.c & store_flag_no_result)) {
							operand e;
							e.at = operand::where::local;
							e.kind = slot;
							e.reg = reg;
							stack_.push_back(e);
						}
						return true;
					}
					if (const vkind far_kind = kind_of_far_slot(ins.b); far_kind != vkind::unknown && !(ins.c & (store_flag_ref_alias | store_flag_global_only)) && typed_store_fits(far_kind, stored)) {
						far_store(ins.b, far_kind, !(ins.c & store_flag_no_result), ip);
						return true;
					}
					if (const uint32_t field = ins.b == k_invalid_u32 && !(ins.c & (store_flag_ref_alias | store_flag_global_only)) ? this_field(ip) : 0; field && field <= 0x10000) {
						flush_all(ip);
						const uint8_t value = position(stack_.size() - 1);
						stack_.pop_back();
						emit(reg_insn::abx(reg_op::r_this_set_v, value, static_cast<uint16_t>(field - 1)), ip);
						if (!(ins.c & store_flag_no_result)) { push_written(vkind::unknown); }
						last_writer_ = k_invalid_u32;
						return true;
					}
					if ((ins.c & store_flag_ref_alias) && !(ins.c & (store_flag_global_only | store_flag_no_result)) && ins.b < frame_slots_ && !plain_[ins.b]) { return ref_store(ip, 0); }
					// a managed local (an enum's, a char's, one a closure shares): its store of a scalar under the header it holds is a register op, the source's STORE behind it
					if (ins.b != k_invalid_u32 && ins.b < frame_slots_ && !(ins.c & (store_flag_ref_alias | store_flag_global_only)) && (plain_[ins.b] || !(ins.c & store_flag_no_result))) {
						flush_all(ip);
						const size_t top = stack_.size() - 1;
						emit(reg_insn::abc(reg_op::r_store_v, static_cast<uint8_t>(ins.b), position(top), (ins.c & store_flag_no_result) ? 1 : 0), ip);
						stack_.pop_back();
						if (!(ins.c & store_flag_no_result)) { push_written(vkind::unknown); }
						last_writer_ = k_invalid_u32;
						return true;
					}
					return ins.b == k_invalid_u32 && !(ins.c & (store_flag_ref_alias | store_flag_global_only | store_flag_no_result)) ? set_name(ip, true) : escape(ip);
				}
				case opcode::op_ctor_scope:
					return true;   // no-op: only pins source chunk ip 0 to the constructor's line while parameters bind
				case opcode::op_field_init: {   // a constructor prologue's field: the op's own kernel on the value's register, no stack op
					if (ins.a > 0xFFFF || stack_.empty()) { return escape(ip); }
					const uint8_t value = read_reg(stack_.size() - 1, ip);
					stack_.pop_back();
					emit(reg_insn::abx(reg_op::r_field_init, value, static_cast<uint16_t>(ins.a)), ip);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_set_member: {   // o.f = v: a declared scalar field takes its own kind where it lives, the source op behind it
					const auto* member = static_cast<const member_expr*>(c_.nodes[ins.a].get());
					if (ins.b != 0 || ins.c != 0 || member->is_static || member->null_safe || stack_.size() < 2) { return escape(ip); }
					flush_all(ip);
					emit(reg_insn::abc(reg_op::r_field_set_s, position(stack_.size() - 2)), ip);
					stack_.resize(stack_.size() - 2);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_set_static: return ins.b ? set_name(ip, true) : escape(ip);
				case opcode::op_member_compound: {   // o.f op= v: the field's own arithmetic where it lives, the source op behind it
					const auto* member = static_cast<const member_expr*>(c_.nodes[ins.a].get());
					if (member->is_static && ins.b) { return set_name(ip, true); }
					if (member->is_static || stack_.size() < 3 || (ins.c & ~(compound_kind_mask | compound_flag_no_result | compound_flag_old_result | compound_flag_incdec | compound_flag_value_first)) ||
					    !member_names_storage(member)) { return escape(ip); }
					flush_all(ip);
					const uint8_t flags = static_cast<uint8_t>(((ins.c & compound_flag_value_first) ? k_member_value_first : 0) | ((ins.c & compound_flag_old_result) ? k_member_old : 0));
					emit(reg_insn::abc(reg_op::r_member_compound, position(stack_.size() - 3), static_cast<uint8_t>(ins.c & compound_kind_mask), flags), ip);
					stack_.resize(stack_.size() - 3);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_compound_store: return compound(ip);
				case opcode::op_math: return math(ip);
				case opcode::op_cast: return cast(ip);
				case opcode::op_decl_var: {
					const auto* decl = static_cast<const variable_decl*>(c_.nodes[ins.a].get());
					const size_t declared = slot_of(*decl);
					if (const vkind far_kind = kind_of_far_slot(declared); far_kind != vkind::unknown && ins.b != 0) {
						if (locks_to_first_value(*decl) && stack_.back().kind != far_kind) { take(stack_.size() - 1, far_kind, ip, k_mov_exit); }
						if (!typed_store_fits(far_kind, storable(stack_.back().kind))) { return escape(ip); }
						far_store(static_cast<uint32_t>(declared), far_kind, false, ip);
						return true;
					}
					const vkind slot = declared < frame_slots_ ? kind_of_slot(static_cast<uint32_t>(declared)) : vkind::unknown;
					if (slot != vkind::unknown && ins.b != 0) {
						const uint8_t reg = static_cast<uint8_t>(declared);
						if (assumed(reg) && !hold_kind(reg, true, ip)) { return false; }
						if (locks_to_first_value(*decl) && stack_.back().kind != slot) { take(stack_.size() - 1, slot, ip, k_mov_exit); }   // of another kind than the checker named, the auto locks to that one, in the general form
						const vkind stored = storable(stack_.back().kind);
						if (stored == vkind::unknown) { store_guarded(reg, slot, ip); return true; }
						if (typed_store_fits(slot, stored)) { store_top_into(reg, ip); return true; }
					}
					if (slot == vkind::unknown && ins.b != 0 && declared < frame_slots_ && !decl->ref_escaping && std::find(c_.operand_slots.begin(), c_.operand_slots.end(), declared) == c_.operand_slots.end() &&
					    ((decl->decl_fast_flags & variable_decl::decl_fast_slot_store) == variable_decl::decl_fast_slot_store || lands_stamped(*decl))) {
						flush_all(ip);
						stack_.pop_back();
						const bool takes_text = (decl->decl_fast_flags & variable_decl::decl_fast_slot_store) == variable_decl::decl_fast_slot_store && (!decl->type || decl->type->base_type == script_value_type::jai_string_type);
						const uint8_t row = out_->landings.size() <= 0xFF ? static_cast<uint8_t>(out_->landings.size()) : 0;
						if (row) { out_->landings.push_back({ .text = takes_text }); }
						emit(reg_insn::abc(reg_op::r_decl_v, position(stack_.size()), static_cast<uint8_t>(declared), row), ip);
						last_writer_ = k_invalid_u32;
						return true;
					}
					return escape(ip);
				}
				case opcode::op_binary: {
					if (stack_.size() < 2) { return escape(ip); }
					if (ins.c != 0 || ins.b == binary_shape_math) {   // math values: VEC_VV. A template string's join: BIN_VV under a token no operator of the loop's own answers, so the source's BINARY is its work
						const size_t li = stack_.size() - 2;
						const uint8_t l = read_reg(li, ip), r = read_reg(li + 1, ip);
						stack_.resize(li);
						emit(reg_insn::abc(ins.c != 0 ? reg_op::r_bin_vv : reg_op::r_vector_vv, position(li), l, r), ip);
						emit_operand_word(reg_insn::word(ins.c != 0 ? static_cast<uint32_t>(token_type::string_literal) : ins.a), ip);
						push_written(vkind::unknown);
						return true;
					}
					const token_type t = static_cast<token_type>(ins.a);
					const size_t li = stack_.size() - 2, ri = stack_.size() - 1;
					bool is_cmp = false;
					const reg_cmp cmp = cmp_of(t, is_cmp);
					const vkind code = is_cmp ? compared_code(li, ri, ip) : vkind::unknown;
					if (code == vkind::int_kind) { return compare(li, ri, cmp, code, ip); }
					if (code == vkind::unknown && (promotes(stack_[li]) || promotes(stack_[ri])) &&
					    (is_cmp || (stack_[li].kind == vkind::float_kind || stack_[ri].kind == vkind::float_kind ? float_arith_of(t) : int_arith_of(t)) != reg_op::r_halt)) {
						promote_chars(li, 2, ip);
					}
					// an int beside a float, both proven: the int converts at its own position, as the general form converts it
					if (((stack_[li].kind == vkind::int_kind && stack_[ri].kind == vkind::float_kind) || (stack_[li].kind == vkind::float_kind && stack_[ri].kind == vkind::int_kind)) &&
					    (is_cmp || float_arith_of(t) != reg_op::r_halt)) {
						const size_t ii = stack_[li].kind == vkind::int_kind ? li : ri;
						if (const uint8_t from = read_float(ii, ip); from != position(ii)) {
							stack_[ii] = operand{};
							stack_[ii].at = operand::where::local;
							stack_[ii].kind = vkind::float_kind;
							stack_[ii].reg = from;
						}
					}
					const vkind lk = stack_[li].kind, rk = stack_[ri].kind;
					if (rk == vkind::null_kind) { return compare(li, ri, cmp, vkind::null_kind, ip); }
					if (code != vkind::unknown) { return compare(li, ri, cmp, code, ip); }
					if (lk == vkind::int_kind && rk == vkind::int_kind) {
						if (is_cmp) { return compare(li, ri, cmp, vkind::int_kind, ip); }
						const reg_op op = int_arith_of(t);
						if (op == reg_op::r_halt) { return escape(ip); }
						if ((op == reg_op::r_add_ii || op == reg_op::r_sub_ii) && stack_[ri].at == operand::where::imm &&
						    stack_[ri].imm >= -127 && stack_[ri].imm <= 127) {
							const int64_t k = op == reg_op::r_add_ii ? stack_[ri].imm : -stack_[ri].imm;
							const uint8_t l = read_reg(li, ip);
							stack_.resize(li);
							emit(reg_insn::abc(reg_op::r_add_ik, position(li), l, static_cast<uint8_t>(static_cast<int8_t>(k))), ip);
							push_written(vkind::int_kind);
							return true;
						}
						const uint8_t l = read_reg(li, ip), r = read_reg(ri, ip);
						stack_.resize(li);
						emit(reg_insn::abc(op, position(li), l, r), ip);
						push_written(vkind::int_kind);
						return true;
					}
					if (lk == vkind::float_kind && rk == vkind::float_kind) {
						if (is_cmp) { return compare(li, ri, cmp, vkind::float_kind, ip); }
						const reg_op op = float_arith_of(t);
						if (op == reg_op::r_halt) { return escape(ip); }
						const uint8_t l = read_reg(li, ip), r = read_reg(ri, ip);
						stack_.resize(li);
						emit(reg_insn::abc(op, position(li), l, r), ip);
						push_written(vkind::float_kind);
						return true;
					}
					if (is_cmp) { return compare(li, ri, cmp, vkind::unknown, ip); }
					// + - * / over values of no proven kind: an op of its own, whose int and float forms decode nothing
					if (const reg_op vv = t == token_type::plus ? reg_op::r_add_vv : t == token_type::minus ? reg_op::r_sub_vv : t == token_type::star ? reg_op::r_mul_vv :
					                      t == token_type::slash ? reg_op::r_div_vv : reg_op::r_halt; vv != reg_op::r_halt) {
						if ((vv == reg_op::r_add_vv || vv == reg_op::r_sub_vv) && stack_[ri].at == operand::where::imm && stack_[ri].kind == vkind::int_kind &&
						    stack_[ri].imm >= -127 && stack_[ri].imm <= 127) {   // the literal stays in the op; its operand position, R[A + 1], is free for the general form
							const int8_t k = static_cast<int8_t>(stack_[ri].imm);
							const uint8_t l = read_reg(li, ip);
							stack_.resize(li);
							emit(reg_insn::abc(vv == reg_op::r_add_vv ? reg_op::r_add_vk : reg_op::r_sub_vk, position(li), l, static_cast<uint8_t>(k)), ip);
							push_written(vkind::unknown);
							return true;
						}
						const uint8_t l = read_reg(li, ip), r = read_reg(ri, ip);
						stack_.resize(li);
						emit(reg_insn::abc(vv, position(li), l, r), ip);
						push_written(vkind::unknown);
						return true;
					}
					const uint8_t l = read_reg(li, ip), r = read_reg(ri, ip);
					stack_.resize(li);
					emit(reg_insn::abc(reg_op::r_bin_vv, position(li), l, r), ip);
					emit_operand_word(reg_insn::word(ins.a), ip);
					push_written(vkind::unknown);
					return true;
				}
				case opcode::op_deref_top:
					if (ins.a >= deref_part || stack_.empty()) { return escape(ip); }
					if (stack_.back().kind != vkind::unknown) { return true; }   // a proven scalar is its own value and its own copy
					flush_all(ip);
					emit(reg_insn::abc(reg_op::r_deref_top, position(stack_.size() - 1), 0, ins.a == 1 && ins.b != 1 ? 1 : 0), ip);
					last_writer_ = k_invalid_u32;
					return true;
				case opcode::op_to_bool: {
					const size_t ti = stack_.size() - 1;
					if (stack_[ti].kind == vkind::bool_kind) { return true; }   // a plain bool is its own truth
					const uint8_t v = read_reg(ti, ip);
					stack_.pop_back();
					emit(reg_insn::abc(reg_op::r_to_bool, position(ti), v), ip);
					push_written(vkind::bool_kind);
					return true;
				}
				case opcode::op_unary: {
					const token_type t = static_cast<token_type>(ins.a);
					const size_t ti = stack_.size() - 1;
					const vkind k = stack_[ti].kind == vkind::enum_kind ? vkind::unknown : stack_[ti].kind;
					if (t == token_type::bang) {
						if (ip + 1 < c_.code.size() && !targets_[ip + 1] &&
						    (c_.code[ip + 1].op == opcode::op_jump_if_false || c_.code[ip + 1].op == opcode::op_jump_if_true)) {
							skip_ip_ = ip + 1;
							return branch(ip + 1, c_.code[ip + 1].op == opcode::op_jump_if_false);
						}
						if (k == vkind::unknown) {
							const uint8_t v = read_reg(ti, ip);
							stack_.pop_back();
							const uint8_t pos = position(ti);
							emit(reg_insn::abc(reg_op::r_to_bool, pos, v), ip);
							emit(reg_insn::abc(reg_op::r_not_b, pos, pos), ip);
							push_written(vkind::bool_kind);
							last_writer_ = k_invalid_u32;
							return true;
						}
					}
					reg_op op = reg_op::r_halt;
					if (t == token_type::minus && k == vkind::int_kind) { op = reg_op::r_neg_i; }
					else if (t == token_type::minus && k == vkind::float_kind) { op = reg_op::r_neg_f; }
					else if (t == token_type::bang && k == vkind::bool_kind) { op = reg_op::r_not_b; }
					if (op == reg_op::r_halt) {
						if (t != token_type::minus && t != token_type::tilde) { return escape(ip); }
						const bool int_complement = t == token_type::tilde && k == vkind::int_kind;
						if (int_complement) {   // ~x is x ^ -1, the ones a loop constant
							if (const uint8_t ones = kreg_of(vkind::int_kind, -1, k_invalid_u32, ip); ones != k_reg_none) {
								const uint8_t v = read_reg(ti, ip);
								stack_.pop_back();
								emit(reg_insn::abc(reg_op::r_bit_xor_ii, position(ti), v, ones), ip);
								push_written(vkind::int_kind);
								return true;
							}
						}
						// - and ~ over a value of no proven kind: the operator's scalar rows where it stands, and a plain int's complement is a plain int
						flush_all(ip);
						stack_.pop_back();
						emit(reg_insn::abc(reg_op::r_scalar_v, position(ti), k_scalar_unary | 1, static_cast<uint8_t>(ins.a)), ip);
						push_written(int_complement ? vkind::int_kind : vkind::unknown);
						last_writer_ = k_invalid_u32;
						return true;
					}
					const uint8_t v = read_reg(ti, ip);
					stack_.pop_back();
					emit(reg_insn::abc(op, position(ti), v), ip);
					push_written(k);
					return true;
				}
				case opcode::op_incdec: {
					const vkind slot = ins.b != k_invalid_u32 ? kind_of_slot(ins.b) : vkind::unknown;
					if (slot == vkind::bool_kind && assumed(ins.b)) { return drop(ins.b); }
					if (const uint32_t field = ins.b == k_invalid_u32 && !(ins.c & (incdec_flag_global_only | incdec_flag_no_result)) ? this_field(ip) : 0; field && field <= 0x100) {
						flush_all(ip);
						const uint8_t flags = static_cast<uint8_t>(((ins.c & incdec_flag_increment) ? k_step_up : 0) | ((ins.c & incdec_flag_postfix) ? k_step_old : 0));
						emit(reg_insn::abc(reg_op::r_this_step, position(stack_.size()), static_cast<uint8_t>(field - 1), flags), ip);
						push_written(vkind::unknown);
						last_writer_ = k_invalid_u32;
						return true;
					}
					if (slot != vkind::int_kind && ins.b != k_invalid_u32 && ins.b < frame_slots_ && !(ins.c & (incdec_flag_global_only | incdec_flag_no_result))) {
						// a slot that is no proven int (a var's, a float's, one a closure reaches): the step where the slot holds a plain number
						flush_all(ip);
						const uint8_t flags = static_cast<uint8_t>(((ins.c & incdec_flag_increment) ? k_step_up : 0) | ((ins.c & incdec_flag_postfix) ? k_step_old : 0));
						emit(reg_insn::abc(reg_op::r_step_v, position(stack_.size()), static_cast<uint8_t>(ins.b), flags), ip);
						push_written(vkind::unknown);
						last_writer_ = k_invalid_u32;
						return true;
					}
					if (ins.b == k_invalid_u32 && !(ins.c & (incdec_flag_global_only | incdec_flag_no_result))) { return set_name(ip, false); }
					const bool far_int = kind_of_far_slot(ins.b) == vkind::int_kind;
					if ((slot != vkind::int_kind && !far_int) || (ins.c & incdec_flag_global_only)) { return escape(ip); }
					const uint8_t reg = far_int ? position(stack_.size()) : static_cast<uint8_t>(ins.b);
					const int8_t step = (ins.c & incdec_flag_increment) ? 1 : -1;
					bool result = !(ins.c & incdec_flag_no_result);
					if (result && ip + 1 < c_.code.size() && c_.code[ip + 1].op == opcode::op_pop && !targets_[ip + 1]) {
						result = false;
						skip_ip_ = ip + 1;
					}
					if (far_int) {   // on a copy, which stands where the result goes
						const uint8_t stepped = position(stack_.size() + (result && (ins.c & incdec_flag_postfix) ? 1 : 0));
						far_word(reg_op::r_far_get, reg, vkind::int_kind, ins.b, ip);
						emit(reg_insn::abc(reg_op::r_add_ik, stepped, reg, static_cast<uint8_t>(step)), ip);
						far_word(reg_op::r_far_put, stepped, vkind::int_kind, ins.b, ip);
						if (result) { push_written(vkind::int_kind); }
						last_writer_ = k_invalid_u32;
						return true;
					}
					flush_reads_of(reg, ip);
					if (result && (ins.c & incdec_flag_postfix)) {
						emit(reg_insn::abc(reg_op::r_mov_s, position(stack_.size()), reg), ip);
						emit(reg_insn::abc(reg_op::r_add_ik, reg, reg, static_cast<uint8_t>(step)), ip);
						operand e;
						e.kind = vkind::int_kind;
						stack_.push_back(e);
						last_writer_ = k_invalid_u32;
						return true;
					}
					emit(reg_insn::abc(reg_op::r_add_ik, reg, reg, static_cast<uint8_t>(step)), ip);
					if (result) {
						operand e;
						e.at = operand::where::local;
						e.kind = vkind::int_kind;
						e.reg = reg;
						stack_.push_back(e);
					}
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_pop: {
					// a discarded compare still runs when it may call an operator or raise
					if (stack_.back().at == operand::where::compare && stack_.back().operand_kind == vkind::unknown) { materialize(stack_.size() - 1, ip); }
					const operand e = stack_.back();
					if (e.at == operand::where::position && e.kind == vkind::unknown) {
						emit(reg_insn::abc(reg_op::r_load_null, position(stack_.size() - 1)), ip);
					}
					stack_.pop_back();
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_dup: {
					const operand e = stack_.back();
					if (e.at == operand::where::local || e.at == operand::where::imm) {
						stack_.push_back(e);
						return true;
					}
					if (e.kind != vkind::unknown) {
						materialize(stack_.size() - 1, ip);
						emit(reg_insn::abc(reg_op::r_mov_s, position(stack_.size()), position(stack_.size() - 1)), ip);
						push_written(e.kind);
						return true;
					}
					if (const vm_instruction& kept = c_.code[ip + 1]; e.at == operand::where::position && kept.op == opcode::op_call_temp && kept.c == 1 && !kept.b && !targets_[ip + 1] && kept.a < frame_slots_) {
						flush_reads_of(static_cast<uint8_t>(kept.a), ip);
						emit(reg_insn::abc(reg_op::r_mov_v, static_cast<uint8_t>(kept.a), position(stack_.size() - 1), k_mov_keep), ip);
						skip_ip_ = ip + 1;
						last_writer_ = k_invalid_u32;
						return true;
					}
					if (e.at == operand::where::position) {   // a value of no proven kind: its counted copy, as the stack's push of its top
						emit(reg_insn::abc(reg_op::r_mov_v, position(stack_.size()), position(stack_.size() - 1)), ip);
						push_written(vkind::unknown);
						return true;
					}
					return escape(ip);
				}
				case opcode::op_jump: {
					uint32_t to = ins.a;
					if (const uint32_t behind = ends_way_[ip]) {
						for (; to < behind; ++to) { if (to != skip_ip_ && !translate(to)) { return false; } }
						skip_ip_ = k_invalid_u32;
						if (transfers_always(c_.code[to - 1].op)) { return true; }
					} else if (!targets_[to]) {   // over what no way reaches (compute_depths)
						return true;
					}
					flush_all(ip);
					arrive(to);
					fixups_.push_back({ emit(reg_insn::sj(reg_op::r_jmp, 0), ip), to, 0 });
					return true;
				}
				case opcode::op_loop_back:
					flush_all(ip);
					if (ins.a < ip && rotate(ip, ins.a)) { return true; }
					fixups_.push_back({ emit(reg_insn::sj(reg_op::r_loop_jmp, 0), ip), ins.a, 0 });
					return true;
				case opcode::op_parallel_advance:
				case opcode::op_parallel_element: {   // a chunk loop's counter steps in the register it is read from, and the counted form's value may go straight to its variable
					const bool advance = ins.op == opcode::op_parallel_advance;
					if (advance && (stack_.back().at != operand::where::local || stack_.back().kind != vkind::int_kind)) { materialize(stack_.size() - 1, ip); }
					flush_below(stack_.size() - (advance ? 1 : 0), ip);
					const uint8_t at = !advance ? position(stack_.size()) : stack_.back().at == operand::where::local ? stack_.back().reg : position(stack_.size() - 1);
					reg_extended_op x;
					x.subop = reg_ext_op::ext_source_op;
					x.payload = ip;
					out_->extended_ops.push_back(x);
					emit(reg_insn::abx(reg_op::r_extended, at, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
					if (advance) { stack_.back().kind = vkind::int_kind; }
					else { push_written(ins.b ? vkind::int_kind : vkind::unknown); }
					if (!ins.b) { last_writer_ = k_invalid_u32; }
					return true;
				}
				case opcode::op_iter_init:
				case opcode::op_iter_pop: {   // the loop's state made and let go by the source op's own work, on the range at its position
					if (out_->extended_ops.size() >= 0xFFFF || (ins.op == opcode::op_iter_init && stack_.empty())) { return escape(ip); }
					flush_all(ip);
					reg_extended_op x;
					x.subop = ins.op == opcode::op_iter_init ? reg_ext_op::ext_iter_init : reg_ext_op::ext_source_op;
					x.payload = ip;
					if (ins.op == opcode::op_iter_init) {
						x.r0 = position(stack_.size() - 1);
						stack_.pop_back();
					}
					out_->extended_ops.push_back(x);
					emit(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_iter_entry: {   // a binding's half by the source op's own work; where the step bound the name, the op skips its declaration
					if (out_->extended_ops.size() >= 0xFFFF || ip + 2 >= c_.code.size() || targets_[ip + 1] || depth_at_[ip + 2] != depth_at_[ip]) { return escape(ip); }
					flush_all(ip);
					reg_extended_op x;
					x.subop = reg_ext_op::ext_iter_entry;
					x.dst = position(stack_.size());
					x.payload = ip;
					out_->extended_ops.push_back(x);
					emit(reg_insn::abx(reg_op::r_extended, x.dst, static_cast<uint16_t>(out_->extended_ops.size() - 1)), ip);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_iter_next:
					if (ip + 1 >= c_.code.size() || c_.code[ip + 1].op != opcode::op_jump_if_false || targets_[ip + 1]) { return escape(ip); }
					flush_all(ip);
					emit(reg_insn::abc(reg_op::r_iter_step, position(stack_.size())), ip);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				case opcode::op_jump_if_false:
				case opcode::op_jump_if_true:
					return branch(ip, ins.op == opcode::op_jump_if_true);
				case opcode::op_capture_arg:
					if (views_[ip]) { stack_.back().view = ip; return true; }
					if (((ins.c >> 2) & 7u) == capture_form_receiver && ins.a != receiver_view) { return receiver_step(ip); }
					if (!stack_.empty()) { read_as_argument(stack_.back()); }
					if ((ins.c >> capture_place_shift) == 0 && !stack_.empty() && stack_.back().kind != vkind::unknown) {
						return true;   // proven scalar with no reference place: capture_candidate is always false
					}
					if (const uint8_t probed = capture_probe(ins); (probed || (ins.c >> capture_place_shift) == 0) && !stack_.empty() && stack_.size() <= 0xFFu) {
						flush_all(ip);
						const uint8_t form = static_cast<uint8_t>((ins.c & k_capture_kind_mask) | ((ins.c >> capture_place_shift) ? k_capture_place : 0) | probed);
						emit(reg_insn::abc(reg_op::r_capture_arg, position(stack_.size() - 1), form, static_cast<uint8_t>(stack_.size())), ip);
						stack_.back().captured = true;
						last_writer_ = k_invalid_u32;
						return true;
					}
					return escape(ip);
				case opcode::op_probe_callee: {
					const uint32_t site_idx = ins.a;
					const uint32_t argc = ins.b;
					bool pure = true, quiet = (ins.c & probe_flag_quiet) != 0, parks = false;
					const uint32_t call_ip = find_direct_call(ip, site_idx, argc, pure, quiet);
					if (call_ip == k_invalid_u32 || out_->call_sites.size() >= 0xFFFFu) { return escape(ip); }
					// the probe's word: one of the frame's that no probe whose call is still ahead holds; a probe nested past them parks its callee
					uint8_t probe_word = k_reg_probe_words;
					if (!quiet) {
						size_t held = 0;
						while (held < probe_word_until_.size() && probe_word_until_[held] > ip) { ++held; }
						if (held < k_reg_probe_words) {
							if (held == probe_word_until_.size()) { probe_word_until_.push_back(0); }
							probe_word_until_[held] = call_ip;
							probe_word = static_cast<uint8_t>(held);
						} else {
							parks = true;
						}
					}
					const uint16_t cs_idx = static_cast<uint16_t>(out_->call_sites.size());
					const call_site& s = src_->call_sites[site_idx];
					reg_call_site cs;
					cs.callee_reg = probe_word;
					cs.name_id = s.callee.symbol < c_.symbols.size() ? c_.symbols[s.callee.symbol] : 0;
					cs.node_index = s.call_node;
					cs.argc = static_cast<uint8_t>(argc);
					cs.flags = quiet ? k_rcall_none : k_rcall_probed;
					if (parks) { cs.flags |= k_rcall_parks; }
					if (c_.code[call_ip].c != 0) { cs.flags |= k_rcall_tail; }
					reg_call_runtime rt;
					rt.probe_ip = ip;
					rt.call_ip = call_ip;
					rt.site_idx = site_idx;
					rt.probe_pc = static_cast<uint32_t>(out_->code.size());
					out_->call_sites.push_back(cs);
					out_->call_runtime.push_back(rt);
					paired_cs_[call_ip] = static_cast<int32_t>(cs_idx);
					if (!pure && inliner_ && !parks && try_inline_probed_call(ip, call_ip, cs_idx, argc)) { return true; }
					if (!quiet) { emit(reg_insn::abx(reg_op::r_probe_callee, k_reg_none, cs_idx), ip); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_call_from_scratch: {
					const int32_t paired = paired_cs_[ip];
					if (paired < 0) { return escape(ip); }
					const uint16_t cs_idx = static_cast<uint16_t>(paired);
					const uint32_t argc = ins.a;
					for (size_t k = stack_.size() - argc; k < stack_.size(); ++k) { read_as_argument(stack_[k]); }
					if (inliner_ && !(out_->call_sites[cs_idx].flags & k_rcall_parks) && try_inline_call(ip, cs_idx, argc, false)) {
						return true;
					}
					keep_receivers(ip);
					flush_arguments(ip, cs_idx, argc);
					const uint8_t arg_base = position(stack_.size() - argc);
					stack_.resize(stack_.size() - argc);
					uint8_t ret_dst = arg_base;
					uint8_t post_op = 0;
					if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
						const vm_instruction& nxt = c_.code[ip + 1];
						if (nxt.op == opcode::op_pop) {
							ret_dst = k_reg_none;
							post_op = 1;
							skip_ip_ = ip + 1;
						} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_) {
							ret_dst = static_cast<uint8_t>(nxt.a);
							post_op = 2;
							skip_ip_ = ip + 1;
						}
					}
					reg_call_site& cs = out_->call_sites[cs_idx];
					reg_call_runtime& rt = out_->call_runtime[cs_idx];
					const vkind result = predicted_result(ip, post_op);
					cs.arg_base = arg_base;
					cs.ret_land = static_cast<uint16_t>(ret_dst | typeid_of(result) << 8);
					if (post_op == 1) { cs.flags |= k_rcall_discard; }
					rt.post_op = post_op;
					rt.call_pc = static_cast<uint32_t>(out_->code.size());
					emit(reg_insn::abx(reg_op::r_call_direct, arg_base, cs_idx), ip);
					if (post_op == 0) { push_result(ip, ret_dst, result); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_probe_member: {
					if (ins.b != 0) { return escape(ip); }
					const uint32_t site_idx = ins.a;
					const uint32_t call_ip = find_method_call(ip, site_idx);
					if (call_ip == k_invalid_u32 || out_->call_sites.size() >= 0xFFFFu) { return escape(ip); }
					const bool builtin = c_.code[call_ip].op == opcode::op_call_builtin;
					const uint32_t rule = c_.code[call_ip].c & 15u;
					if ((ins.c & 1u) != 0 && builtin && rule >= 1 && rule <= 3) { return true; }   // the receiver holds that kind: nothing to probe
					bool quiet = (ins.c & probe_flag_quiet) != 0 && stack_.back().at == operand::where::local && !stack_.back().through && c_.code[ip - 1].op == opcode::op_load;
					for (uint32_t k = ip + 1; quiet && k < call_ip; ++k) { quiet = !getter_may_answer(k); }
					if (quiet) {
						out_->late_loads.push_back({ ip - 1, call_ip });   // the call reads the slot and finds the method; an argument that raises asks both first
						if (!builtin) {   // an element among the arguments is read as the site's callee takes it
							paired_cs_[call_ip] = method_row(call_ip, c_.code[call_ip].a);
							out_->call_sites.back().callee_reg = stack_.back().reg;
						}
						return true;
					}
					const bool may_take = !(ins.c & probe_flag_quiet) && rule >= 4 && rule <= 6;   // a receiver of any kind may be an object whose field holds the function, which takes this position
					if (!builtin || may_take || fetch_pending(stack_.back())) { materialize(stack_.size() - 1, ip); }
					const uint8_t recv_reg = read_reg(stack_.size() - 1, ip);
					const uint16_t cs_idx = static_cast<uint16_t>(out_->call_sites.size());
					const call_site& s = src_->call_sites[site_idx];
					const auto* member = static_cast<const member_expr*>(c_.nodes[s.member_node].get());
					reg_call_site cs;
					cs.name_id = member->member_id;
					cs.node_index = s.call_node;
					cs.argc = static_cast<uint8_t>(c_.code[call_ip].a);
					cs.recv_reg = recv_reg;
					cs.flags = k_rcall_probed;
					reg_call_runtime rt;
					rt.probe_ip = ip;
					rt.call_ip = call_ip;
					rt.site_idx = site_idx;
					if (builtin) { rt.builtin_probe_kinds = static_cast<uint8_t>((s.bi_string != 0xFFFFu ? 1u : 0u) | (s.bi_array != 0xFFFFu ? 2u : 0u) | (s.bi_map != 0xFFFFu ? 4u : 0u)); }
					out_->call_sites.push_back(cs);
					out_->call_runtime.push_back(rt);
					paired_cs_[call_ip] = static_cast<int32_t>(cs_idx);
					emit(reg_insn::abx(reg_op::r_probe_callee, recv_reg, cs_idx), ip);
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_new: {
					const uint32_t argc = ins.b;
					if (argc > 16 || stack_.size() < argc || construction_site(ip) < 0) { return escape(ip); }
					flush_all(ip);
					const uint8_t arg_base = position(stack_.size() - argc);
					stack_.resize(stack_.size() - argc);
					uint8_t ret_dst = arg_base;
					uint8_t post_op = 0;
					if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
						const vm_instruction& nxt = c_.code[ip + 1];
						if (nxt.op == opcode::op_pop) {
							ret_dst = k_reg_none;
							post_op = 1;
							skip_ip_ = ip + 1;
						} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_) {
							ret_dst = static_cast<uint8_t>(nxt.a);
							post_op = 2;
							skip_ip_ = ip + 1;
						}
					}
					const uint16_t ct_idx = static_cast<uint16_t>(construction_site(ip));
					reg_ctor_site& cs = out_->ctor_sites[ct_idx];
					cs.node_index = ins.a;
					cs.argc = static_cast<uint8_t>(argc);
					cs.ret_dst = ret_dst;
					if (post_op == 1) { cs.flags |= k_rcall_discard; }
					reg_ctor_runtime& rt = out_->ctor_runtime[ct_idx];
					rt.source_ip = ip;
					rt.site_idx = ins.c ? (ins.c - 1) : k_invalid_u32;
					rt.post_op = post_op;
					emit(reg_insn::abx(reg_op::r_construct, arg_base, ct_idx), ip);
					if (post_op == 0) { stack_.push_back(operand{}); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_call: {
					const uint32_t argc = ins.a;
					const uint32_t site_idx = ins.b;
					if (argc > 16 || site_idx >= src_->call_sites.size() || out_->call_sites.size() >= 0xFFFFu || stack_.size() < argc + 1) {
						return escape(ip);
					}
					flush_all(ip);
					const uint8_t callee_reg = position(stack_.size() - 1 - argc);
					const uint8_t arg_base = static_cast<uint8_t>(callee_reg + 1);
					stack_.resize(stack_.size() - (argc + 1));
					uint8_t ret_dst = callee_reg;
					uint8_t post_op = 0;
					if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
						const vm_instruction& nxt = c_.code[ip + 1];
						if (nxt.op == opcode::op_pop) {
							ret_dst = k_reg_none;
							post_op = 1;
							skip_ip_ = ip + 1;
						} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_) {
							ret_dst = static_cast<uint8_t>(nxt.a);
							post_op = 2;
							skip_ip_ = ip + 1;
						}
					}
					const uint16_t cs_idx = static_cast<uint16_t>(out_->call_sites.size());
					reg_call_site cs;
					cs.node_index = src_->call_sites[site_idx].call_node;
					cs.argc = static_cast<uint8_t>(argc);
					const vkind result = predicted_result(ip, post_op);
					cs.recv_reg = callee_reg;
					cs.arg_base = arg_base;
					cs.ret_land = static_cast<uint16_t>(ret_dst | typeid_of(result) << 8);
					if (post_op == 1) { cs.flags |= k_rcall_discard; }
					reg_call_runtime rt;
					rt.call_ip = ip;
					rt.site_idx = site_idx;
					rt.post_op = post_op;
					out_->call_sites.push_back(cs);
					out_->call_runtime.push_back(rt);
					emit(reg_insn::abx(reg_op::r_call_val, arg_base, cs_idx), ip);
					if (post_op == 0) { push_result(ip, ret_dst, result); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_call_temp: {
					if (ins.a >= frame_slots_ || ins.c == 2) { return escape(ip); }
					const uint8_t slot = static_cast<uint8_t>(ins.a);
					const size_t ti = stack_.size() - 1;
					const operand e = stack_[ti];
					flush_reads_of(slot, ip);
					if (e.kind != vkind::unknown) {   // a proven scalar: its two words, over whatever the temp still holds
						const uint8_t src = read_reg(ti, ip);
						stack_.pop_back();
						emit(reg_insn::abc(reg_op::r_mov_t, slot, src), ip);
					} else if (e.at == operand::where::position) {
						stack_.pop_back();
						emit(reg_insn::abc(reg_op::r_mov_v, slot, position(ti), k_mov_steal), ip);
					} else {
						const uint8_t src = read_reg(ti, ip);
						stack_.pop_back();
						emit(reg_insn::abc(reg_op::r_mov_v, slot, src, src >= operand_base_ ? k_mov_steal : 0), ip);
					}
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_call_method: {
					const uint32_t argc = ins.a;
					const uint32_t site_idx = ins.b;
					if (argc > 16 || site_idx >= src_->call_sites.size()) { return escape(ip); }
					const call_site& s = src_->call_sites[site_idx];
					const auto* member = static_cast<const member_expr*>(c_.nodes[s.member_node].get());
					if (!member || member->null_safe || (member->object && member->object->get_type() == node_type::super_expr)) {
						return escape(ip);
					}
					if (paired_cs_[ip] < 0 && out_->call_sites.size() >= 0xFFFFu) { return escape(ip); }
					return method_call(ip, method_row(ip, argc), argc);
				}
				case opcode::op_class_operator: {   // the left operand's operator method over the others
					const bool passes_store = behind_compound(ip) != k_invalid_u32;
					if (ins.a > 16) { return escape(ip); }
					if (paired_cs_[ip] < 0 && out_->call_sites.size() >= 0xFFFFu) { return passes_store ? fail("a compound past the last call site") : escape(ip); }
					if (passes_store && stack_.size() > 2) { flush_all(ip); }
					return method_call(ip, method_row(ip, ins.a), ins.a);
				}
				case opcode::op_call_builtin: {
					const uint32_t argc = ins.a;
					const uint32_t site_idx = ins.b;
					const uint32_t rule = ins.c & 15u;
					uint32_t iop = ins.c >> 4;
					if (argc > 16 || site_idx >= src_->call_sites.size()) { return escape(ip); }
					const call_site& s = src_->call_sites[site_idx];
					const auto* member = s.member_node < c_.nodes.size() ? static_cast<const member_expr*>(c_.nodes[s.member_node].get()) : nullptr;
					if (!member) { return escape(ip); }
					if (iop == 0 && argc == 0 && (rule == 2 || rule == 4 || rule == 5) && s.bi_array != 0xFFFFu) {
						if (member->member == "back") { iop = 15; }
						else if (member->member == "front") { iop = 16; }
						else if (member->member == "clear") { iop = 17; }
					}
					if (iop == 0 && argc == 2 && rule == 2 && member->member == "insert") { iop = 18; }
					if (out_->builtin_sites.size() >= 0xFFFFu) { return escape(ip); }
					const size_t recv_idx = stack_.size() - 1 - argc;
					const bool may_be_object = rule >= 4 && rule <= 6, open = may_be_object && (paired_cs_[ip] >= 0 || out_->call_sites.size() < 0xFFFFu);
					const bool sized = (iop == 1 || iop == 2) && (ip + 1 >= c_.code.size() || targets_[ip + 1] || c_.code[ip + 1].op != opcode::op_pop);   // the answer lands at the receiver's own position
					for (size_t i = 0; i < recv_idx; ++i) {   // a count runs no script but in an object's own method, whose twin writes the lazy ones: a number stays in its local
						const operand& e = stack_[i];
						if (!sized || may_be_object != open || e.at != operand::where::local || e.through || e.kind == vkind::unknown) { materialize(i, ip); }
					}
					const uint8_t arg_reg = argc == 0 ? uint8_t{0} : argc == 1 ? read_reg(recv_idx + 1, ip) : position(recv_idx + 1);
					for (size_t i = recv_idx + 1; argc > 1 && i < stack_.size(); ++i) { materialize(i, ip); }
					const operand recv = stack_[recv_idx];
					if ((rule == 1 || rule == 5 || sized) && recv.fetched != k_invalid_u32 && out_->code[recv.fetched].op() == reg_op::r_arr_get_v && receiver_stays(recv.fetched, ip)) {
						element_goes_to(recv.fetched, sized ? k_element_text | k_element_containers : k_element_text);
					}
					if (sized) {
						if (!fetch_pending(recv) && recv.at != operand::where::local) { materialize(recv_idx, ip); }
						const uint8_t from = recv.at == operand::where::name ? k_size_name : recv.at == operand::where::field ? k_size_field : recv.at != operand::where::local ? k_size_position : recv.through ? k_size_reference : k_size_slot;
						emit(reg_insn::abc(reg_op::r_size, position(recv_idx), from == k_size_name || from == k_size_position ? uint8_t{0} : recv.reg, static_cast<uint8_t>(from | (iop == 2 ? k_size_empty : 0))), ip);
					}
					const size_t fetch = out_->code.size();
					if (fetch_pending(recv)) { materialize(recv_idx, ip); }   // read_reg hands a slot read through its reference on as it is
					const uint8_t recv_reg = read_reg(recv_idx, ip);
					if (fetch_pending(recv) && recv.at != operand::where::name && !sized) {
						out_->code[fetch] = reg_insn::abc(reg_op::r_recv, recv_reg, recv.reg, recv.at == operand::where::field ? k_recv_field : uint8_t{0});
					}
					std::vector<operand> operands = open ? stack_ : std::vector<operand>{};
					stack_.resize(recv_idx);
					uint8_t ret_dst = position(recv_idx);
					uint8_t post_op = 0;
					if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
						const vm_instruction& nxt = c_.code[ip + 1];
						if (nxt.op == opcode::op_pop) {
							ret_dst = k_reg_none;
							post_op = 1;
							skip_ip_ = ip + 1;
						} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_ && !sized) {
							ret_dst = static_cast<uint8_t>(nxt.a);
							post_op = 2;
							skip_ip_ = ip + 1;
						}
					}
					uint8_t valid_kinds = 0;
					if (rule == 1 || (rule == 5 && s.bi_string != 0xFFFFu)) { valid_kinds |= 1u; }
					if (rule == 2 || ((rule == 4 || rule == 5) && s.bi_array != 0xFFFFu)) { valid_kinds |= 2u; }
					if (rule == 3 || rule == 7 || ((rule == 4 || rule == 5) && s.bi_map != 0xFFFFu)) { valid_kinds |= 4u; }
					// the forms the loop runs in place land what they find, untested: a push nothing, a size an int and an empty a bool (no other
					// prediction is kept for them), a back or a pop its array's int or float, which the site takes only where it predicts that
					// kind or none
					vkind result = predicted_result(ip, post_op);
					if (iop == 14 || iop == 18 || (iop == 1 && result != vkind::int_kind) || (iop == 2 && result != vkind::bool_kind)) { result = vkind::unknown; }
					if (result == vkind::unknown || result == vkind::int_kind || result == vkind::enum_kind) { valid_kinds |= k_builtin_lands_int; }
					if (result == vkind::unknown || result == vkind::float_kind) { valid_kinds |= k_builtin_lands_float; }
					const uint16_t bs_idx = static_cast<uint16_t>(out_->builtin_sites.size());
					reg_builtin_site bs;
					bs.method_id = member->member_id;
					bs.node_index = s.call_node;
					bs.recv_reg = recv_reg;
					bs.argc = static_cast<uint8_t>(argc);
					bs.ret_dst = ret_dst;
					bs.expected_scalar_typeid = typeid_of(result);
					bs.takes_handle = takes_handle(ip + 1);
					reg_builtin_runtime brt;
					brt.source_ip = ip;
					brt.site_idx = site_idx;
					brt.inline_op = static_cast<uint8_t>(iop);
					brt.receiver_rule = static_cast<uint8_t>(rule);
					brt.valid_kinds = valid_kinds;
					brt.post_op = post_op;
					brt.recv_depth = static_cast<uint8_t>(recv_idx);
					brt.method = rule == 1 ? s.bi_string : rule == 2 ? s.bi_array : s.bi_map;
					out_->builtin_sites.push_back(bs);
					out_->builtin_runtime.push_back(brt);
					emit(reg_insn::abx(reg_op::r_call_builtin, arg_reg, bs_idx), ip);
					if (open) {
						twin_note tn;
						tn.builtin_idx = bs_idx;
						tn.cs_idx = method_row(ip, argc);
						tn.ip = ip;
						tn.join_pc = static_cast<uint32_t>(out_->code.size());
						tn.arg_base = method_lands(tn.cs_idx, position(recv_idx), ret_dst, post_op, result);
						tn.is_method = true;
						tn.twin_stack = std::move(operands);
						twins_.push_back(std::move(tn));
					}
					if (post_op == 0) { push_result(ip, ret_dst, result); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				case opcode::op_return: {
					if (ins.a == 0) {
						flush_all(ip);
						emit_leave(ip);
						emit(reg_insn::abc(reg_op::r_ret_void, 0), ip);
						return true;
					}
					const size_t ti = stack_.size() - 1;
					flush_all(ip);
					emit_leave(ip);
					emit(reg_insn::abc(reg_op::r_ret_v, position(ti), static_cast<uint8_t>(ins.b)), ip);
					stack_.pop_back();
					return true;
				}
				case opcode::op_return_convert: {
					// RETURN_CONVERT, RETURN: RET_S for a proven scalar (read where it is), RET_V with C=1 for any other value.
					const bool returns_next = ip + 1 < c_.code.size() && c_.code[ip + 1].op == opcode::op_return && c_.code[ip + 1].a != 0 && !targets_[ip + 1];
					if (!returns_next) { return escape(ip); }
					const size_t ti = stack_.size() - 1;
					if (stack_[ti].kind != vkind::unknown && stack_[ti].kind != vkind::enum_kind) {   // an enum's value returns under its declared type's own test (RET_V)
						const uint8_t rk = static_cast<uint8_t>(stack_[ti].kind);
						const uint8_t v = read_reg(ti, ip);
						stack_.pop_back();
						flush_all(ip);
						for (uint32_t n = ins.a; n-- > 0;) {   // the number needs its temporaries no more: ended here, the frame leaves by its plain exit
							if (const uint32_t slot = c_.first_kept_slot + n - far_; slot < raw_.size() && raw_[slot] == reg_slot_kind::managed) { emit(reg_insn::abc(reg_op::r_kill_regs, static_cast<uint8_t>(slot), 1), ip); }
						}
						emit_leave(ip);
						emit(reg_insn::abc(reg_op::r_ret_s, v, rk), ip);
						skip_ip_ = ip + 1;
						return true;
					}
					flush_all(ip);
					emit_leave(ip);
					emit(reg_insn::abc(reg_op::r_ret_v, position(ti), static_cast<uint8_t>(c_.code[ip + 1].b), 1), ip);
					stack_.pop_back();
					skip_ip_ = ip + 1;
					return true;
				}
				case opcode::op_halt:
					emit_leave(ip);
					emit(reg_insn::abc(reg_op::r_halt, 0), ip);
					return true;
				case opcode::op_closure: {
					if (ins.a < c_.closure_protos.size() && ins.a <= 0xFFFFu) {
						const closure_proto& proto = c_.closure_protos[ins.a];
						bool has_init = false;
						for (const auto& cap : proto.captures) {
							if (cap.init) { has_init = true; break; }
						}
						if (!has_init) {
							flush_all(ip);
							const uint8_t dst = position(stack_.size());
							emit(reg_insn::abx(reg_op::r_closure, dst, static_cast<uint16_t>(ins.a)), ip);
							push_written(vkind::unknown);
							last_writer_ = k_invalid_u32;
							return true;
						}
					}
					return escape(ip);
				}
				case opcode::op_yield: {
					flush_all(ip);
					const uint8_t depth = static_cast<uint8_t>(stack_.size());
					if (ins.a) { stack_.pop_back(); }
					emit(reg_insn::abc(reg_op::r_yield, depth), ip);
					push_written(vkind::unknown);   // the value the resume leaves
					last_writer_ = k_invalid_u32;
					return true;
				}
				default:
					return escape(ip);
				}
			}

			// A math:: call. Operands of proven kinds take the typed words, whose result is of the kind the kernel's rule gives those operands
			// (the checker's prediction is not asked); any others stand at their positions for SCALAR_V, whose result is of no known kind
			bool math(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				const uint32_t argc = ins.b;
				if (ins.a >= static_cast<uint32_t>(detail::math_fn::count) || argc > 8 || argc > stack_.size()) { return escape(ip); }
				const detail::math_fn fn = static_cast<detail::math_fn>(ins.a);
				const size_t first = stack_.size() - argc;
				const uint8_t row = static_cast<uint8_t>(ins.a);
				auto number = [](vkind k) { return k == vkind::int_kind || k == vkind::float_kind; };
				const vkind ak = argc != 0 ? stack_[first].kind : vkind::unknown;   // a constructor with no arguments has no operand
				if (argc == 1 && number(ak)) {
					if (fn == detail::math_fn::sign_) {
						const uint8_t v = read_float(first, ip);
						note_exit(emit(reg_insn::abc(reg_op::r_to_int, position(first), v, k_int_sign), ip), ip);
						stack_.pop_back();
						push_written(vkind::int_kind);
						return true;
					}
					const bool truncates = fn == detail::math_fn::itrunc || fn == detail::math_fn::ifloor;
					if (truncates && ak == vkind::int_kind) { return true; }   // an int is its own truncation
					if (truncates || (fn == detail::math_fn::abs_ && ak == vkind::int_kind)) {
						// a float with no int, INT64_MIN's abs: the word's exit, and the general form raises with the operand at its position
						const uint8_t v = read_reg(first, ip);
						const uint32_t pc = emit(reg_insn::abc(reg_op::r_to_int, position(first), v, ak == vkind::int_kind ? k_int_abs : fn == detail::math_fn::ifloor ? k_int_floor : 0), ip);
						note_exit(pc, ip);
						stack_.pop_back();
						push_written(vkind::int_kind);
						return true;
					}
					if (detail::float_unary_row(fn)) {
						const bool narrows_int = fn == detail::math_fn::f32_ && ak == vkind::int_kind;   // in one rounding, never through the double
						const uint8_t v = narrows_int ? read_reg(first, ip) : read_float(first, ip);
						stack_.pop_back();
						emit(fn == detail::math_fn::f32_ && !narrows_int ? reg_insn::abc(reg_op::r_narrow_f, position(first), v) : reg_insn::abc(reg_op::r_math_f, position(first), v, narrows_int ? k_math_f_of_int : row), ip);
						push_written(vkind::float_kind);
						return true;
					}
				}
				if (argc >= 2 && (argc == 2 ? detail::math_scalar_pair(fn) : detail::math_scalar_many(fn)) && detail::math_arity_accepts(fn, argc) &&
				    std::all_of(stack_.begin() + first, stack_.end(), [&](const operand& e) { return number(e.kind) || picked(e); })) {
					const auto count = std::count_if(stack_.begin() + first, stack_.end(), [](const operand& e) { return e.kind == vkind::int_kind; });
					const bool open = std::any_of(stack_.begin() + first, stack_.end(), [&](const operand& e) { return !number(e.kind); });
					const bool picks = detail::math_picks(fn);
					// min, max and clamp keep the picked operand's kind, so a mixed call's result is of no one kind, but where a float takes it; the wrap family is the ints' alone
					const bool ints = !open && (wraps(fn) || picks) && count == static_cast<std::ptrdiff_t>(argc);
					const bool kept = picks && !ints && (open || (count != 0 && !float_picks_[ip]));
					if (kept || ints || (!open && !wraps(fn))) {
						uint8_t at[detail::k_math_operands] = {};
						for (size_t i = 0; i < argc; ++i) {
							if (kept && stack_[first + i].pick != k_invalid_u32) { picks_of_picks_.push_back({ stack_[first + i].pick, ip }); }
							const uint8_t from = kept || ints ? read_reg(first + i, ip) : read_float(first + i, ip), own = position(first + i);
							at[i] = argc > 3 && i >= 2 ? own : from;   // a fourth and a fifth stand behind the third
							if (at[i] != from) { emit(reg_insn::abc(reg_op::r_mov_s, own, from), ip); }
						}
						stack_.resize(first);
						emit(reg_insn::abc(reg_op::r_math_many, position(first), at[0], at[1]), ip);
						const uint32_t formula = fn == detail::math_fn::mix_ ? static_cast<uint32_t>(detail::math_fn::lerp_) : row;   // one formula
						emit_operand_word(reg_insn::word(at[argc == 2 ? 1 : 2] | formula << k_many_fn_shift | (ints ? 0u : kept ? k_many_kept : k_many_floats | (picks || formula == static_cast<uint32_t>(detail::math_fn::lerp_) ? k_many_quick : 0u)) | static_cast<uint32_t>(argc) << k_many_count_shift), ip);
						push_written(kept ? vkind::unknown : ints ? vkind::int_kind : vkind::float_kind);
						if (kept) { stack_.back().pick = ip; stack_.back().pick_exits = exits_.size(); }
						return true;
					}
				}
				if (const script_value_type makes = detail::vec_constructor_kind(fn); detail::math::is_vec_type(makes) && (argc == detail::math::dims(makes) || (argc == 3 && detail::math::is_color(makes))) &&
				    std::all_of(stack_.begin() + first, stack_.end(), [&](const operand& e) { return e.kind == vkind::int_kind || (e.kind == vkind::float_kind && !detail::math::integral(makes)); })) {
					uint32_t registers = 0;
					const bool plain = std::none_of(stack_.begin() + first, stack_.end(), [](const operand& e) { return e.captured; });
					const bool floats = plain && std::all_of(stack_.begin() + first, stack_.end(), [](const operand& e) { return e.kind == vkind::float_kind; });
					const uint8_t known = !plain ? uint8_t{0} : c_.code[ip].c ? k_make_own : floats ? k_make_floats : uint8_t{0};
					for (uint32_t i = 0; i < argc; ++i) { registers |= static_cast<uint32_t>(read_reg(first + i, ip)) << 8 * i; }
					put_components(ip, first, makes, registers, floats);
					const uint32_t pc = emit(reg_insn::abc(reg_op::r_vec_make, position(first), script_value::math_index_of(makes), static_cast<uint8_t>(argc | known)), ip);
					if (!known) { note_exit(pc, ip); }
					emit_operand_word(reg_insn::word(registers), ip);
					stack_.resize(first);
					push_written(vkind::unknown);
					if (known && argc == detail::math::dims(makes)) { stack_.back().made = pc; }
					last_writer_ = k_invalid_u32;
					return true;
				}
				flush_all(ip);   // the source op may run a getter behind a reference, and the general form may take the frame from there
				stack_.resize(first);
				emit(reg_insn::abc(reg_op::r_scalar_v, position(first), static_cast<uint8_t>(k_scalar_math | argc), row), ip);
				push_written(vkind::unknown);
				last_writer_ = k_invalid_u32;
				return true;
			}

			// cast<int>, cast<float> or cast<bool> of a value to the engine's own type (the casts exec_cast_temp converts in place): a proven float
			// truncates and a proven int widens as typed words, an operand of the target's kind is its own cast, and any other operand stands at
			// its position for SCALAR_V. dynamic_cast<T>(e) has a word of its own
			bool cast(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				if (const auto* cast = static_cast<const cast_expr*>(c_.nodes[ins.a].get()); ins.b == 0 && !stack_.empty() && cast->dynamic && !cast->by_reference && !cast->implicit_ref &&
				    !cast->binding_ref && !cast->type_value && cast->return_of.empty() && cast->target && cast->target->base_type == script_value_type::jai_shared_ptr_type &&
				    ins.a <= 0xFFFFu) {
					// dynamic_cast<T>(e): the word names the cast, and keeps nothing of the classes it meets
					flush_all(ip);
					const size_t ti = stack_.size() - 1;
					stack_.pop_back();
					emit(reg_insn::abx(reg_op::r_dyn_cast, position(ti), static_cast<uint16_t>(ins.a)), ip);
					push_written(vkind::unknown);
					last_writer_ = k_invalid_u32;
					return true;
				}
				const cast_expr* expr = ins.b == 0 && !stack_.empty() ? detail::transient_read_marker::number_cast(static_cast<const expression*>(c_.nodes[ins.a].get())) : nullptr;
				const type_info* target = expr ? expr->target.get() : nullptr;
				const vkind to = !target ? vkind::unknown : target == scalars_.int_type ? vkind::int_kind : target == scalars_.float_type ? vkind::float_kind :
				                 target == scalars_.bool_type ? vkind::bool_kind : vkind::unknown;
				if (to == vkind::unknown) { return escape(ip); }
				const size_t ti = stack_.size() - 1;
				if ((to == vkind::int_kind || to == vkind::float_kind) && promotes(stack_[ti])) { promote_chars(ti, 1, ip); }
				const vkind from = stack_[ti].kind;
				if (from == to) { return true; }
				if (from == vkind::float_kind && to == vkind::int_kind) {   // a float no int holds: the word's exit, and the general form raises
					const uint8_t v = read_reg(ti, ip);
					const uint32_t pc = emit(reg_insn::abc(reg_op::r_to_int, position(ti), v), ip);
					note_exit(pc, ip);
					stack_.pop_back();
					push_written(vkind::int_kind);
					return true;
				}
				if (from == vkind::int_kind && to == vkind::float_kind) {
					const uint8_t v = read_reg(ti, ip);
					stack_.pop_back();
					emit(reg_insn::abc(reg_op::r_i2f, position(ti), v), ip);
					push_written(vkind::float_kind);
					return true;
				}
				flush_all(ip);   // the general cast may run a conversion, and the general form may take the frame from there
				stack_.pop_back();
				emit(reg_insn::abc(reg_op::r_scalar_v, position(ti), k_scalar_cast | 1, typeid_of(to)), ip);
				push_written(vkind::unknown);
				last_writer_ = k_invalid_u32;
				return true;
			}

			// The call of the method the site names on the receiver under its arguments: the leaf's words, or the call's
			// The row of the method call at ip: its probe's, where one stands ahead of the arguments
			uint16_t method_row(uint32_t ip, uint32_t argc) {
				if (paired_cs_[ip] >= 0) { return static_cast<uint16_t>(paired_cs_[ip]); }
				const call_site& s = src_->call_sites[c_.code[ip].b];
				reg_call_site cs;
				cs.name_id = static_cast<const member_expr*>(c_.nodes[s.member_node].get())->member_id;
				cs.node_index = s.call_node;
				cs.argc = static_cast<uint8_t>(argc);
				reg_call_runtime rt;
				rt.call_ip = ip;
				rt.site_idx = c_.code[ip].b;
				out_->call_sites.push_back(cs);
				out_->call_runtime.push_back(rt);
				return static_cast<uint16_t>(out_->call_sites.size() - 1);
			}
			// Where that call finds its operands and leaves its result; its first argument's position
			uint8_t method_lands(uint16_t cs_idx, uint8_t recv_reg, uint8_t ret_dst, uint8_t post_op, vkind result) {
				reg_call_site& cs = out_->call_sites[cs_idx];
				cs.recv_reg = recv_reg;
				cs.arg_base = static_cast<uint8_t>(recv_reg + 1);
				cs.ret_land = static_cast<uint16_t>(ret_dst | typeid_of(result) << 8);
				if (post_op == 1) { cs.flags |= k_rcall_discard; }
				out_->call_runtime[cs_idx].post_op = post_op;
				return cs.arg_base;
			}
			bool method_call(uint32_t ip, uint16_t cs_idx, uint32_t argc) {
				if (const uint32_t read = stack_[stack_.size() - 1 - argc].fetched; read != k_invalid_u32 && out_->code[read].op() == reg_op::r_arr_get_v && receiver_stays(read, ip)) {
					element_goes_to(read, static_cast<uint32_t>(cs_idx) << 8 | k_element_receiver);
				}
				for (size_t k = stack_.size() - argc; k < stack_.size(); ++k) { read_as_argument(stack_[k]); }
				if (inliner_ && try_inline_call(ip, cs_idx, argc, true)) {
					return true;
				}
				keep_receivers(ip);
				flush_arguments(ip, cs_idx, argc);
				const uint8_t recv_reg = position(stack_.size() - 1 - argc);
				stack_.resize(stack_.size() - (argc + 1));
				uint8_t ret_dst = recv_reg;
				uint8_t post_op = 0;
				if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
					const vm_instruction& nxt = c_.code[ip + 1];
					if (nxt.op == opcode::op_pop) {
						ret_dst = k_reg_none;
						post_op = 1;
						skip_ip_ = ip + 1;
					} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_) {
						ret_dst = static_cast<uint8_t>(nxt.a);
						post_op = 2;
						skip_ip_ = ip + 1;
					}
				}
				const vkind result = predicted_result(ip, post_op);
				emit(reg_insn::abx(reg_op::r_call_method, method_lands(cs_idx, recv_reg, ret_dst, post_op, result), cs_idx), ip);
				if (post_op == 0) { push_result(ip, ret_dst, result); }
				last_writer_ = k_invalid_u32;
				return true;
			}

			// the class whose static fields stand ahead of the environment for the bare name an instruction holds: a static method's, or an instance
			// method's whose class has a static of the name; null: neither
			class_definition* statics_ahead(uint32_t ip) const {
				if (c_.statics.cls) { return c_.statics.cls; }
				return ip < c_.this_global_ips.size() && (c_.this_global_ips[ip] & chunk::k_names_static) ? const_cast<class_definition*>(c_.member_class) : nullptr;
			}

			// g, C::n, ns::n: the variable's value where its name row finds it, or the fetch the subscript or the builtin call after it makes there
			bool read_name(uint32_t ip, uint32_t symbol, const member_expr* qualified) {
				reg_name_row row;
				row.symbol_id = c_.symbols[symbol];
				row.node_index = ip;
				row.statics = qualified ? nullptr : statics_ahead(ip);
				row.qualified = qualified;
				row.expected_scalar_typeid = typeid_of(guarded_kind(ip));
				out_->name_rows.push_back(row);
				if (!row.expected_scalar_typeid && (read_late_[ip] || path_follows(ip))) {
					operand e;
					e.at = operand::where::name;
					e.imm = static_cast<int64_t>(out_->name_rows.size() - 1);
					e.ip = ip;
					stack_.push_back(e);
					return true;
				}
				const uint32_t pc = emit(reg_insn::abx(reg_op::r_get_name, position(stack_.size()), static_cast<uint16_t>(out_->name_rows.size() - 1)), ip);
				push_written(guarded_kind(ip));
				stack_.back().fetched = pc;
				if (row.expected_scalar_typeid) { note_exit(pc, ip + 1); }
				else { stack_.back().maybe = predicted_code(ip); }
				return true;
			}

			// the write at ip names its variable by a row: not a member's name, nor one the frame's layout says nothing of
			bool names_row(uint32_t ip, uint32_t symbol) const {
				return symbol < c_.symbols.size() && (!c_.member_class || statics_ahead(ip) || (ip < c_.this_global_ips.size() && c_.this_global_ips[ip] == symbol + 1));
			}

			// g = v, g op= v, ++g on a variable no slot of the frame holds, C::n and ns::n among them: the source op on the cell its name row finds
			bool set_name(uint32_t ip, bool takes_value) {
				const vm_instruction& ins = c_.code[ip];
				const bool qualified = ins.op == opcode::op_set_static || ins.op == opcode::op_member_compound;
				const uint32_t symbol = qualified ? ins.b - 1 : ins.a;
				if (qualified ? symbol >= c_.symbols.size() : !names_row(ip, symbol)) { return escape(ip); }
				flush_all(ip);
				if (takes_value) { stack_.pop_back(); }
				reg_name_row row;
				row.symbol_id = c_.symbols[symbol];
				row.node_index = ip;
				if (ins.op == opcode::op_store || ins.op == opcode::op_set_static) { row.expected_scalar_typeid = k_write_store; }
				else if (qualified && (ins.c & compound_flag_incdec)) { row.expected_scalar_typeid = static_cast<uint8_t>(k_write_step | ((ins.c & compound_flag_old_result) ? incdec_flag_postfix : 0) | ((ins.c & compound_kind_mask) == compound_plus ? incdec_flag_increment : 0)); }
				else if (ins.op == opcode::op_incdec) { row.expected_scalar_typeid = static_cast<uint8_t>(k_write_step | (ins.c & (incdec_flag_postfix | incdec_flag_increment))); }
				else if (const uint32_t kind = ins.c & compound_kind_mask; kind <= compound_star) { row.expected_scalar_typeid = static_cast<uint8_t>(k_write_compound + kind); }
				if (qualified) { row.qualified = static_cast<const member_expr*>(c_.nodes[ins.a].get()); } else { row.statics = statics_ahead(ip); }
				out_->name_rows.push_back(row);
				emit(reg_insn::abx(reg_op::r_set_name, position(stack_.size()), static_cast<uint16_t>(out_->name_rows.size() - 1)), ip);
				push_written(vkind::unknown);
				last_writer_ = k_invalid_u32;
				return true;
			}

			// r = v, r op= v on a slot declared a reference, x op= v on any for the operators past * (form: 0, or 1 + the compound's kind): the write where the
			// value lives, the source op behind it
			bool ref_store(uint32_t ip, uint32_t form) {
				flush_all(ip);
				emit(reg_insn::abc(reg_op::r_ref_store, static_cast<uint8_t>(c_.code[ip].b), position(stack_.size() - 1), static_cast<uint8_t>(form)), ip);
				stack_.pop_back();
				push_written(vkind::unknown);
				last_writer_ = k_invalid_u32;
				return true;
			}

			// name op= value: in place on a raw local of proven kinds, or a method's bare field; the source op otherwise
			bool compound(uint32_t ip) {
				const vm_instruction& ins = c_.code[ip];
				const uint32_t kind = ins.c & compound_kind_mask;
				if (ins.c & ~(compound_kind_mask | compound_flag_result_needed | compound_flag_no_result | compound_flag_ref_alias)) { return escape(ip); }
				const bool result = !(ins.c & compound_flag_no_result);
				if (ins.c & compound_flag_ref_alias) { return result && ins.b < frame_slots_ ? ref_store(ip, kind + 1) : escape(ip); }
				if (const uint32_t field = ins.b == k_invalid_u32 && kind <= compound_star ? this_field(ip) : 0; field && field <= 0x100) {
					flush_all(ip);
					const uint8_t value = position(stack_.size() - 1);
					stack_.pop_back();
					emit(reg_insn::abc(reg_op::r_this_compound, value, static_cast<uint8_t>(field - 1), static_cast<uint8_t>(kind)), ip);
					if (result) { push_written(vkind::unknown); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				if (ins.b == k_invalid_u32) { return result ? set_name(ip, true) : escape(ip); }
				static constexpr token_type k_token[] = { token_type::plus, token_type::minus, token_type::star, token_type::slash, token_type::percent };
				const vkind slot = kind_of_slot(ins.b);
				const size_t top = stack_.size() - 1;
				if (assumed(ins.b)) {   // a var takes the kind its operator gives it: the slot's own, where the value is an int or both are floats
					if (slot == vkind::bool_kind || (slot == vkind::float_kind && kind > compound_slash)) { return drop(ins.b); }
					const operand& e = stack_[top];
					const bool as_int = e.kind == vkind::int_kind || e.by_constant() || (promotes(e) && (kind <= compound_star || slot == vkind::float_kind));
					if (!as_int && !(slot == vkind::float_kind && e.kind == vkind::float_kind)) {
						if (e.seen) { return drop(ins.b); }
						take(top, slot, ip);
					}
				}
				if (ins.b < frame_slots_ && plain_[ins.b] && promotes(stack_[top]) && ((kind <= compound_star && slot == vkind::int_kind) || ((kind <= compound_star || kind == compound_slash) && slot == vkind::float_kind))) {
					promote_chars(top, 1, ip);
				}
				const vkind value = stack_[top].kind;
				const bool ints = kind <= compound_star && slot == vkind::int_kind && value == vkind::int_kind;
				// a float local's /= is DIV_FF too: no float divisor faults
				const bool floats = (kind <= compound_star || kind == compound_slash) && slot == vkind::float_kind && (value == vkind::float_kind || value == vkind::int_kind);
				if (ins.b >= frame_slots_) { return far_compound(ip, kind, result); }
				if (kind > compound_star && !floats) { return result ? ref_store(ip, kind + 1) : escape(ip); }   // SLOT_COMPOUND's rows are + - and * alone
				if (!ints && !floats) {
					flush_all(ip);
					stack_.pop_back();
					emit(reg_insn::abc(reg_op::r_slot_compound, position(top), static_cast<uint8_t>(ins.b), static_cast<uint8_t>(kind)), ip);
					if (result) { push_written(vkind::unknown); }
					last_writer_ = k_invalid_u32;
					return true;
				}
				const uint8_t reg = static_cast<uint8_t>(ins.b);
				const uint8_t r = floats ? read_float(top, ip) : read_reg(top, ip);
				stack_.pop_back();
				flush_reads_of(reg, ip);
				emit(reg_insn::abc(ints ? int_arith_of(k_token[kind]) : float_arith_of(k_token[kind]), reg, reg, r), ip);
				if (result) {
					operand e;
					e.at = operand::where::local;
					e.kind = slot;
					e.reg = reg;
					stack_.push_back(e);
				}
				last_writer_ = k_invalid_u32;
				return true;
			}

			// A loop whose head is a test and its exit branch (no escape, no other branch) repeats the test at its back edge, branching
			// back to the body while it holds: one branch per iteration instead of two. The copy reads what the head reads, all
			// written before the back edge (the head starts at depth 0)
			bool rotate(uint32_t back, uint32_t head) {
				if (depth_at_[head] != 0 || !stack_.empty()) { return false; }
				uint32_t exit_ip = k_invalid_u32;
				for (uint32_t i = head; i < back; ++i) {
					const opcode op = c_.code[i].op;
					if (op == opcode::op_jump_if_false || op == opcode::op_jump_if_true) {
						if (c_.code[i].a == back + 1) { exit_ip = i; }
						break;
					}
					if (op == opcode::op_jump || op == opcode::op_loop_back || (i > head && targets_[i])) { return false; }
				}
				if (exit_ip == k_invalid_u32) { return false; }
				const uint32_t first = out_->pc_of_ip[head], end = out_->pc_of_ip[exit_ip + 1];
				if (end < first + 2) { return false; }   // while (true) {} has no words at all
				const uint32_t begin = first + (out_->code[first].op() == reg_op::r_loop_enter ? 1u : 0u);
				if (end < begin + 2) { return false; }
				for (const reg_inline_site& s : out_->inline_sites) {
					if (s.entry_pc < end && s.end_pc > begin) { return false; }
				}
				const auto words = [&](uint32_t at) { return reg_op_two_words(out_->code[at].op()) ? 2u : 1u; };
				uint32_t last = begin;
				for (; last < end - 2; last += words(last)) {
					const reg_op op = out_->code[last].op();
					if (op == reg_op::r_extended || op == reg_op::r_probe_callee || op == reg_op::r_call_direct || op == reg_op::r_call_method || op == reg_op::r_call_builtin ||
					    op == reg_op::r_construct || op == reg_op::r_call_val || op == reg_op::r_capture_arg || op == reg_op::r_closure ||
					    op == reg_op::r_jmp || op == reg_op::r_loop_jmp || op == reg_op::r_jtrue_b || op == reg_op::r_jfalse_b ||
					    op == reg_op::r_jtrue_v || op == reg_op::r_jfalse_v || op == reg_op::r_cmp_val || op == reg_op::r_cmp_jmp_ii ||
					    op == reg_op::r_cmp_jmp_ik || op == reg_op::r_cmp_jmp_ff || op == reg_op::r_cmp_jmp_vv || op == reg_op::r_cmp_jmp_ck || op == reg_op::r_cmp_jmp_null) {
						return false;
					}
				}
				if (last != end - 2) { return false; }   // a test of one word: the word before it is another op's second
				const reg_insn test = out_->code[last];
				const reg_op top = test.op();
				if (top != reg_op::r_cmp_jmp_ii && top != reg_op::r_cmp_jmp_ik && top != reg_op::r_cmp_jmp_ff && top != reg_op::r_cmp_jmp_vv && top != reg_op::r_cmp_jmp_null) { return false; }
				for (uint32_t w = begin, second = begin; w < last; ++w) {
					const uint32_t copy = w == second ? emit(out_->code[w], out_->source_ips[w]) : emit_operand_word(out_->code[w], out_->source_ips[w]);
					if (w == second) { second += words(w); }
					for (size_t n = 0; n < exits_.size(); ++n) {
						if (exits_[n].pc != w) { continue; }
						exit_note same;
						same.pc = copy;
						same.copy_of = static_cast<uint32_t>(n);
						same.getter = exits_[n].getter;
						exits_.push_back(std::move(same));
					}
				}
				const uint8_t flags = static_cast<uint8_t>((test.c() ^ k_cmp_when_false) | k_cmp_back_edge);
				// a generic test keeps its own instruction, which its general form runs and an error names; the word after it is the back edge's
				const bool generic = top == reg_op::r_cmp_jmp_vv || top == reg_op::r_cmp_jmp_null;
				emit(reg_insn{ (test.raw & 0x00FFFFFFu) | (static_cast<uint32_t>(flags) << 24) }, generic ? out_->source_ips[end - 2] : back);
				const uint32_t rel_word = static_cast<uint32_t>(out_->code.size());
				emit_operand_word(reg_insn::rel(static_cast<int32_t>(end) - static_cast<int32_t>(rel_word + 1)), back);
				return true;
			}

			// A char beside a number or another char stands for its byte's int, and so does an enum's value for its number: a constant is that int here, and an operand the checker predicts a
			// char becomes it behind a word whose exit goes on at ip over the operands as they were (a char at its own position keeps it while a
			// later word may still leave). false: nothing written, and the general form's rows take the operands
			static bool promotes(const operand& e) {
				return e.at == operand::where::imm ? e.by_constant()
				    : (e.at == operand::where::position || e.at == operand::where::local) && e.kind == vkind::unknown && e.maybe == static_kind_char && !e.through;
			}
			bool promote_chars(size_t first, size_t count, uint32_t ip) {
				size_t last = SIZE_MAX, read = 0;
				for (size_t i = first; i < first + count; ++i) {
					const operand& e = stack_[i];
					if (!promotes(e) && e.kind != vkind::int_kind && e.kind != vkind::float_kind) { return false; }
					if (promotes(e) && e.at != operand::where::imm) { last = i; ++read; }
				}
				assert(read <= 2);
				const uint32_t spare = operand_base_ + static_cast<uint32_t>(stack_.size());
				if (read > 1 && spare >= k_reg_limit) { return false; }
				const std::vector<operand> before = stack_;
				for (size_t i = first; i < first + count; ++i) {
					operand& e = stack_[i];
					if (!promotes(e)) { continue; }
					if (e.at == operand::where::imm) {
						e.kind = vkind::int_kind;
						continue;
					}
					operand taken;
					taken.kind = vkind::int_kind;
					uint8_t dst = position(i);
					if (i != last && e.at == operand::where::position) {
						taken.at = operand::where::local;
						taken.reg = dst = static_cast<uint8_t>(spare);
						inline_max_reg_ = std::max(inline_max_reg_, spare + 1);
					}
					note_exit(emit(reg_insn::abc(reg_op::r_c2i, dst, e.at == operand::where::local ? e.reg : position(i)), ip), ip, before);
					e = taken;
				}
				last_writer_ = k_invalid_u32;
				return true;
			}

			// ELEM_PUT ahead of the last words a statement's a[i] = v wrote: the container's fetch, an index that is a name plus a literal, and the
			// read of an element v is. Each stays behind it as it stands, for what ELEM_PUT leaves. Its second word, whose count of words is the caller's to
			// fill; none where no fetch or read would be saved
			uint32_t put_element_ahead(uint32_t ip, size_t vi) {
				if (ip + 1 >= c_.code.size() || c_.code[ip + 1].op != opcode::op_pop || targets_[ip + 1]) { return k_invalid_u32; }
				const std::vector<reg_insn>& code = out_->code;
				size_t cut = code.size();
				// the word before the cut, where no two-word op ends there; last: and where the source op at its instruction is `from`
				const auto ahead = [&] {
					const bool second = cut > 1 && out_->source_ips[cut - 2] == out_->source_ips[cut - 1] && reg_op_two_words(code[cut - 2].op());
					return cut != 0 && !second ? code[cut - 1] : reg_insn{};
				};
				const auto last = [&](opcode from) { return cut != 0 && c_.code[out_->source_ips[cut - 1]].op == from ? ahead() : reg_insn{}; };
				const auto fetches = [&](reg_insn w, size_t index, reg_op slot, reg_op field) { return w.a() == position(index) && (w.op() == slot || w.op() == field); };
				const operand& at = stack_[vi + 2];
				uint8_t index = k_reg_none;
				int64_t offset = 0;
				if (at.at == operand::where::imm && at.kind == vkind::int_kind) { offset = at.imm; }
				else if (at.at == operand::where::local && !at.through) { index = at.reg; }
				else if (const reg_insn step = last(opcode::op_binary); at.at == operand::where::position && step.op() == reg_op::r_add_ik && step.a() == position(vi + 2) && step.b() < operand_base_) {
					index = step.b();
					offset = static_cast<int8_t>(step.c());
					--cut;
				} else if (at.at == operand::where::position && fetch_pending(stack_[vi + 1])) { index = position(vi + 2); }   // computed ahead of the container's fetch
				else { return k_invalid_u32; }
				if (offset < INT8_MIN || offset > INT8_MAX) { return k_invalid_u32; }
				uint32_t word = static_cast<uint32_t>(static_cast<uint8_t>(offset)) << k_put_offset_shift;
				const operand& container = stack_[vi + 1];
				const bool fetched = container.at == operand::where::position || fetch_pending(container);
				if (container.at == operand::where::name) {
					if (container.imm > 0xFF) { return k_invalid_u32; }
					word |= static_cast<uint32_t>(container.imm) | k_put_to_name;
				} else if (fetch_pending(container)) {
					word |= container.at == operand::where::field ? container.reg | k_put_to_field : container.reg;
				} else if (fetched) {
					const reg_insn fetch = last(opcode::op_load);
					if (!fetches(fetch, vi + 1, reg_op::r_deref_v, reg_op::r_this_get_v) || (fetch.op() == reg_op::r_this_get_v && fetch.bx() > 0xFF)) { return k_invalid_u32; }
					word |= fetch.op() == reg_op::r_deref_v ? fetch.b() : fetch.bx() | k_put_to_field;
					--cut;
				} else if (container.at == operand::where::local) { word |= container.reg; }
				else { return k_invalid_u32; }
				uint8_t from = k_reg_none, from_index = 0;
				if (const reg_insn read = last(opcode::op_index); stack_[vi].at == operand::where::position && read.a() == position(vi) &&
				    (read.op() == reg_op::r_arr_get_v || read.op() == reg_op::r_arr_get_si || read.op() == reg_op::r_arr_get_sf) &&
				    !(cut > 2 && code[cut - 3].op() == reg_op::r_this_index_t && c_.code[out_->source_ips[cut - 3]].op == opcode::op_load)) {
					from = read.b();
					from_index = read.c();
					word |= k_put_element;
					--cut;
					// a fetch for an index runs the word behind it as its read, whichever op found the container: it joins this word or nothing stands between
					if (const reg_insn fetch = ahead(); fetches(fetch, vi, reg_op::r_deref_index, reg_op::r_this_index) || fetches(fetch, vi, reg_op::r_deref_index_s, reg_op::r_this_index_s)) {
						from = fetch.b();
						if (fetch.op() == reg_op::r_this_index || fetch.op() == reg_op::r_this_index_s) { word |= k_put_from_field; }
						--cut;
					} else if (fetches(fetch, vi, reg_op::r_name_index, reg_op::r_name_index_s)) {
						if (fetch.bx() > 0xFF) { return k_invalid_u32; }
						from = static_cast<uint8_t>(fetch.bx());
						word |= k_put_from_name;
						--cut;
					}
				} else if (!fetched) { return k_invalid_u32; }
				const uint32_t first = cut < code.size() ? out_->source_ips[cut] : ip;
				for (uint32_t k = first + 1; k <= ip; ++k) { if (targets_[k]) { return k_invalid_u32; } }
				const std::vector<reg_insn> words(code.begin() + static_cast<std::ptrdiff_t>(cut), code.end());
				const std::vector<uint32_t> ips(out_->source_ips.begin() + static_cast<std::ptrdiff_t>(cut), out_->source_ips.end());
				out_->code.resize(cut);
				out_->source_ips.resize(cut);
				if (!(word & k_put_element)) { from = read_reg(vi, first); }
				if (!(word & (k_put_from_field | k_put_from_name)) && from >= operand_base_) { word |= k_put_lets_go; }
				emit(reg_insn::abc(reg_op::r_elem_put, from, from_index, index), first);
				const uint32_t result = emit_operand_word(reg_insn{ word }, first);
				const uint32_t moved = static_cast<uint32_t>(code.size() - cut);
				for (size_t i = 0; i < words.size(); ++i) { emit(words[i], ips[i]); }
				for (uint32_t k = first + 1; k <= ip; ++k) { if (out_->pc_of_ip[k] != k_invalid_u32 && out_->pc_of_ip[k] > cut) { out_->pc_of_ip[k] += moved; } }
				for (exit_note& note : exits_) { if (note.pc >= cut) { note.pc += moved; } }
				for (beginning& at : begins_) { if (at.word > cut) { at.word += moved; } }
				last_writer_ = k_invalid_u32;
				return result;
			}

			// How a compare takes a char's byte or an enum's number. int_kind: an enum's value a guard has found one, beside one, an int or a literal, compares
			// as the ints they are from here on. char_kind, enum_kind: a value predicted one, against a literal of the kind where the branch follows, is
			// tested by the compare. unknown: neither
			vkind compared_code(size_t li, size_t ri, uint32_t ip) {
				operand& l = stack_[li];
				operand& r = stack_[ri];
				const auto counts = [](const operand& e) { return e.kind == vkind::int_kind || e.kind == vkind::enum_kind; };
				if (counts(l) && counts(r) && (l.kind == vkind::enum_kind || r.kind == vkind::enum_kind)) {
					for (const size_t i : {li, ri}) {
						if (stack_[i].kind == vkind::enum_kind && fetch_pending(stack_[i])) { materialize(i, ip); }
						stack_[i].kind = vkind::int_kind;
					}
					return vkind::int_kind;
				}
				const operand& literal = l.at == operand::where::imm ? l : r;
				const operand& value = l.at == operand::where::imm ? r : l;
				if (literal.at != operand::where::imm || value.kind != vkind::unknown ||
				    ip + 1 >= c_.code.size() || targets_[ip + 1] || (c_.code[ip + 1].op != opcode::op_jump_if_false && c_.code[ip + 1].op != opcode::op_jump_if_true)) { return vkind::unknown; }
				const bool fits = literal.kind == vkind::char_kind ? value.maybe == static_kind_char : literal.kind == vkind::enum_kind && value.maybe == static_kind_enum && literal.imm >= INT8_MIN && literal.imm <= INT8_MAX;
				return fits ? literal.kind : vkind::unknown;
			}

			bool compare(size_t li, size_t ri, reg_cmp cmp, vkind kind, uint32_t ip) {
				operand e;
				e.at = operand::where::compare;
				e.kind = vkind::bool_kind;
				e.operand_kind = kind;
				e.ip = ip;
				operand l = stack_[li], r = stack_[ri];
				if (kind != vkind::unknown && l.at == operand::where::imm && r.at != operand::where::imm) { std::swap(l, r); std::swap(li, ri); cmp = mirrored(cmp); }
				e.cmp = cmp;
				if (kind == vkind::char_kind || kind == vkind::enum_kind) {   // the literal's byte or number stays in the op
					e.rhs_imm = true;
					e.rhs_value = static_cast<int8_t>(static_cast<uint8_t>(r.imm));
					e.literal_left = li > ri;
					e.literal_ip = r.ip;
				} else if (kind == vkind::int_kind && r.at == operand::where::imm && r.kind == vkind::int_kind && r.imm >= -128 && r.imm <= 127) {
					e.rhs_imm = true;
					e.rhs_value = static_cast<int8_t>(r.imm);
				} else if (kind == vkind::null_kind) {
					e.rhs = position(ri);
				} else {
					e.rhs = read_reg(ri, ip);
				}
				e.lhs = read_reg(li, ip);
				stack_.resize(std::min(li, ri));
				stack_.push_back(e);
				return true;
			}

			bool branch(uint32_t ip, bool when_true) {
				const vm_instruction& ins = c_.code[ip];
				const size_t ti = stack_.size() - 1;
				operand e = stack_[ti];
				stack_.pop_back();
				flush_all(ip);
				arrive(ins.a);
				if (e.at == operand::where::compare) {
					const bool ik = e.rhs_imm;
					const reg_op op = e.operand_kind == vkind::float_kind ? reg_op::r_cmp_jmp_ff : e.operand_kind == vkind::unknown ? reg_op::r_cmp_jmp_vv :
					                  e.operand_kind == vkind::char_kind || e.operand_kind == vkind::enum_kind ? reg_op::r_cmp_jmp_ck : e.operand_kind == vkind::null_kind ? reg_op::r_cmp_jmp_null : ik ? reg_op::r_cmp_jmp_ik : reg_op::r_cmp_jmp_ii;
					const uint8_t flags = static_cast<uint8_t>(static_cast<uint8_t>(e.cmp) | (when_true ? 0 : k_cmp_when_false) |
					                                           (e.operand_kind == vkind::enum_kind ? k_cmp_enum : 0) | (ins.a <= ip ? k_cmp_back_edge : 0));
					compare_in_literal(e);
					const uint32_t pc = emit(reg_insn::abc(op, e.lhs, ik ? static_cast<uint8_t>(e.rhs_value) : e.rhs, flags), e.ip);
					fixups_.push_back({ emit_operand_word(reg_insn::rel(0), ip), ins.a, 2 });
					if (op == reg_op::r_cmp_jmp_ck) {   // of another kind: the general compare's, over both operands at their positions
						operand value;
						if (e.lhs < operand_base_) {
							value.at = operand::where::local;
							value.reg = e.lhs;
							value.ip = e.ip;
						}
						operand literal;
						literal.at = operand::where::imm;
						literal.kind = e.operand_kind;
						literal.imm = e.operand_kind == vkind::enum_kind ? int64_t{e.rhs_value} : int64_t{static_cast<uint8_t>(e.rhs_value)};
						literal.ip = e.literal_ip;
						stack_.push_back(e.literal_left ? literal : value);
						stack_.push_back(e.literal_left ? value : literal);
						note_exit(pc, e.ip);
						stack_.resize(ti);
					}
					return true;
				}
				if (e.by_constant()) {   // its truth is the general test's
					stack_.push_back(e);
					materialize(ti, ip);
					stack_.pop_back();
					e = operand{};
				}
				if (e.at == operand::where::imm) {
					const bool taken = (e.imm != 0) == when_true;
					if (taken) { fixups_.push_back({ emit(reg_insn::sj(reg_op::r_jmp, 0), ip), ins.a, 0 }); }
					return true;
				}
				if (e.at == operand::where::local && e.kind != vkind::bool_kind) {
					stack_.push_back(e);
					materialize(ti, ip);
					stack_.pop_back();
					e.at = operand::where::position;
				}
				const uint8_t reg = e.at == operand::where::local ? e.reg : position(ti);
				const reg_op op = e.kind == vkind::bool_kind ? (when_true ? reg_op::r_jtrue_b : reg_op::r_jfalse_b)
				                                             : (when_true ? reg_op::r_jtrue_v : reg_op::r_jfalse_v);
				if (long_branches_) {
					const reg_op past = op == reg_op::r_jtrue_b ? reg_op::r_jfalse_b : op == reg_op::r_jfalse_b ? reg_op::r_jtrue_b : op == reg_op::r_jtrue_v ? reg_op::r_jfalse_v : reg_op::r_jtrue_v;
					emit(reg_insn::asbx(past, reg, 1), ip);
					fixups_.push_back({ emit(reg_insn::sj(reg_op::r_jmp, 0), ip), ins.a, 0 });
					return true;
				}
				fixups_.push_back({ emit(reg_insn::asbx(op, reg, 0), ip), ins.a, 1 });
				return true;
			}

			// CAPTURE_ARG's callee where its call's probe leaves it in a word of the frame's (k_capture_probed and the word), 0 for any other
			uint8_t capture_probe(const vm_instruction& ins) const {
				if (((ins.c >> 2) & 7u) != capture_form_probe) { return 0; }
				for (size_t i = out_->call_runtime.size(); i-- > 0;) {
					const reg_call_site& cs = out_->call_sites[i];
					if (out_->call_runtime[i].site_idx != ins.a || out_->call_runtime[i].probe_pc == k_invalid_u32) { continue; }
					return (cs.flags & k_rcall_probed) && cs.callee_reg < k_reg_probe_words ? static_cast<uint8_t>(k_capture_probed | cs.callee_reg << k_capture_word_shift) : uint8_t{0};
				}
				return 0;
			}

			// Does the value op_index pushes at result_slot (0-based stack slot index) go directly to a call argument
			// (op_call_from_scratch / op_call_method / op_call / op_new) or a non-place member read (op_get_member)?
			// Compound stores (op_dup -> op_get_member -> op_member_compound), op_set_member, op_decl_var, etc. return false.
			// call_ip: the call it is an argument of, left alone for a member read
			bool index_result_wants_place(uint32_t ip, int32_t result_slot, uint32_t& call_ip) const {
				for (uint32_t k = ip + 1; k < c_.code.size(); ++k) {
					if (targets_[k] || depth_at_[k] < 0) { return false; }
					const vm_instruction& ki = c_.code[k];
					if (ki.op == opcode::op_dup && depth_at_[k] - 1 == result_slot) { return false; }
					if (ki.op == opcode::op_probe_member && depth_at_[k] - 1 == result_slot) { return false; }
					if (ki.op == opcode::op_capture_arg && depth_at_[k] - 1 == result_slot) { continue; }
					uint32_t pops = 0, pushes = 0;
					if (!stack_effect(ki, c_, pops, pushes)) { return false; }
					if (depth_at_[k] - static_cast<int32_t>(pops) <= result_slot) {
						if (ki.op == opcode::op_call_from_scratch || ki.op == opcode::op_call || ki.op == opcode::op_call_method ||
						    (ki.op == opcode::op_class_operator && (ki.c == static_cast<uint32_t>(token_type::left_paren) || src_->call_sites[ki.b].operand_placed))) {
							const bool argument = ki.op == opcode::op_call_from_scratch || result_slot > depth_at_[k] - static_cast<int32_t>(pops);
							if (argument) { call_ip = k; }
							return argument || ki.op == opcode::op_call;
						}
						if (ki.op == opcode::op_new) { call_ip = k; return true; }
						if (ki.op == opcode::op_get_member) {
							return plain_member(ki) != nullptr;
						}
						return false;
					}
					if (transfers_always(ki.op)) { return false; }
				}
				return false;
			}

			// What the declared type of a place holds, as its readers take it
			enum class held_value : uint8_t { other, scalar, text, vector, handle, object, container };
			static held_value value_held(const type_info* t) {
				if (!t || t->dynamic_slot) { return held_value::other; }
				switch (t->base_type) {
				case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type: case script_value_type::jai_char_type: return held_value::scalar;
				case script_value_type::jai_string_type: return held_value::text;
				case script_value_type::jai_shared_ptr_type: return held_value::handle;
				case script_value_type::jai_object_type: return held_value::object;
				case script_value_type::jai_array_type: case script_value_type::jai_map_type: return held_value::container;
				default: return is_math_type(t->base_type) ? held_value::vector : held_value::other;
				}
			}

			// The method called is one a handle has of its own, which asks or writes the handle where it is kept
			bool asks_handle(const vm_instruction& ins) const {
				const auto* const member = static_cast<const member_expr*>(c_.nodes[src_->call_sites[ins.b].member_node].get());
				return std::find(k_shadowable_handle_method_names.begin(), k_shadowable_handle_method_names.end(), member->member) != k_shadowable_handle_method_names.end();
			}

			// The instruction at ip does with a reference at its operand `from` (0 the top one) what it does with the value the reference names, and keeps neither
			bool takes_value_alone(uint32_t ip, uint32_t from, held_value held) const {
				const vm_instruction& ins = c_.code[ip];
				const bool plain = held == held_value::scalar || held == held_value::text, copies = plain || held == held_value::vector || held == held_value::handle;   // its copy is its value
				const bool instance = held == held_value::handle || held == held_value::object;
				switch (ins.op) {
				case opcode::op_index:
					if (from == ((ins.a & index_flag_index_first) ? 0u : 1u)) { return (held == held_value::container || held == held_value::text) && (ins.a & index_flag_transient_read) && !(ins.a & index_flag_lvalue_write); }
					return plain;
				case opcode::op_get_member: return (instance || held == held_value::vector) && plain_member(ins);
				case opcode::op_get_member_path: return instance;
				case opcode::op_call_method: return instance && from == ins.a && !(held == held_value::handle && asks_handle(ins));
				case opcode::op_call_builtin: {   // an answer that names nothing of its receiver
					const uint32_t inlined = ins.c >> 4;
					if (from != ins.a) { return plain; }
					return ((held == held_value::container || held == held_value::text) && (inlined == 1 || inlined == 2)) || (held == held_value::container && guarded_kind(ip) != vkind::unknown);
				}
				case opcode::op_binary: {
					const token_type t = static_cast<token_type>(ins.a);
					return plain || (held == held_value::handle && (t == token_type::equal_equal || t == token_type::bang_equal));
				}
				case opcode::op_unary: return held == held_value::scalar || (held == held_value::handle && static_cast<token_type>(ins.a) == token_type::bang);
				case opcode::op_to_bool: case opcode::op_jump_if_false: case opcode::op_jump_if_true: return held == held_value::scalar || held == held_value::handle;
				case opcode::op_math: return held == held_value::scalar || held == held_value::vector;
				case opcode::op_cast: return held == held_value::scalar && casts_value(ins);
				case opcode::op_case_eq: case opcode::op_compound_store: return plain;
				case opcode::op_store: return copies && !(ins.c & store_flag_ref_alias);
				case opcode::op_decl_var: case opcode::op_array: case opcode::op_map: return copies;
				case opcode::op_set_member: return from == 0 ? held == held_value::handle : copies;
				case opcode::op_index_store: return from == 2 && copies;
				case opcode::op_deref_top: return ins.a == 0 || (ins.a == 1 && copies) || (ins.a >= deref_operand && plain);
				default: return false;
				}
			}

			// The result of the call at ip is read for its value alone: what takes it asks for no place, and nothing ahead of that may change what the place holds
			bool reads_value_alone(uint32_t ip, held_value held) const {
				if (held == held_value::other || ip + 1 >= c_.code.size()) { return false; }
				std::vector<bool> numbers;   // the operands above it: a number or a bool by proof
				const int32_t at = depth_at_[ip + 1] - 1;
				const auto number = [](vkind kind) { return kind == vkind::int_kind || kind == vkind::float_kind || kind == vkind::bool_kind; };
				for (uint32_t k = ip + 1; k < c_.code.size(); ++k) {
					if (depth_at_[k] != at + 1 + static_cast<int32_t>(numbers.size())) { return false; }
					const vm_instruction& ins = c_.code[k];
					if (ins.op == opcode::op_jump && ins.a > k) {   // the end of a conditional's arm: what takes either takes it
						k = ins.a - 1;
						continue;
					}
					uint32_t pops = 0, pushes = 0;
					if (!stack_effect(ins, c_, pops, pushes)) { return false; }
					if (pops > numbers.size()) { return takes_value_alone(k, static_cast<uint32_t>(numbers.size()), held); }
					switch (ins.op) {
					case opcode::op_probe_member:   // its receiver's own lookup, which the call behind it takes up
						if (ins.b != 0) { return false; }
						continue;
					case opcode::op_const: case opcode::op_null: case opcode::op_true: case opcode::op_false: case opcode::op_this: {
						const size_t kind = ins.op == opcode::op_const ? c_.constants[ins.a].raw_storage_index() : 0;
						numbers.push_back(ins.op == opcode::op_true || ins.op == opcode::op_false || kind == script_value::TYPEID_INT || kind == script_value::TYPEID_FLOAT);
						continue;
					}
					case opcode::op_load:
						if (ins.c != 0 || getter_may_answer(k)) { return false; }
						numbers.push_back(ins.a < frame_slots_ && plain_[ins.a] && number(kind_of_slot(ins.a)));
						continue;
					case opcode::op_binary: case opcode::op_unary: case opcode::op_math:
						for (uint32_t i = 0; i < pops; ++i) { if (!numbers[numbers.size() - 1 - i]) { return false; } }
						numbers.resize(numbers.size() - pops);
						numbers.push_back(true);
						continue;
					default:
						return false;
					}
				}
				return false;
			}

			struct inline_arg_src {
				enum class form : uint8_t { stack_operand, local_slot, this_elem, local_elem, imm_i16, imm_bool };
				form kind = form::stack_operand;
				vkind vk = vkind::unknown;
				uint8_t a_reg = 0;
				uint8_t b_slot = 0;
				int64_t imm = 0;
				bool is_char_slot = false;
				bool through = false;
			};

			// Parse a straight-line, side-effect-free probed argument span (probe_ip + 1 .. call_ip - 1)
			// into argc pure argument descriptors (this.field[idx], local_arr[idx], local slot, or scalar literal).
			bool try_inline_probed_call(uint32_t probe_ip, uint32_t call_ip, uint16_t cs_idx, uint32_t argc) {
				if (!inliner_ || !inliner_->resolve || !inliner_->add_constant || argc == 0 || argc > 16) { return false; }
				if (out_->inline_sites.size() >= 0xFFFFu || targets_[call_ip]) { return false; }
				inline_arg_src parsed[16];
				uint32_t count = 0;
				for (uint32_t k = probe_ip + 1; k < call_ip;) {
					if (targets_[k] || depth_at_[k] < 0 || count >= argc) { return false; }
					const vm_instruction& ins = c_.code[k];
					// Pattern 1 / 2: arr[idx_slot] -> op_load (this.field or local) + op_load (plain int local) + op_index
					if (ins.op == opcode::op_load && k + 2 < call_ip && !targets_[k + 1] && !targets_[k + 2] &&
					    c_.code[k + 1].op == opcode::op_load && c_.code[k + 2].op == opcode::op_index) {
						const vm_instruction& idx_ins = c_.code[k + 1];
						const vm_instruction& ix_ins = c_.code[k + 2];
						if (!(ix_ins.a & index_flag_lvalue_write) && idx_ins.a != k_invalid_u32 && idx_ins.a < frame_slots_ &&
						    plain_[idx_ins.a] && idx_ins.c == 0 &&
						    (raw_[idx_ins.a] == reg_slot_kind::scalar_int || landed_kind(k + 1) == vkind::int_kind)) {
							// Ensure the slow twin's op_index will NOT emit a kind exit (object/unknown element only).
							const vkind elem_k = (!(ix_ins.a & index_flag_lvalue_shape) || (ix_ins.a & (index_flag_transient_read | index_flag_value_argument)))
							                         ? guarded_kind(k + 2) : vkind::unknown;
							if (elem_k == vkind::unknown) {
								const uint32_t tf = this_field(k);
								if (tf != 0 && tf - 1u <= 0xFFu && guarded_kind(k) == vkind::unknown) {
									parsed[count].kind = inline_arg_src::form::this_elem;
									parsed[count].a_reg = static_cast<uint8_t>(idx_ins.a);
									parsed[count].b_slot = static_cast<uint8_t>(tf - 1u);
									++count;
									k += 3;
									if (k < call_ip && !targets_[k] && c_.code[k].op == opcode::op_capture_arg &&
									    (c_.code[k].c >> capture_place_shift) == 0) { ++k; }
									continue;
								}
								if (ins.a != k_invalid_u32 && ins.a < frame_slots_ && ins.c == 0 &&
								    (plain_[ins.a] || reference_slot_[ins.a])) {
									parsed[count].kind = inline_arg_src::form::local_elem;
									parsed[count].a_reg = static_cast<uint8_t>(idx_ins.a);
									parsed[count].b_slot = static_cast<uint8_t>(ins.a);
									++count;
									k += 3;
									if (k < call_ip && !targets_[k] && c_.code[k].op == opcode::op_capture_arg &&
									    (c_.code[k].c >> capture_place_shift) == 0) { ++k; }
									continue;
								}
							}
						}
					}
					// Pattern 3: plain or reference local slot
					if (ins.op == opcode::op_load && ins.a != k_invalid_u32 && ins.a < frame_slots_ && ins.c == 0 &&
					    (plain_[ins.a] || reference_slot_[ins.a])) {
						parsed[count].kind = inline_arg_src::form::local_slot;
						parsed[count].a_reg = static_cast<uint8_t>(ins.a);
						parsed[count].through = reference_slot_[ins.a];
						parsed[count].vk = !reference_slot_[ins.a] ? kind_of_slot(ins.a) : vkind::unknown;
						parsed[count].is_char_slot = !reference_slot_[ins.a] && char_slot_[ins.a];
						++count;
						++k;
						if (k < call_ip && !targets_[k] && c_.code[k].op == opcode::op_capture_arg &&
						    (c_.code[k].c >> capture_place_shift) == 0) { ++k; }
						continue;
					}
					// Pattern 4: scalar int16 / bool literal
					if (ins.op == opcode::op_const && ins.a < c_.constants.size()) {
						const script_value& kv = c_.constants[ins.a];
						const type_info* st = kv.type_info_raw();
						if ((!st || plain_type(st, scalars_.int_type)) && kv.raw_storage_index() == script_value::TYPEID_INT &&
						    kv.unchecked_as_int() >= INT16_MIN && kv.unchecked_as_int() <= INT16_MAX) {
							parsed[count].kind = inline_arg_src::form::imm_i16;
							parsed[count].vk = vkind::int_kind;
							parsed[count].imm = kv.unchecked_as_int();
							++count;
							++k;
							continue;
						}
					}
					if (ins.op == opcode::op_true || ins.op == opcode::op_false) {
						parsed[count].kind = inline_arg_src::form::imm_bool;
						parsed[count].vk = vkind::bool_kind;
						parsed[count].imm = ins.op == opcode::op_true ? 1 : 0;
						++count;
						++k;
						continue;
					}
					return false;
				}
				if (count != argc) { return false; }
				return try_inline_call_impl(call_ip, cs_idx, argc, false, probe_ip, parsed);
			}

			// nothing jumps in between the fetch at word and the call at ip
			bool fetched_unjoined(size_t word, uint32_t ip) const {
				for (uint32_t k = out_->source_ips[word] + 1; k <= ip; ++k) { if (targets_[k]) { return false; } }
				return true;
			}

			// The argument is xs[i] over a name declared an array, which no script's operator[] reads
			bool array_element(uint32_t site_idx, size_t k) const {
				const auto* const call = static_cast<const call_expr*>(c_.nodes[src_->call_sites[site_idx].call_node].get());
				if (k >= call->arguments.size() || call->arguments[k]->get_type() != node_type::binary_expr) { return false; }
				const auto* const read = static_cast<const binary_expr*>(call->arguments[k].get());
				if (read->op.type != token_type::left_bracket || read->left->get_type() != node_type::identifier_expr) { return false; }
				const type_info* const held = static_cast<const identifier_expr*>(read->left.get())->binding.declared_value;
				return held && held->base_type == script_value_type::jai_array_type;
			}

			// The site of the op_new at ip, laid down by whoever asks first; -1: a word cannot name another
			int32_t construction_site(uint32_t ip) {
				if (paired_ct_[ip] < 0 && out_->ctor_sites.size() < 0xFFFFu) {
					paired_ct_[ip] = static_cast<int32_t>(out_->ctor_sites.size());
					out_->ctor_sites.emplace_back();
					out_->ctor_runtime.emplace_back();
				}
				return paired_ct_[ip];
			}

			// ARR_GET_V at pc leaves the element's place, as a call's argument where one is named (reg_chunk::element_arguments)
			void mark_element(uint32_t pc, bool place, uint32_t argument) {
				const size_t w = pc >> 6;
				if (w >= out_->arr_place_bits.size()) { out_->arr_place_bits.resize(w + 1, 0); }
				out_->arr_place_bits[w] = (out_->arr_place_bits[w] & ~(uint64_t{1} << (pc & 63u))) | static_cast<uint64_t>(place) << (pc & 63u);
				if (argument || pc < out_->element_arguments.size()) { element_goes_to(pc, argument); }
			}

			// The words that leave an array's element as a call's argument at an operand depth: its container's fetch (HALT: none) and its read, at pc
			struct element_words {
				size_t depth = 0;
				uint32_t pc = 0, ip = 0, fetch_ip = 0, argument = 0;
				reg_insn read, fetch;
			};

			// The VEC_MAKE that makes an argument, the last words ahead of the call: a copied leaf reads the numbers it is made of
			struct made_vector {
				uint32_t argument = 0, pc = 0, ip = 0;
				reg_insn word, registers;
			};

			static uint32_t vector_size(uint8_t kind) {
				return kind == script_value::TYPEID_VEC2 || kind == script_value::TYPEID_IVEC2 ? 2 : kind == script_value::TYPEID_VEC3 || kind == script_value::TYPEID_IVEC3 ? 3 : 4;
			}
			// Which component of a math value of that storage kind a member's name is; -1: none
			static int component_read(uint8_t kind, uint8_t component) {
				if (component == k_no_component || component == k_text_key || (kind == script_value::TYPEID_COLOR) != (component >= k_color_component)) { return -1; }
				const uint32_t at = component & (k_color_component - 1u);
				return at < vector_size(kind) ? static_cast<int>(at) : -1;
			}

			// The word at w asks nothing of the math value in register reg but components, or does not name it
			static bool reads_components(const reg_chunk& code, uint32_t w, uint8_t reg, uint8_t kind) {
				const reg_insn word = code.code[w].alone();
				if (word.op() == reg_op::r_ret_s || word.op() == reg_op::r_ret_v) { return word.a() != reg; }
				if (word.op() == reg_op::r_ret_void || word.op() == reg_op::r_halt) { return true; }
				if (rewrites(word, reg)) { return false; }
				switch (word.op()) {
				case reg_op::r_field_path_set: case reg_op::r_field_get_ic: case reg_op::r_field_path: case reg_op::r_vec_words: {
					const reg_ic_site& row = code.ic_sites[word.bx()];
					if ((row.flags & k_ic_root_name) || row.obj_reg != reg) { return word.op() != reg_op::r_field_path_set || word.a() != reg; }
					if (word.op() == reg_op::r_field_get_ic) {
						const uint8_t reads = kind == script_value::TYPEID_IVEC2 || kind == script_value::TYPEID_IVEC3 ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT;
						return row.expected_scalar_typeid == reads && component_read(kind, row.component) >= 0;
					}
					return word.op() == reg_op::r_vec_words && row.node_index == k_invalid_u32 && !(row.flags & k_ic_index) && !(row.scalar_kinds & k_words_managed) && (row.scalar_kinds >> k_words_kind_shift & 0xFF) == kind;
				}
				default: {
					const uint8_t named = copied_operands(code, w);
					return !(((named & 1) && word.a() == reg) || ((named & 2) && word.b() == reg) || ((named & 4) && word.c() == reg));
				}
				}
			}

			// ---- A small callee's words as they are (reg_copied_word) ----
			// The callee's registers stand where its call's window would, from the first argument's position on, and each word its paths reach is written again over
			// them. A word this does not read through is a LEAF_EXIT, and so is what a word cannot do where it runs: the call's own frame takes the registers and
			// goes on in the callee's own code at that word. No word is a reason to leave a callee out: only its size is, or that no path of it comes to its return.

			static constexpr uint8_t k_left = 0xFF;
			// What GUARD_KIND asks of the value the DECL_V at w declares a var or an auto by. k_left: the declaration is of another type
			static uint8_t declares_plain(const reg_chunk& code, uint32_t w) {
				const chunk& source = *code.source;
				const auto* const decl = static_cast<const variable_decl*>(source.nodes[source.code[code.source_ips[w]].a].get());
				return !decl->type ? k_guard_scalar : decl->type->base_type == script_value_type::jai_any_type ? k_guard_var : k_left;
			}
			// The operands of a word that name registers: 1 A, 2 B, 4 C. k_left: a word left to the callee
			static uint8_t copied_operands(const reg_chunk& code, uint32_t w) {
				const reg_insn word = code.code[w].alone();
				switch (word.op()) {
				case reg_op::r_jmp:
					return 0;
				case reg_op::r_kill_regs:
					return word.c() ? k_left : uint8_t{1};
				case reg_op::r_load_i16: case reg_op::r_load_b: case reg_op::r_load_k_s: case reg_op::r_load_k_v: case reg_op::r_load_k_eq: case reg_op::r_load_null:
				case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_jtrue_v: case reg_op::r_jfalse_v: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ck:
				case reg_op::r_vec_make:   // its numbers' registers stand in its second word
				case reg_op::r_this_get_v: case reg_op::r_this_get_k: case reg_op::r_this_ref: case reg_op::r_this_set_v: case reg_op::r_this_step: case reg_op::r_this_compound: case reg_op::r_this_index_t: case reg_op::r_deref_top:
				case reg_op::r_get_name: case reg_op::r_set_name: case reg_op::r_name_index: case reg_op::r_name_index_s: case reg_op::r_field_get_ic: case reg_op::r_field_path: case reg_op::r_vec_words: case reg_op::r_vec_put: case reg_op::r_field_path_set:
					return 1;
				case reg_op::r_guard_ref:   // a leaf's leaf's: what no declared type answers, the callee's own word asks
					return !(word.c() & k_ref_kind) || (word.c() & k_ref_placed) ? k_left : uint8_t{1};
				case reg_op::r_leaf_base:
					return word.b() ? 3 : 1;
				case reg_op::r_capture_arg:   // a receiver behind its arguments' calls, which are copied: it stands, or the callee's own word finds it again
					return (word.b() & (k_capture_probed | k_capture_receiver)) == k_capture_receiver ? 1 : k_left;
				case reg_op::r_decl_v:
					return declares_plain(code, w) == k_left ? k_left : uint8_t{3};
				case reg_op::r_mov_s: case reg_op::r_mov_v: case reg_op::r_mov_t: case reg_op::r_i2f: case reg_op::r_to_int: case reg_op::r_c2i: case reg_op::r_to_bool: case reg_op::r_not_b:
				case reg_op::r_add_ik: case reg_op::r_neg_i: case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_math_f: case reg_op::r_add_vk: case reg_op::r_sub_vk:
				case reg_op::r_step_v: case reg_op::r_slot_compound: case reg_op::r_store_v: case reg_op::r_deref_v: case reg_op::r_deref_k:
				case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ff: case reg_op::r_cmp_jmp_vv: case reg_op::r_cmp_jmp_null:
					return 3;
				case reg_op::r_this_index: case reg_op::r_this_index_s: case reg_op::r_guard_kind:
					return 5;
				case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii: case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii:
				case reg_op::r_shl_ii: case reg_op::r_shr_ii: case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff:
				case reg_op::r_add_vv: case reg_op::r_sub_vv: case reg_op::r_mul_vv: case reg_op::r_div_vv: case reg_op::r_bin_vv: case reg_op::r_vector_vv: case reg_op::r_cmp_val: case reg_op::r_math_many:
				case reg_op::r_arr_get_v: case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf: case reg_op::r_arr_set_v: case reg_op::r_arr_compound: case reg_op::r_deref_index: case reg_op::r_deref_index_s:
					return 7;
				case reg_op::r_size: {
					const uint8_t from = word.c() & k_size_from;
					return from == k_size_slot || from == k_size_reference ? 3 : 1;
				}
				case reg_op::r_elem_put: {
					const uint32_t put = code.code[w + 1].raw;
					if ((put & k_put_to_held) == k_put_to_held || (put & k_put_from_held) == k_put_from_held) { return k_left; }
					return static_cast<uint8_t>((put & k_put_from_held ? 0 : 1) | (put & k_put_element ? 2 : 0) | (word.c() == k_reg_none ? 0 : 4));
				}
				default:
					return k_left;
				}
			}

			// Whether a word leaves register reg another value than it found there
			static bool rewrites(reg_insn word, uint8_t reg) {
				switch (word.op()) {
				case reg_op::r_jmp: case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ff: case reg_op::r_cmp_jmp_vv:
				case reg_op::r_cmp_jmp_ck: case reg_op::r_cmp_jmp_null: case reg_op::r_elem_put: case reg_op::r_arr_set_v: case reg_op::r_arr_compound: case reg_op::r_field_path_set: case reg_op::r_vec_put: case reg_op::r_guard_ref: case reg_op::r_leaf_base: case reg_op::r_ret_s: case reg_op::r_ret_v: case reg_op::r_ret_void: case reg_op::r_halt:
					return false;
				case reg_op::r_kill_regs:
					return reg >= word.a() && reg < word.a() + word.b();
				case reg_op::r_step_v: case reg_op::r_slot_compound: case reg_op::r_decl_v:
					return reg == word.a() || reg == word.b();
				case reg_op::r_guard_kind:
					return reg == word.c();
				default:
					return reg == word.a();
				}
			}

			// Where a word may go beside the one behind it; k_invalid_u32: nowhere else
			static uint32_t branch_of(const reg_chunk& code, uint32_t w) {
				const reg_insn word = code.code[w].alone();
				switch (word.op()) {
				case reg_op::r_jmp: case reg_op::r_loop_jmp:
					return w + 1 + static_cast<uint32_t>(word.off());
				case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_jtrue_v: case reg_op::r_jfalse_v:
					return w + 1 + static_cast<uint32_t>(static_cast<int32_t>(word.sbx()));
				case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ff: case reg_op::r_cmp_jmp_vv: case reg_op::r_cmp_jmp_ck: case reg_op::r_cmp_jmp_null: case reg_op::r_field_path_set: case reg_op::r_vec_put:
					return w + 2 + static_cast<uint32_t>(code.code[w + 1].i32());
				case reg_op::r_elem_put:
					return w + 2 + ((code.code[w + 1].raw >> k_put_words_shift) & k_put_words_mask);
				case reg_op::r_size:
					return w + reg_size_words(word);
				case reg_op::r_arr_get_v: {   // T& x = a[i]: the read binds the declaration behind it
					if (code.word_notes[w] & k_note_copied) {   // its callee's own code has the declaration; here the word behind the read stands for it
						const reg_copied_word& copy = code.copied_words[w];
						return branch_of(*code.inline_sites[copy.site].callee_reg, copy.pc) == k_invalid_u32 ? k_invalid_u32 : w + 2;
					}
					const uint32_t at = code.source_ips[w];
					const std::vector<vm_instruction>& source = code.source->code;
					return at + 2 < source.size() && source[at + 1].op == opcode::op_decl_ref_value ? code.pc_of_ip[at + 2] : k_invalid_u32;
				}
				default:
					return k_invalid_u32;
				}
			}

			static vkind kind_of_typeid(uint8_t kind) {
				return kind == script_value::TYPEID_INT ? vkind::int_kind : kind == script_value::TYPEID_FLOAT ? vkind::float_kind : kind == script_value::TYPEID_BOOL ? vkind::bool_kind
				     : kind == script_value::TYPEID_CHAR ? vkind::char_kind : vkind::unknown;
			}

			// The one kind of value a word leaves in R[A], where that is all it writes
			static vkind made_kind(const reg_chunk& code, reg_insn word) {
				switch (word.op()) {
				case reg_op::r_load_i16: case reg_op::r_to_int: case reg_op::r_c2i: case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii: case reg_op::r_add_ik:
				case reg_op::r_neg_i: case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii: case reg_op::r_arr_get_si:
					return vkind::int_kind;
				case reg_op::r_i2f: case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff: case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_math_f: case reg_op::r_arr_get_sf:
					return vkind::float_kind;
				case reg_op::r_load_b: case reg_op::r_to_bool: case reg_op::r_not_b: case reg_op::r_cmp_val:
					return vkind::bool_kind;
				case reg_op::r_load_k_s: return kind_of_typeid(static_cast<uint8_t>(code.source->constants[word.bx()].raw_storage_index()));
				case reg_op::r_this_get_k: case reg_op::r_deref_k: return kind_of_typeid(word.c());
				case reg_op::r_get_name: return kind_of_typeid(code.name_rows[word.bx()].expected_scalar_typeid);
				case reg_op::r_field_get_ic: case reg_op::r_field_path: return kind_of_typeid(code.ic_sites[word.bx()].expected_scalar_typeid);
				default: return vkind::unknown;
				}
			}

			static vkind kind_of_register(const reg_chunk& code, uint8_t reg) {
				if (reg >= code.operand_base) { return vkind::unknown; }
				switch (code.slot_kinds[reg]) {
				case reg_slot_kind::scalar_int: return vkind::int_kind;
				case reg_slot_kind::scalar_float: return vkind::float_kind;
				case reg_slot_kind::scalar_bool: return vkind::bool_kind;
				case reg_slot_kind::scalar_char: return vkind::char_kind;
				default: return vkind::unknown;
				}
			}

			static uint8_t typeid_of_scalar(vkind kind) { return kind == vkind::char_kind ? static_cast<uint8_t>(script_value::TYPEID_CHAR) : typeid_of(kind); }

			bool copy_call(uint32_t ip, uint16_t cs_idx, uint32_t argc, bool is_method, size_t recv_depth, const reg_inline_candidate& cand, std::vector<operand>& live, uint32_t unfetched,
			               std::vector<element_words>& elements, std::vector<made_vector>& vectors, const bool (&need_i2f)[16], const uint8_t (&asked_kind)[16], uint8_t ret_dst, uint8_t post_op, uint32_t next_skip) {
				const reg_chunk& code = *cand.callee_reg;
				const chunk& source = *cand.callee_chunk;
				const size_t base_depth = recv_depth + (is_method ? 1u : 0u);
				operand* const args = live.data() + (is_method ? 1u : 0u);
				const uint32_t words = code.body_words, base = position(base_depth), callee_base = base + code.operand_base;
				const uint32_t own_this = is_method ? base + code.frame_size : 0u, top = base + code.frame_size + (is_method ? 2u : 0u);
				if ((!cand.entered && !cand.entry_plan) || top > k_reg_limit || cand.return_kind == reg_inline_vkind::class_value || code.leaf_levels >= reg_chunk::k_leaf_chain) { return false; }
				using way = reg_named_argument::way;
				const std::vector<uint32_t> named = argument_slots(out_->call_runtime[cs_idx].site_idx);
				bool names[16]{}, stores[16]{};   // a T& parameter; one through which a store is its local's own
				for (uint32_t k = 0; k < argc; ++k) {
					names[k] = names_its_argument(cand.param_kinds[k]);
					const reg_named_argument& arg = cand.named_arguments[k];
					if (names[k] && (arg.how == way::refused || (arg.how == way::held && cand.overloaded && args[k].captured) || (arg.how == way::lent && (named[k] >= frame_slots_ || assumed(named[k]))))) { return false; }
					stores[k] = names[k] && arg.how == way::lent && arg.stores && plain_[named[k]];
				}
				if (std::max(out_->name_rows.size() + code.name_rows.size(), out_->ic_sites.size() + code.ic_sites.size()) > 0xFFFFu) { return false; }

				// what the call's result is to be here: a declared kind's, or the one this body's words after it take it for
				// A T& whose value alone is read here gives what a T would: a number typed, anything else as it stands in its place
				const bool by_reference = cand.return_kind == reg_inline_vkind::place;
				reg_inline_vkind gives = cand.return_kind;
				const type_info_ptr place_type = by_reference ? cand.returned(gives) : type_info_ptr{};
				const bool of_type = !cand.return_type || (place_type && place_type->equals(*cand.return_type));   // the return's bind has nothing to judge
				const bool by_value = by_reference && of_type && post_op == 0 && reads_value_alone(ip, value_held(place_type.get()));
				const vkind declared = by_reference && !by_value ? vkind::unknown : gives == reg_inline_vkind::plain_int ? vkind::int_kind : gives == reg_inline_vkind::plain_float ? vkind::float_kind
				                     : gives == reg_inline_vkind::plain_bool ? vkind::bool_kind : gives == reg_inline_vkind::plain_char ? vkind::char_kind : vkind::unknown;
				const bool place = by_reference && declared == vkind::unknown;
				const bool vector = cand.return_kind == reg_inline_vkind::vector;
				if (vector && post_op == 1) { return false; }
				const vkind wanted = declared != vkind::unknown ? declared : vector ? vkind::unknown : predicted_result(ip, post_op);
				const auto lands = [&](reg_op op) {
					if (place || vector) { return op == reg_op::r_ret_v; }
					if (op == reg_op::r_ret_void || op == reg_op::r_halt) { return wanted == vkind::unknown; }
					return cand.return_kind != reg_inline_vkind::void_kind && wanted != vkind::enum_kind;
				};

				const auto passes_on = [&](uint32_t w) -> uint32_t {   // the managed parameter whose value goes on whole, under the stamp its call would have given it
					const reg_insn word = code.code[w].alone();
					const reg_op op = word.op();
					const bool returned = op == reg_op::r_ret_v && wanted == vkind::unknown;
					const bool put = returned || op == reg_op::r_arr_set_v || (op == reg_op::r_elem_put && !(code.code[w + 1].raw & (k_put_from_held | k_put_element)));
					const uint8_t reg = put ? word.a() : word.b();
					return (put || op == reg_op::r_mov_v || op == reg_op::r_mov_t || op == reg_op::r_deref_v) && reg < argc && !((returned || op == reg_op::r_deref_v) && names[reg]) &&
					       code.slot_kinds[reg] == reg_slot_kind::managed ? reg : k_invalid_u32;
				};
				uint8_t asks[16];   // what GUARD_KIND asks of an argument, 0 where nothing does
				std::copy(std::begin(asked_kind), std::end(asked_kind), std::begin(asks));
				const auto refuses_whole = [&](uint32_t w) {   // ... which a var's does where the leaf takes the argument as its bind would
					const uint32_t k = passes_on(w);
					if (k == k_invalid_u32) { return false; }
					if (cand.vector_kinds[k]) { return code.code[w].op() != reg_op::r_mov_v && code.code[w].op() != reg_op::r_mov_t && code.code[w].op() != reg_op::r_deref_v; }   // it has its kind's stamp, a var's store the stamp of its element
					if (names[k] || !cand.takes_var(k)) { return true; }
					asks[k] = k_guard_var;
					return false;
				};
				const auto stores_in_local = [&](reg_insn word) {   // r = v and r op= v of a T& parameter, which are its local's STORE_V and SLOT_COMPOUND
					return word.op() == reg_op::r_ref_store && word.a() < argc && stores[word.a()] && word.c() <= compound_star + 1;
				};
				const auto leaves_parameter = [&](uint32_t w) {   // what only the call's own reference stands for, or the frame's own receiver
					const reg_insn word = code.code[w].alone();
					for (uint32_t k = 0; k < argc; ++k) {
						if (!names[k] || !rewrites(word, static_cast<uint8_t>(k)) || stores_in_local(word)) { continue; }
						if (!stores[k] || (word.op() != reg_op::r_step_v && word.op() != reg_op::r_slot_compound) || word.b() != k) { return true; }
					}
					return word.op() == reg_op::r_field_path_set && is_method && (code.ic_sites[word.bx()].flags & k_ic_root_name) == k_ic_root_this;
				};

				// The words its paths reach before one that is left, which leads nowhere here: a loop's head is one
				std::vector<bool> reached(words, false), joins(words, false), left(words, false);
				std::vector<const reg_inline_site*> inner(words, nullptr);
				std::vector<const reg_inline_site*> nested;
				bool enters = false;
				for (const reg_inline_site& site : code.inline_sites) {
					const bool taken = site.copied && cand.nests && cand.nests(site);
					if (taken) { nested.push_back(&site); }
					for (uint32_t w = site.entry_pc; w < site.end_pc; ++w) { if (taken) { inner[w] = &site; } else { left[w] = true; } }
				}
				for (uint32_t w = 0; w < words; w += !left[w] && reg_op_two_words(code.code[w].op()) ? 2 : 1) {   // a site given back has a jump over the first of its words
					if (const uint32_t to = left[w] ? k_invalid_u32 : branch_of(code, w); to <= w) { left[to] = true; }
				}
				uint32_t size = 0;
				bool returns = false;
				for (std::vector<uint32_t> ways{ 0 }; !ways.empty();) {
					const uint32_t w = ways.back();
					ways.pop_back();
					if (reached[w]) { continue; }
					reached[w] = true;
					const reg_insn word = code.code[w].alone();
					const reg_op op = word.op();
					++size;
					if (left[w]) { continue; }
					if (op == reg_op::r_ret_s || op == reg_op::r_ret_v || op == reg_op::r_ret_void || op == reg_op::r_halt) {
						left[w] = !lands(op) || refuses_whole(w);
						returns = returns || !left[w];
						continue;
					}
					const uint32_t width = reg_op_two_words(op) ? 2 : 1, to = branch_of(code, w);
					// a leaf it holds stands: its receiver is this body's own, which the site's guard asked, and its callee is the one a probe finds (reg_leaf_probes)
					const bool drops = ((op == reg_op::r_guard_class || op == reg_op::r_guard_probe) && inner[w]) ||
					                   (op == reg_op::r_probe_callee && std::any_of(nested.begin(), nested.end(), [&](const reg_inline_site* leaf) { return leaf->call_row == word.bx(); }));
					const bool binds = op == reg_op::r_arr_get_v && to != k_invalid_u32;
					if ((!drops && copied_operands(code, w) == k_left && !stores_in_local(word)) || refuses_whole(w) || leaves_parameter(w) || w + width >= words || (to != k_invalid_u32 && to >= words) || (binds && to != w + 2)) { left[w] = true; continue; }
					size += width - 1;
					enters = enters || op == reg_op::r_leaf_base;
					if (op != reg_op::r_jmp) { ways.push_back(w + width); }
					if (to != k_invalid_u32) { ways.push_back(to); joins[to] = true; }
				}
				const auto steals = [](reg_insn word) { return word.op() == reg_op::r_mov_v && (word.c() & k_mov_steal); };
				// What the word at w leaves in its register is the function's result: only the end of a leaf this body holds, or of an arm, stands between
				const auto returned = [&](uint32_t w) {
					uint8_t reg = code.code[w].a();
					for (w += reg_op_two_words(code.code[w].op()) ? 2 : 1; w < words && !left[w]; ++w) {
						const reg_insn word = code.code[w].alone();
						if (word.op() == reg_op::r_ret_v) { return word.a() == reg; }
						if (word.op() == reg_op::r_jmp) { w = branch_of(code, w) - 1; }
						else if (steals(word) && word.b() == reg) { reg = word.a(); }
						else if (word.op() != reg_op::r_leaf_base && (word.op() != reg_op::r_kill_regs || rewrites(word, reg))) { return false; }
					}
					return false;
				};
				// The receiver itself returned, where nothing behind the call asks for it: `return this;` ends the leaf as a method's that returns nothing
				const auto receiver_returned = [&](uint32_t w) {
					if (post_op != 1 || w + 2 >= words || reached[w + 1] || reached[w + 2] || code.code[w + 2].op() != reg_op::r_ret_v) { return false; }
					const vm_instruction& cast = source.code[code.source_ips[w + 1]];
					if (code.code[w].op() != reg_op::r_extended || source.code[code.source_ips[w]].op != opcode::op_this || cast.op != opcode::op_cast) { return false; }
					const auto* const named = static_cast<const cast_expr*>(source.nodes[cast.a].get());
					return named->by_reference && source.member_class && named->target->equals(*source.member_class->get_type_info()) && (!cand.return_type || named->target->equals(*cand.return_type));
				};
				if (by_reference) {   // what it returns is named by a word that makes a reference to a field or an element; any other return is the callee's
					returns = false;
					for (uint32_t w = 0; w < words; ++w) {
						if (!reached[w]) { continue; }
						const reg_insn word = code.code[w].alone();
						if (left[w]) { left[w] = !receiver_returned(w); }
						else if (word.op() == reg_op::r_ret_v) { left[w] = !of_type || word.a() < code.operand_base; continue; }
						else if (steals(word) || !rewrites(word, word.a()) || !returned(w)) { continue; }
						else { left[w] = !of_type || (word.op() != reg_op::r_this_ref && !(word.op() == reg_op::r_arr_get_v && (code.word_notes[w] & index_flag_lvalue_shape))); }
						returns = returns || !left[w];
					}
				}
				// A vector goes back where the word ahead of the return makes it: any other may be a parameter's or one that is shared
				if (vector) {
					returns = false;
					for (uint32_t w = 0; w < words; ++w) {
						if (!reached[w] || left[w] || code.code[w].op() != reg_op::r_ret_v) { continue; }
						left[w] = w < 2 || !reached[w - 2] || joins[w] || code.code[w - 2].op() != reg_op::r_vec_make || code.code[w - 2].a() != code.code[w].a() || code.code[w - 2].b() != cand.return_vector;
						returns = returns || !left[w];
					}
				}
				// The arguments the leaf asks for components alone are not made: it reads the numbers, from the last argument back
				bool apart[16]{};
				uint32_t parts_kept = 0;
				for (size_t v = 0; v < vectors.size(); ++v) {
					const uint32_t k = vectors[v].argument;
					bool reads = v == 0 || apart[vectors[v - 1].argument];
					for (uint32_t w = 0; w < words && reads; ++w) { reads = !reached[w] || left[w] || reads_components(code, w, static_cast<uint8_t>(k), cand.vector_kinds[k]); }
					apart[k] = reads;
					if (reads) { parts_kept += vectors[v].word.c() & k_make_count; }
				}
				vectors.resize(static_cast<size_t>(std::count(std::begin(apart), std::end(apart), true)));
				for (uint32_t k = 0; k < argc; ++k) { if ((cand.vector_references >> k & 1u) && !apart[k]) { return false; } }
				if (top + parts_kept > k_reg_limit) { return false; }
				constexpr uint32_t k_leaves_words = 768;
				if (!returns || size > inliner_->word_cutoff || inline_words_emitted_ + size > k_leaves_words) { return false; }

				std::vector<uint32_t> constants(source.constants.size(), k_invalid_u32);
				uint8_t lent[16];
				std::fill(std::begin(lent), std::end(lent), k_reg_none);
				for (uint32_t k = 0; k < argc; ++k) {
					if (names[k]) { if (cand.named_arguments[k].how == way::lent) { lent[k] = static_cast<uint8_t>(named[k]); } }
					else if (args[k].at == operand::where::local && !args[k].through && !need_i2f[k] && !asks[k]) { lent[k] = args[k].reg; }
				}
				bool based = enters;   // some local of it may hold a value that is let go
				for (uint32_t k = 0; k < argc; ++k) { based = based || ((names[k] || (cand.vector_kinds[k] && !apart[k])) && lent[k] == k_reg_none); }
				bool writes_locals = false;   // a store through a T& parameter, which a reader of the local under another name must not see early
				bool writes_elsewhere = false;   // a word may write what a receiver below the call is found from
				bool replaces = false;   // a word may put an object or a container where another stands
				bool ends_values = false;   // a word may end what a field or a reference names, or point an inline element's view at another one
				for (uint32_t r = 0; r < code.frame_slots; ++r) { based = based || (r >= argc && code.slot_kinds[r] == reg_slot_kind::managed); }
				for (uint32_t w = 0; w < words; ++w) {
					if (!reached[w] || left[w]) { continue; }
					const reg_insn word = code.code[w].alone();
					switch (word.op()) {
					case reg_op::r_mov_v: case reg_op::r_decl_v: case reg_op::r_this_ref: case reg_op::r_ret_s: case reg_op::r_ret_v: case reg_op::r_ret_void: case reg_op::r_halt: case reg_op::r_extended: break;   // its own registers and its return
					case reg_op::r_this_step: case reg_op::r_this_compound: writes_elsewhere = true; break;   // a number or a text over one
					case reg_op::r_this_set_v: writes_elsewhere = replaces = ends_values = true; break;   // a handle over one too
					default:
						if (!writes_registers(word.op())) { writes_elsewhere = replaces = true; }
						break;
					}
					switch (word.op()) {
					case reg_op::r_elem_put: case reg_op::r_arr_set_v: case reg_op::r_arr_get_v: case reg_op::r_deref_v: case reg_op::r_deref_k: case reg_op::r_deref_top: case reg_op::r_field_path_set: ends_values = true; break;
					default: break;
					}
					const uint32_t part_of = word.op() == reg_op::r_field_path_set && !(code.ic_sites[word.bx()].flags & k_ic_root_name) ? code.ic_sites[word.bx()].obj_reg : k_invalid_u32;   // a store into a part of what the register holds
					for (uint32_t k = 0; k < argc; ++k) {
						if (!rewrites(word, static_cast<uint8_t>(k)) && (names[k] || part_of != k)) { continue; }
						if (names[k]) {
							writes_locals = true;
							for (uint32_t other = 0; other < argc; ++other) {   // a handle over the one another T& reads its object through: a call binds the object
								if (other != k && names[other] && cand.named_arguments[other].members && named[other] == named[k]) { return false; }
							}
							continue;
						}
						lent[k] = k_reg_none;
						based = based || code.slot_kinds[k] == reg_slot_kind::managed;
						ends_values = ends_values || code.slot_kinds[k] == reg_slot_kind::managed;
					}
					if ((word.op() == reg_op::r_load_k_s || word.op() == reg_op::r_load_k_v || word.op() == reg_op::r_load_k_eq) && constants[word.bx()] == k_invalid_u32) {
						constants[word.bx()] = inliner_->add_constant(source.constants[word.bx()]);
						if (constants[word.bx()] == 0xFFFFu) { return false; }
					}
				}
				for (uint32_t k = 0; writes_locals && k < argc; ++k) { if (!names[k]) { lent[k] = k_reg_none; } }
				bool later[16]{};   // a placed argument whose value does where the leaf runs, since nothing there takes its place: the leaf's exit binds it
				for (uint32_t k = 0; !writes_locals && k < argc; ++k) {
					const reg_named_argument& arg = cand.named_arguments[k];
					const bool holds = arg.kind ? arg.kind == script_value::TYPEID_OBJECT || arg.kind == script_value::TYPEID_ARRAY || arg.kind == script_value::TYPEID_MAP : cand.param_cds[k] != nullptr;
					later[k] = names[k] && arg.how == way::placed && (arg.kind || holds) && (src_->call_sites[out_->call_runtime[cs_idx].site_idx].arguments_stay >> k & 1u) && !(holds ? replaces : writes_elsewhere);
				}
				for (uint32_t w = 0; inliner_->exit_every && w < words; ++w) {
					if (reached[w] && !(inner[w] && !code.copied_words.empty() && !code.copied_words[w].stands()) && ++words_copied_ % inliner_->exit_every == 0) { left[w] = true; }
				}

				// From here on the site is taken
				const std::vector<operand> before = elements.empty() ? std::vector<operand>{} : stack_;
				if (unfetched) {   // the call's operands fetch themselves where they are materialized
					out_->code.resize(out_->code.size() - unfetched);
					words_gone();
					out_->source_ips.resize(out_->code.size());
					last_fetch_ = prior_fetch_ = SIZE_MAX;
					std::copy(live.begin(), live.end(), stack_.begin() + static_cast<std::ptrdiff_t>(recv_depth));
				}
				for (const made_vector& v : vectors) {
					assert(v.pc + 2 == out_->code.size());
					out_->code.resize(v.pc);
					out_->source_ips.resize(v.pc);
				}
				uint32_t moved = 0;
				for (made_vector& v : vectors) {   // each number out of the way of the leaf and of the arguments behind it, as the vector would have rounded it
					uint32_t registers = 0;
					for (uint32_t i = 0; i < (v.word.c() & k_make_count); ++i) {
						const uint8_t from = static_cast<uint8_t>(v.registers.raw >> 8 * i);
						const bool own = (v.word.c() & k_make_own) != 0;
						const uint8_t to = own && from < operand_base_ && !writes_locals ? from : static_cast<uint8_t>(top + moved++);
						if (to != from) { emit(own ? reg_insn::abc(reg_op::r_mov_s, to, from) : reg_insn::abc(reg_op::r_narrow_f, to, from), ip); }
						registers |= static_cast<uint32_t>(to) << 8 * i;
					}
					v.registers = reg_insn{ registers };
					v.word = reg_insn::abc(reg_op::r_vec_make, static_cast<uint8_t>(base + v.argument), v.word.b(), static_cast<uint8_t>((v.word.c() & k_make_count) | k_make_own));
				}
				if (!vectors.empty()) { last_writer_ = k_invalid_u32; }
				if (writes_elsewhere || writes_locals) { keep_receivers(ip); }
				for (size_t i = 0; i < recv_depth; ++i) {   // plain scalars stay where they are, but a local the call names, which its callee may take by reference
					const operand& e = stack_[i];
					const bool stays = e.at == operand::where::position || (e.at == operand::where::local && !writes_locals && !e.through && e.kind != vkind::unknown && std::find(named.begin(), named.end(), e.reg) == named.end()) ||
					                   (e.at == operand::where::imm && !e.by_constant());
					if (!stays) { materialize(i, ip); }
				}
				// The receiver is read where it is, and its position left empty, unless it stands there or the leaf could end it
				if (is_method && ends_values && (live[0].at == operand::where::field || live[0].through)) {
					materialize(recv_depth, ip);
					live[0] = stack_[recv_depth];
				}
				const bool held = is_method && live[0].at == operand::where::position, holds = based || held;
				for (uint32_t k = 0; k < argc; ++k) {
					const operand& arg = stack_[base_depth + k];
					const bool fetched = cand.vector_kinds[k] && (arg.at == operand::where::field || arg.at == operand::where::name || arg.through);
					if (names[k] ? lent[k] != k_reg_none : arg.at != operand::where::compare && !fetched && !(asks[k] && (arg.at == operand::where::field || arg.at == operand::where::imm || arg.through))) { continue; }
					materialize(base_depth + k, ip);
					args[k] = stack_[base_depth + k];
				}
				for (const element_words& e : elements) {
					const auto as = [](reg_insn word, reg_op op) { return reg_insn{ (word.raw & ~0xFFu) | static_cast<uint32_t>(op) }; };
					const reg_op fetched = e.fetch.op();
					if (fetched != reg_op::r_halt) { out_->code[e.pc - 1] = as(e.fetch, fetched == reg_op::r_name_index ? reg_op::r_name_index_s : fetched == reg_op::r_this_index ? reg_op::r_this_index_s : reg_op::r_deref_index_s); }
					out_->code[e.pc] = as(e.read, guarded_kind(e.ip) == vkind::int_kind ? reg_op::r_arr_get_si : reg_op::r_arr_get_sf);
					mark_element(e.pc, false, 0);
					note_exit(e.pc, e.ip + 1, std::vector<operand>(before.begin(), before.begin() + static_cast<std::ptrdiff_t>(e.depth + 1)));
				}
				inline_max_reg_ = std::max(inline_max_reg_, top + moved);
				if (next_skip != k_invalid_u32) { skip_ip_ = next_skip; }
				std::vector<operand> twin_stack = stack_;
				const uint16_t inline_idx = static_cast<uint16_t>(out_->inline_sites.size());
				const uint32_t entry_pc = static_cast<uint32_t>(out_->code.size());
				const uint32_t callee_ip_base = static_cast<uint32_t>(out_->inline_callee_ips.size());

				// what the site rests on, asked while nothing of it has run: anything else is the twin's
				const auto enter = [&](reg_insn word) {
					out_->inline_callee_ips.push_back(code.source_ips[0]);
					return emit(word, ip);
				};
				if (!is_method && (out_->call_sites[cs_idx].flags & k_rcall_probed)) { enter(reg_insn::abc(reg_op::r_guard_probe, out_->call_sites[cs_idx].callee_reg)); }   // a method's probe looks up and keeps nothing
				for (uint32_t k = 0; k < argc; ++k) {
					const uint8_t at = static_cast<uint8_t>(base + k);
					if (names[k]) { continue; }
					if (args[k].captured && args[k].kind != vkind::unknown) { enter(reg_insn::abc(reg_op::r_guard_kind, at, typeid_of_scalar(args[k].kind), at)); }
					if (asks[k]) { enter(reg_insn::abc(reg_op::r_guard_kind, args[k].at == operand::where::local ? args[k].reg : at, asks[k], at)); }
					if (cand.vector_kinds[k] && !apart[k] && args[k].at == operand::where::position && args[k].made == k_invalid_u32) { enter(reg_insn::abc(reg_op::r_guard_ref, at, k_reg_none, cand.vector_kinds[k])); }
				}
				const auto ask_reference = [&](uint32_t k) {
					const reg_named_argument& arg = cand.named_arguments[k];
					const vkind known = arg.how == way::lent && plain_[named[k]] ? kind_of_slot(named[k]) : vkind::unknown;
					if (arg.kind && known != vkind::unknown && typeid_of_scalar(known) == arg.kind) { return; }
					const uint32_t pc = enter(reg_insn::abc(reg_op::r_guard_ref, lent[k] != k_reg_none ? lent[k] : static_cast<uint8_t>(base + k), static_cast<uint8_t>(k), arg.how == way::placed && !later[k] ? k_ref_placed : static_cast<uint8_t>(arg.kind | (arg.members ? k_ref_members : 0))));
					copies_.push_back({ pc, 0, inline_idx, 0 });   // it names its site
				};
				uint32_t guard_rel_word = k_invalid_u32;
				if (cand.expected_cd) {   // a method's frame has the receiver for its `this` from here to the leaf's end
					const uint8_t receiver = !is_method ? k_reg_none : live[0].at == operand::where::field ? k_reg_field : held ? position(recv_depth) : live[0].reg;
					enter(reg_insn::abx(reg_op::r_guard_class, receiver, inline_idx));
					guard_rel_word = emit_operand_word(reg_insn::rel(0), ip);
					out_->inline_callee_ips.push_back(code.source_ips[0]);
				}
				// a bind lets go of the copy its argument's load left at the position, in the parameters' order, and judges what the names refer to behind that: a
				// copy may be all that keeps an object, and its destructor may end another's element. So the call has to be this function's by now: where one is
				// refused it binds the same parameters again
				for (uint32_t k = 0; k < argc; ++k) {
					if (!names[k]) { continue; }
					if (cand.named_arguments[k].how == way::placed && !later[k]) { ask_reference(k); }
					else if (lent[k] != k_reg_none && stack_[base_depth + k].at == operand::where::position) { enter(reg_insn::abc(reg_op::r_kill_regs, static_cast<uint8_t>(base + k), 1)); }
				}
				for (uint32_t k = 0; k < argc; ++k) { if (names[k] && (cand.named_arguments[k].how != way::placed || later[k])) { ask_reference(k); } }
				// ... then the arguments, each at its parameter's register or read where it is
				for (uint32_t k = 0; k < argc; ++k) {
					const uint8_t at = static_cast<uint8_t>(base + k);
					const operand& arg = args[k];
					if (names[k] || lent[k] != k_reg_none || asks[k]) { continue; }
					if (arg.at == operand::where::imm) {
						if (arg.kind == vkind::bool_kind) { enter(reg_insn::abc(reg_op::r_load_b, at, arg.imm ? 1 : 0)); }
						else if (arg.by_constant()) { enter(reg_insn::abx(reg_op::r_load_k_v, at, static_cast<uint16_t>(c_.code[arg.ip].a))); }
						else { enter(reg_insn::asbx(reg_op::r_load_i16, at, static_cast<int16_t>(arg.imm))); }
						if (need_i2f[k]) { enter(reg_insn::abc(reg_op::r_i2f, at, at)); }
					} else if (need_i2f[k]) {
						enter(reg_insn::abc(reg_op::r_i2f, at, arg.at == operand::where::local ? arg.reg : at));
					} else if (arg.at == operand::where::local) {
						enter(reg_insn::abc(arg.kind == vkind::unknown ? reg_op::r_mov_v : reg_op::r_mov_s, at, arg.reg));
					}
				}
				if (based) { enter(reg_insn::abc(reg_op::r_leaf_base, static_cast<uint8_t>(callee_base))); }

				struct fixup { uint32_t word; uint32_t to; uint8_t form; };   // 0 a jump, 1 a short one, 2 a word of its own, 3 an ELEM_PUT's count
				std::vector<fixup> fixups;
				std::vector<uint32_t> word_pc(words + 1, 0), ends;
				std::vector<uint32_t> name_rows(code.name_rows.size(), k_invalid_u32), ic_rows(code.ic_sites.size(), k_invalid_u32);
				const auto at = [&](uint8_t reg) { return reg < argc && lent[reg] != k_reg_none ? lent[reg] : static_cast<uint8_t>(base + reg); };
				const auto named_row = [&](uint16_t row) {
					if (name_rows[row] == k_invalid_u32) {
						name_rows[row] = static_cast<uint32_t>(out_->name_rows.size());
						reg_name_row copy = code.name_rows[row];
						copy.forget();
						copy.node_index = k_invalid_u32;
						out_->name_rows.push_back(copy);
					}
					return static_cast<uint16_t>(name_rows[row]);
				};
				const auto member_rows = [&](uint16_t row, bool by_links) {   // a path that stores asks the callee's own rows, by the links' instructions there; VEC_WORDS' first has one where a link leads to its vector
					if (ic_rows[row] == k_invalid_u32) {
						ic_rows[row] = static_cast<uint32_t>(out_->ic_sites.size());
						for (uint32_t r = row;; ++r) {
							reg_ic_site copy = code.ic_sites[r];
							copy.cached_cd = nullptr;
							copy.cached_epoch = 0;
							copy.cached_slot = 0xFFFFFFFFu;
							if (!by_links) { copy.node_index = k_invalid_u32; }
							if (r == row) {
								if (!(copy.flags & k_ic_root_name)) { copy.obj_reg = at(copy.obj_reg); }
								if ((copy.flags & k_ic_root_name) == k_ic_root_name) { copy.root = named_row(copy.root); }
							}
							copy.flags &= k_ic_written;
							if ((copy.flags & k_ic_index) && !(copy.flags & k_ic_index_const)) { copy.member_id = at(static_cast<uint8_t>(copy.member_id)); }
							out_->ic_sites.push_back(copy);
							if (!(copy.flags & k_ic_more)) { break; }
						}
					}
					return static_cast<uint16_t>(ic_rows[row]);
				};
				uint32_t at_word = 0;
				const auto taken_whole = [&](uint32_t w) {   // the element read at w goes to a declaration or a return, which copies it: no place is asked for
					const uint32_t next = w + 1 < words && code.code[w + 1].op() == reg_op::r_jmp ? branch_of(code, w + 1) : w + 1;
					return next < words && !left[next] && (code.code[next].op() == reg_op::r_decl_v || (code.code[next].op() == reg_op::r_ret_v && !by_reference)) && code.code[next].a() == code.code[w].a();
				};
				const auto put = [&](reg_insn word) {
					const uint32_t pc = emit(word, ip);
					const uint32_t callee_ip = inner[at_word] ? code.inlined_ip(*inner[at_word], at_word) : code.source_ips[at_word];
					const reg_insn from = code.code[at_word];
					uint8_t flags = from.op() != reg_op::r_arr_get_v ? uint8_t{0} : code.word_notes[at_word] & (taken_whole(at_word) ? k_note_flags & ~index_flag_lvalue_shape : k_note_flags);
					if (by_value && from.op() == reg_op::r_arr_get_v && returned(at_word)) { flags |= index_flag_transient_read; }
					out_->inline_callee_ips.push_back(callee_ip);
					copies_.push_back({ pc, at_word, inline_idx, static_cast<uint8_t>(k_note_copied | flags) });
					return pc;
				};
				const auto put_behind = [&](reg_insn word) {   // the rest of a return, which cannot start over
					const uint32_t pc = put(word);
					copies_.back().word = k_invalid_u32;
					return pc;
				};
				const auto lets_go = [&] {   // what its locals hold, as its frame's return does; the frame has its own `this` again; and what it was called on dies in the caller
					if (based && code.frame_slots) { put_behind(reg_insn::abc(reg_op::r_kill_regs, static_cast<uint8_t>(base), static_cast<uint8_t>(code.frame_slots))); }
					if (based || is_method) { put_behind(reg_insn::abc(reg_op::r_leaf_base, static_cast<uint8_t>(operand_base_), static_cast<uint8_t>(own_this))); }
					if (held) {
						put_behind(reg_insn::abc(reg_op::r_kill_regs, static_cast<uint8_t>(base - 1), 1));
						out_->inline_callee_ips.back() = k_invalid_u32;
					}
				};
				const auto put_second = [&](reg_insn word) {
					out_->inline_callee_ips.push_back(out_->inline_callee_ips.back());
					return emit_operand_word(word, ip);
				};
				const bool over_value = post_op == 2 && raw_[ret_dst] == reg_slot_kind::managed;   // a compiler temp may still hold one
				// `T& x = f(i);`: an element read that f returns names x itself, and its way goes past the declaration's own word, which stands behind the call for
				// every other way out
				size_t declares = place && post_op == 0 && ip + 2 < c_.code.size() && !targets_[ip + 1] && c_.code[ip + 1].op == opcode::op_decl_ref_value &&
				                  std::all_of(stack_.begin(), stack_.begin() + static_cast<std::ptrdiff_t>(recv_depth), [](const operand& e) { return e.at == operand::where::position; })
				                  ? slot_of(*static_cast<const variable_decl*>(c_.nodes[c_.code[ip + 1].a].get())) : SIZE_MAX;
				if (declares >= 0x80u || declares >= frame_slots_) { declares = SIZE_MAX; }
				uint32_t result_word = k_invalid_u32;   // the last word written, where a value for a position is all it leaves
				vkind result_kind = vkind::unknown;
				for (uint32_t w = 0; w < words; ++w) {
					word_pc[w] = static_cast<uint32_t>(out_->code.size());
					if (!reached[w]) { continue; }
					const reg_insn word = code.code[w].alone();
					const reg_op op = word.op();
					const uint32_t width = reg_op_two_words(op) ? 2 : 1;
					at_word = w;
					if (joins[w]) { result_word = k_invalid_u32; }
					const uint32_t made = result_word;
					const vkind of_kind = result_kind;
					result_word = k_invalid_u32;
					if (left[w]) { put(reg_insn::abc(reg_op::r_leaf_exit, 0)); continue; }
					if (op == reg_op::r_vec_words || op == reg_op::r_field_get_ic) {
						const reg_ic_site& row = code.ic_sites[word.bx()];
						if (!(row.flags & k_ic_root_name) && row.obj_reg < argc && apart[row.obj_reg]) {
							const uint32_t parts = std::find_if(vectors.begin(), vectors.end(), [&](const made_vector& v) { return v.argument == row.obj_reg; })->registers.raw;
							if (op == reg_op::r_field_get_ic) {
								result_word = put(reg_insn::abc(reg_op::r_mov_s, at(word.a()), static_cast<uint8_t>(parts >> 8 * component_read(cand.vector_kinds[row.obj_reg], row.component))));
								result_kind = made_kind(code, word);
							} else {
								const uint32_t land = row.scalar_kinds, first = land >> k_words_first_shift & 3;
								for (uint32_t i = 0; i < (land >> k_words_count_shift & 7); ++i) { put(reg_insn::abc(reg_op::r_mov_s, at(static_cast<uint8_t>((land & 0xFF) + i)), static_cast<uint8_t>(parts >> 8 * (first + i)))); }
							}
							continue;
						}
					}
					const bool next_left = w + width < words && left[w + width];
					const uint32_t to = branch_of(code, w);
					const uint8_t a = at(word.a());
					switch (op) {
					case reg_op::r_guard_class: case reg_op::r_guard_probe: case reg_op::r_probe_callee:
						break;
					case reg_op::r_this_ref: {
						if (!by_value || !returned(w)) { put(reg_insn::abc(op, a, word.b())); }
						else if (const uint8_t kind = typeid_of(declared)) {
							result_word = put(reg_insn::abc(reg_op::r_this_get_k, a, word.b(), kind));
							result_kind = declared;
						} else { put(reg_insn::abx(reg_op::r_this_get_v, a, word.b())); }
						break;
					}
					case reg_op::r_ret_s: case reg_op::r_ret_v: {
						if (place || vector) {
							const bool direct = !holds && !over_value && post_op != 1 && made != k_invalid_u32 && out_->code[made].a() == a;
							if (direct) { out_->code[made] = reg_insn{ (out_->code[made].raw & ~0x0000FF00u) | static_cast<uint32_t>(ret_dst) << 8 }; }
							lets_go();
							if (post_op == 1) {
								put_behind(reg_insn::abc(reg_op::r_kill_regs, a, 1));
								out_->inline_callee_ips.back() = k_invalid_u32;
							} else if (!direct) { put_behind(reg_insn::abc(reg_op::r_mov_v, ret_dst, a, k_mov_steal)); }
							ends.push_back(put_behind(reg_insn::sj(reg_op::r_jmp, 0)));
							break;
						}
						const uint8_t reg = word.a();
						const bool computed = made != k_invalid_u32 && reg >= code.operand_base && (out_->code[made].a() == a);
						const vkind has = computed ? of_kind : kind_of_register(code, reg);
						const bool direct = !holds && !over_value && post_op != 1;
						uint8_t from = a;
						if (has == vkind::unknown && (wanted != vkind::unknown || op == reg_op::r_ret_v)) {   // text, a handle or an object is the callee's to return
							const uint8_t dst = direct ? ret_dst : static_cast<uint8_t>(from >= callee_base ? from : callee_base);
							put(reg_insn::abc(reg_op::r_guard_kind, from, wanted == vkind::unknown ? k_guard_plain : typeid_of_scalar(wanted), dst));
							from = dst;
						} else if (wanted != vkind::unknown && has != wanted) {
							if (declared == vkind::float_kind && has == vkind::int_kind) {
								const uint8_t dst = direct ? ret_dst : static_cast<uint8_t>(callee_base);
								if (post_op != 1) { put_behind(reg_insn::abc(reg_op::r_i2f, dst, from)); }
								from = dst;
							} else {
								put(reg_insn::abc(reg_op::r_leaf_exit, 0));
								break;
							}
						} else if (direct && computed) {   // computed for the return: into the result itself
							out_->code[made] = reg_insn{ (out_->code[made].raw & ~0x0000FF00u) | static_cast<uint32_t>(ret_dst) << 8 };
							from = ret_dst;
						}
						if (based && post_op != 1 && from >= base && from < base + code.frame_slots) {   // a local, let go with the others
							put_behind(reg_insn::abc(reg_op::r_mov_s, static_cast<uint8_t>(callee_base), from));
							from = static_cast<uint8_t>(callee_base);
						}
						lets_go();
						if (post_op != 1 && from != ret_dst) { put_behind(reg_insn::abc(over_value ? reg_op::r_mov_t : reg_op::r_mov_s, ret_dst, from)); }
						ends.push_back(put_behind(reg_insn::sj(reg_op::r_jmp, 0)));
						break;
					}
					case reg_op::r_ret_void: case reg_op::r_halt: case reg_op::r_extended:   // receiver_returned
						lets_go();
						if (post_op != 1) { put_behind(reg_insn::abc(reg_op::r_load_null, ret_dst)); }
						ends.push_back(put_behind(reg_insn::sj(reg_op::r_jmp, 0)));
						break;
					case reg_op::r_jmp:
						fixups.push_back({ put(word), to, 0 });
						break;
					case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_jtrue_v: case reg_op::r_jfalse_v:
						fixups.push_back({ put(reg_insn::asbx(op, a, 0)), to, 1 });
						break;
					case reg_op::r_load_k_s: case reg_op::r_load_k_v: case reg_op::r_load_k_eq:
						put(reg_insn::abx(op == reg_op::r_load_k_eq && next_left ? reg_op::r_load_k_v : op, a, static_cast<uint16_t>(constants[word.bx()])));
						break;
					// a fetch that does the read behind it where the container lives is the fetch alone where that read is left
					case reg_op::r_name_index: case reg_op::r_name_index_s: case reg_op::r_get_name: case reg_op::r_set_name:
						put(reg_insn::abx(op != reg_op::r_set_name && next_left ? reg_op::r_get_name : op, a, named_row(word.bx())));
						break;
					case reg_op::r_this_index: case reg_op::r_this_index_s: case reg_op::r_this_index_t:
						if (next_left || (op == reg_op::r_this_index_t && w + 2 < words && left[w + 2])) { put(reg_insn::abx(reg_op::r_this_get_v, a, word.b())); }
						else { put(reg_insn::abc(op, a, word.b(), op == reg_op::r_this_index_t ? word.c() : at(word.c()))); }
						break;
					case reg_op::r_deref_index: case reg_op::r_deref_index_s:
						put(next_left ? reg_insn::abc(reg_op::r_deref_v, a, at(word.b())) : reg_insn::abc(op, a, at(word.b()), at(word.c())));
						break;
					case reg_op::r_size:
						put((word.c() & k_size_from) >= k_size_reference && next_left ? reg_insn::abc(reg_op::r_leaf_exit, 0) : reg_insn::abc(op, a, copied_operands(code, w) & 2 ? at(word.b()) : word.b(), word.c()));
						break;
					case reg_op::r_field_get_ic: case reg_op::r_field_path:
						put(reg_insn::abx(op, a, member_rows(word.bx(), false)));
						break;
					case reg_op::r_decl_v:
						put(reg_insn::abc(reg_op::r_guard_kind, a, declares_plain(code, w), at(word.b())));
						break;
					case reg_op::r_vec_words: case reg_op::r_vec_put: {
						const uint16_t row = member_rows(word.bx(), true);
						uint32_t& land = out_->ic_sites[row].scalar_kinds;
						const uint32_t named = std::exchange(land, op == reg_op::r_vec_put ? 0 : land & ~0xFFu);
						for (uint32_t shift = 0; shift < (op == reg_op::r_vec_put ? 32u : 8u); shift += 8) { land |= static_cast<uint32_t>(at(static_cast<uint8_t>(named >> shift))) << shift; }
						put(reg_insn::abx(op, a, row));
						if (op == reg_op::r_vec_put) { fixups.push_back({ put_second(code.code[w + 1]), to, 2 }); }
						break;
					}
					case reg_op::r_field_path_set:
						put(reg_insn::abx(op, a, member_rows(word.bx(), true)));
						fixups.push_back({ put_second(code.code[w + 1]), to, 2 });
						break;
					case reg_op::r_ref_store:   // stores_in_local
						put(word.c() ? reg_insn::abc(reg_op::r_slot_compound, at(word.b()), a, static_cast<uint8_t>(word.c() - 1)) : reg_insn::abc(reg_op::r_store_v, a, at(word.b())));
						break;
					case reg_op::r_elem_put: {
						uint32_t how = code.code[w + 1].raw & ~(0xFu << k_put_misses_shift);
						const uint32_t from = how & k_put_from_name ? named_row(word.a()) : how & k_put_from_field ? word.a() : a;
						const uint32_t into = how & k_put_to_name ? named_row(static_cast<uint16_t>(how & 0xFFu)) : how & k_put_to_field ? how & 0xFFu : at(static_cast<uint8_t>(how));
						if (from > 0xFFu || into > 0xFFu) { break; }   // the words behind it are the statement
						how = (how & ~0xFFu) | into;
						put(reg_insn::abc(op, static_cast<uint8_t>(from), how & k_put_element ? at(word.b()) : word.b(), word.c() == k_reg_none ? k_reg_none : at(word.c())));
						fixups.push_back({ put_second(reg_insn{ how }), to, 3 });
						break;
					}
					default: {
						const uint8_t operands = copied_operands(code, w);
						const bool lends = steals(word) && word.b() < argc && lent[word.b()] != k_reg_none;   // the caller's own local keeps its value
						const uint32_t pc = put(reg_insn::abc(op, a, operands & 2 ? at(word.b()) : word.b(), lends ? static_cast<uint8_t>(word.c() & ~k_mov_steal) : operands & 4 ? at(word.c()) : word.c()));
						if (width == 2) {
							const reg_insn second = code.code[w + 1];
							const bool lands_at = op == reg_op::r_arr_set_v || op == reg_op::r_arr_compound || op == reg_op::r_math_many;
							uint32_t registers = 0;
							for (uint32_t i = 0; op == reg_op::r_vec_make && i < (word.c() & k_make_count); ++i) { registers |= static_cast<uint32_t>(at(static_cast<uint8_t>(second.raw >> 8 * i))) << 8 * i; }
							const uint32_t second_pc = put_second(op == reg_op::r_vec_make ? reg_insn{ registers } : lands_at ? reg_insn{ (second.raw & ~0xFFu) | at(static_cast<uint8_t>(second.raw)) } : second);
							if (to != k_invalid_u32) { fixups.push_back({ second_pc, to, 2 }); }
						}
						result_kind = made_kind(code, word);
						if (result_kind != vkind::unknown) { result_word = pc; }
						break;
					}
					}
					if (op == reg_op::r_load_k_s || op == reg_op::r_get_name || op == reg_op::r_field_get_ic || op == reg_op::r_field_path) {
						result_kind = made_kind(code, word);
						if (result_kind != vkind::unknown) { result_word = static_cast<uint32_t>(out_->code.size() - 1); }
					}
					if ((place && (op == reg_op::r_this_ref || op == reg_op::r_arr_get_v)) || (vector && op == reg_op::r_vec_make)) { result_word = static_cast<uint32_t>(out_->code.size() - 1); }
					if (declares != SIZE_MAX && op == reg_op::r_arr_get_v && w + 1 < words && !joins[w + 1] && !left[w + 1] && code.code[w + 1].op() == reg_op::r_ret_v && at(code.code[w + 1].a()) == a && out_->extended_ops.size() < 0xFFFF) {
						at_word = w + 1;
						const uint32_t row = static_cast<uint32_t>(out_->extended_ops.size());
						out_->extended_ops.emplace_back().subop = reg_ext_op::ext_unnamed;
						out_->source_ips[put(reg_insn::abx(reg_op::r_extended, static_cast<uint8_t>(0x80u | declares), static_cast<uint16_t>(row)))] = ip + 1;
						lets_go();
						fixups_.push_back({ put_behind(reg_insn::sj(reg_op::r_jmp, 0)), ip + 2, 0 });
						targets_[ip + 2] = true;
						out_->extended_ops[row].payload = static_cast<uint32_t>(out_->code.size());
						result_word = k_invalid_u32;
					}
				}
				if (!ends.empty() && ends.back() + 1 == out_->code.size() && ends.back() > entry_pc) {   // the last way out runs on
					const uint32_t last = ends.back();
					const bool aimed = std::any_of(fixups.begin(), fixups.end(), [&](const fixup& f) { return word_pc[f.to] == last; });
					if (!aimed) {
						ends.pop_back();
						out_->code.pop_back();
						out_->source_ips.pop_back();
						out_->inline_callee_ips.pop_back();
						copies_.pop_back();
						last_head_ = settled_ = static_cast<uint32_t>(out_->code.size() - 1);
					}
				}
				const uint32_t end_pc = static_cast<uint32_t>(out_->code.size());
				word_pc[words] = end_pc;
				for (const fixup& f : fixups) {
					const int32_t off = static_cast<int32_t>(word_pc[f.to]) - static_cast<int32_t>(f.word + 1);
					reg_insn& word = out_->code[f.word];
					if (f.form == 0) { word = reg_insn::sj(reg_op::r_jmp, off); }
					else if (f.form == 1) { word = reg_insn::asbx(word.op(), word.a(), static_cast<int16_t>(off)); }
					else if (f.form == 2) { word = reg_insn::rel(off); }
					else { word.raw = (word.raw & ~(k_put_words_mask << k_put_words_shift)) | static_cast<uint32_t>(off) << k_put_words_shift; }
				}
				for (const uint32_t end : ends) { out_->code[end] = reg_insn::sj(reg_op::r_jmp, static_cast<int32_t>(end_pc) - static_cast<int32_t>(end + 1)); }

				const vkind landed = vector || (by_reference && !by_value) ? vkind::unknown : post_op == 0 && typeid_of(declared) != 0 ? declared : predicted_result(ip, post_op);
				reg_call_site& cs = out_->call_sites[cs_idx];
				reg_call_runtime& rt = out_->call_runtime[cs_idx];
				rt.leaf = inline_idx;
				rt.post_op = post_op;
				if (is_method) { cs.recv_reg = position(recv_depth); }
				cs.arg_base = static_cast<uint8_t>(base);
				cs.ret_land = static_cast<uint16_t>(ret_dst | typeid_of(landed) << 8);
				if (post_op == 1) { cs.flags |= k_rcall_discard; }

				reg_inline_site is;
				is.entry_pc = entry_pc;
				is.end_pc = end_pc;
				is.call_source_ip = ip;
				is.callee_ip_base = callee_ip_base;
				is.callee_name_id = cand.callee_name_id;
				is.made_for = is.expected_cd = cand.expected_cd;
				is.own_this = static_cast<uint8_t>(own_this);
				if (is_method && live[0].at == operand::where::field) { is.recv_field = live[0].reg; }
				if (is_method && !held) { is.receiver = live[0].at == operand::where::field ? k_reg_field : live[0].reg; }
				is.callee_chunk = cand.callee_chunk;
				is.callee_decl = cand.callee_decl;
				is.kind = cand.kind;
				is.argc = argc;
				is.needs_class_guard = cand.needs_class_guard;
				is.copied = true;
				is.base = static_cast<uint8_t>(base);
				is.call_row = cs_idx;
				is.callee_reg = cand.callee_reg;
				is.entered = cand.entered;
				is.entry_plan = cand.entry_plan;
				for (size_t i = 0; i < recv_depth; ++i) {
					const operand& e = stack_[i];
					if (e.keep != k_invalid_u32) { is.settles.push_back(reg_insn::abx(reg_op::r_extended, 0, static_cast<uint16_t>(e.keep))); }
					if (e.at == operand::where::local) { is.settles.push_back(reg_insn::abc(reg_op::r_mov_v, position(i), e.reg)); }
					else if (e.at == operand::where::imm) { is.settles.push_back(e.kind == vkind::bool_kind ? reg_insn::abc(reg_op::r_load_b, position(i), e.imm ? 1 : 0) : reg_insn::asbx(reg_op::r_load_i16, position(i), static_cast<int16_t>(e.imm))); }
				}
				for (const made_vector& v : vectors) {
					is.settles.push_back(v.word);
					is.settles.push_back(v.registers);
					if (cand.vector_references >> v.argument & 1u) { is.settles.push_back(reg_insn::abc(reg_op::r_guard_ref, v.word.a(), k_reg_none, static_cast<uint8_t>(v.argument))); }
				}
				for (uint32_t k = 0; k < argc; ++k) { if (lent[k] != k_reg_none && !names[k]) { is.settles.push_back(reg_insn::abc(reg_op::r_mov_v, static_cast<uint8_t>(base + k), lent[k])); } }
				for (uint32_t k = 0; k < argc; ++k) {
					if (names[k] && (cand.named_arguments[k].how != way::placed || later[k])) { is.settles.push_back(reg_insn::abc(reg_op::r_guard_ref, static_cast<uint8_t>(base + k), later[k] ? static_cast<uint8_t>(base + k) : lent[k], static_cast<uint8_t>(k))); }
				}
				for (const reg_inline_site* const leaf : nested) {
					if (word_pc[leaf->entry_pc] >= word_pc[leaf->end_pc]) { continue; }
					reg_nested_leaf n;
					n.entry_pc = word_pc[leaf->entry_pc];
					n.end_pc = word_pc[leaf->end_pc];
					n.call_ip = leaf->call_source_ip;
					n.callee_name_id = leaf->callee_name_id;
					n.argc = leaf->argc;
					n.kind = leaf->kind;
					n.callee_chunk = leaf->callee_chunk;
					n.callee_decl = leaf->callee_decl;
					is.nested.push_back(std::move(n));
					is.needs_class_guard = is.needs_class_guard || leaf->needs_class_guard;
				}
				out_->leaf_levels = std::max(out_->leaf_levels, code.leaf_levels + 1);   // where it is left, the callee goes on in its own words, whose leaves ask for no depth either
				out_->inline_sites.push_back(std::move(is));

				twin_note tn;
				tn.inline_idx = inline_idx;
				tn.cs_idx = cs_idx;
				tn.ip = ip;
				tn.join_pc = end_pc;
				tn.guard_rel_word = guard_rel_word;
				tn.arg_base = static_cast<uint8_t>(base);
				tn.is_method = is_method;
				tn.twin_stack = std::move(twin_stack);
				tn.elements = std::move(elements);
				tn.vectors = std::move(vectors);
				twins_.push_back(std::move(tn));
				inline_words_emitted_ += end_pc - entry_pc;
				stack_.resize(recv_depth);
				if (post_op == 0) { push_result(ip, ret_dst, landed, by_value); }
				last_writer_ = k_invalid_u32;
				return true;
			}

			// Stage 1 / 1.5 Register-Level Leaf Inliner:
			// Inline small, acyclic, side-effect-free register bodies for direct, sibling, object-method, and read-only const T& calls
			// with zero hot-path reload check (atomic 4-byte r_jmp rewrite to out-of-line slow twin on reload).
			bool try_inline_call(uint32_t ip, uint16_t cs_idx, uint32_t argc, bool is_method) {
				return try_inline_call_impl(ip, cs_idx, argc, is_method, k_invalid_u32, nullptr);
			}

			bool try_inline_call_impl(uint32_t ip, uint16_t cs_idx, uint32_t argc, bool is_method, uint32_t probe_ip, const inline_arg_src* probed_args) {
				if (!inliner_ || !inliner_->resolve || !inliner_->add_constant || !inliner_->word_cutoff) { return false; }
				const bool is_probed = probe_ip != k_invalid_u32;
				const size_t need_stack = is_probed ? 0u : (argc + (is_method ? 1u : 0u));
				if (out_->inline_sites.size() >= 0xFFFFu || stack_.size() < need_stack || argc > 16) { return false; }
				const size_t recv_depth = stack_.size() - need_stack;
				const size_t base_depth = is_probed ? stack_.size() : (stack_.size() - argc);
				// The operands as the leaf reads them: one whose fetch is the last word written is read where it lives, and only the slow twin fetches it
				std::vector<operand> live(stack_.begin() + static_cast<std::ptrdiff_t>(recv_depth), stack_.end());
				uint32_t unfetched = 0;
				if (!is_probed && !targets_[ip]) {
					for (size_t i = live.size(); i-- > 0;) {
						if (live[i].at != operand::where::position) { continue; }
						const size_t word = unfetched == 0 ? last_fetch_ : unfetched == 1 ? prior_fetch_ : SIZE_MAX;
						if (live[i].kind != vkind::unknown || word == SIZE_MAX || word + 1 + unfetched != out_->code.size() || !fetched_unjoined(word, ip)) { break; }
						const reg_insn fetch = out_->code[word];
						if (fetch.a() != position(recv_depth + i) || (fetch.op() != reg_op::r_deref_v && !(fetch.op() == reg_op::r_this_get_v && fetch.bx() <= 0xFF))) { break; }
						live[i].at = fetch.op() == reg_op::r_deref_v ? operand::where::local : operand::where::field;
						live[i].through = fetch.op() == reg_op::r_deref_v;
						live[i].reg = fetch.op() == reg_op::r_deref_v ? fetch.b() : static_cast<uint8_t>(fetch.bx());
						live[i].ip = out_->source_ips[word];
						++unfetched;
					}
				}
				const auto argument = [&](uint32_t k) -> const operand& { return live[(is_method ? 1u : 0u) + k]; };
				const auto storage_of_leaf = [](reg_inline_vkind k) -> uint8_t {
					return static_cast<uint8_t>(k == reg_inline_vkind::plain_int ? script_value::TYPEID_INT : k == reg_inline_vkind::plain_float ? script_value::TYPEID_FLOAT
					                          : k == reg_inline_vkind::plain_bool ? script_value::TYPEID_BOOL : k == reg_inline_vkind::plain_char ? script_value::TYPEID_CHAR : 0);
				};
				const auto kind_of_storage = [](uint8_t storage) -> vkind {
					return storage == script_value::TYPEID_INT ? vkind::int_kind : storage == script_value::TYPEID_FLOAT ? vkind::float_kind
					     : storage == script_value::TYPEID_BOOL ? vkind::bool_kind : storage == script_value::TYPEID_CHAR ? vkind::char_kind : vkind::unknown;
				};
				uint8_t recv_guard_reg = k_reg_none;
				if (is_method) {
					const operand& recv_op = live[0];
					if (recv_op.at == operand::where::local) { recv_guard_reg = recv_op.reg; }
					else if (recv_op.at == operand::where::field) { recv_guard_reg = k_reg_field; }
					else if (recv_op.at == operand::where::position) { recv_guard_reg = position(recv_depth); }
					else { return false; }
				}
				const uint32_t site_idx = out_->call_runtime[cs_idx].site_idx;
				reg_inline_candidate cand;
				if (!inliner_->resolve(site_idx, argc, is_method, cand)) { return false; }
				if (!cand.callee_reg || !cand.callee_chunk || !cand.callee_reg->source) { return false; }
				const reg_chunk& crc = *cand.callee_reg;
				const chunk& csrc = *cand.callee_chunk;
				if (crc.body_words == 0) { return false; }
				if (csrc.needs_frame_env || holds_class_value(csrc, crc.slot_kinds) || !csrc.yield_sites.empty()) { return false; }
				if (cand.param_kinds.size() != argc || cand.param_cds.size() != argc || cand.return_kind == reg_inline_vkind::unsupported) { return false; }
				// An int or a float element given as an argument is read for its value where the last words ahead of the call read it: the callee takes no int&.
				// The twin's call may be another function's, which takes one: it reads the element again
				std::vector<element_words> elements;
				std::vector<made_vector> vectors;   // the last argument's first, each made right ahead of the one before it here
				for (size_t k = is_probed || targets_[ip] ? 0 : argc, tail = out_->code.size() - unfetched; k-- > 0;) {
					const size_t i = live.size() - argc + k;
					if (live[i].at != operand::where::position) { continue; }
					if (cand.vector_kinds[k] && elements.empty() && live[i].made != k_invalid_u32 && live[i].made + 2 == tail && fetched_unjoined(live[i].made, ip) &&
					    out_->code[live[i].made].b() == cand.vector_kinds[k]) {
						made_vector v;
						v.argument = static_cast<uint32_t>(k);
						v.pc = live[i].made;
						v.ip = out_->source_ips[v.pc];
						v.word = out_->code[v.pc];
						v.registers = out_->code[v.pc + 1];
						bool stand = true;   // a later argument's words may have taken the positions its numbers stood at
						for (uint32_t c = 0; c < (v.word.c() & k_make_count); ++c) { stand = stand && (vectors.empty() || static_cast<uint8_t>(v.registers.raw >> 8 * c) < operand_base_); }
						if (!stand) { break; }
						vectors.push_back(v);
						tail = v.pc;
						continue;
					}
					if (names_its_argument(cand.param_kinds[k])) { break; }
					const uint8_t at = position(recv_depth + i);
					element_words e;
					e.depth = recv_depth + i;
					e.pc = static_cast<uint32_t>(tail - 1);
					e.ip = out_->source_ips[e.pc];
					e.read = out_->code[e.pc];
					e.argument = out_->element_argument(e.pc);
					const vkind kind = guarded_kind(e.ip);
					const uint8_t container = e.read.b(), index = e.read.c();
					if (e.argument != (static_cast<uint32_t>(cs_idx) << 8 | (k + 1)) || e.read.op() != reg_op::r_arr_get_v || (kind != vkind::int_kind && kind != vkind::float_kind) || !array_element(site_idx, k)) { break; }
					if (index >= operand_base_ && (index != at + 1 || k + 1 != argc)) { break; }   // a later operand's position
					if (container == at) {
						e.fetch = out_->code[e.pc - 1];
						e.fetch_ip = out_->source_ips[e.pc - 1];
						if (held_fetch(e.fetch).op() == reg_op::r_halt || e.fetch.a() != at) { break; }
					} else if (container >= operand_base_) {
						break;
					}
					tail = e.pc - (container == at ? 1u : 0u);
					if (!fetched_unjoined(tail, ip)) { break; }
					live[i].kind = kind;
					elements.push_back(e);
				}
				// Exact argument kind matching (Constraint 4) + const T& arg slot assignment
				bool need_i2f[16]{};
				uint8_t asked_kind[16]{};   // an argument of no known kind: the storage kind GUARD_KIND lands it under
				vkind given_kind[16]{};
				uint8_t arg_slot_of_param[16];
				std::fill(std::begin(arg_slot_of_param), std::end(arg_slot_of_param), uint8_t{0xFFu});
				uint8_t param_of_arg_slot[2]{ 0xFFu, 0xFFu };
				const class_definition* arg_cd[2]{ nullptr, nullptr };
				uint16_t arg_min_slots[2]{ 0, 0 };
				uint8_t ref_arg_count = 0;
				bool replaced = false;   // a T& over a handle, a var or an array a later argument may put another in: only a copy that binds it after them may stand
				for (uint32_t k = 0; k < argc; ++k) {
					const reg_inline_vkind want = cand.param_kinds[k];
					if (want == reg_inline_vkind::by_reference) { continue; }
					if (!is_probed && names_its_argument(want)) {
						const call_site& written = src_->call_sites[site_idx];
						replaced = replaced || (argument(k).at == operand::where::position && !(written.binding & call_site::class_operand) && k < written.arg_symbols.size() &&
						                        written.arg_symbols[k] != UINT64_MAX && cand.named_arguments[k].kind != script_value::TYPEID_OBJECT && !(written.arguments_stay >> k & 1u));
					}
					if (want == reg_inline_vkind::vector) {   // an element or a captured place is what a T& of another function would take: the call sorts it out
						if (is_probed || argument(k).captured || argument(k).at == operand::where::imm || argument(k).at == operand::where::compare) { return false; }
						if (argument(k).at == operand::where::position && argument(k).made == k_invalid_u32 && argument(k).fetched != k_invalid_u32 && out_->code[argument(k).fetched].op() == reg_op::r_arr_get_v) { return false; }
						continue;
					}
					if (want == reg_inline_vkind::const_ref_obj) {
						if (ref_arg_count >= 2u || !cand.param_cds[k]) { return false; }
						if (is_probed) {
							const inline_arg_src& pa = probed_args[k];
							if (pa.kind == inline_arg_src::form::this_elem) {
								if (!cand.expected_cd) { return false; }
							} else if (pa.kind != inline_arg_src::form::local_elem && pa.kind != inline_arg_src::form::local_slot) {
								return false;
							}
						} else {
							const operand& arg = argument(k);
							if (arg.at != operand::where::local && arg.at != operand::where::field && arg.at != operand::where::position) { return false; }
						}
						arg_slot_of_param[k] = ref_arg_count;
						param_of_arg_slot[ref_arg_count] = static_cast<uint8_t>(k);
						arg_cd[ref_arg_count] = cand.param_cds[k];
						++ref_arg_count;
						continue;
					}
					if (want == reg_inline_vkind::array_ref) {
						if (is_probed ? probed_args[k].kind != inline_arg_src::form::local_slot
						              : argument(k).at != operand::where::local && argument(k).at != operand::where::field &&
						                    (argument(k).at != operand::where::position || (cand.named_arguments[k].temporary && cand.named_arguments[k].how != reg_named_argument::way::held))) { return false; }
						continue;
					}
					vkind ak = vkind::unknown;
					bool a_char_slot = false;
					bool a_through = false;
					if (is_probed) {
						const inline_arg_src& pa = probed_args[k];
						if (pa.kind != inline_arg_src::form::local_slot && pa.kind != inline_arg_src::form::imm_i16 &&
						    pa.kind != inline_arg_src::form::imm_bool) { return false; }
						ak = pa.vk;
						a_char_slot = pa.is_char_slot;
						a_through = pa.through;
					} else {
						const operand& arg = argument(k);
						ak = arg.kind;
						if (arg.captured && ak == vkind::enum_kind) { return false; }
						a_through = arg.at == operand::where::local && arg.through;
						a_char_slot = arg.at == operand::where::local && !arg.through && arg.reg < frame_slots_ && char_slot_[arg.reg];
					}
					given_kind[k] = ak;
					if (ak == vkind::unknown && !a_char_slot && !(is_probed && a_through) &&
					    (asked_kind[k] = want == reg_inline_vkind::any_var && !is_probed && cand.takes_var(k) ? k_guard_var : storage_of_leaf(want)) != 0) { continue; }
					switch (want) {
					case reg_inline_vkind::plain_int:
						if (ak != vkind::int_kind) { return false; }
						break;
					case reg_inline_vkind::plain_float:
						if (ak == vkind::float_kind) { break; }
						if (ak == vkind::int_kind) { need_i2f[k] = true; break; }
						return false;
					case reg_inline_vkind::plain_bool:
						if (ak != vkind::bool_kind) { return false; }
						break;
					case reg_inline_vkind::plain_char:
						if (ak == vkind::char_kind || a_char_slot) { break; }
						return false;
					case reg_inline_vkind::any_var:
						if (a_through) { return false; }
						if (ak == vkind::unknown && !a_char_slot) { return false; }
						break;
					default:
						return false;
					}
				}
				const uint8_t recv_pos = position(recv_depth);
				const uint8_t arg_base = position(base_depth);
				uint8_t ret_dst = recv_pos;
				uint8_t post_op = 0;
				uint32_t next_skip = k_invalid_u32;
				if (ip + 1 < c_.code.size() && !targets_[ip + 1]) {
					const vm_instruction& nxt = c_.code[ip + 1];
					if (nxt.op == opcode::op_pop) {
						ret_dst = k_reg_none;
						post_op = 1;
						next_skip = ip + 1;
					} else if (nxt.op == opcode::op_call_temp && nxt.a < frame_slots_) {
						ret_dst = static_cast<uint8_t>(nxt.a);
						post_op = 2;
						next_skip = ip + 1;
					}
				}
				if ((inliner_->forms & 2) && !is_probed &&
				    copy_call(ip, cs_idx, argc, is_method, recv_depth, cand, live, unfetched, elements, vectors, need_i2f, asked_kind, ret_dst, post_op, next_skip)) { return true; }
				if (replaced || std::any_of(cand.param_kinds.begin(), cand.param_kinds.end(), [](reg_inline_vkind k) { return k == reg_inline_vkind::by_reference || k == reg_inline_vkind::vector; }) || cand.return_kind == reg_inline_vkind::vector ||
				    std::find(std::begin(asked_kind), std::end(asked_kind), k_guard_var) != std::end(asked_kind)) { return false; }
				constexpr uint32_t k_leaf_words = 160, k_leaves_words = 768;
				if (!(inliner_->forms & 1) || crc.body_words > std::min(k_leaf_words, inliner_->word_cutoff) || inline_words_emitted_ + crc.body_words > k_leaves_words) { return false; }
				// Precompute callee internal jump targets so fused pairs are never split
				std::vector<bool> callee_targets(crc.body_words, false);
				bool loops = false;
				for (uint32_t w = 0; w < crc.body_words;) {
					const reg_insn ins = crc.code[w].alone();
					const reg_op op = ins.op();
					const bool two = reg_op_two_words(op);
					if (two && w + 1 >= crc.body_words) { return false; }
					auto mark_t = [&](int32_t t) { loops = loops || t <= static_cast<int32_t>(w); if (t >= 0 && static_cast<uint32_t>(t) < crc.body_words) { callee_targets[t] = true; } };
					if (op == reg_op::r_jmp || op == reg_op::r_loop_jmp) { mark_t(static_cast<int32_t>(w) + 1 + ins.off()); }
					else if (op == reg_op::r_jtrue_b || op == reg_op::r_jfalse_b) { mark_t(static_cast<int32_t>(w) + 1 + ins.sbx()); }
					else if (op == reg_op::r_cmp_jmp_ii || op == reg_op::r_cmp_jmp_ff || op == reg_op::r_cmp_jmp_ik || op == reg_op::r_cmp_jmp_ck) {
						mark_t(static_cast<int32_t>(w) + 2 + crc.code[w + 1].i32());
					}
					w += two ? 2u : 1u;
				}
				if (loops) { return false; }
				// Validate acyclic leaf whitelist + track parameter writes and returned vkind
				bool param_written[16]{};
				bool saw_return = false;
				bool ret_needs_i2f = false;
				vkind inferred_ret = vkind::unknown;
				bool first_ret = true;
				uint32_t constructions = 0;
				uint8_t made_at = 0;
				auto record_ret_kind = [&](vkind k) -> bool {
					saw_return = true;
					switch (cand.return_kind) {
					case reg_inline_vkind::plain_int:
						if (k != vkind::int_kind) { return false; }
						inferred_ret = vkind::int_kind;
						return true;
					case reg_inline_vkind::plain_float:
						if (k == vkind::float_kind) { inferred_ret = vkind::float_kind; return true; }
						if (k == vkind::int_kind) { ret_needs_i2f = true; inferred_ret = vkind::float_kind; return true; }
						return false;
					case reg_inline_vkind::plain_bool:
						if (k != vkind::bool_kind) { return false; }
						inferred_ret = vkind::bool_kind;
						return true;
					case reg_inline_vkind::plain_char:
						if (k != vkind::char_kind) { return false; }
						inferred_ret = vkind::char_kind;
						return true;
					case reg_inline_vkind::any_var:
						if (first_ret) { inferred_ret = k; first_ret = false; }
						else if (inferred_ret != k) { inferred_ret = vkind::unknown; }
						return true;
					default:
						return false;
					}
				};
				std::vector<vkind> reg_k(crc.frame_size, vkind::unknown);
				for (uint32_t k = 0; k < argc; ++k) {
					switch (cand.param_kinds[k]) {
					case reg_inline_vkind::plain_int: reg_k[k] = vkind::int_kind; break;
					case reg_inline_vkind::plain_float: reg_k[k] = vkind::float_kind; break;
					case reg_inline_vkind::plain_bool: reg_k[k] = vkind::bool_kind; break;
					case reg_inline_vkind::plain_char: reg_k[k] = vkind::char_kind; break;
					case reg_inline_vkind::any_var: if (given_kind[k] != vkind::enum_kind && given_kind[k] != vkind::null_kind) { reg_k[k] = given_kind[k]; } break;
					default: break;
					}
				}
				std::vector<std::vector<vkind>> join_in(crc.body_words);
				std::vector<bool> join_seen(crc.body_words, false);
				std::vector<vkind> ret_word_kind(crc.body_words, vkind::unknown);
				// A word that finds another kind than it names sends the whole call to its twin, which nothing the leaf has done may precede. So a
				// read or a store behind an effect names a field or a variable some word before it on every path has seen of that kind, or that
				// the leaf's head reads first (seen_first); nothing in a leaf changes a kind
				struct seen_kinds {
					std::vector<uint8_t> fields;   // per source (inline_inst, the two const T& arguments) and slot: the kind
					std::vector<bool> names;
					std::vector<uint8_t> arrays;   // per register: the row of `arrays` whose handle it would hold, counted from 1; k_tangled where two ways in left two
					std::vector<uint32_t> plain;   // elements of untyped arrays (element_at) that hold a scalar, a null or a text, all a leaf stores there
					std::vector<bool> vars;   // per register: a var parameter's value, which may be an object
					bool effect = false;
				};
				constexpr uint8_t k_tangled = 0xFF;
				// An array the leaf names where it lives. The callee's word that fetches it is not run: INLINED_ARRAY at the leaf's head finds it for all that use
				// it, and holds it to the type and the storage they were taken by, so past the head only an index or an untyped element can fail one
				struct leaf_array {
					uint32_t from = 0;   // k_array_*
					uint16_t at = 0;     // a parameter, a field's slot or the callee's name row
					type_info_ptr type;
					uint8_t elements = k_elements_called;
					uint8_t reg = k_reg_none;
					bool held = false;
				};
				struct leaf_access { uint8_t array = 0, from = 0; uint32_t how = 0, store_word = 0, read_word = 0; uint8_t b = 0, c = k_reg_none; bool lent = false; };   // b: a copy's index into `from`, a read's elements
				std::vector<leaf_array> arrays;
				std::vector<leaf_access> access(crc.body_words);
				struct first_read { bool name; uint8_t source; uint16_t at; uint8_t kind; };
				std::vector<first_read> seen_first;
				uint32_t slots_named = cand.expected_cd ? cand.expected_cd->field_slot_count() : 0;
				for (const class_definition* const of : cand.param_cds) { if (of) { slots_named = std::max(slots_named, of->field_slot_count()); } }
				slots_named = std::min(slots_named, 256u);
				seen_kinds seen;
				seen.fields.assign(3u * slots_named, 0);
				seen.names.assign(crc.name_rows.size(), false);
				seen.arrays.assign(crc.frame_size, 0);
				seen.vars.assign(crc.frame_size, false);
				for (uint32_t k = 0; k < argc; ++k) { seen.vars[k] = cand.param_kinds[k] == reg_inline_vkind::any_var; }
				std::vector<seen_kinds> join_kinds(crc.body_words);
				auto merge_into = [&](uint32_t target, const std::vector<vkind>& state) {
					if (!join_seen[target]) {
						join_in[target] = state;
						join_kinds[target] = seen;
						join_seen[target] = true;
					} else {
						for (size_t r = 0; r < state.size(); ++r) {
							if (join_in[target][r] != state[r]) { join_in[target][r] = vkind::unknown; }
						}
						seen_kinds& at = join_kinds[target];
						for (size_t f = 0; f < at.fields.size(); ++f) { if (at.fields[f] != seen.fields[f]) { at.fields[f] = 0; } }
						for (size_t n = 0; n < at.names.size(); ++n) { at.names[n] = at.names[n] && seen.names[n]; }
						for (size_t r = 0; r < at.arrays.size(); ++r) {
							if (at.arrays[r] != seen.arrays[r]) { at.arrays[r] = k_tangled; }
							at.vars[r] = at.vars[r] || seen.vars[r];
						}
						std::erase_if(at.plain, [&](uint32_t e) { return std::find(seen.plain.begin(), seen.plain.end(), e) == seen.plain.end(); });
						at.effect = at.effect || seen.effect;
					}
				};
				auto see_field = [&](uint8_t source, uint8_t slot, uint8_t kind) -> bool {
					if (slot >= slots_named) { return false; }
					uint8_t& known = seen.fields[source * slots_named + slot];
					if (known == kind) { return true; }
					if (seen.effect) {
						if (known != 0) { return false; }
						seen_first.push_back({ false, source, slot, kind });
					}
					known = kind;
					return true;
				};
				auto see_name = [&](uint16_t row) {
					if (!seen.names[row] && seen.effect) { seen_first.push_back({ true, 0, row, crc.name_rows[row].expected_scalar_typeid }); }
					seen.names[row] = true;
				};
				// the kind the leaf's class declares for its field (a plain field, whose cell holds that kind and no other), unknown for any but a plain scalar's
				auto field_of = [&](uint8_t slot) -> vkind {
					if (!cand.expected_cd || cand.kind == k_rinline_free || slot >= cand.field_kinds.size()) { return vkind::unknown; }
					switch (cand.field_kinds[slot]) {
					case reg_inline_vkind::plain_int: return vkind::int_kind;
					case reg_inline_vkind::plain_float: return vkind::float_kind;
					case reg_inline_vkind::plain_bool: return vkind::bool_kind;
					case reg_inline_vkind::plain_char: return vkind::char_kind;
					default: return vkind::unknown;
					}
				};
				auto storage_of = [](vkind k) -> uint8_t { return k == vkind::char_kind ? static_cast<uint8_t>(script_value::TYPEID_CHAR) : typeid_of(k); };
				auto kind_of_field = [](const vm_compiler::ctor_field_store& store) -> vkind {
					switch (store.declared->base_type) {
					case script_value_type::jai_int_type: return vkind::int_kind;
					case script_value_type::jai_float_type: return vkind::float_kind;
					case script_value_type::jai_bool_type: return vkind::bool_kind;
					case script_value_type::jai_char_type: return vkind::char_kind;
					default: return vkind::unknown;
					}
				};
				bool needs_step_reg = false;
				std::vector<const reg_inline_site*> leaves;   // the callee's own, whose words come with it
				bool prev_fell_through = true;
				std::vector<uint8_t> ic_slot_of_word(crc.body_words, 0);
				std::vector<uint8_t> ic_mode_of_word(crc.body_words, 0);
				std::vector<uint16_t> widened(crc.body_words, 0);   // a construction's int arguments its float parameters take
				std::vector<vkind> word_kind(crc.body_words, vkind::unknown);   // a field store's value, as it stands at the store
				std::vector<bool> reached(crc.body_words, false);
				uint32_t last_word = 0;
				const vkind landing = post_op != 2 || raw_[ret_dst] == reg_slot_kind::managed ? predicted_result(ip, post_op)
				                    : raw_[ret_dst] == reg_slot_kind::scalar_int ? vkind::int_kind : raw_[ret_dst] == reg_slot_kind::scalar_float ? vkind::float_kind
				                    : raw_[ret_dst] == reg_slot_kind::scalar_bool ? vkind::bool_kind : vkind::enum_kind;
				if (landing == vkind::enum_kind && cand.return_kind == reg_inline_vkind::any_var) { return false; }
				auto uses_ref_param = [&](uint8_t r) -> bool { return r < argc && (arg_slot_of_param[r] != 0xFFu || cand.param_kinds[r] == reg_inline_vkind::array_ref); };
				auto bad_reg = [&](uint8_t r) -> bool { return r >= crc.frame_size || uses_ref_param(r) || seen.arrays[r] != 0; };
				auto array_of = [&](uint32_t from, uint16_t at, const type_info_ptr& type) -> uint8_t {
					const auto named = [&](uint16_t of) { return from == k_array_name ? crc.name_rows[of].symbol_id : of; };   // each LOAD has a row of its own
					for (size_t n = 0; n < arrays.size(); ++n) { if (arrays[n].from == from && named(arrays[n].at) == named(at)) { return static_cast<uint8_t>(n + 1); } }
					if (arrays.size() + 1 >= k_tangled || !cand.elements_of) { return 0; }
					const bool untyped = !type || type->base_type == script_value_type::jai_any_type;
					arrays.push_back({ from, at, untyped ? type_info_ptr{} : type, cand.elements_of(untyped ? nullptr : type.get()) });
					return static_cast<uint8_t>(arrays.size());
				};
				auto array_at = [&](uint8_t r) -> uint8_t {
					if (r < argc && cand.param_kinds[r] == reg_inline_vkind::array_ref) { return array_of(k_array_reg, r, cand.param_types[r]); }
					return r < crc.frame_size && seen.arrays[r] != k_tangled ? seen.arrays[r] : uint8_t{0};
				};
				auto array_field = [&](uint32_t slot) -> uint8_t {
					return cand.kind != k_rinline_free && cand.expected_cd ? array_of(k_array_leaf_field, static_cast<uint16_t>(slot), slot < cand.field_types.size() ? cand.field_types[slot] : type_info_ptr{}) : uint8_t{0};
				};
				auto array_named = [&](uint16_t row) -> uint8_t {
					const script_value* const cell = cand.reads_program && row < crc.name_rows.size() ? cand.reads_program(crc.name_rows[row]) : nullptr;
					return cell && cell->raw_storage_index() == script_value::TYPEID_ARRAY ? array_of(k_array_name, row, type_info_ptr(const_cast<type_info*>(cell->type_info_raw()))) : uint8_t{0};
				};
				auto element_at = [](uint8_t array, uint8_t index, uint8_t offset) { return static_cast<uint32_t>(array) << 16 | static_cast<uint32_t>(index) << 8 | offset; };
				constexpr uint8_t k_untyped = static_cast<uint8_t>(script_array::kind_t::hetero), k_texts = static_cast<uint8_t>(script_array::kind_t::str), k_inline_values = static_cast<uint8_t>(script_array::kind_t::obj);
				auto scalar_of = [](uint8_t elements) -> vkind {
					switch (static_cast<script_array::kind_t>(elements)) {
					case script_array::kind_t::i64: return vkind::int_kind;
					case script_array::kind_t::f64: return vkind::float_kind;
					case script_array::kind_t::b8: return vkind::bool_kind;
					case script_array::kind_t::c8: return vkind::char_kind;
					default: return vkind::unknown;
					}
				};
				for (uint32_t w = 0; w < crc.body_words;) {
					const reg_insn ins = crc.code[w].alone();
					const reg_op op = ins.op();
					const bool two = reg_op_two_words(op);
					uint32_t next_w = w + (two ? 2u : 1u);
					if (join_seen[w]) {
						if (prev_fell_through) { merge_into(w, reg_k); }
						reg_k = join_in[w];
						seen = join_kinds[w];
					} else if (!prev_fell_through) {
						w = next_w;
						continue;
					}
					auto note_write = [&](uint8_t dst, vkind k, bool of_var = false) -> bool {
						if (dst >= crc.frame_size || uses_ref_param(dst)) { return false; }
						if (dst < argc) { param_written[dst] = true; }
						reg_k[dst] = k;
						seen.arrays[dst] = 0;
						seen.vars[dst] = of_var;
						std::erase_if(seen.plain, [&](uint32_t e) { return (e >> 8 & 0xFFu) == dst; });
						return true;
					};
					auto check_fwd = [&](int32_t target) -> bool {
						if (target <= static_cast<int32_t>(w) || target >= static_cast<int32_t>(crc.body_words)) { return false; }
						merge_into(static_cast<uint32_t>(target), reg_k);
						return true;
					};
					// dst would hold the array: the word that reads it there reads the register INLINED_ARRAY fills
					auto fetch = [&](uint8_t dst, uint8_t array) -> bool {
						if (!array || !note_write(dst, vkind::unknown)) { return false; }
						seen.arrays[dst] = array;
						return true;
					};
					auto index_read = [&](uint8_t r) -> bool { return r == k_reg_none || (!bad_reg(r) && (reg_k[r] == vkind::int_kind || (reg_k[r] == vkind::unknown && !seen.effect))); };
					auto read_element = [&](uint8_t dst, uint8_t array, uint8_t index, reg_op by) -> bool {
						if (!array || !index_read(index)) { return false; }
						leaf_array& of = arrays[array - 1];
						const uint8_t typed = static_cast<uint8_t>(by == reg_op::r_arr_get_si ? script_array::kind_t::i64 : by == reg_op::r_arr_get_sf ? script_array::kind_t::f64 : script_array::kind_t::hetero);
						if (typed && !of.type && !of.held) { of.elements = typed; }   // a var&, or a field of no type: the storage its first use asks for
						const uint8_t held = typed ? typed : of.elements;
						const vkind k = scalar_of(held);
						leaf_access& at = access[w];
						at = { array, 0, k_elem_read << k_elem_act_shift, w, w, held, index, typed && of.from == k_array_leaf_field && !seen.effect };
						if (!at.lent) {
							if (of.elements != held || (k == vkind::unknown && (held != k_untyped || seen.effect))) { return false; }
							of.held = true;
						}
						if (!note_write(dst, k)) { return false; }
						if (held == k_untyped && index != dst) { seen.plain.push_back(element_at(array, index, 0)); }
						return true;
					};
					// How a store of `value`, or of the element `from`[`from_index`], into `to`[`index` + offset] stands: a miss of its own none behind an effect may have
					auto store_element = [&](uint8_t to, uint8_t index, uint8_t offset, uint8_t value, uint8_t from, uint8_t from_index) -> bool {
						if (!to || !index_read(index) || (from ? !index_read(from_index) : bad_reg(value))) { return false; }
						const auto known = [&](uint8_t array, uint8_t at, uint8_t plus) { return std::find(seen.plain.begin(), seen.plain.end(), element_at(array, at, plus)) != seen.plain.end(); };
						const uint8_t into = arrays[to - 1].elements, given = from ? arrays[from - 1].elements : k_untyped;
						const vkind kind = from ? scalar_of(given) : reg_k[value], want = scalar_of(into);
						if (into == k_elements_called || into == k_elements_none || given == k_elements_called || given == k_elements_none) { return false; }
						if (!from && (into == k_texts || into == k_inline_values)) { return false; }
						// no other register holds more than a scalar or a null, its kind known or not: a null, two scalars where two ways met, an untyped element, whose read takes nothing else
						const bool plain_value = from ? kind != vkind::unknown || given == k_texts || (given == k_untyped && known(from, from_index, 0)) : !seen.vars[value];
						const bool fits = into == k_untyped ? known(to, index, offset) && plain_value
						                : want != vkind::unknown ? kind == want || (kind == vkind::int_kind && want == vkind::float_kind) : into == k_texts && given == k_texts;
						if (!fits && seen.effect) { return false; }
						arrays[to - 1].held = true;
						if (from) { arrays[from - 1].held = true; }
						access[w] = { to, from, static_cast<uint32_t>(offset) << k_put_offset_shift | k_put_to_held | (from ? k_put_element | k_put_from_held : 0u), w, w, from_index, index };
						if (into == k_untyped) { seen.plain.push_back(element_at(to, index, offset)); }
						if (from && given == k_untyped) { seen.plain.push_back(element_at(from, from_index, 0)); }
						seen.effect = true;
						return true;
					};
					// size() or empty()
					auto ask_array = [&](uint8_t dst, uint8_t array, uint32_t act) -> bool {
						if (!array) { return false; }
						leaf_array& of = arrays[array - 1];
						leaf_access& at = access[w];
						at = { array, 0, act << k_elem_act_shift, w, w };
						at.lent = op != reg_op::r_inlined_elem && of.from == k_array_leaf_field && !seen.effect;   // counted where the field keeps it, a map's or a text's too
						if (!at.lent && of.elements == k_elements_none) { return false; }
						of.held = of.held || !at.lent;
						return note_write(dst, act == k_elem_size ? vkind::int_kind : vkind::bool_kind);
					};
					// the store's own value lands at `at`, which a statement's next word lets go
					auto drops_result = [&](uint8_t at) -> bool {
						if (w + 2 >= crc.body_words || callee_targets[w + 2] || crc.code[w + 2].raw != reg_insn::abc(reg_op::r_load_null, at).raw || !note_write(at, vkind::unknown)) { return false; }
						next_w = w + 3;
						return true;
					};
					reached[w] = prev_fell_through = true;
					last_word = w;
					if (const reg_inline_site* const leaf = crc.inline_sites.empty() ? nullptr : crc.inline_site_at(w); leaf && w == leaf->entry_pc) {
						if (leaf->copied || !cand.nests(*leaf)) { return false; }
						leaves.push_back(leaf);
					}
					switch (op) {
					case reg_op::r_mov_s:
						if (bad_reg(ins.b())) { return false; }
						if (const vkind asked = kind_of_storage(ins.c() & k_mov_kind); asked == vkind::unknown) {
							if (!note_write(ins.a(), reg_k[ins.b()], seen.vars[ins.b()])) { return false; }
						} else if ((reg_k[ins.b()] != asked && ((ins.c() & (k_mov_exit | k_mov_any)) != (k_mov_exit | k_mov_any) || seen.effect)) || !note_write(ins.a(), asked)) {   // its test is answered, or the leaf's own
							return false;
						}
						break;
					case reg_op::r_mov_t: case reg_op::r_mov_v:
						if (bad_reg(ins.b())) { return false; }
						if (!note_write(ins.a(), reg_k[ins.b()], seen.vars[ins.b()])) { return false; }
						break;
					case reg_op::r_decl_v: {   // a var local, which takes a scalar as it is
						const vm_instruction& source = csrc.code[crc.source_ips[w]];
						if (crc.inline_site_at(w) || source.op != opcode::op_decl_var || bad_reg(ins.a())) { return false; }
						const auto* const decl = static_cast<const variable_decl*>(csrc.nodes[source.a].get());
						if (decl->auto_spelled || (decl->type && decl->type->base_type != script_value_type::jai_any_type) || !note_write(ins.b(), reg_k[ins.a()], seen.vars[ins.a()])) { return false; }
						break;
					}
					case reg_op::r_size:   // the words behind it say what it does
					case reg_op::r_kill_regs:   // a leaf's registers hold nothing to let go
						break;
					case reg_op::r_deref_k:
						if (bad_reg(ins.b()) || typeid_of(reg_k[ins.b()]) != ins.c() || !note_write(ins.a(), reg_k[ins.b()], seen.vars[ins.b()])) { return false; }
						ic_mode_of_word[w] = 1;
						break;
					case reg_op::r_deref_v: case reg_op::r_deref_index: case reg_op::r_deref_index_s: case reg_op::r_held_index_s:
						if (bad_reg(ins.b())) {
							if (!fetch(ins.a(), array_at(ins.b()))) { return false; }
							break;
						}
						if (!note_write(ins.a(), reg_k[ins.b()], seen.vars[ins.b()])) { return false; }
						ic_mode_of_word[w] = 1;   // a copy
						break;
					case reg_op::r_load_i16:
						if (!note_write(ins.a(), vkind::int_kind)) { return false; }
						break;
					case reg_op::r_load_b:
						if (!note_write(ins.a(), vkind::bool_kind)) { return false; }
						break;
					case reg_op::r_load_null:
						if (!note_write(ins.a(), vkind::unknown)) { return false; }
						break;
					case reg_op::r_load_k_s: {
						if (ins.bx() >= csrc.constants.size()) { return false; }
						const size_t vi = csrc.constants[ins.bx()].raw_storage_index();
						const vkind k = vi == script_value::TYPEID_INT ? vkind::int_kind
						              : vi == script_value::TYPEID_FLOAT ? vkind::float_kind
						              : vi == script_value::TYPEID_BOOL ? vkind::bool_kind : vkind::unknown;
						if (k == vkind::unknown || !note_write(ins.a(), k)) { return false; }
						break;
					}
					case reg_op::r_load_k_v: {
						if (ins.bx() >= csrc.constants.size()) { return false; }
						if (csrc.constants[ins.bx()].raw_storage_index() != script_value::TYPEID_CHAR) { return false; }
						if (!note_write(ins.a(), vkind::char_kind)) { return false; }
						break;
					}
					case reg_op::r_i2f:
						if (bad_reg(ins.b()) || !note_write(ins.a(), vkind::float_kind)) { return false; }
						break;
					case reg_op::r_to_bool:
						if (bad_reg(ins.b()) || !note_write(ins.a(), vkind::bool_kind)) { return false; }
						break;
					case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii:
					case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii:
						if (bad_reg(ins.b()) || bad_reg(ins.c()) || !note_write(ins.a(), vkind::int_kind)) { return false; }
						break;
					case reg_op::r_add_ik: case reg_op::r_neg_i:
						if (bad_reg(ins.b()) || !note_write(ins.a(), vkind::int_kind)) { return false; }
						break;
					case reg_op::r_not_b:
						if (bad_reg(ins.b()) || !note_write(ins.a(), vkind::bool_kind)) { return false; }
						break;
					case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff:
						if (bad_reg(ins.b()) || bad_reg(ins.c()) || !note_write(ins.a(), vkind::float_kind)) { return false; }
						break;
					case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_math_f:
						if (bad_reg(ins.b()) || !note_write(ins.a(), vkind::float_kind)) { return false; }
						break;
					case reg_op::r_math_many: {   // a fourth operand has no word that names its register
						const uint32_t word = crc.code[w + 1].raw;
						if (word >> k_many_count_shift > 3 || bad_reg(ins.b()) || bad_reg(ins.c()) || bad_reg(static_cast<uint8_t>(word)) ||
						    !note_write(ins.a(), word & k_many_kept ? vkind::unknown : word & k_many_floats ? vkind::float_kind : vkind::int_kind)) { return false; }
						break;
					}
					case reg_op::r_this_get_k: {
						if ((cand.kind != k_rinline_sibling && cand.kind != k_rinline_method) || !cand.expected_cd) { return false; }
						const vkind k = ins.c() == script_value::TYPEID_INT ? vkind::int_kind
						              : ins.c() == script_value::TYPEID_FLOAT ? vkind::float_kind
						              : ins.c() == script_value::TYPEID_BOOL ? vkind::bool_kind : vkind::unknown;
						if (k == vkind::unknown || !see_field(0, ins.b(), ins.c()) || !note_write(ins.a(), k)) { return false; }
						break;
					}
					case reg_op::r_this_set_v: {
						const vkind field = ins.bx() <= 0xFFu ? field_of(static_cast<uint8_t>(ins.bx())) : vkind::unknown;
						const vkind value = bad_reg(ins.a()) ? vkind::unknown : reg_k[ins.a()];
						if (field == vkind::unknown || (value != field && !(value == vkind::int_kind && field == vkind::float_kind))) { return false; }
						word_kind[w] = value;
						if (!see_field(0, static_cast<uint8_t>(ins.bx()), storage_of(field)) || !note_write(ins.a(), field)) { return false; }   // what an assignment yields is the field's value
						seen.effect = true;
						break;
					}
					case reg_op::r_this_step: {
						if (field_of(ins.b()) != vkind::int_kind || !see_field(0, ins.b(), static_cast<uint8_t>(script_value::TYPEID_INT)) || !note_write(ins.a(), vkind::int_kind)) { return false; }
						needs_step_reg = true;
						seen.effect = true;
						break;
					}
					case reg_op::r_this_compound: {
						const vkind field = field_of(ins.b());
						const vkind value = bad_reg(ins.a()) ? vkind::unknown : reg_k[ins.a()];
						if (!(field == vkind::int_kind && value == vkind::int_kind) && !(field == vkind::float_kind && (value == vkind::float_kind || value == vkind::int_kind))) { return false; }
						word_kind[w] = value;
						if (!see_field(0, ins.b(), storage_of(field)) || !note_write(ins.a(), field)) { return false; }
						needs_step_reg = true;
						seen.effect = true;
						break;
					}
					case reg_op::r_get_name: {
						if (!cand.reads_program || ins.bx() >= crc.name_rows.size() || !cand.reads_program(crc.name_rows[ins.bx()])) { return false; }
						const vkind k = kind_of_storage(crc.name_rows[ins.bx()].expected_scalar_typeid);
						if (k == vkind::unknown) {
							if (!fetch(ins.a(), array_named(ins.bx()))) { return false; }
							break;
						}
						if (!note_write(ins.a(), k)) { return false; }
						see_name(ins.bx());
						break;
					}
					case reg_op::r_c2i:
						if (bad_reg(ins.b()) || reg_k[ins.b()] != vkind::char_kind || !note_write(ins.a(), vkind::int_kind)) { return false; }
						break;
					case reg_op::r_to_int:
						if (seen.effect || bad_reg(ins.b()) || !note_write(ins.a(), vkind::int_kind)) { return false; }
						break;
					case reg_op::r_this_get_v: case reg_op::r_this_index: case reg_op::r_this_index_s: case reg_op::r_this_index_t: {
						const uint32_t slot = op == reg_op::r_this_get_v ? ins.bx() : ins.b();
						const vkind k = slot <= 0xFFu ? field_of(static_cast<uint8_t>(slot)) : vkind::unknown;
						if (k == vkind::unknown) {
							if (slot > 0xFFu || !fetch(ins.a(), array_field(slot))) { return false; }
							break;
						}
						if (!see_field(0, static_cast<uint8_t>(slot), storage_of(k)) || !note_write(ins.a(), k)) { return false; }
						ic_mode_of_word[w] = storage_of(k);
						break;
					}
					case reg_op::r_name_index: case reg_op::r_name_index_s:
						if (!fetch(ins.a(), array_named(ins.bx()))) { return false; }
						break;
					case reg_op::r_inlined_array: {   // of a leaf the callee holds
						const uint32_t how = crc.code[w + 1].raw, from = how & k_array_from;
						const uint8_t array = from == k_array_name ? array_named(ins.bx()) : from == k_array_reg ? array_at(static_cast<uint8_t>(ins.bx())) : array_field(ins.bx());
						if (!array) { return false; }
						leaf_array& of = arrays[array - 1];
						const type_info* const asked = crc.array_types[static_cast<uint16_t>(how)].get();
						const uint8_t kind = static_cast<uint8_t>((how >> k_array_kind_shift) & 0xFu);
						if (!of.type && !of.held) { of.elements = kind; }
						if (of.elements != kind || (asked && !(of.type && of.type->equals(*asked)))) { return false; }
						of.held = true;
						if (!fetch(ins.a(), array)) { return false; }
						break;
					}
					case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf: case reg_op::r_arr_get_v:
						if (!read_element(ins.a(), array_at(ins.b()), ins.c(), op)) { return false; }
						break;
					case reg_op::r_arr_set_v:
						if (!store_element(array_at(ins.b()), ins.c(), 0, ins.a(), 0, 0) || !drops_result(static_cast<uint8_t>(crc.code[w + 1].raw))) { return false; }
						break;
					case reg_op::r_elem_put: {   // the whole statement: the words of it that follow are not the leaf's
						const uint32_t aux = crc.code[w + 1].raw;
						const uint32_t after = w + 2 + ((aux >> k_put_words_shift) & k_put_words_mask);
						if (after > crc.body_words || std::find(callee_targets.begin() + w + 2, callee_targets.begin() + after, true) != callee_targets.begin() + after) { return false; }
						const auto kept_at = [&](uint8_t at, bool field, bool name) { return name ? array_named(at) : field ? array_field(at) : array_at(at); };
						const uint8_t to = kept_at(static_cast<uint8_t>(aux), (aux & k_put_to_field) != 0, (aux & k_put_to_name) != 0);
						const uint8_t from = (aux & k_put_element) ? kept_at(ins.a(), (aux & k_put_from_field) != 0, (aux & k_put_from_name) != 0) : uint8_t{0};
						if (((aux & k_put_element) && !from) || !store_element(to, ins.c(), static_cast<uint8_t>(aux >> k_put_offset_shift), ins.a(), from, ins.b())) { return false; }
						access[w].store_word = after - 3;
						for (uint32_t at = w + 2; from && at < after; at += reg_op_two_words(crc.code[at].op()) ? 2u : 1u) {
							const reg_op read = crc.code[at].op();
							if (read == reg_op::r_arr_get_v || read == reg_op::r_arr_get_si || read == reg_op::r_arr_get_sf) { access[w].read_word = at; }
						}
						next_w = after;
						break;
					}
					case reg_op::r_inlined_elem: {   // of a leaf the callee holds
						const uint32_t how = crc.code[w + 1].raw, act = how >> k_elem_act_shift;
						const uint8_t array = array_at(static_cast<uint8_t>(how));
						if (act == k_elem_read) {
							if (!read_element(ins.a(), array, ins.c(), op)) { return false; }
						} else if (act == k_elem_store) {
							const uint8_t from = (how & k_put_element) ? array_at(ins.a()) : uint8_t{0};
							if (((how & k_put_element) && !from) || !store_element(array, ins.c(), static_cast<uint8_t>(how >> k_put_offset_shift), ins.a(), from, ins.b())) { return false; }
							access[w].read_word = w + 1;
						} else if (!ask_array(ins.a(), array, act)) {
							return false;
						}
						break;
					}
					case reg_op::r_call_builtin: {   // size() or empty()
						if (ins.bx() >= crc.builtin_sites.size() || ins.bx() >= crc.builtin_runtime.size()) { return false; }
						const reg_builtin_site& bs = crc.builtin_sites[ins.bx()];
						const reg_builtin_runtime& brt = crc.builtin_runtime[ins.bx()];
						if ((brt.inline_op != 1 && brt.inline_op != 2) || (brt.valid_kinds & 7u) == 0 || bs.argc != 0 || brt.post_op != 0 || bs.ret_dst == k_reg_none) { return false; }
						if (!ask_array(bs.ret_dst, array_at(bs.recv_reg), brt.inline_op == 1 ? k_elem_size : k_elem_empty)) { return false; }
						break;
					}
					case reg_op::r_field_get_ic: {
						if (ins.bx() >= crc.ic_sites.size()) { return false; }
						const reg_ic_site& site = crc.ic_sites[ins.bx()];
						if (site.obj_reg >= argc || arg_slot_of_param[site.obj_reg] == 0xFFu) { return false; }
						const uint8_t tid = site.expected_scalar_typeid;
						if ((tid != script_value::TYPEID_INT && tid != script_value::TYPEID_FLOAT &&
						     tid != script_value::TYPEID_CHAR && tid != script_value::TYPEID_BOOL) ||
						    (tid == script_value::TYPEID_INT && site.scalar_kinds != 0)) {
							return false;
						}
						const class_definition* const pcd = cand.param_cds[site.obj_reg];
						if (!pcd) { return false; }
						const uint32_t fslot = pcd->field_slot(site.member_id);
						if (fslot == class_definition::k_no_field_slot || fslot > 0xFFu ||
						    !pcd->slot_is_plain_field(fslot, class_definition::k_user_getter)) { return false; }
						if (!detail::member_access_allowed(pcd, site.member_id, csrc.written_in())) { return false; }
						const uint8_t aslot = arg_slot_of_param[site.obj_reg];
						arg_min_slots[aslot] = std::max<uint16_t>(arg_min_slots[aslot], static_cast<uint16_t>(fslot + 1u));
						if (!see_field(static_cast<uint8_t>(aslot + 1u), static_cast<uint8_t>(fslot), tid)) { return false; }
						ic_slot_of_word[w] = static_cast<uint8_t>(fslot);
						ic_mode_of_word[w] = static_cast<uint8_t>(((aslot + 1u) << 4) | tid);
						const vkind vk = tid == script_value::TYPEID_INT ? vkind::int_kind
						               : tid == script_value::TYPEID_FLOAT ? vkind::float_kind
						               : tid == script_value::TYPEID_CHAR ? vkind::char_kind : vkind::bool_kind;
						if (!note_write(ins.a(), vk)) { return false; }
						break;
					}
					case reg_op::r_cmp_val: {
						const uint8_t kind = static_cast<uint8_t>((crc.code[w + 1].raw >> 8) & 0xFFu);
						if (bad_reg(ins.b()) || bad_reg(ins.c())) { return false; }
						if (kind != k_cmp_kind_int && kind != k_cmp_kind_float) {
							if (!(reg_k[ins.b()] == vkind::char_kind && reg_k[ins.c()] == vkind::char_kind)) { return false; }
						}
						if (!note_write(ins.a(), vkind::bool_kind)) { return false; }
						break;
					}
					case reg_op::r_jmp:
						if (!check_fwd(static_cast<int32_t>(w) + 1 + ins.off())) { return false; }
						prev_fell_through = false;
						break;
					case reg_op::r_jtrue_b: case reg_op::r_jfalse_b:
						if (bad_reg(ins.a()) || !check_fwd(static_cast<int32_t>(w) + 1 + ins.sbx())) { return false; }
						break;
					case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ff:
						if ((ins.c() & k_cmp_back_edge) || bad_reg(ins.a()) || bad_reg(ins.b())) { return false; }
						if (!check_fwd(static_cast<int32_t>(w) + 2 + crc.code[w + 1].i32())) { return false; }
						break;
					case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ck:
						if ((ins.c() & k_cmp_back_edge) || bad_reg(ins.a())) { return false; }
						if (op == reg_op::r_cmp_jmp_ck && seen.effect && reg_k[ins.a()] != ((ins.c() & k_cmp_enum) ? vkind::enum_kind : vkind::char_kind)) { return false; }
						if (!check_fwd(static_cast<int32_t>(w) + 2 + crc.code[w + 1].i32())) { return false; }
						break;
					case reg_op::r_ret_s: {
						if (bad_reg(ins.a())) { return false; }
						const vkind rk = ins.b() != 0 ? static_cast<vkind>(ins.b()) : reg_k[ins.a()];
						if ((landing != vkind::unknown && rk != landing && cand.return_kind == reg_inline_vkind::any_var) || !record_ret_kind(rk)) { return false; }
						ret_word_kind[w] = rk;
						prev_fell_through = false;
						break;
					}
					case reg_op::r_guard_class:   // of a leaf the callee holds: its receiver is this one's, whose class answers for both (reg_inline_candidate::nests)
						if (ins.a() != k_reg_none) { return false; }
						break;
					case reg_op::r_guard_probe:
						break;
					case reg_op::r_guard_kind: {
						const vkind k = kind_of_storage(ins.b());
						if (bad_reg(ins.a()) || k == vkind::unknown || (reg_k[ins.a()] != k && seen.effect) || !note_write(ins.c(), k)) { return false; }
						break;
					}
					case reg_op::r_inlined_name: {
						const vkind k = kind_of_storage(crc.name_rows[ins.bx()].expected_scalar_typeid);
						if (k == vkind::unknown || !note_write(ins.a(), k)) { return false; }
						see_name(ins.bx());
						break;
					}
					case reg_op::r_inlined_set: {
						if (bad_reg(ins.a()) || reg_k[ins.a()] == vkind::unknown || !see_field(0, ins.b(), storage_of(reg_k[ins.a()]))) { return false; }
						seen.effect = true;
						break;
					}
					case reg_op::r_inlined_field: {
						if ((ins.c() >> 4) != 0 || !cand.expected_cd) { return false; }
						const uint8_t kind = ins.c() & 0x0Fu;
						if (kind == k_ifield_arr_index) {
							if (!fetch(ins.a(), array_field(ins.b()))) { return false; }
							break;
						}
						if (kind == k_ifield_size || kind == k_ifield_empty) {
							if (!ask_array(ins.a(), array_field(ins.b()), kind == k_ifield_size ? k_elem_size : k_elem_empty)) { return false; }
							break;
						}
						const vkind k = kind_of_storage(kind);
						if (k == vkind::unknown || !see_field(0, ins.b(), kind) || !note_write(ins.a(), k)) { return false; }
						break;
					}
					case reg_op::r_probe_callee: {   // of a construction the leaf makes itself, or of a leaf the callee holds: the site stands for it
						if (std::any_of(crc.inline_sites.begin(), crc.inline_sites.end(), [&](const reg_inline_site& leaf) { return leaf.call_source_ip == crc.call_runtime[ins.bx()].call_ip; })) { break; }
						reg_inlined_new made;
						if (ins.a() != k_reg_none || !cand.constructs || !cand.constructs(crc.call_sites[ins.bx()], crc.call_runtime[ins.bx()], made)) { return false; }
						break;
					}
					case reg_op::r_call_direct: {   // `return T(args)`, the leaf's last act
						const reg_call_site& call = crc.call_sites[ins.bx()];
						reg_inlined_new made;
						if (seen.effect || post_op == 1 || cand.return_kind != reg_inline_vkind::class_value || !cand.constructs || !cand.constructs(call, crc.call_runtime[ins.bx()], made)) { return false; }
						if (made.cls.get() != cand.return_cd || call.ret_dst() != ins.a() || call.ret_want() || crc.call_runtime[ins.bx()].post_op != 0) { return false; }
						if (w + 1 >= crc.body_words || callee_targets[w + 1] || crc.code[w + 1].op() != reg_op::r_ret_v || crc.code[w + 1].a() != ins.a()) { return false; }
						for (const vm_compiler::ctor_field_store& store : made.stores) {
							if (store.param == k_invalid_u32) { continue; }
							if (store.param >= call.argc || bad_reg(static_cast<uint8_t>(ins.a() + store.param))) { return false; }
							const vkind given = reg_k[ins.a() + store.param], taken = kind_of_field(store);
							if (taken == vkind::unknown || (given != taken && !(given == vkind::int_kind && taken == vkind::float_kind))) { return false; }
							if (given != taken) { widened[w] |= static_cast<uint16_t>(1u << store.param); }
						}
						saw_return = true;
						prev_fell_through = false;
						next_w = w + 2;
						++constructions;
						made_at = ins.a();
						break;
					}
					case reg_op::r_ret_v: {
						if (bad_reg(ins.a())) { return false; }
						const vkind rk = reg_k[ins.a()];
						if (cand.return_kind == reg_inline_vkind::any_var) {
							if (landing != vkind::unknown && rk != landing) { return false; }
							if (!record_ret_kind(rk)) { return false; }
						} else if (cand.return_kind == reg_inline_vkind::plain_bool && rk == vkind::bool_kind) {
							if (!record_ret_kind(vkind::bool_kind)) { return false; }
						} else if (cand.return_kind == reg_inline_vkind::plain_int && rk == vkind::int_kind) {
							if (!record_ret_kind(vkind::int_kind)) { return false; }
						} else if (cand.return_kind == reg_inline_vkind::plain_float && (rk == vkind::float_kind || rk == vkind::int_kind)) {
							if (!record_ret_kind(rk)) { return false; }
						} else if (cand.return_kind == reg_inline_vkind::plain_char && rk == vkind::char_kind) {
							if (!record_ret_kind(vkind::char_kind)) { return false; }
						} else {
							return false;
						}
						ret_word_kind[w] = rk;
						prev_fell_through = false;
						break;
					}
					case reg_op::r_ret_void: case reg_op::r_halt:
						if (landing != vkind::unknown || (cand.return_kind != reg_inline_vkind::void_kind && cand.return_kind != reg_inline_vkind::any_var)) { return false; }
						saw_return = true;
						inferred_ret = vkind::unknown;
						first_ret = false;
						prev_fell_through = false;
						break;
					default:
						return false;
					}
					w = next_w;
				}
				if (!saw_return) { return false; }
				if (std::max(out_->builtin_sites.size(), out_->name_rows.size()) + crc.body_words > 0xFFFFu || out_->inlined_news.size() >= 0xFF00u) { return false; }

				const std::vector<operand> before = elements.empty() ? std::vector<operand>{} : stack_;
				if (unfetched) {   // from here on the call's operands fetch themselves where they are materialized, the call's own words included
					out_->code.resize(out_->code.size() - unfetched);
					words_gone();
					out_->source_ips.resize(out_->code.size());
					last_fetch_ = prior_fetch_ = SIZE_MAX;
					std::copy(live.begin(), live.end(), stack_.begin() + static_cast<std::ptrdiff_t>(recv_depth));
				}
				keep_receivers(ip);
				// Keep non-trivial / compare caller entries below the call materialized so slow twin stays leak-free;
				// plain scalar locals & immediates below the call stay lazy (0 moves on the fast path!), but not a local the call names as an
				// argument: the twin's callee may take it by reference, and the words at the join read the value from before
				const std::vector<uint32_t> named = argument_slots(site_idx);
				for (size_t i = 0; i < recv_depth; ++i) {
					const operand& e = stack_[i];
					const bool cheap_lazy = e.at == operand::where::position ||
					                        (e.at == operand::where::local && !e.through && e.kind != vkind::unknown && std::find(named.begin(), named.end(), e.reg) == named.end()) ||
					                        (e.at == operand::where::imm && !e.by_constant());
					if (!cheap_lazy) { materialize(i, ip); }
				}
				// A compare, and what GUARD_KIND asks a reference or a field for, stand in a register
				if (!is_probed) {
					for (uint32_t k = 0; k < argc; ++k) {
						if (const operand& arg = stack_[base_depth + k]; arg.at == operand::where::compare || (asked_kind[k] && (arg.at == operand::where::field || arg.through))) {
							materialize(base_depth + k, ip);
							live[(is_method ? 1u : 0u) + k] = stack_[base_depth + k];
						}
					}
				}
				// the positions that hold a value to release once the call is done, as its operands go when it returns
				std::vector<uint8_t> held;
				for (size_t i = 0; i < live.size(); ++i) {
					if (live[i].at == operand::where::position && live[i].kind == vkind::unknown) { held.push_back(position(recv_depth + i)); }
				}
				// Map callee registers into caller's window above live operands (preserving receiver & args intact for slow twin!)
				uint32_t next_scratch = static_cast<uint32_t>(position(is_probed ? (stack_.size() + argc) : stack_.size()));
				if (!elements.empty() && elements[0].read.c() >= next_scratch) { ++next_scratch; }   // the twin reads by the index again
				std::vector<uint8_t> reg_map(crc.frame_size, 0);
				bool init_param[16]{};
				for (uint32_t k = 0; k < argc; ++k) {
					if (uses_ref_param(static_cast<uint8_t>(k))) { continue; }
					if (is_probed) {
						const inline_arg_src& pa = probed_args[k];
						if (!param_written[k] && !need_i2f[k] && !asked_kind[k] && pa.kind == inline_arg_src::form::local_slot && !pa.through) {
							reg_map[k] = pa.a_reg;
						} else {
							if (next_scratch >= k_reg_limit) { return false; }
							reg_map[k] = static_cast<uint8_t>(next_scratch++);
							init_param[k] = true;
						}
					} else {
						const operand& arg = argument(k);
						if (!param_written[k] && !need_i2f[k] && !asked_kind[k] &&
						    ((arg.at == operand::where::local && !arg.through) || arg.at == operand::where::position)) {
							reg_map[k] = arg.at == operand::where::local ? arg.reg : position(base_depth + k);
						} else {
							if (next_scratch >= k_reg_limit) { return false; }
							reg_map[k] = static_cast<uint8_t>(next_scratch++);
							init_param[k] = true;
						}
					}
				}
				for (uint32_t r = argc; r < crc.frame_size; ++r) {
					if (next_scratch >= k_reg_limit) { return false; }
					reg_map[r] = static_cast<uint8_t>(next_scratch++);
				}
				// The result waits in a register of its own while its position still holds an operand; the operands go behind the leaf, where the twin joins
				const bool of_class = cand.return_kind == reg_inline_vkind::class_value;
				const bool lands_on_operand = post_op == 0 && std::find(held.begin(), held.end(), ret_dst) != held.end();
				const bool lands_on_value = post_op == 2 && raw_[ret_dst] == reg_slot_kind::managed;   // a compiler temp may still hold one
				uint8_t result_reg = ret_dst, step_reg = k_reg_none;
				if (lands_on_operand && constructions == 1) {   // the object waits where it was made
					result_reg = reg_map[made_at];
				} else if (lands_on_operand || (lands_on_value && ret_needs_i2f)) {
					if (next_scratch >= k_reg_limit) { return false; }
					result_reg = static_cast<uint8_t>(next_scratch++);
				}
				for (uint32_t k = 0; k < argc; ++k) {   // an argument is asked for its type where nothing reads it too
					if (cand.param_kinds[k] == reg_inline_vkind::array_ref && cand.param_types[k]) { arrays[array_of(k_array_reg, static_cast<uint16_t>(k), cand.param_types[k]) - 1].held = true; }
				}
				for (leaf_array& array : arrays) {
					if (!array.held) { continue; }
					if (next_scratch >= k_reg_limit) { return false; }
					array.reg = static_cast<uint8_t>(next_scratch++);
				}
				if (needs_step_reg || !seen_first.empty()) {
					if (next_scratch >= k_reg_limit) { return false; }
					step_reg = static_cast<uint8_t>(next_scratch++);
				}
				// Check constant room before mutating caller state
				std::vector<uint16_t> const_map(csrc.constants.size(), 0xFFFFu);
				for (uint32_t w = 0; w < crc.body_words;) {
					const reg_insn ins = crc.code[w].alone();
					if (reached[w] && (ins.op() == reg_op::r_load_k_s || ins.op() == reg_op::r_load_k_v)) {
						if (const_map[ins.bx()] == 0xFFFFu) {
							const uint16_t idx = inliner_->add_constant(csrc.constants[ins.bx()]);
							if (idx == 0xFFFFu) { return false; }
							const_map[ins.bx()] = idx;
						}
					}
					w += reg_op_two_words(ins.op()) ? 2u : 1u;
				}
				// In a loop, a constant the leaf loads into a position for an arithmetic word or a compare is a loop constant of this body
				std::vector<uint8_t> left_constant(crc.body_words, k_reg_none), right_constant(crc.body_words, k_reg_none);
				std::vector<bool> held_by_loop(crc.body_words, false);
				std::vector<uint32_t> readers;
				for (uint32_t w = 0; in_loop_[ip] && w < crc.body_words; w += reg_op_two_words(crc.code[w].op()) ? 2u : 1u) {
					const reg_insn load = crc.code[w];
					if (!reached[w] || (load.op() != reg_op::r_load_k_s && load.op() != reg_op::r_load_i16) || load.a() < crc.operand_base) { continue; }
					if (!leaf_constant_readers(crc, join_seen, w, readers)) { continue; }
					const bool by_table = load.op() == reg_op::r_load_k_s;
					const script_value* const value = by_table ? &csrc.constants[load.bx()] : nullptr;
					if (value && value->raw_storage_index() == script_value::TYPEID_BOOL) { continue; }
					const uint8_t k = kreg_of(value && value->raw_storage_index() == script_value::TYPEID_FLOAT ? vkind::float_kind : vkind::int_kind,
					                          value ? value->unchecked_payload_bits() : load.sbx(), value ? const_map[load.bx()] : k_invalid_u32, ip);
					if (k == k_reg_none) { continue; }
					for (const uint32_t reader : readers) {
						const reg_insn ins = crc.code[reader];
						const bool compares = ins.op() == reg_op::r_cmp_jmp_ii || ins.op() == reg_op::r_cmp_jmp_ff;
						if ((compares ? ins.a() : ins.b()) == load.a()) { left_constant[reader] = k; }
						if ((compares ? ins.b() : ins.c()) == load.a()) { right_constant[reader] = k; }
					}
					held_by_loop[w] = true;
				}
				// Commit!
				for (const element_words& e : elements) {
					const auto as = [](reg_insn word, reg_op op) { return reg_insn{ (word.raw & ~0xFFu) | static_cast<uint32_t>(op) }; };
					const reg_op fetched = e.fetch.op();
					if (fetched != reg_op::r_halt) { out_->code[e.pc - 1] = as(e.fetch, fetched == reg_op::r_name_index ? reg_op::r_name_index_s : fetched == reg_op::r_this_index ? reg_op::r_this_index_s : reg_op::r_deref_index_s); }
					out_->code[e.pc] = as(e.read, guarded_kind(e.ip) == vkind::int_kind ? reg_op::r_arr_get_si : reg_op::r_arr_get_sf);
					mark_element(e.pc, false, 0);
					note_exit(e.pc, e.ip + 1, std::vector<operand>(before.begin(), before.begin() + static_cast<std::ptrdiff_t>(e.depth + 1)));
				}
				inline_max_reg_ = std::max(inline_max_reg_, next_scratch);
				if (is_probed) {
					skip_until_ip_ = ip + (post_op != 0 ? 2u : 1u);
				} else if (next_skip != k_invalid_u32) {
					skip_ip_ = next_skip;
				}
				std::vector<operand> twin_stack = stack_;
				const uint16_t inline_idx = static_cast<uint16_t>(out_->inline_sites.size());
				const uint32_t entry_pc = static_cast<uint32_t>(out_->code.size());
				const uint32_t callee_ip_base = static_cast<uint32_t>(out_->inline_callee_ips.size());
				auto emit_inl = [&](reg_insn w, uint32_t callee_ip) -> uint32_t {
					const uint32_t pc = emit(w, ip);
					out_->inline_callee_ips.push_back(callee_ip);
					return pc;
				};
				auto emit_inl_word = [&](reg_insn w, uint32_t callee_ip) -> uint32_t {
					const uint32_t pc = emit_operand_word(w, ip);
					out_->inline_callee_ips.push_back(callee_ip);
					return pc;
				};
				uint32_t guard_rel_word = k_invalid_u32;
				const uint32_t entry_callee_ip = crc.source_ips.empty() ? 0u : crc.source_ips[0];
				if (cand.expected_cd != nullptr) {
					emit_inl(reg_insn::abx(reg_op::r_guard_class, recv_guard_reg, inline_idx), entry_callee_ip);
					guard_rel_word = emit_inl_word(reg_insn::rel(0), entry_callee_ip);
				}
				if (!is_probed && !is_method && (out_->call_sites[cs_idx].flags & k_rcall_probed)) {
					emit_inl(reg_insn::abc(reg_op::r_guard_probe, out_->call_sites[cs_idx].callee_reg), entry_callee_ip);
				}
				for (uint8_t aslot = 0; aslot < ref_arg_count; ++aslot) {
					const uint8_t k = param_of_arg_slot[aslot];
					if (is_probed) {
						const inline_arg_src& pa = probed_args[k];
						const uint8_t mode = static_cast<uint8_t>(
						    (pa.kind == inline_arg_src::form::this_elem ? k_iarg_this_elem
						     : pa.kind == inline_arg_src::form::local_elem ? k_iarg_local_elem : k_iarg_local) | aslot);
						emit_inl(reg_insn::abc(reg_op::r_inlined_arg, pa.a_reg, pa.b_slot, mode), entry_callee_ip);
					} else {
						const operand& arg = argument(k);
						const uint8_t from = arg.at == operand::where::position ? position(base_depth + k) : arg.reg;
						emit_inl(arg.at == operand::where::field ? reg_insn::abc(reg_op::r_inlined_arg, 0, from, static_cast<uint8_t>(k_iarg_this_field | aslot))
						                                         : reg_insn::abc(reg_op::r_inlined_arg, from, 0, static_cast<uint8_t>(k_iarg_local | aslot)), entry_callee_ip);
					}
					emit_inl_word(reg_insn{ inline_idx }, entry_callee_ip);
				}
				for (uint32_t k = 0; k < argc; ++k) {
					if (!is_probed && argument(k).captured && argument(k).kind != vkind::unknown) {
						emit_inl(reg_insn::abc(reg_op::r_guard_kind, position(base_depth + k), typeid_of_scalar(argument(k).kind), position(base_depth + k)), entry_callee_ip);
					}
					if (!init_param[k]) { continue; }
					const uint8_t dst = reg_map[k];
					if (asked_kind[k]) {
						emit_inl(reg_insn::abc(reg_op::r_guard_kind, is_probed ? probed_args[k].a_reg : argument(k).at == operand::where::local ? argument(k).reg : position(base_depth + k), asked_kind[k], dst), entry_callee_ip);
						continue;
					}
					if (is_probed) {
						const inline_arg_src& pa = probed_args[k];
						if (pa.kind == inline_arg_src::form::imm_bool) {
							emit_inl(reg_insn::abc(reg_op::r_load_b, dst, pa.imm ? 1 : 0), entry_callee_ip);
						} else if (pa.kind == inline_arg_src::form::imm_i16) {
							emit_inl(reg_insn::asbx(reg_op::r_load_i16, dst, static_cast<int16_t>(pa.imm)), entry_callee_ip);
							if (need_i2f[k]) { emit_inl(reg_insn::abc(reg_op::r_i2f, dst, dst), entry_callee_ip); }
						} else {
							if (need_i2f[k]) {
								emit_inl(reg_insn::abc(reg_op::r_i2f, dst, pa.a_reg), entry_callee_ip);
							} else {
								emit_inl(reg_insn::abc(reg_op::r_mov_s, dst, pa.a_reg), entry_callee_ip);
							}
						}
					} else {
						const operand& arg = argument(k);
						if (arg.at == operand::where::imm) {
							if (arg.kind == vkind::bool_kind) {
								emit_inl(reg_insn::abc(reg_op::r_load_b, dst, arg.imm ? 1 : 0), entry_callee_ip);
							} else if (arg.by_constant()) {
								emit_inl(reg_insn::abx(reg_op::r_load_k_v, dst, static_cast<uint16_t>(c_.code[arg.ip].a)), entry_callee_ip);
							} else if (need_i2f[k]) {
								emit_inl(reg_insn::asbx(reg_op::r_load_i16, dst, static_cast<int16_t>(arg.imm)), entry_callee_ip);
								emit_inl(reg_insn::abc(reg_op::r_i2f, dst, dst), entry_callee_ip);
							} else {
								emit_inl(reg_insn::asbx(reg_op::r_load_i16, dst, static_cast<int16_t>(arg.imm)), entry_callee_ip);
							}
						} else {
							const uint8_t src = arg.at == operand::where::local ? arg.reg : position(base_depth + k);
							if (need_i2f[k]) {
								emit_inl(reg_insn::abc(reg_op::r_i2f, dst, src), entry_callee_ip);
							} else if (arg.kind != vkind::unknown || (arg.at == operand::where::local && arg.reg < frame_slots_ && char_slot_[arg.reg])) {
								emit_inl(reg_insn::abc(reg_op::r_mov_s, dst, src), entry_callee_ip);
							} else {
								emit_inl(reg_insn::abc(reg_op::r_mov_v, dst, src), entry_callee_ip);
							}
						}
					}
				}
				const auto name_row = [&](uint16_t row) -> uint16_t {
					reg_name_row read;
					read.symbol_id = crc.name_rows[row].symbol_id;
					read.node_index = k_invalid_u32;
					read.expected_scalar_typeid = crc.name_rows[row].expected_scalar_typeid;
					read.statics = crc.name_rows[row].statics;
					out_->name_rows.push_back(read);
					return static_cast<uint16_t>(out_->name_rows.size() - 1);
				};
				for (const first_read& first : seen_first) {
					if (first.name) { emit_inl(reg_insn::abx(reg_op::r_inlined_name, step_reg, name_row(first.at)), entry_callee_ip); }
					else { emit_inl(reg_insn::abc(reg_op::r_inlined_field, step_reg, static_cast<uint8_t>(first.at), static_cast<uint8_t>(first.source << 4 | first.kind)), entry_callee_ip); }
				}
				for (const leaf_array& array : arrays) {
					if (!array.held) { continue; }
					uint32_t from = array.from;
					uint16_t at = array.at;
					if (from == k_array_name) {
						at = name_row(at);
					} else if (from == k_array_reg) {
						const bool field = !is_probed && argument(at).at == operand::where::field;
						if (field) { from = k_array_own_field; }
						at = is_probed ? probed_args[at].a_reg : field || argument(at).at == operand::where::local ? argument(at).reg : position(base_depth + at);
					}
					const auto type = std::find(out_->array_types.begin(), out_->array_types.end(), array.type);
					emit_inl(reg_insn::abx(reg_op::r_inlined_array, array.reg, at), entry_callee_ip);
					emit_inl_word(reg_insn{ static_cast<uint32_t>(type - out_->array_types.begin()) | from | static_cast<uint32_t>(array.elements) << k_array_kind_shift }, entry_callee_ip);
					if (type == out_->array_types.end()) { out_->array_types.push_back(array.type); }
				}
				// R[dst] = the element of a buffer of ints or floats. The register that would hold the array is written by a miss alone
				const auto emit_typed_read = [&](const leaf_access& of, uint8_t lent_in, uint8_t dst, uint32_t cip) -> uint32_t {
					const leaf_array& array = arrays[of.array - 1];
					const uint8_t holds = of.lent ? lent_in : array.reg;
					emit_inl(of.lent ? reg_insn::abc(reg_op::r_inlined_field, holds, static_cast<uint8_t>(array.at), k_ifield_arr_index) : reg_insn::abc(reg_op::r_held_index_s, holds, holds), cip);
					return emit_inl(reg_insn::abc(scalar_of(of.lent ? of.b : array.elements) == vkind::int_kind ? reg_op::r_arr_get_si : reg_op::r_arr_get_sf, dst, holds, reg_map[of.c]), cip);
				};
				const auto emit_access = [&](const leaf_access& of, uint8_t a, uint32_t cip, uint32_t read_cip) {
					const uint8_t from = of.from ? arrays[of.from - 1].reg : a;
					emit_inl(reg_insn::abc(reg_op::r_inlined_elem, from, of.from ? reg_map[of.b] : uint8_t{0}, of.c == k_reg_none ? k_reg_none : reg_map[of.c]), cip);
					emit_inl_word(reg_insn{ of.how | arrays[of.array - 1].reg }, read_cip);
				};
				std::vector<uint32_t> word_pc(crc.body_words + 1, k_invalid_u32);
				struct local_fixup { uint32_t word; uint32_t target_w; uint8_t form; };
				std::vector<local_fixup> lfix;
				std::vector<uint32_t> ret_jumps;
				uint32_t last_result = k_invalid_u32;   // the last word emitted, where its A is all it writes
				for (uint32_t w = 0; w < crc.body_words;) {
					word_pc[w] = static_cast<uint32_t>(out_->code.size());
					if (!reached[w]) { ++w; continue; }
					const reg_insn ins = crc.code[w].alone();
					const reg_op op = ins.op();
					const bool two = reg_op_two_words(op);
					const reg_inline_site* const within = leaves.empty() ? nullptr : crc.inline_site_at(w);
					const auto ip_at = [&](uint32_t word) { return within ? crc.inlined_ip(*within, word) : word < crc.source_ips.size() ? crc.source_ips[word] : 0u; };
					const uint32_t cip = ip_at(w);
					uint32_t next_w = w + (two ? 2u : 1u);
					const bool is_last = w == last_word;
					const auto emit_count = [&](uint8_t dst, bool empty) {   // size() or empty(), as ask_array took it
						if (access[w].lent) { emit_inl(reg_insn::abc(reg_op::r_inlined_field, reg_map[dst], static_cast<uint8_t>(arrays[access[w].array - 1].at), empty ? k_ifield_empty : k_ifield_size), cip); }
						else { emit_access(access[w], reg_map[dst], cip, cip); }
					};
					switch (op) {
					case reg_op::r_mov_s: case reg_op::r_mov_v:
						if (op == reg_op::r_mov_s && (ins.c() & k_mov_exit)) { emit_inl(reg_insn::abc(reg_op::r_guard_kind, reg_map[ins.b()], ins.c() & k_mov_kind, reg_map[ins.a()]), cip); }
						else { emit_inl(reg_insn::abc(reg_op::r_mov_s, reg_map[ins.a()], reg_map[ins.b()]), cip); }
						break;
					case reg_op::r_decl_v:
						emit_inl(reg_insn::abc(reg_op::r_mov_s, reg_map[ins.b()], reg_map[ins.a()]), cip);
						break;
					case reg_op::r_deref_v: case reg_op::r_deref_k: case reg_op::r_deref_index: case reg_op::r_deref_index_s:
						if (ic_mode_of_word[w]) { emit_inl(reg_insn::abc(reg_op::r_mov_s, reg_map[ins.a()], reg_map[ins.b()]), cip); }
						break;
					case reg_op::r_mov_t: case reg_op::r_i2f: case reg_op::r_c2i: case reg_op::r_to_int: case reg_op::r_to_bool:
					case reg_op::r_neg_i: case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_not_b:
					case reg_op::r_add_ik: case reg_op::r_math_f:
						last_result = emit_inl(reg_insn::abc(op, reg_map[ins.a()], reg_map[ins.b()], ins.c()), cip);
						break;
					case reg_op::r_load_i16:
						if (!held_by_loop[w]) { emit_inl(reg_insn::asbx(op, reg_map[ins.a()], ins.sbx()), cip); }
						break;
					case reg_op::r_load_b: case reg_op::r_load_null:
						emit_inl(reg_insn::abc(op, reg_map[ins.a()], ins.b(), ins.c()), cip);
						break;
					case reg_op::r_this_get_k:
						emit_inl(reg_insn::abc(reg_op::r_inlined_field, reg_map[ins.a()], ins.b(), ins.c()), cip);
						break;
					case reg_op::r_this_set_v:
						if (word_kind[w] == vkind::int_kind && field_of(static_cast<uint8_t>(ins.bx())) == vkind::float_kind) { emit_inl(reg_insn::abc(reg_op::r_i2f, reg_map[ins.a()], reg_map[ins.a()]), cip); }
						emit_inl(reg_insn::abc(reg_op::r_inlined_set, reg_map[ins.a()], static_cast<uint8_t>(ins.bx())), cip);
						break;
					case reg_op::r_this_step: {   // the field's value, one more or less (which may overflow, the store undone), the store
						const uint8_t kind = static_cast<uint8_t>(script_value::TYPEID_INT);
						const bool old = (ins.c() & k_step_old) != 0;
						const uint8_t read = old ? reg_map[ins.a()] : step_reg, stepped = old ? step_reg : reg_map[ins.a()];
						emit_inl(reg_insn::abc(reg_op::r_inlined_field, read, ins.b(), kind), cip);
						emit_inl(reg_insn::abc(reg_op::r_add_ik, stepped, read, static_cast<uint8_t>(static_cast<int8_t>((ins.c() & k_step_up) ? 1 : -1))), cip);
						emit_inl(reg_insn::abc(reg_op::r_inlined_set, stepped, ins.b()), cip);
						break;
					}
					case reg_op::r_this_compound: {
						const vkind field = field_of(ins.b());
						const uint8_t value = reg_map[ins.a()];
						const token_type token = ins.c() == compound_plus ? token_type::plus : ins.c() == compound_minus ? token_type::minus : token_type::star;
						emit_inl(reg_insn::abc(reg_op::r_inlined_field, step_reg, ins.b(), typeid_of(field)), cip);
						if (field == vkind::float_kind && word_kind[w] == vkind::int_kind) { emit_inl(reg_insn::abc(reg_op::r_i2f, value, value), cip); }
						emit_inl(reg_insn::abc(field == vkind::int_kind ? int_arith_of(token) : float_arith_of(token), value, step_reg, value), cip);
						emit_inl(reg_insn::abc(reg_op::r_inlined_set, value, ins.b()), cip);
						break;
					}
					case reg_op::r_get_name: case reg_op::r_inlined_name:
						if (kind_of_storage(crc.name_rows[ins.bx()].expected_scalar_typeid) != vkind::unknown) { emit_inl(reg_insn::abx(reg_op::r_inlined_name, reg_map[ins.a()], name_row(ins.bx())), cip); }
						break;
					case reg_op::r_field_get_ic:
						emit_inl(reg_insn::abc(reg_op::r_inlined_field, reg_map[ins.a()], ic_slot_of_word[w], ic_mode_of_word[w]), cip);
						break;
					case reg_op::r_this_get_v: case reg_op::r_this_index: case reg_op::r_this_index_s: case reg_op::r_this_index_t:
						if (ic_mode_of_word[w]) { emit_inl(reg_insn::abc(reg_op::r_inlined_field, reg_map[ins.a()], op == reg_op::r_this_get_v ? static_cast<uint8_t>(ins.bx()) : ins.b(), ic_mode_of_word[w]), cip); }
						break;
					case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf: case reg_op::r_arr_get_v:
						if (const vkind k = scalar_of(access[w].b); k == vkind::int_kind || k == vkind::float_kind) {
							last_result = emit_typed_read(access[w], reg_map[ins.b()], reg_map[ins.a()], cip);
							break;
						}
						emit_access(access[w], reg_map[ins.a()], cip, cip);
						break;
					case reg_op::r_arr_set_v:
						emit_access(access[w], reg_map[ins.a()], cip, cip);
						next_w = w + 3;
						break;
					case reg_op::r_elem_put:
						emit_access(access[w], reg_map[access[w].from ? 0 : ins.a()], ip_at(access[w].store_word), ip_at(access[w].read_word));
						next_w = w + 2 + ((crc.code[w + 1].raw >> k_put_words_shift) & k_put_words_mask);
						break;
					case reg_op::r_inlined_elem:
						emit_access(access[w], reg_map[access[w].from ? 0 : ins.a()], cip, ip_at(w + 1));
						break;
					case reg_op::r_call_builtin: {
						emit_count(crc.builtin_sites[ins.bx()].ret_dst, crc.builtin_runtime[ins.bx()].inline_op == 2);
						break;
					}
					case reg_op::r_load_k_s: case reg_op::r_load_k_v:
						if (!held_by_loop[w]) { emit_inl(reg_insn::abx(op, reg_map[ins.a()], const_map[ins.bx()]), cip); }
						break;
					case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii:
					case reg_op::r_bit_and_ii: case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii:
					case reg_op::r_add_ff: case reg_op::r_sub_ff: case reg_op::r_mul_ff: case reg_op::r_div_ff:
						last_result = emit_inl(reg_insn::abc(op, reg_map[ins.a()], left_constant[w] != k_reg_none ? left_constant[w] : reg_map[ins.b()],
						                                     right_constant[w] != k_reg_none ? right_constant[w] : reg_map[ins.c()]), cip);
						break;
					case reg_op::r_math_many: case reg_op::r_cmp_val:
						emit_inl(reg_insn::abc(op, reg_map[ins.a()], reg_map[ins.b()], reg_map[ins.c()]), cip);
						emit_inl_word(op == reg_op::r_math_many ? reg_insn{ (crc.code[w + 1].raw & ~0xFFu) | reg_map[crc.code[w + 1].raw & 0xFFu] } : crc.code[w + 1], cip);
						break;
					case reg_op::r_jmp:
						lfix.push_back({ emit_inl(reg_insn::sj(op, 0), cip), static_cast<uint32_t>(static_cast<int32_t>(w) + 1 + ins.off()), 0 });
						break;
					case reg_op::r_jtrue_b: case reg_op::r_jfalse_b:
						lfix.push_back({ emit_inl(reg_insn::asbx(op, reg_map[ins.a()], 0), cip), static_cast<uint32_t>(static_cast<int32_t>(w) + 1 + ins.sbx()), 1 });
						break;
					case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ff:
						emit_inl(reg_insn::abc(op, left_constant[w] != k_reg_none ? left_constant[w] : reg_map[ins.a()],
						                       right_constant[w] != k_reg_none ? right_constant[w] : reg_map[ins.b()], ins.c()), cip);
						lfix.push_back({ emit_inl_word(reg_insn::rel(0), cip), static_cast<uint32_t>(static_cast<int32_t>(w) + 2 + crc.code[w + 1].i32()), 2 });
						break;
					case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ck:
						emit_inl(reg_insn::abc(op, reg_map[ins.a()], ins.b(), ins.c()), cip);
						lfix.push_back({ emit_inl_word(reg_insn::rel(0), cip), static_cast<uint32_t>(static_cast<int32_t>(w) + 2 + crc.code[w + 1].i32()), 2 });
						break;
					case reg_op::r_guard_kind:
						emit_inl(reg_insn::abc(op, reg_map[ins.a()], ins.b(), reg_map[ins.c()]), cip);
						break;
					case reg_op::r_inlined_set:
						emit_inl(reg_insn::abc(op, reg_map[ins.a()], ins.b()), cip);
						break;
					case reg_op::r_inlined_field:
						if (ins.c() == k_ifield_size || ins.c() == k_ifield_empty) { emit_count(ins.a(), ins.c() == k_ifield_empty); }
						else if (ins.c() != k_ifield_arr_index) { emit_inl(reg_insn::abc(op, reg_map[ins.a()], ins.b(), ins.c()), cip); }
						break;
					case reg_op::r_call_direct: {
						reg_inlined_new made;
						cand.constructs(crc.call_sites[ins.bx()], crc.call_runtime[ins.bx()], made);
						for (uint32_t k = 0; k < crc.call_sites[ins.bx()].argc; ++k) {
							if (widened[w] & (1u << k)) { emit_inl(reg_insn::abc(reg_op::r_i2f, reg_map[ins.a() + k], reg_map[ins.a() + k]), cip); }
						}
						out_->inlined_news.push_back(std::move(made));
						emit_inl(reg_insn::abx(reg_op::r_inlined_new, reg_map[ins.a()], static_cast<uint16_t>(out_->inlined_news.size() - 1)), cip);
						if (result_reg != reg_map[ins.a()]) { emit_inl(reg_insn::abc(reg_op::r_mov_v, result_reg, reg_map[ins.a()], k_mov_steal), cip); }
						next_w = w + 2;
						if (!is_last) { ret_jumps.push_back(emit_inl(reg_insn::sj(reg_op::r_jmp, 0), cip)); }
						break;
					}
					case reg_op::r_ret_s: case reg_op::r_ret_v: {
						if (post_op != 1) {
							const uint8_t src = reg_map[ins.a()];
							if (ret_needs_i2f && ret_word_kind[w] == vkind::int_kind) {
								emit_inl(reg_insn::abc(reg_op::r_i2f, result_reg, src), cip);
								if (lands_on_value) { emit_inl(reg_insn::abc(reg_op::r_mov_t, ret_dst, result_reg), cip); }
							} else if (lands_on_value) {
								emit_inl(reg_insn::abc(reg_op::r_mov_t, ret_dst, src), cip);
							} else if (last_result != k_invalid_u32 && last_result + 1 == out_->code.size() && !join_seen[w] && ins.a() >= crc.operand_base && out_->code[last_result].a() == src) {
								reg_insn& made = out_->code[last_result];   // computed for the return: into the result itself
								made = reg_insn{ (made.raw & ~0x0000FF00u) | (static_cast<uint32_t>(result_reg) << 8) };
							} else if (src != result_reg) {
								emit_inl(reg_insn::abc(reg_op::r_mov_s, result_reg, src), cip);
							}
						}
						if (!is_last) { ret_jumps.push_back(emit_inl(reg_insn::sj(reg_op::r_jmp, 0), cip)); }
						break;
					}
					case reg_op::r_ret_void: case reg_op::r_halt:
						if (post_op != 1) { emit_inl(reg_insn::abc(reg_op::r_load_null, lands_on_operand ? result_reg : ret_dst), cip); }
						if (!is_last) { ret_jumps.push_back(emit_inl(reg_insn::sj(reg_op::r_jmp, 0), cip)); }
						break;
					default:
						break;
					}
					w = next_w;
				}
				// Ensure [entry_pc, end_pc) always has at least 1 word that can be rewritten in place to r_jmp -> twin_pc
				if (out_->code.size() == entry_pc) {
					emit_inl(reg_insn::sj(reg_op::r_jmp, 0), entry_callee_ip);
				}
				const uint32_t end_pc = static_cast<uint32_t>(out_->code.size());
				word_pc[crc.body_words] = end_pc;
				for (size_t i = held.size(); i-- > 0;) {   // the last operand first, as a call's window goes; the result lands on the first
					if (held[i] != ret_dst || !lands_on_operand) { emit(reg_insn::abc(reg_op::r_load_null, held[i]), ip); }
					else { emit(of_class ? reg_insn::abc(reg_op::r_mov_v, ret_dst, result_reg, k_mov_steal) : reg_insn::abc(reg_op::r_mov_t, ret_dst, result_reg), ip); }
				}
				for (const local_fixup& lf : lfix) {
					const uint32_t target = word_pc[lf.target_w];
					const int32_t off = static_cast<int32_t>(target) - static_cast<int32_t>(lf.word + 1);
					if (lf.form == 2) { out_->code[lf.word] = reg_insn::rel(off); }
					else if (lf.form == 0) { out_->code[lf.word] = reg_insn::sj(out_->code[lf.word].op(), off); }
					else { out_->code[lf.word] = reg_insn::asbx(out_->code[lf.word].op(), out_->code[lf.word].a(), static_cast<int16_t>(off)); }
				}
				for (const uint32_t rj : ret_jumps) {
					out_->code[rj] = reg_insn::sj(reg_op::r_jmp, static_cast<int32_t>(end_pc) - static_cast<int32_t>(rj + 1));
				}
				// Configure call_site for the slow twin (exact ret_land so any reload changing return type deopts cleanly!)
				const vkind landed_ret = (post_op == 0 && typeid_of(inferred_ret) != 0) ? inferred_ret : predicted_result(ip, post_op);
				reg_call_site& cs = out_->call_sites[cs_idx];
				reg_call_runtime& rt = out_->call_runtime[cs_idx];
				if (is_method) { cs.recv_reg = recv_pos; }
				rt.leaf = inline_idx;
				cs.arg_base = arg_base;
				cs.ret_land = static_cast<uint16_t>(ret_dst | typeid_of(landed_ret) << 8);
				if (post_op == 1) { cs.flags |= k_rcall_discard; }
				rt.post_op = post_op;

				reg_inline_site is;
				is.entry_pc = entry_pc;
				is.end_pc = end_pc;
				is.call_source_ip = ip;
				is.callee_ip_base = callee_ip_base;
				is.callee_name_id = cand.callee_name_id;
				is.argc = argc;
				is.made_for = is.expected_cd = cand.expected_cd;
				is.arg_cd[0] = arg_cd[0];
				is.arg_cd[1] = arg_cd[1];
				is.arg_min_slots[0] = arg_min_slots[0];
				is.arg_min_slots[1] = arg_min_slots[1];
				is.callee_chunk = std::move(cand.callee_chunk);
				is.callee_decl = std::move(cand.callee_decl);
				is.kind = cand.kind;
				is.needs_class_guard = cand.needs_class_guard || constructions != 0;
				if (recv_guard_reg == k_reg_field) { is.recv_field = live[0].reg; }
				for (const reg_inline_site* const leaf : leaves) {
					reg_nested_leaf n;
					n.entry_pc = word_pc[leaf->entry_pc];
					n.end_pc = word_pc[leaf->end_pc];
					n.call_ip = leaf->call_source_ip;
					n.callee_name_id = leaf->callee_name_id;
					n.argc = leaf->argc;
					n.kind = leaf->kind;
					n.callee_chunk = leaf->callee_chunk;
					n.callee_decl = leaf->callee_decl;
					is.nested.push_back(std::move(n));
					is.needs_class_guard = is.needs_class_guard || leaf->needs_class_guard;
				}
				out_->leaf_levels = std::max(out_->leaf_levels, constructions || !leaves.empty() ? 2u : 1u);
				out_->inline_sites.push_back(std::move(is));

				twin_note tn;
				tn.inline_idx = inline_idx;
				tn.cs_idx = cs_idx;
				tn.probe_ip = probe_ip;
				tn.ip = ip;
				tn.join_pc = static_cast<uint32_t>(out_->code.size());
				tn.guard_rel_word = guard_rel_word;
				tn.arg_base = arg_base;
				tn.is_method = is_method;
				tn.twin_stack = std::move(twin_stack);
				tn.elements = std::move(elements);
				twins_.push_back(std::move(tn));

				inline_words_emitted_ += (end_pc - entry_pc);
				stack_.resize(recv_depth);
				if (post_op == 0) { push_result(ip, ret_dst, landed_ret); }
				last_writer_ = k_invalid_u32;
				return true;
			}

			bool getter_may_answer(uint32_t ip) const {
				const vm_instruction& ins = c_.code[ip];
				return ins.op == opcode::op_load && ins.a >= all_slots_ && c_.member_class && !this_field(ip) && !(ip < c_.this_global_ips.size() && c_.this_global_ips[ip] == ins.b + 1);
			}

			// Match op_probe_callee at probe_ip to its op_call_from_scratch (same call_sites index).
			// Sets out_pure = true only when every op between probe_ip and call_ip is straight-line,
			// non-throwing, and side-effect-free (so callee-first probing can be elided safely).
			// quiet: an argument runs no code and names no site ahead of the call, so the call may find its callee itself. pure: nor does one raise
			uint32_t find_direct_call(uint32_t probe_ip, uint32_t site_idx, uint32_t argc, bool& out_pure, bool& quiet) const {
				out_pure = true;
				if (argc > 16 || site_idx >= src_->call_sites.size() || !src_->call_sites[site_idx].staged_argument_slots.empty()) {
					return k_invalid_u32;
				}
				const int32_t want_depth = depth_at_[probe_ip] + static_cast<int32_t>(argc);
				for (uint32_t k = probe_ip + 1; k < c_.code.size(); ++k) {
					const vm_instruction& ki = c_.code[k];
					if (ki.op == opcode::op_call_from_scratch && ki.b == site_idx) {
						quiet = quiet || out_pure;
						if (ki.a == argc && depth_at_[k] == want_depth) { return k; }
						return k_invalid_u32;
					}
					if ((ki.op == opcode::op_sleep || ki.op == opcode::op_format_call) && ki.b == site_idx) {
						return k_invalid_u32;
					}
					if (ki.op == opcode::op_yield) { return k_invalid_u32; }   // what saves or clones a coroutine parked here knows its pending entry, not the frame's word
					if (ki.op == opcode::op_capture_arg || (ki.op == opcode::op_cast && !casts_value(ki)) || depth_at_[k] < 0) { quiet = false; }   // a place taken there boxes its local: the frame leaves its registers ahead of the call
					if (getter_may_answer(k)) { quiet = false; }
					if (out_pure) {
						if (targets_[k] || depth_at_[k] < 0) {
							out_pure = false;
						} else if (ki.op == opcode::op_const || ki.op == opcode::op_null || ki.op == opcode::op_true ||
						           ki.op == opcode::op_false || ki.op == opcode::op_this || ki.op == opcode::op_dup || ki.op == opcode::op_pop) {
							// non-throwing, non-mutating
						} else if (ki.op == opcode::op_load && ki.a != k_invalid_u32 && ki.a < all_slots_ && plain_[ki.a] && ki.c == 0) {
							// plain local slot load: non-throwing, non-mutating
						} else {
							out_pure = false;
						}
					}
				}
				return k_invalid_u32;
			}

			// Match op_probe_member (b == 0) at probe_ip to its op_call_method, op_call_builtin or op_class_operator (same call_sites index).
			uint32_t find_method_call(uint32_t probe_ip, uint32_t site_idx) const {
				if (site_idx >= src_->call_sites.size()) { return k_invalid_u32; }
				const call_site& s = src_->call_sites[site_idx];
				const auto* member = static_cast<const member_expr*>(c_.nodes[s.member_node].get());
				if (!member || member->null_safe || (member->object && member->object->get_type() == node_type::super_expr)) {
					return k_invalid_u32;
				}
				for (uint32_t k = probe_ip + 1; k < c_.code.size(); ++k) {
					const vm_instruction& ki = c_.code[k];
					if ((ki.op == opcode::op_call_method || ki.op == opcode::op_call_builtin || ki.op == opcode::op_class_operator) && ki.b == site_idx) {
						if (ki.a <= 16 && depth_at_[k] == depth_at_[probe_ip] + static_cast<int32_t>(ki.a)) { return k; }
						return k_invalid_u32;
					}
				}
				return k_invalid_u32;
			}

			std::shared_ptr<const chunk> src_;
			const chunk& c_;                         // the source, or its body_view
			uint32_t far_ = 0;
			bool holds_consts_ = false;
			bool long_branches_ = false;
			bool branches_too_far_ = false;
			uint32_t all_slots_ = 0;                 // frame_slots_ and the far ones
			const std::vector<parameter>* parameters_;
			reg_scalar_types scalars_;
			bool escapes_;
			const reg_inline_hooks* inliner_ = nullptr;
			std::shared_ptr<reg_chunk> out_;
			std::vector<int32_t> depth_at_;
			std::vector<bool> targets_;
			std::vector<bool> read_late_;   // per ip: it pushes the container of an a[i] or an a[i] = v whose index runs no code, or a built-in call's receiver whose arguments run none, read where it lives by that op
			std::vector<reg_slot_kind> raw_;
			std::vector<bool> plain_;
			std::vector<bool> char_slot_;
			std::vector<bool> reference_slot_;
			std::vector<operand> stack_;
			std::vector<jump_fixup> fixups_;
			std::vector<std::pair<uint32_t, uint32_t>> held_loops_;   // (head ip, last ip): the loops whose containers stand in registers of their own
			std::vector<bool> waits_;   // and of those the containers: what their index reads comes after them
			std::vector<bool> container_only_;   // per ip: find_containers
			std::vector<uint32_t> views_;        // per ip: at a receiver_view find_view took, the instructions that read its element, else 0
			std::vector<bool> read_again_;       // and those instructions
			std::vector<exit_note> exits_;
			struct twin_note {
				uint16_t inline_idx = 0;
				uint32_t builtin_idx = k_invalid_u32;   // a CALL_BUILTIN's, not an inlined call's
				uint16_t cs_idx = 0;
				uint32_t probe_ip = k_invalid_u32;
				uint32_t ip = 0;
				uint32_t join_pc = 0;   // where the call's result stands and its operands are gone
				uint32_t guard_rel_word = k_invalid_u32;
				uint8_t arg_base = 0;
				bool is_method = false;
				std::vector<operand> twin_stack;
				std::vector<element_words> elements;
				std::vector<made_vector> vectors;
			};
			std::vector<twin_note> twins_;
			struct copied_note { uint32_t pc; uint32_t word; uint16_t site; uint8_t note; };   // a word of copy_call's: the callee's word it stands for, its site and its note
			std::vector<copied_note> copies_;
			uint32_t words_copied_ = 0;   // for reg_inline_hooks::exit_every
			uint32_t twins_at_ = 0;
			uint32_t inline_max_reg_ = 0;
			uint32_t inline_words_emitted_ = 0;
			std::vector<std::pair<uint32_t, uint32_t>> switch_fixups_;   // (SWITCH_I word, source table)
			struct kconst { vkind kind = vkind::int_kind; int64_t bits = 0; uint32_t constant = k_invalid_u32; uint8_t reg = 0; };
			std::vector<kconst> kconsts_;
			std::vector<bool> float_picks_;   // per ip: the min, max or clamp there goes into a float (picks_read)
			std::vector<std::pair<uint32_t, uint32_t>> picks_of_picks_;   // (a pick, the pick it is an operand of)
			bool picks_land_ = false;
			bool yields_ = false;
			bool kconsts_wanted_ = false;
			bool kconsts_frozen_ = false;   // the second pass's positions sit above the constants the first pass found
			std::vector<uint32_t> probe_word_until_;   // per frame probe word (reg_call_site::callee_reg): the call ip of the probe that holds it
			std::vector<std::pair<uint32_t, uint32_t>> loops_;
			std::vector<bool> in_loop_;
			std::vector<int32_t> paired_cs_;
			std::vector<int32_t> paired_ct_;   // an op_new's construction site, once an element read for one of its arguments asked for it
			uint32_t skip_ip_ = k_invalid_u32;
			uint32_t skip_until_ip_ = 0;
			uint32_t path_first_ = k_invalid_u32, path_last_ = 0;   // the last read path's first instruction and its last
			uint32_t path_end_ = 0;                  // the instruction after the statement store_through_path last took
			uint32_t frame_slots_ = 0;
			uint32_t operand_base_ = 0;
			uint32_t max_depth_ = 0;
			uint32_t last_writer_ = k_invalid_u32;   // the code size right after the op that wrote the top's position
			struct arrival { uint32_t ways = 0; std::vector<vkind> kinds; };
			std::vector<uint32_t> ends_way_;         // per op_jump: the instruction behind what its way does itself of its target's, 0: it only jumps
			std::vector<uint32_t> jumps_in_;         // per ip: the branches ahead that jump there, k_invalid_u32 where anything else does
			std::vector<uint32_t> ways_in_;          // the same, and the instruction before it where that runs on into it
			std::vector<arrival> arrivals_;          // the ways translated so far
			size_t last_fetch_ = SIZE_MAX;           // the word of the last THIS_GET_V or DEREF_V a LOAD wrote
			size_t prior_fetch_ = SIZE_MAX;          // and of the fetch before that one
			uint32_t last_head_ = 0;                 // the last op's first word
			struct beginning { uint32_t word; uint32_t ip; reg_insn ahead; bool settled; };   // the instruction ip begins at the word, behind the op whose first word is ahead
			std::vector<beginning> begins_;          // of a form that takes consts' numbers
			uint32_t settled_ = 0;                   // the last one that did more than only_fills
			const char* refusal_ = nullptr;
			bool watching_ = false;
			const reg_observation* seen_ = nullptr;
			const std::vector<bool>& dropped_;       // slots an earlier translation over the same notes gave up
			uint32_t dropped_slot_ = k_invalid_u32;
			const std::vector<uint8_t>* kinds_;      // static_kinds, or seen_kinds_
			std::vector<uint8_t> seen_kinds_;
			std::vector<bool> assumed_;              // raw slots by what they were seen to hold: each value they take is tested in the form
		};

	} // namespace

	// The operand stack's change at each op of the general form (vm_compiler::reference), read from each op's handler
	bool stack_effect(const vm_instruction& ins, const chunk& c, uint32_t& pops, uint32_t& pushes) {
		pops = 0;
		pushes = 0;
		switch (ins.op) {
		// ---- constants and stack shuffles ----
		case opcode::op_const:        pushes = 1; break;                       // push_constant (vm_backend.hpp:1992); case vm_backend.cpp:29950
		case opcode::op_null:
		case opcode::op_true:
		case opcode::op_false:        pushes = 1; break;                       // exec_stack_trivial vm_backend.cpp:29405-29411; case 30372
		case opcode::op_dup:          pushes = 1; break;                       // exec_stack_trivial vm_backend.cpp:29411 (peeks the top, pushes its copy)
		case opcode::op_pop:          pops = 1; break;                         // exec_discard_top vm_backend.cpp:14342; case 29964
		case opcode::op_to_bool:      pops = 1; pushes = 1; break;             // exec_to_bool vm_backend.cpp:29385
		case opcode::op_deref_top:                                             // exec_deref_top vm_backend.cpp:29391-29403
			if (ins.a == deref_temporary) { pops = 2; pushes = 1; }
			else if (ins.a == deref_part) { pops = 1; pushes = 2; }
			else { pops = 1; pushes = 1; }                                     //   a=0 / a=1: the top rewritten in place
			break;

		// ---- names ----
		case opcode::op_load:         pushes = 1; break;                       // exec_load / exec_load_impl / take_temp_value vm_backend.cpp:3809-3881, 33371; case 29974
		case opcode::op_store:                                                 // exec_store 3886, store_popped_value 3910 (pop at 3964), store_scalar_lane 4153, store_ref_alias_var 4069
			pops = 1;
			pushes = (ins.c & store_flag_no_result) ? 0u : 1u;                 //   the op itself skips the push (no POP follows); reference mode never sets the flag
			break;
		case opcode::op_compound_store:                                        // exec_compound_store 4640 / _name 4674 / _full 4699; compound_append_string 4688
			pops = 1;                                                          //   pops the rhs only; the target is a slot/name
			pushes = (ins.c & compound_flag_no_result) ? 0u : 1u;              //   the op skips the push; reference mode never sets the flag
			break;
		case opcode::op_incdec:                                                // exec_incdec vm_backend.cpp:5167-5278
			pushes = (ins.c & incdec_flag_no_result) ? 0u : 1u;                //   the op skips the push; reference mode never sets the flag (compile_unary, vm_compiler.cpp:11981-11990)
			break;

		// ---- declarations ----
		case opcode::op_decl_var:     pops = ins.b != 0 ? 1u : 0u; break;      // exec_decl_var 15501 / exec_decl_var_full 15591 (pops only when has_initializer)
		case opcode::op_decl_ref_value: pops = 1; break;                       // exec_decl_ref_value vm_backend.cpp:15988-15991
		case opcode::op_decl_ref_path: pushes = 1; break;                      // exec_decl_ref_path (a bool; the declaration's slot is its DECL_REF_VALUE's)
		case opcode::op_decl_keep:    pushes = 1; break;                       // exec_decl_keep vm_backend.cpp:29170-29190 (a bool; JUMP_IF_TRUE follows)
		case opcode::op_field_init:   pops = 1; break;                         // exec_field_init vm_backend.cpp:19937-19940 (chunk::field_inits[a])
		case opcode::op_func_decl:    break;                                   // declare_function
		case opcode::op_class_decl:   break;                                   // exec_class_decl vm_backend.cpp:26225
		case opcode::op_enum_decl:    break;                                   // exec_enum_decl vm_backend.cpp:26198

		// ---- operators ----
		case opcode::op_binary:       pops = 2; pushes = 1; break;             // exec_binary vm_backend.cpp:5434-5461
		case opcode::op_unary:        pops = 1; pushes = 1; break;             // exec_unary vm_backend.cpp:5291 (unary_in_place rewrites the top)
		case opcode::op_math:         pops = ins.b; pushes = 1; break;         // exec_math 15318 / exec_math_kernel 15351 (b = argc <= 8)
		case opcode::op_vec_words:    pops = 1; pushes = 1; break;
		case opcode::op_cast:                                                  // exec_cast vm_backend.cpp:28956; mode 0 pops at 29027-29028
			pops = ins.b == 0 ? 1u : 0u;                                       //   b = detail::cast_operand_mode: 0 value (popped), 1 identifier, 2 lvalue chain (nothing on the stack)
			pushes = 1;
			break;
		case opcode::op_case_eq:      pops = 2; pushes = 1; break;             // exec_case_eq vm_backend.cpp:27815-27824
		case opcode::op_array:        pops = literal_positions(ins.a & ~k_array_literal_typed); pushes = 1; break;   // exec_array 2896 / typed_literal_lands 2852
		case opcode::op_map:          pops = literal_positions(2 * ins.a); pushes = 1; break;     // exec_map vm_backend.cpp:2928-2956
		case opcode::op_literal_piece: pops = std::min(ins.a - ins.b, k_literal_piece) + (ins.b ? 1u : 0u); pushes = 1; break;   // exec_literal_piece
		case opcode::op_closure: {                                             // exec_closure vm_backend.cpp:19422 (init_base 19438, truncate 19842)
			const closure_proto& proto = c.closure_protos[ins.a];
			uint32_t init_count = 0;
			for (const auto& capture : proto.captures) { if (capture.init) { ++init_count; } }
			pops = init_count;                                                 //   the init-captures' values, in capture order
			pushes = 1;
			break;
		}

		// ---- subscripts ----
		case opcode::op_index:        pops = 2; pushes = 1; break;             // exec_index_impl vm_backend.cpp:7061 (pops 7069/7072)
		case opcode::op_index_store:  pops = 3; pushes = 1; break;             // exec_index_store 7388, exec_index_assign 7239, object_element_copy_store 14744: [value, container, index] -> result, every path
		case opcode::op_index_compound_fused: pops = 3; pushes = 1; break;     // exec_index_compound_fused 15166, exec_index_compound 7286: [container, index, rhs] (or [rhs, container, index] with compound_flag_value_first) -> result

		// ---- members ----
		case opcode::op_this:         pushes = 1; break;                       // exec_this vm_backend.cpp:19925
		case opcode::op_super:        pushes = 1; break;                       // exec_super vm_backend.cpp:19964
		case opcode::op_get_member:                                            // exec_get_member_at vm_backend.cpp:21766-21777
			pops = ins.b == 0 ? 1u : 0u;                                       //   b=0 pops the object; b=slot+1 reads the frame slot (never in reference mode: member_base_slot needs typed_lowering_)
			pushes = 1;
			break;
		case opcode::op_get_member_path:                                       // exec_get_member_path vm_backend.cpp:22807-22827
			pops = c.member_path_protos[ins.b].root_slot == k_invalid_u32 ? 1u : 0u;   // the chain's root value was pushed (always so in reference mode)
			pushes = 1;
			break;
		case opcode::op_get_static:   pushes = 1; break;                       // exec_get_static vm_backend.cpp:22949-22955 (fold_static_read refuses in reference mode, 23045)
		case opcode::op_set_member:                                            // exec_set_member 23386 / store_member 23416 / land_member_store_result 23603
			pops = 2;                                                          //   [value, object]
			pushes = (ins.b & set_member_flag_no_result) ? 0u : 1u;            //   the op skips the push (no POP follows); reference mode never sets the flag (store_drops_result, vm_compiler.cpp:2312)
			break;
		case opcode::op_member_compound: {                                     // exec_member_compound vm_backend.cpp:23911-23931
			const auto* member = static_cast<const member_expr*>(c.nodes[ins.a].get());
			pops = !member->is_static ? 3u : ins.b ? 1u : 2u;                  //   [object, current, rhs] (no object for a :: target, which reads current itself under its name's symbol); value_first rotates, same count
			pushes = 1;                                                        //   always pushes (compound_flag_no_result only changes the copy)
			break;
		}

		// ---- calls ----
		case opcode::op_probe_callee: break;                                   // exec_probe_callee vm_backend.cpp:16738: operand stack untouched; pending +1
		case opcode::op_probe_member:                                          // exec_probe_member vm_backend.cpp:17283-17293
			if (ins.b == 1) { pops = 1; pushes = 1; }                          //   b=1: a computed callee's callable check, may replace the top with its call operator
			break;                                                             //   b=0: the receiver stays, or the function its field holds takes its place
		case opcode::op_capture_arg:                                           // exec_capture_arg 29210 / capture_arg 17224: rewrites the top argument in place (peeks stack_[size-b-2] for forms 1/2, the pending callee for form 0)
			pops = 1; pushes = 1;
			if (((ins.c >> 2) & 7u) == capture_form_receiver) {                //   capture_receiver: a value read after the arguments goes down to the receiver
				if (ins.a == receiver_replace || ins.a == receiver_path_read) { pushes = 0; }
				else if (ins.a == receiver_reach) { pops = 0; }
				else if (ins.a == receiver_path_ahead) { pushes = 2; }
				else if (ins.a == receiver_path_let_go) { pops = 2; }
			}
			break;
		case opcode::op_call:         pops = ins.a + 1; pushes = 1; break;     // exec_call vm_backend.cpp:18866 (args 18897-18901, callee 18903-18904)
		case opcode::op_call_from_scratch: pops = ins.a; pushes = 1; break;    // exec_call_from_scratch 17521 / call_parked_script 17608 / _general 17818; pending -1
		case opcode::op_format_call:  pops = ins.a; pushes = 1; break;         // exec_format_call vm_backend.cpp:17560-17591; pending -1
		case opcode::op_call_builtin:                                          // exec_call_builtin: the receiver and the arguments, the call's result
		case opcode::op_call_method:  pops = ins.a + 1; pushes = 1; break;     // exec_call_method_general vm_backend.cpp:25301 (receiver at args_base-1); enter_lean_method_call 31910 truncates to args_base-1
		case opcode::op_text_append:  break;                                   // exec_text_append: its pieces and its target stand in slots, constants and the environment
		case opcode::op_class_operator: pops = ins.a + 1; pushes = 1; break;   // exec_class_operator, class_operator_general
		case opcode::op_call_temp:    pops = 1; break;                         // exec_call_temp vm_backend.cpp:5943-5947 (into frame slot a)
		case opcode::op_new:          pops = ins.b; pushes = 1; break;         // exec_new vm_backend.cpp:25855-25870 (b = argc)
		case opcode::op_return_convert: pops = 1; pushes = 1; break;           // exec_return_convert vm_backend.cpp:34051 (top converted in place)

		// ---- constructor prologue ----
		case opcode::op_ctor_scope:   break;                                   // exec_extended vm_backend.cpp:29233 (no-op)
		case opcode::op_ctor_base:    pops = ins.b; pushes = 1; break;         // exec_ctor_base vm_backend.cpp:26995-27046 (a POP always follows, vm_compiler.cpp:2125-2126)
		case opcode::op_ctor_done:    break;                                   // exec_ctor_done vm_backend.cpp:27063
		case opcode::op_ctor_again:   break;                                   // exec_ctor_again (the frame goes on elsewhere)
		case opcode::op_ctor_literals: break;                                  // exec_ctor_literals vm_backend.cpp:27069

		// ---- range-for (the iteration state lives on vm_backend::iter_states_, not the operand stack) ----
		case opcode::op_iter_init:    pops = 1; break;                         // exec_iter_init vm_backend.cpp:27993-27995
		case opcode::op_iter_next:    pushes = 1; break;                       // exec_iter_next 28202 / iter_answer vm_backend.hpp:4084 (a bool; JUMP_IF_FALSE follows)
		case opcode::op_iter_pop:     break;                                   // exec_iter_pop vm_backend.cpp:28635
		case opcode::op_iter_entry:   pushes = 1; break;                       // exec_iter_entry vm_backend.cpp:28508-28530 (RUN-TIME skip pair: see the table)

		// ---- scope ends ----
		case opcode::op_kill_slot:    break;                                   // run_dispatch_loop case 30111-30155 (c != 0: also jumps to c-1; never in reference mode)

		// ---- control flow ----
		case opcode::op_jump:         break;
		case opcode::op_switch_table: break;                                   // the subject is a slot: jumps through chunk::switch_tables[b] or falls to the case tests                                   // case vm_backend.cpp:30296
		case opcode::op_jump_if_false:
		case opcode::op_jump_if_true: pops = 1; break;                         // JAI_JUMP_COND 29583 / exec_jump_cond_slow 29424: pops on both edges
		case opcode::op_return:       pops = ins.a; break;                     // return_from_script_frame 33672 / exec_entry_return 29430: ends the frame
		case opcode::op_implicit_return: pops = 1; break;                      // exec_implicit_return vm_backend.cpp:29439 (program frame only)
		case opcode::op_halt:         break;                                   // case vm_backend.cpp:30320: ends the frame (a function's falls off: returns null)
		case opcode::op_throw:        pops = ins.a; pushes = 1; break;         // exec_throw vm_backend.cpp:27463: never falls through; pushes=1 is NOTIONAL (the expression's value a dead POP after it consumes)
		case opcode::op_yield:        pops = ins.a; pushes = 1; break;         // exec_yield vm_backend.cpp:1995-2005 / exec_yield_dispatch 29475: pushes null, suspends, resumes at ip+1

		// ======== priority 2: other ops reachable with reference_ on (emission sites in the table) ========
		case opcode::op_decl_ref_ident: break;                                 // exec_decl_ref_ident vm_backend.cpp:15923 (binds a slot or name)
		case opcode::op_destructure:  pops = 1; break;                         // exec_destructure vm_backend.cpp:16057 (parts staged above are truncated)
		case opcode::op_loop_back:    break;                                   // case vm_backend.cpp:30299 / exec_loop_back_slow 29455: unconditional jump to a (budget raise)
		case opcode::op_scope_push:
		case opcode::op_scope_pop:
		case opcode::op_scope_pop_n:  break;                                   // cases vm_backend.cpp:30566-30568: environments only
		case opcode::op_bind_captures: break;                                  // exec_bind_captures vm_backend.cpp:19413 (slots only; context B only)
		case opcode::op_from_this:    pushes = 1; break;                       // exec_from_this vm_backend.cpp:19979
		case opcode::op_null_guard:   pops = 1; pushes = 1; break;             // case 30562 / exec_null_guard 29416: top := null when it derefs null, then jump a; same depth on both edges
		case opcode::op_set_static:   pops = 1; pushes = 1; break;             // exec_set_static vm_backend.cpp:23778: [value] -> value (always pushes)
		case opcode::op_namespace_decl:
		case opcode::op_extern_decl:  break;                                   // exec_namespace_decl 26261 (a nested run restores its own base) / exec_extern_decl 26191
		case opcode::op_decl_share:   break;                                   // exec_decl_share vm_backend.cpp:29191
		case opcode::op_try_push:     break;                                   // exec_try_push vm_backend.cpp:27500: records stack_.size(); the handler ip a is entered at THIS depth
		case opcode::op_try_types:
		case opcode::op_try_pop:
		case opcode::op_catch_end:    break;                                   // exec_try_types 29200 / exec_try_pop 27531 / exec_catch_end 27551
		case opcode::op_fresh_cell:   break;                                   // exec_fresh_cell vm_backend.cpp:27539
		case opcode::op_include:      pops = ins.b ? 1u : 0u; pushes = 1; break;   // exec_include vm_backend.cpp:28657 (b = the path is an expression)
		case opcode::op_import:       pops = ins.b; pushes = ins.c ? 1u : 0u; break; // exec_import vm_backend.cpp:28710 (b = computed path count; c = 1 expression form)
		case opcode::op_ref_return_bind: pushes = 1; break;                    // exec_ref_return_bind vm_backend.cpp:28798
		case opcode::op_ref_return_lvalue:                                     // exec_ref_return_lvalue vm_backend.cpp:28881-28912
			pops = ins.c == ref_return_static ? 1u : 2u; pushes = 1; break;    //   C::s / ns::x: the storage replaces the read in place; an element: op_index's
		case opcode::op_ref_target_store: pops = 2; pushes = 1; break;         // exec_ref_target_store vm_backend.cpp:28920: [value, reference] -> result
		case opcode::op_error:        break;                                   // exec_error_op vm_backend.cpp:29445: always raises; 0/0 keeps the dead code after it balanced
		case opcode::op_const_guard:  pops = pushes = ins.b == 2 ? 1u : 0u; break;   // exec_const_guard vm_backend.cpp:16390: b=1 and b=3 peek the top (the top two for a binary's guard), as b=4 and b=5 do a key; b=2 stamps it
		case opcode::op_parallel_for: pops = (ins.b == 0 || ins.b == k_invalid_u32) ? 1u : ins.b; break;   // exec_parallel_for vm_backend.cpp:26214 (b = zip arity)
		case opcode::op_parallel_advance: pops = 1; pushes = 1; break;         // exec_parallel_advance vm_backend.cpp:29349 (the counter replaced in place)
		case opcode::op_parallel_element: pushes = 1; break;                   // exec_parallel_element vm_backend.cpp:29368
		case opcode::op_ctor_delegate: pops = ins.b; pushes = 1; break;        // exec_ctor_delegate vm_backend.cpp:27049 -> push_constructor_frame (a POP always follows)
		case opcode::op_sleep:        pops = ins.a; pushes = 1; break;         // exec_sleep vm_backend.cpp:17593 (pending -1)
		case opcode::op_regex_constant: pushes = 1; break;                     // exec_regex_constant vm_backend.cpp:6069 (the literal texts are chunk rows, nothing on the stack; context B only)
		case opcode::op_concat_pending:                                        // exec_concat_pending vm_backend.cpp:24492-24530 (context B only)
			if (ins.a) { pops = 2; pushes = 2; }                               //   a=1: [snapshot, x1] -> [snapshot', tail]; the snapshot slot may be rewritten to null
			else { pops = 3; pushes = 2; }                                     //   a=0: [snapshot, tail, x] -> [snapshot', tail + x]
			break;
		case opcode::op_concat_store:                                          // exec_concat_store 24715 / _member 24741 / _index 24768 (context B only for member/index)
			switch (ins.c >> concat_store_mode_shift) {
			case concat_store_member: pops = 3; pushes = 1; break;             //   [snapshot, tail, receiver] -> result (a POP follows)
			case concat_store_index:  pops = 4; pushes = 1; break;             //   [snapshot, tail, container, index] -> result (a POP follows)
			default: pops = 2; pushes = (ins.c & store_flag_no_result) ? 0u : 1u; break;   // ident mode: only via the no-result door, unreachable with reference_ on
			}
			break;
		default:
			return false;
		}
		return true;
	}

	std::vector<int32_t> operand_depths(const chunk& code) {
		const uint32_t n = static_cast<uint32_t>(code.code.size());
		std::vector<int32_t> depth(n, -1);
		if (n == 0) { return depth; }
		std::vector<uint32_t> work{0};
		depth[0] = 0;
		auto reach = [&](uint32_t ip, int32_t d) {
			if (ip >= n) { return true; }
			if (depth[ip] < 0) { depth[ip] = d; work.push_back(ip); return true; }
			return depth[ip] == d;
		};
		while (!work.empty()) {
			const uint32_t ip = work.back();
			work.pop_back();
			const vm_instruction& ins = code.code[ip];
			uint32_t pops = 0, pushes = 0;
			if (!stack_effect(ins, code, pops, pushes)) { return {}; }
			const int32_t after = depth[ip] - static_cast<int32_t>(pops) + static_cast<int32_t>(pushes);
			switch (ins.op) {
			case opcode::op_jump: case opcode::op_loop_back:
				if (!reach(ins.a, after)) { return {}; }
				continue;
			case opcode::op_jump_if_false: case opcode::op_jump_if_true: case opcode::op_null_guard: case opcode::op_try_push:
				if (!reach(ins.a, after)) { return {}; }
				break;
			case opcode::op_return: case opcode::op_halt: case opcode::op_throw: case opcode::op_error:
				continue;
			case opcode::op_switch_table:
				for (const uint32_t target : code.switch_tables[ins.b].targets) { if (!reach(target, after)) { return {}; } }
				if (!reach(code.switch_tables[ins.b].no_match, after)) { return {}; }
				break;
			default:
				break;
			}
			if (!reach(ip + 1, after)) { return {}; }
		}
		return depth;
	}

	// How many of a body's slots, its first, stand below its registers: none where they all fit. The registers left leave room above them for the
	// operands, and for what a loop or a leaf keeps in some of its own. slot_limit: a test's, 0 for none
	static uint32_t far_slots_of(uint32_t slots, uint32_t depth, uint32_t slot_limit) {
		static constexpr uint32_t k_kept_free = 48;
		if (slot_limit && slots > slot_limit && slot_limit + depth <= k_reg_limit) { return slots - slot_limit; }
		if (slots + depth - 2 <= k_reg_limit || depth >= k_reg_limit) { return 0; }
		const uint32_t room = k_reg_limit - depth;
		return slots - std::min(slots, room > 2 * k_kept_free ? room - k_kept_free : room / 2);
	}

	// What the translator reads of a body with far slots, the slots under its own numbers: register r is slot r, and the far ones follow the registers'.
	// BIND_CAPTURES and KILL_SLOT name ranges, which keep the source's; a call site is read in the source (translator::argument_slots)
	// A read of a const (chunk::held_reads) is a CONST of its number there
	static std::unique_ptr<const chunk> body_view(const chunk& source, uint32_t far_slots, bool holds_consts) {
		auto result = std::make_unique<chunk>();
		const uint32_t near_slots = static_cast<uint32_t>(source.local_count) - far_slots;
		const auto turn = [&](auto& slot) { slot = static_cast<std::remove_reference_t<decltype(slot)>>(view_slot(slot, near_slots, far_slots)); };
		result->code = source.code;
		for (vm_instruction& ins : result->code) {
			switch (ins.op) {
			case opcode::op_load: case opcode::op_call_temp: case opcode::op_ref_return_bind: turn(ins.a); break;
			case opcode::op_store: case opcode::op_compound_store: case opcode::op_incdec: case opcode::op_concat_store: turn(ins.b); break;
			case opcode::op_try_push: turn(ins.c); break;
			default: break;
			}
		}
		for (size_t i = 0; holds_consts && i < source.held_reads.size(); ++i) {
			const chunk::held_read& read = source.held_reads[i];
			if (read.wide) { result->code[read.ip] = { opcode::op_scope_pop_n, 0 }; }   // no scope: nothing
			result->code[read.ip + (read.wide ? 1 : 0)] = { opcode::op_const, read.constant };
		}
		result->closure_protos = source.closure_protos;
		for (closure_proto& proto : result->closure_protos) {
			for (auto& [symbol, slot] : proto.outer_slot_plan) { turn(slot); }
			for (auto& capture : proto.captures) { turn(capture.outer_slot); }
		}
		result->constants = source.constants;
		result->debug_locals = source.debug_locals;
		for (chunk::debug_local& row : result->debug_locals) { turn(row.slot); }
		result->destructure_protos = source.destructure_protos;
		for (destructure_proto& proto : result->destructure_protos) { for (auto& [symbol, slot] : proto.names) { turn(slot); } }
		result->first_temp_slot = source.first_temp_slot;
		result->first_kept_slot = source.first_kept_slot;
		result->is_function_body = source.is_function_body;
		result->iter_protos = source.iter_protos;
		for (iter_proto& proto : result->iter_protos) { turn(proto.slot); }
		result->local_count = source.local_count;
		result->member_class = source.member_class;
		result->member_path_protos = source.member_path_protos;
		for (member_path_proto& path : result->member_path_protos) {
			turn(path.root_slot);
			for (member_path_proto::link& link : path.links) { turn(link.index.slot); }
		}
		result->nodes = source.nodes;
		result->outdated = source.outdated;
		result->reference_slots = source.reference_slots;
		for (uint32_t& slot : result->reference_slots) { turn(slot); }
		result->operand_slots = source.operand_slots;
		for (uint32_t& slot : result->operand_slots) { turn(slot); }
		result->static_kinds = source.static_kinds;
		result->statics = source.statics;
		result->switch_tables = source.switch_tables;
		for (chunk::switch_table& table : result->switch_tables) { turn(table.subject.slot); }
		result->symbols = source.symbols;
		result->text_append_protos = source.text_append_protos;
		for (text_append_proto& proto : result->text_append_protos) { turn(proto.slot); }
		result->this_field_slots = source.this_field_slots;
		result->this_global_ips = source.this_global_ips;
		result->value_slot_list = source.value_slot_list;
		for (uint32_t& slot : result->value_slot_list) { turn(slot); }
		return result;
	}

	reg_translation translate_to_registers(const std::shared_ptr<const chunk>& source, const std::vector<parameter>* parameters,
	                                       const reg_scalar_types& scalars, bool escapes, const reg_inline_hooks* inliner, reg_form form, const reg_observation* seen, uint32_t slot_limit) {
		uint32_t depth = 0;
		for (const int32_t d : operand_depths(*source)) { depth = std::max(depth, static_cast<uint32_t>(std::max(d, 0))); }
		const uint32_t far_slots = far_slots_of(static_cast<uint32_t>(source->local_count), depth + 2, slot_limit);
		const bool holds_consts = !source->outdated && !source->held_reads.empty();
		const std::unique_ptr<const chunk> view = far_slots || holds_consts ? body_view(*source, far_slots, holds_consts) : nullptr;
		std::vector<bool> dropped;
		bool long_branches = false;
		for (;;) {
			translator t(source, parameters, scalars, escapes, inliner, form, seen, dropped, view ? *view : *source, far_slots, holds_consts, long_branches);
			reg_translation result = t.run();
			if (t.branches_too_far()) { long_branches = true; continue; }
			if (result.code || t.dropped_slot() == k_invalid_u32) { return result; }
			if (dropped.size() <= t.dropped_slot()) { dropped.resize(t.dropped_slot() + 1, false); }
			dropped[t.dropped_slot()] = true;
		}
	}

} // namespace jai::vm
