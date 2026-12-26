#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/declared_names.hpp>
#include <jaiscript/detail/expr_children.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/return_conv.hpp>
#include <cstdio>
#include <sstream>

namespace jai::vm {

namespace {

	std::string constant_text(const script_value& v) {
		switch (v.raw_storage_index()) {
			case script_value::TYPEID_NULL: return "null";
			case script_value::TYPEID_INT: return std::to_string(v.unchecked_as_int());
			case script_value::TYPEID_FLOAT: return std::to_string(v.unchecked_as_float());
			case script_value::TYPEID_STRING: return "\"" + std::string(v.unchecked_as_string()) + "\"";
			case script_value::TYPEID_BOOL: return v.unchecked_as_bool() ? "true" : "false";
			case script_value::TYPEID_CHAR: return std::string("'") + v.unchecked_as_char() + "'";
			case script_value::TYPEID_CPP_BOUND: return "<cpp_bound>";  // constants are never bound; label for safety
			default: return "<value>";
		}
	}

} // namespace

namespace {
const char* where_name(name_binding::kind k) {
	switch (k) {
	case name_binding::slot: return "slot";
	case name_binding::field: return "field";
	case name_binding::program: return "program";
	case name_binding::constant: return "constant";
	default: return "dynamic";
	}
}

std::string literal_text(const script_value& v) {
	switch (v.raw_storage_index()) {
	case script_value::TYPEID_INT: return "int :: " + std::to_string(v.unchecked_as_int());
	case script_value::TYPEID_FLOAT: { char buf[40]; std::snprintf(buf, sizeof buf, "%.17g", v.unchecked_as_float()); return std::string("float :: ") + buf; }
	case script_value::TYPEID_BOOL: return v.unchecked_as_bool() ? "bool :: true" : "bool :: false";
	case script_value::TYPEID_CHAR: return "char :: " + std::to_string(static_cast<uint32_t>(v.unchecked_as_char()));
	case script_value::TYPEID_STRING: return "string :: " + std::to_string(v.unchecked_as_string().size()) + ":" + v.unchecked_as_string();
	default: return "kind" + std::to_string(v.raw_storage_index());
	}
}

std::string type_text(const type_info_ptr& t) {
	return t ? std::to_string(static_cast<int>(t->base_type)) + " :: " + t->canonical_name() : std::string("none");
}

// one node a line: its form (kind and the facts a consumer branches on), then after " :: " what is the program's own (a value, a slot)
struct dumper {
	std::string out;
	detail::native_stack_mark stack;

	void line(int depth, const std::string& form) { out.append(static_cast<size_t>(depth) * 2, ' '); out += form; out += '\n'; }

	void expr(const expression* e, int depth) {
		if (!e) { return; }   // an absent part: its parent's form names the parts it has
		if (stack.low()) { line(depth, "deep"); return; }
		switch (e->get_type()) {
		case node_type::literal_expr: line(depth, "literal " + literal_text(static_cast<const literal_expr*>(e)->value)); return;
		case node_type::identifier_expr: {
			const name_binding& b = static_cast<const identifier_expr*>(e)->binding;
			std::string form = std::string("name ") + where_name(b.where());
			if (b.global_qualified) form += " global";
			if (b.reference_declaration) form += " ref";
			if (b.var_declaration) form += " var";
			if (b.known_value) form += " known";
			if (b.declared_ref_kind) form += " dref" + std::to_string(b.declared_ref_kind);
			line(depth, form + " :: " + (b.where() == name_binding::slot ? std::to_string(b.slot_index) : std::string(static_cast<const identifier_expr*>(e)->name)));
			return;
		}
		case node_type::binary_expr: { auto* b = static_cast<const binary_expr*>(e); line(depth, "binary op" + std::to_string(static_cast<int>(b->op.type)) + " class" + std::to_string(b->static_operand_class)); break; }
		case node_type::unary_expr: { auto* u = static_cast<const unary_expr*>(e); line(depth, "unary op" + std::to_string(static_cast<int>(u->op.type)) + (u->is_postfix ? " postfix" : "")); break; }
		case node_type::assignment_expr: { auto* a = static_cast<const assignment_expr*>(e); line(depth, "assign op" + std::to_string(static_cast<int>(a->op.type)) + " class" + std::to_string(a->static_operand_class) + " proof" + std::to_string(a->static_store_proof)); break; }
		case node_type::call_expr: {
			auto* c = static_cast<const call_expr*>(e);
			line(depth, "call args" + std::to_string(c->arguments.size()) + (c->proven_callee_decl.expired() ? "" : " proven") + (c->proven_method_decl.expired() ? "" : " method") + " builtin" + std::to_string(c->builtin_receiver));
			break;
		}
		case node_type::member_expr: {
			auto* m = static_cast<const member_expr*>(e);
			line(depth, std::string("member") + (m->is_arrow ? " arrow" : "") + (m->is_static ? " static" : "") + (m->null_safe ? " safe" : "") + " :: " + std::string(m->member));
			break;
		}
		case node_type::lambda_expr: line(depth, "lambda captures" + std::to_string(static_cast<const lambda_expr*>(e)->captures.size())); break;
		case node_type::new_expr: line(depth, "new " + type_text(static_cast<const new_expr*>(e)->type)); break;
		case node_type::cast_expr: { auto* k = static_cast<const cast_expr*>(e); line(depth, std::string("cast") + (k->by_reference ? " ref " : " ") + type_text(k->target)); break; }
		default: line(depth, "expression" + std::to_string(static_cast<int>(e->get_type()))); break;
		}
		detail::for_each_child_expression(e, [&](const expression* child) { expr(child, depth + 1); });
	}

	void stmt(const ast_node* s, int depth) {
		if (!s) { return; }
		if (stack.low()) { line(depth, "deep"); return; }
		switch (s->get_type()) {
		case node_type::statement_decl: stmt(static_cast<const statement_decl*>(s)->statement.get(), depth); return;
		case node_type::expression_stmt: line(depth, "expr"); expr(static_cast<const expression_stmt*>(s)->expression.get(), depth + 1); return;
		case node_type::expression_decl: line(depth, "expr_decl"); expr(static_cast<const expression_decl*>(s)->expression.get(), depth + 1); return;
		case node_type::block_stmt: line(depth, "block"); for (const auto& d : static_cast<const block_stmt*>(s)->declarations) { stmt(d.get(), depth + 1); } return;
		case node_type::if_stmt: {
			auto* i = static_cast<const if_stmt*>(s);
			if (!i->condition) { line(depth, "stop"); return; }
			line(depth, i->else_statement ? "if else" : "if");
			expr(i->condition.get(), depth + 1); stmt(i->then_statement.get(), depth + 1); stmt(i->else_statement.get(), depth + 1);
			return;
		}
		case node_type::while_stmt: { auto* w = static_cast<const while_stmt*>(s); line(depth, "while"); expr(w->condition.get(), depth + 1); stmt(w->body.get(), depth + 1); return; }
		case node_type::for_stmt: {
			auto* f = static_cast<const for_stmt*>(s);
			line(depth, std::string("for") + (f->initializer ? " init" : "") + (f->condition ? " test" : "") + (f->update ? " step" : ""));
			stmt(f->initializer.get(), depth + 1); expr(f->condition.get(), depth + 1); expr(f->update.get(), depth + 1); stmt(f->body.get(), depth + 1);
			return;
		}
		case node_type::range_for_stmt: {
			auto* f = static_cast<const range_for_stmt*>(s);
			line(depth, std::string("range_for") + (f->is_reference ? " ref" : "") + (f->is_const ? " const" : "") + " " + type_text(f->element_type) + " slot " + std::to_string(f->variable_slot_index));
			expr(f->container.get(), depth + 1); stmt(f->body.get(), depth + 1);
			return;
		}
		case node_type::return_stmt: line(depth, static_cast<const return_stmt*>(s)->value ? "return value" : "return"); expr(static_cast<const return_stmt*>(s)->value.get(), depth + 1); return;
		case node_type::try_stmt: { auto* t = static_cast<const try_stmt*>(s); line(depth, "try :: " + std::to_string(t->catch_slot_index)); stmt(t->try_block.get(), depth + 1); stmt(t->catch_block.get(), depth + 1); return; }
		case node_type::switch_stmt: {
			auto* sw = static_cast<const switch_stmt*>(s);
			line(depth, "switch");
			expr(sw->condition.get(), depth + 1);
			for (const auto& k : sw->cases) { line(depth + 1, "case"); expr(k->value.get(), depth + 2); for (const auto& b : k->body) { stmt(b.get(), depth + 2); } }
			if (sw->default_case) { line(depth + 1, "default"); for (const auto& b : sw->default_case->body) { stmt(b.get(), depth + 2); } }
			return;
		}
		case node_type::variable_decl: {
			auto* v = static_cast<const variable_decl*>(s);
			line(depth, std::string("decl") + (v->is_static ? " static " : " ") + type_text(v->type) + " slot " + std::to_string(v->slot_index));
			expr(v->initializer.get(), depth + 1);
			return;
		}
		case node_type::destructuring_decl: { auto* d = static_cast<const destructuring_decl*>(s); line(depth, "destructure names" + std::to_string(d->names.size())); expr(d->initializer.get(), depth + 1); return; }
		default: line(depth, "statement" + std::to_string(static_cast<int>(s->get_type()))); return;
		}
	}
};

// a tree one node a line: its form (kind and the facts a consumer branches on), then after " :: " what is the program's own; no source
// position and no print-only annotation, so two spellings of one meaning print alike
std::string tree_text(const ast_node* n) {
	dumper d;
	if (n && static_cast<int>(n->get_type()) < static_cast<int>(node_type::expression_stmt)) { d.expr(static_cast<const expression*>(n), 0); }
	else { d.stmt(n, 0); }
	return d.out;
}

} // namespace

std::string disassemble(const chunk& ch, const string_symbolizer* symbolizer) {
	std::ostringstream out;
	out << "== " << (ch.function_name.empty() ? "<script>" : ch.function_name)
	    << " (" << ch.code.size() << " instructions, " << ch.constants.size() << " constants) ==\n";
	if (symbolizer) { for (const uint64_t name : ch.rests_on) { out << "-- rests on " << symbolizer->get_string(name & ~detail::declared_names::k_member) << "\n"; } }

	for (size_t i = 0; i < ch.code.size(); ++i) {
		const vm_instruction& ins = ch.code[i];
		const ast_node* node = i < ch.stmt_nodes.size() ? ch.stmt_nodes[i] : nullptr;

		out << (i < 10 ? "000" : (i < 100 ? "00" : (i < 1000 ? "0" : ""))) << i << "  ";
		if (node) {
			out << "L" << node->location.line << "\t";
		} else {
			out << "L?\t";
		}
		out << opcode_name(ins.op);

		switch (ins.op) {
			case opcode::op_const:
				out << " " << ins.a;
				if (ins.a < ch.constants.size()) {
					out << " (" << constant_text(ch.constants[ins.a]) << ")";
				}
				break;
			case opcode::op_load:
			case opcode::op_incdec: {
				const uint32_t sym_idx = ins.op == opcode::op_load ? ins.b : ins.a;
				const uint32_t slot = ins.op == opcode::op_load ? ins.a : ins.b;
				out << " slot=";
				if (slot == k_invalid_u32) out << "env";
				else out << slot;
				if (sym_idx < ch.symbols.size() && symbolizer) {
					out << " '" << symbolizer->get_string(ch.symbols[sym_idx]) << "'";
				}
				if (ins.c) out << " flags=" << ins.c;
				break;
			}
			case opcode::op_store:
			case opcode::op_compound_store:
			case opcode::op_concat_store: {
				out << " slot=";
				if (ins.b == k_invalid_u32) out << "env";
				else out << ins.b;
				if (ins.a < ch.symbols.size() && symbolizer) {
					out << " '" << symbolizer->get_string(ch.symbols[ins.a]) << "'";
				}
				out << " flags=" << ins.c;
				break;
			}
			case opcode::op_binary:
				out << " op=" << ins.a << " shape=" << ins.b;
				break;
			case opcode::op_unary:
				out << " op=" << ins.a;
				break;
			case opcode::op_jump:
			case opcode::op_jump_if_false:
			case opcode::op_jump_if_true:
			case opcode::op_loop_back:
				out << " -> " << ins.a;
				break;
			case opcode::op_call:
				out << " argc=" << ins.a << " site=" << ins.b;
				break;
			case opcode::op_call_method:
				out << " argc=" << ins.a << " site=" << ins.b;
				break;
			case opcode::op_class_operator:
				out << " argc=" << ins.a << " site=" << ins.b << " op=" << ins.c;
				if (ins.b < ch.call_sites.size() && ch.call_sites[ins.b].compound) { out << " compound=" << ch.call_sites[ins.b].compound->skip; }
				break;
			case opcode::op_call_builtin:
				out << " argc=" << ins.a << " site=" << ins.b << " kind=" << (ins.c & 15u) << " inline=" << (ins.c >> 4);
				break;
			case opcode::op_get_member:
				out << " node=" << ins.a;
				if (ins.b == k_get_member_this) { out << " of this"; }
				else if (ins.b != 0) { out << " base_slot=" << ins.b - 1; }
				break;
			case opcode::op_text_append:
				if (ins.a < ch.text_append_protos.size()) {
					const text_append_proto& p = ch.text_append_protos[ins.a];
					out << (p.assign ? " assign" : " compound") << " slot=" << p.slot;
					if (p.symbol < ch.symbols.size() && symbolizer) { out << " '" << symbolizer->get_string(ch.symbols[p.symbol]) << "'"; }
					out << " pieces=" << p.pieces.size();
				}
				break;
			case opcode::op_get_member_path:
				out << " node=" << ins.a << " path=" << ins.b;
				if (ins.b < ch.member_path_protos.size()) {
					out << " links=" << ch.member_path_protos[ins.b].links.size();
					if (ch.member_path_protos[ins.b].root_slot != k_invalid_u32) { out << " base_slot=" << ch.member_path_protos[ins.b].root_slot; }
				}
				break;
			case opcode::op_set_member:
				out << " node=" << ins.a;
				if (ins.b & set_member_flag_no_result) { out << " no_result"; }
				break;
			case opcode::op_get_static:
			case opcode::op_set_static:
			case opcode::op_member_compound:
			case opcode::op_ref_target_store:
			case opcode::op_new:
			case opcode::op_class_decl:
			case opcode::op_namespace_decl:
			case opcode::op_enum_decl:
			case opcode::op_extern_decl:
			case opcode::op_decl_keep:
			case opcode::op_decl_ref_path:
			case opcode::op_decl_share:
			case opcode::op_fresh_cell:
			case opcode::op_try_types:
				out << " node=" << ins.a;
				break;
			case opcode::op_kill_slot:
				out << " slot=" << ins.a;
				if (ins.b & k_kill_count_mask) { out << " down=" << (ins.b & k_kill_count_mask); }
				if (ins.b & k_kill_value_local) { out << ((ins.b & k_kill_inlined_local) ? " inlined-value" : " value"); }
				break;
			case opcode::op_field_init:
				out << " field_init=" << ins.a;
				break;
			case opcode::op_ctor_base:
			case opcode::op_ctor_delegate:
				out << " step=" << ins.a << " argc=" << ins.b;
				break;
			case opcode::op_ctor_done:
			case opcode::op_ctor_again:
			case opcode::op_ctor_literals:
				out << " step=" << ins.a;
				break;
			case opcode::op_null_guard:
				out << " -> " << ins.a;
				break;
			case opcode::op_try_push:
				out << " handler=" << ins.a;
				if (ins.b < ch.symbols.size() && symbolizer) {
					out << " catch='" << symbolizer->get_string(ch.symbols[ins.b]) << "'";
				}
				if (ins.c != k_invalid_u32) { out << " slot=" << ins.c; }
				break;
			case opcode::op_throw:
				out << (ins.a ? " value" : " rethrow");
				break;
			case opcode::op_yield:
				out << (ins.a ? (ins.b != detail::return_operand_temporary ? " value copy" : " value") : " void");
				if (ins.c) { out << " site " << (ins.c - 1); }
				break;
			case opcode::op_import:
				out << " site=" << ins.a << " exprs=" << ins.b << (ins.c ? " value" : "");
				break;
			case opcode::op_include:
				if (ins.b) {
					out << " <expr>";
				} else if (ins.a != k_invalid_u32 && ins.a < ch.messages.size()) {
					out << " \"" << ch.messages[ins.a] << "\"";
				}
				break;
			case opcode::op_iter_entry:
				out << " proto=" << ins.a << (ins.c == 1 ? " key" : ins.c == 2 ? " value" : " value byref");
				break;
			case opcode::op_iter_init:
			case opcode::op_iter_next:
				out << " proto=" << ins.a;
				if (ins.a < ch.iter_protos.size() && symbolizer) {
					out << " '" << symbolizer->get_string(ch.iter_protos[ins.a].var_symbol) << "'";
					if (ch.iter_protos[ins.a].is_reference) out << " byref";
				}
				break;
			case opcode::op_from_this:
				out << (ins.a ? " weak" : " shared");
				break;
			case opcode::op_func_decl:
				out << " proto=" << ins.a;
				if (ins.a < ch.function_protos.size() && ch.function_protos[ins.a].decl) {
					out << " '" << ch.function_protos[ins.a].decl->name << "'";
				}
				break;
			case opcode::op_closure:
				out << " proto=" << ins.a;
				break;
			case opcode::op_array:
				out << " " << (ins.a & ~k_array_literal_typed);
				if (ins.a & k_array_literal_typed) { out << " typed"; }
				break;
			case opcode::op_literal_piece:
				out << " " << ins.b << " of " << ins.a;
				break;
			case opcode::op_map:
			case opcode::op_scope_pop_n:
			case opcode::op_return:
			case opcode::op_return_convert:
				out << " " << ins.a;
				break;
			case opcode::op_probe_callee:
				out << " site=" << ins.a << " argc=" << ins.b;
				break;
			case opcode::op_regex_constant:
				out << " site=" << ins.a << " regex=" << ins.b << " argc=" << ins.c;
				break;
			case opcode::op_call_from_scratch:
			case opcode::op_sleep:
			case opcode::op_format_call:
			out << " argc=" << ins.a << " site=" << ins.b;
				break;
			case opcode::op_probe_member:
				out << " site=" << ins.a << " mode=" << ins.b;
				break;
			case opcode::op_const_guard:
				out << " node=" << ins.a;
				break;
			case opcode::op_switch_table:
				out << " cell=" << ins.a << " table=" << ins.b << " copy_targets=" << ins.c;
				if (ins.b < ch.switch_tables.size()) {
					const auto& t = ch.switch_tables[ins.b];
					out << " ->";
					for (uint32_t target : t.targets) { out << " " << target; }
					out << " else " << t.no_match;
				}
				break;
			case opcode::op_const_folded:
				out << " " << ins.a;
				if (ins.a < ch.constants.size()) { out << " (" << constant_text(ch.constants[ins.a]) << ")"; }
				break;
			case opcode::op_error:
				out << " code=" << ins.a;
				if (ins.b != k_invalid_u32 && ins.b < ch.messages.size()) {
					out << " \"" << ch.messages[ins.b] << "\"";
				}
				break;
			default:
				out << " " << ins.a << " " << ins.b << " " << ins.c;
				break;
		}
		if (i < ch.static_kinds.size() && ch.static_kinds[i] != 0 && ch.static_kinds[i] < static_kind_other) { out << " :kind " << static_cast<unsigned>(ch.static_kinds[i]); }
		out << "\n";
	}

	std::string lean_runs;   // the loops the cursor row steps (vm_instruction::lean)
	for (size_t i = 0; i < ch.code.size(); ++i) {
		if (!ch.code[i].lean) { continue; }
		size_t last = i;
		while (last + 1 < ch.code.size() && ch.code[last + 1].lean) { ++last; }
		lean_runs += " " + std::to_string(i) + ".." + std::to_string(last);
		i = last;
	}
	if (!lean_runs.empty()) { out << "-- lean runs" << lean_runs << "\n"; }
	for (size_t i = 0; i < ch.closure_protos.size(); ++i) {
		if (ch.closure_protos[i].body_chunk) {
			out << "\n-- closure proto " << i << (ch.closure_protos[i].body_chunk->needs_frame_env ? " (env: frame) --\n" : " (env: lazy) --\n");
			out << disassemble(*ch.closure_protos[i].body_chunk, symbolizer);
		}
	}
	if (!ch.normal_form.empty()) {   // the trees as written and as compiled (normal_form::dump: --normal-form's text is the last)
		out << "written form\n";
		for (const auto& root : ch.normal_form) { out << tree_text(root.written.lock().get()); }
		out << "normal form\n";
		for (const auto& root : ch.normal_form) { out << tree_text(root.normal().get()); }
	}
	return out.str();
}

} // namespace jai::vm

namespace jai::vm {

std::string_view reg_op_name(reg_op op) noexcept {
	switch (reg_op_alone(op)) {
	case reg_op::r_halt: return "HALT";
	case reg_op::r_const_moved: return "CONST_MOVED";
	case reg_op::r_mov_s: return "MOV_S";
	case reg_op::r_mov_v: return "MOV_V";
	case reg_op::r_load_i16: return "LOAD_I16";
	case reg_op::r_load_b: return "LOAD_B";
	case reg_op::r_load_k_s: return "LOAD_K_S";
	case reg_op::r_load_k_v: return "LOAD_K_V";
	case reg_op::r_load_null: return "LOAD_NULL";
	case reg_op::r_kill_regs: return "KILL_REGS";
	case reg_op::r_value_leave: return "VALUE_LEAVE";
	case reg_op::r_i2f: return "I2F";
	case reg_op::r_to_int: return "TO_INT";
	case reg_op::r_c2i: return "C2I";
	case reg_op::r_to_bool: return "TO_BOOL";
	case reg_op::r_add_ii: return "ADD_II";
	case reg_op::r_sub_ii: return "SUB_II";
	case reg_op::r_mul_ii: return "MUL_II";
	case reg_op::r_div_ii: return "DIV_II";
	case reg_op::r_mod_ii: return "MOD_II";
	case reg_op::r_add_ik: return "ADD_IK";
	case reg_op::r_add_ik_lt_ii: return "ADD_IK_LT";
	case reg_op::r_add_ik_lt_ik: return "ADD_IK_LT";
	case reg_op::r_neg_i: return "NEG_I";
	case reg_op::r_bit_and_ii: return "BIT_AND_II";
	case reg_op::r_bit_or_ii: return "BIT_OR_II";
	case reg_op::r_bit_xor_ii: return "BIT_XOR_II";
	case reg_op::r_shl_ii: return "SHL_II";
	case reg_op::r_shr_ii: return "SHR_II";
	case reg_op::r_not_b: return "NOT_B";
	case reg_op::r_add_ff: return "ADD_FF";
	case reg_op::r_sub_ff: return "SUB_FF";
	case reg_op::r_mul_ff: return "MUL_FF";
	case reg_op::r_div_ff: return "DIV_FF";
	case reg_op::r_neg_f: return "NEG_F";
	case reg_op::r_narrow_f: return "NARROW_F";
	case reg_op::r_bin_vv: return "BIN_VV";
	case reg_op::r_vector_vv: return "VEC_VV";
	case reg_op::r_cmp_val: return "CMP_VAL";
	case reg_op::r_jmp: return "JMP";
	case reg_op::r_loop_jmp: return "LOOP_JMP";
	case reg_op::r_jtrue_b: return "JTRUE_B";
	case reg_op::r_jfalse_b: return "JFALSE_B";
	case reg_op::r_jfalse_v: return "JFALSE_V";
	case reg_op::r_jtrue_v: return "JTRUE_V";
	case reg_op::r_cmp_jmp_ii: return "CMP_JMP_II";
	case reg_op::r_cmp_jmp_ik: return "CMP_JMP_IK";
	case reg_op::r_cmp_jmp_ck: return "CMP_JMP_CK";
	case reg_op::r_cmp_jmp_null: return "CMP_JMP_NULL";
	case reg_op::r_load_k_eq: return "LOAD_K_EQ";
	case reg_op::r_arr_get_si: return "ARR_GET_SI";
	case reg_op::r_arr_get_sf: return "ARR_GET_SF";
	case reg_op::r_this_index_s: return "THIS_INDEX_S";
	case reg_op::r_held_index: return "HELD_INDEX";
	case reg_op::r_held_index_s: return "HELD_INDEX_S";
	case reg_op::r_loop_enter: return "LOOP_ENTER";
	case reg_op::r_name_index: return "NAME_INDEX";
	case reg_op::r_name_index_s: return "NAME_INDEX_S";
	case reg_op::r_deref_index_s: return "DEREF_INDEX_S";
	case reg_op::r_field_set_s: return "FIELD_SET_S";
	case reg_op::r_this_get_k: return "THIS_GET_K";
	case reg_op::r_deref_k: return "DEREF_K";
	case reg_op::r_mov_t: return "MOV_T";
	case reg_op::r_deref_top: return "DEREF_TOP";
	case reg_op::r_this_ref: return "THIS_REF";
	case reg_op::r_math_f: return "MATH_F";
	case reg_op::r_math_many: return "MATH_MANY";
	case reg_op::r_vec_make: return "VEC_MAKE";
	case reg_op::r_scalar_v: return "SCALAR_V";
	case reg_op::r_guard_class: return "GUARD_CLASS";
	case reg_op::r_inlined_field: return "INLINED_FIELD";
	case reg_op::r_inlined_arg: return "INLINED_ARG";
	case reg_op::r_inlined_set: return "INLINED_SET";
	case reg_op::r_inlined_name: return "INLINED_NAME";
	case reg_op::r_inlined_new: return "INLINED_NEW";
	case reg_op::r_inlined_array: return "INLINED_ARRAY";
	case reg_op::r_inlined_elem: return "INLINED_ELEM";
	case reg_op::r_guard_kind: return "GUARD_KIND";
	case reg_op::r_guard_probe: return "GUARD_PROBE";
	case reg_op::r_guard_ref: return "GUARD_REF";
	case reg_op::r_leaf_count: return "LEAF_COUNT";
	case reg_op::r_leaf_exit: return "LEAF_EXIT";
	case reg_op::r_leaf_base: return "LEAF_BASE";
	case reg_op::r_dyn_cast: return "DYN_CAST";
	case reg_op::r_step_v: return "STEP_V";
	case reg_op::r_cmp_jmp_ff: return "CMP_JMP_FF";
	case reg_op::r_cmp_jmp_vv: return "CMP_JMP_VV";
	case reg_op::r_switch_i: return "SWITCH_I";
	case reg_op::r_get_name: return "GET_NAME";
	case reg_op::r_set_name: return "SET_NAME";
	case reg_op::r_arr_get_v: return "ARR_GET_V";
	case reg_op::r_arr_set_v: return "ARR_SET_V";
	case reg_op::r_elem_put: return "ELEM_PUT";
	case reg_op::r_arr_compound: return "ARR_COMPOUND";
	case reg_op::r_call_builtin: return "CALL_BUILTIN";
	case reg_op::r_this_get_v: return "THIS_GET_V";
	case reg_op::r_this_set_v: return "THIS_SET_V";
	case reg_op::r_iter_step: return "ITER_STEP";
	case reg_op::r_decl_v: return "DECL_V";
	case reg_op::r_this_step: return "THIS_STEP";
	case reg_op::r_this_compound: return "THIS_COMPOUND";
	case reg_op::r_slot_compound: return "SLOT_COMPOUND";
	case reg_op::r_field_get_ic: return "FIELD_GET_IC";
	case reg_op::r_field_path: return "FIELD_PATH";
	case reg_op::r_field_path_set: return "FIELD_PATH_SET";
	case reg_op::r_vec_words: return "VEC_WORDS";
	case reg_op::r_vec_put: return "VEC_PUT";
	case reg_op::r_construct: return "CONSTRUCT";
	case reg_op::r_probe_callee: return "PROBE_CALLEE";
	case reg_op::r_capture_arg: return "CAPTURE_ARG";
	case reg_op::r_place_arg: return "PLACE_ARG";
	case reg_op::r_closure: return "CLOSURE";
	case reg_op::r_call_direct: return "CALL_DIRECT";
	case reg_op::r_call_method: return "CALL_METHOD";
	case reg_op::r_call_val: return "CALL_VAL";
	case reg_op::r_ret_s: return "RET_S";
	case reg_op::r_ret_v: return "RET_V";
	case reg_op::r_ret_void: return "RET_VOID";
	case reg_op::r_yield: return "YIELD";
	case reg_op::r_deref_v: return "DEREF_V";
	case reg_op::r_this_index: return "THIS_INDEX";
	case reg_op::r_deref_index: return "DEREF_INDEX";
	case reg_op::r_this_index_t: return "THIS_INDEX_T";
	case reg_op::r_recv: return "RECV";
	case reg_op::r_size: return "SIZE";
	case reg_op::r_add_vv: return "ADD_VV";
	case reg_op::r_sub_vv: return "SUB_VV";
	case reg_op::r_mul_vv: return "MUL_VV";
	case reg_op::r_div_vv: return "DIV_VV";
	case reg_op::r_add_vk: return "ADD_VK";
	case reg_op::r_sub_vk: return "SUB_VK";
	case reg_op::r_field_init: return "FIELD_INIT";
	case reg_op::r_store_v: return "STORE_V";
	case reg_op::r_member_compound: return "MEMBER_COMPOUND";
	case reg_op::r_ref_store: return "REF_STORE";
	case reg_op::r_far_get: return "FAR_GET";
	case reg_op::r_far_put: return "FAR_PUT";
	case reg_op::r_extended: return "EXTENDED";
	default: return "?";
	}
}

namespace {

	std::string reg_name(const reg_chunk& rc, uint32_t r) {
		if (r == k_reg_none) { return "_"; }
		if (r < rc.frame_slots) { return "s" + std::to_string(rc.far_slots + r); }
		if (r < rc.operand_base) { return "k" + std::to_string(r - rc.frame_slots); }
		return "t" + std::to_string(r - rc.operand_base);
	}

	const char* cmp_text(uint8_t c) {
		static const char* const names[] = { "<", "<=", "==", "!=", ">", ">=", "?", "?" };
		return names[c & k_cmp_op_mask];
	}

} // namespace

std::string disassemble(const reg_chunk& rc, const string_symbolizer* symbolizer) {
	const chunk& src = *rc.source;
	auto name_of = [&](uint64_t id) { return symbolizer ? std::string(symbolizer->get_string(id)) : std::to_string(id); };
	auto held_name = [&](uint32_t reg) {
		if (reg < rc.held_base) { return "*" + std::string(reg_name(rc, reg)); }   // a leaf's own
		const reg_insn from = rc.held_from[reg - rc.held_base];
		return "held " + std::to_string(reg - rc.held_base) + (from.op() == reg_op::r_this_index ? " (field " + std::to_string(from.b()) + ")" :
		       from.op() == reg_op::r_name_index ? " ('" + name_of(rc.name_rows[from.bx()].symbol_id) + "')" : " (*" + std::string(reg_name(rc, from.b())) + ")");
	};
	std::ostringstream out;
	out << "== reg " << (src.function_name.empty() ? "<script>" : src.function_name) << (rc.watched ? " watching" : rc.general ? " observed" : "") << " (" << rc.code.size() << " words from "
	    << src.code.size() << " instructions, " << (rc.far_slots ? std::to_string(rc.far_slots) + " far + " : std::string()) << rc.frame_slots << " slots + " << (rc.operand_base - rc.frame_slots) << " constants + " << rc.operand_depth << " positions, "
	    << rc.stack_escapes << " escapes) ==\n";
	if (!rc.observed_slots.empty()) {
		out << "kinds held:";
		for (const uint8_t slot : rc.observed_slots) { out << " s" << static_cast<int>(slot) << ":" << static_cast<int>(rc.slot_storage(slot)); }
		out << "\n";
	}
	if (!rc.beginnings.empty()) {
		out << "holds consts, left at:";
		for (const reg_chunk::beginning& at : rc.beginnings) { out << " " << at.word << "->" << at.ip; }
		out << "\n";
	}
	for (uint32_t pc = 0; pc < rc.code.size(); ++pc) {
		const reg_insn w = rc.code[pc];
		const uint32_t ip = rc.source_ips[pc];
		const ast_node* node = ip < src.stmt_nodes.size() ? src.stmt_nodes[ip] : nullptr;
		if (pc == rc.body_words && pc != 0) {
			out << "kind exits:";
			for (const reg_kind_exit& row : rc.kind_exits) { out << " " << row.pc << "->" << row.exit_pc; }
			out << "\n";
		}
		char head[32];
		std::snprintf(head, sizeof head, "%04u  ", pc);
		out << head << "L" << (node ? std::to_string(node->location.line) : std::string("?")) << "\t" << reg_op_name(w.op());
		const reg_op op = w.op();
		switch (op) {
		case reg_op::r_jmp: case reg_op::r_loop_jmp:
			out << " -> " << static_cast<int32_t>(pc) + 1 + w.off();
			break;
		case reg_op::r_jtrue_b: case reg_op::r_jfalse_b: case reg_op::r_jtrue_v: case reg_op::r_jfalse_v:
			out << " " << reg_name(rc, w.a()) << " -> " << static_cast<int32_t>(pc) + 1 + w.sbx();
			break;
		case reg_op::r_load_i16:
			out << " " << reg_name(rc, w.a()) << " = " << w.sbx();
			break;
		case reg_op::r_load_k_s: case reg_op::r_load_k_v: case reg_op::r_load_k_eq:
			out << " " << reg_name(rc, w.a()) << " = k" << w.bx();
			break;
		case reg_op::r_load_b:
			out << " " << reg_name(rc, w.a()) << " = " << (w.b() ? "true" : "false");
			break;
		case reg_op::r_add_vv: case reg_op::r_sub_vv: case reg_op::r_mul_vv: case reg_op::r_div_vv:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << (op == reg_op::r_add_vv ? " + " : op == reg_op::r_sub_vv ? " - " : op == reg_op::r_mul_vv ? " * " : " / ") << reg_name(rc, w.c());
			break;
		case reg_op::r_field_init:
			out << " init " << w.bx() << " = " << reg_name(rc, w.a());
			break;
		case reg_op::r_construct: {
			const reg_ctor_site& cs = rc.ctor_sites[w.bx()];
			out << " " << (cs.ret_dst == k_reg_none ? std::string("_") : reg_name(rc, cs.ret_dst))
			    << " = new @" << rc.ctor_runtime[w.bx()].source_ip << "(" << reg_name(rc, w.a()) << ", " << static_cast<int>(cs.argc) << ")";
			break;
		}
		case reg_op::r_call_val: {
			const reg_call_site& cs = rc.call_sites[w.bx()];
			out << " " << (cs.ret_dst() == k_reg_none ? std::string("_") : reg_name(rc, cs.ret_dst()))
			    << " = " << reg_name(rc, cs.recv_reg) << "(" << reg_name(rc, w.a()) << ", " << static_cast<int>(cs.argc) << ")";
			if (cs.ret_want()) { out << " kind " << static_cast<unsigned>(cs.ret_want()); }
			break;
		}
		case reg_op::r_call_direct: case reg_op::r_call_method: {   // the kind its result lands as, or leaves the register form (reg_chunk::typed_landings)
			const reg_call_site& cs = rc.call_sites[w.bx()];
			out << " " << (cs.ret_dst() == k_reg_none ? std::string("_") : reg_name(rc, cs.ret_dst())) << " = " << name_of(cs.name_id) << "(" << reg_name(rc, w.a()) << ", "
			    << static_cast<int>(cs.argc) << ")";
			if (cs.ret_want()) { out << " kind " << static_cast<unsigned>(cs.ret_want()); }
			break;
		}
		case reg_op::r_capture_arg:
			out << " " << reg_name(rc, w.a()) << " kind=" << static_cast<int>(w.b() & k_capture_kind_mask) << ((w.b() & k_capture_place) ? " place" : "") << " depth=" << static_cast<int>(w.c());
			break;
		case reg_op::r_place_arg:
			out << " " << reg_name(rc, w.a()) << " = &";
			if (const reg_place_arg& row = rc.place_args[w.bx()]; row.name != reg_place_arg::k_no_name) { out << "'" << name_of(rc.name_rows[row.name].symbol_id) << "'"; }
			else { out << reg_name(rc, row.local); }
			break;
		case reg_op::r_closure:
			out << " " << reg_name(rc, w.a()) << " = closure #" << w.bx();
			break;
		case reg_op::r_ref_store:
			out << " *" << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b());
			if (w.c()) { out << " kind " << static_cast<int>(w.c() - 1); }   // a compound's operator
			break;
		case reg_op::r_store_v:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << (w.c() ? "" : " (kept)");
			break;
		case reg_op::r_member_compound:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, static_cast<uint8_t>(w.a() + ((w.c() & k_member_value_first) ? 1 : 0))) << ".field kind " << static_cast<int>(w.b())
			    << " " << reg_name(rc, static_cast<uint8_t>(w.a() + ((w.c() & k_member_value_first) ? 0 : 2))) << ((w.c() & k_member_old) ? " (old)" : "");
			break;
		case reg_op::r_add_vk: case reg_op::r_sub_vk:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << (op == reg_op::r_add_vk ? " + " : " - ") << static_cast<int>(static_cast<int8_t>(w.c()));
			break;
		case reg_op::r_add_ik: case reg_op::r_add_ik_lt_ii: case reg_op::r_add_ik_lt_ik:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << " + " << static_cast<int>(static_cast<int8_t>(w.c()));
			break;
		case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ff: case reg_op::r_cmp_jmp_vv: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ck: case reg_op::r_cmp_jmp_null: {
			const int32_t rel = pc + 1 < rc.code.size() ? rc.code[pc + 1].i32() : 0;
			const std::string rhs = op == reg_op::r_cmp_jmp_ik ? std::to_string(static_cast<int8_t>(w.b())) : op == reg_op::r_cmp_jmp_ck ? (w.c() & k_cmp_enum ? "enum " + std::to_string(static_cast<int8_t>(w.b())) : "char " + std::to_string(w.b())) : op == reg_op::r_cmp_jmp_null ? "null" : reg_name(rc, w.b());
			out << " " << ((w.c() & k_cmp_when_false) ? "!(" : "(") << reg_name(rc, w.a()) << " " << cmp_text(w.c()) << " " << rhs << ") -> "
			    << static_cast<int32_t>(pc) + 2 + rel << ((w.c() & k_cmp_back_edge) ? " back" : "");
			break;
		}
		case reg_op::r_cmp_val: {
			const uint32_t word = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << " " << cmp_text(static_cast<uint8_t>(word & 0xFF)) << " " << reg_name(rc, w.c());
			break;
		}
		case reg_op::r_guard_class: {
			const int32_t rel = pc + 1 < rc.code.size() ? rc.code[pc + 1].i32() : 0;
			out << " " << (w.a() == k_reg_none ? std::string("this") : w.a() == k_reg_field ? "this.field" + std::to_string(rc.inline_sites[w.bx()].recv_field) : reg_name(rc, w.a())) << " site#" << w.bx()
			    << " -> " << static_cast<int32_t>(pc) + 2 + rel;
			break;
		}
		case reg_op::r_inlined_field: {
			const uint8_t src_sel = w.c() >> 4;
			const uint8_t kind = w.c() & 0x0Fu;
			const char* base = src_sel == 0 ? "inline.field " : src_sel == 1 ? "arg0.field " : "arg1.field ";
			if (kind == k_ifield_arr_index) { out << " " << reg_name(rc, w.a()) << " = " << base << static_cast<unsigned>(w.b()) << " [arr]"; }
			else if (kind == k_ifield_size || kind == k_ifield_empty) { out << " " << reg_name(rc, w.a()) << " = " << base << static_cast<unsigned>(w.b()) << (kind == k_ifield_size ? ".size()" : ".empty()"); }
			else { out << " " << reg_name(rc, w.a()) << " = " << base << static_cast<unsigned>(w.b()) << " kind " << static_cast<unsigned>(kind); }
			break;
		}
		case reg_op::r_inlined_arg: {
			const uint32_t site_idx = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0u;
			const uint32_t arg_idx = w.c() & 1u;
			const uint32_t form = (w.c() >> 1) & 3u;
			out << " arg" << arg_idx << " = ";
			if (form == 0u) { out << reg_name(rc, w.a()); }
			else if (form == 1u) { out << "this.field" << static_cast<unsigned>(w.b()) << "[" << reg_name(rc, w.a()) << "]"; }
			else if (form == 3u) { out << "this.field" << static_cast<unsigned>(w.b()); }
			else { out << reg_name(rc, w.b()) << "[" << reg_name(rc, w.a()) << "]"; }
			out << " site#" << site_idx;
			break;
		}
		case reg_op::r_inlined_set:
			out << " inline.field " << static_cast<unsigned>(w.b()) << " = " << reg_name(rc, w.a());
			break;
		case reg_op::r_inlined_name:
			out << " " << reg_name(rc, w.a()) << " = '" << name_of(rc.name_rows[w.bx()].symbol_id) << "'";
			break;
		case reg_op::r_inlined_new:
			out << " " << reg_name(rc, w.a()) << " = " << name_of(rc.inlined_news[w.bx()].symbol_id) << "(" << reg_name(rc, w.a()) << ")";
			break;
		case reg_op::r_guard_kind:
			out << " " << reg_name(rc, w.c()) << " = " << reg_name(rc, w.a()) << " kind " << static_cast<unsigned>(w.b());
			break;
		case reg_op::r_inlined_array: {
			const uint32_t how = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0, from = how & k_array_from;
			out << " " << reg_name(rc, w.a()) << " = " << (from == k_array_name ? "'" + std::string(name_of(rc.name_rows[w.bx()].symbol_id)) + "'" : from == k_array_reg ? std::string(reg_name(rc, w.bx())) : (from == k_array_own_field ? "field " : "inline.field ") + std::to_string(w.bx()))
			    << " storage " << ((how >> k_array_kind_shift) & 0xFu);
			break;
		}
		case reg_op::r_guard_probe:
			out << " probe " << static_cast<unsigned>(w.a());
			break;
		case reg_op::r_guard_ref:
			out << " " << reg_name(rc, w.a()) << " names &" << static_cast<unsigned>(w.b()) << " kind " << static_cast<unsigned>(w.c() & k_ref_kind) << (w.c() & k_ref_placed ? " placed" : "") << (w.c() & k_ref_members ? " members" : "");
			break;
		case reg_op::r_leaf_count:
			out << " leaf at " << rc.inline_sites[w.bx()].entry_pc;
			break;
		case reg_op::r_leaf_exit:
			out << " " << reg_op_name(rc.inline_sites[rc.copied_words[pc].site].callee_reg->code[rc.copied_words[pc].pc].op());
			break;
		case reg_op::r_leaf_base:
			out << " operands from r" << static_cast<unsigned>(w.a());
			if (w.b()) { out << " this from r" << static_cast<unsigned>(w.b()); }
			break;
		case reg_op::r_extended: {
			const reg_extended_op& x = rc.extended_ops[w.bx()];
			if (x.subop == reg_ext_op::ext_stack_op || x.subop == reg_ext_op::ext_name) {
				out << " stack " << opcode_name(src.code[x.payload].op) << " @" << x.payload << " depth=" << x.aux;
				if (w.names_element()) { out << " names " << reg_name(rc, w.a() & 0x7Fu); }
			} else if (x.subop == reg_ext_op::ext_unnamed) {
				out << " names " << reg_name(rc, w.a() & 0x7Fu) << ", else -> " << x.payload;
			} else if (x.subop == reg_ext_op::ext_get_static) {
				out << " " << reg_name(rc, x.dst) << " = static " << opcode_name(src.code[x.payload].op) << " @" << x.payload;
			} else if (x.subop == reg_ext_op::ext_this) {
				out << " " << reg_name(rc, x.dst) << " = this";
			} else if (x.subop == reg_ext_op::ext_deopt) {
				out << " leave @" << x.payload << " depth=" << x.aux;
			} else {
				if (x.subop == reg_ext_op::ext_iter_init) { out << " iter_init " << reg_name(rc, x.r0) << " @" << x.payload; }
				else if (x.subop == reg_ext_op::ext_source_op) {
					const opcode op = src.code[x.payload].op;
					if (op == opcode::op_parallel_advance || op == opcode::op_parallel_element) { out << " " << reg_name(rc, w.a()) << " =" << (op == opcode::op_parallel_advance ? " advance" : " element"); }
					else { out << (op == opcode::op_iter_pop ? " iter_pop" : " receiver"); }
					out << " @" << x.payload;
				}
				else if (x.subop == reg_ext_op::ext_iter_entry) { out << " iter_entry " << reg_name(rc, x.dst) << " @" << x.payload; }
				else if (x.subop == reg_ext_op::ext_note) { out << " note " << reg_name(rc, x.dst) << " @" << x.payload; }
				else { out << " sub=" << static_cast<int>(x.subop); }
			}
			break;
		}
		case reg_op::r_halt: case reg_op::r_ret_void: case reg_op::r_value_leave:
			break;
		case reg_op::r_get_name: case reg_op::r_name_index: case reg_op::r_name_index_s:
			out << " " << reg_name(rc, w.a()) << " = '" << name_of(rc.name_rows[w.bx()].symbol_id) << "'";
			break;
		case reg_op::r_set_name:
			out << " '" << name_of(rc.name_rows[w.bx()].symbol_id) << "' " << opcode_name(src.code[rc.source_ips[pc]].op) << " " << reg_name(rc, w.a());
			break;
		case reg_op::r_field_get_ic: {
			const reg_ic_site& site = rc.ic_sites[w.bx()];
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, site.obj_reg) << "." << name_of(site.member_id);
			if (site.expected_scalar_typeid) { out << " kind " << static_cast<unsigned>(site.expected_scalar_typeid); }
			break;
		}
		case reg_op::r_field_path: case reg_op::r_vec_words: case reg_op::r_vec_put: case reg_op::r_field_path_set: {
			const reg_ic_site& site = rc.ic_sites[w.bx()];
			const uint16_t root = site.flags & k_ic_root_name;
			if (op == reg_op::r_field_path) { out << " " << reg_name(rc, w.a()) << " ="; }
			if (op == reg_op::r_vec_words) { out << " " << reg_name(rc, site.scalar_kinds & 0xFF) << ".. ="; }
			out << " " << (!root ? reg_name(rc, site.obj_reg) : root == k_ic_root_this ? std::string("this") : root == k_ic_root_field ? "this.field" + std::to_string(site.root)
			                                                                          : "'" + std::string(name_of(rc.name_rows[site.root].symbol_id)) + "'");
			for (size_t link = w.bx(); site.node_index != k_invalid_u32; ++link) {
				const reg_ic_site& row = rc.ic_sites[link];
				if (row.component == k_text_key) { out << "[\"" << reinterpret_cast<const script_map::spelled_key*>(static_cast<uintptr_t>(row.member_id))->probe.text << "\"]"; }
				else if (row.flags & k_ic_index_const) { out << "[" << static_cast<int64_t>(row.member_id) << "]"; }
				else if (row.flags & k_ic_index) { out << "[" << reg_name(rc, static_cast<uint32_t>(row.member_id)) << "]"; }
				else { out << "." << name_of(row.member_id); }
				if (!(row.flags & k_ic_more)) { break; }
			}
			if (op == reg_op::r_vec_put) {
				out << " = (";
				const uint32_t count = static_cast<uint32_t>(script_array::vec_stride(static_cast<script_array::kind_t>((site.expected_scalar_typeid & k_put_kind) - script_array::vec_storage_index(script_array::kind_t::hetero)))) - (site.expected_scalar_typeid & k_put_opaque ? 1 : 0);
				for (uint32_t k = 0; k < count; ++k) { out << (k ? ", " : "") << reg_name(rc, site.scalar_kinds >> 8 * k & 0xFF); }
				out << ") -> " << static_cast<int32_t>(pc) + 2 + (pc + 1 < rc.code.size() ? rc.code[pc + 1].i32() : 0);
				break;
			}
			if (op == reg_op::r_field_path_set) {
				static constexpr const char* k_spelled[] = { "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=" };
				out << " " << (site.expected_scalar_typeid == k_path_store ? "=" : k_spelled[site.expected_scalar_typeid]) << " " << reg_name(rc, w.a())
				    << " -> " << static_cast<int32_t>(pc) + 2 + (pc + 1 < rc.code.size() ? rc.code[pc + 1].i32() : 0);
				break;
			}
			if (site.expected_scalar_typeid && op != reg_op::r_vec_words) { out << " kind " << static_cast<unsigned>(site.expected_scalar_typeid); }
			break;
		}
		case reg_op::r_call_builtin: {
			const reg_builtin_site& bs = rc.builtin_sites[w.bx()];
			out << " " << (bs.ret_dst == k_reg_none ? std::string("_") : reg_name(rc, bs.ret_dst))
			    << " = " << reg_name(rc, bs.recv_reg) << "." << name_of(bs.method_id) << "(";
			for (uint32_t k = 0; k < bs.argc; ++k) { out << (k ? ", " : "") << reg_name(rc, w.a() + k); }
			out << ")";
			if (bs.expected_scalar_typeid) { out << " kind " << static_cast<unsigned>(bs.expected_scalar_typeid); }
			if (const uint32_t method_pc = rc.builtin_runtime[w.bx()].method_pc) { out << ", an object's -> " << method_pc; }
			break;
		}
		case reg_op::r_arr_get_v: case reg_op::r_arr_get_si: case reg_op::r_arr_get_sf:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << "[" << reg_name(rc, w.c()) << "]";
			break;
		case reg_op::r_iter_step:
			out << " " << reg_name(rc, w.a());
			break;
		case reg_op::r_decl_v:
			out << " " << reg_name(rc, w.b()) << " = " << reg_name(rc, w.a());
			break;
		case reg_op::r_arr_set_v:
			out << " " << reg_name(rc, w.b()) << "[" << reg_name(rc, w.c()) << "] = " << reg_name(rc, w.a());
			break;
		case reg_op::r_inlined_elem:
			if (const uint32_t how = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0; how >> k_elem_act_shift) {
				static constexpr const char* k_acts[] = { "", "", " size", " empty" };
				const uint32_t act = how >> k_elem_act_shift;
				out << " " << reg_name(rc, w.a()) << " = " << held_name(how & 0xFFu) << (act == k_elem_read ? "[" + std::string(reg_name(rc, w.c())) + "]" : std::string(k_acts[act]));
				break;
			}
			[[fallthrough]];
		case reg_op::r_elem_put: {
			const uint32_t word = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			const auto kept = [&](uint32_t reg, uint32_t field, uint32_t name) { return field && name ? held_name(reg) : field ? "field " + std::to_string(reg) : name ? "'" + std::string(name_of(rc.name_rows[reg].symbol_id)) + "'" : reg_name(rc, reg); };
			const int offset = static_cast<int8_t>(word >> k_put_offset_shift);
			out << " " << kept(word & 0xFFu, word & k_put_to_field, word & k_put_to_name) << "[";
			if (w.c() == k_reg_none) { out << offset; }
			else {
				out << reg_name(rc, w.c());
				if (offset) { out << (offset < 0 ? " - " : " + ") << (offset < 0 ? -offset : offset); }
			}
			out << "] = " << kept(w.a(), word & k_put_from_field, word & k_put_from_name);
			if (word & k_put_element) { out << "[" << reg_name(rc, w.b()) << "]"; }
			out << " -> " << pc + 2 + ((word >> k_put_words_shift) & k_put_words_mask);
			break;
		}
		case reg_op::r_arr_compound: {
			const uint32_t word = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			static constexpr const char* k_spelled[] = { "+=", "-=", "*=", "?=" };
			out << " " << reg_name(rc, word & 0xFFu) << " = " << reg_name(rc, w.b()) << "[" << reg_name(rc, w.c()) << "] " << k_spelled[(word >> 8) & 3u] << " "
			    << ((word & k_arr_compound_step) ? std::string("1") : reg_name(rc, w.a()));
			break;
		}
		case reg_op::r_bin_vv: case reg_op::r_vector_vv: {
			const uint32_t word = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			if (word == static_cast<uint32_t>(token_type::string_literal)) { out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << " join " << reg_name(rc, w.c()); }
			else { out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << " op" << (word & 0xFF) << " " << reg_name(rc, w.c()); }
			break;
		}
		case reg_op::r_mov_s: case reg_op::r_mov_v: case reg_op::r_mov_t: case reg_op::r_deref_v: case reg_op::r_i2f: case reg_op::r_c2i: case reg_op::r_neg_i: case reg_op::r_neg_f: case reg_op::r_narrow_f: case reg_op::r_not_b:
			out << " " << reg_name(rc, w.a()) << " = " << (op == reg_op::r_deref_v ? "*" : "") << reg_name(rc, w.b());
			if (op == reg_op::r_mov_s) { out << ((w.c() & k_mov_exit) ? " or leave" : ""); }
			break;
		case reg_op::r_to_int: {
			static constexpr const char* made[] = {"", " floor", " sign", " abs"};
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << made[w.c()];
			break;
		}
		case reg_op::r_math_f:
			out << " " << reg_name(rc, w.a()) << " = ";
			if (w.c() == k_math_f_of_int) { out << "float32 of int " << reg_name(rc, w.b()); }
			else { out << "math " << static_cast<unsigned>(w.c()) << "(" << reg_name(rc, w.b()) << ")"; }
			break;
		case reg_op::r_math_many: {
			const uint32_t word = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			out << " " << reg_name(rc, w.a()) << " = math " << (word >> k_many_fn_shift & 0xFF) << "(" << reg_name(rc, w.b()) << ", " << reg_name(rc, w.c());
			for (uint32_t i = 2; i < word >> k_many_count_shift; ++i) { out << ", " << reg_name(rc, static_cast<uint8_t>((word & 0xFF) + i - 2)); }
			out << ")" << ((word & k_many_floats) ? " floats" : (word & k_many_kept) ? " kept" : " ints");
			break;
		}
		case reg_op::r_vec_make: {
			const uint32_t registers = pc + 1 < rc.code.size() ? rc.code[pc + 1].raw : 0;
			out << " " << reg_name(rc, w.a()) << " = kind " << static_cast<unsigned>(w.b()) << "(";
			for (uint32_t i = 0; i < (w.c() & k_make_count); ++i) { out << (i ? ", " : "") << reg_name(rc, static_cast<uint8_t>(registers >> 8 * i)); }
			out << ")" << ((w.c() & k_make_own) ? " own" : (w.c() & k_make_floats) ? " floats" : "");
			break;
		}
		case reg_op::r_scalar_v:
			out << " " << reg_name(rc, w.a()) << " = " << ((w.b() & ~k_scalar_count) == k_scalar_cast ? "cast " : (w.b() & ~k_scalar_count) == k_scalar_unary ? "unary " : "math ") << static_cast<unsigned>(w.c()) << "(" << reg_name(rc, w.a()) << ", "
			    << static_cast<unsigned>(w.b() & k_scalar_count) << ")";
			break;
		case reg_op::r_ret_s: case reg_op::r_ret_v: case reg_op::r_load_null:
			out << " " << reg_name(rc, w.a());
			break;
		case reg_op::r_held_index: case reg_op::r_held_index_s:
			out << " " << reg_name(rc, w.a()) << " = " << held_name(w.b());
			break;
		case reg_op::r_this_index: case reg_op::r_this_index_s:
			out << " " << reg_name(rc, w.a()) << " = field " << static_cast<unsigned>(w.b()) << " [" << reg_name(rc, w.c()) << "]";
			break;
		case reg_op::r_recv:
			out << " " << reg_name(rc, w.a()) << (w.c() & k_recv_field ? " = field " + std::to_string(w.b()) : " = *" + std::string(reg_name(rc, w.b())));
			break;
		case reg_op::r_size:
			out << " " << reg_name(rc, w.a()) << " = ";
			if ((w.c() & k_size_from) == k_size_name) { out << "'" << name_of(rc.name_rows[rc.code[pc + 1].bx()].symbol_id) << "'"; }
			else if ((w.c() & k_size_from) == k_size_field) { out << "field " << static_cast<unsigned>(w.b()); }
			else { out << ((w.c() & k_size_from) == k_size_reference ? "*" : "") << reg_name(rc, (w.c() & k_size_from) == k_size_position ? w.a() : w.b()); }
			out << (w.c() & k_size_empty ? ".empty()" : ".size()") << " -> " << pc + reg_size_words(w);
			break;
		case reg_op::r_this_index_t:
			out << " " << reg_name(rc, w.a()) << " = field " << static_cast<unsigned>(w.b()) << " [field " << static_cast<unsigned>(w.c()) << "]";
			break;
		case reg_op::r_deref_index: case reg_op::r_deref_index_s:
			out << " " << reg_name(rc, w.a()) << " = *" << reg_name(rc, w.b()) << " [" << reg_name(rc, w.c()) << "]";
			break;
		case reg_op::r_this_get_v:
			out << " " << reg_name(rc, w.a()) << " = field " << w.bx();
			break;
		case reg_op::r_this_get_k:
			out << " " << reg_name(rc, w.a()) << " = field " << static_cast<unsigned>(w.b()) << " kind " << static_cast<unsigned>(w.c());
			break;
		case reg_op::r_deref_k:
			out << " " << reg_name(rc, w.a()) << " = *" << reg_name(rc, w.b()) << " kind " << static_cast<unsigned>(w.c());
			break;
		case reg_op::r_this_ref:
			out << " " << reg_name(rc, w.a()) << " = &field " << static_cast<unsigned>(w.b());
			break;
		case reg_op::r_this_set_v:
			out << " field " << w.bx() << " = " << reg_name(rc, w.a());
			break;
		case reg_op::r_slot_compound:
			out << " " << reg_name(rc, w.b()) << " " << reg_name(rc, w.a()) << " c=" << static_cast<unsigned>(w.c());
			break;
		case reg_op::r_far_get:
			out << " " << reg_name(rc, w.a()) << " = s" << rc.far_slots - (rc.code[pc + 1].raw & k_far_distance) << (w.b() ? " or leave" : "");
			break;
		case reg_op::r_far_put:
			out << " s" << rc.far_slots - (rc.code[pc + 1].raw & k_far_distance) << " = " << reg_name(rc, w.a());
			break;
		case reg_op::r_dyn_cast:
			out << " " << reg_name(rc, w.a()) << " = dynamic_cast node " << w.bx() << "(" << reg_name(rc, w.a()) << ")";
			break;
		case reg_op::r_step_v:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << ((w.c() & k_step_up) ? " ++" : " --") << ((w.c() & k_step_old) ? " (old)" : "");
			break;
		case reg_op::r_this_step: case reg_op::r_this_compound:
			out << " field " << static_cast<unsigned>(w.b()) << " " << reg_name(rc, w.a()) << " c=" << static_cast<unsigned>(w.c());
			break;
		case reg_op::r_switch_i: {
			const reg_switch_table& row = rc.switch_tables[w.bx()];
			out << " " << reg_name(rc, w.a()) << " cases";
			for (const int32_t rel : row.targets) { out << " " << static_cast<int32_t>(pc) + 1 + rel; }
			out << " else " << static_cast<int32_t>(pc) + 1 + row.default_rel;
			break;
		}
		case reg_op::r_kill_regs:
			out << " " << reg_name(rc, w.a()) << " x" << static_cast<int>(w.b());
			break;
		case reg_op::r_add_ii: case reg_op::r_sub_ii: case reg_op::r_mul_ii: case reg_op::r_div_ii: case reg_op::r_mod_ii: case reg_op::r_bit_and_ii:
		case reg_op::r_bit_or_ii: case reg_op::r_bit_xor_ii: case reg_op::r_shl_ii: case reg_op::r_shr_ii: case reg_op::r_add_ff: case reg_op::r_sub_ff:
		case reg_op::r_mul_ff: case reg_op::r_div_ff:
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << ", " << reg_name(rc, w.c());
			break;
#define JAI_PAIR_CASE(FIRST, SECOND, AT) case reg_op::r_##FIRST##_##SECOND##_##AT:
		JAI_FLOAT_PAIRS(JAI_PAIR_CASE)
#undef JAI_PAIR_CASE
			out << " " << reg_name(rc, w.a()) << " = " << reg_name(rc, w.b()) << ", " << reg_name(rc, w.c()) << " with the next";
			break;
		default:
			out << " " << reg_name(rc, w.a()) << " " << reg_name(rc, w.b()) << " " << reg_name(rc, w.c());
			break;
		}
		out << "\n";
		if (reg_op_two_words(op)) { ++pc; }
	}
	return out.str();
}

} // namespace jai::vm
