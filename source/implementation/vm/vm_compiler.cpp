#include <jaiscript/vm/vm_compiler.hpp>
#include <jaiscript/vm/normal_form.hpp>
#include <jaiscript/detail/load_collector.hpp>
#include <jaiscript/detail/aggregate_lowering.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <jaiscript/detail/const_rules.hpp>   // const guards
#include <jaiscript/detail/construction.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/generics.hpp>
#include <jaiscript/detail/body_walker.hpp>
#include <jaiscript/detail/program_slots.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/string_mutator_receiver.hpp>
#include <jaiscript/detail/cast_kernel.hpp>
#include <jaiscript/detail/profile_markers.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <jaiscript/detail/expr_children.hpp>
#include <jaiscript/detail/receiver_path.hpp>
#include <jaiscript/detail/function_overloads.hpp>
#include <jaiscript/detail/redeclaration.hpp>
#include <jaiscript/detail/declared_names.hpp>
#include <jaiscript/detail/return_conv.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <jaiscript/detail/map_entry_binding.hpp>
#include <jaiscript/detail/coroutine_snapshot.hpp>
#include <jaiscript/detail/scalar_ops.hpp>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <functional>

namespace jai::detail::aggregate_lowering_impl { bool contains_yield(const statement* s); }
namespace jai { script_array::kind_t array_element_kind(const type_info* a_element); }   // value.cpp: make_array's buffer kind
namespace jai { uint8_t inline_values_verdict(const type_info* a_element, const engine* a_engine); }   // inline_values.cpp

namespace jai::vm {

static bool primitive_declared_type(const type_info* t);   // defined with the quietness predicates below

struct vm_compiler::stored_scope {
	vm_compiler& compiler;
	const stored_chain outer;
	stored_scope(vm_compiler& a_compiler, const std::shared_ptr<assignment_expr>& a_store)
	    : compiler(a_compiler), outer(std::exchange(a_compiler.stored_, {detail::held_chain_root(a_store->target.get()), &a_store})) {
		const expression* link = a_store->target.get();
		while (jai::detail::read_chain_link(link) && jai::detail::read_chain_link(jai::detail::link_base(link))) {
			link = jai::detail::link_base(link);
			if (link->get_type() == node_type::member_expr) { compiler.chunk_->stores_through.push_back({ { a_store, link }, a_store, link }); }
		}
	}
	~stored_scope() { compiler.stored_ = outer; }
};

// The store's chain goes through a property the checker proved a by-value getter for
static bool through_a_getters_value(const expression* target) {
	while (target && jai::detail::read_chain_link(target)) {
		target = jai::detail::link_base(target);
		const auto getter = target && target->get_type() == node_type::member_expr ? static_cast<const member_expr*>(target)->proven_getter.lock() : nullptr;
		if (getter && !jai::detail::returns_a_place(getter->return_type.get())) { return true; }
	}
	return false;
}

using jai::detail::body_walker;

namespace {

	inline bool is_lvalue_shaped(const expression* e) { return is_lvalue_shaped_expr(detail::written_operand(e)); }   // what the program wrote

	// store_flag_takes_temporary: the target is a reference (a reference declaration's name, or a slot the unit declares a reference)
	// whose referent is undeclared or not of a scalar kind, the value no name (a variable or `this` outlives the store, so what it
	// holds is never the store's alone)
	inline uint32_t takes_temporary_flag(const identifier_expr* ident, const expression* value, const chunk& c, uint32_t slot) {
		const node_type vt = detail::written_operand(value)->get_type();
		if (vt == node_type::identifier_expr || vt == node_type::this_expr || (ident->binding.declared_ref_kind != 0 && ident->binding.declared_ref_kind != 0xFF)) { return 0u; }
		const bool reference = ident->binding.reference_declaration || std::find(c.reference_slots.begin(), c.reference_slots.end(), slot) != c.reference_slots.end();
		return reference ? store_flag_takes_temporary : 0u;
	}

	inline std::shared_ptr<block_stmt> as_block(const statement_ptr& body, const source_location& loc) {
		if (auto block = std::dynamic_pointer_cast<block_stmt>(body)) {
			return block;
		}
		std::vector<declaration_ptr> stmts;
		if (body) {
			stmts.push_back(std::make_shared<statement_decl>(loc, body));
		}
		return std::make_shared<block_stmt>(loc, std::move(stmts));
	}

	// A reference return whose storage is no value slot of its frame: a field, an element, a global or a static through the chain
	// the frame runs in, or what a reference parameter already names. A returned local or by-value parameter keeps the frame's
	// environment
	bool ref_return_names_no_frame_value(const vm_instruction& ins) {
		if (ins.op == opcode::op_ref_return_bind) { return ins.a == k_invalid_u32 || (ins.c & (load_flag_global_only | ref_return_flag_parameter)) != 0; }
		return ins.b == 1 || ins.c == ref_return_static;
	}

	// Lazy-env gate for function-body chunks: false only when EVERY op is on the explicit
	// safe list (fail-closed: anything that can capture the frame env's identity — refs,
	// closures, scope pushes, decls into the env — keeps the eager env).
	// A lambda's creation takes its captures from frame slots, its instance from the method frame's receiver and every other name from
	// the scope the frame stands in, which a lazy frame resolves as the frame's environment would (its lexical parent); only a reference to
	// `this` shares the frame environment's own storage
	bool closure_reads_frame_env(const closure_proto& proto, uint64_t this_id) {
		if (!proto.lambda) { return true; }
		for (const auto& capture : proto.captures) {
			if (capture.by_reference && capture.symbol_id == this_id) { return true; }
		}
		return false;
	}

	bool body_needs_frame_env(const chunk& body, uint64_t this_id) {
		for (const auto& ins : body.code) {
			switch (ins.op) {
			case opcode::op_error:   // raises its text: a store a const change turns into it keeps the function's frame plan
			case opcode::op_yield:   // parks the frame with whatever scope it stands in (vm_coroutine_state::current_env)
			case opcode::op_const_guard:   // finds its names through the caller's view; a const change adds one to a body that had none
			case opcode::op_const:
			case opcode::op_const_folded:
			case opcode::op_null:
			case opcode::op_true:
			case opcode::op_false:
			case opcode::op_pop:
			case opcode::op_dup:
			case opcode::op_to_bool:
			case opcode::op_deref_top:
			case opcode::op_capture_arg:
			case opcode::op_load:
			case opcode::op_store:
			case opcode::op_compound_store:
			case opcode::op_incdec:
			case opcode::op_binary:
			case opcode::op_class_operator:
			case opcode::op_call_temp:
			case opcode::op_index:
			case opcode::op_index_store:
			case opcode::op_index_compound_fused:
			case opcode::op_math:
			case opcode::op_vec_words:
			case opcode::op_unary:
			case opcode::op_array:
			case opcode::op_map:
			case opcode::op_literal_piece:
			case opcode::op_jump:
			case opcode::op_jump_if_false:
			case opcode::op_jump_if_true:
			case opcode::op_loop_back:
			case opcode::op_parallel_advance:   // a chunk loop's: the worker's cursor and a frame slot
			case opcode::op_parallel_element:
			case opcode::op_kill_slot:
			// the instruction a site stands for was judged before the close wrapped it; a return's box touches no environment
			case opcode::op_call:
			case opcode::op_probe_callee:
			case opcode::op_regex_constant:
			case opcode::op_call_from_scratch:
			case opcode::op_sleep:
			case opcode::op_format_call:
			case opcode::op_probe_member:
			case opcode::op_return:
			case opcode::op_return_convert:
			case opcode::op_call_method:
			case opcode::op_call_builtin:
			case opcode::op_concat_pending:
			case opcode::op_concat_store:
			case opcode::op_text_append:
			case opcode::op_this:
			case opcode::op_super:
			case opcode::op_from_this:
			case opcode::op_null_guard:
			case opcode::op_throw:
			case opcode::op_case_eq:
			case opcode::op_switch_table:
			case opcode::op_bind_captures:
			case opcode::op_halt:
			// Member/static access + construction consult the env only for the lexical
			// access context, which frame_access_context derives from entry_env (null
			// for env-untouched frames = no class context, exactly a plain function's
			// lexical truth); exec_new never touches environment_
			case opcode::op_get_member:
			case opcode::op_get_member_path:
			case opcode::op_set_member:
			case opcode::op_member_compound:
			case opcode::op_get_static:
			case opcode::op_set_static:
			case opcode::op_new:
			case opcode::op_ref_target_store:
				break;
			case opcode::op_try_push:   // the environment its record puts back is the one the frame runs in throughout; a catch variable with no slot binds in one
				if (ins.c == k_invalid_u32) { return true; }
				break;
			case opcode::op_try_types:
			case opcode::op_try_pop:
			case opcode::op_catch_end:
				break;
			case opcode::op_decl_var: {
				auto* decl = static_cast<const variable_decl*>(body.nodes[ins.a].get());
				assert(decl->slot_index != SIZE_MAX && "parser slots every function-body decl");
				if (decl->slot_index == SIZE_MAX) { return true; }
				break;
			}
			case opcode::op_decl_keep:
			case opcode::op_decl_share:   // a static local's storage is the engine's; an inline declaration's is the environment's
				if (!static_cast<const variable_decl*>(body.nodes[ins.a].get())->is_static) { return true; }
				break;
			case opcode::op_fresh_cell:   // the next pass's cell lands where the variable stands
				if (static_cast<const variable_decl*>(body.nodes[ins.a].get())->slot_index == SIZE_MAX) { return true; }
				break;
			case opcode::op_ref_return_bind:
			case opcode::op_ref_return_lvalue:
				if (!ref_return_names_no_frame_value(ins)) { return true; }
				break;
			case opcode::op_decl_ref_ident:
			case opcode::op_decl_ref_path:
			case opcode::op_decl_ref_value: {
				// the reference lands in the alias's frame slot; the referent resolves slot-first, then through
				// the chain the frame already runs in (a global's cell, a this-field) or is the value the body
				// just computed (an element, a member of an evaluated object): never this frame's env
				auto* decl = static_cast<const variable_decl*>(body.nodes[ins.a].get());
				if (decl->slot_index == SIZE_MAX) { return true; }
				break;
			}
			case opcode::op_cast:
				// value forms never touch the env; the reference arms resolve storage through it
				if (ins.b != 0) { return true; }
				break;
			case opcode::op_closure:
				if (closure_reads_frame_env(body.closure_protos[ins.a], this_id)) { return true; }
				break;
			case opcode::op_parallel_for:   // its body's names are found as a lambda's are, and none is `this`
			case opcode::op_field_init:   // a field initializer's store reaches this, never the env
			case opcode::op_ctor_base:    // a constructor prologue's steps reach this and the stack, never the env
			case opcode::op_ctor_delegate:
			case opcode::op_ctor_done:
			case opcode::op_ctor_again:
			case opcode::op_ctor_literals:
			case opcode::op_ctor_scope:
				break;
			case opcode::op_iter_init:
			case opcode::op_iter_next:
			case opcode::op_iter_pop:
			case opcode::op_iter_entry: {
				// range-for is frame-env-free when the loop var is slot-resident (the
				// iter's own scope env covers block scoping); iter_next and iter_entry carry
				// the proto index in a
				if ((ins.op == opcode::op_iter_next || ins.op == opcode::op_iter_entry) && body.iter_protos[ins.a].slot == SIZE_MAX) { return true; }
				break;
			}
			case opcode::op_destructure: {
				for (const auto& name : body.destructure_protos[ins.a].names) {
					if (name.second == SIZE_MAX) { return true; }
				}
				break;
			}
			default:
				return true;
			}
		}
		return false;
	}

	// Sticky-method-scope gate (chunk::method_env_reusable): the env stays semantically a
	// real per-call method env, so ops may CONSULT it freely — what disqualifies a body is
	// anything that parks state in it (unslotted decls, scope pushes, includes/class decls)
	// or captures its identity beyond the call (closures, ref decls, try records, yields).
	// Fail-closed like body_needs_frame_env; member-access ops are safe here because 'this'
	// and the access context are re-stamped on every call.
	bool method_body_env_reusable(const chunk& body) {
		for (const auto& ins : body.code) {
			switch (ins.op) {
			case opcode::op_error:
			case opcode::op_const_guard:
			case opcode::op_ctor_base:
			case opcode::op_ctor_delegate:
			case opcode::op_ctor_done:
			case opcode::op_ctor_again:
			case opcode::op_ctor_literals:
			case opcode::op_ctor_scope:
			case opcode::op_const:
			case opcode::op_const_folded:
			case opcode::op_null:
			case opcode::op_true:
			case opcode::op_false:
			case opcode::op_pop:
			case opcode::op_dup:
			case opcode::op_to_bool:
			case opcode::op_deref_top:
			case opcode::op_capture_arg:
			case opcode::op_load:
			case opcode::op_store:
			case opcode::op_compound_store:
			case opcode::op_incdec:
			case opcode::op_binary:
			case opcode::op_class_operator:
			case opcode::op_call_temp:
			case opcode::op_index:
			case opcode::op_index_store:
			case opcode::op_index_compound_fused:
			case opcode::op_math:
			case opcode::op_vec_words:
			case opcode::op_unary:
			case opcode::op_array:
			case opcode::op_map:
			case opcode::op_literal_piece:
			case opcode::op_jump:
			case opcode::op_jump_if_false:
			case opcode::op_jump_if_true:
			case opcode::op_loop_back:
			case opcode::op_parallel_advance:   // a chunk loop's: the worker's cursor and a frame slot
			case opcode::op_parallel_element:
			case opcode::op_kill_slot:
			// the instruction a site stands for was judged before the close wrapped it; a return's box touches no environment
			case opcode::op_call:
			case opcode::op_probe_callee:
			case opcode::op_regex_constant:
			case opcode::op_call_from_scratch:
			case opcode::op_sleep:
			case opcode::op_format_call:
			case opcode::op_probe_member:
			case opcode::op_return:
			case opcode::op_return_convert:
			case opcode::op_call_method:
			case opcode::op_call_builtin:
			case opcode::op_concat_pending:
			case opcode::op_concat_store:
			case opcode::op_text_append:
			case opcode::op_this:
			case opcode::op_super:
			case opcode::op_from_this:
			case opcode::op_null_guard:
			case opcode::op_throw:
			case opcode::op_case_eq:
			case opcode::op_switch_table:
			case opcode::op_bind_captures:
			case opcode::op_halt:
			case opcode::op_get_member:
			case opcode::op_get_member_path:
			case opcode::op_get_static:
			case opcode::op_set_member:
			case opcode::op_set_static:
			case opcode::op_member_compound:
			case opcode::op_new:
			case opcode::op_ref_target_store:
				break;
			case opcode::op_decl_var: {
				auto* decl = static_cast<const variable_decl*>(body.nodes[ins.a].get());
				if (decl->slot_index == SIZE_MAX) return false;
				break;
			}
			case opcode::op_decl_keep:
			case opcode::op_decl_share:
				if (!static_cast<const variable_decl*>(body.nodes[ins.a].get())->is_static) { return false; }
				break;
			case opcode::op_ref_return_bind:
			case opcode::op_ref_return_lvalue:
				if (!ref_return_names_no_frame_value(ins)) { return false; }
				break;
			case opcode::op_decl_ref_ident:
			case opcode::op_decl_ref_path:
			case opcode::op_decl_ref_value: {
				auto* decl = static_cast<const variable_decl*>(body.nodes[ins.a].get());
				if (decl->slot_index == SIZE_MAX) return false;
				break;
			}
			case opcode::op_cast:
				if (ins.b != 0) return false;   // reference arms box/alias env storage like ref decls
				break;
			case opcode::op_iter_init:
			case opcode::op_iter_next:
			case opcode::op_iter_pop:
			case opcode::op_iter_entry:
				if ((ins.op == opcode::op_iter_next || ins.op == opcode::op_iter_entry) && body.iter_protos[ins.a].slot == SIZE_MAX) return false;
				break;
			case opcode::op_destructure: {
				for (const auto& name : body.destructure_protos[ins.a].names) {
					if (name.second == SIZE_MAX) return false;
				}
				break;
			}
			default:
				return false;
			}
		}
		return true;
	}

	inline uint32_t compound_kind_for(token_type op) { return compound_kind_for_token(op); }

} // namespace

size_t vm_compiler::emit(opcode op, uint32_t a, uint32_t b, uint32_t c) {
	if (!release_.pending.empty()) {
		if (op == opcode::op_return) { release_.pending.clear(); }   // the frame's end releases them
		else { flush_kills(); }
	}
	chunk_->code.push_back({op, a, b, c});
	chunk_->stmt_nodes.push_back(current_stmt_);
	return chunk_->code.size() - 1;
}

void vm_compiler::emit_compound_store(uint32_t symbol_index, uint32_t slot, uint32_t kind_flags, const identifier_expr* target) {
	note_bare_name(emit(opcode::op_compound_store, symbol_index, slot, kind_flags), target, symbol_index);
}

void vm_compiler::patch_jump(size_t at, size_t target) {
	chunk_->code[at].a = static_cast<uint32_t>(target);
}

uint32_t vm_compiler::add_constant(const script_value& v) {
	// a compile inside a parallel region (serialized engine-wide) mints its own string: the AST literal's node stays the main thread's
	if (engine_ && detail::engine_access::parallel_region_active(*engine_) && v.raw_storage_index() == script_value::TYPEID_STRING) [[unlikely]] {
		chunk_->constants.push_back(v.parallel_detached_copy(const_cast<engine*>(engine_)));
		return static_cast<uint32_t>(chunk_->constants.size() - 1);
	}
	chunk_->constants.push_back(stamped_constant(v));
	return static_cast<uint32_t>(chunk_->constants.size() - 1);
}

// An engine-less literal's int, float, bool or char as the value CONST pushes: its engine's type stamped once here (the chunk runs on the
// engine that compiled it, a worker's on its own compile), so the push is the constant's bits. Anything else, and a compile with no
// engine, keeps the template
script_value vm_compiler::stamped_constant(const script_value& v) const {
	if (!stamp_engine_ || v.type_info_raw()) { return v; }
	engine* eng = const_cast<engine*>(stamp_engine_);
	switch (v.raw_storage_index()) {
	case script_value::TYPEID_INT: return script_value(v.unchecked_as_int(), eng);
	case script_value::TYPEID_FLOAT: return script_value(v.unchecked_as_float(), eng);
	case script_value::TYPEID_BOOL: return script_value(v.unchecked_as_bool(), eng);
	case script_value::TYPEID_CHAR: return script_value(v.get_storage().get<script_char>(), eng);
	default: return v;
	}
}

uint32_t vm_compiler::add_symbol(uint64_t id) {
	chunk_->symbols.push_back(id);
	return static_cast<uint32_t>(chunk_->symbols.size() - 1);
}

uint32_t vm_compiler::add_message(std::string_view msg) {
	chunk_->messages.push_back(symbolizer_->keep_text(msg));
	return static_cast<uint32_t>(chunk_->messages.size() - 1);
}

uint32_t vm_compiler::add_node(std::shared_ptr<ast_node> node) {
	chunk_->nodes.push_back(std::move(node));
	return static_cast<uint32_t>(chunk_->nodes.size() - 1);
}

// Source nested past the host thread's stack compiles to one raise of the nesting text where the body runs; the compiler
// starts over from its settings, since the walk left it mid-body
template<class Compile>
std::shared_ptr<chunk> vm_compiler::within_native_stack(std::string_view name, size_t local_count, bool function_body, Compile&& compile) {
	if (compile_entries_++ == 0) {
		assert(compile_nodes_forgotten() && "a compile root starts with no node of an earlier compile");
		stack_.arm();
	}
	try {
		auto result = compile();
		if (--compile_entries_ == 0) { forget_compile_nodes(); }
		return result;
	} catch (const detail::nesting_exhausted& e) {
		if (--compile_entries_ > 0) { throw; }
		return nesting_exhausted_chunk(name, local_count, function_body, e.location());   // a fresh compiler: it holds no node
	} catch (...) {
		if (--compile_entries_ == 0) { forget_compile_nodes(); }
		throw;
	}
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::nesting_exhausted_chunk(std::string_view name, size_t local_count, bool function_body, const source_location& at_location) {
	vm_compiler fresh(symbolizer_, builtins_);
	fresh.engine_ = engine_;
	fresh.stamp_engine_ = stamp_engine_;
	fresh.member_class_ = member_class_;
	fresh.statics_ = statics_;
	fresh.prologue_ = prologue_;
	fresh.register_source_ = register_source_;
	fresh.translate_body_ = translate_body_;
	fresh.chunk_serial_ = chunk_serial_;
	*this = std::move(fresh);
	auto result = new_chunk();
	result->function_name = std::string(name);
	result->local_count = local_count;
	result->first_temp_slot = function_body ? local_count : SIZE_MAX;
	result->is_function_body = function_body;
	auto at = std::make_shared<block_stmt>(at_location, std::vector<declaration_ptr>{});
	chunk_ = result.get();
	current_stmt_ = at.get();
	chunk_->nodes.push_back(std::move(at));
	emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::max_recursion_depth), add_message(detail::k_nesting_too_deep), k_invalid_u32);
	emit(opcode::op_halt);
	result->refresh_hot_ptrs();
	chunk_ = nullptr;
	current_stmt_ = nullptr;
	return result;
}

// a construct the parser, the jaibite reader or the compiler's own admission rules out
void vm_compiler::unreachable_construct(const char* construct) {
	assert(false && "vm_compiler: an unreachable construct");
	throw std::logic_error(std::string("vm backend: cannot compile ") + construct);
}

uint32_t vm_compiler::identifier_slot_operand(identifier_expr* ident) const {
	if (name_slots_) {   // a construction chunk: the constructor's parameters by name, everything else through the frame's chain
		auto it = name_slots_->find(ident->symbol_id);
		return it != name_slots_->end() ? it->second : k_invalid_u32;
	}
	if (ident->binding.slot_index == SIZE_MAX) return k_invalid_u32;
	if (callable_.active && callable_.declared.find(ident->symbol_id) == callable_.declared.end()) {
		// a slot of a frame this callable is not: resolve through the environment
		return k_invalid_u32;
	}
	if (!callable_.active) return k_invalid_u32;
	return static_cast<uint32_t>(ident->binding.slot_index);
}

bool vm_compiler::symbol_is_env_only(uint64_t symbol_id) const {
	return !callable_.active || callable_.declared.find(symbol_id) == callable_.declared.end();
}

// Callee-first (C++17 [expr.call]): the callee's lookup error must beat any argument
// error or side effect. Literals, this and frame-slot locals can do neither, so a call
// whose arguments are all of that shape needs no probe; anything else gets the callee
// probed before the arguments.
bool vm_compiler::call_args_need_probe(const call_expr& call) const {
	for (const auto& arg : call.arguments) {
		switch (arg->get_type()) {
			case node_type::literal_expr:
			case node_type::this_expr:
				break;
			case node_type::identifier_expr: {
				auto* ident = static_cast<identifier_expr*>(arg.get());
				if (ident->binding.global_qualified || identifier_slot_operand(ident) == k_invalid_u32) return true;
				break;
			}
			default:
				return true;
		}
	}
	return false;
}

// the receiver holds the kind of the built-in method the checker found, by what the code rests on: a probe of it finds the method
bool vm_compiler::proven_builtin_receiver(const call_expr& call) const {
	return call.builtin_receiver >= 1 && call.builtin_receiver <= 3 && rests_on(static_cast<const member_expr&>(*call.callee).object.get());
}

// C::s / ns::x as an argument: a reference parameter binds its storage (bind_parameters)
static bool static_member_arg(const expression* e) {
	return e && e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static;
}


// a class below `top` answers `member` with another body than `body`: a receiver the site declares `top` may be one
bool overridden_below(const class_definition& top, uint64_t member, const block_stmt* body) {
	for (const class_definition* cls : top.class_family()) {
		if (cls == &top) continue;
		const script_value method = cls->get_method(member, false);
		const auto* dispatch = !method.is_invalid() && method.is_function() ? method.as_function().target<script_method_dispatch>() : nullptr;
		if (!dispatch || !dispatch->cls) return true;
		const auto own = dispatch->cls->script_method_overloads().find(dispatch->name_id);
		if (own == dispatch->cls->script_method_overloads().end() || std::none_of(own->second.begin(), own->second.end(), [&](const auto& fn) { return fn->body.get() == body; })) return true;
	}
	return false;
}

uint64_t static_free_of_scope(class_definition& a_class, const function_decl& a_method, string_symbolizer& a_symbols, bool a_fields) {
	if (!a_method.body || a_method.is_coroutine) return 0;
	bool scoped = false, fields = false, in_default = true;   // a default the call's bind evaluates has the static scope or names nothing of it
	uint64_t result = 0;
	const expression* callee = nullptr;
	detail::body_walker w;
	w.symbolizer = &a_symbols;
	w.on_expression = [&](expression* e) {
		if (e->get_type() == node_type::call_expr) { callee = static_cast<const call_expr*>(e)->callee.get(); }
		if (e->get_type() == node_type::include_expr || e->get_type() == node_type::import_expr) { scoped = true; }
	};
	w.on_identifier = [&](identifier_expr* id) {
		if (id->binding.slot_index != SIZE_MAX || id->binding.global_qualified) return;
		const uint64_t name = id->symbol_id != UINT64_MAX ? id->symbol_id : a_symbols.intern(id->name);
		const bool field = a_class.find_static_field_in_chain(name) != nullptr;
		if (!field && !a_class.find_static_method_in_chain(name)) return;
		if (a_fields ? field && id == callee : in_default || field || id != callee) { scoped = true; }   // the static scope answers it
		fields = fields || field || id != callee;
		result = result * 1099511628211ull + name * 2 + field;
	};
	w.on_lambda = [&](const lambda_expr&) { scoped = true; };
	w.on_instance = [&]() { scoped = true; };
	w.on_statement = [&](statement* s) {
		const node_type kind = s->get_type();
		if (kind == node_type::function_decl || kind == node_type::class_decl || kind == node_type::parallel_for_stmt || kind == node_type::include_decl) { scoped = true; }
	};
	for (const parameter& p : a_method.parameters) { w.expr(p.default_value); }
	in_default = false;
	w.stmt(a_method.body);
	return scoped ? 0 : result << 2 | (fields ? 2 : 0) | 1;
}

std::shared_ptr<chunk> vm_compiler::compile_program(const std::vector<declaration_ptr>& declarations, bool program_frame) {
	return within_native_stack({}, 0, false, [&] { return compile_program_code(declarations, program_frame); });
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::compile_program_code(const std::vector<declaration_ptr>& written, bool program_frame) {
	JAI_CENSUS_F(compile_chunk, 1);
	forget_call_nodes();
	auto result = new_chunk();
	chunk_ = result.get();
	chunk_->pinned_decls = written;
	for (const auto& decl : written) { settle_declared(decl, &chunk_->trusted_names); }
	normal_state state;
	const normal_scope scope(normal_, &state);
	std::vector<declaration_ptr> declarations;
	for (const auto& decl : written) { declarations.push_back(normal_root(decl)); }
	chunk_->first_temp_slot = SIZE_MAX;   // a program chunk without block-scoped slots has no compiler slots (temps_active_ is false)
	loops_.clear();
	callable_ = {};
	scope_depth_ = 0;
	current_stmt_ = nullptr;
	temps_active_ = false;
	temp_symbol_index_ = k_invalid_u32;
	release_ = {};
	release_.framed = program_frame;

	// the statements whose block-scoped declarations hold frame slots (detail::program_slot_pass, the parser's): each compiles as a
	// function body does, its names in the program frame's window and its temps above them; every other statement as a program's
	const bool general_unit = program_frame && register_source_;   // what goes to registers: its frame has a window whatever it declares
	detail::program_slot_pass pass(symbolizer_, general_unit);
	const size_t slots = program_frame ? pass.run(declarations) : 0;
	const bool windowed = slots > 0 || general_unit;
	temp_next_ = slots;
	temp_high_ = slots;
	if (windowed) {
		chunk_->local_count = slots;
		chunk_->first_temp_slot = slots;
		chunk_->is_function_body = true;
	}
	for (const auto& decl : declarations) {
		const bool slotted = pass.slotted.count(decl.get()) != 0;
		if (slotted) {
			callable_ = {};
			callable_.active = true;
			callable_.declared = pass.names;
			temps_active_ = true;
			program_region_ = true;
			temp_next_ = slots;
			auto region = std::make_shared<block_stmt>(decl->location, std::vector<declaration_ptr>{decl});
			chunk_->nodes.push_back(region);
			callable_body_ = region.get();
			state.written = region;
			lent_locals_walker().stmt(region);
			detail::stamp_program_alias_home(decl);
		}
		compile_declaration(decl, true);
		if (slotted) {
			callable_ = {};
			callable_body_ = nullptr;
			state.written = nullptr;
			program_region_ = false;
			temps_active_ = false;
		}
	}
	emit(opcode::op_halt);
	close_debug_locals(0);
	check_probed_calls_taken(*result);
	if (general_unit) {
		result->awaits_registers = true;
		// a scope opened in it, a handler's among them, may hold a name ahead of the program's
		result->needs_frame_env = std::any_of(result->code.begin(), result->code.end(), [](const vm_instruction& ins) { return ins.op == opcode::op_scope_push || (ins.op == opcode::op_try_push && ins.c == k_invalid_u32); });
	}
	place_kept_slots(*result);
	if (windowed) {
		if (temp_high_ > result->local_count) { result->local_count = temp_high_; }
	}
	finalize_chunk_rows(*result);
	chunk_ = nullptr;
	return result;
}

std::shared_ptr<chunk> vm_compiler::compile_callable(std::string_view name,
                                                     const std::vector<parameter>& parameters,
                                                     const std::shared_ptr<block_stmt>& body,
                                                     size_t local_count) {
	return within_native_stack(name, local_count, true, [&] { return compile_callable_code(name, parameters, body, local_count); });
}

std::shared_ptr<chunk> vm_compiler::compile_callable_code(std::string_view name,
                                                          const std::vector<parameter>& parameters,
                                                          const std::shared_ptr<block_stmt>& written,
                                                          size_t local_count) {
	trusted_names trusted;
	settle_body_facts(written, trusted);
	for (const auto& p : parameters) { settle_declared_expr(p.default_value); }
	normal_state state{written, {}};
	const normal_scope scope(normal_, &state);
	std::vector<uint64_t> rests;
	size_t slots = local_count;
	const std::shared_ptr<block_stmt> body = walked(written->lowers_late && engine_ ? lowered_late(name, parameters, written, slots, rests) : written);
	std::shared_ptr<chunk> result = compile_callable_body(name, parameters, body, slots);
	for (const uint64_t id : rests) { if (std::find(result->rests_on.begin(), result->rests_on.end(), id) == result->rests_on.end()) { result->rests_on.push_back(id); } }
	for (const auto& p : parameters) {
		if (p.type && p.type->base_type == script_value_type::jai_object_type) { result->object_parameters.emplace_back(symbolizer_->keep_text(p.name), p.type.get()); }
	}
	if (!trusted.empty()) { result->trusted_names = std::move(trusted); }
	if (!prologue_ && (!result->trusted_names.empty() || !written->program_writes.empty() || !written->program_uses.empty())) {
		if (trusting_.size() == trusting_.capacity()) { std::erase_if(trusting_, [](const trusting_body& t) { return t.code.expired(); }); }
		trusting_.push_back({result, std::string(name), parameters, written, local_count, member_class_, false, statics_});
	}
	return result;
}

// The body's vectors in components, a call's argument too where the callee takes it by value: the callees are asked as the code of a chunk asks
// them, and the body's own rests on the names they were found by
JAI_NOINLINE std::shared_ptr<block_stmt> vm_compiler::lowered_late(std::string_view name, const std::vector<parameter>& parameters, const std::shared_ptr<block_stmt>& body, size_t& local_count, std::vector<uint64_t>& rests) {
	const std::shared_ptr<chunk> asking = open_callable(name, parameters, body, local_count);
	detail::compile_answers answers;
	answers.takes_value = [this](const expression& call, size_t argument) { return takes_value(call, argument); };
	answers.declared = [this](const variable_decl& v) {
		if (v.slot_index != SIZE_MAX && !(v.type && v.type->is_reference())) { callable_.slot_types[static_cast<uint32_t>(v.slot_index)] = v.type.get(); }
	};
	auto result = detail::lower_at_compile(const_cast<engine&>(*engine_), parameters, body, local_count, answers);
	rests = std::move(asking->rests_on);
	return result;
}

// The checker's fact about a program variable or a bare field (name_binding::declared_origin) holds for its binding as it stands: the
// program's one cell of the name (or its cell box) holds a declared type that answers alike (none yet: the declaration the checker read
// makes it), the method's class declares the field so, with no user accessor (an auto local's fact: the name it was deduced from, its elements so far down)
bool vm_compiler::declared_holds(const identifier_expr* ident) const {
	const type_info* stamp = ident->binding.declared_value;
	const uint64_t name = ident->binding.fact_symbol(ident->symbol_id);
	const type_info* now = nullptr;
	if (ident->binding.declared_origin == name_binding::origin_field) {
		if (!member_class_ || member_class_->member_has_user_accessor(name)) { return false; }
		const type_info_ptr field = member_class_->get_field_declared_type(name);
		now = field.get();
	} else {
		if (!stamp_engine_) { return false; }
		engine& eng = const_cast<engine&>(*stamp_engine_);
		const std::shared_ptr<environment> root = detail::engine_access::get_global_environment(eng);
		if (!root || root->declared_by_several_units(name)) { return false; }
		const script_value* cell = root->get_own_value_ptr(name);
		if (!cell) { return true; }
		cell = detail::declared_cell_value(cell);
		if (!cell) { return false; }
		now = cell->type_info_raw();
		if (now && now->dynamic_slot) { return false; }
	}
	if (!now || now->base_type == script_value_type::jai_any_type) { return false; }
	now = detail::transient_read_marker::declared_below(now, ident->binding.declared_depth);
	return now && detail::transient_read_marker::answers_alike(stamp, now);
}

// Each fact the root's own code reads either holds (declared_holds), and joins `trusted`, the names a retype compiles the chunk again for
// (vm_backend::retyped), or goes for good: a redeclaration or a class reload retyped the name since the check. Code no frame stands for when
// a retype is refused (an initializer, a default argument: trusted null) relies on none
// An operation the checker read as resting on an enum's kind (expression enum_kind): the enum is that kind still, and the body joins what
// a declaration of the other kind compiles again (vm_backend::retyped), or it is the other kind, and the compile takes no proof
void vm_compiler::settle_enum_kind(const expression* e, trusted_names* trusted) {
	const type_info* kind = nullptr;
	bool flags = false;
	switch (e->get_type()) {
	case node_type::binary_expr: kind = static_cast<const binary_expr*>(e)->enum_kind; flags = static_cast<const binary_expr*>(e)->enum_kind_flags; break;
	case node_type::unary_expr: kind = static_cast<const unary_expr*>(e)->enum_kind; flags = static_cast<const unary_expr*>(e)->enum_kind_flags; break;
	case node_type::assignment_expr: kind = static_cast<const assignment_expr*>(e)->enum_kind; flags = static_cast<const assignment_expr*>(e)->enum_kind_flags; break;
	default: return;
	}
	if (!kind) { return; }
	if (!kind->is_enum || kind->enum_flags != flags) { return; }
	if (!trusted) { return; }
	const std::pair<uint64_t, uint8_t> named{symbolizer_->intern(kind->type_name), name_binding::origin_enum};
	if (std::find(trusted->begin(), trusted->end(), named) == trusted->end()) { trusted->push_back(named); }
}

void vm_compiler::settle_declared(const statement_ptr& root, trusted_names* trusted) {
	detail::body_walker walker;
	walker.symbolizer = symbolizer_;
	walker.on_expression = [&](expression* e) { settle_enum_kind(e, trusted); };
	walker.on_identifier = [&](identifier_expr* e) {
		name_binding& b = e->binding;
		if (!b.declared_origin || !b.declared_value) { return; }
		if (trusted && declared_holds(e)) {
			const std::pair<uint64_t, uint8_t> named{b.fact_symbol(e->symbol_id), b.declared_origin};
			if (std::find(trusted->begin(), trusted->end(), named) == trusted->end()) { trusted->push_back(named); }
			return;
		}
		b.declared_value = nullptr;
	};
	walker.stmt(root);
}

// A body's own facts, as the checker listed them (block_stmt::declared_facts): settle_declared with no walk of the body
void vm_compiler::settle_body_facts(const std::shared_ptr<block_stmt>& listed, trusted_names& trusted) {
	if (!listed->declared_facts) { settle_declared(listed, &trusted); return; }
	const block_stmt& body = *listed;
#ifndef NDEBUG
	{   // the list holds every fact of the body's own code (a fact it missed would go unchecked against its binding)
		detail::body_walker walker;
		walker.symbolizer = symbolizer_;
		walker.on_identifier = [&](identifier_expr* e) {
			if (!e->binding.declared_origin || !e->binding.declared_value) { return; }
			if (!body.declared_facts || std::find(body.declared_facts->begin(), body.declared_facts->end(), e) == body.declared_facts->end()) {
				std::fprintf(stderr, "jaiscript: a fact of '%s' at %s is missing from its body's list\n", std::string(e->name).c_str(), e->location.to_string().c_str());
				std::abort();
			}
		};
		for (const auto& d : body.declarations) { walker.stmt(d); }
	}
#endif
	if (body.enum_facts) { for (const expression* e : *body.enum_facts) { settle_enum_kind(e, &trusted); } }
	for (identifier_expr* e : *body.declared_facts) {
		name_binding& b = e->binding;
		if (!b.declared_origin || !b.declared_value) { continue; }
		if (declared_holds(e)) {
			const std::pair<uint64_t, uint8_t> named{b.fact_symbol(e->symbol_id), b.declared_origin};
			if (std::find(trusted.begin(), trusted.end(), named) == trusted.end()) { trusted.push_back(named); }
			continue;
		}
		b.declared_value = nullptr;
	}
}

JAI_NOINLINE void vm_compiler::settle_declared_expr(const expression_ptr& root) {
	if (!root) { return; }
	detail::body_walker walker;
	walker.symbolizer = symbolizer_;
	walker.on_identifier = [](identifier_expr* e) { if (e->binding.declared_origin) { e->binding.declared_value = nullptr; } };
	walker.expr(root);
}

std::shared_ptr<chunk> vm_compiler::recompile_trusting(const trusting_body& a_body) {
	std::shared_ptr<chunk> result;
	const std::shared_ptr<block_stmt> body = a_body.body.lock();   // the caller holds the chunk, which holds the body
	if (!body) { return result; }
	if (a_body.lambda) {
		const std::unique_ptr<vm_compiler> body_compiler = lambda_compiler();
		result = body_compiler->compile_callable(a_body.name, a_body.parameters, body, a_body.local_count);
		for (auto& t : body_compiler->take_trusting()) {
			if (t.code.lock() != result) { trusting_.push_back(std::move(t)); }
		}
		return result;
	}
	const clean_body_scope clean(*this, a_body.member_class, a_body.statics);
	result = compile_callable(a_body.name, a_body.parameters, body, a_body.local_count);
	std::erase_if(trusting_, [&](const trusting_body& t) { return t.code.lock() == result; });
	return result;
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::compile_callable_body(std::string_view name,
                                                          const std::vector<parameter>& parameters,
                                                          const std::shared_ptr<block_stmt>& body,
                                                          size_t local_count) {
	JAI_CENSUS_F(compile_chunk, 2);
	std::shared_ptr<chunk> result = open_callable(name, parameters, body, local_count);
	const auto& written = body->declarations;
	size_t i = 0;
	for (; i < written.size() && written[i]->get_type() == node_type::variable_decl; ++i) {
		const auto& local = static_cast<const variable_decl&>(*written[i]);
		if (!local.left_out_parameter()) { break; }
		if (!local.type || local.type->may_own_instance()) { callable_.parameter_slots.insert(static_cast<uint32_t>(local.slot_index)); }
		compile_declaration(written[i], false);
	}
	if (prologue_) { compile_constructor_prologue(*prologue_); }
	for (; i < written.size(); ++i) { compile_declaration(written[i], false); }
	close_callable(*result, *body);
	return result;
}

// Whether a statement is one the predicate picks or holds one, in a place a loop is looked for (no lambda's body, no try's, no switch's)
template<class Picks>
static bool statement_holds(const statement* s, const Picks& picks) {
	if (!s) { return false; }
	if (picks(*s)) { return true; }
	switch (s->get_type()) {
	case node_type::statement_decl: return statement_holds(static_cast<const statement_decl*>(s)->statement.get(), picks);
	case node_type::block_stmt: {
		const auto& all = static_cast<const block_stmt*>(s)->declarations;
		return std::any_of(all.begin(), all.end(), [&](const declaration_ptr& d) { return statement_holds(d.get(), picks); });
	}
	case node_type::if_stmt: return statement_holds(static_cast<const if_stmt*>(s)->then_statement.get(), picks) || statement_holds(static_cast<const if_stmt*>(s)->else_statement.get(), picks);
	case node_type::while_stmt: return statement_holds(static_cast<const while_stmt*>(s)->body.get(), picks);
	case node_type::for_stmt: return statement_holds(static_cast<const for_stmt*>(s)->body.get(), picks);
	case node_type::range_for_stmt: return statement_holds(static_cast<const range_for_stmt*>(s)->body.get(), picks);
	default: return false;
	}
}

static bool is_loop(const statement& s) { return s.get_type() == node_type::while_stmt || s.get_type() == node_type::for_stmt || s.get_type() == node_type::range_for_stmt; }

bool vm_compiler::holds_loop(const statement& s) { return statement_holds(&s, is_loop); }

// A compile's tables name AST nodes by address. A table that outlived its chunk would answer for whatever node the heap puts at a freed
// node's address, so every chunk starts with none
// What a compile keeps of its AST (nodes, addresses as keys, a list and an index into it, a memo keyed by addresses): the outermost compile
// leaves none of it, so a later compile never reads a node its bite freed, nor takes another node standing at a freed one's address
// Every outermost compile ends here: an empty table stays as it is and a held one keeps its storage, so the exit allocates nothing
void vm_compiler::forget_compile_nodes() {
	const auto clear = [](auto& c) { if (!c.empty()) { c.clear(); } };
	clear(capture_sites_);
	clear(handle_results_);
	clear(yield_numbers_);
	clear(resume_steps_);
	clear(loops_);
	clear(kill_scopes_);
	clear(try_kills_);
	callable_.reset();
	release_.reset();
	callable_body_ = nullptr;
	current_stmt_ = nullptr;
	stored_ = {};
}

bool vm_compiler::compile_nodes_forgotten() const {
	return handle_results_.empty() && yield_numbers_.empty() &&
	       !callable_body_ && !current_stmt_ && !stored_.store;
}

void vm_compiler::forget_call_nodes() {
	capture_sites_.clear();
	handle_results_.clear();
}

// A probe left without its call when the chunk closes parks a callee no call takes
void vm_compiler::check_probed_calls_taken([[maybe_unused]] const chunk& c) const {
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
	size_t at = SIZE_MAX;
	for (size_t ip = 0; ip < c.code.size() && at == SIZE_MAX; ++ip) {
		if (c.code[ip].op == opcode::op_probe_callee && c.code[ip].a >= c.call_sites.size()) { at = ip; }
	}
	bool taken = at == SIZE_MAX && capture_sites_.empty() && handle_results_.empty();
	if (taken) { return; }
	std::fprintf(stderr, "jaiscript: a chunk closed over a probed call no compile took, or over a lambda body that died (%s, ip %lld)\n", c.function_name.c_str(), at == SIZE_MAX ? -1ll : static_cast<long long>(at));
	std::abort();
#endif
}

// the chunk a callable compiles into, its frame's bookkeeping and the parameters' prologue
JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::open_callable(std::string_view name, const std::vector<parameter>& parameters,
                                                               const std::shared_ptr<block_stmt>& body, size_t local_count) {
	forget_call_nodes();
	auto result = new_chunk();
	chunk_ = result.get();
	chunk_->function_name = std::string(name);
	chunk_->local_count = local_count;
	chunk_->first_temp_slot = local_count;
	chunk_->is_function_body = true;
	chunk_->owner_body = normal_ && normal_->written ? normal_->written : body;
	chunk_->normal_form.push_back({chunk_->owner_body, body != chunk_->owner_body ? std::shared_ptr<const ast_node>(body) : nullptr});
	chunk_->member_class = member_class_;
	chunk_->statics = statics_;
	chunk_->access_class = written_in_;
	chunk_->access_sole = written_in_ != nullptr;
	loops_.clear();
	scope_depth_ = 0;
	current_stmt_ = nullptr;
	temps_active_ = true;
	temp_next_ = local_count;
	temp_high_ = local_count;
	temp_symbol_index_ = k_invalid_u32;
	release_ = {};
	release_.framed = true;

	callable_ = {};
	callable_.active = true;
	callable_.frame_slots = local_count;
	callable_.coroutine_body = detail::aggregate_lowering_impl::contains_yield(body.get());
	yield_numbers_.clear();
	resume_steps_.clear();
	if (callable_.coroutine_body) {
		const std::vector<detail::coroutine_site> sites = detail::coroutine_sites(parameters, *body);   // a coroutine's normal form keeps its statements as written
		for (size_t i = 0; i < sites.size(); ++i) { yield_numbers_.emplace(sites[i].yield, static_cast<uint32_t>(i)); }
	}
	callable_body_ = body.get();
	callable_.parameters = &parameters;
	for (const auto& p : parameters) {
		uint64_t id = p.symbol_id != UINT64_MAX ? p.symbol_id : symbolizer_->intern(p.name);
		callable_.declared.insert(id);
		if (p.slot_index != SIZE_MAX && (p.is_reference || p.ref_escaping)) { callable_.escaping.insert(static_cast<uint32_t>(p.slot_index)); }
		if (p.slot_index != SIZE_MAX && !p.is_reference && primitive_declared_type(p.type.get())) { callable_.primitive_slots.insert(static_cast<uint32_t>(p.slot_index)); }
		if (p.slot_index != SIZE_MAX && !p.is_reference) {
			callable_.slot_types[static_cast<uint32_t>(p.slot_index)] = p.type.get();
			if (!p.type || p.type->may_own_instance()) { callable_.parameter_slots.insert(static_cast<uint32_t>(p.slot_index)); }
		}
		if (p.is_reference && p.slot_index != SIZE_MAX) { chunk_->reference_slots.push_back(static_cast<uint32_t>(p.slot_index)); }   // its load dereferences the caller's binding, possibly through a getter
		if (p.is_reference && p.slot_index != SIZE_MAX) { callable_.reference_parameter_slots.insert(static_cast<uint32_t>(p.slot_index)); }
		if (const type_info* declared = p.slot_index != SIZE_MAX ? detail::parameter_declared_ref(p) : nullptr) { note_slot_declared_ref(p.slot_index, declared); }
		note_level_slot(p.slot_index, p.type.get());
		if (!p.binds_capture) { note_debug_local(p.slot_index, p.name); }
	}
	{
		body_walker walker = lent_locals_walker();
		walker.on_declared = [this](uint64_t id) { callable_.declared.insert(id); };
		walker.stmt(body);
	}

	// Default arguments compile as standalone expression chunks evaluated at call time
	chunk_->param_default_chunks.resize(parameters.size());
	for (size_t i = 0; i < parameters.size(); ++i) {
		if (parameters[i].default_value) {
			auto saved_chunk = chunk_;
			auto saved_stmt = current_stmt_;
			auto saved_release = std::exchange(release_, {});
			auto default_chunk = new_chunk();
			default_chunk->statics = chunk_->statics;
			chunk_ = default_chunk.get();
			if (!parameters[i].is_reference || !compile_storage_reference(parameters[i].default_value)) {
				compile_expression(normal_root(parameters[i].default_value));
			}
			emit(opcode::op_halt);
			finalize_chunk_rows(*default_chunk);
			chunk_ = saved_chunk;
			current_stmt_ = saved_stmt;
			release_ = std::move(saved_release);
			chunk_->holds_super_calls |= default_chunk->holds_super_calls;
			chunk_->holds_const_uses |= default_chunk->holds_const_uses;
			for (const uint64_t name : default_chunk->rests_on) { keep(name); }
			chunk_->param_default_chunks[i] = std::move(default_chunk);
		}
	}

	// a converted closure's captured names: their slots follow the parameters, bound from the closure before the body runs
	size_t capture_first = SIZE_MAX;
	size_t capture_count = 0;
	for (const auto& p : parameters) {
		if (!p.binds_capture) { continue; }
		if (capture_first == SIZE_MAX) { capture_first = p.slot_index; }
		++capture_count;
	}
	if (capture_count > 0) { emit(opcode::op_bind_captures, static_cast<uint32_t>(capture_first), static_cast<uint32_t>(capture_count)); }
	return result;
}

JAI_NOINLINE void vm_compiler::close_callable(chunk& result, const block_stmt& body) {
	emit(opcode::op_halt);
	close_debug_locals(0);
	check_probed_calls_taken(result);
	result.needs_frame_env = oracle_form() || body_needs_frame_env(result, symbolizer_->get_this_id());   // the reference mode keeps the eager per-call env
	result.shares_cells = body.shares_cells;
	if (callable_.coroutine_body && statics_.cls) { result.needs_frame_env = true; }   // its class may take a name of it while it waits, and no layout binds its frame
	if (result.shares_cells && !register_source_) { result.needs_frame_env = true; }   // a register body's exit ends its shared cells without one (note_shared_cells)
	// The lazy safe list is a strict subset of the sticky list, so env-free bodies qualify
	result.method_env_reusable = !oracle_form() && (!result.needs_frame_env || method_body_env_reusable(result));
	// Register-file temps live above local_count: raise it to the watermark so the
	// window null-fill (and fiber set_local growth) covers every temp slot
	place_kept_slots(result);
	if (temp_high_ > result.local_count) {
		result.local_count = temp_high_;
	}
	const auto value_slot = [this](uint32_t slot, const type_info* type) {
		return type ? type->base_type == script_value_type::jai_object_type && !type->is_enum : !callable_.class_value_free_autos.count(slot);
	};
	for (const auto& [slot, type] : callable_.slot_types) {
		if (slot < result.first_temp_slot && value_slot(slot, type)) { result.value_local_slots = true; break; }
	}
	result.value_slot_list.clear();
	if (result.value_local_slots) {
		for (uint32_t s = static_cast<uint32_t>(result.first_temp_slot); s-- > 0;) {
			const auto declared = callable_.slot_types.find(s);
			if (value_slot(s, declared != callable_.slot_types.end() ? declared->second : nullptr)) { result.value_slot_list.push_back(s); }
		}
	}
	for (uint32_t s = 0; s < result.first_temp_slot && !result.level_holds_objects; ++s) {   // a slot no declaration noted (a loop's or a handler's variable) may hold one
		const auto noted = callable_.level_slots.find(s);
		result.level_holds_objects = noted == callable_.level_slots.end() || noted->second;
	}
	mark_value_local_kills(result);
	finalize_chunk_rows(result);
	list_counted_slots(result);
	temps_active_ = false;
	chunk_ = nullptr;
}

// a named slot declared int, float or bool that holds that kind at every point: no reference, capture or reference parameter reaches it, and
// its declaration is unique to it. The frame pins it as a scalar from its declaration on
bool vm_compiler::pinned_scalar_slot(const chunk& c, uint32_t s) const {
	if (s >= c.first_temp_slot || !callable_.primitive_slots.count(s) || callable_.escaping.count(s) || callable_.reference_parameter_slots.count(s)) { return false; }
	if (std::find(c.reference_slots.begin(), c.reference_slots.end(), s) != c.reference_slots.end()) { return false; }
	if (callable_.parameters) {
		for (const parameter& p : *callable_.parameters) { if (p.binds_capture && p.slot_index == s) { return false; } }
	}
	return true;
}

// chunk::counted_slots: every slot but a pinned scalar's, so a plain exit destroys only what may own a count
void vm_compiler::list_counted_slots(chunk& result) {
	result.counted_slots.clear();
	result.counted_slots_known = false;
	if (!callable_.active) { return; }
	for (uint32_t s = 0; s < result.local_count; ++s) {
		if (!pinned_scalar_slot(result, s)) { result.counted_slots.push_back(s); }
	}
	result.counted_slots_known = true;
}

// The kills that end a slot of chunk::value_slot_list say so in the instruction (past every
// pass that reads a kill's count): the kill handlers and the lean lane keep their code, and only these take kill_frame_slots' value arm
void vm_compiler::mark_value_local_kills(chunk& result) {
	if (!result.value_local_slots) return;
	for (size_t ip = 0; ip < result.code.size(); ++ip) {
		vm_instruction& kill = result.code[ip];
		if (kill.op != opcode::op_kill_slot) continue;
		bool named = false;
		for (const uint32_t s : result.value_slot_list) { named = named || (s <= kill.a && kill.a - s <= kill.b); }
		if (named) { kill.b |= k_kill_value_local; }
	}
}

std::shared_ptr<chunk> vm_compiler::compile_standalone_expression(const expression_ptr& expr) {
	return within_native_stack({}, 0, false, [&] { return compile_standalone_expression_code(expr); });
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::compile_standalone_expression_code(const expression_ptr& expr) {
	JAI_CENSUS_F(compile_chunk, 3);
	auto saved_chunk = chunk_;
	auto saved_stmt = current_stmt_;
	auto saved_callable = std::move(callable_);
	auto saved_loops = std::move(loops_);
	auto saved_depth = scope_depth_;
	auto saved_kills = std::move(kill_scopes_);
	auto saved_try_kills = std::move(try_kills_);
	auto saved_release = std::exchange(release_, {});
	kill_scopes_.clear();
	try_kills_.clear();

	auto result = new_chunk();
	chunk_ = result.get();
	callable_ = {};
	loops_.clear();
	scope_depth_ = 0;
	chunk_->nodes.push_back(expr);
	settle_declared_expr(expr);
	const expression_ptr normal = normal_root(expr);
	current_stmt_ = normal.get();
	compile_expression(normal);
	emit(opcode::op_halt);
	finalize_chunk_rows(*result);

	chunk_ = saved_chunk;
	current_stmt_ = saved_stmt;
	callable_ = std::move(saved_callable);
	loops_ = std::move(saved_loops);
	scope_depth_ = saved_depth;
	kill_scopes_ = std::move(saved_kills);
	try_kills_ = std::move(saved_try_kills);
	release_ = std::move(saved_release);
	return result;
}

std::shared_ptr<chunk> vm_compiler::compile_level_initializers(std::string_view name, const std::vector<std::pair<uint64_t, expression_ptr>>& initializers) {
	return within_native_stack(name, 0, true, [&] { return compile_level_initializers_code(name, initializers); });
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::compile_level_initializers_code(std::string_view name, const std::vector<std::pair<uint64_t, expression_ptr>>& initializers) {
	JAI_CENSUS_F(compile_chunk, 2);
	auto result = new_chunk();
	chunk_ = result.get();
	chunk_->function_name = std::string(name);
	chunk_->is_function_body = true;
	chunk_->level_initializers = true;
	loops_.clear();
	scope_depth_ = 0;
	current_stmt_ = nullptr;
	temps_active_ = true;
	temp_next_ = 0;
	temp_high_ = 0;
	temp_symbol_index_ = k_invalid_u32;
	release_ = {};
	release_.framed = true;
	callable_ = {};
	callable_.active = true;
	callable_body_ = nullptr;
	for (const auto& [field_id, written] : initializers) {
		chunk_->nodes.push_back(written);
		settle_declared_expr(written);
		const expression_ptr initializer = normal_root(written);
		current_stmt_ = initializer.get();
		compile_expression(initializer);
		chunk_->field_inits.emplace_back(field_id, initializer.get());
		emit(opcode::op_field_init, static_cast<uint32_t>(chunk_->field_inits.size() - 1));
		release_kept();
	}
	emit(opcode::op_halt);
	finalize_chunk_rows(*result);
	result->needs_frame_env = oracle_form() || body_needs_frame_env(*result, symbolizer_->get_this_id());
	result->method_env_reusable = !oracle_form() && (!result->needs_frame_env || method_body_env_reusable(*result));
	if (temp_high_ > result->local_count) { result->local_count = temp_high_; }
	temps_active_ = false;
	current_stmt_ = nullptr;
	chunk_ = nullptr;
	return result;
}

// Each step's arguments evaluate in the constructor's frame, taken as a call's are, and its op constructs the class (a base's
// constructor frame answering as the base); the level's own fields follow, each value stored into this's field
JAI_NOINLINE void vm_compiler::compile_constructor_prologue(const constructor_prologue& prologue) {
	name_slots_ = &prologue.name_slots;
	body_walker lent = lent_locals_walker();
	lent.on_identifier = [&](identifier_expr* name) {   // the parser leaves them unbound: what binds or judges a place at run time reads the slot in the tree
		const auto parameter = name->binding.global_qualified ? prologue.name_slots.end() : prologue.name_slots.find(name->symbol_id);
		if (parameter != prologue.name_slots.end()) { name->binding.slot_index = parameter->second; }
	};
	for (const constructor_initializer* init : prologue.initializers) {
		if (!init) { continue; }
		for (const auto& argument : init->arguments) { lend(argument.get()); lent.expr(argument); }
	}
	for (const auto& field : prologue.fields) { if (field.listed) { lent.expr(field.value); } }
	chunk_->constructor_origin = prologue.origin.get();
	current_stmt_ = prologue.origin.get();   // the frame stands at the constructor from its entry, while its parameters bind too
	if (prologue.evaluates) { emit(opcode::op_ctor_scope); }
	const uint32_t first_step = static_cast<uint32_t>(chunk_->ctor_steps.size());
	for (const auto& step : prologue.steps) { chunk_->ctor_steps.push_back(step); }
	for (size_t i = 0; i < prologue.steps.size(); ++i) {
		const uint32_t step = first_step + static_cast<uint32_t>(i);
		const constructor_initializer* init = prologue.initializers[i];
		uint32_t site_index = k_invalid_u32;
		const uint32_t argc = init ? static_cast<uint32_t>(init->arguments.size()) : 0;
		if (argc == 0 && prologue.origin) {
			current_stmt_ = prologue.origin.get();
			chunk_->nodes.push_back(prologue.origin);
		}
		if (init && !init->arguments.empty()) {
			std::vector<uint8_t> captures;
			detail::transient_read_marker::stamp_arg_captures(init->arguments, captures);
			site_lease site(pending_sites_);
			site->construction_arguments = &init->arguments;
			if (const auto* made = prologue.steps[i].target; made && !made->is_script_class()) { site->new_symbol = symbolizer_->intern(made->get_name()); }
			const uint32_t args_begin = static_cast<uint32_t>(chunk_->code.size());
			for (size_t k = 0; k < init->arguments.size(); ++k) {
				settle_declared_expr(init->arguments[k]);
				const expression_ptr arg = normal_root(init->arguments[k]);
				current_stmt_ = arg.get();
				chunk_->nodes.push_back(arg);
				record_argument_source(*site, arg, init->arguments.size());
				compile_expression(arg);
				emit_arg_capture(captures, k, arg, step, capture_form_ctor);
			}
			chunk_->call_arg_zones.emplace_back(args_begin, static_cast<uint32_t>(chunk_->code.size()));
			chunk_->call_sites.push_back(std::move(*site));
			site_index = static_cast<uint32_t>(chunk_->call_sites.size() - 1);
		}
		emit(prologue.delegation ? opcode::op_ctor_delegate : opcode::op_ctor_base, step, argc, site_index);
		emit(opcode::op_pop);
		emit(opcode::op_ctor_done, step);
		release_kept();
	}
	if (!prologue.delegation) {
		const auto native = [&](uint32_t first, std::vector<std::pair<uint64_t, expression_ptr>> initializers) {
			chunk::ctor_step own;
			own.level = prologue.level;
			own.target = prologue.level;
			own.index = first;
			own.initializers = std::move(initializers);
			own.definitions = prologue.definitions;
			chunk_->ctor_steps.push_back(std::move(own));
			emit(opcode::op_ctor_literals, static_cast<uint32_t>(chunk_->ctor_steps.size() - 1));
		};
		if (prologue.literal_fields) { native(0, {}); }
		static const std::unordered_map<uint64_t, uint32_t> no_parameters;
		for (size_t i = 0; i < prologue.fields.size(); ++i) {
			const auto& field = prologue.fields[i];
			if (field.own != k_invalid_u32) {
				std::vector<std::pair<uint64_t, expression_ptr>> run{{field.field_id, field.value}};
				while (i + 1 < prologue.fields.size() && prologue.fields[i + 1].own == field.own + run.size()) { ++i; run.emplace_back(prologue.fields[i].field_id, prologue.fields[i].value); }
				native(field.own, std::move(run));
				continue;
			}
			// C++ [class.mem]: a field's own initializer resolves in the class, never the constructor's parameters; a member initializer reads them
			name_slots_ = field.listed ? &prologue.name_slots : &no_parameters;
			settle_declared_expr(field.value);
			const expression_ptr value = normal_root(field.value);
			current_stmt_ = value.get();
			chunk_->nodes.push_back(field.value);
			compile_expression(value);
			chunk_->field_inits.emplace_back(field.field_id, value.get());
			emit(opcode::op_field_init, static_cast<uint32_t>(chunk_->field_inits.size() - 1));
			release_kept();
		}
	}
	current_stmt_ = nullptr;
	name_slots_ = nullptr;
}

std::shared_ptr<chunk> vm_compiler::compile_standalone_declaration(const declaration_ptr& decl) {
	return within_native_stack({}, 0, false, [&] { return compile_standalone_declaration_code(decl); });
}

JAI_NOINLINE std::shared_ptr<chunk> vm_compiler::compile_standalone_declaration_code(const declaration_ptr& decl) {
	JAI_CENSUS_F(compile_chunk, 4);
	auto saved_chunk = chunk_;
	auto saved_stmt = current_stmt_;
	auto saved_callable = std::move(callable_);
	auto saved_loops = std::move(loops_);
	auto saved_depth = scope_depth_;
	auto saved_kills = std::move(kill_scopes_);
	auto saved_try_kills = std::move(try_kills_);
	auto saved_release = std::exchange(release_, {});
	kill_scopes_.clear();
	try_kills_.clear();

	auto result = new_chunk();
	chunk_ = result.get();
	normal_state state;
	const normal_scope scope(normal_, &state);
	callable_ = {};
	loops_.clear();
	scope_depth_ = 0;
	chunk_->nodes.push_back(decl);
	settle_declared(decl, nullptr);
	const declaration_ptr normal = normal_root(decl);
	current_stmt_ = normal.get();
	compile_declaration(normal, false);
	emit(opcode::op_halt);
	finalize_chunk_rows(*result);

	chunk_ = saved_chunk;
	current_stmt_ = saved_stmt;
	callable_ = std::move(saved_callable);
	loops_ = std::move(saved_loops);
	scope_depth_ = saved_depth;
	kill_scopes_ = std::move(saved_kills);
	try_kills_ = std::move(saved_try_kills);
	release_ = std::move(saved_release);
	return result;
}

void vm_compiler::compile_declaration(const declaration_ptr& decl, bool top_level) {
	stack_.guard(decl->location);
	flush_kills();
	const size_t start = chunk_->code.size();
	const size_t temps = temp_next_;
	const auto outer = std::pair(release_.stmt_ip, release_.kept);
	release_.stmt_ip = start;
	if (normal_ && !normal_->stops.empty()) { open_dropped_stops(decl.get(), start); }
	compile_declaration_code(decl, top_level);
	if (decl->get_type() != node_type::statement_decl) { release_temps(start, temps); }   // a statement releases its own
	std::tie(release_.stmt_ip, release_.kept) = outer;
	note_debug_span(decl.get(), start);
	if (normal_ && !normal_->stops.empty()) { close_dropped_stops(decl.get()); }
	note_debug_locals(decl.get());
}

void vm_compiler::note_debug_span(const ast_node* node, size_t start) {
	const size_t end = chunk_->code.size();
	if (end > start && debug::controller::stops_at(node) && (chunk_->debug_spans.empty() || chunk_->debug_spans.back().node != node)) {   // a statement compiled as a declaration records once
		chunk_->debug_spans.push_back({ static_cast<uint32_t>(start), static_cast<uint32_t>(end), node, 0 });
	}
}

// the normal form is written ahead of emission unless the reference mode or the engine's switch asks for the program as written
bool vm_compiler::normalizing() const {
	const engine* e = engine_ ? engine_ : stamp_engine_;
	return e ? !e->vm_reference_mode() && detail::engine_access::normalize(*e) : false;
}

normal_form::rules vm_compiler::normal_rules() {
	normal_form::rules result;
	result.eng = const_cast<engine*>(engine_);
	result.operators = const_cast<engine*>(engine_ ? engine_ : stamp_engine_);
	result.folds = normalizing();
	result.builtins = builtins_;
	result.symbolizer = symbolizer_;
	result.stack = &stack_;
	result.stops = normal_ ? &normal_->stops : nullptr;
	return result;
}

template <class Root>
Root vm_compiler::walked(const Root& root) {
	detail::load_phase_scope reporting(engine_ ? detail::engine_access::load_report_collector(*engine_) : nullptr, load_phase::normalize);
	const normal_form::rules rules = normal_rules();
	Root result = normal_form::walk(root, rules);
#ifndef NDEBUG
	if (!rules.cut_short && normal_form::walk(result, normal_rules()) != result) {   // the form is a fixed point: a second walk changes nothing
		std::fprintf(stderr, "jaiscript: the normal form of the root at %s is not a fixed point\n", root->location.to_string().c_str());
		std::abort();
	}
#endif
	return result;
}

// a root this chunk compiles, in normal form while the compile writes it; the chunk keeps it
template <class Root>
Root vm_compiler::normal_root(const Root& root) {
	Root result = root ? walked(root) : root;
	if (result) { chunk_->normal_form.push_back({root, result != root ? std::shared_ptr<const ast_node>(result) : nullptr}); }
	return result;
}

// a statement the normal form dropped stops where the statements that took its place begin, enclosing them, as the program it was
// written in does
void vm_compiler::open_dropped_stops(const ast_node* node, size_t start) {
	for (normal_form::dropped_stop& s : normal_->stops) {
		if (s.first == node) { s.start = start; }
	}
}

void vm_compiler::close_dropped_stops(const ast_node* node) {
	for (const normal_form::dropped_stop& s : normal_->stops) {
		if (s.last != node) continue;
		if (chunk_->code.size() == s.start) { emit(opcode::op_jump, static_cast<uint32_t>(s.start + 1)); }
		note_debug_span(s.dropped.get(), s.start);
		chunk_->dropped.push_back(s.dropped);
	}
}

// `var&`: a reference no check judges at its bind, and a store through it follows the referent
type_info_ptr vm_compiler::any_reference_type() {
	for (auto& t : chunk_->owned_types) { if (t->base_type == script_value_type::jai_reference_type) return type_info_ptr(t.get()); }
	chunk_->owned_types.push_back(std::make_unique<type_info>(script_value_type::jai_any_type, std::string_view("var")));
	const type_info_ptr any(chunk_->owned_types.back().get());
	auto ref = std::make_unique<type_info>(script_value_type::jai_reference_type, std::string_view("var&"));
	ref->type_params.push_back(any);
	ref->id = symbolizer_->intern(ref->canonical_name());
	chunk_->owned_types.push_back(std::move(ref));
	return type_info_ptr(chunk_->owned_types.back().get());
}

// a name no source spells for the compiler temp at `slot`, declared for the callable
std::shared_ptr<identifier_expr> vm_compiler::temp_name(const source_location& loc, uint32_t slot) {
	if (temp_name_id_ == 0) { temp_name_id_ = symbolizer_->intern("\x01val"); }
	callable_.declared.insert(temp_name_id_);
	auto result = std::make_shared<identifier_expr>(loc, std::string_view("\x01val"), temp_name_id_);
	result->binding.slot_index = slot;
	callable_.slot_types.erase(slot);
	callable_.auto_types.erase(slot);
	chunk_->nodes.push_back(result);
	return result;
}

std::shared_ptr<identifier_expr> vm_compiler::fresh_temp(const source_location& loc) {
	const auto slot = static_cast<uint32_t>(temp_next_++);
	if (temp_next_ > temp_high_) { temp_high_ = temp_next_; }
	return temp_name(loc, slot);
}

// A class's own op= over the field leaves nothing to store: no class has a getter of its name, the class and those derived from it keep it a plain
// field, or its getter gives a T& or a handle. What a getter gives by value, its setter takes after the operator (exec_member_compound)
bool vm_compiler::writes_in_place(const member_expr& field) const {
	const uint64_t getter = detail::declared_names::member(symbolizer_->get_getter_id_with_view(field.member_id).first);
	if (!detail::engine_access::declared_names(*engine_).script_declares(getter)) {
		(void)keeps({getter});   // one declared later drops the code
		return true;
	}
	if (const auto proven = field.proven_getter.lock()) { return detail::returns_a_place(proven->return_type.get()); }
	std::shared_ptr<class_definition> held;
	const type_info* declared = nullptr;
	const class_definition* const cls = class_of(field.object.get(), held);
	return cls && plain_field(*cls, field.member_id, declared);
}

// `T op= v;` whose operator the checker proved (assignment_expr::proven_operator) is a call of it: the value first, what names the target once (an
// element as a reference to it, the object of a field in a temp), then the class's own op= over both, or `T = T op v`. The call's site keeps
// the compound's general form for an object its row does not answer for (class_compound)
JAI_NOINLINE bool vm_compiler::compile_class_compound(const std::shared_ptr<assignment_expr>& a) {
	const auto fn = a->proven_operator.lock();
	if (!fn || detail::placed_operand(a->value.get()) || !engine_ || oracle_form() || !temps_active_ || !chunk_->is_function_body || !callable_.active || callable_.coroutine_body) { return false; }
	const auto* field = a->target->get_type() == node_type::member_expr ? static_cast<const member_expr*>(a->target.get()) : nullptr;
	if (field && (field->is_static || field->null_safe || !field->object)) { return false; }
	const expression_ptr place = field ? field->object : a->target;
	const node_type kind = place->get_type();
	const bool element = kind == node_type::binary_expr && static_cast<const binary_expr*>(place.get())->op.type == token_type::left_bracket &&
	                     static_cast<const binary_expr*>(place.get())->subscript_container;
	if (!element && kind != node_type::identifier_expr && !(field && (kind == node_type::this_expr || kind == node_type::member_expr))) { return false; }
	const expression* const written = a->target.get();
	if (through_a_getters_value(written) || names_into_a_temporary(written) || detail::chain_cast(written)) { return false; }   // the general store judges and holds the value it is over
	if (a->operator_settled) {
		binary_expr operation(a->location, a->target, a->op, a->value);
		operation.proven_operator = a->proven_operator;
		if (!operator_taken(operation)) { return false; }
	}
	const bool own = fn->name.ends_with('=');
	if (field && own && !writes_in_place(*field)) { return false; }
	using marker = detail::transient_read_marker;
	expression_ptr value = a->value;
	const bool in_order = value->get_type() == node_type::identifier_expr || kind == node_type::this_expr || (!field && !element);   // one side alone may raise
	const bool placed = detail::operand_is_argument(const_cast<engine&>(*engine_), *a);
	const bool ahead = value->get_type() != node_type::literal_expr && !(placed && value->get_type() == node_type::identifier_expr) &&   // a name's place is bound at the call
	                   !(in_order && marker::callout_free<true>(value.get()) && marker::callout_free<true>(place.get()));
	const stored_scope stored{*this, a};
	const source_location& at = a->location;
	const size_t mark = temp_next_, start = chunk_->code.size();
	const auto land = [&](const expression_ptr& e) {
		auto result = fresh_temp(at);
		result->stands_for = e.get();
		emit(opcode::op_call_temp, static_cast<uint32_t>(result->binding.slot_index));
		note_landing(e.get());
		return result;
	};

	if (ahead) {
		if (placed) { value = detail::class_operand(const_cast<engine&>(*engine_), value); }
		compile_expression(value);
		if (!placed) { deref_ahead_of(value.get(), a->target.get()); }
		const auto held = land(value);
		held->stands_for = a->value.get();
		value = held;
		if (placed || !fn->parameters[0].is_reference) {   // handed over, as a call's argument is
			value = std::make_shared<call_expr>(at, held, std::vector<expression_ptr>{});
			handle_results_[static_cast<const call_expr*>(value.get())] = static_cast<uint32_t>(held->binding.slot_index);
		}
	}

	expression_ptr target = place;
	if (element) {
		const size_t next = temp_next_;
		temp_next_ = callable_.compound_element != SIZE_MAX && callable_.compound_element >= next ? callable_.compound_element : std::max(next, temp_high_);
		const auto held = fresh_temp(at);
		held->stands_for = place.get();
		held->binding.reference_declaration = true;
		callable_.compound_element = held->binding.slot_index;
		const auto bound = std::make_shared<variable_decl>(at, any_reference_type(), held->name, held->symbol_id, place);
		bound->slot_index = held->binding.slot_index;
		compile_variable_decl_value(bound);
		target = held;
	} else if (field && kind != node_type::this_expr) {
		auto* name = kind == node_type::identifier_expr ? static_cast<identifier_expr*>(place.get()) : nullptr;
		const uint32_t slot = name ? identifier_slot_operand(name) : k_invalid_u32;
		if (slot == k_invalid_u32 || !(name->binding.reference_declaration || callable_.reference_parameter_slots.count(slot) || unlent_local(name))) {
			compile_expression(place);
			target = land(place);
		}
	}
	const auto* holder = target->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(target.get()) : nullptr;
	auto compound = std::make_shared<class_compound>();
	uint32_t how = compound_kind_for(a->op.type) | compound_flag_no_result;
	const uint32_t slot = holder ? identifier_slot_operand(const_cast<identifier_expr*>(holder)) : k_invalid_u32;
	if (field) {
		compound->object = holder ? vm_instruction{opcode::op_load, slot, add_symbol(holder->symbol_id)} : vm_instruction{opcode::op_this};
		auto member = std::make_shared<member_expr>(*field);
		member->object = target;
		target = member;
		compound->general = vm_instruction{opcode::op_member_compound, add_node(target), 0, how};
	} else {
		how |= (holder->binding.global_qualified ? compound_flag_global_only : 0u) | (holder->binding.reference_declaration ? compound_flag_ref_alias : 0u);
		compound->general = vm_instruction{opcode::op_compound_store, add_symbol(holder->symbol_id), slot, how};
	}

	token op = a->op;
	op.type = compound_kind_token(how);
	const auto operation = std::make_shared<binary_expr>(at, target, op, value);
	operation->proven_operator = a->proven_operator;
	operation->operator_settled = a->operator_settled;
	settled_compound_ = operation.get();
	if (own) {
		add_node(operation);
		compile_class_operator(operation);
	} else {
		op.type = token_type::equal;
		const auto store = std::make_shared<assignment_expr>(at, target, op, operation);
		add_node(store);
		compile_dropped(store);
	}
	size_t call = chunk_->code.size() - 1;
	while (call > start && chunk_->code[call].op != opcode::op_class_operator) { --call; }
	if (chunk_->code[call].op != opcode::op_class_operator) { unreachable_construct("a class compound that calls no operator"); }
	if (!own) {
		compound->skip = static_cast<uint32_t>(chunk_->code.size() - 1 - call);
		compound->result = fn->return_type->type_name;
	}
	chunk_->call_sites[chunk_->code[call].b].compound = std::move(compound);
	chunk_->call_sites[chunk_->code[call].b].operand_asked = own;
	if (own) { emit(opcode::op_pop); }
	free_temps(mark);
	return true;
}

void vm_compiler::drop_debug_span(const ast_node* node) {
	if (!chunk_->debug_spans.empty() && chunk_->debug_spans.back().node == node) { chunk_->debug_spans.pop_back(); }
}

// a source name in one of the callable's own slots, live from here to its scope's close
void vm_compiler::note_debug_local(size_t slot, std::string_view name) {
	if (!callable_.active || slot == SIZE_MAX || slot >= chunk_->first_temp_slot || name.empty() || name[0] == '\x01') { return; }
	chunk_->debug_locals.push_back({ static_cast<uint32_t>(slot), static_cast<uint32_t>(chunk_->code.size()), UINT32_MAX, symbolizer_->intern(name) });
}

void vm_compiler::note_debug_locals(const statement* decl) {
	if (decl->get_type() == node_type::variable_decl) {
		const auto* v = static_cast<const variable_decl*>(decl);
		note_debug_local(v->slot_index, v->name);
	} else if (decl->get_type() == node_type::destructuring_decl) {
		const auto* d = static_cast<const destructuring_decl*>(decl);
		for (size_t i = 0; i < d->names.size() && i < d->slot_indices.size(); ++i) { note_debug_local(d->slot_indices[i], d->names[i].first); }
	}
}

void vm_compiler::close_debug_locals(size_t mark) {
	for (size_t i = mark; i < chunk_->debug_locals.size(); ++i) {
		if (chunk_->debug_locals[i].end_ip == UINT32_MAX) { chunk_->debug_locals[i].end_ip = static_cast<uint32_t>(chunk_->code.size()); }
	}
}

void vm_compiler::compile_dropped(const expression_ptr& e) {
	if (compile_no_result_expression(e)) return;
	compile_expression(e, true);
	emit(opcode::op_pop);
}

// A literal initializing a declaration of array<E> (E named, not var) builds the declared representation (exec_array's typed rows),
// the identity the declaration's conversion then finds
void vm_compiler::type_array_literal(type_info* declared) {
	if (!declared || declared->base_type != script_value_type::jai_array_type || chunk_->code.empty()) return;
	const type_info_ptr element = declared->element_type();
	if (!element || element->base_type == script_value_type::jai_any_type) return;
	vm_instruction& last = chunk_->code.back();
	if (last.op != opcode::op_array || (last.a & k_array_literal_typed)) return;
	chunk_->array_literal_rows.push_back(chunk::array_literal_row{last.c, declared});
	last.a |= k_array_literal_typed;
	last.c = static_cast<uint32_t>(chunk_->array_literal_rows.size() - 1);
}

void vm_compiler::compile_declaration_code(const declaration_ptr& decl, bool top_level) {
	current_stmt_ = decl.get();
	if (decl->get_type() == node_type::variable_decl) { emit_const_guard(decl); }
	switch (decl->get_type()) {
	case node_type::variable_decl:
		compile_variable_decl(std::static_pointer_cast<variable_decl>(decl));
		return;
	case node_type::function_decl:
		compile_function_decl(std::static_pointer_cast<function_decl>(decl));
		return;
	case node_type::expression_decl: {
		auto* ed = static_cast<expression_decl*>(decl.get());
		const bool implicit = top_level && ed->implicit_return;
		if (!implicit) { compile_dropped(ed->expression); return; }
		compile_expression(ed->expression, false);
		emit(opcode::op_implicit_return);
		return;
	}
	case node_type::statement_decl:
		compile_statement(static_cast<statement_decl*>(decl.get())->statement);
		return;
	case node_type::destructuring_decl:
		compile_destructuring(static_cast<destructuring_decl*>(decl.get()));
		return;
	case node_type::class_decl:
		emit(opcode::op_class_decl, add_node(decl));
		return;
	case node_type::namespace_decl:
		emit(opcode::op_namespace_decl, add_node(decl));
		return;
	case node_type::enum_decl:
		emit(opcode::op_enum_decl, add_node(decl));
		return;
	case node_type::extern_decl:
		emit(opcode::op_extern_decl, add_node(decl));
		return;
	case node_type::generic_decl:            // a generic class's declaration runs its marker: the linker's word that the generic is
		// declared, by a class declaration's path (KEEP BYTE-PARALLEL with the interpreter's dispatch_decl)
		if (const auto marker = detail::generic_marker(*static_cast<generic_decl*>(decl.get()), *symbolizer_)) { emit(opcode::op_class_decl, add_node(marker)); }
		return;
	case node_type::generic_instance_decl:   // a request runs nothing: the instance's declarations follow it
		return;
	case node_type::include_decl:
		compile_include_declaration(decl);
		return;
	case node_type::import_decl:
		compile_import_declaration(decl);
		return;
	default:
		compile_statement(std::static_pointer_cast<statement>(decl));
		return;
	}
}

JAI_NOINLINE void vm_compiler::compile_destructuring(const destructuring_decl* dd) {
	compile_expression(dd->initializer);
	destructure_proto proto;
	for (size_t i = 0; i < dd->names.size(); ++i) {
		size_t slot = i < dd->slot_indices.size() ? dd->slot_indices[i] : SIZE_MAX;
		if (slot != SIZE_MAX && symbol_is_env_only(dd->names[i].second)) {
			slot = SIZE_MAX;
		}
		proto.names.emplace_back(dd->names[i].second, slot);
	}
	proto.declares_vars = dd->declares_vars();
	chunk_->destructure_protos.push_back(std::move(proto));
	emit(opcode::op_destructure, static_cast<uint32_t>(chunk_->destructure_protos.size() - 1));
}

JAI_NOINLINE void vm_compiler::compile_include_declaration(const declaration_ptr& decl) {
	const auto* inc = static_cast<const include_decl*>(decl.get());
	uint32_t path_msg = k_invalid_u32;
	uint32_t is_expr = 0;
	if (inc->path_expr) {
		compile_expression(inc->path_expr);
		is_expr = 1;
	} else {
		path_msg = add_message(inc->path);
	}
	emit(opcode::op_include, path_msg, is_expr, inc->around.empty() ? 0 : add_node(decl) + 1);
	emit(opcode::op_pop);
}

JAI_NOINLINE void vm_compiler::compile_import_declaration(const declaration_ptr& decl) {
	auto* imp = static_cast<import_decl*>(decl.get());
	uint32_t exprs = 0;
	if (imp->path_expr) {
		compile_expression(imp->path_expr);
		exprs = 1;
	}
	emit(opcode::op_import, add_node(decl), exprs, 0);   // a statement: pushes nothing
}

void vm_compiler::compile_statement(const statement_ptr& stmt) {
	if (!stmt) return;
	stack_.guard(stmt->location);
	flush_kills();
	const size_t start = chunk_->code.size();
	const size_t temps = temp_next_;
	const auto outer = std::pair(release_.stmt_ip, release_.kept);
	release_.stmt_ip = start;
	if (normal_ && !normal_->stops.empty()) { open_dropped_stops(stmt.get(), start); }
	const node_type kind = stmt->get_type();
	compile_statement_code(stmt);
	if (kind == node_type::return_stmt || kind == node_type::break_stmt || kind == node_type::continue_stmt) { release_.pending.clear(); }   // the frame's or the enclosing construct's end releases them
	else { release_temps(start, temps); }
	std::tie(release_.stmt_ip, release_.kept) = outer;
	note_debug_span(stmt.get(), start);
	if (normal_ && !normal_->stops.empty()) { close_dropped_stops(stmt.get()); }
}

void vm_compiler::compile_statement_code(const statement_ptr& stmt) {
	current_stmt_ = stmt.get();
	if (stmt->get_type() == node_type::return_stmt || stmt->get_type() == node_type::range_for_stmt) { emit_const_guard(stmt); }
	switch (stmt->get_type()) {
	case node_type::expression_stmt: {
		const auto& e = static_cast<expression_stmt*>(stmt.get())->expression;
		compile_dropped(e);
		return;
	}
	case node_type::block_stmt:
		compile_block(static_cast<block_stmt*>(stmt.get()));
		return;
	case node_type::if_stmt:
		compile_if(static_cast<if_stmt*>(stmt.get()));
		return;
	case node_type::while_stmt:
		compile_while(static_cast<while_stmt*>(stmt.get()));
		return;
	case node_type::for_stmt:
		compile_for(static_cast<for_stmt*>(stmt.get()));
		return;
	case node_type::return_stmt:
		compile_return(stmt);
		return;
	case node_type::break_stmt:
		compile_break();
		return;
	case node_type::continue_stmt:
		compile_continue();
		return;
	case node_type::try_stmt:
		compile_try(static_cast<try_stmt*>(stmt.get()), stmt);
		return;
	case node_type::switch_stmt:
		compile_switch(static_cast<switch_stmt*>(stmt.get()));
		return;
	case node_type::range_for_stmt:
		compile_range_for(stmt);
		return;
	case node_type::parallel_for_stmt: {
		// Container onto the stack in the enclosing scope; the exec case hands the
		// popped value plus the pinned statement node to detail::run_parallel_for
		// (the body never compiles into THIS chunk - workers compile their own copies)
		auto* pf = static_cast<parallel_for_stmt*>(stmt.get());
		for (const auto& loop : pf->const_loops) { if (loop) { emit_const_guard(loop); } }
		compile_expression(pf->container);
		for (const auto& extra : pf->extra_containers) { compile_expression(extra); }   // zip: left to right
		emit(opcode::op_parallel_for, add_node(stmt), static_cast<uint32_t>(pf->arity()));
		return;
	}
	case node_type::fallthrough_stmt:
		// Sets the runtime fallthrough flag: the [value, ft] pair of the innermost
		// switch sits on top of the value stack at every statement boundary
		emit(opcode::op_pop);
		emit(opcode::op_true);
		return;
	case node_type::case_stmt:
	case node_type::default_stmt:
		unreachable_construct("a case label outside a switch");
	default:
		if (auto decl = std::dynamic_pointer_cast<declaration>(stmt)) {
			compile_declaration(decl, false);
			return;
		}
		unreachable_construct("this statement");
	}
}

JAI_NOINLINE void vm_compiler::compile_return(const statement_ptr& stmt) {
	auto* rs = static_cast<return_stmt*>(stmt.get());
	bool clean_exit = true;
	for (const auto& region : loops_) {
		if (region.kind == region_kind::try_block || region.kind == region_kind::catch_block) {
			clean_exit = false;
			break;
		}
	}
	if (rs->value) {
		if (rs->binds_reference && compile_storage_reference(rs->value)) {
		} else {
			// Calls that already yield a reference pass through; anything else
			// rejects in the ref-return conversion (return site / completion door)
			if (register_source_ && clean_exit && rs->value->get_type() == node_type::call_expr &&   // the register form's source marks the call too: its body keeps the tail call's promise
			    static_cast<call_expr*>(rs->value.get())->callee->get_type() == node_type::identifier_expr) {
				pending_tail_call_ = true;
			}
			compile_expression(rs->value);
		}
	} else {
		emit(opcode::op_null);
	}
	// By-value materialization operand (detail/return_conv.hpp): ref returns and a
	// bare `return;` carry nothing; an identifier names its own-frame slot for the move
	uint32_t operand_class = detail::return_operand_unclassified;
	uint32_t own_slot = k_invalid_u32;
	if (rs->value && !rs->binds_reference) {
		operand_class = detail::classify_returned(rs->value.get(), [this](const call_expr& call) {
			return engine_ && detail::call_returns_class_value(call, const_cast<engine&>(*engine_));
		});
		if (operand_class == detail::return_operand_ident) {
			own_slot = identifier_slot_operand(static_cast<identifier_expr*>(rs->value.get()));
			if (own_slot != k_invalid_u32 && callable_.parameter_slots.count(own_slot)) { operand_class = detail::return_operand_parameter; }
		}
	}
	// The typed-return conversion runs at the site, inside this frame's try records (a catch around the return sees it); the op_return
	// after the exits lands the converted value without converting or materializing again
	emit(opcode::op_return_convert, clean_exit && release_.framed ? release_.kept : 0, operand_class, own_slot);
	if (!clean_exit) { release_kept(); }   // the full expression ends in here too, ahead of what the handlers left declare
	emit_region_exits(SIZE_MAX);
	emit(opcode::op_return, 1, return_mode_converted, detail::return_operand_unclassified);
}

JAI_NOINLINE void vm_compiler::compile_block(block_stmt* block) {
	bool needs_scope = false;
	for (const auto& decl : block->declarations) {
		if (normal_form::declares_in_current_scope(decl.get(), callable_.active)) {
			needs_scope = true;
			break;
		}
	}
	kill_scopes_.emplace_back();
	const size_t locals = chunk_->debug_locals.size();
	if (!needs_scope) {
		for (size_t i = 0; i < block->declarations.size(); ++i) {
			compile_declaration(block->declarations[i], false);
			note_kill_decl(block->declarations[i].get());
		}
		close_debug_locals(locals);
		close_kill_scope();
		return;
	}
	emit(opcode::op_scope_push);
	++scope_depth_;
	open_resume_step(chunk::resume_step::kind::scope);
	for (size_t i = 0; i < block->declarations.size(); ++i) {
		compile_declaration(block->declarations[i], false);
		note_kill_decl(block->declarations[i].get());
	}
	close_resume_step();
	close_debug_locals(locals);
	close_kill_scope();
	--scope_depth_;
	emit(opcode::op_scope_pop);
}

void vm_compiler::push_region(region_kind kind) {
	loops_.push_back({});
	loops_.back().kind = kind;
	loops_.back().kill_depth = kill_scopes_.size();
}

bool vm_compiler::slot_kill_wanted(const type_info_ptr& t, size_t slot, uint64_t symbol) const {
	if (slot == SIZE_MAX || !callable_.active || callable_.declared.find(symbol) == callable_.declared.end()) { return false; }
	return !t || t->may_own_instance();
}

void vm_compiler::note_kill_slot(uint32_t slot) {
	if (kill_scopes_.empty()) { return; }
	kill_scopes_.back().push_back(slot);
	for (auto& collect : try_kills_) { collect.push_back(slot); }
}

// `const T& r = a[i]` over an array the checker proved, of T elements or with T auto or var: the reference binds the element (every element
// admits it, none is a handle whose object a class reference names), so it owns no temporary and its slot dies as a plain alias's does. So
// does a name of `const auto& [k, v]` over a predicted map, whose slot ends with the loop (compile_range_for; iter_end_pass ends it over another range)
static bool const_reference_names_element(const variable_decl& v) {
	if (v.initializer && v.initializer->get_type() == node_type::member_expr) { return static_cast<const member_expr*>(v.initializer.get())->names_map_entry; }
	if (!v.initializer || v.initializer->get_type() != node_type::binary_expr) { return false; }
	const auto* sub = static_cast<const binary_expr*>(v.initializer.get());
	const type_info* container = sub->op.type == token_type::left_bracket ? sub->subscript_container : nullptr;
	const type_info* element = container && container->is_array() ? container->element_type().get() : nullptr;
	const type_info* referent = v.type->element_type().get();
	if (element && referent && element->base_type == script_value_type::jai_shared_ptr_type && referent->base_type == script_value_type::jai_object_type) { return true; }   // the object of a handle the array keeps: the view counts nothing
	return element && (detail::declared_ref_kind(referent) == 0 || element == referent || element->equals(*referent));
}

// `const T& r = make().parts[i];`: r may name a part of a temporary, which it keeps (detail::outlive_temporary)
bool vm_compiler::binds_into_temporary(const variable_decl& v) const { return v.owning_reference() && names_into_a_temporary(v.initializer.get()); }
bool vm_compiler::names_into_a_temporary(const expression* e) const {
	return detail::names_into_temporary(e, [this](const call_expr& call) {
		const auto callee = argument_taker(call);
		return callee && callee->return_type && callee->return_type->is_reference();
	});
}

static bool type_may_hold_object(const type_info* t) {
	if (t && (t->base_type == script_value_type::jai_reference_type || t->base_type == script_value_type::jai_array_type)) { return type_may_hold_object(t->element_type().get()); }
	if (t && t->base_type == script_value_type::jai_map_type) { return type_may_hold_object(t->key_type().get()) || type_may_hold_object(t->value_type().get()); }
	return !t || (t->may_own_instance() && !t->is_enum);
}

// `T& r = x` shares x's cell, and what x holds by then, until r's slot dies. A reference to a proved container's element holds nothing, one to a field
// the cell its root local stands in (script_value::pin_root_cell), and what a name without a slot names outlives the block
bool vm_compiler::reference_holds_object(const variable_decl& v) const {
	const expression* names = v.initializer.get();
	if (names && names->get_type() == node_type::member_expr) { return !static_cast<const member_expr*>(names)->is_static && stands_in_cell(names); }
	if (!names) { return false; }
	if (names->get_type() == node_type::identifier_expr) {
		const size_t slot = static_cast<const identifier_expr*>(names)->binding.slot_index;
		const auto declared = callable_.slot_types.find(static_cast<uint32_t>(slot));
		return slot != SIZE_MAX && (declared == callable_.slot_types.end() || type_may_hold_object(declared->second));
	}
	const auto* sub = names->get_type() == node_type::binary_expr ? static_cast<const binary_expr*>(names) : nullptr;
	return !(sub && sub->op.type == token_type::left_bracket && sub->subscript_container);
}

// Whether the local a field or element chain starts from may stand in a cell: a reference that holds one, or a value a reference, a capture or
// a call reaches. A reference parameter's cell is the caller's
bool vm_compiler::stands_in_cell(const expression* chain) const {
	while (chain && chain->get_type() != node_type::identifier_expr) {
		const auto* sub = chain->get_type() == node_type::binary_expr ? static_cast<const binary_expr*>(chain) : nullptr;
		chain = chain->get_type() == node_type::member_expr ? static_cast<const member_expr*>(chain)->object.get() : sub && sub->op.type == token_type::left_bracket ? sub->left.get() : nullptr;
	}
	const size_t named = chain ? static_cast<const identifier_expr*>(chain)->binding.slot_index : SIZE_MAX;
	const uint32_t slot = static_cast<uint32_t>(named);
	if (named == SIZE_MAX || callable_.reference_parameter_slots.count(slot)) { return false; }
	return callable_.holding_references.count(slot) || (!callable_.reference_declarations.count(slot) && (callable_.escaping.count(slot) || callable_.lent.count(slot)));
}

bool vm_compiler::note_reference(const variable_decl& v) {
	const bool result = v.owning_reference() ? binds_into_temporary(v) || !const_reference_names_element(v) : v.type && v.type->is_reference() && reference_holds_object(v);
	if (result) { callable_.holding_references.insert(static_cast<uint32_t>(v.slot_index)); }
	else { callable_.holding_references.erase(static_cast<uint32_t>(v.slot_index)); }
	return result;
}

void vm_compiler::note_kill_decl(const statement* decl) {
	if (decl && decl->get_type() == node_type::destructuring_decl) {   // each name is a local of the block (KEEP BYTE-PARALLEL with interpreter::kill_scope_slot)
		const auto* d = static_cast<const destructuring_decl*>(decl);
		for (size_t i = 0; i < d->names.size() && i < d->slot_indices.size(); ++i) {
			if (slot_kill_wanted(type_info_ptr{}, d->slot_indices[i], d->names[i].second)) { note_kill_slot(static_cast<uint32_t>(d->slot_indices[i])); }
		}
		return;
	}
	if (!decl || decl->get_type() != node_type::variable_decl) { return; }
	const auto* v = static_cast<const variable_decl*>(decl);
	if (!v->name.empty() && v->name[0] == '\x01') { return; }   // a compiler temp's
	const bool holds = note_reference(*v);
	if (v->is_static || v->name_id == UINT64_MAX || !slot_kill_wanted(holds ? nullptr : v->type, v->slot_index, v->name_id)) { return; }
	note_kill_slot(static_cast<uint32_t>(v->slot_index));
}

void vm_compiler::close_kill_scope() {
	kill_slots({kill_scopes_.back().rbegin(), kill_scopes_.back().rend()});
	kill_scopes_.pop_back();
}

void vm_compiler::emit_kills_to(size_t depth, size_t from) {
	std::vector<uint32_t> slots;
	for (size_t scope = std::min(from, kill_scopes_.size()); scope-- > depth;) { slots.insert(slots.end(), kill_scopes_[scope].rbegin(), kill_scopes_[scope].rend()); }
	kill_slots(slots);
}

// A condition in branch position is jumping code all the way down: `&&`, `||` and `!` nest as jumps, no bool is
// materialized, a leaf is its value and one jump, and the operands run in source order with C++ short-circuit (the interpreter's visit_binary is the
// oracle). false_jumps collect the edges taken when the condition is false; the true sense collects the edges taken
// when it is true and falls through when it is false.
JAI_NOINLINE void vm_compiler::compile_branch_condition(const expression_ptr& cond, std::vector<size_t>& false_jumps) {
	if (cond->get_type() == node_type::unary_expr) {
		auto* u = static_cast<unary_expr*>(cond.get());
		if (u->op.type == token_type::bang) { compile_branch_condition_true(u->operand, false_jumps); return; }
	}
	if (cond->get_type() == node_type::binary_expr) {
		auto* b = static_cast<binary_expr*>(cond.get());
		if (b->op.type == token_type::ampersand_ampersand) {
			compile_branch_condition(b->left, false_jumps);
			compile_branch_condition(b->right, false_jumps);
			return;
		}
		if (b->op.type == token_type::pipe_pipe) {
			std::vector<size_t> true_jumps;
			compile_branch_condition_true(b->left, true_jumps);
			compile_branch_condition(b->right, false_jumps);
			for (size_t at : true_jumps) { patch_jump(at, chunk_->code.size()); }
			return;
		}
	}
	compile_condition_leaf(cond, false_jumps, false);
}

JAI_NOINLINE void vm_compiler::compile_branch_condition_true(const expression_ptr& cond, std::vector<size_t>& true_jumps) {
	if (cond->get_type() == node_type::unary_expr) {
		auto* u = static_cast<unary_expr*>(cond.get());
		if (u->op.type == token_type::bang) { compile_branch_condition(u->operand, true_jumps); return; }
	}
	if (cond->get_type() == node_type::binary_expr) {
		auto* b = static_cast<binary_expr*>(cond.get());
		if (b->op.type == token_type::pipe_pipe) {
			compile_branch_condition_true(b->left, true_jumps);
			compile_branch_condition_true(b->right, true_jumps);
			return;
		}
		if (b->op.type == token_type::ampersand_ampersand) {
			std::vector<size_t> false_jumps;
			compile_branch_condition(b->left, false_jumps);
			compile_branch_condition_true(b->right, true_jumps);
			for (size_t at : false_jumps) { patch_jump(at, chunk_->code.size()); }
			return;
		}
	}
	compile_condition_leaf(cond, true_jumps, true);
}

// A leaf: its value and one jump into `jumps` (taken when the leaf is false, or true in the true sense). A temp of the leaf dies on both
// edges after the jump
JAI_NOINLINE void vm_compiler::compile_condition_leaf(const expression_ptr& cond, std::vector<size_t>& jumps, bool true_sense) {
	const size_t start = chunk_->code.size();
	const size_t temps = temp_next_;
	compile_expression(cond);
	const std::vector<uint32_t> owned = take_owning_temps(start, temps);
	const size_t first = jumps.size();
	jumps.push_back(emit(true_sense ? opcode::op_jump_if_true : opcode::op_jump_if_false, k_invalid_u32));
	kill_on_both_edges(owned, jumps, first);
}

// the slots die in the order given: a run counting down by one is one instruction
void vm_compiler::kill_slots(const std::vector<uint32_t>& slots) {
	for (size_t i = 0, n = 1; i < slots.size(); i += n, n = 1) {
		while (i + n < slots.size() && slots[i + n] + n == slots[i]) { ++n; }
		emit(opcode::op_kill_slot, slots[i], static_cast<uint32_t>(n - 1));
	}
}

// temps no compare gave up die on both edges of a condition's jumps: the fallthrough kills them and jumps past a pad the jumps now take
void vm_compiler::kill_on_both_edges(const std::vector<uint32_t>& owned, std::vector<size_t>& jumps, size_t first) {
	if (owned.empty()) { return; }
	kill_slots(owned);
	const size_t past = emit(opcode::op_jump, k_invalid_u32);
	for (size_t k = first; k < jumps.size(); ++k) { patch_jump(jumps[k], chunk_->code.size()); }
	jumps.resize(first);
	kill_slots(owned);
	jumps.push_back(emit(opcode::op_jump, k_invalid_u32));
	patch_jump(past, chunk_->code.size());
}

JAI_NOINLINE void vm_compiler::compile_if(if_stmt* stmt) {
	if (!stmt->condition) { emit(opcode::op_jump, static_cast<uint32_t>(chunk_->code.size() + 1)); return; }   // the normal form's stop alone: its line's one instruction
	std::vector<size_t> false_jumps;
	const size_t start = chunk_->code.size();
	const size_t cond_mark = temp_next_;
	compile_branch_condition(stmt->condition, false_jumps);
	kill_on_both_edges(take_owning_temps(start, cond_mark, true), false_jumps, 0);
	temp_next_ = cond_mark;
	compile_statement(stmt->then_statement);
	if (stmt->else_statement) {
		size_t jump_end = emit(opcode::op_jump, k_invalid_u32);
		for (size_t at : false_jumps) { patch_jump(at, chunk_->code.size()); }
		compile_statement(stmt->else_statement);
		patch_jump(jump_end, chunk_->code.size());
	} else {
		for (size_t at : false_jumps) { patch_jump(at, chunk_->code.size()); }
	}
}

JAI_NOINLINE void vm_compiler::compile_while(while_stmt* stmt) {
	const size_t top = chunk_->code.size();
	std::vector<size_t> exit_jumps;
	const size_t cond_mark = temp_next_;
	compile_branch_condition(stmt->condition, exit_jumps);
	kill_on_both_edges(take_owning_temps(top, cond_mark, true), exit_jumps, 0);
	temp_next_ = cond_mark;

	push_region(region_kind::loop);
	mark_loop(stmt);
	loops_.back().continue_target = top;
	loops_.back().continue_is_loop_back = true;
	loops_.back().scope_depth = scope_depth_;

	compile_statement(stmt->body);
	note_back_edge(emit(opcode::op_loop_back, static_cast<uint32_t>(top)), stmt);

	const size_t end = chunk_->code.size();
	for (size_t at : exit_jumps) {
		patch_jump(at, end);
	}
	for (size_t at : loops_.back().break_patches) {
		patch_jump(at, end);
	}
	loops_.pop_back();
}

// a for's update: a statement position
void vm_compiler::compile_update(const expression_ptr& update) {
	const size_t mark = temp_next_;
	if (update->get_type() != node_type::identifier_expr && !compile_no_result_expression(update)) { compile_expression(update, true); emit(opcode::op_pop); }
	release_kept();
	free_temps(mark);
}

JAI_NOINLINE void vm_compiler::compile_for(for_stmt* stmt) {

	const bool loop_scope = normal_form::loop_declares(*stmt, callable_.active);
	if (loop_scope) {
		emit(opcode::op_scope_push);
		++scope_depth_;
		open_resume_step(chunk::resume_step::kind::scope);
	}

	kill_scopes_.emplace_back();
	const size_t locals = chunk_->debug_locals.size();
	if (stmt->initializer) {
		compile_declaration(stmt->initializer, false);
		drop_debug_span(stmt->initializer.get());
		note_kill_decl(stmt->initializer.get());
	}

	const size_t top = chunk_->code.size();
	std::vector<size_t> exit_jumps;
	if (stmt->condition) {
		const size_t cond_mark = temp_next_;
		compile_branch_condition(stmt->condition, exit_jumps);
		kill_on_both_edges(take_owning_temps(top, cond_mark, true), exit_jumps, 0);
		temp_next_ = cond_mark;
	}

	push_region(region_kind::loop);
	mark_loop(stmt);
	loops_.back().scope_depth = scope_depth_;

	compile_statement(stmt->body);

	const size_t continue_target = chunk_->code.size();
	for (size_t at : loops_.back().continue_patches) {
		patch_jump(at, continue_target);
	}
	if (stmt->fresh_binding) { emit(opcode::op_fresh_cell, add_node(stmt->initializer)); }
	const size_t from = chunk_->code.size();
	if (stmt->update) { compile_update(stmt->update); }
	emit(opcode::op_loop_back, static_cast<uint32_t>(top));
	chunk_->update_spans.push_back({static_cast<uint32_t>(from), static_cast<uint32_t>(chunk_->code.size()), stmt});   // the update and the back edge stand at the for

	const size_t end = chunk_->code.size();
	for (size_t at : exit_jumps) {
		patch_jump(at, end);
	}
	for (size_t at : loops_.back().break_patches) {
		patch_jump(at, end);
	}
	loops_.pop_back();
	close_debug_locals(locals);
	close_kill_scope();

	if (loop_scope) {
		close_resume_step();
		--scope_depth_;
		emit(opcode::op_scope_pop);
	}
}

size_t vm_compiler::emit_region_exits(size_t target_region, size_t kill_depth) {
	size_t killed = kill_scopes_.size();
	size_t depth = scope_depth_;
	for (size_t idx = loops_.size(); idx-- > 0;) {
		if (target_region != SIZE_MAX && idx <= target_region) break;
		switch (loops_[idx].kind) {
		case region_kind::try_block:
			emit(opcode::op_try_pop);
			break;
		case region_kind::catch_block:
			emit_kills_to(loops_[idx].kill_depth, killed);
			killed = std::min(killed, loops_[idx].kill_depth);
			// the handler's own scopes close before it ends, so its caught value dies after them, the catch scope innermost
			if (depth > loops_[idx].scope_depth) {
				emit(opcode::op_scope_pop_n, static_cast<uint32_t>(depth - loops_[idx].scope_depth));
				depth = loops_[idx].scope_depth;
			}
			emit(opcode::op_catch_end);
			break;
		case region_kind::switch_ctx:
			// Discard the switch's [value, ft] stack pair only for jumps that stay in
			// the frame; return relies on frame teardown truncating the value stack
			if (target_region != SIZE_MAX && loops_[idx].switch_stack_pair) {
				emit(opcode::op_pop);
				emit(opcode::op_pop);
			}
			if (target_region != SIZE_MAX && loops_[idx].switch_subject != k_invalid_u32) { emit(opcode::op_kill_slot, loops_[idx].switch_subject); }
			break;
		default:
			break;
		}
	}
	if (kill_depth != SIZE_MAX) { emit_kills_to(kill_depth, killed); }
	return depth;
}

void vm_compiler::compile_break() {
	size_t target = SIZE_MAX;
	for (size_t idx = loops_.size(); idx-- > 0;) {
		const auto k = loops_[idx].kind;
		if (k == region_kind::loop || k == region_kind::range_for || k == region_kind::switch_ctx) {
			target = idx;
			break;
		}
	}
	if (target == SIZE_MAX) {   // the parser and the jaibite reader refuse one: never reached
		emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::unsupported_operation), add_message("'break' outside a loop or switch"), k_invalid_u32);
		return;
	}
	const size_t depth = emit_region_exits(target, loops_[target].kill_depth);
	auto& region = loops_[target];
	if (depth > region.scope_depth) {
		emit(opcode::op_scope_pop_n, static_cast<uint32_t>(depth - region.scope_depth));
	}
	if (region.kind == region_kind::switch_ctx && region.switch_stack_pair) {
		emit(opcode::op_pop);
		emit(opcode::op_pop);
	}
	region.break_patches.push_back(emit(opcode::op_jump, k_invalid_u32));
}

// an overrun found at a loop's back edge names the loop, as the interpreter's check at the top of its iteration does
void vm_compiler::note_back_edge(size_t ip, const ast_node* loop) {
	if (loop) { chunk_->update_spans.push_back({static_cast<uint32_t>(ip), static_cast<uint32_t>(ip + 1), loop}); }
}

void vm_compiler::compile_continue() {
	size_t target = SIZE_MAX;
	for (size_t idx = loops_.size(); idx-- > 0;) {
		const auto k = loops_[idx].kind;
		if (k == region_kind::loop || k == region_kind::range_for) {
			target = idx;
			break;
		}
	}
	if (target == SIZE_MAX) {   // a parallel_for body compiled as its own function ahead of the rewrite of its top-level continue: never reached
		emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::unsupported_operation), add_message("'continue' outside a loop"), k_invalid_u32);
		return;
	}
	// what a range-for's own scope holds stays for the next step, as at the body's end: it replaces the names, or ends the pass's value (iter_end_pass)
	const size_t depth = emit_region_exits(target, loops_[target].kill_depth + (loops_[target].kind == region_kind::range_for ? 1 : 0));
	auto& region = loops_[target];
	if (depth > region.scope_depth) {
		emit(opcode::op_scope_pop_n, static_cast<uint32_t>(depth - region.scope_depth));
	}
	if (region.kind == region_kind::range_for) {
		emit(opcode::op_jump, static_cast<uint32_t>(region.continue_target));
	} else if (region.continue_is_loop_back) {
		note_back_edge(emit(opcode::op_loop_back, static_cast<uint32_t>(region.continue_target)), region.stmt);
	} else {
		region.continue_patches.push_back(emit(opcode::op_jump, k_invalid_u32));
	}
}

JAI_NOINLINE void vm_compiler::compile_range_for(const statement_ptr& node) {
	auto* stmt = static_cast<range_for_stmt*>(node.get());
	compile_expression(stmt->container);

	iter_proto proto;
	proto.var_symbol = stmt->variable_name_id != UINT64_MAX
		? stmt->variable_name_id
		: symbolizer_->intern(std::string(stmt->variable_name));
	if (stmt->variable_slot_index != SIZE_MAX && callable_.active &&
	    callable_.declared.find(proto.var_symbol) != callable_.declared.end()) {
		proto.slot = stmt->variable_slot_index;
	}
	proto.is_reference = stmt->is_reference;
	proto.is_const = stmt->is_const;
	proto.binds_map_entry = stmt->binds_map_entry;
	proto.element_proof = stmt->element_proof;
	proto.range_name = detail::range_name(*stmt->container);
	if (stmt->binds_map_entry) { proto.binding_text = detail::map_entry_binding_text(*stmt, *symbolizer_); }
	if (stmt->element_type) {
		proto.element_type = stmt->element_type;
		proto.var_name = stmt->variable_name;
		proto.conversion_free = stmt->element_conversion_free;
	}
	if (!stmt->is_reference && proto.slot != SIZE_MAX) {   // a class value's copy is a value local, as a declared one is
		const type_info* held = stmt->element_type.get();
		const bool class_value = held ? held->base_type == script_value_type::jai_object_type && !held->is_enum : !stmt->auto_class_value_free && !stmt->binds_map_entry;
		if (class_value) { chunk_->value_local_slots = true; }
		else { callable_.class_value_free_autos.insert(static_cast<uint32_t>(proto.slot)); }
	}
	if (stmt->alias_home && !oracle_form()) {   // a value-bound candidate: ITER_INIT asks its proof
		proto.loop = stmt;
		add_node(node);
	}
	chunk_->iter_protos.push_back(proto);
	const uint32_t proto_idx = static_cast<uint32_t>(chunk_->iter_protos.size() - 1);

	open_resume_step(chunk::resume_step::kind::range_for, emit(opcode::op_iter_init, proto_idx));
	++scope_depth_;                               // loop-variable scope pushed by op_iter_init

	const size_t loop_top = chunk_->code.size();
	emit(opcode::op_iter_next, proto_idx);        // budget check lives here (one per iteration)
	size_t exit_jump = emit(opcode::op_jump_if_false, k_invalid_u32, 1);

	push_region(region_kind::loop);
	mark_loop(stmt);
	loops_.back().kind = region_kind::range_for;
	loops_.back().continue_target = loop_top;
	loops_.back().scope_depth = scope_depth_;

	kill_scopes_.emplace_back();
	if (!stmt->is_reference && proto.slot != SIZE_MAX && slot_kill_wanted(stmt->element_type, proto.slot, proto.var_symbol)) {
		note_kill_slot(static_cast<uint32_t>(proto.slot));
	}
	if (stmt->is_reference && stmt->binds_map_entry) {   // the names' views hold the entry's key, or its values: they end with the loop, not with a pass
		for (size_t half = 2; half-- > 0;) {
			const auto& name = static_cast<const variable_decl&>(*static_cast<const block_stmt&>(*stmt->body).declarations[half]);
			if (name.slot_index == SIZE_MAX) { continue; }
			note_kill_slot(static_cast<uint32_t>(name.slot_index));
			if (name.owning_reference() && const_reference_names_element(name)) {
				chunk_->iter_protos[proto_idx].keeps_names = true;
				chunk_->iter_protos[proto_idx].kept_names[half] = static_cast<uint32_t>(name.slot_index);
			}
		}
	}
	const size_t locals = chunk_->debug_locals.size();
	note_debug_local(proto.slot, stmt->variable_name);
	const uint32_t outer_entry_proto = std::exchange(entry_proto_, stmt->binds_map_entry ? proto_idx : k_invalid_u32);
	const bool typed_reference = stmt->is_reference && stmt->element_type && proto.slot != SIZE_MAX && !stmt->binds_map_entry;
	if (typed_reference) { callable_.loop_references[static_cast<uint32_t>(proto.slot)] = stmt->element_type.get(); }
	compile_statement(stmt->body);
	if (typed_reference) { callable_.loop_references.erase(static_cast<uint32_t>(proto.slot)); }
	entry_proto_ = outer_entry_proto;
	for (size_t at = loop_top; stmt->binds_map_entry && at < chunk_->code.size(); ++at) {
		const vm_instruction& g = chunk_->code[at];
		const const_site* site = g.op == opcode::op_const_guard ? detail::const_site_of(chunk_->nodes[g.a].get()) : nullptr;
		if (site && site->verdict == const_key_runtime) { chunk_->iter_protos[proto_idx].key_guarded = true; break; }
	}
	close_debug_locals(locals);
	const std::vector<uint32_t> loop_variable = std::move(kill_scopes_.back());   // the next element's binding replaces it, the last dies at the exit
	kill_scopes_.pop_back();
	emit(opcode::op_jump, static_cast<uint32_t>(loop_top));

	const size_t exit_ip = chunk_->code.size();
	patch_jump(exit_jump, exit_ip);
	for (size_t at : loops_.back().break_patches) {
		patch_jump(at, exit_ip);
	}
	loops_.pop_back();

	kill_slots(loop_variable);
	close_resume_step();
	emit(opcode::op_iter_pop);
	--scope_depth_;
}

// A structured binding's declaration reads its half from the loop's entry cursor (op_iter_entry), not as a member of the loop variable
bool vm_compiler::compile_entry_half(const expression_ptr& init) {
	if (entry_proto_ == k_invalid_u32 || !init || init->get_type() != node_type::member_expr) { return false; }
	const auto* half = static_cast<const member_expr*>(init.get());
	if (!half->entry_half) { return false; }
	emit(opcode::op_iter_entry, entry_proto_, add_node(init), half->entry_half);
	return true;
}

JAI_NOINLINE void vm_compiler::compile_try(try_stmt* stmt, const statement_ptr& node) {
	const uint32_t catch_sym = add_symbol(symbolizer_->intern(stmt->catch_var));
	// The catch variable is a frame-slot local of the catch body (compile_range_for's
	// slot test); a top-level catch binds it in a scope env pushed at handler entry
	uint32_t catch_slot = k_invalid_u32;
	if (stmt->catch_slot_index != SIZE_MAX && stmt->catch_var_id != UINT64_MAX && callable_.active &&
	    callable_.declared.find(stmt->catch_var_id) != callable_.declared.end()) {
		catch_slot = static_cast<uint32_t>(stmt->catch_slot_index);
	}
	size_t try_push = emit(opcode::op_try_push, k_invalid_u32, catch_sym, catch_slot);
	if (!stmt->clause_types.empty()) { emit(opcode::op_try_types, add_node(node)); }

	push_region(region_kind::loop);
	loops_.back().kind = region_kind::try_block;
	loops_.back().scope_depth = scope_depth_;
	try_kills_.emplace_back();
	open_resume_step(chunk::resume_step::kind::try_block, try_push);
	const size_t temp_floor = temp_next_;
	compile_statement(stmt->try_block);
	close_resume_step();
	std::vector<uint32_t> try_declared = std::move(try_kills_.back());
	try_kills_.pop_back();
	loops_.pop_back();

	emit(opcode::op_try_pop);
	size_t jump_end = emit(opcode::op_jump, k_invalid_u32);

	patch_jump(try_push, chunk_->code.size());
	// a raise jumps past the kills that end the body's temps: the handler opens with them (every temp from the try's floor up is dead
	// here), ahead of the body's locals
	if (temps_active_ && temp_high_ > temp_floor) { emit(opcode::op_kill_slot, static_cast<uint32_t>(temp_high_ - 1), static_cast<uint32_t>(temp_high_ - 1 - temp_floor)); }
	if (release_.kept_most > release_.kept) { emit(opcode::op_kill_slot, k_kept_slots + release_.kept_most - 1, release_.kept_most - 1 - release_.kept); }
	kill_slots({try_declared.rbegin(), try_declared.rend()});
	push_region(region_kind::loop);
	loops_.back().kind = region_kind::catch_block;
	loops_.back().scope_depth = scope_depth_;
	const size_t locals = chunk_->debug_locals.size();
	if (catch_slot != k_invalid_u32 && stmt->catch_var.find('#') == std::string::npos) { note_debug_local(catch_slot, stmt->catch_var); }   // typed clauses declare their own
	const uint32_t handler_ip = chunk_->code[try_push].a;   // the try record's handler
	try_kills_.emplace_back();
	compile_statement(stmt->catch_block);
	if (!try_kills_.back().empty()) { chunk_->catch_kills.emplace_back(handler_ip, std::vector<uint32_t>(try_kills_.back().rbegin(), try_kills_.back().rend())); }
	try_kills_.pop_back();
	close_debug_locals(locals);
	loops_.pop_back();

	emit(opcode::op_catch_end);
	patch_jump(jump_end, chunk_->code.size());
}

namespace {
// a fallthrough the statement holds for the switch around it (an inner switch owns its own, a parallel body is a worker's function)
bool holds_fallthrough(const statement* s) {
	if (!s) return false;
	switch (s->get_type()) {
	case node_type::fallthrough_stmt: return true;
	case node_type::block_stmt:
		for (const auto& d : static_cast<const block_stmt*>(s)->declarations) { if (holds_fallthrough(d.get())) return true; }
		return false;
	case node_type::statement_decl: return holds_fallthrough(static_cast<const statement_decl*>(s)->statement.get());
	case node_type::if_stmt: {
		auto* branch = static_cast<const if_stmt*>(s);
		return holds_fallthrough(branch->then_statement.get()) || holds_fallthrough(branch->else_statement.get());
	}
	case node_type::while_stmt: return holds_fallthrough(static_cast<const while_stmt*>(s)->body.get());
	case node_type::for_stmt: {
		auto* loop = static_cast<const for_stmt*>(s);
		return holds_fallthrough(loop->initializer.get()) || holds_fallthrough(loop->body.get());
	}
	case node_type::range_for_stmt: return holds_fallthrough(static_cast<const range_for_stmt*>(s)->body.get());
	case node_type::try_stmt: {
		auto* t = static_cast<const try_stmt*>(s);
		return holds_fallthrough(t->try_block.get()) || holds_fallthrough(t->catch_block.get());
	}
	case node_type::namespace_decl: return true;
	default: return false;
	}
}

using detail::inert_case_value;
}

// A subject that may own an instance is a local of its switch's scope, so it dies after every local of the body and before every local
// ahead of the switch: a condition that can make a temporary, which no case's operand class proves owns nothing (int, float, bool, string)
bool vm_compiler::switch_subject_owns(const switch_stmt& stmt) {
	if (!detail::switch_subject_temporary(*stmt.condition) || value_owns_nothing(stmt.condition.get())) return false;
	for (const auto& case_node : stmt.cases) {
		if (case_node->static_operand_class >= operand_class_int_int && case_node->static_operand_class <= operand_class_bool_bool) return false;
	}
	return true;
}

// the frame slot that holds an owning subject (switch_stmt::subject_slot), k_invalid_u32 for none
uint32_t vm_compiler::switch_subject_slot(const switch_stmt& stmt) {
	return callable_.active && stmt.subject_slot != SIZE_MAX && switch_subject_owns(stmt) ? static_cast<uint32_t>(stmt.subject_slot) : k_invalid_u32;
}

// The branch form: the tests run first as `subject == value` conditions in case order (the subject a name the case values cannot write,
// else the condition's value in a compiler temp), each jumping to its body; the bodies follow in order. A fallthrough only as a body's
// last statement makes the body run into the next one, whose value is not read: no label runs once one has matched. Anything else
// (a fallthrough a later statement follows, a temp the frame cannot hold, the reference mode) keeps the stack form.
JAI_NOINLINE bool vm_compiler::compile_switch_branches(switch_stmt* stmt) {
	if (oracle_form()) return false;   // the reference mode keeps the stack form: the VM's oracle for this lowering
	auto tail_fallthrough_only = [](const std::vector<statement_ptr>& body) {
		for (size_t k = 0; k < body.size(); ++k) {
			const bool tail = k + 1 == body.size() && body[k]->get_type() == node_type::fallthrough_stmt;
			if (!tail && holds_fallthrough(body[k].get())) return false;
		}
		return true;
	};
	for (const auto& case_node : stmt->cases) {
		if (!tail_fallthrough_only(case_node->body)) return false;
	}
	if (stmt->default_case && !tail_fallthrough_only(stmt->default_case->body)) return false;
	bool inert = true;
	for (const auto& case_node : stmt->cases) { inert = inert && inert_case_value(case_node->value.get()); }
	const bool reread = inert && stmt->condition->get_type() == node_type::identifier_expr;
	if (!reread && (!callable_.active || callable_.coroutine_body || !temps_active_ || !chunk_->is_function_body)) return false;

	current_stmt_ = stmt;
	const size_t temp_mark = temp_next_;
	std::shared_ptr<identifier_expr> subject_temp;
	bool subject_owns = false;   // every case reads the subject: it dies where the switch ends, which every case reaches
	const uint32_t subject_slot = reread ? k_invalid_u32 : switch_subject_slot(*stmt);
	if (!reread) {
		compile_expression(stmt->condition);
		uint32_t landed = subject_slot;
		if (subject_slot != k_invalid_u32) {
			emit(opcode::op_call_temp, subject_slot);
			kill_scopes_.emplace_back();
			note_kill_slot(subject_slot);
		} else {
			landed = static_cast<uint32_t>(temp_next_++);
			if (temp_next_ > temp_high_) { temp_high_ = temp_next_; }
			emit(opcode::op_call_temp, landed);
			note_landing(stmt->condition.get());
			subject_owns = temp_landed(chunk_->code.size() - 1, subject_owns) == landed && subject_owns;
		}
		subject_temp = temp_name(stmt->condition->location, landed);
		subject_temp->stands_for = stmt->condition.get();
		subject_temp->static_kind = stmt->condition->static_kind;
		release_kept();
	}

	// the table: four or more cases whose keys are int/char literals, program-scope names, or enum/static members (resolved at run time)
	size_t table_index = SIZE_MAX;
	if (stmt->cases.size() >= 4) {
		chunk::switch_table table;
		table.subject = make_fused_operand(subject_temp ? static_cast<const expression*>(subject_temp.get()) : stmt->condition.get());
		bool keyed = table.subject.load_flags == 0;
		for (const auto& case_node : stmt->cases) {
			if (!keyed) break;
			const uint8_t cls = case_node->static_operand_class;
			if (cls != operand_class_unknown && cls != operand_class_int_int) { keyed = false; break; }
			const expression* key = case_node->value.get();
			if (key->get_type() == node_type::literal_expr) {
				const script_value& v = static_cast<const literal_expr*>(key)->value;
				if (v.type() != script_value_type::jai_int_type && v.type() != script_value_type::jai_char_type) { keyed = false; break; }
				table.keys.push_back(make_fused_operand(key));
			} else if (key->get_type() == node_type::identifier_expr) {
				fused_operand k = make_fused_operand(key);
				if (k.slot != k_invalid_u32 || (k.load_flags & ~load_flag_global_only) != 0) { keyed = false; break; }
				table.keys.push_back(k);
			} else if (key->get_type() == node_type::member_expr) {
				const auto* m = static_cast<const member_expr*>(key);
				if (m->null_safe || !m->object) { keyed = false; break; }
				const expression* root = m->object.get();
				if (m->is_static) {
					while (root && root->get_type() == node_type::member_expr && static_cast<const member_expr*>(root)->is_static) {
						root = static_cast<const member_expr*>(root)->object.get();
					}
					if (!root || root->get_type() != node_type::identifier_expr) { keyed = false; break; }
					fused_operand k;
					k.member_node = add_node(case_node->value);
					table.keys.push_back(k);
				} else {
					if (root->get_type() != node_type::identifier_expr) { keyed = false; break; }
					fused_operand rk = make_fused_operand(root);
					if (rk.slot != k_invalid_u32 || (rk.load_flags & ~load_flag_global_only) != 0) { keyed = false; break; }
					fused_operand k;
					k.symbol = rk.symbol;
					k.load_flags = rk.load_flags;
					k.member_node = add_node(case_node->value);
					table.keys.push_back(k);
				}
			} else {
				keyed = false;
			}
		}
		if (keyed) {
			table.constant_keys = std::all_of(table.keys.begin(), table.keys.end(), [](const fused_operand& k) { return k.const_index != k_invalid_u32; });
			table_index = chunk_->switch_tables.size();
			chunk_->switch_tables.push_back(std::move(table));
			emit(opcode::op_switch_table, 0, static_cast<uint32_t>(table_index));
		}
	}

	std::vector<std::vector<size_t>> body_jumps(stmt->cases.size());
	token equal_token;
	equal_token.type = token_type::equal_equal;
	equal_token.lexeme = "==";
	for (size_t i = 0; i < stmt->cases.size(); ++i) {
		const auto& case_node = stmt->cases[i];
		current_stmt_ = case_node.get();
		expression_ptr subject;
		if (subject_temp) {
			subject = subject_temp;
		} else {
			auto reread_name = std::make_shared<identifier_expr>(*static_cast<const identifier_expr*>(stmt->condition.get()));
			chunk_->nodes.push_back(reread_name);
			subject = reread_name;
		}
		equal_token.location = case_node->location;
		auto test = std::make_shared<binary_expr>(case_node->location, subject, equal_token, case_node->value);
		test->static_operand_class = case_node->static_operand_class;
		chunk_->nodes.push_back(test);
		const size_t from = chunk_->code.size();
		compile_branch_condition_true(test, body_jumps[i]);
		kill_on_both_edges(take_owning_temps(from, SIZE_MAX, true), body_jumps[i], 0);
	}
	current_stmt_ = stmt;
	const size_t no_match = emit(opcode::op_jump, k_invalid_u32);
	temp_next_ = subject_owns ? subject_temp->binding.slot_index + 1 : temp_mark;   // an owning subject keeps its slot: no body's temp lands over it

	push_region(region_kind::loop);
	loops_.back().kind = region_kind::switch_ctx;
	loops_.back().scope_depth = scope_depth_;
	if (subject_owns) { loops_.back().switch_subject = static_cast<uint32_t>(subject_temp->binding.slot_index); }
	const size_t region_index = loops_.size() - 1;
	std::vector<size_t> end_jumps;
	for (size_t body = 0; body < stmt->body_count(); ++body) {
		const size_t i = stmt->case_of_body(body);
		const statement* label = stmt->is_default(body) ? static_cast<const statement*>(stmt) : stmt->cases[i].get();
		current_stmt_ = label;
		if (stmt->is_default(body)) {
			patch_jump(no_match, chunk_->code.size());
		} else {
			for (size_t at : body_jumps[i]) { patch_jump(at, chunk_->code.size()); }
			if (table_index != SIZE_MAX) { chunk_->switch_tables[table_index].targets.push_back(static_cast<uint32_t>(chunk_->code.size())); }
		}
		const std::vector<statement_ptr>& statements = stmt->body_at(body);
		compile_case_body(statements);
		current_stmt_ = label;
		const bool falls_in = !statements.empty() && statements.back()->get_type() == node_type::fallthrough_stmt;
		if (!falls_in && (body + 1 < stmt->body_count() || !stmt->default_case)) { end_jumps.push_back(emit(opcode::op_jump, k_invalid_u32)); }
	}
	current_stmt_ = stmt;
	if (!stmt->default_case) { end_jumps.push_back(no_match); }
	const size_t end = chunk_->code.size();
	if (subject_owns) { emit(opcode::op_kill_slot, static_cast<uint32_t>(subject_temp->binding.slot_index)); }
	if (subject_slot != k_invalid_u32) { close_kill_scope(); }
	for (size_t at : end_jumps) { patch_jump(at, end); }
	for (size_t at : loops_[region_index].break_patches) { patch_jump(at, end); }
	if (table_index != SIZE_MAX) { chunk_->switch_tables[table_index].no_match = static_cast<uint32_t>(chunk_->code[no_match].a); }
	loops_.pop_back();
	temp_next_ = temp_mark;
	return true;
}

// a case or default body: its own scope when it declares into one, its declarations killed at its end; a trailing fallthrough is only its debugger stop
JAI_NOINLINE void vm_compiler::compile_case_body(const std::vector<statement_ptr>& body) {
	bool case_scope = false;
	for (const auto& body_stmt : body) {
		if (normal_form::declares_in_current_scope(body_stmt.get(), callable_.active)) { case_scope = true; break; }
	}
	if (case_scope) {
		emit(opcode::op_scope_push);
		++scope_depth_;
		open_resume_step(chunk::resume_step::kind::scope);
	}
	kill_scopes_.emplace_back();
	const size_t locals = chunk_->debug_locals.size();
	for (size_t k = 0; k < body.size(); ++k) {
		if (k + 1 == body.size() && body[k]->get_type() == node_type::fallthrough_stmt) {
			// a jump onto the next instruction: the debugger's stop at the statement, nothing to run (a block elides it)
			current_stmt_ = body[k].get();
			const size_t start = chunk_->code.size();
			emit(opcode::op_jump, static_cast<uint32_t>(start + 1));
			note_debug_span(body[k].get(), start);
			break;
		}
		compile_statement(body[k]);
		note_kill_decl(body[k].get());
	}
	close_debug_locals(locals);
	close_kill_scope();
	if (case_scope) {
		close_resume_step();
		--scope_depth_;
		emit(opcode::op_scope_pop);
	}
}

JAI_NOINLINE void vm_compiler::compile_switch(switch_stmt* stmt) {
	open_resume_step(chunk::resume_step::kind::switch_branches);
	const bool branched = compile_switch_branches(stmt);
	close_resume_step();
	if (branched) { return; }
	compile_expression(stmt->condition);
	// an owning subject leaves a stand-in as the pair's value, each case test reading it where it is held: its frame slot, or where names
	// live in scopes (a program's), a name of a scope the switch pushes
	const uint32_t subject_slot = switch_subject_slot(*stmt);
	const bool subject_scope = subject_slot == k_invalid_u32 && !callable_.active && !name_slots_ && yield_numbers_.empty() && switch_subject_owns(*stmt);
	uint32_t subject_symbol = k_invalid_u32;
	if (subject_slot != k_invalid_u32) {
		emit(opcode::op_call_temp, subject_slot);
		emit(opcode::op_null);
		kill_scopes_.emplace_back();
		note_kill_slot(subject_slot);
	} else if (subject_scope) {
		const uint64_t name_id = symbolizer_->intern("\x01sw");
		auto held = std::make_shared<variable_decl>(stmt->location, type_info_ptr{}, std::string_view("\x01sw"), name_id, stmt->condition);
		held->site_kind = variable_decl::site_held;
		emit(opcode::op_scope_push);
		++scope_depth_;
		emit(opcode::op_decl_var, add_node(held), 1, 0);
		emit(opcode::op_null);
		subject_symbol = add_symbol(name_id);
	}
	release_kept();
	open_resume_step(chunk::resume_step::kind::switch_pair, 0, subject_slot);

	push_region(region_kind::loop);
	loops_.back().kind = region_kind::switch_ctx;
	loops_.back().switch_stack_pair = true;
	loops_.back().scope_depth = scope_depth_;
	const size_t region_index = loops_.size() - 1;

	// The tests in case order (each value evaluated until one matches), then the bodies in the order written, `[subject, fell]` around each:
	// a body that ran a fallthrough goes on into the next one, whose value is not read
	std::vector<size_t> matched;
	for (const auto& case_node : stmt->cases) {
		current_stmt_ = case_node.get();
		if (subject_slot != k_invalid_u32) {
			emit(opcode::op_load, subject_slot, temp_symbol_index(), 0);
		} else if (subject_scope) {
			emit(opcode::op_load, k_invalid_u32, subject_symbol, 0);
		} else {
			emit(opcode::op_dup);
		}
		compile_expression(case_node->value);
		emit(opcode::op_case_eq);
		release_kept();
		matched.push_back(emit(opcode::op_jump_if_true, k_invalid_u32, 1));
	}
	current_stmt_ = stmt;
	const size_t no_match = emit(opcode::op_jump, k_invalid_u32);

	std::vector<size_t> end_jumps;
	size_t fell = SIZE_MAX;
	for (size_t body = 0; body < stmt->body_count(); ++body) {
		const statement* label = stmt->is_default(body) ? static_cast<const statement*>(stmt) : stmt->cases[stmt->case_of_body(body)].get();
		current_stmt_ = label;
		patch_jump(stmt->is_default(body) ? no_match : matched[stmt->case_of_body(body)], chunk_->code.size());
		if (fell != SIZE_MAX) { patch_jump(fell, chunk_->code.size()); }
		emit(opcode::op_false);
		const std::vector<statement_ptr>& statements = stmt->body_at(body);
		const bool scoped = std::any_of(statements.begin(), statements.end(), [this](const statement_ptr& s) {
			return normal_form::declares_in_current_scope(s.get(), callable_.active);
		});
		if (scoped) {
			emit(opcode::op_scope_push);
			++scope_depth_;
			open_resume_step(chunk::resume_step::kind::scope);
		}
		kill_scopes_.emplace_back();
		const size_t locals = chunk_->debug_locals.size();
		for (const auto& body_stmt : statements) {
			compile_statement(body_stmt);
			note_kill_decl(body_stmt.get());
		}
		close_debug_locals(locals);
		close_kill_scope();
		if (scoped) {
			close_resume_step();
			--scope_depth_;
			emit(opcode::op_scope_pop);
		}
		current_stmt_ = label;
		fell = emit(opcode::op_jump_if_true, k_invalid_u32, 1);
		emit(opcode::op_pop);
		end_jumps.push_back(emit(opcode::op_jump, k_invalid_u32));
	}
	current_stmt_ = stmt;
	if (!stmt->default_case) { patch_jump(no_match, chunk_->code.size()); }
	if (fell != SIZE_MAX) { patch_jump(fell, chunk_->code.size()); }
	emit(opcode::op_pop);

	const size_t end = chunk_->code.size();
	if (subject_slot != k_invalid_u32) { close_kill_scope(); }
	if (subject_scope) {
		--scope_depth_;
		emit(opcode::op_scope_pop);
	}
	for (size_t at : end_jumps) {
		patch_jump(at, end);
	}
	for (size_t at : loops_[region_index].break_patches) {
		patch_jump(at, end);
	}
	loops_.pop_back();
	close_resume_step();
}

// `s = s + x1 + ... + xn;` with a right side the checker typed a string and the target its leftmost operand: the target's value is read
// first, as the chain reads it, each operand joins a pending tail at its own step (op_concat_pending: the step's charge, error and user
// code where the chain has them) and the store appends the tail to the target's own node (op_concat_store), so a loop that builds a
// string this way copies no head
// a string `+` chain's operators, outermost first, and its leftmost operand (null when the value is not a `+` the checker typed a string)
const expression* vm_compiler::text_builder_chain(assignment_expr* assign, std::vector<const binary_expr*>& chain) {
	if (assign->static_operand_class != operand_class_string_string || assign->value->get_type() != node_type::binary_expr) return nullptr;
	const expression* e = assign->value.get();
	while (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::plus) {
		chain.push_back(static_cast<const binary_expr*>(e));
		e = static_cast<const binary_expr*>(e)->left.get();
	}
	return chain.empty() ? nullptr : e;
}

// the chain's head (its target's read, the snapshot), then each operand and its pending step
JAI_NOINLINE void vm_compiler::emit_text_builder_chain(const std::vector<const binary_expr*>& chain) {
	compile_expression(chain.back()->left);
	deref_ahead_of(chain.back()->left.get(), chain.back()->right.get());
	for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
		compile_expression((*it)->right);
		emit(opcode::op_concat_pending, it == chain.rbegin() ? 1u : 0u);
	}
}

// the same place twice, as an lvalue the store resolves again: one name, or `this`
bool vm_compiler::same_receiver(const expression* a, const expression* b) {
	if (a->get_type() == node_type::this_expr) return b->get_type() == node_type::this_expr;
	if (a->get_type() != node_type::identifier_expr || b->get_type() != node_type::identifier_expr) return false;
	auto* x = static_cast<identifier_expr*>(const_cast<expression*>(a));
	auto* y = static_cast<identifier_expr*>(const_cast<expression*>(b));
	return x->symbol_id == y->symbol_id && x->binding.global_qualified == y->binding.global_qualified && identifier_slot_operand(x) == identifier_slot_operand(y);
}

// a chain try_emit_text_append leaves: any operand, and a target of any kind. One plain operand onto a frame slot stays the store, which appends in place itself
bool vm_compiler::try_emit_text_builder_store(identifier_expr* ident, assignment_expr* assign) {
	std::vector<const binary_expr*> chain;
	const expression* e = text_builder_chain(assign, chain);
	if (!e || e->get_type() != node_type::identifier_expr || !same_receiver(ident, e)) return false;
	const uint32_t slot = identifier_slot_operand(ident);
	if (chain.size() == 1 && slot != k_invalid_u32) {
		const node_type rt = chain[0]->right->get_type();
		if (rt == node_type::literal_expr || rt == node_type::identifier_expr) return false;
	}
	emit_text_builder_chain(chain);
	uint32_t flags = store_flag_no_result;
	if (ident->binding.reference_declaration) flags |= store_flag_ref_alias;
	if (ident->binding.var_declaration) flags |= store_flag_var_target;
	if (ident->binding.global_qualified) flags |= store_flag_global_only;
	if (assign->static_store_proof == proof_same_type) flags |= store_flag_same_type;
	const size_t store_ip = emit(opcode::op_concat_store, add_symbol(ident->symbol_id), slot, flags);
	note_bare_name(store_ip, ident, chunk_->code[store_ip].a);
	note_ident_node(store_ip, assign->target);
	return true;
}

// `recv.f = recv.f + ...;` (recv a name or `this`): the builder over the field, the receiver evaluated for the store after the value
// as the plain store has it
JAI_NOINLINE bool vm_compiler::try_emit_text_builder_member(const std::shared_ptr<member_expr>& member, assignment_expr* assign) {
	std::vector<const binary_expr*> chain;
	const expression* e = text_builder_chain(assign, chain);
	if (!e || e->get_type() != node_type::member_expr || member->is_static || !member->object) return false;
	auto* head = static_cast<const member_expr*>(e);
	if (head->is_static || !head->object || head->member != member->member || !same_receiver(head->object.get(), member->object.get())) return false;
	emit_text_builder_chain(chain);
	compile_expression(member->object);
	const uint32_t node = add_node(member);
	note_component_base(node, member.get());
	emit(opcode::op_concat_store, node, 0, concat_store_member << concat_store_mode_shift);
	return true;
}

// `a[i] = a[i] + ...;` (a a name, i a name or a literal): the builder over the element, the container and index evaluated for the
// store after the value as the plain store has them
JAI_NOINLINE bool vm_compiler::try_emit_text_builder_index(binary_expr* sub, assignment_expr* assign, uint32_t string_site) {
	std::vector<const binary_expr*> chain;
	const expression* e = text_builder_chain(assign, chain);
	if (!e || e->get_type() != node_type::binary_expr) return false;
	auto* head = static_cast<const binary_expr*>(e);
	if (head->op.type != token_type::left_bracket || !same_receiver(head->left.get(), sub->left.get())) return false;
	const expression* hi = head->right.get();
	const expression* ti = sub->right.get();
	if (hi->get_type() == node_type::literal_expr) {
		if (ti->get_type() != node_type::literal_expr) return false;
		const script_value& hv = static_cast<const literal_expr*>(hi)->value;
		const script_value& tv = static_cast<const literal_expr*>(ti)->value;
		const size_t k = hv.raw_storage_index();
		if (k != tv.raw_storage_index()) return false;
		if (k == script_value::TYPEID_INT ? hv.unchecked_as_int() != tv.unchecked_as_int()
		    : k == script_value::TYPEID_STRING ? hv.unchecked_as_string() != tv.unchecked_as_string() : true) return false;
	} else if (!same_receiver(hi, ti) || hi->get_type() != node_type::identifier_expr) {
		return false;
	}
	emit_text_builder_chain(chain);
	compile_expression(sub->left);
	compile_expression(sub->right);
	const uint32_t shape = is_lvalue_shaped(sub->left.get()) ? index_flag_lvalue_shape : 0;
	emit(opcode::op_concat_store, shape, string_site, concat_store_index << concat_store_mode_shift);
	return true;
}

// a template piece whose text the op makes without running user code or raising: a value the compiler proves an int, float, bool, char
// or string (a literal, a frame slot's declared type, arithmetic the checker classed) under a spec, if it has one, that fits it
bool vm_compiler::quiet_text_piece(const expression* e, const call_expr* formatted) {
	size_t kind = 0;
	if (e->get_type() == node_type::literal_expr) {
		kind = static_cast<const literal_expr*>(e)->value.raw_storage_index();
	} else if (e->get_type() == node_type::identifier_expr) {
		const uint32_t s = identifier_slot_operand(static_cast<identifier_expr*>(const_cast<expression*>(e)));
		const auto declared = s == k_invalid_u32 ? callable_.slot_types.end() : callable_.slot_types.find(s);
		const type_info* t = declared != callable_.slot_types.end() ? declared->second : nullptr;
		const script_value_type base = t ? t->base_type : script_value_type::jai_any_type;
		kind = base == script_value_type::jai_int_type ? script_value::TYPEID_INT : base == script_value_type::jai_float_type ? script_value::TYPEID_FLOAT
		     : base == script_value_type::jai_bool_type ? script_value::TYPEID_BOOL : base == script_value_type::jai_char_type ? script_value::TYPEID_CHAR
		     : base == script_value_type::jai_string_type ? script_value::TYPEID_STRING : 0;
	} else if (e->get_type() == node_type::binary_expr) {
		const auto* b = static_cast<const binary_expr*>(e);
		const token_type op = b->op.type;
		const bool arithmetic = op == token_type::plus || op == token_type::minus || op == token_type::star || op == token_type::slash || op == token_type::percent;
		if (b->returns_bool() && b->static_operand_class >= operand_class_int_int && b->static_operand_class <= operand_class_bool_bool) { kind = script_value::TYPEID_BOOL; }   // scalar or string operands: no user operator
		else if (arithmetic && b->static_operand_class == operand_class_int_int) { kind = script_value::TYPEID_INT; }
		else if (arithmetic && op != token_type::percent && (b->static_operand_class == operand_class_float_float || b->static_operand_class == operand_class_int_float || b->static_operand_class == operand_class_float_int)) { kind = script_value::TYPEID_FLOAT; }
	}
	if (kind != script_value::TYPEID_INT && kind != script_value::TYPEID_FLOAT && kind != script_value::TYPEID_BOOL && kind != script_value::TYPEID_CHAR && kind != script_value::TYPEID_STRING) return false;
	if (!formatted) return true;
	detail::format_spec spec;
	detail::parse_format_spec(static_cast<const literal_expr*>(formatted->arguments[1].get())->value.unchecked_as_string(), spec);
	return detail::format_spec_fits(spec, kind == script_value::TYPEID_INT, kind == script_value::TYPEID_FLOAT);
}

// `s += x0 + ... + xn;` (s declared string) and `s = s + x1 + ... + xn;` (the checker typed the right side a string) onto a private local:
// one op_text_append appends each piece to the target's own node at its step. A piece is a literal, a name, or an element read that lands
// in a temp first; a name ahead of such a read that user code could rebind is snapshotted there, and no piece reaches the target, so the
// pieces read what the chain reads, in its order, and the target is the target's alone while they append. `s += template` takes any
// splice, a computed one landing in a temp: every piece ahead of the last temp makes its text quietly (quiet_text_piece), since the temps
// are evaluated before the op makes any piece's text
JAI_NOINLINE bool vm_compiler::try_emit_text_append(identifier_expr* ident, assignment_expr* assign) {
	if ((!register_source_) || !temps_active_ || !chunk_ || !chunk_->is_function_body || !callable_.active) return false;
	const bool assign_form = assign->op.type == token_type::equal;
	if ((!assign_form && assign->op.type != token_type::plus_equal) || assign->value->get_type() != node_type::binary_expr || !private_local(ident) ||
	    (assign_form && read_ahead_of(ident, assign->value.get()))) return false;
	const uint32_t slot = identifier_slot_operand(ident);
	if (slot >= k_slot_limit) return false;
	std::vector<const binary_expr*> chain;
	const expression_ptr* head = &assign->value;
	size_t joining = 0;
	while ((*head)->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(head->get())->op.type == token_type::plus) {
		const auto* b = static_cast<const binary_expr*>(head->get());
		joining += b->op.joins_text;
		chain.push_back(b);
		head = &b->left;
	}
	if (chain.empty()) return false;
	const bool joins = joining != 0;   // a template string's own chain: every link joins text
	if (joins && (joining != chain.size() || assign_form || (*head)->get_type() != node_type::literal_expr)) return false;
	std::vector<const expression_ptr*> pieces;
	if (assign_form) {
		if (assign->static_operand_class != operand_class_string_string || (*head)->get_type() != node_type::identifier_expr) return false;
		auto* h = static_cast<identifier_expr*>(head->get());
		if (h->symbol_id != ident->symbol_id || h->binding.global_qualified || identifier_slot_operand(h) != slot) return false;
		if (chain.size() == 1) {
			const node_type rt = chain[0]->right->get_type();
			if (rt == node_type::literal_expr || rt == node_type::identifier_expr) return false;   // the store appends in place itself
		}
	} else {
		const auto declared = callable_.slot_types.find(slot);
		const type_info* t = declared != callable_.slot_types.end() ? declared->second : nullptr;
		if (!t || t->is_reference() || t->base_type != script_value_type::jai_string_type) return false;
		pieces.push_back(head);
	}
	for (auto it = chain.rbegin(); it != chain.rend(); ++it) { pieces.push_back(&(*it)->right); }
	std::vector<const call_expr*> formatted(pieces.size(), nullptr);
	for (size_t k = 0; joins && k < pieces.size(); ++k) {
		if ((formatted[k] = splice_format_call(pieces[k]->get())) != nullptr) { pieces[k] = &formatted[k]->arguments[0]; }
	}
	size_t last_read = 0;   // one past the last piece that lands in a temp
	for (size_t k = 0; k < pieces.size(); ++k) {
		const expression* e = pieces[k]->get();
		if (e->get_type() == node_type::literal_expr) continue;
		if (names_slot(e, slot)) return false;
		if (e->get_type() == node_type::identifier_expr) {
			auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
			const uint32_t s = identifier_slot_operand(id);
			if ((s != k_invalid_u32 && s >= chunk_->first_temp_slot) || id->name.starts_with("weak_ptr<") || id->name.starts_with("shared_ptr<")) return false;   // a compiler temp, a type constructor
			continue;
		}
		if (!joins) return false;
		last_read = k + 1;
	}
	for (size_t k = 0; joins && k + 1 < last_read; ++k) {
		if (!quiet_text_piece(pieces[k]->get(), formatted[k])) return false;
	}
	flush_kills();   // the reads begin the statement's own instructions
	const size_t temp_mark = temp_next_;
	const auto land = [&](const expression_ptr& e, fused_operand& o) {   // by the general form's instructions
		compile_expression(e);
		const uint32_t t = static_cast<uint32_t>(temp_next_++);
		if (temp_next_ > temp_high_) { temp_high_ = temp_next_; }
		emit(opcode::op_call_temp, t);
		o = fused_operand{};
		o.slot = t;
		o.symbol = temp_symbol_index();
		o.direct = true;
	};
	text_append_proto p;
	p.reads_ip = static_cast<uint32_t>(chunk_->code.size());
	uint32_t env_reads = 0;
	for (size_t k = 0; k < pieces.size(); ++k) {
		const expression_ptr& e = *pieces[k];
		fused_operand o;
		if (e->get_type() == node_type::literal_expr) {
			o = make_fused_operand(e);
		} else if (e->get_type() == node_type::identifier_expr) {
			o = make_fused_operand(e);
			// the op reads at most three environment names through its lookup-cache roles; a name ahead of a read that may run user code keeps its place
			bool taken = false;
			for (size_t j = k + 1; !taken && j < last_read; ++j) { taken = !stays_in_place(e.get(), pieces[j]->get()); }
			if (taken || (o.slot == k_invalid_u32 && ++env_reads > 3)) {
				land(e, o);
			}
		} else {
			land(e, o);
		}
		p.pieces.push_back(std::move(o));
		if (formatted[k]) {
			p.formats.resize(k, 0u);
			p.formats.push_back(add_splice_format(formatted[k]));
		} else if (!p.formats.empty()) {
			p.formats.push_back(0u);
		}
	}
	p.symbol = add_symbol(ident->symbol_id);
	p.slot = slot;
	p.assign = assign_form;
	p.joins_text = joins;
	p.store_flags = store_flag_no_result | (ident->binding.var_declaration ? store_flag_var_target : 0u) | (assign->static_store_proof == proof_same_type ? store_flag_same_type : 0u);
	chunk_->text_append_protos.push_back(std::move(p));
	emit(opcode::op_text_append, static_cast<uint32_t>(chunk_->text_append_protos.size() - 1));
	free_temps(temp_mark);
	return true;
}

JAI_NOINLINE bool vm_compiler::compile_no_result_expression(const expression_ptr& expr) {
	if (detail::const_guarded(expr.get())) return false;   // compile_expression emits its guard first
	if (expr->get_type() == node_type::assignment_expr && compile_class_compound(std::static_pointer_cast<assignment_expr>(expr))) return true;
	// the value form and its pop; the register form appends a chain's texts to the target in place, as the shipped form does
	if (!register_source_ || expr->get_type() != node_type::assignment_expr) return false;
	auto* assign = static_cast<assignment_expr*>(expr.get());
	if (assign->first_is_var || assign->target->get_type() != node_type::identifier_expr) return false;
	auto* ident = static_cast<identifier_expr*>(assign->target.get());
	return try_emit_text_append(ident, assign) || (assign->op.type == token_type::equal && try_emit_text_builder_store(ident, assign));
}

// a node the checker stamped with a const verdict: it raises its text, or the run time walks its path, before any
// of it runs or, where the path has computed keys, behind the last of them (KEEP BYTE-PARALLEL with interpreter::const_guard_at)
JAI_NOINLINE void vm_compiler::emit_const_guard(const std::shared_ptr<ast_node>& node) {
	const const_site* site = detail::const_site_of(node.get());
	if (!site) return;
	if (site->verdict == const_raises) {
		emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::type_mismatch), add_message(site->text ? *site->text : std::string("Cannot assign to a const: it is read-only")), k_invalid_u32);
	} else if (const auto keys = detail::const_site_keys(node.get(), *site); !keys.empty()) {
		for (const expression* key : keys) { awaited_keys_.push_back({ key, node, key == keys.back() && !site->by_arguments }); }
	} else if (!site->by_arguments) {
		emit_guard(node, 0, read_only_receiver(*node, *site));
	}
}

// 1 + the local a builtin's reading method is called on (k.size()): the guard has nothing to ask while it holds no object. 0: any other call
uint32_t vm_compiler::read_only_receiver(const ast_node& node, const const_site& site) {
	if (node.get_type() != node_type::call_expr || site.argument != UINT16_MAX || node.const_use == detail::const_use_call) { return 0; }
	const expression* const callee = static_cast<const call_expr&>(node).callee.get();
	const auto* const member = callee && callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(callee) : nullptr;
	if (!member || member->is_static || !member->object || member->object->get_type() != node_type::identifier_expr || !detail::ref_write_reading_method(member->member)) { return 0; }
	return identifier_slot_operand(static_cast<identifier_expr*>(member->object.get())) + 1u;   // k_invalid_u32, no local, wraps to 0
}

void vm_compiler::emit_guard(const std::shared_ptr<ast_node>& node, uint32_t on_values, uint32_t key) {
	emit(opcode::op_const_guard, add_node(node), on_values, key);
}

JAI_NOINLINE void vm_compiler::guard_awaited_key(const expression_ptr& key) {
	for (size_t i = 0; i < awaited_keys_.size();) {   // cvs[i + 1].bump().self(): both calls wait for i + 1, the outer one first
		if (awaited_keys_[i].key != key.get()) { ++i; continue; }
		const awaited_key awaited = std::move(awaited_keys_[i]);
		awaited_keys_.erase(awaited_keys_.begin() + i);
		emit_guard(awaited.node, awaited.last ? 5 : 4, add_node(key));
	}
}

uint8_t vm_compiler::const_use_here(const ast_node* node) const {
	if (node->const_use != 0 && chunk_) [[unlikely]] { chunk_->holds_const_uses = true; }
	return uses_honored() ? node->const_use : uint8_t(0);
}

bool vm_compiler::uses_honored() const {
	return stamp_engine_ && detail::engine_access::const_writers_possible(*stamp_engine_);   // a lambda's body compiler has no engine_
}

void vm_compiler::compile_expression(const expression_ptr& expr, bool as_statement) {
	const uint8_t use = const_use_here(expr.get());
	compile_expression_value(expr, as_statement);
	// a const operand's use is judged on the value it evaluates to: the operand, then the guard over the value it left
	if (use > detail::const_use_binary && !detail::const_use_ahead(expr.get())) [[unlikely]] { emit_guard(expr, 1); }
	if (!awaited_keys_.empty()) [[unlikely]] { guard_awaited_key(expr); }
	if (expr->result_kept) [[unlikely]] { keep_result(*expr); }
	else if (expr->part_taken) [[unlikely]] { take_part(expr); }
}

// the value the code from first_ip on leaves is expr's: its last instruction, if no inner expression that ends there named it first, carries the
// kind the checker predicts of expr
void vm_compiler::note_static_kind(size_t first_ip, const expression* expr, bool drops) {
	const size_t size = chunk_->code.size();
	if (size <= first_ip) return;
	auto& table = chunk_->static_kinds;
	if (table.size() < size) { table.resize(size, 0); }
	uint8_t& row = table[size - 1];
	if (row == 0) { row = drops ? static_kind_other : expr->static_kind == static_kind_none ? static_kind_mixed : expr->static_kind; }
}

// a statement's call or plain store: what it leaves is dropped, and what it stores was an expression with a kind of its own. A compound or
// a step says alone what it wrote
static bool says_nothing_dropped(const expression* expr) {
	return expr->get_type() == node_type::call_expr ||
	       (expr->get_type() == node_type::assignment_expr && static_cast<const assignment_expr*>(expr)->op.type == token_type::equal);
}

void vm_compiler::compile_expression_value(const expression_ptr& expr, bool as_statement) {
	const chunk* const into = chunk_;
	const size_t first_ip = chunk_->code.size();
	compile_expression_value_form(expr, as_statement);
	if (register_source_ && chunk_ == into) { note_static_kind(first_ip, expr.get(), as_statement && says_nothing_dropped(expr.get())); }
	if (expr.get() == stored_.root) [[unlikely]] { guard_stored_root(); }
}

void vm_compiler::compile_expression_value_form(const expression_ptr& expr, bool as_statement) {
	stack_.guard(expr->location);
	emit_const_guard(expr);
	switch (expr->get_type()) {
	case node_type::literal_expr:
		emit(opcode::op_const, add_constant(static_cast<literal_expr*>(expr.get())->value));
		return;
	case node_type::identifier_expr: {
		const size_t ip = chunk_->code.size();
		compile_identifier_load(expr);
		note_held_read(ip, *expr);
		return;
	}
	case node_type::binary_expr:
		compile_binary(std::static_pointer_cast<binary_expr>(expr));
		return;
	case node_type::unary_expr:
		compile_unary(std::static_pointer_cast<unary_expr>(expr));
		return;
	case node_type::assignment_expr:
		compile_assignment(std::static_pointer_cast<assignment_expr>(expr), as_statement);
		return;
	case node_type::call_expr: {
		if (const auto* pure = static_cast<const call_expr*>(expr.get()); pure->pure_super) [[unlikely]] {   // KEEP BYTE-PARALLEL with interpreter::visit_call_expr_t
			chunk_->holds_super_calls = true;
			for (const auto& arg : pure->arguments) { compile_expression(arg, true); }
			if (pure->pure_default) { compile_expression(pure->pure_default, as_statement); }
			else if (!as_statement) { emit(opcode::op_null); }
			return;
		}
		if (const auto* const store = static_cast<const call_expr*>(expr.get()); store->stores_argument) [[unlikely]] {   // KEEP BYTE-PARALLEL with interpreter::visit_call_expr_t
			compile_expression(detail::class_operand(const_cast<engine&>(*engine_), store->arguments[0], true));
			emit(opcode::op_const_guard, add_node(expr), 2, 1);
			return;
		}
		if (!handle_results_.empty() && push_handle_result(static_cast<const call_expr*>(expr.get()))) return;
		compile_call(std::static_pointer_cast<call_expr>(expr));
		return;
	}
	case node_type::lambda_expr:
		compile_lambda(std::static_pointer_cast<lambda_expr>(expr));
		return;
	case node_type::ternary_expr:
		compile_ternary(static_cast<ternary_expr*>(expr.get()));
		return;
	case node_type::array_literal_expr:
		compile_array_literal(expr);
		return;
	case node_type::map_literal_expr:
		compile_map_literal(expr);
		return;
	case node_type::member_expr: {
		const size_t ip = chunk_->code.size();
		compile_member(std::static_pointer_cast<member_expr>(expr));
		note_held_read(ip, *expr);
		return;
	}
	case node_type::new_expr:
		compile_new(std::static_pointer_cast<new_expr>(expr));
		return;
	case node_type::cast_expr:
		compile_cast(std::static_pointer_cast<cast_expr>(expr));
		return;
	case node_type::include_expr:
		compile_include_expression(expr);
		return;
	case node_type::import_expr:
		compile_import_expression(expr);
		return;
	case node_type::this_expr:
		emit(opcode::op_this, static_cast<const this_expr*>(expr.get())->into_handle ? 1u : 0u);
		return;
	case node_type::super_expr:
		emit(opcode::op_super);
		return;
	case node_type::throw_expr:
		compile_throw(expr);
		return;
	case node_type::yield_expr:
		compile_yield(static_cast<yield_expr*>(expr.get()));
		return;
	default:
		unreachable_construct("this expression");
	}
}

void vm_compiler::compile_ternary_condition(const expression_ptr& cond, std::vector<size_t>& false_jumps) {
	const size_t start = chunk_->code.size();
	const size_t mark = temp_next_;
	compile_branch_condition(cond, false_jumps);
	kill_on_both_edges(take_owning_temps(start, mark), false_jumps, 0);
	temp_next_ = mark;
}

JAI_NOINLINE void vm_compiler::compile_ternary(const ternary_expr* t) {
	std::vector<size_t> false_jumps;
	compile_ternary_condition(t->condition, false_jumps);
	compile_expression(t->then_expression);
	size_t jump_end = emit(opcode::op_jump, k_invalid_u32);
	for (size_t at : false_jumps) { patch_jump(at, chunk_->code.size()); }
	compile_expression(t->else_expression);
	patch_jump(jump_end, chunk_->code.size());
}

JAI_NOINLINE void vm_compiler::compile_array_literal(const expression_ptr& expr) {
	auto* arr = static_cast<array_literal_expr*>(expr.get());
	const uint32_t places = compile_literal_operands(arr->elements);
	emit(opcode::op_array, static_cast<uint32_t>(arr->elements.size()), add_node(expr), places);
}

JAI_NOINLINE void vm_compiler::compile_map_literal(const expression_ptr& expr) {
	auto* m = static_cast<map_literal_expr*>(expr.get());
	std::vector<expression_ptr> operands;
	operands.reserve(m->entries.size() * 2);
	for (const auto& [key, value] : m->entries) {
		operands.push_back(key);
		operands.push_back(value);
	}
	const uint32_t places = compile_literal_operands(operands);
	emit(opcode::op_map, static_cast<uint32_t>(m->entries.size()), add_node(expr), places);
}

// Expression-position include: same op_include as the statement form, minus the trailing op_pop - the included file's
// result IS the expression value
JAI_NOINLINE void vm_compiler::compile_include_expression(const expression_ptr& expr) {
	const auto* inc = static_cast<const include_expr*>(expr.get());
	uint32_t path_msg = k_invalid_u32;
	uint32_t is_expr = 0;
	if (inc->path_expr) {
		compile_expression(inc->path_expr);
		is_expr = 1;
	} else {
		path_msg = add_message(inc->path);
	}
	emit(opcode::op_include, path_msg, is_expr, inc->around.empty() ? 0 : add_node(expr) + 1);
}

JAI_NOINLINE void vm_compiler::compile_import_expression(const expression_ptr& expr) {
	auto* call = static_cast<import_expr*>(expr.get());
	for (const auto& arg : call->path_exprs) { compile_expression(arg); }
	emit(opcode::op_import, add_node(expr), static_cast<uint32_t>(call->path_exprs.size()), 1);   // pushes whether a module (re)ran
}

JAI_NOINLINE void vm_compiler::compile_throw(const expression_ptr& expr) {
	auto* te = static_cast<throw_expr*>(expr.get());
	uint32_t has_value = 0;
	if (te->value) {
		compile_expression(te->value);
		has_value = 1;
	}
	emit(opcode::op_throw, has_value, add_node(expr));
}

JAI_NOINLINE void vm_compiler::compile_yield(const yield_expr* ye) {
	uint32_t has_value = 0;
	if (ye->value) {
		compile_expression(ye->value);
		has_value = 1;
	}
	const auto numbered = yield_numbers_.find(ye);
	const uint32_t site = numbered == yield_numbers_.end() ? 0u : numbered->second + 1;
	const size_t at = emit(opcode::op_yield, has_value, ye->value ? detail::classify_return_operand(ye->value.get()) : detail::return_operand_unclassified, site);
	if (site != 0) { chunk_->yield_sites.push_back({site - 1, static_cast<uint32_t>(at), resume_steps_}); }
}

// slot + 1 of the plain field a bare name of a method body names in the body's declaring class, 0 when the name is a local, a global
// spelling (::name), a type constructor, or anything but a public script field there (a method, a getter or a user accessor of the
// name, a static, a C++ property); the frame takes the slot only when its receiver lays the field out at it
uint32_t vm_compiler::this_field_slot_of(const identifier_expr* ident, bool note) {
	const class_definition* cls = member_class_;
	if (!cls || oracle_form() || !chunk_ || chunk_->member_class != cls || !ident || ident->binding.global_qualified || identifier_slot_operand(const_cast<identifier_expr*>(ident)) != k_invalid_u32) return 0;
	return this_member_field_slot(ident->symbol_id, note);
}

// a plain field `id` of a member-class body's class at its slot + 1, as this.id and the bare name both reach it; 0 when the class's
// layout does not hold it there as a plain accessible field
uint32_t vm_compiler::this_member_field_slot(uint64_t id, bool note) {
	const class_definition* cls = member_class_;
	if (!cls || oracle_form() || !chunk_ || chunk_->member_class != cls) return 0;
	if (id == UINT64_MAX || id == 0 || !symbolizer_ || !detail::member_access_allowed(cls, id, cls) || !cls->is_script_class()) return 0;
	if (!cls->find_field_declaring_class(id)) return 0;
	const uint32_t slot = cls->field_slot(id);
	if (slot == class_definition::k_no_field_slot || !cls->slot_is_plain_field(slot)) return 0;
	if (!cls->get_method(id, false).is_invalid()) return 0;
	if (const_cast<class_definition*>(cls)->find_static_field_in_chain(id) || const_cast<class_definition*>(cls)->find_static_method_in_chain(id)) return 0;
	bool listed = !note;
	for (const auto& use : chunk_->this_field_uses) { if (use.first == id) { listed = true; break; } }
	if (!listed) { chunk_->this_field_uses.emplace_back(id, slot); }
	return slot + 1;
}

// a member-class body's bare name that its class takes as no field, method or host property: its symbol, 0 for any other
uint64_t vm_compiler::name_past_fields(const identifier_expr* ident) const {
	const class_definition* cls = member_class_;
	if (!cls || oracle_form() || !chunk_ || chunk_->member_class != cls || !ident || ident->binding.global_qualified || identifier_slot_operand(const_cast<identifier_expr*>(ident)) != k_invalid_u32) return 0;
	const uint64_t id = ident->symbol_id;
	if (id == UINT64_MAX || id == 0 || !cls->is_script_class() || cls->find_cpp_base_class()) return 0;
	return cls->field_slot(id) != class_definition::k_no_field_slot || cls->chain_declares_field(id) || !cls->get_method(id, false).is_invalid() ? 0 : id;
}

// one its class takes as no static either: the frame whose receiver's class says the same reads it from the environment; listed for that verdict
bool vm_compiler::this_global_of(const identifier_expr* ident, bool note) {
	const uint64_t id = name_past_fields(ident);
	auto* const cls = const_cast<class_definition*>(member_class_);
	if (!id || cls->find_static_field_in_chain(id) || cls->find_static_method_in_chain(id)) return false;
	if (note && std::find(chunk_->this_global_uses.begin(), chunk_->this_global_uses.end(), id) == chunk_->this_global_uses.end()) { chunk_->this_global_uses.push_back(id); }
	return true;
}

// one that is a static field of its class, which answers ahead of the receiver's own statics: listed for the same verdict
bool vm_compiler::this_static_of(const identifier_expr* ident) {
	const uint64_t id = name_past_fields(ident);
	auto* const cls = const_cast<class_definition*>(member_class_);
	if (!id || !cls->find_static_field_in_chain(id) || cls->find_static_method_in_chain(id) || !detail::member_access_allowed(cls, id, cls)) return false;
	if (auto& uses = chunk_->this_static_fields; std::find(uses.begin(), uses.end(), id) == uses.end()) { uses.push_back(id); }
	return true;
}

// the class whose static method a bare callee names, null for none: the class of a static's plain function (chunk::static_body), or a method
// body's where the name is nothing else of it, which the frame's receiver answers for (chunk::this_static_uses)
const class_definition* vm_compiler::bare_static_class(const identifier_expr* ident) const {
	if (oracle_form() || !chunk_|| ident->binding.global_qualified || ident->binding.slot_index != SIZE_MAX || identifier_slot_operand(const_cast<identifier_expr*>(ident)) != k_invalid_u32) return nullptr;
	auto* cls = const_cast<class_definition*>(chunk_->statics.plain_in ? chunk_->statics.cls : chunk_->member_class);
	const uint64_t id = ident->symbol_id;
	if (!cls || id == UINT64_MAX || id == 0 || !cls->is_script_class() || !cls->find_static_method_in_chain(id) || cls->find_static_field_in_chain(id)) return nullptr;
	if (!chunk_->statics.plain_in && (cls->find_cpp_base_class() || cls->field_slot(id) != class_definition::k_no_field_slot || cls->chain_declares_field(id) || !cls->get_method(id, false).is_invalid())) return nullptr;
	return cls;
}

// this.m(args) where m is a method of the body's class and nothing else of it: compiled as the bare call, whose callee is the same method of the same receiver
bool vm_compiler::calls_own_method(const call_expr& call) const {
	if (!register_source_ || !chunk_ || !member_class_ || chunk_->member_class != member_class_ || call.callee->get_type() != node_type::member_expr || call.callee->const_use) return false;
	const auto& member = static_cast<const member_expr&>(*call.callee);
	const uint64_t id = member.member_id;
	auto* const cls = const_cast<class_definition*>(member_class_);
	return !member.is_static && !member.null_safe && member.object && member.object->get_type() == node_type::this_expr && id != UINT64_MAX && id != 0 &&
	       cls->is_script_class() && !cls->find_cpp_base_class() && !cls->get_method(id, false).is_invalid() && !cls->chain_declares_field(id) && cls->field_slot(id) == class_definition::k_no_field_slot &&
	       !cls->find_static_field_in_chain(id) && !cls->find_static_method_in_chain(id) && !detail::getter_answers(cls, id) && detail::member_access_allowed(cls, id, cls) && detail::op_slot_for_name(member.member) == detail::op_slot::none;
}

bool vm_compiler::program_read_proven(const class_definition* cls, uint64_t id, const engine* eng, string_symbolizer* names) {
	if (!cls || !eng || !names || !cls->is_script_class() || cls->find_cpp_base_class()) return false;
	// a user accessor's name no class declares unless it was interned: looked up, never interned (a compile in a region interns nothing)
	const std::string member(names->get_string(id));
	const std::optional<uint64_t> getter = names->find("_get_" + member), setter = names->find("_set_" + member);
	auto takes = [&](const class_definition* cd) {
		return cd->field_slot(id) != class_definition::k_no_field_slot || cd->chain_declares_field(id) || cd->method_ptr(id) != nullptr ||
		       !cd->get_method(id, false).is_invalid() || const_cast<class_definition*>(cd)->find_static_field_in_chain(id) ||
		       const_cast<class_definition*>(cd)->find_static_method_in_chain(id) || (getter && cd->user_accessor(*getter)) || (setter && cd->user_accessor(*setter));
	};
	if (takes(cls)) return false;
	const auto family = cls->class_family();
	return std::none_of(family.begin() + 1, family.end(), [&](const class_definition* cd) { return !cd->is_script_class() || cd->find_cpp_base_class() || takes(cd); });
}

const script_value* vm_compiler::program_const_cell(const engine& a_engine, uint64_t id, bool a_marked) {
	using access = detail::engine_access;
	engine& eng = const_cast<engine&>(a_engine);
	const std::shared_ptr<environment> root = access::get_global_environment(eng);
	const script_value* cell = root ? root->get_own_value_ptr(id) : nullptr;
	if (!cell || (a_marked && !access::const_cell(eng, cell)) || root->declaring_units(id).size() > 1) return nullptr;
	const type_info* stamp = cell->type_info_raw();
	switch (cell->raw_storage_index()) {
	case script_value::TYPEID_INT: return stamp == access::get_type_info_int(eng) ? cell : nullptr;
	case script_value::TYPEID_FLOAT: return stamp == access::get_type_info_float(eng) ? cell : nullptr;
	case script_value::TYPEID_BOOL: return stamp == access::get_type_info_bool(eng) ? cell : nullptr;
	default: return nullptr;
	}
}

JAI_NOINLINE void vm_compiler::compile_identifier_load(const expression_ptr& expr) {
	auto* ident = static_cast<identifier_expr*>(expr.get());
	uint32_t flags = 0;
	if (ident->binding.global_qualified) {
		flags |= load_flag_global_only;
	}
	if (!ident->name.empty() && (ident->name.front() == 'w' || ident->name.front() == 's') &&
	    (ident->name.find("weak_ptr<") == 0 || ident->name.find("shared_ptr<") == 0)) {
		flags |= load_flag_type_ctor;
	}
	const uint32_t symbol = add_symbol(ident->symbol_id);
	const size_t ip = emit(opcode::op_load, identifier_slot_operand(ident), symbol, flags);
	note_ident_node(ip, expr);
	if (!(flags & load_flag_type_ctor)) { note_bare_name(ip, ident, symbol); }
}

void vm_compiler::note_this_field(size_t ip, const identifier_expr* ident) { note_this_slot(ip, this_field_slot_of(ident)); }

void vm_compiler::note_this_slot(size_t ip, uint32_t slot) {
	if (!slot) return;
	auto& table = chunk_->this_field_slots;
	if (table.size() <= ip) { table.resize(ip + 1, 0); }
	table[ip] = slot;
}

// what the bare name an instruction reads or writes is to the body's class: a plain field, at its slot, or a static field or a name past the
// members, at the symbol the instruction gives it
void vm_compiler::note_bare_name(size_t ip, const identifier_expr* ident, uint32_t symbol) {
	note_this_field(ip, ident);
	const bool past = this_global_of(ident);
	if (!past && !this_static_of(ident)) return;
	auto& table = chunk_->this_global_ips;
	if (table.size() <= ip) { table.resize(ip + 1, 0); }
	table[ip] = (symbol + 1) | (past ? 0 : chunk::k_names_static);
}

void vm_compiler::note_ident_node(size_t ip, const expression_ptr& ident) {
	if (identifier_slot_operand(static_cast<identifier_expr*>(ident.get())) != k_invalid_u32) {
		return;
	}
	auto& table = chunk_->ident_nodes;
	if (table.size() <= ip) {
		table.resize(ip + 1, k_invalid_u32);
	}
	table[ip] = add_node(ident);
}

fused_operand vm_compiler::make_fused_operand(const expression_ptr& e) {
	fused_operand out = make_fused_operand(e.get());
	if (e->get_type() == node_type::identifier_expr && out.slot == k_invalid_u32) {
		out.ident_node = add_node(e);
	}
	return out;
}

// Finalize chunk metadata read directly by the single-loop dispatcher:
//  1) mark op_iter_next cursor-eligible loops (consumed by exec_iter_next / close_iter_cursor_mark)
//  2) pre-size member_ic when the chunk has any member op so hot inline paths index member_ic[ip] unchecked
void vm_compiler::finalize_chunk_rows(chunk& c) {
	place_kept_slots(c);
	auto& code = c.code;
	bool has_member = false;
	for (size_t ip = 0; ip < code.size(); ++ip) {
		vm_instruction& ins = code[ip];
		const opcode o = ins.op;
		if (o == opcode::op_iter_next) {
			ins.lean = (!oracle_form() && ip + 1 < code.size() && code[ip + 1].op == opcode::op_jump_if_false && ins.a < c.iter_protos.size() &&
			            iter_cursor_row_admits(c.iter_protos[ins.a])) ? 1u : 0u;
		} else {
			ins.lean = 0;
			if (!has_member && (o == opcode::op_get_member || o == opcode::op_set_member)) {
				has_member = true;
			}
		}
	}
	if (has_member && c.member_ic.size() < code.size()) { c.member_ic.resize(code.size()); }
	for (chunk::held_read& read : c.held_reads) {
		read.constant = static_cast<uint32_t>(c.constants.size());
		c.constants.push_back(std::move(read.value));
	}
	c.refresh_hot_ptrs();
}

// a declared type whose slot holds a primitive at every point: a unary or an intrinsic over such a slot runs no user operator or conversion
static bool primitive_declared_type(const type_info* t) {
	return t && (t->base_type == script_value_type::jai_int_type || t->base_type == script_value_type::jai_float_type || t->base_type == script_value_type::jai_bool_type);
}

// a compiler temp's name (vm_compiler::temp_name): a value, never an lvalue a reference parameter binds
bool vm_compiler::temp_value(const expression* e) const {
	return temp_name_id_ != 0 && e && e->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(e)->symbol_id == temp_name_id_;
}

// a frame slot no reference or capture in the body reaches: a value declaration (not a reference). It may stay an in-op operand, resolved
// inside its operation, ahead of whatever cannot write it (stays_in_place): a function it was passed to may have kept its reference
bool vm_compiler::private_local(const expression* e) {
	if (!e || e->get_type() != node_type::identifier_expr) return false;
	auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
	if (id->binding.global_qualified || id->binding.reference_declaration) return false;
	const uint32_t slot = identifier_slot_operand(id);
	return slot != k_invalid_u32 && callable_.escaping.count(slot) == 0;
}

// the variable whose own storage a reference to the expression reaches: `v`, or `v.x` where v may hold a math value (its component lies in it)
static const identifier_expr* referenced_variable(const expression* e) {
	if (e && e->get_type() == node_type::member_expr) {
		const auto* m = static_cast<const member_expr*>(e);
		e = m->is_static || m->null_safe || !detail::math::any_component_name(m->member) ? nullptr : m->object.get();
	}
	return e && e->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(e) : nullptr;
}

// the name a method call's receiver is, declared a string, an array or a map (name_binding::declared_value); null for any other call
static const identifier_expr* declared_container_receiver(const call_expr* call) {
	const auto* m = call->callee && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
	if (!m || m->is_static || !m->object || m->object->get_type() != node_type::identifier_expr) return nullptr;
	const auto* receiver = static_cast<const identifier_expr*>(m->object.get());
	const type_info* t = receiver->binding.declared_value;
	return detail::transient_read_marker::container_type(t) ? receiver : nullptr;
}

// evaluating the operand may run a function, an operator or an accessor, or write a container (transient_read_marker::callout_free); the methods named below
// only read theirs: one that writes (pop, remove, erase) may take away what a reference names, and never joins them
static bool runs_code(const expression* e) {
	if (detail::transient_read_marker::callout_free<true>(e)) return false;
	if (e->get_type() != node_type::call_expr) return true;
	const auto* call = static_cast<const call_expr*>(e);
	if (!declared_container_receiver(call) || !call->arguments.empty()) return true;
	const std::string_view method = static_cast<const member_expr*>(call->callee.get())->member;
	return method != "size" && method != "length" && method != "empty" && method != "back" && method != "front";
}

uint32_t vm_compiler::referenced_slot(const expression* e) {
	const identifier_expr* name = referenced_variable(e);
	return name ? identifier_slot_operand(const_cast<identifier_expr*>(name)) : k_invalid_u32;
}

void vm_compiler::lend(const expression* source) {
	if (const uint32_t slot = referenced_slot(source); slot != k_invalid_u32) { callable_.lent.insert(slot); }
}

using detail::declared_names;

static bool handle_type(const type_info* t) { return t && t->base_type == script_value_type::jai_shared_ptr_type; }

// the class of the value, or of the object the handle reaches; null where the engine knows none (yet)
static std::shared_ptr<class_definition> class_reached(const type_info* t, const engine* eng) {
	if (handle_type(t)) { t = t->element_type().get(); }
	return !t || t->base_type != script_value_type::jai_object_type || t->is_enum ? nullptr : detail::engine_access::get_class_definition(eng, t->type_name);
}

// What the checker read of the class's members, its bases' among them, is what they are
static bool settled(const class_definition& cls, const declared_names& declared) {
	const auto& bases = cls.get_parent_classes();
	return declared.settled(cls.get_type_id()) && std::all_of(bases.begin(), bases.end(), [&](const auto& base) { return !base || settled(*base, declared); });
}

// The number, bool or char of a const that a read names, where the const holds it as a function's code is compiled: the program's, a namespace's, a
// class's, an enum's value and the library's own (math::pi). The code rests on what the read names: a declaration of one again, or one that runs
// again and gives another value, drops it (vm_backend::drop_outdated_code)
std::optional<script_value> vm_compiler::held_const(const expression& read) const {
	if (!register_source_ || !engine_ || !callable_.active || program_region_) { return std::nullopt; }
	engine& eng = const_cast<engine&>(*engine_);
	const declared_names& names = detail::engine_access::declared_names(eng);
	if (read.get_type() == node_type::identifier_expr) {
		const auto& name = static_cast<const identifier_expr&>(read);
		if (name.binding.is_local() || identifier_slot_operand(const_cast<identifier_expr*>(&name)) != k_invalid_u32) { return std::nullopt; }
		const auto held = [](const script_value* cell) { return cell && detail::foldable_const(*cell) ? std::optional<script_value>(*cell) : std::nullopt; };   // a const T& names another value, which may change
		const uint64_t id = name.symbol_id;
		if (auto* const scope = const_cast<class_definition*>(member_class_ ? member_class_ : chunk_->statics.cls); scope && !name.binding.global_qualified && scope->is_const_static(id)) {
			if (names.in_block(id) || !settled(*scope, names) || !static_receiver_type(&name)) { return std::nullopt; }
			keep(id);
			keep(declared_names::member(id));
			return held(scope->find_static_field_in_chain(id));
		}
		const environment* const root = detail::engine_access::get_global_environment(eng).get();
		const environment* at = root;
		if (name.binding.is(name_binding::constant) || name.binding.is(name_binding::program) || name.binding.global_qualified) {
			if (root->declared_by_several_units(id)) { return std::nullopt; }
		} else {   // a namespace's function reads the namespace's own names ahead of the program's
			if (!runs_in_ || member_class_ || chunk_->function_name == "<lambda>") { return std::nullopt; }
			for (at = runs_in_; at != root && !const_cast<environment*>(at)->get_own_value_ptr(id); at = at->parent_raw()) { if (at->waits_for(id) || !at->parent_raw()) { return std::nullopt; } }
			if (at == root) { return std::nullopt; }
		}
		const script_value* const cell = const_cast<environment*>(at)->get_own_value_ptr(id);
		return cell && detail::engine_access::const_cell(eng, cell) && rests_on_name(name) ? held(cell) : std::nullopt;
	}
	const auto& member = static_cast<const member_expr&>(read);
	if (const script_value* const number = detail::math_constant(eng, member)) {
		keep(*symbolizer_->find(member.member));
		return *number;
	}
	std::optional<script_value> result = scoped_const(eng, member, nullptr);
	if (!result || (!member.is_static && (!member.enum_constant || !rests_on(member.object.get())))) { return std::nullopt; }   // E.v by a local or a member of the name E is that one's v
	keep(*symbolizer_->find(detail::static_path_of(member.object.get())));
	keep(member.member_id);
	keep(declared_names::member(member.member_id));
	return result;
}

void vm_compiler::note_held_read(size_t ip, const expression& read) {
	const std::vector<vm_instruction>& code = chunk_->code;
	const bool wide = code.size() == ip + 2 && code[ip].op == opcode::op_load && code[ip + 1].op == opcode::op_get_member;
	if (!wide && (code.size() != ip + 1 || (code[ip].op != opcode::op_load && code[ip].op != opcode::op_get_static))) { return; }
	if (const auto held = held_const(read)) { chunk_->held_reads.push_back({ static_cast<uint32_t>(ip), 0, wide, stamped_constant(*held) }); }
}

std::optional<script_value> vm_compiler::scoped_const(const engine& a_engine, const member_expr& read, environment* from) {
	using access = detail::engine_access;
	engine& eng = const_cast<engine&>(a_engine);
	const string_symbolizer& symbols = *access::get_symbolizer(eng);
	const std::string path = read.object ? detail::static_path_of(read.object.get()) : std::string();
	const auto path_id = symbols.find(path);
	if (!path_id || path.empty() || read.member_id == UINT64_MAX) { return std::nullopt; }
	const auto folds = [](const script_value* cell) { return cell && detail::foldable_const(*cell) ? std::optional<script_value>(*cell) : std::nullopt; };
	const auto& spaces = access::script_namespaces(eng);
	if (const auto space = spaces.find(*path_id); read.is_static && space != spaces.end() && space->second) {   // E.v reads the enum of its name: a namespace of that name is E::v's
		const script_value* const cell = space->second->functions.count(read.member_id) || !space->second->scope ? nullptr : space->second->scope->get_own_value_ptr(read.member_id);
		return cell && access::const_cell(eng, cell) ? folds(cell) : std::nullopt;
	}
	if (const auto cls = access::get_class_definition(eng, path)) {
		access_level level{};
		if (!read.is_static || (cls->chain_has_nonpublic() && cls->find_nonpublic_declarer(read.member_id, level)) || !cls->static_method_in_chain(read.member_id).is_null() ||
		    !cls->is_const_static(read.member_id)) { return std::nullopt; }
		return folds(cls->find_static_field_in_chain(read.member_id));
	}
	// the value a program-scope enum's const map holds, or a namespace's (one declared in a function or a block is the scope's)
	const script_value* cell = nullptr;
	if (read.object->get_type() != node_type::identifier_expr) {
		cell = detail::namespace_enum_cell(eng, path, symbols);
	} else if (access::is_enum_name(eng, *path_id)) {
		cell = access::get_global_environment(eng)->get_value_ptr(*path_id);
		if (!static_cast<const identifier_expr*>(read.object.get())->binding.global_qualified &&
		    (access::declared_names(eng).in_block(*path_id) || (from && from->get_value_ptr(*path_id) != cell))) { return std::nullopt; }
	}
	if (!cell || !access::const_cell(eng, cell) || cell->deref().raw_storage_index() != script_value::TYPEID_MAP) { return std::nullopt; }
	const auto& values = cell->deref().as_map();
	const auto value = values.find(map_string_key_probe{ read.member });
	return value != values.end() && value->second.raw_storage_index() == script_value::TYPEID_INT ? std::optional<script_value>(value->second) : std::nullopt;
}

static bool same_type(const type_info* a, const type_info* b) { return a == b || (a && b && a->equals(*b)); }

static bool taken_alike(const function_decl& a, const function_decl& b) {
	return detail::same_signature(a.parameters, b.parameters) && a.is_coroutine == b.is_coroutine && same_type(a.return_type.get(), b.return_type.get()) &&
	       std::equal(a.parameters.begin(), a.parameters.end(), b.parameters.begin(), [](const parameter& x, const parameter& y) { return x.follows_argument == y.follows_argument; });
}

template <class Table>
static const function_decl* only_overload(const Table& table, uint64_t id) {
	const auto own = table.find(id);
	return own != table.end() && own->second.size() == 1 ? own->second.front().get() : nullptr;
}

static bool field_or_getter(const class_definition& cd, uint64_t id, const string_symbolizer& symbols) {
	return (cd.is_script_class() && cd.field_slot(id) != class_definition::k_no_field_slot) || (cd.has_property_getters() && cd.method_ptr(symbols.get_getter_id_with_view(id).first));
}

static bool static_member(const class_definition& cd, uint64_t id) {
	auto& cls = const_cast<class_definition&>(cd);
	return cls.find_static_field_in_chain(id) || cls.find_static_method_in_chain(id);
}

// The one method a script class answers the name with, its own or a base's (null: none, or several)
static const function_decl* only_method(const class_definition& cd, uint64_t id) {
	const script_value* const held = cd.is_script_class() ? cd.method_ptr(id) : nullptr;
	const script_method_dispatch* const dispatch = held ? detail::method_dispatch_of(*held) : nullptr;
	return dispatch && dispatch->cls ? only_overload(dispatch->cls->script_method_overloads(), dispatch->name_id) : nullptr;
}

// The overloads a script class answers the name with, its own or a base's (null: none)
static const std::vector<std::shared_ptr<function_decl>>* method_overloads(const class_definition& cd, uint64_t id) {
	const script_value* const held = cd.is_script_class() ? cd.method_ptr(id) : nullptr;
	const script_method_dispatch* const dispatch = held ? detail::method_dispatch_of(*held) : nullptr;
	if (!dispatch || !dispatch->cls) { return nullptr; }
	const auto own = dispatch->cls->script_method_overloads().find(dispatch->name_id);
	return own != dispatch->cls->script_method_overloads().end() ? &own->second : nullptr;
}

static const function_decl* only_static_method(const class_definition& cd, uint64_t id) {
	const script_value* const held = const_cast<class_definition&>(cd).find_static_method_in_chain(id);
	const auto* const dispatch = held && held->is_function() ? held->unchecked_as_function().target<script_static_method_dispatch>() : nullptr;
	return dispatch && dispatch->cls ? only_overload(dispatch->cls->script_static_method_overloads(), dispatch->name_id) : nullptr;
}

// What the checker found a callee or a receiver to be may be compiled in where each thing read for it, but a local, is the one it found: a member
// what its class and those derived from it declare it, whatever another class calls its own, and any other name, or a member of what has no
// class here, of one declaration in the engine (detail::declared_names). The code keeps the classes and the names: a later declaration that
// changes one drops it (vm_backend::drop_outdated_code). A lambda's that may read a captured name by name rests on none
bool vm_compiler::rests_on(const expression* read) const {
	switch (read->get_type()) {
		case node_type::this_expr:
		case node_type::literal_expr: return true;
		case node_type::identifier_expr: {
			const auto& name = static_cast<const identifier_expr&>(*read);
			return name.binding.slot_index != SIZE_MAX || rests_on_name(name);
		}
		case node_type::binary_expr: {
			const auto& element = static_cast<const binary_expr&>(*read);
			if (!element.proven_operator.expired()) { return operator_taken(element) != nullptr; }
			return element.op.type == token_type::left_bracket && rests_on(element.left.get());
		}
		case node_type::call_expr: {
			if (argument_taker(*read)) { return true; }
			const expression* const callee = static_cast<const call_expr&>(*read).callee.get();
			const auto* const member = callee->get_type() == node_type::member_expr && !static_cast<const member_expr*>(callee)->is_static ? static_cast<const member_expr*>(callee) : nullptr;
			const auto* const own = callee->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(callee) : nullptr;
			std::shared_ptr<class_definition> held;
			const class_definition* const cls = member ? class_of(member->object.get(), held) : own && engine_ && own->binding.slot_index == SIZE_MAX && !own->binding.global_qualified ? member_class_ : nullptr;
			const function_decl* const method = cls ? only_method(*cls, member ? member->member_id : own->symbol_id) : nullptr;
			if (method && settled(*cls, detail::engine_access::declared_names(*engine_)) && (!member || rests_on(member->object.get())) && answers_as(*cls, *method)) { return true; }
			return rests_on(callee);
		}
		case node_type::member_expr: {
			const auto& member = static_cast<const member_expr&>(*read);
			const type_info* declared = nullptr;
			std::shared_ptr<class_definition> held;
			if (!member.is_static) {
				if (!rests_on(member.object.get())) { return false; }
				const class_definition* const cls = class_of(member.object.get(), held);
				return (cls && settled(*cls, detail::engine_access::declared_names(*engine_)) && plain_field(*cls, member.member_id, declared)) || keeps({declared_names::member(member.member_id)});
			}
			held = engine_ ? detail::engine_access::get_class_definition(engine_, detail::static_path_of(member.object.get())) : nullptr;
			if (held && settled(*held, detail::engine_access::declared_names(*engine_)) && static_receiver_type(read)) { return true; }
			const uint64_t in_class = declared_names::member(member.member_id);
			return engine_ && !(detail::engine_access::declared_names(*engine_).script_declares(in_class) && detail::engine_access::declared_names(*engine_).script_declares(member.member_id)) &&
			       keeps({member.member_id, in_class});
		}
		default: return false;
	}
}

// A bare name without a slot: a function's own code finds the program's, a class's its members first. An initializer's or a program's own
// code may stand in either, and so may a lambda's
bool vm_compiler::rests_on_name(const identifier_expr& name, uint64_t overloaded) const {
	const uint64_t id = name.symbol_id;
	const class_definition* const scope = member_class_ ? member_class_ : chunk_->statics.cls;
	const bool field = name.binding.declared_origin == name_binding::origin_field || name.binding.is(name_binding::field);
	const bool in_lambda = !scope && chunk_->function_name == "<lambda>";
	if (name.binding.global_qualified || (!scope && !in_lambda && !chunk_->statics.declared_inside && callable_.active && !program_region_ && !name_slots_ && !field)) { return keeps({id}, overloaded); }
	if (!engine_) { return false; }
	const declared_names& names = detail::engine_access::declared_names(*engine_);
	const bool program = name.binding.is(name_binding::program);
	if (scope) {
		const type_info* declared = nullptr;
		const bool stands = settled(*scope, names);
		if (field ? stands && member_class_ && plain_field(*scope, id, declared) : stands && static_receiver_type(&name)) { return true; }
		if (!field && program_read_proven(scope, id, engine_, symbolizer_)) {
			return whole_line(*scope, [](const class_definition&, bool) { return true; }) && keeps({id}, overloaded);
		}
	}
	return !(names.script_declares(declared_names::member(id)) && (in_lambda || program || names.script_declares(id))) && keeps({id, declared_names::member(id)}, overloaded);
}

// The function, static method or constructor of the call is the one the checker resolved
bool vm_compiler::rests_on_function(const function_decl& taker, const expression& callee, bool overloaded) const {
	if (!engine_) { return false; }
	const declared_names& declared = detail::engine_access::declared_names(*engine_);
	const auto of_class = [&](const class_definition& cls, uint64_t id, bool named) {   // a bare name is a derived class's own member first
		const function_decl* const here = only_static_method(cls, id);
		return here && taken_alike(*here, taker) &&
		       whole_line(cls, [&](const class_definition& cd, bool) { return named || (!field_or_getter(cd, id, *symbolizer_) && !cd.method_ptr(id) && only_static_method(cd, id) == here); });
	};
	if (callee.get_type() != node_type::member_expr) {
		const auto* const bare = callee.get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(&callee) : nullptr;
		const class_definition* const scope = member_class_ ? member_class_ : chunk_->statics.cls;
		if (taker.is_static && bare && !bare->binding.global_qualified && scope) { return of_class(*scope, bare->symbol_id, false); }
		const uint64_t among = overloaded ? taker.name_id : UINT64_MAX;
		return (overloaded || declared.one(taker.name_id, taker)) && keeps({taker.name_id}, among) && (callee.get_type() != node_type::identifier_expr || rests_on_name(static_cast<const identifier_expr&>(callee), among));
	}
	const auto& member = static_cast<const member_expr&>(callee);
	if (const auto cls = detail::engine_access::get_class_definition(engine_, detail::static_path_of(member.object.get()))) {
		if (of_class(*cls, member.member_id, true)) {
			keep(member.member_id);   // a namespace of the class's name may declare it
			return true;
		}
	} else if (!taker.is_static && (overloaded || declared.one(taker.name_id, taker))) {
		return keeps({taker.name_id, member.member_id}, overloaded ? taker.name_id : UINT64_MAX);
	}
	const uint64_t name = declared_names::member(taker.name_id);
	return declared.one(name, taker) && keeps({name, declared_names::member(member.member_id), member.member_id});
}

const class_definition* vm_compiler::class_of(const expression* object, std::shared_ptr<class_definition>& held) const {
	if (!engine_ || object->get_type() == node_type::this_expr) { return engine_ ? member_class_ : nullptr; }
	const type_info* t = nullptr;
	if (object->get_type() == node_type::identifier_expr || object->get_type() == node_type::member_expr) {
		t = receiver_route_of(object).type;
		if (const auto* const member = !t && object->get_type() == node_type::member_expr && !static_cast<const member_expr*>(object)->is_static ? static_cast<const member_expr*>(object) : nullptr) {
			std::shared_ptr<class_definition> owner;   // a field of what a call gave: no path a receiver is found again by
			const class_definition* const cls = class_of(member->object.get(), owner);
			if (!cls || !plain_field(*cls, member->member_id, t)) { t = nullptr; }
		}
	} else if (object->get_type() == node_type::call_expr) {
		t = made_type(*object);
	} else if (object->get_type() == node_type::binary_expr && !static_cast<const binary_expr*>(object)->proven_operator.expired()) {
		const auto fn = operator_taken(*static_cast<const binary_expr*>(object));
		t = fn ? fn->return_type.get() : nullptr;
	} else if (object->get_type() == node_type::binary_expr) {   // an element, an entry
		const type_info* const container = static_cast<const binary_expr*>(object)->subscript_container;
		if (container && (container->is_array() || container->is_map()) && !container->type_params.empty()) { t = container->type_params.back().get(); }
	}
	held = class_reached(t, engine_);
	return held.get();
}

// The class and every class derived from it answer the name with one method that takes its arguments, and gives its result, as this one does;
// overloaded: with the class's overloads, this one among them
bool vm_compiler::answers_as(const class_definition& cls, const function_decl& method, bool overloaded) const {
	const auto* const overloads = overloaded ? method_overloads(cls, method.name_id) : nullptr;
	return whole_line(cls, [&](const class_definition& cd, bool) {
		if (overloaded) {
			const auto* const here = field_or_getter(cd, method.name_id, *symbolizer_) || static_member(cd, method.name_id) ? nullptr : method_overloads(cd, method.name_id);
			return here && overloads && here->size() == overloads->size() && std::any_of(here->begin(), here->end(), [&](const auto& fn) { return taken_alike(*fn, method); }) &&
			       std::all_of(here->begin(), here->end(), [&](const auto& fn) { return std::any_of(overloads->begin(), overloads->end(), [&fn](const auto& own) { return detail::same_signature(fn->parameters, own->parameters); }); });
		}
		const function_decl* const here = field_or_getter(cd, method.name_id, *symbolizer_) || static_member(cd, method.name_id) ? nullptr : only_method(cd, method.name_id);
		return here && taken_alike(*here, method);
	});
}

bool vm_compiler::keeps(const std::vector<uint64_t>& names, uint64_t overloaded) const {
	if (!engine_ || (chunk_->function_name == "<lambda>" && !chunk_->owner_body->captures_in_slots)) { return false; }
	const detail::declared_names& declared = detail::engine_access::declared_names(*engine_);
	for (const uint64_t id : names) { if (!(id == overloaded ? declared.settled(id) : declared.one(id))) { return false; } }
	for (const uint64_t id : names) { keep(id); }
	return true;
}

void vm_compiler::keep(uint64_t name) const {
	std::vector<uint64_t>& kept = chunk_->rests_on;
	if (std::find(kept.begin(), kept.end(), name) == kept.end()) { kept.push_back(name); }
}

// The type the checker read of an argument stands as long as each name in it does
bool vm_compiler::type_rests_on(const expression* argument) const {
	switch (argument->get_type()) {
	case node_type::binary_expr: {
		const auto& operation = static_cast<const binary_expr&>(*argument);
		if (!operation.proven_operator.expired()) { return operator_taken(operation) != nullptr; }
		return operation.op.type == token_type::left_bracket ? rests_on(argument) : type_rests_on(operation.left.get()) && type_rests_on(operation.right.get());
	}
	case node_type::unary_expr: {
		const auto& operation = static_cast<const unary_expr&>(*argument);
		return operation.proven_operator.expired() && type_rests_on(operation.operand.get());
	}
	case node_type::ternary_expr: {
		const auto& choice = static_cast<const ternary_expr&>(*argument);
		return type_rests_on(choice.then_expression.get()) && type_rests_on(choice.else_expression.get());
	}
	case node_type::cast_expr: return !static_cast<const cast_expr&>(*argument).by_reference;
	case node_type::new_expr: return argument_taker(*argument) != nullptr;
	case node_type::call_expr: {
		const auto& call = static_cast<const call_expr&>(*argument);
		if (argument_taker(call)) { return true; }
		return call.callee->get_type() == node_type::member_expr && detail::math_intrinsic_for_call(static_cast<const member_expr*>(call.callee.get())) != detail::math_fn::none &&
		       std::all_of(call.arguments.begin(), call.arguments.end(), [this](const expression_ptr& a) { return type_rests_on(a.get()); });
	}
	default: return rests_on(argument);
	}
}

// The one of f's overloads, or of a method's, the checker settled for the arguments' types (call_expr::settled_overload), where one text declares them all and what it
// read of the arguments stands: their names, and that an object of a class derived from a parameter's counts it as its base (base_distance)
std::shared_ptr<const function_decl> vm_compiler::settled_overload(const call_expr& call) const {
	std::shared_ptr<const function_decl> result = call.settled_overload.lock();
	if (!result || oracle_form() || !engine_ || !call.callee) { return nullptr; }
	if (call.callee->get_type() == node_type::identifier_expr && static_cast<const identifier_expr&>(*call.callee).binding.slot_index != SIZE_MAX) { return nullptr; }
	if (!std::all_of(call.arguments.begin(), call.arguments.end(), [this](const expression_ptr& a) { return type_rests_on(a.get()); })) { return nullptr; }
	for (size_t i = 0; i < call.arguments.size() && i < result->parameters.size(); ++i) {
		const type_info* const t = result->parameters[i].type.get();
		if (!t || t->is_enum || (t->base_type != script_value_type::jai_object_type && !handle_type(t))) { continue; }
		const auto cls = class_reached(t, engine_);
		if (!cls || !whole_line(*cls, [&](const class_definition& cd, bool) { return base_distance(&cd, cls->get_name()) != SIZE_MAX; })) { return nullptr; }
	}
	const auto* const member = call.callee->get_type() == node_type::member_expr && !static_cast<const member_expr&>(*call.callee).is_static ? static_cast<const member_expr*>(call.callee.get()) : nullptr;
	std::shared_ptr<class_definition> held;
	const class_definition* const cls = member ? class_of(member->object.get(), held) : member_class_;
	const auto* const own = cls ? method_overloads(*cls, result->name_id) : nullptr;
	if (own && std::any_of(own->begin(), own->end(), [&result](const auto& fn) { return fn->body == result->body; })) {   // a method
		const bool made = member && member->object->get_type() == node_type::binary_expr && !static_cast<const binary_expr&>(*member->object).proven_operator.expired();   // class_of asked it whole
		return settled(*cls, detail::engine_access::declared_names(*engine_)) && (!member || (!member->null_safe && (made || rests_on(member->object.get())))) && answers_as(*cls, *result, /*overloaded=*/true) ? result : nullptr;
	}
	return !member && detail::engine_access::declared_names(*engine_).settled(result->name_id) && rests_on_function(*result, *call.callee, /*overloaded=*/true) ? result : nullptr;
}

template <typename Find>
std::shared_ptr<const function_decl> vm_compiler::known_taker(const expression_ptr& base, const expression_ptr& right, std::shared_ptr<const function_decl> proven, Find&& find) const {
	if (const auto known = takers_.find(base.get()); known != takers_.end()) {
		const taker_answer& answer = known->second;
		if (answer.right == right && answer.code == chunk_ && answer.proven == proven) { return answer.taker; }
	}
	const takers_open open{*this};
	auto result = find();
	if (takers_asked_ > 1) { takers_.insert_or_assign(base.get(), taker_answer{base, right, chunk_, std::move(proven), result}); }
	return result;
}

// The operator the checker proved for the operation, where what it read stands as a settled overload's call does
std::shared_ptr<const function_decl> vm_compiler::operator_taken(const binary_expr& b) const {
	const auto fn = b.proven_operator.lock();
	if (!fn || !engine_) { return nullptr; }
	return known_taker(b.left, b.right, fn, [&] {
		const auto call = operator_call(b);
		call->settled_overload = fn;
		return settled_overload(*call);
	});
}

// The program, or a namespace, has the overload already: a call that runs between two declarations of a name enters one that stands there, which
// may take an argument otherwise
bool vm_compiler::overload_declared(const function_decl& overload) const {
	const auto program = detail::engine_access::get_global_environment(*engine_);
	const script_value* const held = program ? program->get_value_ptr(overload.name_id) : nullptr;
	const script_callable* const set = held ? detail::script_callable_of(*held, engine_) : nullptr;
	const auto is_it = [&overload](const auto& declared) { return declared->body == overload.body; };
	if (set && set->kind == script_callable::kind_type::overload_set && set->overloads()) {
		return std::any_of(set->overloads()->members.begin(), set->overloads()->members.end(), is_it);
	}
	const auto& spaces = detail::engine_access::script_namespaces(const_cast<engine&>(*engine_));
	return std::any_of(spaces.begin(), spaces.end(), [&](const auto& space) {
		const auto named = space.second ? space.second->functions.find(overload.name_id) : decltype(space.second->functions.end()){};
		return space.second && named != space.second->functions.end() && std::any_of(named->second.begin(), named->second.end(), is_it);
	});
}

// The declaration that answers for how the call takes its arguments: the function, method or constructor the checker resolved. None for
// what a value holds, nor for a method called at a program's top level (its chunk compiles ahead of the program's own classes, whose
// fields may hide it)
std::shared_ptr<const function_decl> vm_compiler::argument_taker(const expression& e) const {
	const auto* const call = e.get_type() == node_type::call_expr ? static_cast<const call_expr*>(&e) : nullptr;
	if (!call || !call->callee) { return find_argument_taker(e); }
	return known_taker(call->callee, nullptr, nullptr, [&] { return find_argument_taker(e); });
}

std::shared_ptr<const function_decl> vm_compiler::find_argument_taker(const expression& e) const {
	if (e.get_type() == node_type::new_expr) {
		const auto constructor = static_cast<const new_expr&>(e).proven_constructor_decl.lock();
		return constructor && engine_ && detail::engine_access::declared_names(*engine_).one(constructor->name_id, *constructor) && keeps({constructor->name_id}) ? constructor : nullptr;
	}
	const auto& call = static_cast<const call_expr&>(e);
	if (!call.callee || !engine_ || (call.callee->get_type() == node_type::identifier_expr && static_cast<const identifier_expr&>(*call.callee).binding.slot_index != SIZE_MAX)) { return nullptr; }
	std::shared_ptr<const function_decl> result = call.proven_callee_decl.lock();
	if (!result) { result = call.proven_constructor_decl.lock(); }
	if (result) { return rests_on_function(*result, *call.callee) ? result : nullptr; }
	if (program_region_) { return nullptr; }
	if (!call.settled_overload.expired()) {
		result = settled_overload(call);
		const auto* const own = result && call.callee->get_type() != node_type::member_expr && member_class_ ? method_overloads(*member_class_, result->name_id) : nullptr;
		const bool method = result && ((call.callee->get_type() == node_type::member_expr && !static_cast<const member_expr&>(*call.callee).is_static) || (own && std::any_of(own->begin(), own->end(), [&result](const auto& fn) { return fn->body == result->body; })));
		return method || (result && overload_declared(*result)) ? result : nullptr;
	}
	result = call.proven_method_decl.lock();
	if (!result) { result = call.referent_method_decl.lock(); }   // its reference receiver's referent's
	const auto* const member = call.callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call.callee.get()) : nullptr;
	if (!result && (oracle_form() || !member || member->is_static || member->null_safe)) { return nullptr; }   // the oracle trusts the checker's word alone, and has none
	std::shared_ptr<class_definition> held;
	const class_definition* const cls = member ? class_of(member->object.get(), held) : member_class_;
	const bool named = !result;
	if (named) {   // a program variable's, a field's, an element's: the class's one method of the name
		const function_decl* const method = cls && settled(*cls, detail::engine_access::declared_names(*engine_)) ? only_method(*cls, member->member_id) : nullptr;
		result = method ? method->weak_from_this().lock() : nullptr;
		if (!result) { return nullptr; }
	}
	if (member && !rests_on(member->object.get())) { return nullptr; }
	if (cls && answers_as(*cls, *result)) { return result; }
	if (named) { return nullptr; }
	const uint64_t name = declared_names::member(result->name_id);
	return detail::engine_access::declared_names(*engine_).one(name, *result) && keeps({name}) && (member || keeps({result->name_id})) ? result : nullptr;
}

// The arguments (bit i) a function the host registered may write, its T& positions: it keeps no reference to any. All for any other callee
uint64_t vm_compiler::arguments_a_host_writes(const expression& e) const {
	constexpr uint64_t every = ~uint64_t{0};
	const auto* call = e.get_type() == node_type::call_expr ? static_cast<const call_expr*>(&e) : nullptr;
	if (!engine_ || !call || !call->callee || call->callee->get_type() != node_type::identifier_expr || program_region_) { return every; }
	const auto& name = static_cast<const identifier_expr&>(*call->callee);
	if (name.binding.slot_index != SIZE_MAX || ((member_class_ || chunk_->statics.cls) && !name.binding.is(name_binding::program))) { return every; }
	const auto program = detail::engine_access::get_global_environment(*engine_);
	if (runs_in_ && !member_class_ && runs_in_->parent_raw() && detail::chain_root(runs_in_) == program.get()) { return every; }   // a namespace, or a block around a lambda, may hold the name
	const script_value* held = program ? program->get_value_ptr(name.symbol_id) : nullptr;
	const std::string spelled(name.name);
	if (!detail::engine_access::function_cell(*engine_, held) || detail::script_callable_of(*held, engine_) || !detail::engine_access::host_function_registered(*engine_, spelled)) { return every; }
	if (detail::engine_access::declared_names(*engine_).script_declares(name.symbol_id) || !rests_on(call->callee.get())) { return every; }
	return detail::engine_access::host_function_writeback(*engine_, spelled);
}

// A built-in method of a string, an array or a map: a container the body declares, or a receiver that is what the checker proved it to be
bool vm_compiler::builtin_takes_values(const call_expr& call) const {
	const identifier_expr* const container = declared_container_receiver(&call);
	if (container && container->binding.declared_origin == 0) { return true; }
	const auto* const method = call.callee && call.callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call.callee.get()) : nullptr;
	return method && call.builtin_receiver != 0 && !program_region_ && rests_on(method->object.get());
}

// The callee neither writes the argument nor keeps a reference to it past the call
bool vm_compiler::takes_value(const expression& call, size_t argument) const {
	if (call.get_type() == node_type::call_expr && builtin_takes_values(static_cast<const call_expr&>(call))) { return true; }
	const auto taker = argument_taker(call);
	if (!taker) { return argument < 64 && !((arguments_a_host_writes(call) >> argument) & 1); }
	if (argument >= taker->parameters.size()) { return false; }
	const parameter& p = taker->parameters[argument];
	return !p.is_reference || (p.is_const && !p.ref_escaping && !taker->is_coroutine && !(taker->return_type && taker->return_type->is_reference()));
}

// fills callable_.lent from the code it walks, ahead of that code's compile (a call further down a loop has run when the loop comes round):
// a local a reference binds, or a call takes as an argument, but where the declaration or the host's function the call resolves to takes it
// by value. An intrinsic and a built-in method of a container the body declares take values, and so does one of a program variable or a bare field the
// checker read as a container
body_walker vm_compiler::lent_locals_walker() {
	body_walker result;
	result.symbolizer = symbolizer_;
	const auto lend_arguments = [this](const expression& e, const std::vector<expression_ptr>& arguments) {
		if (std::none_of(arguments.begin(), arguments.end(), [this](const expression_ptr& a) { return referenced_slot(a.get()) != k_invalid_u32; })) { return; }
		if (e.get_type() == node_type::call_expr && builtin_takes_values(static_cast<const call_expr&>(e))) { return; }
		const auto taker = argument_taker(e);
		const uint64_t written = taker ? ~uint64_t{0} : arguments_a_host_writes(e);
		for (size_t i = 0; i < arguments.size(); ++i) {
			if ((i >= 64 || ((written >> i) & 1)) && !(taker && i < taker->parameters.size() && !taker->parameters[i].is_reference)) { lend(arguments[i].get()); }
		}
	};
	result.on_expression = [this, lend_arguments](expression* e) {
		if (e->get_type() == node_type::new_expr) {
			lend_arguments(*e, static_cast<const new_expr*>(e)->arguments);
		} else if (e->get_type() == node_type::cast_expr) {
			const auto* cast = static_cast<const cast_expr*>(e);
			if (cast->by_reference) { lend(cast->operand.get()); }
			// a placed operand's read boxes its local: the parser's ref_escaping says what a call may bind and knows no operator yet
			const uint32_t slot = cast->placed ? referenced_slot(cast->operand.get()) : k_invalid_u32;
			if (slot != k_invalid_u32 && callable_.escaping.insert(slot).second) { chunk_->operand_slots.push_back(slot); }
		} else if (e->get_type() == node_type::call_expr) {
			const auto* call = static_cast<const call_expr*>(e);
			const auto* method = call->callee && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
			if (method && detail::math_intrinsic_for_call(method) != detail::math_fn::none) { return; }
			lend_arguments(*e, call->arguments);
		}
	};
	result.on_variable = [this](const variable_decl& d) {
		if (d.type && d.type->base_type == script_value_type::jai_reference_type) { lend(d.initializer.get()); }
	};
	result.on_statement = [this](statement* s) {   // a loop's, a destructured or a caught name a lambda captures by reference
		const auto lend_slot = [this](size_t slot) { if (slot != SIZE_MAX) { callable_.lent.insert(static_cast<uint32_t>(slot)); } };
		if (s->get_type() == node_type::range_for_stmt) {
			if (static_cast<const range_for_stmt*>(s)->var_ref_escaping) { lend_slot(static_cast<const range_for_stmt*>(s)->variable_slot_index); }
		} else if (s->get_type() == node_type::try_stmt) {
			lend_slot(static_cast<const try_stmt*>(s)->catch_slot_index);
		} else if (s->get_type() == node_type::destructuring_decl) {
			const auto* d = static_cast<const destructuring_decl*>(s);
			for (size_t i = 0; i < d->slot_indices.size() && i < d->ref_escaping.size(); ++i) { if (d->ref_escaping[i]) { lend_slot(d->slot_indices[i]); } }
		}
	};
	return result;
}

bool vm_compiler::stays_in_place(const expression* e, const expression* later) { return private_local(e) && !read_ahead_of(e, later); }

bool vm_compiler::unlent_local(const expression* e) {
	return private_local(e) && !callable_.lent.count(identifier_slot_operand(static_cast<identifier_expr*>(const_cast<expression*>(e))));
}

// the routes by which the subtree writes a private local: a store or ++/-- naming it or a component of it, a store into an element of it, or a
// call that takes it or a component as a direct argument (a reference parameter binds the slot) or as a method's receiver (an in-place
// mutator); a math intrinsic takes its arguments by value; a node kind not listed answers yes
bool vm_compiler::slot_argument_in(const expression* e, uint32_t slot) {
	if (!e || slot == k_invalid_u32) return false;
	auto names = [&](const expression* a) {
		const identifier_expr* name = referenced_variable(a);
		return name && identifier_slot_operand(const_cast<identifier_expr*>(name)) == slot;
	};
	switch (e->get_type()) {
	case node_type::literal_expr:
	case node_type::identifier_expr:
	case node_type::this_expr:
	case node_type::super_expr:
	case node_type::lambda_expr:
		return false;
	case node_type::binary_expr: { auto* b = static_cast<const binary_expr*>(e); return slot_argument_in(b->left.get(), slot) || slot_argument_in(b->right.get(), slot); }
	case node_type::unary_expr: {
		auto* u = static_cast<const unary_expr*>(e);
		if ((u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus) && names(u->operand.get())) return true;
		return slot_argument_in(u->operand.get(), slot);
	}
	case node_type::assignment_expr: {
		auto* a = static_cast<const assignment_expr*>(e);
		const bool element = a->target && a->target->get_type() == node_type::binary_expr;   // a character lies in its string
		return names(element ? static_cast<const binary_expr*>(a->target.get())->left.get() : a->target.get()) || slot_argument_in(a->target.get(), slot) || slot_argument_in(a->value.get(), slot);
	}
	case node_type::new_expr: {
		for (const auto& a : static_cast<const new_expr*>(e)->arguments) { if (names(a.get()) || slot_argument_in(a.get(), slot)) return true; }
		return false;
	}
	case node_type::array_literal_expr: {
		for (const auto& a : static_cast<const array_literal_expr*>(e)->elements) { if (slot_argument_in(a.get(), slot)) return true; }
		return false;
	}
	case node_type::map_literal_expr: {
		for (const auto& [k, v] : static_cast<const map_literal_expr*>(e)->entries) { if (slot_argument_in(k.get(), slot) || slot_argument_in(v.get(), slot)) return true; }
		return false;
	}
	case node_type::cast_expr: return slot_argument_in(static_cast<const cast_expr*>(e)->operand.get(), slot);
	case node_type::member_expr: return slot_argument_in(static_cast<const member_expr*>(e)->object.get(), slot);
	case node_type::ternary_expr: {
		auto* t = static_cast<const ternary_expr*>(e);
		return slot_argument_in(t->condition.get(), slot) || slot_argument_in(t->then_expression.get(), slot) || slot_argument_in(t->else_expression.get(), slot);
	}
	case node_type::call_expr: {
		auto* c = static_cast<const call_expr*>(e);
		const bool method = c->callee && c->callee->get_type() == node_type::member_expr;
		const bool intrinsic = method && !c->split_local && detail::math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) != detail::math_fn::none;
		if (method && !intrinsic && names(static_cast<const member_expr*>(c->callee.get())->object.get())) return true;
		for (const auto& a : c->arguments) { if ((!intrinsic && names(a.get())) || slot_argument_in(a.get(), slot)) return true; }
		return slot_argument_in(c->callee.get(), slot);
	}
	default: return true;
	}
}

// an identifier resolved inside its operation after `later` computes into temps: taken first when `later` may reach it, by its name or,
// a lent local, by any code it runs
bool vm_compiler::read_ahead_of(const expression* operand, const expression* later) {
	if (!operand || operand->get_type() != node_type::identifier_expr) return false;
	const uint32_t slot = identifier_slot_operand(static_cast<identifier_expr*>(const_cast<expression*>(operand)));
	return slot_argument_in(later, slot) || (callable_.lent.count(slot) && runs_code(later));
}

bool vm_compiler::primitive_local(const expression* e) {
	if (!private_local(e)) return false;
	return callable_.primitive_slots.count(identifier_slot_operand(static_cast<identifier_expr*>(const_cast<expression*>(e)))) != 0;
}

bool vm_compiler::quiet_index(const expression* e) {
	if (!e) return false;
	if (e->get_type() == node_type::binary_expr) return quiet_builtin_operation(e, 0);
	return e->get_type() == node_type::literal_expr || private_local(e);
}

bool vm_compiler::quiet_builtin_operation(const expression* e, int a_depth) {
	if (e->get_type() == node_type::literal_expr || primitive_local(e)) return true;
	if (e->get_type() != node_type::binary_expr || a_depth >= 8) return false;
	const auto* b = static_cast<const binary_expr*>(e);
	return b->op.type != token_type::left_bracket && quiet_builtin_operation(b->left.get(), a_depth + 1) && quiet_builtin_operation(b->right.get(), a_depth + 1);
}

// A frame-slot identifier that names a reference declaration (var&, T&, a by-reference parameter): its
// dereference may run a property getter, so it is not silent when the interpreter evaluates it ahead of a
// hoisted read; a reference the callable recorded as plain (bound to a value the unit declares) is silent
bool vm_compiler::reference_slot_operand(const expression* e) {
	if (e->get_type() != node_type::identifier_expr) return false;
	auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
	if (id->binding.global_qualified || !id->binding.reference_declaration) return false;
	const uint32_t slot = identifier_slot_operand(id);
	if (slot == k_invalid_u32) return false;
	const auto plain = callable_.plain_refs.find(slot);   // a reference to a value this unit declares: a cell, never a getter
	return plain == callable_.plain_refs.end() || plain->second != id->symbol_id;
}

// A store to a math component name on an identifier base records the identifier's slot operand for the member node, so a
// component store on a math value resolves the variable it names (chunk::component_base_slots)
void vm_compiler::note_component_base(uint32_t node, const member_expr* m) {
	if (m->is_static || !m->object || m->object->get_type() != node_type::identifier_expr || !detail::math::any_component_name(m->member)) return;
	auto* id = static_cast<identifier_expr*>(m->object.get());
	const uint32_t slot = id->binding.global_qualified ? k_invalid_u32 : identifier_slot_operand(id);
	for (auto& entry : chunk_->component_base_slots) {
		if (entry.first == node) { entry.second = slot; return; }
	}
	chunk_->component_base_slots.emplace_back(node, slot);
}

// a frame slot's or a bare field's declared type (null: unknown)
// a declared map (a reference's referent too) whose key type refuses no key: its reads need no key check
bool vm_compiler::map_key_plain_type(const type_info* t) {
	if (t && t->is_reference()) { t = t->element_type().get(); }
	return t && t->base_type == script_value_type::jai_map_type && t->map_key_cannot_refuse;
}

const type_info* vm_compiler::declared_type_of(const expression* e) {
	if (!e || e->get_type() != node_type::identifier_expr) return nullptr;
	auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
	if (id->binding.global_qualified) return nullptr;
	if (const uint32_t slot = identifier_slot_operand(id); slot != k_invalid_u32) {
		const auto declared = callable_.slot_types.find(slot);
		return declared != callable_.slot_types.end() ? declared->second : id->binding.declared_ref;   // a reference local: its referent's declared type
	}
	return this_field_slot_of(id, false) ? member_class_->get_field_declared_type(id->symbol_id).get() : nullptr;
}

// a value of the declared type t owns no instance (a reference reads its referent)
static bool type_owns_nothing(const type_info* t) {
	if (t && t->is_reference()) t = t->element_type().get();
	return t && !t->may_own_instance();
}

// The value e computes owns no instance (an int, a float, a bool, a string), by facts this unit owns: a literal, a slot this frame declares
// so, a container slot's element or count, a math intrinsic, and the operators over those; a callee's return type and a class's field type
// belong to units a reload may replace while this chunk lives, so a value read through one keeps its release
bool vm_compiler::value_owns_nothing(const expression* e) {
	if (!e) return false;
	switch (e->get_type()) {
	case node_type::literal_expr: {
		const size_t k = static_cast<const literal_expr*>(e)->value.raw_storage_index();
		return k == script_value::TYPEID_INT || k == script_value::TYPEID_FLOAT || k == script_value::TYPEID_BOOL || k == script_value::TYPEID_STRING;
	}
	case node_type::identifier_expr: {
		auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
		const uint32_t slot = identifier_slot_operand(id);
		if (slot == k_invalid_u32 || id->binding.global_qualified) return false;
		if (const type_info* t = declared_type_of(e)) return type_owns_nothing(t);
		return false;
	}
	case node_type::unary_expr: {
		const auto* u = static_cast<const unary_expr*>(e);
		return u->op.type == token_type::bang || value_owns_nothing(u->operand.get());
	}
	case node_type::ternary_expr: {
		const auto* t = static_cast<const ternary_expr*>(e);
		return value_owns_nothing(t->then_expression.get()) && value_owns_nothing(t->else_expression.get());
	}
	case node_type::binary_expr: {
		for (const auto* b = static_cast<const binary_expr*>(e);;) {   // down the left spine: a long chain needs no deep native stack
			if (b->op.type == token_type::ampersand_ampersand || b->op.type == token_type::pipe_pipe) return true;
			if (b->op.type == token_type::left_bracket) {
				const type_info* container = slot_declared_type(b->left.get());
				if (!container) return false;
				if (container->base_type == script_value_type::jai_string_type) return true;
				if (container->base_type == script_value_type::jai_array_type) return type_owns_nothing(container->element_type().get());
				return container->base_type == script_value_type::jai_map_type && type_owns_nothing(container->value_type().get());
			}
			if (!value_owns_nothing(b->right.get())) return false;
			if (b->left->get_type() != node_type::binary_expr) return value_owns_nothing(b->left.get());
			b = static_cast<const binary_expr*>(b->left.get());
		}
	}
	case node_type::member_expr: {
		// an enum constant, or `this.name` naming a field the body's class declares of a type that owns nothing
		const auto* m = static_cast<const member_expr*>(e);
		if (m->enum_constant) return true;
		return false;
	}
	case node_type::cast_expr: return detail::transient_read_marker::number_cast(e) != nullptr;
	case node_type::call_expr: {
		const auto* call = static_cast<const call_expr*>(e);
		return false;
	}
	default: return false;
	}
}
// a frame slot's declared type (a reference's referent), null for anything else
const type_info* vm_compiler::slot_declared_type(const expression* e) {
	if (!e || e->get_type() != node_type::identifier_expr) return nullptr;
	auto* id = static_cast<identifier_expr*>(const_cast<expression*>(e));
	if (id->binding.global_qualified || identifier_slot_operand(id) == k_invalid_u32) return nullptr;
	const type_info* t = declared_type_of(e);
	return t && t->is_reference() ? t->element_type().get() : t;
}

// the compiler temp the instruction lands a value in (k_invalid_u32: none), and whether that value may own an instance
uint32_t vm_compiler::temp_landed(size_t ip, bool& owns) {
	const chunk& c = *chunk_;
	const vm_instruction& ins = c.code[ip];
	owns = release_.owning_nothing.count(ip) == 0;
	switch (ins.op) {
	case opcode::op_call_temp: return ins.a;
	case opcode::op_decl_ref_value: {   // a class compound's target element
		const auto* d = static_cast<const variable_decl*>(c.nodes[ins.a].get());
		return temp_name_id_ != 0 && d->name_id == temp_name_id_ ? static_cast<uint32_t>(d->slot_index) : k_invalid_u32;
	}
	default: return k_invalid_u32;
	}
}

// The instruction just emitted is the last to read the dead temp t, and gives it up
bool vm_compiler::consumer_releases(uint32_t t) {
	if (chunk_->code.empty()) return false;
	const vm_instruction& c = chunk_->code.back();
	auto take = [t](vm_instruction& load) {
		if (load.op != opcode::op_load || load.a != t || (load.c & load_flag_global_only)) return false;
		load.c |= load_flag_take;
		return true;
	};
	switch (c.op) {
	case opcode::op_load: return take(chunk_->code.back());
	case opcode::op_decl_var: case opcode::op_store: return chunk_->code.size() >= 2 && take(chunk_->code[chunk_->code.size() - 2]);
	case opcode::op_text_append: {
		text_append_proto& p = chunk_->text_append_protos[c.a];
		uint32_t bits = 0;
		for (size_t k = 0; k < p.pieces.size() && k < 32; ++k) { if (p.pieces[k].direct && p.pieces[k].slot == t) { bits |= uint32_t{1} << k; } }
		p.release |= bits;
		return bits != 0;
	}
	default: return false;
	}
}

// The temps of slot `floor` or above that the code from `from_ip` landed a value in that may own something and that nothing has
// overwritten, killed or left to its consumer to release since, the last landed first, and with `whole` (a full expression ends here) the
// temporaries it kept; the kills still pending join them and leave the pending list
std::vector<uint32_t> vm_compiler::take_owning_temps(size_t from_ip, size_t floor, bool whole) {
	drop_relanded_kill();
	std::vector<std::pair<uint32_t, size_t>> landed;   // the temp and the instruction that landed it
	const bool temps = temps_active_ && chunk_ && chunk_->is_function_body;
	if (temps || (whole && chunk_ && release_.framed && release_.kept_most > 0)) {
		for (size_t ip = from_ip; ip < chunk_->code.size(); ++ip) {
			const opcode op = chunk_->code[ip].op;
			if (op == opcode::op_return) { landed.clear(); continue; }   // the frame's end released them
			if (op == opcode::op_kill_slot) {
				const vm_instruction& k = chunk_->code[ip];
				std::erase_if(landed, [&k](const auto& l) { return l.first <= k.a && l.first + k.b >= k.a; });
				continue;
			}
			if (op == opcode::op_load && (chunk_->code[ip].c & load_flag_take)) {   // a temp whose value a take moved to the stack
				const uint32_t taken = chunk_->code[ip].a;
				std::erase_if(landed, [taken](const auto& l) { return l.first == taken; });
				continue;
			}
			bool owns = false;
			const uint32_t t = temp_landed(ip, owns);
			if (t == k_invalid_u32 || t >= k_slot_limit || (t >= k_kept_slots ? !whole : !temps || t < floor || t < chunk_->first_temp_slot)) continue;
			std::erase_if(landed, [t](const auto& l) { return l.first == t; });
			if (owns && std::find(release_.pending.begin(), release_.pending.end(), t) == release_.pending.end()) { landed.emplace_back(t, ip); }
		}
	}
	// a declared temp stands for one expression the program wrote: a plain LOAD of it is its one read
	auto one_read = [this](uint32_t t, size_t landed_at) -> vm_instruction* {
		if (chunk_->code[landed_at].op != opcode::op_decl_var) return nullptr;
		for (size_t ip = landed_at + 1; ip < chunk_->code.size(); ++ip) {
			vm_instruction& ins = chunk_->code[ip];
			if (ins.op == opcode::op_load && ins.a == t && ins.c == 0) return &ins;
		}
		return nullptr;
	};
	std::vector<uint32_t> result = std::move(release_.pending);
	release_.pending.clear();
	for (auto l = landed.rbegin(); l != landed.rend(); ++l) {
		if (consumer_releases(l->first)) { release_.owning_nothing.insert(l->second); }
		else if (vm_instruction* read = one_read(l->first, l->second)) { read->c |= load_flag_take; }
		else { result.push_back(l->first); }
	}
	return result;
}

// A temp's consumer has run: the temps from `mark` up give their values up ahead of the next instruction (a peephole may still fold the
// consumer that read them)
void vm_compiler::free_temps(size_t mark) {
	if (temp_next_ > mark) {
		std::vector<uint32_t> owned = take_owning_temps(release_.stmt_ip, mark);
		release_.pending = std::move(owned);
	}
	temp_next_ = mark;
}

// the instruction just emitted lands e's value
void vm_compiler::note_landing(const expression* e) {
	if (!chunk_->code.empty() && value_owns_nothing(e)) { release_.owning_nothing.insert(chunk_->code.size() - 1); }
}

// a consumer that lands in a slot freed ahead of it holds a live value there now: that slot's pending kill goes, and the landing is found
// like any other
void vm_compiler::drop_relanded_kill() {
	if (release_.pending.empty() || chunk_->code.empty() || chunk_->code.back().op == opcode::op_kill_slot) { return; }
	bool owns = false;
	const uint32_t t = temp_landed(chunk_->code.size() - 1, owns);
	release_.pending.erase(std::remove(release_.pending.begin(), release_.pending.end(), t), release_.pending.end());
}

void vm_compiler::flush_kills() {
	drop_relanded_kill();
	std::vector<uint32_t> kills = std::move(release_.pending);
	release_.pending.clear();
	kill_slots(kills);
}

// the end of a statement: what its temps still hold dies here
void vm_compiler::release_temps(size_t from_ip, size_t floor) {
	release_.pending = take_owning_temps(from_ip, floor, true);
	flush_kills();
}

// The type a call or a construction hands back by the declaration the checker proved, a cast<T> by its own; null where it is not known
const type_info* vm_compiler::made_type(const expression& made) const {
	if (made.get_type() == node_type::cast_expr) { return static_cast<const cast_expr&>(made).by_reference ? nullptr : static_cast<const cast_expr&>(made).target.get(); }
	const auto maker = made.get_type() == node_type::call_expr || made.get_type() == node_type::new_expr ? argument_taker(made) : nullptr;
	return maker && !maker->is_coroutine ? maker->return_type.get() : nullptr;   // the declaration stands as long as the chunk (argument_taker's rests_on)
}

// rests_on, of an operator's result and an array literal too: what their operands are
bool vm_compiler::operands_rest_on(const expression* made) const {
	if (made->get_type() == node_type::binary_expr && !detail::read_chain_link(made)) {
		const auto& operation = static_cast<const binary_expr&>(*made);
		return operands_rest_on(operation.left.get()) && operands_rest_on(operation.right.get());
	}
	if (made->get_type() == node_type::unary_expr) { return operands_rest_on(static_cast<const unary_expr*>(made)->operand.get()); }
	if (made->get_type() != node_type::array_literal_expr) { return rests_on(made); }
	const auto& elements = static_cast<const array_literal_expr*>(made)->elements;
	return std::all_of(elements.begin(), elements.end(), [this](const expression_ptr& e) { return operands_rest_on(e.get()); });
}

// C++ [class.temporary]: a temporary a part is read from lives to the end of its full expression (expression::result_kept). A second handle holds
// it, in a slot numbered above every other until the chunk is done (place_kept_slots). A T& is no temporary, also where the callee is found at
// run time (op_call_temp's c), nor is a handle an assignment stored; what a declared callee returns by value lands in the slot and is read there
void vm_compiler::keep_result(const expression& made) {
	const type_info* const type = made_type(made);
	if (type && !type->may_hold_instance()) { return; }   // nor does a T& own what it names
	if (made.result_holds_none && operands_rest_on(&made)) { return; }
	const uint32_t slot = k_kept_slots + release_.kept++;
	release_.kept_most = std::max(release_.kept_most, release_.kept);
	if (release_.framed && type && type->base_type != script_value_type::jai_any_type) {
		emit(opcode::op_call_temp, slot);
		emit(opcode::op_load, slot, temp_symbol_index(), 0);
		return;
	}
	emit(opcode::op_dup);
	emit(opcode::op_call_temp, slot, release_.framed ? 0 : 1, made.get_type() == node_type::assignment_expr ? 2 : 1);
}

// What takes the member or element just read by value takes an array or a map out of its temporary, the last one kept
void vm_compiler::take_part(const expression_ptr& read) {
	const expression* root = read.get();
	while (detail::read_chain_link(root)) { root = detail::written_operand(detail::link_base(root)); }
	if (read->result_holds_none || release_.kept == 0 || detail::returns_a_place(made_type(*root))) { return; }
	emit(opcode::op_deref_top, deref_part_taken, k_kept_slots + release_.kept - 1, add_node(read));
}

// the end of a full expression that is no statement of its own: a switch's subject or case value, a field's initializer, a for's update, what a
// return inside a try or a catch hands back
void vm_compiler::release_kept() {
	if (release_.kept > 0) { release_temps(release_.stmt_ip, SIZE_MAX); }
}

void vm_compiler::place_kept_slots(chunk& code) {
	if (release_.kept_most == 0) { return; }
	if (release_.framed) { code.local_count = std::max(code.local_count, temp_high_); }
	code.first_kept_slot = static_cast<uint32_t>(code.local_count);
	code.kept_slots = std::exchange(release_.kept_most, 0);
	code.kept_on_stack = !release_.framed;
	for (vm_instruction& ins : code.code) {
		if ((ins.op == opcode::op_call_temp || ins.op == opcode::op_load || ins.op == opcode::op_kill_slot) && ins.a >= k_kept_slots && ins.a < k_slot_limit) { ins.a += code.first_kept_slot - k_kept_slots; }
		else if (ins.op == opcode::op_deref_top && ins.a == deref_part_taken) { ins.b += code.first_kept_slot - k_kept_slots; }
	}
	code.local_count += code.kept_slots;
	code.level_holds_objects = true;   // a self tail call lets go of them with the frame's
}

// The variable a chain starts at: its slot in this frame, k_invalid_u32 for a name with none. false: it starts at no name
bool vm_compiler::chain_variable(const expression* chain, uint32_t& slot) {
	const expression* start = detail::chain_start(chain);
	if (start->get_type() != node_type::identifier_expr) { return false; }
	auto* ident = const_cast<identifier_expr*>(static_cast<const identifier_expr*>(start));
	if (ident->symbol_id == UINT64_MAX) { ident->symbol_id = symbolizer_->intern(ident->name); }
	slot = ident->binding.global_qualified ? k_invalid_u32 : identifier_slot_operand(ident);
	return true;
}

// A returned element whose variable may end before the reference does: one of this frame's, or a name of a lambda, which may have captured it
bool vm_compiler::returned_element_keeps(const binary_expr& element) {
	uint32_t slot = k_invalid_u32;
	return element.returned_element && chain_variable(&element, slot) && (slot != k_invalid_u32 || chunk_->function_name == "<lambda>");
}

// A chain whose base is `this`, a name with no slot in this frame or a reference parameter: the reference it mints names nothing this frame
// holds by value (an index it reads on the way is only read)
bool vm_compiler::chain_starts_off_frame_values(const expression* chain) {
	uint32_t slot = k_invalid_u32;
	if (!chain_variable(chain, slot)) { return detail::chain_start(chain)->get_type() == node_type::this_expr; }
	return slot == k_invalid_u32 || callable_.reference_parameter_slots.count(slot) != 0;
}

// The storage a T& producer (a `-> T&` return, a reference parameter's default) binds when its operand names it: a variable shares
// its cell (boxing on demand), C::s / ns::x reads first and its storage replaces the read. false: the operand's own evaluation hands back
// its reference (an element, a member, a call) and nothing was emitted
JAI_NOINLINE bool vm_compiler::compile_storage_reference(const expression_ptr& value) {
	if (value->get_type() == node_type::identifier_expr) {
		auto* ident = static_cast<identifier_expr*>(value.get());
		if (ident->symbol_id == UINT64_MAX) {
			ident->symbol_id = symbolizer_->intern(ident->name);
		}
		const uint32_t slot = identifier_slot_operand(ident);
		const size_t ip = emit(opcode::op_ref_return_bind, slot, add_symbol(ident->symbol_id),
		                       (ident->binding.global_qualified ? load_flag_global_only : 0u) | (callable_.reference_parameter_slots.count(slot) ? ref_return_flag_parameter : 0u));
		note_this_field(ip, ident);
		return true;
	}
	if (value->get_type() == node_type::member_expr && static_cast<const member_expr*>(value.get())->is_static) {
		compile_expression(value);
		emit(opcode::op_ref_return_lvalue, add_node(value), 0, ref_return_static);
		return true;
	}
	return false;
}

// a literal's existing object (a name, a member, an element) ahead of a later element that may write it: its copy is taken now, as the
// interpreter copies an element before evaluating the next
bool vm_compiler::copy_ahead_of(const expression* pushed, const expression* later) {
	const bool existing = is_lvalue_shaped(pushed);
	if (detail::transient_read_marker::callout_free(later) || (!existing && !leaves_reference(pushed))) return false;
	emit(opcode::op_deref_top, 1, !existing ? 1u : detail::reads_part_of_temporary(pushed) ? 0u : 2u);   // what a call hands back exists where it is a reference
	return existing;
}

// A literal's elements, or its keys and values in turn, in order: more than k_literal_piece of them leave the stack a piece at a time, so a
// literal of any size takes few of a frame's positions. Its op's c: the operands it may have to copy (chunk::literal_places)
uint32_t vm_compiler::compile_literal_operands(const std::vector<expression_ptr>& operands) {
	const uint32_t count = static_cast<uint32_t>(operands.size());
	size_t last_callout = count;
	while (last_callout > 0 && detail::transient_read_marker::callout_free(operands[last_callout - 1].get())) { --last_callout; }
	std::vector<uint64_t> places((size_t{count} + 63) / 64, 0);
	for (uint32_t i = 0; i < count; ++i) {
		compile_expression(operands[i]);
		const bool copied = i + 1 < last_callout && copy_ahead_of(operands[i].get(), operands[last_callout - 1].get());
		if (!copied && is_lvalue_shaped_expr(operands[i].get())) { places[i / 64] |= uint64_t{1} << (i % 64); }
		if (count > k_literal_piece && ((i + 1) % k_literal_piece == 0 || i + 1 == count)) { emit(opcode::op_literal_piece, count, i - i % k_literal_piece); }
	}
	if (std::all_of(places.begin(), places.end(), [](uint64_t word) { return word == 0; })) return 0;
	const size_t at = chunk_->literal_places.size();
	chunk_->literal_places.insert(chunk_->literal_places.end(), places.begin(), places.end());
	return static_cast<uint32_t>(at + 1);
}

// an element read or a call's reference result pushed as a reference whose consumer reads it only after a later operand that may run user
// code: its value is taken now, as the interpreter reads an operand before evaluating the next
void vm_compiler::deref_ahead_of(const expression* pushed, const expression* later) {
	if (pushed && !detail::transient_read_marker::callout_free(later) && leaves_reference(pushed)) { emit(opcode::op_deref_top); }
}

bool vm_compiler::leaves_reference(const expression* e) {
	if (e->get_type() == node_type::call_expr) { return !gives_value(static_cast<const call_expr*>(e)); }
	if (e->get_type() == node_type::cast_expr) { return static_cast<const cast_expr*>(e)->by_reference && !detail::placed_operand(e); }
	if (e->get_type() == node_type::ternary_expr) {
		const auto* arms = static_cast<const ternary_expr*>(e);
		return leaves_reference(arms->then_expression.get()) || leaves_reference(arms->else_expression.get());
	}
	if (e->get_type() != node_type::binary_expr) { return false; }
	const auto* b = static_cast<const binary_expr*>(e);
	return b->op.type == token_type::left_bracket && (!b->transient_element_read || oracle_form());   // the oracle mints every read
}

// the call's result is no reference
bool vm_compiler::gives_value(const call_expr* c) {
	if (c->callee && c->callee->get_type() == node_type::member_expr && detail::math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) != detail::math_fn::none) return true;
	const auto fn = c->proven_callee_decl.lock();
	return fn && !(fn->return_type && fn->return_type->is_reference());
}

// a method call's receiver ahead of its arguments: an element's, or a call's T& result, is a view of it while they run
// (transient_read_marker::takes_receiver, asked again with the checker's facts), and the call's own read of it raises once that element is gone
void vm_compiler::compile_taken_receiver(const call_expr& call) {
	const auto* method = static_cast<const member_expr*>(call.callee.get());
	const expression_ptr& object = method->object;
	const bool written = writes_receiver_storage(method->member) && written_place(object.get(), call.builtin_container, method->member == k_handle_reset_name);
	const bool taken = detail::transient_read_marker::stamp_taken_receiver(&call, !arguments_leave_receiver(call), written);
	compile_expression(object);
	const bool result = object->get_type() == node_type::call_expr, place = object->get_type() == node_type::member_expr && static_cast<const member_expr*>(object.get())->place_read;
	if (taken && (result || place || object->get_type() == node_type::ternary_expr || detail::transient_read_marker::element_receiver(object.get()))) {
		emit_receiver_step(receiver_view, result ? 1 : 0, result && method->member == k_handle_reset_name ? add_node(call.callee) + 1 : 0);
	}
}

// The member a method or a store writes reads as its place (transient_read_marker::stamp_written_place), unless the checker found there what a
// copy shares: an array, a map, an object or, where the handle is not what is written, a handle's object
bool vm_compiler::written_place(const expression* member, const type_info* held, bool handle_written) const {
	if (member->get_type() != node_type::member_expr || detail::is_ref_bindable_lvalue(member)) { return false; }
	const bool handle = held && (held->base_type == script_value_type::jai_shared_ptr_type || held->base_type == script_value_type::jai_weak_ptr_type);
	const bool shared = held && held->base_type != script_value_type::jai_any_type && !detail::transient_read_marker::text_type(held) && !(handle && handle_written);
	return !(shared && rests_on(member));
}

void vm_compiler::emit_receiver_step(uint32_t step, uint32_t above, uint32_t place) {
	emit(opcode::op_capture_arg, step, above, detail::transient_read_marker::arg_capture_ref | (capture_form_receiver << 2) | (place << capture_place_shift));
}

void vm_compiler::emit_receiver_keep(uint32_t place, uint32_t any, const std::vector<expression_ptr>& arguments) {
	const bool late = register_source_ && std::all_of(arguments.begin(), arguments.end(), [this](const expression_ptr& a) { return calls_alone_run(a.get()); });
	emit_receiver_step(receiver_keep, any | (late ? k_receiver_late : 0), place);
}

// what `links` members of the path are read over
static const expression_ptr& path_object(const expression_ptr& path, size_t links) {
	const expression_ptr* result = &path;
	for (; links > 0; --links) { result = &static_cast<const member_expr*>(result->get())->object; }
	return *result;
}

// a receiver read through a T& raises here where that names nothing
void vm_compiler::emit_receiver_liveness(const call_expr& call, const receiver_form& form) {
	if (!form.reference) { return; }
	const expression_ptr& object = static_cast<const member_expr*>(call.callee.get())->object;
	compile_expression(path_object(object, detail::receiver_path(object.get()).links()));
	emit(opcode::op_pop, pop_liveness_read);
}

// the receiver as it stands ahead of the arguments, where they may assign what it names: what may raise raises here, and what the call takes
// after them is let go
void vm_compiler::emit_receiver_ahead(const call_expr& call, const receiver_form& form) {
	const expression_ptr& object = static_cast<const member_expr*>(call.callee.get())->object;
	if (form.read == receiver_read::after) {
		emit_receiver_liveness(call, form);
		emit(opcode::op_null, k_receiver_position);   // it has the method: nothing to look up ahead of the arguments
	} else {
		compile_expression(path_object(object, form.over_handle));
		emit_receiver_step(receiver_holds, 0, add_node(path_object(object, form.over_handle - 1)) + 1);
	}
}

// the receiver's read behind the arguments, into the position it has below them
void vm_compiler::emit_receiver_after(const call_expr& call, const receiver_form& form) {
	const auto argc = static_cast<uint32_t>(call.arguments.size());
	const expression_ptr& object = static_cast<const member_expr*>(call.callee.get())->object;
	if (form.read == receiver_read::kept) {
		emit_receiver_step(receiver_take_kept, argc | k_receiver_any, add_node(object) + 1);
	} else if (form.read == receiver_read::path) {
		const detail::receiver_path path(object.get());
		if (path.from_variable() && !path.may_be_gone()) { compile_expression(path_object(object, path.links())); } else { emit(opcode::op_null); }
		emit_receiver_step(receiver_path_read, argc, add_node(object) + 1);
	} else if (form.read == receiver_read::over_handle) {
		emit_receiver_step(receiver_reach, argc);
		for (size_t i = form.over_handle; i-- > 0;) { emit(opcode::op_get_member, add_node(path_object(object, i))); }
		emit_receiver_step(receiver_replace, argc);
	} else {
		compile_expression(object);
		emit_receiver_step(receiver_replace, argc);
	}
}

// what a slot statically holds: its declaration's type, or an auto's initializer's static type, which the
// slot's first value locks it to; null when neither names one
const type_info* vm_compiler::slot_static_type(uint32_t slot) const {
	if (const auto it = callable_.slot_types.find(slot); it != callable_.slot_types.end() && it->second) return it->second;
	const auto at = callable_.auto_types.find(slot);
	return at != callable_.auto_types.end() ? at->second : nullptr;
}

static constexpr std::string_view k_subscript_name = "[]", k_call_name = "()";

// The declared type is a string's, an array's or a map's, and the method called one of its built-in ones, or its subscript
bool vm_compiler::answers_builtin(const type_info* declared, const call_expr& call) const {
	if (!builtins_ || !detail::transient_read_marker::container_type(declared)) { return false; }
	if (static_cast<const member_expr*>(call.callee.get())->member == k_subscript_name) { return true; }
	const auto& methods = detail::transient_read_marker::text_type(declared) ? builtins_->string_index : declared->is_map() ? builtins_->map_index : builtins_->array_index;
	return methods.count(static_cast<const member_expr*>(call.callee.get())->member_id) != 0;
}

// The class and every class derived from it pass the test. The code keeps the class: a later declaration in its line drops it (class_registry's
// note_class_line), and one of a function that takes its name, which an auto over T(...) then holds the result of
template <class Test>
bool vm_compiler::whole_line(const class_definition& cls, Test&& test) const {
	for (const class_definition* cd : cls.class_family()) {
		if (!test(*cd, cd->is_script_class())) { return false; }
	}
	const uint64_t name = cls.get_type_id();
	if (!engine_ || detail::engine_access::declared_names(*engine_).called(name) || !keeps({symbolizer_->get_class_var_id_with_view(name).first})) { return false; }
	keep(name);
	return true;
}

// A member that is a plain field of the class and of every class derived from it, read with no accessor, and the type they all declare (null: none)
bool vm_compiler::plain_field(const class_definition& cls, uint64_t id, const type_info*& declared) const {
	declared = cls.get_field_declared_type(id).get();
	return detail::member_access_allowed(&cls, id, member_class_ ? member_class_ : chunk_->statics.cls) && whole_line(cls, [&](const class_definition& cd, bool script) {
		const uint32_t slot = script ? cd.field_slot(id) : class_definition::k_no_field_slot;
		const type_info* here = cd.get_field_declared_type(id).get();
		if (!here || !declared || !here->equals(*declared)) { declared = nullptr; }
		return slot != class_definition::k_no_field_slot && cd.slot_is_plain_field(slot) && !cd.method_ptr(id) && !static_member(cd, id);
	});
}

// The class and every class derived from it answer the call with a method that takes its arguments alike, with no field or getter of the name
bool vm_compiler::answers_method(const class_definition& cls, const call_expr& call) const {
	const uint64_t id = static_cast<const member_expr*>(call.callee.get())->member_id;
	const size_t argc = call.arguments.size();
	const script_value* const first = cls.method_ptr(id);
	if (!first || !first->is_function() || !detail::member_access_allowed(&cls, id, member_class_ ? member_class_ : chunk_->statics.cls)) { return false; }
	return whole_line(cls, [&](const class_definition& cd, bool) {
		const script_value* const method = field_or_getter(cd, id, *symbolizer_) || static_member(cd, id) ? nullptr : cd.method_ptr(id);
		if (!method || !method->is_function()) { return false; }
		for (size_t k = 0; k < argc; ++k) { if (detail::callee_binding(*method, k, false, argc) != detail::callee_binding(*first, k, false, argc)) { return false; } }
		return true;
	});
}

// The type its class declares a static, named bare in the class's own code or by the class (null: no static, or one of no declared type). A
// bare name is a derived class's field first
const type_info* vm_compiler::static_receiver_type(const expression* e) const {
	class_definition* const scope = const_cast<class_definition*>(member_class_ ? member_class_ : chunk_->statics.cls);
	class_definition* cls = scope;
	std::shared_ptr<class_definition> named;
	uint64_t id = 0;
	if (e->get_type() == node_type::identifier_expr) {
		const auto* name = static_cast<const identifier_expr*>(e);
		id = name->symbol_id;
		if (!cls || name->binding.global_qualified) { return nullptr; }
	} else {
		const auto* member = static_cast<const member_expr*>(e);
		id = member->member_id;
		named = detail::engine_access::get_class_definition(engine_, detail::static_path_of(member->object.get()));
		cls = named.get();
	}
	class_definition* owner = nullptr;
	if (!cls || !cls->find_static_field_in_chain(id, &owner) || !detail::member_access_allowed(cls, id, scope)) { return nullptr; }
	const auto same_static = [&](const class_definition& cd, bool) {   // in the class's own code the object's class may have another member of the name
		class_definition* here = nullptr;
		return named || (!field_or_getter(cd, id, *symbolizer_) && const_cast<class_definition&>(cd).find_static_field_in_chain(id, &here) && here == owner);
	};
	if (!whole_line(*cls, same_static)) { return nullptr; }
	return owner->get_static_declared_type(id).get();
}

vm_compiler::receiver_route vm_compiler::receiver_route_of(const expression* receiver) const {
	receiver_route result;
	std::vector<const member_expr*> links;
	const expression* base = receiver;
	for (; base->get_type() == node_type::member_expr && !static_cast<const member_expr*>(base)->is_static; base = links.back()->object.get()) { links.push_back(static_cast<const member_expr*>(base)); }
	const bool rests = rests_on(base), trusted = rests && !program_region_;
	const type_info* t = nullptr;
	const auto* name = base->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(base) : nullptr;
	if (name) {
		result.reference = name->binding.reference_declaration;
		const uint8_t origin = name->binding.declared_origin;
		t = name->binding.declared_value;
		result.rests = origin != 0;
		if (const uint32_t slot = identifier_slot_operand(const_cast<identifier_expr*>(name)); slot != k_invalid_u32) {
			if (!t && !result.reference) { t = slot_static_type(slot); }
		} else if (origin == name_binding::origin_field && (!trusted || !member_class_ || !plain_field(*member_class_, name->symbol_id, t))) { t = nullptr; }
		if (!t && trusted && name->binding.slot_index == SIZE_MAX && origin == 0) {
			t = static_receiver_type(name);
			result.rests = true;
		}
	} else if (base->get_type() == node_type::member_expr && trusted) {
		t = static_receiver_type(base);
		result.rests = true;
	}
	if (result.rests && !trusted && !(rests && handle_type(t))) { t = nullptr; }
	std::shared_ptr<class_definition> owner = class_reached(t, engine_);
	const class_definition* cls = base->get_type() == node_type::this_expr ? member_class_ : owner.get();
	if (handle_type(t)) { result.over_handle = links.size(); }
	for (size_t i = links.size(); i-- > 0;) {
		if (!trusted || !cls || !plain_field(*cls, links[i]->member_id, t)) { return result; }
		result.rests = true;
		if (i == 0) { break; }
		if (handle_type(t)) { result.over_handle = i; }
		owner = class_reached(t, engine_);
		cls = owner.get();
	}
	result.type = t;
	result.plain = true;
	result.reference = result.reference && result.over_handle == 0;
	return result;
}

// How a method call's receiver is read where an argument's code may assign what it names: the call is made on what that holds once the
// arguments ran, but a handle's object is the one evaluated ahead of them
vm_compiler::receiver_form vm_compiler::receiver_form_of(const call_expr& call) {
	using marker = detail::transient_read_marker;
	const auto* m = static_cast<const member_expr*>(call.callee.get());
	const expression* r = m->object.get();
	const auto* name = r->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(r) : nullptr;
	const bool path = marker::path_receiver(r);
	receiver_form result;
	if (!path && (!marker::names_variable(r) || (name && (name->binding.is(name_binding::constant) || call.builtin_receiver == 1)))) { return result; }   // a proven string's builtin finds its variable
	const receiver_route route = receiver_route_of(r);
	const type_info* t = route.type;
	const std::shared_ptr<class_definition> cls = handle_type(t) ? nullptr : class_reached(t, engine_);
	const bool stays = handle_type(t) || (cls && !route.reference && whole_line(*cls, [](const class_definition& cd, bool) { return cd.assigned_in_place(); }));   // an assignment to a script class's variable writes its object
	const bool certain = t && !stays && !m->null_safe &&
	                     (cls ? !program_region_ && answers_method(*cls, call)
	                          : is_math_type(t->base_type) ? detail::vec_method_fn(t->base_type, m->member) != detail::math_fn::none
	                                                       : answers_builtin(t, call) && !(marker::text_type(t) && (builtins_->string_mutator_ids.count(m->member_id) || (path && m->member == k_subscript_name))));   // a mutator, or a store into a character, writes the place its string is read from
	if (stays) { return result; }
	result.reference = route.reference;
	const detail::receiver_path walk(r);
	const bool whole = walk.found_again() && (walk.links() == 0 || (m->member != k_handle_reset_name && (walk.links() == 1 || route.plain)));   // a member's reset() writes the place of the handle
	result.read = certain ? (route.over_handle != 0 ? receiver_read::over_handle : receiver_read::after) : whole ? receiver_read::kept : receiver_read::path;
	if (certain) {
		result.over_handle = route.over_handle;
		result.cls = cls;
	}
	return result;
}

// Argument k, just compiled, is an element or a member read by its place, and what takes it takes a value: index_flag_value_argument, k_get_member_value.
// A function a probe finds ahead of the arguments stays the callee whatever they run; any other callee is found once they ran. A class value's copy stays
// the bind's, so a member is one where the parameter is declared a scalar, a handle or a text, or the checker knows it a scalar
void vm_compiler::note_value_argument(const expression& call, const std::vector<expression_ptr>& args, size_t k) {
	const auto* const member = args[k]->get_type() == node_type::member_expr ? static_cast<const member_expr*>(args[k].get()) : nullptr;
	if (!register_source_ || (member ? !member->place_read : args[k]->get_type() != node_type::binary_expr || chunk_->code.back().op != opcode::op_index)) { return; }
	const auto taker = argument_taker(call);
	if (taker ? k >= taker->parameters.size() || taker->parameters[k].is_reference || taker->parameters[k].follows_argument : !member || k >= 64 || ((arguments_a_host_writes(call) >> k) & 1u)) { return; }
	const auto* named = call.get_type() == node_type::call_expr ? static_cast<const call_expr*>(&call) : nullptr;
	const bool probed = named && named->callee->get_type() == node_type::identifier_expr && (!taker || !named->proven_callee_decl.expired() || !named->settled_overload.expired());
	if (!probed && std::any_of(args.begin() + static_cast<std::ptrdiff_t>(k) + 1, args.end(), [this](const expression_ptr& later) { return !runs_nothing(later.get()); })) { return; }
	if (!member) {
		const type_info* const container = static_cast<const binary_expr*>(args[k].get())->subscript_container;
		const type_info* const taken = taker ? taker->parameters[k].type.get() : nullptr;
		const bool converts = taken && taken->base_type == script_value_type::jai_object_type && !(container && taken == (container->is_map() ? container->value_type() : container->element_type()).get());
		if (!converts) { chunk_->code.back().a |= index_flag_value_argument; }   // a constructor of the parameter's class may take the element by its T&
		return;
	}
	if ((taker && detail::transient_read_marker::takes_copy(taker->parameters[k].type)) || (member->static_kind != static_kind_none && member->static_kind < static_kind_other)) { read_for_value(member); }
}

// The members the argument just compiled ends with, each read for its value, and the element they are read from
void vm_compiler::read_for_value(const expression* argument) {
	const bool member = argument->get_type() == node_type::member_expr && static_cast<const member_expr*>(argument)->place_read;
	for (size_t ip = chunk_->code.size(); register_source_ && member && ip-- > 0; argument = static_cast<const member_expr*>(argument)->object.get()) {
		vm_instruction& read = chunk_->code[ip];
		if (argument->get_type() == node_type::binary_expr && read.op == opcode::op_index) { read.a |= index_flag_transient_read; }
		if (read.op != opcode::op_get_member || read.b != 0 || chunk_->nodes[read.a].get() != argument) { return; }
		read.c |= k_get_member_value;
	}
}

// The captures the parse stamps, but where every later argument runs nothing (runs_nothing) a handle's and a T& parameter's, nor the place of one taken
// by value: a T& declared since finds it at the call. A class value's copy stays the one made here: its destructor shows where a later argument's read raises
std::vector<uint8_t> vm_compiler::argument_captures(const expression& call, const std::vector<expression_ptr>& args) {
	std::vector<uint8_t> result;
	detail::transient_read_marker::stamp_arg_captures(args, result);
	const auto taker = result.empty() ? nullptr : argument_taker(call);
	for (size_t k = result.size(); k-- > 0 && runs_nothing(args[k + 1].get());) {
		if (taker && k < taker->parameters.size()) { result[k] &= taker->parameters[k].is_reference ? 0 : detail::transient_read_marker::arg_capture_kind_mask; }
		if (handle_type(receiver_route_of(args[k].get()).type)) { result[k] = 0; }
	}
	for (size_t k = 0; k < result.size(); ++k) { if (args[k]->get_type() == node_type::call_expr && static_cast<const call_expr*>(args[k].get())->split_local) { result[k] = 0; } }
	return result;
}

// argument k's value is taken now when a later argument may write what it read (argument_captures), and a place the stamp marks
// carries its node for a reference parameter's binding; a private local proven primitive loads as a plain value and needs nothing
size_t vm_compiler::emit_arg_capture(const std::vector<uint8_t>& captures, size_t k, const expression_ptr& arg, uint32_t where, uint32_t form) {
	if (k >= captures.size() || captures[k] == 0 || primitive_local(arg.get())) return SIZE_MAX;
	const bool place = (captures[k] & detail::transient_read_marker::arg_capture_lvalue) && (form != capture_form_opaque || detail::binds_reference(static_cast<detail::arg_binding>(where)));
	const uint32_t node = place ? add_node(arg) + 1 : 0;
	const size_t ip = emit(opcode::op_capture_arg, where, static_cast<uint32_t>(k),
		(captures[k] & detail::transient_read_marker::arg_capture_kind_mask) | (form << 2) | (node << capture_place_shift));
	if (form == capture_form_probe) { capture_sites_[where].push_back(ip); }
	return ip;
}

const call_expr* vm_compiler::splice_format_call(const expression* e) {
	if (!e || e->get_type() != node_type::call_expr) return nullptr;
	const auto* c = static_cast<const call_expr*>(e);
	if (c->arguments.size() != 2 || !c->callee || c->callee->get_type() != node_type::identifier_expr) return nullptr;
	const auto* callee = static_cast<const identifier_expr*>(c->callee.get());
	if (!callee->binding.global_qualified || callee->name != detail::k_splice_formatter) return nullptr;
	const expression* spec = c->arguments[1].get();
	if (spec->get_type() != node_type::literal_expr || static_cast<const literal_expr*>(spec)->value.raw_storage_index() != script_value::TYPEID_STRING) return nullptr;
	detail::format_spec parsed;
	return detail::parse_format_spec(static_cast<const literal_expr*>(spec)->value.unchecked_as_string(), parsed) ? c : nullptr;
}

uint32_t vm_compiler::add_splice_format(const call_expr* c) {
	splice_format row;
	row.raw = static_cast<const literal_expr*>(c->arguments[1].get())->value.unchecked_as_string();
	detail::parse_format_spec(row.raw, row.spec);
	chunk_->splice_formats.push_back(std::move(row));
	return static_cast<uint32_t>(chunk_->splice_formats.size());
}

// binary_shape_math: a class value on either side keeps its operator's road
static uint32_t binary_shape_of(const binary_expr& b) {
	const auto number = [](uint8_t kind) { return kind == static_kind_int || kind == static_kind_float; };
	const uint8_t l = b.left->static_kind, r = b.right->static_kind;
	const bool math = l == static_kind_math ? r == static_kind_math || number(r) : r == static_kind_math && number(l);
	const token_type t = b.op.type;
	return math && !b.op.joins_text && (t == token_type::plus || t == token_type::minus || t == token_type::star || t == token_type::slash) ? binary_shape_math : binary_shape_none;
}

// A binary: its shapes (compile_binary_shaped), else the stack form, its left operand first. A left operand that takes the stack form
// too is walked here rather than recursed into, so a long left-leaning chain (y + y + ... + y) compiles at any length
JAI_NOINLINE void vm_compiler::compile_binary(const std::shared_ptr<binary_expr>& expr) {
	const takers_open open{*this};
	std::vector<std::shared_ptr<binary_expr>> spine;
	std::shared_ptr<binary_expr> at = expr;
	const binary_expr* not_append_chain = nullptr;   // a `+` known to be no append chain
	const auto operate = [this](const binary_expr* b) { emit(opcode::op_binary, static_cast<uint32_t>(b->op.type), binary_shape_of(*b), b->op.joins_text ? 1u : 0u); };
	for (;;) {
		if (engine_ && detail::operand_is_argument(const_cast<engine&>(*engine_), *at) && (!class_operator_proven(at.get()) || const_use_here(at.get()) == detail::const_use_binary)) {   // the general operation: it holds the place
			at = std::make_shared<binary_expr>(*at);
			at->right = detail::operand_place(const_cast<engine&>(*engine_), at->right);
		}
		const size_t shaped_from = chunk_->code.size();
		if (compile_binary_shaped(at, not_append_chain)) {
			if (register_source_) { note_static_kind(shaped_from, at.get()); }   // a left operand walked here (a subscript): its value's kind, as compile_expression notes one
			break;
		}
		const expression_ptr& left = at->left;
		if (left->get_type() != node_type::binary_expr || left->result_kept || left->part_taken || operand_taken(*at)) {
			compile_operands(*at);
			operate(at.get());
			break;
		}
		spine.push_back(at);
		emit_const_guard(left);   // what compile_expression does ahead of the dispatch
		at = std::static_pointer_cast<binary_expr>(left);
		// a `+` that is no append chain has a `+` left that is none either (the same head, one link fewer), but a template's join, one at any head
		not_append_chain = spine.back()->op.type == token_type::plus && at->op.type == token_type::plus && !at->op.joins_text ? at.get() : nullptr;
	}
	for (auto it = spine.rbegin(); it != spine.rend(); ++it) {
		const binary_expr* b = it->get();
		deref_ahead_of(b->left.get(), b->right.get());
		compile_expression(b->right);
		operate(b);
	}
}

// L op R as the call of its operator, L's method
std::shared_ptr<call_expr> vm_compiler::operator_call(const binary_expr& b) const {
	const auto fn = b.proven_operator.lock();
	const uint64_t id = symbolizer_->intern(fn ? std::string_view(fn->name) : b.op.type == token_type::left_bracket ? k_subscript_name : std::string_view(detail::binary_op_name(b.op.type)));
	auto member = std::make_shared<member_expr>(b.location, b.left, symbolizer_->get_string(id), id, false);
	return std::make_shared<call_expr>(b.location, member, std::vector<expression_ptr>{b.right});
}

// The left operand is a receiver the right one may move, replace or remove (binary_expr::left_value): a call that runs code is written there
// (binary_expr::left_receiver, asked first: it is one look at each level of a nest), and neither a private local nor a fresh value holds it
bool vm_compiler::operand_taken(const binary_expr& b) {
	const auto held_result = [this](const expression* e) { return e->get_type() == node_type::call_expr && handle_results_.count(static_cast<const call_expr*>(e)) != 0; };
	const expression* left = b.left.get();
	const node_type kind = left->get_type();
	if (!b.left_receiver || b.left_value || held_result(b.right.get()) || leaves_receiver(b.right.get()) || stays_in_place(left, b.right.get())) { return false; }
	const token_type op = kind == node_type::binary_expr ? static_cast<const binary_expr*>(left)->op.type : token_type::left_bracket;
	return kind != node_type::literal_expr && kind != node_type::this_expr && !detail::transient_read_marker::is_value_binary_op(op) &&
	       !(kind == node_type::call_expr && (held_result(left) || gives_value(static_cast<const call_expr*>(left))));
}

// Evaluating it runs no script and writes nothing: what the parse knows so (runs_code), a quiet read (which has no call written in it), a plain field,
// and the arithmetic and elements the checker proved over them, but for a getter behind a name in it (reads_a_getter). Each node is asked once
bool vm_compiler::runs_nothing(const expression* e) {
	if (e->get_type() == node_type::binary_expr) {
		const auto* b = static_cast<const binary_expr*>(e);
		if (b->op.type == token_type::left_bracket ? detail::transient_read_marker::container_type(b->subscript_container) && !b->subscript_container->is_map() : b->static_operand_class != operand_class_unknown) {
			return runs_nothing(b->left.get()) && runs_nothing(b->right.get());
		}
		if (b->left_receiver) { return false; }
	}
	if (e->get_type() == node_type::member_expr) {
		if (receiver_route_of(e).plain) { return true; }
		const auto& member = static_cast<const member_expr&>(*e);   // an element's plain field
		const bool element = !member.is_static && !member.null_safe && member.object->get_type() == node_type::binary_expr && !program_region_ && rests_on(member.object.get());
		std::shared_ptr<class_definition> held;
		const type_info* declared = nullptr;
		if (const class_definition* const cls = element ? class_of(member.object.get(), held) : nullptr; cls && plain_field(*cls, member.member_id, declared)) { return runs_nothing(member.object.get()); }
	}
	return !runs_code(e) || (detail::transient_read_marker::calls_nothing<true>(e) && quiet_index(e));
}

// A reference bound to it may name a host's property, whose getter each read runs: anything but an element, a map entry's half, a script class's field and
// a name that runs none
bool vm_compiler::may_name_a_property(const expression* bound) {
	if (bound->get_type() == node_type::identifier_expr) { return reads_a_getter(bound); }
	if (const auto* member = bound->get_type() == node_type::member_expr ? static_cast<const member_expr*>(bound) : nullptr) { return !member->entry_half && (member->is_static || !receiver_route_of(bound).plain); }
	return bound->get_type() != node_type::binary_expr || !detail::transient_read_marker::container_type(static_cast<const binary_expr*>(bound)->subscript_container);
}

// The program scope's variable of the name holds a value now, no reference: the code rests on the name, a later declaration of it drops the code
bool vm_compiler::names_program_value(const identifier_expr& name) const {
	if (!engine_ || detail::engine_access::parallel_region_active(*engine_) || ((member_class_ || chunk_->statics.cls) && !name.binding.is(name_binding::program))) { return false; }
	const auto program = detail::engine_access::get_global_environment(*engine_);
	const script_value* held = program ? program->get_value_ptr(name.symbol_id) : nullptr;
	return held && !held->is_reference() && rests_on_name(name);
}

// A name read in it may be a host's property: a T& parameter, a reference to what may name one, a program variable that is a reference. A container
// stands ahead of it; a call's receiver is read behind it either way
bool vm_compiler::reads_a_getter(const expression* e, bool parameters) {
	if (e->get_type() == node_type::identifier_expr) {
		const auto* name = static_cast<const identifier_expr*>(e);
		const name_binding& binding = name->binding;
		if (const uint32_t slot = identifier_slot_operand(const_cast<identifier_expr*>(name)); slot != k_invalid_u32) {
			return binding.reference_declaration && (!callable_.active || (parameters && callable_.reference_parameter_slots.count(slot)) || callable_.property_references.count(slot));
		}
		if (binding.reference_declaration) { return true; }
		if (binding.is(name_binding::field)) { return !member_class_ || member_class_->field_slot(name->symbol_id) == class_definition::k_no_field_slot; }
		return !binding.is_local() && !binding.is(name_binding::constant) && !names_program_value(*name) && !static_receiver_type(e);
	}
	if (e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static) {
		return !static_cast<const member_expr*>(e)->enum_constant && !receiver_route_of(e).type;
	}
	const auto* call = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
	const auto* callee = call && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
	bool result = false;
	detail::for_each_child_expression(e, [&](const expression* child) { result = result || (!(child == callee && callee->is_static) && reads_a_getter(child, parameters)); });
	return result;
}

// Nothing in it runs code but the calls written there: no getter behind a name or a member, no operator of a container's own. An operator over operands
// of no known kind shows in the register body, which leaves ahead of the getter behind a T& container it counts or reads an element of
bool vm_compiler::calls_alone_run(const expression* e, bool container) {
	if (e->get_type() == node_type::call_expr) {
		const auto* call = static_cast<const call_expr*>(e);
		if (const auto* counted = declared_container_receiver(call); counted && runs_nothing(e)) { return calls_alone_run(counted, true); }
		const auto* method = call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
		return (method ? method->is_static || calls_alone_run(method->object.get()) : calls_alone_run(call->callee.get())) &&
		       std::all_of(call->arguments.begin(), call->arguments.end(), [this](const expression_ptr& a) { return calls_alone_run(a.get()); });
	}
	if (e->get_type() == node_type::binary_expr) {
		const auto* b = static_cast<const binary_expr*>(e);
		if (b->op.type != token_type::left_bracket || (detail::transient_read_marker::container_type(b->subscript_container) && !b->subscript_container->is_map())) {
			return calls_alone_run(b->left.get(), b->op.type == token_type::left_bracket) && calls_alone_run(b->right.get());
		}
	}
	return runs_nothing(e) && !reads_a_getter(e, !container || e->get_type() != node_type::identifier_expr);
}

// The element E[k] ahead of an index that runs nothing but a getter behind a T& container: until that getter runs, reading it again finds the same
bool vm_compiler::reads_again(const expression* container, const expression* index) {
	const auto quiet = [this](const expression* e, bool holds = false) { return runs_nothing(e) && calls_alone_run(e, holds); };
	const auto* element = container->get_type() == node_type::binary_expr ? static_cast<const binary_expr*>(container) : nullptr;
	return register_source_ && element && quiet(index) && quiet(element->left.get(), true) && quiet(element->right.get()) && detail::transient_read_marker::builtin_operand(element->right.get());
}

// No code it runs can move or replace the receiver read ahead of it: q.size() runs the getter behind q
bool vm_compiler::leaves_receiver(const expression* argument) {
	return runs_nothing(argument) && (detail::transient_read_marker::calls_nothing<true>(argument) || !reads_a_getter(argument));
}

// A text's direct call has the text read ahead: a getter behind a name in its arguments is not looked for
bool vm_compiler::leaves_receiver(const call_expr& call, const expression* argument) {
	const bool text = call.builtin_receiver == 1 || (call.builtin_receiver == 0 && call.builtin_receiver_open && builtins_ && builtins_->string_index.count(static_cast<const member_expr*>(call.callee.get())->member_id));
	return text ? runs_nothing(argument) : leaves_receiver(argument);
}

bool vm_compiler::arguments_leave_receiver(const call_expr& call) {
	return std::all_of(call.arguments.begin(), call.arguments.end(), [&](const expression_ptr& a) { return leaves_receiver(call, a.get()); });
}

// the member reads over an element, each handing back a reference, and the element's own, so that a view of the last follows the element
static expression_ptr element_places(const expression_ptr& path, chunk& code) {
	if (path->get_type() != node_type::member_expr) {
		if (!static_cast<const binary_expr*>(path.get())->transient_element_read) { return path; }
		const auto element = std::make_shared<binary_expr>(*static_cast<const binary_expr*>(path.get()));
		element->transient_element_read = false;
		return element;
	}
	const auto link = std::make_shared<member_expr>(*static_cast<const member_expr*>(path.get()));
	link->object = element_places(link->object, code);
	link->place_read = member_expr::place_read_field;
	if (const auto* stored = code.store_through(path.get())) { code.stores_through.push_back({ link, stored->store, stored->link }); }
	return link;
}

// A container or a receiver may be read behind an index or arguments that run nothing, where a program's T& is not what names it: a name's read has no
// exit ahead of a getter (reg_compiler's note_getter)
bool vm_compiler::read_behind(const expression* container) {
	const auto* name = container->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(container) : nullptr;
	return register_source_ && !(name && name->binding.reference_declaration && identifier_slot_operand(const_cast<identifier_expr*>(name)) == k_invalid_u32);
}

// The operands of L op R on the stack, the left one taken as a method call's receiver is (receiver_form_of; KEEP BYTE-PARALLEL with the
// interpreter's take_left_operand)
vm_compiler::operand_order vm_compiler::compile_operands(const binary_expr& b) {
	using marker = detail::transient_read_marker;
	const bool subscript = b.op.type == token_type::left_bracket;
	if (!operand_taken(b)) {
		compile_expression(b.left);
		if (!subscript || marker::value_element(b.left.get())) {
			deref_ahead_of(b.left.get(), b.right.get());
		}
		const size_t right = chunk_->code.size();
		compile_expression(b.right);
		const bool late = subscript && (read_behind(b.left.get()) || (register_source_ && quiet_index(b.right.get()))) && runs_nothing(b.right.get()) && !reads_a_getter(b.right.get(), false);   // an index table is given by reference often, a host's property seldom
		return { 0, late ? static_cast<uint32_t>(chunk_->code.size() - right) : 0 };
	}
	const std::shared_ptr<call_expr> call = operator_call(b);
	receiver_form reads = receiver_form_of(*call);
	if (subscript && reads.read == receiver_read::after && !reads.reference && !register_source_) {   // a register body's receiver step is no word of its own
		compile_expression(b.right);
		compile_expression(b.left);
		return { index_flag_index_first, 0 };
	}
	const detail::receiver_path path(b.left.get());
	if (reads.read == receiver_read::kept || (!subscript && reads.read == receiver_read::path && path.found_again())) {   // an operator's number or text is what it reads ahead
		const uint32_t node = add_node(b.left) + 1, any = subscript ? k_receiver_any : 0;
		compile_expression(b.left);
		emit_receiver_keep(node, any, call->arguments);
		compile_expression(b.right);
		emit_receiver_step(receiver_take_kept, 1 | any, node);
		return {};
	}
	if (reads.read == receiver_read::ahead) {
		const size_t from = chunk_->code.size();
		compile_expression(marker::element_receiver(b.left.get()) ? element_places(b.left, *chunk_) : b.left);
		if (!marker::names_variable(b.left.get()) && !marker::path_receiver(b.left.get())) {
			const bool result = b.left->get_type() == node_type::call_expr;
			if (subscript) { emit_receiver_step(receiver_view, reads_again(b.left.get(), b.right.get()) ? k_receiver_late | static_cast<uint32_t>(chunk_->code.size() - from) : result); } else { emit(opcode::op_deref_top, result ? deref_operand_result : deref_operand); }
		}
	} else if (reads.read == receiver_read::path) {
		compile_expression(path_object(b.left, path.links()));
		emit_receiver_step(receiver_path_ahead, 0, add_node(b.left) + 1);
		emit_receiver_step(receiver_path_let_go, !subscript);
	} else {
		emit_receiver_ahead(*call, reads);
	}
	compile_expression(b.right);
	if (reads.read != receiver_read::ahead) { emit_receiver_after(*call, reads); }
	return { 0, register_source_ && subscript && reads.read == receiver_read::after ? 1u : 0u };
}

bool vm_compiler::class_operator_proven(const binary_expr* expr) const {
	if (!engine_ || !register_source_ || expr->op.joins_text) { return false; }
	const auto fn = expr->proven_operator.lock();
	if (fn && expr->operator_settled && expr != settled_compound_ && !operator_taken(*expr)) { return false; }
	return fn && (expr->op.type != token_type::left_bracket || subscript_is_call(*fn)) && !detail::placed_operand(expr->right.get());
}

bool vm_compiler::subscript_is_call(const function_decl& fn) {
	if (fn.parameters.size() != 1) { return false; }
	const parameter& index = fn.parameters[0];
	if (index.is_reference) { return index.is_const; }
	if (!index.type || index.type->dynamic_slot) { return false; }
	switch (index.type->base_type) {
	case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
	case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type: return true;
	default: return false;
	}
}

// f(args) on a class value is a call of its operator(). A field of another object is read apart from the call only where no argument can
// change what it is read through
bool vm_compiler::call_operator_proven(const call_expr& call) {
	if (!engine_ || !register_source_ || call.proven_operator.expired() || namespace_callee(&call) || const_use_here(call.callee.get()) == detail::const_use_call) { return false; }
	if (call.callee->get_type() != node_type::member_expr) { return true; }
	const expression* within = call.callee.get();
	while (within->get_type() == node_type::member_expr || within->get_type() == node_type::binary_expr) {
		if (within->get_type() == node_type::member_expr) {
			const auto* const field = static_cast<const member_expr*>(within);
			if (field->is_static || field->null_safe || !field->object) { return false; }
			within = field->object.get();
		} else {
			const auto* const element = static_cast<const binary_expr*>(within);
			if (element->op.type != token_type::left_bracket || !element->subscript_container) { return false; }
			within = element->left.get();
		}
	}
	return (within->get_type() == node_type::identifier_expr || within->get_type() == node_type::this_expr) && arguments_leave_receiver(call);
}

// A class operator the checker proved is a call of the left operand's operator method: the operands as the stack form pushes them, then
// op_class_operator over a site whose member is the operator's name and whose one argument is the right operand (its general operation
// is op_binary's, a subscript's op_index's). A comparison another operator answers is made of that one's result: a != b is !(a == b),
// a < b is (a <=> b) < 0
JAI_NOINLINE void vm_compiler::compile_class_operator(const std::shared_ptr<binary_expr>& written) {
	const bool placed = detail::operand_is_argument(const_cast<engine&>(*engine_), *written);
	const std::shared_ptr<binary_expr> expr = placed ? std::make_shared<binary_expr>(*written) : written;
	if (placed) { expr->right = detail::class_operand(const_cast<engine&>(*engine_), expr->right); }
	compile_operands(*expr);
	const auto call = operator_call(*expr);
	static_cast<const member_expr*>(call->callee.get())->receiver_taken = operand_taken(*expr);
	call_site site;
	if (expr->operator_settled) { site.overload = expr->proven_operator; }
	site.member_node = add_node(call->callee);
	site.call_node = add_node(call);
	const token_type op = expr->op.type;
	if (op == token_type::left_bracket && !(placed && expr->right->get_type() == node_type::identifier_expr)) {   // the index's value, as an argument no name spells
		if (!placed && expr->right->get_type() != node_type::literal_expr && expr->right->get_type() != node_type::identifier_expr) { emit(opcode::op_deref_top); }
		site.arg_symbols.push_back(UINT64_MAX);
		site.arg_slots.push_back(k_invalid_u32);
	} else {
		record_argument_source(site, expr->right, 1);
	}
	site.binding |= call_site::class_operand;
	site.operand_placed = placed;
	const char* const compares = detail::comparison_name(op);
	site.operand_asked = compares && op != token_type::spaceship;
	const bool rewritten = compares && static_cast<const member_expr*>(call->callee.get())->member != compares;
	if (rewritten) { site.answers_for = symbolizer_->intern(compares); }
	chunk_->call_sites.push_back(std::move(site));
	emit(opcode::op_class_operator, 1, static_cast<uint32_t>(chunk_->call_sites.size() - 1), static_cast<uint32_t>(op));
	if (rewritten && op == token_type::bang_equal) {
		emit(opcode::op_unary, static_cast<uint32_t>(token_type::bang));
	} else if (rewritten) {
		emit(opcode::op_const, add_constant(script_value(static_cast<script_int>(0), static_cast<engine*>(nullptr))));
		emit(opcode::op_binary, static_cast<uint32_t>(op), binary_shape_none, 0u);
	}
}

// The container of a subscript names a place: by its shape, or where its chain of subscripts starts from a call the load proved to return a T&. What
// any other call gave tells it by its value (detail::subscript_base_is_lvalue)
bool vm_compiler::names_place(const expression* container) const {
	if (is_lvalue_shaped_container(container)) { return true; }
	if (!is_lvalue_shaped(container)) { return false; }
	const expression* root = detail::written_operand(container);
	while (root->get_type() == node_type::binary_expr && detail::read_chain_link(root)) { root = detail::written_operand(detail::link_base(root)); }
	const type_info* const made = made_type(*root);
	return made && made->is_reference();
}

JAI_NOINLINE bool vm_compiler::compile_binary_shaped(const std::shared_ptr<binary_expr>& expr, const binary_expr* a_not_append_chain) {
	if (expr->op.type == token_type::question_question) {
		// the left value stays when it is not null; a null is replaced by the right operand, which runs only then
		compile_expression(expr->left);
		const size_t null_jump = emit(opcode::op_null_guard, k_invalid_u32, 1);
		const size_t done_jump = emit(opcode::op_jump, k_invalid_u32);
		patch_jump(null_jump, chunk_->code.size());
		emit(opcode::op_pop);
		compile_expression(expr->right);
		patch_jump(done_jump, chunk_->code.size());
		return true;
	}
	if (expr->op.type == token_type::ampersand_ampersand || expr->op.type == token_type::pipe_pipe) {
		// the left side is jumping code (nested && / ||, no bool materialized between them); the right side is
		// the value, made a bool
		flush_kills();
		const uint32_t first_ip = static_cast<uint32_t>(chunk_->code.size());
		std::vector<size_t> short_jumps;
		if (expr->op.type == token_type::ampersand_ampersand) { compile_branch_condition(expr->left, short_jumps); }
		else { compile_branch_condition_true(expr->left, short_jumps); }
		const bool conjunction = expr->op.type == token_type::ampersand_ampersand;
		compile_expression(expr->right);
		emit(opcode::op_to_bool);
		size_t jump_end = emit(opcode::op_jump, k_invalid_u32);
		for (size_t at : short_jumps) { patch_jump(at, chunk_->code.size()); }
		emit(conjunction ? opcode::op_false : opcode::op_true);
		patch_jump(jump_end, chunk_->code.size());
		return true;
	}

	if (const_use_here(expr.get()) == detail::const_use_binary) [[unlikely]] {
		// a const operand through a var: the operator's dispatch is judged on the operands' values, between them and the operator
		compile_operands(*expr);
		emit_guard(expr, 1);
		emit(opcode::op_binary, static_cast<uint32_t>(expr->op.type), binary_shape_none, expr->op.joins_text ? 1u : 0u);
		return true;
	}

	if (class_operator_proven(expr.get())) {
		compile_class_operator(expr);
		return true;
	}

	if (expr->op.type == token_type::left_bracket) {
		uint32_t flags = names_place(expr->left.get()) ? index_flag_lvalue_shape : 0;
		if (map_key_plain_type(declared_type_of(expr->left.get()))) { flags |= index_flag_key_plain; }
		if (expr->transient_element_read && !oracle_form()) {
			flags |= index_flag_transient_read;
		}
		const operand_order order = compile_operands(*expr);
		if (returned_element_keeps(*expr)) {
			emit(opcode::op_ref_return_lvalue, add_node(expr), chain_starts_off_frame_values(expr.get()) ? 1u : 0u, ref_return_element | (flags | order.flags) << ref_return_index_shift);
		} else {
			emit(opcode::op_index, flags | order.flags, order.behind_container);
		}
		return true;
	}

	return false;
}

uint32_t vm_compiler::temp_symbol_index() {
	// One shared symbols entry per chunk: "\x01tmp" cannot lex as a script identifier (no collision with catch vars or user names), and
	// the frame-slot hit returns before the symbol is ever consulted for resolution.
	if (temp_symbol_index_ == k_invalid_u32) {
		temp_symbol_index_ = add_symbol(symbolizer_->intern("\x01tmp"));
	}
	return temp_symbol_index_;
}

fused_operand vm_compiler::make_fused_operand(const expression* e) {
	fused_operand out;
	if (e->get_type() == node_type::identifier_expr) {
		auto* ident = const_cast<identifier_expr*>(static_cast<const identifier_expr*>(e));
		out.slot = identifier_slot_operand(ident);
		out.symbol = add_symbol(ident->symbol_id);
		if (ident->binding.global_qualified) {
			out.load_flags |= load_flag_global_only;
		}
		if (!ident->name.empty() && (ident->name.front() == 'w' || ident->name.front() == 's') &&
		    (ident->name.find("weak_ptr<") == 0 || ident->name.find("shared_ptr<") == 0)) {
			out.load_flags |= load_flag_type_ctor;
		}
		out.direct = out.slot != k_invalid_u32 && out.load_flags == 0;
		out.this_slot = this_field_slot_of(ident);
		out.this_global = out.slot == k_invalid_u32 && !out.this_slot && out.load_flags == 0 && this_global_of(ident);
	} else {
		out.const_index = add_constant(static_cast<const literal_expr*>(e)->value);
	}
	return out;
}

JAI_NOINLINE void vm_compiler::compile_unary(const std::shared_ptr<unary_expr>& expr) {
	if (expr->op.type == token_type::plus_plus || expr->op.type == token_type::minus_minus) {
		if (expr->operand->get_type() == node_type::identifier_expr) {
			auto* ident = static_cast<identifier_expr*>(expr->operand.get());
			uint32_t flags = 0;
			if (expr->is_postfix) flags |= incdec_flag_postfix;
			if (expr->op.type == token_type::plus_plus) flags |= incdec_flag_increment;
			if (ident->binding.global_qualified) flags |= incdec_flag_global_only;
			const size_t step_ip = emit(opcode::op_incdec, add_symbol(ident->symbol_id), identifier_slot_operand(ident), flags);
			note_bare_name(step_ip, ident, chunk_->code[step_ip].a);
		} else {
			compile_expression(expr->operand);
			emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::invalid_assignment_target), k_invalid_u32, k_invalid_u32);
		}
		return;
	}
	compile_expression(expr->operand);
	if (const auto fn = engine_ && register_source_ ? expr->proven_operator.lock() : nullptr) { emit_operator_call(*expr, expr->operand, *fn, expr->op.type); }
	else { emit(opcode::op_unary, static_cast<uint32_t>(expr->op.type)); }
}

// The operation e on the value on the stack, `object`, as the call of its class's method fn, which takes no argument
call_site& vm_compiler::emit_operator_call(const expression& e, const expression_ptr& object, const function_decl& fn, token_type operation) {
	const uint64_t id = symbolizer_->intern(fn.name);
	const auto method = std::make_shared<member_expr>(e.location, object, symbolizer_->get_string(id), id, false);
	call_site site;
	site.member_node = add_node(method);
	site.call_node = add_node(std::make_shared<call_expr>(e.location, method, std::vector<expression_ptr>{}));
	chunk_->call_sites.push_back(std::move(site));
	emit(opcode::op_class_operator, 0, static_cast<uint32_t>(chunk_->call_sites.size() - 1), static_cast<uint32_t>(operation));
	return chunk_->call_sites.back();
}

uint32_t vm_compiler::string_target_site_for(const expression_ptr& target) {
	auto* sub = static_cast<binary_expr*>(target.get());
	string_target_site site;
	if (sub->left->get_type() == node_type::identifier_expr) {
		auto* ident = static_cast<identifier_expr*>(sub->left.get());
		site.base_slot = identifier_slot_operand(ident);
		site.base_symbol = add_symbol(ident->symbol_id);
	} else if (!detail::is_member_final_ref_lvalue(sub->left.get()) && !static_member_arg(sub->left.get())) {
		return k_invalid_u32;
	}
	site.node = add_node(target);
	chunk_->string_target_sites.push_back(site);
	return static_cast<uint32_t>(chunk_->string_target_sites.size() - 1);
}

// Only a literal can move past an arbitrary target without an effect proof. A local read may observe a write performed by
// the target's receiver, index or getter, even though the read itself cannot raise or write.
bool vm_compiler::compound_rhs_inert(const expression* e) {
	return e->get_type() == node_type::literal_expr;
}

// Emitted ahead of any other hold on the value (a read chain's, keep_result's), so its count is its own; a handle or a T& the declarations prove needs none
JAI_NOINLINE void vm_compiler::guard_stored_root() {
	const expression& root = *std::exchange(stored_.root, nullptr);
	if (root.get_type() == node_type::new_expr || (root.get_type() == node_type::cast_expr && static_cast<const cast_expr&>(root).by_reference)) { return; }
	const auto maker = root.get_type() == node_type::call_expr ? argument_taker(root) : nullptr;
	if (jai::detail::returns_a_place(maker && !maker->is_coroutine ? maker->return_type.get() : nullptr)) { return; }
	emit(opcode::op_const_guard, add_node(*stored_.store), 3);
}

JAI_NOINLINE void vm_compiler::compile_assignment(const std::shared_ptr<assignment_expr>& written, bool as_statement) {
	std::shared_ptr<assignment_expr> expr = written;
	if (engine_ && detail::operand_is_argument(const_cast<engine&>(*engine_), *written)) {
		expr = std::make_shared<assignment_expr>(*written);
		expr->value = detail::operand_place(const_cast<engine&>(*engine_), expr->value);
	}
	const bool compound = expr->op.type != token_type::equal;
	const stored_scope stored{*this, expr};
	if (expr->target->get_type() == node_type::identifier_expr) {
		auto* ident = static_cast<identifier_expr*>(expr->target.get());
		compile_expression(expr->value);
		if (expr->first_is_var) { emit(opcode::op_const_guard, add_node(expr->value), 2); }
		if (!compound) {
			uint32_t flags = is_lvalue_shaped(expr->value.get()) ? store_flag_rhs_lvalue : 0;
			if (detail::reads_part_of_temporary(expr->value.get())) flags |= store_flag_temporary_part;
			if (ident->binding.reference_declaration) flags |= store_flag_ref_alias;
			flags |= takes_temporary_flag(ident, expr->value.get(), *chunk_, identifier_slot_operand(ident));
			if (ident->binding.var_declaration) flags |= store_flag_var_target;
			if (ident->binding.global_qualified) flags |= store_flag_global_only;
			if (expr->static_store_proof == proof_same_type) flags |= store_flag_same_type;
			const size_t store_ip = emit(opcode::op_store, add_symbol(ident->symbol_id), identifier_slot_operand(ident), flags); note_bare_name(store_ip, ident, chunk_->code[store_ip].a);
			note_ident_node(store_ip, expr->target);
		} else {
			uint32_t kind = compound_kind_for_token(expr->op.type);
			if (!as_statement) kind |= compound_flag_result_needed;
			if (ident->binding.global_qualified) kind |= compound_flag_global_only;
			if (ident->binding.reference_declaration) kind |= compound_flag_ref_alias;
			emit_compound_store(add_symbol(ident->symbol_id), identifier_slot_operand(ident), kind, ident);
		}
		return;
	}

	if (expr->target->get_type() == node_type::binary_expr &&
	    static_cast<binary_expr*>(expr->target.get())->op.type == token_type::left_bracket) {
		auto* sub = static_cast<binary_expr*>(expr->target.get());
		uint32_t shape = names_place(sub->left.get()) ? index_flag_lvalue_shape : 0;
		const uint32_t string_site = string_target_site_for(expr->target);
		detail::transient_read_marker::stamp_written_place(sub->left.get(), !operand_taken(*sub) && written_place(sub->left.get(), sub->subscript_container, false));
		if (!compound && as_statement && try_emit_text_builder_index(sub, expr.get(), string_site)) return;
		if (!compound) {
			compile_expression(expr->value);
			deref_ahead_of(expr->value.get(), expr->target.get());
			const operand_order order = compile_operands(*sub);
			emit(opcode::op_index_store, shape | order.flags, order.behind_container, string_site);
		} else {
			// C++17: the value first, then the container and the index; an inert value keeps the
			// target-first shape, which observes the same
			const bool value_first = !compound_rhs_inert(expr->value.get());
			if (value_first) { compile_expression(expr->value); deref_ahead_of(expr->value.get(), expr->target.get()); }
			const operand_order order = compile_operands(*sub);
			shape |= order.flags | order.behind_container << index_behind_shift;
			if (!value_first) { compile_expression(expr->value); }
			uint32_t kind = compound_kind_for_token(expr->op.type);
			if (expr->postfix_old_result) kind |= compound_flag_old_result;
			if (expr->incdec_desugar) kind |= compound_flag_incdec;
			if (value_first) kind |= compound_flag_value_first;
			emit(opcode::op_index_compound_fused, kind, shape, string_site);
		}
		return;
	}

	if (expr->target->get_type() == node_type::member_expr) {
		auto member = std::static_pointer_cast<member_expr>(expr->target);
		if (!compound && as_statement && try_emit_text_builder_member(member, expr.get())) return;
		if (!compound) {
			compile_expression(expr->value);
			if (member->is_static) {
				emit(opcode::op_set_static, add_node(member), qualified_name(member.get()));
			} else {
				deref_ahead_of(expr->value.get(), member.get());
				compile_expression(member->object);
				const uint32_t node = add_node(member);
				note_component_base(node, member.get());
				emit(opcode::op_set_member, node);
			}
		} else {
			// C++17: the right-hand side is sequenced before the target; a literal right side
			// keeps the target-first shape, which observes the same
			const uint32_t named = member->is_static ? qualified_name(member.get()) : 0;   // the op reads the current value itself
			const bool value_first = !named && !compound_rhs_inert(expr->value.get());
			if (named || value_first) { compile_expression(expr->value); deref_ahead_of(expr->value.get(), member.get()); }
			if (member->is_static) {
				if (!named) { emit(opcode::op_get_static, add_node(member)); }
			} else {
				// The receiver is evaluated once: op_dup keeps it under the read for the
				// write-back (a :: target resolves its class inside op_member_compound)
				compile_expression(member->object);
				emit(opcode::op_dup);
				emit(opcode::op_get_member, add_node(member));
			}
			if (!named && !value_first) { compile_expression(expr->value); }
			uint32_t kind = compound_kind_for_token(expr->op.type);
			if (expr->postfix_old_result) kind |= compound_flag_old_result;
			if (expr->incdec_desugar) kind |= compound_flag_incdec;
			if (value_first) kind |= compound_flag_value_first;
			const uint32_t node = add_node(member);
			note_component_base(node, member.get());
			emit(opcode::op_member_compound, node, named, kind);
		}
		return;
	}

	if (detail::reference_target(expr->target.get())) {
		// cast<T&>(e), f() returning T&, a conditional of lvalues, an assignment, a prefix ++/--: the right-hand side first
		// (C++17, its value taken then), then the reference
		compile_expression(expr->value);
		deref_ahead_of(expr->value.get(), expr->target.get());
		compile_expression(expr->target);
		emit(opcode::op_ref_target_store, add_node(expr));
		return;
	}

	emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::invalid_assignment_target),
	     add_message(detail::non_lvalue_target_text(expr->target.get())), k_invalid_u32);
	emit(opcode::op_null);
}

// whether e may reach frame slot `slot`: an identifier naming it anywhere in the tree, or a form the walk does not open
bool vm_compiler::names_slot(const expression* e, uint32_t slot) {
	if (!e) return false;
	switch (e->get_type()) {
	case node_type::literal_expr: return false;
	case node_type::identifier_expr: return identifier_slot_operand(static_cast<identifier_expr*>(const_cast<expression*>(e))) == slot;
	case node_type::binary_expr: { auto* b = static_cast<const binary_expr*>(e); return names_slot(b->left.get(), slot) || names_slot(b->right.get(), slot); }
	case node_type::unary_expr: return names_slot(static_cast<const unary_expr*>(e)->operand.get(), slot);
	case node_type::ternary_expr: { auto* t = static_cast<const ternary_expr*>(e); return names_slot(t->condition.get(), slot) || names_slot(t->then_expression.get(), slot) || names_slot(t->else_expression.get(), slot); }
	case node_type::cast_expr: return names_slot(static_cast<const cast_expr*>(e)->operand.get(), slot);
	case node_type::member_expr: { auto* m = static_cast<const member_expr*>(e); return !m->is_static && names_slot(m->object.get(), slot); }
	case node_type::assignment_expr: { auto* a = static_cast<const assignment_expr*>(e); return names_slot(a->target.get(), slot) || names_slot(a->value.get(), slot); }
	case node_type::call_expr: {
		auto* c = static_cast<const call_expr*>(e);
		if (names_slot(c->callee.get(), slot)) return true;
		for (const auto& a : c->arguments) { if (names_slot(a.get(), slot)) return true; }
		return false;
	}
	default: return true;
	}
}

void vm_compiler::record_argument_source(call_site& site, const expression_ptr& arg, size_t argc) {
	const size_t index = site.arg_symbols.size();
	if (arg->const_argument != 0) [[unlikely]] { site.binding |= call_site::const_argument(index); }
	if (arg->get_type() == node_type::identifier_expr && !temp_value(arg.get())) {
		auto* id = static_cast<identifier_expr*>(arg.get());
		site.arg_symbols.push_back(id->symbol_id);
		site.arg_slots.push_back(identifier_slot_operand(id));
		if (id->binding.global_qualified) {
			site.arg_global.resize(argc, 0);
			site.arg_global[index] = 1;
		}
	} else {
		site.arg_symbols.push_back(UINT64_MAX);
		site.arg_slots.push_back(k_invalid_u32);
		const bool component = arg->get_type() == node_type::member_expr && jai::detail::math::any_component_name(static_cast<const member_expr*>(arg.get())->member);
		if (jai::detail::is_ref_bindable_argument(arg.get()) || static_member_arg(arg.get()) || component) {
			site.arg_lvalue_nodes.resize(argc, k_invalid_u32);
			site.arg_lvalue_nodes[index] = add_node(arg);
		}
	}
}

// a call that stands for a value a temp holds (handle_results_): it moves to the stack where the call's would be pushed
bool vm_compiler::push_handle_result(const call_expr* call) {
	const auto landed = handle_results_.find(call);
	if (landed == handle_results_.end()) return false;
	pending_tail_call_ = false;   // a return's operand: no call is made here for the hint to mark
	emit(opcode::op_load, landed->second, temp_symbol_index(), load_flag_take);
	handle_results_.erase(landed);
	return true;
}

JAI_NOINLINE void vm_compiler::compile_call(const std::shared_ptr<call_expr>& expr) {
	const takers_open open{*this};
	// Consumed HERE so nested arg calls never inherit the return-position hint
	const bool tail_site = pending_tail_call_;
	pending_tail_call_ = false;
	if (const auto* m = expr->callee && expr->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(expr->callee.get()) : nullptr;
	    m && m->object && m->object->get_type() == node_type::super_expr) {
		chunk_->holds_super_calls = true;
	}
	if (expr->split_local > 1) { compile_expression(expr->arguments[expr->split_local - 2u]); return; }
	if (expr->pure_super) [[unlikely]] {   // super::m() of a pure method: KEEP BYTE-PARALLEL with interpreter::visit_call_expr_t
		for (const auto& arg : expr->arguments) { compile_expression(arg, true); }
		if (expr->pure_default) { compile_expression(expr->pure_default, false); }
		else { emit(opcode::op_null); }
		return;
	}
	if (!handle_results_.empty() && push_handle_result(expr.get())) return;
	if (expr->callee->get_type() == node_type::identifier_expr) {
		auto* ident = static_cast<identifier_expr*>(expr->callee.get());
		if (ident->name == "weak_from_this" || ident->name == "shared_from_this") {
			if (!expr->arguments.empty()) {
				emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::argument_count_mismatch),
				     add_message("{0}() takes no arguments"), add_symbol(ident->symbol_id));
				emit(opcode::op_null);
				return;
			}
			emit(opcode::op_from_this, ident->name == "weak_from_this" ? 1u : 0u, add_symbol(ident->symbol_id));
			return;
		}
		// parallel_for chunk-loop intrinsics (detail/parallel_transform.cpp k_parallel_chunk_*):
		// reserved names, one opcode each instead of a native call per element
		if (ident->name == "__jai_parallel_advance" && expr->arguments.size() == 1) {
			compile_expression(expr->arguments[0]);
			emit(opcode::op_parallel_advance);
			return;
		}
		if (expr->regex_constant) {
			site_lease site(pending_sites_);
			site->call_node = add_node(expr);
			site->callee = make_fused_operand(expr->callee);
			for (const auto& arg : expr->arguments) { record_argument_source(*site, arg, expr->arguments.size()); }
			chunk_->call_sites.push_back(std::move(*site));
			chunk_->regex_constants.push_back(chunk::regex_constant{expr->regex_constant, static_cast<uint32_t>(expr->arguments.size())});
			emit(opcode::op_regex_constant, static_cast<uint32_t>(chunk_->call_sites.size() - 1),
			     static_cast<uint32_t>(chunk_->regex_constants.size() - 1), static_cast<uint32_t>(expr->arguments.size()));
			return;
		}
		if (ident->name == "__jai_parallel_element" && expr->arguments.size() <= 1) {
			uint32_t which = 0;   // the zip array index, a literal in the generated skeleton
			if (!expr->arguments.empty() && expr->arguments[0]->get_type() == node_type::literal_expr) {
				const auto& lit = static_cast<const literal_expr*>(expr->arguments[0].get())->value;
				if (lit.is_int()) { which = static_cast<uint32_t>(lit.unchecked_as_int()); }
			}
			emit(opcode::op_parallel_element, which);
			return;
		}
		if ((ident->name == "__jai_parallel_counted" || ident->name == "__jai_parallel_run_end") && expr->arguments.empty()) {
			emit(opcode::op_parallel_element, 0, ident->name == "__jai_parallel_counted" ? 1 : 2);
			return;
		}
	}
	const bool operates = call_operator_proven(*expr);
	const bool own_method = !operates && calls_own_method(*expr);
	if (!operates && !own_method && expr->callee->get_type() == node_type::member_expr) {
		auto member = std::static_pointer_cast<member_expr>(expr->callee);
		// math:: language intrinsics (detail/math_intrinsics.hpp): args + one op_math,
		// no namespace lookup, no call machinery. Arity errors surface from the kernel.
		if (member->is_static) {
			const detail::math_fn fn = detail::math_intrinsic_for_call(member.get());
			if (fn == detail::math_fn::words_) {
				compile_expression(expr->arguments[0]);
				emit(opcode::op_vec_words, static_cast<uint32_t>(static_cast<const identifier_expr*>(expr->arguments[2].get())->binding.slot_index),
				     static_cast<uint32_t>(static_cast<const literal_expr*>(expr->arguments[1].get())->value.unchecked_as_int()));
				return;
			}
			if (fn != detail::math_fn::none && expr->arguments.size() <= 8) {
				for (auto argument = expr->arguments.begin(); argument != expr->arguments.end(); ++argument) {
					compile_expression(*argument);
					const auto later = std::find_if(argument + 1, expr->arguments.end(), [](const expression_ptr& e) { return !detail::transient_read_marker::callout_free(e.get()); });
					if (later != expr->arguments.end()) { deref_ahead_of(argument->get(), later->get()); }
				}
				emit(opcode::op_math, static_cast<uint32_t>(fn), static_cast<uint32_t>(expr->arguments.size()), expr->split_local);
				return;
			}
		}
		if (!member->is_static) {
			size_t null_guard = SIZE_MAX;
			// Probe ip sits outside the call_arg_zone (site index patched after push_back)
			size_t probe_ip = SIZE_MAX;
			size_t receiver_ip = SIZE_MAX;   // the receiver's own load, a map get row's head
			receiver_form reads;
			{
				receiver_ip = chunk_->code.size();
				if (std::any_of(expr->arguments.begin(), expr->arguments.end(), [&](const expression_ptr& a) { return !leaves_receiver(*expr, a.get()) && !stays_in_place(member->object.get(), a.get()); })) {
					reads = receiver_form_of(*expr);
				}
				const bool resets = reads.read == receiver_read::path && member->member == k_handle_reset_name;
				if (reads.read != receiver_read::ahead) { detail::transient_read_marker::stamp_taken_receiver(expr.get(), true, resets && written_place(member->object.get(), expr->builtin_container, true)); }
				if (reads.read == receiver_read::after || reads.read == receiver_read::over_handle) {
					emit_receiver_ahead(*expr, reads);
				} else if (reads.read == receiver_read::kept) {
					compile_expression(member->object);
					probe_ip = emit(opcode::op_probe_member, 0, 0, proven_builtin_receiver(*expr));
					emit_receiver_keep(add_node(member->object) + 1, k_receiver_any | k_receiver_probed, expr->arguments);
					if (member->null_safe) { null_guard = emit(opcode::op_null_guard, k_invalid_u32); }
				} else if (reads.read == receiver_read::path) {
					compile_expression(path_object(member->object, detail::receiver_path(member->object.get()).links()));
					emit_receiver_step(receiver_path_ahead, resets ? 1 : 0, (resets ? add_node(member) : add_node(member->object)) + 1);
					probe_ip = emit(opcode::op_probe_member, 0, 0, proven_builtin_receiver(*expr));
					emit_receiver_step(receiver_path_let_go, k_receiver_probed);
					if (member->null_safe) { null_guard = emit(opcode::op_null_guard, k_invalid_u32); }
				} else {
					compile_taken_receiver(*expr);
					if (member->null_safe) {
						null_guard = emit(opcode::op_null_guard, k_invalid_u32);
					}
					if (call_args_need_probe(*expr)) {
						probe_ip = emit(opcode::op_probe_member, 0, 0, (proven_builtin_receiver(*expr) ? 1u : 0u) | (register_source_ && arguments_leave_receiver(*expr) ? probe_flag_quiet : 0u));
					}
				}
			}
			site_lease site(pending_sites_);
			site->member_node = add_node(member);
			site->call_node = add_node(expr);
			site->overload = settled_overload(*expr);
			site->in_place_check = !member->call_result_discarded && member->object->get_type() != node_type::super_expr &&
			                       is_in_place_method_name(member->member);
			if (member->object->get_type() == node_type::identifier_expr) {
				auto* recv_ident = static_cast<identifier_expr*>(member->object.get());
				site->receiver_symbol = recv_ident->symbol_id;
				site->receiver_slot = identifier_slot_operand(recv_ident);   // the receiver's own op_load slot
			}
			if (builtins_ && !oracle_form()) {
				auto builtin_index_for = [&](const std::unordered_map<uint64_t, uint16_t>& index) -> uint16_t {
					auto it = index.find(member->member_id);
					return it != index.end() ? it->second : builtin_method_registries::k_no_builtin;
				};
				site->bi_array = builtin_index_for(builtins_->array_index);
				site->bi_map = builtin_index_for(builtins_->map_index);
				site->bi_string = builtin_index_for(builtins_->string_index);
				chunk_->builtin_indexed = true;
			}
			site->arg_symbols.reserve(expr->arguments.size());
			site->arg_slots.reserve(expr->arguments.size());
			const std::vector<uint8_t> captures = argument_captures(*expr, expr->arguments);
			std::vector<size_t> capture_ips;
			const bool method_known = reads.read == receiver_read::after || reads.read == receiver_read::over_handle;
			const uint32_t args_begin = static_cast<uint32_t>(chunk_->code.size());
			for (size_t k = 0; k < expr->arguments.size(); ++k) {
				const auto& arg = expr->arguments[k];
				record_argument_source(*site, arg, expr->arguments.size());
				compile_expression(arg);
				note_value_argument(*expr, expr->arguments, k);
				const uint32_t binding = reads.cls ? static_cast<uint32_t>(detail::callee_binding(reads.cls->get_method(member->member_id, false), k, false, expr->arguments.size())) : 0;
				const size_t ip = emit_arg_capture(captures, k, arg, binding, method_known ? capture_form_opaque : capture_form_method);
				if (ip != SIZE_MAX && !method_known) { capture_ips.push_back(ip); }
			}
			if (!expr->arguments.empty()) {
				chunk_->call_arg_zones.emplace_back(args_begin, static_cast<uint32_t>(chunk_->code.size()));
			}
			if (expr->const_check.by_arguments) [[unlikely]] { emit_guard(expr, 6, static_cast<uint32_t>(expr->arguments.size())); }
			if (reads.read != receiver_read::ahead) { emit_receiver_after(*expr, reads); }
			chunk_->call_sites.push_back(std::move(*site));
			note_this_field_arguments(*expr);
			if (probe_ip != SIZE_MAX) {
				chunk_->code[probe_ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1);
				chunk_->call_sites.back().takes_function = !(chunk_->code[probe_ip].c & probe_flag_quiet);
			}
			for (const size_t ip : capture_ips) { chunk_->code[ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1) | (reads.read == receiver_read::path || reads.read == receiver_read::kept ? k_receiver_kept : 0u); }
			uint32_t builtin_kind = 0;   // the checker proved the receiver and the name is that kind's builtin, or the receiver's kind picks at run time
			if (builtins_ && !oracle_form() && !member->null_safe && member->object->get_type() != node_type::super_expr &&
			    !chunk_->call_sites.back().in_place_check) {
				const call_site& cs = chunk_->call_sites.back();
				const bool args_callout_free = member->object->get_type() != node_type::identifier_expr || arguments_leave_receiver(*expr);   // an identifier string receiver is re-read after the arguments: none may run code
				const bool string_builtin = cs.bi_string != builtin_method_registries::k_no_builtin;
				const bool string_direct = string_builtin && builtins_->string_mutates_by_index[cs.bi_string] == 0 && args_callout_free;   // a string mutator writes the variable: the general call
				if (expr->builtin_receiver == 1 && string_direct) { builtin_kind = 1; }
				else if (expr->builtin_receiver == 2 && cs.bi_array != builtin_method_registries::k_no_builtin) { builtin_kind = 2; }
				else if (expr->builtin_receiver == 3 && cs.bi_map != builtin_method_registries::k_no_builtin) { builtin_kind = 3; }
				else if (expr->builtin_receiver == 0 && expr->builtin_receiver_open && (cs.bi_array != builtin_method_registries::k_no_builtin || cs.bi_map != builtin_method_registries::k_no_builtin) &&
				         (!string_builtin || args_callout_free)) {
					builtin_kind = string_direct ? 5 : 4;
				}
				else if (expr->builtin_receiver == 0 && expr->builtin_receiver_open && string_direct) { builtin_kind = 5; }   // a string's own name: the string's builtin, any other kind the general call
				else if ((expr->builtin_receiver == 1 || (expr->builtin_receiver == 0 && expr->builtin_receiver_open)) && string_builtin && !string_direct && args_callout_free &&
				         cs.receiver_slot != k_invalid_u32 && cs.receiver_slot < k_slot_limit && !reference_slot_operand(member->object.get())) {
					builtin_kind = 6;   // a string mutator on a frame slot: the builtin writes the slot, the variable the general call binds
				}
			}
			if (builtin_kind != 0) {
				uint32_t inline_op = 0;
				const size_t n = expr->arguments.size();
				const std::string_view name = member->member;
				if (n == 0 && (name == "size" || name == "length")) inline_op = 1;
				else if (n == 0 && name == "empty") inline_op = 2;
				else if (builtin_kind == 1 || builtin_kind == 5) {
					if (name == "find" && (n == 1 || n == 2)) inline_op = 3;
					else if (name == "contains" && n == 1) inline_op = 4;
					else if (name == "starts_with" && n == 1) inline_op = 5;
					else if (name == "ends_with" && n == 1) inline_op = 6;
					else if (name == "substr" && (n == 1 || n == 2)) inline_op = 7;
					else if (name == "at" && n == 1) inline_op = 8;
					else if (name == "to_float" && n <= 1) inline_op = 12;
				}
				if (inline_op == 0 && (builtin_kind == 2 || builtin_kind == 4 || builtin_kind == 5)) {
					if (name == "pop" && n == 0) inline_op = 11;
					else if (name == "push" && n == 1) inline_op = 14;
				}
				if (inline_op == 0 && ((builtin_kind == 3 && (expr->first_argument_admitted || map_key_plain_type(expr->builtin_container))) || builtin_kind == 4 || builtin_kind == 5)) {
					// a proven map whose key type may refuse a key calls the builtin, which checks it, unless the checker proved the key; an open receiver's map is asked at run time
					if ((name == "has" || name == "contains") && n == 1) inline_op = 9;   // a map's contains is its has
					else if (name == "get" && n == 2) inline_op = 10;
					if (inline_op != 0 && builtin_kind == 3 && !expr->first_argument_admitted) { builtin_kind = 7; }   // its key is asked at run time
				}
				if (register_source_ && reads.read == receiver_read::after) {
					chunk_->call_sites.back().receiver_distance = 2;
				} else if (read_behind(member->object.get()) && reads.read == receiver_read::ahead && receiver_ip != SIZE_MAX && null_guard == SIZE_MAX && arguments_leave_receiver(*expr)) {
					chunk_->call_sites.back().receiver_distance = static_cast<uint32_t>(chunk_->code.size()) - args_begin + (probe_ip != SIZE_MAX ? 2u : 1u);
				}
				emit(opcode::op_call_builtin, static_cast<uint32_t>(expr->arguments.size()),
				     static_cast<uint32_t>(chunk_->call_sites.size() - 1), builtin_kind | (inline_op << 4));
			} else {
				emit(opcode::op_call_method, static_cast<uint32_t>(expr->arguments.size()),
				     static_cast<uint32_t>(chunk_->call_sites.size() - 1));
			}
			if (null_guard != SIZE_MAX) {
				patch_jump(null_guard, chunk_->code.size());
			}
			return;
		}
	}

	// Callee-first probe: identifier callees resolve via
	// op_probe_callee at the pre-args observation point into the pending register -
	// no value-stack materialization, byte-identical semantics. Other callee shapes
	// keep the verbatim load+op_call pair. A class value whose operator() the checker proved
	// stands on the stack as a method's receiver does, op_class_operator its call.
	const bool cell_callee = namespace_callee(expr.get());
	const bool probe_callee = !operates && (expr->callee->get_type() == node_type::identifier_expr || cell_callee || own_method);
	if (probe_callee && const_use_here(expr->callee.get()) == detail::const_use_call) [[unlikely]] { emit_guard(expr->callee, 0); }   // the probe reads the callee itself: its path is read
	size_t probe_ip = SIZE_MAX;
	if (probe_callee) {
		const bool quiet = register_source_ && std::all_of(expr->arguments.begin(), expr->arguments.end(), [this](const expression_ptr& a) { return runs_nothing(a.get()); });
		probe_ip = emit(opcode::op_probe_callee, k_invalid_u32, static_cast<uint32_t>(expr->arguments.size()), quiet ? probe_flag_quiet : 0u);
	} else if (operates) {
		expression_ptr callee = expr->callee;
		if (callee->get_type() == node_type::member_expr) {
			const auto field = std::make_shared<member_expr>(*static_cast<const member_expr*>(callee.get()));
			field->read_for_call = true;
			callee = field;
		}
		compile_expression(callee);
		const bool still = arguments_leave_receiver(*expr);
		if (!still) { emit(opcode::op_deref_top); }   // the object as it is found now, whatever an argument does to the element or the variable that held it
		if (call_args_need_probe(*expr)) { probe_ip = emit(opcode::op_probe_member, k_invalid_u32, 0, still ? probe_flag_quiet : 0u); }
	} else {
		compile_expression(expr->callee);
		// Computed callees (index/call/static-member results) take the loaded value's
		// callable check at the same observation point
		if (call_args_need_probe(*expr)) {
			probe_ip = emit(opcode::op_probe_member, k_invalid_u32, 1);
		}
	}
	site_lease site(pending_sites_);
	site->call_node = add_node(expr);
	if (operates) {
		const uint64_t id = symbolizer_->intern(k_call_name);
		site->member_node = add_node(std::make_shared<member_expr>(expr->location, expr->callee, symbolizer_->get_string(id), id, false));
	}
	if (cell_callee) {
		const auto* const member = expr->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(expr->callee.get()) : nullptr;
		const uint64_t name = !member ? static_cast<const identifier_expr*>(expr->callee.get())->symbol_id
			: member->member_id != UINT64_MAX ? member->member_id : detail::engine_access::symbolize(*engine_, member->member);
		if (auto& uses = chunk_->this_static_uses; !member && !chunk_->statics.plain_in && std::find(uses.begin(), uses.end(), name) == uses.end()) { uses.push_back(name); }
		site->callee.symbol = add_symbol(name);
		site->callee.load_flags = load_flag_namespace_cell;
		site->callee.namespace_cell = namespace_cell_row(expr->callee);
		site->callee.this_global = register_source_;   // no member of the receiver answers it: a register site keeps what it found while the frame's layout holds
	} else if (own_method) {
		site->member_node = add_node(expr->callee);
		site->callee.symbol = add_symbol(static_cast<const member_expr*>(expr->callee.get())->member_id);
		site->callee.load_flags = load_flag_own_member;
	} else if (probe_callee) {
		site->callee = make_fused_operand(expr->callee);
		if (site->callee.load_flags == load_flag_global_only) { site->callee.this_global = register_source_; }   // nor a `::name`
	}
	if (probe_callee) { site->overload = settled_overload(*expr); }
	site->arg_symbols.reserve(expr->arguments.size());
	site->arg_slots.reserve(expr->arguments.size());
	const std::vector<uint8_t> captures = argument_captures(*expr, expr->arguments);
	std::vector<size_t> operator_captures;
	const uint32_t args_begin = static_cast<uint32_t>(chunk_->code.size());
	for (size_t k = 0; k < expr->arguments.size(); ++k) {
		const auto& arg = expr->arguments[k];
		record_argument_source(*site, arg, expr->arguments.size());
		compile_expression(arg);
		note_value_argument(*expr, expr->arguments, k);
		const size_t ip = emit_arg_capture(captures, k, arg, probe_callee ? static_cast<uint32_t>(probe_ip) : static_cast<uint32_t>(expr->arguments.size()),
			probe_callee ? capture_form_probe : operates ? capture_form_method : capture_form_stack);
		if (operates && ip != SIZE_MAX) { operator_captures.push_back(ip); }
	}
	if (!expr->arguments.empty()) {
		chunk_->call_arg_zones.emplace_back(args_begin, static_cast<uint32_t>(chunk_->code.size()));
	}
	if (expr->const_check.by_arguments) [[unlikely]] { emit_guard(expr, probe_callee ? 6 : 7, static_cast<uint32_t>(expr->arguments.size())); }
	chunk_->call_sites.push_back(std::move(*site));
	note_this_field_arguments(*expr, tail_site && !operates);
	for (const size_t ip : operator_captures) { chunk_->code[ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1); }
	if (probe_callee) {
		chunk_->code[probe_ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1);
		if (auto captures_at = capture_sites_.find(probe_ip); captures_at != capture_sites_.end()) {
			for (size_t ip : captures_at->second) { chunk_->code[ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1); }
			capture_sites_.erase(captures_at);
		}
		const bool sleep_call = !cell_callee && !own_method && expr->arguments.size() == 1 && static_cast<const identifier_expr*>(expr->callee.get())->name == "sleep";
		emit(sleep_call ? opcode::op_sleep : expr->literal_format_call() ? opcode::op_format_call : opcode::op_call_from_scratch, static_cast<uint32_t>(expr->arguments.size()),
		     static_cast<uint32_t>(chunk_->call_sites.size() - 1), tail_site ? 1u : 0u);
	} else {
		if (probe_ip != SIZE_MAX) { chunk_->code[probe_ip].a = static_cast<uint32_t>(chunk_->call_sites.size() - 1); }   // the check names its callee as the call does
		emit(operates ? opcode::op_class_operator : opcode::op_call, static_cast<uint32_t>(expr->arguments.size()),
		     static_cast<uint32_t>(chunk_->call_sites.size() - 1), operates ? static_cast<uint32_t>(token_type::left_paren) : 0u);
	}
}

// the arguments of the call site just pushed that name a field of the body's receiver, bare or as this.name (chunk::call_site_this_fields: a T&
// parameter binds a field place over the receiver)
void vm_compiler::note_this_field_arguments(const call_expr& call, bool tail_site) {
	if (register_source_) { chunk_->call_sites.back().arguments_stay = arguments_stay(call); }
	std::vector<chunk::this_field_argument> this_fields;
	for (size_t k = 0; k < call.arguments.size(); ++k) {
		const expression* arg = call.arguments[k].get();
		uint64_t field = UINT64_MAX;
		uint32_t slot = 0, base = 0, root = 0;
		if (arg->get_type() == node_type::identifier_expr) {
			field = static_cast<const identifier_expr*>(arg)->symbol_id;
			slot = this_field_slot_of(static_cast<const identifier_expr*>(arg));
		} else if (arg->get_type() == node_type::member_expr) {
			const auto* m = static_cast<const member_expr*>(arg);
			if (m->object && m->object->get_type() == node_type::this_expr && !m->is_static && !m->null_safe && !m->place_read && !m->enum_constant) {
				field = m->member_id;
				slot = this_member_field_slot(field);
			} else if (register_source_ && !tail_site && m->object && m->object->get_type() == node_type::identifier_expr && m->member_id != UINT64_MAX &&
			           detail::is_ref_bindable_lvalue(arg) && !static_cast<const identifier_expr*>(m->object.get())->binding.global_qualified) {
				auto* id = static_cast<identifier_expr*>(m->object.get());
				const uint32_t named = identifier_slot_operand(id);
				const bool alone = std::none_of(call.arguments.begin(), call.arguments.end(), [id](const expression_ptr& other) {
					return other->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(other.get())->symbol_id == id->symbol_id;
				});
				if (named != k_invalid_u32 && alone) {
					field = m->member_id;
					base = named + 1;
				}
			}
			if (!slot && !base) {
				const expression* start = m;
				while (start && start->get_type() == node_type::member_expr) { start = static_cast<const member_expr*>(start)->object.get(); }
				root = start && start->get_type() == node_type::identifier_expr ? this_field_slot_of(static_cast<const identifier_expr*>(start)) : 0;
			}
		}
		if (slot || base || root) {
			this_fields.resize(call.arguments.size());
			this_fields[k].slot = slot;
			this_fields[k].field = field;
			this_fields[k].base = base;
			this_fields[k].root = root;
		}
	}
	if (!this_fields.empty()) {
		chunk_->call_site_this_fields.resize(chunk_->call_sites.size());
		chunk_->call_site_this_fields.back() = std::move(this_fields);
	}
}

// The arguments that are a variable or a path of plain members (bit i: argument i) with nothing behind them in the call that runs code: until the callee
// starts, the value one gave is what a T& parameter would name
uint32_t vm_compiler::arguments_stay(const call_expr& call) {
	const auto* const member = call.callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call.callee.get()) : nullptr;
	if (member && !member->is_static && !leaves_receiver(member->object.get())) { return 0; }
	uint32_t result = 0;
	for (size_t k = call.arguments.size(); k-- > 0;) {
		const expression* const arg = call.arguments[k].get();
		if (k < 32 && (arg->get_type() == node_type::identifier_expr ? !reads_a_getter(arg) : arg->get_type() == node_type::member_expr && runs_nothing(arg))) { result |= 1u << k; }
		if (!leaves_receiver(arg)) { break; }
	}
	return result;
}

uint32_t vm_compiler::namespace_cell_row(const expression_ptr& callee) {
	chunk_->namespace_cells.push_back(chunk::namespace_cell{nullptr, add_node(callee), callee->get_type() == node_type::identifier_expr});
	return static_cast<uint32_t>(chunk_->namespace_cells.size() - 1);
}

// ns::f(args), a::b::f(args), reflect::f(args): a namespace's member, its function or its host entry, is resolved as a bare name's callee is
// (a probe ahead of the arguments, the site's caches), its binding the reserved namespace's
// entry or the cell the qualified read reaches (vm_backend::qualified_callee_cell), decided when the namespace stands as the code compiles.
// A class's static method or constructor (C::f, ns::C) keeps the read and the call (its frames move the environments' epoch the binding is
// kept under), but for a static whose frame needs no static scope (static_free_of_scope), which the probe runs as a plain function of its
// declaration (vm_backend::static_free_twin), and for a call whose arguments may run code: they may change the class, and only a callee that
// waits as a pending one is looked up again at the call (vm_backend::look_up_at_call). The reference backend probes that last call alone.
// A register body's source probes every qualified callee: its call sites keep what the probe finds, a static or a class as well as a
// namespace's function. A static the body's class answers bare is resolved the same way
bool vm_compiler::namespace_callee(const call_expr* call) const {
	if (call->callee && call->callee->get_type() == node_type::identifier_expr) { return bare_static_class(static_cast<const identifier_expr*>(call->callee.get())) != nullptr; }
	if (!call->callee || call->callee->get_type() != node_type::member_expr) { return false; }
	const auto* member = static_cast<const member_expr*>(call->callee.get());
	if (!member->is_static || member->null_safe || !member->object) { return false; }
	if (!engine_ || member->member_id == UINT64_MAX) { return false; }
	const std::string path = detail::static_path_of(member->object.get());
	engine& eng = const_cast<engine&>(*engine_);
	const auto path_id = path.empty() ? std::nullopt : detail::engine_access::get_symbolizer(eng)->find(path);
	if (!path_id) { return false; }
	auto& spaces = detail::engine_access::script_namespaces(eng);
	const auto space = spaces.find(*path_id);
	if (space != spaces.end()) { return !oracle_form() && space->second && (register_source_ || !space->second->classes.count(member->member_id)); }
	if (register_source_) { return true; }
	const auto cls = detail::engine_access::get_class_definition(eng, path);
	if (cls && !cls->is_script_class()) { return false; }
	if (std::any_of(call->arguments.begin(), call->arguments.end(), [](const expression_ptr& a) { return runs_code(a.get()); })) { return true; }   // of a class the program has yet to declare too
	if (!cls) { return false; }
	const script_value bound = cls->static_method_in_chain(member->member_id);
	const auto decl = call->proven_callee_decl.lock();
	return !oracle_form() && decl && decl->is_static && member->object->get_type() == node_type::identifier_expr && detail::static_method_body(bound) == decl->body.get() &&
	       static_free_of_scope(*cls, *decl, *symbolizer_) != 0;
}

// C::n and ns::n in a register body, whose name row keeps the cell as a bare name's does: the symbol + 1 of the name as written, where a class's
// static field or a namespace's variable stands as the code compiles. 0: any other member, which its read finds each time
uint32_t vm_compiler::qualified_name(const member_expr* member) {
	if (!register_source_ || !engine_ || member->null_safe || symbolizer_->frozen()) { return 0; }
	const std::string path = detail::static_path_of(member->object.get());
	if (path.empty()) { return 0; }
	engine& eng = const_cast<engine&>(*engine_);
	if (const auto space = detail::resolve_namespace_store(eng, member, *symbolizer_)) {
		if (!space->cell) { return 0; }
	} else if (const auto cls = detail::engine_access::get_class_definition(eng, path); !cls || !cls->find_static_field_in_chain(member->member_id)) {
		return 0;
	}
	return add_symbol(symbolizer_->intern(path + "::" + std::string(member->member))) + 1;
}

JAI_NOINLINE void vm_compiler::compile_member(const std::shared_ptr<member_expr>& expr) {
	if (expr->is_static) {
		// an enum's value (E::v) names the enum for a block, which reads it from the enum's cell as it reads E.v
		const uint32_t enum_name = expr->enum_constant ? add_symbol(static_cast<const identifier_expr*>(expr->object.get())->symbol_id) + 1 : 0;
		emit(opcode::op_get_static, add_node(expr), enum_name, enum_name ? 0 : qualified_name(expr.get()));
		return;
	}
	if (const uint32_t slot = expr->place_read && expr->object->get_type() == node_type::this_expr ? this_member_field_slot(expr->member_id) : 0) {
		note_this_slot(emit(opcode::op_get_member, add_node(expr), k_get_member_this), slot);
		return;
	}
	member_path_proto path;
	if (const expression* root = member_path(expr.get(), path)) {   // an element's member keeps the alias temps the cell translation takes
		if (path.root_slot == k_invalid_u32) {
			const expression* inner = expr.get();
			for (size_t k = 1; k < path.links.size(); ++k) {
				inner = path.links[k - 1].subscript ? static_cast<const binary_expr*>(inner)->left.get() : static_cast<const member_expr*>(inner)->object.get();
			}
			compile_expression(path.links.back().subscript ? static_cast<const binary_expr*>(inner)->left : static_cast<const member_expr*>(inner)->object);
		}
		const uint32_t node = add_node(expr);
		chunk_->member_path_protos.push_back(std::move(path));
		emit(opcode::op_get_member_path, node, static_cast<uint32_t>(chunk_->member_path_protos.size() - 1));
		return;
	}
	compile_expression(expr->object);
	// a call of it; the property's own read is the general operation, which judges a store through a value (chunk::stores_through)
	const bool judged = chunk_->store_through(expr.get()) != nullptr;
	if (const auto fn = getter_proven(*expr) ? expr->proven_getter.lock() : nullptr; fn && (!judged || jai::detail::returns_a_place(fn->return_type.get()))) {
		call_site& site = emit_operator_call(*expr, expr->object, *fn, token_type::dot);
		site.property_node = add_node(expr);
		site.answers_for = expr->member_id;
		return;
	}
	emit(opcode::op_get_member, add_node(expr));
}

bool vm_compiler::getter_proven(const member_expr& m) const {
	return engine_ && register_source_ && !m.place_read && !m.proven_getter.expired();
}

// A chain read through as one path (`a.b.c`, `grid[y][x].cost`), the outer link a member: plain instance members (none static,
// null-safe, an enum's value, a stamped place read, a super member or a proven getter) and transient subscripts whose index is a frame
// slot or a constant, at most k_member_path_links. The root expression when the chain has two links or more, else null
const expression* vm_compiler::member_path(const expression* e, member_path_proto& out) {
	out.links.clear();
	while (e && out.links.size() < k_member_path_links) {
		member_path_proto::link link;
		const expression* next = nullptr;
		if (e->get_type() == node_type::member_expr) {
			const auto* m = static_cast<const member_expr*>(e);
			if (m->is_static || m->null_safe || m->enum_constant || m->place_read || !m->object ||
			    m->object->get_type() == node_type::super_expr || getter_proven(*m)) {
				break;
			}
			next = m->object.get();
		} else if (e->get_type() == node_type::binary_expr && !out.links.empty()) {
			const auto* b = static_cast<const binary_expr*>(e);
			if (b->op.type != token_type::left_bracket || !b->transient_element_read || !b->left || !b->right) { break; }
			const node_type it = b->right->get_type();
			if (it == node_type::identifier_expr) {
				auto* id = static_cast<identifier_expr*>(b->right.get());
				const uint32_t slot = id->binding.global_qualified ? k_invalid_u32 : identifier_slot_operand(id);
				if (slot == k_invalid_u32 || slot >= k_slot_limit) { break; }
			} else if (it != node_type::literal_expr) {
				break;
			}
			link.index = make_fused_operand(b->right.get());
			if (link.index.load_flags ||
			    (link.index.const_index == k_invalid_u32 && (link.index.slot == k_invalid_u32 || link.index.slot >= k_slot_limit))) {
				break;
			}
			link.subscript = true;
			link.index_flags = (is_lvalue_shaped(b->left.get()) ? index_flag_lvalue_shape : 0) | index_flag_transient_read;
			next = b->left.get();
		} else {
			break;
		}
		out.links.push_back(std::move(link));
		e = next;
	}
	return out.links.size() >= 2 ? e : nullptr;
}

JAI_NOINLINE void vm_compiler::compile_new(const std::shared_ptr<new_expr>& expr) {
	const auto base = expr->type ? expr->type->base_type : script_value_type::jai_invalid_type;
	const bool container = base == script_value_type::jai_array_type || base == script_value_type::jai_map_type;
	if ((container && !expr->arguments.empty()) ||
	    (base == script_value_type::jai_weak_ptr_type && expr->arguments.size() > 1)) {
		// Interpreter rejects these argument counts before evaluating any argument
		emit(opcode::op_error, static_cast<uint32_t>(runtime_error_code::argument_count_mismatch), k_invalid_u32, k_invalid_u32);
		emit(opcode::op_null);
		return;
	}
	const std::vector<uint8_t> captures = argument_captures(*expr, expr->arguments);
	const uint32_t node = add_node(expr);
	site_lease site(pending_sites_);
	site->construction_arguments = &expr->arguments;
	for (size_t k = 0; k < expr->arguments.size(); ++k) {
		record_argument_source(*site, expr->arguments[k], expr->arguments.size());
		compile_expression(expr->arguments[k]);
		note_value_argument(*expr, expr->arguments, k);
		emit_arg_capture(captures, k, expr->arguments[k], node, capture_form_new);
	}
	if (expr->type && (base == script_value_type::jai_shared_ptr_type || base == script_value_type::jai_object_type)) {
		const type_info* cls = base == script_value_type::jai_shared_ptr_type ? expr->type->element_type().get() : expr->type.get();
		if (cls) { site->new_symbol = symbolizer_->intern(cls->type_name); }
	}
	chunk_->call_sites.push_back(std::move(*site));
	emit(opcode::op_new, node, static_cast<uint32_t>(expr->arguments.size()), static_cast<uint32_t>(chunk_->call_sites.size()));
}

// Operand shape decided by the shared kernel (the interpreter takes the same branch at
// visit time): value forms evaluate the operand onto the stack, the reference arms hand
// exec_cast the node and resolve storage there.
JAI_NOINLINE void vm_compiler::compile_cast(const std::shared_ptr<cast_expr>& expr) {
	const auto mode = detail::cast_operand_mode_of(expr.get());
	uint32_t sym = k_invalid_u32;
	if (mode == detail::cast_operand_mode::identifier) {
		auto* ident = static_cast<identifier_expr*>(expr->operand.get());
		if (ident->symbol_id == UINT64_MAX) {
			ident->symbol_id = symbolizer_->intern(ident->name);
		}
		sym = add_symbol(ident->symbol_id);
	} else if (mode == detail::cast_operand_mode::value) {
		compile_expression(expr->operand);
		if (stored_.store && detail::chain_cast((*stored_.store)->target.get()) == expr.get()) { sym = add_node(*stored_.store); }
	}
	emit(opcode::op_cast, add_node(expr), static_cast<uint32_t>(mode), sym);
}

// a lambda's body compiles while its enclosing body does. On the heap: a compiler is kilobytes, never a frame of the walk
std::unique_ptr<vm_compiler> vm_compiler::lambda_compiler() const {
	auto result = std::make_unique<vm_compiler>(symbolizer_, builtins_);
	result->register_source(register_source_);
	result->bind_engine(engine_);
	result->stamp_engine_ = stamp_engine_;
	result->translate_body_ = translate_body_;
	result->written_in_ = chunk_ ? chunk_->written_in() : nullptr;
	return result;
}

JAI_NOINLINE void vm_compiler::compile_lambda(const std::shared_ptr<lambda_expr>& expr) {
	closure_proto proto = closure_proto_of(expr);
	proto.namespace_view = namespace_top_level_;
	proto.body->captures_in_slots = expr->captures.empty() && expr->default_capture == lambda_expr::capture_default::none;
	{
		const std::unique_ptr<vm_compiler> body_compiler = lambda_compiler();
		proto.body_chunk = body_compiler->compile_callable("<lambda>", expr->parameters, proto.body, expr->local_count);
		if (translate_body_) { translate_body_(*proto.body_chunk, "<lambda>", expr->parameters); }
		for (auto& t : body_compiler->take_trusting()) {
			if (t.code.lock() == proto.body_chunk) { t.lambda = true; }
			trusting_.push_back(std::move(t));
		}
	}
	if (proto.body_chunk->holds_super_calls) { chunk_->holds_super_calls = true; }

	chunk_->closure_protos.push_back(std::move(proto));
	emit(opcode::op_closure, static_cast<uint32_t>(chunk_->closure_protos.size() - 1));
}

// the closure's captures (their initializers compile here, in the enclosing scope) and the names its body reads from outside
JAI_NOINLINE closure_proto vm_compiler::closure_proto_of(const std::shared_ptr<lambda_expr>& expr) {
	closure_proto proto;
	proto.lambda = expr;
	proto.body = as_block(expr->body, expr->location);
	proto.default_capture = static_cast<uint8_t>(expr->default_capture);

	uint64_t this_id = symbolizer_->get_this_id();
	// an initializer-list argument's lambda captures the constructor's parameters by name
	auto prologue_slot = [&](uint64_t id, size_t slot) -> size_t {
		if (slot != SIZE_MAX || !name_slots_) { return slot; }
		auto named = name_slots_->find(id);
		return named != name_slots_->end() ? named->second : slot;
	};
	for (const auto& cap : expr->captures) {
		uint64_t id = cap.symbol_id != UINT64_MAX ? cap.symbol_id : symbolizer_->intern(cap.name);
		proto.captures.push_back({id, cap.by_reference, prologue_slot(id, cap.outer_slot), cap.initializer != nullptr, detail::is_weak_this_capture(cap)});
		if (id == this_id) proto.captures_this = true;
	}
	for (const auto& cap : expr->captures) {
		if (cap.initializer) { compile_expression(cap.initializer); }   // evaluated at creation, in the enclosing scope, in capture order
	}

	proto.outer_slot_plan = expr->outer_slots;
	auto free = detail::free_names_of(*expr, symbolizer_);
	if (name_slots_) {   // a constructor initializer's lambda names the constructor's parameters by name
		for (uint64_t id : free.names) {
			if (const size_t slot = prologue_slot(id, SIZE_MAX); slot != SIZE_MAX) { proto.outer_slot_plan.emplace_back(id, slot); }
		}
	}
	proto.used_variables = std::move(free.names);
	proto.uses_instance = free.uses_instance;
	return proto;
}

// A program-scope declaration written without an initializer: a same-unit re-run keeps the variable, so the default is not
// evaluated at all (the interpreter asks the same question before its evaluation)
JAI_NOINLINE void vm_compiler::compile_variable_decl(const std::shared_ptr<variable_decl>& decl) {
	if (decl->is_static && decl->slot_index != SIZE_MAX) {
		// a static local: the slot binds to the storage the static holds, else the declaration runs and the storage takes its value
		const uint32_t node = add_node(decl);
		emit(opcode::op_decl_keep, node);
		const size_t skip = emit(opcode::op_jump_if_true, k_invalid_u32, 1);
		compile_variable_decl_value(decl);
		emit(opcode::op_decl_share, node);
		patch_jump(skip, chunk_->code.size());
		return;
	}
	if (decl->is_inline) {
		const uint32_t node = add_node(decl);
		emit(opcode::op_decl_keep, node);
		const size_t skip = emit(opcode::op_jump_if_true, k_invalid_u32, 1);
		compile_variable_decl_value(decl);
		emit(opcode::op_decl_share, node);
		patch_jump(skip, chunk_->code.size());
		return;
	}
	if (decl->default_initialized && decl->slot_index == SIZE_MAX) {
		emit(opcode::op_decl_keep, add_node(decl));
		const size_t skip = emit(opcode::op_jump_if_true, k_invalid_u32, 1);
		compile_variable_decl_value(decl);
		patch_jump(skip, chunk_->code.size());
		return;
	}
	compile_variable_decl_value(decl);
}

// The variable, or `this`, a path of member steps starts from, where none of them is a const's use the run judges on the value read. null: another expression,
// a structured binding's half too, which its loop's step binds (vm_backend::arm_entry_values)
const expression* vm_compiler::path_of_members(const expression* e) const {
	if (!detail::is_member_final_ref_lvalue(e)) { return nullptr; }
	for (; e->get_type() == node_type::member_expr; e = static_cast<const member_expr*>(e)->object.get()) {
		const auto* const m = static_cast<const member_expr*>(e);
		if (m->is_static || m->null_safe || m->enum_constant || m->entry_half || !m->object || const_use_here(m) != 0) { return nullptr; }
	}
	const bool variable = e->get_type() == node_type::identifier_expr && !static_cast<const identifier_expr*>(e)->binding.global_qualified && !temp_value(e);
	return (variable || e->get_type() == node_type::this_expr) && const_use_here(e) == 0 ? e : nullptr;
}

JAI_NOINLINE void vm_compiler::compile_variable_decl_value(const std::shared_ptr<variable_decl>& decl) {
	const bool is_reference = decl->type && decl->type->base_type == script_value_type::jai_reference_type;
	note_level_slot(decl->slot_index, decl->type ? decl->type.get() : decl->auto_static_type.get());
	if (decl->ref_escaping && decl->slot_index != SIZE_MAX) { callable_.escaping.insert(static_cast<uint32_t>(decl->slot_index)); }   // a reference or a capture reaches it
	if (!is_reference && decl->slot_index != SIZE_MAX && primitive_declared_type(decl->type.get())) { callable_.primitive_slots.insert(static_cast<uint32_t>(decl->slot_index)); }   // a typed scalar slot holds that kind at every point
	if (!is_reference && decl->slot_index != SIZE_MAX) {
		callable_.slot_types[static_cast<uint32_t>(decl->slot_index)] = decl->type.get();
	}
	if (!is_reference && decl->slot_index != SIZE_MAX && !decl->type && decl->auto_class_value_free) { callable_.class_value_free_autos.insert(static_cast<uint32_t>(decl->slot_index)); }
	if (!is_reference && decl->slot_index != SIZE_MAX && !decl->type) {
		if (decl->auto_static_type) { callable_.auto_types[static_cast<uint32_t>(decl->slot_index)] = decl->auto_static_type.get(); }
		else { callable_.auto_types.erase(static_cast<uint32_t>(decl->slot_index)); }
	}
	if (!is_reference && compile_entry_half(decl->initializer)) {
		emit(opcode::op_decl_var, add_node(decl), 1, is_lvalue_shaped(decl->initializer.get()) ? 1u : 0u);
		return;
	}

	// Locals declared through env fallback in lambda contexts keep working because the
	// slot decision below mirrors identifier loads (declared symbols keep parser slots).
	if (is_reference) {
		if (decl->slot_index != SIZE_MAX) { chunk_->reference_slots.push_back(static_cast<uint32_t>(decl->slot_index)); callable_.reference_declarations.insert(static_cast<uint32_t>(decl->slot_index)); }   // its load dereferences, possibly through a getter (a plain alias is taken back out below)
		if (decl->slot_index != SIZE_MAX && may_name_a_property(decl->initializer.get())) { callable_.property_references.insert(static_cast<uint32_t>(decl->slot_index)); }
		if (decl->initializer->get_type() == node_type::identifier_expr) {
			auto* ident = static_cast<identifier_expr*>(decl->initializer.get());
			// bound to a value the unit declares (a value slot, an alias already plain, a program-level value
			// declaration): the alias dereferences a cell, never a getter, so hoisted reads may run ahead of it
			if (decl->slot_index != SIZE_MAX && !ident->binding.global_qualified) {
				const uint32_t referent = identifier_slot_operand(ident);
				const bool plain = referent != k_invalid_u32
					? (!ident->binding.reference_declaration || callable_.plain_refs.count(referent) != 0)
					: ident->binding.known_value;
				if (plain) { callable_.plain_refs[static_cast<uint32_t>(decl->slot_index)] = decl->name_id; std::erase(chunk_->reference_slots, static_cast<uint32_t>(decl->slot_index)); chunk_->alias_slots.push_back(static_cast<uint32_t>(decl->slot_index)); }
			}
			if (const_use_here(ident) != 0) {   // the binding reads its name itself: the use is judged on the value ahead of it (KEEP BYTE-PARALLEL with interpreter::visit_variable_decl)
				compile_expression(decl->initializer);
				emit(opcode::op_pop);
			}
			note_this_field(emit(opcode::op_decl_ref_ident, add_node(decl), add_symbol(ident->symbol_id), declared_ref_at_bind(decl.get())), ident);
		} else {
			const size_t temps = temp_next_;
			size_t placed = SIZE_MAX;
			if (const expression* const start = decl->slot_index != SIZE_MAX ? path_of_members(decl->initializer.get()) : nullptr) {
				const size_t path = emit(opcode::op_decl_ref_path, add_node(decl), 0, declared_ref_at_bind(decl.get()));
				if (start->get_type() == node_type::identifier_expr) { note_this_field(path, static_cast<const identifier_expr*>(start)); }
				placed = emit(opcode::op_jump_if_true, k_invalid_u32, 1);
			}
			if (!compile_entry_half(decl->initializer)) { compile_expression(decl->initializer); }
			// the name keeps the part of a temporary it binds, and the rest dies ahead of the binding (KEEP BYTE-PARALLEL with the interpreter's visit_variable_decl)
			const bool into_temporary = decl->owning_reference() && detail::names_into_temporary(decl->initializer.get(), [](const call_expr&) { return false; });
			const bool converted = into_temporary && decl->reference_converts;
			if (converted) {   // the T is made of the part's value while the part's reference and the temporary live
				emit(opcode::op_dup);
				emit(opcode::op_deref_top);
			} else if (into_temporary) {
				const bool part = binds_into_temporary(*decl);
				if (part) { emit(opcode::op_deref_top, deref_part); }
				release_temps(release_.stmt_ip, temps);
				for (; !release_.framed && release_.kept > 0; --release_.kept) { emit(opcode::op_null); emit(opcode::op_call_temp, k_kept_slots + release_.kept - 1, 1); }   // a namespace's variable
				if (part) { emit(opcode::op_deref_top, deref_temporary); }
			}
			emit(opcode::op_decl_ref_value, add_node(decl), 0, declared_ref_at_bind(decl.get()));
			if (converted) { emit(opcode::op_pop); }
			if (placed != SIZE_MAX) { patch_jump(placed, chunk_->code.size()); }
		}
		if (callable_.active && decl->slot_index != SIZE_MAX && !decl->declared_ref_storage_enforced) {
			note_slot_declared_ref(decl->slot_index, decl->type->element_type().get());
		}
		return;
	}

	if (decl->initializer) { compile_decl_value(decl, decl->initializer); return; }
	if (detail::landed_later(*decl)) { return; }
	emit(opcode::op_decl_var, add_node(decl), 0, 0);
}

void vm_compiler::note_level_slot(size_t slot, const type_info* type) {
	if (slot == SIZE_MAX) { return; }
	bool& holds = callable_.level_slots[static_cast<uint32_t>(slot)];
	holds = holds || type_may_hold_object(type);
}

void vm_compiler::note_slot_declared_ref(size_t slot, const type_info* referent) {
	const uint8_t kind = detail::declared_ref_kind(referent);
	if (!kind) { return; }
	if (chunk_->slot_declared_kinds.size() <= slot) {
		chunk_->slot_declared_kinds.resize(slot + 1, 0);
		chunk_->slot_declared_refs.resize(slot + 1, nullptr);
	}
	chunk_->slot_declared_kinds[slot] = kind;
	chunk_->slot_declared_refs[slot] = const_cast<type_info*>(referent);
}

// `T& name = e;` with a concrete T marks its reference at the binding, so every use judges what the slot holds now
uint32_t vm_compiler::declared_ref_at_bind(const variable_decl* decl) const {
	const uint32_t admission = detail::reference_decl_checks_admission(*decl) ? 2u : 0u;   // the binding's run-time admission
	if (!decl->type || decl->declared_ref_storage_enforced || !detail::declared_ref_kind(decl->type->element_type().get())) { return admission; }
	return admission | 1u;
}

JAI_NOINLINE void vm_compiler::compile_decl_value(const std::shared_ptr<variable_decl>& decl, const expression_ptr& init) {
	compile_expression(init);
	if (!oracle_form() && init->get_type() == node_type::array_literal_expr) { type_array_literal(decl->type.get()); }
	const uint32_t lvalue_init = is_lvalue_shaped(init.get()) ? 1u : 0u;
	emit(opcode::op_decl_var, add_node(decl), 1, lvalue_init);
}

JAI_NOINLINE void vm_compiler::compile_function_decl(const std::shared_ptr<function_decl>& decl) {
	function_proto proto;
	proto.decl = decl;
	proto.is_coroutine = decl->is_coroutine;
	if (!decl->is_coroutine) {
		proto.fn = std::make_shared<script_defined_function>(
			decl->name, decl->parameters, decl->return_type, decl->body, nullptr, decl->local_count);
		proto.fn->alias_candidate = true;
		proto.fn->decl = decl;
		detail::stamp_local_alias_homes(*proto.fn);
	}
	chunk_->function_protos.push_back(std::move(proto));
	emit(opcode::op_func_decl, static_cast<uint32_t>(chunk_->function_protos.size() - 1));
}

namespace {
	bool plain_scalar_type(const type_info* t) {
		if (!t) { return false; }
		const script_value_type bt = t->base_type;
		return !t->is_enum && (bt == script_value_type::jai_int_type || bt == script_value_type::jai_float_type || bt == script_value_type::jai_bool_type || bt == script_value_type::jai_char_type);
	}
	bool class_value_type(const type_info* t) { return t && t->base_type == script_value_type::jai_object_type && !t->is_enum && !t->type_name.empty(); }
	size_t scalar_storage_of(script_value_type bt) {
		switch (bt) {
		case script_value_type::jai_int_type: return script_value::TYPEID_INT;
		case script_value_type::jai_float_type: return script_value::TYPEID_FLOAT;
		case script_value_type::jai_bool_type: return script_value::TYPEID_BOOL;
		case script_value_type::jai_char_type: return script_value::TYPEID_CHAR;
		default: return script_value::TYPEID_NULL;
		}
	}
}

// The stores a constructor makes, its initializer list's and then its body's, when it only gives its class's fields its parameters: a plain
// scalar field a by-value scalar or a literal of the field's kind, a class value's field a parameter of its class, copied or assigned where no
// code sees either. A construction with no frame admits by this rule
bool vm_compiler::ctor_field_stores(const function_decl& a_ctor, const script_class_definition& a_class, std::vector<ctor_field_store>& a_out) {
	a_out.clear();
	engine* const eng = a_class.get_engine();
	if (!eng || !a_ctor.body || a_ctor.is_coroutine) return false;
	for (const parameter& p : a_ctor.parameters) {
		if (p.default_value || p.binds_capture || !(class_value_type(detail::const_referent(p.type.get())) || (!p.is_reference && plain_scalar_type(p.type.get())))) return false;
	}
	const uint32_t stride = a_class.field_slot_count();
	const auto stores = [&](uint64_t field, const expression& a_value, bool listed) -> bool {
		const uint32_t s = field == UINT64_MAX ? class_definition::k_no_field_slot : a_class.field_slot(field);
		if (s == class_definition::k_no_field_slot || s >= stride || !a_class.slot_is_plain_field(s) || a_class.member_has_user_accessor(field)) return false;
		type_info_ptr declared = a_class.get_field_declared_type(field);
		const class_definition* value_class = nullptr;
		const expression* read = &a_value;
		if (class_value_type(declared.get())) {
			if (listed) {   // field(a): its class made from a
				if (a_value.get_type() != node_type::new_expr) return false;
				const auto& made = static_cast<const new_expr&>(a_value);
				if (made.arguments.size() != 1 || !made.type || made.type->base_type != script_value_type::jai_object_type || made.type->type_name != declared->type_name) return false;
				read = made.arguments[0].get();
			}
			const script_class_definition* const named = detail::declared_value_class(a_class, *declared, *eng);
			if (!named || !named->picks_implicit_copy() || named->value_tree_copies_observably() || (!listed && named->store_runs_script())) return false;
			value_class = named;
		} else if (!plain_scalar_type(declared.get())) {
			return false;
		}
		const expression& value = *read;
		if (value.get_type() == node_type::literal_expr) {
			const script_value& v = static_cast<const literal_expr&>(value).value;
			if (value_class || v.raw_storage_index() != scalar_storage_of(declared->base_type)) return false;
			a_out.push_back(ctor_field_store{s, k_invalid_u32, v, std::move(declared)});
			return true;
		}
		if (value.get_type() != node_type::identifier_expr) return false;
		const auto& v = static_cast<const identifier_expr&>(value);
		uint32_t param = k_invalid_u32;
		for (size_t j = 0; j < a_ctor.parameters.size(); ++j) {
			const parameter& p = a_ctor.parameters[j];
			const bool named = listed ? p.name == v.name : p.slot_index == v.binding.slot_index && v.binding.slot_index != SIZE_MAX;   // a list's names have no slot (compile_constructor_prologue)
			if (named) { param = static_cast<uint32_t>(j); }
		}
		if (param == k_invalid_u32) return false;
		const type_info* const given = detail::const_referent(a_ctor.parameters[param].type.get());
		if (given->base_type != declared->base_type || (value_class && given->type_name != declared->type_name)) return false;
		a_out.push_back(ctor_field_store{s, param, script_value(std::monostate{}, nullptr), std::move(declared), value_class, 0, listed});
		return true;
	};
	for (const constructor_initializer& init : a_ctor.initializers) {
		if (init.kind != constructor_initializer::kind_t::field || !init.value) return false;
		if (!stores(detail::engine_access::get_symbolizer(*eng)->intern(init.target), *init.value, true)) return false;
	}
	for (const auto& d : a_ctor.body->declarations) {
		const expression* e = nullptr;
		if (d->get_type() == node_type::expression_decl) { e = static_cast<const expression_decl*>(d.get())->expression.get(); }
		else if (d->get_type() == node_type::statement_decl) {
			const statement* st = static_cast<const statement_decl*>(d.get())->statement.get();
			if (st && st->get_type() == node_type::expression_stmt) { e = static_cast<const expression_stmt*>(st)->expression.get(); }
		}
		if (!e || e->get_type() != node_type::assignment_expr) return false;
		const auto* a = static_cast<const assignment_expr*>(e);
		if (a->op.type != token_type::equal) return false;
		uint64_t field = UINT64_MAX;
		if (a->target->get_type() == node_type::identifier_expr) {
			const auto* id = static_cast<const identifier_expr*>(a->target.get());
			if (!id->binding.is(name_binding::field)) return false;
			field = id->symbol_id;
		} else if (a->target->get_type() == node_type::member_expr) {
			const auto* m = static_cast<const member_expr*>(a->target.get());
			if (!m->object || m->object->get_type() != node_type::this_expr || m->is_static || m->null_safe) return false;
			field = m->member_id;
		} else {
			return false;
		}
		if (!stores(field, *a->value, false)) return false;
	}
	return true;
}

} // namespace jai::vm
