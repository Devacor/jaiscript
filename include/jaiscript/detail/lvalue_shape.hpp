#pragma once

#ifndef __JAISCRIPT_DETAIL_LVALUE_SHAPE_HPP__
#define __JAISCRIPT_DETAIL_LVALUE_SHAPE_HPP__

// The structural lvalue shapes a reference binds from the AST alone (detail/ref_lvalue.hpp resolves them); kept apart so
// the parse-time passes classify without the runtime kernel's headers.

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/slot_site.hpp>
#include <string>

namespace jai::detail {

	// The two expressions a conditional or a ?? hands one of on as it is; none of any other
	struct expression_arms {
		const expression* first = nullptr;
		const expression* second = nullptr;
		explicit operator bool() const noexcept { return first != nullptr; }
	};
	inline expression_arms arms_of(const expression* e) noexcept {
		if (e && e->get_type() == node_type::ternary_expr) { return { static_cast<const ternary_expr*>(e)->then_expression.get(), static_cast<const ternary_expr*>(e)->else_expression.get() }; }
		if (e && e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::question_question) {
			return { static_cast<const binary_expr*>(e)->left.get(), static_cast<const binary_expr*>(e)->right.get() };
		}
		return {};
	}

} // namespace jai::detail

namespace jai {

	// Lvalue-shaped initializer / assignment source (identifier, member, subscript, and a
	// conditional or ?? with such an operand, which may yield it): an existing object the
	// store must copy. Everything else (call, construction, literal, operator result) is a
	// temporary the store may move. Shared by both backends.
	inline bool is_lvalue_shaped_expr(const expression* e) noexcept {
		if (!e) return false;
		const node_type t = e->get_type();
		if (t == node_type::identifier_expr || t == node_type::member_expr || t == node_type::this_expr) return true;   // this: C++'s *this
		if (const auto arms = detail::arms_of(e)) { return is_lvalue_shaped_expr(arms.first) || is_lvalue_shaped_expr(arms.second); }
		return t == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
	}

	// The shape of the container a subscript reads: an element is a place by its shape where the chain of subscripts starts from one. One
	// that starts from a call's result is a place where the call returned a T&, which its value tells at each step; so does a member's of such a
	// result where a reference binds the element
	inline bool is_lvalue_shaped_container(const expression* e) noexcept {
		for (e = detail::written_operand(e); e && e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;) {
			e = detail::written_operand(static_cast<const binary_expr*>(e)->left.get());
		}
		if (e && e->get_type() == node_type::member_expr && (static_cast<const member_expr*>(e)->place_read & member_expr::place_read_container)) { return false; }
		return is_lvalue_shaped_expr(e);
	}

} // namespace jai

namespace jai::detail {

	// The right operand as the program wrote it: the VM reads it with its place where a class's operator writes through its T& (cast_expr::placed)
	inline const expression* written_right(const binary_expr& operation) {
		const expression* const right = operation.right.get();
		const auto* const read = right->get_type() == node_type::cast_expr ? static_cast<const cast_expr*>(right) : nullptr;
		return read && read->placed ? read->placed.get() : right;
	}

	// Structural classifier for ref-bindable lvalue arguments: chains of plain member
	// steps (. and ->, no ?.), cast<T&> links and subscripts with int-literal or identifier indices over
	// an identifier, `this` or a static (C::o, ns::o) base, at least one step deep. Bare identifiers keep the
	// existing slot/env metadata path; everything else keeps the non-lvalue error.
	inline bool is_ref_bindable_lvalue(const expression* e) {
		bool has_step = false;
		while (e) {
			const node_type t = e->get_type();
			if (t == node_type::member_expr) {
				const auto* m = static_cast<const member_expr*>(e);
				if (m->is_static) {
					return has_step;
				}
				if (m->null_safe) {
					return false;
				}
				e = m->object.get();
				has_step = true;
			} else if (t == node_type::binary_expr) {
				const auto* b = static_cast<const binary_expr*>(e);
				if (b->op.type != token_type::left_bracket || !b->right) {
					return false;
				}
				const node_type it = written_right(*b)->get_type();
				if (it == node_type::literal_expr) {
					if (static_cast<const literal_expr*>(b->right.get())->value.raw_storage_index() != script_value::TYPEID_INT) {
						return false;
					}
				} else if (it != node_type::identifier_expr) {
					return false;
				}
				e = b->left.get();
				has_step = true;
			} else if (t == node_type::cast_expr && static_cast<const cast_expr*>(e)->by_reference &&
			           !static_cast<const cast_expr*>(e)->implicit_ref && has_step) {
				e = static_cast<const cast_expr*>(e)->operand.get();   // cast<T&>(x).f names x's object, as x.f does
			} else if (t == node_type::identifier_expr || t == node_type::this_expr) {
				return has_step;
			} else {
				return false;
			}
		}
		return false;
	}

	// The container a builtin call hands an element of back from (xs.first(), last(), front(), back(), m.get(key)), null for any other call
	inline const expression* element_handing_receiver(const expression* e) {
		if (!e || e->get_type() != node_type::call_expr) { return nullptr; }
		const auto* call = static_cast<const call_expr*>(e);
		if (!call->callee || call->callee->get_type() != node_type::member_expr) { return nullptr; }
		const auto* m = static_cast<const member_expr*>(call->callee.get());
		if (m->is_static) { return nullptr; }
		const bool element = call->arguments.empty() ? (m->member == "first" || m->member == "last" || m->member == "front" || m->member == "back")
		                                             : call->arguments.size() == 1 && m->member == "get";
		return element ? m->object.get() : nullptr;
	}
	// get(key, fallback): the element, or the fallback itself where the key is missing
	inline bool hands_element_or_fallback(const call_expr* call) {
		const auto* m = call->callee && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
		return m && !m->is_static && m->member == "get" && call->arguments.size() == 2;
	}

	// A call argument a reference parameter binds by its shape: a chain above, or `this`, the object the method runs on (C++'s *this)
	inline bool is_ref_bindable_argument(const expression* e) {
		return e && (e->get_type() == node_type::this_expr || is_ref_bindable_lvalue(e));
	}

	// A subscript names an element when its container is an lvalue: a name, member or element by shape, or any container
	// expression that evaluated to a reference (a call returning T&, cast<T&>, a conditional of lvalues)
	inline bool subscript_base_is_lvalue(bool lvalue_shape, const script_value& container_raw) {
		return lvalue_shape || container_raw.is_reference();
	}

	// Member-FINAL subset of the classifier: the ref-DECL gate (var&/auto& = obj.field
	// chains). Field reads evaluate to COPIES, so member-final initializers need the
	// kernel resolve; subscript-final initializers stay on the evaluation path - their
	// rhs-lvalue reads already mint owner-pinned references with full index generality,
	// and routing them through the kernel would change inner-reference-element aliasing
	// (see the element-share branch in resolve_ref_lvalue).
	inline bool is_member_final_ref_lvalue(const expression* e) {
		return e && e->get_type() == node_type::member_expr && is_ref_bindable_lvalue(e);
	}

	// A read chain's link: a member read or a subscript (transient_read.hpp, "Read chains")
	inline bool read_chain_link(const expression* e) {
		if (e->get_type() == node_type::member_expr) { return !static_cast<const member_expr*>(e)->is_static; }
		return e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
	}

	// What a chain's link reads from
	inline const expression* link_base(const expression* link) {
		return link->get_type() == node_type::member_expr ? static_cast<const member_expr*>(link)->object.get() : static_cast<const binary_expr*>(link)->left.get();
	}

	// What a chain of members, subscripts and casts starts at
	inline const expression* chain_start(const expression* chain) {
		for (;;) {
			if (read_chain_link(chain)) { chain = link_base(chain); }
			else if (chain->get_type() == node_type::cast_expr) { chain = static_cast<const cast_expr*>(chain)->operand.get(); }
			else { return chain; }
		}
	}

	// `link` is one of the links a store into `target` goes through, the store's own aside
	inline bool store_goes_through(const expression* target, const expression* link) {
		while (target && read_chain_link(target)) {
			target = link_base(target);
			if (target == link) { return true; }
		}
		return false;
	}

	// A declared result that names what outlives the call: a handle or a T&
	inline bool returns_a_place(const type_info* returned) {
		return returned && (returned->base_type == script_value_type::jai_shared_ptr_type || returned->base_type == script_value_type::jai_reference_type);
	}

	inline bool chain_root_is_temporary(const expression* root) {
		switch (root->get_type()) {
			case node_type::identifier_expr:
			case node_type::this_expr:
			case node_type::super_expr:
			case node_type::member_expr:   // a static read (C::x, ns::v): a link would have continued the walk
				return false;
			default:
				return true;
		}
	}

	// e gives a temporary an object can live in: anything but a name, a member, an element or a plain literal, also as a conditional, a ?? or a
	// cast<T&> hands it on
	inline bool gives_temporary(const expression* e) {
		e = written_operand(e);
		if (!e || read_chain_link(e) || e->get_type() == node_type::literal_expr) { return false; }
		if (const expression_arms arms = arms_of(e)) { return gives_temporary(arms.first) || gives_temporary(arms.second); }
		if (e->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(e)->by_reference) { return gives_temporary(static_cast<const cast_expr*>(e)->operand.get()); }
		return chain_root_is_temporary(e);
	}

	// `mk().q`, `mk()[0]`, or a conditional or ?? that may yield one: an instance nothing but the value read holds is a part of a
	// temporary, which a variable copies
	inline bool reads_part_of_temporary(const expression* e) {
		e = written_operand(e);
		if (!e) { return false; }
		if (const expression_arms arms = arms_of(e)) { return reads_part_of_temporary(arms.first) || reads_part_of_temporary(arms.second); }
		if (!read_chain_link(e)) { return false; }
		while (e && read_chain_link(e)) { e = link_base(e); }
		return e && chain_root_is_temporary(e);
	}

	// The storage index a value of T's kind has (int, float, bool, string), 0xFF when every store runs T's table, 0 for no
	// declared type (var, auto, an unknown referent)
	inline uint8_t declared_ref_kind(const type_info* t) {
		if (!t || t->base_type == script_value_type::jai_any_type || t->base_type == script_value_type::jai_reference_type ||
		    t->type_name == "auto") {
			return 0;
		}
		if (t->is_byte_element()) { return 0xFF; }
		switch (t->base_type) {
			case script_value_type::jai_int_type: return static_cast<uint8_t>(script_value::TYPEID_INT);
			case script_value_type::jai_float_type: return static_cast<uint8_t>(script_value::TYPEID_FLOAT);
			case script_value_type::jai_bool_type: return static_cast<uint8_t>(script_value::TYPEID_BOOL);
			case script_value_type::jai_string_type: return static_cast<uint8_t>(script_value::TYPEID_STRING);
			default: return 0xFF;
		}
	}

	// The declared referent of a `T& p` parameter (the parser keeps T and the reference flag apart; a `var&` spells T as
	// var), null for a by-value one
	inline const type_info* parameter_declared_ref(const parameter& p) {
		if (!p.is_reference || !p.type) { return nullptr; }
		const type_info* t = p.type->base_type == script_value_type::jai_reference_type ? p.type->element_type().get() : p.type.get();
		return declared_ref_kind(t) ? t : nullptr;
	}

	inline bool is_prefix_incdec(const expression* e) {
		if (e->get_type() != node_type::unary_expr) { return false; }
		const auto* u = static_cast<const unary_expr*>(e);
		return !u->is_postfix && (u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus);
	}

	// What can name storage as an assignment target (C++ lvalues): a name, a member, an element, cast<T&>, a call (a T&
	// result, decided when it runs), a conditional of lvalues, an assignment and a prefix ++/--
	inline bool lvalue_capable(const expression* e) {
		if (!e) { return false; }
		switch (e->get_type()) {
			case node_type::identifier_expr:
			case node_type::member_expr:
			case node_type::call_expr:
				return true;
			case node_type::binary_expr:
				return static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
			case node_type::cast_expr:
				return static_cast<const cast_expr*>(e)->by_reference;
			case node_type::ternary_expr: {
				const auto* t = static_cast<const ternary_expr*>(e);
				return lvalue_capable(t->then_expression.get()) && lvalue_capable(t->else_expression.get());
			}
			case node_type::assignment_expr: {
				const auto* a = static_cast<const assignment_expr*>(e);
				return !a->postfix_old_result && lvalue_capable(a->target.get());
			}
			default:
				return is_prefix_incdec(e) && static_cast<const unary_expr*>(e)->operand->get_type() == node_type::identifier_expr;
		}
	}

	// What a reference binding can name without running code that may return by value: a variable, `this`, a member, an element,
	// cast<T&>, a conditional of those
	inline bool names_storage(const expression* e) {
		if (!e) { return false; }
		switch (e->get_type()) {
			case node_type::identifier_expr:
			case node_type::this_expr:
				return true;
			case node_type::member_expr:
				return !static_cast<const member_expr*>(e)->null_safe;
			case node_type::binary_expr:
				return static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
			case node_type::cast_expr:
				return static_cast<const cast_expr*>(e)->by_reference;
			case node_type::ternary_expr: {
				const auto* t = static_cast<const ternary_expr*>(e);
				return names_storage(t->then_expression.get()) && names_storage(t->else_expression.get());
			}
			default:
				return false;
		}
	}

	// `this` where an lvalue is taken: the object itself (C++ *this)
	inline expression_ptr this_by_reference(type_info_ptr object, expression_ptr self) {
		auto result = std::make_shared<cast_expr>(self->location, std::move(object), true, std::move(self));
		result->binding_ref = true;
		return result;
	}

	// A conditional whose arms both name storage is the lvalue it picks (C++): a reference binding names the chosen arm
	inline bool conditional_names_storage(const expression* e) {
		return e && e->get_type() == node_type::ternary_expr && names_storage(e);
	}
	// ... or may be one: an arm is a call, storage where it returns T&, which the checker knows (type_checker::infer_ternary)
	inline bool conditional_may_name_storage(const expression* e) {
		if (!e || e->get_type() != node_type::ternary_expr) { return false; }
		const auto* t = static_cast<const ternary_expr*>(e);
		for (const expression* arm : { t->then_expression.get(), t->else_expression.get() }) {
			if (!names_storage(arm) && arm->get_type() != node_type::call_expr && !conditional_may_name_storage(arm)) { return false; }
		}
		return true;
	}

	inline constexpr std::string_view cast_non_lvalue_text =
		"Cannot take reference of non-lvalue expression in cast<T&> (computed properties, "
		"C++-backed members and non-object receivers are not ref-bindable)";

	// The cast<T&>(e) an expression is or its chain of members and subscripts starts at, null where it is neither. A store through it writes what e names
	inline const cast_expr* chain_cast(const expression* target) {
		while (target && read_chain_link(target)) { target = link_base(target); }
		const cast_expr* found = nullptr;
		while (target && target->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(target)->by_reference && !static_cast<const cast_expr*>(target)->implicit_ref) {
			found = static_cast<const cast_expr*>(target);
			target = found->operand.get();
		}
		return found;
	}

	// An assignment target that evaluates to the reference it stores through (after the parser's rewrite): cast<T&>(e), a
	// call, a conditional whose arms are (implicit casts), an assignment that yields its destination
	inline bool reference_target(const expression* t) {
		switch (t->get_type()) {
			case node_type::cast_expr:
				return static_cast<const cast_expr*>(t)->by_reference;
			case node_type::call_expr:
				return true;
			case node_type::ternary_expr: {
				const auto* c = static_cast<const ternary_expr*>(t);
				return reference_target(c->then_expression.get()) && reference_target(c->else_expression.get());
			}
			case node_type::assignment_expr:
				return static_cast<const assignment_expr*>(t)->yields_reference;
			default:
				return false;
		}
	}

	inline std::string target_spelling(const expression* e) {
		e = written_operand(e);
		if (!e) { return "..."; }
		switch (e->get_type()) {
			case node_type::identifier_expr: {
				const auto* id = static_cast<const identifier_expr*>(e);
				if (unspellable_name(id->name)) { return "..."; }   // a compiler's own value: no source spells it
				return (id->binding.global_qualified ? "::" : "") + std::string(id->name);
			}
			case node_type::this_expr:
				return "this";
			case node_type::member_expr: {
				const auto* m = static_cast<const member_expr*>(e);
				return target_spelling(m->object.get()) + (m->is_static ? "::" : m->null_safe ? "?." : m->is_arrow ? "->" : ".") + std::string(m->member);
			}
			case node_type::binary_expr: {
				const auto* b = static_cast<const binary_expr*>(e);
				const expression* const written = written_right(*b);
				const node_type k = written->get_type();
				const std::string right = k == node_type::identifier_expr || k == node_type::literal_expr ? target_spelling(written) : "...";
				return b->op.type == token_type::left_bracket ? target_spelling(b->left.get()) + "[" + right + "]"
				                                              : "(" + target_spelling(b->left.get()) + " " + std::string(b->op.lexeme) + " " + right + ")";
			}
			case node_type::unary_expr: {
				const auto* u = static_cast<const unary_expr*>(e);
				const std::string operand = target_spelling(u->operand.get()), op(u->op.lexeme);
				return "(" + (u->is_postfix ? operand + op : op + operand) + ")";
			}
			case node_type::literal_expr: {
				const script_value& v = static_cast<const literal_expr*>(e)->value;
				return v.raw_storage_index() == script_value::TYPEID_INT ? std::to_string(v.unchecked_as_int()) : "...";
			}
			case node_type::call_expr:
				return target_spelling(static_cast<const call_expr*>(e)->callee.get()) + "(...)";
			case node_type::cast_expr: {   // the parser's own around a conditional's arm: the program wrote the arm
				const auto* c = static_cast<const cast_expr*>(e);
				return c->implicit_ref ? target_spelling(c->operand.get()) : "...";
			}
			case node_type::ternary_expr: {
				const auto* c = static_cast<const ternary_expr*>(e);
				if (c->null_chain) { return "..."; }
				return "(" + target_spelling(c->condition.get()) + " ? " + target_spelling(c->then_expression.get()) + " : " + target_spelling(c->else_expression.get()) + ")";
			}
			default:
				return "...";
		}
	}

	// A class value never becomes a handle on its own, as in C++: {0} the class (the checker's text starts lowercase)
	inline constexpr std::string_view value_into_handle_text = "A {0} value does not become a handle: make_shared<{0}>(value) copies it into a new one";

	// A non-const reference declaration over a temporary (docs/site/reference/errors.html); the checker's load text starts lowercase
	inline constexpr std::string_view non_lvalue_reference_text = "Cannot take reference of non-lvalue expression (var&/auto& declarations bind locals, "
		"subscript chains like arr[i] or grid[y][x], map entries, object fields like obj.field and C++ properties; "
		"computed script properties are not ref-bindable)";
	inline constexpr std::string_view non_lvalue_reference_text_lower = "cannot take reference of non-lvalue expression (var&/auto& declarations bind locals, "
		"subscript chains like arr[i] or grid[y][x], map entries, object fields like obj.field and C++ properties; "
		"computed script properties are not ref-bindable)";

	// A subscript store whose operator[] (the class's or the global one) returned a value, not a T&: raised once the call ran
	inline constexpr std::string_view by_value_subscript_store_text = "Cannot assign to a call result: 'operator[]' returns by value";

	inline constexpr std::string_view null_chain_store_text = "Cannot assign to a '?.' chain: it names no storage (test the value before '?.' and assign through '.')";

	// The text an assignment to an expression that names no storage raises (docs/site/reference/errors.html "Run-time errors"); the
	// checker reports it at load with a lowercase first letter
	inline std::string non_lvalue_target_text(const expression* t) {
		switch (t->get_type()) {
			case node_type::literal_expr:
				return "Cannot assign to a literal";
			case node_type::cast_expr: {
				const auto* c = static_cast<const cast_expr*>(t);
				if (c->by_reference) {
					return !c->implicit_ref && read_chain_link(c->operand.get()) ? std::string(cast_non_lvalue_text) : non_lvalue_target_text(c->operand.get());
				}
				const std::string type = c->target ? c->target->canonical_name() : std::string("T");
				const std::string operand = target_spelling(c->operand.get());
				std::string text = "Cannot assign to the result of cast<" + type + ">(" + operand + "): it is a temporary value";
				const node_type k = c->operand->get_type();
				if (operand.find("...") == std::string::npos && (k == node_type::identifier_expr || k == node_type::member_expr || k == node_type::binary_expr)) {
					text += " (cast<" + type + "&>(" + operand + ") names the " + (k == node_type::identifier_expr ? "variable" : "storage") + ")";
				}
				return text;
			}
			case node_type::call_expr: {
				const expression* called = static_cast<const call_expr*>(t)->callee.get();
				if (called && called->get_type() == node_type::lambda_expr && static_cast<const lambda_expr*>(called)->null_chain) {
					return std::string(null_chain_store_text);
				}
				const std::string callee = target_spelling(called);
				return "Cannot assign to a call result: '" + callee + "' returns by value";
			}
			case node_type::unary_expr: {
				const auto* u = static_cast<const unary_expr*>(t);
				if (u->is_postfix) { return "Cannot assign to " + target_spelling(u->operand.get()) + std::string(u->op.lexeme) + ": it yields the old value"; }
				return "Cannot assign to the result of '" + std::string(u->op.lexeme) + "': it is a temporary value";
			}
			case node_type::assignment_expr: {
				const auto* a = static_cast<const assignment_expr*>(t);
				if (a->postfix_old_result) {
					return "Cannot assign to " + target_spelling(a->target.get()) + (a->op.type == token_type::plus_equal ? "++" : "--") + ": it yields the old value";
				}
				return lvalue_capable(a->target.get()) ? "Cannot assign to this expression: it names no storage" : non_lvalue_target_text(a->target.get());
			}
			case node_type::binary_expr:
				return "Cannot assign to the result of '" + std::string(static_cast<const binary_expr*>(t)->op.lexeme) + "': it is a temporary value";
			case node_type::ternary_expr: {
				const auto* c = static_cast<const ternary_expr*>(t);
				if (c->null_chain) { return std::string(null_chain_store_text); }
				const expression* arm = !lvalue_capable(c->then_expression.get()) ? c->then_expression.get() : c->else_expression.get();
				return "Cannot assign to a conditional: its arm '" + target_spelling(arm) + "' names no storage";
			}
			case node_type::this_expr:
				return "Cannot assign to 'this'";
			case node_type::new_expr:
				return "Cannot assign to a new object: it is a temporary value";
			case node_type::lambda_expr:
				return "Cannot assign to a lambda";
			case node_type::array_literal_expr:
				return "Cannot assign to an array literal";
			case node_type::map_literal_expr:
				return "Cannot assign to a map literal";
			default:
				return "Cannot assign to this expression: it names no storage";
		}
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_LVALUE_SHAPE_HPP__
