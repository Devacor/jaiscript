#pragma once

#ifndef __JAISCRIPT_DETAIL_BODY_WALKER_HPP__
#define __JAISCRIPT_DETAIL_BODY_WALKER_HPP__

#include "ast.hpp"
#include "string_symbolizer.hpp"
#include "native_stack.hpp"
#include <algorithm>
#include <functional>
#include <unordered_set>
#include <vector>

namespace jai::detail {

	// Shared body walker used by lambda/coroutine capture analysis (vm compiler and
	// interpreter). Never descends into nested lambda_expr or function_decl bodies.
	struct body_walker {
		std::function<void(identifier_expr*)> on_identifier;
		std::function<void(uint64_t)> on_declared;
		string_symbolizer* symbolizer;
		std::function<void()> on_instance;
		std::function<void(const lambda_expr&)> on_lambda;
		std::function<void(expression*)> on_expression;   // every expression, ahead of its operands
		std::function<void(expression_ptr&)> on_slot;     // every expression where it stands, ahead of all else: another may be put there
		std::function<void(statement*)> on_statement;     // every statement, ahead of its parts
		std::function<void()> on_block_end;               // behind a block's last statement
		std::function<void(const variable_decl&)> on_variable;   // every variable declaration, ahead of its initializer
		native_stack_mark stack;

		void expr(const expression_ptr& e) const {
			if (!e) return;
			stack.guard(e->location);
			if (on_slot) { on_slot(const_cast<expression_ptr&>(e)); }
			if (on_expression) { on_expression(e.get()); }
			switch (e->get_type()) {
			case node_type::this_expr:
			case node_type::super_expr:
				if (on_instance) { on_instance(); }
				return;
			case node_type::identifier_expr:
				if (on_identifier) on_identifier(static_cast<identifier_expr*>(e.get()));
				return;
			case node_type::binary_expr: {
				auto* b = static_cast<binary_expr*>(e.get());
				expr(b->left);
				expr(b->right);
				return;
			}
			case node_type::unary_expr:
				expr(static_cast<unary_expr*>(e.get())->operand);
				return;
			case node_type::call_expr: {
				auto* c = static_cast<call_expr*>(e.get());
				expr(c->callee);
				for (const auto& a : c->arguments) expr(a);
				return;
			}
			case node_type::member_expr:
				expr(static_cast<member_expr*>(e.get())->object);
				return;
			case node_type::assignment_expr: {
				auto* a = static_cast<assignment_expr*>(e.get());
				expr(a->target);
				expr(a->value);
				return;
			}
			case node_type::ternary_expr: {
				auto* t = static_cast<ternary_expr*>(e.get());
				expr(t->condition);
				expr(t->then_expression);
				expr(t->else_expression);
				return;
			}
			case node_type::array_literal_expr:
				for (const auto& el : static_cast<array_literal_expr*>(e.get())->elements) expr(el);
				return;
			case node_type::map_literal_expr:
				for (const auto& kv : static_cast<map_literal_expr*>(e.get())->entries) {
					expr(kv.first);
					expr(kv.second);
				}
				return;
			case node_type::new_expr:
				for (const auto& a : static_cast<new_expr*>(e.get())->arguments) expr(a);
				return;
			case node_type::include_expr:
				expr(static_cast<include_expr*>(e.get())->path_expr);
				return;
			case node_type::import_expr:
				for (const auto& a : static_cast<import_expr*>(e.get())->path_exprs) expr(a);
				return;
			case node_type::throw_expr:
				expr(static_cast<throw_expr*>(e.get())->value);
				return;
			case node_type::yield_expr:
				expr(static_cast<yield_expr*>(e.get())->value);
				return;
			case node_type::cast_expr:
				expr(static_cast<cast_expr*>(e.get())->operand);
				return;
			case node_type::lambda_expr:
				// a nested lambda's body is its own; its init-captures evaluate here
				for (const auto& cap : static_cast<lambda_expr*>(e.get())->captures) { expr(cap.initializer); }
				if (on_lambda) { on_lambda(*static_cast<lambda_expr*>(e.get())); }
				return;
			default:
				return;
			}
		}

		void stmt(const statement_ptr& s) const {
			if (!s) return;
			stack.guard(s->location);
			if (on_statement) { on_statement(s.get()); }
			switch (s->get_type()) {
			case node_type::function_decl: {
				auto* value = static_cast<function_decl*>(s.get());
				if (on_declared) { on_declared(value->name_id); }
				return;
			}
			case node_type::enum_decl: {
				auto* value = static_cast<enum_decl*>(s.get());
				if (on_declared) { on_declared(value->name_id); }
				return;
			}
			case node_type::expression_stmt:
				expr(static_cast<expression_stmt*>(s.get())->expression);
				return;
			case node_type::expression_decl:
				expr(static_cast<expression_decl*>(s.get())->expression);
				return;
			case node_type::statement_decl:
				stmt(static_cast<statement_decl*>(s.get())->statement);
				return;
			case node_type::block_stmt:
				for (const auto& d : static_cast<block_stmt*>(s.get())->declarations) stmt(d);
				if (on_block_end) { on_block_end(); }
				return;
			case node_type::if_stmt: {
				auto* is = static_cast<if_stmt*>(s.get());
				expr(is->condition);
				stmt(is->then_statement);
				stmt(is->else_statement);
				return;
			}
			case node_type::while_stmt: {
				auto* ws = static_cast<while_stmt*>(s.get());
				expr(ws->condition);
				stmt(ws->body);
				return;
			}
			case node_type::for_stmt: {
				auto* fs = static_cast<for_stmt*>(s.get());
				stmt(fs->initializer);
				expr(fs->condition);
				expr(fs->update);
				stmt(fs->body);
				return;
			}
			case node_type::range_for_stmt: {
				auto* rf = static_cast<range_for_stmt*>(s.get());
				if (on_declared && rf->variable_name_id != UINT64_MAX) on_declared(rf->variable_name_id);
				expr(rf->container);
				stmt(rf->body);
				return;
			}
			case node_type::parallel_for_stmt: {
				// Body names an enclosing lambda must still capture (workers resolve
				// them through the provisioned env); the loop variable is body-local.
				auto* pf = static_cast<parallel_for_stmt*>(s.get());
				if (on_declared && pf->loop_param.symbol_id != UINT64_MAX) on_declared(pf->loop_param.symbol_id);
				for (const auto& extra : pf->extra_params) { if (on_declared && extra.symbol_id != UINT64_MAX) on_declared(extra.symbol_id); }
				expr(pf->container);
				stmt(pf->body);
				return;
			}
			case node_type::return_stmt:
				expr(static_cast<return_stmt*>(s.get())->value);
				return;
			case node_type::switch_stmt: {
				auto* sw = static_cast<switch_stmt*>(s.get());
				expr(sw->condition);
				for (const auto& c : sw->cases) {
					expr(c->value);
					for (const auto& st : c->body) stmt(st);
				}
				if (sw->default_case) {
					for (const auto& st : sw->default_case->body) stmt(st);
				}
				return;
			}
			case node_type::try_stmt: {
				auto* tr = static_cast<try_stmt*>(s.get());
				stmt(tr->try_block);
				if (on_declared && tr->catch_var_id != UINT64_MAX) on_declared(tr->catch_var_id);
				stmt(tr->catch_block);
				return;
			}
			case node_type::variable_decl: {
				auto* vd = static_cast<variable_decl*>(s.get());
				if (on_variable) { on_variable(*vd); }
				if (on_declared) {
					uint64_t id = vd->name_id != UINT64_MAX ? vd->name_id : symbolizer->intern(std::string(vd->name));
					on_declared(id);
				}
				expr(vd->initializer);
				return;
			}
			case node_type::destructuring_decl: {
				auto* dd = static_cast<destructuring_decl*>(s.get());
				if (on_declared) {
					for (const auto& [name, id] : dd->names) on_declared(id);
				}
				expr(dd->initializer);
				return;
			}
			case node_type::include_decl:
				expr(static_cast<include_decl*>(s.get())->path_expr);
				return;
			default:
				return;
			}
		}
	};

	// [weak_this]: the lambda's own weak_ptr to the enclosing instance, which it does not keep alive
	inline bool is_weak_this_capture(const lambda_expr::capture& cap) {
		return !cap.by_reference && !cap.initializer && cap.name == "weak_this";
	}

	// The names a lambda reads from outside it, in its body and in its parameters' defaults, in first-use order (this_id for
	// this/super), and those the lambdas in it capture from outside it (a default capture admits its lambda's free names, a capture
	// list its entries). The parser says of each use whether it is the frame's own. Both backends capture from this one list.
	struct lambda_free_names {
		std::vector<uint64_t> names;
		bool uses_instance = false;
	};

	inline lambda_free_names free_names_of(const lambda_expr& lambda, string_symbolizer* symbolizer) {
		lambda_free_names result;
		const uint64_t this_id = symbolizer->get_this_id();
		std::unordered_set<uint64_t> seen;
		std::vector<uint64_t> own;   // the body's own functions and enums in scope, which take no slot
		std::vector<size_t> blocks;  // how many of them stood where each open block began
		auto note = [&](uint64_t id) {
			if (std::find(own.begin(), own.end(), id) == own.end() && seen.insert(id).second) { result.names.push_back(id); }
		};
		body_walker walker;
		walker.symbolizer = symbolizer;
		walker.on_statement = [&](statement* s) {
			if (s->get_type() == node_type::block_stmt) { blocks.push_back(own.size()); }
			if (s->get_type() == node_type::function_decl) { own.push_back(static_cast<function_decl*>(s)->name_id); }
			if (s->get_type() == node_type::enum_decl) { own.push_back(static_cast<enum_decl*>(s)->name_id); }
		};
		walker.on_block_end = [&]() { own.resize(blocks.back()); blocks.pop_back(); };
		const expression* scope_name = nullptr;   // the name before :: names a namespace or a type, which a lambda never captures (C++)
		walker.on_expression = [&](expression* e) {
			if (e->get_type() == node_type::member_expr && static_cast<member_expr*>(e)->is_static) { scope_name = static_cast<member_expr*>(e)->object.get(); }
		};
		walker.on_identifier = [&](identifier_expr* ident) {
			const name_binding& b = ident->binding;
			if (b.slot_index == SIZE_MAX && !b.region_read && !b.global_qualified && ident != scope_name) { note(ident->symbol_id); }
		};
		walker.on_instance = [&]() { note(this_id); };
		const bool holds_weak_this = std::any_of(lambda.captures.begin(), lambda.captures.end(), is_weak_this_capture);
		walker.on_lambda = [&](const lambda_expr& nested) {
			std::unordered_set<uint64_t> held;   // an init-capture is the nested lambda's own variable, and what it takes from this frame is this one's
			for (const auto& cap : nested.captures) {
				const uint64_t id = cap.symbol_id != UINT64_MAX ? cap.symbol_id : symbolizer->intern(cap.name);
				if (cap.initializer || cap.outer_slot != SIZE_MAX) { held.insert(id); } else { note(id); }
				if (is_weak_this_capture(cap) && !holds_weak_this) { note(this_id); }   // made from this lambda's instance
			}
			if (nested.default_capture == lambda_expr::capture_default::none) { return; }
			for (const auto& taken : nested.outer_slots) { held.insert(taken.first); }
			for (uint64_t id : free_names_of(nested, symbolizer).names) {
				if (!held.count(id)) { note(id); }
			}
		};
		for (const auto& p : lambda.parameters) { walker.expr(p.default_value); }
		walker.stmt(lambda.body);
		result.uses_instance = seen.count(this_id) != 0;
		return result;
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_BODY_WALKER_HPP__
