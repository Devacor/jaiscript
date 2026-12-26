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
    if (auto named = tables_.by_name.find(entry.name); named != tables_.by_name.end() && named->second->type != ti) {
        if (a_implicit) {
            std::fprintf(stderr, "[jai::serialization] implicit registration of '%s' skipped: the name already belongs to a different type. Register one of them with an explicit jai::registrar name.\n", entry.name.c_str());
            return;
        }
        // An explicit registration owns its name outright; the displaced type would
        // otherwise resolve to the wrong factory on load, so evict it entirely (its
        // next save fails loudly instead of corrupting data).
        std::fprintf(stderr, "[jai::serialization] explicit registration of '%s' evicts a previous%s registration of the same name for a different type.\n", entry.name.c_str(), named->second->implicit ? " implicit" : " explicit");
        const std::type_index victim = named->second->type;
        tables_.by_name.erase(named);
        tables_.by_rtti.erase(victim);
        replaced_.push_back(entries_.extract(victim));
        existing = entries_.find(ti);
    }
    if (existing != entries_.end()) {
        if (existing->second.name == entry.name) {
            existing->second = std::move(entry);
            return;
        }
        tables_.by_name.erase(existing->second.name);
        replaced_.push_back(entries_.extract(existing));
    }
    const type_entry& stored = entries_.emplace(ti, std::move(entry)).first->second;
    tables_.by_rtti[ti] = &stored;
    tables_.by_name[stored.name] = &stored;
    published_.let_go();
}

void polymorphic_registry::register_binding_entry(std::type_index ti, type_entry entry) {
    if (const tables* known = published_.current(); known && known->by_rtti.contains(ti)) { return; }
    std::lock_guard guard(mutex_);
    entry.type = ti;
    entry.implicit = true;
    entry.named_by_binding = true;
    if (const auto [stored, inserted] = entries_.try_emplace(ti, std::move(entry)); inserted) {
        tables_.by_rtti[ti] = &stored->second;
        published_.let_go();
    }
}

auto polymorphic_registry::find(std::type_index ti) const -> const type_entry* {
    const auto& by_rtti = read().by_rtti;
    auto it = by_rtti.find(ti);
    return it != by_rtti.end() ? it->second : nullptr;
}

auto polymorphic_registry::find(const std::string& name) const -> const type_entry* {
    const auto& by_name = read().by_name;
    auto it = by_name.find(name);
    return it != by_name.end() ? it->second : nullptr;
}

std::string polymorphic_registry::name_of_key(std::string_view a_key) const {
    std::string result;
    for (const auto& [name, entry] : read().by_name) {
        if (detail::type_name_key(name) == a_key && (result.empty() || name < result)) { result = name; }
    }
    return result;
}

bool polymorphic_registry::tables::has_edge(std::type_index derived, std::type_index base) const {
    const auto it = base_edges.find(derived);
    return it != base_edges.end() && std::ranges::any_of(it->second, [&](const base_edge& edge) { return edge.base == base; });
}

void polymorphic_registry::add_base_edge(std::type_index derived, std::type_index base, void* (*adjust)(void*)) {
    if (const tables* known = published_.current(); known && known->has_edge(derived, base)) { return; }
    std::lock_guard guard(mutex_);
    if (tables_.has_edge(derived, base)) { return; }
    tables_.base_edges[derived].push_back(base_edge{ base, adjust });
    published_.let_go();
}

void* polymorphic_registry::adjust_to_base(std::type_index from, std::type_index to, void* p) const {
    if (p == nullptr || from == to) { return p; }
    const auto& base_edges = read().base_edges;
    auto it = base_edges.find(from);
    if (it == base_edges.end()) { return p; }
    for (const auto& e : it->second) { if (e.base == to) { return e.adjust(p); } }
    std::unordered_set<std::type_index> visited{ from };
    std::vector<std::pair<std::type_index, void*>> stack;
    for (const auto& e : it->second) {
        if (visited.insert(e.base).second) { stack.push_back({ e.base, e.adjust(p) }); }
    }
    while (!stack.empty()) {
        auto [cur, curp] = stack.back();
        stack.pop_back();
        auto cit = base_edges.find(cur);
        if (cit == base_edges.end()) { continue; }
        for (const auto& e : cit->second) {
            void* next = e.adjust(curp);
            if (e.base == to) { return next; }
            if (visited.insert(e.base).second) { stack.push_back({ e.base, next }); }
        }
    }
    return p;
}

bool polymorphic_registry::is_assignable(std::type_index from, std::type_index to) const {
    if (from == to || to == std::type_index(typeid(void))) { return true; }
    const auto& base_edges = read().base_edges;
    auto it = base_edges.find(from);
    if (it == base_edges.end()) { return false; }
    std::unordered_set<std::type_index> visited{ from };
    std::vector<std::type_index> stack;
    for (const auto& e : it->second) {
        if (e.base == to) { return true; }
        if (visited.insert(e.base).second) { stack.push_back(e.base); }
    }
    while (!stack.empty()) {
        auto cur = stack.back();
        stack.pop_back();
        auto cit = base_edges.find(cur);
        if (cit == base_edges.end()) { continue; }
        for (const auto& e : cit->second) {
            if (e.base == to) { return true; }
            if (visited.insert(e.base).second) { stack.push_back(e.base); }
        }
    }
    return false;
}

} // namespace jai::serialization
