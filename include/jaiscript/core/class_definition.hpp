#pragma once

#ifndef __JAISCRIPT_CORE_CLASS_DEFINITION_HPP__
#define __JAISCRIPT_CORE_CLASS_DEFINITION_HPP__

// engine.hpp ends with bodies that need class_definition complete: entered from here, they wait for the end of this file
#ifndef __JAISCRIPT_CORE_ENGINE_HPP__
#define JAISCRIPT_ENGINE_BODIES_AFTER_CLASS_DEFINITION
#endif
#include "engine.hpp"
#include "native_cast.hpp"
#include "script_extensible.hpp"
#include <map>
#include <set>
#include <unordered_set>
#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <atomic>

namespace jai {
    namespace sandbox_detail { struct sandbox_frame; }

namespace detail {
void note_class_layout_change(engine* eng) noexcept;   // engine::bump_layout_generation for a class's engine (defined in engine.cpp)
[[noreturn]] void throw_undeclared_field(engine* eng, uint64_t id, std::string_view class_name);   // a store of a field the class does not declare
struct fault_injection;
struct host_member_lane;
struct slot_site;

// An atomic member a memberwise copy of its owner carries: a class definition is copied by a redefinition's undo alone, on the
// engine's thread between parallel regions
template <class T>
struct copied_atomic : std::atomic<T> {
    using std::atomic<T>::atomic;
    using std::atomic<T>::operator=;
    copied_atomic(const copied_atomic& other) noexcept : std::atomic<T>(other.load(std::memory_order_relaxed)) {}
    copied_atomic& operator=(const copied_atomic& other) noexcept {
        this->store(other.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }
};
// A flag held only while its owner builds something: a copy starts clear and an assignment leaves the target's own state
struct uncopied_atomic_flag : std::atomic_flag {
    uncopied_atomic_flag() noexcept = default;
    uncopied_atomic_flag(const uncopied_atomic_flag&) noexcept : std::atomic_flag() {}
    uncopied_atomic_flag& operator=(const uncopied_atomic_flag&) noexcept { return *this; }
};
}

class function_decl;
class call_expr;
class environment;
class class_definition;
class class_instance;

namespace detail {
    // A copy of `source` built by the user copy constructor `level` declares (its class or a base), as C++ copy-constructs:
    // the constructor builds `level`'s object from the source, the copy takes the source's class and the levels below
    // `level` copy their fields. An inert instance (it never runs a destructor) stands for a copy whose constructor raised
    strong_ptr<class_instance> copy_construct_instance(const class_instance& source, const class_definition* level);
    // `base`'s implicit copy constructor on an object under construction: what `base` and its own bases declare is a copy of the source's
    void copy_construct_base(class_instance& instance, const class_definition& base, const script_value& source);
    [[noreturn]] void raise_nocopy_copied(std::string_view class_name);
    // The copy constructor `level` itself declares (T(const T&) or T(T&), any further parameter with a default), null when it declares none
    std::shared_ptr<function_decl> declared_copy_constructor(const class_definition& level);
    // A copy of the value can be observed: an instance, element or entry whose class runs a destructor or a user copy
    // constructor (value_tree_copies_observably), so no copy of it is skipped unless C++ skips it
    bool value_copies_observably(const script_value& v);
    // A move of the value runs a user copy constructor: an instance whose class, or a by-value field's, declares one (C++ then
    // has no move constructor); a container moves its storage
    bool move_runs_copy_constructor(const script_value& v);
    // A copy of the value runs a user copy constructor: an instance whose class declares one, or that holds such an instance by value, or
    // a container holding one (asked of the value, never of what its types could hold); a copy made ahead of the binding or a literal's
    // build would run it before every operand was evaluated
    bool copy_runs_copy_constructor(const script_value& v);
    // The value holds an object of a class by value, itself or anywhere in its elements and entries: else no copy of it can be told from it
    bool value_holds_objects(const script_value& v);
    // Letting go of the value (of every value a type holds; of a closure's captures) can run a script destructor, told by class and by
    // declared type (class_definition::end_runs_destructor), never by a walk of what it holds: an untyped content may hold anything
    bool end_runs_destructor(const script_value& v, engine& eng, bool captured = false);
    bool type_end_runs_destructor(const type_info* t, engine& eng);
    // A store that copies, assigns into or lets go of the value can run script (class_definition::store_runs_script), told the same way
    bool store_runs_script(const script_value& v, engine& eng);
    bool function_end_runs_destructor(const script_function& function, engine& eng, bool captured = false);
    // The call yields a class instance by value (a construction, or the checker's resolved callee declared to return a class):
    // a member read off its result is C++'s xvalue
    bool call_returns_class_value(const call_expr& call, engine& eng);
    struct release_action;
    // An instance a running parallel region made stands in its chunk's list (region_births) and in no class's registry: it leaves the list
    template <typename Made> struct region_links { Made*& list; Made*& place; };
    region_links<class_instance> region_links_of(class_instance& made) noexcept;
    void leave_region_births(class_instance& instance) noexcept;
    // The allocation's deleter for a class whose chain declares a destructor: the chain runs, then the instance dies
    // (natively, or as a release-stack frame past the native depth)
    struct instance_deleter {
        std::shared_ptr<class_definition> def;
        void operator()(class_instance* ptr) const noexcept;
    };
    // The object block: a destructor class's pin on its definition and its birth among its engine's
    // destructor instances, the instance's strong_ptr control block and instance (an object value's holder itself), then the
    // cells. The strong family's last weak reference frees the block through one of four deallocators, and which one it is says
    // whether the pin and the birth are there and whether the block is its engine's pool's.
    // An instance's block from the asking thread's pool of freed blocks, by size (block_pool_set, value.cpp: the free lists are the
    // owner thread's, a block released on another thread is freed there and counted, and a pool its engine left frees itself once
    // drained). pooled says which release the block takes; a pooled block starts one word past the heap's alignment, which is the
    // alignment the block's parts ask for
    std::byte* instance_block_acquire(engine* eng, size_t bytes, bool& pooled);
    void instance_block_free(void* memory) noexcept;
    // The bytes an instance's pooled block takes of the heap, 0 for a plain block (the tests hold the layouts to their sizes with it)
    size_t instance_pooled_block_bytes(const class_instance* instance) noexcept;
    // What an engine's block pools hold, by pool: blocks parked on a free list, and releases made off the owner thread (the tests ask
    // whether a release came back to its engine)
    enum class engine_pool : size_t { references, host_holders, vec_nodes, arrays, maps, strings, instances, count };
    // The block pools one thread mints from (value.cpp owns their types): an engine's, for its home thread, and one set for each worker
    // of its parallel regions. A kind's pool is made at its first mint; the set's end leaves it to the values still out
    class block_pool_set {
    public:
        struct slot {
            void* pool = nullptr;
            void (*teardown)(void*) = nullptr;
        };
        block_pool_set() = default;
        block_pool_set(const block_pool_set&) = delete;
        block_pool_set& operator=(const block_pool_set&) = delete;
        ~block_pool_set() {
            for (slot& held : slots_) { if (held.pool) { held.teardown(held.pool); } }
        }
        slot& operator[](engine_pool which) noexcept { return slots_[static_cast<size_t>(which)]; }
    private:
        slot slots_[static_cast<size_t>(engine_pool::count)];
    };
    struct engine_pool_counts {
        size_t parked[static_cast<size_t>(engine_pool::count)] = {};
        size_t foreign[static_cast<size_t>(engine_pool::count)] = {};
    };
    engine_pool_counts engine_pool_census(engine& eng) noexcept;

    struct object_block {
        static constexpr size_t pin_bytes = sizeof(std::shared_ptr<class_definition>) + sizeof(uint64_t);
        inline static void release(control_block_base* cb) noexcept;
        inline static void release_pinned(control_block_base* cb) noexcept;
        inline static void release_pooled(control_block_base* cb) noexcept;
        inline static void release_pinned_pooled(control_block_base* cb) noexcept;
        // The memory of a block's control block, and in release which of the four frees the block: a plain one, and one whose pin (on
        // a_pinned) and birth stand made ahead of it. bytes: the control block and what follows it
        inline static std::byte* acquire(engine* eng, size_t bytes, void (*&release)(control_block_base*));
        inline static std::byte* acquire_pinned(engine* eng, size_t bytes, void (*&release)(control_block_base*), class_definition& a_pinned);
        inline static bool pinned(const control_block_base* cb) noexcept;
        inline static std::shared_ptr<class_definition>* definition_pin(control_block_base* cb) noexcept;
        // When the instance was made (engine::next_destructor_instance_birth): the engine's teardown destroys the survivors in
        // the reverse of it. Null for an allocation without the pin; 0 until a parallel region's join registers its instance
        inline static uint64_t* birth(control_block_base* cb) noexcept;
    };
}

namespace detail {
    // Typed-slot conversion table (defined below class_definition): the ONE table for every
    // declared-type slot; the field store and the C++ set_field API enter through these.
    inline checked_result<script_value> field_store_convert(const script_value& value, const type_info_ptr& declared, engine* eng,
                                                            uint64_t field_id = 0, const class_definition* owner = nullptr,
                                                            bool is_static = false, bool* script_threw = nullptr,
                                                            script_value* consumable = nullptr);
    inline std::optional<script_value> field_store_convert_no_script(const script_value& value, const type_info_ptr& declared, engine* eng);
    // Overload-miss text, defined below with the slot texts
    inline error_propagator overload_miss(std::error_code ec, uint64_t name_id, const script_value* args, size_t argc,
                                          engine* eng, bool constructor = false);
}

enum class access_level {
    public_access,
    private_access,
    protected_access
};

enum class delegation_type {
    none,
    same_class,
    base_class
};

class class_definition;

// aligned to 8 everywhere, so its control block sits one fixed distance before it (detail::k_instance_cb_offset); an object value
// points at it as its holder (script_value::object_holder at offset 0)
class alignas(8) class_instance : public script_value::object_holder {
public:
    // An instance in its own object block (detail::object_block), owned by strong_ptr; a destructor_owner arms the
    // instance's destructor chain and pins the definition until the instance dies
    inline static strong_ptr<class_instance> make(uint64_t type_id, engine* eng, uint32_t slots = 0,
                                                  class_definition* destructor_owner = nullptr,
                                                  const std::pair<uint32_t, script_value>* seed = nullptr);
    inline static strong_ptr<class_instance> make(std::string_view class_name, engine* eng);
    // This instance's own handle (std::enable_shared_from_this's shared_from_this): empty while it dies
    strong_ptr<class_instance> strong_from_this() noexcept { return detail::strong_from_object(this); }
    weaker_ptr<class_instance> weak_from_this() noexcept { return detail::weak_from_object(this); }
    strong_ptr<class_instance> strong_from_this() const noexcept { return const_cast<class_instance*>(this)->strong_from_this(); }
    weaker_ptr<class_instance> weak_from_this() const noexcept { return const_cast<class_instance*>(this)->weak_from_this(); }
    inline class_instance(std::string_view class_name, engine* eng = nullptr);
    struct interned_name_t {};
    // a name already in the engine's interned table (a class definition's cached id): no lookup
    class_instance(interned_name_t, uint64_t type_id, engine* eng) : object_holder(k_instance, eng) { type_id_ = type_id; }
    inline static size_t trailing_bytes(uint32_t slots) noexcept;
    // An instance placed in its own raw allocation (a destructor class's, allocate_instance) dies through this; the
    // allocation goes with its control block (detail::block_head_allocator)
    inline static void free_allocation(class_instance* instance) noexcept;
    inline static void free_allocation(class_instance* instance, detail::control_block_base* cb) noexcept;
private:
    // An instance whose slots' cells, at the end of its own allocation, are still raw memory: its maker constructs every one before
    // anything else runs. A slot the class gains later takes a heap table and heap cells
    inline static class_instance* make_raw(uint64_t type_id, engine* eng, uint32_t slots, class_definition* destructor_owner);
    void adopt_raw_cells(uint32_t slots) noexcept { if (slots) { trailing_cells_ = true; flat_fields_.adopt_implicit(slots); } }
    // The raw cells constructed: the first ones copies of a_from's a_held values, up to one whose copy is more than its handle's; every
    // other one absent. How many are copies
    inline uint32_t construct_cells(const script_value* a_from = nullptr, size_t a_held = 0);
public:
    inline ~class_instance();

    // Enforcing write (C++ API surface): converts to the field's declared type like '='
    // on locals, throws runtime_error on an impossible conversion. Null passes through
    // (typed-null placeholders: create_instance defaults, uninitialized fields).
    // Defined out-of-line (needs class_definition + the conversion kernel).
    inline void set_field(uint64_t id, const script_value& value);
    // A field initializer's value lands as the declaration `T f = e;` would: null included (an int field refuses it, a
    // bool field reads it false), and the refusal throws as set_field's does; a class field takes the handle's object it alone holds
    inline void set_initialized_field(uint64_t id, script_value&& value);

    inline void set_field_unchecked(uint64_t id, const script_value& value);
    // create_instance's plan landing: fresh instance, no references - one
    // cell copy per planned slot (materialize_field's slot arm without the hash)
    inline void seed_fields_from_plan(const std::vector<std::pair<uint32_t, script_value>>& plan, uint32_t slot_count, bool detach = false);
    bool seeded_from_plan() const { return seeded_from_plan_; }

    // Records this instance as its C++ object's script layer when its native object lands on a
    // script class deriving a bound C++ class: into the object's script_extensible slot
    // when its base registered one, else the engine's weak map. Called from set_native so
    // every path — binder-ctor super() in both backends, extend, archive load — registers
    // identically.
    inline void note_script_layer_owner(const script_value& value);

    // Script-write enforcement: declared-type fields convert like '=' on locals or error
    // with the locals-identical text; 'var' (any) fields pass through; undeclared ('auto')
    // fields infer from the current value's tag then enforce. Callers store the returned
    // value via set_field_unchecked. Defined out-of-line.
    inline checked_result<script_value> enforce_field_write(uint64_t id, script_value value) const;
    // A store into field id: a by-value class field holding an instance takes the source in place (the copy assignment or a
    // user operator=; the field keeps its object, which is the result); otherwise copy() makes the stored value and the
    // field's conversion runs (enforce_field_write). The source is the store's own operand, never a copy of it, so an lvalue
    // source runs no extra destructor
    // consumable: the store's own operand, which a converting constructor may take as its parameter
    inline std::optional<checked_result<void>> assign_field_in_place(uint64_t id, const script_value& source, script_value* consumable = nullptr) const;
    template <class Copy> checked_result<script_value> field_store(uint64_t id, const script_value& source, Copy&& copy, script_value* consumable = nullptr) const;
    // field_store for a field whose slot the caller holds (a site cache under the class's epoch): the same steps by the slot, no lookup
    // of the id; id names the field only in a conversion's error text
    template <class Copy> checked_result<script_value> field_store_at(uint32_t slot, uint64_t id, const script_value& source, Copy&& copy,
                                                                      script_value* consumable = nullptr) const;

    inline const script_value& get_field(uint64_t id, bool throw_if_missing = true) const;
    inline script_value& get_field(uint64_t id, bool throw_if_missing = true);

    inline bool has_field(uint64_t id) const;
    // The slot of a plain field of this instance's class (class_definition::slot_is_plain_field): a member read or store of
    // it is the slot. k_no_field_slot for an accessor's name, a C++ property or no declared field
    inline uint32_t plain_field_slot(uint64_t id, uint8_t a_accessors) const;

    inline bool has_field_value(uint64_t id) const;

    engine* get_engine() const { return owner_; }

    // Set while a script constructor has not completed. A throw out of it destroys only the levels whose constructors
    // completed (C++ [except.ctor]): the first `constructed_levels()` of its class's construction_order()
    void construction_pending(bool pending) { construction_pending_ = pending; }
    bool construction_pending() const { return construction_pending_; }
    static constexpr uint16_t k_nothing_constructed = UINT16_MAX;
    void constructed_levels(uint16_t levels) { constructed_levels_ = levels; }
    uint16_t constructed_levels() const { return constructed_levels_; }
    // A pending instance whose destruction runs some level's body: its class; null when no level completed
    const class_definition* constructed_level() const;
    bool level_constructed(const class_definition* level) const;

    // A retired layer (engine::script_layer_detach, or a move to another engine) keeps
    // owning its object so old handles never dangle, but every C++ extraction through it
    // throws instead of reaching an object another layer now speaks for.
    void retire_script_layer() { script_layer_retired_ = true; }
    bool script_layer_retired() const { return script_layer_retired_; }
    // Live field references pinned on this instance (make_field_reference / ~reference_holder).
    // Zero = no reference can alias a field: a parallel fork may treat the instance and its
    // value-semantic subtree as exclusive without the per-node use_count walk.
    uint32_t live_field_refs() const noexcept { return live_field_refs_; }
    void note_field_ref_minted() noexcept { ++live_field_refs_; }
    bool has_native_cpp() const noexcept { return extras_ && extras_->native.has_value(); }
    inline void note_field_ref_released() noexcept;
    [[noreturn]] inline void throw_retired_script_layer() const;

    // Field storage lookup WITHOUT lazy default insertion (field-reference resolution:
    // a reload-removed field must error, not silently resurrect as a default)
    script_value* find_field_value(uint64_t id);
    const script_value* find_field_value(uint64_t id) const;
    // A script field's own storage (what a save writes and a load restores); null for a C++ property's slot
    const script_value* find_script_field_value(uint64_t id) const;

    // Slot fast path (vm site ICs, tier-1 stage B): present-cell lookup by a
    // pre-resolved slot — no hash; absent (null cell / raw-invalid) returns null so
    // the caller falls back to the resolve ladder (chain defaults, errors).
    // One field's value taken out of its cell for a dying instance's member destruction; the cell stays, holding null
    inline script_value take_field_slot(uint32_t slot);

    // inlined at every site: the compiler's own choice was a call wherever the caller was large
    JAI_FORCEINLINE script_value* field_slot_value(uint32_t slot);
    // the fields' cells where they stand in one run, the object's own or its inline element's (null: a spelled table), and their count: slot i below
    // the count is cell i, raw-invalid while the field is absent
    JAI_FORCEINLINE const script_value* field_cells(uint32_t& count) const noexcept;

    // Slot store (write-side IC): set_field_unchecked's exact semantics through a
    // pre-resolved slot — writes through a held reference, materializes absent cells.
    inline void field_slot_write(uint32_t slot, script_value&& v);
    // field_slot_write of a copy of v, assigned into the cell without a temporary
    inline void field_slot_assign(uint32_t slot, const script_value& v);
    // The fields of source, an instance of this one's class (class_definition::assigns_members), assigned from slot 0 on, up to one whose
    // copy is a new object or whose old value's end can run code or destroy others: how many. A class value of its field's own class is
    // assigned in place the same way. Nothing ran, so the same assignment begun again leaves the same fields
    inline uint32_t assign_cells(const class_instance& source);

    std::string_view get_class_name() const { return type_name(); }

    // Hot-reload field migration; defined out-of-line (needs class_definition + the
    // conversion kernel for declared-type retypes).
    // fresh: the fields that took the reload's value for their initializer to fill: the ones the instance lacked and the ones of
    // a declared type whose value had no conversion
    inline void migrate_fields(const std::set<uint64_t>& old_field_ids,
                       const std::unordered_map<uint64_t, script_value>& new_field_defaults,
                       bool preseeded = false, std::vector<uint64_t>* fresh = nullptr);
    // A rejected redefinition's undo: every field in `held` takes its value back in its own cell and every other field goes
    inline void restore_fields(const std::vector<std::pair<uint64_t, script_value>>& held);
    // The second half of a migration: fields the new definition no longer declares go (after the class's migrate hook read them)
    inline void drop_fields_absent_from(const std::unordered_map<uint64_t, script_value>& new_field_defaults);

    inline script_value get_method(uint64_t id, bool throw_if_missing = true) const;

    inline void set_class_definition(const std::shared_ptr<class_definition>& class_def);
    inline void set_class_definition(class_definition* class_def);

    // Re-class this instance in place (extend's re-derive, an assignment of another class): every field cell moves to the
    // new definition's slot for its id - cells never relocate, so captured field addresses
    // survive exactly as under hot reload - and ids the new class does not declare go absent (their cells retire holding the
    // absent marker until the instance dies). Every handle to this instance sees the new class; a chain with a destructor arms it.
    inline void reclass(const std::shared_ptr<class_definition>& class_def);
    // Armed when the instance was minted (the allocation's deleter runs the chain of its class at death)
    void note_destructor_armed() noexcept { destructor_armed_ = true; }
    // nothing runs and nothing else ends with this object: no destructor, no C++ object, fields that are numbers
    bool ends_in_silence() const noexcept { return !destructor_armed_ && !late_destructor_ && !extras_ && flat_fields_.holds_scalars(); }
    bool destructor_armed() const noexcept { return destructor_armed_; }
    // A chain that came to declare a destructor after the mint (a re-class, a reload adding one or a base with one) runs it at death
    inline void arm_late_destructor(const class_definition& cls);

    // Field iteration, slot order (first build ≈ declaration order, base-first);
    // replaces get_fields()/get_fields_mutable() — flat
    // storage has no map to hand out. fn(uint64_t id, script_value& value).
    template <typename F> void for_each_field(F&& fn);
    template <typename F> void for_each_field(F&& fn) const;
    inline size_t field_value_count() const;

    JAI_FORCEINLINE class_definition* get_class_definition() const noexcept {
        return class_def_;
    }
    // C++ [class.cdtor]: the class whose constructor, field initializers or destructor body is running answers the
    // object's virtual calls, so construction and destruction point the instance at that level for the span
    enum class cdtor_phase : uint8_t { none, construction, destruction };
    inline void dispatch_as(class_definition* level, cdtor_phase phase);
    cdtor_phase dispatch_phase() const { return dispatch_phase_; }
    // The cells reordered from `from`'s slot layout into `to`'s; cells of fields `to` does not declare trail its slots in `from`'s
    // order, so the reverse call restores `from`'s layout. Cells never move, so references into them stay valid.
    inline void relayout_fields(const class_definition& from, const class_definition& to);

    bool is_script_class() const;
    bool is_cpp_class() const;

    inline std::shared_ptr<void> get_cpp_object() const;

	template<typename T>
	std::shared_ptr<T> get_cpp_object_as() const {
		if (script_layer_retired_) {
			throw_retired_script_layer();
		}
		auto holder = native_or_throw().get_object_holder();
		return holder ? std::static_pointer_cast<T>(detail::native_cast_or_throw(
			detail::checked_native_object(owner_, *holder, typeid(T)), owner_)) : nullptr;
	}

    inline bool has_cpp_object() const;

    // The C++ object's address (owning or not); null without one. A raw read - no handle copies - for member resolution.
    inline void* cpp_object_pointer() const;

    // One level of a deep copy (script_value::clone_level); past detail::k_inline_copy_depth its fields and then its end
    // (finish_deep_copy_level) are steps on the work list
    inline strong_ptr<class_instance> deep_copy_level(detail::deep_copy_work& work, unsigned depth) const;
    // This instance's C++ object becomes a copy of source's, which has one, and the one it had dies
    inline void copy_native(const class_instance& source);
    // The C++ object leaves this instance, which is its script layer no longer
    inline std::optional<script_value> take_native();
    // The end of an instance's copy, after its fields: its C++ object, then the copy joins its class's live instances
    inline void finish_deep_copy_level(class_instance& copy) const;
    // The copy every class takes: its members' copies and nothing else
    inline strong_ptr<class_instance> copy_members_level(detail::deep_copy_work& work, unsigned depth) const;
    // copy_members_level's fields from slot first on, each by its own clone
    inline void copy_members_from(class_instance& copy, size_t first, size_t slots, detail::deep_copy_work& work, unsigned depth) const;
    // deep_copy_level for a class whose copy takes care (class_definition::copy_care): a user copy constructor builds it, or
    // its value tree can hold a callable and the copy is watched. The outermost watched copy that met a closure or a
    // coroutine bound to an instance binds the copy's own to the copy (detail/copy_rebind.hpp)
    inline strong_ptr<class_instance> deep_copy_with_care(detail::deep_copy_work& work, unsigned depth, uint8_t care) const;
    // A parallel worker's own copy of an instance of a value class, each cell that counts something made by detach(source, cell).
    // No object of the program's: its class does not list it
    template<typename F> strong_ptr<class_instance> worker_copy(F&& detach) const;
    inline void end_watched_copy(class_instance& copy, detail::deep_copy_work& work) const;


    // The C++ object behind the instance (a bound class's instance, a script class over a bound base, an extended
    // object): never a field, so no script name reaches it; the bound members reach it through the class
    const script_value* native() const { return extras_ && extras_->native ? &*extras_->native : nullptr; }
    inline const script_value& native_or_throw() const;
    inline void set_native(const script_value& value);
    // A worker's view of a shared object's C++ object: the C++ object's script layer stays the shared instance
    inline void set_native_view(const script_value& value);
    // The parallel region whose chunk made this instance's C++ object (0: none): a non-const C++ method runs on a parallel
    // chunk only over an object that chunk made
    inline void region_tag(uint32_t tag);
    uint32_t region_tag() const { return extras_ ? extras_->region_tag : 0; }
    // A worker's copy of the program's instance stands in no list: its two words name that instance and itself. A view of an element in a worker's own
    // node or copy of an inline array names that node and one past itself: which element it is, the cells it views tell
    bool is_worker_copy() const noexcept { return reinterpret_cast<uintptr_t>(registry_next_) - reinterpret_cast<uintptr_t>(this) <= 1; }
    void stand_for(const void* a_program, bool a_element_of = false) noexcept {
        registry_prev_ = static_cast<class_instance*>(const_cast<void*>(a_program));
        registry_next_ = reinterpret_cast<class_instance*>(reinterpret_cast<uintptr_t>(this) + (a_element_of ? 1 : 0));
    }
    const class_instance* program_instance() const noexcept { return is_worker_copy() ? named_instance() : this; }
    inline bool native_lookup_enabled() const;

private:
    // The class name (the engine's interned text for the holder's type_id_, empty for an instance built without an engine)
    // and the engine are the holder's
    // Tier-1 flat fields: slot-indexed per class_definition's append-only registry.
    // unique_ptr pointees NEVER move (vector growth relocates the pointers only), so
    // cached field addresses — suspended coroutines' env chains, this-capturing
    // closures — survive resize AND hot-reload migration, matching the old map's
    // node-stability contract. null pointer OR raw-invalid pointee = ABSENT (raw
    // check, NOT is_invalid(): a reference field derefs).
    // One cell arena per instance: the instance allocation's trailing cells (allocate_instance), else a heap arena (in the
    // extras box) sized to the class's slot count when the definition attaches; slots the class gains afterwards (reload) get
    // heap cells. Either way a pointee never moves - reclass/migration move the POINTERS - so field_slot_value(slot) stays
    // valid until the instance dies or a reload/re-class re-seats its slots (the class pointer or the field-shape epoch
    // moves); the destructor destroys every cell before any member goes, so the arena outlives them.
    // An owning cell pointer in one word: bit 0 marks an arena cell (destroyed in place), clear a heap cell (deleted); bit 1 a cell
    // the instance does not own (an inline element's in its array's buffer), never destroyed by it
    class field_cell {
    public:
        field_cell() noexcept = default;
        field_cell(script_value* a_cell, bool a_heap) noexcept : bits(reinterpret_cast<uintptr_t>(a_cell) | (a_heap ? 0 : 1)) {}
        static field_cell unowned(script_value* a_cell) noexcept { field_cell result; result.bits = reinterpret_cast<uintptr_t>(a_cell) | k_unowned; return result; }
        bool is_unowned() const noexcept { return (bits & k_unowned) != 0; }
        // an unowned cell names another (it releases nothing: the cell it named was never its own)
        void repoint_unowned(script_value* a_cell) noexcept { assert(is_unowned()); bits = reinterpret_cast<uintptr_t>(a_cell) | k_unowned; }
        field_cell(field_cell&& a_other) noexcept : bits(a_other.bits) { a_other.bits = 0; }
        field_cell& operator=(field_cell&& a_other) noexcept {
            if (this != &a_other) {
                const uintptr_t replaced = bits;
                bits = a_other.bits;
                a_other.bits = 0;
                release_cell(replaced);
            }
            return *this;
        }
        field_cell(const field_cell&) = delete;
        field_cell& operator=(const field_cell&) = delete;
        ~field_cell() { release_cell(bits); }
        JAI_FORCEINLINE script_value* get() const noexcept { return reinterpret_cast<script_value*>(bits & ~uintptr_t{3}); }
        script_value& operator*() const noexcept { return *get(); }
        script_value* operator->() const noexcept { return get(); }
        explicit operator bool() const noexcept { return bits != 0; }
    private:
        static constexpr uintptr_t k_unowned = 2;
        static void release_cell(uintptr_t a_bits) noexcept {
            if (!a_bits || (a_bits & k_unowned)) { return; }
            script_value* cell = reinterpret_cast<script_value*>(a_bits & ~uintptr_t{1});
            if (a_bits & 1) { cell->~script_value(); } else { delete cell; }
        }
        uintptr_t bits = 0;
    };
    // The slot table in one word: the trailing cells' count, low bit set, while implicit (slot i sits a fixed distance past the
    // instance's end, which is this word's end), else a table (size, capacity, one cell pointer per slot): on the heap, or a view's,
    // embedded in the instance's own trailing cells (point_external). Aligned as a cell, so
    // the word's end is the instance's end on 32-bit hosts too, where the word alone would leave tail padding after it
    class alignas(alignof(script_value)) field_table {
    public:
        field_table() = default;
        field_table(const field_table&) = delete;
        field_table& operator=(const field_table&) = delete;
        ~field_table() { if (word_ > k_implicit) { end_table(); } }
        // The implicit table: slot i's cell is the i-th trailing cell, constructed (raw-invalid while
        // absent) for the instance's life; no word per slot until something re-seats a slot, which materializes the table over
        // the same cells
        void adopt_implicit(uint32_t slots) noexcept { word_ = (static_cast<uintptr_t>(slots) << 1) | k_implicit; }
        JAI_FORCEINLINE script_value* trailing() const noexcept { return reinterpret_cast<script_value*>(const_cast<field_table*>(this) + 1); }
        JAI_FORCEINLINE bool implicit() const noexcept { return (word_ & k_implicit) != 0; }
        // the slots' cells where they stand in one run, slot 0's first: the trailing ones, or the element's an embedded table names; else null
        const script_value* run() const noexcept { return implicit() ? trailing() : embedded() ? external_base() : nullptr; }
        // slot i's cell (null: none); an implicit slot's cell always exists, raw-invalid while the field is absent
        script_value* cell(size_t i) const noexcept { return implicit() ? trailing() + i : table()[i].get(); }
        // slot i's cell when the field is present in it as the table form reads presence (null pointer or raw-invalid pointee)
        script_value* present_cell(size_t i) const noexcept {
            script_value* c = cell(i);
            return c && c->raw_storage_index() != script_value::TYPEID_INVALID ? c : nullptr;
        }
        // present_cell(i) with the bound check, under one test of the form (size() and cell() each test it); forced: large callers called it
        JAI_FORCEINLINE script_value* present_at(size_t i) const noexcept {
            script_value* c;
            if (implicit()) {
                c = i < static_cast<size_t>(word_ >> 1) ? trailing() + i : nullptr;
            } else {
                c = word_ && i < header()->size ? header()->cells()[i].get() : nullptr;
            }
            return c && c->raw_storage_index() != script_value::TYPEID_INVALID ? c : nullptr;
        }
        void materialize() const {
            if (!implicit()) { return; }
            const uint32_t n = static_cast<uint32_t>(word_ >> 1);
            script_value* arena = trailing();
            heap_header* fresh = allocate(n);
            fresh->size = n;
            for (uint32_t i = 0; i < n; ++i) { new (&fresh->cells()[i]) field_cell(arena + i, false); }
            word_ = reinterpret_cast<uintptr_t>(fresh);
        }
        size_t size() const noexcept { return implicit() ? static_cast<size_t>(word_ >> 1) : (word_ ? header()->size : 0); }
        bool empty() const noexcept { return size() == 0; }
        // A view: every slot names the cell at a_base (unowned). An implicit table, whose trailing cells hold no value (each raw-invalid),
        // becomes the EMBEDDED table: the header and a word per slot laid in those trailing cells (they fit: a cell per slot), so a
        // view allocates nothing and every read takes the table path a spelled table takes. A table already spelled takes the cells
        // slot by slot
        void point_external(script_value* a_base, size_t a_count) noexcept {
            if (implicit()) {
                heap_header* laid = new (static_cast<void*>(trailing())) heap_header();
                laid->size = laid->cap = static_cast<uint32_t>(a_count);
                for (size_t i = 0; i < a_count; ++i) { new (&laid->cells()[i]) field_cell(field_cell::unowned(a_base + i)); }
                word_ = reinterpret_cast<uintptr_t>(laid);
                return;
            }
            field_cell* cells = table();
            for (size_t i = 0; i < a_count; ++i) { cells[i] = field_cell::unowned(a_base + i); }
        }
        // the table lies in the instance's own trailing cells (a view's), which hold no value while it does
        bool embedded() const noexcept { return word_ == reinterpret_cast<uintptr_t>(trailing()); }
        // a view already over an element's cells names another element's
        void repoint_external(script_value* a_base, size_t a_count) noexcept {
            field_cell* cells = table();
            for (size_t i = 0; i < a_count; ++i) { cells[i].repoint_unowned(a_base + i); }
        }
        // the element's first cell while the table names an inline element's cells, else null
        script_value* external_base() const noexcept {
            return !implicit() && word_ && header()->size && table()[0].is_unowned() ? table()[0].get() : nullptr;
        }
        field_cell& operator[](size_t i) { materialize(); return table()[i]; }
        const field_cell& operator[](size_t i) const { materialize(); return table()[i]; }
        field_cell* begin() { materialize(); return table(); }
        field_cell* end() { materialize(); return table() + size(); }
        const field_cell* begin() const { materialize(); return table(); }
        const field_cell* end() const { materialize(); return table() + size(); }
        void resize(size_t n) {
            materialize();
            const uint32_t held = static_cast<uint32_t>(size());
            if (n > (word_ ? header()->cap : 0)) { grow(n); }
            if (!word_) { return; }
            field_cell* cells = table();
            for (size_t i = held; i < n; ++i) { new (&cells[i]) field_cell(); }
            for (size_t i = held; i > n;) { cells[--i].~field_cell(); }
            header()->size = static_cast<uint32_t>(n);
        }
        void pop_back() noexcept {
            if (implicit()) {
                word_ -= uintptr_t{2};
                trailing()[word_ >> 1].~script_value();
                return;
            }
            table()[--header()->size].~field_cell();
        }
        JAI_FORCEINLINE bool holds_scalars() const noexcept {
            if (!implicit()) { return size() == 0; }
            const script_value* const first = trailing();
            const script_value* end = first + static_cast<size_t>(word_ >> 1);
            while (end != first && end[-1].trivially_copies()) { --end; }
            return end == first;
        }
        // the last trailing cells that hold no handle leave the table, their end being nothing; whether a slot is left
        JAI_FORCEINLINE bool pop_scalars() noexcept {
            if (!implicit()) [[unlikely]] { return size() != 0; }
            const script_value* const first = trailing();
            const script_value* end = first + static_cast<size_t>(word_ >> 1);
            while (end != first && end[-1].trivially_copies()) { --end; }
            word_ = (static_cast<uintptr_t>(end - first) << 1) | k_implicit;
            return end != first;
        }
        void clear() noexcept {
            if (implicit()) {
                const uint32_t n = static_cast<uint32_t>(word_ >> 1);
                word_ = k_implicit;
                for (uint32_t i = 0; i < n; ++i) { trailing()[i].~script_value(); }
                return;
            }
            if (!word_) { return; }
            const uint32_t n = header()->size;
            header()->size = 0;
            for (uint32_t i = 0; i < n; ++i) { table()[i].~field_cell(); }
        }
    private:
        static constexpr uintptr_t k_implicit = 1;   // the low bit: the word is the trailing cells' count, not a table
        struct heap_header {
            uint32_t size = 0;
            uint32_t cap = 0;
            JAI_FORCEINLINE field_cell* cells() noexcept { return reinterpret_cast<field_cell*>(this + 1); }
        };
        static heap_header* allocate(size_t cap) {
            auto* fresh = new (::operator new(sizeof(heap_header) + cap * sizeof(field_cell))) heap_header();
            fresh->cap = static_cast<uint32_t>(cap);
            return fresh;
        }
        JAI_FORCEINLINE heap_header* header() const noexcept { return reinterpret_cast<heap_header*>(word_); }
        field_cell* table() const noexcept { return word_ ? header()->cells() : nullptr; }
        bool heap() const noexcept { return word_ != 0 && !implicit() && !embedded(); }
        JAI_NOINLINE void end_table() noexcept {
            clear();
            if (heap()) { ::operator delete(static_cast<void*>(header())); }
        }
        void grow(size_t n) {
            const uint32_t held = static_cast<uint32_t>(size());
            const size_t cap = (std::max)(n, static_cast<size_t>(word_ ? header()->cap : 0) * 2);
            heap_header* fresh = allocate(cap);
            fresh->size = held;
            for (uint32_t i = 0; i < held; ++i) {
                new (&fresh->cells()[i]) field_cell(std::move(table()[i]));
                table()[i].~field_cell();
            }
            if (heap()) { ::operator delete(static_cast<void*>(header())); }
            word_ = reinterpret_cast<uintptr_t>(fresh);
        }
        mutable uintptr_t word_ = 0;
    };
    inline void reserve_cell_arena(size_t n);
    inline field_cell make_cell(script_value&& v);
    // Store WITHOUT reference write-through (the old map's raw insert_or_assign shape:
    // lazy-default materialization replace a held reference value
    // itself); returns the stored cell. set_field_unchecked keeps write-through. An instance holds exactly the fields its class
    // declares: an id it does not declare raises the store's no-such-member error
    inline script_value& materialize_field(uint64_t id, script_value&& v);

    uint32_t live_field_refs_ = 0;
    uint16_t constructed_levels_ = k_nothing_constructed;
    std::atomic<bool> registered_{false};   // in the class's registry list (read unlocked by its own dying owner)
    bool script_layer_retired_ : 1 = false;
    bool seeded_from_plan_ : 1 = false;   // create_instance landed every default through the class plan
    bool construction_pending_ : 1 = false;
    bool destructor_armed_ : 1 = false;
    bool late_destructor_ : 1 = false;   // armed by a re-class, not by the allocation: ~class_instance runs the chain
    bool trailing_cells_ : 1 = false;   // the allocation carries the instance's cells (class_instance::make)
    cdtor_phase dispatch_phase_ : 2 = cdtor_phase::none;
    // What few instances hold, boxed so the rest pay one pointer: the heap cell arena of an instance whose allocation carries
    // no cells (first, so it outlives every cell the box holds), the C++ object (released after the fields, as a C++ base dies
    // after the derived members), the cells a re-class retired and the parallel region tag
    struct instance_extras {
        std::unique_ptr<std::byte[]> arena_memory;
        script_value* arena = nullptr;
        uint32_t arena_cells = 0;
        uint32_t arena_used = 0;
        std::optional<script_value> native;
        std::vector<std::pair<uint64_t, field_cell>> retired_cells;
        std::optional<script_value> missing_field;   // what get_field answers for a field the instance does not have
        uint32_t region_tag = 0;
    };
    std::unique_ptr<instance_extras> extras_;
    inline instance_extras& extras();
    // The class's registry is a list through its instances in creation order (class_definition::register_instance): linking
    // and unlinking touch the instance and its two neighbours, under the region lock while a region runs. Of an instance not
    // registered both are null, or they name the chunk's list it stands in and its place there (detail::region_list)
    class_instance* registry_prev_ = nullptr;
    class_instance* registry_next_ = nullptr;
    // Last, so a field read's class and slot words share a line with the first trailing cells, which start at the table's end
    class_definition* class_def_ = nullptr;
    field_table flat_fields_;
    friend class class_definition;
    friend class engine;
    friend struct sandbox_detail::sandbox_frame;
    friend detail::region_links<class_instance> detail::region_links_of(class_instance& made) noexcept;
    friend void detail::leave_region_births(class_instance& instance) noexcept;

    bool has_trailing_cells() const noexcept { return trailing_cells_; }
    bool is_registered() const noexcept { return registered_.load(std::memory_order_relaxed); }
    bool is_destructor_armed() const noexcept { return destructor_armed_; }
    bool is_late_destructor() const noexcept { return late_destructor_; }
    bool is_seeded_from_plan() const noexcept { return seeded_from_plan_; }
    uint16_t constructed_levels_raw() const noexcept { return constructed_levels_; }
    class_instance* registry_next() const noexcept { return registry_next_; }
    class_instance* registry_prev() const noexcept { return registry_prev_; }
    inline uint64_t birth_order() const noexcept;
    void disarm_destructor() noexcept {
        destructor_armed_ = false;
        late_destructor_ = false;
        construction_pending_ = true;
        constructed_levels_ = k_nothing_constructed;
    }
    const class_instance* named_instance() const noexcept;   // inline_values.cpp
    void restore_sandbox_flags(bool retired, bool seeded, bool dtor_armed, bool late_dtor, uint16_t levels) noexcept {
        script_layer_retired_ = retired;
        seeded_from_plan_ = seeded;
        destructor_armed_ = dtor_armed;
        late_destructor_ = late_dtor;
        constructed_levels_ = levels;
    }

    inline static std::shared_ptr<void> extract_cpp_object_impl(const script_value& val);
    // The dying instance's fields, of which one stands, end last to first, up to one whose end can destroy other values or run code:
    // true, and it still stands
    inline bool end_plain_fields() noexcept;
    // The end of the fields that stand after it, and of the C++ object
    JAI_NOINLINE void end_fields() noexcept;
    // The dying instance's members past the native depth go to the release stack (class_registry.cpp)
    void release_fields() noexcept;
    // A region chunk's dying instance of a serial-only chain hands its C++ object to the join (class_registry.cpp)
    void defer_serial_native() noexcept;
    // An orphaned instance (its definition detached: engine teardown, a definition that died first) has no release stack;
    // its members and the orphans they alone hold die on a local work list, no destructor can run for them
    void release_orphan_fields() noexcept;
};

class class_definition : public std::enable_shared_from_this<class_definition> {
public:
    enum class_type { cpp_class, script_class, vm_class };

    // An instance that outlives its definition or its engine (a host object holding a script
    // value past engine teardown, a signal receiver capturing one) must not reach back into
    // either from its own destructor: orphan every live registrant (unregister is then a
    // no-op) and forget the engine. The definition's destructor does it when it dies first;
    // engine teardown does it for every definition still alive, since a captured environment
    // can keep one alive past the engine.
    inline void detach_for_teardown() noexcept;
    inline virtual ~class_definition();
    // Engine teardown: the values a definition holds can reach it back (a method's dispatch names its class, an instance's
    // deleter holds its definition, a method's scope holds the program environment): dropping them lets it die
    inline virtual void release_values_for_teardown() noexcept;

    inline class_definition(std::string_view name, uint64_t type_id, engine* eng);

    inline class_definition(std::string_view name, uint64_t type_id, class_type type, engine* eng);

protected:
    // Memberwise, for a redefinition's undo alone (script_class_definition::redefinition_snapshot); defined in class_registry.cpp
    class_definition(const class_definition&);
    class_definition& operator=(const class_definition&);
    // A copy registers no instance, so its destructor detaches none
    void forget_instances() noexcept { registry_head_ = registry_tail_ = nullptr; registry_count_ = 0; }
    // script_class_definition::reject_redefinition: `assign` copies the whole object back from `before`; what a rejected edit may
    // not take away is kept around it
    void restore_redefined(const class_definition& before, const std::function<void()>& assign);

public:
    bool is_script_class() const { return class_type_ == script_class; }
    bool is_cpp_class() const { return class_type_ == cpp_class; }

    bool has_property_getters() const { return has_property_getters_; }

    // Method-dispatch epoch: bumps on any change that can alter method resolution for
    // this class (method add/replace, hot reload rebuild, access labels, parent wiring)
    // and propagates through derived_classes(). Per-call-site inline caches validate
    // (class identity, epoch) against it; sound because a class's epochs start where no
    // other class of the engine had one (engine::first_class_epoch), so a recycled address
    // never comes with a coincidental epoch.
    JAI_FORCEINLINE uint64_t method_epoch() const noexcept { return method_epoch_; }
    unit_stamp unit() const { return unit_; }
    void set_unit(unit_stamp unit) { unit_ = unit; }
    // a generic's instance: the stamp of the definition it was declared from (class_decl::instance_stamp), 0 for any other class
    uint64_t generic_stamp() const { return generic_stamp_; }
    void set_generic_stamp(uint64_t stamp) { generic_stamp_ = stamp; }
    // the classes and enums its body declares (class_decl::nested_types), by bare name: whether each is private
    using nested_type_map = std::map<std::string, bool, std::less<>>;
    const nested_type_map& nested_types() const { return nested_types_; }
    void set_nested_types(nested_type_map types) { nested_types_ = std::move(types); }
    // The instances of this class's generic methods (detail/generics.hpp), by name: each joins the class after its declaration,
    // from a unit that calls it, and a redefinition of the class holds them still (detail::declare_script_class). A name holds
    // one instance per generic method that takes its type arguments, each an overload of the name.
    struct generic_method_instance {
        uint64_t stamp = 0;
        std::shared_ptr<function_decl> ast;
        std::shared_ptr<environment> env;
        access_level access = access_level::public_access;
    };
    const std::unordered_map<uint64_t, std::vector<generic_method_instance>>& generic_method_instances() const { return generic_method_instances_; }
    // the instance takes the place of the name's instance of the same parameter list (its generic declared again), else it is another overload
    void hold_generic_method_instance(uint64_t name_id, generic_method_instance instance);
    inline void drop_method_overloads(uint64_t name_id, bool is_static);   // a name's script overloads, ahead of its redefinition
    inline void set_nonpublic_member(uint64_t member_id, access_level level);
    inline void bump_method_epoch();

    // Field-shape epoch: moves only when a field's facts can change - field set, declared types,
    // resolution chain, access labels, custom accessors. Unlike method_epoch it does NOT move on
    // an identical reload. Propagates to derived like bump_method_epoch (same engine-lifetime/no-ABA
    // contract).
    uint64_t field_shape_epoch() const { return field_shape_epoch_; }
    inline void bump_field_shape_epoch();

    type_info_ptr get_type_info() const { return type_info_; }

    void set_type_info(type_info_ptr type_info) { type_info_ = type_info; }

    // shared_ptr<this class>: the tag a host std::shared_ptr of this class carries into script (engine::marked_shared_handle)
    type_info* handle_type() const { return handle_type_; }
    void set_handle_type(type_info* a_handle_type) { handle_type_ = a_handle_type; }

    // The nearest user-declared _get_/_set_ for id in get_method order (own methods_, parents
    // in declaration order, the C++ base); null when none. A script field of the accessor's
    // name anywhere in the script chain shadows a same-named C++ .property()
    inline const script_value* user_accessor(uint64_t id) const;
    inline const script_value* user_accessor_walk(uint64_t id, bool& script_field_seen) const;
    inline script_value find_user_accessor(uint64_t id) const;
    // A user accessor the script chain declared, never a host .property() reached through the
    // C++ base: the archive walks propagate its errors, which are the program's
    bool script_declares_user_accessor(uint64_t id) const;

    // The _get_/_set_ ids of the fields this script class declares, from its field list at build and reload (no epoch move:
    // identical reloads must keep field proofs armed)
    inline void set_field_accessor_ids(std::unordered_set<uint64_t> ids);
    inline bool declares_field_accessor_id(uint64_t id) const { return field_accessor_ids_.count(id) != 0; }

    // One bound C++ method overload: its parameter-type signature (empty = untyped/legacy) and the
    // type-erased call. Multiple entries per (name, arity) are same-arity overloads resolved by type.
    struct cpp_overload_entry {
        std::vector<param_type_info> param_types;
        script_function func;
        param_type_info result;   // the C++ result kind (jai_null_type: void, script_value or unrecorded)
        parallel_mark mark = parallel_mark::parallel;
        bool writes = false;      // over a non-const receiver
    };
    using cpp_overloads_by_arity = std::unordered_map<size_t, std::vector<cpp_overload_entry>>;
    // A host method name's callable: the C++ overload the arguments select
    struct cpp_method_dispatch {
        class_definition* cls;
        uint64_t name_id;
        const cpp_overloads_by_arity* overloads;   // the name's table, which registration never erases
        inline checked_result<script_value> operator()(const std::vector<script_value>& raw_args) const;
        // how the overloads taking argc arguments bind argument i (detail::arg_binding bits: 4 = the lvalue, for a C++ T& the
        // call writes back; 8 = the host's)
        inline uint8_t argument_binding(size_t i, size_t argc) const;
        // the overload the values select: an arity's only one whatever they are, else the cheapest that takes them
        inline const cpp_overload_entry* overload_for(const script_value* values, size_t argc) const;
        inline bool writes_operand(const script_value& operand) const;   // the operator that takes it stores back through its T&
        inline std::optional<checked_result<script_value>> single_overload_miss(const std::vector<script_value>& args) const;
    };

    void add_method(const std::string& name, script_function func, size_t arity = SIZE_MAX);

    // A host callable's C++ exception is the script's catchable runtime error with its text, wherever the runtime
    // calls it (a method, an operator, a property getter or setter, a static); a script throw
    // it carries unwinds again
    inline static checked_result<script_value> host_exception_result(engine* eng, const std::exception& e);

    // Typed overload: param_types is the C++ parameter signature (one entry per script argument,
    // excluding 'this'). Same-arity overloads with DISTINCT signatures coexist and are resolved by
    // argument type at call time; an identical signature re-binds. Empty param_types is a legacy
    // untyped binding (single overload per arity, as before).
    void add_method(const std::string& name, script_function func, size_t arity,
                    std::vector<param_type_info> param_types, param_type_info result = {}, parallel_mark mark = parallel_mark::unmarked, bool writes = false);

    // A C++ method and whether it writes its receiver: a const refuses one that does, and a parallel body runs it only on an object it made.
    // arity SIZE_MAX: any. (add_method alone leaves a method counted as reading, but a property's _set_)
    void add_host_method(const std::string& name, bool writes, script_function func, size_t arity = SIZE_MAX, std::vector<param_type_info> param_types = {}, param_type_info result = {}, parallel_mark mark = parallel_mark::unmarked);

    void add_static_method(const std::string& name, script_function func, std::optional<std::vector<param_type_info>> param_types = {}, parallel_mark mark = parallel_mark::unmarked);

    // C++-only registration door (dynamic_binder statics; script statics take
    // add_static_script_method) — args normalize like add_method's.
    void add_static_method(uint64_t name_id, script_function func, std::optional<std::vector<param_type_info>> param_types = {}, parallel_mark mark = parallel_mark::unmarked);

    inline void add_script_method(std::string_view name, std::shared_ptr<function_decl> ast, std::shared_ptr<environment> definition_env);

    inline void add_static_script_method(std::string_view name, std::shared_ptr<function_decl> ast, std::shared_ptr<environment> definition_env);

    // Shared cache-aware overload resolution for script methods (defined in
    // overload_resolution.hpp). Span core resolves against a caller stack slice
    // (call-arg windows); the vector overload forwards.
    inline checked_result<std::shared_ptr<function_decl>> resolve_method_overload(uint64_t name_id, const script_value* args, size_t argc) const;
    inline checked_result<std::shared_ptr<function_decl>> resolve_method_overload(uint64_t name_id, const std::vector<script_value>& args) const;
    // Same resolution, answered as a pointer to the class-owned handle (overload table
    // or resolution cache): the in-loop call paths pin through the record instead of
    // paying a shared_ptr copy per call
    inline checked_result<const std::shared_ptr<function_decl>*> resolve_method_overload_ref(uint64_t name_id, const script_value* args, size_t argc) const;
    // resolve_method_overload_ref that only reads the resolution cache (a parallel worker resolves while other workers read it)
    inline checked_result<const std::shared_ptr<function_decl>*> resolve_method_overload_shared(uint64_t name_id, const script_value* args, size_t argc) const;
    inline const std::shared_ptr<function_decl>* resolve_method_overload_core(uint64_t name_id, const script_value* args, size_t argc, std::error_code& ec, bool may_cache = true) const;
    inline error_propagator method_overload_miss(std::error_code ec, uint64_t name_id, const script_value* args, size_t argc) const;

    // Single-overload probe for inline-cache fill: the lone overload for name_id, or
    // nullptr when the name has zero or multiple overloads.
    inline function_decl* single_method_overload(uint64_t name_id) const;
    inline std::shared_ptr<function_decl> single_method_overload_ptr(uint64_t name_id) const;
    // argc alone picks name_id's overload (one overload, or one that takes argc): its resolution ignores argument types
    inline bool method_arity_decides(uint64_t name_id, size_t argc) const;
    inline std::shared_ptr<function_decl> method_of_count(uint64_t name_id, size_t argc) const;   // that overload, null where the count alone picks none

    // Reflection enumeration (reflect::methods / method_arguments): this class's OWN
    // tables — script overload sets (AST decls carry names/types/defaults), the typed
    // C++ overload table, and the raw method-value maps for names in neither
    // a class whose instances can be a paused coroutine's receiver: it or a parent declares a coroutine method
    bool declares_coroutine_method() const {
        if (coroutine_methods_) { return true; }
        for (const auto& parent : parent_classes_) { if (parent && parent->declares_coroutine_method()) { return true; } }
        return false;
    }
    const auto& script_method_overloads() const { return method_overloads_; }
    const auto& script_static_method_overloads() const { return static_method_overloads_; }
    const auto& cpp_method_overload_table() const { return cpp_method_overloads_; }
    const auto& method_values() const { return methods_; }
    const auto& static_method_values() const { return static_methods_; }
    // what name_id's live host binding takes (a later binding replaces it); null when unknown
    const std::vector<param_type_info>* static_method_params(uint64_t name_id) const {
        auto it = static_method_params_.find(name_id);
        return it == static_method_params_.end() ? nullptr : &it->second;
    }
    size_t static_method_arity(uint64_t name_id) const {
        const auto* const params = static_method_params(name_id);
        return params ? params->size() : SIZE_MAX;
    }

    void add_field(std::string_view name, const script_value& default_value);

    void add_field(const std::string& name);

    // Declared field types (typed fields enforce like locals). 'auto'
    // fields store no entry (they infer from the initialized value); 'var' stores the
    // any tag explicitly (dynamic stays dynamic). Replaced wholesale on definition and
    // on hot reload; a semantic change on a REDEFINITION (mark_changes) flags the next
    // redefine_class as fields_changed so instances re-migrate (converting per the
    // hot-reload retype rule). The initial definition must NOT flag: a spurious first-reload
    // migration would rebuild fields_ and dangle field pointers cached by suspended
    // coroutines' env chains.
    inline void replace_field_declared_types(std::unordered_map<uint64_t, type_info_ptr> new_types, bool mark_changes);

    // TRUE when instances are value-closed (parallel_for v1):
    // a script class whose every instance field is store-enforced to a value-semantic
    // shape — primitive (int/float/bool/char, an enum's int), STRING (engine value type, per-instance
    // by design; the rare shared string node is detached by the region barrier's
    // normalization pass, not banned here), typed primitive/string container, or a
    // nested script class that is itself flat — with a flat parent chain and no C++
    // base/data. Because those stores all deep-clone, two live instances can never
    // share reachable mutable structure (strings excepted, hence the barrier detach),
    // so a parallel worker owning an instance may mutate it in place with no alias
    // walk. What excludes a class: shared_ptr/weak_ptr/function/reference fields
    // (reference semantics IS sharing) and auto/var fields (no enforced shape).
    // Cached against engine::class_definition_epoch (a nested field class redefining
    // must invalidate containing classes). Defined out of line in class_registry.cpp.
    bool flat_value_semantics() const;
    // Flat apart from fields (at any depth) holding objects of bound C++ classes by value: a parallel element proves each such
    // object its own by identity at the barrier. Memoized like flat_value_semantics.
    bool flat_over_host_values() const;
    // What keeps the class from flat_value_semantics, for a refusal to name: the first field (a nested class's own dotted after
    // it) whose declared type holds no value, and that type's spelling; empty when no field does
    std::pair<std::string, std::string> non_flat_field() const;
    // The flat slots whose declared type can reach a refcount (strings, containers, objects);
    // a parallel fork visits only these when normalizing an element of this class. Scalar-only
    // classes answer an empty list. Memoized under the class-definition epoch like flat_value_semantics.
    const std::vector<uint32_t>& handle_bearing_slots() const;
    // The flat slots whose declared type can hold a STRING anywhere in its value closure (a
    // string, a container of strings, a nested value class with one) or a map that finds its keys by identity (the key is
    // the object itself, which others may hold), the only aliases a reference-free value-semantic subtree can still carry,
    // or an object of a derived class that is not flat.
    const std::vector<uint32_t>& string_reachable_slots() const;
    bool type_can_hold_string(const type_info_ptr& t, std::vector<const class_definition*>& in_progress) const;
    // A value of this class (or of a subclass held where this class is declared) can destroy an instance whose chain
    // declares a script destructor: the chain or a subclass's declares one, or a by-value field's type can hold such an
    // instance (handles share, never destroy a copy). Cached against engine::definition_epoch.
    bool value_tree_runs_destructor() const;
    // Letting go of a handle to an instance of this class (or of a subclass) can run a script destructor: value_tree_runs_destructor with
    // handles followed, a function or an untyped field taken to hold one
    bool end_runs_destructor() const;
    // A store of a value of this class, or over one, can run script: end_runs_destructor, or a user copy constructor or operator= in the
    // same tree (an untyped or a function field counts only where some script class declares one of the three)
    bool store_runs_script() const;
    // The level whose user-declared copy constructor (T(const T&) or T(T&)) builds a copy of this class: the class itself, else
    // the nearest base declaring one; null when the chain declares none (a copy is memberwise). Cached against
    // engine::definition_epoch, so a reload that adds or drops a copy constructor takes effect at the next copy.
    const class_definition* copy_constructor_level() const;
    // A copy of a value of this class can be observed: its value tree (as value_tree_runs_destructor walks it) runs a
    // destructor or a user copy constructor, so no copy of it may be skipped (moved or aliased instead)
    bool value_tree_copies_observably() const;
    // A move of a value of this class runs a user copy constructor (the chain's, or a by-value field's through its own
    // fields); a container field moves its storage
    bool value_tree_runs_copy_constructor() const;
    // A value of this class can hold a function or a coroutine by value: a field of it, of a subclass or of a by-value field's
    // class is untyped, a function or a container of either (a copy of a class that cannot never looks for one to rebind)
    bool value_tree_holds_callable() const;
    // What a copy of an instance of this class takes beyond its members' copies: copy_care_constructor, a user copy
    // constructor builds it; copy_care_watch, its value tree can hold a callable. The one fact a copy asks: 0 is the
    // memberwise copy and nothing else
    static constexpr uint8_t copy_care_watch = 1, copy_care_constructor = 2;
    uint8_t copy_care() const;
    // C++ destruction of a dying instance from `level` down: the level's destructor body, its own fields in reverse
    // declaration order, then its bases in reverse order
    inline void destroy_chain(class_instance* instance, const class_definition* level) const;
    // destroy_chain for the levels `kept` does not share (a re-class drops them): kept and its bases stay alive.
    // constructed (non-null): only it and its bases run their destructor bodies; every level's fields still die
    void destroy_levels(class_instance* instance, const class_definition* level, const class_definition* kept,
                        const class_definition* constructed = nullptr) const;
    // destroy_levels one level at a time (the release stack's frames run the same actions): `level`'s body, then its own
    // fields and its bases onto `actions` (back = next)
    void expand_destroy_level(class_instance* instance, const class_definition* level, const class_definition* kept,
                              std::vector<detail::release_action>& actions, const class_definition* constructed = nullptr) const;
    script_value take_field_for_destroy(class_instance* instance, uint64_t field) const;
    void run_destructor_body(class_instance* instance, const class_definition* level, const script_value& body) const;
    // Engine teardown, while script still runs: the destructors of the instances still alive (what a reference cycle or the
    // host keeps), each once and no member taken. The last made goes first, as its death would run it: each level's body, then
    // the instances that level's members alone hold, the members last declared first. An instance one member alone holds waits
    // for that member's instance, and a ring of such holders starts at its last made. `survivors` pins every instance alive at
    // the call and gains the ones a member leads to; the caller keeps them pinned until release_survivor_members
    static void run_surviving_destructors(engine& eng, std::vector<strong_ptr<class_instance>>& survivors);
    // The death of an object still in its variable's cell, where a closure it or a member holds may read it from a destructor's body (C++:
    // a reference to an object under destruction still names it): its chain runs here, and not again when the last handle goes
    static void destroy_in_cell(class_instance& instance);
    // Engine teardown, once no script can run: the instance gives up its members, which ends the cycle that kept it alive
    static void release_survivor_members(class_instance& instance) noexcept;
    // The same question for a declared type (null, var and unknown kinds can hold anything): the script classes it can hold join
    // `classes`, for classes_run_destructor to ask
    bool type_tree_runs_destructor(const type_info_ptr& t, std::vector<const class_definition*>& classes, uint8_t mode) const;
    // Of `classes` from `first` on and every class their values can hold, a list and no recursion: handles make classes a graph of any depth
    static bool classes_run_destructor(std::vector<const class_definition*> classes, size_t first, uint8_t mode);

    inline type_info_ptr get_field_declared_type(uint64_t id) const;
    inline type_info_ptr field_declared_type_at(uint32_t slot, uint64_t id) const;   // the slot's declared type (the id answers a stale table)
    inline bool field_declared_type_raw(uint32_t slot, const type_info*& out) const noexcept;
    inline type_info_ptr field_declared_type_walk(uint64_t id) const;   // the chain's maps, own first

    inline void add_static_field(uint64_t id, const script_value& initial_value);

    // Declared static types, replaced wholesale at every script (re)definition: 'auto'
    // stores a null entry (infers from the held value's tag), 'var' the any tag; a static
    // with NO entry (C++ static_property) stays lenient. No epoch: statics carry no proofs.
    inline void replace_static_declared_types(std::unordered_map<uint64_t, type_info_ptr> new_types);

    inline type_info_ptr get_static_declared_type(uint64_t id) const;

    // Script-write enforcement for statics: enforce_field_write's ladder over the static's
    // declared type (its held tag when 'auto'). Callers store the returned value via
    // set_static_field. Defined out-of-line.
    inline checked_result<script_value> enforce_static_write(uint64_t id, script_value value) const;
    // The static twin of class_instance::field_store
    template <class Copy> checked_result<script_value> static_store(uint64_t id, const script_value& source, Copy&& copy) const;

    // Hot reload: clear the instance-method overload sets + resolution cache so a reload
    // rebuilds them fresh (re-adding each method via add_script_method) instead of appending
    // to the previous definition's overloads.
    inline void clear_instance_method_overloads();

    // Hot reload: same for script static-method overload sets (C++ static arities untouched).
    inline void clear_static_method_overloads();

    // Hot reload: drop statics absent from the new definition so they're no longer accessible.
    inline void retain_static_fields(const std::set<uint64_t>& keep);

    inline const script_value* get_static_field_ptr(uint64_t id) const;

    inline script_value* get_static_field_ptr(uint64_t id);

    inline const script_value& get_static_field(uint64_t id) const;

    inline script_value& get_static_field(uint64_t id);

    [[nodiscard]] inline bool set_static_field(uint64_t id, const script_value& value);

    [[nodiscard]] inline bool set_static_field(uint64_t id, script_value&& value);

    inline bool is_static_field(uint64_t id) const;

    // a class constant (`const T s = e;` in the body): marked when the class is defined; the chain answers
    inline void mark_const_static(uint64_t id, bool is_const);
    inline bool is_const_static(uint64_t id) const;

    inline bool has_static_field(uint64_t id) const;

    inline script_value get_method(uint64_t id, bool throw_if_missing = true) const;
    // get_method's binding without a copy (a parallel worker reads the class's method values and never touches their counts); null when
    // the chain binds none
    inline const script_value* method_ptr(uint64_t id) const;
    // The "=" an assignment into an instance runs. A script class's comes from a script class: a host base's "=" is hidden, as
    // a C++ derived class's implicit operator= hides the base's and assigns the derived members too.
    inline const script_value* assignment_operator_ptr(uint64_t id) const;

    // kind + name + "' not found in class '" + class + "'", out of line so the chain walks stay lean
    [[noreturn]] inline JAI_NOINLINE void throw_method_missing(const char* kind, uint64_t id) const;

    inline bool has_method(uint64_t id) const;

    // "~Name", interned once per class (the name never changes)
    inline uint64_t destructor_id(engine& eng) const;

    // This level's own destructor body, null when it declares none (a pointer into methods_, valid while method_epoch_ holds)
    inline const script_value* destructor_body(engine& eng) const;

    // A class without its own destructor still runs its bases' (C++'s implicit destructor)
    inline bool chain_declares_destructor(engine& eng) const;

    // Chain-aware (this class + script parents + cpp base): does ANY resolvable user
    // method with this name exist? Used to let a user class method WIN over a same-named
    // builtin handle method. Cheap: no symbolizer / no throw.
    // A script class of the chain (this one or a script ancestor) defines a method of the name: it answers before the C++ base's
    inline bool script_chain_defines_method(uint64_t id) const;
    // true the first time a map keys a value of this class by identity (the warning is given once per class)
    bool first_identity_key() const noexcept { return !identity_key_warned_.exchange(true, std::memory_order_relaxed); }

    bool defines_method(uint64_t id) const {
        if (methods_.find(id) != methods_.end()) { return true; }
        for (const auto& parent : parent_classes_) {
            if (parent && parent->defines_method(id)) { return true; }
        }
        if (cpp_base_class_ && cpp_base_class_->defines_method(id)) { return true; }
        return false;
    }

    // The conversion method of this id (to_int, to_float, to_bool, to_string) answers only an explicit request (C++'s explicit
    // operator int(): cast<int>(v), and a condition for operator bool): the nearest class of the chain that declares it decides
    // (class_registry.cpp)
    bool conversion_is_explicit(uint64_t id) const;

    // Truthiness probe memo (is_truthy on objects): does the chain define to_bool()?
    // get_method's exact chain (defines_method); valid while method_epoch_ holds
    inline bool may_define_to_bool() const;
    // A script class of the chain declares operator=: the id it is interned as, 0 when none (valid while method_epoch_ holds)
    inline uint64_t script_assign_operator_id() const;
    // '=' between two instances of exactly this class is its members' assignments and nothing else: a script class with no operator= in
    // its chain and no C++ base (kept with the operator's memo)
    inline bool assigns_members() const;

    inline script_value get_static_method(uint64_t id, bool throw_if_missing = true) const;

    inline bool has_static_method(uint64_t id) const;

    inline bool has_static_method_with_arity(uint64_t name_id, size_t arity) const;

    // C++ name lookup of a static through the inheritance chain: this class, then its
    // bases depth-first; an instance member of the name at a level hides the bases' statics.
    // The class that declares it (owner) is the one stores convert through.
    inline bool declares_instance_member(uint64_t id) const;

    inline script_value* find_static_field_in_chain(uint64_t id, class_definition** owner = nullptr);

    inline const script_value* find_static_method_in_chain(uint64_t id, class_definition** owner = nullptr);

    inline script_value static_method_in_chain(uint64_t id);

    inline std::vector<std::string_view> get_static_field_names() const;

    inline uint64_t chain_defaults_version() const;
    // The plan's values: the chain's merged defaults (a typed-null placeholder for an
    // instance field - its initializer is per-construction code) with every constant
    // initializer (literal, enum default, or enum constant) baked in, each through the
    // enforcing store's conversion. The script layer supplies them (script_class.hpp).
    virtual std::optional<script_value> constant_initializer_for(uint64_t, engine*) const { return std::nullopt; }
    virtual bool chain_literal_plan_ok() const { return true; }
    inline void invalidate_instance_plan() { field_defaults_cache_valid_ = false; ++defaults_version_; }
    // Moves with the chain's defaults, this class's field shape and its methods: what a plan of its initializers was made under
    inline uint64_t plan_version() const;
    inline const std::vector<std::pair<uint32_t, script_value>>& instance_plan() const;
    // The plan where it covers every slot in order, as create_instance makes an instance's cells from it; null for any other class
    inline const std::pair<uint32_t, script_value>* seeding_plan() const;
    const std::vector<std::pair<uint32_t, script_value>>& rebuild_instance_plan(uint64_t a_version) const;   // the cold half, out of line
    // An instance of this class, armed with the chain's script destructor when it declares one: every instance runs it,
    // a minted one and every copy alike (C++)
    inline strong_ptr<class_instance> allocate_instance(const std::pair<uint32_t, script_value>* seed = nullptr);
    // allocate_instance for a copy of an instance whose first a_held cells stand at a_from (null: nowhere in one run). a_copied: how many
    // the new instance has already, the rest are absent (class_instance::construct_cells)
    inline strong_ptr<class_instance> allocate_copy(const script_value* a_from, size_t a_held, size_t& a_copied);
    // Every memo a construction, copy or death of an instance fills, filled ahead of a parallel region whose chunks make or
    // destroy instances (they only read them)
    inline void prime_region_memos();
    // A memo the engine shares with a region's chunks fills only while no region of the engine runs (Debug asserts it where it fills)
    inline bool memo_fill_outside_region() const;

    inline strong_ptr<class_instance> create_instance();

    // INLINE ELEMENTS (class_registry.cpp). A VM engine keeps an array of this class's values inline when
    // the class is a script class whose every slot is a plain field of a scalar declared type (int, float, bool, char), with no
    // host base, no subclass, no destructor in its value tree, no copy constructor and no operator= (copy_care 0): cached under
    // the definition epoch with the copy facts
    bool inline_eligible() const;
    // VALUE CLASSES ("Value classes"): a class whose values the VM may hold as a run of scalar leaves. The
    // inline rule widened three ways: a field may also be a math vector (a leaf per component) or a value class held by value (its
    // leaves, depth first), and the class may have a base (it is its hierarchy's leaf). Cached under the definition epoch; empty: none
    struct value_leaf {
        uint32_t slot = 0;                  // the field's slot in this class
        uint32_t sub = 0;                   // within the field: a vector's component or a nested value class's leaf; 0 for a scalar
        uint8_t storage = 0;                // the leaf's storage index: TYPEID_INT, TYPEID_FLOAT, TYPEID_BOOL or TYPEID_CHAR
        const type_info* stamp = nullptr;   // a scalar or enum field's declared type; null for a vector component (the kind's canonical stamp)
    };
    const std::vector<value_leaf>& value_leaves() const;
    bool value_class() const { return !value_leaves().empty(); }
    // A view of the element whose a_slots cells start at a_base: an instance of this class over those cells (its own trailing cells
    // stay unused until the element leaves), registered nowhere
    strong_ptr<class_instance> inline_make_view(script_value* a_base, uint32_t a_slots);
    static void inline_point_view(class_instance& a_view, script_value* a_base, uint32_t a_slots) noexcept;
    static void inline_repoint_view(class_instance& a_view, script_value* a_base, uint32_t a_slots) noexcept;
    // The view's element leaves its array while something holds the view: the element's fields move into the view's own cells and
    // the view joins the registry, the instance the boxed layout would have kept
    void inline_evacuate_view(class_instance& a_view, uint32_t a_slots);
    // The view's element leaves and nothing holds the view: it names its own (empty) cells from now on
    static void inline_forget_view(class_instance& a_view, uint32_t a_slots) noexcept;
    // A field reference names the view (it holds it raw, live_field_refs): it may not be re-pointed at another element
    static bool inline_view_named(const class_instance& a_view) noexcept;
    // The element's first cell a view names, null for any other instance
    static const script_value* inline_view_base(const class_instance& a_instance) noexcept;
    // How an instance's slot table stands: its own trailing cells in place, a view's table laid in those cells, or a heap table
    enum class slot_table_form : uint8_t { in_place, embedded, spelled };
    static slot_table_form inline_table_form(const class_instance& a_instance) noexcept;
    // The view's table moved to the heap, as a slot past its capacity would move it: it stays its element's view (the tests' way
    // to that form)
    static void inline_view_spell_table(class_instance& a_view);
    // The engine's teardown detached the class: the view is classless, as a registered instance is then
    static void inline_orphan_view(class_instance& a_view) noexcept;
    // A new instance holding a copy of the element at a_cells
    strong_ptr<class_instance> inline_box(const script_value* a_cells, uint32_t a_slots);
    // The element at a_cells takes the instance's fields, C++'s implicit copy assignment over scalar cells (an absent source field
    // leaves the element's cell as it is)
    static void inline_assign_cells(script_value* a_cells, const class_instance& a_source, uint32_t a_slots);
    // One cell over another: an eligible class's cells hold an int, a float, a bool, a char or null, whose copy is its bytes (the tag
    // and the engine are raw words, nothing is counted)
    static void inline_copy_cell(script_value* a_to, const script_value* a_from) noexcept {
        assert(inline_cell_trivial(*a_to) && inline_cell_trivial(*a_from));
        std::memcpy(static_cast<void*>(a_to), static_cast<const void*>(a_from), sizeof(script_value));
    }
    static bool inline_cell_trivial(const script_value& a_cell) noexcept {
        const size_t index = a_cell.raw_storage_index();
        return index == script_value::TYPEID_INT || index == script_value::TYPEID_FLOAT || index == script_value::TYPEID_BOOL ||
               index == script_value::TYPEID_CHAR || index == script_value::TYPEID_NULL || index == script_value::TYPEID_INVALID;
    }
    // The class's arrays of values (script_array::class_record), in the order they were made: reflect::instances walks them, a reload
    // demotes the inline ones; the list survives a redefinition's undo
    struct element_array_list {
        script_array::class_record* head = nullptr;
        script_array::class_record* tail = nullptr;
        element_array_list() = default;
        element_array_list(const element_array_list&) noexcept {}
        element_array_list& operator=(const element_array_list&) noexcept { return *this; }
    };
    element_array_list& element_arrays() noexcept { return element_arrays_; }
    const element_array_list& element_arrays() const noexcept { return element_arrays_; }
    // Every inline array of this class and of its subclasses boxes its elements (a redefinition migrates them as instances), and
    // after the migration takes the inline layout again where the class still allows it
    void demote_inline_arrays();
    static void settle_element_places(engine* a_engine);   // the references standing on elements of inline arrays, ahead of a redefinition
    std::vector<script_value> value_local_objects() const;   // the class's value locals in reflect::instances' order (execution_backend::collect_value_locals)
    void promote_inline_arrays();
    // The engine's teardown: the class's arrays leave its list; an inline array keeps its cells, its views are classless
    void detach_element_arrays() noexcept;
    // A boxed element's object that leaves its array while something still holds it is standalone from now on: its registry's tail
    void relink_standalone(class_instance* a_instance);
    void relink_leaving_local(class_instance* a_instance);   // a class-value local's object leaving it alive: the registry tail, outside a parallel region

    inline const std::unordered_map<uint64_t, script_value>& get_all_field_defaults() const;

    // Flat-field slots (see registry members): base-first chain walk appends unseen
    // ids; existing assignments never move. k_no_field_slot = never declared anywhere
    // in the chain (an instance holds no field there).
    static constexpr uint32_t k_no_field_slot = UINT32_MAX;
    void ensure_field_slots() const {
        if (!field_slots_current_.load(std::memory_order_acquire)) [[unlikely]] { rebuild_field_slots_once(); }
    }
    // the layout's build under the class's build flag: parallel workers reading a class whose layout is stale build it once, never
    // concurrently (a definition invalidates it only on the main thread, between regions)
    void rebuild_field_slots_once() const;
    void rebuild_field_slots() const;
    void rebuild_declared_slot_types() const;   // slot_declared_types_ from the chain walk, under the current field shape
    uint32_t field_slot(uint64_t id) const {
        ensure_field_slots();
        const size_t n = slot_to_field_.size();
#ifdef JAISCRIPT_VM_COVERAGE
        census::hit(n > 16 ? census::site::field_slot_hash : census::site::field_slot_scan, static_cast<uint32_t>(n));
#endif
        if (n <= 16) {   // a scan of a small class's slots beats hashing the id (slot_to_field_ is the map's inverse)
            for (size_t i = 0; i < n; ++i) {
                if (slot_to_field_[i] == id) return static_cast<uint32_t>(i);
            }
            return k_no_field_slot;
        }
        auto it = field_slots_.find(id);
        return it != field_slots_.end() ? it->second : k_no_field_slot;
    }
    // The slot holds a C++ property's placeholder (its truth lives in the C++ object,
    // reached through _get_/_set_) and no script class in the chain shadows the name.
    // Valid right after field_slot() (the same recompute fills both).
    bool slot_is_cpp_property(uint32_t slot) const {
        return has_cpp_property_slots_ && cpp_property_slots_[slot] != 0;
    }
    // A script field no C++ property backs and the chain declares none of a_accessors for (k_user_getter, k_user_setter): a
    // member read (k_user_getter) or store (both) of it is the slot itself. Decided when the layout builds and whenever the
    // field shape moves, never at an access
    static constexpr uint8_t k_user_getter = 1, k_user_setter = 2, k_user_accessors = k_user_getter | k_user_setter;
    bool slot_is_plain_field(uint32_t slot, uint8_t a_accessors = k_user_accessors) const {
        return !slot_is_cpp_property(slot) && !slot_has_user_accessor(slot, a_accessors | k_dropped_field);
    }
    // A field a reload dropped keeps its slot, in the same flags: its name is no member's any more, and only the reload's hooks still find a value there
    static constexpr uint8_t k_dropped_field = 4;
    bool slot_is_dropped(uint32_t slot) const { return slot_has_user_accessor(slot, k_dropped_field); }
    // Whether ask(type) holds for the declared type of a field the class still has
    template <class Ask> bool any_field_type(Ask&& ask) const;
    bool slot_has_user_accessor(uint32_t slot, uint8_t a_accessors = k_user_accessors) const {
        return has_user_accessor_slots_ && (user_accessor_slots_[slot] & a_accessors) != 0;
    }
    // A user _get_ or _set_ of the name somewhere in the chain: a field's answer is its slot's
    inline bool member_has_user_accessor(uint64_t id, uint8_t a_accessors = k_user_accessors) const;
    void rebuild_slot_accessors() const;
    uint64_t slot_field(uint32_t slot) const { return slot_to_field_[slot]; }
    // Every slot this class assigns holds the same field in `derived`'s layout (single inheritance, no later appends)
    inline bool slot_prefix_of(const class_definition& derived) const;
    // An object of this class whose base's constructor runs, with a field the base has no slot for: a reload that moves no field leaves it alone
    inline bool half_built(const class_instance& object) const;
    inline uint32_t field_slot_count() const;
    // The class-level half of class_instance::has_field (declared anywhere in the
    // chain, script or bound C++ base)
    inline bool chain_declares_field(uint64_t id) const;

    /// Class that DECLARED field `id` (own defaults first, then parents, then the C++
    /// base). Field-reference bindability needs the declarer's kind: a C++ .property()
    /// member keeps a dead fields_ placeholder whose truth lives in the C++ object.
    inline const class_definition* find_field_declaring_class(uint64_t id) const;

    [[nodiscard]] bool add_parent(std::shared_ptr<class_definition> parent);

    [[nodiscard]] inline bool set_parents(const std::vector<std::shared_ptr<class_definition>>& parents);
    // the last set_parents changed the chain: the next redefinition migrates the inherited fields too
    bool parents_changed() const { return reparented_from_fields_.has_value(); }

    const std::vector<std::shared_ptr<class_definition>>& get_parent_classes() const {
        return parent_classes_;
    }

    inline std::shared_ptr<class_definition> get_parent() const;

    // get_parent() without the shared_ptr copy (construction paths ask it per instance)
    inline const class_definition* parent_ptr() const;

    // C++ construction order: every base's levels in declaration order, then the class itself (no diamond, so each level once)
    inline const std::vector<const class_definition*>& construction_order() const;
    // How many levels have constructed once `level` has
    inline uint16_t constructed_through(const class_definition* level) const;

    // A class two of `parents` both reach (a base itself or one of its bases), with the first two bases it is reached through
    struct diamond {
        const class_definition* shared = nullptr;
        const class_definition* first = nullptr;
        const class_definition* second = nullptr;
    };
    static inline diamond find_diamond(const std::vector<std::shared_ptr<class_definition>>& parents);
    inline bool has_diamond_inheritance() const;

    inline void add_derived_class(std::weak_ptr<class_definition> derived);
    // The copy function of a class with a refused_level, and of every class under it, asks before it runs; any other's is the host's copy alone
    void guard_copies();
    // The classes that name this one as a base now: what a change of this class reaches
    std::vector<std::shared_ptr<class_definition>> derived_classes() const;
    // The classes an object in a slot declared this class may have: this one, and every class that derives from it or did until a
    // reload took the base away (its objects stand where they stood)
    std::vector<const class_definition*> class_family() const;

    inline void set_cpp_base_class(std::shared_ptr<class_definition> cpp_base);

    std::shared_ptr<class_definition> get_cpp_base_class() const { return cpp_base_class_; }

    // Slot access for a bound C++ type deriving script_extensible, installed by its
    // dynamic_binder; the void* is the native object's pointer, a T* by the holder contract.
    struct script_slot_hooks {
        void (*attach)(void* object, const weaker_ptr<class_instance>& layer) = nullptr;
        void (*own)(void* object, const strong_ptr<class_instance>& layer) = nullptr;
        void (*detach)(void* object) = nullptr;
        strong_ptr<class_instance> (*read)(const void* object) = nullptr;
        const script_extensible* (*slot)(const void* object) = nullptr;
    };
    void set_script_slot_hooks(const script_slot_hooks& hooks) { script_slot_hooks_ = hooks; }
    const script_slot_hooks* slot_hooks() const { return script_slot_hooks_.attach ? &script_slot_hooks_ : nullptr; }
    // A plain wrapper's object that carries a script layer: the layer is the object's identity, so the handle re-points to it.
    // Asked of the object itself (its slot), never of the class's history: extending one object changes nothing class-wide.
    inline bool wrapped_object_has_layer(const class_instance& inst) const;
    // Set once an object of this C++ class has been extended; only the static checker reads it (a later-checked script may
    // reach layer members through the class's static type)
    void note_extended() { extended_ever_ = true; }
    bool extended_ever() const { return extended_ever_; }

    // Nearest C++ base anywhere up the script parent chain — the class an instance's
    // native object is typed as. cpp_base_class_ is only set on the script class whose DIRECT
    // first base is C++, so multi-level hybrids (script : script : C++) must walk.
    // An assignment to a variable of the class writes the object it holds
    bool assigned_in_place() const { return is_script_class() && !find_cpp_base_class(); }
    std::shared_ptr<class_definition> find_cpp_base_class() const {
        if (cpp_base_class_) { return cpp_base_class_; }
        for (const auto& parent : parent_classes_) {
            if (parent) {
                if (auto found = parent->find_cpp_base_class()) { return found; }
            }
        }
        return nullptr;
    }

    void register_property_setter(uint64_t field_id, uint64_t setter_id);

    // A getter-only .property() registers a REJECTING setter (dynamic_binder
    // register_read_only_setter), so its setter id is non-zero like any other and every
    // store spelling raises through it; this set is the checker's writability answer.
    void register_property_read_only(uint64_t field_id);

    inline bool owns_read_only_property(uint64_t field_id) const;
    // The class whose setter answers for field_id (own table, then the bases in
    // get_property_setter_id order) decides: a derived binding re-registering the
    // property writable is writable
    inline bool is_read_only_property(uint64_t field_id) const;

    // Chain-aware (this class, then its bound C++ bases): a property registered on a
    // binder base_class<> answers for the derived binding too
    inline uint64_t get_property_setter_id(uint64_t field_id) const;

    // Binder .property() registry (the getter side): the "this name is a C++ property of
    // this class" test for the bare-name ladder (detail/member_scope.hpp)
    void register_property_getter(uint64_t field_id, uint64_t getter_id);

    // What a script's to_json and to_binary leave out, as the C++ archives do: a property bound with transient_property, and a
    // declared one (JAI_PROPERTY) whose object says so; the lookup answers nullopt for a name the object declares no property for
    void register_property_transient(uint64_t getter_id);
    using declared_property_saved = std::function<std::optional<bool>(const script_value& object, const std::string& name)>;
    void set_declared_property_saved(declared_property_saved lookup);
    bool saves_property(const script_value& object, const std::string& name, uint64_t getter_id) const;

    inline uint64_t get_property_getter_id(uint64_t field_id) const;

    // Member-pointer property whose type the cpp_bound box decodes: the address a
    // by-reference binding aims its box at. Encoded
    // exactly as script_value::cpp_bound_encoding / make_cpp_bound.
    struct cpp_member_accessor {
        std::function<void*(const script_value& receiver)> address;
        uint8_t size_and_sign = 0;
        uint8_t semantic_index = 0;
    };
    void register_property_member(uint64_t field_id, cpp_member_accessor accessor);
    // Chain-aware like the getter/setter ids
    inline const cpp_member_accessor* get_property_member_accessor(uint64_t field_id) const;

    // A bound data member's in-place lane (detail/host_member.hpp); chain-aware like the accessors. Registering bumps the
    // method epoch, so every cached hit refills.
    void register_host_member_lane(uint64_t field_id, std::shared_ptr<const detail::host_member_lane> lane);
    inline const detail::host_member_lane* host_member_lane_for(uint64_t field_id) const;
    // The bound C++ type has a vtable: its objects carry their dynamic type in their first word
    void set_cpp_polymorphic(bool polymorphic) { cpp_polymorphic_ = polymorphic; }
    bool cpp_polymorphic() const { return cpp_polymorphic_; }

    bool is_transparent_wrapper() const { return is_transparent_wrapper_; }

    inline script_value unwrap(script_value& wrapper_value) const;

    inline void set_unwrap_function(std::function<script_value(script_value&, engine*)> fn);

    // The value the script archives write in place of an object of this class: a bound C++ vector's elements
    using archive_form_function = script_value (*)(const script_value& object, const class_definition& cls, engine* eng);
    void set_archive_form(archive_form_function fn) { archive_form_ = fn; }
    archive_form_function archive_form() const { return archive_form_; }

    // Cross-engine cloner for host objects whose internal state holds an engine* (e.g., jai_spider::database).
    // Stored in an engine-owned side table so class_definition pays 0 bytes when unused.
    using engine_clone_function = std::function<std::shared_ptr<void>(const void* original, engine* target_eng)>;
    void set_clone_by_copy(bool enabled) noexcept { clone_by_copy_ = enabled; }
    bool is_clone_by_copy() const noexcept { return clone_by_copy_; }
    void set_engine_clone_function(engine_clone_function fn);
    bool has_engine_clone_function() const noexcept;
    std::shared_ptr<void> clone_object_for_engine(const void* original, engine* target_eng) const;

    const std::string& get_name() const { return name_; }
    // the name's view in the engine's interned table, looked up once (instances and handles name their type by it)
    std::string_view interned_name() const { intern_name_once(); return interned_name_; }
    uint64_t interned_name_id() const { intern_name_once(); return interned_name_id_; }
    void intern_name_once() const {
        if (interned_name_.data() == nullptr && engine_) { intern_name(); }
    }
    void intern_name() const;
    uint64_t get_type_id() const { return type_id_; }

    // Auto-registration lifecycle: base_class<B>() registers an unregistered
    // property_owner base under its C++ identity so the chain edge always exists;
    // a later explicit dynamic_binder for the same type ADOPTS this definition and
    // renames it (registration phase — no live instances carry the old identity).
    bool auto_registered() const { return auto_registered_; }
    void set_auto_registered(bool v) { auto_registered_ = v; }
    void rename(const std::string& name, uint64_t type_id);
    bool has_live_instances() const;
    // A script class a pure method (R name(params) = 0;) leaves abstract: the raise a construction of it makes; empty for one it constructs
    const std::string& abstract_text() const noexcept { return abstract_text_; }
    void set_abstract_text(std::string text) { abstract_text_ = std::move(text); }
    // The registered instances, weakly (a walk that can run script takes this snapshot first): the standalone ones in the order they
    // became standalone, then the elements of the class's boxed arrays, array by array (reflect::instances' order)
    inline std::vector<weaker_ptr<class_instance>> registered_instances() const;

    // Reflection surface (docs/site/guide/12-reflection.html): dynamic_binder marks host-backed classes;
    // the generation counter bumps on every redefinition so tools poll one integer and
    // re-query only when it moved (the live-query/recapture model).
    bool cpp_backed() const { return cpp_backed_; }
    void set_cpp_backed(bool v) { cpp_backed_ = v; }
    // A host class whose bound methods the strict checker holds to their C++ signatures: arity, argument kinds and
    // the declared result (dynamic_binder::strict_signatures)
    bool strict_signatures() const { return strict_signatures_; }
    void set_strict_signatures(bool v) { strict_signatures_ = v; }
    // A host class no script class derives from (dynamic_binder::final): the checker refuses the derivation at load, and the class
    // declaration when it runs, on both backends
    bool is_final() const { return final_; }
    void set_final(bool v) { final_ = v; }
    // A host class's direct call lane for a bound method (the vm's exec_call_method): the same body on the receiver's
    // C++ object, reached without minting a bound method. It declines (false) any argument shape it does not take,
    // and the ordinary call runs instead; what it throws raises as the ordinary call's would.
    using native_method = bool (*)(void* self, const script_value& receiver, const script_value* args, size_t argc, script_value& out);
    // a lane the binder derives from a bound method's C++ signature: the same conversions on the method it bound (state), one per name.
    // The arguments are the caller's own temporaries: a lane may move one out (a reference parameter must not point into a buffer the
    // host's callbacks can move)
    using native_lane = bool (*)(const void* state, void* self, const script_value& receiver, script_value* args, size_t argc, script_value& out);
    struct native_entry {
        native_method plain = nullptr;
        native_lane lane = nullptr;
        std::shared_ptr<const void> state;
        bool operator()(void* self, const script_value& receiver, script_value* args, size_t argc, script_value& out) const {
            return plain ? plain(self, receiver, args, argc, out) : lane(state.get(), self, receiver, args, argc, out);
        }
    };
    void add_native_method(uint64_t id, native_method fn);
    // An overload's claim on a call: every argument is exactly its parameter's kind (an int for an integral parameter in range,
    // a float for a floating one, a bool, a string). A call exactly one overload claims is the one the ordinary call's scorer
    // picks with cost 0; a call no overload or several claim takes the ordinary call.
    using native_exact = bool (*)(const script_value* args, size_t argc);
    struct native_overload {
        native_lane lane = nullptr;
        std::shared_ptr<const void> state;
        native_exact exact = nullptr;
    };
    using native_overload_set = std::vector<native_overload>;
    // Every binding of the name with a lane joins its set; one binding without a lane (a guarded method, another parameter
    // kind) withdraws the name's lane for good
    void add_native_lane(uint64_t id, native_lane fn, std::shared_ptr<const void> state, native_exact exact = nullptr);
    void withdraw_native_lane(uint64_t id);
    inline bool has_native_methods() const noexcept;
    const native_entry* find_native_method(uint64_t id) const {
        auto it = native_methods_.find(id);
        return it == native_methods_.end() ? nullptr : &it->second;
    }
    // Moves on every change to the native lanes (and on extend) to a value unique in the engine, so a call site that
    // cached an entry of this class can never match a recycled class_definition at the same address
    uint64_t native_stamp() const noexcept { return native_stamp_; }
    inline void restamp_native_methods();
    uint64_t reflection_generation() const { return reflection_generation_; }
    // The C++ identity behind a host-backed class (nullptr for script classes) — lets
    // reflection reach the type_registry schema (property kinds: field/observable/signal)
    const std::type_info* cpp_type() const { return cpp_type_; }
    // sizeof the bound C++ type: the bytes its by-value members lie in (0: none bound)
    void set_cpp_size(size_t a_size) { cpp_size_ = a_size; }
    size_t cpp_size() const { return cpp_size_; }
    void set_cpp_type(const std::type_info* t) { cpp_type_ = t; }

	// Engine-local native base edges. Registration preserves the C++ cast before
	// erasing the pointer; transitive casts compose edges without heap allocation.
	template<typename Derived, typename Base>
	void add_cpp_base_cast() {
		const std::type_index base{typeid(Base)};
		for (const auto& edge : cpp_base_casts_) {
			if (edge.base == base) {
				return;
			}
		}
		cpp_base_casts_.push_back({base, +[](void* pointer) -> void* {
			return static_cast<Base*>(static_cast<Derived*>(pointer));
		}});
	}

	inline void* adjust_cpp_pointer(void* pointer, const std::type_info& target) const;

    // Field DECLARATION order, this class's own fields (instance fields first, then
    // statics, each in source order) — replaced wholesale on every (re)definition by
    // both backends' class-decl builders (same-commit twins). Required for reflection's
    // determinism contract: symbol ids are interning-order-dependent per engine, so
    // unordered_map iteration is not reproducible across engines or backends.
    inline void set_field_order(std::vector<uint64_t> order);
    const std::vector<uint64_t>& field_order() const { return field_order_; }

    // Creation order (the registry is a list in creation order; reflect::instances answers in it)
    inline std::vector<strong_ptr<class_instance>> live_instances() const;

    engine* get_engine() const { return engine_; }

    inline std::vector<std::string> get_property_names(bool include_inherited = true) const;

    // This class's own instance fields in declaration order (field_order_), then the fields a binder .property() added in
    // the order it added them, then any other in symbol order: the table's own order differs between standard libraries
    template <class F>
    void for_each_own_field_id(F&& visit) const {
        size_t listed = 0;
        for (uint64_t id : field_order_) {
            if (field_defaults_.count(id)) { visit(id); ++listed; }
        }
        if (listed == field_defaults_.size()) { return; }
        auto unlisted = [&](uint64_t id) {
            return field_defaults_.count(id) && std::find(field_order_.begin(), field_order_.end(), id) == field_order_.end();
        };
        for (uint64_t id : bound_field_order_) {
            if (unlisted(id)) { visit(id); ++listed; }
        }
        if (listed == field_defaults_.size()) { return; }
        std::vector<uint64_t> rest;
        for (const auto& [id, value] : field_defaults_) {
            (void)value;
            if (unlisted(id) && std::find(bound_field_order_.begin(), bound_field_order_.end(), id) == bound_field_order_.end()) { rest.push_back(id); }
        }
        std::sort(rest.begin(), rest.end());
        for (uint64_t id : rest) { visit(id); }
    }

    inline bool is_subtype_of(const std::string& base_class_name) const;

    // === Script member access enforcement (public:/private:/protected: labels) ===
    // nonpublic_members_ holds ONLY the private/protected member ids THIS class declares
    // (fields, methods, statics). chain_has_nonpublic_ is the hot-path guard: true when
    // this class or any ancestor declares a nonpublic member — maintained eagerly at
    // class (re)definition and parent wiring, propagated down through derived_classes(),
    // so the common all-public case costs one bool load per member access.
    inline void set_nonpublic_members(std::unordered_map<uint64_t, access_level> members);

    bool chain_has_nonpublic() const { return chain_has_nonpublic_; }
    bool chain_hides_operator() const { return chain_hides_operator_; }   // one of those members is an operator, a conversion or hash()

    // Walks the inheritance chain for the class DECLARING member_id as nonpublic.
    // nullptr = the member is public everywhere (or unknown — access checks pass).
    inline const class_definition* find_nonpublic_declarer(uint64_t member_id, access_level& level_out) const;

    bool derives_from(const class_definition* base) const {
        if (this == base) return true;
        for (const auto& parent : parent_classes_) {
            if (parent && parent->derives_from(base)) return true;
        }
        return cpp_base_class_ && cpp_base_class_->derives_from(base);
    }

    // The code of this class reaches the private members `declarer` declares: it is the class, derives from it, or is declared in one that does
    inline bool reaches_private_of(const class_definition* declarer) const;

    inline void refresh_access_chain_flag();

    using copy_function = std::function<std::shared_ptr<void>(const void*)>;

    // runs_host_code: a copy a parallel body makes needs the constructors' mark, which the registration that follows sets (construction_mark)
    void set_copy_function(copy_function copier, bool runs_host_code = true);

    bool has_copy_function() const {
        return copy_function_ != nullptr;
    }

    // How a rollback puts back the C++ object of a value class the library binds (random, pair): the state it copies aside, and the script
    // values the object holds, captured as fields are. A host's class has none: its C++ fields stay as they are
    struct rollback_rule {
        std::shared_ptr<void> (*copy)(const void* object) = nullptr;
        void (*restore)(void* object, void* copied) = nullptr;
        script_value* (*cell)(void* object, size_t index) = nullptr;   // null past the last
        size_t (*bytes)(const void* object) = nullptr;
    };
    void set_rollback_rule(const rollback_rule* rule) noexcept { rollback_rule_ = rule; }
    // A script class built on one of them goes by its C++ base's
    const rollback_rule* get_rollback_rule() const {
        if (!is_script_class()) { return rollback_rule_; }
        const auto base = find_cpp_base_class();
        return base ? base->rollback_rule_ : nullptr;
    }

    // 'nocopy class': instances refuse by-value copies, like a deleted C++ copy constructor.
    // Inherited: a class derived from a nocopy class is nocopy, and so is a script class over
    // a C++ base that has no copy function (a deleted copy constructor reads the same way).
    // Consulted on every object copy, so the chain verdict is memoized against method_epoch_,
    // which every base-class change and hot reload cascades into derived classes.
    inline void nocopy(bool value);
    inline bool nocopy() const;

    // The argument counts at which a parallel body may not call a host method, a bit each, the last for 63 and more. An overload
    // bound jai::serial refuses the name's non-const overloads (a const getter of the same name stays parallel), or every one when it
    // is const itself; one with no mark in a strict_parallel engine refuses its own count, which an overload beside it may share
    struct refused_arities {
        uint64_t serial = 0;
        uint64_t unmarked = 0;
    };
    const refused_arities* refused_method(uint64_t name_id) const {
        const auto found = refused_methods_.find(name_id);
        return found != refused_methods_.end() ? &found->second : nullptr;
    }
    // Why a parallel body may not call the static method the name finds here or in a base; parallel: it may
    parallel_mark static_method_mark(uint64_t name_id);
    // A bound host method's overloads by script arity, and whether each takes a const receiver (a const member function, a
    // const T& self): a parallel chunk runs a non-const one only over an object it owns
    struct host_overload {
        size_t arity = 0;   // SIZE_MAX: any
        bool is_const = false;
        bool takes(size_t argc) const { return arity == SIZE_MAX || arity == argc; }
        uint64_t arity_bits() const { return arity == SIZE_MAX ? ~uint64_t(0) : uint64_t(1) << std::min<size_t>(arity, 63); }
    };
    void note_host_overload(uint64_t name_id, size_t arity, bool is_const) { host_overloads_[name_id].push_back({ arity, is_const }); }
    // Works out refused_method from what the name binds now: a catch-all alone, else its typed overloads
    void settle_refused_method(uint64_t name_id, const cpp_overload_entry* catch_all);
    const std::vector<host_overload>* host_overloads(uint64_t name_id) const {
        const auto found = host_overloads_.find(name_id);
        return found != host_overloads_.end() ? &found->second : nullptr;
    }
    // Whether a parallel body may construct, copy and destroy the class, and any script class over it: its constructors' marks (engine::settle_function_mark)
    void construction_mark(parallel_mark mark);
    parallel_mark construction_mark() const { return construction_mark_; }
    // The first host class in the chain whose constructors a parallel body may not call; null: it may construct, copy and destroy the class
    const class_definition* refused_level() const;
    // Its text, for a class that has one
    std::string construction_refusal(std::string_view what) const;

    inline std::shared_ptr<void> copy_object(const void* src) const;

    struct method_metadata {
        bool is_virtual = false;
        access_level access = access_level::public_access;
        size_t vtable_index = 0;
    };

    inline void set_method_metadata(std::string_view name, const method_metadata& metadata);

    inline const method_metadata* get_method_metadata(std::string_view name) const;

    inline method_metadata* get_method_metadata_mutable(std::string_view name);

    struct method_info {
        std::shared_ptr<class_definition> owner_class;
        method_metadata* metadata;
    };

    inline method_info find_method(std::string_view name);
    // Every base in declaration order, each one's own bases before the next (get_method's order)
    inline method_info find_inherited_method(uint64_t name_id, std::string_view name);

    // Structural identity for hot reload: the class_decl subtree serialized WITHOUT
    // source locations (detail::structural_node_key). Exact compare — no collision
    // risk — and comment/whitespace/line-shift edits still match. Stored lazily by the
    // backends after each redefinition; empty = no key yet (first definition).
    const std::vector<uint8_t>& structural_key() const { return structural_key_; }
    inline void set_structural_key(std::vector<uint8_t> key, size_t member_count, size_t base_count);
    // O(1) discriminators — only walk the new AST when these already agree.
    inline bool structural_key_shape_matches(size_t member_count, size_t base_count) const;
    // Deterministic fast-path observability (tests assert this instead of wall-clock).
    size_t identical_redefinitions() const { return identical_redefinitions_; }

    // new_field_defaults are the class's defaults exactly as a first declaration stores them (a field with an initializer holds
    // a placeholder its initializer fills per instance); migration_values are what each initializer evaluated to at the reload,
    // the values a live instance's added, reset or retyped fields take
    // The live instances migrate in three steps: every one takes the new fields' placeholders and converts its retyped fields;
    // initialize_instances then runs the initializers the instances need, and its error or a throw it leaves in flight ends the
    // redefinition there, for the caller to undo; then every instance runs the class's migrate hook and drops the fields the
    // class no longer declares. reload_resets: per migrated instance, in the order the migration took them (the class's own as
    // created, then each derived class's), the fields migrate_fields calls fresh
    using reload_resets = std::vector<std::pair<weaker_ptr<class_instance>, std::vector<uint64_t>>>;
    inline checked_result<void> redefine_class(const std::unordered_map<uint64_t, script_value>& new_field_defaults,
                        const std::unordered_map<uint64_t, script_value>& migration_values,
                        const std::unordered_map<uint64_t, script_value>& new_methods,
                        const std::unordered_map<uint64_t, script_value>& new_static_methods,
                        engine* engine_ref,
                        bool structurally_identical = false,
                        const std::function<void()>& discard_unwinding = {},
                        const std::function<checked_result<void>(const reload_resets&)>& initialize_instances = {});

    // A reloaded base's live derived instances migrate against the chain's defaults, the base's reload values over them, and
    // once the redefinition stands drop the fields their chain no longer declares
    inline void update_instances_from_base(const std::unordered_map<uint64_t, script_value>& base_migration_values, reload_resets& resets);
    inline void finish_instances_from_base();
    // the live instances of every class derived from this one, at every depth: a reload's hook migrates their part of it too
    inline void collect_derived_instances(std::vector<weaker_ptr<class_instance>>& out) const;
    // one instance's hot_reload_migrate: a failure goes to the engine's script-error handler and the reload goes on
    void run_migrate_hook(script_value instance_value, const script_value& hook, engine* engine_ref, const std::function<void()>& discard_unwinding);

    // Parallel workers construct and copy instances: registry mutations serialize on the
    // engine's region lock while a region runs (a never-taken branch otherwise).
    inline std::unique_lock<std::mutex> registry_lock() const;

    // An instance its caller owns: the registry's last, or while a region runs its chunk's to keep till the join
    inline void register_live_instance(class_instance* live);
    inline JAI_NOINLINE void register_live_instance_in_region(class_instance* live);
    inline void register_instance(class_instance& live);

    // The join (main thread, region over: the plain unlocked path): a worker's surviving instance
    inline void register_instance_after_region(class_instance& live, const detail::fault_injection* faults = nullptr);

    // O(1) unlink, called from ~class_instance (and a re-class). An instance never registered skips without the lock, and one a chunk
    // keeps leaves the chunk's list; a link is only ever changed under the lock while a region runs, so a neighbour cannot move under it.
    inline void unregister_instance(class_instance* instance);
    inline JAI_NOINLINE void unregister_instance_in_region(class_instance* instance);

private:
    inline void unlink_instance(class_instance& instance) noexcept;
    // Internal sandbox/rollback hooks & registry splice helpers (accessible only to engine & sandbox_frame)
    static constexpr uint8_t k_rollback_destroy_hook = 1;
    static constexpr uint8_t k_rollback_create_hook = 2;
    static constexpr uint8_t k_rollback_update0_hook = 4;
    static constexpr uint8_t k_rollback_update1_hook = 8;
    inline uint8_t rollback_hook_mask() const;
    inline bool has_rollback_hooks() const;
    inline const script_value* own_method_ptr(uint64_t id) const noexcept {
        auto it = methods_.find(id);
        return it != methods_.end() ? &it->second : nullptr;
    }
    inline bool own_method_has_arity(uint64_t id, size_t arity) const noexcept;
    class_instance* registry_head() const noexcept { return registry_head_; }
    class_instance* registry_tail() const noexcept { return registry_tail_; }
    std::shared_ptr<class_definition> cpp_base_class() const noexcept { return cpp_base_class_; }
    inline void register_live_instance_after(class_instance* after, class_instance* live) noexcept;
    inline void register_live_instance_before(class_instance* before, class_instance* live) noexcept;

    std::string name_;
    mutable std::string_view interned_name_;
    mutable uint64_t interned_name_id_ = UINT64_MAX;
    uint64_t type_id_;
    bool auto_registered_ = false;
    bool cpp_backed_ = false;
    bool strict_signatures_ = false;
    bool final_ = false;
    bool clone_by_copy_ = false;
    std::unordered_map<uint64_t, native_entry> native_methods_;
    std::unordered_set<uint64_t> native_lane_names_;   // names a binding without a lane withdrew
    std::unordered_map<uint64_t, std::shared_ptr<native_overload_set>> native_overload_sets_;
    uint64_t native_stamp_ = 0;
    uint64_t reflection_generation_ = 0;
    std::vector<uint64_t> field_order_;
    std::vector<uint64_t> bound_field_order_;
    const std::type_info* cpp_type_ = nullptr;
    size_t cpp_size_ = 0;
	struct cpp_base_cast {
		std::type_index base;
		void* (*adjust)(void*);
	};
	std::vector<cpp_base_cast> cpp_base_casts_;
    type_info_ptr type_info_;
    engine* engine_ = nullptr;
    std::unordered_map<uint64_t, script_value> methods_;
    std::unordered_map<uint64_t, std::vector<size_t>> method_arities_;
    std::unordered_map<uint64_t, cpp_overloads_by_arity> cpp_method_overloads_;
    std::unordered_map<uint64_t, std::vector<std::shared_ptr<function_decl>>> method_overloads_;
    bool coroutine_methods_ = false;

    struct overload_cache_key {
        uint64_t name_id;
        size_t arity;
        bool operator==(const overload_cache_key& other) const noexcept {
            return name_id == other.name_id && arity == other.arity;
        }
    };
    struct overload_cache_hash {
        size_t operator()(const overload_cache_key& k) const noexcept {
            return std::hash<uint64_t>{}(k.name_id ^ (static_cast<uint64_t>(k.arity) << 32));
        }
    };
    mutable std::unordered_map<overload_cache_key, std::shared_ptr<function_decl>, overload_cache_hash> overload_resolution_cache_;

    std::unordered_map<uint64_t, script_value> static_methods_;
    std::unordered_map<uint64_t, std::vector<std::shared_ptr<function_decl>>> static_method_overloads_;
    std::unordered_set<uint64_t> const_statics_;
    std::unordered_map<uint64_t, std::vector<param_type_info>> static_method_params_;
    std::unordered_map<uint64_t, script_value> field_defaults_;
    std::unordered_map<uint64_t, type_info_ptr> field_declared_types_;
    mutable std::vector<type_info_ptr> slot_declared_types_;   // per field slot, the chain walk's answer under slot_declared_epoch_
    mutable uint64_t slot_declared_epoch_ = UINT64_MAX;
    bool declared_types_dirty_ = false;
    std::optional<std::set<uint64_t>> reparented_from_fields_;   // the whole chain's field ids before the last chain change
    std::unordered_map<uint64_t, script_value> static_field_values_;
    friend class engine;
    friend struct sandbox_detail::sandbox_frame;
    std::unordered_set<uint64_t> static_fields_;
    std::unordered_map<uint64_t, type_info_ptr> static_declared_types_;
    std::vector<std::shared_ptr<class_definition>> parent_classes_;
    mutable std::unordered_map<uint64_t, script_value> all_field_defaults_cache_;
    uint64_t defaults_version_ = 1;                       // bumps with every defaults-cache invalidation (own class)
    // Instance plan: the chain's merged defaults as (slot, value) in slot order, so
    // create_instance is one resize + one cell copy per slot instead of three hashes
    // and an enforcing store per field. Valid while every class in the chain keeps the
    // defaults_version_ it was built under (chain_defaults_version sums them).
    mutable std::vector<std::pair<uint32_t, script_value>> instance_plan_;
    mutable uint64_t instance_plan_version_ = 0;
    mutable bool instance_plan_absent_ = false;   // the version's verdict was no plan (the slow construction path)
    mutable std::vector<std::pair<uint32_t, script_value>> instance_blank_;   // a chain without a plan: every slot in order before an initializer ran
    mutable bool instance_plan_dense_ = false;    // the plan covers every slot in order: an instance's cells are made from it (create_instance)
    mutable bool instance_plan_counts_ = false;   // a copy of one of its values counts a node every instance shares
    mutable bool field_defaults_cache_valid_ = false;
    std::unordered_set<uint64_t> field_accessor_ids_;   // see set_field_accessor_ids
    // Flat-field slot registry (tier-1 flat classes): APPEND-ONLY — a field id keeps
    // its slot for the class's lifetime (re-added fields REUSE their retired slot), so
    // instance storage never re-indexes across hot reloads. Slot existence is NOT
    // liveness (get_all_field_defaults is); ensure_field_slots walks the chain
    // base-first, so first-build slot order ≈ declaration order.
    mutable std::unordered_map<uint64_t, uint32_t> field_slots_;
    mutable std::vector<uint64_t> slot_to_field_;
    mutable std::vector<uint8_t> cpp_property_slots_;   // see slot_is_cpp_property
    mutable bool has_cpp_property_slots_ = false;
    mutable std::vector<uint8_t> user_accessor_slots_;   // see slot_is_plain_field
    mutable bool has_user_accessor_slots_ = false;
    mutable detail::copied_atomic<bool> field_slots_current_{false};   // re-walk the chain on next query
    mutable detail::uncopied_atomic_flag field_slots_building_;
    mutable bool destructor_tree_cached_ = false;
    mutable uint16_t copy_facts_ = 0;   // in the destructor fact's padding: the class keeps its layout
    mutable uint8_t copy_care_ = 0;     // copy_care's answer while copy_facts_ holds copy_fact_care
    mutable uint64_t destructor_tree_epoch_ = UINT64_MAX;
    mutable script_value null_field_value_;
    mutable uint64_t to_bool_memo_epoch_ = UINT64_MAX;
    mutable uint64_t destructor_id_ = 0;
    mutable bool may_define_to_bool_ = true;
    mutable uint64_t assign_memo_epoch_ = UINT64_MAX;
    mutable uint64_t script_assign_id_ = 0;
    mutable bool assigns_members_ = false;

    class_type class_type_;
    std::unordered_map<uint64_t, access_level> nonpublic_members_;
    bool chain_has_nonpublic_ = false;
    bool chain_hides_operator_ = false;

    std::shared_ptr<class_definition> cpp_base_class_;
    script_slot_hooks script_slot_hooks_;
    bool extended_ever_ = false;
    // the script_extensible slot's offset in this class's objects, measured on the first plain wrapper asked (atomic: workers
    // may ask first)
    mutable detail::copied_atomic<int32_t> wrapper_slot_offset_{INT32_MIN};

    std::unordered_map<uint64_t, uint64_t> property_setter_ids_;
    std::unordered_map<uint64_t, uint64_t> property_getter_ids_;
    std::unordered_set<uint64_t> read_only_property_ids_;
    std::unordered_set<uint64_t> transient_getter_ids_;
    declared_property_saved declared_property_saved_;
    std::unordered_map<uint64_t, cpp_member_accessor> property_member_accessors_;
    std::unordered_map<uint64_t, std::shared_ptr<const detail::host_member_lane>> host_member_lanes_;
    bool cpp_polymorphic_ = false;

    bool has_property_getters_ = false;

    // See method_epoch(): per-call-site inline-cache validity stamp
    uint64_t method_epoch_ = 1;
    std::string abstract_text_;   // set where the class (or a base) is declared: detail::refresh_abstract_texts
    unit_stamp unit_{};   // the unit and execution of the class declaration: field initializers resolve in it
    uint64_t generic_stamp_ = 0;
    nested_type_map nested_types_;
    std::unordered_map<uint64_t, std::vector<generic_method_instance>> generic_method_instances_;
    uint64_t field_shape_epoch_ = 1;   // see field_shape_epoch()

    // Destructor probe memo (see create_instance): valid while dtor_memo_epoch_
    // matches method_epoch_. mutable: create_instance is the hot mint path.
    mutable uint64_t dtor_body_epoch_ = 0;
    mutable const script_value* dtor_body_ = nullptr;
    mutable uint64_t dtor_memo_epoch_ = 0;   // method_epoch_ starts at 1 => first mint fills
    mutable std::vector<const class_definition*> construction_order_;
    mutable uint64_t construction_order_epoch_ = 0;
    // Bit 4 = chain declares script destructor; bits 0..3 = rollback hook mask (single byte load in allocate_instance).
    static constexpr uint8_t k_has_script_dtor_flag = 16;
    mutable uint8_t dtor_and_hook_mask_ = 0;
    JAI_NOINLINE void refresh_dtor_and_hook_mask() const;
    uint8_t compute_rollback_hook_mask(engine& eng) const;

    bool is_transparent_wrapper_ = false;
    std::function<script_value(script_value&, engine*)> unwrap_function_;
    archive_form_function archive_form_ = nullptr;

    copy_function copy_function_;
    const rollback_rule* rollback_rule_ = nullptr;
    bool nocopy_ = false;
    parallel_mark construction_mark_ = parallel_mark::parallel;
    bool clone_function_registered_ = false;   // engine_ holds an engine_clone_function for this class
    bool unguarded_host_copy_ = false;         // copy_function_ runs host code and nothing asks the mark first (guard_copies)
    std::unordered_map<uint64_t, refused_arities> refused_methods_;
    std::unordered_map<uint64_t, parallel_mark> refused_static_methods_;
    std::unordered_map<uint64_t, std::vector<host_overload>> host_overloads_;
    mutable detail::copied_atomic<bool> identity_key_warned_{false};
    mutable bool nocopy_memo_ = false;
    mutable uint64_t nocopy_memo_epoch_ = 0;

    std::unordered_map<uint64_t, method_metadata> method_metadata_;

    // The live instances, linked through themselves in creation order (an instance unlinks itself as it dies)
    class_instance* registry_head_ = nullptr;
    class_instance* registry_tail_ = nullptr;
    size_t registry_count_ = 0;

    std::vector<std::weak_ptr<class_definition>> ever_derived_;   // each class that names this one as a base, or did until a reload gave it others

    std::vector<uint8_t> structural_key_;
    size_t key_member_count_ = 0;
    size_t key_base_count_ = 0;
    size_t identical_redefinitions_ = 0;

    // flat_value_semantics() cache + recursion internals (class_registry.cpp)
    mutable bool flat_value_cached_ = false;
    mutable uint64_t flat_value_epoch_ = 0;
    mutable bool flat_host_cached_ = false;
    mutable uint64_t flat_host_epoch_ = UINT64_MAX;
    bool flat_value_semantics_impl(std::vector<const class_definition*>& in_progress, bool host_values = false) const;
    mutable std::vector<uint32_t> handle_slots_cached_;
    mutable std::vector<uint32_t> string_slots_cached_;
    mutable uint64_t string_slots_epoch_ = 0;
    mutable uint64_t handle_slots_epoch_ = 0;
    type_info* handle_type_ = nullptr;
    bool flat_field_type(const type_info_ptr& t, std::vector<const class_definition*>& in_progress, bool host_values = false) const;
    // mode 0: a destructor runs; 1: a destructor or a user copy constructor; 2: a user copy constructor; 3: the tree can
    // hold a function or a coroutine (copy_fact's mode 4 is the chain's copy constructor or mode 3); 4: the tree can hold an object that
    // refuses a copy; 6: end_runs_destructor; 7: store_runs_script
    bool level_runs(uint8_t mode) const;
    const class_definition* find_copy_constructor_level() const;
    // the copy facts known under destructor_tree_epoch_ (copy_fact_* bits): a known bit, then its answer
    static constexpr uint16_t copy_fact_tree = 1, copy_fact_ctor_tree = 4, copy_fact_level = 16, copy_fact_callable = 64, copy_fact_care = 256,
                              copy_fact_inline = 1024, copy_fact_end = 4096, copy_fact_store = 16384;
    bool copy_fact(uint16_t fact, uint8_t mode) const;
    bool fact_or_unprimed(uint16_t fact, uint8_t mode) const;
    bool inline_layout_fits() const;   // inline_eligible's walk (inline_values.cpp)
    mutable std::vector<value_leaf> value_leaves_;
    mutable uint64_t value_leaves_epoch_ = UINT64_MAX;
    // value_leaves' walk: appends this class's leaves to a_out, false when it is no value class (a_out's tail is then the caller's to drop)
    bool value_layout_fits(std::vector<value_leaf>& a_out, std::vector<const class_definition*>& a_in_progress) const;

    inline void recompute_property_getters(const std::unordered_map<uint64_t, script_value>& new_methods, engine* engine_ref);

    inline void store_field_defaults(const std::unordered_map<uint64_t, script_value>& new_field_defaults, engine* engine_ref);

    element_array_list element_arrays_;   // last: no member a hot path reads moves for it
};

// Out-of-line class_instance implementations (need class_definition to be complete)

inline script_value* class_instance::find_field_value(uint64_t id) {
    if (class_def_) {
        const uint32_t slot = class_def_->field_slot(id);
        if (slot != class_definition::k_no_field_slot) {
            if (slot >= flat_fields_.size()) {
                return nullptr;
            }
            return flat_fields_.present_cell(slot);
        }
    }
    return nullptr;
}

inline const script_value* class_instance::find_field_value(uint64_t id) const {
    return const_cast<class_instance*>(this)->find_field_value(id);
}

inline const script_value* class_instance::find_script_field_value(uint64_t id) const {
    if (class_def_) {
        const uint32_t slot = class_def_->field_slot(id);
        if (slot != class_definition::k_no_field_slot && class_def_->slot_is_cpp_property(slot)) { return nullptr; }
    }
    return find_field_value(id);
}

inline bool class_instance::is_script_class() const {
    return class_def_ && class_def_->is_script_class();
}

inline bool class_instance::is_cpp_class() const {
    return class_def_ && class_def_->is_cpp_class();
}

} // namespace jai

#ifdef JAISCRIPT_ENGINE_BODIES_AFTER_CLASS_DEFINITION
#undef JAISCRIPT_ENGINE_BODIES_AFTER_CLASS_DEFINITION
#include "engine_impl.hpp"
#include "conversion_registry_templates.hpp"
#include "value_impl.hpp"
#endif

#endif // __JAISCRIPT_CORE_CLASS_DEFINITION_HPP__
