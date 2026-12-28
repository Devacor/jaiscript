#include <jaiscript/serialization/polymorphic.hpp>
#include <jaiscript/detail/type_name_key.hpp>
#include <algorithm>

namespace jai::serialization {

polymorphic_registry& polymorphic_registry::instance() {
    static polymorphic_registry reg;
    return reg;
}

void polymorphic_registry::register_entry(std::type_index ti, type_entry entry, bool a_implicit) {
    std::lock_guard guard(mutex_);
    entry.type = ti;
    entry.implicit = a_implicit;
    auto existing = entries_.find(ti);
    if (existing != entries_.end() && a_implicit) {
        return;
    }
    if (const type_entry* named = by_name_.find(entry.name); named && named->type != ti) {
        if (a_implicit) {
            std::fprintf(stderr, "[jai::serialization] implicit registration of '%s' skipped: the name already belongs to a different type. Register one of them with an explicit jai::registrar name.\n", entry.name.c_str());
            return;
        }
        // An explicit registration owns its name outright; the displaced type would
        // otherwise resolve to the wrong factory on load, so evict it entirely (its
        // next save fails loudly instead of corrupting data).
        std::fprintf(stderr, "[jai::serialization] explicit registration of '%s' evicts a previous%s registration of the same name for a different type.\n", entry.name.c_str(), named->implicit ? " implicit" : " explicit");
        const std::type_index victim = named->type;
        by_name_.erase(entry.name);
        by_rtti_.erase(victim);
        replaced_.push_back(entries_.extract(victim));
        existing = entries_.find(ti);
    }
    if (existing != entries_.end()) {
        if (existing->second.name == entry.name) {
            existing->second = std::move(entry);
            return;
        }
        by_name_.erase(existing->second.name);
        replaced_.push_back(entries_.extract(existing));
    }
    const type_entry& stored = entries_.emplace(ti, std::move(entry)).first->second;
    by_rtti_.set(ti, &stored);
    by_name_.set(stored.name, &stored);
}

void polymorphic_registry::register_binding_entry(std::type_index ti, type_entry entry) {
    if (by_rtti_.find(ti)) { return; }
    std::lock_guard guard(mutex_);
    entry.type = ti;
    entry.implicit = true;
    entry.named_by_binding = true;
    if (const auto [stored, inserted] = entries_.try_emplace(ti, std::move(entry)); inserted) { by_rtti_.set(ti, &stored->second); }
}

auto polymorphic_registry::find(std::type_index ti) const -> const type_entry* {
    return by_rtti_.find(ti);
}

auto polymorphic_registry::find(const std::string& name) const -> const type_entry* {
    return by_name_.find(name);
}

std::string polymorphic_registry::name_of_key(std::string_view a_key) const {
    std::string result;
    by_name_.for_each([&](const std::string& name, const type_entry&) {
        if (detail::type_name_key(name) == a_key && (result.empty() || name < result)) { result = name; }
    });
    return result;
}

bool polymorphic_registry::has_edge(std::type_index derived, std::type_index base) const {
    for (const base_edge* e = base_edges_.find(derived); e; e = e->next) { if (e->base == base) { return true; } }
    return false;
}

void polymorphic_registry::add_base_edge(std::type_index derived, std::type_index base, void* (*adjust)(void*)) {
    if (has_edge(derived, base)) { return; }
    std::lock_guard guard(mutex_);
    if (has_edge(derived, base)) { return; }
    base_edge* added = edges_.emplace_back(new base_edge{ base, adjust }).get();
    base_edge* last = base_edges_.find(derived);
    if (!last) { return base_edges_.set(derived, added); }
    while (last->next) { last = last->next; }
    last->next = added;
}

void* polymorphic_registry::adjust_to_base(std::type_index from, std::type_index to, void* p) const {
    if (p == nullptr || from == to) { return p; }
    const base_edge* first = base_edges_.find(from);
    if (!first) { return p; }
    for (const base_edge* e = first; e; e = e->next) { if (e->base == to) { return e->adjust(p); } }
    std::unordered_set<std::type_index> visited{ from };
    std::vector<std::pair<std::type_index, void*>> stack;
    for (const base_edge* e = first; e; e = e->next) {
        if (visited.insert(e->base).second) { stack.push_back({ e->base, e->adjust(p) }); }
    }
    while (!stack.empty()) {
        auto [cur, curp] = stack.back();
        stack.pop_back();
        for (const base_edge* e = base_edges_.find(cur); e; e = e->next) {
            void* next = e->adjust(curp);
            if (e->base == to) { return next; }
            if (visited.insert(e->base).second) { stack.push_back({ e->base, next }); }
        }
    }
    return p;
}

bool polymorphic_registry::is_assignable(std::type_index from, std::type_index to) const {
    if (from == to || to == std::type_index(typeid(void))) { return true; }
    std::unordered_set<std::type_index> visited{ from };
    std::vector<std::type_index> stack;
    for (const base_edge* e = base_edges_.find(from); e; e = e->next) {
        if (e->base == to) { return true; }
        if (visited.insert(e->base).second) { stack.push_back(e->base); }
    }
    while (!stack.empty()) {
        auto cur = stack.back();
        stack.pop_back();
        for (const base_edge* e = base_edges_.find(cur); e; e = e->next) {
            if (e->base == to) { return true; }
            if (visited.insert(e->base).second) { stack.push_back(e->base); }
        }
    }
    return false;
}

} // namespace jai::serialization
