#include <jaiscript/stdlib/containers.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/map_entry_binding.hpp>
#include <jaiscript/detail/rollback_rules.hpp>
#include <jaiscript/detail/value_locals.hpp>

namespace jai {
namespace stdlib {

    // The library's pair: a map entry as a range-for's `auto kv` sees it (detail/map_entry_binding.hpp). A copy holds copies of
    // both halves, so the copy of a by-reference entry is a snapshot of its value.
    struct script_pair {
        script_value first;
        script_value second;
        bool key_first = false;   // a map's entry: first is the key, const (detail::library_pair_holds_key)

        explicit script_pair(engine* eng)
            : first(std::monostate{}, eng),
              second(std::monostate{}, eng) {}

        script_pair(const script_value& f, const script_value& s)
            : first(f), second(s) {}

        // a by-reference entry's second half is the reference itself
        script_pair(const script_value& f, script_value&& s)
            : first(f), second(std::move(s)) {}

        // a copy of a map's pair keeps its first const, as C++'s pair<const K, V> does
        script_pair(const script_pair& other)
            : first(clone_for_assignment(other.first)),
              second(clone_for_assignment(other.second)),
              key_first(other.key_first) {}

        script_pair& operator=(const script_pair& other) {
            if (this != &other) {
                script_value f = clone_for_assignment(other.first);
                script_value s = clone_for_assignment(other.second);
                second = std::move(s);
                first = std::move(f);
            }
            return *this;
        }
    };

    namespace {
    script_value* pair_half(void* a_pair, size_t a_index) {
        auto* halves = static_cast<script_pair*>(a_pair);
        return a_index == 0 ? &halves->first : a_index == 1 ? &halves->second : nullptr;
    }
    constexpr class_definition::rollback_rule k_pair_rollback {nullptr, nullptr, &pair_half, nullptr};
    }

    void register_container_types(engine& eng) {
        detail::engine_access::library_names own_names(eng);
        dynamic_binder<script_pair>(eng, "pair")
            .constructor<>()  // Will automatically use engine-aware constructor
            .constructor<script_value, script_value>()
            .property("first", &script_pair::first)
            .property("second", &script_pair::second)
            .build();
        detail::set_rollback_rule(eng, "pair", k_pair_rollback);
    }

} // namespace stdlib
} // namespace jai

namespace jai::detail {

namespace {
// A pair a parallel chunk mints or re-aims is the chunk's own: a store through it lands in a map the chunk owns
void tag_region_pair(class_instance& a_instance, engine* a_engine) {
    if (a_engine && engine_access::parallel_region_active(*a_engine)) [[unlikely]] { a_instance.region_tag(engine_access::parallel_region_serial(*a_engine)); }
}
}

namespace {
stdlib::script_pair* loop_owned_pair(script_value* cell, const class_definition* pair_class) {
    if (!cell || !pair_class || cell->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
    const auto& holder = cell->unchecked_object_handle();
    if (!holder || !holder.unique() || !holder->is_instance() || holder->object_use_count() != 1) { return nullptr; }
    auto* instance = holder->unchecked_instance();
    if (instance->get_class_definition() != pair_class || instance->live_field_refs() != 0) { return nullptr; }
    const script_value* native = instance->native();
    if (!native || native->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
    const auto& native_holder = native->unchecked_object_handle();
    if (!native_holder || !native_holder.unique() || !native_holder->holds_object() || native_holder->object_use_count() != 1) { return nullptr; }
    return static_cast<stdlib::script_pair*>(native_holder->object());
}
}

bool reuse_map_entry_pair(script_value* cell, const class_definition* pair_class, script_value& first, script_value& second) {
    auto* pair = loop_owned_pair(cell, pair_class);
    if (!pair) { return false; }
    pair->second = std::move(second);
    pair->first = std::move(first);
    pair->key_first = true;
    tag_region_pair(*cell->unchecked_object_handle()->unchecked_instance(), pair_class->get_engine());
    return true;
}

bool empty_map_entry_pair(script_value* cell, const class_definition* pair_class) {
    auto* pair = loop_owned_pair(cell, pair_class);
    if (!pair) { return false; }
    if (pass_value_ends(pair->second)) { script_value dying = std::move(pair->second); }
    if (pass_value_ends(pair->first)) { script_value dying = std::move(pair->first); }
    return true;
}

script_value mint_map_entry_pair(const std::shared_ptr<class_definition>& pair_class, script_value&& first, script_value&& second, engine* eng) {
    auto native = std::make_shared<stdlib::script_pair>(first, std::move(second));
    native->key_first = true;
    auto instance = pair_class->create_instance();
    instance->set_native(script_value::make_cpp_object(pair_class->get_name(), pair_class->get_type_id(), native, eng));
    tag_region_pair(*instance, eng);
    return script_value::make_object(pair_class->get_name(), instance, eng);
}

bool script_pair_extract(const void* raw_pair, const script_value*& out_first,
                         const script_value*& out_second, bool& out_key_first) noexcept {
    if (!raw_pair) { return false; }
    const auto* p = static_cast<const stdlib::script_pair*>(raw_pair);
    out_first = &p->first;
    out_second = &p->second;
    out_key_first = p->key_first;
    return true;
}

std::shared_ptr<void> script_pair_create_empty(engine* eng, bool key_first) {
    auto p = std::make_shared<stdlib::script_pair>(eng);
    p->key_first = key_first;
    return p;
}

script_value* script_pair_slot(void* raw_pair, bool is_second) noexcept {
    if (!raw_pair) { return nullptr; }
    auto* p = static_cast<stdlib::script_pair*>(raw_pair);
    return is_second ? &p->second : &p->first;
}

namespace {
const stdlib::script_pair* library_pair(const script_value& object) {
    if (object.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
    const auto& holder = const_cast<script_value&>(object).unchecked_object_handle();
    if (!holder || !holder->is_instance()) { return nullptr; }
    auto* instance = holder->unchecked_instance();
    const class_definition* def = instance->get_class_definition();
    engine* eng = def ? def->get_engine() : nullptr;
    if (!eng || def != map_entry_pair_class(*eng).get()) { return nullptr; }
    const script_value* native = instance->native();
    if (!native || native->raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
    const auto& native_holder = const_cast<script_value*>(native)->unchecked_object_handle();
    if (!native_holder || !native_holder->holds_object()) { return nullptr; }
    return static_cast<const stdlib::script_pair*>(native_holder->object());
}
}

const script_value* library_pair_half(const script_value& object, std::string_view member) {
    const bool first = member == "first";
    if (!first && member != "second") { return nullptr; }
    const stdlib::script_pair* pair = library_pair(object);
    return !pair ? nullptr : first ? &pair->first : &pair->second;
}

bool library_pair_holds_key(const script_value& object) {
    const stdlib::script_pair* pair = library_pair(object);
    return pair && pair->key_first;
}

bool library_pair_key_alias(const script_value& reference) {
    const auto* holder = reference.raw_storage_index() == script_value::TYPEID_REFERENCE ? reference.get_reference_holder() : nullptr;
    if (!holder || !holder->property || !holder->property->receiver || !holder->property->receiver->is_instance()) { return false; }
    const class_definition* def = holder->property->receiver->unchecked_instance()->get_class_definition();
    engine* eng = def ? def->get_engine() : nullptr;
    const std::optional<uint64_t> first = eng ? engine_access::get_symbolizer(*eng)->find("first") : std::nullopt;
    if (!first || holder->property->field_id != *first) { return false; }
    const script_value pair = script_value::make_object(def->get_name(), holder->property->receiver->unchecked_instance()->strong_from_this(), eng);
    return library_pair_holds_key(pair);
}

std::shared_ptr<class_definition> map_entry_pair_class(engine& eng) {
    return engine_access::get_class_definition_by_type(eng, std::type_index(typeid(stdlib::script_pair)));
}

} // namespace jai::detail
