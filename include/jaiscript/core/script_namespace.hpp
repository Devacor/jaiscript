#pragma once

#ifndef __JAISCRIPT_CORE_SCRIPT_NAMESPACE_HPP__
#define __JAISCRIPT_CORE_SCRIPT_NAMESPACE_HPP__

#include <jaiscript/core/value.hpp>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai {

class function_decl;
class class_definition;
class environment;

// A host entry's static signature for the checker: the arity range and
// the kind each argument must have (jai_string_type = text, a string or a utf8_string; jai_null_type = anything); the
// entry still checks its arguments at run time. result_follows_first: the result has the first argument's type.
// jai_float_type is a number (an int or a float); a jai_object_type result names its class in result_class. nodiscard: an
// expression statement that drops the result fails the load; in_place_twin: the entry copies what the same-named method
// changes in place (string::to_upper and s.to_upper()), which the load error names.
struct host_entry_signature {
    uint8_t min_args = 0;
    uint8_t max_args = 0;
    std::vector<script_value_type> params;
    script_value_type result = script_value_type::jai_null_type;
    bool result_follows_first = false;
    std::string result_class;
    bool nodiscard = false;
    bool in_place_twin = false;
};

// A namespace's host entries (variable_name_id -> value): read anywhere, written only through engine_access::set_namespace_entry, which
// assigns in place (a reserved namespace's entry stays the cell its sites read) and refills the environments the namespace's code, and its
// nested namespaces' code, reads them in (detail/namespace_function.hpp)
class namespace_entries {
public:
    using map_type = std::unordered_map<uint64_t, script_value>;
    using const_iterator = map_type::const_iterator;
    const_iterator find(uint64_t id) const { return map_.find(id); }
    size_t count(uint64_t id) const { return map_.count(id); }
    const_iterator begin() const { return map_.begin(); }
    const_iterator end() const { return map_.end(); }
    bool empty() const { return map_.empty(); }
    size_t size() const { return map_.size(); }
private:
    friend class engine;
    map_type map_;
};

// Flat script namespace registry entry ("a::b::c" is one namespace name, no nesting).
// Engine-owned (see engine::script_namespaces()) so namespaces survive across backends.
struct script_namespace_data {
    std::unordered_map<uint64_t, std::vector<std::shared_ptr<function_decl>>> functions;  // function_name_id -> overloads
    namespace_entries variables;                                                           // variable_name_id -> value
    std::unordered_map<uint64_t, std::shared_ptr<class_definition>> classes;              // class_name_id -> definition
    std::unordered_set<uint64_t> enums;   // enum_name_id: the type is ns::Name, and the scope's const cell of the bare name holds its value table
    std::shared_ptr<environment> scope;   // the cells of the script-declared variables and functions, parented on the enclosing namespace's scope, else the global environment (detail/namespace_scope.hpp)
    uint64_t enclosing = 0;   // the namespace "a" for "a::b" once the scope exists; 0 for one at program scope
    struct unit_view { std::uint64_t seq = 0; std::shared_ptr<environment> env; bool opened = false; };
    std::unordered_map<unsigned int, unit_view> views;   // by unit id: the environment the code its latest run declares here stands in (detail/namespace_scope.hpp namespace_view)
    std::unordered_map<uint64_t, host_entry_signature> signatures;   // variable_name_id -> a host entry's signature
};

// Engine-owned namespaces: reflect:: answers and jai:: capabilities cannot be
// supplied by script declarations. math:: stays deliberately OPEN. Flat namespace
// names make "jai::sub" its own name, so reserve both root-qualified prefixes too.
inline bool is_reserved_namespace_name(std::string_view name) {
    return name == "reflect" || name.starts_with("reflect::") ||
        name == "jai" || name.starts_with("jai::");
}

inline error_propagator reserved_namespace_error(uint64_t name_id) {
    return error_propagator{make_error_code(runtime_error_code::type_mismatch),
        "Namespace '{0}' is reserved for the engine (C++-registered only)", name_id};
}

} // namespace jai

#endif // __JAISCRIPT_CORE_SCRIPT_NAMESPACE_HPP__
