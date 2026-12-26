#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/uniquely_held.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/work_budget.hpp>
#include <jaiscript/detail/member_scope.hpp>
#include <jaiscript/detail/string_element.hpp>
#include <jaiscript/detail/math_values.hpp>
#include <jaiscript/detail/float_text.hpp>
#include <jaiscript/detail/value_text.hpp>
#include <jaiscript/detail/object_borrow.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/element_access.hpp>
#include <jaiscript/detail/copy_rebind.hpp>
#include <jaiscript/detail/arity_diagnostic.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <jaiscript/detail/sandbox_state.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <random>
#include <optional>
#include <thread>
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64)
#include <immintrin.h>
#include <intrin.h>
#endif
#include <numeric>
#include <type_traits>
#ifdef JAISCRIPT_VM_COVERAGE
#include <jaiscript/detail/copy_census.hpp>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#endif

// The library's configuration (strong_ptr.hpp): a host compiled with another one names a symbol this does not define
const int jai::detail::JAI_BUILD_CONFIG = 1;

namespace jai {

[[noreturn]] JAI_NOINLINE void throw_runtime_error(std::string_view message) {
    throw runtime_error(std::string(message));
}

[[noreturn]] JAI_NOINLINE void throw_checked_error(engine* eng, std::string_view message, uint64_t id1, uint64_t id2) {
    if (eng && (id1 || id2)) {
        auto& symbolizer = *detail::engine_access::get_symbolizer(*eng);
        throw runtime_error(format_error_message(message, symbolizer.get_string(id1), symbolizer.get_string(id2)));
    }
    throw runtime_error(format_error_message_numeric(message, id1, id2));
}

namespace detail {

namespace {
    uint64_t draw_random_word() {
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64)   // here the device loads a system library, a millisecond of every program's start
        int features[4]{};
        __cpuid(features, 1);
        unsigned long long word = 0;
        if (((features[2] >> 30) & 1) && _rdrand64_step(&word)) { return word; }
#endif
        std::random_device device;
        return (static_cast<uint64_t>(device()) << 32) ^ device();
    }
    uint64_t draw_process_hash_seed() {
        uint64_t seed = draw_random_word();
        seed ^= static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) * 0x9E3779B97F4A7C15ull;
        return seed ^ reinterpret_cast<uintptr_t>(&seed);
    }
}

extern const uint64_t k_process_hash_seed = draw_process_hash_seed();

namespace {
    constexpr std::string_view k_conversion_targets[] = {
        "int", "float", "bool", "char", "string", "array", "map", "object", "script class instance", "weak_ptr", "function",
        "math::vec2", "math::vec3", "math::vec4", "math::color", "math::ivec2", "math::ivec3"};
    constexpr size_t k_conversion_sources = static_cast<size_t>(script_value_type::jai_color_type) + 1;
    struct conversion_text {
        char bytes[64]{};
        size_t size = 0;
    };
    // Every builtin source spelling against every target, built at compile time: a conversion error of a value with no class name
    // needs no engine to name it
    constexpr auto k_conversion_texts = [] {
        std::array<std::array<conversion_text, std::size(k_conversion_targets)>, k_conversion_sources> result{};
        for (size_t source = 0; source < k_conversion_sources; ++source) {
            for (size_t target = 0; target < std::size(k_conversion_targets); ++target) {
                conversion_text& text = result[source][target];
                for (std::string_view part : {std::string_view("Cannot convert "), base_type_spelling(static_cast<script_value_type>(source)),
                                              std::string_view(" to "), k_conversion_targets[target]}) {
                    for (char c : part) { text.bytes[text.size++] = c; }
                }
            }
        }
        return result;
    }();

    size_t conversion_target_index(const char* target) {
        for (size_t i = 0; i < std::size(k_conversion_targets); ++i) {
            if (k_conversion_targets[i] == target) { return i; }
        }
        return 0;
    }

    std::string_view builtin_conversion_text(script_value_type source, const char* target) {
        const auto& text = k_conversion_texts[static_cast<size_t>(source) < k_conversion_sources ? static_cast<size_t>(source) : 0][conversion_target_index(target)];
        return std::string_view(text.bytes, text.size);
    }
}

[[noreturn]] JAI_NOINLINE void throw_conversion_error(const script_value& value, const char* target) {
    throw runtime_error("Cannot convert " + container_value_type_name(value) + " to " + target);
}

[[noreturn]] JAI_NOINLINE void throw_tuple_length_error(size_t a_got, size_t a_want) {
    auto elements = [](size_t a_count) { return std::to_string(a_count) + (a_count == 1 ? " element" : " elements"); };
    throw runtime_error("Cannot convert an array of " + elements(a_got) + " to a tuple of " + elements(a_want));
}

// A value whose type has a class name (or a typed container's spelling) parks its text in the error's {0}; a builtin type's text is static
JAI_NOINLINE error_propagator conversion_error(const script_value& value, const char* target, runtime_error_code code) {
    const script_value& held = value.deref();
    const std::string name = container_value_type_name(held);
    const std::string_view builtin = builtin_conversion_text(held.current_type(), target);
    engine* eng = held.payload_engine();
    if (name != base_type_spelling(held.current_type()) && eng) {
        if (const uint64_t id = engine_access::park_error_text(*eng, "Cannot convert " + name + " to " + target)) {
            return error_propagator{make_error_code(code), "{0}", id, 0};
        }
    }
    return error_propagator{make_error_code(code), builtin, 0, 0};
}

JAI_NOINLINE error_propagator bound_arity_error(engine* eng, size_t expected, size_t got) {
    const uint64_t id = eng ? engine_access::park_error_text(*eng, "Function expects " + arity_detail(expected, got)) : 0;
    return error_propagator{make_error_code(runtime_error_code::argument_count_mismatch), id ? "{0}" : "Function called with a wrong number of arguments", id, 0};
}

} // namespace detail

[[noreturn]] JAI_NOINLINE void throw_binder_arity(const char* prefix, size_t expected, size_t got) {
    throw runtime_error(prefix + detail::arity_detail(expected, got));
}

[[noreturn]] JAI_NOINLINE void throw_text_with_count(const char* text, size_t count) {
    throw runtime_error(text + std::to_string(count));
}

[[noreturn]] JAI_NOINLINE void throw_concat(std::string_view a, std::string_view b, std::string_view c) {
    std::string text;
    text.reserve(a.size() + b.size() + c.size());
    text.append(a).append(b).append(c);
    throw runtime_error(text);
}

script_value::script_value(script_int i, engine* eng) : storage_(i) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_int(*eng));
    }
}

script_value::script_value(script_float f, engine* eng) : storage_(f) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_float(*eng));
    }
}

script_value::script_value(const script_string& s, engine* eng) : storage_(acquire_string_box(eng, script_string(s))) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_string(*eng));
    }
}

script_value::script_value(script_string&& s, engine* eng) : storage_(acquire_string_box(eng, std::move(s))) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_string(*eng));
    }
}

script_value::script_value(strong_ptr<object_holder> handle, type_info_ptr tag, engine*) : storage_(std::move(handle)) {
    if (tag) { set_stamp(tag); }
}

script_value script_value::make_utf8(std::string bytes, engine* eng) {
    script_value v(std::monostate{}, eng);
    auto box = fresh_utf8_box(std::move(bytes));
    if (eng && detail::engine_access::memory_cap_armed(*eng)) [[unlikely]] { detail::memory_charge_utf8(detail::engine_access::execution_limits(*eng), box); }
    v.storage_ = std::move(box);
    v.set_stamp(eng ? detail::engine_access::get_type_info_utf8_string(*eng) : nullptr);
    return v;
}

script_value::script_value(strong_ptr<script_string> shared, engine* eng) : storage_(std::move(shared)) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_string(*eng));
    }
}

script_value::script_value(const char* s, engine* eng) : storage_(acquire_string_box(eng, script_string(s))) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_string(*eng));
    }
}

script_value::script_value(script_char c, engine* eng) : storage_(c) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_char(*eng));
    }
}

script_value::script_value(script_bool b, engine* eng) : storage_(b) {
    if (eng) {
        set_stamp(detail::engine_access::get_type_info_bool(*eng));
    }
}

bool script_value::math_truthy() const noexcept {
    const script_vec_node& n = unchecked_vec_node();
    for (uint8_t k = 0; k < n.count; ++k) {
        if (n.integral) { if (n.words[k] != 0) { return true; } continue; }
        float f;
        std::memcpy(&f, &n.words[k], 4);
        if (f != 0.0f) { return true; }
    }
    return false;
}

script_value script_value::make_vec(script_value_type kind, const uint32_t* words, engine* eng) {
    auto node = acquire_vec_node(eng);
    switch (kind) {
        case script_value_type::jai_vec2_type: node->count = 2; break;
        case script_value_type::jai_vec3_type: node->count = 3; break;
        case script_value_type::jai_vec4_type: node->count = 4; break;
        case script_value_type::jai_ivec2_type: node->count = 2; node->integral = 1; break;
        case script_value_type::jai_color_type: node->count = 4; node->color = 1; break;
        default: node->count = 3; node->integral = 1; break;
    }
    std::memcpy(node->words, words, sizeof(uint32_t) * node->count);
    script_value v(std::monostate{}, eng);
    v.storage_ = std::move(node);
    if (eng) { v.set_stamp(detail::engine_access::get_type_info_math(*eng, kind)); }
    return v;
}

script_value script_value::make_profile_section(strong_ptr<detail::profile_section_record> node, engine* eng) {
    script_value v(std::monostate{}, eng);
    v.storage_ = std::move(node);
    if (eng) { v.set_stamp(detail::engine_access::get_type_info_profile_section(*eng)); }
    return v;
}

bool script_value::math_words_as(script_value_type kind, uint32_t* words) const {
    const script_value* v = &deref();
    script_value decoded(std::monostate{}, nullptr);
    if (v->raw_storage_index() == TYPEID_CPP_BOUND) {
        decoded = v->bound_decoded_temp();
        v = &decoded;
    }
    if (!is_math_index(v->raw_storage_index())) { return false; }
    const script_value_type from = v->current_type();
    if (from == kind) {
        std::memcpy(words, v->unchecked_vec_node().words, sizeof(script_vec_node::words));
        return true;
    }
    if (!detail::math::converts(from, kind)) { return false; }
    auto converted = detail::math::convert(*v, kind, nullptr);
    if (!converted) { return false; }
    std::memcpy(words, converted.value().unchecked_vec_node().words, sizeof(script_vec_node::words));
    return true;
}

namespace {
    template <typename M> script_value vec_from(const M& m, script_value_type kind, engine* eng) {
        uint32_t words[4] = {0, 0, 0, 0};
        std::memcpy(words, &m, sizeof(M));
        return script_value::make_vec(kind, words, eng);
    }
}

script_value::script_value(const vec2& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_vec2_type, eng)) {}
script_value::script_value(const vec3& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_vec3_type, eng)) {}
script_value::script_value(const vec4& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_vec4_type, eng)) {}
script_value::script_value(const ivec2& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_ivec2_type, eng)) {}
script_value::script_value(const ivec3& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_ivec3_type, eng)) {}
script_value::script_value(const color& v, engine* eng) : script_value(vec_from(v, script_value_type::jai_color_type, eng)) {}


// Every element reference into node: its scratch lets go of the element's handle, and the change names the state it takes.
// The released handles die after the walk: a destructor they run may make or drop references.
void script_value::change_element_views(script_array& node, const element_view_change& change) noexcept {
    ++node.elem_version;
    using kind = element_view_change::kind;
    // a place keeps no scratch and asks its array's kind at each read: only an element that moved or left turns the places of the array to holders
    if (change.what != kind::scratch_only && node.elem_places && node.owner) [[unlikely]] {
        if (execution_backend* backend = detail::engine_access::calling_backend(*node.owner)) {
            backend->mint_element_places(&node);
        }
    }
    std::vector<script_value> released;
    for (auto* view = static_cast<reference_holder*>(node.view_head); view; view = view->view_next) {
        if (view->has_elem_scratch) {
            released.push_back(std::move(*view->cell()));
            view->cell()->~script_value();
            view->has_elem_scratch = false;
        }
        if (view->view_state != reference_holder::view_live) { continue; }
        const size_t index = view->view_index();
        uint8_t state = reference_holder::view_live;
        switch (change.what) {
            case kind::scratch_only: break;
            case kind::removed_from:
                if (index >= change.first) { state = reference_holder::view_removed; }
                break;
            case kind::erased_at:
                if (index == change.first) { state = reference_holder::view_removed; }
                else if (index > change.first) { view->set_view_index(index - 1); }
                break;
            case kind::inserted_at:
                if (index >= change.first) { view->set_view_index(index + 1); }
                break;
            case kind::kept:
                if (index >= change.kept->size() || !(*change.kept)[index]) {
                    state = reference_holder::view_removed;
                } else if (index > change.first) {
                    size_t shifted = change.first;
                    const auto& kept = *change.kept;
                    for (size_t k = change.first + 1; k < index; ++k) { shifted += kept[k] != 0; }
                    view->set_view_index(shifted);
                }
                break;
            case kind::kept_range:
                if (index < change.first || index >= change.end) {
                    state = reference_holder::view_removed;
                } else if (change.first > 0) {
                    view->set_view_index(index - change.first);
                }
                break;
            case kind::permuted:
                if (view->elem_parent && view->owner_instance && index < node.size()) {
                    script_value element = node.is_typed() ? node.get(index, node.owner) : node.values()[index];
                    script_value& object = const_cast<script_value&>(element.deref());
                    strong_ptr<class_instance> inst = object.is_object() && !object.is_null() ? object.get_class_instance() : nullptr;
                    if (!inst) {
                        state = reference_holder::view_removed;
                    } else if (inst.get() != view->owner_instance) {
                        if (!view->owner_gone()) { view->owner_instance->note_field_ref_released(); }
                        inst->note_field_ref_minted();
                        view->owner_instance = inst.get();
                        view->owner_weak = jai::detail::weak_from_object(static_cast<object_holder*>(static_cast<void*>(inst.get())));
                        view->field_class = nullptr;
                    }
                }
                break;
        }
        if (state != reference_holder::view_live) { view->mark_view_gone(state); }
    }
}

void script_map::mint_entry_places() noexcept {
    if (execution_backend* backend = owner ? detail::engine_access::calling_backend(*owner) : nullptr) { backend->mint_entry_places(*this); }
}

bool script_value::reference_place::entry_ends_nothing() const noexcept {
    return entry && detail::cb_from_object(entry_map)->get_strong_count() > entry_map->live_entry_refs + !elem_bound;
}

void script_value::remove_map_views(script_map& map, const script_value* key) noexcept {
    map.entries_leave();
    for (auto* view = static_cast<reference_holder*>(map.view_head); view; view = view->view_next) {
        if (!key || script_value_key_eq{}(*view->cell(), *key)) { view->mark_view_gone(reference_holder::view_removed); }
    }
}

void script_value::reference_holder::link_view(void*& head) noexcept {
    view_prev = nullptr;
    view_next = static_cast<reference_holder*>(head);
    if (view_next) { view_next->view_prev = this; }
    head = this;
}

void script_value::reference_holder::unlink_view() noexcept {
    if (view_prev) {
        view_prev->view_next = view_next;
    } else if (container) {
        container->view_head = view_next;
    } else if (container_map) {
        container_map->view_head = view_next;
    } else if (elem_parent) {
        elem_parent->view_head = view_next;
    }
    if (view_next) { view_next->view_prev = view_prev; }
    view_prev = nullptr;
    view_next = nullptr;
}

void script_value::reference_holder::mark_view_gone(uint8_t state) noexcept {
    view_state = state;
    if (container) { container_index = SIZE_MAX; }
}

void script_array::release_element_views() noexcept {
    script_value::change_element_views(*this, {});
}

void script_array::views_removed_from(size_t a_first) noexcept {
    script_value::change_element_views(*this, {script_value::element_view_change::kind::removed_from, a_first});
}

void script_array::views_erased_at(size_t a_index) noexcept {
    script_value::change_element_views(*this, {script_value::element_view_change::kind::erased_at, a_index});
}

void script_array::views_inserted_at(size_t a_index) noexcept {
    script_value::change_element_views(*this, {script_value::element_view_change::kind::inserted_at, a_index});
}

void script_array::views_kept(const std::vector<uint8_t>& a_kept) noexcept {
    size_t first_dropped = 0;
    while (first_dropped < a_kept.size() && a_kept[first_dropped]) { ++first_dropped; }
    script_value::change_element_views(*this, {script_value::element_view_change::kind::kept, first_dropped, 0, &a_kept});
}

void script_array::views_permuted() noexcept {
    script_value::change_element_views(*this, {script_value::element_view_change::kind::permuted});
}

void script_array::views_kept_range(size_t a_start, size_t a_end) noexcept {
    script_value::change_element_views(*this, {script_value::element_view_change::kind::kept_range, a_start, a_end});
}

void script_map::views_remain(script_map* a_map) noexcept {
    if (a_map->views_only) { return; }
    if (!a_map->owner) { return; }
    a_map->views_only = true;
    script_value::remove_map_views(*a_map);
    a_map->clear();
}

void script_array::views_remain(script_array* a_node) noexcept {
    if (a_node->views_only) { return; }
    if (!a_node->owner) { return; }
    a_node->views_only = true;
    a_node->views_removed_from(0);
    a_node->clear();
}

script_value::reference_holder::~reference_holder() {
    if (view_linked) {
        if (container || container_map || elem_parent) { unlink_view(); }
        if (container) { container->drop_elem_ref(); }
        if (elem_parent) { elem_parent->drop_elem_ref(); }
        if (container_map && container_map->live_entry_refs) { --container_map->live_entry_refs; }
        if (elem_root) { elem_root->drop_elem_ref(); }
    }
    if (owner_instance && !owner_gone()) { owner_instance->note_field_ref_released(); }
    if (object_borrowed) {   // the inline value's handle holds no count: let go of it without one
        (void)cell()->storage_.get<strong_ptr<object_holder>>().release();
        object_borrowed = false;
    }
    if (has_cell || has_map_key || has_elem_scratch || object_view ||
        (property && (property->live_member || property->has_scratch))) {
        cell()->~script_value();
        has_cell = false;
        has_map_key = false;
        has_elem_scratch = false;
    }
}

const script_value& script_value::reference_holder::materialize_typed_element(engine* eng) {
    if (has_elem_scratch && container->view_current(container_index, *cell())) {
        return *cell();   // the slot still holds this handle: no refcount round trip per touch
    }
    script_value v = container->get(container_index, eng);
    if (has_elem_scratch) {
        *cell() = std::move(v);
    } else {
        new (cell_storage) script_value(std::move(v));
        has_elem_scratch = true;
    }
    return *cell();
}

const script_value& script_value::reference_holder::materialize_string_element(engine* eng) {
    script_value pin = make_string_element_pin(*this, eng);
    script_value* storage = &pin.deref();
    while (storage->is_reference()) { storage = &storage->deref(); }
    script_value v(std::monostate{}, eng);
    if (storage->raw_storage_index() == TYPEID_UTF8_STRING) {
        const bool cache = !detail::engine_access::parallel_region_active(*eng);
        if (container_index >= detail::utf8::length(storage->unchecked_as_utf8(), cache)) {
            throw runtime_error("Reference to a removed string character");
        }
        v = detail::utf8::char_value(storage->unchecked_as_utf8(), container_index, eng, cache);
    } else if (storage->is_string()) {
        const script_string& bytes = storage->raw_storage_index() == TYPEID_STRING ? storage->unchecked_as_string()
                                                                                    : storage->unchecked_as_string_ref(eng);
        if (container_index >= bytes.size()) {
            throw runtime_error("Reference to a removed string character");
        }
        v = script_value(static_cast<script_char>(bytes[container_index]), eng);
    } else {
        throw runtime_error("Reference to a removed string character");
    }
    if (has_elem_scratch) {
        *cell() = std::move(v);
    } else {
        new (cell_storage) script_value(std::move(v));
        has_elem_scratch = true;
    }
    return *cell();
}

const script_value& script_value::reference_holder::materialize_component(engine* eng) {
    script_value pin = make_component_pin(*this, eng);
    script_value* storage = &pin.deref();
    while (storage->is_reference()) { storage = &storage->deref(); }
    if (!detail::math::is_kind(storage->raw_storage_index())) {
        throw runtime_error("Reference to a component of a value that is no longer a vector");
    }
    script_value v = detail::math::component_value(*storage, container_index, eng);
    if (has_elem_scratch) {
        *cell() = std::move(v);
    } else {
        new (cell_storage) script_value(std::move(v));
        has_elem_scratch = true;
    }
    return *cell();
}

void script_value::reference_holder::store_component(const script_value& value, engine* eng) {
    script_value pin = make_component_pin(*this, eng);
    script_value* storage = &pin.deref();
    while (storage->is_reference()) { storage = &storage->deref(); }
    if (!detail::math::is_kind(storage->raw_storage_index())) {
        throw runtime_error("Reference to a component of a value that is no longer a vector");
    }
    const script_value& rhs = value.deref();
    auto stored = rhs.raw_storage_index() == TYPEID_CPP_BOUND
        ? detail::math::store_component(*storage, static_cast<int>(container_index), rhs.bound_decoded_temp(), eng)
        : detail::math::store_component(*storage, static_cast<int>(container_index), rhs, eng);
    if (!stored) {
        throw runtime_error(format_error(stored, *detail::engine_access::get_symbolizer(*eng)));
    }
    if (auto* sr = pin.scratch_ref_holder()) { sr->commit_scratch(); }
}

// PROPERTY mode touches re-resolve the receiver's class and accessor every time (a
// reload that adds a same-named script field re-points the reference at that field; a
// retired layer reports). Touch points throw like the other modes do; bind points take
// the checked twin.
checked_result<script_value> script_value::reference_holder::read_property(engine* eng, bool bind_point) const {
    script_value receiver(property->receiver, property->receiver_tag, eng);
    if (property->worker_pins) {
        auto read = detail::call_worker_accessor(*property->worker_pins, receiver,
                                                 detail::engine_access::get_symbolizer(*eng)->get_getter_id_with_view(property->field_id).first, property->field_id);
        // a handle let go since the place was taken is still a handle: the getter's null has no type
        if (read && read.value().is_null() && property->has_scratch && detail::names_handle_type(cell()->type_info_raw())) { read.value().set_type_info(cell()->get_type_info()); }
        return read;
    }
    auto site = detail::resolve_cpp_property(receiver, property->field_id, eng);
    if (!site) {
        if (site.view.instance) {
            if (const script_value* field = site.view.instance->find_field_value(property->field_id)) {
                return script_value(field->deref());
            }
        }
        return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Reference to a removed field");
    }
    return detail::read_cpp_property_site(receiver, site, bind_point);
}

// out of line: its getter's failure text and checked result would give deref_target a frame and a cookie on every path
JAI_NOINLINE const script_value& script_value::reference_holder::materialize_property(engine* eng) {
    auto read = read_property(eng, /*bind_point*/ false);
    if (!read) {
        throw runtime_error(format_error(read, *detail::engine_access::get_symbolizer(*eng)));
    }
    if (property->has_scratch) {
        *cell() = std::move(read.value());
    } else {
        new (cell_storage) script_value(std::move(read.value()));
        property->has_scratch = true;
    }
    return *cell();
}

void script_value::reference_holder::store_property(const script_value& value, engine* eng) {
    script_value receiver(property->receiver, property->receiver_tag, eng);
    if (property->worker_pins) {
        const auto& symbols = *detail::engine_access::get_symbolizer(*eng);
        auto stored = detail::call_worker_accessor(*property->worker_pins, receiver,
                                                   symbols.get_setter_id_with_view(property->field_id).first, property->field_id, &value);
        if (!stored) { throw runtime_error(format_error(stored, symbols)); }
        return;
    }
    auto site = detail::resolve_cpp_property(receiver, property->field_id, eng);
    if (!site) {
        if (site.view.instance) {
            if (script_value* field = site.view.instance->find_field_value(property->field_id)) {
                *field = value;
                return;
            }
        }
        throw runtime_error("Reference to a removed field");
    }
    if (site.view.instance && site.view.instance->script_layer_retired()) {
        site.view.instance->throw_retired_script_layer();
    }
    if (!site.setter_id) {   // unreachable for binder properties (a getter-only one registers the rejecting setter)
        throw runtime_error(format_error_message("Cannot assign to '{0}': it is read-only",
                                                 detail::engine_access::get_symbolizer(*eng)->get_string(property->field_id)));
    }
    auto stored = detail::write_cpp_property(receiver, site.view.def, site.setter_id, value);
    if (!stored) {
        throw runtime_error(format_error(stored, *detail::engine_access::get_symbolizer(*eng)));
    }
}

void script_value::reference_holder::commit_scratch() {
    if (has_elem_scratch && container && container_index < container->size()) {
        container->set(container_index, *cell());
        return;
    }
    if (property && property->has_scratch) {
        store_property(*cell(), owner);
        return;
    }
    if (string_base && has_elem_scratch) {
        engine* eng = owner;
        auto stored = detail::store_string_element(*this, *cell(), eng);
        if (!stored) {
            throw runtime_error(format_error(stored, *detail::engine_access::get_symbolizer(*eng)));
        }
        return;
    }
    if (component_base && has_elem_scratch) {
        store_component(*cell(), owner);
    }
}

script_value* script_value::reference_holder::map_entry_value() const {
    if (view_state != view_live) [[unlikely]] { return nullptr; }
    script_map::entry_memo memo{container_map.get(), map_memo_gen, map_memo_entry};
    if (auto* const kept = container_map->recalled(memo)) [[likely]] { return &kept->second; }   // the memo is this key's: whoever sets the key sets it
    auto* kv = container_map->recall(memo, *cell());
    map_memo_gen = memo.gen;
    map_memo_entry = memo.e;
    return kv ? &kv->second : nullptr;
}

script_value* script_value::reference_holder::resolve_target() {
    if (has_cell) {
        return cell();
    }
    if (has_map_key) {
        return map_entry_value();
    }
    if (container) {
        if (container->is_typed()) {
            // no script_value element exists - callers pre-check typed_element() and
            // take the scratch+commit path; null here means a missed caller fails
            // loudly ("Invalid reference") instead of corrupting memory
            return nullptr;
        }
        return container_index < container->size() ? &container->values()[container_index] : nullptr;
    }
    if (owner_instance) {
        return field_cell();
    }
    if (object_view) {
        return owner_gone() ? nullptr : cell();   // the object itself: stores copy-assign into it (element_copy_assign over its class)
    }
    return nullptr;   // CPP-MEMBER / PROPERTY (no addressable cell); else unreachable: every factory sets a mode
}

script_value* script_value::reference_holder::field_cell() const {
    if (field_gone()) [[unlikely]] { return nullptr; }
    class_instance* inst = owner_instance;
    const class_definition* cd = inst->get_class_definition();
    if (cd && cd == field_class && cd->field_shape_epoch() == field_class_epoch) {
        return inst->field_slot_value(field_slot);
    }
    // find_field_value's ladder with the slot kept: a slot field's cell (present or gone), else the overflow fields
    const uint32_t slot = cd ? cd->field_slot(field_id) : class_definition::k_no_field_slot;
    if (slot == class_definition::k_no_field_slot) { return inst->find_field_value(field_id); }
    script_value* found = inst->field_slot_value(slot);
    if (found) {
        field_class = cd;
        field_class_epoch = cd->field_shape_epoch();
        field_slot = slot;
    }
    return found;
}

namespace detail {

// A counted payload's block that no pool hands out: a utf8_string or map node, or a block an engine-less caller or a thread with no
// pools (block_pool_set) asks for. Its home names the account it was charged to (none until it is)
template<typename T>
void release_homed_plain(control_block_base* cb) {
#ifndef NDEBUG
    cb->magic = cb_magic_dead;
#endif
    auto* b = static_cast<homed_block<T>*>(static_cast<control_block<T>*>(cb));
    b->~homed_block();
    ::operator delete(static_cast<void*>(b));   // unsized: a worker's copy is a word longer
}

template<typename T, class... A>
strong_ptr<T> make_homed_block(size_t a_bytes, A&&... args) {
    auto* b = new (::operator new(a_bytes)) homed_block<T>();
    b->dealloc_fn = &release_homed_plain<T>;
    T* object;
    try { object = new (b->storage) T(std::forward<A>(args)...); }
    catch (...) { release_homed_plain<T>(b); throw; }
    return adopt_pooled(object);
}

template<typename T, class... A>
strong_ptr<T> make_homed_plain(A&&... args) { return make_homed_block<T>(sizeof(homed_block<T>), std::forward<A>(args)...); }

// The program's array or map a worker's copy stands for: the word behind the copy's block
template<typename T>
const T*& program_word(const T& a_copy) noexcept {
    auto* b = static_cast<homed_block<T>*>(static_cast<control_block<T>*>(cb_from_object(const_cast<T*>(&a_copy))));
    return *reinterpret_cast<const T**>(b + 1);
}

// a_program: the array or map it is a copy of, null for a copy that is a value of its own
template<typename T, class... A>
strong_ptr<T> make_worker_copy(const T* a_program, A&&... args) {
    if (!a_program) { return make_homed_plain<T>(std::forward<A>(args)...); }
    strong_ptr<T> copy = make_homed_block<T>(sizeof(homed_block<T>) + sizeof(void*), std::forward<A>(args)...);
    copy->worker_copy = true;
    program_word(*copy) = a_program->worker_copy ? program_word(*a_program) : a_program;
    return copy;
}

const script_array& program_array(const script_array& copy) noexcept { return *program_word(copy); }

// One thread's free list of control blocks for one holder type (block_pool_set): a mint is a pop + placement new instead of a heap
// allocation. Blocks self-describe their release through dealloc_fn, so plain blocks and pooled ones
// coexist. The free list is owner-thread only: a block released off
// the owner thread is deleted and counted as a foreign return. The owner of an engine's own is the engine's home thread, where its last
// top-level entry began (engine::home_pools_here), and of a worker's the thread that runs it: the list and the counts are the pool's,
// and the next owner continues them. Checked-out blocks are counted in two parts, owned (acquires minus owner-thread returns, touched
// only by the owner thread while the engine lives) and foreign; the
// set's teardown orphans the pool, and an orphaned pool frees itself when the two counts meet (owned is stable once
// orphaned is published, so other threads read it after it).
template<typename T, size_t MaxFree>
struct holder_block_pool : account_link {
    using block = homed_block<T>;
    static_assert(offsetof(block, storage) == cb_storage_offset<T>,
                  "pooled blocks must keep storage at control_block<T>'s head offset (cb_from_object)");
    static holder_block_pool* home_of(const block* b) noexcept { return static_cast<holder_block_pool*>(static_cast<account_link*>(b->home)); }

    std::vector<block*> free_blocks;
    size_t owned = 0;
    std::atomic<size_t> foreign{0};
    std::atomic<bool> orphaned{false};
    std::atomic<bool> freed{false};
    std::atomic<std::thread::id> owner{std::this_thread::get_id()};   // read by a release on any thread, stored at a re-home

    // return_block runs inside ~strong_ptr (noexcept): the free-list push must never allocate
    holder_block_pool() { free_blocks.reserve(MaxFree); }
    size_t parked() const noexcept { return free_blocks.size(); }

    void free_if_drained() {
        if (owned == foreign.load(std::memory_order_acquire)) {
            bool expected = false;
            if (freed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) { delete this; }
        }
    }

    static void return_block(control_block_base* base) {
        block* b = static_cast<block*>(static_cast<control_block<T>*>(base));
        holder_block_pool* pool = home_of(b);
#ifndef NDEBUG
        base->magic = cb_magic_dead;   // scrambled parked OR freed (use-after-free canary)
#endif
        if (!pool->orphaned.load(std::memory_order_acquire) && std::this_thread::get_id() == pool->owner.load()) {
            --pool->owned;
            if (!JAI_ASAN_FREES_RECYCLED_BLOCKS && pool->free_blocks.size() < MaxFree) {
                pool->free_blocks.push_back(b);
            } else {
                delete b;
            }
            return;
        }
        delete b;
        pool->foreign.fetch_add(1, std::memory_order_acq_rel);
        if (pool->orphaned.load(std::memory_order_acquire)) {
            pool->free_if_drained();
        }
    }

    template <class... A>
    strong_ptr<T> acquire(A&&... args) {
        if (free_blocks.empty()) [[unlikely]] { return acquire_fresh(std::forward<A>(args)...); }
        block* b = free_blocks.back();
        free_blocks.pop_back();
        b->strong_count = 1;
        b->weak_count = 1;
#ifndef NDEBUG
        b->magic = cb_magic_live;
#endif
        b->pass_to_another_lane();   // a thread may run two lanes
        ++owned;
        return adopt_pooled(new (b->storage) T(std::forward<A>(args)...));
    }

    template <class... A>
    JAI_NOINLINE strong_ptr<T> acquire_fresh(A&&... args) {
        block* b = new block();
        b->home = static_cast<account_link*>(this);
        b->dealloc_fn = &return_block;
        ++owned;
        return adopt_pooled(new (b->storage) T(std::forward<A>(args)...));
    }

    static void teardown(void* p) {
        auto* pool = static_cast<holder_block_pool*>(p);
        for (block* b : pool->free_blocks) {
            delete b;
        }
        pool->free_blocks.clear();
        pool->orphaned.store(true, std::memory_order_release);
        pool->free_if_drained();
    }

    JAI_NOINLINE static void install(engine* eng, block_pool_set::slot& slot) {
        auto* pool = new holder_block_pool();
        pool->account = engine_access::execution_limits(*eng).account;
        slot = { pool, &teardown };
        engine_access::enter_on_this_thread(*eng);   // a first mint off the home thread: every pool of an engine's own keeps one owner
    }

    template <class... A>
    static strong_ptr<T> acquire_from(engine* eng, engine_pool which, A&&... args) {
        block_pool_set* const pools = eng ? engine_access::block_pools_here(*eng) : nullptr;
        if (!pools) [[unlikely]] { return make_homed_plain<T>(std::forward<A>(args)...); }
        block_pool_set::slot& slot = (*pools)[which];
        if (!slot.pool) [[unlikely]] { install(eng, slot); }
        return static_cast<holder_block_pool*>(slot.pool)->acquire(std::forward<A>(args)...);
    }
};

}

namespace detail {

// An engine's memory count's outside half: what a counted payload's release finds through its home. It lives past its engine while
// payloads still hold charges (values a host kept), and the last of them frees it. While the engine lives, a release on its home
// thread outside a parallel region takes the charge off the count itself; any other release, and every charge a region's thread makes,
// waits in `pending` for the home thread's fold. Aligned past an instance block header's flag bits: a charged block no pool hands
// out names its account in the header (instance_block_pool)
struct alignas(128) memory_account : account_link {
    execution_limits* limits = nullptr;
    engine* eng = nullptr;
    std::atomic<std::thread::id> home{std::this_thread::get_id()};
    std::atomic<bool> region{false};
    std::atomic<bool> orphaned{false};
    std::atomic<int64_t> pending{0};
    std::atomic<int64_t> region_kept{0};
    std::atomic<size_t> outstanding{0};
    memory_account() { account = this; }
};

memory_account* memory_account_open(engine& eng, execution_limits& limits) {
    auto* acct = new memory_account();
    acct->limits = &limits;
    acct->eng = &eng;
    return acct;
}

void memory_account_close(memory_account* acct, execution_limits& limits) noexcept {
    if (!acct) { return; }
    memory_fold(limits);
    const size_t outstanding = limits.memory_used - std::min(limits.memory_used, limits.vm_frame_bytes);
    if (outstanding == 0) {
        delete acct;
        return;
    }
    acct->outstanding.store(outstanding, std::memory_order_relaxed);
    acct->orphaned.store(true, std::memory_order_release);
}

void memory_account_rehome(memory_account* acct) noexcept {
    if (acct) { acct->home.store(std::this_thread::get_id(), std::memory_order_relaxed); }
}

void memory_account_region(memory_account* acct, bool active) noexcept {
    if (!acct) { return; }
    if (active) { acct->region_kept.store(0, std::memory_order_relaxed); }
    acct->region.store(active, std::memory_order_release);
}

bool memory_body_kept_over(execution_limits& limits) noexcept {
    const int64_t net = limits.body_net;
    limits.body_net = 0;
    memory_account* acct = limits.account;
    if (!acct || !limits.region_worker) { return false; }
    const int64_t kept = acct->region_kept.fetch_add(net, std::memory_order_acq_rel) + net;
    return kept > 0 && static_cast<size_t>(kept) > limits.memory_limit;
}

void memory_fold(execution_limits& limits) noexcept {
    memory_account* acct = limits.account;
    if (!acct || limits.region_worker) { return; }
    const int64_t pending = acct->pending.exchange(0, std::memory_order_acq_rel);
    assert((pending >= 0 || limits.memory_used >= static_cast<size_t>(-pending)) && "the releases folded in exceed the count");
    if (pending >= 0) {
        limits.memory_used += static_cast<size_t>(pending);
    } else {
        limits.memory_used -= std::min(limits.memory_used, static_cast<size_t>(-pending));
    }
}

bool memory_over_after_fold(execution_limits& limits) noexcept {
    memory_fold(limits);
    return limits.memory_used > limits.memory_limit;
}

bool memory_admits_after_fold(execution_limits& limits, size_t bytes) noexcept {
    memory_fold(limits);
    return limits.memory_used + bytes <= limits.memory_limit;
}

void credit_charged_block(void* home, uint32_t units) noexcept {
    memory_account* acct = static_cast<account_link*>(home)->account;
    const size_t bytes = static_cast<size_t>(units) * k_charge_unit;
    if (acct->orphaned.load(std::memory_order_acquire)) {
        if (acct->outstanding.fetch_sub(bytes, std::memory_order_acq_rel) == bytes) { delete acct; }
        return;
    }
    const bool region = acct->region.load(std::memory_order_acquire);
    if (!region && std::this_thread::get_id() == acct->home.load(std::memory_order_relaxed)) {
        size_t& used = acct->limits->memory_used;
        assert(used >= bytes && "a release gives back more than the count holds: a charge was made outside a record");
        used -= std::min(used, bytes);
        return;
    }
    acct->pending.fetch_sub(static_cast<int64_t>(bytes), std::memory_order_acq_rel);
    if (region) {
        execution_limits& own = engine_access::execution_limits(*acct->eng);
        if (own.region_worker) {
            own.memory_used -= std::min(own.memory_used, bytes);
            own.body_net -= static_cast<int64_t>(bytes);
        }
    }
}

namespace {
// The count moves by a charge's change: a region's thread counts it in its own slot (what its body is held to) and in the account,
// which the join folds into the engine's count
void count_charge_change(execution_limits& limits, size_t up, size_t down) noexcept {
    if (limits.region_worker) {
        limits.account->pending.fetch_add(static_cast<int64_t>(up) - static_cast<int64_t>(down), std::memory_order_acq_rel);
        limits.body_net += static_cast<int64_t>(up) - static_cast<int64_t>(down);
    }
    limits.memory_used += up;
    limits.memory_used -= std::min(limits.memory_used, down);
}

// Moves a counted block's record to `bytes` and the count by the difference: false (nothing moved) when `deny` and the growth would
// pass the cap. A block charged to another engine's account, or one no pool or plain maker made (an AST literal's string), keeps its record
template<typename T>
bool resync_record(execution_limits& limits, control_block_base* cb, bool homed, size_t bytes, bool deny) noexcept {
    if (!homed || !limits.account) { return true; }
    auto* b = static_cast<homed_block<T>*>(static_cast<control_block<T>*>(cb));
    if (!b->home) {
        b->home = static_cast<account_link*>(limits.account);
    } else if (static_cast<account_link*>(b->home)->account != limits.account) {
        return true;
    }
    const size_t units = std::min<size_t>(charge_units_of(bytes), UINT32_MAX - 1);
    const size_t held = charged_units(cb);
    if (units > held) {
        const size_t up = (units - held) * k_charge_unit;
        if (deny && !limits.memory_admits(up)) { return false; }
        count_charge_change(limits, up, 0);
    } else if (units < held) {
        count_charge_change(limits, 0, (held - units) * k_charge_unit);
    } else {
        return true;
    }
    cb->weak_count = static_cast<uint32_t>(1 + units);
    return true;
}

using string_box_pool = holder_block_pool<script_string, 1024>;
using array_node_pool = holder_block_pool<script_array, 1024>;
using map_node_pool = holder_block_pool<script_map, 1024>;
}

void memory_charge_string(execution_limits& limits, strong_ptr<std::string>& box) noexcept {
    if (!box) { return; }
    control_block_base* cb = cb_from_object(box.get());
    const bool homed = cb->dealloc_fn == &string_box_pool::return_block || cb->dealloc_fn == &release_homed_plain<script_string>;
    (void)resync_record<script_string>(limits, cb, homed, string_charge(box->size()), false);
}

void memory_charge_utf8(execution_limits& limits, strong_ptr<script_utf8>& box) noexcept {
    if (!box) { return; }
    control_block_base* cb = cb_from_object(box.get());
    (void)resync_record<script_utf8>(limits, cb, cb->dealloc_fn == &release_homed_plain<script_utf8>,
        rounded_charge(sizeof(homed_block<script_utf8>) + box->bytes.size()), false);
}

namespace {
size_t array_element_stride(const script_array& node) noexcept {
    switch (node.kind()) {
        case script_array::kind_t::i64: case script_array::kind_t::f64: case script_array::kind_t::str: return 8;
        case script_array::kind_t::b8: case script_array::kind_t::c8: case script_array::kind_t::u8: case script_array::kind_t::i8: return 1;
        case script_array::kind_t::obj: return node.is_inline() ? node.inline_stride() * sizeof(script_value) : sizeof(script_value);
        case script_array::kind_t::hetero: return sizeof(script_value);
        default: return script_array::vec_stride(node.kind()) * 4;
    }
}
}

bool bind_homed_block_account(control_block_base* cb, int kind, execution_limits& limits) noexcept {
    if (!cb || !limits.account) { return false; }
    auto bind_one = [&](auto* b) -> bool {
        if (!b->home) {
            b->home = static_cast<account_link*>(limits.account);
        }
        return static_cast<account_link*>(b->home)->account == limits.account;
    };
    if (kind == 0) {
        const bool homed = cb->dealloc_fn == &array_node_pool::return_block ||
                           cb->dealloc_fn == &release_homed_plain<script_array> ||
                           cb->dealloc_fn == &sandbox_park_dealloc_array;
        return homed && bind_one(static_cast<homed_block<script_array>*>(static_cast<control_block<script_array>*>(cb)));
    }
    if (kind == 1) {
        const bool homed = cb->dealloc_fn == &map_node_pool::return_block ||
                           cb->dealloc_fn == &release_homed_plain<script_map> ||
                           cb->dealloc_fn == &sandbox_park_dealloc_map;
        return homed && bind_one(static_cast<homed_block<script_map>*>(static_cast<control_block<script_map>*>(cb)));
    }
    const bool homed = cb->dealloc_fn == &release_homed_plain<script_function_node> ||
                       cb->dealloc_fn == &sandbox_park_dealloc_fn;
    return homed && bind_one(static_cast<homed_block<script_function_node>*>(static_cast<control_block<script_function_node>*>(cb)));
}

engine* engine_of_homed_block(const void* home) noexcept {
    if (!home) { return nullptr; }
    const auto* acct = static_cast<const account_link*>(home)->account;
    return (acct && !acct->orphaned.load(std::memory_order_acquire)) ? acct->eng : nullptr;
}

bool memory_charge_array(execution_limits& limits, script_array& node, size_t elements, bool deny) noexcept {
    control_block_base* cb = cb_from_object(&node);
    const bool homed = cb->dealloc_fn == &array_node_pool::return_block ||
                       cb->dealloc_fn == &release_homed_plain<script_array> ||
                       cb->dealloc_fn == &sandbox_park_dealloc_array;
    const size_t room = std::max(elements, node.capacity());
    return resync_record<script_array>(limits, cb, homed, rounded_charge(sizeof(homed_block<script_array>) + room * array_element_stride(node)), deny);
}

bool memory_charge_array_growth(execution_limits& limits, script_array& node, size_t added) noexcept {
    return memory_charge_array(limits, node, node.size() + added, true);
}

void memory_charge_text(execution_limits& limits, script_value& text) noexcept {
    if (text.raw_storage_index() == script_value::TYPEID_STRING) {
        memory_charge_string(limits, text.unchecked_get_string_storage());
    } else if (text.raw_storage_index() == script_value::TYPEID_UTF8_STRING) {
        memory_charge_utf8(limits, text.unchecked_get_utf8_storage());
    }
}

void memory_charge_map(execution_limits& limits, script_map& map, size_t entries) noexcept {
    control_block_base* cb = cb_from_object(&map);
    const bool homed = cb->dealloc_fn == &map_node_pool::return_block ||
                       cb->dealloc_fn == &release_homed_plain<script_map> ||
                       cb->dealloc_fn == &sandbox_park_dealloc_map;
    (void)resync_record<script_map>(limits, cb, homed,
        rounded_charge(sizeof(homed_block<script_map>) + entries * 2 * sizeof(script_value)), false);
}

void memory_charge_function(execution_limits& limits, strong_ptr<script_function_node>& node) noexcept {
    control_block_base* cb = cb_from_object(node.get());
    const bool homed = cb->dealloc_fn == &release_homed_plain<script_function_node> ||
                       cb->dealloc_fn == &sandbox_park_dealloc_fn;
    (void)resync_record<script_function_node>(limits, cb, homed,
        rounded_charge(sizeof(homed_block<script_function_node>)), false);
}

void memory_uncharge_function(execution_limits& limits, const script_value& function) noexcept {
    auto* node = const_cast<script_function_node*>(&function.unchecked_function_node());
    control_block_base* cb = cb_from_object(node);
    const bool homed = cb->dealloc_fn == &release_homed_plain<script_function_node> ||
                       cb->dealloc_fn == &sandbox_park_dealloc_fn;
    (void)resync_record<script_function_node>(limits, cb, homed, 0, false);
}

// One thread's freed instance blocks (block_pool_set), a list per size in 16-byte steps: a construction pops one and a release pushes it back, where each
// was a heap call. A block carries one word ahead of the instance's own layout, its pool with its size in the low bits (a plain
// class's layout is 8 bytes short of a 16-byte step, so the word takes the bytes the heap rounded away); a free block's next word
// links the list, so a release (which runs inside ~strong_ptr) allocates nothing. Thread rules are holder_block_pool's.
// engine::memory_cap: a block made while a cap is armed is charged its size, flagged in its header and given back where it is freed. A
// charged block no pool hands out (too big, another thread's) carries the header too, with size 0, its account in place of a
// pool and its charge in the word ahead of it
struct alignas(128) instance_block_pool : account_link {
    static constexpr size_t k_step = 16, k_sizes = 41, k_max_free_steps = 16 * 1024;   // at most 256 KB parked of each size
    static constexpr uint64_t k_size_bits = 63, k_charged = 64;
    class header {
    public:
        void set(account_link* a_home, size_t a_size, bool a_charged) noexcept {
            tag = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(a_home)) | a_size | (a_charged ? k_charged : 0);
        }
        account_link* link() const noexcept { return reinterpret_cast<account_link*>(static_cast<uintptr_t>(tag & ~(k_size_bits | k_charged))); }
        instance_block_pool* home() const noexcept { return static_cast<instance_block_pool*>(link()); }
        size_t size() const noexcept { return static_cast<size_t>(tag & k_size_bits); }
        bool charged() const noexcept { return (tag & k_charged) != 0; }
    private:
        uint64_t tag;   // the pool (or a charged plain block's account) | the charged flag | the whole block's size in steps
    };
    static_assert(sizeof(header) % alignof(script_value) == 0 && k_sizes <= k_size_bits + 1, "the layout stays aligned behind the word, and a size fits the pool's alignment bits");
    static_assert(alignof(memory_account) > (k_size_bits | k_charged), "an account leaves the header's flag bits clear");

    header* free_head[k_sizes] = {};
    uint32_t free_count[k_sizes] = {};
    size_t owned = 0;
    std::atomic<size_t> foreign{0};
    std::atomic<bool> orphaned{false};
    std::atomic<bool> freed{false};
    std::atomic<std::thread::id> owner{std::this_thread::get_id()};

    static header*& next_of(header* a_block) noexcept { return *reinterpret_cast<header**>(a_block + 1); }
    size_t parked() const noexcept { return std::accumulate(std::begin(free_count), std::end(free_count), size_t(0)); }

    void free_if_drained() {
        if (owned == foreign.load(std::memory_order_acquire)) {
            bool expected = false;
            if (freed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) { delete this; }
        }
    }

    static void teardown(void* a_pool) {
        auto* pool = static_cast<instance_block_pool*>(a_pool);
        for (size_t size = 0; size < k_sizes; ++size) {
            for (header* block = pool->free_head[size]; block;) {
                header* next = next_of(block);
                ::operator delete(static_cast<void*>(block));
                block = next;
            }
            pool->free_head[size] = nullptr;
            pool->free_count[size] = 0;
        }
        pool->orphaned.store(true, std::memory_order_release);
        pool->free_if_drained();
    }
};

namespace {
// The count an armed cap charges an instance block made on this thread (null: none, no cap or no account)
execution_limits* instance_charge_limits(engine& eng) noexcept {
    if (!engine_access::memory_cap_armed(eng)) [[likely]] { return nullptr; }
    execution_limits& limits = engine_access::execution_limits(eng);
    return limits.account ? &limits : nullptr;
}

// The pool this thread takes an engine's blocks from (null: it has none, or runs none)
instance_block_pool* instance_pool_here(engine& eng) {
	block_pool_set* const pools = engine_access::block_pools_here(eng);
	if (!pools) [[unlikely]] { return nullptr; }
	block_pool_set::slot& slot = (*pools)[engine_pool::instances];
	if (!slot.pool) [[unlikely]] {
		auto* fresh = new instance_block_pool();
		fresh->account = engine_access::execution_limits(eng).account;
		slot = { fresh, &instance_block_pool::teardown };
		engine_access::enter_on_this_thread(eng);
	}
	auto* const pool = static_cast<instance_block_pool*>(slot.pool);
	return std::this_thread::get_id() == pool->owner.load() ? pool : nullptr;
}
instance_block_pool::header* instance_pool_block(instance_block_pool& pool, size_t size) {
	instance_block_pool::header* block = pool.free_head[size];
	if (block) {
		pool.free_head[size] = instance_block_pool::next_of(block);
		--pool.free_count[size];
	} else {
		block = static_cast<instance_block_pool::header*>(::operator new(size * instance_block_pool::k_step));
	}
	++pool.owned;
	return block;
}

JAI_NOINLINE std::byte* charged_plain_instance_block(execution_limits& limits, size_t bytes, bool& pooled) {
    using pool_t = instance_block_pool;
    const size_t units = charge_units_of(sizeof(uint64_t) + sizeof(pool_t::header) + bytes);
    auto* base = static_cast<uint64_t*>(::operator new(sizeof(uint64_t) + sizeof(pool_t::header) + bytes));
    *base = units;
    auto* block = reinterpret_cast<pool_t::header*>(base + 1);
    block->set(limits.account, 0, true);
    count_charge_change(limits, units * k_charge_unit, 0);
    pooled = true;
    return reinterpret_cast<std::byte*>(block + 1);
}
}

std::byte* instance_block_acquire(engine* eng, size_t bytes, bool& pooled) {
    using pool_t = instance_block_pool;
    pooled = false;
    if (!eng) { return static_cast<std::byte*>(::operator new(bytes)); }
    execution_limits* charging = instance_charge_limits(*eng);
    const size_t size = (sizeof(pool_t::header) + bytes + pool_t::k_step - 1) / pool_t::k_step;
    pool_t* const pool = size < pool_t::k_sizes ? instance_pool_here(*eng) : nullptr;
    if (!pool) [[unlikely]] {
        return charging ? charged_plain_instance_block(*charging, bytes, pooled) : static_cast<std::byte*>(::operator new(bytes));
    }
    pool_t::header* const block = instance_pool_block(*pool, size);
    const bool charged = charging && pool->account == charging->account;
    block->set(pool, size, charged);
    if (charged) [[unlikely]] { count_charge_change(*charging, size * pool_t::k_step, 0); }
    pooled = true;
    return reinterpret_cast<std::byte*>(block + 1);
}

void instance_block_free(void* memory) noexcept {
    using pool_t = instance_block_pool;
    pool_t::header* block = static_cast<pool_t::header*>(memory) - 1;
    if (block->charged()) [[unlikely]] {
        if (block->size() == 0) {
            uint64_t* base = reinterpret_cast<uint64_t*>(block) - 1;
            credit_charged_block(block->link(), static_cast<uint32_t>(*base));
            ::operator delete(static_cast<void*>(base));
            return;
        }
        credit_charged_block(block->link(), static_cast<uint32_t>(block->size()));
    }
    pool_t* pool = block->home();
    if (!pool->orphaned.load(std::memory_order_acquire) && std::this_thread::get_id() == pool->owner.load()) {
        --pool->owned;
        const size_t size = block->size();
        if (!JAI_ASAN_FREES_RECYCLED_BLOCKS && pool->free_count[size] * size < pool_t::k_max_free_steps) {
#ifndef NDEBUG
            std::memset(memory, 0xDD, size * pool_t::k_step - sizeof(pool_t::header));   // a parked block reads as freed memory does (a dangling use trips as before)
#endif
            pool_t::next_of(block) = pool->free_head[size];
            pool->free_head[size] = block;
            ++pool->free_count[size];
        } else {
            ::operator delete(static_cast<void*>(block));
        }
        return;
    }
    ::operator delete(static_cast<void*>(block));
    pool->foreign.fetch_add(1, std::memory_order_acq_rel);
    if (pool->orphaned.load(std::memory_order_acquire)) {
        pool->free_if_drained();
    }
}

// The map's charge counts them (memory_charge_map): no block of one names a charge
void* map_block_acquire(engine* eng, size_t bytes) {
	using pool_t = instance_block_pool;
	const size_t size = (sizeof(pool_t::header) + bytes + pool_t::k_step - 1) / pool_t::k_step;
	pool_t* const pool = eng && size < pool_t::k_sizes ? instance_pool_here(*eng) : nullptr;
	pool_t::header* const block = pool ? instance_pool_block(*pool, size) : static_cast<pool_t::header*>(::operator new(sizeof(pool_t::header) + bytes));
	block->set(pool, pool ? size : 0, false);
	return block + 1;
}
void map_block_release(void* memory) noexcept {
	auto* const block = static_cast<instance_block_pool::header*>(memory) - 1;
	if (block->link()) { instance_block_free(memory); } else { ::operator delete(static_cast<void*>(block)); }
}

engine_pool_counts engine_pool_census(engine& eng) noexcept {
    engine_pool_counts result;
    script_value::count_block_pools(engine_access::block_pools(eng), result.parked, result.foreign);
    return result;
}

size_t instance_pooled_block_bytes(const class_instance* instance) noexcept {
    control_block_base* cb = instance_control_block(instance);
    const bool pinned = cb->dealloc_fn == &object_block::release_pinned_pooled;
    if (!pinned && cb->dealloc_fn != &object_block::release_pooled) { return 0; }
    const std::byte* memory = reinterpret_cast<const std::byte*>(cb) - (pinned ? object_block::pin_bytes : 0);
    return (reinterpret_cast<const instance_block_pool::header*>(memory) - 1)->size() * instance_block_pool::k_step;
}

}

// Every pool a set holds, with its type
template<typename Visit>
void script_value::each_block_pool(detail::block_pool_set& pools, Visit&& visit) {
    using detail::engine_pool;
    const auto one = [&]<typename pool_t>(engine_pool which, std::type_identity<pool_t>) {
        if (auto* pool = static_cast<pool_t*>(pools[which].pool)) { visit(static_cast<size_t>(which), *pool); }
    };
    one(engine_pool::references, std::type_identity<detail::holder_block_pool<reference_holder, 256>>());
    one(engine_pool::host_holders, std::type_identity<detail::holder_block_pool<host_holder, 1024>>());
    one(engine_pool::vec_nodes, std::type_identity<detail::holder_block_pool<script_vec_node, 1024>>());
    one(engine_pool::arrays, std::type_identity<detail::holder_block_pool<script_array, 1024>>());
    one(engine_pool::maps, std::type_identity<detail::holder_block_pool<script_map, 1024>>());
    one(engine_pool::strings, std::type_identity<detail::holder_block_pool<script_string, 1024>>());
    one(engine_pool::instances, std::type_identity<detail::instance_block_pool>());
}

void script_value::own_block_pools(detail::block_pool_set& pools) noexcept {
    each_block_pool(pools, [](size_t, auto& pool) { pool.owner.store(std::this_thread::get_id()); });
}

void script_value::count_block_pools(detail::block_pool_set& pools, size_t* parked, size_t* foreign) noexcept {
    each_block_pool(pools, [parked, foreign](size_t which, auto& pool) {
        parked[which] = pool.parked();
        foreign[which] = pool.foreign.load(std::memory_order_acquire);
    });
}

namespace {
template <typename Handle>
engine* owner_of(const Handle& a_handle) noexcept {
    if (!a_handle) { return nullptr; }
    if constexpr (requires { a_handle->owner(); }) { return a_handle->owner(); } else { return a_handle->owner; }
}
// engine::memory_cap: a copy's fresh node is charged what it holds once filled (raised at the next loop back-edge)
void charge_copied_array(engine* a_engine, script_array& a_node, size_t a_elements) {
    if (a_engine && detail::engine_access::memory_cap_armed(*a_engine)) [[unlikely]] {
        (void)detail::memory_charge_array(detail::engine_access::execution_limits(*a_engine), a_node, a_elements, false);
    }
}
void charge_copied_map(engine* a_engine, script_map& a_map, size_t a_entries) {
    if (a_engine && detail::engine_access::memory_cap_armed(*a_engine)) [[unlikely]] {
        detail::memory_charge_map(detail::engine_access::execution_limits(*a_engine), a_map, a_entries);
    }
}
void charge_copied_utf8(engine* a_engine, strong_ptr<script_utf8>& a_box) {
    if (a_engine && detail::engine_access::memory_cap_armed(*a_engine)) [[unlikely]] {
        detail::memory_charge_utf8(detail::engine_access::execution_limits(*a_engine), a_box);
    }
}
JAI_NOINLINE void copy_budget_check(engine* a_engine, size_t a_units) {
    if (detail::charge_work(*a_engine, a_units)) { detail::throw_work_budget(*a_engine); }
}
// A copied container's elements count toward the budget's work count (detail/work_budget.hpp). A copy that finds the budget spent
// leaves as the terminal budget error.
void charge_copy(engine* a_engine, size_t a_units) {
    if (!a_engine) { return; }
    detail::execution_limits& limits = detail::engine_access::execution_limits(*a_engine);
    if (a_units >= detail::k_work_chunk - limits.work_units) [[unlikely]] { copy_budget_check(a_engine, a_units); return; }
    limits.work_units += static_cast<uint32_t>(a_units);
}
// A container of a chunk's elements or more counts them as its loop copies them, a chunk at a time
constexpr size_t k_copy_chunk = static_cast<size_t>(detail::k_work_chunk);
constexpr size_t copy_units_ahead(size_t a_count) noexcept { return a_count < k_copy_chunk ? a_count + 1 : 0; }
JAI_FORCEINLINE void copy_step(engine* a_engine, size_t a_count, size_t a_index) {
    if (a_count >= k_copy_chunk && (a_index & (k_copy_chunk - 1)) == k_copy_chunk - 1) [[unlikely]] { charge_copy(a_engine, k_copy_chunk); }
}
// A typed buffer's copy: one assignment below a chunk of bytes, else run by run with the count between them
template <typename Buffer>
void copy_buffer(Buffer& a_to, const Buffer& a_from, engine* a_engine, size_t a_unit_bytes) {
    const size_t count = a_from.size();
    if (count * a_unit_bytes < k_copy_chunk * detail::k_work_unit_bytes) {
        a_to = a_from;
        return;
    }
    a_to.reserve(count);
    for (size_t at = 0; at < count;) {
        const size_t run = detail::work_meter::run_of(count - at, a_unit_bytes);
        a_to.insert(a_to.end(), a_from.begin() + static_cast<std::ptrdiff_t>(at), a_from.begin() + static_cast<std::ptrdiff_t>(at + run));
        at += run;
        charge_copy(a_engine, run * a_unit_bytes / detail::k_work_unit_bytes);
    }
}
// script_array::assign_buffer with the budget's count
void copy_typed_buffer(script_array& a_to, const script_array& a_from) {
    switch (a_from.kind()) {
        case script_array::kind_t::i64: copy_buffer(a_to.ints(), a_from.ints(), a_from.owner, sizeof(script_int)); break;
        case script_array::kind_t::f64: copy_buffer(a_to.floats(), a_from.floats(), a_from.owner, sizeof(script_float)); break;
        case script_array::kind_t::str: copy_buffer(a_to.strs(), a_from.strs(), a_from.owner, detail::k_work_unit_bytes); break;
        default: copy_buffer(a_to.bytes(), a_from.bytes(), a_from.owner, 1); break;
    }
}
}

script_value script_value::tagged_null() const noexcept {
    script_value result(std::monostate{}, nullptr);
    result.storage_.set_tag(storage_.tag());
    return result;
}

engine* script_value::payload_engine() const noexcept {
    switch (raw_storage_index()) {
        case TYPEID_ARRAY: return owner_of(storage_.get<strong_ptr<script_array>>());
        case TYPEID_MAP: return owner_of(storage_.get<strong_ptr<script_map>>());
        case TYPEID_OBJECT: return owner_of(storage_.get<strong_ptr<object_holder>>());
        case TYPEID_REFERENCE: return storage_.holds_place() ? storage_.place()->owner : owner_of(held_reference());
        case TYPEID_CPP_BOUND: return owner_of(storage_.get<strong_ptr<cpp_bound_holder>>());
        case TYPEID_FUNCTION: return owner_of(storage_.get<strong_ptr<script_function_node>>());
        case TYPEID_PARALLEL_BORROW: {
            if (const script_array* borrowed = parallel_borrow_array()) { return borrowed->owner; }
            if (const auto* record = parallel_object_borrow()) { return record->eng; }
            const script_map* borrowed = parallel_borrow_map();
            return borrowed ? borrowed->owner : nullptr;
        }
        default: return nullptr;
    }
}

strong_ptr<script_value::reference_holder> script_value::acquire_reference_holder(engine* eng) {
    auto result = jai::detail::holder_block_pool<reference_holder, 256>::acquire_from(eng, detail::engine_pool::references);
    result->owner = eng;
    return result;
}

static_assert(jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_string> &&
              jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_array> &&
              jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_map> &&
              jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_function_node> &&
              jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_vec_node>,
              "unchecked_copy_over_trivial counts any of these handles as an object's");
static_assert(jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<script_value::host_holder> &&
              jai::detail::cb_storage_offset<script_value::object_holder> == jai::detail::cb_storage_offset<class_instance>,
              "an object value's handle finds its holder's control block where the holder's own family put it");

strong_ptr<script_value::object_holder> script_value::acquire_object_holder(engine* eng) {
    auto result = jai::detail::holder_block_pool<host_holder, 1024>::acquire_from(eng, detail::engine_pool::host_holders);
    result->set_owner(eng);
    return jai::detail::adopt_pooled<object_holder>(static_cast<object_holder*>(result.release()));
}

strong_ptr<script_value::object_holder> script_value::instance_storage(strong_ptr<class_instance> instance) noexcept {
    class_instance* raw = instance.release();
    return raw ? jai::detail::adopt_pooled<object_holder>(static_cast<object_holder*>(raw)) : strong_ptr<object_holder>();
}

void script_value::object_holder::last_release(object_holder* holder, jai::detail::control_block_base* cb) noexcept {
    if (holder->is_instance()) {
        detail::release_last_instance(holder->unchecked_instance());
    } else {
        host_holder::end(static_cast<host_holder*>(holder), cb);
    }
}

void script_value::host_holder::end(host_holder* holder, jai::detail::control_block_base* cb) noexcept {
    holder->~host_holder();
    if (cb->drop_weak() == 0 && cb->strong_count == 0) { cb->dealloc_fn(cb); }
}

strong_ptr<script_vec_node> script_value::acquire_vec_node(engine* eng) {
    return jai::detail::holder_block_pool<script_vec_node, 1024>::acquire_from(eng, detail::engine_pool::vec_nodes);
}

strong_ptr<script_utf8> script_value::fresh_utf8_box(std::string bytes) { return jai::detail::make_homed_plain<script_utf8>(std::move(bytes)); }

void script_map::note_grown(size_t a_entries) noexcept {
    if (owner && detail::engine_access::memory_cap_armed(*owner)) [[unlikely]] {
        detail::memory_charge_map(detail::engine_access::execution_limits(*owner), *this, a_entries);
    }
}

void script_array::note_grown() noexcept {
    ++elem_version;
    if (owner && detail::engine_access::memory_cap_armed(*owner)) [[unlikely]] {
        (void)detail::memory_charge_array(detail::engine_access::execution_limits(*owner), *this, size(), false);
    }
}

strong_ptr<script_string> script_value::acquire_string_box(engine* eng, script_string&& text) {
    strong_ptr<script_string> result = jai::detail::holder_block_pool<script_string, 1024>::acquire_from(eng, detail::engine_pool::strings, std::move(text));
    if (eng && detail::engine_access::memory_cap_armed(*eng)) [[unlikely]] { detail::memory_charge_string(detail::engine_access::execution_limits(*eng), result); }
    return result;
}

bool script_value::string_box_pooled(const strong_ptr<script_string>& box) noexcept {
    return box && jai::detail::cb_from_object(box.get())->dealloc_fn == &jai::detail::holder_block_pool<script_string, 1024>::return_block;
}

void script_value::unshare_vec_node(engine* eng) {
    strong_ptr<script_vec_node>& node = storage_.vec_node();
    auto fresh = acquire_vec_node(eng);
    *fresh = *node;
    node = std::move(fresh);
}

script_value script_value::make_cell_reference(script_value&& boxed, engine* eng) {
    static_assert(sizeof(script_value) == reference_holder::cell_storage_size &&
                  alignof(script_value) <= 8, "cell inline storage must fit a script_value");
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, boxed.get_type_info()));
    auto ref = acquire_reference_holder(eng);
    new (ref->cell_storage) script_value(std::move(boxed));
    ref->has_cell = true;
    v.storage_ = ref;
    return v;
}

struct script_value::cell_cycle_registry {
    std::vector<jai::weaker_ptr<reference_holder>> deferred;
    size_t sweep_at = 64;
    bool sweeping = false;
    static void teardown(void* p) { delete static_cast<cell_cycle_registry*>(p); }

    static cell_cycle_registry* of(engine& eng) { return static_cast<cell_cycle_registry*>(detail::engine_access::cell_cycle_registry_slot(eng)); }
    static void list(engine& eng, const strong_ptr<reference_holder>& holder) {
        void*& slot = detail::engine_access::cell_cycle_registry_slot(eng);
        if (!slot) {
            slot = new cell_cycle_registry();
            detail::engine_access::set_cell_cycle_registry_teardown(eng, &cell_cycle_registry::teardown);
        }
        of(eng)->deferred.emplace_back(holder);
    }
    // The cells listed from `first` on that still live, as handles; they leave the list
    std::vector<script_value> take(size_t first, engine* eng) {
        std::vector<script_value> out;
        for (size_t i = first; i < deferred.size(); ++i) {
            if (auto holder = deferred[i].lock()) {
                script_value v(std::monostate{}, eng);
                v.storage_ = std::move(holder);
                out.push_back(std::move(v));
            }
        }
        if (first < deferred.size()) deferred.resize(first);
        return out;
    }
};

bool script_value::holds_cell(const script_value& v) noexcept {
    if (v.raw_storage_index() != TYPEID_REFERENCE || v.storage_.holds_place()) return false;   // a place's frame holds no cell
    const auto& holder = v.held_reference();
    return holder && holder->plain_cell();
}

bool script_value::is_shared_cell(const script_value& v) noexcept { return holds_cell(v) && v.held_reference().use_count() > 1; }

size_t script_value::reference_holders(const script_value& v) noexcept {
    if (v.raw_storage_index() != TYPEID_REFERENCE) return 0;
    const auto& holder = v.held_reference();
    return holder ? holder.use_count() : 0;
}

// The cells, functions, definitions and capture environments some values reach, each with the handles counted from inside: one with
// more handles than those is held from outside (live), and so is all it reaches
struct script_value::cell_graph {
    enum : uint8_t { node_cell, node_function, node_definition, node_environment };
    struct node { const void* key; size_t count; size_t internal; uint32_t held; uint32_t first_edge; uint32_t edge_count; uint8_t kind; bool live; bool entered; };
    std::vector<node> nodes;
    std::vector<uint32_t> edges;
    std::optional<std::unordered_map<const void*, uint32_t>> index;   // past a few dozen nodes
    std::vector<const script_value*> pending;

    uint32_t find(const void* key) const {
        if (index) {
            auto it = index->find(key);
            return it == index->end() ? UINT32_MAX : it->second;
        }
        for (uint32_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].key == key) return i;
        }
        return UINT32_MAX;
    }
    // one more handle: a root's, or an edge of the node being walked
    void reach(const void* key, size_t count, uint8_t kind, bool root, bool enter = false) {
        uint32_t id = find(key);
        if (id == UINT32_MAX) {
            id = static_cast<uint32_t>(nodes.size());
            nodes.push_back({key, count, 0, 0, 0, 0, kind, false, false});
            if (index) {
                index->emplace(key, id);
            } else if (nodes.size() > 32) {
                index.emplace();
                for (uint32_t i = 0; i < nodes.size(); ++i) index->emplace(nodes[i].key, i);
            }
        }
        if (root) {
            ++nodes[id].held;
            nodes[id].entered |= enter;
        } else {
            ++nodes[id].internal;
            edges.push_back(id);
        }
    }
    // An object whose death runs code may call a closure it holds, which reads what the closure captured: it counts as outside, unless it
    // is the dying variable's own object or a member of it (they die in its cell)
    void enter_object(const strong_ptr<object_holder>& holder, bool own) {
        if (!holder || !holder->is_instance() || holder.use_count() != 1 || holder->object_use_count() != 1) return;
        const auto* instance = static_cast<const class_instance*>(holder->unchecked_instance());
        if (!own && (instance->destructor_armed() || instance->has_native_cpp())) return;
        instance->for_each_field([&](uint64_t, const script_value& field) { pending.push_back(&field); });
    }
    // enter: what a container or an object nothing else holds holds is `from`'s own too
    void reach_value(const script_value& from, bool root, bool enter, bool own = false) {
        own = own && from.raw_storage_index() == TYPEID_OBJECT;
        pending.push_back(&from);
        while (!pending.empty()) {
            const script_value& v = *pending.back();
            pending.pop_back();
            switch (v.raw_storage_index()) {
                case TYPEID_REFERENCE:
                    if (holds_cell(v)) reach(v.held_reference().get(), v.held_reference().use_count(), node_cell, root, enter);
                    break;
                case TYPEID_FUNCTION:
                    if (const auto& fn = *v.storage_.get_if<TYPEID_FUNCTION>()) reach(fn.get(), fn.use_count(), node_function, root);
                    break;
                case TYPEID_ARRAY: {
                    if (!enter || !detail::uniquely_held(v)) break;
                    const script_array& elements = *v.unchecked_get_array_storage();
                    if (elements.kind() == script_array::kind_t::obj && !elements.is_inline()) {
                        for (const obj_slot& element : elements.objs()) enter_object(element.handle, own);
                    } else if (elements.kind() == script_array::kind_t::hetero) {
                        for (const script_value& element : elements.values()) pending.push_back(&element);
                    }
                    break;
                }
                case TYPEID_MAP:
                    if (!enter || !detail::uniquely_held(v)) break;
                    v.unchecked_get_map_storage()->for_each_unordered([&](const auto& entry) { pending.push_back(&entry.second); });
                    break;
                case TYPEID_OBJECT:
                    if (enter) enter_object(v.unchecked_object_handle(), own);
                    break;
                default: break;
            }
        }
    }
    void walk(bool first_dies = false) {
        for (uint32_t i = 0; i < nodes.size(); ++i) {
            nodes[i].first_edge = static_cast<uint32_t>(edges.size());
            const void* key = nodes[i].key;
            switch (nodes[i].kind) {
                case node_cell: {
                    auto* holder = static_cast<const reference_holder*>(key);
                    if (holder->plain_cell()) reach_value(*holder->cell(), false, nodes[i].entered, first_dies && i == 0);
                    break;
                }
                case node_function: {
                    auto* fn = const_cast<script_function*>(static_cast<const script_function*>(key));
                    const auto* thunk = fn->target<script_callable_thunk>();
                    if (thunk && thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn) {
                        reach(thunk->payload.fn.get(), thunk->payload.fn.use_count(), node_definition, false);
                    }
                    break;
                }
                case node_definition: {
                    const auto* definition = static_cast<const script_defined_function*>(key);
                    if (const auto& env = definition->closure_env) reach(env.get(), env.use_count(), node_environment, false);
                    if (definition->converted()) {
                        for (size_t k = 0; k < definition->captures_storage.size(); ++k) { reach_value(definition->captures_storage.at(k), false, false); }
                        if (const auto& twin = definition->captures_storage.environment_twin) reach(twin.get(), twin.use_count(), node_definition, false);
                    }
                    if (definition->captures_this) { reach_value(definition->captured_this, false, false); }
                    break;
                }
                case node_environment: {
                    for (const script_value& v : static_cast<const environment*>(key)->own_values()) reach_value(v, false, false);
                    break;
                }
            }
            nodes[i].edge_count = static_cast<uint32_t>(edges.size()) - nodes[i].first_edge;
        }
        std::vector<uint32_t> work;
        for (uint32_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].count != nodes[i].internal + nodes[i].held) {
                nodes[i].live = true;
                work.push_back(i);
            }
        }
        while (!work.empty()) {
            const uint32_t i = work.back();
            work.pop_back();
            for (uint32_t e = nodes[i].first_edge; e < nodes[i].first_edge + nodes[i].edge_count; ++e) {
                if (!nodes[edges[e]].live) {
                    nodes[edges[e]].live = true;
                    work.push_back(edges[e]);
                }
            }
        }
    }
};

void script_value::end_shared_slot(script_value* slots, size_t slot, const std::vector<scope_slot>& scope, engine* eng) {
    const script_value cell = std::move(slots[slot]);
    if (!eng || detail::engine_access::parallel_region_active(*eng)) return;
    const auto held_below = [slots](const script_value& v, size_t top) {
        for (size_t i = 0; i < top; ++i) {
            if (holds_cell(slots[i]) && slots[i].held_reference().get() == v.held_reference().get()) return true;
        }
        return false;
    };
    if (held_below(cell, slot)) return;   // a reference dies: the local it names does at its own turn
    const auto leads = [](const script_value& v) { return (holds_cell(v) ? *v.held_reference()->cell() : v).raw_storage_index() == TYPEID_FUNCTION; };
    const bool functions = leads(cell) || std::any_of(scope.begin(), scope.end(), [&](const scope_slot& s) { return leads(slots[s.slot]); });
    cell_graph graph;
    const auto held_outside = [&](bool enter) {
        graph = {};
        graph.reach_value(cell, true, enter);
        for (const scope_slot& s : scope) {
            const script_value& v = slots[s.slot];
            graph.reach_value(v, true, enter && !s.reference && !(holds_cell(v) && held_below(v, s.slot)));
        }
        graph.walk(true);
        return graph.nodes.front().live;
    };
    if ((!functions || held_outside(false)) && held_outside(true)) {   // the containers are walked only for a holder still missing
        if (graph.nodes.front().internal > 0) cell_cycle_registry::list(*eng, cell.held_reference());
        return;
    }
    script_value* value = cell.held_reference()->cell();
    if (value->raw_storage_index() == TYPEID_OBJECT && detail::uniquely_held(*value)) {
        const strong_ptr<class_instance> object = value->unchecked_object_handle()->unchecked_instance()->strong_from_this();
        class_definition::destroy_in_cell(*object);
    }
    script_value dying = std::move(*value);
}

size_t script_value::listed_cells(engine* eng) noexcept {
    const auto* registry = eng ? cell_cycle_registry::of(*eng) : nullptr;
    return registry ? registry->deferred.size() : 0;
}

void script_value::recheck_cells(size_t first, engine* eng) {
    auto* registry = eng ? cell_cycle_registry::of(*eng) : nullptr;
    if (registry && registry->deferred.size() > first) release_cell_cycles(registry->take(first, eng), eng);
}

// Trial deletion over listed cells and what they reach: a cell nothing outside reaches is held only by the cycle, and clearing its
// value lets the cycle die; a live one in a cycle is listed again
void script_value::release_cell_cycles(std::vector<script_value> cells, engine* eng) {
    if (cells.empty() || detail::engine_access::parallel_region_active(*eng)) return;
    cell_graph graph;
    for (const script_value& cell : cells) graph.reach(cell.held_reference().get(), cell.held_reference().use_count(), cell_graph::node_cell, true, true);
    graph.walk();
    std::vector<script_value> trash;
    for (const cell_graph::node& n : graph.nodes) {
        if (n.kind == cell_graph::node_cell && !n.live) {
            auto* holder = const_cast<reference_holder*>(static_cast<const reference_holder*>(n.key));
            if (holder->plain_cell()) trash.push_back(std::move(*holder->cell()));
        }
    }
    for (const script_value& cell : cells) {
        cell_graph::node& n = graph.nodes[graph.find(cell.held_reference().get())];
        if (n.live && std::exchange(n.internal, 0) > 0) cell_cycle_registry::list(*eng, cell.held_reference());   // once, however often it was listed
    }
    trash.clear();
    cells.clear();
    auto* registry = cell_cycle_registry::of(*eng);
    if (registry && !registry->sweeping && registry->deferred.size() >= registry->sweep_at) {
        registry->sweeping = true;
        release_cell_cycles(registry->take(0, eng), eng);
        registry->sweep_at = std::max<size_t>(64, registry->deferred.size() * 2);
        registry->sweeping = false;
    }
}

void script_value::release_deferred_cell_cycles(engine* eng) {
    auto* registry = cell_cycle_registry::of(*eng);
    if (!registry) return;
    registry->sweeping = true;
    release_cell_cycles(registry->take(0, eng), eng);
    detail::engine_access::cell_cycle_registry_slot(*eng) = nullptr;
    delete registry;
}

script_value script_value::make_map_entry_reference(const strong_ptr<script_map>& map_storage, const script_value& key,
                                                    const script_value* entry, engine* eng, type_info_ptr value_type) {
    if (!map_storage) {
        throw runtime_error("Cannot create reference to null map");
    }
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, entry ? entry->get_type_info() : nullptr));
    auto ref = acquire_reference_holder(eng);
    new (ref->cell_storage) script_value(key.is_reference() && !key.withheld() ? key.deref() : key);
    ref->has_map_key = true;
    ref->container_map = map_storage;
    ref->container_element_type = value_type;
    if (entry) {
        // the entry the caller just found or inserted: its first touch does not run the key's operators again
        const script_map::entry_memo memo = map_storage->memo_at(entry);
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
        if (!map_storage->holds_entry_value(memo.e, entry)) {
            std::fprintf(stderr, "make_map_entry_reference: the value is no live entry's of its map\n");
            std::abort();
        }
#endif
        ref->map_memo_gen = memo.gen;
        ref->map_memo_entry = memo.e;
    }
    v.storage_ = ref;
    return v;
}

void inline_values_choose(script_array& a_node, const type_info* a_element, engine* a_engine);   // inline_values.cpp

// The declared element type IS the representation: int/float element types mint
// raw-buffer nodes, array<var> (null element type) the script_value vector. The
// airtight tag is what makes this sound.
script_array::kind_t array_element_kind(const type_info* a_element) {
    if (!a_element) { return script_array::kind_t::hetero; }
    switch (a_element->base_type) {
        case script_value_type::jai_int_type:
            return !a_element->is_byte_element() ? script_array::kind_t::i64
                 : a_element->is_signed ? script_array::kind_t::i8 : script_array::kind_t::u8;
        case script_value_type::jai_float_type: return script_array::kind_t::f64;
        case script_value_type::jai_bool_type: return script_array::kind_t::b8;
        case script_value_type::jai_char_type: return script_array::kind_t::c8;
        case script_value_type::jai_string_type: return script_array::kind_t::str;
        case script_value_type::jai_object_type: return a_element->is_enum ? script_array::kind_t::hetero : script_array::kind_t::obj;
        default: return script_array::vec_kind_of(a_element->base_type);
    }
}

script_value script_value::make_array(type_info_ptr element_type, engine* eng) { return make_array(std::move(element_type), eng, script_array::k_first_room); }

script_value script_value::make_array(type_info_ptr element_type, engine* eng, size_t room) {
    if (!eng) {
        throw runtime_error("Cannot create array with null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_array(*eng, element_type));
    const script_array::kind_t node_kind = array_element_kind(element_type.get());

    // Create node with small default capacity to avoid first few reallocations
    auto node = jai::detail::holder_block_pool<script_array, 1024>::acquire_from(eng, detail::engine_pool::arrays, node_kind);
    node->owner = eng;
    if (node_kind == script_array::kind_t::obj) { inline_values_choose(*node, element_type.get(), eng); }
    if (room) { node->reserve(room); }
    charge_copied_array(eng, *node, 0);
    v.storage_ = node;
    return v;
}

script_value script_value::make_map(type_info_ptr keyType, type_info_ptr valueType, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create map with null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_map(*eng, keyType, valueType));
    auto map = jai::detail::holder_block_pool<script_map, 1024>::acquire_from(eng, detail::engine_pool::maps, eng);
    charge_copied_map(eng, *map, 0);
    v.storage_ = std::move(map);
    return v;
}

namespace {
// a type's name as the engine's interned text: read by the interned id the caller already holds (an index, no hash), interning only
// when the id is missing or names other text
std::string_view interned_type_text(engine* eng, std::string_view name, uint64_t type_id) {
    auto* symbols = detail::engine_access::get_symbolizer(*eng);
    if (type_id != UINT64_MAX) {
        const std::string_view text = symbols->get_string(type_id);
        if (text == name) { return text; }
    }
    return symbols->intern_with_view(name).second;
}
}

script_value script_value::make_object(std::string_view type_name, detail::object_ref data, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create object with null engine pointer");
    }

    uint64_t type_id = detail::engine_access::get_symbolizer(*eng)->intern(type_name);
    return make_object(type_name, type_id, std::move(data), eng);
}

script_value script_value::make_object(std::string_view type_name, uint64_t type_id, detail::object_ref data, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create object with null engine pointer");
    }
    // the registry's class names the object: a type_info::make_object() temporary would die before the value
    auto class_def = detail::engine_access::get_class_definition(*eng, type_id);
    if (!class_def) {
        throw runtime_error("Cannot create object of unregistered class '" + std::string(type_name) +
            "'. Classes must be registered with engine.register_class() before instantiation.");
    }

    script_value v(std::monostate{}, eng);
    v.set_stamp(class_def->get_type_info());

    if (data.is_instance()) {
        strong_ptr<class_instance> instance = data.instance();
        if (instance->type_id() == UINT64_MAX) { instance->set_type(interned_type_text(eng, type_name, type_id), type_id); }
        v.storage_ = instance_storage(std::move(instance));
        return v;
    }
    auto obj = acquire_object_holder(eng);
    obj->set_type(interned_type_text(eng, type_name, type_id), type_id);
    obj->hold(std::move(data));
    v.storage_ = obj;
    return v;
}

namespace detail {
void release_last_instance(class_instance* instance) noexcept {
    JAI_SP_CENSUS_FREED(instance);
    strong_last_release<class_instance>::run(instance, cb_from_object(instance));
}

std::string_view instance_type_name(engine* eng, uint64_t id) noexcept {
    return eng && id != UINT64_MAX ? engine_access::get_symbolizer(*eng)->get_string(id) : std::string_view();
}

#ifndef NDEBUG
void check_instance_type_identity(engine* eng, std::string_view name, uint64_t id) noexcept {
    const bool unnamed = id == UINT64_MAX || !eng;
    assert((unnamed ? name.empty() : engine_access::get_symbolizer(*eng)->get_string(id) == name) && "an instance's type id names its type name");
}
#endif
}

script_value script_value::make_class_object(const class_definition& cd, strong_ptr<class_instance> data, engine* eng) {
    script_value v(std::monostate{}, eng);
    v.set_stamp(cd.get_type_info());
    v.storage_ = instance_storage(std::move(data));
    return v;
}

script_value script_value::make_coroutine_handle(uint64_t type_id, std::shared_ptr<void> handle, engine* eng) {
    script_value v(std::monostate{}, eng);
    auto obj = acquire_object_holder(eng);
    obj->set_type(interned_type_text(eng, "coroutine", type_id), type_id);
    obj->hold(std::move(handle));
    obj->mark_coroutine_handle();
    v.storage_ = obj;
    return v;
}

script_value script_value::make_cpp_object(std::string_view type_name, uint64_t type_id, std::shared_ptr<void> data, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create cpp_object with null engine pointer");
    }

    // CRITICAL: Get persistent type_info from class registry (fast O(1) lookup by type_id)

    auto class_def = detail::engine_access::get_class_definition(*eng, type_id);
    if (!class_def) {
        throw runtime_error("Cannot create cpp_object of unregistered class '" + std::string(type_name) +
            "'. Classes must be registered with engine.register_class() before instantiation.");
    }

    script_value v(std::monostate{}, eng);
    v.set_stamp(class_def->get_type_info());

    auto obj = acquire_object_holder(eng);
    obj->set_type(interned_type_text(eng, type_name, type_id), type_id);
    obj->hold(data);
    v.storage_ = obj;
    return v;
}

script_value script_value::make_cpp_reference(std::string_view type_name, uint64_t type_id, void* object,
                                              std::weak_ptr<void> owner, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create cpp_reference with null engine pointer");
    }
    auto class_def = detail::engine_access::get_class_definition(*eng, type_id);
    if (!class_def) {
        throw runtime_error("Cannot create cpp_reference of unregistered class '" + std::string(type_name) + "'");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(class_def->get_type_info());
    auto obj = acquire_object_holder(eng);
    obj->set_type(interned_type_text(eng, type_name, type_id), type_id);
    obj->bind_object(object);
    obj->set_weak_data(std::move(owner));
    v.storage_ = obj;
    return v;
}

script_value script_value::make_bound_object(const class_definition& cd, void* object, engine* eng) {
    script_value v(std::monostate{}, eng);
    auto obj = acquire_object_holder(eng);
    obj->set_type(cd.interned_name(), cd.interned_name_id());
    obj->bind_object(object);
    type_info* const own = cd.get_type_info().get();   // a class bound under a second name keeps its first name's
    v.set_stamp(own && own->id == obj->type_id() ? own : detail::engine_access::get_type_info_object(*eng, obj->type_id()));
    v.storage_ = std::move(obj);
    return v;
}

script_value script_value::make_empty_weak_ptr(type_info_ptr weak_ptr_type, engine* eng) {
    script_value v(std::monostate{}, eng);
    if (weak_ptr_type) {
        v.set_stamp(weak_ptr_type);
    } else if (eng) {
        v.set_stamp(detail::engine_access::get_type_info_weak_ptr(*eng, nullptr));
    }
    v.storage_ = jai::weaker_ptr<object_holder>();
    return v;
}

script_value script_value::make_invalid(engine* eng) {
    script_value val(std::monostate{}, eng);  // Start with null
    val.storage_ = invalid_tag{};  // Change to invalid
    if (eng) {
        val.set_stamp(detail::engine_access::get_type_info_invalid(*eng));  // Set proper type info
    }
    return val;
}

script_value script_value::make_weak_instance(const script_value& instance, engine* eng) {
    const script_value& object = instance.deref();
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_weak_ptr(*eng, object.get_type_info()));
    v.storage_ = jai::weaker_ptr<object_holder>(object.get_object_holder());
    return v;
}

checked_result<script_value> script_value::make_weak_ptr(const script_value& value, engine* eng) {
    if (!eng) {
        return checked_result<script_value>(
            make_error_code(runtime_error_code::unsupported_operation),
            "Cannot create weak_ptr with null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    const type_info_ptr held = value.get_type_info();   // a shared_ptr<T> handle downgrades to weak_ptr<T>
    v.set_stamp(detail::engine_access::get_type_info_weak_ptr(*eng, held && held->base_type == script_value_type::jai_shared_ptr_type ? held->element_type().get() : held.get()));

    // Only accept shared_ptr types for weak_ptr creation
    // Regular objects have value semantics and get cloned when passed as parameters,
    // so creating a weak_ptr from them doesn't work correctly
    if (value.type() == script_value_type::jai_shared_ptr_type) {
        auto holder = value.get_object_holder();
        if (!holder) {
            return checked_result<script_value>(
                make_error_code(runtime_error_code::unsupported_operation),
                "Failed to get object_holder from script_value");
        }

        jai::weaker_ptr<object_holder> weak = holder;
        v.storage_ = weak;
    } else if (value.type() == script_value_type::jai_object_type) {
        return checked_result<script_value>(
            make_error_code(runtime_error_code::type_mismatch),
            "Cannot create weak_ptr from a value-semantic object. Use shared_ptr<T> to enable reference semantics: auto obj = shared_ptr<T>(...); auto weak = weak_ptr<T>(obj);");
    } else {
        return checked_result<script_value>(
            make_error_code(runtime_error_code::type_mismatch),
            "weak_ptr can only be created from shared_ptr<T>");
    }

    return checked_result<script_value>(v);
}

type_info* script_value::element_reference_type(const script_array& container, size_t index, engine& eng) {
    type_info_ptr referent_tag;
    if (container.is_typed()) {
        switch (container.kind()) {
            case script_array::kind_t::i64:
            case script_array::kind_t::u8:
            case script_array::kind_t::i8: referent_tag = detail::engine_access::get_type_info_int(eng); break;
            case script_array::kind_t::f64: referent_tag = detail::engine_access::get_type_info_float(eng); break;
            case script_array::kind_t::b8: referent_tag = detail::engine_access::get_type_info_bool(eng); break;
            case script_array::kind_t::c8: referent_tag = detail::engine_access::get_type_info_char(eng); break;
            case script_array::kind_t::obj: referent_tag = container.is_inline() ? type_info_ptr(const_cast<type_info*>(container.inline_tag())) : container.object_slot(index).tag; break;
            case script_array::kind_t::v2: case script_array::kind_t::iv2: case script_array::kind_t::v3:
            case script_array::kind_t::iv3: case script_array::kind_t::v4: case script_array::kind_t::rgba:
                referent_tag = detail::engine_access::get_type_info_math(eng, script_array::vec_value_type(container.kind()));
                break;
            default: referent_tag = detail::engine_access::get_type_info_string(eng); break;
        }
    } else {
        referent_tag = container.values()[index].get_type_info();
    }
    return detail::engine_access::get_type_info_reference(eng, referent_tag);
}

script_value script_value::make_element_reference(const strong_ptr<script_array>& container, size_t index,
                                                  engine* eng, type_info_ptr element_type) {
    if (!container || index >= container->size_inline()) {
        throw runtime_error("Cannot create reference to out-of-range array element");
    }
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(element_reference_type(*container, index, *eng));
    auto ref = acquire_reference_holder(eng);
    ref->container_element_type = element_type;
    ref->container = container;          // the node outlives the reference; its owners decide when the elements die
    ref->container_index = index;
    v.storage_ = ref;
    return v;
}

script_value script_value::make_removed_element_reference(const strong_ptr<script_array>& container, size_t index,
                                                          engine* eng, type_info_ptr element_type) {
    if (!container || !eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, element_type));
    auto ref = acquire_reference_holder(eng);
    ref->container_element_type = element_type;
    ref->container = container;
    ref->container_index = index;
    ref->mark_view_gone(reference_holder::view_removed);
    v.storage_ = ref;
    return v;
}

// a_key: the program's object, as a map's key: its address stands for the index and its type for the reference's, so the map orders and finds it as that object
script_value script_value::make_withheld_reference(type_info_ptr type, engine* eng, const void* a_key) {
    script_value result = make_removed_element_reference(jai::detail::make_homed_plain<script_array>(), 0, eng, type);
    result.held_reference()->view_state = reference_holder::view_withheld;
    if (a_key) {
        result.held_reference()->container_index = reinterpret_cast<size_t>(a_key);
        result.set_stamp(type.get());
    }
    return result;
}

bool script_value::withheld() const noexcept {
    return raw_storage_index() == TYPEID_REFERENCE && !holds_place() && get_reference_holder() && get_reference_holder()->view_state == reference_holder::view_withheld;
}

script_value script_value::make_field_reference(strong_ptr<class_instance> owner, uint64_t field_id,
                                                engine* eng, type_info_ptr field_type) {
    if (!owner) {
        throw runtime_error("Cannot create reference to null");
    }
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    script_value* field_value = owner->find_field_value(field_id);
    if (!field_value) {
        throw runtime_error("Reference to a removed field");
    }
    return make_field_reference(std::move(owner), field_id, eng, std::move(field_type), *field_value);
}

script_value script_value::make_field_reference(strong_ptr<class_instance> owner, uint64_t field_id,
                                                engine* eng, type_info_ptr field_type, const script_value& field_value,
                                                uint32_t field_slot) {
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, field_value.get_type_info()));
    auto ref = acquire_reference_holder(eng);
    if (field_slot != UINT32_MAX) {
        if (const class_definition* cd = owner->get_class_definition()) {
            ref->field_class = cd;
            ref->field_class_epoch = cd->field_shape_epoch();
            ref->field_slot = field_slot;
        }
    }
    owner->note_field_ref_minted();
    ref->owner_instance = owner.get();
    ref->field_id = field_id;
    ref->container_element_type = std::move(field_type);
    ref->owner_shared = std::move(owner);          // pins the instance for the reference's lifetime
    v.storage_ = std::move(ref);
    return v;
}

void script_value::pin_root_cell(script_value& reference, const script_value& base_slot) {
    if (base_slot.raw_storage_index() != TYPEID_REFERENCE || reference.raw_storage_index() != TYPEID_REFERENCE) { return; }
    reference_holder* base = base_slot.held_reference().get();
    reference_holder* holder = reference.held_reference().get();
    if (base && holder && base != holder && base->plain_cell() && !holder->root_cell) {
        holder->root_cell = detail::strong_from_object(base);
    }
}

void script_value::pin_element_root(script_value& reference, const strong_ptr<script_array>& root, const strong_ptr<script_array>& parent,
                                    size_t parent_index) {
    auto holder = reference.get_reference_holder();
    if (!holder || !root || holder->elem_root || holder->container == root) {
        return;   // a direct element reference on root already counts
    }
    holder->elem_root = root;
    if (parent && holder->owner_instance && !holder->container && !holder->elem_parent) {
        holder->elem_parent = parent;
        holder->elem_parent_index = parent_index;
    }
}

script_value script_value::make_object_view(const script_value& handle, engine* eng) {
    const type_info_ptr handle_tag = handle.get_type_info();
    const type_info_ptr object_tag = handle_tag && handle_tag->base_type == script_value_type::jai_shared_ptr_type ? handle_tag->element_type() : handle_tag;
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, object_tag));
    auto ref = acquire_reference_holder(eng);
    new (ref->cell_storage) script_value(handle);
    if (object_tag) { ref->cell()->set_type_info(object_tag); }
    ref->object_view = true;
    ref->container_element_type = object_tag;
    v.storage_ = std::move(ref);
    return v;
}

bool script_value::repoint_object_view(script_value& view, const script_value& handle, engine* eng) {
    return handle.raw_storage_index() == TYPEID_OBJECT && repoint_object_view(view, handle.unchecked_object_handle(), handle.type_info_raw(), eng);
}

bool script_value::repoint_object_view(script_value& view, const script_array& handles, size_t index, engine* eng) {
    if (handles.kind() == script_array::kind_t::hetero) { return repoint_object_view(view, handles.values()[index], eng); }
    if (handles.kind() != script_array::kind_t::obj || handles.is_inline()) { return false; }
    const obj_slot& slot = handles.boxed_objs()[index];
    return repoint_object_view(view, slot.handle, slot.tag.get(), eng);
}

bool script_value::repoint_object_view(script_value& view, const strong_ptr<object_holder>& object, const type_info* handle_tag, engine* eng) {
    if (view.raw_storage_index() != TYPEID_REFERENCE || view.holds_place()) { return false; }
    const strong_ptr<reference_holder>& holder = view.held_reference();
    if (!holder || holder.use_count() != 1 || !holder->object_borrowed || !object || !handle_tag || handle_tag->base_type != script_value_type::jai_shared_ptr_type) { return false; }
    const type_info_ptr object_tag = handle_tag->element_type();
    if (!object_tag) { return false; }
    if (object_tag.get() != holder->container_element_type.get()) {
        holder->container_element_type = object_tag;
        holder->cell()->set_type_info(object_tag);
        view.set_stamp(detail::engine_access::get_type_info_reference(*eng, object_tag));
    }
    strong_ptr<object_holder>& named = holder->cell()->storage_.get<strong_ptr<object_holder>>();
    (void)named.release();   // a borrowed handle has no count to give back
    named = object;
    (void)jai::detail::cb_from_object(object.get())->drop_strong();
    holder->owner_weak = object;
    return true;
}

// A reference made while an expression runs lives no longer than its full-expression and holds what it reaches like the
// temporary it reads; a binding (a reference variable, parameter or loop variable) makes it a view: it counts in its
// containers and its container's list from now on, and holds nothing those containers let go of
void script_value::bind_view(const script_value& reference) noexcept {
    if (reference.raw_storage_index() != TYPEID_REFERENCE) { return; }
    reference_holder* holder = reference.held_reference().get();
    if (!holder || holder->range_cursor) { return; }
    if (holder->component_base) {   // a component reads through the reference it holds, which names its storage as itself
        script_value pin(std::monostate{}, holder->owner);
        pin.storage_ = holder->component_base;
        bind_view(pin);
    }
    if (holder->owner_shared) {   // a field reference names its instance from now on, never owns it
        holder->owner_weak = jai::detail::weak_from_object(static_cast<object_holder*>(static_cast<void*>(holder->owner_shared.get())));
        holder->owner_shared.reset();
    }
    if (holder->object_view && !holder->object_borrowed && !holder->owner_weak.owner_identity()) {   // its first binding decides who keeps the object: a later one may count a temporary's hold
        script_value& object = *holder->cell();
        if (object.raw_storage_index() == TYPEID_OBJECT && object.unchecked_object_handle()) {
            strong_ptr<object_holder>& handle = object.storage_.get<strong_ptr<object_holder>>();
            holder->owner_weak = handle;
            if (handle.use_count() > 1) {   // its owner keeps it: the inline value gives its own count back
                (void)jai::detail::cb_from_object(handle.get())->drop_strong();
                holder->object_borrowed = true;
            }
        }
    }
    if (holder->view_linked || (!holder->container && !holder->container_map && !holder->elem_root)) { return; }
    holder->view_linked = true;
    if (holder->container) {
        holder->container->count_elem_ref();
        holder->link_view(holder->container->view_head);
    } else if (holder->container_map) {
        if (script_value& key = *holder->cell(); key.raw_storage_index() == TYPEID_OBJECT && !detail::uniquely_held(key)) {   // a name's object may change: the entry's own key stays
            const script_map& map = *holder->container_map;
            if (const auto* entry = map.recalled(script_map::entry_memo{&map, holder->map_memo_gen, holder->map_memo_entry})) { key = entry->first; }
        }
        ++holder->container_map->live_entry_refs;
        holder->link_view(holder->container_map->view_head);
    } else if (holder->elem_parent) {
        holder->elem_parent->count_elem_ref();   // each handle counts, the root's own too: script_array::partial_release compares with the handles left
        holder->link_view(holder->elem_parent->view_head);
    }
    if (holder->elem_root) { holder->elem_root->count_elem_ref(); }
}

type_info_ptr script_value::cpp_bound_type_info(engine* eng, uint8_t semantic_index) {
    switch (semantic_index) {
        case TYPEID_INT: return detail::engine_access::get_type_info_int(*eng);
        case TYPEID_FLOAT: return detail::engine_access::get_type_info_float(*eng);
        case TYPEID_BOOL: return detail::engine_access::get_type_info_bool(*eng);
        case TYPEID_STRING: return detail::engine_access::get_type_info_string(*eng);
        case TYPEID_CHAR: return detail::engine_access::get_type_info_char(*eng);
        default: return nullptr;
    }
}

script_value script_value::make_referent_reference(const script_value& handle, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    auto holder = handle.get_object_holder();
    if (!holder || !holder->bound_object()) {
        throw runtime_error("Cannot create reference to null");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, handle.stamp()));
    auto ref = acquire_reference_holder(eng);
    ref->property = std::make_unique<property_binding>();
    ref->property->receiver = holder;
    ref->property->receiver_tag = handle.get_type_info();
    ref->property->object_pin = holder->keep_alive();
    ref->property->live_member = true;
    ref->property->referent = holder->bound_object();
    ref->property->referent_class = holder->type_id() != UINT64_MAX ? detail::engine_access::get_class_definition(*eng, holder->type_id()).get() : nullptr;
    new (ref->cell_storage) script_value(handle);
    v.storage_ = ref;
    return v;
}

// an assignment through a reference to a bound object: the operator= the referent's class binds ("="), as C++ calls the class's own
void script_value::reference_holder::store_referent(const script_value& value, engine* eng) {
    const class_definition* def = property->referent_class;
    const uint64_t assign_id = detail::engine_access::get_symbolizer(*eng)->intern("=");
    if (!def || !def->has_method(assign_id)) {
        throw runtime_error("Cannot assign to a reference to '" + (def ? def->get_name() : std::string("object")) + "': its binding has no operator=");
    }
    auto assigned = detail::call_assign_operator(*cell(), def->method_ptr(assign_id), value.deref(), assign_id, eng);
    if (!assigned) {
        throw runtime_error(format_error(assigned, *detail::engine_access::get_symbolizer(*eng)));
    }
}

script_value script_value::make_cpp_member_reference(const script_value& receiver, detail::object_ref object_pin,
                                                     void* address, uint8_t size_and_sign, uint8_t semantic_index,
                                                     uint64_t field_id, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    if (!address || !receiver.get_object_holder()) {
        throw runtime_error("Cannot create reference to null");
    }
    script_value box(std::monostate{}, eng);
    box.set_stamp(cpp_bound_type_info(eng, semantic_index));
    box.storage_ = make_strong<cpp_bound_holder>(address, size_and_sign, semantic_index, eng);
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, box.stamp()));
    auto ref = acquire_reference_holder(eng);
    ref->property = std::make_unique<property_binding>();
    ref->property->receiver = receiver.get_object_holder();
    ref->property->receiver_tag = receiver.get_type_info();
    ref->property->object_pin = std::move(object_pin);
    ref->property->field_id = field_id;
    ref->property->live_member = true;
    new (ref->cell_storage) script_value(std::move(box));
    v.storage_ = ref;
    return v;
}

script_value script_value::make_property_reference(const script_value& receiver, uint64_t field_id, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    if (!receiver.get_object_holder()) {
        throw runtime_error("Cannot create reference to null");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, nullptr));
    auto ref = acquire_reference_holder(eng);
    ref->property = std::make_unique<property_binding>();
    ref->property->receiver = receiver.get_object_holder();
    ref->property->receiver_tag = receiver.get_type_info();
    ref->property->field_id = field_id;
    v.storage_ = ref;
    return v;
}

script_value script_value::make_string_element_reference(const script_value& pin, size_t index, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    if (!pin.get_reference_holder()) {
        throw runtime_error("Cannot create reference to null");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, nullptr));
    auto ref = acquire_reference_holder(eng);
    ref->string_base = pin.held_reference();
    ref->container_index = index;
    v.storage_ = ref;
    return v;
}

script_value script_value::make_component_reference(const script_value& pin, size_t component, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create reference: null engine pointer");
    }
    if (!pin.get_reference_holder()) {
        throw runtime_error("Cannot create reference to null");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, nullptr));
    auto ref = acquire_reference_holder(eng);
    ref->component_base = pin.held_reference();
    ref->container_index = component;
    v.storage_ = ref;
    return v;
}

script_value script_value::make_component_pin(const reference_holder& holder, engine* eng) {
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, nullptr));
    v.storage_ = holder.component_base;
    return v;
}

script_value script_value::make_string_element_pin(const reference_holder& holder, engine* eng) {
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_reference(*eng, nullptr));
    v.storage_ = holder.string_base;
    return v;
}

script_function_node::script_function_node(script_function&& a_function, engine* a_owner) :
    script_function(std::move(a_function)), owner(a_owner), script(target<script_callable_thunk>()) {}

script_value script_value::make_function(const script_function& func, engine* eng) {
    return make_function(script_function(func), eng);
}

script_value script_value::make_function(script_function&& func, engine* eng) {
    if (!eng) {
        throw runtime_error("Cannot create function with null engine pointer");
    }
    script_value v(std::monostate{}, eng);
    v.set_stamp(detail::engine_access::get_type_info_untyped_function(*eng));
    auto node = jai::detail::make_homed_plain<script_function_node>(std::move(func), eng);
    if (detail::engine_access::memory_cap_armed(*eng)) [[unlikely]] { detail::memory_charge_function(detail::engine_access::execution_limits(*eng), node); }
    v.storage_ = std::move(node);
    return v;
}

#ifdef JAISCRIPT_VM_COVERAGE
namespace {
    // the raw indexes whose copy touches a refcount
    inline bool census_refcounted(size_t idx) noexcept {
        return idx != script_value::TYPEID_NULL && idx != script_value::TYPEID_INT && idx != script_value::TYPEID_FLOAT &&
               idx != script_value::TYPEID_CHAR && idx != script_value::TYPEID_BOOL && idx != script_value::TYPEID_INVALID;
    }
}
#endif

script_value::script_value(const script_value& other)
    : storage_(other.storage_) {
    // The variant copy bumps the (immutable) binding box refcount, so copies of bound values remain aliases
    // NOTE: Raw engine* is much faster to copy than weak_ptr (no atomic ops)
#ifdef JAISCRIPT_VM_COVERAGE
    if (census_refcounted(other.raw_storage_index())) { census::hit_at(census::site::value_copy_ctor, JAI_CENSUS_RA(), static_cast<uint32_t>(other.raw_storage_index())); }
#endif
}

// NOTE: Intentionally shallow; the interpreter handles cloning based on JaiScript value/reference semantics.
script_value& script_value::operator=(const script_value& other) {
    if (this != &other) {
#ifdef JAISCRIPT_VM_COVERAGE
        if (census_refcounted(other.raw_storage_index())) { census::hit_at(census::site::value_copy_assign, JAI_CENSUS_RA(), static_cast<uint32_t>(other.raw_storage_index())); }
#endif
        storage_.assign_whole(other.storage_);
    }
    return *this;
}

#ifdef JAISCRIPT_VM_COVERAGE
// The counting clone: the outermost call is one deep-copy event at its caller, with the source's node, whether it was
// uniquely held (uniquely_held's test) and the copied kind; the copy's node is timed to its death
script_value script_value::clone() const {
    const script_value& src = *this;   // a reference is not dereferenced here: a property read would run its getter twice
    const void* node = nullptr;
    bool unique = false;
    census::copied_kind kind = census::copied_kind::other;
    switch (src.raw_storage_index()) {
        case TYPEID_ARRAY: {
            const auto& a = src.unchecked_get_array_storage();
            node = a.get(); unique = a.use_count() == 1;
            kind = a->kind() == script_array::kind_t::obj ? census::copied_kind::array_obj : a->is_typed() ? census::copied_kind::array_typed : census::copied_kind::array_values;
            break;
        }
        case TYPEID_MAP: { const auto& m = src.unchecked_get_map_storage(); node = m.get(); unique = m.use_count() == 1; kind = census::copied_kind::map; break; }
        case TYPEID_OBJECT: {
            const auto& h = src.unchecked_object_handle();
            node = h.get();
            unique = h && h.use_count() == 1 && h->holds_object() && h->object_use_count() == 1;
            const bool shared = src.stamp() && src.stamp()->base_type == script_value_type::jai_shared_ptr_type;
            kind = shared ? census::copied_kind::shared_deep : (h && h->is_instance()) ? census::copied_kind::instance : census::copied_kind::cpp_object;
            break;
        }
        case TYPEID_STRING: kind = census::copied_kind::string; break;
        default: break;
    }
    if (raw_storage_index() == TYPEID_REFERENCE) { kind = census::copied_kind::reference; }
    census::copy_scope scope(census::site::deep_clone, JAI_CENSUS_RA(), node, (unique ? census::k_src_unique : 0u) | census::kind_flag(kind));
    script_value result = clone_uncounted();
    const void* made = nullptr;
    switch (result.raw_storage_index()) {
        case TYPEID_ARRAY: made = result.unchecked_get_array_storage().get(); census::add_weight(result.unchecked_get_array_storage()->size()); break;
        case TYPEID_MAP: made = result.unchecked_get_map_storage().get(); census::add_weight(2 * result.unchecked_get_map_storage()->size()); break;
        case TYPEID_OBJECT: made = result.unchecked_object_handle().get(); break;
        default: break;
    }
    scope.finish(made != node ? made : nullptr);
    return result;
}

script_value script_value::clone_uncounted() const {
#else
script_value script_value::clone() const {
#endif
    detail::deep_copy_work work;
    return clone_level(work, 0);
}

// A worker's own node over this array's elements, listed so the join returns them (script_array::borrow_elements): what it writes lands where the
// program keeps it, and what it counts in the array, or names or views of it, falls on this node. a_lent: script_array::lend_elements
script_value script_value::worker_node(detail::worker_view& a_view, engine* a_engine, bool a_lent) const {
    auto node = jai::detail::make_worker_copy(unchecked_array_node());
    node->owner = a_engine;
    charge_copied_array(a_engine, *node, 0);
    script_value result = tagged_null();
    result.storage_ = node;
    a_view.own_nodes.push_back(result);
    if (!a_lent) {
        node->borrow_elements(*unchecked_array_node());
    } else {
        node->lend_elements(*unchecked_array_node(), a_view);
        charge_copied_array(a_engine, *node, 0);   // its slots are its own
    }
    return result;
}

JAI_NOINLINE void script_value::end_watched_copy(script_value& copy, detail::deep_copy_work& work) const {
    work.met_bound_callable = 0;
    detail::rebind_copied_callables(*this, copy);
}

void script_value::clone_element_into(script_value& dest, detail::deep_copy_work& work, unsigned depth) const {
    if (element_copies_shallow()) {
        dest = *this;
    } else if (depth < detail::k_inline_copy_depth) {
        dest = clone_level(work, depth + 1);
    } else if (depth == detail::k_inline_copy_depth) {
        clone_subtree_into(dest, work);
    } else {
        work.push_back({detail::deep_copy_item::step::value, this, &dest});
    }
}

// Each level pushes its steps reversed, so the back of the list is always the next step the native walk would take
void script_value::clone_subtree_into(script_value& dest, detail::deep_copy_work& outer) const {
    using step = detail::deep_copy_item::step;
    constexpr unsigned stepped = detail::k_inline_copy_depth + 1;
    detail::deep_copy_work work;
    work.watched = outer.watched;
    work.met_bound_callable = outer.met_bound_callable;
    dest = clone_level(work, stepped);
    engine* const eng = payload_engine();
    size_t steps = 0;
    while (!work.empty()) {
        const detail::deep_copy_item item = work.back();
        work.pop_back();
        if ((++steps & (detail::k_work_grain - 1)) == 0) { charge_copy(eng, detail::k_work_grain); }
        switch (item.what) {
            case step::value:
                *static_cast<script_value*>(item.dest) = static_cast<const script_value*>(item.source)->clone_level(work, stepped);
                break;
            case step::entry: {
                const auto& [key, value] = *static_cast<const script_map::value_type*>(item.source);
                auto& copied = *static_cast<script_map*>(item.dest);
                if (value.element_copies_shallow()) {
                    copied.emplace(key.clone_element(), value);
                } else {
                    auto placed = copied.emplace(key.clone_element(), script_value(std::monostate{}, copied.owner));
                    work.push_back({step::value, &value, &placed.first->second});
                }
                break;
            }
            case step::slot: {
                const auto* source = static_cast<const script_array*>(item.source);
                script_value element = source->get(item.index, source->owner);
                static_cast<script_array*>(item.dest)->push(element.element_copies_shallow() ? std::move(element) : element.clone_level(work, stepped));
                break;
            }
            case step::finish:
                static_cast<const class_instance*>(item.source)->finish_deep_copy_level(*static_cast<class_instance*>(item.dest));
                break;
            case step::watched_end:
                if (--work.watched == 0 && work.met_bound_callable != 0) {
                    static_cast<const class_instance*>(item.source)->end_watched_copy(*static_cast<class_instance*>(item.dest), work);
                }
                break;
        }
    }
    outer.met_bound_callable = work.met_bound_callable;
}

script_value script_value::clone_level(detail::deep_copy_work& work, unsigned depth) const {
    // Parallel captured-read borrow: cloning IS the tier-3 materialization boundary
    // (store kernel / explicit clone inside a region). The silent deep clone reads the
    // shared container by const& only - no transient handle copies, no refcount race.
    if (raw_storage_index() == TYPEID_PARALLEL_BORROW) {
        if (const auto* record = parallel_object_borrow()) { return detail::parallel_object_copy(*this, *record); }
        return parallel_detached_copy(payload_engine());
    }

    // shared_ptr<T> is a TYPE MARKER that indicates reference semantics for normal operations,
    // but clone() should perform a deep copy to create an independent instance
    if (stamp() && stamp()->base_type == script_value_type::jai_shared_ptr_type) {
        if (raw_storage_index() != TYPEID_OBJECT) { return *this; }   // an empty handle copies as itself
        auto obj_holder = storage_.get<strong_ptr<object_holder>>();
        if (!obj_holder) {
            throw runtime_error("Cannot clone shared_ptr: null object_holder");
        }

        if (obj_holder->is_instance()) {
            auto new_instance = obj_holder->unchecked_instance()->deep_copy_level(work, depth);
            script_value result = tagged_null();
            result.storage_ = instance_storage(std::move(new_instance));
            return result;
        }

        auto class_def = detail::engine_access::get_class_definition(obj_holder->owner(), obj_holder->type_id());
        if (class_def && class_def->has_copy_function()) {
            auto new_cpp_obj = class_def->copy_object(obj_holder->object());
            if (new_cpp_obj) {
                auto new_holder = acquire_object_holder(obj_holder->owner());
                new_holder->set_type(obj_holder->type_name(), obj_holder->type_id());
                new_holder->hold(new_cpp_obj);

                script_value result = tagged_null();
                result.storage_ = new_holder;
                if (engine* eng = obj_holder->owner(); eng && detail::engine_access::parallel_region_active(*eng)) [[unlikely]] { detail::note_region_made(result, eng); }
                return result;
            }
        }

        throw runtime_error(
            "Cannot clone shared_ptr<" + std::string(obj_holder->type_name()) + ">: type is non-copyable. "
            "Register a copy constructor with dynamic_binder<" + std::string(obj_holder->type_name()) + ">::copy_constructor() "
            "to enable deep copying.");
    }

    script_value result = tagged_null();

    // Use current_type() to check what's actually stored, not the declared type
    switch (current_type()) {
        case script_value_type::jai_array_type: {
            const auto& other_node = *storage_.get<strong_ptr<script_array>>();
            if (other_node.kind() == script_array::kind_t::obj) {
                // object slots keep value semantics: every element deep-clones (shared_ptr
                // elements share, as clone_element already decides), the tag rides along
                const size_t n = other_node.size();
                charge_copy(other_node.owner, copy_units_ahead(n));
                if (other_node.is_inline()) {
                    // scalar cells: the buffer copy is every element's copy
                    for (size_t i = k_copy_chunk - 1; i < n && n >= k_copy_chunk; i += k_copy_chunk) { copy_step(other_node.owner, n, i); }
                    auto copied_node = jai::detail::make_homed_plain<script_array>(other_node);
                    charge_copied_array(other_node.owner, *copied_node, n);
                    result.storage_ = std::move(copied_node);
                    break;
                }
                auto new_node = jai::detail::make_homed_plain<script_array>(script_array::kind_t::obj);
                new_node->owner = other_node.owner;
                charge_copied_array(other_node.owner, *new_node, n);
                new_node->register_class_elements_like(other_node);
                new_node->reserve(n);
                if (depth > detail::k_inline_copy_depth) {
                    // a slot holds the object itself, never a placeholder: each one is a step that copies and pushes it
                    for (size_t i = n; i-- > 0;) { work.push_back({detail::deep_copy_item::step::slot, &other_node, new_node.get(), i}); }
                } else {
                    ++work.watched;   // one element's closure may be bound to another element
                    const strong_ptr<script_array> kept = storage_.get<strong_ptr<script_array>>();   // an element's copy constructor may change or replace the array
                    for (size_t i = 0; i < n && i < other_node.size(); ++i) {
                        script_value element = other_node.get(i, other_node.owner);
                        if (element.element_copies_shallow()) {
                            new_node->push(std::move(element));
                        } else if (depth < detail::k_inline_copy_depth) {
                            new_node->push(element.clone_level(work, depth + 1));
                        } else {
                            script_value copied(std::monostate{}, other_node.owner);
                            element.clone_subtree_into(copied, work);
                            new_node->push(std::move(copied));
                        }
                        copy_step(other_node.owner, n, i);
                    }
                    result.storage_ = new_node;
                    if (--work.watched == 0 && work.met_bound_callable != 0) [[unlikely]] { end_watched_copy(result, work); }
                    break;
                }
                result.storage_ = new_node;
                break;
            }
            if (other_node.is_typed()) {
                // kind-preserving deep copy = one buffer copy (8B/element)
                const size_t bytes = sizeof(script_int) * (other_node.size() + 1);
                charge_copy(other_node.owner, copy_units_ahead(bytes / detail::k_work_unit_bytes));
                auto new_node = jai::detail::make_homed_plain<script_array>(other_node.kind());
                new_node->owner = other_node.owner;
                copy_typed_buffer(*new_node, other_node);
                charge_copied_array(other_node.owner, *new_node, other_node.size());
                result.storage_ = new_node;
                break;
            }
            const auto& other_array = other_node.values();
            // element clones charge themselves recursively
            const size_t n = other_array.size();
            charge_copy(other_node.owner, copy_units_ahead(n));
            auto new_node = jai::detail::make_homed_plain<script_array>();
            new_node->owner = other_node.owner;
            charge_copied_array(other_node.owner, *new_node, n);
            auto& copied = new_node->values();
            copied.reserve(n);   // no reallocation: a deferred element's placeholder stays where it is
            const size_t first_step = work.size();
            const bool stepped = depth > detail::k_inline_copy_depth;   // the elements are steps under a watch a level above holds
            if (!stepped) { ++work.watched; }
            const strong_ptr<script_array> kept = storage_.get<strong_ptr<script_array>>();   // an element's copy constructor may change or replace the array
            for (size_t i = 0; i < n && i < other_array.size(); ++i) {
                const script_value& elem = other_array[i];
                if (elem.element_copies_shallow()) {
                    copied.push_back(elem);
                } else {
                    copied.push_back(script_value(std::monostate{}, other_node.owner));
                    if (stepped) { elem.clone_element_into(copied.back(), work, depth); }   // the step names the element where it stands
                    else { script_value(elem).clone_element_into(copied.back(), work, depth); }
                }
                copy_step(other_node.owner, n, i);
            }
            std::reverse(work.begin() + static_cast<ptrdiff_t>(first_step), work.end());
            result.storage_ = new_node;
            if (!stepped && --work.watched == 0 && work.met_bound_callable != 0) [[unlikely]] { end_watched_copy(result, work); }
            break;
        }
        case script_value_type::jai_map_type: {
            auto& other_map = *storage_.get<strong_ptr<script_map>>();
            // key/value clones charge themselves recursively
            const size_t n = other_map.size();
            charge_copy(other_map.owner, copy_units_ahead(n));
            auto new_map = jai::detail::make_homed_plain<script_map>(other_map.owner);
            charge_copied_map(other_map.owner, *new_map, n);
            if (other_map.enum_values()) [[unlikely]] {   // a copy of an enum's table is a map<string,int>: its numbers
                for (const auto& [key, value] : other_map) { new_map->emplace(key.clone_element(), script_value(value.unchecked_as_int(), other_map.owner)); }
                result.storage_ = new_map;
                break;
            }
            if (depth > detail::k_inline_copy_depth) {
                // an entry is one step (its key, then its value's whole copy) so keys and values interleave as below
                const size_t first_step = work.size();
                for (const auto& entry : other_map) { work.push_back({detail::deep_copy_item::step::entry, &entry, new_map.get()}); }
                std::reverse(work.begin() + static_cast<ptrdiff_t>(first_step), work.end());
                result.storage_ = new_map;
                break;
            }
            size_t i = 0;
            ++work.watched;
            const strong_ptr<script_map> kept = storage_.get<strong_ptr<script_map>>();   // a key's or a value's copy constructor may change or replace the map
            for (const auto& [key, value] : other_map) {
                if (value.element_copies_shallow() && key.raw_storage_index() != TYPEID_OBJECT) {
                    new_map->emplace(key.clone_element(), value);
                } else {
                    const script_value held = value;
                    auto placed = new_map->emplace(key.clone_element(), script_value(std::monostate{}, other_map.owner));
                    held.clone_element_into(placed.first->second, work, depth);   // map entries never move
                }
                copy_step(other_map.owner, n, i++);
            }
            result.storage_ = new_map;
            if (--work.watched == 0 && work.met_bound_callable != 0) [[unlikely]] { end_watched_copy(result, work); }
            break;
        }
        case script_value_type::jai_object_type: {
            // Regular objects have VALUE semantics by default (deep copy)
            // Only shared_ptr<T> has reference semantics (handled by early return above)
            auto obj_holder = storage_.get<strong_ptr<object_holder>>();

            // ...and coroutine handles: a handle references a RUNNING computation, so
            // every copy shares it (field stores, aliases, params, containers all see
            // the same resume/done state). Deep-copying a suspended coroutine is
            // meaningless - this is the ruled reference-semantics-on-copy design.
            if (obj_holder->is_coroutine_handle()) {
                if (work.watched != 0 && work.met_bound_callable == 0) { work.met_bound_callable = detail::binds_class_instance(*this); }
                return *this;
            }

            if (obj_holder->is_instance()) {
                auto new_instance = obj_holder->unchecked_instance()->deep_copy_level(work, depth);
                result.storage_ = instance_storage(std::move(new_instance));
            } else {
                bool copied = false;
                if (engine* owner = obj_holder->owner()) {
                    auto class_def = detail::engine_access::get_class_definition(*owner, obj_holder->type_id());
                    if (class_def && class_def->has_copy_function()) {
                        // cpp_bound references own nothing (data null) - the live object is
                        // bound_ptr. Deep copy from it and drop the binding so the
                        // clone is an independent owned object, not an alias.
                        const void* copy_src = obj_holder->holds_object() ? obj_holder->object() : obj_holder->bound_object();
                        auto new_cpp_obj = copy_src ? class_def->copy_object(copy_src) : nullptr;
                        if (new_cpp_obj) {
                            auto new_holder = acquire_object_holder(owner);
                            new_holder->set_type(obj_holder->type_name(), obj_holder->type_id());
                            new_holder->hold(new_cpp_obj);
                            result.storage_ = new_holder;  // fresh holder: bound_ptr stays null (clone detaches)
                            copied = true;
                            if (detail::engine_access::parallel_region_active(*owner)) [[unlikely]] { detail::note_region_made(result, owner); }
                        }
                    }
                }

                if (!copied) {
                    throw runtime_error(
                        "Cannot copy C++ object of type '" + std::string(obj_holder->type_name()) +
                        "': the type is not copy-constructible. Hold it by reference (auto&/var&) "
                        "or share it (shared_ptr<" + std::string(obj_holder->type_name()) + ">).");
                }
            }
            break;
        }
        case script_value_type::jai_reference_type: {
            // When cloning a reference, we want to clone the referenced value,
            // not create another reference to the same value
            return deref().clone_level(work, depth);
        }
        case script_value_type::jai_weak_ptr_type: {
            // For weak_ptr, shallow copy the weak_ptr itself (copy the weak reference)
            result.storage_ = storage_;
            break;
        }
        case script_value_type::jai_shared_ptr_type: {
            // For shared_ptr, shallow copy the shared_ptr itself (copy the shared reference)
            result.storage_ = storage_;
            break;
        }
        default:
            // For cpp_bound values, we need to read the actual value and create an independent copy
            if (is_cpp_bound()) {
                // Read the actual value from the C++ variable and create a new independent value
                // Assigning fresh storage inherently detaches the clone from the C++ variable
                if (is_int()) {
                    result.storage_ = as_int();
                } else if (is_float()) {
                    result.storage_ = as_float();
                } else if (is_bool()) {
                    result.storage_ = as_bool();
                } else if (is_char()) {
                    result.storage_ = as_char();
                } else if (is_string()) {
                    result.storage_ = jai::detail::make_homed_plain<script_string>(as_string());
                } else {
                    // For other cpp_bound types, fall back to shallow copy (opaque bounds stay bound)
                    result.storage_ = storage_;
                }
            } else {
                // For primitive types and functions, shallow copy is fine
                if (work.watched != 0 && work.met_bound_callable == 0 && raw_storage_index() == TYPEID_FUNCTION && unchecked_function_node().binds_instance != 1) {
                    work.met_bound_callable = detail::binds_class_instance(*this);
                }
                result.storage_ = storage_;
            }
            break;
    }

    return result;
}

// The copy-on-write half of unchecked_as_string_ref (value.hpp): the caller proved the
// node is shared. Deferred charge like every internal clone; a null engine (a parse-time
// literal) is never written through this gate.
script_string& script_value::unshare_string_node(engine* a_engine) {
    auto& node = *storage_.get_if<TYPEID_STRING>();
#ifdef JAISCRIPT_VM_COVERAGE
    census::copy_scope census_scope(census::site::string_detach, JAI_CENSUS_RA(), node.get(), 0);
    census::add_weight(node->size());
#endif
    node = acquire_string_box(a_engine, script_string(*node));
    return *node;
}

// Parallel-region detach (see value.hpp): fresh strong_ptr for EVERY heavy node
// (strings included), bound primitives decoded, type_info preserved, value-semantic
// content only. The one kernel the parallel_transform barrier trusts for exclusivity,
// and the region's REFCOUNT-SILENT deep clone: every element is read by const& and
// rebuilt fresh - no transient shallow copy of a shared handle ever exists, so this
// may traverse a borrowed (region-frozen) container from a worker thread.
namespace {
    // A worker-private copy of a typed array. Scalar kinds are one buffer copy; the str kind
    // holds refcounted handles (assign_buffer would share them across threads, and the counts
    // are not atomic), so it gets one fresh string per slot.
    strong_ptr<script_array> detached_typed_array(const script_array& src, engine* eng, const script_array* a_program = nullptr) {
        auto fresh = jai::detail::make_worker_copy(a_program, src.kind());
        fresh->owner = eng;
        if (src.kind() == script_array::kind_t::str) {
            fresh->strs().reserve(src.size());
            for (const auto& str : src.strs()) {
                fresh->strs().push_back(script_value::acquire_string_box(eng, str ? script_string(*str) : script_string()));
            }
        } else {
            fresh->assign_buffer(src);
        }
        charge_copied_array(eng, *fresh, src.size());
        return fresh;
    }
}

script_value script_value::parallel_host_view() const {
    const auto& holder = storage_.get<strong_ptr<object_holder>>();
    if (!holder || !holder->is_instance()) { throw runtime_error("parallel_host_view: not a class instance"); }
    const auto* inst = holder->unchecked_instance();
    class_definition* cd = inst->get_class_definition();
    const script_value* native = inst->native();
    const auto native_holder = native ? native->get_object_holder() : nullptr;
    if (!cd || !native_holder || !native_holder->holds_object()) { throw runtime_error("parallel_host_view: the instance owns no C++ object"); }
    auto view = cd->allocate_instance();
    view->set_class_definition(cd);
    view->set_native(make_cpp_object(native_holder->type_name(), native_holder->type_id(), native_holder->host_object(), holder->owner()));
    view->stand_for(inst->program_instance());
    if (view->type_id() == UINT64_MAX) { view->set_type(holder->type_name(), holder->type_id()); }
    script_value result = tagged_null();
    result.storage_ = instance_storage(std::move(view));
    return result;
}

// What a key's type() is by its kind, where a var's stamp leaves that to the value
static type_info_ptr key_type_shown(const script_value& a_key, engine& eng) {
    const type_info_ptr stamped = a_key.get_type_info();
    if (stamped && stamped->base_type != script_value_type::jai_any_type) { return stamped; }
    if (a_key.raw_storage_index() == script_value::TYPEID_ARRAY) { return type_info_ptr{detail::engine_access::get_type_info_array(eng, nullptr)}; }
    if (a_key.raw_storage_index() == script_value::TYPEID_MAP) { return type_info_ptr{detail::engine_access::get_type_info_map(eng, nullptr, nullptr)}; }
    return a_key.unchecked_object_handle()->unchecked_instance()->get_class_definition()->get_type_info();
}

script_value script_value::parallel_detached_copy(engine* eng, std::vector<type_info*>* collected_types, detail::worker_view* a_view) const {
    if (const void* const key = a_view ? key_identity() : nullptr; key && a_view->arrays->writes_key(key)) {
        const type_info_ptr shown = key_type_shown(*this, *eng);
        if (collected_types) { collected_types->push_back(shown.get()); }
        return make_withheld_reference(shown, eng, key);
    }
    detail::deep_copy_work work;
    work.view = a_view;
    return parallel_detached_level(eng, collected_types, work, 0);
}

// As clone_subtree_into: the steps read the source by pointer, never by a handle copy
void script_value::parallel_detached_subtree_into(engine* eng, script_value& dest, std::vector<type_info*>* collected_types, detail::worker_view* a_view) const {
    using step = detail::deep_copy_item::step;
    constexpr unsigned stepped = detail::k_inline_copy_depth + 1;
    detail::deep_copy_work work;
    work.view = a_view;
    dest = parallel_detached_level(eng, collected_types, work, stepped);
    while (!work.empty()) {
        const detail::deep_copy_item item = work.back();
        work.pop_back();
        if (item.what == step::entry) {
            const auto& [key, value] = *static_cast<const script_map::value_type*>(item.source);
            auto placed = static_cast<script_map*>(item.dest)->emplace(key.parallel_detached_copy(eng, collected_types, a_view), script_value(std::monostate{}, eng));
            work.push_back({step::value, &value, &placed.first->second});
        } else {
            *static_cast<script_value*>(item.dest) = static_cast<const script_value*>(item.source)->parallel_detached_level(eng, collected_types, work, stepped);
        }
    }
}

void script_value::parallel_detached_into(script_value& dest, engine* eng, std::vector<type_info*>* collected_types, detail::deep_copy_work& work, unsigned depth) const {
    if (depth < detail::k_inline_copy_depth) {
        dest = parallel_detached_level(eng, collected_types, work, depth + 1);
    } else if (depth == detail::k_inline_copy_depth) {
        parallel_detached_subtree_into(eng, dest, collected_types, work.view);
    } else {
        work.push_back({detail::deep_copy_item::step::value, this, &dest});
    }
}

// An object by its holder where it stands, never by a handle copy: its members' copies in a worker's view, else a region's borrow of it
script_value script_value::parallel_detached_object(const object_holder* a_held, const type_info_ptr& a_tag, engine* eng, std::vector<type_info*>* collected_types,
                                                    detail::deep_copy_work& work, unsigned depth) {
    if (!work.view && eng && detail::engine_access::parallel_region_active(*eng)) { return detail::parallel_shared_object(a_held, a_tag, *eng); }
    if (!work.view || (a_held && !a_held->is_instance())) { throw runtime_error("value is not value-semantic (object)"); }
    script_value result(strong_ptr<object_holder>(), a_tag, eng);
    if (!a_held) { return result; }
    if (collected_types && a_tag && (collected_types->empty() || collected_types->back() != a_tag.get())) { collected_types->push_back(a_tag.get()); }
    const size_t first_step = work.size();
    result.storage_ = instance_storage(a_held->unchecked_instance()->worker_copy([&](const script_value& cell, script_value& own) {
        cell.parallel_detached_into(own, eng, collected_types, work, depth);
    }));
    std::reverse(work.begin() + static_cast<ptrdiff_t>(first_step), work.end());
    return result;
}

script_value script_value::parallel_detached_level(engine* eng, std::vector<type_info*>* collected_types,
                                                   detail::deep_copy_work& work, unsigned depth) const {
    auto detach_into = [&](const script_value& element, script_value& dest) { element.parallel_detached_into(dest, eng, collected_types, work, depth); };
    const bool captured = work.view || collected_types;   // else a value of the body's own
    const size_t first_step = work.size();
    auto steps_in_order = [&]() { std::reverse(work.begin() + static_cast<ptrdiff_t>(first_step), work.end()); };
    // unordered: an iterator builds the order in the map it walks and counts its keys, and other lanes may copy the same map now
    auto detach_entries = [&](const script_map& from, script_map& fresh) {
        from.for_each_unordered([&](const script_map::value_type& entry) {
            if (depth > detail::k_inline_copy_depth) {
                work.push_back({detail::deep_copy_item::step::entry, &entry, &fresh});
                return;
            }
            auto placed = fresh.emplace(entry.first.parallel_detached_copy(eng, collected_types, work.view), script_value(std::monostate{}, eng));
            detach_into(entry.second, placed.first->second);
        });
    };
    const auto read_from_shared = [&](const void* container) {   // out of an object the program holds
        const bool shared = !work.view && eng && detail::engine_access::parallel_region_active(*eng);
        if (shared && detail::parallel_lanes_write(*eng, container)) {
            throw detail::shared_read_refused(make_withheld_reference(get_type_info(), eng).held_reference()->element_gone_text());
        }
        return shared;
    };
    const size_t idx = raw_storage_index();
    if (idx == TYPEID_REFERENCE) {
        return deref().parallel_detached_level(eng, collected_types, work, depth);
    }
    if (collected_types && stamp()) {
        collected_types->push_back(stamp());
    }
    script_value result = tagged_null();
    switch (idx) {
        case TYPEID_NULL:
        case TYPEID_INT:
        case TYPEID_FLOAT:
        case TYPEID_CHAR:
        case TYPEID_BOOL:
            result.storage_ = storage_;
            break;
        case TYPEID_VEC2:
        case TYPEID_IVEC2:
        case TYPEID_VEC3:
        case TYPEID_IVEC3:
        case TYPEID_VEC4:
        case TYPEID_COLOR: {
            auto fresh = make_strong<script_vec_node>(*storage_.vec_node());
            result.storage_ = std::move(fresh);
            break;
        }
        case TYPEID_STRING: {
            const auto& handle = storage_.get<strong_ptr<script_string>>();
            if (!handle) { break; }   // null handle shares nothing
            auto fresh = acquire_string_box(eng, script_string(*handle));
            result.storage_ = fresh;
            break;
        }
        case TYPEID_UTF8_STRING: {
            const auto& handle = storage_.get<strong_ptr<script_utf8>>();
            if (!handle) { break; }
            auto fresh = jai::detail::make_homed_plain<script_utf8>(handle->bytes);
            charge_copied_utf8(eng, fresh);
            result.storage_ = fresh;
            break;
        }
        case TYPEID_ARRAY: {
            const auto& handle = storage_.get<strong_ptr<script_array>>();
            if (!handle) { break; }
            if (work.view) {
                if (work.view->arrays->writes(handle.get())) { return make_withheld_reference(get_type_info(), eng); }
                const bool boxed = handle->kind() == script_array::kind_t::obj && !handle->is_inline();
                if (boxed ? handle->element_record() && !work.view->arrays->copies_whole(handle->element_record()->cls)
                          : handle->is_typed() && handle->kind() != script_array::kind_t::str) { return worker_node(*work.view, eng, boxed); }
            }
            const bool shared = read_from_shared(handle.get());
            if (handle->kind() == script_array::kind_t::obj) {
                const size_t n = handle->size();
                if (handle->is_inline()) {
                    auto fresh = jai::detail::make_worker_copy(shared && captured ? handle.get() : nullptr, *handle);
                    fresh->owner = eng;
                    charge_copied_array(eng, *fresh, n);
                    result.storage_ = fresh;
                    break;
                }
                auto fresh = jai::detail::make_worker_copy(captured ? handle.get() : nullptr, shared ? script_array::kind_t::hetero : script_array::kind_t::obj);   // no object slot holds a borrow
                fresh->owner = eng;
                charge_copied_array(eng, *fresh, n);
                if (!shared) { fresh->register_class_elements_like(*handle); }
                fresh->reserve(n);
                if (work.view) { work.view->objects_copied += n; }
                for (const auto& slot : handle->objs()) {
                    fresh->push(parallel_detached_object(slot.handle.get(), slot.tag, eng, collected_types, work, depth));
                }
                result.storage_ = fresh;
                break;
            }
            if (handle->is_typed()) {
                auto fresh = detached_typed_array(*handle, eng, captured ? handle.get() : nullptr);
                result.storage_ = fresh;
                break;
            }
            auto fresh = jai::detail::make_worker_copy(captured ? handle.get() : nullptr);
            fresh->owner = eng;
            charge_copied_array(eng, *fresh, handle->size());
            fresh->values().reserve(handle->size());   // no reallocation: a deferred element's placeholder stays where it is
            for (const auto& elem : handle->values()) {
                fresh->values().push_back(script_value(std::monostate{}, eng));
                detach_into(elem, fresh->values().back());
            }
            steps_in_order();
            result.storage_ = fresh;
            break;
        }
        case TYPEID_MAP: {
            const auto& handle = storage_.get<strong_ptr<script_map>>();
            if (!handle) { break; }
            (void)read_from_shared(handle.get());
            auto fresh = jai::detail::make_worker_copy(captured ? handle.get() : nullptr, eng);
            charge_copied_map(eng, *fresh, handle->size());
            detach_entries(*handle, *fresh);
            fresh->mark_enum_values(handle->enum_values());   // a parallel body walks the enum it captured as the program does
            result.storage_ = fresh;
            break;
        }
        case TYPEID_CPP_BOUND: {
            if (bound_semantic_index() != TYPEID_NULL) {
                // Decode, then re-detach so bound strings get fresh storage too; below the inline depth the decoded temporary
                // detaches whole here, since steps would outlive it
                const script_value decoded = bound_decoded_temp();
                if (depth <= detail::k_inline_copy_depth) {
                    return decoded.parallel_detached_level(eng, collected_types, work, depth);
                }
                decoded.parallel_detached_subtree_into(eng, result, collected_types, work.view);
                return result;
            }
            throw runtime_error("value is not value-semantic (bound host object)");
        }
        case TYPEID_PARALLEL_BORROW: {
            // Materialize the borrow: silent deep clone of the VIEWED container. The
            // viewed structure is all-primitive by the barrier's classification, and the
            // traversal below reads it by const& only.
            const auto& tag = storage_.get<parallel_borrow_tag>();
            if (const auto* record = parallel_object_borrow()) { return detail::parallel_object_copy(*this, *record); }
            if (const auto* arr = parallel_borrow_array()) {
                if (arr->is_typed()) {
                    auto fresh = detached_typed_array(*arr, eng);
                    result.storage_ = fresh;
                    break;
                }
                auto fresh = jai::detail::make_homed_plain<script_array>();
                fresh->owner = eng;
                charge_copied_array(eng, *fresh, arr->size());
                fresh->values().reserve(arr->size());
                for (const auto& elem : arr->values()) {
                    fresh->values().push_back(script_value(std::monostate{}, eng));
                    detach_into(elem, fresh->values().back());
                }
                steps_in_order();
                result.storage_ = fresh;
            } else if (const auto* map = parallel_borrow_map()) {
                auto fresh = jai::detail::make_homed_plain<script_map>(eng);
                charge_copied_map(eng, *fresh, map->size());
                detach_entries(*map, *fresh);
                result.storage_ = fresh;
            }
            (void)tag;
            break;
        }
        case TYPEID_OBJECT:
            return parallel_detached_object(peek_object_holder(), get_type_info(), eng, collected_types, work, depth);
        default: {
            const char* what = idx == TYPEID_FUNCTION ? "function"
                : idx == TYPEID_WEAK_PTR ? "weak_ptr"
                : "unsupported type";
            throw runtime_error(std::string("value is not value-semantic (") + what + ")");
        }
    }
    return result;
}

// === Parallel captured-read borrow (see value.hpp) ===

static_assert(alignof(script_array) >= 8 && alignof(script_map) >= 8 && alignof(detail::object_borrow_record) >= 8,
              "a borrow's kind bits sit in the low three bits of the borrowed pointer");

script_value script_value::make_parallel_borrow(const script_value& source, engine* eng) {
    const script_value& v = source.deref();
    script_value result(std::monostate{}, eng);
    result.set_stamp(v.stamp());
    parallel_borrow_tag tag;
    if (v.raw_storage_index() == TYPEID_ARRAY) {
        const auto& handle = v.storage_.get<strong_ptr<script_array>>();
        tag.bits = reinterpret_cast<uintptr_t>(static_cast<const void*>(handle.get()));
    } else if (v.raw_storage_index() == TYPEID_MAP) {
        const auto& handle = v.storage_.get<strong_ptr<script_map>>();
        handle->prepare_order();   // workers read the borrow concurrently: its order view is built here, serially
        tag.bits = reinterpret_cast<uintptr_t>(static_cast<const void*>(handle.get())) | parallel_borrow_tag::k_map_bit;
    } else {
        throw runtime_error("make_parallel_borrow: source must be an array or map");
    }
    result.storage_ = tag;
    return result;
}

const script_array* script_value::parallel_borrow_array() const noexcept {
    if (const auto* tag = storage_.get_if<TYPEID_PARALLEL_BORROW>()) {
        if (!tag->is_map_kind() && !tag->is_object_kind()) {
            return static_cast<const script_array*>(tag->pointer());
        }
    }
    return nullptr;
}

script_value script_value::make_object_borrow(const detail::object_borrow_record* record, type_info_ptr tag, engine* eng) {
    script_value result(std::monostate{}, eng);
    result.set_stamp(tag.get());
    parallel_borrow_tag bits;
    bits.bits = reinterpret_cast<uintptr_t>(static_cast<const void*>(record)) | parallel_borrow_tag::k_object_bit;
    result.storage_ = bits;
    return result;
}

const detail::object_borrow_record* script_value::parallel_object_borrow() const noexcept {
    const auto* tag = storage_.get_if<TYPEID_PARALLEL_BORROW>();
    return tag && tag->is_object_kind() ? static_cast<const detail::object_borrow_record*>(tag->pointer()) : nullptr;
}

const script_map* script_value::parallel_borrow_map() const noexcept {
    if (const auto* tag = storage_.get_if<TYPEID_PARALLEL_BORROW>()) {
        if (tag->is_map_kind()) {
            return static_cast<const script_map*>(tag->pointer());
        }
    }
    return nullptr;
}

const script_function& script_value::as_function() const {
    const script_value& val = deref();
    if (val.current_type() != script_value_type::jai_function_type) {
        detail::throw_conversion_error(val, "function");
    }
    return *val.storage_.get<strong_ptr<script_function_node>>();
}

std::optional<script_value> script_value::try_unwrap_transparent_wrapper() const {
    if (!is_object() || !payload_engine()) {
        return std::nullopt;
    }
    auto holder = get_object_holder();
    if (!holder) {
        return std::nullopt;
    }
    auto class_def = detail::engine_access::get_class_definition(*payload_engine(), holder->type_id());
    if (!class_def || !class_def->is_transparent_wrapper()) {
        return std::nullopt;
    }
    script_value mutable_self = *this;
    script_value unwrapped = class_def->unwrap(mutable_self);
    if (unwrapped.is_null()) {
        return std::nullopt;
    }
    return unwrapped;
}

std::string script_value::float_text(double v) {
    if (std::isnan(v)) { return std::string(detail::k_nan_text); }
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), v);   // shortest round-trip
    std::string s(buf, res.ptr);
    if (s.find_first_of(".en") == std::string::npos) { s += ".0"; }   // a whole number stays a float ("inf" and "nan" carry an 'n')
    return s;
}

std::string script_value::to_string() const {
    // Special handling for references to show what they point to
    if (current_type() == script_value_type::jai_reference_type) {
        return deref().to_string();
    }

    switch (current_type()) {
        case script_value_type::jai_null_type:
            return "null";
        case script_value_type::jai_int_type:
            if (const type_info* shown = detail::shown_enum(*this)) [[unlikely]] {
                if (const std::string* name = detail::enum_shown_name(*shown, *this)) { return *name; }
                return detail::enum_value_text(*shown, *this);
            }
            return std::to_string(as_int());
        case script_value_type::jai_float_type:
            return float_text(as_float());
        case script_value_type::jai_string_type:
            return as_string();
        case script_value_type::jai_utf8_string_type:
            return unchecked_as_utf8().bytes;
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type:
            return detail::math::is_kind(raw_storage_index()) ? detail::math::text(*this) : std::string("[unknown]");
        case script_value_type::jai_char_type:
            return std::string(1, as_char());
        case script_value_type::jai_bool_type:
            return as_bool() ? "true" : "false";
        case script_value_type::jai_array_type:
        case script_value_type::jai_map_type:
        case script_value_type::jai_object_type:
        case script_value_type::jai_function_type:
        case script_value_type::jai_weak_ptr_type:
            return detail::value_text(*this, {}).value();   // the structural form: no class's to_string() runs here (engine::text_of runs them)
        case script_value_type::jai_profile_section_type:
            return "<profile::section>";
        default:
            return "[unknown]";
    }
}

std::string detail::value_for_handle_slot(const script_value& value_in) {
    const script_value& value = value_in.deref();
    if (value.raw_storage_index() != script_value::TYPEID_OBJECT || value.is_null() || value.is_shared_ptr_type()) { return {}; }
    auto instance = const_cast<script_value&>(value).get_class_instance();
    if (!instance || !instance->get_class_definition()) { return {}; }
    return instance->get_class_definition()->get_name();
}

namespace {
    // The instance target names (or its handle holds) is of class T or a subclass: the class's id against T's first, the walk
    // only when they differ; a target that holds no script instance holds. A host's wrapper of an extended object is of its script layer's class
    bool instance_class_holds(const type_info& a_class, const script_value& a_target) {
        const auto holds = [&a_class](const class_definition* a_cls) { return !a_cls || a_cls->get_type_id() == a_class.id || a_cls->is_subtype_of(a_class.type_name); };
        const class_instance* instance = a_target.peek_class_instance();
        const class_definition* cls = instance ? instance->get_class_definition() : nullptr;
        return holds(cls) || (cls->wrapped_object_has_layer(*instance) && holds(detail::resolve_slot_class(a_target, instance->get_engine()).def));
    }

    // A container's element (a map's key or value) a declared one holds: the same type, or none declared on either side (an
    // untyped container, which the binding admits)
    bool container_part_holds(const type_info_ptr& declared, const type_info_ptr& held) {
        if (!declared || declared->base_type == script_value_type::jai_any_type || !held || held->base_type == script_value_type::jai_any_type) { return true; }
        return declared.get() == held.get() || declared->spelling() == held->spelling();
    }

    // A declared reference's verdict over what it names. A reference declared narrower than its storage (Dog& over a var, an Animal
    // slot or a dynamic_cast<Dog&>) names the slot, and its type holds only while the slot holds one: a value of another type is refused
    // at the touch. A declared array<T>& or map<K, V>& whose container types no elements (array<var>, a var's array or map) holds it, and
    // the elements are held to T one at a time (untyped_container)
    enum class referent_verdict : uint8_t { holds, untyped_container, refused };

    // the declared container types its elements (a map its values) and the one it names does not
    bool untyped_part(const type_info_ptr& declared, const type_info* held) {
        return declared && declared->base_type != script_value_type::jai_any_type && (!held || held->base_type == script_value_type::jai_any_type);
    }

    referent_verdict declared_referent_verdict(const type_info& declared, const script_value& target) {
        const script_value_type want = declared.base_type;
        auto verdict = [](bool holds) { return holds ? referent_verdict::holds : referent_verdict::refused; };
        if (declared.is_enum) { return verdict(target.raw_storage_index() == script_value::TYPEID_INT && declared.enum_owns(target.type_info_raw())); }
        if (want == script_value_type::jai_object_type) {
            if (target.raw_storage_index() != script_value::TYPEID_OBJECT || target.is_null()) { return referent_verdict::refused; }
            if (target.type_info_raw() == &declared || declared.type_name.empty()) { return referent_verdict::holds; }
            return verdict(instance_class_holds(declared, target));
        }
        if (want == script_value_type::jai_int_type) { return verdict(target.is_int()); }
        if (want == script_value_type::jai_float_type) { return verdict(target.is_float()); }
        if (want == script_value_type::jai_shared_ptr_type) {   // a handle slot holds null, or a handle to T or a subclass
            if (target.is_null()) { return referent_verdict::holds; }
            if (target.type() != want) { return referent_verdict::refused; }
            const type_info* pointee = declared.element_type().get();
            return verdict(!pointee || pointee->base_type != script_value_type::jai_object_type || pointee->type_name.empty() || instance_class_holds(*pointee, target));
        }
        if (want == script_value_type::jai_weak_ptr_type) { return verdict(target.is_null() || target.type() == want); }
        if (target.type() != want) { return referent_verdict::refused; }
        const type_info* held = target.type_info_raw();
        if (held == &declared) { return referent_verdict::holds; }
        if (want == script_value_type::jai_array_type) {
            if (untyped_part(declared.element_type(), held ? held->element_type().get() : nullptr)) { return referent_verdict::untyped_container; }
            return verdict(!held || container_part_holds(declared.element_type(), held->element_type()));
        }
        if (want == script_value_type::jai_map_type) {
            if (untyped_part(declared.value_type(), held ? held->value_type().get() : nullptr)) { return referent_verdict::untyped_container; }
            return verdict(!held || (container_part_holds(declared.key_type(), held->key_type()) && container_part_holds(declared.value_type(), held->value_type())));
        }
        return referent_verdict::holds;
    }

    std::string referent_type_name(const script_value& target, engine* eng) {
        if (target.is_null()) { return "null"; }
        if (target.raw_storage_index() == script_value::TYPEID_OBJECT && !target.is_shared_ptr_type()) {
            auto instance = const_cast<script_value&>(target).get_class_instance();
            if (instance && instance->get_class_definition()) { return instance->get_class_definition()->get_name(); }
        }
        if (target.is_shared_ptr_type()) { return target.type_info_raw()->canonical_name(); }   // the handle's own spelling, as the declared side's
        return detail::slot_source_type_name(target, eng);
    }

    std::string with_article(const std::string& name) {
        const char c = name.empty() ? 'x' : static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
        return (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' ? "an '" : "a '") + name + "'";
    }

    [[noreturn]] JAI_NOINLINE void raise_declared_referent(const type_info& declared, const script_value& target, engine* eng) {
        const bool container = (target.raw_storage_index() == script_value::TYPEID_ARRAY || target.raw_storage_index() == script_value::TYPEID_MAP) && target.type_info_raw();
        throw runtime_error("Reference to " + with_article(container ? declared.spelling() : declared.canonical_name()) + " now names " +
                            with_article(container ? target.type_info_raw()->spelling() : referent_type_name(target, eng)));
    }
}

namespace {
    // whether a value under a declared type is refused, an untyped container under a declared container walked for its first refused
    // part (name: that part's type); the walk goes as deep as the declared type's spelling
    bool declared_value_refused(const type_info& want, const script_value& value, engine* eng, std::string& name) {
        if (want.base_type == script_value_type::jai_any_type || want.base_type == script_value_type::jai_null_type) { return false; }
        const script_value& held = value.deref();
        const referent_verdict verdict = declared_referent_verdict(want, held);
        if (verdict == referent_verdict::holds) { return false; }
        if (verdict == referent_verdict::refused) { name = referent_type_name(held, eng); return true; }
        if (held.raw_storage_index() == script_value::TYPEID_ARRAY) {
            const type_info_ptr element = want.element_type();
            const script_array* node = held.unchecked_array_node();
            for (size_t i = 0; element && i < node->size(); ++i) {
                if (declared_value_refused(*element, node->get(i, eng), eng, name)) { return true; }
            }
            return false;
        }
        if (held.raw_storage_index() == script_value::TYPEID_MAP) {
            const type_info_ptr key = want.key_type(), mapped = want.value_type();
            for (const auto& entry : held.unchecked_as_map()) {
                if ((key && declared_value_refused(*key, entry.first, eng, name)) || (mapped && declared_value_refused(*mapped, entry.second, eng, name))) { return true; }
            }
        }
        return false;
    }
}

namespace detail {
    void hold_declared_element(const type_info& declared, const script_value& element, engine* eng) {
        const bool array = declared.base_type == script_value_type::jai_array_type;
        const type_info_ptr want = array ? declared.element_type() : declared.value_type();
        std::string refused;
        if (!want || !declared_value_refused(*want, element, eng, refused)) { return; }
        throw runtime_error("Reference to " + with_article(declared.spelling()) + " now names " + (array ? "an array" : "a map") + " holding " +
                            with_article(refused));
    }

    void hold_declared_entry(const type_info& declared, const script_value& key, const script_value& value, engine* eng) {
        std::string refused;
        if (const type_info_ptr want = declared.key_type(); want && declared_value_refused(*want, key, eng, refused)) {
            throw runtime_error("Reference to " + with_article(declared.spelling()) + " now names a map keyed by " + with_article(refused));
        }
        hold_declared_element(declared, value, eng);
    }

    bool hold_untyped_map_call(const type_info& declared, const script_value& map_value, const std::vector<script_value>& args, engine* eng) {
        if (args.empty()) { return false; }   // the method raises its own argument count
        const script_value& key = args[0].deref();
        if (map_miss_asks_key(&declared, key)) {   // the key admitted first, as the subscript through the reference admits it
            if (auto refused = map_key_refusal(engine_access::get_symbolizer(*eng), &declared, key)) {
                script_exception raised(format_error(*refused, *engine_access::get_symbolizer(*eng)));
                engine_access::set_exception_kind(raised, error_kind_of(refused->ec));
                throw raised;
            }
        }
        const script_map::value_type* hit = map_value.deref().unchecked_as_map().lookup(key);
        if (hit) { hold_declared_entry(declared, hit->first, hit->second, eng); }
        return hit != nullptr;
    }

    script_value bind_untyped_referent_method(const type_info& declared, std::string_view method_name, const builtin_method_context& context, script_value receiver,
                                              const builtin_method& method, builtin_method_fn untyped, engine* eng) {
        const bool entry = untyped_map_entry_method(declared, method_name);
        script_function bound = [declared = &declared, entry, context = untyped_method_context{context, &declared}, receiver = std::move(receiver), method,
                                 untyped](const std::vector<script_value>& args) mutable -> checked_result<script_value> {
            // a map's get with a missing key returns its default, no entry of the map
            const bool element = !entry || hold_untyped_map_call(*declared, receiver, args, context.get_engine());
            std::vector<script_value> scratch;
            const std::vector<script_value>& passed = deref_builtin_args(args, scratch);
            checked_result<script_value> result = untyped ? untyped(context, receiver, passed) : method(context, receiver, passed);
            if (element && result) { declare_untyped_element_reference(result.value(), declared_element_type(*declared), context.get_engine()); }
            return result;
        };
        return script_value::make_function(bound, eng);
    }

    void hold_declared_container(const type_info& declared, const script_value& container, engine* eng) {
        const script_value& held = container.deref();
        if (held.raw_storage_index() == script_value::TYPEID_ARRAY) {
            const script_array* node = held.unchecked_array_node();
            for (size_t i = 0; i < node->size(); ++i) { hold_declared_element(declared, node->get(i, eng), eng); }
        } else if (held.raw_storage_index() == script_value::TYPEID_MAP) {
            for (const auto& entry : held.unchecked_as_map()) { hold_declared_entry(declared, entry.first, entry.second, eng); }
        }
    }
}

// deref_target may run a host's getter, whose script may move the stack this reference stands on: what is asked of it is read before
const script_value& script_value::deref_slow() const {
    const type_info* const stamped = type_info_raw();
    if (!stamped || !stamped->declared_referent) [[likely]] { return deref_target(); }
    engine* const eng = payload_engine();
    const script_value& target = deref_target();
    if (declared_referent_verdict(*stamped->declared_referent, target) == referent_verdict::refused) { raise_declared_referent(*stamped->declared_referent, target, eng); }
    return target;
}

const script_value& script_value::deref_elements_slow() const {
    const type_info* const stamped = type_info_raw();
    if (!stamped || !stamped->declared_referent) [[likely]] { return deref_target(); }
    engine* const eng = payload_engine();
    const script_value& target = deref_target();
    const referent_verdict verdict = declared_referent_verdict(*stamped->declared_referent, target);
    if (verdict == referent_verdict::untyped_container) { return *this; }
    if (verdict == referent_verdict::refused) { raise_declared_referent(*stamped->declared_referent, target, eng); }
    return target;
}

#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
// a place read after its call's stack position was given up: the record may name another call's referent
static void place_tripwire(const script_value::reference_place* record) noexcept {
    if (!record->live) {
        std::fputs("jaiscript: a reference place outlived the call that bound it\n", stderr);
        std::abort();
    }
}
#else
static void place_tripwire(const script_value::reference_place*) noexcept {}
#endif

// the field a place names, by its remembered slot while the class and its field shape hold, else found again by id (reference_holder::field_cell's ladder)
static script_value* place_field_cell(script_value::reference_place* record) {
    class_instance* inst = record->instance;
    const class_definition* cd = inst->get_class_definition();
    if (cd && cd == record->field_class && cd->field_shape_epoch() == record->field_class_epoch) [[likely]] {
        return inst->field_slot_value(record->field_slot);
    }
    const uint32_t slot = cd ? cd->field_slot(record->field_id) : class_definition::k_no_field_slot;
    if (slot == class_definition::k_no_field_slot) { return inst->find_field_value(record->field_id); }
    script_value* found = inst->field_slot_value(slot);
    if (found) {
        record->field_class = cd;
        record->field_class_epoch = cd->field_shape_epoch();
        record->field_slot = slot;
    }
    return found;
}

const script_value* script_value::place_referent() const {
    reference_place* record = storage_.place();
    place_tripwire(record);
    if (record->is_element()) {
        if (record->entry) { return record->entry; }
        if (record->names_object()) { return record->object(); }
        const script_array* const array = record->elem_array;   // null once minted: its holder answers
        return array && array->kind() == script_array::kind_t::hetero && record->elem_index < array->values().size() ? &array->values()[record->elem_index] : nullptr;
    }
    return record->local ? record->local : record->object_gone() ? nullptr : place_field_cell(record);
}

strong_ptr<script_value::reference_holder> script_value::elem_place_holder(reference_place& record) noexcept {
    auto ref = acquire_reference_holder(record.owner);
    ref->container_element_type = type_info_ptr{record.elem_declared};
    if (const script_value* const entry = std::exchange(record.entry, nullptr)) {
        script_map* const map = std::exchange(record.entry_map, nullptr);
        const script_map::entry_memo memo = map->memo_at(entry);
        new (ref->cell_storage) script_value(script_map::key_at(entry));
        ref->has_map_key = true;
        ref->container_map = detail::adopt_pooled(map);
        ref->map_memo_gen = memo.gen;
        ref->map_memo_entry = memo.e;
        --map->entry_places;
        if (record.elem_bound) { ref->link_view(map->view_head); }
    } else {
        script_array* const arr = std::exchange(record.elem_array, nullptr);
        record.elem_cells = nullptr;
        ref->container = detail::adopt_pooled(arr);
        ref->container_index = record.elem_index;
        if (record.elem_bound) {
            --arr->elem_places;
            ref->link_view(arr->view_head);
        }
    }
    ref->view_linked = std::exchange(record.elem_bound, false);
    record.elem_decl_code = nullptr;
    return ref;
}

void script_value::mint_element_place_record(reference_place& record) noexcept {
    if (!record.elem_array && !record.entry) { return; }
    record.elem_minted = elem_place_holder(record);
    record.home->note_minted_elem_place(record.elem_pos, true);
}

void script_value::mint_object_place_record(reference_place& record) noexcept {
    if (record.elem_minted) { return; }
    auto ref = acquire_reference_holder(record.owner);
    std::memcpy(ref->cell_storage, record.object_cell, sizeof(record.object_cell));
    ref->container_element_type = type_info_ptr{record.elem_declared};
    ref->object_view = true;
    ref->object_borrowed = true;
    ref->owner_weak = record.object_weak;
    record.elem_minted = std::move(ref);
    record.home->note_minted_elem_place(record.elem_pos, false);
}

JAI_NOINLINE void script_value::storage::copy_minted_place(const storage& o) noexcept {
    mint_place_storage(const_cast<storage&>(o));
    new (&p_.r) strong_ptr<reference_holder>(o.p_.r);
}

void script_value::mint_place_storage(storage& place) noexcept {
    reference_place* record = place.place();
    place_tripwire(record);
    strong_ptr<reference_holder>& payload = place.get<strong_ptr<reference_holder>>();
    if (record->is_element()) {
        if (record->elem_array || record->entry) {
            if (!record->elem_bound) {
                // Unbound element place (operand position, never bound to a callee parameter, so zero aliases exist):
                // hand the minted holder directly to this slot and clear the record so the record holds no late reference.
                record->live = false;
                record->home->note_minted_elem_place(SIZE_MAX, true);
                new (&payload) strong_ptr<reference_holder>(elem_place_holder(*record));
                return;
            }
            mint_element_place_record(*record);
        } else if (record->names_object()) {
            mint_object_place_record(*record);
        }
        new (&payload) strong_ptr<reference_holder>(record->elem_minted);
        return;
    }
    if (record->local) {
        script_value& slot = *record->local;
        if (!slot.is_reference()) { record->home->box_placed_local(slot); }
        new (&payload) strong_ptr<reference_holder>(slot.held_reference());
        return;
    }
    class_instance* inst = record->instance;
    type_info_ptr constraint{record->field_declared};
    if (record->names_object()) { record->home->note_minted_elem_place(record->elem_pos, false); }   // no slot holds the place to retire it by
    const bool gone = record->object_gone();
    if (script_value* cell = gone ? nullptr : place_field_cell(record)) {
        script_value minted = make_field_reference(inst->strong_from_this(), record->field_id, record->owner, std::move(constraint), *cell, record->field_slot);
        bind_view(minted);
        if (record->root_cell) { minted.held_reference()->root_cell = record->root_cell; }
        if (script_value* const root = record->root_place ? record->root_place->local : nullptr) {
            if (!root->is_reference()) { record->home->box_placed_local(*root); }
            pin_root_cell(minted, *root);
        }
        new (&payload) strong_ptr<reference_holder>(std::move(minted.storage_.get<strong_ptr<reference_holder>>()));
        return;
    }
    // the field left its class, or its instance ended, while the place named it: the holder a field reference bound before that would be now
    auto ref = acquire_reference_holder(record->owner);
    if (!gone) { inst->note_field_ref_minted(); }
    ref->owner_instance = inst;
    ref->field_id = record->field_id;
    ref->container_element_type = std::move(constraint);
    if (gone) { ref->owner_weak = record->object_weak; } else { ref->owner_weak = jai::detail::weak_from_object(static_cast<object_holder*>(static_cast<void*>(inst))); }
    new (&payload) strong_ptr<reference_holder>(std::move(ref));
}

const script_value& script_value::deref_target() const {
    // Bind a reference to the held strong_ptr (do NOT copy it): copying bumps and
    // then drops the (non-atomic) refcount on every deref, which is pure overhead
    // on this hot path.
    if (storage_.holds_place()) {
        if (const script_value* named = place_referent()) { return named->deref(); }
        if (!storage_.place()->is_element()) { throw_runtime_error(storage_.place()->object_gone() ? "Reference to a destroyed object" : "Reference to a removed field"); }
        mint_place();
    }
    const auto& refHolder = storage_.get<strong_ptr<reference_holder>>();
    if (refHolder->has_cell) {
        // Cell reference: the holder owns the value - always alive, no liveness check
        return refHolder->cell()->deref();
    }
    if (refHolder->has_map_key) {
        // Map-entry reference: re-resolve via find(key) (pinned map, erase-safe)
        script_value* entry_value = refHolder->map_entry_value();
        if (!entry_value) { throw_runtime_error("Reference to a removed map entry"); }
        return entry_value->deref();
    }
    if (refHolder->container) {
        // Vector-element reference: recompute the element address from container+index
        // each time so it survives reallocation (push), and bounds-check so a shrink
        // (pop/erase/clear) throws instead of reading freed memory (#41).
        if (refHolder->container_index >= refHolder->container->size_inline()) { throw_runtime_error(refHolder->element_gone_text()); }
        if (refHolder->container->is_typed()) {
            return refHolder->materialize_typed_element(refHolder->owner);
        }
        return refHolder->container->values()[refHolder->container_index].deref();
    }
    if (refHolder->owner_instance) {
        // Field reference: re-resolve by id (no lazy default insert - the pinned
        // instance IS the lifetime)
        const script_value* field_value = refHolder->field_cell();
        if (!field_value) { throw_runtime_error(refHolder->field_gone_text()); }
        return field_value->deref();
    }
    if (refHolder->property) {
        // CPP-MEMBER: the live bound box (readers decode index 14 per touch);
        // PROPERTY: the getter result, refreshed on every touch
        return refHolder->property->live_member ? *refHolder->cell() : refHolder->materialize_property(refHolder->owner).deref();   // a map entry's half is a reference
    }
    if (refHolder->string_base) {
        return refHolder->materialize_string_element(refHolder->owner);
    }
    if (refHolder->component_base) {
        return refHolder->materialize_component(refHolder->owner);
    }
    if (refHolder->object_view) {
        if (refHolder->owner_gone()) { throw_runtime_error("Reference to a destroyed object"); }
        return *refHolder->cell();
    }
    throw_runtime_error("Null reference");   // unreachable: every factory sets a mode
}

// A typed element, a property, a string element or a component hands back a materialized VIEW: writers go through
// assign_through / commit_scratch and the element, string and component stores, never through this deref
script_value& script_value::deref_slow() {
    return const_cast<script_value&>(std::as_const(*this).deref_slow());
}

// A reference's store: the target its holder resolves to takes the value (moved where the target is plain storage)
template<typename V>
void script_value::assign_through_reference(V&& value) {
    auto refHolder = held_reference();
    if (refHolder->has_cell) {
        if (refHolder->cell()->is_cpp_bound_primitive()) { refHolder->cell()->assign_through(value); return; }   // a boxed host-bound variable: the C++ memory
        *refHolder->cell() = std::forward<V>(value);
        return;
    }
    if (refHolder->has_map_key) {
        script_value* entry_value = refHolder->map_entry_value();
        if (!entry_value) {
            throw runtime_error("Assignment to a removed map entry");
        }
        *entry_value = std::forward<V>(value);
        return;
    }
    if (refHolder->container) {
        // Vector-element reference: resolve fresh + bounds-check before writing,
        // so a write-through after a reallocation/shrink can't corrupt the heap (#41).
        if (refHolder->container_index >= refHolder->container->size()) {
            throw runtime_error(refHolder->element_gone_text());
        }
        if (refHolder->container->is_typed()) {
            // a host's store converts as a script element store does (a script store arrives converted)
            engine* eng = payload_engine();
            auto converted = detail::convert_container_element(eng, value, refHolder->container_element_type);
            if (!converted) { throw runtime_error(eng ? format_error(converted, *detail::engine_access::get_symbolizer(*eng)) : std::string(converted.message())); }
            refHolder->container->set(refHolder->container_index, std::move(converted.value()));
            return;
        }
        refHolder->container->values()[refHolder->container_index] = std::forward<V>(value);
        return;
    }
    if (refHolder->owner_instance) {
        const strong_ptr<object_holder> held = refHolder->owner_shared ? strong_ptr<object_holder>() : refHolder->owner_weak.lock();   // the store's old value may run code that lets the object go
        script_value* field_value = refHolder->field_cell();
        if (!field_value) {
            throw runtime_error(refHolder->field_gone_text());
        }
        *field_value = std::forward<V>(value);
        return;
    }
    if (refHolder->property) {
        // CPP-MEMBER: the box's typed memory write (never a memberwise replace, which
        // would detach the box); PROPERTY: the setter
        if (refHolder->property->referent) {
            refHolder->store_referent(value, refHolder->owner);
        } else if (refHolder->property->live_member) {
            refHolder->cell()->assign_through(value);
        } else {
            refHolder->store_property(value, refHolder->owner);
        }
        return;
    }
    if (refHolder->string_base) {
        auto stored = detail::store_string_element(*refHolder, value, refHolder->owner);
        if (!stored) {
            throw runtime_error(format_error(stored, *detail::engine_access::get_symbolizer(*refHolder->owner)));
        }
        return;
    }
    if (refHolder->component_base) {
        refHolder->store_component(value, refHolder->owner);
        return;
    }
    if (refHolder->object_view) {
        if (refHolder->owner_gone()) { throw runtime_error("Reference to a destroyed object"); }
        const strong_ptr<object_holder> held = refHolder->owner_weak.lock();
        // the object's own assignment, as C++ assigns through a reference: never a rebind of the reference
        auto assigned = detail::class_copy_assign(*refHolder->cell(), value, refHolder->owner);
        if (!assigned) { throw runtime_error("Cannot assign to a reference to an object of another class"); }
        if (!*assigned) { throw runtime_error(format_error(*assigned, *detail::engine_access::get_symbolizer(*refHolder->owner))); }
        return;
    }
    throw runtime_error("Null reference in assign_through");   // unreachable: every factory sets a mode
}

void script_value::assign_through(const script_value& value) {
    if (type() == script_value_type::jai_reference_type) {
        assign_through_reference(value);
    } else if (is_cpp_bound()) {
        void* boundPtr = bound_target_ptr();
        const uint8_t sizeAndSign = bound_size_and_sign();
        switch (type()) {
            case script_value_type::jai_int_type: {
                auto v = value.as<script_int>();
                const uint8_t size = sizeAndSign & 0x7F;
                if (sizeAndSign & 0x80) {
                    switch (size) {
                        case 1: *static_cast<uint8_t*>(boundPtr) = static_cast<uint8_t>(v); break;
                        case 2: *static_cast<uint16_t*>(boundPtr) = static_cast<uint16_t>(v); break;
                        case 4: *static_cast<uint32_t*>(boundPtr) = static_cast<uint32_t>(v); break;
                        default: *static_cast<uint64_t*>(boundPtr) = static_cast<uint64_t>(v); break;
                    }
                } else {
                    switch (size) {
                        case 1: *static_cast<int8_t*>(boundPtr) = static_cast<int8_t>(v); break;
                        case 2: *static_cast<int16_t*>(boundPtr) = static_cast<int16_t>(v); break;
                        case 4: *static_cast<int32_t*>(boundPtr) = static_cast<int32_t>(v); break;
                        default: *static_cast<script_int*>(boundPtr) = v; break;
                    }
                }
                break;
            }
            case script_value_type::jai_float_type:
                if ((sizeAndSign & 0x7F) == sizeof(float))
                    *static_cast<float*>(boundPtr) = static_cast<float>(value.as<script_float>());
                else
                    *static_cast<script_float*>(boundPtr) = value.as<script_float>();
                break;
            case script_value_type::jai_string_type:
                *static_cast<std::string*>(boundPtr) = value.as<script_string>();
                break;
            case script_value_type::jai_bool_type:
                *static_cast<bool*>(boundPtr) = value.as<script_bool>();
                break;
            case script_value_type::jai_char_type:
                *static_cast<char*>(boundPtr) = value.as<script_char>();
                break;
            default:   // an opaque host pointer: nothing script can store converts into it
                throw runtime_error("Cannot assign through an opaque host pointer");
        }
    } else {
        *this = value;
    }
}

void script_value::assign_through(script_value&& value) {
    if (type() == script_value_type::jai_reference_type) {
        assign_through_reference(std::move(value));
    } else if (is_cpp_bound()) {
        // can't move into a C++ variable — fall back to copy
        assign_through(value);
    } else {
        *this = std::move(value);
    }
}

bool script_value::operator==(const script_value& other) const {
    const script_value& lhs = deref();
    const script_value& rhs = other.deref();

    if (lhs.type() != rhs.type()) {
        return lhs.char_beside_string(rhs) && lhs.key_text() == rhs.key_text();
    }

    switch (lhs.type()) {
        case script_value_type::jai_null_type:
            return true;
        case script_value_type::jai_int_type:
            return lhs.unchecked_as_int() == rhs.unchecked_as_int();
        case script_value_type::jai_float_type:
            return lhs.unchecked_as_float() == rhs.unchecked_as_float();
        case script_value_type::jai_string_type:
            return lhs.unchecked_as_string() == rhs.unchecked_as_string();
        case script_value_type::jai_utf8_string_type:
            return lhs.unchecked_as_utf8().bytes == rhs.unchecked_as_utf8().bytes;
        case script_value_type::jai_char_type:
            return lhs.unchecked_as_char() == rhs.unchecked_as_char();
        case script_value_type::jai_bool_type:
            return lhs.unchecked_as_bool() == rhs.unchecked_as_bool();
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type:
            return lhs.raw_storage_index() == rhs.raw_storage_index() && detail::math::is_kind(lhs.raw_storage_index()) &&
                   detail::math::same_kind_equal(lhs, rhs);
        default:
            return (lhs <=> rhs) == 0;
    }
}

// Transparent map-key ordering: MUST mirror operator<=> below exactly — type rank
// first (a probe ranks as jai_string_type), then string content (std::string <=>
// string_view is the same lexicographic order as string <=> string).
bool script_value_map_less::operator()(const script_value& a, const map_string_key_probe& p) const {
    if (auto cmp = a.type() <=> script_value_type::jai_string_type; cmp != 0) {
        return a.type() == script_value_type::jai_char_type ? a.key_text() < p.text : cmp < 0;
    }
    return a.unchecked_as_string() < p.text;
}
bool script_value_map_less::operator()(const map_string_key_probe& p, const script_value& b) const {
    if (auto cmp = script_value_type::jai_string_type <=> b.type(); cmp != 0) {
        return b.type() == script_value_type::jai_char_type ? p.text < b.key_text() : cmp < 0;
    }
    return p.text < b.unchecked_as_string();
}

std::strong_ordering script_value::operator<=>(const script_value& other) const {
    if (auto cmp = type() <=> other.type(); cmp != 0) {
        // a char key is its one-character string (the two ranks are adjacent, so no other kind sorts between them)
        if (char_beside_string(other)) { return key_text() <=> other.key_text(); }
        return cmp;
    }
    switch (type()) {
        case script_value_type::jai_null_type:
            return std::strong_ordering::equal; // All nulls are equal
        case script_value_type::jai_int_type:
            return unchecked_as_int() <=> other.unchecked_as_int();
        case script_value_type::jai_float_type:
            // a total order (IEEE totalOrder over the canonical key): every NaN one key after +inf, 0.0 and -0.0 one key
            return std::strong_order(detail::canonical_key_float(unchecked_as_float()), detail::canonical_key_float(other.unchecked_as_float()));
        case script_value_type::jai_string_type:
            return unchecked_as_string() <=> other.unchecked_as_string();
        case script_value_type::jai_utf8_string_type:
            return unchecked_as_utf8().bytes <=> other.unchecked_as_utf8().bytes;
        case script_value_type::jai_char_type:
            // char is unsigned 0..255 by spec (char_promotion.hpp); ordering here must
            // agree with promoted script-level comparisons, not platform char signedness
            return static_cast<unsigned char>(unchecked_as_char()) <=> static_cast<unsigned char>(other.unchecked_as_char());
        case script_value_type::jai_bool_type:
            return unchecked_as_bool() <=> other.unchecked_as_bool();
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type:
            if (raw_storage_index() == other.raw_storage_index() && detail::math::is_kind(raw_storage_index())) {
                return detail::math::same_kind_order(*this, other);
            }
            return raw_storage_index() <=> other.raw_storage_index();
        default: {
            // Heavy kinds order by the held object's address, the value's stable identity (std::less: a total order over pointers)
            const void* lp = key_identity();
            const void* rp = other.key_identity();
            std::less<const void*> ptr_less;
            if (ptr_less(lp, rp)) return std::strong_ordering::less;
            if (ptr_less(rp, lp)) return std::strong_ordering::greater;
            return std::strong_ordering::equal;
        }
    }
}

const void* script_value::key_identity(script_map* a_entered) const noexcept {
    const auto program = [a_entered](const void* a_program) {
        if (a_entered) { a_entered->note_worker_key(); }
        return a_program;
    };
    const auto node = [&]<typename T>(const T* a_node) -> const void* { return a_node && a_node->worker_copy ? program(detail::program_word(*a_node)) : a_node; };
    switch (raw_storage_index()) {
        case TYPEID_ARRAY:      return node(storage_.get_if<TYPEID_ARRAY>()->get());
        case TYPEID_MAP:        return node(storage_.get_if<TYPEID_MAP>()->get());
        case TYPEID_OBJECT: {
            const object_holder* held = storage_.get_if<TYPEID_OBJECT>()->get();
            const class_instance* instance = held ? held->instance() : nullptr;
            return instance && instance->is_worker_copy() ? program(instance->program_instance()) : held;
        }
        case TYPEID_FUNCTION:   return storage_.get_if<TYPEID_FUNCTION>()->get();
        case TYPEID_REFERENCE:  return withheld() ? reinterpret_cast<const void*>(held_reference()->container_index) : held_reference().get();
        case TYPEID_WEAK_PTR:   return storage_.get_if<TYPEID_WEAK_PTR>()->owner_identity();
        case TYPEID_PROFILE_SECTION: return storage_.section_node();   // the inert sections are one
        case TYPEID_PARALLEL_BORROW: {   // the program's object or container
            const auto* record = parallel_object_borrow();
            return record ? record->source : storage_.get_if<TYPEID_PARALLEL_BORROW>()->pointer();
        }
        default:                return nullptr;  // invalid values form one equivalence class
    }
}

void script_value::hold_program_object() {
    const auto hold = [this]<typename T>(strong_ptr<T>& a_handle) {
        if (const void* const program = key_identity(); program != a_handle.get()) { a_handle = detail::strong_from_object(static_cast<T*>(const_cast<void*>(program))); }
    };
    switch (raw_storage_index()) {
        case TYPEID_ARRAY:  hold(*storage_.get_if<TYPEID_ARRAY>()); break;
        case TYPEID_MAP:    hold(*storage_.get_if<TYPEID_MAP>()); break;
        case TYPEID_OBJECT: hold(*storage_.get_if<TYPEID_OBJECT>()); break;
        default: break;
    }
}

// The map-key hash (core/script_map.hpp): keys operator<=> calls equivalent hash alike. The type rank seeds it, then the payload
// operator<=> compares: ints by value, a char as its one-character string, floats by their canonical key (every NaN one, both zeros one), strings and utf8_strings by bytes, bools, and every heavy kind by the identity operator<=> orders by.
uint64_t script_value::map_key_hash(script_map* a_entered) const noexcept {
    const script_value_type t = type();
    const uint64_t seed = static_cast<uint64_t>(t) * 0x9E3779B97F4A7C15ull;
    auto mix = [t](uint64_t x) { return map_key_mix(t, x); };
    switch (t) {
        case script_value_type::jai_null_type: return mix(0);
        case script_value_type::jai_int_type: return mix(static_cast<uint64_t>(unchecked_as_int()));
        case script_value_type::jai_float_type: {
            const double d = detail::canonical_key_float(unchecked_as_float());
            uint64_t bits; std::memcpy(&bits, &d, sizeof(bits));
            return mix(bits);
        }
        case script_value_type::jai_string_type: return map_string_key_hash(unchecked_as_string());
        case script_value_type::jai_utf8_string_type: return detail::text_hash(unchecked_as_utf8().bytes) ^ seed;
        case script_value_type::jai_char_type: return map_string_key_hash(key_text());
        case script_value_type::jai_bool_type: return mix(unchecked_as_bool() ? 1 : 0);
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type:
            return mix(detail::math::is_kind(raw_storage_index()) ? detail::math::hash_bits(*this) : 0);
        default: return mix(reinterpret_cast<uintptr_t>(key_identity(a_entered)));
    }
}


// ---------------------------------------------------------------------------------------------------------------------------
// Class value map keys (core/script_map.hpp). A class keys its values by its own operators: ordered through < or <=> (two
// keys are one when neither is less), else hashed through hash() with == (identity when it declares no ==), else by identity
// with a warning. The class's operators run on the calling thread's backend; one that fails raises out of the map operation,
// which leaves the map unchanged.
namespace {

	enum class key_policy : uint8_t { ordered, hashed, identity };

	const class_definition* by_value_object_class(const script_value& key) {
		if (key.type() != script_value_type::jai_object_type) { return nullptr; }
		if (const auto* shared = key.parallel_object_borrow()) { return shared->source->get_class_definition(); }
		const auto* holder = key.peek_object_holder();
		if (!holder) { return nullptr; }
		if (holder->is_instance()) {
			return holder->holds_object() ? holder->unchecked_instance()->get_class_definition() : nullptr;
		}
		engine* eng = key.payload_engine();
		if (!eng) { return nullptr; }
		if (holder->type_id() != UINT64_MAX) { return detail::engine_access::get_class_definition(*eng, holder->type_id()).get(); }
		return holder->type_name().empty() ? nullptr : detail::engine_access::get_class_definition(*eng, std::string(holder->type_name())).get();
	}

	key_policy policy_of(const class_definition* cls, const detail::engine_access::map_key_ids& ids) {
		if (cls->defines_method(ids.less) || cls->defines_method(ids.spaceship)) { return key_policy::ordered; }
		if (cls->defines_method(ids.hash)) { return key_policy::hashed; }
		return key_policy::identity;
	}

	execution_backend& key_backend(const script_value& key) {
		engine* eng = key.payload_engine();
		execution_backend* backend = eng ? detail::engine_access::calling_backend(*eng) : nullptr;
		if (!backend) { throw runtime_error("A class map key's operators need the engine that made the key"); }
		return *backend;
	}

	[[noreturn]] JAI_NOINLINE void raise_key_failure(const script_value& key, const error_propagator& error) {
		execution_backend& backend = key_backend(key);
		if (backend.is_unwinding()) { throw script_exception(backend.get_current_exception()); }
		throw_checked_error(key.payload_engine(), error.static_msg, error.symbol_id, error.symbol_id2);
	}

	bool key_less(const script_value& a, const script_value& b) {
		execution_backend& backend = key_backend(a);
		detail::engine_access::run_pin pin(a.payload_engine());   // a map's key order is the map's callback
		auto answer = backend.language_less(a, b);
		if (!answer || backend.is_unwinding()) [[unlikely]] { raise_key_failure(a, answer ? error_propagator{} : answer.error_value()); }
		return answer.value();
	}

	bool key_equal(const script_value& a, const script_value& b, const class_definition* cls, const detail::engine_access::map_key_ids& ids) {
		if (!cls->defines_method(ids.equal)) { return (a <=> b) == 0; }
		execution_backend& backend = key_backend(a);
		detail::engine_access::run_pin pin(a.payload_engine());
		auto answer = backend.language_equal(a, b);
		if (!answer || backend.is_unwinding()) [[unlikely]] { raise_key_failure(a, answer ? error_propagator{} : answer.error_value()); }
		return answer.value();
	}

	JAI_NOINLINE script_int key_hash_value(const script_value& key, const detail::engine_access::map_key_ids& ids) {
		execution_backend& backend = key_backend(key);
		detail::engine_access::run_pin pin(key.payload_engine());
		auto answer = backend.invoke_method(key, ids.hash);
		if (!answer || backend.is_unwinding()) [[unlikely]] { raise_key_failure(key, answer ? error_propagator{} : answer.error_value()); }
		const script_value& value = answer.value().deref();
		if (!value.is_int()) {
			throw runtime_error("hash() of a map key must return an int");
		}
		return value.unchecked_as_int();
	}

	const detail::engine_access::map_key_ids& key_ids(const script_value& key) { return detail::engine_access::map_key_operator_ids(*key.payload_engine()); }

}

namespace {
	// "a map key cannot be a handle ('shared_ptr<Enemy>'): key by cast<int>(key) or by a value (map<Enemy, V>)"
	[[noreturn]] JAI_NOINLINE void raise_handle_key(const script_value& key) {
		const bool weak = key.raw_storage_index() == script_value::TYPEID_WEAK_PTR;
		std::string held = "T";
		const type_info_ptr tag = key.get_type_info();
		if (tag && tag->element_type() && !tag->element_type()->type_name.empty()) {
			held = tag->element_type()->type_name;
		} else if (const auto* holder = key.peek_object_holder(); holder && holder->holds_object() && holder->is_instance()) {
			held = holder->unchecked_instance()->get_class_definition()->get_name();
		}
		throw runtime_error("a map key cannot be a handle ('" + std::string(weak ? "weak_ptr<" : "shared_ptr<") + held +
			">'): key by cast<int>(key) or by a value (map<" + held + ", V>)");
	}
}

const class_definition* map_class_key_class(const script_value& key) {
	if (key.raw_storage_index() == script_value::TYPEID_WEAK_PTR || key.type() == script_value_type::jai_shared_ptr_type) { raise_handle_key(key); }
	const class_definition* cls = by_value_object_class(key);
	if (!cls) { return nullptr; }
	const key_policy policy = policy_of(cls, key_ids(key));
	if (policy != key_policy::identity) { return cls; }
	if (cls->first_identity_key()) {
		detail::engine_access::report_script_warning(*key.payload_engine(), "map keys of class '" + cls->get_name() +
			"' compare by identity: declare operator<=> (or operator<) or hash() to key its values by value");
	}
	return nullptr;
}

struct script_map::class_key_index {
	struct run {
		const class_definition* cls = nullptr;
		uint64_t epoch = 0;              // the class's method epoch the run was ordered under
		bool hashed = false;
		std::vector<entry*> keys;        // by the class's order, or by hash() value
		std::vector<script_int> hashes;  // a hashed run's hash() values, beside its keys
	};
	std::vector<run> runs;
};

void script_map::class_key_index_deleter::operator()(class_key_index* index) const noexcept { delete index; }

void script_map::finish_loaded_keys() {
	if (!class_keys_) { return; }
	// A hook can change a key or its children without changing the class's method epoch.
	for (auto& run : class_keys_->runs) { run.epoch = 0; }
	refresh_class_runs();
}

// A class whose operators changed since its run was ordered (a reload) re-derives the run under its current policy: re-sorted
// or re-hashed, or dropped when the class keys by identity now (its keys sit in the index under their identity already). Keys
// the new order calls one key become the first of them in that order, as an insert finds it; the others leave the map.
void script_map::refresh_class_runs() const {
	if (!class_keys_) { return; }
	auto& runs = class_keys_->runs;
	for (size_t r = 0; r < runs.size();) {
		class_key_index::run& run = runs[r];
		if (run.epoch == run.cls->method_epoch()) { ++r; continue; }
		const detail::engine_access::map_key_ids& ids = key_ids(run.keys.front()->kv.first);
		const key_policy policy = policy_of(run.cls, ids);
		if (policy == key_policy::identity) {
			runs.erase(runs.begin() + static_cast<ptrdiff_t>(r));
			const_cast<script_map&>(*this).changed();
			continue;
		}
		const bool hashed = policy == key_policy::hashed;
		std::vector<entry*> keys = run.keys;
		std::vector<script_int> hashes;
		if (hashed) {
			std::vector<std::pair<script_int, entry*>> by_hash;
			by_hash.reserve(keys.size());
			for (entry* e : keys) { by_hash.emplace_back(key_hash_value(e->kv.first, ids), e); }
			std::stable_sort(by_hash.begin(), by_hash.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			for (size_t i = 0; i < by_hash.size(); ++i) { hashes.push_back(by_hash[i].first); keys[i] = by_hash[i].second; }
		} else {
			std::stable_sort(keys.begin(), keys.end(), [](const entry* a, const entry* b) { return key_less(a->kv.first, b->kv.first); });
		}
		std::vector<entry*> kept;
		std::vector<script_int> kept_hashes;
		std::vector<entry*> merged;
		for (size_t i = 0; i < keys.size(); ++i) {
			bool same = false;
			if (!hashed) {
				same = !kept.empty() && !key_less(kept.back()->kv.first, keys[i]->kv.first);
			} else {
				for (size_t k = kept.size(); k-- > 0 && kept_hashes[k] == hashes[i];) {
					if (key_equal(kept[k]->kv.first, keys[i]->kv.first, run.cls, ids)) { same = true; break; }
				}
			}
			if (same) { merged.push_back(keys[i]); continue; }
			kept.push_back(keys[i]);
			if (hashed) { kept_hashes.push_back(hashes[i]); }
		}
		run.hashed = hashed;
		run.keys = std::move(kept);
		run.hashes = std::move(kept_hashes);
		run.epoch = run.cls->method_epoch();
		auto& self = const_cast<script_map&>(*this);
		for (entry* e : merged) { self.unlink_entry(e); }
		self.changed();
		for (entry* e : merged) { self.pool_.destroy(e); }
		++r;
	}
	if (runs.empty()) { const_cast<script_map&>(*this).class_keys_.reset(); }
}

script_map::class_probe script_map::probe_class(const script_value& key_in, const class_definition* cls) const {
	const script_value key = detail::parallel_by_value(key_in);   // the class's operators run script, which may move or drop the caller's
	refresh_class_runs();
	class_probe at;
	at.hash = script_value_hash{}(key);
	const detail::engine_access::map_key_ids& ids = key_ids(key);
	const bool hashed = policy_of(cls, ids) == key_policy::hashed;
	if (hashed) { at.key_hash = key_hash_value(key, ids); }
	if (!class_keys_) { return at; }
	auto& runs = class_keys_->runs;
	at.run = runs.size();
	for (size_t r = 0; r < runs.size(); ++r) { if (runs[r].cls == cls) { at.run = r; break; } }
	if (at.run == runs.size()) { return at; }
	const auto& run = runs[at.run];
	if (!hashed) {
		size_t lo = 0, hi = run.keys.size();
		while (lo < hi) {
			const size_t mid = lo + (hi - lo) / 2;
			if (key_less(run.keys[mid]->kv.first, key)) { lo = mid + 1; } else { hi = mid; }
		}
		at.at = lo;
		if (lo < run.keys.size() && !key_less(key, run.keys[lo]->kv.first)) { at.found = run.keys[lo]; }
		return at;
	}
	const auto first = std::lower_bound(run.hashes.begin(), run.hashes.end(), at.key_hash);
	size_t i = static_cast<size_t>(first - run.hashes.begin());
	for (; i < run.hashes.size() && run.hashes[i] == at.key_hash; ++i) {
		if (key_equal(run.keys[i]->kv.first, key, cls, ids)) { at.found = run.keys[i]; at.at = i; return at; }
	}
	at.at = i;
	return at;
}

namespace {
	bool found_by_value(const class_definition* cls, const detail::engine_access::map_key_ids& ids) {
		const key_policy policy = policy_of(cls, ids);
		return policy == key_policy::ordered || (policy == key_policy::hashed && cls->defines_method(ids.equal));
	}
}
bool script_map::finds_by_value(const script_value& key) {
	const class_definition* cls = by_value_object_class(key);
	return cls && found_by_value(cls, key_ids(key));
}
bool script_map::finds_by_value(const class_definition& key_class, const engine& eng) {
	return found_by_value(&key_class, detail::engine_access::map_key_operator_ids(eng));
}
bool script_map::finds_by_identity(const script_value& key) {
	const size_t held = key.raw_storage_index();
	return held == script_value::TYPEID_ARRAY || held == script_value::TYPEID_MAP || (held == script_value::TYPEID_OBJECT && !finds_by_value(key));
}

// a_held, the second hold on a new entry's key beside the caller's, becomes the map's own object (true) unless the key is a temporary or a
// class with hash() and no ==, which is found by identity
bool script_map::own_class_key(script_value& a_held, const class_definition* a_cls) {
	const auto& holder = a_held.unchecked_object_handle();
	if (holder.use_count() == 2 && holder->holds_object() && holder->object_use_count() == (holder->is_instance() ? 2 : 1)) { return false; }   // an instance is its own holder
	if (!found_by_value(a_cls, key_ids(a_held))) { return false; }
	script_value copy = a_held.clone_element();
	if (key_backend(a_held).is_unwinding()) [[unlikely]] { raise_key_failure(a_held, error_propagator{}); }
	a_held = std::move(copy);
	return true;
}

void script_map::insert_class_entry(const class_definition* cls, const class_probe& at, entry* e) {
	if (!class_keys_) { class_keys_.reset(new class_key_index()); }
	auto& runs = class_keys_->runs;
	if (at.run == runs.size()) {
		class_key_index::run fresh;
		fresh.cls = cls;
		fresh.epoch = cls->method_epoch();
		fresh.hashed = policy_of(cls, key_ids(e->kv.first)) == key_policy::hashed;
		runs.push_back(std::move(fresh));
	}
	auto& run = runs[at.run];
	run.keys.insert(run.keys.begin() + static_cast<ptrdiff_t>(at.at), e);
	if (run.hashed) { run.hashes.insert(run.hashes.begin() + static_cast<ptrdiff_t>(at.at), at.key_hash); }
}

// at: the probe that found the entry, its run and its place in the run
void script_map::erase_class_entry(const class_probe& at) noexcept {
	auto& runs = class_keys_->runs;
	auto& run = runs[at.run];
	run.keys.erase(run.keys.begin() + static_cast<ptrdiff_t>(at.at));
	if (run.hashed) { run.hashes.erase(run.hashes.begin() + static_cast<ptrdiff_t>(at.at)); }
	if (run.keys.empty()) { runs.erase(runs.begin() + static_cast<ptrdiff_t>(at.run)); }
	if (runs.empty()) { class_keys_.reset(); }
}

void script_map::erase_class_entry(const entry* gone) noexcept {
	auto& runs = class_keys_->runs;
	for (size_t r = 0; r < runs.size(); ++r) {
		const auto& keys = runs[r].keys;
		for (size_t i = 0; i < keys.size(); ++i) {
			if (keys[i] == gone) { return erase_class_entry(class_probe{.run = r, .at = i}); }
		}
	}
}

void script_map::copy_class_keys(const script_map& o, const std::vector<std::pair<const entry*, entry*>>& copies) {
	std::unordered_map<const entry*, entry*> to_copy(copies.begin(), copies.end());
	class_keys_.reset(new class_key_index(*o.class_keys_));
	for (auto& run : class_keys_->runs) {
		for (auto& e : run.keys) { e = to_copy.at(e); }
	}
}

namespace {
	// the order of class keys among keys: by class name (then the class's identity), each class's keys in its run's order;
	// ahead of the other values of the object type
	bool class_run_before(const class_definition* a, const class_definition* b) {
		if (a->get_name() != b->get_name()) { return a->get_name() < b->get_name(); }
		return std::less<const class_definition*>{}(a, b);
	}
}

// order_ as the changes leave it. An address whose first change is a leave was in it, and one whose last is an arrival is in the map
void script_map::follow_changes() const {
	const auto by_address = [](const change& a, const change& b) { return std::less<>{}(a.at, b.at); };
	std::stable_sort(changes_.begin(), changes_.end(), by_address);
	std::vector<value_type*> left, came;
	for (size_t i = 0; i < changes_.size(); ++i) {
		value_type* const at = changes_[i].at;
		if (!changes_[i].came) { left.push_back(at); }
		while (i + 1 < changes_.size() && changes_[i + 1].at == at) { ++i; }
		if (changes_[i].came) { came.push_back(at); }
	}
	if (!left.empty()) { std::erase_if(order_, [&left](value_type* e) { return std::binary_search(left.begin(), left.end(), e, std::less<>{}); }); }
	std::sort(came.begin(), came.end(), key_before);
	auto below = order_.insert(order_.end(), came.size(), nullptr);
	auto open = order_.end();
	for (size_t i = came.size(); i-- > 0;) {   // the greatest first: what follows it moves up past the ones still to come
		const auto to = std::upper_bound(order_.begin(), below, came[i], key_before);
		open = std::move_backward(to, below, open);
		*--open = came[i];
		below = to;
	}
}

void script_map::build_order_with_class_keys() const {
	refresh_class_runs();
	if (!class_keys_) { build_order(); return; }
	if (order_gen_ == gen_) { return; }
	order_.clear();
	order_.reserve(size_);
	for (const slot& s : slots_) { if (s.e) order_.push_back(&s.e->kv); }
	std::vector<const class_key_index::run*> runs;
	for (const auto& run : class_keys_->runs) { runs.push_back(&run); }
	std::sort(runs.begin(), runs.end(), [](const auto* a, const auto* b) { return class_run_before(a->cls, b->cls); });
	std::unordered_map<const value_type*, std::pair<size_t, size_t>> rank;
	for (size_t r = 0; r < runs.size(); ++r) {
		for (size_t i = 0; i < runs[r]->keys.size(); ++i) { rank.emplace(&runs[r]->keys[i]->kv, std::pair<size_t, size_t>{r, i}); }
	}
	std::sort(order_.begin(), order_.end(), [&rank](const value_type* a, const value_type* b) {
		const auto ra = rank.find(a);
		const auto rb = rank.find(b);
		const bool ca = ra != rank.end(), cb = rb != rank.end();
		if (ca && cb) { return ra->second < rb->second; }
		if (ca || cb) {
			const script_value_type ta = a->first.type(), tb = b->first.type();
			if (ta != tb) { return ta < tb; }
			return ca;
		}
		return script_value_map_less{}(a->first, b->first);
	});
	order_gen_ = gen_;
}

// An instance, and a closure or a reference's pin, which may hold one; a container with one of these in it, or that something else holds too
bool script_map::dies_observably(const script_value& v, uint32_t a_depth) noexcept {
	switch (v.raw_storage_index()) {
		case script_value::TYPEID_ARRAY: {
			const auto& array = v.unchecked_get_array_storage();
			if (array->kind() == script_array::kind_t::obj) { return !array->is_inline(); }   // an inline class has no destructor
			if (array->kind() != script_array::kind_t::hetero) { return false; }
			if (!array.unique() || a_depth == k_looks_into) { return true; }
			return std::any_of(array->values().begin(), array->values().end(), [a_depth](const script_value& element) { return dies_observably(element, a_depth + 1); });
		}
		case script_value::TYPEID_MAP: {
			const auto& map = v.unchecked_get_map_storage();
			if (!map.unique() || a_depth == k_looks_into) { return true; }
			map->dies_quietly_ = !map->any_dies_observably(a_depth + 1);
			return !map->dies_quietly_;
		}
		case script_value::TYPEID_OBJECT: case script_value::TYPEID_FUNCTION: case script_value::TYPEID_REFERENCE: case script_value::TYPEID_CPP_BOUND: return true;
		default: return false;
	}
}

bool script_map::any_dies_observably(uint32_t a_depth) const noexcept {
	return !dies_quietly_ && std::any_of(slots_.begin(), slots_.end(), [a_depth](const slot& s) {
		return s.e && (dies_observably(s.e->kv.second, a_depth) || dies_observably(s.e->kv.first, a_depth));
	});
}

// build_order's order from what the map holds (a class key by its run, any other key by operator<=>, which is what the
// key order gives every key outside a run), so a dying map orders its entries without its keys' operators or engine
void script_map::order_by_key(std::vector<entry*>& entries) const noexcept {
	std::unordered_map<const entry*, std::pair<size_t, size_t>> rank;
	if (class_keys_) {
		std::vector<const class_key_index::run*> runs;
		for (const auto& run : class_keys_->runs) { runs.push_back(&run); }
		std::sort(runs.begin(), runs.end(), [](const auto* a, const auto* b) { return class_run_before(a->cls, b->cls); });
		for (size_t r = 0; r < runs.size(); ++r) {
			for (size_t i = 0; i < runs[r]->keys.size(); ++i) { rank.emplace(runs[r]->keys[i], std::pair<size_t, size_t>{r, i}); }
		}
	}
	std::sort(entries.begin(), entries.end(), [&rank](const entry* a, const entry* b) {
		const auto ra = rank.find(a);
		const auto rb = rank.find(b);
		const bool ca = ra != rank.end(), cb = rb != rank.end();
		if (ca && cb) { return ra->second < rb->second; }
		if (ca || cb) {
			const script_value_type ta = a->kv.first.type(), tb = b->kv.first.type();
			if (ta != tb) { return ta < tb; }
			return ca;
		}
		return (a->kv.first <=> b->kv.first) < 0;
	});
}

// The kinds ranked below objects come first in the order, then the class runs by class_run_before, then the other objects:
// the position after key is the runs ahead of its class's plus its place in its own run
size_t script_map::index_after_class_key(const script_value& key_in, const class_definition* cls) const {
	const script_value key = key_in;   // as probe_class holds it
	const detail::engine_access::map_key_ids& ids = key_ids(key);
	const bool hashed = policy_of(cls, ids) == key_policy::hashed;
	const script_int key_hash = hashed ? key_hash_value(key, ids) : 0;
	const auto objects = std::partition_point(order_.begin(), order_.end(),
		[](const value_type* e) { return e->first.type() < script_value_type::jai_object_type; });
	size_t result = static_cast<size_t>(objects - order_.begin());
	if (!class_keys_) { return result; }
	const class_key_index::run* own = nullptr;
	for (const auto& run : class_keys_->runs) {
		if (run.cls == cls) { own = &run; } else if (class_run_before(run.cls, cls)) { result += run.keys.size(); }
	}
	if (!own) { return result; }
	if (hashed) { return result + static_cast<size_t>(std::upper_bound(own->hashes.begin(), own->hashes.end(), key_hash) - own->hashes.begin()); }
	return result + static_cast<size_t>(std::partition_point(own->keys.begin(), own->keys.end(),
		[&](const entry* e) { return !key_less(key, e->kv.first); }) - own->keys.begin());
}

int map_class_key_order(const script_value& a, const script_value& b) {
	const auto identity = [&]() { const auto c = a <=> b; return c < 0 ? -1 : c > 0 ? 1 : 0; };
	if (a.type() != b.type()) { return identity(); }
	const class_definition* ca = map_class_key_class(a);
	const class_definition* cb = map_class_key_class(b);
	if (!ca && !cb) { return identity(); }
	if (!ca || !cb) { return ca ? -1 : 1; }
	if (ca != cb) { return class_run_before(ca, cb) ? -1 : 1; }
	const detail::engine_access::map_key_ids& ids = key_ids(a);
	if (policy_of(ca, ids) == key_policy::ordered) {
		if (key_less(a, b)) { return -1; }
		return key_less(b, a) ? 1 : 0;
	}
	const script_int ha = key_hash_value(a, ids), hb = key_hash_value(b, ids);
	if (ha != hb) { return ha < hb ? -1 : 1; }
	return key_equal(a, b, ca, ids) ? 0 : identity();
}

} // namespace jai

namespace jai::detail {

float_text_result parse_float_text(const char* text, size_t length) noexcept {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    const char* const last = text + length;
    const char* p = text + (length != 0 && text[0] == '-');
    const bool hex = p + 1 < last && p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    const bool digit_first = p < last && p[0] >= '0' && p[0] <= '9';
    const bool point_first = p + 1 < last && p[0] == '.' && p[1] >= '0' && p[1] <= '9';
    if ((digit_first && !hex) || point_first) {
        double value = 0.0;
        const auto [end, ec] = std::from_chars(text, last, value);
        if (ec == std::errc{}) { return { value, end, false }; }
    }
#else
    (void)length;   // libc++ ships integer-only std::from_chars
#endif
    return parse_float_text_strtod(text);
}

} // namespace jai::detail
