#pragma once

#include <jaiscript/core/value.hpp>
#include <memory>
#include <unordered_map>
#include <vector>

namespace jai::detail {

struct object_borrows;

// What an object borrow names (shared objects): the shared instance a worker reached through a host
// call, and the worker's own view of its C++ object (null when it holds none). parallel_object_borrow mints one per instance; the
// worker's slot keeps it until the join swaps every escaped borrow for a handle.
struct alignas(8) object_borrow_record {
    const class_instance* source = nullptr;
    engine* eng = nullptr;
    object_borrows* lane = nullptr;
    script_value view{std::monostate{}, nullptr};
};

// A worker's borrows: one record per shared instance (records never move: borrows point at them), so every wrap of one object
// is one identity, as on the serial path. containers: the worker's one copy of each array or map it read out of them, by the program's; cells: the
// script classes whose values an array in that copy may hold as cells, however deep it lies: no borrow answers for them
struct object_borrows {
    std::vector<std::unique_ptr<object_borrow_record>> records;
    std::unordered_map<const class_instance*, const object_borrow_record*> by_source;
    std::unordered_map<const void*, script_value> containers;
    std::unordered_multimap<const void*, const class_definition*> cells;
    void clear() noexcept { cells.clear(); containers.clear(); by_source.clear(); records.clear(); }
};

// The borrow a worker reads `source` through, its handle tag `tag`. Raises when the instance is an element of the region (another
// worker's own object)
script_value parallel_object_borrow(const class_instance& source, type_info_ptr tag, engine& eng);
// An object a shared object holds, as a worker reads it: a class instance as its own borrow, a bound C++ object as a holder of the
// worker's own over the same object
script_value parallel_shared_object(const script_value::object_holder* holder, const type_info_ptr& tag, engine& eng);
// Whether the running region's lanes write an array, or put copies of keys into a map: a copy of it out of a shared object raises shared_read_refused
bool parallel_lanes_write(engine& eng, const void* container) noexcept;
// A read of a shared object that reaches what one lane alone may touch: its text is the program's error, whatever read it
struct shared_read_refused final : runtime_error {
    explicit shared_read_refused(const char* a_literal) : runtime_error(a_literal), literal(a_literal) {}
    const char* literal;   // outlives the exception, as a checked_result's text must
};
// A worker's copy of an object borrow (clone, a by-value store): the borrow again for a shared_ptr handle, else a new instance of
// the source's class holding worker-local copies of its fields
script_value parallel_object_copy(const script_value& borrow, const object_borrow_record& record);
// The value a by-value use reads (==, a conversion, a condition, its text): an object borrow, a handle's too, as the worker's own inert copy
// of the shared object, so its class's conversions run on the copy through their pins; any other value as itself
script_value parallel_by_value(const script_value& value);
// The program's array a worker's copy or own node stands for (script_array::worker_copy)
const script_array& program_array(const script_array& copy) noexcept;
// The class of a bare C++ holder (a C++ call's T& or const T& result, a member property read by reference, a copy of one), which a
// worker's walls judge it by as they judge an instance's; null for any other value
class_definition* parallel_bare_host_class(const script_value& value);

}
