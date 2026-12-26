#include <jaiscript/detail/operand_place.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/overload_resolution.hpp>
#include <jaiscript/detail/declared_names.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/member_display_name.hpp>
#include <jaiscript/detail/operator_table.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <algorithm>
#include <string>
#include <vector>

namespace jai::detail {

// A literal, a name or an element of a type no class answers for; any deeper operand may be a class's value
static bool builtin_target(const expression* e) {
	const bool subscript = e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
	return (subscript || e->get_type() == node_type::literal_expr || e->get_type() == node_type::identifier_expr) && transient_read_marker::builtin_operand(e);
}

// A class declares an operator that may answer the operation under the name `key` makes of its own
static bool class_answers(engine& eng, const expression& operation, uint64_t (*key)(uint64_t)) {
	const declared_names& names = engine_access::declared_names(eng);
	if (!names.declared(declared_names::k_operands)) { return false; }
	const auto by = [&](const expression* target, std::initializer_list<std::string_view> operators) {
		return !builtin_target(target) && std::any_of(operators.begin(), operators.end(), [&](std::string_view name) {
			const auto id = engine_access::get_symbolizer(eng)->find(name);
			return id && names.declared(key(*id));
		});
	};
	if (operation.get_type() == node_type::assignment_expr) {
		const auto& a = static_cast<const assignment_expr&>(operation);
		const token_type op = compound_base(a.op.type);
		if (op == token_type::equal || a.incdec_desugar) { return false; }
		const std::string name = binary_op_name(op);
		return by(a.target.get(), {name, name + "="});
	}
	if (operation.get_type() != node_type::binary_expr) { return false; }
	const auto& b = static_cast<const binary_expr&>(operation);
	const token_type op = b.op.type;
	if (b.left_value || transient_read_marker::container_type(b.subscript_container) || b.op.joins_text) { return false; }
	switch (op) {
	case token_type::left_bracket: return by(b.left.get(), {"[]"});
	case token_type::bang_equal: return by(b.left.get(), {"!=", "==", "<=>"});
	case token_type::equal_equal: case token_type::less: case token_type::less_equal: case token_type::greater: case token_type::greater_equal: case token_type::spaceship:
		return by(b.left.get(), {comparison_name(op), "<=>"});
	default: return (op == token_type::plus || compound_index(op) != 0) && by(b.left.get(), {binary_op_name(op)});
	}
}

bool binds_operand(engine& eng, const expression& operation) { return class_answers(eng, operation, declared_names::operand); }

static bool evaluates_to_place(const expression* e) {
	if (placed_operand(e) || transient_read_marker::builtin_operand(e)) { return false; }
	switch (e->get_type()) {
	case node_type::identifier_expr: return !static_cast<const identifier_expr*>(e)->stands_for;   // a compiler temp keeps what it holds
	case node_type::binary_expr: return static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
	case node_type::cast_expr: return static_cast<const cast_expr*>(e)->by_reference;
	case node_type::member_expr: return static_cast<const member_expr*>(e)->var_field;
	case node_type::ternary_expr: {
		const auto* const pick = static_cast<const ternary_expr*>(e);
		return pick->names_place && (evaluates_to_place(pick->then_expression.get()) || evaluates_to_place(pick->else_expression.get()));
	}
	case node_type::call_expr: {
		const auto& call = static_cast<const call_expr&>(*e);
		if (call.gives_value || !call.proven_constructor_decl.expired()) { return false; }
		const auto fn = call.proven_callee_decl.lock();
		return !fn || (fn->return_type && fn->return_type->is_reference());
	}
	default: return false;
	}
}

static bool takes_class_by_reference(const function_decl& method) {
	return !method.parameters.empty() && method.parameters[0].is_reference && method.parameters[0].type && method.parameters[0].type->base_type == script_value_type::jai_object_type;
}

bool operand_is_argument(engine& eng, const expression& operation) {
	const auto* const compound = operation.get_type() == node_type::assignment_expr ? static_cast<const assignment_expr*>(&operation) : nullptr;
	const auto* const binary = operation.get_type() == node_type::binary_expr ? static_cast<const binary_expr*>(&operation) : nullptr;
	if ((!compound && !binary) || !evaluates_to_place(compound ? compound->value.get() : binary->right.get())) { return false; }
	const auto fn = compound ? compound->proven_operator.lock() : binary->proven_operator.lock();
	return fn ? takes_class_by_reference(*fn) : !(compound && compound->left_value) && class_answers(eng, operation, declared_names::operand_class);
}

ref_write_resolver operand_writes(engine& eng, ref_write_resolver resolver) {
	resolver.operand = [&eng](const expression& operation) { return binds_operand(eng, operation); };
	return resolver;
}

// False where the engine has the name already
static bool note_operand_writer(engine& eng, uint64_t name) {
	if (engine_access::declared_names(eng).declared(name)) { return false; }
	engine_access::note_names_moved(eng, {name, declared_names::k_operands});
	engine_access::bump_definition_epoch(eng);   // a parameter handed to the operator is written from here on (ref_parameter_takes_temporary)
	return true;
}

void note_host_operand_writer(engine& eng, std::string_view name) {
	if (name != "()" && const_symbol_name(name)) { note_operand_writer(eng, declared_names::operand(engine_access::get_symbolizer(eng)->intern(name))); }
}

void note_operand_writers(engine& eng, const std::vector<const function_decl*>& methods) {
	for (const function_decl* method : methods) {
		if (!takes_class_by_reference(*method) || method->is_static || !const_symbol_name(method->name) || !arity_accepts(method->parameters, 1)) { continue; }
		const uint64_t name = declared_names::operand_class(engine_access::get_symbolizer(eng)->intern(method->name));
		if (!engine_access::declared_names(eng).declared(name)) { engine_access::note_names_moved(eng, {name, declared_names::k_operands}); }
	}
	for (size_t since = 0, at = 0; since < methods.size(); at = (at + 1) % methods.size(), ++since) {   // round until none is new: one may hand its operand to another
		const function_decl& method = *methods[at];
		if (method.parameters.empty() || !method.parameters[0].is_reference || method.parameters[0].is_const || method.is_static || method.name == "()" ||
		    !const_symbol_name(method.name) || !arity_accepts(method.parameters, 1)) {
			continue;
		}
		const uint64_t name = declared_names::operand(engine_access::get_symbolizer(eng)->intern(method.name));
		if (engine_access::declared_names(eng).declared(name) || !ref_write_analysis(operand_writes(eng)).analyze(callee_of(method), 0).writes) { continue; }
		note_operand_writer(eng, name);
		since = 0;
	}
}

// The links of a member and subscript chain as copies of their own, each read for its place
static expression_ptr place_chain(const expression_ptr& link) {
	if (!read_chain_link(link.get())) { return link; }
	if (link->get_type() == node_type::member_expr) {
		auto member = std::make_shared<member_expr>(static_cast<const member_expr&>(*link));
		member->object = place_chain(member->object);
		return member;
	}
	auto element = std::make_shared<binary_expr>(static_cast<const binary_expr&>(*link));
	element->left = place_chain(element->left);
	element->transient_element_read = false;
	return element;
}

bool placed_operand(const expression* e) {
	if (e->get_type() == node_type::cast_expr) { return static_cast<const cast_expr*>(e)->placed != nullptr; }
	const auto* pick = e->get_type() == node_type::ternary_expr ? static_cast<const ternary_expr*>(e) : nullptr;
	return pick && (placed_operand(pick->then_expression.get()) || placed_operand(pick->else_expression.get()));
}

expression_ptr argument_read(const expression_ptr& operand) {
	if (operand->get_type() == node_type::ternary_expr) {
		auto picked = std::make_shared<ternary_expr>(static_cast<const ternary_expr&>(*operand));
		for (expression_ptr* arm : { &picked->then_expression, &picked->else_expression }) { *arm = argument_read(*arm); }
		return picked;
	}
	if (!names_storage(operand.get()) || operand->get_type() == node_type::cast_expr) { return operand; }
	expression_ptr read = place_chain(operand);
	transient_read_marker::stamp_argument(read.get());
	return read;
}

static std::shared_ptr<cast_expr> reference_read(engine& eng, const expression_ptr& operand) {
	auto result = std::make_shared<cast_expr>(operand->location, type_info_ptr(engine_access::get_type_info_any(eng)), true, argument_read(operand));
	result->implicit_ref = result->binding_ref = true;
	return result;
}

expression_ptr class_operand(engine& eng, const expression_ptr& operand, bool picked) {
	const node_type kind = operand->get_type();
	if (kind == node_type::ternary_expr && !static_cast<const ternary_expr&>(*operand).class_values) {
		auto result = std::make_shared<ternary_expr>(static_cast<const ternary_expr&>(*operand));
		for (expression_ptr* arm : { &result->then_expression, &result->else_expression }) { *arm = class_operand(eng, *arm, true); }
		return result;
	}
	return kind == node_type::member_expr || (picked && kind == node_type::identifier_expr) ? reference_read(eng, operand) : argument_read(operand);
}

expression_ptr operand_place(engine& eng, const expression_ptr& operand) {
	const node_type kind = operand->get_type();
	if (kind == node_type::literal_expr || kind == node_type::this_expr || placed_operand(operand.get())) { return nullptr; }
	if (conditional_may_name_storage(operand.get())) {
		auto picked = std::make_shared<ternary_expr>(static_cast<const ternary_expr&>(*operand));
		for (expression_ptr* arm : { &picked->then_expression, &picked->else_expression }) { if (auto place = operand_place(eng, *arm)) { *arm = std::move(place); } }
		return placed_operand(picked.get()) ? picked : nullptr;
	}
	const auto result = reference_read(eng, operand);
	result->placed = operand;
	return result;
}

} // namespace jai::detail
