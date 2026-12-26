#pragma once

// A container's element as a subscript, a store and a range-for take it: the one body both backends run (the vm's exec_index,
// its element stores and exec_iter_next; the interpreter's subscript, its stores and run_range_for_stmt). The library's own
// translation units include it; hosts never do.
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/map_entry_binding.hpp>
#include <jaiscript/detail/uniquely_held.hpp>

namespace jai::detail {

	// A declared array<T>& or map<K, V>& reference over an UNTYPED container (what script_value::deref_elements hands back): its declared
	// container, whose element type (a map's value type) each element read through the reference is held to and each reference to an
	// element carries to the stores through it
	JAI_FORCEINLINE const type_info& untyped_referent_declared(const script_value& a_reference) noexcept { return *a_reference.type_info_raw()->declared_referent; }
	JAI_FORCEINLINE type_info_ptr declared_element_type(const type_info& a_declared) {
		return a_declared.base_type == script_value_type::jai_array_type ? a_declared.element_type() : a_declared.value_type();
	}
	// An element read through such a reference: one that is not the declared element type raises, naming both
	// ("Reference to an 'array<int>' now names an array holding a 'float'"; value.cpp)
	void hold_declared_element(const type_info& a_declared, const script_value& a_element, engine* a_engine);
	// A map entry read through such a reference: its key held to the declared key type ("... now names a map keyed by an 'int'"), then
	// its value; a whole-container operation holds every element (a map's every entry) first (value.cpp)
	void hold_declared_entry(const type_info& a_declared, const script_value& a_key, const script_value& a_value, engine* a_engine);
	void hold_declared_container(const type_info& a_declared, const script_value& a_container, engine* a_engine);
	// A map method that finds one entry by its key (get, has, contains, remove, erase) through such a reference: the entry its key finds
	// held, once the call's arguments are known (the receiver is stamped the declared type, so the method admits the key as the declared
	// typed map's methods do); hold_untyped_map_call answers whether the key found one
	inline bool untyped_map_entry_method(const type_info& a_declared, std::string_view a_method) noexcept {
		return a_declared.base_type == script_value_type::jai_map_type &&
		       (a_method == "get" || a_method == "has" || a_method == "contains" || a_method == "remove" || a_method == "erase");
	}
	bool hold_untyped_map_call(const type_info& a_declared, const script_value& a_map, const std::vector<script_value>& a_args, engine* a_engine);
	// An array's element method, whose reference to the element comes back with the declared element type
	inline bool untyped_element_method(std::string_view a_method) noexcept {
		return a_method == "front" || a_method == "first" || a_method == "back" || a_method == "last";
	}
	// A method that calls back per element: its untyped instantiation (builtin_method_registries::untyped_array_callbacks) declares each
	// reference its callback takes the element type, so each read through it holds the element, as a range-for's auto& does
	inline bool untyped_callback_method(const type_info& a_declared, std::string_view a_method) noexcept {
		if (a_declared.base_type == script_value_type::jai_map_type) { return a_method == "remove_if" || a_method == "filter"; }
		return a_method == "for_each" || a_method == "map" || a_method == "filter" || a_method == "reduce" || a_method == "find" || a_method == "find_index" ||
		       a_method == "some" || a_method == "every" || a_method == "remove_if" || a_method == "sort";
	}
	// A method whose call through such a reference is bound with the declared type (bind_untyped_referent_method): a map method that finds
	// one entry, an array's element method, whose reference to an element the call returns is declared the element type (each read through
	// it holds the element again, as a subscript's does), and a method that calls back per element
	inline bool untyped_bound_method(const type_info& a_declared, std::string_view a_method) noexcept {
		if (untyped_callback_method(a_declared, a_method)) { return true; }
		if (a_declared.base_type == script_value_type::jai_map_type) { return untyped_map_entry_method(a_declared, a_method); }
		return untyped_element_method(a_method);
	}
	// (a_untyped: the method's untyped callback instantiation, or null)
	script_value bind_untyped_referent_method(const type_info& a_declared, std::string_view a_method, const builtin_method_context& a_context, script_value a_receiver,
	                                          const builtin_method& a_fn, builtin_method_fn a_untyped, engine* a_engine);
	// Whether a backend's registry of one container kind's builtin methods names a method
	inline bool registry_names(const std::unordered_map<uint64_t, builtin_method>& a_methods, const string_symbolizer& a_symbols, std::string_view a_method) {
		const std::optional<uint64_t> id = a_symbols.find(a_method);
		return id && a_methods.count(*id) != 0;
	}
	// The declared type a chain's next level stands in, past an element of such a reference: the element type when it is a container
	inline const type_info* untyped_chain_next(const type_info& a_declared) {
		const type_info* element = declared_element_type(a_declared).get();
		return element && (element->base_type == script_value_type::jai_array_type || element->base_type == script_value_type::jai_map_type) ? element : nullptr;
	}
	// A reference to an element read through such a reference: declared the element type, so each read through it holds the element again
	// (a container element is then itself such a reference over its own untyped container)
	inline void declare_untyped_element_reference(script_value& a_reference, const type_info_ptr& a_element, engine* a_engine) {
		type_info* element = a_element.get();
		if (!element || element->base_type == script_value_type::jai_any_type || element->base_type == script_value_type::jai_null_type || !a_reference.is_reference()) { return; }
		type_info* twin = element->cached_declared_reference_type;
		a_reference.set_type_info(type_info_ptr{twin ? twin : engine_access::get_type_info_declared_reference(*a_engine, element)});
	}

	// The array's element at an index the caller checked: a reference (an lvalue-shaped base outside a transient read) whose stores the
	// array's declared element type holds, or a copy of the element (a typed buffer's materialized)
	// (a_declared: an untyped array under a declared reference; the element is read unless an assignment replaces it, a_store)
	template <class Push>
	JAI_FORCEINLINE void array_subscript_element(script_value& a_array, const script_array* a_node, script_int a_index, bool a_reference, engine* a_engine, Push&& a_push,
	                                             const type_info* a_declared = nullptr, bool a_store = false) {
		if (a_declared && !a_store) { hold_declared_element(*a_declared, a_node->get(static_cast<size_t>(a_index), a_engine), a_engine); }
		if (a_reference) {
			if (a_declared) [[unlikely]] {
				type_info_ptr element_type = declared_element_type(*a_declared);
				script_value element = script_value::make_element_reference(a_array.get_array_storage(), static_cast<size_t>(a_index), a_engine, element_type);
				declare_untyped_element_reference(element, element_type, a_engine);
				a_push(std::move(element));
				return;
			}
			auto array_type_info = a_array.get_type_info();
			type_info_ptr element_type = array_type_info ? array_type_info->element_type() : nullptr;
			a_push(script_value::make_element_reference(a_array.get_array_storage(), static_cast<size_t>(a_index), a_engine, element_type));
		} else if (a_node->is_typed()) {
			a_push(a_node->get(static_cast<size_t>(a_index), a_engine));   // raw buffer read
		} else {
			a_push(a_node->values()[a_index]);
		}
	}

	// The map's entry for a subscript's key: an assignment's target (a_store) makes the entry it lacks, an lvalue-shaped read outside a
	// transient one (a_reference) references it, any other read copies it. A store target's key is held to the declared key type before
	// the entry is made (keys never coerce numerically), and a new entry grows the map's charge; a read raises on a miss, and a key type
	// that may refuse the key asks it on a hit (Refused raises and answers true). Push takes the result, Raise turns an error into the
	// backend's failure, and the backend's success is Result{}
	// (a_declared: an untyped map under a declared reference, whose value type the entry read is held to and the entry's reference carries)
	template <class Result, class Push, class Raise, class Refused>
	JAI_FORCEINLINE Result map_subscript_entry(script_value& a_map_value, const script_value& a_key, bool a_store, bool a_reference, bool a_key_plain,
	                                           string_symbolizer* a_symbols, execution_limits& a_limits, engine* a_engine,
	                                           Push&& a_push, Raise&& a_raise, Refused&& a_refused, const type_info* a_declared = nullptr) {
		auto& map = const_cast<script_map&>(a_map_value.as_map());
		if (a_declared) [[unlikely]] {   // the key held to the declared key type before the lookup, as a typed map's own key type holds it
			if (const type_info_ptr key_type = a_declared->key_type(); key_type && key_type->base_type != script_value_type::jai_any_type &&
			    map_key_off_kind(a_key.deref(), *key_type) && !map_key_admits(a_key.deref(), *key_type, a_engine)) {
				return a_raise(element_type_error(a_symbols, runtime_error_code::map_key_type_mismatch, "Cannot use '{0}' as a key of type '{1}'", a_key.deref(), key_type));
			}
		}
		if (a_store) {
			script_value converted(std::monostate{}, a_engine);
			const script_value* key = &a_key;
			if (auto map_tag = a_declared ? type_info_ptr{const_cast<type_info*>(a_declared)} : a_map_value.get_type_info()) {
				if (type_info_ptr key_type = map_tag->key_type();
				    key_type && key_type->base_type != script_value_type::jai_any_type && map_key_off_kind(a_key.deref(), *key_type)) {
					if (!map_key_admits(a_key.deref(), *key_type, a_engine)) {
						return a_raise(element_type_error(a_symbols, runtime_error_code::map_key_type_mismatch, "Cannot use '{0}' as a key of type '{1}'", a_key.deref(), key_type));
					}
					auto converted_key = map_key_in_type(a_key.deref(), *key_type, a_engine);
					if (!converted_key) [[unlikely]] { return a_raise(converted_key.error_value()); }
					converted = std::move(converted_key.value());
					key = &converted;
				}
			}
			const size_t prior_map_size = map.size();
			script_value& value_ref = map.stored_entry(*key).second;
			// engine::memory_cap: a new entry grows the map's charge (raised at the next back-edge)
			const bool made = map.size() != prior_map_size;
			if (made && a_limits.memory_armed()) [[unlikely]] { memory_charge_map(a_limits, map, map.size()); }
			auto map_type_info = a_map_value.get_type_info();
			type_info_ptr value_type = a_declared ? declared_element_type(*a_declared) : map_type_info ? map_type_info->value_type() : nullptr;
			// map-entry mode: pins the map and re-resolves by key (temporaries and erase safe)
			script_value entry = script_value::make_map_entry_reference(a_map_value.get_map_storage(), *key, &value_ref, a_engine, value_type);
			if (a_declared) [[unlikely]] { declare_untyped_element_reference(entry, value_type, a_engine); }
			if (made) { entry.get_reference_holder()->entry_made = true; }
			a_push(std::move(entry));
			return Result{};
		}
		if (a_reference) {
			// a reference to the existing entry, never an insert
			const script_map::value_type* hit = map.lookup(a_key);
			if (!hit) { return a_raise(map_key_missing_error(a_symbols, a_map_value.type_info_raw(), a_key)); }
			const type_info* map_tag = a_map_value.type_info_raw();
			type_info_ptr value_type = map_tag ? map_tag->map_plain_value_type : nullptr;
			if (map_tag && !value_type) [[unlikely]] {   // a declared key type that may refuse a key: the hit asks it
				if (map_hit_asks_key(hit->first, a_key) && a_refused(map_tag, a_key)) { return a_raise(); }
				value_type = map_tag->value_type();
			}
			script_value& value_ref = const_cast<script_value&>(hit->second);
			if (a_declared) [[unlikely]] {
				hold_declared_entry(*a_declared, hit->first, hit->second, a_engine);
				value_type = declared_element_type(*a_declared);
				script_value entry = script_value::make_map_entry_reference(a_map_value.get_map_storage(), a_key, &value_ref, a_engine, value_type);
				declare_untyped_element_reference(entry, value_type, a_engine);
				a_push(std::move(entry));
				return Result{};
			}
			a_push(script_value::make_map_entry_reference(a_map_value.get_map_storage(), a_key, &value_ref, a_engine, value_type));
			return Result{};
		}
		if (const script_map::value_type* hit = map.lookup(a_key)) {
			if (!a_key_plain && map_hit_asks_key(hit->first, a_key) && a_refused(a_map_value.type_info_raw(), a_key)) [[unlikely]] { return a_raise(); }
			if (a_declared) { hold_declared_entry(*a_declared, hit->first, hit->second, a_engine); }
			script_value val = hit->second;
			a_push(std::move(val));
			return Result{};
		}
		return a_raise(map_key_missing_error(a_symbols, a_map_value.type_info_raw(), a_key));
	}

	// A subscript whose base is a declared container reference over an untyped container (deref_elements handed back the reference): the
	// container's subscript, with each element read held to the declared element type and the reference to an element or an entry carrying
	// it (a_store: an assignment's target, whose old element is replaced unread). The index's texts are the array subscript's own
	template <class Result, class Push, class Raise, class Refused>
	Result untyped_referent_subscript(const script_value& a_reference, const script_value& a_key, bool a_store, bool a_reference_use,
	                                  string_symbolizer* a_symbols, execution_limits& a_limits, engine* a_engine, Push&& a_push, Raise&& a_raise, Refused&& a_refused) {
		const type_info& declared = untyped_referent_declared(a_reference);
		script_value& container = const_cast<script_value&>(a_reference.deref());
		if (container.raw_storage_index() == script_value::TYPEID_MAP) {
			return map_subscript_entry<Result>(container, a_key, a_store, a_reference_use, false, a_symbols, a_limits, a_engine, a_push, a_raise, a_refused, &declared);
		}
		if (!a_key.is_int()) { return a_raise(error_propagator{make_error_code(runtime_error_code::invalid_index_type), "Array index must be an integer"}); }
		const script_int index = a_key.unchecked_as_int();
		const size_t size = container.unchecked_array_node()->size();
		if (index < 0 || index >= static_cast<script_int>(size)) {
			return a_raise(index_out_of_bounds_error(a_symbols, array_index_out_of_bounds_text, array_index_out_of_bounds_slotless, index, size));
		}
		array_subscript_element(container, container.unchecked_array_node(), index, a_reference_use, a_engine, a_push, &declared, a_store);
		return Result{};
	}

	// A store through map_subscript_entry's reference that failed, its value refused or its copy thrown out of: the entry made for it leaves again,
	// unless script the store ran has removed it
	template <class Holder>
	JAI_NOINLINE void take_back_made_entry(Holder& a_target) {
		script_map& map = *a_target.container_map;
		const script_value* const made = a_target.resolve_target();
		if (!made) { return; }
		if (map.live_entry_refs) { script_value::remove_map_views(map, a_target.cell()); }   // the value's copy constructor may have bound one
		map.erase_at(made);
	}
	// ... which it does wherever the store ends before done() says it kept the entry
	template <class Holder>
	struct made_entry_scope {
		Holder* made;
		explicit made_entry_scope(Holder& a_target) : made(a_target.entry_made ? &a_target : nullptr) {}
		made_entry_scope(const made_entry_scope&) = delete;
		made_entry_scope& operator=(const made_entry_scope&) = delete;
		~made_entry_scope() { if (made) [[unlikely]] { take_back_made_entry(*made); } }
		void done(const engine& a_engine) { if (made && !engine_access::backend_unwinding(a_engine)) { made = nullptr; } }
	};

	// A number, a string or null: copying it or letting it go runs no script, and nor does a store of one over another whatever the slot's type
	JAI_FORCEINLINE bool plain_element(const script_value& a_value) noexcept { return a_value.trivially_copies() || a_value.raw_storage_index() == script_value::TYPEID_STRING; }
	JAI_FORCEINLINE bool plain_element_store(const script_value& a_current, const script_value& a_value) noexcept { return plain_element(a_current) && plain_element(a_value); }
	// Any other store over a_current runs script where a class either value holds declares an operator=, a copy constructor or a destructor, so it
	// may move or remove the element itself (store_element_following). A handle only shared runs none, and what it replaces ends behind the write:
	// that counts where the expression's value is read afterwards
	inline bool element_store_runs_script(const script_value& a_current, const script_value& a_value, const type_info* a_element_type, bool a_result_needed, engine& a_engine) {
		const script_value& value = a_value.deref();
		const bool shares = value.is_shared_ptr_type() && !names_class(a_element_type);
		return (!shares && store_runs_script(value, a_engine)) || ((!shares || a_result_needed) && store_runs_script(a_current, a_engine));
	}

	// What a store that replaces the element puts there, into a_stored: a declared element type converts the value or refuses it, an untyped
	// element takes the value's copy (a handle shares, a temporary moves in). False: the store's error is in a_error
	JAI_FORCEINLINE bool element_store_value(script_value& a_stored, script_value& a_value, const type_info_ptr& a_element_type,
	                                         string_symbolizer* a_symbols, engine* a_engine, error_propagator& a_error) {
		if (!a_element_type) {
			a_stored = take_for_assignment(a_value);
			return true;
		}
		if (!container_element_compatible(a_value, a_element_type, a_engine)) {
			a_error = element_type_error(a_symbols, runtime_error_code::array_element_type_mismatch, "Cannot assign '{0}' to element of type '{1}'", a_value, a_element_type);
			return false;
		}
		auto converted_result = convert_container_element_taking(a_engine, a_value, a_element_type);
		if (!converted_result) { a_error = converted_result.error_value(); return false; }
		script_value converted = std::move(converted_result.value());
		a_stored = std::move(converted);
		return true;
	}

	// A store that runs no script into the element a_target is (a reference's resolved cell, a typed element's scratch, an array's cell): a class
	// element keeps its object (the copy assignment), any other is replaced
	JAI_FORCEINLINE bool store_container_element(script_value& a_target, script_value& a_value, const type_info_ptr& a_element_type,
	                                             string_symbolizer* a_symbols, engine* a_engine, error_propagator& a_error) {
		if (const auto in_place = element_copy_assign(a_target, a_value, a_element_type, a_engine)) {
			if (!*in_place) { a_error = in_place->error_value(); }
			return static_cast<bool>(*in_place);
		}
		return element_store_value(a_target, a_value, a_element_type, a_symbols, a_engine, a_error);
	}

	// The cell a subscript target's reference names now (a typed element's is the holder's scratch), null where the element or entry is gone
	template <class Holder>
	JAI_FORCEINLINE script_value* element_cell(Holder& a_target, engine* a_engine) {
		if (!a_target.typed_element()) { return a_target.resolve_target(); }
		return a_target.container_index < a_target.container->size() ? const_cast<script_value*>(&a_target.materialize_typed_element(a_engine)) : nullptr;
	}
	template <class Holder>
	JAI_FORCEINLINE void put_element(Holder& a_target, script_value* a_cell, script_value a_value) {
		if (a_target.typed_element()) { a_target.container->set(a_target.container_index, std::move(a_value)); }
		else { *a_cell = std::move(a_value); }
	}
	// a_object, held apart from its element or entry, was assigned into: one that changed its class (a_tag: what it was) changed the tag its cell keeps,
	// where that still holds it
	template <class Holder>
	inline void keep_element_object(Holder& a_target, script_value&& a_object, const type_info* a_tag, engine* a_engine) {
		if (a_object.type_info_raw() == a_tag || a_object.raw_storage_index() != script_value::TYPEID_OBJECT) { return; }
		script_value* const cell = element_cell(a_target, a_engine);
		if (cell && ((a_target.container && a_target.container->is_inline()) || (cell->raw_storage_index() == script_value::TYPEID_OBJECT &&
		                                                                         cell->unchecked_object_handle().get() == a_object.unchecked_object_handle().get()))) {
			put_element(a_target, cell, std::move(a_object));
		}
	}

	// The constraint a by-reference loop's element references carry: the container's declared element type (var and untyped containers none)
	inline type_info_ptr range_element_constraint(const script_value& a_container) {
		if (auto tag = a_container.get_type_info(); tag && tag->base_type == script_value_type::jai_array_type) {
			type_info_ptr et = tag->element_type();
			if (et && et->base_type != script_value_type::jai_any_type && et->base_type != script_value_type::jai_null_type) { return et; }
		}
		return nullptr;
	}

	// A by-reference loop's element: the reallocation-safe container and index reference (never a raw element pointer), carrying the
	// container's declared element type, bound as the loop's view
	JAI_FORCEINLINE script_value range_element_reference(const strong_ptr<script_array>& a_table, size_t a_index, const type_info_ptr& a_constraint, engine* a_engine) {
		script_value result = script_value::make_element_reference(a_table, a_index, a_engine, a_constraint);
		script_value::bind_view(result);
		return result;
	}

	// A by-value loop's element: its copy (an inline array's made from its cells; object slots deep-copy like boxed elements; a typed
	// variable's to_X() reads the element itself), a shared_ptr element shared
	JAI_FORCEINLINE script_value range_element_copy(script_array& a_table, size_t a_index, const type_info* a_declared, engine* a_engine) {
		if (a_table.kind() == script_array::kind_t::obj) {
			if (a_table.is_inline() && (!a_declared || a_declared == a_table.inline_tag())) { return a_table.inline_copy_out(a_index, a_engine); }
			return copy_unless_converted(a_table.get(a_index, a_engine), a_declared);
		}
		if (a_table.is_typed()) { return a_table.get(a_index, a_engine); }   // raw buffer read
		return copy_unless_converted(a_table.values()[a_index], a_declared);
	}

	// A range-for step over an untyped array under a declared reference: the element held to the declared element type, then the loop's
	// reference (carrying the declared element type to its stores) or copy
	JAI_FORCEINLINE script_value untyped_range_element(const type_info& a_declared, const strong_ptr<script_array>& a_table, size_t a_index, bool a_reference,
	                                                   const type_info* a_loop_type, engine* a_engine) {
		hold_declared_element(a_declared, a_table->get(a_index, a_engine), a_engine);
		if (!a_reference) { return range_element_copy(*a_table, a_index, a_loop_type, a_engine); }
		const type_info_ptr element_type = declared_element_type(a_declared);
		script_value element = range_element_reference(a_table, a_index, element_type, a_engine);
		declare_untyped_element_reference(element, element_type, a_engine);
		return element;
	}

	// A structured binding's element in a range-for over an untyped array under a declared reference (the element held to the declared
	// element type): the pair its names read their halves from, as map_entry_half's array arm gives them (by reference the element's place,
	// declared its element type, so each read through the name holds it as x[1] through the loop variable does, past the end the index
	// error; by value a copy, null past the end). An element whose declared type is not an array stays as it is. A map's binding reads
	// the entry's pair (the loop's step mints it with its value declared), never the entry cursor, whose halves hold nothing
	inline checked_result<script_value> untyped_element_pair(script_value a_element, const type_info& a_declared, bool a_reference, engine* a_engine) {
		const type_info_ptr element_type = declared_element_type(a_declared);
		script_value& inner = a_element.deref();
		if (inner.raw_storage_index() != script_value::TYPEID_ARRAY || !element_type || element_type->base_type != script_value_type::jai_array_type) { return a_element; }
		const type_info_ptr half_type = element_type->element_type();
		const strong_ptr<script_array>& node = inner.get_array_storage();
		script_value halves[2] = {script_value(std::monostate{}, a_engine), script_value(std::monostate{}, a_engine)};
		for (size_t index = 0; index < 2; ++index) {
			if (!a_reference) {
				if (index < node->size()) { halves[index] = node->get(index, a_engine); }
				continue;
			}
			if (index >= node->size()) {
				return index_out_of_bounds_error(engine_access::get_symbolizer(*a_engine), array_index_out_of_bounds_text, array_index_out_of_bounds_slotless,
				                                 static_cast<script_int>(index), node->size());
			}
			halves[index] = script_value::make_element_reference(node, index, a_engine, half_type);
			declare_untyped_element_reference(halves[index], half_type, a_engine);
		}
		const std::shared_ptr<class_definition> pair_class = map_entry_pair_class(*a_engine);
		if (!pair_class) { return map_entry_pair_missing().error_value(); }
		return mint_map_entry_pair(pair_class, std::move(halves[0]), std::move(halves[1]), a_engine);
	}

	// A method's receiver through a declared container reference over an untyped container. A method that stores elements takes the
	// container stamped with the declared type (its element checks then hold what it stores, with the typed container's texts); an element
	// operation holds the element it touches (back, last and pop the last, front and first the first, whose reference comes back with the
	// declared element type; a map's get, has, contains, remove and erase the entry their key finds, which the bound call holds with the
	// arguments: bind_untyped_referent_method); one that touches no element's value (size, empty, clear, reserve, an array's erase and
	// remove, slice in place, reverse) holds nothing, nor does a name the container has no method for (a_builtin asked before the hold),
	// whose lookup raises its own text; every other method is a whole-container operation and holds every element (a map's every key and
	// value) first
	template <class Builtin>
	inline script_value untyped_referent_receiver(const script_value& a_reference, std::string_view a_method, engine* a_engine, Builtin&& a_builtin) {
		script_value result(a_reference.deref());
		const type_info& declared = untyped_referent_declared(a_reference);
		if (a_method == "size" || a_method == "length" || a_method == "empty" || a_method == "clear") { return result; }
		if (declared.base_type == script_value_type::jai_map_type) {
			if (a_method == "merge" || untyped_map_entry_method(declared, a_method)) { result.set_type_info(type_info_ptr{const_cast<type_info*>(&declared)}); }
			else if (a_builtin()) { hold_declared_container(declared, result, a_engine); }
			return result;
		}
		if (a_method == "push" || a_method == "insert" || a_method == "resize" || a_method == "fill" || a_method == "assign" || a_method == "append" || a_method == "concat") {
			result.set_type_info(type_info_ptr{const_cast<type_info*>(&declared)});
			return result;
		}
		if (a_method == "reserve" || a_method == "erase" || a_method == "remove" || a_method == "slice" || a_method == "reverse") { return result; }
		const script_array* node = result.unchecked_array_node();
		if (a_method == "pop" || untyped_element_method(a_method)) {
			if (!node->empty()) { hold_declared_element(declared, node->get(a_method == "front" || a_method == "first" ? 0 : node->size() - 1, a_engine), a_engine); }
			if (a_method != "pop") { result.set_type_info(type_info_ptr{const_cast<type_info*>(&declared)}); }
			return result;
		}
		if (a_builtin()) { hold_declared_container(declared, result, a_engine); }
		return result;
	}

}
