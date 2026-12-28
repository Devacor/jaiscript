#include "jaiscript/core/class_registry.hpp"
#include "jaiscript/core/dynamic_binder.hpp"
#include "jaiscript/core/engine.hpp"
#include "jaiscript/detail/class_runtime.hpp"
#include "jaiscript/detail/const_rules.hpp"
#include "jaiscript/detail/enum_value.hpp"
#include "jaiscript/detail/expr_children.hpp"
#include "jaiscript/detail/namespace_scope.hpp"
#include "jaiscript/detail/release_machine.hpp"
#include "jaiscript/detail/ast_serializer.hpp"
#include "jaiscript/detail/builtin_methods.hpp"
#include "jaiscript/detail/parallel_transform.hpp"
#include "jaiscript/detail/type_name_key.hpp"
#include "jaiscript/detail/function_overloads.hpp"
#include "jaiscript/detail/namespace_function.hpp"
#include "jaiscript/detail/generics.hpp"
#include "jaiscript/detail/math_component_store.hpp"
#include "jaiscript/detail/redeclaration.hpp"
#include "jaiscript/detail/string_join.hpp"
#include "jaiscript/detail/method_value.hpp"
#include <stdexcept>
#include <thread>
#include <tuple>
#include <set>
#include <algorithm>
#include <unordered_set>
#include <span>

#include <jaiscript/core/registrar.hpp>
#include <jaiscript/properties/property_manager.hpp>
#include <jaiscript/serialization/archive_impl.hpp>

namespace jai {

type_name_registry& type_name_registry::instance() {
    static type_name_registry registry;
    return registry;
}

void type_name_registry::register_type(std::type_index ti, std::string_view name) {
    auto& stored = type_names_[ti] = std::string(name);
    name_to_type_[stored] = ti;
}

std::optional<std::string_view> type_name_registry::get_name(std::type_index ti) const {
    if (auto it = type_names_.find(ti); it != type_names_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<std::type_index> type_name_registry::get_type(const std::string& name) const {
    if (auto it = name_to_type_.find(name); it != name_to_type_.end()) {
        return *it->second;
    }
    return std::nullopt;
}

bool type_name_registry::has_name(std::type_index ti) const {
    return type_names_.contains(ti);
}

namespace detail {

namespace {

std::unordered_map<std::type_index, host_enum>& host_enums() {
    static std::unordered_map<std::type_index, host_enum> store;
    return store;
}

bool host_enum_number(const host_enum& a_enum, std::string_view a_text, int64_t& a_number) {
    if (a_enum.flags) { return type_info::flags_number_of(a_enum.names, a_enum.numbers, a_text, a_number); }
    const auto it = std::find(a_enum.names.begin(), a_enum.names.end(), a_text);
    if (it == a_enum.names.end()) { return false; }
    a_number = a_enum.numbers[static_cast<size_t>(it - a_enum.names.begin())];
    return true;
}

} // namespace

bool getter_hands_own_part(const class_definition& cls, uint64_t getter_id, engine* eng, string_symbolizer* symbols) {
    receiver_write_analysis::storage part;
    return receiver_write_analysis(runtime_receiver_view(eng, symbols)).hands_back_part(cls.get_name(), symbols->get_string(getter_id), part) == 1;
}

void register_host_enum(std::type_index a_type, host_enum a_enum) {
    host_enums().insert_or_assign(a_type, std::move(a_enum));
}

const host_enum* find_host_enum(std::type_index a_type) noexcept {
    const auto& store = host_enums();
    if (store.empty()) { return nullptr; }
    const auto it = store.find(a_type);
    return it == store.end() ? nullptr : &it->second;
}

int64_t host_enum_named(std::type_index a_type, std::string_view a_text) {
    const host_enum& registered = *find_host_enum(a_type);
    int64_t result = 0;
    if (!host_enum_number(registered, a_text, result)) {
        throw serialization_error("'" + std::string(a_text.substr(0, 64)) + (a_text.size() > 64 ? "..." : "") + "' is not a value of '" + registered.name + "'");
    }
    return result;
}

namespace {

struct declared_binding {
    std::string name;
    std::type_index context;
    declared_binding_fn bind;
};

// Program-wide, filled at program start: the property_owner classes that queue their own binding
struct declared_binding_store {
    std::unordered_map<std::type_index, declared_binding> queued;
};

declared_binding_store& declared_bindings() {
    static declared_binding_store store;
    return store;
}

[[noreturn]] void throw_script_name_collision(const std::string& a_name, std::type_index a_first, std::type_index a_second) {
    std::string first = readable_cpp_type_name(a_first);
    std::string second = readable_cpp_type_name(a_second);
    if (second < first) { std::swap(first, second); }
    throw std::runtime_error("bind_registrar: the script name '" + a_name + "' belongs to two C++ types, '" + first + "' and '" + second +
        "'; name one another way (JAI_PROPERTY_OWNER_AS, or a jai::registrar with its own name) or leave one out with jai::except<>()");
}

} // namespace

void queue_declared_binding(std::type_index a_type, std::string_view a_name, std::type_index a_context, declared_binding_fn a_bind) {
    declared_bindings().queued.insert_or_assign(a_type, declared_binding{ std::string(a_name), a_context, a_bind });
}

[[noreturn]] void throw_registrar_renames_owner(std::type_index a_type, const std::string& a_name, std::string_view a_serialization_name) {
    throw std::runtime_error("bind_registrar: the jai::registrar of the property_owner class '" + readable_cpp_type_name(a_type) + "' names it '" + a_name +
        "'; it binds under its serialization name '" + std::string(a_serialization_name) + "'");
}

registration_order::registration_order() = default;

registration_order::~registration_order() = default;

void registration_order::add(std::type_index ti, const std::string& name, erased_fn fn) {
    if (auto it = names_.find(ti); it != names_.end()) {
        auto range = entries_.equal_range(it->second);
        for (auto entry = range.first; entry != range.second; ++entry) {
            if (entry->second.first == ti) { entries_.erase(entry); break; }
        }
    }
    names_.insert_or_assign(ti, name);
    entries_.emplace(name, std::pair<std::type_index, erased_fn>{ ti, std::move(fn) });
}

void registration_order::check_filter(const registrar_filter* filter, std::span<const registration_order* const> orders) {
    if (!filter) { return; }
    const declared_binding_store& store = declared_bindings();
    for (const std::type_index& listed : filter->listed()) {
        const bool registered = std::any_of(orders.begin(), orders.end(), [&](const registration_order* a_order) { return a_order->names_.contains(listed); });
        if (!registered && !store.queued.contains(listed)) {
            throw std::runtime_error("bind_registrar: the filter names the C++ type '" + readable_cpp_type_name(listed) + "', which has no registrar for this context");
        }
    }
}

void registration_order::run_all(engine& eng, const void* context, std::type_index context_type, const registrar_filter* filter) {
    const context_run run{ this, context, context_type };
    run_chain(eng, std::span(&run, 1), filter);
}

void registration_order::run_chain(engine& eng, std::span<const context_run> runs, const registrar_filter* filter) {
    std::vector<const registration_order*> orders;
    orders.reserve(runs.size());
    for (const context_run& run : runs) { orders.push_back(run.order); }
    check_filter(filter, orders);
    for (const context_run& run : runs) { run.order->run_checked(eng, run, orders, filter); }
}

void registration_order::run_checked(engine& eng, const context_run& run, std::span<const registration_order* const> chain, const registrar_filter* filter) {
    const void* context = run.context;
    struct step {
        const std::string* name;
        std::type_index type;
        erased_fn* registered;
        declared_binding_fn declared;
    };
    const declared_binding_store& store = declared_bindings();
    std::vector<step> steps;
    steps.reserve(entries_.size() + store.queued.size());
    for (auto& [name, entry] : entries_) {
        steps.push_back({ &name, entry.first, &entry.second, nullptr });
    }
    const size_t registered_count = steps.size();
    // a class binds itself where no registrar of the call's contexts adds to it: untagged in every call, tagged in the run of its context
    const std::type_index untagged(typeid(void));
    for (const auto& [type, declared] : store.queued) {
        const bool context_matches = declared.context == untagged || declared.context == run.context_type;
        const bool claimed = std::any_of(chain.begin(), chain.end(), [&](const registration_order* a_order) { return a_order->names_.contains(type); });
        if (context_matches && !claimed) { steps.push_back({ &declared.name, type, nullptr, declared.bind }); }
    }
    // one name never runs two types (the check below), so name order alone is the whole order
    const auto by_name = [](const step& a_left, const step& a_right) { return *a_left.name < *a_right.name; };
    std::sort(steps.begin() + static_cast<std::ptrdiff_t>(registered_count), steps.end(), by_name);
    std::inplace_merge(steps.begin(), steps.begin() + static_cast<std::ptrdiff_t>(registered_count), steps.end(), by_name);

    const auto admitted = [&](const step& a_step) { return filter == nullptr || filter->admits(a_step.type); };

    // two types under one name would bind in static-initialization order; a declared class never replaces what the host bound
    std::unordered_map<std::string_view, std::type_index> claimants;
    for (const step& candidate : steps) {
        if (!admitted(candidate)) { continue; }
        if (auto [it, inserted] = claimants.try_emplace(*candidate.name, candidate.type); !inserted && it->second != candidate.type) {
            throw_script_name_collision(*candidate.name, it->second, candidate.type);
        }
        if (candidate.declared) {
            if (auto bound = engine_access::get_class_definition_by_type(eng, candidate.type); bound && !bound->auto_registered()) { continue; }
            if (auto named = engine_access::get_class_definition(eng, *candidate.name); named && !named->auto_registered()) {
                if (!named->cpp_type()) {
                    throw std::runtime_error("bind_registrar: the script name '" + *candidate.name + "' already names a script class, so the C++ type '" +
                        readable_cpp_type_name(candidate.type) + "' cannot bind under it");
                }
                throw_script_name_collision(*candidate.name, std::type_index(*named->cpp_type()), candidate.type);
            }
        }
    }

    // a left-out class an admitted one derives from would bind as a bare base, or not at all: what is bound beforehand is the host's
    std::vector<std::type_index> left_out;
    if (filter) {
        for (const auto& [type, name] : names_) {
            if (!filter->admits(type) && !engine_access::get_class_definition_by_type(eng, type)) { left_out.push_back(type); }
        }
    }
    std::vector<std::type_index> admitted_types;
    for (const step& current : steps) {
        if (!admitted(current)) { continue; }
        admitted_types.push_back(current.type);
        if (current.registered) {
            (*current.registered)(eng, context);
        } else if (auto bound = engine_access::get_class_definition_by_type(eng, current.type); !bound || bound->auto_registered()) {
            current.declared(eng, context);
        }
    }
    for (const std::type_index& type : left_out) {
        std::vector<std::string> derived = engine_access::classes_awaiting_base(eng, type);
        if (auto base = engine_access::get_class_definition_by_type(eng, type)) {
            for (const std::type_index& admitted_type : admitted_types) {
                if (auto bound = engine_access::get_class_definition_by_type(eng, admitted_type)) {
                    const auto& parents = bound->get_parent_classes();
                    if (std::find(parents.begin(), parents.end(), base) != parents.end()) { derived.push_back(bound->get_name()); }
                }
            }
        }
        if (!derived.empty()) {
            throw std::runtime_error("bind_registrar: '" + derived.front() + "' derives from '" + names_.at(type) +
                "', which the filter leaves out; bind both or leave out '" + derived.front() + "' too");
        }
    }
}

bool registration_order::has(std::type_index ti) const {
    return names_.contains(ti);
}

void note_host_writer(engine& eng, std::string_view method) {
    if (method != "[]" && const_operator_method_name(method)) { engine_access::note_const_writer(eng); }   // one accessor serves reads and stores alike
}

} // namespace detail

} // namespace jai

namespace jai {

bool class_definition::conversion_is_explicit(uint64_t id) const {
    if (auto it = method_overloads_.find(id); it != method_overloads_.end()) {
        for (const auto& fn : it->second) {
            if (fn && fn->parameters.empty() && !fn->is_static) { return fn->is_explicit; }
        }
        return false;
    }
    if (methods_.find(id) != methods_.end()) { return false; }
    for (const auto& parent : parent_classes_) {
        if (parent && parent->defines_method(id)) { return parent->conversion_is_explicit(id); }
    }
    return cpp_base_class_ && cpp_base_class_->defines_method(id) && cpp_base_class_->conversion_is_explicit(id);
}

std::optional<checked_result<script_value>> detail::string_join_refused(const script_value& l, const script_value& r, engine* eng) {
    const size_t li = l.raw_storage_index(), ri = r.raw_storage_index();
    const bool text_left = li == script_value::TYPEID_STRING;
    const script_value& v = text_left ? r : l;
    switch (text_left ? ri : li) {
        case script_value::TYPEID_STRING: case script_value::TYPEID_CHAR: case script_value::TYPEID_UTF8_STRING:
            return std::nullopt;
        case script_value::TYPEID_NULL: case script_value::TYPEID_INT: case script_value::TYPEID_FLOAT: case script_value::TYPEID_BOOL:
            return string_plus_refused(li, ri);
        default:
            break;
    }
    const std::error_code ec = make_error_code(runtime_error_code::type_mismatch);
    const std::string_view text = text_left ? "cannot apply '+' to 'string' and '{0}': stringify it with to_string(x) or `${x}`"
                                            : "cannot apply '+' to '{0}' and 'string': stringify it with to_string(x) or `${x}`";
    auto* symbols = eng ? detail::engine_access::get_symbolizer(*eng) : nullptr;
    if (!symbols) { return checked_result<script_value>(ec, text); }
    // a lookup, never an intern: a parallel worker runs this with the interner frozen
    if (const class_definition* def = resolve_slot_class(v, eng).def) {
        const std::optional<uint64_t> id = symbols->find("to_string");
        if (id && def->defines_method(*id)) {
            if (!detail::engine_access::explicit_conversions_declared(*eng) || !def->conversion_is_explicit(*id)) { return std::nullopt; }
            return checked_result<script_value>(ec, detail::explicit_conversion_text(detail::conversion_string), symbols->find(def->get_name()).value_or(0));
        }
    }
    return checked_result<script_value>(ec, text, symbols->find(slot_source_type_name(v, eng)).value_or(0));
}

bool detail::object_joins_text(const script_value& v, engine* eng) {
    auto* symbols = eng ? detail::engine_access::get_symbolizer(*eng) : nullptr;
    const class_definition* def = symbols ? resolve_slot_class(v, eng).def : nullptr;
    const std::optional<uint64_t> id = def ? symbols->find("to_string") : std::nullopt;
    return id && def->defines_method(*id) && !(detail::engine_access::explicit_conversions_declared(*eng) && def->conversion_is_explicit(*id));
}

bool detail::object_adds(const script_value& target, const script_value& operand, engine* eng) {
    auto* symbols = eng ? detail::engine_access::get_symbolizer(*eng) : nullptr;
    const class_definition* def = symbols ? resolve_slot_class(target, eng).def : nullptr;
    const std::optional<uint64_t> id = def ? symbols->find("+") : std::nullopt;
    return id && binary_operator_accepts(def, *id, operand);
}

// ===== flat_value_semantics (class_definition.hpp doc) =====
// Out of line: nested field classes resolve through the engine's registry, which the
// class_definition header cannot see.

bool class_definition::flat_value_semantics() const {
    if (!engine_) {
        return false;
    }
    const uint64_t epoch = detail::engine_access::class_definition_epoch(*engine_);
    if (flat_value_epoch_ == epoch) {
        return flat_value_cached_;
    }
    assert(memo_fill_outside_region() && "flat_value_semantics filled inside a parallel region: the barrier primes it (prime_region_memos)");
    std::vector<const class_definition*> in_progress;
    flat_value_cached_ = flat_value_semantics_impl(in_progress);
    flat_value_epoch_ = epoch;
    return flat_value_cached_;
}

bool class_definition::flat_over_host_values() const {
    if (!engine_) {
        return false;
    }
    const uint64_t epoch = detail::engine_access::class_definition_epoch(*engine_);
    if (flat_host_epoch_ != epoch) {
        assert(memo_fill_outside_region() && "flat_over_host_values filled inside a parallel region: the barrier primes it (prime_region_memos)");
        std::vector<const class_definition*> in_progress;
        flat_host_cached_ = flat_value_semantics_impl(in_progress, true);
        flat_host_epoch_ = epoch;
    }
    return flat_host_cached_;
}

std::pair<std::string, std::string> class_definition::non_flat_field() const {
    if (!engine_) {
        return {};
    }
    string_symbolizer* symbols = detail::engine_access::get_symbolizer(*engine_);
    auto& registry = detail::engine_access::get_class_registry(*engine_);
    std::vector<const class_definition*> in_progress;
    auto search = [&](const class_definition& level, auto&& self) -> std::pair<std::string, std::string> {
        std::pair<std::string, std::string> result;
        if (std::find(in_progress.begin(), in_progress.end(), &level) != in_progress.end()) {
            return result;
        }
        in_progress.push_back(&level);
        for (const auto& parent : level.parent_classes_) {
            if (parent && result.first.empty()) { result = self(*parent, self); }
        }
        level.for_each_own_field_id([&](uint64_t id) {
            const type_info_ptr t = level.get_field_declared_type(id);
            if (!result.first.empty() || level.flat_field_type(t, in_progress)) { return; }
            result = { std::string(symbols->get_string(id)), t ? t->spelling() : std::string("var") };
            if (t && t->base_type == script_value_type::jai_object_type && !t->type_name.empty()) {
                if (auto nested = registry.find_script_class(std::string(t->type_name))) {
                    auto inner = self(*nested, self);
                    if (!inner.first.empty()) { result = { result.first + "." + inner.first, std::move(inner.second) }; }
                }
            }
        });
        in_progress.pop_back();
        return result;
    };
    return search(*this, search);
}

const std::vector<uint32_t>& class_definition::handle_bearing_slots() const {
    const uint64_t epoch = engine_ ? detail::engine_access::class_definition_epoch(*engine_) : 0;
    if (handle_slots_epoch_ == epoch && engine_) { return handle_slots_cached_; }
    assert(memo_fill_outside_region() && "handle_bearing_slots filled inside a parallel region: the barrier primes it (prime_region_memos)");
    handle_slots_cached_.clear();
    const uint32_t n = field_slot_count();
    for (uint32_t slot = 0; slot < n; ++slot) {
        const type_info_ptr t = get_field_declared_type(slot_field(slot));
        bool scalar = false;
        if (t) {
            switch (t->base_type) {
            case script_value_type::jai_int_type: case script_value_type::jai_float_type:
            case script_value_type::jai_bool_type: case script_value_type::jai_char_type:
                scalar = true; break;
            case script_value_type::jai_object_type:
                scalar = t->is_enum; break;   // an enum slot holds an int
            default: break;
            }
        }
        if (!scalar) { handle_slots_cached_.push_back(slot); }
    }
    handle_slots_epoch_ = epoch;
    return handle_slots_cached_;
}
bool script_map::finds_by_identity(const type_info_ptr& key_type, engine& eng) {
    if (!key_type) { return true; }
    switch (key_type->base_type) {
    case script_value_type::jai_any_type: case script_value_type::jai_array_type: case script_value_type::jai_map_type: return true;
    case script_value_type::jai_object_type: break;
    default: return false;
    }
    if (key_type->is_enum) { return false; }
    const auto cls = detail::engine_access::get_class_registry(eng).find_script_class(std::string(key_type->type_name));
    if (!cls) { return true; }
    const auto family = cls->class_family();
    return std::any_of(family.begin(), family.end(), [&eng](const class_definition* held) { return !finds_by_value(*held, eng); });
}

bool class_definition::type_can_hold_string(const type_info_ptr& t, std::vector<const class_definition*>& in_progress) const {
    if (!t) { return true; }   // auto/var: no store-enforced shape
    switch (t->base_type) {
    case script_value_type::jai_string_type: return true;
    case script_value_type::jai_int_type: case script_value_type::jai_float_type:
    case script_value_type::jai_bool_type: case script_value_type::jai_char_type: return false;
    case script_value_type::jai_array_type: return type_can_hold_string(t->element_type(), in_progress);
    case script_value_type::jai_map_type:
        return !engine_ || script_map::finds_by_identity(t->key_type(), *engine_) || type_can_hold_string(t->key_type(), in_progress) || type_can_hold_string(t->value_type(), in_progress);
    case script_value_type::jai_object_type: {
        if (t->is_enum) { return false; }
        if (!engine_ || t->type_name.empty()) { return true; }
        auto nested = detail::engine_access::get_class_registry(*engine_).find_script_class(std::string(t->type_name));
        if (!nested) { return true; }
        bool any = false;
        for (const class_definition* held : nested->class_family()) {
            if (any || std::find(in_progress.begin(), in_progress.end(), held) != in_progress.end()) { continue; }
            in_progress.push_back(held);
            any = !held->flat_value_semantics();
            const uint32_t n = held->field_slot_count();
            for (uint32_t slot = 0; slot < n && !any; ++slot) {
                any = held->type_can_hold_string(held->get_field_declared_type(held->slot_field(slot)), in_progress);
            }
            in_progress.pop_back();
        }
        return any;
    }
    default: return true;
    }
}

static void add_class_once(std::vector<const class_definition*>& classes, const class_definition* cls) {
    if (std::find(classes.begin(), classes.end(), cls) == classes.end()) { classes.push_back(cls); }
}

bool class_definition::type_tree_runs_destructor(const type_info_ptr& t, std::vector<const class_definition*>& classes, uint8_t mode) const {
    if (!t || t->base_type == script_value_type::jai_any_type || t->is_coroutine || (mode == 7 && t->base_type == script_value_type::jai_function_type)) {
        // an untyped slot holds any value: it runs what some script class runs (a coroutine<Y> slot's handle owns a frame of any locals)
        if (mode == 0 || mode == 3 || mode == 6 || !engine_) { return true; }
        for (const auto& entry : detail::engine_access::get_class_registry(*engine_).script_classes_) {
            const class_definition* cls = entry.second.get();
            if (cls && cls->level_runs(mode)) { return true; }
        }
        return false;
    }
    switch (t->base_type) {
    case script_value_type::jai_null_type:
    case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
    case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
    case script_value_type::jai_weak_ptr_type:
    case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_ivec2_type:
    case script_value_type::jai_ivec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
    case script_value_type::jai_profile_section_type:   // its end closes a section: no script runs
        return false;
    case script_value_type::jai_shared_ptr_type: return mode >= 6 && type_tree_runs_destructor(t->element_type(), classes, mode);
    case script_value_type::jai_function_type: return mode == 3 || mode == 6;
    case script_value_type::jai_array_type: return mode != 2 && type_tree_runs_destructor(t->element_type(), classes, mode);
    case script_value_type::jai_map_type:
        return mode != 2 && (type_tree_runs_destructor(t->key_type(), classes, mode) || type_tree_runs_destructor(t->value_type(), classes, mode));
    case script_value_type::jai_object_type: {
        if (!engine_ || t->type_name.empty()) { return true; }
        auto nested = detail::engine_access::get_class_registry(*engine_).find_script_class(std::string(t->type_name));
        if (nested) { add_class_once(classes, nested.get()); return false; }
        for (const auto& [name, other] : detail::engine_access::get_class_registry(*engine_).script_classes_) {   // a host class runs no script destructor; a handle to one may hold a script subclass
            if (mode >= 6 && other && other->is_subtype_of(std::string(t->type_name))) { add_class_once(classes, other.get()); }
        }
        const auto host = mode == 4 ? detail::engine_access::get_class_definition(engine_, std::string(t->type_name)) : nullptr;
        return host && !host->has_copy_function();
    }
    default: return true;
    }
}

// What of the chain's own one of the walk's questions asks for: a destructor (modes 0, 1, 6, 7), a copy constructor (1, 2, 7), an operator= (7),
// a refused copy (4)
bool class_definition::level_runs(uint8_t mode) const {
    if (!engine_) { return false; }
    return ((mode < 2 || mode >= 6) && chain_declares_destructor(*engine_)) || ((mode == 1 || mode == 2 || mode == 7) && find_copy_constructor_level()) ||
           (mode == 7 && script_assign_operator_id() != 0) || (mode == 4 && nocopy());
}

bool class_definition::classes_run_destructor(std::vector<const class_definition*> classes, size_t first, uint8_t mode) {
    for (size_t i = first; i < classes.size(); ++i) {
        const class_definition* const cls = classes[i];
        if (cls->level_runs(mode) || cls->any_field_type([&](const type_info_ptr& t) { return cls->type_tree_runs_destructor(t, classes, mode); })) { return true; }
        if (!cls->engine_) { continue; }
        for (const class_definition* other : cls->class_family()) {
            if (other->is_script_class()) { add_class_once(classes, other); }
        }
    }
    return false;
}

namespace {
// A death on a parallel region's chunk: the destructor runs on the chunk's own backend in its method sandbox (the barrier admitted
// it), and what a failing one reports waits for the join
bool run_destructor_body_in_region(engine& eng, class_instance* instance, const class_definition* level, const script_value& body) {
    const detail::parallel_region_table* region = detail::engine_access::parallel_state(eng).active_region;
    const detail::parallel_region_table::entry* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
    if (!chunk || !chunk->backend || !chunk->definition_env || !level->is_script_class()) { return false; }
    const auto* shared = body.is_function() ? body.as_function().target<script_method_dispatch>() : nullptr;
    auto ast = static_cast<const script_class_definition*>(level)->get_destructor_ast();
    if (!shared || !ast) { return false; }
    script_method_dispatch dispatch;
    dispatch.eng = shared->eng;
    dispatch.cls = shared->cls;
    dispatch.name_id = shared->name_id;
    dispatch.definition_env = *chunk->definition_env;
    const detail::cleanup_body_scope cleanup(chunk->limits);   // the worker's own allowance, as its budget is its own
    if (cleanup.skip) { return true; }
    detail::dying_instance_pin self(instance);
    const std::vector<script_value> arguments{ script_value::make_class_object(*level, self.handle(), &eng) };
    try {
        auto ran = chunk->backend->execute_method_from(dispatch, ast, arguments[0], arguments, 1);
        if (!ran && chunk->deferred_reports) { chunk->deferred_reports->push_back(detail::deferred_report{ chunk->element(), ran.error(), format_error(ran, *detail::engine_access::get_symbolizer(eng)) }); }
    } catch (...) {
    }
    return true;
}
}

void class_definition::run_destructor_body(class_instance* instance, const class_definition* level, const script_value& body) const {
    if (detail::engine_access::parallel_region_active(*engine_)) [[unlikely]] {
        if (run_destructor_body_in_region(*engine_, instance, level, body)) { return; }
    }
    const detail::cleanup_body_scope cleanup(&detail::engine_access::execution_limits(*engine_));   // a budget overrun's unwind: the shared allowance
    if (cleanup.skip) { return; }
    detail::release_machine* m = detail::engine_access::release_machine_here(*engine_);
    detail::engine_access::run_pin pin(engine_);   // a destructor runs where a release happens: a sleep in it blocks
    std::vector<script_value> arguments;
    if (m && !m->spare_arguments.empty()) {
        arguments = std::move(m->spare_arguments.back());
        m->spare_arguments.pop_back();
    }
    detail::dying_instance_pin self(instance);   // outlives the arguments, cleared on every path below
    try {
        arguments.push_back(script_value::make_class_object(*level, self.handle(), engine_));
        auto ran = body.as_function()(arguments);
        arguments.clear();
        if (!ran) { detail::engine_access::report_script_error(*engine_, format_error(ran, *detail::engine_access::get_symbolizer(*engine_)), ran.error()); }   // reported, never propagated
    } catch (...) {
        arguments.clear();
    }
    if (m && m->spare_arguments.size() < 8) { m->spare_arguments.push_back(std::move(arguments)); }
}

void class_definition::expand_destroy_level(class_instance* instance, const class_definition* level, const class_definition* kept,
                                            std::vector<detail::release_action>& actions, const class_definition* constructed) const {
    if (!level || (kept && (kept == level || kept->derives_from(level)))) { return; }
    if (engine_ && (!constructed || instance->level_constructed(level))) {
        if (const script_value* body = level->destructor_body(*engine_)) {
            detail::dispatch_level_scope level_dispatch(*instance, const_cast<class_definition*>(level), class_instance::cdtor_phase::destruction);
            run_destructor_body(instance, level, *body);
        }
    }
    for (const auto& parent : level->parent_classes_) {
        if (parent) { actions.push_back({parent.get(), 0}); }
    }
    level->for_each_own_field_id([&](uint64_t field) { actions.push_back({nullptr, field}); });
}

script_value class_definition::take_field_for_destroy(class_instance* instance, uint64_t field) const {
    const class_definition* layout = instance->get_class_definition() ? instance->get_class_definition() : this;
    const uint32_t slot = layout->field_slot(field);
    return slot != k_no_field_slot ? instance->take_field_slot(slot) : script_value(std::monostate{}, engine_);
}

const class_definition* class_instance::constructed_level() const {
    return constructed_levels_ == k_nothing_constructed || constructed_levels_ == 0 ? nullptr : class_def_;
}

bool class_instance::level_constructed(const class_definition* level) const {
    if (!class_def_ || constructed_levels_ == k_nothing_constructed) { return false; }
    const auto& order = class_def_->construction_order();
    const auto it = std::find(order.begin(), order.end(), level);
    return it != order.end() && static_cast<size_t>(it - order.begin()) < constructed_levels_;
}

void class_definition::destroy_levels(class_instance* instance, const class_definition* level, const class_definition* kept,
                                      const class_definition* constructed) const {
    if (!level) { return; }
    detail::release_sync sync(engine_);
    detail::release_machine* const m = sync.machine();
    std::vector<detail::release_action> actions;
    if (m && !m->spare_actions.empty()) {
        actions = std::move(m->spare_actions.back());
        m->spare_actions.pop_back();
    }
    actions.push_back({level, 0});
    while (!actions.empty()) {
        const detail::release_action action = actions.back();
        actions.pop_back();
        if (action.level) {
            const size_t mark = m ? m->stack.size() : 0;
            {
                const detail::release_body body(m);
                expand_destroy_level(instance, action.level, kept, actions, constructed);
            }
            if (m && m->stack.size() > mark) {
                std::reverse(m->stack.begin() + static_cast<ptrdiff_t>(mark), m->stack.end());
                detail::release_drive(*engine_, *m, mark);
            }
        } else {
            script_value dying = take_field_for_destroy(instance, action.field);
        }
    }
    if (m && m->spare_actions.size() < 8) { m->spare_actions.push_back(std::move(actions)); }
}

void class_instance::defer_serial_native() noexcept {
    if (!class_def_ || !class_def_->refused_level()) { return; }
    const detail::parallel_region_table* region = detail::engine_access::parallel_state(*owner_).active_region;
    const detail::parallel_region_table::entry* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
    if (!chunk || !chunk->deferred_releases) { return; }
    try {
        chunk->deferred_releases->push_back({ chunk->element(), std::move(*extras_->native) });
        extras_->native.reset();
    } catch (...) {
    }
}

void class_instance::end_fields() noexcept {
    if (class_def_) { release_fields(); } else if (!destructor_armed_) { release_orphan_fields(); }
    while (!flat_fields_.empty()) { flat_fields_.pop_back(); }
}

void class_instance::release_fields() noexcept {
    engine* eng = class_def_->get_engine();
    detail::release_machine* m = eng ? detail::engine_access::release_machine_here(*eng) : nullptr;
    if (!m) { return; }
    const bool driver = !m->deferring;
    if (driver && m->depth < m->depth_limit) {
        ++m->depth;
        while (!flat_fields_.empty()) { flat_fields_.pop_back(); }
        extras_.reset();
        --m->depth;
        return;
    }
    const size_t mark = m->stack.size();
    for (size_t slot = flat_fields_.size(); slot-- > 0;) {   // a shared handle as well: a destructor of a field ahead of it sees it let go
        script_value* cell = flat_fields_.cell(slot);
        if (cell && !cell->trivially_copies()) { m->stack.push_back({std::move(*cell), detail::release_machine::k_no_frame}); }
    }
    if (native()) {
        m->stack.push_back({std::move(*extras_->native), detail::release_machine::k_no_frame});
    }
    if (driver) {
        std::reverse(m->stack.begin() + static_cast<ptrdiff_t>(mark), m->stack.end());
        detail::release_drive(*eng, *m, mark);
    }
}

void class_instance::release_orphan_fields() noexcept {
    std::vector<script_value> work;
    auto take_cells = [&work](class_instance& from) {
        for (size_t slot = 0; slot < from.flat_fields_.size(); ++slot) {
            script_value* cell = from.flat_fields_.cell(slot);
            if (cell && cell->release_cascades()) { work.push_back(std::move(*cell)); }
        }
        if (const script_value* held = from.native(); held && held->release_cascades()) { work.push_back(std::move(*from.extras_->native)); }
    };
    take_cells(*this);
    while (!work.empty()) {
        script_value v = std::move(work.back());
        work.pop_back();
        if (v.raw_storage_index() == script_value::TYPEID_OBJECT) {
            const auto& holder = v.unchecked_object_handle();
            if (holder.unique() && holder->is_instance() && holder->object_use_count() == 1) {
                auto* inner = holder->unchecked_instance();
                if (!inner->class_def_ && !inner->destructor_armed_) { take_cells(*inner); }
            }
        } else if (v.release_flattens()) {
            std::vector<script_value> nested;
            nested.push_back(std::move(v));
            detail::release_work(nested);
        }
    }
}

namespace {
// The instances `value` alone holds, in the order its release would destroy them: the instance it names, or the ones in the
// arrays and maps only it holds (an array's elements last to first, a map's entries from the last key, each value ahead of its key).
// A pinned instance counts the teardown's own handle
void solely_held_instances(const script_value& value, const std::unordered_set<const class_instance*>& pinned,
                           std::vector<const script_value*>& pending, std::vector<class_instance*>& found) {
    const auto consider = [&](const strong_ptr<script_value::object_holder>& holder) {
        if (!holder || !holder->is_instance()) { return; }
        class_instance* held = holder->unchecked_instance();
        if (holder->object_use_count() == (pinned.count(held) ? 2 : 1)) { found.push_back(held); }
    };
    pending.clear();
    pending.push_back(&value);
    while (!pending.empty()) {
        const script_value& next = *pending.back();
        pending.pop_back();
        switch (next.raw_storage_index()) {
        case script_value::TYPEID_OBJECT:
            consider(next.unchecked_object_handle());
            break;
        case script_value::TYPEID_ARRAY: {
            if (!next.release_cascades()) { break; }
            const script_array& elements = *next.unchecked_get_array_storage();
            if (elements.is_inline()) { break; }   // its elements hold scalars alone
            if (elements.kind() == script_array::kind_t::obj) {
                for (size_t i = elements.objs().size(); i-- > 0;) { consider(elements.objs()[i].handle); }
            } else {
                for (const script_value& element : elements.values()) { pending.push_back(&element); }
            }
            break;
        }
        case script_value::TYPEID_MAP: {
            if (!next.release_cascades()) { break; }
            for (const auto& [key, held] : *next.unchecked_get_map_storage()) {
                pending.push_back(&key);
                pending.push_back(&held);
            }
            break;
        }
        default: break;
        }
    }
}
}

void class_definition::run_surviving_destructors(engine& eng, std::vector<strong_ptr<class_instance>>& survivors) {
    std::unordered_set<const class_instance*> pinned;
    std::unordered_map<const class_instance*, class_instance*> sole_holder;
    std::unordered_set<const class_instance*> destroyed;
    std::vector<const script_value*> pending;
    std::vector<class_instance*> found;
    const auto birth_of = [](const class_instance* instance) {
        const uint64_t* birth = detail::object_block::birth(detail::cb_from_object(const_cast<class_instance*>(instance)));
        return birth ? *birth : uint64_t{0};
    };
    for (const auto& survivor : survivors) { pinned.insert(survivor.get()); }
    for (const auto& survivor : survivors) {
        class_instance* holder = survivor.get();
        const auto note = [&](const script_value& member) {
            found.clear();
            solely_held_instances(member, pinned, pending, found);
            for (class_instance* held : found) { if (pinned.count(held)) { sole_holder[held] = holder; } }
        };
        for (size_t slot = 0; slot < holder->flat_fields_.size(); ++slot) {
            if (const script_value* member = holder->flat_fields_.present_cell(slot)) { note(*member); }
        }
    }
    std::vector<class_instance*> order;
    for (size_t i = survivors.size(); i-- > 0;) {
        if (survivors[i]->destructor_armed_) { order.push_back(survivors[i].get()); }
    }
    std::stable_sort(order.begin(), order.end(), [&](const class_instance* a, const class_instance* b) { return birth_of(a) > birth_of(b); });

    struct step {
        strong_ptr<class_instance> instance;
        const class_definition* level = nullptr;   // null: the instance's death begins
    };
    std::vector<step> steps;
    const auto destroy = [&](class_instance* first) {
        steps.push_back({first->strong_from_this(), nullptr});
        while (!steps.empty()) {
            step now = std::move(steps.back());
            steps.pop_back();
            class_instance* instance = now.instance.get();
            if (!instance) { continue; }
            const class_definition* level = now.level;
            if (!level) {
                if (!destroyed.insert(instance).second) { continue; }
                level = instance->class_def_;
                if (!level) { continue; }
            }
            const class_definition* layout = instance->class_def_ ? instance->class_def_ : level;
            if (instance->destructor_armed_ && (!instance->construction_pending_ || instance->level_constructed(level))) {
                if (const script_value* body = level->destructor_body(eng)) {
                    detail::dispatch_level_scope level_dispatch(*instance, const_cast<class_definition*>(level), class_instance::cdtor_phase::destruction);
                    layout->run_destructor_body(instance, level, *body);
                }
            }
            for (const auto& parent : level->parent_classes_) {
                if (parent) { steps.push_back({now.instance, parent.get()}); }
            }
            // the members as the body left them: the last declared one's instances are the next to go
            level->for_each_own_field_id([&](uint64_t field) {
                const class_definition* current = instance->class_def_ ? instance->class_def_ : level;
                const uint32_t slot = current->field_slot(field);
                const script_value* member = slot != k_no_field_slot ? instance->field_slot_value(slot) : nullptr;
                if (!member) { return; }
                found.clear();
                solely_held_instances(*member, pinned, pending, found);
                for (size_t i = found.size(); i-- > 0;) {
                    strong_ptr<class_instance> held = found[i]->strong_from_this();
                    if (!held || destroyed.count(found[i])) { continue; }
                    if (pinned.insert(found[i]).second) { survivors.push_back(held); }
                    steps.push_back({std::move(held), nullptr});
                }
            });
        }
    };
    std::unordered_set<const class_instance*> climbed;
    for (class_instance* candidate : order) {
        if (destroyed.count(candidate)) { continue; }
        // up to the instance no member alone holds; a ring of sole holders starts at its last made member
        class_instance* first = candidate;
        climbed.clear();
        for (class_instance* at = candidate;;) {
            climbed.insert(at);
            const auto holder = sole_holder.find(at);
            if (holder == sole_holder.end() || destroyed.count(holder->second)) { first = at; break; }
            class_instance* up = holder->second;
            if (!climbed.count(up)) { at = up; continue; }
            first = nullptr;
            class_instance* member = up;
            do {
                if (member->destructor_armed_ && !destroyed.count(member) && (!first || birth_of(member) > birth_of(first))) { first = member; }
                member = sole_holder.find(member)->second;
            } while (member != up);
            if (!first) { first = up; }
            break;
        }
        destroy(first);
        if (!destroyed.count(candidate)) { destroy(candidate); }
    }
}

void class_definition::destroy_in_cell(class_instance& instance) {
    if (!instance.class_def_) { return; }
    instance.class_def_->destroy_chain(&instance, instance.class_def_);
    instance.disarm_destructor();
}

void class_definition::release_survivor_members(class_instance& instance) noexcept {
    std::vector<script_value> work;
    if (instance.extras_ && instance.extras_->native) { work.push_back(std::move(*instance.extras_->native)); }
    for (size_t slot = 0; slot < instance.flat_fields_.size(); ++slot) {
        if (script_value* member = instance.flat_fields_.cell(slot)) { work.push_back(std::move(*member)); }
    }
    detail::release_work(work);
}

void class_definition::set_engine_clone_function(engine_clone_function fn) {
    if (engine_) { detail::engine_access::set_class_clone_function(*engine_, this, std::move(fn)); }
}

bool class_definition::has_engine_clone_function() const noexcept {
    return engine_ && detail::engine_access::has_class_clone_function(*engine_, this);
}

std::shared_ptr<void> class_definition::clone_object_for_engine(const void* original, engine* target_eng) const {
    return engine_ ? detail::engine_access::invoke_class_clone_function(*engine_, this, original, target_eng) : nullptr;
}

uint8_t class_definition::compute_rollback_hook_mask(engine& eng) const {
    uint8_t mask = 0;
    if (!methods_.empty()) {
        uint64_t destroy_id = UINT64_MAX, create_id = UINT64_MAX, update_id = UINT64_MAX;
        detail::engine_access::rollback_hook_ids(eng, destroy_id, create_id, update_id);
        if (destroy_id != UINT64_MAX && methods_.find(destroy_id) != methods_.end()) {
            mask |= k_rollback_destroy_hook;
        }
        if (create_id != UINT64_MAX && methods_.find(create_id) != methods_.end()) {
            mask |= k_rollback_create_hook;
        }
        if (update_id != UINT64_MAX && methods_.find(update_id) != methods_.end()) {
            if (own_method_has_arity(update_id, 1)) { mask |= k_rollback_update1_hook; }
            if (own_method_has_arity(update_id, 0) || !(mask & k_rollback_update1_hook)) { mask |= k_rollback_update0_hook; }
        }
    }
    for (const auto& parent : parent_classes_) {
        if (parent) { mask |= parent->compute_rollback_hook_mask(eng); }
    }
    if (cpp_base_class_) {
        mask |= cpp_base_class_->compute_rollback_hook_mask(eng);
    }
    return mask;
}

JAI_NOINLINE void class_definition::refresh_dtor_and_hook_mask() const {
    assert(memo_fill_outside_region() && "the destructor probe filled inside a parallel region: the barrier primes it (prime_region_memos)");
    uint8_t mask = 0;
    if (auto eng = engine_) {
        if (is_script_class() && chain_declares_destructor(*eng)) {
            mask |= k_has_script_dtor_flag;
        }
        if (detail::engine_access::has_rollback_hooks(*eng)) [[unlikely]] {
            mask |= compute_rollback_hook_mask(*eng);
        }
    }
    dtor_and_hook_mask_ = mask;
    dtor_memo_epoch_ = method_epoch_;
}

namespace detail {

namespace {
JAI_NOINLINE void end_pinned_instance(class_instance* object, control_block_base* cb) noexcept {
    std::shared_ptr<class_definition>& pin = *object_block::definition_pin(cb);
    if (pin) { instance_deleter{std::move(pin)}(object); } else { class_instance::free_allocation(object, cb); }
}
}

void strong_last_release<class_instance>::run(class_instance* object, control_block_base* cb) noexcept {
#ifndef NDEBUG
    // An instance's death runs its destructors, the class's registry and the release machine on the engine: dropping the
    // last handle on another thread while the engine runs is a race (a value belongs to its engine's thread)
    if (const class_definition* def = object->get_class_definition(); def && def->get_engine()) {
        assert(engine_access::debug_releases_here(*def->get_engine()) && "a script instance died on another thread while its engine runs");
    }
#endif
    if (object_block::pinned(cb)) [[unlikely]] {
        end_pinned_instance(object, cb);
        return;
    }
    class_instance::free_allocation(object, cb);
}

bool release_machine::defers(engine& eng, const class_instance& dying) {
    if (deferring) { return true; }
    if (bodies == 0 || !native_stack_release_low()) { return false; }
    if (stack.size() <= waiting_from) {
        waiting_from = stack.size();
        newest = engine_access::next_destructor_instance_birth(eng);
        region_made = region ? region->instances.size() : 0;
    }
    control_block_base* const block = cb_from_object(const_cast<class_instance*>(&dying));
    if (const uint64_t* const birth = block ? object_block::birth(block) : nullptr; birth && *birth != 0) { return newest == 0 || *birth <= newest; }
    return stack.size() - waiting_from < region_made;
}

void instance_deleter::operator()(class_instance* ptr) const noexcept {
    if (!ptr) { return; }
    engine* eng = def->get_engine();
    release_machine* m = eng ? engine_access::release_machine_here(*eng) : nullptr;
    const class_definition* constructed = ptr->construction_pending() ? ptr->constructed_level() : nullptr;
    const bool run_chain = !ptr->construction_pending() || constructed;
    const bool waits = m && m->defers(*eng, *ptr);
    if (m && (waits || m->depth >= m->depth_limit)) {
        release_instance_frame(*eng, *m, ptr, def, run_chain, constructed, !waits);
        return;
    }
    if (m) { ++m->depth; }
    if (run_chain) {
        const class_definition* now = ptr->get_class_definition();   // a re-classed instance dies as its class now
        if (!now) { now = def.get(); }
        now->destroy_levels(ptr, now, nullptr, constructed);
    }
    class_instance::free_allocation(ptr);
    if (m) { --m->depth; }
}

namespace {
template <typename F>
void release_step(release_machine& m, F&& drop) {
    const size_t mark = m.stack.size();
    const bool deferring = m.deferring;
    const size_t step_mark = m.step_mark;
    m.deferring = true;
    m.step_mark = mark;
    drop();
    m.deferring = deferring;
    m.step_mark = step_mark;
    if (m.stack.size() - mark > 1) { std::reverse(m.stack.begin() + static_cast<ptrdiff_t>(mark), m.stack.end()); }
}

uint32_t take_frame(release_machine& m) {
    if (m.free_frames.empty()) {
        m.frames.emplace_back();
        return static_cast<uint32_t>(m.frames.size() - 1);
    }
    const uint32_t index = m.free_frames.back();
    m.free_frames.pop_back();
    return index;
}
}

void release_coroutine_frame(engine& eng, release_machine& m, coroutine_contents&& contents) {
    const bool driver = !m.deferring;
    const size_t mark = m.stack.size();
    const uint32_t index = take_frame(m);
    m.frames[index].coroutine = std::make_unique<coroutine_contents>(std::move(contents));
    m.stack.push_back({script_value(std::monostate{}, &eng), index});
    if (driver) { release_drive(eng, m, mark); }
}

void release_instance_frame(engine& eng, release_machine& m, class_instance* instance, std::shared_ptr<class_definition> owner,
                            bool run_chain, const class_definition* constructed, bool driver) {
    const size_t mark = m.stack.size();
    const uint32_t index = take_frame(m);
    release_frame& frame = m.frames[index];
    const class_definition* now = instance->get_class_definition();
    frame.instance = instance;
    frame.owner = std::move(owner);
    frame.allocation = instance->weak_from_this();
    frame.root = now ? now : frame.owner.get();
    frame.kept = nullptr;
    frame.constructed = constructed;
    frame.actions.clear();
    if (run_chain && !engine_access::suppress_script_destructors(eng)) { frame.actions.push_back({frame.root, 0}); }
    frame.delete_at_end = true;
    m.stack.push_back({script_value(std::monostate{}, &eng), index});
    if (driver) { release_drive(eng, m, mark); }
}

void release_drive(engine& eng, release_machine& m, size_t mark) {
    std::vector<release_action> expanded;
    while (m.stack.size() > mark) {
        const uint32_t index = m.stack.back().frame;
        if (index == release_machine::k_no_frame) {
            script_value dying = std::move(m.stack.back().value);
            m.stack.pop_back();
            release_step(m, [&] { script_value gone = std::move(dying); });
            continue;
        }
        release_frame& frame = m.frames[index];
        if (coroutine_contents* const coroutine = frame.coroutine.get()) {
            bool let_go = false;
            release_step(m, [&] { let_go = coroutine->release_next(); });
            if (!let_go) {   // its entry is the last again
                m.stack.pop_back();
                m.frames[index].coroutine.reset();
                m.free_frames.push_back(index);
            }
            continue;
        }
        class_instance* instance = frame.instance;
        if (frame.actions.empty()) {
            m.stack.pop_back();
            const bool del = frame.delete_at_end;
            std::shared_ptr<class_definition> owner = std::move(frame.owner);
            weaker_ptr<class_instance> allocation = std::move(frame.allocation);
            frame.instance = nullptr;
            m.free_frames.push_back(index);
            if (del) { release_step(m, [&] { class_instance::free_allocation(instance); }); }
            continue;
        }
        const release_action action = frame.actions.back();
        frame.actions.pop_back();
        const class_definition* root = frame.root;
        if (action.level) {
            const class_definition* kept = frame.kept;
            expanded.clear();
            const size_t left = m.stack.size();
            {
                const release_body body(&m);
                root->expand_destroy_level(instance, action.level, kept, expanded, m.frames[index].constructed);   // the body may grow the frames: re-index after
            }
            std::reverse(m.stack.begin() + static_cast<ptrdiff_t>(left), m.stack.end());
            auto& actions = m.frames[index].actions;
            actions.insert(actions.end(), expanded.begin(), expanded.end());
        } else {
            script_value dying = root->take_field_for_destroy(instance, action.field);
            if (dying.release_cascades()) { release_step(m, [&] { script_value gone = std::move(dying); }); }
        }
    }
}

release_sync::release_sync(engine* eng) noexcept {
    release_machine* m = machine_ = eng ? engine_access::release_machine_here(*eng) : nullptr;
    if (!m || !m->deferring) { return; }
    finished_step_ = true;
    const size_t step_mark = m->step_mark;
    if (m->stack.size() - step_mark > 1) { std::reverse(m->stack.begin() + static_cast<ptrdiff_t>(step_mark), m->stack.end()); }
    m->deferring = false;
    release_drive(*eng, *m, step_mark);
}

release_sync::~release_sync() {
    if (finished_step_) { machine_->deferring = true; }
}

} // namespace detail

// A copy fact under the destructor fact's epoch (value_tree_runs_destructor refreshes it and forgets the copy facts): mode 1 and 2
// walk the value tree, mode 0 asks the chain for a copy constructor, mode 4 for one or a tree that can hold a callable
bool class_definition::copy_fact(uint16_t fact, uint8_t mode) const {
    const uint64_t epoch = engine_ ? detail::engine_access::definition_epoch(*engine_) : 0;
    if (destructor_tree_epoch_ != epoch || !engine_) { value_tree_runs_destructor(); }
    if (!(copy_facts_ & fact)) {
        assert((!engine_ || !detail::engine_access::parallel_region_active(*engine_)) && "a copy fact filled inside a parallel region: the barrier primes it (prime_region_memos)");
        bool answer;
        if (mode == 0) {
            answer = find_copy_constructor_level() != nullptr;
        } else if (mode == 4) {
            const bool constructed = copy_fact(copy_fact_level, 0);
            answer = copy_fact(copy_fact_callable, 3) || constructed;
        } else if (mode == 5) {
            answer = inline_layout_fits();
        } else {
            answer = classes_run_destructor({this}, 0, mode);
        }
        copy_facts_ = static_cast<uint16_t>(copy_facts_ | fact | (answer ? fact << 1 : 0));
    }
    return (copy_facts_ & (fact << 1)) != 0;
}

bool class_definition::fact_or_unprimed(uint16_t fact, uint8_t mode) const {
    const bool filled = engine_ && destructor_tree_epoch_ == detail::engine_access::definition_epoch(*engine_) && (copy_facts_ & fact);
    return (!filled && !memo_fill_outside_region()) || copy_fact(fact, mode);   // a class the barrier did not prime may
}

bool class_definition::end_runs_destructor() const { return fact_or_unprimed(copy_fact_end, 6); }

bool class_definition::store_runs_script() const { return fact_or_unprimed(copy_fact_store, 7); }

bool class_definition::value_tree_copies_observably() const { return copy_fact(copy_fact_tree, 1); }

bool class_definition::value_tree_runs_copy_constructor() const { return copy_fact(copy_fact_ctor_tree, 2); }

bool class_definition::value_tree_holds_callable() const { return copy_fact(copy_fact_callable, 3); }

uint8_t class_definition::copy_care() const {
    if (engine_ && destructor_tree_epoch_ == detail::engine_access::definition_epoch(*engine_) && (copy_facts_ & copy_fact_care)) [[likely]] { return copy_care_; }
    copy_care_ = 0;
    if (copy_fact(copy_fact_care, 4)) {
        copy_care_ = static_cast<uint8_t>(((copy_facts_ & (copy_fact_callable << 1)) ? copy_care_watch : 0) | ((copy_facts_ & (copy_fact_level << 1)) ? copy_care_constructor : 0));
    }
    return copy_care_;
}

namespace {
// One argument is enough, and the first parameter names the class: T(const T&) or T(T&), any further one with a default
bool declares_copy_constructor(const class_definition& cls, const function_decl& ctor) {
    if (ctor.parameters.empty() || !arity_accepts(ctor.parameters, 1)) { return false; }
    const parameter& p = ctor.parameters[0];
    const type_info* t = p.type.get();
    if (t && t->base_type == script_value_type::jai_reference_type) { t = t->type_params.empty() ? nullptr : t->type_params[0].get(); }
    else if (!p.is_reference) { return false; }
    return t && t->base_type == script_value_type::jai_object_type && cls.get_name() == t->type_name;
}
}

const class_definition* class_definition::find_copy_constructor_level() const {
    if (detail::declared_copy_constructor(*this)) { return this; }
    for (const auto& parent : get_parent_classes()) {
        if (const class_definition* level = parent ? parent->find_copy_constructor_level() : nullptr) { return level; }
    }
    return nullptr;
}

const class_definition* class_definition::copy_constructor_level() const {
    return copy_fact(copy_fact_level, 0) ? find_copy_constructor_level() : nullptr;
}

namespace detail {
std::shared_ptr<function_decl> declared_copy_constructor(const class_definition& level) {
    std::shared_ptr<function_decl> result;
    if (!level.is_script_class()) { return result; }
    for (const auto& ctor : static_cast<const script_class_definition&>(level).get_constructor_asts()) {   // of two, the call of one argument takes the one that needs no default
        if (ctor && declares_copy_constructor(level, *ctor) && (!result || ctor->parameters.size() < result->parameters.size())) { result = ctor; }
    }
    return result;
}

bool handle_converts_itself(const script_value& handle, const type_info& target) {
    const class_instance* instance = handle.unchecked_object_handle()->instance();
    engine* eng = instance ? instance->get_engine() : nullptr;
    if (!eng || handle_holds_class(handle, target.type_name, eng)) { return false; }
    const auto cls = engine_access::get_class_definition(eng, target.type_name);
    return cls && cls->is_script_class();
}

namespace {
// a copy of the value runs a destructor or a user copy constructor (observable: containers answer for their elements and entries), a
// move of it runs a user copy constructor (move: a container moves its storage), or a copy of it runs a user copy constructor
// (copy_constructor: containers answer for their elements and entries), or it holds any object by value (objects); a handle copies nothing
enum class copy_question : uint8_t { observable, move, copy_constructor, objects };

bool value_copy_runs(const script_value& in, copy_question question, int depth);

bool object_copy_runs(const type_info* tag, const strong_ptr<script_value::object_holder>& holder, copy_question question, int depth) {
    if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) { return false; }
    if (question == copy_question::objects) { return true; }
    if (!holder || !holder->is_instance()) { return false; }
    class_instance* instance = holder->unchecked_instance();
    const class_definition* cls = instance->get_class_definition();
    if (question != copy_question::copy_constructor) {
        if (!cls || !cls->is_script_class()) { return false; }
        return question == copy_question::observable ? cls->value_tree_copies_observably() : cls->value_tree_runs_copy_constructor();
    }
    // the object alone answers, never what its fields' types could hold: a container field copies its elements, a by-value field its own
    if ((cls && cls->copy_constructor_level()) || depth > 32) { return true; }
    bool runs = false;
    instance->for_each_field([&](uint64_t, const script_value& field) {
        const size_t fi = field.deref().raw_storage_index();
        runs = runs || ((fi == script_value::TYPEID_ARRAY || fi == script_value::TYPEID_MAP || fi == script_value::TYPEID_OBJECT) && value_copy_runs(field, question, depth + 1));
    });
    return runs;
}

bool value_copy_runs(const script_value& in, copy_question question, int depth) {
    const bool move = question == copy_question::move;
    const script_value& v = in.deref();
    switch (v.raw_storage_index()) {
    case script_value::TYPEID_OBJECT: return object_copy_runs(v.type_info_raw(), v.unchecked_object_handle(), question, depth);
    case script_value::TYPEID_ARRAY: {
        const auto& node = v.unchecked_get_array_storage();
        if (!node || move) { return false; }
        if (node->is_inline()) { return question == copy_question::objects; }   // an inline class runs no copy constructor
        if (node->kind() == script_array::kind_t::obj) {
            for (const obj_slot& element : node->objs()) { if (object_copy_runs(element.tag.get(), element.handle, question, depth + 1)) { return true; } }
            return false;
        }
        if (node->kind() != script_array::kind_t::hetero) { return false; }
        if (depth > 32) { return true; }
        for (const script_value& element : node->values()) { if (value_copy_runs(element, question, depth + 1)) { return true; } }
        return false;
    }
    case script_value::TYPEID_MAP: {
        if (move) { return false; }
        if (depth > 32) { return true; }
        for (const auto& [key, value] : v.as_map()) {
            if (value_copy_runs(key, question, depth + 1) || value_copy_runs(value, question, depth + 1)) { return true; }
        }
        return false;
    }
    default: return false;
    }
}
}

bool value_copies_observably(const script_value& v) { return value_copy_runs(v, copy_question::observable, 0); }
bool move_runs_copy_constructor(const script_value& v) { return value_copy_runs(v, copy_question::move, 0); }
bool copy_runs_copy_constructor(const script_value& v) { return value_copy_runs(v, copy_question::copy_constructor, 0); }
bool value_holds_objects(const script_value& v) { return value_copy_runs(v, copy_question::objects, 0); }

namespace {
using class_question = bool (class_definition::*)() const;

// Whether a class the type can hold answers: one it names, a host base's script subclasses, any behind an untyped slot
bool type_answers(const type_info* t, engine& eng, class_question asks) {
    while (t && !t->is_coroutine && (t->base_type == script_value_type::jai_array_type || t->base_type == script_value_type::jai_shared_ptr_type)) { t = t->element_type().get(); }
    if (!t || t->is_coroutine) { return true; }
    if (t->base_type == script_value_type::jai_map_type) { return type_answers(t->key_type().get(), eng, asks) || type_answers(t->value_type().get(), eng, asks); }
    if (t->base_type != script_value_type::jai_object_type) { return t->may_own_instance(); }
    const std::string name(t->type_name);
    auto& registry = engine_access::get_class_registry(eng);
    if (const auto cls = registry.find_script_class(name)) { return (cls.get()->*asks)(); }
    for (const auto& [_, cls] : registry.script_classes_) { if (cls && cls->is_subtype_of(name) && (cls.get()->*asks)()) { return true; } }
    return false;
}
}

bool type_end_runs_destructor(const type_info* t, engine& eng) { return type_answers(t, eng, &class_definition::end_runs_destructor); }

bool function_end_runs_destructor(const script_function& function, engine& eng, bool captured) {
    if (const auto* bound = function.target<bound_method_fn>()) { return end_runs_destructor(bound->this_obj, eng, true); }
    if (const auto* mint = function.target<coroutine_mint>()) { return !mint->object.is_null() || (mint->closure && !mint->closure->is_program_scope()); }   // what it holds may hold anything
    const auto* thunk = function.target<script_callable_thunk>();
    if (!thunk) { return false; }
    if (const auto& receiver = thunk->payload.this_obj()) { return end_runs_destructor(*receiver, eng, true); }
    if (!thunk->payload.fn) { return false; }
    const script_defined_function& fn = *thunk->payload.fn;
    const auto* captures = fn.captures_ptr();
    if (!fn.program_lifetime() || fn.declaring_scope_raw) { return true; }   // the scope it holds may hold anything
    if (captured) { return fn.captures_this || (captures && !captures->empty()); }   // closures chain: no walk
    if (fn.captures_this && end_runs_destructor(fn.captured_this, eng, true)) { return true; }
    const auto shared = []<class H>(const H* holder) { return cb_from_object(const_cast<H*>(holder))->get_strong_count() > 1; };
    for (size_t i = 0; captures && i < captures->size(); ++i) {
        const auto* cell = captures->at(i).get_reference_holder();
        if (cell && captures->is_by_ref(i) && shared(cell)) { continue; }   // the variable is someone else's
        if (end_runs_destructor(cell && cell->has_cell ? *cell->cell() : captures->at(i), eng, true)) { return true; }
    }
    return false;
}

namespace {
bool value_answers(const script_value& v, engine& eng, class_question asks, bool captured) {
    switch (v.raw_storage_index()) {
    case script_value::TYPEID_OBJECT: {
        const auto& holder = v.unchecked_object_handle();
        if (!holder || !holder->is_instance()) { return holder && holder->is_coroutine_handle(); }   // its frame holds any locals
        const class_definition* cls = holder->unchecked_instance()->get_class_definition();
        return cls && (cls->*asks)();
    }
    case script_value::TYPEID_ARRAY: {
        const auto& node = v.unchecked_get_array_storage();
        return node && !node->empty() && (node->kind() == script_array::kind_t::obj || node->kind() == script_array::kind_t::hetero) && type_answers(v.type_info_raw(), eng, asks);
    }
    case script_value::TYPEID_MAP: return !v.as_map().empty() && type_answers(v.type_info_raw(), eng, asks);
    case script_value::TYPEID_FUNCTION: return function_end_runs_destructor(v.unchecked_as_function(), eng, captured);
    default: return v.raw_storage_index() == script_value::TYPEID_REFERENCE && captured;
    }
}
}

bool end_runs_destructor(const script_value& v, engine& eng, bool captured) { return value_answers(v, eng, &class_definition::end_runs_destructor, captured); }

bool store_runs_script(const script_value& v, engine& eng) { return value_answers(v, eng, &class_definition::store_runs_script, false); }

bool call_returns_class_value(const call_expr& call, engine& eng) {
    const auto by_value = [](const type_info* t) { return t && t->base_type == script_value_type::jai_object_type && !t->type_name.empty(); };
    std::shared_ptr<const function_decl> decl = call.proven_callee_decl.lock();
    if (!decl) { decl = call.proven_method_decl.lock(); }
    if (decl) { return by_value(decl->return_type.get()); }
    if (call.callee && call.callee->get_type() == node_type::identifier_expr) {
        const auto& name = static_cast<const identifier_expr*>(call.callee.get())->name;
        if (auto cls = engine_access::get_class_definition(eng, std::string(name)); cls && cls->is_script_class()) { return true; }   // a construction
        // a program-scope function the checker left unresolved here: its declared return type
        if (const auto id = engine_access::get_symbolizer(eng)->find(name)) {
            if (const script_value* fn = engine_access::get_global_environment(eng)->get_value_ptr(*id); fn && fn->is_function()) {
                const auto* thunk = fn->unchecked_as_function().target<script_callable_thunk>();
                if (thunk && thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn) { return by_value(thunk->payload.fn->return_type.get()); }
            }
        }
    }
    return false;
}

void raise_nocopy_copied(std::string_view class_name) {
    throw runtime_error("Cannot copy an instance of nocopy class '" + std::string(class_name) + "': hold it by reference (auto&/var&) or share it (shared_ptr)");
}

// level's object as its copy constructor builds it from the source; null where the constructor raised or none could run
static strong_ptr<class_instance> copy_construct_level(const class_instance& source, const class_definition* level) {
    class_definition* cls = source.get_class_definition();
    engine* eng = source.get_engine();
    execution_backend* backend = eng ? engine_access::calling_backend(*eng) : nullptr;
    if (!backend || backend->is_unwinding()) { return nullptr; }
    // a parallel region's chunk constructs with its own constructor value (the barrier admitted the copy constructor of every class
    // its objects can be): the engine's is one value, whose count no two chunks may move
    script_value constructor(std::monostate{}, eng);
    const uint64_t name_id = engine_access::symbolize(*eng, level->get_name());
    if (auto chunk_constructor = parallel_chunk_binding(*eng, name_id)) {
        if (!chunk_constructor->is_function()) { throw runtime_error(eng->format_error(parallel_copy_not_admitted(name_id))); }   // its walk refused
        constructor = std::move(*chunk_constructor);
    } else if (auto shared_constructor = engine_access::get_global_environment(*eng)->get(name_id)) {
        constructor = std::move(shared_constructor.value());
    }
    if (!constructor.is_function()) { return nullptr; }
    // the source binds the constructor's const T& as itself: a reference, never a copy
    std::vector<script_value> args{ script_value::make_cell_reference(script_value::make_class_object(*cls, source.weak_from_this().lock(), eng), eng) };
    auto made = constructor.as_function()(args);
    if (!made) { throw runtime_error(eng->format_error(made)); }
    if (backend->is_unwinding() || !made.value().is_object()) { return nullptr; }
    return made.value().get_class_instance();
}

strong_ptr<class_instance> copy_construct_instance(const class_instance& source, const class_definition* level) {
    class_definition* cls = source.get_class_definition();
    strong_ptr<class_instance> copy = copy_construct_level(source, level);
    if (!copy) {
        copy = cls->allocate_instance();
        copy->set_class_definition(cls);
        copy->construction_pending(true);
        return copy;
    }
    if (level != cls) {
        // C++'s implicit copy constructor below `level`: the object becomes the source's class and the fields the levels below
        // `level` declare are copies of the source's
        copy->reclass(std::const_pointer_cast<class_definition>(cls->shared_from_this()));
        const uint32_t n = cls->field_slot_count();
        for (uint32_t slot = 0; slot < n; ++slot) {
            const uint64_t id = cls->slot_field(slot);
            if (level->field_slot(id) != class_definition::k_no_field_slot || cls->slot_is_cpp_property(slot)) { continue; }
            if (const script_value* from = source.find_field_value(id)) { copy->set_field(id, from->deref().clone_element()); }
        }
    }
    return copy;
}

void copy_construct_base(class_instance& instance, const class_definition& base, const script_value& source) {
    const class_instance* from = source.deref().peek_class_instance();
    if (!from) { return; }
    if (base.nocopy()) { raise_nocopy_copied(base.get_name()); }
    const class_definition* level = base.copy_constructor_level();
    const strong_ptr<class_instance> built = level ? copy_construct_level(*from, level) : nullptr;
    if (level && !built) { return; }
    const class_definition* host = &base;
    while (host && host->is_script_class()) { host = host->parent_ptr(); }
    if (host && from->native()) { instance.copy_native(*from); }
    const uint32_t n = base.field_slot_count();
    for (uint32_t slot = 0; slot < n; ++slot) {
        if (base.slot_is_cpp_property(slot)) { continue; }
        const uint64_t id = base.slot_field(slot);
        const bool above = built && level->field_slot(id) != class_definition::k_no_field_slot;
        const script_value* value = above ? built->find_field_value(id) : from->find_field_value(id);
        if (value) { instance.set_field(id, above ? value->deref() : value->deref().clone_element()); }
    }
    if (base.copy_care() & class_definition::copy_care_watch) {
        rebind_copied_callables(*from, instance);
        if (built) { rebind_copied_callables(*built, instance); }
    }
    if (built) { built->construction_pending(true); }   // its fields are the instance's now: no destructor of its own
}
}

bool class_definition::value_tree_runs_destructor() const {
    const uint64_t epoch = engine_ ? detail::engine_access::definition_epoch(*engine_) : 0;
    if (destructor_tree_epoch_ == epoch && engine_) { return destructor_tree_cached_; }
    assert(memo_fill_outside_region() && "value_tree_runs_destructor filled inside a parallel region: the barrier primes it (prime_region_memos)");
    destructor_tree_cached_ = classes_run_destructor({this}, 0, 0);
    destructor_tree_epoch_ = epoch;
    copy_facts_ = 0;
    return destructor_tree_cached_;
}

std::vector<std::shared_ptr<class_definition>> class_definition::derived_classes() const {
    std::vector<std::shared_ptr<class_definition>> result;
    for (const auto& listed : ever_derived_) {
        auto derived = listed.lock();
        if (derived && std::any_of(derived->parent_classes_.begin(), derived->parent_classes_.end(), [this](const auto& base) { return base.get() == this; })) { result.push_back(std::move(derived)); }
    }
    return result;
}

std::vector<const class_definition*> class_definition::class_family() const {
    std::vector<const class_definition*> result{this};
    for (size_t i = 0; i < result.size(); ++i) {
        for (const auto& listed : result[i]->ever_derived_) {
            const auto derived = listed.lock();
            if (derived && std::find(result.begin(), result.end(), derived.get()) == result.end()) { result.push_back(derived.get()); }
        }
    }
    return result;
}

const std::vector<uint32_t>& class_definition::string_reachable_slots() const {
    const uint64_t epoch = engine_ ? detail::engine_access::class_definition_epoch(*engine_) : 0;
    if (string_slots_epoch_ == epoch && engine_) { return string_slots_cached_; }
    assert(memo_fill_outside_region() && "string_reachable_slots filled inside a parallel region: the barrier primes it (prime_region_memos)");
    string_slots_cached_.clear();
    std::vector<const class_definition*> in_progress;
    const uint32_t n = field_slot_count();
    for (uint32_t slot = 0; slot < n; ++slot) {
        if (type_can_hold_string(get_field_declared_type(slot_field(slot)), in_progress)) { string_slots_cached_.push_back(slot); }
    }
    string_slots_epoch_ = epoch;
    return string_slots_cached_;
}
bool class_definition::flat_value_semantics_impl(std::vector<const class_definition*>& in_progress, bool host_values) const {
    if (class_type_ != script_class && class_type_ != vm_class) {
        return false;
    }
    if (cpp_base_class_) {
        return false;
    }
    for (const class_definition* visiting : in_progress) {
        if (visiting == this) {
            return false;   // declared-type cycle: unconstructible by value, never flat
        }
    }
    in_progress.push_back(this);
    bool flat = true;
    for (const auto& parent : parent_classes_) {
        if (!parent || !parent->flat_value_semantics_impl(in_progress, host_values)) {
            flat = false;
            break;
        }
    }
    if (flat) {
        for (const auto& [field_id, field_default] : field_defaults_) {
            (void)field_default;
            if (!flat_field_type(get_field_declared_type(field_id), in_progress, host_values)) {
                flat = false;
                break;
            }
        }
    }
    in_progress.pop_back();
    return flat;
}

// Transitive value-closure (any type that cannot point at something else
// qualifies - primitives, strings, containers OF value-closed types to any depth,
// nested flat classes). What poisons: shared_ptr/weak_ptr/function/reference (their
// semantics IS pointing elsewhere) and auto/var (no store-enforced shape).
bool class_definition::flat_field_type(const type_info_ptr& t, std::vector<const class_definition*>& in_progress, bool host_values) const {
    if (!t) {
        return false;   // auto/untyped field: no store-enforced shape to lean on
    }
    switch (t->base_type) {
    case script_value_type::jai_int_type:
    case script_value_type::jai_float_type:
    case script_value_type::jai_bool_type:
    case script_value_type::jai_char_type:
    case script_value_type::jai_string_type:
    case script_value_type::jai_utf8_string_type:
    case script_value_type::jai_vec2_type:
    case script_value_type::jai_ivec2_type:
    case script_value_type::jai_vec3_type:
    case script_value_type::jai_ivec3_type:
    case script_value_type::jai_vec4_type:
    case script_value_type::jai_color_type:
        return true;
    case script_value_type::jai_array_type:
        return flat_field_type(t->element_type(), in_progress, host_values);
    case script_value_type::jai_map_type:
        return flat_field_type(t->key_type(), in_progress, host_values) &&
               flat_field_type(t->value_type(), in_progress, host_values);
    case script_value_type::jai_object_type: {
        if (t->is_enum) {
            return true;   // an enum's value is an int
        }
        if (!engine_ || t->type_name.empty()) {
            return false;
        }
        const std::string name(t->type_name);
        auto nested = detail::engine_access::get_class_registry(*engine_).find_script_class(name);
        if (!nested && host_values) {
            const auto& hosts = detail::engine_access::get_class_registry(*engine_).cpp_classes_;
            return hosts.find(name) != hosts.end();   // a bound C++ class held by value: its object is proven by identity
        }
        return nested && nested->flat_value_semantics_impl(in_progress, host_values);
    }
    default:
        return false;   // function, shared_ptr/weak_ptr (reference semantics), reference, var
    }
}

checked_result<void> class_registry::register_script_class(std::shared_ptr<script_class_definition> class_def, const class_decl* a_declaration) {
    if (!class_def) {
        return checked_result<void>(make_error_code(runtime_error_code::class_not_found));
    }

    auto& slot = script_classes_[class_def->get_name()];
    const bool first_definition = slot != class_def;   // redefinitions re-register the same object
    slot = class_def;
    script_classes_by_type_id_[class_def->get_type_id()] = class_def;

    if (first_definition) {
        if (engine* eng = class_def->get_engine()) { detail::engine_access::note_class_defined(*eng, class_def->get_name(), a_declaration); }
    }
    return {};
}

checked_result<void> class_registry::register_cpp_class(std::shared_ptr<class_definition> class_def) {
    if (!class_def) {
        return checked_result<void>(make_error_code(runtime_error_code::class_not_found));
    }

    cpp_classes_[class_def->get_name()] = class_def;

    return {};
}

std::shared_ptr<script_class_definition> class_registry::find_script_class(const std::string& name) {
    auto it = script_classes_.find(name);
    return (it != script_classes_.end()) ? it->second : nullptr;
}

std::shared_ptr<script_class_definition> class_registry::find_script_class(uint64_t type_id) const {
    auto it = script_classes_by_type_id_.find(type_id);
    return it != script_classes_by_type_id_.end() ? it->second : nullptr;
}

namespace detail {

namespace {
    // The class is another than it was, or a new one joins its bases' lines: the code that rests on what a line answers to is dropped
    // (vm_compiler::whole_line)
    void note_class_line(engine& eng, const class_definition& cls, bool joins = false) {
        std::vector<const class_definition*> line = joins ? std::vector<const class_definition*>{&cls} : cls.class_family();
        if (joins) {
            for (size_t i = 0; i < line.size(); ++i) {
                const class_definition* const level = line[i];
                for (const auto& base : level->get_parent_classes()) { if (base) { line.push_back(base.get()); } }
                if (const auto host = level->get_cpp_base_class()) { line.push_back(host.get()); }
            }
        } else {
            for (const auto& [name, level] : engine_access::get_class_registry(eng).script_classes_) {
                const auto family = level ? level->class_family() : std::vector<const class_definition*>();
                if (std::find(family.begin(), family.end(), &cls) != family.end()) { line.push_back(level.get()); }
            }
        }
        std::vector<uint64_t> names;
        for (const class_definition* at : line) { names.push_back(engine_access::get_symbolizer(eng)->get_class_var_id_with_view(at->get_type_id()).first); }
        engine_access::note_names_moved(eng, names);
    }

    // A redefinition that can run an initializer is undone when one fails (docs/site/embedding/07-hot-reload.html "A reload that
    // is rejected"): the definition, the constructor's value, the migration record and every live object's fields, as they stood
    // before the first edit
    struct redefinition_undo {
        struct live_object {
            weaker_ptr<class_instance> instance;
            std::vector<std::pair<uint64_t, script_value>> held;
        };
        std::shared_ptr<script_class_definition> cls;
        bool moves_fields = false;   // other instance fields, or other bases
        std::unique_ptr<script_class_definition> before;
        uint64_t constructor_id = 0;
        std::optional<script_value> constructor;
        std::pair<size_t, std::vector<field_migration_report>> record;
        std::vector<live_object> objects;
        std::vector<std::pair<uint64_t, script_value>> statics;   // what each constant and each retyped one held

        void reject(engine& eng, environment& global_env) {
            cls->reject_redefinition(*before);
            for (auto& [id, held] : statics) {
                engine_access::note_names_moved(eng, {declared_names::member(id)});
                (void)cls->set_static_field(id, std::move(held));
            }
            for (const auto& object : objects) {
                if (auto instance = object.instance.lock()) { instance->restore_fields(object.held); }
            }
            if (constructor) { global_env.define(constructor_id, *constructor); }
            engine_access::restore_hot_reload_record(eng, std::move(record));
            engine_access::bump_class_definition_epoch(eng);
            engine_access::bump_definition_epoch(eng);
            engine_access::note_class_shape_change(eng);
            note_class_line(eng, *cls);
        }
    };

    // The live objects a redefinition of cls migrates, its own and those of every class derived from it, each with the fields it holds
    std::vector<redefinition_undo::live_object> live_objects_of(engine& eng, const class_definition& cls) {
        std::vector<redefinition_undo::live_object> objects;
        for (const auto& [name, level] : engine_access::get_class_registry(eng).script_classes_) {
            if (!level || !level->derives_from(&cls)) { continue; }
            for (const auto& weak : level->registered_instances()) {
                auto instance = weak.lock();
                if (!instance) { continue; }
                redefinition_undo::live_object object{weak, {}};
                instance->for_each_field([&](uint64_t id, script_value& value) { object.held.emplace_back(id, value); });
                objects.push_back(std::move(object));
            }
        }
        return objects;
    }

    // Other fields or bases move what every object holds. While a base's constructor runs, the object answers as the base: no migration can place
    // a field the base has no slot for
    checked_result<void> refuse_while_constructed(engine& eng, const class_definition& cls) {
        for (const auto& [name, level] : engine_access::get_class_registry(eng).script_classes_) {
            if (!level || !level->derives_from(&cls)) { continue; }
            for (const auto& weak : level->registered_instances()) {
                const auto object = weak.lock();
                const class_definition* const base = object ? object->get_class_definition() : level.get();
                if (base != level.get() && base && (level.get() == &cls || !level->slot_prefix_of(*base))) {
                    return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "Cannot declare '{0}' again while an object of '{1}' is being constructed",
                                                cls.interned_name_id(), level->interned_name_id());
                }
            }
        }
        return {};
    }

    // The instance fields of the level a redefinition retypes (detail::field_retyped): one it declares again with another type or a user
    // accessor, or drops (a base's of the name shows then, or none)
    struct field_retype { uint64_t id; const type_info* before; const type_info* after; bool dropped = false; };
    std::vector<field_retype> retyped_fields(const script_class_definition& cls, const class_decl& decl, const std::set<uint64_t>& fields_before, string_symbolizer& symbols) {
        std::vector<field_retype> result;
        std::set<uint64_t> declared;
        auto declares_method = [&](const std::string& name) {
            for (const auto& member : decl.members) {
                if (member.declaration && member.declaration->get_type() == node_type::function_decl && static_cast<const function_decl&>(*member.declaration).name == name) { return true; }
            }
            return false;
        };
        for (const auto& member : decl.members) {
            if (!member.declaration || member.declaration->get_type() != node_type::variable_decl) { continue; }
            const auto& field = static_cast<const variable_decl&>(*member.declaration);
            if (field.name_id == 0 || field.is_static) { continue; }
            declared.insert(field.name_id);
            const std::string name(symbols.get_string(field.name_id));
            const bool accessor_added = !cls.member_has_user_accessor(field.name_id) && (declares_method("_get_" + name) || declares_method("_set_" + name));
            const type_info* before = cls.get_field_declared_type(field.name_id).get();
            if (field_retyped(before, field_after(field), accessor_added)) { result.push_back({field.name_id, before, field_after(field)}); }
        }
        for (const uint64_t id : fields_before) {
            if (declared.count(id)) { continue; }
            const type_info* before = cls.get_field_declared_type(id).get();
            const type_info* after = nullptr;
            bool dropped = true;
            for (const auto& parent : cls.get_parent_classes()) {
                after = after || !parent ? after : parent->field_declared_type_walk(id).get();
                dropped = dropped && !(parent && parent->chain_declares_field(id));
            }
            if (field_retyped(before, after, false)) { result.push_back({id, before, after, dropped}); }
        }
        return result;
    }

    bool names_other_bases(const script_class_definition& cls, const class_decl& decl) {
        const auto& parents = cls.get_parent_classes();
        bool result = parents.size() != decl.base_classes.size();
        for (size_t i = 0; !result && i < parents.size(); ++i) { result = !parents[i] || parents[i]->get_name() != decl.base_classes[i]; }
        return result;
    }

    // The class keeps the static and its declaration gives what that holds another type: it converts as an instance's field does
    bool retyped_static(const script_class_definition& cls, const variable_decl& field) {
        const script_value* held = cls.get_static_field_ptr(field.name_id);
        const type_info_ptr before = cls.get_static_declared_type(field.name_id);
        return held && field.type && !(before && before->equals(*field.type)) && reload_types(held->deref(), field.type);
    }

    // Armed when the redefinition can fail after it began editing the class: a static's initializer runs or its value converts, or a live
    // object can take an initializer (the declaration adds, retypes or drops an instance field, or names other bases). Any other redefinition pays
    // nothing. The instances a failed parallel region left unregistered join the class first, so the undo holds them too.
    std::optional<redefinition_undo> redefinition_undo_for(engine& eng, const std::shared_ptr<script_class_definition>& cls, const class_decl& decl,
                                                           const std::set<uint64_t>& fields_before, environment& global_env) {
        bool changes_statics = false;
        bool changes_fields = false;
        std::set<uint64_t> declared;
        for (const auto& member : decl.members) {
            if (!member.declaration || member.declaration->get_type() != node_type::variable_decl) { continue; }
            const auto& field = static_cast<const variable_decl&>(*member.declaration);
            if (field.name_id == 0) { continue; }
            if (field.is_static) {
                changes_statics = changes_statics || (field.initializer && (field.is_const || !cls->has_static_field(field.name_id))) || (!field.is_const && retyped_static(*cls, field));
                continue;
            }
            declared.insert(field.name_id);
            const type_info_ptr before = cls->get_field_declared_type(field.name_id);
            const bool retyped = before && field.type ? !before->equals(*field.type) : before != field.type;
            changes_fields = changes_fields || retyped || fields_before.count(field.name_id) == 0;
        }
        cls->for_each_own_field_id([&](uint64_t id) { changes_fields = changes_fields || declared.count(id) == 0; });   // a dropped one may show a base's of another type
        changes_fields = changes_fields || names_other_bases(*cls, decl);
        if (!changes_statics && !changes_fields) { return std::nullopt; }
        engine_access::recover_parallel_registrations(eng);
        redefinition_undo undo;
        undo.cls = cls;
        undo.moves_fields = changes_fields;
        undo.before = cls->redefinition_snapshot();
        undo.constructor_id = decl.name_id;
        if (const script_value* constructor = global_env.get_own_value_ptr(decl.name_id)) { undo.constructor = *constructor; }
        undo.record = engine_access::hot_reload_record(eng);
        undo.objects = live_objects_of(eng, *cls);
        return undo;
    }

    // Each migrated object takes, per level of the redefined class base first and per field in declaration order, the initializer
    // of every field the migration left fresh (one it lacked, one whose value had no conversion): evaluated with 'this' bound to
    // the object and the declaring class answering for it, stored as construction stores it. The objects go in the migration's
    // order; the first error or throw ends the pass with it.
    checked_result<void> initialize_reloaded_objects(const class_declaration_host& host, const script_class_definition& cls,
                                                     const class_definition::reload_resets& resets) {
        const std::vector<const class_definition*> levels = cls.construction_order();
        for (const auto& [migrated, fresh] : resets) {
            if (fresh.empty()) { continue; }
            auto instance = migrated.lock();
            if (!instance || !instance->get_class_definition()) { continue; }
            script_value this_value = script_value::make_class_object(*instance->get_class_definition(), instance, host.eng);
            for (const class_definition* level : levels) {
                if (!level->is_script_class()) { continue; }
                auto& script_level = const_cast<script_class_definition&>(static_cast<const script_class_definition&>(*level));
                std::vector<uint64_t> fields;
                script_level.for_each_own_field_id([&](uint64_t id) {
                    if (std::find(fresh.begin(), fresh.end(), id) != fresh.end()) { fields.push_back(id); }
                });
                if (fields.empty()) { continue; }
                auto env = std::make_shared<environment>(host.env, host.symbols, this_value);
                env->set_access_context(&script_level);
                env->define(host.symbols->get_this_id(), this_value);
                dispatch_level_scope level_dispatch(*instance, &script_level, class_instance::cdtor_phase::construction);
                for (const uint64_t field : fields) {
                    auto initializer = script_level.get_field_initializer_ast(field);
                    if (!initializer) { continue; }
                    auto evaluated = host.eval(initializer, env);
                    if (!evaluated) { return evaluated.error_value(); }
                    if (engine_access::backend_unwinding(*host.eng)) { return {}; }
                    instance->set_initialized_field(field, initializer_store_value(std::move(evaluated.value()), initializer.get()));
                    if (engine_access::backend_unwinding(*host.eng)) { return {}; }
                }
            }
        }
        return {};
    }
}

namespace {

// super::m(args) in owner's code as the live classes have it (the first base level that declares m; a pure one yields the result type's
// default), written here alone: as owner is defined, and again when a reload changes a base. True when the stamp moved
static bool restamp_super_call(const call_expr& call, const class_definition& owner) {
    const auto& member = static_cast<const member_expr&>(*call.callee);
    const function_decl* pure = nullptr;
    const auto& parents = owner.get_parent_classes();
    const class_definition* level = parents.empty() ? nullptr : parents.front().get();
    for (int depth = 0; level && level->is_script_class() && depth < 64; ++depth) {
        if (const auto it = level->script_method_overloads().find(member.member_id); it != level->script_method_overloads().end() && !it->second.empty()) {
            pure = pure_overload(it->second, call.arguments.size());
            break;
        }
        const auto& up = level->get_parent_classes();
        level = up.empty() ? nullptr : up.front().get();
    }
    const expression_ptr fallback = pure ? pure->pure_default : nullptr;
    const bool moved = call.pure_super != (pure != nullptr) || call.pure_default != fallback;
    call.pure_super = pure != nullptr;
    call.pure_default = fallback;
    return moved;
}

// Every super:: call in these members of owner, the lambdas in them included
static bool restamp_super_calls_among(const class_definition& owner, std::vector<const ast_node*> work) {
    if (owner.get_parent_classes().empty() || !owner.get_parent_classes().front()->is_script_class()) { return false; }
    bool moved = false;
    while (!work.empty()) {
        const ast_node* node = work.back();
        work.pop_back();
        if (!node) { continue; }
        const auto push = [&work](const auto& child) { work.push_back(child.get()); };
        switch (node->get_type()) {
            case node_type::statement_decl: push(static_cast<const statement_decl*>(node)->statement); break;
            case node_type::block_stmt: for (const auto& d : static_cast<const block_stmt*>(node)->declarations) { push(d); } break;
            case node_type::expression_stmt: push(static_cast<const expression_stmt*>(node)->expression); break;
            case node_type::expression_decl: push(static_cast<const expression_decl*>(node)->expression); break;
            case node_type::variable_decl: push(static_cast<const variable_decl*>(node)->initializer); break;
            case node_type::destructuring_decl: push(static_cast<const destructuring_decl*>(node)->initializer); break;
            case node_type::return_stmt: push(static_cast<const return_stmt*>(node)->value); break;
            case node_type::if_stmt: {
                const auto* s = static_cast<const if_stmt*>(node);
                push(s->condition); push(s->then_statement); push(s->else_statement);
                break;
            }
            case node_type::while_stmt: { const auto* s = static_cast<const while_stmt*>(node); push(s->condition); push(s->body); break; }
            case node_type::for_stmt: {
                const auto* s = static_cast<const for_stmt*>(node);
                push(s->initializer); push(s->condition); push(s->update); push(s->body);
                break;
            }
            case node_type::range_for_stmt: { const auto* s = static_cast<const range_for_stmt*>(node); push(s->container); push(s->body); break; }
            case node_type::parallel_for_stmt: {
                const auto* s = static_cast<const parallel_for_stmt*>(node);
                push(s->container);
                for (const auto& c : s->extra_containers) { push(c); }
                push(s->body);
                break;
            }
            case node_type::switch_stmt: {
                const auto* s = static_cast<const switch_stmt*>(node);
                push(s->condition);
                for (const auto& c : s->cases) { if (c) { push(c->value); for (const auto& b : c->body) { push(b); } } }
                if (s->default_case) { for (const auto& b : s->default_case->body) { push(b); } }
                break;
            }
            case node_type::try_stmt: { const auto* s = static_cast<const try_stmt*>(node); push(s->try_block); push(s->catch_block); break; }
            case node_type::function_decl: {
                const auto* f = static_cast<const function_decl*>(node);
                for (const auto& p : f->parameters) { push(p.default_value); }
                for (const auto& init : f->initializers) { for (const auto& a : init.arguments) { push(a); } push(init.value); }
                push(f->body);
                break;
            }
            default:
                if (static_cast<int>(node->get_type()) <= static_cast<int>(node_type::import_expr)) {   // an expression (detail/expr_children.hpp)
                    const auto* e = static_cast<const expression*>(node);
                    if (e->get_type() == node_type::call_expr) {
                        const auto& call = static_cast<const call_expr&>(*e);
                        if (call.callee && call.callee->get_type() == node_type::member_expr) {
                            const auto& m = static_cast<const member_expr&>(*call.callee);
                            if (m.object && m.object->get_type() == node_type::super_expr) { moved = restamp_super_call(call, owner) || moved; }
                        }
                    }
                    if (e->get_type() == node_type::lambda_expr) {
                        const auto* l = static_cast<const lambda_expr*>(e);
                        for (const auto& p : l->parameters) { push(p.default_value); }
                        push(l->body);
                    }
                    detail::for_each_child_expression(e, [&work](const expression* child) { work.push_back(child); });
                }
                break;
        }
    }
    return moved;
}

} // namespace

bool restamp_super_calls(const script_class_definition& cls) {
    std::vector<const ast_node*> members;
    for (const auto& [id, overloads] : cls.script_method_overloads()) { for (const auto& ast : overloads) { members.push_back(ast.get()); } }
    for (const auto& ctor : cls.get_constructor_asts()) { members.push_back(ctor.get()); }
    for (const auto& [id, initializer] : cls.get_field_initializer_asts()) { members.push_back(initializer.get()); }
    return restamp_super_calls_among(cls, std::move(members));
}

namespace {

static bool restamp_super_calls_below(const class_definition& cls) {
    std::vector<std::shared_ptr<class_definition>> levels;
    const auto add_derived = [&levels](const class_definition& base) {
        for (auto& derived : base.derived_classes()) {
            if (std::find(levels.begin(), levels.end(), derived) == levels.end()) { levels.push_back(std::move(derived)); }
        }
    };
    add_derived(cls);
    bool moved = false;
    for (size_t at = 0; at < levels.size() && at < 4096; ++at) {
        const std::shared_ptr<class_definition> owner = levels[at];
        add_derived(*owner);
        if (owner->is_script_class()) { moved = restamp_super_calls(static_cast<const script_class_definition&>(*owner)) || moved; }
    }
    return moved;
}

    // The instances of generic methods a class holds under one name onto the class, each an overload of that name: the
    // name's earlier overloads give way, a private one keeps its label
    checked_result<void> install_method_instances(class_definition& def, uint64_t name_id, string_symbolizer& symbols) {
        const auto held = def.generic_method_instances().find(name_id);
        if (held == def.generic_method_instances().end()) { return {}; }
        for (const bool is_static : {false, true}) {
            if (std::any_of(held->second.begin(), held->second.end(), [&](const class_definition::generic_method_instance& i) { return i.ast->is_static == is_static; })) {
                def.drop_method_overloads(name_id, is_static);
            }
        }
        for (const auto& instance : held->second) {
            try {
                if (instance.ast->is_static) {
                    def.add_static_script_method(instance.ast->name, instance.ast, instance.env);
                } else {
                    def.add_script_method(instance.ast->name, instance.ast, instance.env);
                }
            } catch (const runtime_error& e) {
                return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbols.intern(e.what()));
            }
            if (instance.access != access_level::public_access) { def.set_nonpublic_member(name_id, instance.access); }
            (void)symbols.intern(std::string(member_display_name(instance.ast->name)));   // interned now so a frozen symbolizer's texts find the name they show (listed_member_id)
        }
        return {};
    }

    // A unit's instances of a class's generic methods (class_decl::method_instances): each joins the class the declaration
    // names, where that class does not hold it already under the same stamp (detail/generics.hpp), beside the instances
    // other generic methods of the name have under that instance's name. The linker runs it once the class is declared.
    checked_result<void> declare_method_instances(class_decl* decl, const class_declaration_host& host) {
        string_symbolizer* symbols = host.symbols;
        auto global_env = engine_access::get_global_environment(host.eng);
        if (!global_env) { return checked_result<void>(make_error_code(runtime_error_code::engine_destroyed)); }
        std::shared_ptr<class_definition> class_def;
        if (auto existing = global_env->get(symbols->get_class_var_id_with_view(decl->name_id).first); existing && existing.value().is_object()) {
            auto holder = existing.value().get_object_holder();
            if (holder && holder->type_id() == host.class_definition_type_id) { class_def = std::static_pointer_cast<class_definition>(holder->host_object()); }
        }
        for (const auto& member : decl->members) {
            if (!member.declaration || member.declaration->get_type() != node_type::function_decl) { continue; }
            auto ast = std::static_pointer_cast<function_decl>(member.declaration);
            if (!class_def) {   // the linker defines an instance once its class is declared: a host class holds no script method
                return checked_result<void>(make_error_code(runtime_error_code::class_not_found), "Class '{0}' not found", decl->name_id);
            }
            const auto held = class_def->generic_method_instances().find(ast->name_id);
            if (held != class_def->generic_method_instances().end() &&
                std::any_of(held->second.begin(), held->second.end(), [&](const class_definition::generic_method_instance& i) { return i.stamp == ast->instance_stamp; })) { continue; }
            class_definition::generic_method_instance instance;
            instance.stamp = ast->instance_stamp;
            instance.ast = ast;
            restamp_super_calls_among(*class_def, {ast.get()});
            instance.env = host.env;
            instance.access = member.visibility == class_decl::Private ? access_level::private_access
                            : member.visibility == class_decl::Protected ? access_level::protected_access : access_level::public_access;
            class_def->hold_generic_method_instance(ast->name_id, std::move(instance));
            JAISCRIPT_TRY(install_method_instances(*class_def, ast->name_id, *symbols));
        }
        return {};
    }

} // namespace

namespace {

    checked_result<void> define_script_class(class_decl* decl, const class_declaration_host& host);
    checked_result<void> edit_script_class(class_decl* decl, const class_declaration_host& host, std::shared_ptr<script_class_definition> class_def,
                                           bool is_redefinition, const std::set<uint64_t>& fields_before, redefinition_undo* undo);

    // The declaration an instance waits for has run: a declaration of its generic's name, and for an instance its unit makes
    // again (class_decl::instance_remade) the declaration of the very definition it was made from, the one that unit runs
    bool generic_declared(engine& eng, const std::string& generic, uint64_t stamp, bool remade) {
        const auto& declared = engine_access::get_class_registry(eng).declared_generics_;
        const auto ran = declared.find(generic);
        return ran != declared.end() && (remade ? ran->second.count(stamp) != 0 : !ran->second.empty());
    }

    // What an instance still waits for: its generic's declaration, then the first class or enum it is built on that is not declared;
    // empty when everything is
    std::string instance_waits_for(engine& eng, const class_decl& decl, std::string_view being_declared = {}) {
        if (!decl.instance_generic.empty() && !generic_declared(eng, std::string(decl.instance_generic), decl.instance_stamp, decl.instance_remade)) {
            return std::string(decl.instance_generic);
        }
        for (const std::string_view need : decl.instance_needs) {
            if (need == being_declared || engine_access::get_class_definition(eng, std::string(need))) { continue; }
            const auto id = engine_access::get_symbolizer(eng)->find(need);
            if (!id || !engine_access::is_enum_name(eng, *id)) { return std::string(need); }
        }
        if (!decl.method_instances || !decl.instance_remade) { return {}; }
        for (const auto& member : decl.members) {   // a method's instance made again: its class as the declaration that holds the new generic leaves it
            if (!member.declaration || member.declaration->get_type() != node_type::function_decl) { continue; }
            const auto& fn = static_cast<const function_decl&>(*member.declaration);
            std::string generic(instance_generic_name(fn.instance_name));
            if (!generic_declared(eng, generic, fn.instance_stamp, true)) { return generic; }
        }
        return {};
    }

    // What a waiting instance is known by: a class's name, or a method's with its class's and its definition's shape (two
    // generic methods that take the same type arguments are two instances of one name; one declared again is the same instance)
    std::string instance_key(const class_decl& decl) {
        std::string key(decl.name);
        if (!decl.method_instances) { return key; }
        for (const auto& member : decl.members) {
            if (!member.declaration || member.declaration->get_type() != node_type::function_decl) { continue; }
            const auto& fn = static_cast<const function_decl&>(*member.declaration);
            key += ' ';
            key += fn.instance_name;
            key += parameter_signature(fn.parameters);
        }
        return key;
    }

    // An instance with all it is built on declared: a method's joins its class, a class's is declared as a class written
    // here would be (in a namespace, it is the namespace's class too, as the backends make a class their namespace_decl runs)
    checked_result<void> define_instance(class_decl* decl, const class_declaration_host& host) {
        if (decl->method_instances) { return declare_method_instances(decl, host); }
        JAISCRIPT_TRY(define_script_class(decl, host));
        const size_t cut = decl->instance_generic.rfind("::");
        if (cut != std::string_view::npos) {
            auto& spaces = engine_access::script_namespaces(*host.eng);
            if (const auto space = spaces.find(host.symbols->intern(decl->instance_generic.substr(0, cut))); space != spaces.end() && space->second) {
                register_namespace_class(*host.eng, *space->second, *decl);
            }
        }
        return {};
    }

    // Every waiting instance that everything it is built on is declared for now, in the order offered; defining one may
    // declare what another waited for
    checked_result<void> link_instances(engine& eng) {
        class_registry& registry = engine_access::get_class_registry(eng);
        for (;;) {
            auto& waiting = registry.waiting_instances_;
            const auto ready = std::find_if(waiting.begin(), waiting.end(), [&](const class_registry::waiting_instance& w) { return instance_waits_for(eng, *w.decl).empty(); });
            if (ready == waiting.end()) { return {}; }
            const class_registry::waiting_instance held = std::move(*ready);
            waiting.erase(ready);
            JAISCRIPT_TRY(define_instance(held.decl, class_declaration_host{held.eng, held.symbols, held.env, held.class_definition_type_id, held.class_lookup, held.unit,
                                                                           held.eval, held.discard_unwinding}));
        }
    }

    // A unit offers an instance: it waits when something it is built on is not declared yet (a later offer of it replaces
    // the earlier one), else it is defined now
    checked_result<void> offer_instance(class_decl* decl, const class_declaration_host& host) {
        class_registry& registry = engine_access::get_class_registry(*host.eng);
        std::string key = instance_key(*decl);
        auto& waiting = registry.waiting_instances_;
        const auto earlier = std::find_if(waiting.begin(), waiting.end(), [&](const class_registry::waiting_instance& w) { return w.key == key; });
        if (instance_waits_for(*host.eng, *decl).empty()) {
            if (earlier != waiting.end()) { waiting.erase(earlier); }
            return define_instance(decl, host);
        }
        class_registry::waiting_instance parked{std::move(key), engine_access::instance_owner(*host.eng, decl), decl, host.eng, host.symbols, host.env,
                                                host.class_definition_type_id, host.class_lookup, host.unit, host.eval, host.discard_unwinding};
        if (earlier != waiting.end()) { *earlier = std::move(parked); } else { waiting.push_back(std::move(parked)); }
        return {};
    }

} // namespace

checked_result<void> declare_waiting_instances(engine& eng) { return link_instances(eng); }

std::string waiting_instance_text(engine& eng, const std::string& name) {
    const std::string key = type_name_key(name);   // the name arrives as text
    for (const auto& w : engine_access::get_class_registry(eng).waiting_instances_) {
        if (w.decl->method_instances || type_name_key(w.decl->name) != key) { continue; }
        return "'" + std::string(w.decl->name) + "' is not declared yet: it waits for '" + instance_waits_for(eng, *w.decl) + "'";
    }
    return {};
}

std::string_view undeclared_instance_text(engine& eng, uint64_t id) {
    class_registry& registry = engine_access::get_class_registry(eng);
    if (registry.waiting_instances_.empty() && registry.waiting_functions_.empty()) { return {}; }
    string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
    if (symbols.frozen()) { return {}; }   // a parallel region interns nothing: its error keeps the plain text
    std::string_view name = symbols.get_string(id);
    if (name.starts_with("__class_")) { name.remove_prefix(8); }   // a class is looked up by its variable (get_class_var_id_with_view)
    if (name.find('<') == std::string_view::npos) { return {}; }
    std::string text = waiting_instance_text(eng, std::string(name));
    if (text.empty()) {   // a function's instance, bound when its generic's declaration runs
        for (const auto& w : registry.waiting_functions_) {
            if (symbols.get_string(w.name_id) != name) { continue; }
            text = "'" + (w.space ? std::string(symbols.get_string(w.space_id)) + "::" : std::string()) + std::string(name) + "' is not declared yet: it waits for '" + w.generic + "'";
            break;
        }
    }
    return text.empty() ? std::string_view() : symbols.intern_with_view(text).second;
}

namespace {

    // the '::' that ends a qualified name's scope, outside any angle brackets; npos for a bare name
    size_t scope_cut(std::string_view name) {
        size_t cut = std::string_view::npos;
        int depth = 0;
        for (size_t i = 0; i + 1 < name.size(); ++i) {
            if (name[i] == '<') { ++depth; }
            else if (name[i] == '>') { --depth; }
            else if (depth == 0 && name[i] == ':' && name[i + 1] == ':') { cut = i++; }
        }
        return cut;
    }

} // namespace

std::string_view instance_generic_name(std::string_view instance) {
    if (instance.empty() || instance.back() != '>') { return instance; }
    int depth = 0;
    for (size_t i = instance.size(); i-- > 0;) {
        if (instance[i] == '>') { ++depth; }
        else if (instance[i] == '<' && --depth == 0) { return instance.substr(0, i); }
    }
    return instance;
}

std::vector<uint64_t> declared_instance_stamps(engine& eng, const std::string& name) {
    std::vector<uint64_t> stamps;
    if (const auto cls = engine_access::get_class_definition(eng, name)) {
        if (cls->generic_stamp() != 0) { stamps.push_back(cls->generic_stamp()); }
        return stamps;
    }
    const std::string_view generic = instance_generic_name(name);
    const size_t cut = scope_cut(generic);
    if (cut == std::string_view::npos) {   // a program-scope function, alone or in its name's overload set
        const auto global = engine_access::get_global_environment(eng);
        const script_value* held = global ? global->get_own_value_ptr(engine_access::symbolize(eng, name)) : nullptr;
        const script_callable* callable = held ? script_callable_of(*held, &eng) : nullptr;
        if (!callable) { return stamps; }
        const auto note = [&](const std::shared_ptr<script_defined_function>& fn) { if (fn && fn->generic_stamp != 0) { stamps.push_back(fn->generic_stamp); } };
        if (callable->kind == script_callable::kind_type::function) { note(callable->fn); }
        else if (callable->kind == script_callable::kind_type::overload_set && callable->overloads()) { for (const auto& member : callable->overloads()->members) { note(member); } }
        return stamps;
    }
    const std::string scope(generic.substr(0, cut));
    if (const auto owner = engine_access::get_class_definition(eng, scope)) {   // a generic method's, on its class: one per overload
        const auto held = owner->generic_method_instances().find(engine_access::symbolize(eng, name));
        if (held != owner->generic_method_instances().end()) { for (const auto& instance : held->second) { stamps.push_back(instance.stamp); } }
        return stamps;
    }
    auto& spaces = engine_access::script_namespaces(eng);   // a namespace's function
    const auto space = spaces.find(engine_access::symbolize(eng, scope));
    if (space == spaces.end() || !space->second) { return stamps; }
    const auto overloads = space->second->functions.find(engine_access::symbolize(eng, std::string_view(name).substr(cut + 2)));
    if (overloads == space->second->functions.end()) { return stamps; }
    for (const auto& fn : overloads->second) { if (fn && fn->instance_stamp != 0) { stamps.push_back(fn->instance_stamp); } }
    return stamps;
}

namespace {

    // the body a program-scope name's one function runs, null for anything else
    const block_stmt* program_function_body(engine& eng, environment& env, uint64_t name_id) {
        const script_value* held = env.is_program_scope() ? env.get_own_value_ptr(name_id) : nullptr;
        const script_callable* callable = held ? script_callable_of(*held, &eng) : nullptr;
        return callable && callable->kind == script_callable::kind_type::function && callable->fn ? callable->fn->body.get() : nullptr;
    }

    checked_result<void> bind_function(engine& eng, environment& env, uint64_t name_id, const std::shared_ptr<script_defined_function>& fn, script_value value, bool is_override) {
        if (!fn) { env.define(name_id, std::move(value)); return {}; }   // a coroutine's function joins no overload set
        const block_stmt* earlier = program_function_body(eng, env, name_id);
        auto declared = declare_function_overload(env, name_id, fn, std::move(value), &eng, is_override);
        if (!declared) { return declared.error_value(); }
        env.define(name_id, std::move(declared.value()));
        if (env.is_program_scope()) { engine_access::mark_function_cell(eng, env.get_value_ptr(name_id), true); }
        engine_access::bump_definition_epoch(eng);
        if (earlier && earlier != fn->body.get()) {   // what inlined the earlier body compiles again
            if (execution_backend* backend = engine_access::get_execution_backend(eng)) { backend->callee_rebound(name_id); }
        }
        return {};
    }

} // namespace

bool namespace_function_waits(engine& eng, const std::shared_ptr<script_namespace_data>& space, uint64_t space_id, const function_decl& decl) {
    if (decl.instance_stamp == 0 || decl.method_instance) { return false; }
    class_registry& registry = engine_access::get_class_registry(eng);
    std::string generic(instance_generic_name(decl.instance_name));
    // a namespace's instance is declared as the declaration it was made from runs: one made from a declaration that collided
    // (declare_script_class) never is, and what the namespace holds stays
    if (generic_declared(eng, generic, decl.instance_stamp, true)) { return false; }
    auto& waiting = registry.waiting_functions_;
    const auto earlier = std::find_if(waiting.begin(), waiting.end(), [&](const class_registry::waiting_function& w) {
        return w.space == space && w.name_id == decl.name_id && w.declaration && same_signature(w.declaration->parameters, decl.parameters);
    });
    class_registry::waiting_function parked{std::move(generic), decl.instance_stamp, true, nullptr, decl.name_id, nullptr, script_value(std::monostate{}, &eng), false, space, space_id,
                                            std::make_shared<function_decl>(decl)};
    if (earlier != waiting.end()) { *earlier = std::move(parked); } else { waiting.push_back(std::move(parked)); }
    return true;
}

JAI_NOINLINE std::string truthiness_refusal_text(const script_value& a_value) {
    const script_value& v = a_value.deref();
    switch (v.raw_storage_index()) {
        case script_value::TYPEID_STRING: case script_value::TYPEID_UTF8_STRING: case script_value::TYPEID_CPP_BOUND:
            return "a string is not a condition: write !s.empty()";
        case script_value::TYPEID_ARRAY: return "an array is not a condition: write !a.empty()";
        case script_value::TYPEID_MAP: return "a map is not a condition: write !m.empty()";
        case script_value::TYPEID_WEAK_PTR: return "a weak_ptr is not a condition: write !w.expired(), or test w.lock()";
        case script_value::TYPEID_INT: return "a '" + v.type_info_raw()->type_name + "' is not a condition: write !x.empty() or x.contains(f)";   // an enum_flags value
        case script_value::TYPEID_OBJECT: {
            const auto instance = const_cast<script_value&>(v).get_class_instance();
            const std::string name = instance ? std::string(instance->get_class_name()) : std::string("object");
            return "'" + name + "' is not a condition: declare bool to_bool() in class '" + name + "'";
        }
        default:
            if (const char* math = math_type_name(v.type())) { return "a " + std::string(math) + " is not a condition: compare it"; }
            return "a " + std::string(base_type_spelling(v.type())) + " is not a condition";
    }
}

JAI_NOINLINE std::string function_reference_text(std::string_view name) {
    return "'" + std::string(name) + "' is a function: it cannot bind to a reference; pass a function variable (function g = " + std::string(name) + ";)";
}

checked_result<void> declare_script_function(engine& eng, const function_decl& decl, const std::shared_ptr<environment>& env,
                                             const std::shared_ptr<script_defined_function>& fn, script_value value) {
    if (decl.instance_stamp != 0 && !decl.method_instance) {
        class_registry& registry = engine_access::get_class_registry(eng);
        std::string generic(instance_generic_name(decl.instance_name));
        if (!generic_declared(eng, generic, decl.instance_stamp, decl.instance_remade)) {   // a later offer of the instance replaces the earlier one
            auto& waiting = registry.waiting_functions_;
            const auto earlier = std::find_if(waiting.begin(), waiting.end(), [&](const class_registry::waiting_function& w) {
                return w.env == env && w.name_id == decl.name_id && (w.fn && fn ? same_signature(w.fn->parameters(), fn->parameters()) : !w.fn && !fn);
            });
            class_registry::waiting_function parked{std::move(generic), decl.instance_stamp, decl.instance_remade, env, decl.name_id, fn, std::move(value), decl.is_override};
            if (earlier != waiting.end()) { *earlier = std::move(parked); } else { waiting.push_back(std::move(parked)); }
            return {};
        }
    }
    return bind_function(eng, *env, decl.name_id, fn, std::move(value), decl.is_override);
}

checked_result<void> declare_script_class(class_decl* decl, const class_declaration_host& host) {
    if (decl->generic_marker) {   // a generic's declaration ran: the instances that waited for it
        class_registry& registry = engine_access::get_class_registry(*host.eng);
        if (const auto& declared = decl->marker_definition; declared && declared->kind == generic_kind::function && !declared->space.empty()) {
            // a namespace's function: the declaration another unit ran for these value parameters stands unless this one overrides
            auto& standing = registry.namespace_generics_[std::string(decl->name)];
            const auto held = std::find_if(standing.begin(), standing.end(), [&](const class_registry::namespace_generic& g) { return same_generic_signature(*g.definition, *declared); });
            if (held != standing.end() && held->unit != host.unit.id && !generic_declared_override(*declared)) {
                const size_t cut = declared->space.rfind("::");
                return checked_result<void>(make_error_code(runtime_error_code::type_mismatch),
                    "Function '{0}' already exists in namespace '{1}'. Use 'override' keyword to replace it.",
                    host.symbols->intern(declared->name), host.symbols->intern(cut == std::string::npos ? declared->space : declared->space.substr(cut + 2)));
            }
            if (held != standing.end()) { *held = {declared, host.unit.id}; } else { standing.push_back({declared, host.unit.id}); }
        }
        registry.declared_generics_[std::string(decl->name)].insert(decl->marker_stamp);
        for (size_t i = 0; i < registry.waiting_functions_.size();) {
            if (const auto& w = registry.waiting_functions_[i]; w.generic != decl->name || !generic_declared(*host.eng, w.generic, w.stamp, w.remade)) { ++i; continue; }
            const class_registry::waiting_function held = std::move(registry.waiting_functions_[i]);
            registry.waiting_functions_.erase(registry.waiting_functions_.begin() + static_cast<std::ptrdiff_t>(i));
            if (held.space) {   // a namespace's: as its namespace_decl would have declared it here
                auto& overloads = held.space->functions[held.name_id];
                std::string refusal;
                if (admit_namespace_function(overloads, *held.declaration, false, refusal) != namespace_admission::admitted) { continue; }
                overloads.push_back(held.declaration);
                publish_namespace_function(*host.eng, *held.space, held.space_id, held.name_id);
                continue;
            }
            JAISCRIPT_TRY(bind_function(*host.eng, *held.env, held.name_id, held.fn, held.value, held.is_override));
        }
        return link_instances(*host.eng);
    }
    if (decl->instance_stamp != 0 || decl->method_instances) {
        JAISCRIPT_TRY(offer_instance(decl, host));
        return link_instances(*host.eng);
    }
    // class Num : Comparable<Num>: a base that is an instance waiting for this very class is declared as this declaration
    // begins (the class is named, which is all its base needs of it; neither could be declared first otherwise)
    for (const std::string_view base : decl->base_classes) {
        auto& waiting = engine_access::get_class_registry(*host.eng).waiting_instances_;
        const auto held = std::find_if(waiting.begin(), waiting.end(), [&](const class_registry::waiting_instance& w) {
            return !w.decl->method_instances && w.decl->name == base && instance_waits_for(*host.eng, *w.decl, decl->name).empty();
        });
        if (held == waiting.end()) { continue; }
        const class_registry::waiting_instance instance = std::move(*held);
        waiting.erase(held);
        JAISCRIPT_TRY(define_instance(instance.decl, class_declaration_host{instance.eng, instance.symbols, instance.env, instance.class_definition_type_id,
                                                                              instance.class_lookup, instance.unit, instance.eval, instance.discard_unwinding}));
    }
    JAISCRIPT_TRY(define_script_class(decl, host));
    return link_instances(*host.eng);   // the instances that waited for this class
}

namespace {

// A base no class names: an unbound spelling of a host template lists the bound instances, as every other use of it does
JAI_NOINLINE checked_result<void> base_class_not_found(engine* eng, string_symbolizer* symbols, std::string_view base_name, uint64_t base_name_id) {
    if (const std::string unbound = eng ? detail::unbound_instantiation_text(*eng, base_name) : std::string(); !unbound.empty()) {
        return checked_result<void>(make_error_code(runtime_error_code::class_not_found), "{0}", symbols->intern(unbound));
    }
    return checked_result<void>(make_error_code(runtime_error_code::class_not_found), "Base class '{0}' not found", base_name_id);
}

// The pure methods a script class leaves without an override in it or a base between, derived to base and each class's in declaration
// order (the checker's walk): the raise a construction of it makes, empty when none
std::string abstract_text_of(const class_definition& cls) {
    std::unordered_set<uint64_t> implemented, missing;
    const function_decl* first = nullptr;
    std::string declarer;
    const auto walk = [&](const auto& self, const class_definition& level, int depth) -> void {
        if (depth > 64 || !level.is_script_class()) { return; }
        std::vector<const function_decl*> methods;
        for (const auto& [id, ast] : static_cast<const script_class_definition&>(level).get_method_asts()) {
            if (ast && !ast->is_static && !ast->name.starts_with('~')) { methods.push_back(ast.get()); }
        }
        std::sort(methods.begin(), methods.end(), [](const function_decl* a, const function_decl* b) {
            return std::tie(a->location.line, a->location.column) < std::tie(b->location.line, b->location.column);
        });
        for (const function_decl* fn : methods) {
            const uint64_t id = fn->name_id;
            if (!fn->is_pure) { implemented.insert(id); continue; }
            if (implemented.count(id) || !missing.insert(id).second || first) { continue; }
            first = fn;
            declarer = level.get_name();
        }
        for (const auto& parent : level.get_parent_classes()) { if (parent) { self(self, *parent, depth + 1); } }
    };
    walk(walk, cls, 0);
    return first ? abstract_construction_text(cls.get_name(), first->name, declarer, missing.size()) : std::string();
}

// A declaration may change what its class and every class below it leave unimplemented
void refresh_abstract_texts(class_definition& cls, int depth) {
    const bool was_concrete = cls.abstract_text().empty();
    cls.set_abstract_text(abstract_text_of(cls));
    if (was_concrete && !cls.abstract_text().empty() && cls.get_engine()) {
        if (execution_backend* backend = engine_access::get_execution_backend(*cls.get_engine())) { backend->class_became_abstract(cls); }
    }
    if (depth > 64) { return; }
    for (const auto& derived : cls.derived_classes()) { refresh_abstract_texts(*derived, depth + 1); }
}

checked_result<void> define_script_class(class_decl* decl, const class_declaration_host& host) {
    engine* eng = host.eng;
    string_symbolizer* symbols = host.symbols;
    const std::shared_ptr<environment>& env = host.env;

    std::shared_ptr<script_class_definition> class_def;
    bool is_redefinition = false;

    auto [class_var_id, class_var_name_view] = symbols->get_class_var_id_with_view(decl->name_id);

    auto global_env = engine_access::get_global_environment(eng);
    if (!global_env) {
        return checked_result<void>(make_error_code(runtime_error_code::engine_destroyed));
    }
    auto existing_result = global_env->get(class_var_id);
    if (existing_result) {
        script_value existing = std::move(existing_result.value());
        if (!existing.is_null() && existing.is_object()) {
            auto objHolder = existing.get_object_holder();
            if (objHolder && objHolder->type_id() == host.class_definition_type_id) {
                auto held = std::static_pointer_cast<class_definition>(objHolder->host_object());
                if (!held->is_script_class()) {
                    const uint64_t name_id = (decl->name_id != UINT64_MAX) ? decl->name_id : symbols->intern(decl->name);
                    return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), k_host_class_name_taken, name_id, name_id);
                }
                class_def = std::static_pointer_cast<script_class_definition>(held);
                is_redefinition = true;
            }
        }
    }

    // A generic's instance (detail/generics.hpp): every unit that uses it declares it, and where the class is already defined
    // from the same definition this declaration does nothing (its statics keep their values)
    if (class_def && decl->instance_stamp != 0 && class_def->generic_stamp() == decl->instance_stamp) { return {}; }

    std::set<uint64_t> fields_before;   // the chain's instance fields a redefinition finds
    std::optional<redefinition_undo> undo;
    std::vector<field_retype> retyped;
    if (is_redefinition) {
        for (const auto& [id, unused_default] : class_def->get_all_field_defaults()) { fields_before.insert(id); }
        for (field_retype r : retyped_fields(*class_def, *decl, fields_before, *symbols)) {
            std::string after_shown = r.dropped ? "no field" : "";
            if (!detail::field_retyped(r.before, r.after, false)) {   // a user accessor: a bare read runs it, as a var's operators may
                after_shown = (r.after ? r.after->canonical_name() : std::string("var")) + " with a user accessor";
                r.after = nullptr;
            }
            JAISCRIPT_TRY(engine_access::refuse_retype(*eng, r.id, name_binding::origin_field, std::string(decl->name) + "." + std::string(symbols->get_string(r.id)), r.before, r.after, after_shown));
            retyped.push_back(r);
        }
        undo = redefinition_undo_for(*eng, class_def, *decl, fields_before, *global_env);
        if (undo && undo->moves_fields) { JAISCRIPT_TRY(refuse_while_constructed(*eng, *class_def)); }
    }
    auto note_made = [&](checked_result<void> outcome) {   // a class that can now run a writing operator wakes the const use stamps
        if (outcome && !engine_access::backend_unwinding(*eng)) {
            for (const field_retype& r : retyped) { engine_access::note_retyped(*eng, r.id, name_binding::origin_field, r.before, r.after); }
            if (auto defined = engine_access::get_class_definition(eng, std::string(decl->name))) { detail::note_class_writers(*eng, *defined, symbols); }
        }
        return outcome;
    };
    if (!undo) { return note_made(edit_script_class(decl, host, std::move(class_def), is_redefinition, fields_before, nullptr)); }
    checked_result<void> outcome;
    try {
        outcome = edit_script_class(decl, host, class_def, true, fields_before, &*undo);
    } catch (...) {
        undo->reject(*eng, *global_env);
        env->clear_all_parent_caches();
        throw;
    }
    if (!outcome || engine_access::backend_unwinding(*eng)) {
        undo->reject(*eng, *global_env);
        env->clear_all_parent_caches();
    }
    return note_made(std::move(outcome));
}

checked_result<void> edit_script_class(class_decl* decl, const class_declaration_host& host, std::shared_ptr<script_class_definition> class_def,
                                       bool is_redefinition, const std::set<uint64_t>& fields_before, redefinition_undo* undo) {
    engine* eng = host.eng;
    string_symbolizer* symbols = host.symbols;
    const std::shared_ptr<environment>& env = host.env;
    auto global_env = engine_access::get_global_environment(eng);
    if (!global_env) {
        return checked_result<void>(make_error_code(runtime_error_code::engine_destroyed));
    }
    const uint64_t class_var_id = symbols->get_class_var_id_with_view(decl->name_id).first;

    if (!class_def) {
        uint64_t type_id = (decl->name_id != UINT64_MAX) ? decl->name_id : symbols->intern(decl->name);
        class_def = std::make_shared<script_class_definition>(decl->name, type_id, eng);
    } else {
        if (eng && engine_access::in_sandbox(*eng)) [[unlikely]] {
            const uint64_t nid = (decl->name_id != UINT64_MAX) ? decl->name_id : symbols->intern(decl->name);
            return checked_result<void>(
                make_error_code(runtime_error_code::invalid_operation),
                "Cannot redefine class '{0}' while a snapshot is open", nid);
        }
        class_def->clear_asts();
        class_def->clear_instance_method_overloads();
        class_def->clear_static_method_overloads();
    }

    class_def->nocopy(decl->nocopy);
    class_def->set_unit(host.unit);

    std::unordered_map<uint64_t, script_value> new_field_defaults;
    std::unordered_map<uint64_t, type_info_ptr> new_field_types;    // declared types (typed fields enforce like locals)
    std::unordered_set<uint64_t> kept_value_fields;   // a spelled type or var: a reload keeps their values without evaluating their initializers
    std::unordered_map<uint64_t, type_info_ptr> new_static_types;   // declared static types ('auto' = null entry)
    std::unordered_map<uint64_t, script_value> new_methods;
    std::unordered_map<uint64_t, script_value> new_static_methods;
    std::set<uint64_t> new_static_field_ids;

    if (!decl->members.empty()) {
        new_field_defaults.reserve(decl->members.size());
        new_methods.reserve(decl->members.size());
        new_static_methods.reserve(decl->members.size());
    }

    if (!decl->base_classes.empty()) {
        std::vector<std::shared_ptr<class_definition>> parent_defs;
        parent_defs.reserve(decl->base_classes.size());

        for (std::string_view base_name : decl->base_classes) {
            uint64_t base_name_id = symbols->intern(base_name);
            auto [base_class_var_id, base_class_var_name] = symbols->get_class_var_id_with_view(base_name_id);
            script_value base_class_var(std::monostate{}, eng);
            auto base_result = env->get(base_class_var_id);
            if (base_result) {
                base_class_var = std::move(base_result.value());
            }

            std::shared_ptr<class_definition> base_class_def;

            if (!base_class_var.is_null() && base_class_var.is_object()) {
                auto objHolder = base_class_var.get_object_holder();
                if (objHolder && objHolder->type_id() == host.class_definition_type_id) {
                    base_class_def = std::static_pointer_cast<class_definition>(objHolder->host_object());
                } else {
                    return checked_result<void>(make_error_code(runtime_error_code::type_mismatch));
                }
            } else if (host.class_lookup) {
                if (auto cpp_class_def = host.class_lookup(std::string(base_name))) {
                    base_class_def = cpp_class_def;
                } else if (env->contains(base_name_id)) {
                    return checked_result<void>(make_error_code(runtime_error_code::type_mismatch),
                        "Constructor found for '{0}' but no class definition available", base_name_id);
                } else {
                    return base_class_not_found(eng, symbols, base_name, base_name_id);
                }
            } else if (env->contains(base_name_id)) {
                return checked_result<void>(make_error_code(runtime_error_code::type_mismatch),
                    "Script class inheriting from C++ class '{0}' requires engine integration", base_name_id);
            } else {
                return base_class_not_found(eng, symbols, base_name, base_name_id);
            }

            if (base_class_def && base_class_def->is_final()) {
                return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}",
                    symbols->intern(detail::final_base_text(decl->name, base_class_def->get_name())));
            }
            if (base_class_def) {
                parent_defs.push_back(base_class_def);
                auto script_class = std::dynamic_pointer_cast<script_class_definition>(base_class_def);
                if (!script_class && parent_defs.size() == 1) {
                    class_def->set_cpp_base_class(base_class_def);
                }
            }
        }

        for (const auto& base : parent_defs) {
            if (!base->derives_from(class_def.get())) { continue; }
            std::string path(decl->name);
            path += " : " + base->get_name();
            for (const class_definition* at = base.get(); at != class_def.get();) {
                const auto& bases = at->get_parent_classes();
                const class_definition* const next = std::find_if(bases.begin(), bases.end(), [&](const auto& up) { return up && up->derives_from(class_def.get()); })->get();
                path += " -> " + at->get_name() + " : " + next->get_name();
                at = next;
            }
            return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbols->intern(detail::holds_itself_text(decl->name, path)));
        }
        if (const auto diamond = class_definition::find_diamond(parent_defs); diamond.shared) {
            return checked_result<void>(make_error_code(runtime_error_code::multiple_inheritance), "{0}",
                symbols->intern(detail::diamond_inheritance_text(decl->name, diamond.shared->get_name(), diamond.first->get_name(), diamond.second->get_name())));
        }
        if (!parent_defs.empty() && !class_def->set_parents(parent_defs)) {
            return checked_result<void>(make_error_code(runtime_error_code::type_mismatch));
        }
    } else if (is_redefinition && !class_def->get_parent_classes().empty()) {
        (void)class_def->set_parents({});
    }
    std::vector<const ast_node*> members;   // stamped before the edit runs any of them (a field's initializer, a migration)
    for (const auto& member : decl->members) { members.push_back(member.declaration.get()); }
    const bool own_stamps_moved = restamp_super_calls_among(*class_def, std::move(members));

    class_def->declare_implicit_default_constructor();
    apply_member_access_labels(*class_def, *decl, *symbols);

    if (decl->base_classes.size() > 1) {
        // C++ refuses an ambiguous inherited field; a field the class declares itself shadows its parents'
        std::unordered_set<uint64_t> derived_field_names;
        for (const auto& member : decl->members) {
            if (member.declaration->get_type() == node_type::variable_decl) {
                auto* var_decl = static_cast<variable_decl*>(member.declaration.get());
                if (!var_decl->is_static) {
                    derived_field_names.insert(var_decl->name_id);
                }
            }
        }
        std::unordered_map<uint64_t, std::vector<std::string>> field_sources;
        for (const auto& parent : class_def->get_parent_classes()) {
            for (const auto& [field_id, unused_default] : parent->get_all_field_defaults()) {
                if (derived_field_names.find(field_id) == derived_field_names.end()) {
                    field_sources[field_id].push_back(parent->get_name());
                }
            }
        }
        for (const auto& [field_id, sources] : field_sources) {
            if (sources.size() > 1) {
                return checked_result<void>(make_error_code(runtime_error_code::multiple_inheritance),
                    "Field inherited from multiple parents", field_id, decl->name_id);
            }
        }
    }

    bool found_constructor = false;

    // Reflection's field order: instance fields then statics, each in declaration order
    std::vector<uint64_t> reflect_field_order_instance;
    std::vector<uint64_t> reflect_field_order_static;
    for (const auto& member : decl->members) {
        auto* var_decl = member.declaration->get_type() == node_type::variable_decl
            ? static_cast<variable_decl*>(member.declaration.get()) : nullptr;
        auto* func_decl = member.declaration->get_type() == node_type::function_decl
            ? static_cast<function_decl*>(member.declaration.get()) : nullptr;

        if (var_decl) {
            script_value default_val(std::monostate{}, eng);
            const uint64_t field_id = var_decl->name_id;
            const expression_ptr initializer_ast = var_decl->initializer;

            if (var_decl->is_static) {
                if (field_id != 0) {
                    new_static_field_ids.insert(field_id);
                    reflect_field_order_static.push_back(field_id);
                }
                // A reload preserves a static's runtime value, converted where its type changed. The initializer runs for a new static, for one
                // whose value has no conversion and for a class constant, which has no state to keep
                const script_value* held = is_redefinition && field_id != 0 ? class_def->get_static_field_ptr(field_id) : nullptr;
                const script_value constant = held_by_const(held && class_def->is_const_static(field_id) ? held : nullptr);
                bool preserve_existing = held && !var_decl->is_const;
                if (held && (var_decl->is_const || retyped_static(*class_def, *var_decl))) {
                    const script_value before = held->deref();
                    if (undo) { undo->statics.emplace_back(field_id, before); }
                    auto converted = preserve_existing ? reload_retype_kept(before, var_decl->type, eng) : std::nullopt;
                    preserve_existing = converted && class_def->set_static_field(field_id, std::move(*converted));
                }

                if (initializer_ast && !preserve_existing) {
                    auto init_result = host.eval(initializer_ast, nullptr);
                    if (!init_result) {
                        return init_result.error_value();
                    }
                    if (engine_access::backend_unwinding(*eng)) { return {}; }   // the initializer threw: the declaration ends with it, no static takes the placeholder
                    default_val = initializer_store_value(std::move(init_result.value()), initializer_ast.get());
                }
                // Declared type ('auto' parses as null and infers; 'var' stores the any tag); the initializer converts through
                // the field table like an instance initializer
                if (field_id != 0) {
                    new_static_types[field_id] = var_decl->type;
                }
                if (!preserve_existing && var_decl->type && var_decl->type->base_type != script_value_type::jai_any_type) {
                    if (default_val.is_null() && var_decl->type->base_type != script_value_type::jai_object_type) {   // a class value or enum static holds no null
                        default_val.set_type_info(var_decl->type);
                    } else {
                        auto converted = field_store_convert(default_val, var_decl->type, eng, field_id, class_def.get(), true);
                        if (!converted) {
                            return converted.error_value();
                        }
                        // no unwinding assert here: a conversion that threw leaves a placeholder in a static of a declaration that ends with the throw
                        default_val = std::move(converted.value());
                    }
                } else if (!preserve_existing && var_decl->type && !default_val.is_null()) {
                    var_stamp(default_val, var_decl->type, eng);   // a static var holds its value as a var local does
                }

                if (field_id != 0 && !preserve_existing && !class_def->set_static_field(field_id, default_val)) {
                    class_def->add_static_field(field_id, default_val);
                }
                if (field_id != 0) {
                    class_def->mark_const_static(field_id, var_decl->is_const);
                    note_const_moved(*eng, declared_names::member(field_id), constant, var_decl->is_const ? class_def->get_static_field_ptr(field_id) : nullptr);
                }
            } else if (field_id != 0) {
                reflect_field_order_instance.push_back(field_id);
                if (initializer_ast) {
                    class_def->add_field_initializer_ast(field_id, initializer_ast);
                }
                if (!initializer_ast && detail::names_handle_type(var_decl->type.get())) { default_val.set_type_info(var_decl->type); }   // an empty handle, as a static's or a local's
                new_field_defaults[field_id] = default_val;
                if (var_decl->type) {
                    new_field_types[field_id] = var_decl->type;
                    if (!var_decl->auto_spelled) { kept_value_fields.insert(field_id); }
                }
            }
        } else if (func_decl) {
            auto method_name = func_decl->name;
            if (func_decl->is_explicit && eng) { detail::engine_access::note_explicit_conversion(*eng); }

            if (method_name == decl->name) {
                found_constructor = true;
                class_def->add_constructor_from_ast(std::static_pointer_cast<function_decl>(member.declaration));
                if (func_decl->is_explicit && func_decl->parameters.size() == 1 && eng) {   // interned now so a frozen symbolizer finds the remedy its refusal names (detail::explicit_constructor_refusal)
                    const auto& param = func_decl->parameters[0].type;
                    (void)detail::engine_access::get_symbolizer(*eng)->intern(detail::explicit_constructor_remedy(decl->name, param ? param->canonical_name() : std::string("var")));
                }
            } else if (method_name.size() > 1 && method_name[0] == '~') {   // "~" alone is operator~
                class_def->add_destructor_from_ast(std::static_pointer_cast<function_decl>(member.declaration), env);
                if (is_redefinition && eng) {   // the redefinition's method set replaces the class's, so the new destructor joins it
                    const uint64_t destructor_id = class_def->destructor_id(*eng);
                    new_methods[destructor_id] = class_def->get_method(destructor_id, false);
                }
            } else {
                uint64_t method_id = func_decl->name_id;
                auto method_ast = std::static_pointer_cast<function_decl>(member.declaration);

                if (is_redefinition) {
                    if (method_ast->is_static) {
                        class_def->add_static_script_method(method_name, method_ast, env);
                        new_static_methods[method_id] = class_def->get_static_method(method_id, false);
                    } else {
                        class_def->add_script_method(method_name, method_ast, env);
                        class_def->keep_method_ast(method_id, method_ast);
                        new_methods[method_id] = class_def->get_method(method_id, false);
                    }
                } else {
                    try {
                        if (method_ast->is_static) {
                            class_def->add_static_script_method(method_name, method_ast, env);
                        } else {
                            class_def->add_method_from_ast(method_name, method_ast, env, is_redefinition);
                        }
                    } catch (const runtime_error& e) {
                        std::string error_msg = e.what();
                        if (error_msg.find("Undefined variable") == std::string::npos) {
                            throw;
                        }
                    }
                }
            }
        }
    }

    {
        // TYPED ctor value: exec_new and the call paths recover the payload through target<script_callable_thunk>() and run
        // construction and the body without a native re-entry; every other caller goes through operator()
        script_callable ctor_payload;
        ctor_payload.kind = script_callable::kind_type::constructor;
        ctor_payload.more().cls = class_def;
        const bool namespace_member = env->is_program_scope() && env != global_env;
        class_def->set_namespace_scope(namespace_member ? env : nullptr);
        if (found_constructor) {
            ctor_payload.more().definition_env = namespace_member ? env : global_env;
        }
        global_env->define(decl->name_id, script_value::make_function(script_callable_thunk{eng, std::move(ctor_payload)}, eng));
    }

    reflect_field_order_instance.insert(reflect_field_order_instance.end(), reflect_field_order_static.begin(), reflect_field_order_static.end());
    class_def->set_field_order(std::move(reflect_field_order_instance));

    // Every name an initializer list gives is a base or one of the class's instance fields, named once (super(...) is the first
    // base); a delegation stands alone
    for (const auto& member : decl->members) {
        const auto* ctor = member.declaration && member.declaration->get_type() == node_type::function_decl
            ? static_cast<const function_decl*>(member.declaration.get()) : nullptr;
        if (!ctor || ctor->name != decl->name) { continue; }
        std::vector<int> named(decl->base_classes.size(), 0);
        std::vector<std::string_view> fields_named;
        for (const auto& init : ctor->initializers) {
            using kind_t = constructor_initializer::kind_t;
            if (init.kind == kind_t::delegation) {
                if (ctor->initializers.size() > 1) {
                    const constructor_initializer& other = &init == &ctor->initializers.front() ? ctor->initializers[1] : ctor->initializers.front();
                    return checked_result<void>(make_error_code(runtime_error_code::no_constructor_found), k_delegation_alone, decl->name_id, symbols->intern(other.target));
                }
                continue;
            }
            if (init.kind == kind_t::field) {
                if (std::find(fields_named.begin(), fields_named.end(), init.target) != fields_named.end()) {
                    return checked_result<void>(make_error_code(runtime_error_code::no_constructor_found), k_field_named_twice, decl->name_id, symbols->intern(init.target));
                }
                fields_named.push_back(init.target);
                continue;
            }
            if (init.kind == kind_t::unresolved) {
                const uint64_t named_id = symbols->intern(init.target);
                return checked_result<void>(make_error_code(runtime_error_code::no_constructor_found),
                                            class_def->has_static_field(named_id) ? k_static_in_initializer_list : k_not_a_base, decl->name_id, named_id);
            }
            size_t index = init.target == "super" && !decl->base_classes.empty() ? 0 : SIZE_MAX;
            for (size_t i = 0; index == SIZE_MAX && i < decl->base_classes.size(); ++i) {
                if (initializer_names(init.target, decl->base_classes[i])) { index = i; }
            }
            if (index == SIZE_MAX) {
                if (init.target == "super") { continue; }   // a base-less class's super() raises when it runs
                return checked_result<void>(make_error_code(runtime_error_code::no_constructor_found), k_not_a_base, decl->name_id, symbols->intern(init.target));
            }
            if (++named[index] == 2) {
                return checked_result<void>(make_error_code(runtime_error_code::no_constructor_found), k_base_named_twice, decl->name_id,
                                            symbols->intern(decl->base_classes[index]));
            }
        }
    }

    bool structurally_identical = false;
    if (is_redefinition) {
        std::unordered_map<uint64_t, script_value> field_defaults_with_engine;
        field_defaults_with_engine.reserve(new_field_defaults.size());

        // An auto field the class keeps evaluates its initializer once with no object, in declaration order: the value tells a
        // changed kind apart and is what a live value of another kind gives way to. One that needs the object, or fails, a var field
        // and a field with a spelled type leave the placeholder, which no held value gives way to; an added field, or a retyped value
        // with no conversion, waits for the objects that take its initializer (initialize_reloaded_objects).
        for (const uint64_t field_id : class_def->field_order()) {
            const auto declared = new_field_defaults.find(field_id);
            if (declared == new_field_defaults.end() || field_defaults_with_engine.count(field_id)) { continue; }
            script_value evaluated_value = declared->second;
            auto initializer_ast = class_def->get_field_initializer_ast(field_id);
            if (initializer_ast && fields_before.count(field_id) && !kept_value_fields.count(field_id)) {
                auto init_result = host.eval(initializer_ast, nullptr);
                if (init_result && !engine_access::backend_unwinding(*eng)) {
                    evaluated_value = initializer_store_value(std::move(init_result.value()), initializer_ast.get());
                    // the value lands as the declaration would: converted by the field's type (a value the table does not convert stays as evaluated)
                    const auto typed = new_field_types.find(field_id);
                    if (typed != new_field_types.end() && typed->second && typed->second->base_type != script_value_type::jai_any_type && !evaluated_value.is_null()) {
                        bool script_threw = false;
                        auto converted = field_store_convert(evaluated_value, typed->second, eng, field_id, class_def.get(), false, &script_threw);
                        if (converted && !script_threw) { evaluated_value = std::move(converted.value()); }
                    }
                }
                host.discard_unwinding();
            }
            field_defaults_with_engine[field_id] = evaluated_value;
        }

        std::unordered_set<uint64_t> field_accessor_ids;
        for (const auto& [field_id, default_val] : field_defaults_with_engine) {
            field_accessor_ids.insert(symbols->get_getter_id_with_view(field_id).first);
            field_accessor_ids.insert(symbols->get_setter_id_with_view(field_id).first);
        }

        // Declared types install first, so redefine_class flags a retype as fields_changed and migrate_fields converts
        // against the new types
        class_def->replace_field_declared_types(std::move(new_field_types), true);
        class_def->replace_static_declared_types(std::move(new_static_types));

        // An identical reload (position-insensitive AST key) adopts the fresh ASTs and skips per-instance migration
        std::vector<uint8_t> structural_key;
        if (class_def->structural_key_shape_matches(decl->members.size(), decl->base_classes.size())) {
            try {
                structural_key = structural_node_key(decl, *symbols);
                structurally_identical = (structural_key == class_def->structural_key());
            } catch (...) {
                structural_key.clear();
            }
        }

        std::function<checked_result<void>(const class_definition::reload_resets&)> initialize_objects;
        if (undo) {
            initialize_objects = [&](const class_definition::reload_resets& resets) {
                class_def->set_field_accessor_ids(field_accessor_ids);   // the initializers run against the class as redefined
                return initialize_reloaded_objects(host, *class_def, resets);
            };
        }
        JAISCRIPT_TRY(class_def->redefine_class(new_field_defaults, field_defaults_with_engine, new_methods, new_static_methods, eng, structurally_identical,
                                                host.discard_unwinding, initialize_objects));
        if (engine_access::backend_unwinding(*eng)) { return {}; }   // an initializer threw for a live object: the declaration ends with it
        class_def->set_field_accessor_ids(std::move(field_accessor_ids));

        if (structural_key.empty()) {
            try {
                structural_key = structural_node_key(decl, *symbols);
            } catch (...) {
                structural_key.clear();
            }
        }
        if (!structural_key.empty()) {
            class_def->set_structural_key(std::move(structural_key), decl->members.size(), decl->base_classes.size());
        }

        class_def->retain_static_fields(new_static_field_ids);
        host.discard_unwinding();
        env->clear_all_parent_caches();
    } else {
        class_def->replace_field_declared_types(std::move(new_field_types), false);
        class_def->replace_static_declared_types(std::move(new_static_types));
        std::unordered_set<uint64_t> field_accessor_ids;
        for (const auto& [field_id, default_val] : new_field_defaults) {
            std::string field_name(symbols->get_string(field_id));
            class_def->add_field(field_name, default_val);
            field_accessor_ids.insert(symbols->get_getter_id_with_view(field_id).first);
            field_accessor_ids.insert(symbols->get_setter_id_with_view(field_id).first);
        }
        class_def->set_field_accessor_ids(std::move(field_accessor_ids));
    }

    auto register_result = engine_access::get_class_registry(*eng).register_script_class(class_def, decl);
    if (!register_result) {
        return register_result;
    }
    engine_access::bump_class_definition_epoch(*eng);
    if (is_redefinition ? !structurally_identical : !class_def->get_parent_classes().empty() || class_def->get_cpp_base_class()) { note_class_line(*eng, *class_def, !is_redefinition); }
    refresh_abstract_texts(*class_def, 0);
    class_def->set_generic_stamp(decl->instance_stamp);
    for (const auto& member : decl->members) {   // its generic methods are declared as it is: their instances wait for this
        if (!member.declaration || member.declaration->get_type() != node_type::generic_decl) { continue; }
        const auto& definition = static_cast<const generic_decl&>(*member.declaration).definition;
        if (definition) { engine_access::get_class_registry(*eng).declared_generics_[definition->qualified_name()].insert(definition->stamp); }
    }
    if (is_redefinition) {   // the instances of its generic methods, which the units that call them declared
        for (const auto& [name_id, instances] : class_def->generic_method_instances()) {
            JAISCRIPT_TRY(install_method_instances(*class_def, name_id, *symbols));
        }
    }
    if ((is_redefinition && restamp_super_calls_below(*class_def)) || own_stamps_moved) {
        if (execution_backend* backend = engine_access::get_execution_backend(*eng)) { backend->super_stamps_moved(); }
    }

    if (is_redefinition && !structurally_identical) {
        if (execution_backend* backend = engine_access::get_execution_backend(*eng)) { backend->class_declared_again(*class_def); }
    }

    global_env->define(class_var_id, script_value::make_object("class_definition", host.class_definition_type_id, class_def, eng));
    return {};
}

} // namespace

} // namespace detail

class_definition::class_definition(const class_definition&) = default;
class_definition& class_definition::operator=(const class_definition&) = default;
script_class_definition::script_class_definition(const script_class_definition&) = default;
script_class_definition& script_class_definition::operator=(const script_class_definition&) = default;

std::unique_ptr<script_class_definition> script_class_definition::redefinition_snapshot() const {
    std::unique_ptr<script_class_definition> before(new script_class_definition(*this));
    before->forget_instances();
    return before;
}

void script_class_definition::reject_redefinition(const script_class_definition& before) {
    restore_redefined(before, [this, &before] { *this = before; });
}

void class_definition::restore_redefined(const class_definition& before, const std::function<void()>& assign) {
    class_instance* const head = registry_head_;
    class_instance* const tail = registry_tail_;
    const size_t count = registry_count_;
    auto derived = std::move(ever_derived_);
    auto slots = std::move(field_slots_);
    auto slot_fields = std::move(slot_to_field_);
    auto property_slots = std::move(cpp_property_slots_);
    auto generic_instances = std::move(generic_method_instances_);
    auto statics = std::move(static_field_values_);
    // caches hold pointers into the method tables under these stamps: none may read a stamp it saw before
    const uint64_t method_epoch = std::max(method_epoch_, before.method_epoch_);
    const uint64_t shape_epoch = std::max(field_shape_epoch_, before.field_shape_epoch_);
    const uint64_t defaults_version = std::max(defaults_version_, before.defaults_version_);
    const uint64_t reflection_generation = std::max(reflection_generation_, before.reflection_generation_);
    assign();
    registry_head_ = head;
    registry_tail_ = tail;
    registry_count_ = count;
    ever_derived_ = std::move(derived);
    field_slots_ = std::move(slots);
    slot_to_field_ = std::move(slot_fields);
    cpp_property_slots_ = std::move(property_slots);
    field_slots_current_ = false;
    generic_method_instances_ = std::move(generic_instances);
    for (auto& [id, value] : static_field_values_) {   // what the statics came to hold while the edit ran stands
        if (auto current = statics.find(id); current != statics.end()) { value = std::move(current->second); }
    }
    method_epoch_ = method_epoch;
    field_shape_epoch_ = shape_epoch;
    defaults_version_ = defaults_version + 1;
    reflection_generation_ = reflection_generation + 1;
    field_defaults_cache_valid_ = false;
    method_metadata_.clear();
    overload_resolution_cache_.clear();
    // each class below merged the edit's fields into its own defaults (update_instances_from_base): it merges this class's again
    std::vector<class_definition*> below{this};
    while (!below.empty()) {
        class_definition* const level = below.back();
        below.pop_back();
        for (const auto& derived : level->derived_classes()) {
            derived->field_defaults_cache_valid_ = false;
            ++derived->defaults_version_;
            derived->field_slots_current_ = false;
            below.push_back(derived.get());
        }
    }
    bump_field_shape_epoch();
    bump_method_epoch();
}

void class_definition::hold_generic_method_instance(uint64_t name_id, generic_method_instance instance) {
    auto& held = generic_method_instances_[name_id];
    const auto earlier = std::find_if(held.begin(), held.end(), [&](const generic_method_instance& i) {
        return i.ast->is_static == instance.ast->is_static && detail::same_signature(i.ast->parameters, instance.ast->parameters);
    });
    if (earlier != held.end()) { *earlier = std::move(instance); } else { held.push_back(std::move(instance)); }
}

void class_definition::settle_refused_method(uint64_t name_id, const cpp_overload_entry* catch_all) {
    refused_arities refused;
    const std::vector<host_overload>* overloads = host_overloads(name_id);
    const auto refuse = [&](const cpp_overload_entry& entry, size_t arity) {
        if (entry.mark == parallel_mark::unmarked) {
            refused.unmarked |= host_overload{ arity, false }.arity_bits();
        } else if (entry.mark == parallel_mark::serial) {
            if (!entry.writes || !overloads) { refused.serial = ~uint64_t(0); return; }
            for (const host_overload& overload : *overloads) { if (!overload.is_const) { refused.serial |= overload.arity_bits(); } }
        }
    };
    if (catch_all) {
        refuse(*catch_all, SIZE_MAX);
    } else {
        for (const auto& [arity, bucket] : cpp_method_overloads_[name_id]) { for (const cpp_overload_entry& entry : bucket) { refuse(entry, arity); } }
    }
    const refused_arities* before = refused_method(name_id);
    const refused_arities held = before ? *before : refused_arities{};
    if (held.serial == refused.serial && held.unmarked == refused.unmarked) { return; }
    if (refused.serial | refused.unmarked) { refused_methods_[name_id] = refused; } else { refused_methods_.erase(name_id); }
    detail::engine_access::forget_parallel_admissions(*engine_);
}

parallel_mark class_definition::static_method_mark(uint64_t name_id) {
    class_definition* owner = nullptr;
    if (!find_static_method_in_chain(name_id, &owner) || !owner) { return parallel_mark::parallel; }
    const auto found = owner->refused_static_methods_.find(name_id);
    return found != owner->refused_static_methods_.end() ? found->second : parallel_mark::parallel;
}

void class_definition::add_method(const std::string& name, script_function func, size_t arity,
                                  std::vector<param_type_info> param_types, param_type_info result, parallel_mark mark, bool writes) {
    auto eng = engine_;
    if (!eng) return;
    mark = detail::engine_access::settled_mark(*eng, mark);

    if (name.size() > 5 && name.substr(0, 5) == "_get_") {
        has_property_getters_ = true;
    }

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);
    if (name.size() >= 18 && name[0] == 'o') [[unlikely]] {
        detail::engine_access::note_rollback_hook(*eng, name, name_id);
    }
    if (name.starts_with("_set_") && !host_overloads(name_id)) { note_host_overload(name_id, SIZE_MAX, false); }   // a property's setter takes more arguments than its value
    // A first user _get_/_set_ changes the field ladder: armed field proofs and member caches must miss
    const bool accessor_set_changes = (name.rfind("_get_", 0) == 0 || name.rfind("_set_", 0) == 0) && methods_.find(name_id) == methods_.end();

    if (arity != SIZE_MAX) {
        auto& bucket = cpp_method_overloads_[name_id][arity];
        auto existing = std::find_if(bucket.begin(), bucket.end(),
            [&](const cpp_overload_entry& e) { return e.param_types == param_types; });
        if (existing != bucket.end()) {
            existing->func = func;  // re-bind same signature
            existing->result = result;
            existing->mark = mark;
            existing->writes = writes;
        } else {
            bucket.push_back(cpp_overload_entry{ std::move(param_types), func, result, mark, writes });
        }
        settle_refused_method(name_id, nullptr);
        method_arities_[name_id].push_back(arity);
        if (const auto* writes = arity == 1 ? func.target<host_writeback_function>() : nullptr; writes && (writes->mask & 1)) { detail::note_host_operand_writer(*eng, name); }

        methods_.insert_or_assign(name_id, script_value::make_function(cpp_method_dispatch{ this, name_id, &cpp_method_overloads_[name_id] }, engine_));
    } else {
        methods_.insert_or_assign(name_id, script_value::make_function(
            [func, eng](const std::vector<script_value>& raw_args) -> checked_result<script_value> {
                std::vector<script_value> scratch;
                try {
                    return func(detail::deref_builtin_args(raw_args, scratch));
                } catch (const std::exception& e) {
                    return host_exception_result(eng, e);
                }
            },
            engine_
        ));
        const cpp_overload_entry catch_all{ {}, nullptr, {}, mark, writes };
        settle_refused_method(name_id, &catch_all);
    }
    if (accessor_set_changes) { bump_field_shape_epoch(); }
    bump_method_epoch();
}

void class_definition::add_static_method(const std::string& name, script_function func, std::optional<std::vector<param_type_info>> param_types, parallel_mark mark) {
    auto eng = engine_;
    if (!eng) return;

    if (name.size() > 5 && name.substr(0, 5) == "_get_") {
        has_property_getters_ = true;
    }

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);
    if (name.size() >= 18 && name[0] == 'o') [[unlikely]] {
        detail::engine_access::note_rollback_hook(*eng, name, name_id);
    }
    add_static_method(name_id, std::move(func), std::move(param_types), mark);
}

[[noreturn]] JAI_NOINLINE static void throw_static_method_arity(const std::string& qualified, size_t expected, size_t got) {
    throw runtime_error("'" + qualified + "' expects " + detail::arity_detail(expected, got));
}

void class_definition::add_static_method(uint64_t name_id, script_function func, std::optional<std::vector<param_type_info>> param_types, parallel_mark mark) {
    const size_t arity = param_types ? param_types->size() : SIZE_MAX;
    const auto* writeback = func.target<host_writeback_function>();
    const uint64_t writeback_mask = writeback ? writeback->mask : 0;
    std::string qualified = arity == SIZE_MAX ? std::string() : name_ + "::" + std::string(detail::engine_access::get_symbolizer(*engine_)->get_string(name_id));
    script_function call = [func = std::move(func), eng = engine_, arity, qualified = std::move(qualified)](const std::vector<script_value>& raw_args) -> checked_result<script_value> {
        std::vector<script_value> scratch;
        try {
            if (arity != SIZE_MAX && raw_args.size() != arity) [[unlikely]] { throw_static_method_arity(qualified, arity, raw_args.size()); }
            return func(detail::deref_builtin_args(raw_args, scratch));
        } catch (const std::exception& e) {
            return host_exception_result(eng, e);
        }
    };
    if (writeback_mask != 0) { call = host_writeback_function{ std::move(call), writeback_mask }; }
    static_methods_.insert_or_assign(name_id, script_value::make_function(std::move(call), engine_));
    bump_method_epoch();
    mark = detail::engine_access::settled_mark(*engine_, mark);
    if (static_method_mark(name_id) != mark) {
        if (mark == parallel_mark::parallel) { refused_static_methods_.erase(name_id); } else { refused_static_methods_[name_id] = mark; }
        detail::engine_access::forget_parallel_admissions(*engine_);
    }

    if (param_types) {
        static_method_params_.insert_or_assign(name_id, std::move(*param_types));
    } else {
        static_method_params_.erase(name_id);
    }
}

void class_definition::add_field(std::string_view name, const script_value& default_value) {
    auto eng = engine_;
    if (!eng) return;

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);
    if (name.size() >= 18 && name[0] == 'o') [[unlikely]] {
        detail::engine_access::note_rollback_hook(*eng, name, name_id);
    }
    if (std::find(bound_field_order_.begin(), bound_field_order_.end(), name_id) == bound_field_order_.end()) { bound_field_order_.push_back(name_id); }

    field_defaults_.insert_or_assign(name_id, default_value);
    field_defaults_cache_valid_ = false; ++defaults_version_;
    field_slots_current_ = false;
    bump_field_shape_epoch();
    bump_method_epoch();   // method ICs memoize the field-shadow answer per class
}

void class_definition::add_field(const std::string& name) {
    auto eng = engine_;
    if (!eng) return;

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);
    if (name.size() >= 18 && name[0] == 'o') [[unlikely]] {
        detail::engine_access::note_rollback_hook(*eng, name, name_id);
    }
    if (std::find(bound_field_order_.begin(), bound_field_order_.end(), name_id) == bound_field_order_.end()) { bound_field_order_.push_back(name_id); }
    field_defaults_.insert_or_assign(name_id, script_value(std::monostate{}, engine_));
    field_defaults_cache_valid_ = false; ++defaults_version_;
    field_slots_current_ = false;
    bump_field_shape_epoch();
    bump_method_epoch();
}

void class_definition::register_property_setter(uint64_t field_id, uint64_t setter_id) {
    property_setter_ids_[field_id] = setter_id;
    read_only_property_ids_.erase(field_id);
    bump_field_shape_epoch();
}

void class_definition::register_property_read_only(uint64_t field_id) {
    read_only_property_ids_.insert(field_id);
    bump_field_shape_epoch();
}

void class_definition::register_property_getter(uint64_t field_id, uint64_t getter_id) {
    property_getter_ids_[field_id] = getter_id;
    transient_getter_ids_.erase(getter_id);
    bump_field_shape_epoch();
}

void class_definition::register_property_transient(uint64_t getter_id) { transient_getter_ids_.insert(getter_id); }

void class_definition::set_declared_property_saved(declared_property_saved lookup) { declared_property_saved_ = std::move(lookup); }

bool class_definition::saves_property(const script_value& object, const std::string& name, uint64_t getter_id) const {
    if (declared_property_saved_) {
        if (const std::optional<bool> saved = declared_property_saved_(object, name)) { return *saved; }
    }
    if (methods_.contains(getter_id)) { return !transient_getter_ids_.contains(getter_id); }
    for (const auto& parent : parent_classes_) {
        if (parent && parent->defines_method(getter_id)) { return parent->saves_property(object, name, getter_id); }
    }
    return !cpp_base_class_ || cpp_base_class_->saves_property(object, name, getter_id);
}

void class_definition::register_property_member(uint64_t field_id, cpp_member_accessor accessor) {
    property_member_accessors_[field_id] = std::move(accessor);
    bump_field_shape_epoch();
}

void class_definition::register_host_member_lane(uint64_t field_id, std::shared_ptr<const detail::host_member_lane> lane) {
    if (lane) {
        host_member_lanes_[field_id] = std::move(lane);
    } else {
        host_member_lanes_.erase(field_id);
    }
    bump_method_epoch();
}

void class_definition::add_method(const std::string& name, script_function func, size_t arity) {
    add_method(name, std::move(func), arity, {});
}

void class_definition::add_host_method(const std::string& name, bool writes, script_function func, size_t arity, std::vector<param_type_info> param_types, param_type_info result, parallel_mark mark) {
    if (!engine_) { return; }
    note_host_overload(detail::engine_access::symbolize(*engine_, name), arity, !writes);
    if (writes) { detail::note_host_writer(*engine_, name); }
    add_method(name, std::move(func), arity, std::move(param_types), std::move(result), mark, writes);
}

// out of line, so ensure_field_slots stays its flag test inlined at every caller
JAI_NOINLINE void class_definition::rebuild_field_slots_once() const {
    while (field_slots_building_.test_and_set(std::memory_order_acquire)) { field_slots_building_.wait(true, std::memory_order_relaxed); }
    if (!field_slots_current_.load(std::memory_order_acquire)) { rebuild_field_slots(); }
    field_slots_building_.clear(std::memory_order_release);
    field_slots_building_.notify_all();
}

std::optional<script_value> script_class_definition::enum_constant_initializer(uint64_t field_id, const expression* ast, engine* eng) const {
    if (!ast) { return std::nullopt; }
    const type_info_ptr declared = get_field_declared_type(field_id);
    if (!declared || !declared->is_enum || !declared->enum_value_type) { return std::nullopt; }
    engine* const e = eng ? eng : get_engine();
    if (ast->get_type() == node_type::new_expr) {
        const auto* made = static_cast<const new_expr*>(ast);
        if (made->arguments.empty() && made->type && made->type->is_enum && made->type->id == declared->id) {
            return detail::enum_default_value(declared, e);
        }
        return std::nullopt;
    }
    if (ast->get_type() == node_type::member_expr) {
        const auto* mem = static_cast<const member_expr*>(ast);
        if (!e || mem->null_safe || !mem->object || (!mem->is_static && !mem->enum_constant)) { return std::nullopt; }
        const script_value* table_cell = nullptr;
        if (mem->object->get_type() == node_type::identifier_expr) {
            const auto* id = static_cast<const identifier_expr*>(mem->object.get());
            if (id->symbol_id == UINT64_MAX) { return std::nullopt; }
            const std::shared_ptr<environment> global_env = detail::engine_access::get_global_environment(*e);
            environment* const scope = (!id->binding.global_qualified && namespace_scope_) ? namespace_scope_.get() : global_env.get();
            table_cell = scope ? scope->get_value_ptr(id->symbol_id) : nullptr;
        } else if (mem->is_static && mem->object->get_type() == node_type::member_expr) {
            const std::string path = detail::static_path_of(mem->object.get());
            if (path.empty() || path != declared->type_name) { return std::nullopt; }
            if (const string_symbolizer* sym = detail::engine_access::get_symbolizer(*e)) {
                table_cell = detail::namespace_enum_cell(*e, path, *sym);
            }
        }
        if (!table_cell) { return std::nullopt; }
        const script_value& held = table_cell->deref();
        if (held.raw_storage_index() != script_value::TYPEID_MAP) { return std::nullopt; }
        const script_map& entries = held.unchecked_as_map();
        if (!entries.enum_values()) { return std::nullopt; }
        const auto it = entries.find(map_string_key_probe{mem->member});
        if (it == entries.end()) { return std::nullopt; }
        if (it->second.raw_storage_index() != script_value::TYPEID_INT || it->second.type_info_raw() != declared->enum_value_type) {
            return std::nullopt;
        }
        script_value out(it->second.unchecked_int_payload(), e);
        out.set_type_info(declared->enum_value_type);
        return out;
    }
    return std::nullopt;
}

std::optional<script_value> script_class_definition::constant_initializer_value(uint64_t field_id, const expression* ast, engine* eng) const {
    if (!ast) { return std::nullopt; }
    engine* const e = eng ? eng : get_engine();
    if (ast->get_type() == node_type::literal_expr) {
        const script_value& lit = static_cast<const literal_expr*>(ast)->value;
        const size_t li = lit.raw_storage_index();
        const bool ok = ((li == script_value::TYPEID_INT || li == script_value::TYPEID_FLOAT || li == script_value::TYPEID_BOOL || li == script_value::TYPEID_CHAR) &&
                         !literal_takes_the_declaration_rows(field_id, li)) ||
                        (li == script_value::TYPEID_NULL && null_initializer_stored_as_is(field_id)) ||
                        (li == script_value::TYPEID_STRING && string_literal_stored_as_is(field_id));
        if (!ok) { return std::nullopt; }
        switch (li) {
            case script_value::TYPEID_INT: return script_value(lit.unchecked_int_payload(), e);
            case script_value::TYPEID_FLOAT: return script_value(lit.unchecked_float_payload(), e);
            case script_value::TYPEID_STRING: return script_value(lit.unchecked_as_string(), e);
            case script_value::TYPEID_CHAR: return script_value(lit.unchecked_as_char(), e);
            case script_value::TYPEID_BOOL: return script_value(lit.unchecked_bool_payload(), e);
            case script_value::TYPEID_NULL: {
                script_value none(std::monostate{}, e);
                if (const type_info_ptr declared = get_field_declared_type(field_id); detail::names_handle_type(declared.get())) { none.set_type_info(declared); }
                return none;
            }
            default: return std::nullopt;
        }
    }
    return enum_constant_initializer(field_id, ast, e);
}

// out of line, so instance_plan stays its version compare inlined at every construction
JAI_NOINLINE const std::vector<std::pair<uint32_t, script_value>>& class_definition::rebuild_instance_plan(uint64_t a_version) const {
    const uint64_t want = a_version;
    assert(memo_fill_outside_region() && "instance_plan filled inside a parallel region: the barrier primes it (prime_region_memos)");
    instance_plan_.clear();
    instance_plan_version_ = want;
    instance_plan_absent_ = true;
    instance_plan_dense_ = false;
    instance_plan_counts_ = false;
    instance_blank_.clear();
    const bool planned = chain_literal_plan_ok();
    std::unordered_map<uint64_t, script_value> merged;
    std::vector<const class_definition*> chain;
    std::function<void(const class_definition&)> walk = [&](const class_definition& cd) {
        for (const auto& parent : cd.parent_classes_) { if (parent) { walk(*parent); } }
        chain.push_back(&cd);
    };
    walk(*this);
    // base-first: a child's default (and constant initializer) overrides its parent's, like the
    // create_instance loops and the initializer passes that follow them
    for (const class_definition* cd : chain) {
        for (const auto& [id, value] : cd->field_defaults_) {
            if (auto baked = planned ? cd->constant_initializer_for(id, engine_) : std::nullopt) {
                merged.insert_or_assign(id, std::move(*baked));
            } else {
                merged.insert_or_assign(id, value);
            }
        }
    }
    instance_plan_.reserve(merged.size());
    for (const auto& [id, value] : merged) {
        const uint32_t slot = field_slot(id);
        if (slot == k_no_field_slot) { instance_plan_.clear(); return instance_plan_; }
        script_value stored = value;
        if (!value.is_null()) {
            type_info_ptr declared;
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                if (auto d = (*it)->field_declared_types_.find(id); d != (*it)->field_declared_types_.end()) { declared = d->second; break; }
            }
            if (declared && declared->base_type != script_value_type::jai_any_type) {
                if (auto converted = detail::field_store_convert_no_script(value, declared, engine_)) { stored = std::move(*converted); }
                else { instance_plan_.clear(); return instance_plan_; }
            }
        }
        instance_plan_.emplace_back(slot, std::move(stored));
    }
    std::sort(instance_plan_.begin(), instance_plan_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    instance_plan_absent_ = instance_plan_.empty();
    instance_plan_dense_ = !instance_plan_.empty() && instance_plan_.size() == field_slot_count();
    for (size_t s = 0; instance_plan_dense_ && s < instance_plan_.size(); ++s) { instance_plan_dense_ = instance_plan_[s].first == s; }
    for (const auto& [slot, value] : instance_plan_) { instance_plan_counts_ = instance_plan_counts_ || !value.trivially_copies(); }
    if (!planned) {
        if (instance_plan_dense_ && !instance_plan_counts_) { instance_blank_.swap(instance_plan_); }
        instance_plan_.clear();
        instance_plan_absent_ = true;
        instance_plan_dense_ = false;
    }
    return instance_plan_;
}

void class_definition::rebuild_declared_slot_types() const {
    assert(memo_fill_outside_region() && "the declared slot types filled inside a parallel region: the barrier primes it (prime_region_memos)");
    std::vector<type_info_ptr> types;
    types.reserve(slot_to_field_.size());
    for (const uint64_t field : slot_to_field_) { types.push_back(field_declared_type_walk(field)); }
    slot_declared_types_ = std::move(types);
    slot_declared_epoch_ = field_shape_epoch_;
}

void class_definition::rebuild_field_slots() const {
    cpp_property_slots_.assign(slot_to_field_.size(), 0);
    std::function<void(const class_definition&)> walk = [&](const class_definition& cd) {
        for (const auto& parent : cd.parent_classes_) {
            if (parent) walk(*parent);
        }
        const uint8_t cpp_declared = cd.is_cpp_class() ? 1 : 0;
        cd.for_each_own_field_id([&](uint64_t id) {
            auto it = field_slots_.find(id);
            if (it == field_slots_.end()) {
                it = field_slots_.emplace(id, static_cast<uint32_t>(slot_to_field_.size())).first;
                slot_to_field_.push_back(id);
                cpp_property_slots_.push_back(0);
            }
            // A binder .property() placeholder marks its slot; a script declaration
            // anywhere in the chain (walked base-first) shadows it
            cpp_property_slots_[it->second] = cpp_declared;
        });
    };
    walk(*this);
    has_cpp_property_slots_ = std::find(cpp_property_slots_.begin(), cpp_property_slots_.end(), 1) != cpp_property_slots_.end();
    rebuild_declared_slot_types();
    rebuild_slot_accessors();
    field_slots_current_.store(true, std::memory_order_release);
}

void class_definition::rebuild_slot_accessors() const {
    user_accessor_slots_.assign(slot_to_field_.size(), 0);
    has_user_accessor_slots_ = false;
    if (!engine_) { return; }
    const auto* symbols = detail::engine_access::get_symbolizer(*engine_);
    // a region's frozen symbolizer finds, never interns: an accessor name nothing interned names no method
    auto declared = [&](std::string_view a_prefix, uint64_t a_field) {
        const std::optional<uint64_t> id = symbols->find(std::string(a_prefix) + std::string(symbols->get_string(a_field)));
        return id && user_accessor(*id) != nullptr;
    };
    for (size_t slot = 0; slot < slot_to_field_.size(); ++slot) {
        user_accessor_slots_[slot] = (declared("_get_", slot_to_field_[slot]) ? k_user_getter : 0) | (declared("_set_", slot_to_field_[slot]) ? k_user_setter : 0) |
                                     (find_field_declaring_class(slot_to_field_[slot]) ? 0 : k_dropped_field);
        has_user_accessor_slots_ = has_user_accessor_slots_ || user_accessor_slots_[slot] != 0;
    }
}

[[nodiscard]] bool class_definition::add_parent(std::shared_ptr<class_definition> parent) {
    if (!parent) return true;

    for (const auto& existing : parent_classes_) {
        if (existing.get() == parent.get()) {
            return true;
        }
    }

    parent_classes_.push_back(parent);
    field_defaults_cache_valid_ = false; ++defaults_version_;
    field_slots_current_ = false;

    if (has_diamond_inheritance()) {
        parent_classes_.pop_back();
        return false;
    }

    parent->add_derived_class(shared_from_this());
    if (parent->has_property_getters()) {
        has_property_getters_ = true;
    }
    refresh_access_chain_flag();
    bump_field_shape_epoch();
    bump_method_epoch();   // resolution chain changed

    return true;
}

void class_definition::intern_name() const {
    assert(memo_fill_outside_region() && "interned_name filled inside a parallel region: the barrier primes it (prime_region_memos)");
    const auto [id, view] = detail::engine_access::get_symbolizer(*engine_)->intern_with_view(name_);
    interned_name_id_ = id;
    interned_name_ = view;
}

void class_definition::rename(const std::string& name, uint64_t type_id) {
    name_ = name;
    type_id_ = type_id;
}

bool class_definition::has_live_instances() const {
    for (const class_instance* i = registry_head_; i; i = i->registry_next_) {
        if (!i->weak_from_this().expired()) { return true; }
    }
    return false;
}

// an overloaded name's lane: the one overload whose parameters the arguments match exactly, else the ordinary call
static bool dispatch_native_overloads(const void* state, void* self, const script_value& receiver, script_value* args, size_t argc,
                                      script_value& out) {
    const auto& overloads = *static_cast<const class_definition::native_overload_set*>(state);
    const class_definition::native_overload* pick = nullptr;
    for (const auto& overload : overloads) {
        if (overload.exact(args, argc)) {
            if (pick) { return false; }
            pick = &overload;
        }
    }
    return pick && pick->lane(pick->state.get(), self, receiver, args, argc, out);
}

bool class_definition::script_declares_user_accessor(uint64_t id) const {
    if (!is_script_class()) { return false; }
    const script_value* found = user_accessor(id);
    if (!found) { return false; }
    auto cpp_base = find_cpp_base_class();
    return !(cpp_base && cpp_base->user_accessor(id) == found);
}

void class_definition::add_native_method(uint64_t id, native_method fn) {
    native_entry& e = native_methods_[id];
    e.plain = fn;
    e.lane = nullptr;
    e.state.reset();
    restamp_native_methods();
}

void class_definition::add_native_lane(uint64_t id, native_lane fn, std::shared_ptr<const void> state, native_exact exact) {
    restamp_native_methods();
    if (native_lane_names_.count(id)) { return; }
    auto [it, fresh] = native_methods_.try_emplace(id);
    if (!fresh && it->second.plain) { return; }
    auto& overloads = native_overload_sets_[id];
    if (!overloads) { overloads = std::make_shared<native_overload_set>(); }
    overloads->push_back(native_overload{ fn, state, exact });
    if (overloads->size() == 1) {
        it->second.lane = fn;
        it->second.state = std::move(state);
        return;
    }
    if (std::any_of(overloads->begin(), overloads->end(), [](const native_overload& o) { return o.exact == nullptr; })) {
        withdraw_native_lane(id);
        return;
    }
    it->second.lane = &dispatch_native_overloads;
    it->second.state = overloads;
}

void class_definition::withdraw_native_lane(uint64_t id) {
    restamp_native_methods();
    native_lane_names_.insert(id);
    native_overload_sets_.erase(id);
    auto it = native_methods_.find(id);
    if (it != native_methods_.end() && !it->second.plain) { native_methods_.erase(it); }
}

void class_definition::set_copy_function(copy_function copier, bool runs_host_code) {
    copy_function_ = std::move(copier);
    unguarded_host_copy_ = copy_function_ && runs_host_code;
    bump_method_epoch();   // nocopy verdicts of script classes over this base re-evaluate
}

void class_definition::construction_mark(parallel_mark mark) {
    construction_mark_ = mark;
    guard_copies();
}

const class_definition* class_definition::refused_level() const {
    if (construction_mark_ != parallel_mark::parallel) { return this; }
    for (const auto& parent : parent_classes_) {
        if (const class_definition* found = parent ? parent->refused_level() : nullptr) { return found; }
    }
    return nullptr;
}

std::string class_definition::construction_refusal(std::string_view what) const {
    const class_definition* const refused = refused_level();
    const std::string why = " a constructor " + detail::parallel_mark_refusal(refused->construction_mark_, what);
    return refused == this ? "C++ class '" + name_ + "' has" + why : "class '" + name_ + "' has a C++ base '" + refused->name_ + "' with" + why;
}

void class_definition::guard_copies() {
    if (!refused_level()) { return; }
    if (std::exchange(unguarded_host_copy_, false)) {
        copy_function_ = [this, copy = std::move(copy_function_)](const void* source) {
            if (engine_ && detail::engine_access::parallel_region_active(*engine_) && refused_level()) [[unlikely]] { throw runtime_error(construction_refusal("copied")); }
            return copy(source);
        };
    }
    for (const auto& derived : derived_classes()) { derived->guard_copies(); }
}

} // namespace jai
