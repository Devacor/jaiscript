#pragma once

#ifndef __JAISCRIPT_CORE_TYPES_HPP__
#define __JAISCRIPT_CORE_TYPES_HPP__

#include <jaiscript/jaiscript_fwd.hpp>
#include <jaiscript/core/checked_result.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <unordered_map>
#include <memory>
#include <functional>
#include <optional>
#include <stdexcept>

namespace jai {
    namespace sandbox_detail { struct sandbox_frame; }

    // Forward declarations
    class script_value;
    template<typename T> class strong_ptr;   // handle buffers (script_array::strs_) name it before value.hpp
    class engine;

    // Fixed-size primitive types for cross-platform serialization
    using script_int = int64_t;      // Always 64-bit signed
    using script_float = double;     // Always 64-bit double precision
    using script_string = std::string;
    // utf8_string's node: the bytes (UTF-8 text) and the character-position caches its character operations keep: whether every
    // byte is ASCII (then characters are bytes), the last two (character, byte) positions resolved (walks and two-cursor loops step
    // from them) and, for long text indexed at random, the byte offset of every 64th character. A mutation clears them; only the
    // engine's main thread writes them (parallel workers read shared text without caching)
    struct script_utf8 {
        std::string bytes;
        mutable int8_t ascii = -1;                 // -1 unknown, 0 no, 1 yes
        mutable uint8_t hint_next = 0;             // the slot the next remembered position replaces
        mutable uint32_t hint_char[2] = {0, 0};    // remembered positions: character index -> byte offset (0 -> 0 always holds)
        mutable uint32_t hint_byte[2] = {0, 0};
        mutable std::vector<uint32_t> crumbs;      // byte offset of character 64 * k (empty until a long text is indexed at random)
        mutable int64_t chars = -1;                // the character count, -1 unknown
        script_utf8() = default;
        explicit script_utf8(std::string b) : bytes(std::move(b)) {}
        void changed() const noexcept { ascii = -1; chars = -1; hint_next = 0; hint_char[0] = hint_char[1] = 0; hint_byte[0] = hint_byte[1] = 0; crumbs.clear(); }
    };
    // The node behind every math vector (math::vec2 / vec3 / vec4 / ivec2 / ivec3) and math::color: the component count, the
    // element type (binary32, or int32 when integral), whether the four channels are a color's r, g, b, a, and the component
    // words; shared on copy, unshared on the first component write
    struct script_vec_node {
        uint8_t count = 0;
        uint8_t integral = 0;
        uint8_t color = 0;
        uint32_t words[4] = {0, 0, 0, 0};
    };
    namespace detail {
        struct profile_state;
        struct control_block_base;
        // profile::section's node (TYPEID_PROFILE_SECTION; the profiler is detail/profiler.hpp): one section, which every copy of the
        // value is and which ends with the last of them; the inert section is the kind with no node. While it runs it is a row above
        // the frame that opened it and a stopwatch, until its state's epoch moves (the session or the worker's region ended). Only the
        // thread its state's sections open on stops, starts or closes it: elsewhere stop and start do nothing, and a death leaves the
        // clock in `dropped` for the state to close it by
        struct profile_section_record {
            std::shared_ptr<profile_state> state;
            uint64_t epoch = 0;            // profile_state::epoch at scoped()
            const void* frame = nullptr;   // the opener and its code: a walk places the running section above that
            const void* code = nullptr;    // frame
            int64_t since = 0;   // the clock when the running stretch began
            uint32_t row = 0;    // profile_state::sections
            bool running = false;
            std::atomic<int64_t> dropped{0};

            profile_section_record() = default;
            profile_section_record(const profile_section_record&) = delete;
            profile_section_record& operator=(const profile_section_record&) = delete;
            bool at_home() const;
            void called();   // from script: its call is a marker's
            void stop();
            void start();
            // the last copy's end (profile.cpp): the section closes, or on another thread is left running for its state to close
            static void last_release(profile_section_record* a_record, control_block_base* a_cb) noexcept;
        };
    }
    using script_char = char;       // 8-bit character
    using script_bool = bool;       // 1 byte boolean
    
    // Container types. script_array is the ONE array node behind TYPEID_ARRAY (the
    // strong_ptr pointee — its address is the array's identity for ordering, borrows,
    // and COW probes). Typed kinds store raw
    // primitive buffers instead of boxed script_values; the airtight array<T> tag
    // and demote-on-stamp keep node kind ⟺ view tag. values() is the HETERO
    // element surface only — every caller either sits behind a kind check or handles
    // typed nodes through get()/set()/typed buffers (kind-dispatch helpers live in
    // value.hpp where script_value is complete).
    // Object slot of a class-typed buffer: the handle plus the element's own class tag
    // (per-slot, so a subclass element costs no layout
    // change). Defined in value.hpp where script_value::object_holder is complete.
    struct obj_slot;
    namespace detail { struct captured_arrays; struct worker_view; }
    class class_definition;
    class class_instance;
    class type_info;

    class alignas(8) script_array {
    public:
        // Live references pinned into this array's elements (make_element_reference /
        // ~reference_holder). Zero lets a parallel fork prove exclusivity of a value-semantic
        // typed object array without walking the elements.
        uint32_t live_elem_refs = 0;
        // Structural version: bumped on buffer growth/reallocation, inline demotion, or any element shift/removal.
        // Checked by counted element places to validate their cached direct element cell pointer in one compare.
        uint32_t elem_version = 1;
        // Only references hold the node since its last owner let it go (views_remain): its elements were emptied
        bool views_only = false;
        // A worker's copy of a program's array: as a map key it is that one (script_value::key_identity)
        bool worker_copy = false;
        // A lane's node over a const's own elements, which a parallel_for's auto& walks (detail::const_name_marked)
        bool const_walk = false;
        // Of live_elem_refs, the places on the stack of the backend that owns the array: they stand in no list, so a change turns them to holders first
        uint32_t elem_places = 0;
        // The element references into this node (value.cpp's view list: script_value::reference_holder), newest first
        void* view_head = nullptr;
        // b8/c8/u8/i8 share one byte buffer (bool, char, uint8 and int8 payloads); the kind says how to box
        // str holds shared string handles (the same handle a boxed element would carry)
        // obj holds {object handle, class tag} slots (array<UserType>)
        // v2..rgba are the math vector kinds on the byte buffer too: each element is its components' words (binary32, or
        // int32 for ivec) at the kind's stride; kind + 8 is the vector's storage index (TYPEID_VEC2 .. TYPEID_COLOR)
        enum class kind_t : uint8_t { hetero = 0, i64 = 1, f64 = 2, b8 = 3, c8 = 4, str = 5, obj = 6, u8 = 7, i8 = 8,
                                      v2 = 9, iv2 = 10, v3 = 11, iv3 = 12, v4 = 13, rgba = 14 };
        static constexpr bool is_vec_kind(kind_t k) noexcept { return k >= kind_t::v2 && k <= kind_t::rgba; }
        static constexpr size_t vec_stride(kind_t k) noexcept { return k <= kind_t::iv2 ? 2 : k <= kind_t::iv3 ? 3 : 4; }
        static constexpr bool vec_integral(kind_t k) noexcept { return k == kind_t::iv2 || k == kind_t::iv3; }
        static constexpr size_t vec_storage_index(kind_t k) noexcept { return static_cast<size_t>(k) + 8; }
        static constexpr kind_t vec_kind_of(script_value_type t) noexcept {
            switch (t) {
                case script_value_type::jai_vec2_type: return kind_t::v2;
                case script_value_type::jai_ivec2_type: return kind_t::iv2;
                case script_value_type::jai_vec3_type: return kind_t::v3;
                case script_value_type::jai_ivec3_type: return kind_t::iv3;
                case script_value_type::jai_vec4_type: return kind_t::v4;
                case script_value_type::jai_color_type: return kind_t::rgba;
                default: return kind_t::hetero;
            }
        }
        static constexpr script_value_type vec_value_type(kind_t k) noexcept {
            switch (k) {
                case kind_t::v2: return script_value_type::jai_vec2_type;
                case kind_t::iv2: return script_value_type::jai_ivec2_type;
                case kind_t::v3: return script_value_type::jai_vec3_type;
                case kind_t::iv3: return script_value_type::jai_ivec3_type;
                case kind_t::v4: return script_value_type::jai_vec4_type;
                default: return script_value_type::jai_color_type;
            }
        }

        // Every body that instantiates a vector<script_value> member (including the
        // DEFAULTED special members - construction paths instantiate the vector dtor
        // for unwind cleanup) lives in value.hpp where script_value is complete: MSVC
        // defers those instantiations, Clang/GCC perform them here per the standard.
        script_array();
        explicit script_array(kind_t k);
        script_array(const script_array&);
        script_array(script_array&&) noexcept;
        script_array& operator=(const script_array&);
        script_array& operator=(script_array&&) noexcept;
        ~script_array();

        JAI_FORCEINLINE kind_t kind() const noexcept { return kind_; }
        bool is_typed() const noexcept { return kind_ != kind_t::hetero; }

        // The one way live_elem_refs moves: a plain word as the node's own counts are, so a Debug build holds the lanes of a region to it as to those
        inline void count_elem_ref() noexcept;
        inline void drop_elem_ref() noexcept;
        // strong_ptr's release that leaves handles: when the references into the node are all that hold it, its elements
        // die now and the references raise, unless a reference result carries the node out of its dying frame
        JAI_FORCEINLINE static void partial_release(script_array* a_node, uint32_t a_left) noexcept {
            if (a_left == a_node->live_elem_refs) [[unlikely]] { views_remain(a_node); }
        }
        static void views_remain(script_array* a_node) noexcept;
        // a typed element reference's scratch holds the element's handle: the node lets go of an element only with it
        void release_element_views() noexcept;
        // the references into the elements from a_first on name nothing from now on
        void views_removed_from(size_t a_first) noexcept;
        // an erase at a_index or an insert there: the element at a_index is gone, and every element above it moves
        void views_erased_at(size_t a_index) noexcept;
        void views_inserted_at(size_t a_index) noexcept;
        // an in-place filter or slice: the elements a_kept marks 0 (or outside [a_start, a_end)) leave the array, and a kept
        // element with a removed one below it moves
        void views_kept(const std::vector<uint8_t>& a_kept) noexcept;
        void views_kept_range(size_t a_start, size_t a_end) noexcept;
        // a sort or reverse assigned into the slots: an element reference keeps its slot, and a field reference into an element's
        // object names that field of the object now in its slot, as C++'s sort assigns into the elements
        void views_permuted() noexcept;

        size_t size() const noexcept;
        size_t size_inline() const noexcept;   // size() with its common lanes inline at the call site (value.hpp)
        bool empty() const noexcept { return size() == 0; }
        void clear() noexcept;
        void reserve(size_t n);
        inline size_t capacity() const noexcept;
        inline bool append_same_kind(const script_array& a_source);
		inline void retain_range(size_t a_start, size_t a_end);
		inline void retain_selected(const std::vector<uint8_t>& a_selected, bool a_dropped_first_to_last = false);
        inline void truncate(size_t n);   // drop elements past n (no default construction)
        inline void replace_values(std::vector<script_value>&& a_values);   // an untyped node's elements all give way to a sort's or a filter's

        // One buffer per node: the kind names the live lane, and only that lane may be touched
        JAI_FORCEINLINE std::vector<script_value>& values() noexcept { assert(lane_of(kind_) == lane_t::values); return values_; }
        JAI_FORCEINLINE const std::vector<script_value>& values() const noexcept { assert(lane_of(kind_) == lane_t::values); return values_; }
        JAI_FORCEINLINE std::vector<script_int>& ints() noexcept { assert(kind_ == kind_t::i64); return ints_; }
        JAI_FORCEINLINE const std::vector<script_int>& ints() const noexcept { assert(kind_ == kind_t::i64); return ints_; }
        JAI_FORCEINLINE std::vector<script_float>& floats() noexcept { assert(kind_ == kind_t::f64); return floats_; }
        JAI_FORCEINLINE const std::vector<script_float>& floats() const noexcept { assert(kind_ == kind_t::f64); return floats_; }
        JAI_FORCEINLINE std::vector<uint8_t>& bytes() noexcept { assert(lane_of(kind_) == lane_t::bytes); return bytes_; }
        JAI_FORCEINLINE const std::vector<uint8_t>& bytes() const noexcept { assert(lane_of(kind_) == lane_t::bytes); return bytes_; }
        JAI_FORCEINLINE std::vector<strong_ptr<script_string>>& strs() noexcept { assert(kind_ == kind_t::str); return strs_; }
        JAI_FORCEINLINE const std::vector<strong_ptr<script_string>>& strs() const noexcept { assert(kind_ == kind_t::str); return strs_; }
        // an inline node boxes its elements first (demote_inline), a lent one copies those no read got to: a reader of the slots sees the boxed layout
        JAI_FORCEINLINE std::vector<obj_slot>& objs() { assert(kind_ == kind_t::obj); if (inline_ || borrowed_) [[unlikely]] { every_object(); } return objs_; }
        JAI_FORCEINLINE const std::vector<obj_slot>& objs() const { assert(kind_ == kind_t::obj); if (inline_ || borrowed_) [[unlikely]] { every_object(); } return objs_; }
        // the slots of a node the caller knows is boxed (it asked is_inline()), as they stand: one of a lent node may be empty (lend_elements)
        JAI_FORCEINLINE const std::vector<obj_slot>& boxed_objs() const noexcept { assert(kind_ == kind_t::obj && !inline_); return objs_; }
        inline const obj_slot& object_slot(size_t i) const;   // slot i of a boxed node, never one a lent node has yet to fill
        // A vector kind's element i: its component words (count = vec_stride) in and out of the byte buffer
        void vec_words(size_t i, uint32_t* out) const noexcept {
            const size_t n = vec_stride(kind_);
            std::memcpy(out, bytes_.data() + i * n * 4, n * 4);
        }
        void set_vec_words(size_t i, const uint32_t* in) noexcept {
            const size_t n = vec_stride(kind_);
            std::memcpy(bytes_.data() + i * n * 4, in, n * 4);
        }
        uint32_t vec_word(size_t i, size_t c) const noexcept {
            uint32_t w;
            std::memcpy(&w, bytes_.data() + (i * vec_stride(kind_) + c) * 4, 4);
            return w;
        }
        uint8_t* vec_word_at(size_t i, size_t c) noexcept { return bytes_.data() + (i * vec_stride(kind_) + c) * 4; }
        bool has_vec(size_t i) const noexcept { return i < bytes_.size() && (i + 1) * vec_stride(kind_) * 4 <= bytes_.size(); }   // the first test keeps the product in range
        void push_vec_words(const uint32_t* in) {
            const size_t n = vec_stride(kind_) * 4;
            const size_t at = bytes_.size();
            const bool grows = bytes_.capacity() - at < n;
            if (grows && borrowed_) [[unlikely]] { own_elements(); }
            bytes_.resize(at + n);
            std::memcpy(bytes_.data() + at, in, n);
            if (grows) [[unlikely]] { note_grown(); }
        }
        // Same-kind buffer copy (clone / detach): one vector assignment whatever the kind
        inline void assign_buffer(const script_array& other);

        // Kind-dispatched element access — defined in value.hpp (script_value complete
        // there; the element-touching vector ops instantiate at definition, so every
        // body that destroys/moves elements lives there too). get materializes;
        // set/push take a PRE-CONVERTED value (the caller ran element-type conversion;
        // typed kinds unbox, hetero stores as-is).
        inline void pop_back();
        inline void erase_at(size_t i);
        inline void reverse();
        inline void swap_elements(size_t i, size_t j);
        inline script_value get(size_t i, engine* eng) const;
        // A boxed view of slot i that already holds the slot's handle (obj/str kinds): a by-ref
        // range-for touches its element several times per iteration, and only a replaced slot
        // needs the view rebuilt. Scalar kinds answer false (their rebuild is a plain store).
        inline bool view_current(size_t i, const script_value& view) const noexcept;
        // Where an array of class values, boxed or untyped since, holds a_object, looked for at i first; size() when it holds it no more
        inline size_t index_of_object(size_t i, const script_value& a_object) const noexcept;
        inline void set(size_t i, script_value v);
        inline void push(script_value pre_converted);
        // The last element moved down to index and each one from there on a place up, within the buffer: the second half of an insert
        // into a typed array that is not inline. No element leaves the array: nothing is counted, released or told to a view
        inline void rotate_last_to(size_t a_index) noexcept;
        // a_count pushes of one pre-converted value whose copies share what it holds (element_copies_shallow), one buffer insertion
        inline void push_copies(size_t a_count, const script_value& a_pre_converted);
        // The one growth rule of a push into a buffer: an empty buffer (an empty literal holds none) takes k_first_room at its first
        // element and a full one doubles, whatever the standard library's own growth is
        static constexpr size_t k_first_room = 8;
        template <class Buffer, class Element> void append_to(Buffer& a_buffer, Element&& a_element) {
            if (a_buffer.size() == a_buffer.capacity()) [[unlikely]] { return append_grown(a_buffer, std::forward<Element>(a_element)); }
            a_buffer.push_back(std::forward<Element>(a_element));
        }
        // the element is built before the buffer moves: a push of the buffer's own element reads it where it still is
        template <class Buffer, class Element> JAI_NOINLINE void append_grown(Buffer& a_buffer, Element&& a_element) {
            auto held = static_cast<typename Buffer::value_type>(std::forward<Element>(a_element));
            if (borrowed_) [[unlikely]] { own_elements(); }
            a_buffer.reserve(std::max(k_first_room, a_buffer.capacity() * 2));
            a_buffer.push_back(std::move(held));
            note_grown();
        }
        // engine::memory_cap: a buffer that grew charges the node its room, whatever path filled it (value.cpp)
        void note_grown() noexcept;
        // Boxed snapshot of every element (typed builtin paths that need a hetero
        // vector: comparator sorts, predicate scans) — defined in value.hpp.
        inline std::vector<script_value> materialize_values(engine* eng) const;
        // Kind-generic element visit: hetero elements by const reference (no copy), typed
        // elements as boxed temporaries - the one loop every boundary reader uses so a
        // typed node never has to demote just to be read.
        template <typename F> inline void for_each(engine* eng, F&& f) const;
        // Rebox a typed buffer into hetero storage IN PLACE (same node identity) — the
        // demote-on-stamp kernel for var-laundered typed arrays.
        inline void demote_to_hetero(engine* eng);

        // A LANE'S OWN NODE over the elements of a program's array: a new node takes a_source's lane as it stands, so every
        // row serves it as any array, and the counts, references and views a parallel worker makes fall on it. It neither moves nor frees the lane:
        // return_elements ends it, or, where something holds the node still, own_elements leaves it a copy. Whatever would reallocate, swap out or
        // clear the buffer asks borrowed_ first, on its cold path, and the slot that holds the node ends the borrow before it lets go
        void borrow_elements(const script_array& a_source);
        // of the program's elements a borrowing node holds from now on a_count from a_first on, its own 0 and up: what names one of its last lets go
        void borrow_range(size_t a_first, size_t a_count);
        void return_elements() noexcept;
        void own_elements();
        JAI_FORCEINLINE bool borrows_elements() const noexcept { return borrowed_; }
        // The same over a boxed array of class values, whose objects hold what a read counts (a text, an array, an object): a slot for each element,
        // empty until a read first gets to it, which puts a_view's own copy of that one object there. A row that takes a slot as it stands finds no
        // object in an empty one, and leaves the element to the general read
        void lend_elements(const script_array& a_source, detail::worker_view& a_view);
        const script_array* lent_from() const noexcept;   // the program's array under a lent node, else null
        void drop_lent_copies() noexcept;                 // a lent node's: a slot read after this is filled again

    private:
        enum class lane_t : uint8_t { values, ints, floats, bytes, strs, objs };
        static constexpr lane_t lane_of(kind_t k) noexcept {
            switch (k) {
                case kind_t::hetero: return lane_t::values;
                case kind_t::i64: return lane_t::ints;
                case kind_t::f64: return lane_t::floats;
                case kind_t::str: return lane_t::strs;
                case kind_t::obj: return lane_t::objs;
                default: return lane_t::bytes;
            }
        }
        lane_t lane() const noexcept { return inline_ ? lane_t::values : lane_of(kind_); }
        inline void construct_lane() noexcept;
        inline void destroy_lane() noexcept;
        inline void switch_lane(kind_t k) noexcept;
        kind_t kind_ = kind_t::hetero;
        bool inline_ = false;       // an obj node whose elements are cells in values_, inl_stride_ apiece
        bool inline_watched_ = false;   // a builtin runs script over the elements in place (inline_watch_structure)
        bool borrowed_ = false;     // the lane is another node's (borrow_elements)
        uint32_t inl_stride_ = 0;
        union {
            std::vector<script_value> values_;
            std::vector<script_int> ints_;
            std::vector<script_float> floats_;
            std::vector<uint8_t> bytes_;
            std::vector<strong_ptr<script_string>> strs_;
            std::vector<obj_slot> objs_;
        };
    public:
        // the engine that made this node (after the hot fields): its typed reads, copies and memory charges run against it
        engine* owner = nullptr;
        // the record's head: an inline array's element count and class, which the inline rows read with the node's first line
        struct class_record_head {
            size_t count = 0;
            class_definition* cls = nullptr;
        };
    private:
        class_record_head* class_record_ = nullptr;   // an array of class values' record (with owner, the node's first 64 bytes)
    public:

        // INLINE ELEMENTS: an obj node of an inline-eligible script class keeps element i's fields as
        // the cells values_[i*S .. i*S+S-1] (S = the class's slot count, the cells an instance of it holds) and the class once.
        // The element's object is a VIEW, an instance over those cells, made when something general holds it: one per element
        // while it lives, following its element through growth and moves, its own instance once its element leaves (value.cpp)
        JAI_FORCEINLINE bool is_inline() const noexcept { return inline_; }
        JAI_FORCEINLINE uint32_t inline_stride() const noexcept { return inl_stride_; }
        JAI_FORCEINLINE size_t inline_count() const noexcept { return class_record_->count; }
        JAI_FORCEINLINE class_definition* inline_class() const noexcept { return class_record_->cls; }
        inline script_value* inline_element(size_t i) noexcept;
        inline const script_value* inline_element(size_t i) const noexcept;
        const type_info* inline_tag() const noexcept;
        // an empty obj node takes the layout (make_array's choice for a VM engine)
        void make_inline(class_definition* a_class, const type_info* a_tag);
        // every element becomes an instance (a viewed one becomes its view): an ordinary obj node again, the same node
        void demote_inline() const;
        // a boxed array of its class's values takes the inline layout again (a reload relays out the arrays it demoted), unless an
        // element is held elsewhere or not of exactly the class: false, and it stays boxed
        bool promote_inline();
        // a sort's order back to the elements: the index of the element whose view a_view is
        size_t inline_index_of(const script_value& a_view) const noexcept;
        // element i as an object value: its view
        script_value inline_view(size_t i, engine* eng) const;
        // element i's view itself, which the array alone may hold: for a read of its fields that runs no script before it is done
        class_instance* inline_view_instance(size_t i) const;
        // a new instance holding a copy of element i (a value read)
        script_value inline_copy_out(size_t i, engine* eng) const;
        // pop's value: the last element's object, its view when it has one, else a copy; the element leaves
        script_value inline_pop_value(engine* eng);
        // element i takes the source's fields by C++'s copy assignment, keeping its view; false: the source is not an instance of
        // exactly the element class
        bool inline_assign(size_t i, const script_value& a_source);
        // a new last element from an instance of exactly the class (its cells copied); false: another class, or an object a field
        // reference names, which the caller demotes for
        bool inline_append(script_value& a_source);
        // a new last element as a_plan, its class's (class_definition::seeding_plan), makes an instance: for the stores of the constructor that
        // makes it where it stands
        script_value* inline_append_made(const std::pair<uint32_t, script_value>* a_plan);
        void inline_assign_from_cells(size_t i, const script_value* a_cells);   // element i takes the fields at a_cells, the array's stride of them
        // set's replacement: element i's old object, when held, lives on without the array, and the element takes a_source's fields
        bool inline_replace(size_t i, const script_value& a_source);
        // a new element at i as inline_append makes the last one, every element from i on moving up one; false: as there
        bool inline_insert(size_t i, const script_value& a_source);
        // elements [a_first, size) leave: a held view becomes its own instance, an unheld one is dropped; the cells go after
        void inline_truncate(size_t a_first);
        void inline_erase(size_t i);
        // the elements a_kept marks 0 leave, the kept ones closing ranks in order (remove_if, filter, a slice)
        void inline_retain(const std::vector<uint8_t>& a_kept);
        // element i takes the place of element a_order[i] (a sort, a reverse, a swap): the cells and the views move together
        void inline_permute(const std::vector<size_t>& a_order);
        void inline_swap(size_t i, size_t j);
        // view_current's inline form: the value is element i's view
        bool inline_view_current(size_t i, const script_value& a_view) const noexcept;
        // the views' cells after the buffer moved (every growth runs it)
        void inline_rebase_views() noexcept;
        // inline views alive (tests and the debugger's count)
        size_t inline_view_count() const noexcept;
        // A builtin that runs script over the elements in place (remove_if) watches the structure: the first change of it under the
        // watch (a push, a removal, a reorder, a replacement) demotes the array first and hands a_sink the elements' objects as they
        // were, so the builtin finishes on them as the boxed layout's snapshot would. Null ends the watch
        void inline_watch_structure(std::vector<script_value>* a_sink) noexcept;
        JAI_FORCEINLINE bool inline_watched() const noexcept { return inline_watched_; }
        // a value inline_append takes as it is
        bool inline_admits(const script_value& a_source) const noexcept;

        // CLASS-VALUE ARRAYS (inline or boxed) join their element class's list of arrays when they are made and leave it when they die
        // (reflect::instances lists their elements after the class's standalone instances, array by array). A boxed array's element
        // that leaves the array while something still holds it becomes standalone then: it moves to its class's registry tail
        struct class_record;
        class_record_head* element_record() const noexcept { return class_record_; }
        // a walk over a class's list of arrays (class_definition::element_arrays)
        static const class_record* next_record(const class_record* a_record) noexcept;
        static const script_array& record_node(const class_record* a_record) noexcept;
        // a boxed obj node of a_class's values joins the class's list (make_array's choice when the elements stay boxed)
        void register_class_elements(class_definition* a_class, const type_info* a_tag);
        // a boxed obj node made as a copy of a_source's elements joins the list a_source is on
        void register_class_elements_like(const script_array& a_source);
        // an array a region's chunk made joins the list at the region's end (detail::region_births)
        static void list_after_region(class_record& a_record) noexcept;
    private:
        void enlist(class_record& a_record);
        void leave_lists(class_record& a_record) noexcept;
        void record_release() noexcept;
        void record_copy(const script_array& a_other, bool a_listed = true);
        void record_take(script_array& a_other) noexcept;
        void inline_copy_from(const script_array& a_other);
        void inline_grow(size_t a_count);
        // boxed slots [a_first, a_end) (or the ones a_kept marks 0) are about to go: each one something else still holds moves to its
        // class's registry tail, the last first (the order the buffer drops them)
        void boxed_elements_leave(size_t a_first, size_t a_end, const std::vector<uint8_t>* a_kept = nullptr) noexcept;
        // a boxed array that stops holding class values (demote_to_hetero): its elements are standalone from now on, first to last
        void boxed_elements_release() noexcept;
        class_record& rec() const noexcept;   // the whole record (inline_values.cpp)
        void every_object() const;
        void lend_object(size_t i) const;
        void drop_lent_objects() noexcept;
        friend class engine;
        friend struct sandbox_detail::sandbox_frame;
    };
    // Transparent probe for CONSTANT string keys: map lookups compare against the raw
    // constant bytes instead of materializing a script_value per access (`rec["px"]`
    // was one string allocation per read). Ordering is defined in value.cpp and MUST
    // mirror script_value::operator<=> exactly (type rank first, then content).
    struct map_string_key_probe {
        std::string_view text;
    };
    struct script_value_map_less {
        using is_transparent = void;
        bool operator()(const script_value& a, const script_value& b) const;
        bool operator()(const script_value& a, const map_string_key_probe& p) const;
        bool operator()(const map_string_key_probe& p, const script_value& b) const;
    };
    class script_map;   // core/script_map.hpp: hashed lookup, key order on iteration
    
    // Function type for script functions
    // Returns checked_result to allow proper error propagation without exceptions
    using script_function = std::function<checked_result<script_value>(const std::vector<script_value>&)>;
    struct script_callable_thunk;   // core/execution_backend.hpp
    // A function value's payload: the callable and the engine that made it (callbacks, signals and conversions run against it)
    struct script_function_node : script_function {
        engine* owner = nullptr;
        // Whether the callable is bound to a class instance, once a watched copy has asked (detail/copy_rebind.hpp): 0 not
        // asked, 1 bound to none, 2 bound. A closure's scopes are fixed when it is made, so the answer holds for its life
        mutable uint8_t binds_instance = 0;
        const script_callable_thunk* const script;   // the script function, method or overload set the callable is, in place; null: a host's
        script_function_node(script_function&& a_function, engine* a_owner);   // value.cpp
    };

    // A host callable with non-const T& parameters (bit i = script argument i): the argument capture binds those
    // positions as lvalues, as it does a script function's T& parameters (detail/arg_capture.hpp)
    struct host_writeback_function {
        script_function fn;
        uint64_t mask = 0;
        checked_result<script_value> operator()(const std::vector<script_value>& args) const;   // core/value.hpp
    };

    // A frame-slot local a host T& argument names, as the backend re-finds it after the call (a frame and a slot): an
    // unboxed local nothing else can reach, so the call stores back into it without boxing it in a cell
    struct host_slot {
        const void* frame = nullptr;
        size_t slot = 0;
    };

    // For serializable functions, we need to track additional info
    struct function_info {
        std::string name;           // Function name (for debugging)
        std::string script_text;     // Original script text (for script-defined functions)
        
        // Captured variables with their types and capture method
        struct captured_var {
            std::string name;
            script_value_type type;
            bool by_reference;       // true = captured by reference, false = by value
        };
        std::vector<captured_var> captured_vars;
        
        bool is_native = false;     // True for C++ functions (can't serialize)
    };
    
    // Instance variables for script execution (per-execution context)
    using instance_variables = std::unordered_map<std::string, script_value>;
    
    // Source location for error reporting
    struct source_location {
        std::string filename;
        size_t line = 1;
        size_t column = 1;
        
        std::string to_string() const {
            return filename + ":" + std::to_string(line) + ":" + std::to_string(column);
        }
    };
    
    // One frame of a captured script stack trace (innermost first)
    struct stack_frame {
        std::string function;
        std::string file;
        size_t line = 0;
        size_t column = 0;
        size_t elided = 0;   // the final marker: this many outer frames are not listed
    };

    // A frame of `function` standing at `at` (null: no statement located yet)
    inline stack_frame trace_frame_at(std::string function, const source_location* at) {
        return at ? stack_frame{ std::move(function), at->filename, at->line, at->column, 0 } : stack_frame{ std::move(function), {}, 0, 0, 0 };
    }

    // A trace lists the innermost frames and one final marker for the rest, so a catch deep in a recursion costs the same
    // as a shallow one
    inline constexpr size_t k_stack_trace_frames = 64;
    inline std::string elided_frames_text(size_t count) { return "... " + std::to_string(count) + " more frames"; }
    // uncounted: outer frames the capture did not walk
    inline void cap_stack_trace(std::vector<stack_frame>& trace, size_t uncounted = 0) {
        size_t total = uncounted, leading = 0;
        bool listing = true;
        for (const auto& f : trace) {
            total += f.elided ? f.elided : 1;
            if (f.elided) { listing = false; } else if (listing) { ++leading; }
        }
        const size_t kept = leading < k_stack_trace_frames ? leading : k_stack_trace_frames;
        if (kept == total) { return; }
        trace.resize(kept);
        trace.push_back({ "...", std::string(), 0, 0, total - kept });
    }

    // Base exception class with source location tracking
    // Uses std::string for nice formatted messages (cold path, user-facing)
    class exception : public std::runtime_error {
    public:
        exception(const std::string& message, const source_location& location = {})
            : std::runtime_error(message), location_(location) {}
        // a literal throws without a temporary std::string or source_location at the throw site
        explicit exception(const char* message) : std::runtime_error(message) {}

        const source_location& location() const { return location_; }

    private:
        source_location location_;
    };

    // Specific exception types
    class parse_error : public exception {
        using exception::exception;
    };

    class runtime_error : public exception {
        using exception::exception;
    };

    // Cold throwers (value.cpp): a hot function's failure branch is one call, its text is built out of line
    [[noreturn]] JAI_NOINLINE void throw_runtime_error(std::string_view message);
    class engine;
    // runtime_error of a checked_result's text, its ids read as the engine's symbols (as numbers only when no engine is known)
    [[noreturn]] JAI_NOINLINE void throw_checked_error(engine* eng, std::string_view message, uint64_t id1, uint64_t id2);
    // runtime_error(prefix + detail::arity_detail(expected, got)): a bound thunk's argument count
    [[noreturn]] JAI_NOINLINE void throw_binder_arity(const char* prefix, size_t expected, size_t got);
    // runtime_error(text + count)
    [[noreturn]] JAI_NOINLINE void throw_text_with_count(const char* text, size_t count);
    // runtime_error(a + b + c)
    [[noreturn]] JAI_NOINLINE void throw_concat(std::string_view a, std::string_view b, std::string_view c = {});

    namespace detail { struct engine_access; }
    // Script exception for try/catch/throw
    class script_exception : public runtime_error {
        using runtime_error::runtime_error;
    public:
        bool thrown = false;   // a script `throw value` (the catch variable is the value), not a run-time error
    private:
        friend struct detail::engine_access;
        error_kind kind_ = error_kind::other;   // a run-time error's family (e.kind), carried from the raise to the catch
    };
    
} // namespace jai

#endif // __JAISCRIPT_CORE_TYPES_HPP__