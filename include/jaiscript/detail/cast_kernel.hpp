#pragma once

#ifndef __JAISCRIPT_DETAIL_CAST_KERNEL_HPP__
#define __JAISCRIPT_DETAIL_CAST_KERNEL_HPP__

// cast<T>(e) / cast<T&>(e) / cast<shared_ptr<T>>(e) semantics shared VERBATIM by the vm
// and the interpreter (parity by construction): operand-shape classification, the
// class-derivation verdict and its error text, the class-target value/handle/reference
// outcomes, the char rules and the text rule (the primitive pairs the assignment table refuses).
// Other primitive and container targets convert through the typed-slot table
// (detail::convert_for_typed_slot via enforce_type_compatibility) and only borrow the error text here.

#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/math_component_store.hpp>
#include <bit>
#include <string>
#include <string_view>

namespace jai::detail {

	// How a cast evaluates its operand: value = ordinary evaluation (the reference form
	// aliases an evaluated reference or pins a temporary), identifier = bind the named
	// storage by reference (ref-decl identifier arm), lvalue_chain = member-final chain
	// resolved through resolve_ref_lvalue (ref-decl member-final arm). Subscript-final
	// operands stay on the value path: their reads already mint owner-pinned references.
	enum class cast_operand_mode : uint8_t { value = 0, identifier = 1, lvalue_chain = 2 };

	inline cast_operand_mode cast_operand_mode_of(const cast_expr* c) {
		if (!c->by_reference || !c->operand || c->binding_ref) {   // a binding arm reads its value, then looks for its storage
			return cast_operand_mode::value;
		}
		if (c->operand->get_type() == node_type::identifier_expr) {
			return cast_operand_mode::identifier;
		}
		if (is_member_final_ref_lvalue(c->operand.get())) {
			return cast_operand_mode::lvalue_chain;
		}
		return cast_operand_mode::value;
	}

	// A conditional is storage only where each arm is (C++): beside a call through a variable or a field, the function it holds says whether a binding arm is
	inline bool binding_arm_is_value(const cast_expr& arm, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		return std::any_of(arm.called_beside.begin(), arm.called_beside.end(), [&](const expression_ptr& callee) {
			std::optional<checked_result<void>> refused;
			const script_value* held = ref_identifier_storage(static_cast<const identifier_expr*>(callee.get()), caller, env, eng, symbolizer, refused);
			if (!held || held->deref().raw_storage_index() != script_value::TYPEID_FUNCTION) { return true; }
			const auto* thunk = held->deref().unchecked_as_function().target<script_callable_thunk>();
			const type_info* returns = !thunk ? nullptr : thunk->payload.ast() ? thunk->payload.ast()->return_type.get()
			                         : thunk->payload.declared_function() ? thunk->payload.declared_function()->return_type.get() : nullptr;
			return !returns || !returns->is_reference();
		});
	}

	// Copy-on-cast gate for the value form: identifier/member/subscript operands are
	// existing storage (a typed declaration clones those), everything else is a temporary.
	inline bool cast_lvalue_source(const expression* e) {
		if (!e) {
			return false;
		}
		const node_type t = e->get_type();
		if (t == node_type::identifier_expr || t == node_type::member_expr) {
			return true;
		}
		return t == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
	}

	// shared_from_this() / weak_from_this() on an object reached as a value: there is no handle to hand out
	inline constexpr std::string_view from_this_of_value_text = "{0}() needs an object reached through a shared_ptr, and this one is a class value";
	// `this` stored into a handle slot on an object reached as a value: a copy would be a different object
	inline constexpr std::string_view this_into_handle_text = "'this' becomes a handle only on an object reached through a shared_ptr, and this one is a class value";

	inline bool cast_target_is_class(const type_info& t) {
		return t.base_type == script_value_type::jai_object_type ||
		       t.base_type == script_value_type::jai_shared_ptr_type;
	}

	// The class a class target names: T itself, or shared_ptr<T>'s pointee
	inline const type_info* cast_target_class(const type_info& t) {
		if (t.base_type == script_value_type::jai_shared_ptr_type) {
			return t.element_type().get();
		}
		return &t;
	}

	// Class target on a non-null operand: an object or handle whose dynamic class is T or
	// derives from T (exact name first, registry parent walk otherwise)
	inline bool cast_class_admits(const script_value& seen, const type_info& target, engine* eng) {
		const type_info* cls = cast_target_class(target);
		if (!cls) {
			return false;
		}
		const class_definition* def = cast_dynamic_class(seen);
		if (!def) {
			return false;
		}
		return def->get_name() == cls->type_name || class_derives_from(eng, def->get_type_id(), cls->id);
	}

	// reflect::is_instance_of and the dynamic handle cast: x holds a live object whose class is T or derives from it at any depth.
	// A handle answers for the object it names (a null or expired one names none); a value that is no object is no instance.
	inline bool instance_of_class(const script_value& seen_in, const std::string& class_name, engine* eng) {
		const script_value& seen = seen_in.deref();
		if (seen.raw_storage_index() == script_value::TYPEID_WEAK_PTR) {
			auto locked = seen.get_weak_ptr().lock();
			if (!locked) { return false; }
			script_value target(std::monostate{}, eng);
			target.set_object_holder(locked);
			return instance_of_class(target, class_name, eng);
		}
		if (const class_definition* def = cast_dynamic_class(seen)) { return def->is_subtype_of(class_name); }
		if (seen.is_null() || !seen.get_object_holder()) { return false; }
		const slot_class_view view = resolve_slot_class(seen, eng);   // a host object by its bound class
		return view.def && view.def->is_subtype_of(class_name);
	}
	// The reflect namespace's cell for is_instance_of while it holds the library's own function (stdlib/reflection.cpp), else null:
	// the cell lives as long as the engine, and a host that binds the name again assigns into it
	const script_value* library_instance_test_cell(engine& eng);
	// dynamic_cast<T>(e): e's object as a shared_ptr<T> when it is a T, and null when e
	// names no object (null, an expired weak handle, a value that is no object) or an object of another class. A weak handle
	// answers for the object it locks; a class value a slot holds gives a handle to a copy, unless the cast is only read for its truth.
	JAI_NOINLINE inline script_value cast_dynamic_null(const cast_expr& c, engine* eng) {
		script_value none(std::monostate{}, eng);
		none.set_type_info(c.target);
		return none;
	}
	inline script_value cast_dynamic_handle(script_value seen, const cast_expr& c, engine* eng) {
		const bool through_weak = seen.raw_storage_index() == script_value::TYPEID_WEAK_PTR;
		if (through_weak) {
			auto locked = seen.get_weak_ptr().lock();
			if (!locked) { return cast_dynamic_null(c, eng); }
			script_value held(std::monostate{}, eng);
			held.set_object_holder(locked);
			seen = std::move(held);
		}
		const type_info* cls = cast_target_class(*c.target);
		if (!cls || cls->is_enum || !instance_of_class(seen, cls->type_name, eng)) { return cast_dynamic_null(c, eng); }
		if (!through_weak && !c.truth_read) { value_into_handle(seen); }
		seen.set_type_info(c.target);
		return seen;
	}

	// Shared reference admission is in ref_lvalue.hpp; casts, parameters, loops and returns use it.

	// A typed range-for variable's element: by value it takes the element as `T x = element;` would, by
	// reference it binds an element that holds a T (a class: T or a subclass) and is the declared reference `T& x = element;`
	// makes: a store through it runs T's table where the element's storage has none. A const reference takes any other element
	// as `const T& x = element;` does, converted and its own for the pass. auto and var bind the element as it is
	inline bool range_for_declared(const type_info* declared) {
		return declared && declared->base_type != script_value_type::jai_any_type && declared->base_type != script_value_type::jai_null_type;
	}
	inline checked_result<script_value> range_for_bind(script_value element, const type_info_ptr& declared, bool by_ref, std::string_view name, engine* eng, bool by_const = false) {
		if (!declared) { return element; }
		if (declared->base_type == script_value_type::jai_any_type) {   // var: takes the element as var x = element; would
			// a handle keeps its own type, so a copy of the loop variable shares the object as a copy of the handle does
			const type_info_ptr& tag = element.get_type_info();
			const bool handle = tag && (tag->base_type == script_value_type::jai_shared_ptr_type || tag->base_type == script_value_type::jai_weak_ptr_type);
			if (!by_ref && !handle) { var_stamp(element, declared, eng); }
			return element;
		}
		if (!range_for_declared(declared.get())) { return element; }
		const slot_site site{slot_kind::declaration, name, {}};
		if (by_ref) {
			// a cursor's step leaves the last element's declared type on the variable: the bind judges this element itself
			if (element.is_reference() && ref_declared_type(element)) { element.set_type_info(type_info_ptr{}); }
			if (auto named = bind_handle_object(element, declared.get(), eng); !named) { return named.error_value(); }
			script_value::bind_view(element);
			if (reference_binding_admits(declared.get(), element, eng)) {
				ref_declare(element, declared.get(), eng);
				return element;
			}
			if (!by_const) { return typed_slot_rejection(element.deref(), *declared, site, eng); }
			const bool viewed = element.is_reference() && element.get_reference_holder()->object_view;   // of a handle: no element is a Q&
			element = const_reference_source(element, viewed, declared.get(), eng);
		}
		auto stored = typed_store_convert(element, declared, eng, [&]() { return site; });
		if (!stored) { return stored.error_value(); }
		// no unwinding assert here: a conversion that threw leaves a placeholder in a loop variable that dies with the throw
		script_value v = std::move(stored.value());
		v.set_type_info(declared);
		return v;
	}

	// A map's entry for a loop variable declared a type: a pair is the variable, any other type takes the pair as an element
	inline checked_result<script_value> range_for_bind_entry(script_value pair, const type_info_ptr& declared, bool by_ref, std::string_view name, engine* eng, bool by_const) {
		if (!range_for_declared(declared.get()) || reference_binding_admits(declared.get(), pair, eng)) { return pair; }
		return range_for_bind(std::move(pair), declared, by_ref, name, eng, by_const);
	}

	// range_for_bind's by-reference form over an element known to hold exactly the declared type: the same declared reference, the
	// element unread (an inline array's elements are instances of exactly its class)
	JAI_FORCEINLINE void range_for_declare(script_value& element, const type_info_ptr& declared, engine* eng) {   // out of line it costs every declared step a call
		if (element.is_reference() && ref_declared_type(element)) { element.set_type_info(type_info_ptr{}); }
		ref_declare(element, declared.get(), eng);
	}

	// Value and shared_ptr forms with a CLASS target: null passes tagged into the shared_ptr form alone; an admitted object is
	// tagged - the value form copies like a typed declaration (existing storage clones, a handle
	// deep-copies into a value, a temporary moves), the shared_ptr form shares a handle's instance and takes a value as a handle does.
	inline constexpr std::string_view cast_enum_value_text = "Cannot cast {0} to '{1}': not one of its values";

	// cast<E>(n): the int n as E's value; an int no value of E has raises, anything but an int is the cast's own error
	inline checked_result<script_value> cast_enum_value(script_value seen, const cast_expr& c, engine* eng, string_symbolizer* sym) {
		if (seen.raw_storage_index() != script_value::TYPEID_INT) { return cast_error(seen, c, sym); }
		if (!c.target->enum_holds(seen.unchecked_as_int())) {
			if (sym->frozen()) { return cast_error(seen, c, sym); }
			return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), cast_enum_value_text,
			                                    sym->intern(std::to_string(seen.unchecked_as_int())), c.target->id);
		}
		script_value out(seen.unchecked_as_int(), eng);
		out.set_type_info(c.target->enum_value_type);
		return out;
	}

	// cast<T>(v) of a class value T where v is no T nor derived from one: T's one-parameter constructor makes one, an explicit one
	// included, as C++'s static_cast<T>(v) direct-initializes (both backends: the typed slot's row under an explicit request)
	inline bool cast_constructs(const script_value& seen, const cast_expr& c, engine* eng) {
		if (c.dynamic || c.target->is_enum || c.target->base_type != script_value_type::jai_object_type || seen.is_null()) { return false; }
		return !cast_class_admits(seen, *c.target, eng);
	}

	inline checked_result<script_value> cast_class_value(script_value seen, const cast_expr& c, bool lvalue_source,
	                                                     engine* eng, string_symbolizer* sym) {
		if (c.target->is_enum) { return cast_enum_value(std::move(seen), c, eng, sym); }
		if (c.dynamic) { return cast_dynamic_handle(std::move(seen), c, eng); }   // the reference form never comes here
		if (seen.is_null()) {
			if (c.target->base_type != script_value_type::jai_shared_ptr_type) { return cast_error(seen, c, sym); }   // a class value is never null
			script_value out(std::monostate{}, eng);
			out.set_type_info(c.target);
			return out;
		}
		if (!cast_class_admits(seen, *c.target, eng)) {
			return cast_error(seen, c, sym);
		}
		if (c.target->base_type != script_value_type::jai_shared_ptr_type) {
			const type_info_ptr tag = seen.get_type_info();
			if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) {
				script_value copy = seen.clone();
				seen = std::move(copy);
			} else if (lvalue_source) {
				script_value copy = clone_for_assignment(seen);
				seen = std::move(copy);
			}
		} else if (!c.truth_read) {
			value_into_handle(seen);
		}
		seen.set_type_info(c.target);
		return seen;
	}

	// Char rules exist in the cast alone (`char c = 65` stays a type mismatch): a char casts
	// to int/float as its promoted code point (0..255) and to string as one text unit; an
	// int casts to char when it lies in 0..255, a string when it is exactly one character.
	inline bool cast_char_rule_applies(const script_value& seen, const type_info& target) {
		const script_value_type src = seen.type();
		const script_value_type dst = target.base_type;
		if (src == script_value_type::jai_char_type) {
			return dst == script_value_type::jai_int_type || dst == script_value_type::jai_float_type ||
			       dst == script_value_type::jai_string_type;
		}
		return dst == script_value_type::jai_char_type &&
		       (src == script_value_type::jai_int_type || src == script_value_type::jai_string_type);
	}

	inline checked_result<script_value> cast_char_value(const script_value& seen, const cast_expr& c, engine* eng,
	                                                    string_symbolizer* sym) {
		const script_value_type dst = c.target->base_type;
		if (seen.type() == script_value_type::jai_char_type) {
			const script_char ch = seen.unchecked_as_char();
			if (dst == script_value_type::jai_string_type) {
				return script_value(script_string(1, ch), eng);
			}
			const script_int code = static_cast<script_int>(static_cast<unsigned char>(ch));
			if (dst == script_value_type::jai_float_type) {
				return script_value(static_cast<script_float>(code), eng);
			}
			return script_value(code, eng);
		}
		if (seen.type() == script_value_type::jai_int_type) {
			const script_int code = seen.unchecked_as_int();
			if (code < 0 || code > 255) {
				return cast_error(seen, c, sym);
			}
			return script_value(static_cast<script_char>(static_cast<unsigned char>(code)), eng);
		}
		const script_string& text = seen.unchecked_as_string();
		if (text.size() != 1) {
			return cast_error(seen, c, sym);
		}
		return script_value(static_cast<script_char>(text[0]), eng);
	}

	// cast<int>(float) truncates toward zero (no int slot takes a float); out of range raises the checked kernel's text
	// cast<math::ivecN>(vecN) truncates each component the same way
	// cast<int>(w) of a weak_ptr reads the object it locks, as cast<int>(p) of a shared_ptr does; an empty or expired one is null
	inline bool cast_reads_through_weak(const script_value& seen, const type_info& target) {
		return target.base_type == script_value_type::jai_int_type && seen.deref().raw_storage_index() == script_value::TYPEID_WEAK_PTR;
	}

	inline bool cast_truncation_applies(const script_value& seen, const type_info& target) {
		if (seen.raw_storage_index() == script_value::TYPEID_FLOAT) { return target.base_type == script_value_type::jai_int_type; }
		return math::is_kind(seen.raw_storage_index()) && math::narrows(math::kind_of(seen), target.base_type);
	}
	inline checked_result<script_value> cast_truncated(const script_value& seen, const type_info& target, engine* eng) {
		if (seen.raw_storage_index() != script_value::TYPEID_FLOAT) { return math::convert(seen, target.base_type, eng); }
		auto result = checked_float_to_integer(seen.unchecked_as_float());
		if (!result) { return result.error_value(); }
		return script_value(result.value(), eng);
	}

	// cast<int>, cast<float> or cast<bool> of an int, a float or a bool over payload bits (a bool's are 0 or 1): the cast's rows for those pairs
	// (cast_truncated for a float into an int, the typed-slot table's for the rest: a bool as 0 or 1, an int widened, truthiness for a bool).
	// false: a float no int holds, which the general cast raises
	JAI_FORCEINLINE bool cast_scalar_bits(size_t from, int64_t bits, size_t to, int64_t& out) noexcept {
		if (from == to) { out = bits; return true; }
		if (to == script_value::TYPEID_INT) {
			if (from == script_value::TYPEID_BOOL) { out = bits; return true; }
			const script_float x = std::bit_cast<script_float>(bits);
			if (!float_fits_script_int(x)) { return false; }
			out = static_cast<int64_t>(static_cast<script_int>(x));
			return true;
		}
		if (to == script_value::TYPEID_FLOAT) { out = std::bit_cast<int64_t>(static_cast<script_float>(static_cast<script_int>(bits))); return true; }
		out = from == script_value::TYPEID_INT ? (bits != 0 ? 1 : 0) : (std::bit_cast<script_float>(bits) != 0.0 ? 1 : 0);
		return true;
	}

	// cast<string>(e) and cast<utf8_string>(e) are the explicit stringify: e's display text, as to_string(e) gives it (a string slot
	// takes only text, or an object's own to_string()); text itself converts through the table
	inline bool cast_text_rule_applies(const script_value& seen, const type_info& target) {
		const script_value_type src = seen.type();
		return (target.base_type == script_value_type::jai_string_type || target.base_type == script_value_type::jai_utf8_string_type) &&
		       src != script_value_type::jai_string_type && src != script_value_type::jai_utf8_string_type;
	}

	// a to_string() that throws leaves its throw in flight and the text empty: the caller checks its unwinding
	inline checked_result<script_value> cast_text_value(const script_value& seen, const type_info& target, engine* eng) {
		auto text = eng->text_of(seen);
		if (!text) { return text.error_value(); }
		return target.base_type == script_value_type::jai_string_type ? script_value(std::move(text.value()), eng)
		                                                              : script_value::make_utf8(std::move(text.value()), eng);
	}

	// Reference form: `ref` is the bound reference (or a pinned temporary); the verdict is on
	// its referent. Class targets take the derivation rule, every other target requires the
	// referent's base type (a reference never converts). The reference itself is the result -
	// its bind-time store constraint stays untouched.
	inline checked_result<script_value> cast_reference(script_value ref, const cast_expr& c, engine* eng,
	                                                   string_symbolizer* sym) {
		const script_value& seen = ref.deref();
		if (seen.is_null()) {
			return cast_error(seen, c, sym);
		}
		const bool ok = reference_binding_admits(c.target.get(), seen, eng);   // the one admission kernel of every binding form
		if (!ok) {
			return cast_error(seen, c, sym);
		}
		// a handle's referent is the object it holds (C++ *h): a store copy-assigns that object, which every alias sees,
		// where a store through the handle's own variable would rebind it
		if (c.target->base_type == script_value_type::jai_object_type && seen.raw_storage_index() == script_value::TYPEID_OBJECT) {
			const type_info* tag = seen.type_info_raw();
			if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) {
				script_value object = seen;
				object.set_type_info(c.target);
				return script_value::make_cell_reference(std::move(object), eng);
			}
		}
		return ref;
	}

	// cast<T&>(e) where e came by value names storage: an object something else holds. A member or an element read by value (a getter, a character)
	// is a copy of what it names
	inline bool cast_names_storage(const cast_expr& c, const script_value& value) {
		const size_t kind = value.raw_storage_index();
		const auto* object = kind == script_value::TYPEID_OBJECT ? value.unchecked_object_handle().get() : nullptr;
		return object ? value.is_shared_ptr_type() || !object->is_instance() || (!read_chain_link(c.operand.get()) && object->object_use_count() > 1)
		              : value.is_null() || kind == script_value::TYPEID_WEAK_PTR || kind == script_value::TYPEID_CPP_BOUND;
	}

	// cast<T&>(e) = v and cast<T&>(e).x = v where e came by value (chain_cast): the store dies with it, unless e named storage (both backends)
	JAI_NOINLINE inline checked_result<void> cast_store_guard(const assignment_expr& store, const cast_expr& c, const script_value& value, engine* eng, string_symbolizer* symbols) {
		if (read_chain_link(store.target.get())) { return temporary_part_store_guard(store, value, 1, eng, symbols); }
		if (cast_names_storage(c, value)) { return {}; }
		return checked_result<void>(make_error_code(runtime_error_code::invalid_assignment_target), "{0}", symbols->intern(non_lvalue_target_text(&c)));
	}

	// A temporary bound by cast<T&>: the reference holder owns it
	inline script_value cast_pin_temporary(script_value value, engine* eng) {
		if (value.is_reference()) {
			return value;
		}
		return script_value::make_cell_reference(std::move(value), eng);
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_CAST_KERNEL_HPP__
