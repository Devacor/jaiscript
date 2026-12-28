#pragma once

#ifndef __JAISCRIPT_DETAIL_PARALLEL_TRANSFORM_HPP__
#define __JAISCRIPT_DETAIL_PARALLEL_TRANSFORM_HPP__

// parallel_transform.
// A body either satisfies the parallel contract or ERRORS — never silent-serial.
// Everything here constructs lazily inside the first parallel_transform call; the engine
// keeps one execution context per worker, which every parallel statement runs in, and per
// statement what is its own (its verdict, its bound functions, their compiled code). Outside an active region
// the engine carries exactly one extra null-pointer test on the (cold, allocation-path)
// engine::execution_limits() accessor — the zero-concurrency-cost-outside-parallel
// invariant; sequential paths never touch any of this.

#include <jaiscript/core/checked_result.hpp>
#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/alias_slot_marks.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/fault_injection.hpp>
#include <jaiscript/detail/object_borrow.hpp>
#include <jaiscript/detail/parallel_schedule.hpp>
#include <jaiscript/thread_pool.hpp>
#include <atomic>
#include <cassert>
#include <map>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <array>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai {
    class class_instance;
    class ast_node;
    class engine;
    class environment;
    class execution_backend;
    class function_decl;
    class identifier_expr;
    class statement;
    struct parameter;
    class parallel_for_stmt;
    class type_info;
    struct script_defined_function;
    struct function_overload_set;
    class variable_decl;
    class range_for_stmt;
    struct local_alias_home;
}

namespace jai::detail {

    class parameter_storage;
    struct name_standpoint;

    // Thread -> per-worker limits table, installed on the engine only while a region's
    // workers are running (read-only during the region; built/torn down single-threaded).
    // engine::execution_limits() consults it so EVERY charge site — backends, shared
    // builtin methods, value clone/cell factories, environment growth — redirects to the
    // calling worker's own accounting without any per-site changes.
    // The C++ object of a serial-only class's instance that died on a region chunk, released by the join: element is the
    // element the chunk was running (SIZE_MAX outside one)
    struct deferred_release {
        size_t element = SIZE_MAX;
        script_value value;
    };
    // The join's release of every chunk's deferred objects on the calling thread: element order, then the order they died in
    void release_deferred_in_order(const std::vector<std::vector<deferred_release>*>& lists);
    // What a chunk made that its class lists. Each one's links in its class's list name this list and its place in it until the join,
    // so it takes itself out as it dies and its block is free at once; the join lists the survivors in element order (the serial
    // loop's), whichever worker ran the element. Only the chunk's thread touches the list while the region runs
    region_links<class_instance> region_links_of(class_instance& made) noexcept;
    region_links<script_array::class_record> region_links_of(script_array::class_record& made) noexcept;
#ifndef NDEBUG
    bool region_runs(const engine* owner) noexcept;
#endif
    template <typename Made>
    class region_list {
    public:
        struct entry {
            size_t element;
            Made* made;   // null: it died
        };
        region_list() = default;
        region_list(const region_list&) = delete;
        region_list& operator=(const region_list&) = delete;
        ~region_list() { clear(); }
        void park(size_t element, Made& made) {
#ifndef NDEBUG
            if (entries_.empty()) { chunk_ = std::this_thread::get_id(); }
#endif
            const region_links<Made> links = region_links_of(made);
            assert(!links.list && !links.place && "what a chunk made stands in a list already");
            entries_.push_back({ element, &made });
            links.list = reinterpret_cast<Made*>(this);
            links.place = reinterpret_cast<Made*>(static_cast<uintptr_t>(entries_.size() - 1));
        }
        // made stands in no list of its class; one in no chunk's list either is left as it is
        static void leave(Made& made, [[maybe_unused]] const engine* owner) noexcept {
            const region_links<Made> links = region_links_of(made);
            region_list* const list = reinterpret_cast<region_list*>(links.list);
            if (!list) { return; }
            assert((list->chunk_ == std::this_thread::get_id() || !region_runs(owner)) && "what one chunk made leaves its list on another");
            std::vector<entry>& entries = list->entries_;
            entries[static_cast<size_t>(reinterpret_cast<uintptr_t>(links.place))].made = nullptr;
            while (!entries.empty() && !entries.back().made) { entries.pop_back(); }
            links.list = links.place = nullptr;
        }
        void clear() noexcept {   // the survivors stand in no list
            for (const entry& held : entries_) {
                if (!held.made) { continue; }
                const region_links<Made> links = region_links_of(*held.made);
                links.list = links.place = nullptr;
            }
            entries_.clear();
        }
        bool empty() const noexcept { return entries_.empty(); }
        size_t size() const noexcept { return entries_.size(); }
        const entry& operator[](size_t at) const noexcept { return entries_[at]; }
    private:
        std::vector<entry> entries_;
#ifndef NDEBUG
        std::thread::id chunk_;
#endif
    };
    struct region_births {
        region_list<class_instance> instances;            // constructed or copied
        region_list<script_array::class_record> arrays;   // of class values
    };
    struct release_machine;
    // What a failing destructor on a chunk reported: the join reports it in element order
    struct deferred_report {
        size_t element = SIZE_MAX;
        std::error_code code;
        std::string message;
    };
    // What print wrote on a chunk: the join writes it to the engine's output in element order, up to the first failing element
    struct deferred_output {
        size_t element = SIZE_MAX;
        std::string text;
    };

    // A chunk's copy of a builtin formatter and the chunk's own literal entry for it (an engine::format_literal_row)
    struct format_literal_alias {
        const void* copy = nullptr;
        const void* row = nullptr;
    };

    struct parallel_region_table {
        struct entry {
            std::thread::id id;
            execution_limits* limits = nullptr;
            region_births* births = nullptr;   // where what this chunk makes stands, in no list of its class
            // A script destructor that runs on this thread runs on the chunk's own backend in its method sandbox (the barrier
            // admitted every destructor the region can run); what a failing one reports waits for the join
            execution_backend* backend = nullptr;
            const std::shared_ptr<environment>* definition_env = nullptr;
            std::vector<deferred_report>* deferred_reports = nullptr;
            // The script layers this chunk's hybrids adopt their host objects into, recorded by the join (the engine's map is shared)
            std::vector<std::pair<const void*, weaker_ptr<class_instance>>>* pending_script_layers = nullptr;
            // The C++ objects of serial-only classes that die on this chunk, released by the join; place names the element running
            std::vector<deferred_release>* deferred_releases = nullptr;
            const parallel_schedule_cursor* place = nullptr;
            // The shared objects this chunk reads through borrows (detail/object_borrow.hpp), swapped for handles by the join
            object_borrows* borrows = nullptr;
            // The parameter storage of the bound call this thread is in (engine::get_current_parameter_storage while a region runs)
            mutable parameter_storage* call_storage = nullptr;
            // engine::format_literal_for answers a chunk's copy of print or format with the chunk's own row
            const std::vector<format_literal_alias>* format_aliases = nullptr;
            std::vector<deferred_output>* deferred_outputs = nullptr;
            block_pool_set* block_pools = nullptr;   // what this chunk's values take their blocks from (engine::block_pools_here)
            release_machine* release = nullptr;      // where this chunk's deaths go once its native stack is low (engine::release_machine_here)
            std::unordered_set<script_map*>* keyed_maps = nullptr;   // the maps this chunk put a worker's copy into as a key (script_map::holds_worker_keys)
            size_t element() const noexcept { return place ? place->index : SIZE_MAX; }
        };
        std::vector<entry> entries;
        const std::vector<uint64_t>* refused_conversions = nullptr;   // the classes a conversion into which the region tried and left out
        const captured_arrays* arrays = nullptr;                      // those the region's lanes write
        const std::vector<std::pair<const void*, size_t>>* handle_objects = nullptr;   // the objects of handle elements, the walked arrays' first
        const std::vector<size_t>* handle_table = nullptr;                             // their hash (repeated_handle_object)
        size_t walked_handles = 0;

        execution_limits* find(std::thread::id tid) const noexcept {
            for (const auto& e : entries) {
                if (e.id == tid) { return e.limits; }
            }
            return nullptr;
        }
        const entry* find_entry(std::thread::id tid) const noexcept {
            for (const auto& e : entries) {
                if (e.id == tid) { return &e; }
            }
            return nullptr;
        }

    };

    // How a captured enclosing name is provisioned into the workers, decided at the
    // barrier from the LIVE value (admission only collects the touches):
    //   scalar   - plain per-worker copy (null/int/float/char/bool; bound primitives decode)
    //   string   - per-worker detached copy (a string's or a math vector's storage is shared under plain copy)
    //   borrow   - zero-copy view of the shared container (all-primitive content AND
    //              every body touch is a subscript read - the raw-read fast tier)
    //   snapshot - one per-worker detached deep copy at the barrier (everything else:
    //              non-primitive content or non-subscript uses such as iteration,
    //              read-only methods, whole-value reads)
    // written: an array the body writes as out[i], in_place: one it only reads, each through a worker's own node over the
    // program's elements (script_array::borrow_elements), which copies none; object: a class instance (or a handle to one) read
    // through a worker's own view - a detached copy of a value-class instance, a view sharing a C++ object - never written;
    // stream: a captured random, a per-worker copy drawing each element's own stream from one draw of the captured generator
    enum class parallel_capture_kind : int { scalar = 0, string = 1, borrow = 2, snapshot = 3, written = 4, object = 5, stream = 6, in_place = 7 };

    // Amortized admission verdict for one function body (keyed by body block pointer).
    // The graph snapshot records what the body needs provisioned per worker; entries are
    // re-verified against the live global environment at every region entry (hot reload
    // swaps function values; body-pointer equality is the staleness check).
    struct parallel_admission {
        bool admitted = false;
        // The walk judged a by-value element by the classes as they stood (their fields' declared types, their members'
        // reference parameters): the verdict holds while no class is defined and no class's shape moves
        bool class_typed = false;
        // The walk typed a loop variable its declaration does not by the declared element type of the array it walks: the verdict holds
        // for arrays of these element types (null: undeclared)
        bool loop_typed = false;
        std::vector<type_info_ptr> loop_types;
        uint64_t class_epoch = 0;
        uint64_t class_layout = 0;
        bool inplace_root = false;   // parallel_for body (element bound in place) vs a transform fn
        std::error_code code{};
        std::string message;   // full "parallel_transform: ..." text (owned)

        // A function the walked code calls, as it was at admission time
        struct called_function {
            uint64_t name_id = UINT64_MAX;   // UINT64_MAX: the region's own function, the first
            std::shared_ptr<script_defined_function> fn;   // null: an overload set, or a host function registered under the name
            uint64_t space_id = 0;   // called as N::f: the namespace's path, which a worker finds its copy under
            bool in_body = false;   // called by the region's own body
            bool called = false;   // by the code it calls
            std::vector<std::shared_ptr<environment>> scopes;   // where the calls find it (null: among the program's names)
            std::shared_ptr<const function_overload_set> set;   // an overload set (fn null)
        };
        std::vector<called_function> script_functions;
        std::vector<called_function> host_functions;
        bool functions_apart = false;   // the body and the code it calls mean two functions by one name
        std::shared_ptr<environment> body_scope;   // the namespace the region's own body stands in (null: the program)
        const class_definition* body_class = nullptr;   // the class whose code it is written in: its static methods answer to their bare names
        // Parse-time type_infos referenced by the bodies (pre-warm set: reference-of and
        // component shapes are interned at the barrier so workers never intern).
        std::vector<type_info*> referenced_types;
        // Enclosing names the bodies TOUCH in read positions (captured reads). Admission
        // collects the touches and rejects the statically-visible WRITE shapes; value
        // classification happens per region entry at the barrier (parallel_capture_kind).
        // Keyed by the interned symbol id; `name` is a zero-alloc view into the
        // symbolizer's permanent storage, used only when composing an error message.
        struct capture_entry {
            uint64_t name_id = 0;
            std::string_view name;
            bool borrow_eligible = true;   // every touch was a subscript read root
            bool in_body = false;   // named by the region's own body, which finds it where the statement stands; else by the code it calls
            const ast_node* bare_use = nullptr;   // a use of the value itself (not a member chain or a method receiver)
            const ast_node* member_use = nullptr;   // a member chain rooted at it: only a captured object has members
            const ast_node* qualified_use = nullptr;   // a ::name use: the program's variable, never the enclosing function's local
            bool unqualified_use = false;
            // a class's static field (C::s): the class name as written and the field, read from the class at the barrier
            uint64_t static_class_id = 0;
            uint64_t static_member_id = 0;
            size_t twin = SIZE_MAX;   // the entry of the same name on the other side of in_body
            std::vector<std::shared_ptr<environment>> scopes;   // called code: the scopes it finds the name in (null: the program's)
            size_t own_slot = SIZE_MAX;   // the loop variable every touch of the name is indexed by, out[i]; SIZE_MAX: some touch is another part of it
            const ast_node* touched = nullptr;   // the first touch that is no such slot, the first of all where each is
        };
        static constexpr uint64_t k_in_body = uint64_t(1) << 63;   // set in a captured name's key where the body names it (symbol ids are interner indices)
        std::vector<const identifier_expr*> body_calls;   // the body's own bare calls, one of a name: each must find the program's function there
        std::vector<uint64_t> own_calls;   // those that ran a method of the object it stands in, now calls on the captured 'this': each must find one there
        // The names a static field read is captured under ("C::s"), one per site: the chain walks root there
        std::vector<std::shared_ptr<identifier_expr>> static_roots;
        // What an expression names a part of, but what the walked code made: a captured value (capture; alias: through a reference made of alias_chain,
        // null when it cannot be followed, or of each element of it), or what a function's reference parameter names (use: admission_builder::dispatch_uses)
        struct named_root {
            uint64_t capture = UINT64_MAX;
            size_t use = SIZE_MAX;
            bool alias = false, alias_elements = false;
            bool returned = false;   // named by what a callee returns
            const class expression* alias_chain = nullptr;
            bool operator==(const named_root&) const = default;
        };
        // A method called on a chain rooted at a captured name (cam.len(), cam.inner.len()): the barrier refuses one that writes
        // its object, and a container's mutating builtin.
        // dispatch: the operators and conversions a use runs on a part of the captured value (cam + 1, int k = box.inner, "a" + cam,
        // a key, a condition), judged as methods are; bit i of tree: operators[i] runs on what the part holds too, held_only: on
        // that alone (a search compares a container's elements). operand: the chain to the part from the captured name, or from a
        // reference that names alias_chain's part (each element of it: alias_elements); null where the barrier cannot follow one,
        // so the captured classes of declared_class are judged (declared_kind 1; 2: the use names no instance, a container or a
        // string; 0: the walk could not type it, every captured class)
        struct captured_method_call {
            uint64_t capture_id = 0;   // with k_in_body
            bool returned = false;     // named by what a callee returns: found in whichever scope reads it
            uint64_t name_id = 0;
            std::string_view name;
            const ast_node* site = nullptr;
            bool dispatch = false;
            bool held_only = false;   // the use runs on what the part holds alone; keys_only: on the keys its maps hold
            bool keys_only = false;
            bool alias_elements = false;
            const ast_node* operand = nullptr;
            const ast_node* alias_chain = nullptr;
            std::string_view declared_class;
            uint8_t declared_kind = 0;
            type_info_ptr declared;   // the type a declaration gives what the use names (null: none tells)
            std::vector<uint64_t> operators;
            uint32_t tree = 0;
            uint32_t gated = 0;
            const ast_node* other_literal = nullptr;   // a binary operator's other operand when it is a literal: an overload must take it
            // The part is handed to parameter `position` of these, which take it by T&: an operator's other operand (cam + tint), a
            // construction's argument. One that writes it is refused. Of a method call: the arguments it passes
            struct callee { const class_definition* cls = nullptr; std::shared_ptr<function_decl> decl; uint64_t compound = 0; };   // compound: the operator that runs instead where an object's class has one for the argument (+= ahead of +)
            std::vector<callee> callees;
            size_t position = 0;
            bool copied = false;   // the use copies the part, which a class's T(T& from) may write
            type_info_ptr taken_by;   // copied: only a value of this type is (null: any)
        };
        std::vector<captured_method_call> captured_method_calls;
        std::vector<std::shared_ptr<class expression>> loop_elements;   // the element a loop's typed variable is made of, as an operand names it
        std::vector<capture_entry> captures;
        // parallel_for's disjoint index writes: `out[i] = v` (and op=, ++, --) where out is an enclosing array and i a loop
        // variable the body never writes. Each worker writes a private copy of out; the join copies back slot out[i] of every
        // element from the worker that ran it, in element order up to the first failing element. The barrier proves the i
        // values distinct; admission proves out is touched as out[i] alone.
        struct index_write {
            uint64_t name_id = 0;
            std::string_view name;
            size_t index_param = 0;     // the loop variable's position: 0 the range's element, j the j-th zipped array's
            const ast_node* site = nullptr;
        };
        std::vector<index_write> index_writes;
        const ast_node* loop_variable_write = nullptr;   // the body's first write of its (first) loop variable
        bool index_written(uint64_t name_id) const {
            for (const auto& w : index_writes) { if (w.name_id == name_id) { return true; } }
            return false;
        }

        // The methods the bodies call, a record for each name and receiver. Admission only collects (the class of the object is a
        // runtime fact); the barrier finds the classes a call can reach by what its receiver is declared, never by the name alone
        // (admission_builder::may_receive), requires the methods it surely runs (surely_receives) and tries the others, whose refusal
        // a worker's call raises (admit_region_extras). A name none of them defines is a builtin's.
        // none: no class's object, by its declared type; element: a loop variable itself, of cls where a declaration tells; declared: of
        // cls or of a class derived from it; own: this in a method of cls (within; null: a constructor, a destructor, an operator);
        // captured: a part of what an enclosing name holds; unknown: no declaration tells
        enum class receiver_kind : uint8_t { unknown, none, element, declared, own, captured };
        struct element_method_call {
            uint64_t name_id = 0;
            std::string_view name;
            const ast_node* site = nullptr;   // pinned transitively via script_functions
            receiver_kind receiver = receiver_kind::unknown;
            const class_definition* cls = nullptr;
            const function_decl* within = nullptr;
            const class_definition* written_in = nullptr;   // the class whose code makes the call: it may reach a private method
            uint64_t enclosing_arguments = 0;   // the argument positions any of its calls passes enclosing state at
            const ast_node* enclosing_site = nullptr;
            uint64_t host_written = 0;   // those of them a C++ overload the call may pick writes through its T&
            const ast_node* host_written_site = nullptr;
            std::vector<std::pair<size_t, size_t>> loop_variable_arguments;   // (argument position, loop variable position)
            size_t fewest_arguments = SIZE_MAX;   // a call passing fewer binds the defaults past it
            // super::name(...): the base whose method of the id runs on the receiver; name_id is then a key no class declares (Base::name)
            const class_definition* base = nullptr;
            uint64_t base_method_id = 0;
        };
        // Host static methods the bodies call, by the class name as written (Name::method(...)): pinned per worker
        struct static_call {
            uint64_t class_name_id = 0;
            uint64_t name_id = 0;
        };
        std::vector<static_call> static_calls;
        std::vector<static_call> undeclared_paths;   // C::m and math::pi, a class's or the host's while no namespace of the script declares the name there
        bool names_any_class = false;   // a reflect:: entry answers about a class by its name: the barrier primes every registered one
        // Class constants the bodies read (Class::K, a const static of a primitive value): pinned per worker at the barrier
        std::vector<static_call> const_static_reads;
        std::vector<element_method_call> element_method_calls;
        std::vector<element_method_call> operator_uses;   // the operators and conversions of an operand whose class a declaration tells
        // Script classes the bodies construct (Name(args), new Name(args), Name n(args)) with the argument count. Admission
        // only collects; the barrier resolves each name against the live class and walks every constructor, base
        // construction, field initializer and destructor the construction can run (admit_construction)
        struct construction {
            uint64_t name_id = 0;
            std::string_view name;
            size_t argc = 0;
            const ast_node* site = nullptr;
            const class_definition* cls = nullptr;   // what the name constructed when it was admitted (a variable may hold another class by now)
            bool possible = false;   // a conversion that runs where a receiver or a store's target is of one class of many: tried, and refused where it runs
        };
        std::vector<construction> constructions;
        // A resize of an array the walk could not type, reached from the element through these fields: the barrier types it
        // against the element classes and notes the default construction of its element class
        struct element_resize { const ast_node* site = nullptr; std::vector<uint64_t> members; };
        std::vector<element_resize> element_resize_chains;
        // Member ids the body names on chains rooted at the element (its own fields and their
        // members, any depth), recorded for both forms. parallel_for's barrier normalization
        // descends an object only through fields the body can reach: a field no worker can
        // name is never copied by one, so its shared strings may stay shared (the transform
        // reaches every element whole - its by-value binding clones the entire element).
        // element_reach_all = the element is used whole somewhere (bare read, argument,
        // method receiver, store), so every field counts.
        // element_reached_whole = chain terminals used as a VALUE or REPLACED (a copy or a
        // release touches every handle below them), so their whole subtree counts.
        std::vector<uint64_t> element_reached_members;
        std::vector<uint64_t> element_reached_whole;
        bool element_reach_all = false;
        bool range_reach_all = false;   // the first loop variable is: beside it, one used whole says nothing of the range's elements
        bool element_named = false;   // whole other than as a method's receiver or a subscript's base, so a store may give the loop variable any object; or one of several
        // A store or a mutating method call through the element (member store, element
        // replacement, a container/string mutator on an element-rooted chain, an alias of it),
        // or a part of a by-value element met by code that may write it: a chain from it read as
        // anything but a primitive or a string, a method that is no read-only builtin of a
        // statically known string, array or map, a part bound to a class member's reference.
        // A by-value element parameter whose body neither does so nor uses it whole
        // (element_reach_all) binds the element IN PLACE on the worker: every remaining use is
        // a member read, so the copy is unobservable (a copy we can prove away goes).
        bool element_mutated = false;
        bool transform_cursor = false;   // the transform delivers elements through a chunk cursor (set once its chunk loop lands)
    };

    // One barrier-admitted script-class method, provisioned per worker. The method value
    // is a worker-private copy (its strong_ptr counts never cross threads), the overload
    // is pre-resolved (workers never touch shared resolution caches), and the body chunk
    // is precompiled on the worker's own backend at the barrier (no in-region compiles).
    struct parallel_method_pin {
        script_value method_value{std::monostate{}, nullptr};
        std::shared_ptr<function_decl> resolved;   // null: a host method (or accessor), called with its receiver first
        // By argument count (a bit each, the last for 63 and more): the overloads over a non-const receiver, which run only on
        // an object the chunk owns, and those whose call raises the refusal (class_definition::refused_method), of them the ones
        // refused for a missing jai::parallel alone
        uint64_t mutating_arities = 0;
        uint64_t serial_arities = 0;
        uint64_t unmarked_arities = 0;
        bool asks = false;   // a private method the region also holds a call of by code that may not reach it: each call asks for its own code
    };

    // (class_definition*, method name id) -> pin. Consulted by both backends' worker
    // method walls: a hit dispatches on the pinned worker-private state; a miss keeps
    // the wall error (now an admission verdict). Exact linear table: a region admits a
    // handful of methods, and the key must never collide (wrong-method dispatch).
    struct parallel_method_pin_table {
        struct entry {
            const void* cls = nullptr;
            uint64_t name_id = 0;
            parallel_method_pin pin;
        };
        std::vector<entry> entries;
        std::vector<entry> base_methods;   // super::name, by the base: an object of that class itself may have been left out
        // Host static methods a body calls, by the class name as written: worker copies of the static method values
        struct static_entry {
            uint64_t class_name_id = 0;
            uint64_t name_id = 0;
            mutable script_value value{std::monostate{}, nullptr};   // a worker's reference to it boxes it in place, as any variable's cell
            bool captured = false;   // a static field's captured read: provisioned per region, nulled at the join
            const void* owner = nullptr;   // the class that declares the field or the method (its code's bare name finds it by it)
            class_definition* access_class = nullptr;   // a class whose chain declares a non-public member: a worker's read is checked as the serial read is
        };
        std::vector<static_entry> statics;
        // The operators (and the implicit to_string/to_bool calls) of every class the region's objects can belong to, admitted at the
        // barrier like methods: a worker dispatches an operator only through its class's pin (a script operator's overloads all
        // walked, a host operator with its serial and mutating arities)
        struct operator_entry {
            const void* cls = nullptr;
            uint64_t name_id = 0;
            parallel_method_pin pin;
        };
        std::vector<operator_entry> operators;
        const parallel_method_pin* find_operator(const void* cls, uint64_t name_id) const noexcept {
            for (const auto& e : operators) {
                if (e.cls == cls && e.name_id == name_id) { return &e.pin; }
            }
            return nullptr;
        }
        // A script operator or a method the region tried and left out: what a worker raises where it runs one (built at the barrier)
        struct refusal {
            const void* cls = nullptr;
            uint64_t name_id = 0;
            std::string text;
        };
        std::vector<refusal> refused_operators;
        std::vector<refusal> refused_methods;
        mutable std::unordered_map<const member_expr*, plain_field_note> field_notes;   // what the worker's binds found at the member steps of its code (region_field_note)
        // The worker's method sandbox: the root a construction without a constructor initializes its fields in
        std::shared_ptr<environment> definition_env;
        const parallel_method_pin* find(const void* cls, uint64_t name_id) const noexcept { return find_in(entries, cls, name_id); }
        const parallel_method_pin* find_base(const void* base, uint64_t name_id) const noexcept { return find_in(base_methods, base, name_id); }
        static const parallel_method_pin* find_in(const std::vector<entry>& pins, const void* cls, uint64_t name_id) noexcept {
            for (const auto& e : pins) {
                if (e.cls == cls && e.name_id == name_id) { return &e.pin; }
            }
            return nullptr;
        }
        const static_entry* find_static_entry(uint64_t class_name_id, uint64_t name_id) const noexcept {
            for (const auto& e : statics) {
                if (e.class_name_id == class_name_id && e.name_id == name_id) { return &e; }
            }
            return nullptr;
        }
        const script_value* find_static(uint64_t class_name_id, uint64_t name_id) const noexcept {
            for (const auto& e : statics) {
                if (e.class_name_id == class_name_id && e.name_id == name_id) { return &e.value; }
            }
            return nullptr;
        }
    };

    inline constexpr const char* parallel_operator_verdict_text =
        "custom operator dispatch on class instances is not admitted in a parallel body";

    // What a worker raises for a class operator its region did not pin: the operator's own violation when the barrier walked it,
    // else the verdict. KEEP the one text both backends raise
    inline std::string_view parallel_operator_refusal(const parallel_method_pin_table* pins, const void* cls, std::initializer_list<uint64_t> ids) noexcept {
        if (pins && cls) {
            for (const uint64_t id : ids) {
                for (const auto& r : pins->refused_operators) {
                    if (r.cls == cls && r.name_id == id) { return r.text; }
                }
            }
        }
        return parallel_operator_verdict_text;
    }

    // A pinned host method's call on a chunk: a mutating one refuses a receiver the chunk did not make
    checked_result<script_value> call_parallel_host_pin(const parallel_method_pin& pin, const script_value& receiver, uint64_t name_id,
                                                        std::vector<script_value> args, engine* eng, bool property = false);
    // A pinned operator's call on self from a worker: a script operator resolves its overload without writing the class's resolution
    // cache and runs on this worker's backend; a host operator follows call_parallel_host_pin's rules
    checked_result<script_value> call_parallel_operator_pin(execution_backend& backend, const parallel_method_pin& pin, uint64_t name_id,
                                                            const script_value& self, std::vector<script_value> args, engine* eng);
    // A pinned host method as the value a member read names: its call goes through call_parallel_host_pin
    script_value parallel_bound_pin(const parallel_method_pin& pin, const script_value& receiver, uint64_t name_id, engine* eng);
    // An instance's script field a worker reads (k_user_getter) or stores (k_user_setter) in place: null for a field whose class declares
    // that accessor, which goes through its pin as a C++ property does
    script_value* parallel_script_field(class_instance& inst, uint64_t member_id, uint8_t accessor);
    // A worker's call of a method of cls no region pin admits, on any receiver shape: with the violation where the barrier tried it
    checked_result<void> parallel_method_not_admitted(const parallel_method_pin_table* pins, const class_definition* cls, uint64_t name_id, const class_definition* written_in = nullptr,
                                                      const string_symbolizer* symbols = nullptr);
    // What the calling chunk's method sandbox binds name_id to (the worker's own constructor of a class the region admitted), null
    // when it binds none, or when the region tried a conversion into the class and left it out (converts); nullopt off a parallel chunk
    std::optional<script_value> parallel_chunk_binding(engine& eng, uint64_t name_id, bool converts = false);
    // A conversion that constructs class_name_id on a chunk whose region did not admit the construction
    checked_result<void> parallel_conversion_not_admitted(uint64_t class_name_id);
    // A copy of an instance of class_name_id on a chunk whose region's walk refused the class's copy constructor
    checked_result<void> parallel_copy_not_admitted(uint64_t class_name_id);
    // An element of class_name_id a resize builds on a chunk whose region admitted no default construction of the class
    checked_result<void> parallel_default_construction_not_admitted(uint64_t class_name_id);

    // Member access through an object borrow (detail/object_borrow.hpp), the one rule both backends' member reads, calls and
    // stores take: a script field of the shared instance reads as a worker-local copy (nullopt: no such script field), a host
    // member runs on the worker's view of its C++ object, a script method or any store refuses, one through the copy where it is read
    std::optional<checked_result<script_value>> parallel_borrow_field(const script_value& borrow, const member_expr& read, const class_definition* written_in);
    // A method call on an object borrow: refused unless the barrier pinned a C++ method of the shared instance's class (it then runs
    // on the worker's view)
    checked_result<void> parallel_borrow_call(const script_value& borrow, uint64_t name_id, const parallel_method_pin_table* pins, const class_definition* written_in);
    const script_value* parallel_borrow_view(const script_value& borrow) noexcept;
    // The value a worker read of a C++ property or, where a text method or a handle's reset() writes the property itself, its place: a reference
    // whose store runs the setter the region pinned, which refuses an object the body did not make as `o.p = v` does
    script_value parallel_property_place(const member_expr& read, const script_value& receiver, const class_definition& cls, script_value held,
                                         const parallel_method_pin_table& pins, engine& eng);
    checked_result<script_value> parallel_shared_store_refusal(uint64_t member_id);
    checked_result<script_value> parallel_shared_host_refusal(uint64_t name_id);
    // A host call's arguments from a worker: a shared object passes as the worker's view of its C++ object (false: one has none)
    bool parallel_host_arguments(std::vector<script_value>& args);
    // A value a worker reads out of a shared object, as its own: scalars as they are, strings detached, objects borrowed, an array or a map as
    // the worker's one copy of it, which stands for the program's (script_array::worker_copy)
    script_value parallel_shared_value(const script_value& value, const object_borrow_record& from);
    // The join's swap of every object borrow reachable from `root` for the shared instance's handle, or for a copy of what is held by
    // value (single-threaded). uncopied: the first error such a copy raised
    void parallel_swap_borrows(script_value& root, engine& eng, std::unordered_set<const void*>& seen, std::string& uncopied);

    // One worker's execution context (backend instance, epoch sink, limits), and one statement bound to it (root env, provisioned
    // callables, their code): definitions private to parallel_transform.cpp
    struct parallel_worker_slot;
    struct parallel_statement_binding;

    // What the engine keeps of one parallel statement: a parallel_for's body, a transform's or a weight's function, a reduction's step
    struct parallel_statement {
        std::shared_ptr<const void> body;                  // its key, held so no other body takes the address
        std::weak_ptr<const std::vector<parameter>> declared;   // the parameters its declaration owns: once expired the program has dropped the body
        parallel_admission adm;
        std::shared_ptr<function_decl> chunk_wrapper;      // the chunk loop with the body grafted in or called: one script entry per chunk
        std::vector<std::unique_ptr<parallel_statement_binding>> bindings;   // by worker
        // The barrier's method admissions (element methods, constructions, destructors, operators), one per class shape the statement
        // ran over, kept while nothing they read changed (parallel_transform.cpp's method_admission_record)
        std::shared_ptr<void> method_admissions;
        // Last region of this statement: ns per element as the WORKER path runs it (main's
        // own chunk, timed). 0 = no region yet: the first region fans out to every thread
        // with an even split (the baseline); later regions wake only the pool workers whose
        // chunk is worth ~3x the pool's measured wake + join cost (worker_overhead_ns).
        // Chunking never changes results, so this is a pure cost knob.
        double ns_per_element = 0.0;
        // the last prewarm's seed and the interner, symbol and class counts after it: a region that matches all four skips its prewarm
        std::vector<type_info*> prewarm_seed;
        std::vector<type_info*> seed_scratch;          // the next region's seed, built in kept storage and swapped in when it differs
        std::vector<class_definition*> made_scratch;
        size_t prewarm_types = 0, prewarm_symbols = 0, prewarm_classes = 0;
        // the classes the element-rooted members seed (seed_classes_by_member), kept while no class is registered or redefined (the class
        // definition epoch and the registry's count), no class's shape moves (the layout generation) and the members are these; written
        // only between regions
        std::vector<type_info*> member_seed;
        std::vector<uint64_t> member_seed_members, member_seed_method_members;
        uint64_t member_seed_epoch = 0, member_seed_layout = 0;
        size_t member_seed_classes = 0;

        parallel_statement();
        ~parallel_statement();
    };

    // Engine-owned parallel machinery. Lazily created at the first parallel_transform /
    // thread_count touch; the pool's parked workers impose no cost on any sequential
    // script path (no engine lock exists outside an active region).
    struct parallel_engine_state {
        // Each pool worker's claim in the running region: the region's token, its low bits pending, running, done or revoked. The
        // join waits only for a worker that started, and a task that starts after its region revoked it returns untouched. Declared
        // before the pool, whose teardown joins a task that can still be reading its ticket
        std::unique_ptr<std::atomic<uint64_t>[]> worker_tickets;
        size_t worker_ticket_count = 0;
        uint64_t region_token = 0;
        std::atomic<bool> joiner_waiting{false};
        std::unique_ptr<jai::thread_pool> pool;
        std::vector<std::pair<size_t, jai::thread_pool::task_type>> region_tasks;   // a region's submission, its storage kept
        parallel_region_table* active_region = nullptr;   // non-null only while workers run
        std::mutex instance_registry_mutex;                // class_definition instance registry, region-time only
        bool region_running = false;                       // reentrancy guard (v0: no nesting)
        size_t last_objects_copied = 0;                    // the last region's worker_view::objects_copied, all workers' (tests)
        size_t last_objects_left = 0;                      // of them those the lanes left to the join (tests)
        // The objects the element walk meets that something else may hold too: a bound C++ object in an element's field (a random, a
        // time::date), and a container or an instance another owner keeps, as a map keeps a key it finds by identity. Each stays where
        // it is, and the barrier proves it one element's own by identity, naming the field when two elements share one
        struct element_shared_part {
            const void* object = nullptr;
            uint64_t field = UINT64_MAX;                   // UINT64_MAX: held outside any field (an array element)
            const class_definition* cls = nullptr;         // null: a container
            size_t element = SIZE_MAX;
            const type_info* type = nullptr;
            bool key = false;                              // held as the key of a map of type key_map (null: untyped)
            const type_info* key_map = nullptr;
            script_value* key_at = nullptr;                // where a lane's own element keeps it as a key, of map: the lane may put a copy there
            script_map* map = nullptr;
        };
        std::vector<element_shared_part> element_shared_parts;
        uint64_t element_part_field = UINT64_MAX;          // the field the walk is inside
        script_value* element_key_map = nullptr;           // the map whose key by identity the walk comes to next
        size_t element_key_depth = 0;                      // the keys the walk is inside, and one where no lane walks the array by position
        bool element_walk_whole = false;                   // the walk visits what a class's declarations let it skip
        // The script class of every instance the element walk meets at any depth, a proven typed array's slot classes included:
        // a chunk copies, compares and destroys them, so they join the region's classes
        std::vector<const class_definition*> element_walk_classes;
        // The container types a worker mints from what it computes (parallel_transform.cpp's lane_minted_types), and the count of
        // registered classes they were resolved under
        std::vector<type_info*> lane_minted_types;
        size_t lane_minted_classes = SIZE_MAX;
        uint64_t lane_made_primed = UINT64_MAX;            // the definition epoch the library classes a lane makes unnamed were last primed under
        uint32_t region_serial = 0;                        // the running region's number, bumped as each one starts
        // Every name a C++ level of a registered class binds (methods and accessors), refreshed when the classes change: a
        // region pins only the names it calls that are among them
        std::unordered_set<uint64_t> host_method_names;
        uint64_t host_method_names_key = UINT64_MAX;
        // Whether a method writes the captured object it is called on, or a callee the one its parameter names (argument_of, position),
        // for the classes that object reaches: judged once while the definitions stand (captured_write_epochs), not at every entry of a loop
        struct captured_write_verdict {
            const class_definition* cls = nullptr;
            std::string method;
            const function_decl* argument_of = nullptr;
            size_t position = 0;
            std::string part;   // the type an untyped parameter's part was judged by
            std::vector<const class_definition*> reached;
            bool writes = false;
        };
        std::vector<captured_write_verdict> captured_write_verdicts;
        std::array<uint64_t, 3> captured_write_epochs{};
        std::shared_ptr<void> region_scratch;   // a region's working vectors between regions (parallel_transform.cpp's region_scratch)
        uint64_t program_destructors_key = UINT64_MAX;     // the classes program_destructors (one of them declares a destructor) was answered for
        bool program_destructors = false;
        bool pending_registration_retry = false;           // exceptional join: drain before cache mutation or class reload
        fault_injection faults;                            // host/test checkpoints; disabled by default
        size_t spindown_us = 1000;                         // engine::parallel_spindown_us(us): the pool's spin-before-park budget
        size_t spinup_us = 17000;                          // engine::parallel_spinup_us(us): a spinup's budget
        std::string error_text;                            // owns the message a re-raise views
        std::vector<size_t> last_chunk_bounds;             // instrumentation (tests/bench)
        // Instrumentation: how the most recent region provisioned each captured name
        // (engine::last_parallel_captures) - pins borrow-vs-snapshot classification.
        // INTERNED symbol ids, never std::string (no per-region allocation).
        std::vector<std::pair<uint64_t, parallel_capture_kind>> last_captures;

        // One context per worker, built at the first region that needs it and run in by every statement (regions never nest)
        std::vector<std::unique_ptr<parallel_worker_slot>> workers;
        // The statements by body; those the program dropped go when the map has grown to statement_sweep_at. After workers: a
        // statement leaves the contexts it is bound in
        std::unordered_map<const void*, std::shared_ptr<parallel_statement>> statements;
        size_t statement_sweep_at = 16;
        uint64_t bindings_built = 0;                       // instrumentation (tests): statements bound to a worker, each kept one counted once
        uint64_t records_built = 0;                        // the last method admission's serial
        // Measured once when the pool is built (three no-op round trips, the minimum): the
        // fixed ns a pool worker costs to submit, wake and join on THIS machine. 0 = not yet.
        double worker_overhead_ns = 0.0;
        uint64_t region_use_counter = 0;
        std::unordered_map<uint64_t, uint64_t> snapshot_validated;   // a region's snapshot validations by capture key, cleared per region
        cell_counters worker_cells{};   // what the workers' blocks counted, folded in at each join (engine::cells_counters adds it)

#ifdef JAISCRIPT_VM_PROFILE
        // Fork-join phase decomposition (profiling builds; dumped by the dtor): where
        // main's blocked cycles go per region. wait = the straggler window after main's
        // own chunk; wake = submit-end -> worker-chunk-start per pool worker (kernel
        // wake latency), clamped at 0 for workers that started mid-submit-loop.
        // A region's phases (region_run in parallel_transform.cpp), each timed whole
        enum class region_phase : size_t { captures, elements, methods, partition, slots, prewarm, fan_out, drain, count };
        struct region_phase_prof {
            uint64_t regions = 0;
            uint64_t phase_cyc[static_cast<size_t>(region_phase::count)] = {};
            uint64_t pins_kept = 0, pins_built = 0;   // slots whose pins were kept from the record they last ran under, or built
            uint64_t slot_resets = 0;      // statements' bindings to a worker reused for a region
            uint64_t slot_provisions = 0;  // bindings built for a region
            uint64_t cache_hits = 0;       // snapshot cache: content-matched reuses
            uint64_t cache_stores = 0;     // snapshot cache: records (re)stored
            uint64_t cache_misses = 0;     // snapshot cache: validate failed or no record
            uint64_t cache_unprovable = 0; // snapshot cache: shape not flat -> never cached
            std::map<std::string, uint64_t> cache_miss_names;   // miss counts by capture name
            std::map<std::string, uint64_t> cache_miss_cyc;     // detach cycles by capture name
        };
        region_phase_prof prof_transform;
        region_phase_prof prof_for;
#endif

        parallel_engine_state();
        ~parallel_engine_state();   // out of line: worker_slot is incomplete here
    };

    // The end of a refusal's text, after "is " or "has a constructor ": what the binding says, and what a parallel body may not do (called)
    std::string parallel_mark_refusal(parallel_mark mark, std::string_view what);

    // Main-thread exceptional-join recovery, shared by region entry and class reload.
    void recover_pending_registrations(parallel_engine_state& state);

    // The builtin bodies (registered by the engine constructor).
    checked_result<script_value> run_parallel_transform(engine& eng, const std::vector<script_value>& args);
    // parallel_reduce(xs, init, step, combine): chunks sized by xs.size() alone fold in element order, then combine in chunk order
    checked_result<script_value> run_parallel_reduce(engine& eng, const std::vector<script_value>& args);

    // parallel_for (auto& x : arr) { body } — the in-place fork-join statement
    // (parallel_for v1). Both backends call this after evaluating the container in the
    // enclosing scope: `container` must hold (or reference) the LIVE array handle so
    // element writes land in the script-visible storage. Admission runs the same
    // fail-closed walk in "in-place root" mode (the element may bind by reference; member
    // access/stores rooted at locals are admitted in both forms); the barrier proves every
    // element safe for exclusive in-place mutation (primitives, typed primitive
    // containers, flat-value-class instances, distinct handles to them) and pre-mints the element references single-threaded.
    // at: where the statement stands (detail/capture_ladder.hpp)
    checked_result<void> run_parallel_for(engine& eng, parallel_for_stmt* stmt,
                                          std::vector<script_value>& containers,   // [0] = the range, then the zip's arrays
                                          const name_standpoint& at);

    // Subscript READ through a parallel borrow - the tier-1 raw-read path. Called by
    // BOTH backends' subscript twins when the (deref'd) receiver is a parallel borrow
    // (parity by construction; error text matches the twins' byte-for-byte, pre-formatted
    // so no worker-side intern happens against the frozen symbolizer). Primitive elements
    // mint plain worker-local values (zero refcount traffic); non-primitive elements
    // materialize through the refcount-silent deep clone (tier 3 - defensive: the barrier
    // only borrows all-primitive content). lvalue_write is the runtime write wall.
    checked_result<script_value> parallel_borrow_subscript_read(const script_value& borrow,
                                                                const script_value& index,
                                                                engine* eng,
                                                                bool lvalue_write);
    // The string a borrowed-array read would copy: the element's live bytes (a hetero string
    // element or a string-buffer slot) when the index is an int in range, else null and the
    // read runs the kernel above. Lets a worker serve repeated reads of the same table cell
    // from its own copy (validated against these bytes) instead of allocating per read.
    const script_string* parallel_borrow_string_source(const script_value& borrow, const script_value& index) noexcept;

    // A region's cursors at the element its worker is on; a walk's, the worker's node over the array, at the elements its loop runs in one go
    void point_parallel_cursors(std::vector<script_value>& cursors, parallel_schedule_cursor& at);

    // The counted parallel_for's range (parallel_for_stmt::k_counted_range): __jai_parallel_range(a, b, k, comparison, step)
    // with comparison 0 <, 1 <=, 2 >, 3 >= and step 1 ++, -1 --, 2 +=, -2 -= describes the values the serial loop gives its
    // variable (parallel_counted_sequence: [start, up, size, n, step] as array<int>, read by run_parallel_for); the serial loop that
    // never ends or overflows its last step is refused with its text
    checked_result<script_value> parallel_counted_range(engine& eng, const std::vector<script_value>& args);

    // size(), length() and empty() with no arguments: the builtins a borrowed container answers in place (the count is frozen
    // for the region). parallel_borrow_count gives the call's result, null when the name is not one of them
    bool parallel_borrow_count_method(std::string_view name) noexcept;
    std::optional<script_value> parallel_borrow_count(const script_value& borrow, std::string_view name, size_t argc, engine* eng);
    // Any other method on a borrow (admission borrows a method receiver only for the count builtins)
    checked_result<script_value> parallel_borrow_method_refusal();

    // Read-only by-value parameter elision. Bit i of the result: the body of `fn` (and every
    // script function it calls) would be admitted in a parallel body - so it writes nothing
    // but its own locals - AND parameter i is only ever read through member chains and
    // subscripts whose static terminal is a primitive or a string, or as the receiver of a
    // read-only builtin method. Such a parameter can bind the argument by handle: no store
    // can reach the caller's value through it and no identity-observing use (comparison,
    // whole-value pass, alias, return) exists. Main thread only (interns, resolves globals).
    uint32_t prove_readonly_parameters(engine& eng, const script_defined_function& fn);
    // Nothing fn or what it calls writes reaches past its own frame, by the read-only proofs' rules. Main thread only (resolves globals)
    bool proves_frame_writes_only(engine& eng, const script_defined_function& fn);
    // The argument side of the elision: a script class instance that is not nocopy (a nocopy
    // by-value pass must keep raising whatever the callee does), an array or a map. Host
    // objects keep the clone.
    bool parameter_alias_allows(const script_value& derefed);
    // Before a debugger writes (a console evaluation, a set): each slot the frame marked as holding its caller's object read-only
    // (alias_slot_marks::note under owner) takes the copy the alias elided, so the write lands in the frame's own value
    template <class SlotAt>
    void own_alias_slots(alias_slot_marks& marks, const call_frame& frame, const void* owner, SlotAt slot_at) {
        const alias_slot_marks::frame_marks held = marks.take(frame, owner);   // taken first: a copy may run code that marks
        auto own = [&](size_t slot) {
            script_value* v = slot_at(slot);
            if (!v || !parameter_alias_allows(*v)) { return; }
            if (const type_info* t = v->type_info_raw(); t && t->base_type == script_value_type::jai_shared_ptr_type) { return; }
            *v = v->clone();
        };
        for (size_t slot = 0; slot < 64; ++slot) {
            if ((held.slots >> slot) & 1u) { own(slot); }
        }
        for (const uint32_t slot : held.far_slots) { own(slot); }
    }

    // Read-only by-value local elision: a function's `T x = lvalue;` declarations whose proof (the parameter proof's walk
    // over the statements after the declaration, plus: no write in that range may reach the source's object) holds bind
    // the source's object instead of a clone. stamp_local_alias_homes marks a plain function's candidate declarations
    // when it is minted (scoped, declared in a body or a block: its home proves none, as the walk reads the program's names);
    // prove_local_aliases stamps every verdict of one home (main thread, no parallel region).
    void stamp_local_alias_homes(const script_defined_function& fn, bool scoped = false);
    void prove_local_aliases(engine& eng, const local_alias_home& home);
    // The declaration may bind `value` (its initializer's derefed value) without the clone: proven for the current
    // definition epoch, the value's type is exactly the declared one, and the argument-side gate admits it
    inline bool local_alias_binds(engine& eng, const variable_decl& d, const script_value& value, bool may_prove) {
        const local_alias_home* home = d.alias_home.get();
        if (!home || !eng.local_alias()) { return false; }
        const uint64_t epoch = engine_access::definition_epoch(eng);
        if (home->epoch != epoch) {
            if (!may_prove) { return false; }
            prove_local_aliases(eng, *home);
            home->epoch = epoch;
        }
        return d.alias_index < home->verdicts.size() && home->verdicts[d.alias_index] && value.get_type_info().get() == d.type.get() &&
               parameter_alias_allows(value);
    }

    // A slotted top-level statement holding a map binding gets a home of its own (no parameters, the statement its body), as a plain
    // function's body does when the function is minted: its map bindings alone, never its declarations
    void stamp_program_alias_home(const statement_ptr& s);
    // The two names of `loop`, a by-reference map binding, may hold the entry's key and value: its body reads them only, while nothing the
    // body runs can write the map (the local proof's value roots), proven for the current definition epoch
    inline bool range_for_binds_values(engine& eng, const range_for_stmt& loop, bool may_prove) {
        const local_alias_home* home = loop.alias_home.get();
        if (!home || !eng.local_alias()) { return false; }
        const uint64_t epoch = engine_access::definition_epoch(eng);
        if (home->epoch != epoch) {
            if (!may_prove) { return false; }
            prove_local_aliases(eng, *home);
            home->epoch = epoch;
        }
        return loop.alias_index < home->verdicts.size() && home->verdicts[loop.alias_index];
    }

    // Inferred-const reference parameters (detail/ref_param_writes.hpp): the body never
    // writes through reference parameter i, callees resolved through the global
    // environment. Main thread only (resolves globals).
    // A temporary argument may bind reference parameter i (the verdict cached on the
    // parameter; a parallel worker consumes only a verdict the main thread already derived)
    bool ref_parameter_takes_temporary(engine& eng, const std::vector<parameter>& params, const statement* body, size_t i, bool may_prove);

    // The cached verdict for parameter i (recomputed when the definition epoch moved; a
    // parallel worker may only consume a verdict the main thread already stamped).
    inline bool readonly_parameter_alias(engine& eng, const script_defined_function& fn, size_t i, bool may_prove) {
        if (!fn.alias_candidate || i >= 32 || !eng.parameter_alias()) { return false; }
        const uint64_t epoch = engine_access::definition_epoch(eng);
        if (fn.alias_proof_epoch != epoch) {
            if (!may_prove) { return false; }
            fn.alias_proof_mask = prove_readonly_parameters(eng, fn);
            fn.alias_proof_epoch = epoch;
        }
        return ((fn.alias_proof_mask >> i) & 1u) != 0;
    }

    // A var parameter's verdict for the argument it would bind (arguments[i], an instance parameter_alias_allows admits): the proof walks
    // with each var parameter typed by the call's argument (an instance's exact class, a scalar's or a string's kind), cached per such
    // tuple against the definition epoch. Main thread only, outside a parallel region; the slot it binds is marked as every alias's is
    // (alias_slot_marks::note)
    bool readonly_class_parameter_alias(engine& eng, const script_defined_function& fn, size_t i, const script_value* const* arguments, size_t count);

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_PARALLEL_TRANSFORM_HPP__
