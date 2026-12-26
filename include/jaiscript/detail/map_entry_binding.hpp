#pragma once

// A range-for over a map, for both backends: the structured binding's recognition rule, the cursor its names read their halves
// from, and the pair a plain loop variable holds.

#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <optional>
#include <string>

namespace jai::detail {

    // A structured binding's half (member_expr::entry_half): the key, the value's copy, a reference to the entry, or by reference
    // the first name's half
    inline constexpr uint8_t entry_half_key = 1, entry_half_value = 2, entry_half_reference = 3, entry_half_key_reference = 4;

    // The binding as written, "[k, v]" (two names) or "[a, b, c]" (any other count, the parser's destructuring of the element)
    inline std::string map_entry_binding_spelling(const range_for_stmt& loop) {
        const auto& decls = static_cast<const block_stmt&>(*loop.body).declarations;
        if (decls[0]->get_type() == node_type::destructuring_decl) {
            std::string result = "[";
            for (const auto& [name, id] : static_cast<const destructuring_decl&>(*decls[0]).names) {
                result += (result.size() > 1 ? ", " : "") + std::string(name);
            }
            return result + "]";
        }
        return "[" + std::string(static_cast<const variable_decl&>(*decls[0]).name) + ", " +
               std::string(static_cast<const variable_decl&>(*decls[1]).name) + "]";
    }

    // for (auto [a, b, c] : rows): the parser's shape for a count other than two, the hidden entry# loop variable destructured by
    // the body's first declaration
    inline bool range_for_destructures_element(const range_for_stmt& loop) {
        if (loop.binds_map_entry || loop.variable_name != "entry#" || !loop.body || loop.body->get_type() != node_type::block_stmt) { return false; }
        const auto& decls = static_cast<const block_stmt&>(*loop.body).declarations;
        return !decls.empty() && decls[0] && decls[0]->get_type() == node_type::destructuring_decl;
    }

    // for (auto [k, v] : m): the parser's shape - the hidden entry# loop variable, a body block whose first two declarations
    // read entry#.first and entry#.second - marks the loop and each half's read, and interns the binding's spelling for its
    // run-time text. The parser and the .jaibite reader both run it.
    inline void stamp_map_entry_bindings(range_for_stmt& loop, string_symbolizer* symbols) {
        if (loop.variable_name != "entry#" || !loop.body || loop.body->get_type() != node_type::block_stmt) { return; }
        auto& decls = static_cast<block_stmt&>(*loop.body).declarations;
        if (decls.size() < 2) { return; }
        member_expr* halves[2] = {nullptr, nullptr};
        const char* names[2] = {"first", "second"};
        bool references[2] = {false, false};
        for (size_t i = 0; i < 2; ++i) {
            if (!decls[i] || decls[i]->get_type() != node_type::variable_decl) { return; }
            const auto& decl = static_cast<variable_decl&>(*decls[i]);
            references[i] = decl.type && decl.type->base_type == script_value_type::jai_reference_type;
            const auto& init = decl.initializer;
            if (!init || init->get_type() != node_type::member_expr) { return; }
            auto* m = static_cast<member_expr*>(init.get());
            if (m->is_static || m->member != names[i] || !m->object || m->object->get_type() != node_type::identifier_expr) { return; }
            if (static_cast<const identifier_expr&>(*m->object).name != loop.variable_name) { return; }
            halves[i] = m;
        }
        halves[0]->entry_half = references[0] ? entry_half_key_reference : entry_half_key;
        halves[1]->entry_half = references[1] ? entry_half_reference : entry_half_value;
        loop.binds_map_entry = true;
        if (symbols) { loop.binding_text_id = symbols->intern(map_entry_binding_spelling(loop)); }
    }

    // A structured binding over a container that is not a map decomposes an element that is an array (by position) or has
    // members: an object or a handle
    inline bool map_entry_binding_decomposes(const script_value& element) {
        const script_value& v = element.deref();
        return v.type() == script_value_type::jai_object_type || v.type() == script_value_type::jai_shared_ptr_type ||
               v.type() == script_value_type::jai_array_type;
    }

    // The binding's interned spelling: the stamped one, else interned now (a parse without a symbolizer)
    inline uint64_t map_entry_binding_text(const range_for_stmt& loop, string_symbolizer& symbols) {
        return loop.binding_text_id != UINT64_MAX ? loop.binding_text_id : symbols.intern(map_entry_binding_spelling(loop));
    }

    // An element a structured binding cannot decompose: {0} its type, {1} the binding as written
    JAI_NOINLINE inline error_propagator map_entry_binding_rejection(const script_value& element, uint64_t binding_text, engine* eng) {
        return {make_error_code(runtime_error_code::type_mismatch),
                "Cannot bind {0} to {1}: a structured binding takes a map entry, an array or a value with first and second",
                engine_access::get_symbolizer(*eng)->intern(slot_source_type_name(element.deref(), eng)), binding_text};
    }

    // The structured loop variable over a map holds the iteration's entry as a map-entry reference carrying the map's value
    // type. The holder the variable alone owns is re-aimed at the next entry, the one whose value is at `value` (true); otherwise the
    // caller mints one.
    inline bool reaim_map_entry_cursor(script_value* cell, const strong_ptr<script_map>& map, const script_value& key, const script_value* value,
                                       const type_info_ptr& value_type) {
        auto* holder = cell ? cell->map_entry_cursor_holder() : nullptr;
        if (!holder || holder->container_map.get() != map.get()) { return false; }
        const script_value last = std::exchange(*holder->cell(), key);   // dies at the return: its destructor may run a loop, which moves what the arguments stand in
        const script_map::entry_memo memo = map->memo_at(value);   // the key's memo moves with the key
        holder->map_memo_gen = memo.gen;
        holder->map_memo_entry = memo.e;
        holder->container_element_type = value_type;
        holder->revive_view();
        return true;
    }

    // A by-reference binding's two names, whose slots hold the views their declarations bound to the last entry: where each slot alone holds
    // its view, they are re-aimed at the next entry's key and value (true), ahead of the loop's cursor, which still holds the last key. false:
    // neither moved, the declarations bind them
    inline bool reaim_map_entry_names(script_value* key_name, script_value* item_name, const strong_ptr<script_map>& map, const script_value& key,
                                      const script_value* value, const type_info_ptr& value_type) {
        auto* const view = key_name ? key_name->sole_reference_holder() : nullptr;
        if (!view || !view->key_view || !reaim_map_entry_cursor(item_name, map, key, value, value_type)) { return false; }
        *view->cell() = key;
        return true;
    }

    // An array element's half by position, as auto [a, b] = element; binds it: element 0 or 1, null past the end; by reference a
    // reference to that element, past the end the index error auto& a = element[i]; raises
    JAI_NOINLINE inline checked_result<script_value> array_element_half(const script_value& element, uint8_t half, engine* eng) {
        const strong_ptr<script_array>& node = element.unchecked_get_array_storage();
        const size_t index = half == entry_half_key || half == entry_half_key_reference ? 0 : 1;
        if (half == entry_half_reference || half == entry_half_key_reference) {
            if (index >= node->size()) {
                return index_out_of_bounds_error(engine_access::get_symbolizer(*eng), array_index_out_of_bounds_text,
                                                 array_index_out_of_bounds_slotless, static_cast<script_int>(index), node->size());
            }
            const type_info_ptr array_type = element.get_type_info();
            return script_value::make_element_reference(node, index, eng, array_type ? array_type->element_type() : nullptr);
        }
        if (index >= node->size()) { return script_value(std::monostate{}, eng); }
        return node->get(index, eng);
    }

    // A map's key as a structured binding names it by reference: a cell over the key itself, which a write through it refuses
    // (map keys)
    inline script_value make_key_view(script_value key, engine* eng) {
        script_value view = script_value::make_cell_reference(std::move(key), eng);
        view.get_reference_holder()->key_view = true;
        return view;
    }

    // A half of the entry a cursor names, as the binding's declaration takes it: the key and, by value, the value (the
    // declaration copies them), or by reference a reference to the entry with the map's value type; an array element's half by
    // position. Null when the loop variable holds neither (the container was not a map): the general member read decides.
    inline std::optional<checked_result<script_value>> map_entry_half(const script_value& cell, uint8_t half, engine* eng) {
        const auto* holder = cell.raw_storage_index() == script_value::TYPEID_REFERENCE ? cell.get_reference_holder() : nullptr;
        if (!holder || !holder->has_map_key) {
            const script_value& element = cell.deref();
            if (element.raw_storage_index() == script_value::TYPEID_ARRAY) { return array_element_half(element, half, eng); }
            return std::nullopt;
        }
        const script_value& key = *holder->cell();
        if (half == entry_half_key) { return checked_result<script_value>(key); }
        if (half == entry_half_key_reference) { return checked_result<script_value>(make_key_view(key, eng)); }
        if (half == entry_half_value) { return checked_result<script_value>(cell.deref()); }
        const script_value* const value = holder->map_entry_value();   // the step's own entry: the key is not looked up again
        if (!value) { return checked_result<script_value>(cell.deref()); }   // gone: deref raises the removed-entry text
        return checked_result<script_value>(script_value::make_map_entry_reference(holder->container_map, key, value, eng, holder->container_element_type));
    }

    // The halves of a plain loop variable's pair: by value the key (a string shares its node) and a copy of the value, by
    // reference the key and a reference to the entry with the map's value type
    inline void map_entry_pair_halves(const strong_ptr<script_map>& map, const script_map::value_type& entry, bool by_reference,
                                      const type_info_ptr& value_type, engine* eng, script_value& first, script_value& second) {
        if (by_reference) {
            first = entry.first;
            second = script_value::make_map_entry_reference(map, entry.first, &entry.second, eng, value_type);
        } else {
            first = entry.first.is_string() ? entry.first : entry.first.clone();
            second = clone_for_assignment(entry.second);
        }
    }

    // A plain loop variable's pair: the pair the variable alone owns takes the next entry's halves in place (true) (engine.cpp)
    bool reuse_map_entry_pair(script_value* cell, const class_definition* pair_class, script_value& first, script_value& second);
    // A pass's end: the halves of the pair the variable alone owns die, the value first, and the pair waits for the next entry (true) (engine.cpp)
    bool empty_map_entry_pair(script_value* cell, const class_definition* pair_class);
    // A new pair of the library's class, whatever the name `pair` means where the loop runs (engine.cpp)
    script_value mint_map_entry_pair(const std::shared_ptr<class_definition>& pair_class, script_value&& first, script_value&& second, engine* eng);
    // The library's pair class, or null when the library is not loaded (engine.cpp)
    std::shared_ptr<class_definition> map_entry_pair_class(engine& eng);

    JAI_NOINLINE inline checked_result<void> map_entry_pair_missing() {
        return checked_result<void>(make_error_code(runtime_error_code::stdlib_not_loaded), "'pair' type not registered - make sure stdlib is loaded");
    }

} // namespace jai::detail
