// Inline elements: which classes a VM engine stores inline in an array, the views that stand for an
// inline element's object, script_array's inline lane, and the record every array of class values keeps with its class
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/math_values.hpp>
#include <jaiscript/detail/object_borrow.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>
#include <unordered_map>
#include <vector>

namespace jai {

// ---- the class ----

bool class_definition::inline_eligible() const { return copy_fact(copy_fact_inline, 5); }

bool class_definition::inline_layout_fits() const {
	if (!is_script_class() || find_cpp_base_class() || nocopy()) { return false; }
	for (const auto& derived : ever_derived_) {
		if (!derived.expired()) { return false; }
	}
	if (value_tree_runs_destructor() || has_rollback_hooks() || copy_care() != 0 || script_assign_operator_id() != 0) { return false; }
	const uint32_t slots = field_slot_count();
	if (slots == 0) { return false; }
	for (uint32_t slot = 0; slot < slots; ++slot) {
		if (!slot_is_plain_field(slot) || slot_is_cpp_property(slot)) { return false; }
		const type_info_ptr declared = get_field_declared_type(slot_field(slot));
		if (!declared) { return false; }
		const type_info* held = declared->is_enum && declared->enum_value_type ? declared->enum_value_type : declared.get();   // an enum's value is an int cell
		switch (held->base_type) {
			case script_value_type::jai_int_type:
			case script_value_type::jai_float_type:
			case script_value_type::jai_bool_type:
			case script_value_type::jai_char_type: break;
			default: return false;
		}
	}
	return true;
}

const std::vector<class_definition::value_leaf>& class_definition::value_leaves() const {
	const uint64_t epoch = engine_ ? detail::engine_access::definition_epoch(*engine_) : 0;
	if (value_leaves_epoch_ != epoch) {
		assert((!engine_ || !detail::engine_access::parallel_region_active(*engine_)) && "a value layout filled inside a parallel region");
		value_leaves_.clear();
		std::vector<const class_definition*> in_progress;
		if (!engine_ || !value_layout_fits(value_leaves_, in_progress)) { value_leaves_.clear(); }
		value_leaves_epoch_ = epoch;
	}
	return value_leaves_;
}

bool class_definition::value_layout_fits(std::vector<value_leaf>& a_out, std::vector<const class_definition*>& a_in_progress) const {
	if (!is_script_class() || find_cpp_base_class() || nocopy()) { return false; }
	if (std::find(a_in_progress.begin(), a_in_progress.end(), this) != a_in_progress.end()) { return false; }
	for (const auto& derived : ever_derived_) {
		if (!derived.expired()) { return false; }
	}
	if (value_tree_runs_destructor() || has_rollback_hooks() || copy_care() != 0 || script_assign_operator_id() != 0) { return false; }
	const uint32_t slots = field_slot_count();
	if (slots == 0) { return false; }
	a_in_progress.push_back(this);
	bool fits = true;
	for (uint32_t slot = 0; fits && slot < slots; ++slot) {
		const type_info_ptr declared = slot_is_plain_field(slot) && !slot_is_cpp_property(slot) ? get_field_declared_type(slot_field(slot)) : nullptr;
		if (!declared || declared->is_reference()) { fits = false; break; }
		const type_info* held = declared->is_enum && declared->enum_value_type ? declared->enum_value_type : declared.get();
		switch (held->base_type) {
			case script_value_type::jai_int_type: a_out.push_back(value_leaf{slot, 0, static_cast<uint8_t>(script_value::TYPEID_INT), declared.get()}); break;
			case script_value_type::jai_float_type: a_out.push_back(value_leaf{slot, 0, static_cast<uint8_t>(script_value::TYPEID_FLOAT), declared.get()}); break;
			case script_value_type::jai_bool_type: a_out.push_back(value_leaf{slot, 0, static_cast<uint8_t>(script_value::TYPEID_BOOL), declared.get()}); break;
			case script_value_type::jai_char_type: a_out.push_back(value_leaf{slot, 0, static_cast<uint8_t>(script_value::TYPEID_CHAR), declared.get()}); break;
			case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_vec4_type:
			case script_value_type::jai_ivec2_type: case script_value_type::jai_ivec3_type: case script_value_type::jai_color_type: {
				const auto storage = static_cast<uint8_t>(detail::math::integral(held->base_type) ? script_value::TYPEID_INT : script_value::TYPEID_FLOAT);
				for (uint32_t c = 0; c < detail::math::dims(held->base_type); ++c) { a_out.push_back(value_leaf{slot, c, storage, nullptr}); }
				break;
			}
			case script_value_type::jai_object_type: {
				const std::shared_ptr<class_definition> nested = held->type_name.empty() ? nullptr : detail::engine_access::get_class_definition(*engine_, std::string(held->type_name));
				std::vector<value_leaf> inner;
				if (!nested || !nested->value_layout_fits(inner, a_in_progress)) { fits = false; break; }
				for (uint32_t i = 0; i < inner.size(); ++i) { a_out.push_back(value_leaf{slot, i, inner[i].storage, inner[i].stamp}); }
				break;
			}
			default: fits = false; break;
		}
	}
	a_in_progress.pop_back();
	return fits;
}

strong_ptr<class_instance> class_definition::inline_make_view(script_value* a_base, uint32_t a_slots) {
	strong_ptr<class_instance> view = class_instance::make(interned_name_id(), engine_, a_slots, nullptr);
	view->class_def_ = engine_ ? this : nullptr;
	view->flat_fields_.point_external(a_base, a_slots);
	return view;
}

void class_definition::inline_point_view(class_instance& a_view, script_value* a_base, uint32_t a_slots) noexcept {
	a_view.flat_fields_.point_external(a_base, a_slots);
}

void class_definition::inline_repoint_view(class_instance& a_view, script_value* a_base, uint32_t a_slots) noexcept {
	a_view.flat_fields_.repoint_external(a_base, a_slots);
}

// A view's trailing cells hold no value (an embedded table's words lie in them): leaving the element constructs each one, never assigns
void class_definition::inline_evacuate_view(class_instance& a_view, uint32_t a_slots) {
	auto& table = a_view.flat_fields_;
	script_value* arena = table.trailing();
	if (table.embedded()) {
		const script_value* element = table.external_base();   // slot i names element + i; read before the table's words are written over
		for (uint32_t slot = 0; slot < a_slots; ++slot) { new (static_cast<void*>(arena + slot)) script_value(element[slot]); }
		table.adopt_implicit(a_slots);
	} else {
		for (uint32_t slot = 0; slot < a_slots; ++slot) {
			new (static_cast<void*>(arena + slot)) script_value(*table.cell(slot));
			table[slot] = class_instance::field_cell(arena + slot, false);
		}
	}
	if (a_view.class_def_) { register_live_instance(&a_view); }
}

const class_instance* class_instance::named_instance() const noexcept {
	if (registry_next_ == this) { return registry_prev_; }
	const auto& own = *reinterpret_cast<const script_array*>(registry_prev_);
	const script_array& program = detail::program_array(own);
	const script_value* const cells = flat_fields_.external_base();
	try {   // a node that borrows may hold a range of the program's elements, where they stand
		return cells ? program.inline_view_instance(static_cast<size_t>(cells - (own.borrows_elements() ? program : own).inline_element(0)) / own.inline_stride()) : this;
	} catch (const std::bad_alloc&) {
		return this;
	}
}

void class_definition::inline_forget_view(class_instance& a_view, uint32_t a_slots) noexcept {
	auto& table = a_view.flat_fields_;
	script_value* arena = table.trailing();
	const bool embedded = table.embedded();
	const script_value absent = script_value::make_invalid(a_view.owner_);
	for (uint32_t slot = 0; slot < a_slots; ++slot) { new (static_cast<void*>(arena + slot)) script_value(absent); }
	if (embedded) {
		table.adopt_implicit(a_slots);
		return;
	}
	for (uint32_t slot = 0; slot < a_slots; ++slot) { table[slot] = class_instance::field_cell(arena + slot, false); }
}

bool class_definition::inline_view_named(const class_instance& a_view) noexcept { return a_view.live_field_refs_ != 0; }

const script_value* class_definition::inline_view_base(const class_instance& a_instance) noexcept { return a_instance.flat_fields_.external_base(); }

class_definition::slot_table_form class_definition::inline_table_form(const class_instance& a_instance) noexcept {
	const auto& table = a_instance.flat_fields_;
	return table.implicit() ? slot_table_form::in_place : table.embedded() ? slot_table_form::embedded : slot_table_form::spelled;
}

void class_definition::inline_view_spell_table(class_instance& a_view) {
	const size_t slots = a_view.flat_fields_.size();
	a_view.flat_fields_.resize(slots + 1);
	a_view.flat_fields_.resize(slots);
}

void class_definition::inline_orphan_view(class_instance& a_view) noexcept { a_view.class_def_ = nullptr; }

strong_ptr<class_instance> class_definition::inline_box(const script_value* a_cells, uint32_t a_slots) {
	size_t copied = 0;
	strong_ptr<class_instance> box = allocate_copy(a_cells, a_slots, copied);
	assert(copied == a_slots && "an inline element's cells hold scalars");
	box->class_def_ = this;
	register_live_instance(box.get());
	return box;
}

void class_definition::inline_assign_cells(script_value* a_cells, const class_instance& a_source, uint32_t a_slots) {
	const uint32_t held = static_cast<uint32_t>((std::min)(static_cast<size_t>(a_slots), a_source.flat_fields_.size()));
	for (uint32_t slot = 0; slot < held; ++slot) {
		const script_value* from = a_source.flat_fields_.present_cell(slot);
		if (!from || from == a_cells + slot) { continue; }
		inline_copy_cell(a_cells + slot, from);
	}
}

void class_definition::relink_leaving_local(class_instance* a_instance) {
	if (!a_instance->registered_.load(std::memory_order_relaxed) || !a_instance->registry_next_ || (engine_ && detail::engine_access::parallel_region_active(*engine_))) { return; }
	relink_standalone(a_instance);
}

void class_definition::relink_standalone(class_instance* a_instance) {
	unregister_instance(a_instance);
	register_live_instance(a_instance);
}

// ---- the array ----

namespace {
	// an instance's handle as an object value's storage: the same object, the same count
	strong_ptr<script_value::object_holder> inline_view_handle(strong_ptr<class_instance> a_instance) noexcept {
		class_instance* raw = a_instance.release();
		return raw ? detail::adopt_pooled<script_value::object_holder>(static_cast<script_value::object_holder*>(raw)) : strong_ptr<script_value::object_holder>();
	}
}

struct script_array::class_record : class_record_head {
	struct view_entry {
		size_t index = 0;
		strong_ptr<script_value::object_holder> handle;
		class_instance* view = nullptr;
	};
	static constexpr size_t k_scan = 4;          // a miss looks for an unheld view among this few before minting
	static constexpr size_t k_indexed = 16;      // past this many views, an index map finds one
	static constexpr size_t k_first_sweep = 8;

	script_array* node = nullptr;
	std::shared_ptr<class_definition> pin;       // the element class outlives the layout its cells follow
	type_info_ptr tag;                           // the element value's tag
	class_record* prev = nullptr;                // the class's arrays of values; not listed: both null, or a chunk's list and the place in it (detail::region_births)
	class_record* next = nullptr;
	bool orphaned = false;                       // the class detached for the engine's teardown: views are classless
	bool listed = false;                         // it stands in the class's list; a worker's own node over a program's array does not
	bool indexed = false;
	std::atomic_flag busy;                       // a parallel region's workers take the views in turn
	size_t sweep_at = k_first_sweep;
	std::vector<view_entry> views;               // an inline array's: one per element at most
	std::vector<view_entry> spares;              // views no element names, re-pointed before a new one is made
	std::unique_ptr<std::unordered_map<size_t, size_t>> where;   // index -> position in views, while indexed
	std::vector<script_value>* structure_sink = nullptr;   // inline_watch_structure's
	bool relayout = false;                       // a reload demoted the array: it takes the inline layout again after the migration
	struct lent_elements {
		const script_array* program;
		detail::worker_view* view;
		std::vector<size_t> filled;
	};
	std::unique_ptr<lent_elements> lent;         // a lent node's (script_array::lend_elements)

	static bool unheld(const view_entry& e) noexcept { return e.handle.use_count() == 1 && !class_definition::inline_view_named(*e.view); }

	view_entry* find(size_t index) {
		if (indexed) {
			auto it = where->find(index);
			return it == where->end() ? nullptr : &views[it->second];
		}
		for (auto& e : views) {
			if (e.index == index) { return &e; }
		}
		return nullptr;
	}
	void reindex() {
		indexed = views.size() > k_indexed;
		if (!indexed) {
			where.reset();
			return;
		}
		if (!where) { where = std::make_unique<std::unordered_map<size_t, size_t>>(); }
		where->clear();
		for (size_t k = 0; k < views.size(); ++k) { (*where)[views[k].index] = k; }
	}
	void add(view_entry&& e) {
		views.push_back(std::move(e));
		if (indexed) { (*where)[views.back().index] = views.size() - 1; } else if (views.size() > k_indexed) { reindex(); }
	}
	view_entry take(size_t k) {
		view_entry result = std::move(views[k]);
		if (indexed) { where->erase(result.index); }
		if (k + 1 != views.size()) {
			views[k] = std::move(views.back());
			if (indexed) { (*where)[views[k].index] = k; }
		}
		views.pop_back();
		return result;
	}
	void park(view_entry&& e, uint32_t slots) {
		class_definition::inline_forget_view(*e.view, slots);
		spares.push_back(std::move(e));
	}
	void set_index(view_entry& e, size_t index) {
		if (indexed) {
			where->erase(e.index);
			(*where)[index] = static_cast<size_t>(&e - views.data());
		}
		e.index = index;
	}
	// element index's view: its own, else an unheld one of a short list re-pointed in place, else a spare or a new one
	// a_shared (a parallel region's turn): another worker may still read through a view it took raw (inline_view_instance), so no view
	// that names an element is re-pointed or parked until the region ends
	view_entry& entry_for(size_t index, script_value* base, uint32_t slots, bool a_shared) {
		if (!indexed) {
			view_entry* idle = nullptr;
			for (auto& e : views) {
				if (e.index == index) { return e; }
				if (!idle && !a_shared && views.size() <= k_scan && unheld(e)) { idle = &e; }
			}
			if (idle) {
				class_definition::inline_repoint_view(*idle->view, base, slots);
				set_index(*idle, index);
				return *idle;
			}
		} else if (view_entry* hit = find(index)) {
			return *hit;
		}
		view_entry made = acquire(base, slots, a_shared);
		made.index = index;
		add(std::move(made));
		return views.back();
	}
	// the view of an element that has none: a spare or a new one (a sweep parks the unheld views of a long list first)
	view_entry acquire(script_value* base, uint32_t slots, bool a_shared) {
		if (spares.empty() && !a_shared && views.size() >= sweep_at) {
			for (size_t k = 0; k < views.size();) {
				if (unheld(views[k])) { park(take(k), slots); } else { ++k; }
			}
			sweep_at = (std::max)(k_first_sweep, views.size() * 2);
		}
		if (!spares.empty()) {
			view_entry result = std::move(spares.back());
			spares.pop_back();
			if (a_shared) {
				detail::cb_from_object(result.handle.get())->pass_to_another_lane();
				detail::cb_from_object(result.view)->pass_to_another_lane();
			}
			class_definition::inline_point_view(*result.view, base, slots);
			return result;
		}
		view_entry result;
		strong_ptr<class_instance> made = pin->inline_make_view(base, slots);
		if (!listed && orphaned) { class_definition::inline_orphan_view(*made); } else if (node->worker_copy && (a_shared || !listed)) { made->stand_for(node, true); }
		result.view = made.get();
		result.handle = inline_view_handle(std::move(made));
		return result;
	}
	// the view's element leaves the array: a held view keeps the element's fields as its own instance, an unheld one is parked, and
	// one a field reference names is dropped (the reference finds its object destroyed, as the boxed element's)
	void leave(view_entry&& e, uint32_t slots) {
		if (e.handle.use_count() > 1) {
			pin->inline_evacuate_view(*e.view, slots);
			return;
		}
		class_definition::inline_forget_view(*e.view, slots);
		if (!class_definition::inline_view_named(*e.view)) { spares.push_back(std::move(e)); }
	}
	// the views of the elements a_gone marks leave, the last element first (the order a boxed buffer drops its slots)
	template <typename Gone>
	void leave_where(Gone&& a_gone, uint32_t slots) {
		if (views.empty()) { return; }
		std::vector<view_entry> leaving;
		for (size_t k = 0; k < views.size();) {
			if (a_gone(views[k].index)) { leaving.push_back(take(k)); } else { ++k; }
		}
		if (leaving.size() > 1) { std::sort(leaving.begin(), leaving.end(), [](const view_entry& a, const view_entry& b) { return a.index > b.index; }); }
		for (auto& e : leaving) { leave(std::move(e), slots); }
	}
	void link() {
		auto& list = pin->element_arrays();
		prev = list.tail;
		next = nullptr;
		if (list.tail) { list.tail->next = this; } else { list.head = this; }
		list.tail = this;
		listed = true;
	}
	void unlink() noexcept {
		if (orphaned || !listed) { return; }
		auto& list = pin->element_arrays();
		if (prev) { prev->next = next; } else { list.head = next; }
		if (next) { next->prev = prev; } else { list.tail = prev; }
		prev = next = nullptr;
		listed = false;
	}
	void orphan() noexcept {
		orphaned = true;
		prev = next = nullptr;
		for (auto& e : views) { class_definition::inline_orphan_view(*e.view); }
		for (auto& e : spares) { class_definition::inline_orphan_view(*e.view); }
	}
};

script_array::class_record& script_array::rec() const noexcept { return *static_cast<class_record*>(class_record_); }

void class_definition::demote_inline_arrays() {
	std::vector<script_array*> inline_nodes;
	for (script_array::class_record* r = element_arrays_.head; r; r = r->next) {
		if (r->node->is_inline()) { inline_nodes.push_back(r->node); }
	}
	for (script_array* node : inline_nodes) {
		node->demote_inline();
		static_cast<script_array::class_record*>(node->element_record())->relayout = true;
	}
	for (const auto& derived : derived_classes()) { derived->demote_inline_arrays(); }
}

void class_definition::settle_element_places(engine* a_engine) {
	if (!a_engine) { return; }
	if (execution_backend* backend = detail::engine_access::get_execution_backend(*a_engine)) { backend->mint_element_places(nullptr); }
}

std::vector<script_value> class_definition::value_local_objects() const {
	std::vector<script_value> result;
	if (engine_) {
		if (execution_backend* backend = detail::engine_access::get_execution_backend(*engine_)) { backend->collect_value_locals(this, result); }
	}
	return result;
}

void class_definition::promote_inline_arrays() {
	std::vector<script_array*> relaid;
	for (script_array::class_record* r = element_arrays_.head; r; r = r->next) {
		if (r->relayout) {
			r->relayout = false;
			relaid.push_back(r->node);
		}
	}
	if (!relaid.empty() && inline_eligible()) {
		for (script_array* node : relaid) { node->promote_inline(); }
	}
	for (const auto& derived : derived_classes()) { derived->promote_inline_arrays(); }
}

void class_definition::detach_element_arrays() noexcept {
	for (script_array::class_record* r = element_arrays_.head; r;) {
		script_array::class_record* next = r->next;
		r->orphan();
		r = next;
	}
	element_arrays_.head = element_arrays_.tail = nullptr;
}

namespace {
	// A parallel region's workers can reach one array's views at once: they take its table in turn (no region, no cost), but for a worker's own node's
	class inline_table_turn {
	public:
		inline_table_turn(script_array::class_record& a_record, engine* a_engine) noexcept {
			if (a_engine && detail::engine_access::parallel_region_active(*a_engine) && !a_record.node->borrows_elements()) {
				busy_ = &a_record.busy;
				while (busy_->test_and_set(std::memory_order_acquire)) { std::this_thread::yield(); }
			}
		}
		~inline_table_turn() { if (busy_) { busy_->clear(std::memory_order_release); } }
		bool shared() const noexcept { return busy_ != nullptr; }
		inline_table_turn(const inline_table_turn&) = delete;
		inline_table_turn& operator=(const inline_table_turn&) = delete;
	private:
		std::atomic_flag* busy_ = nullptr;
	};

	// the class's list of arrays changes under its registry lock while a region runs (an array from before the region ends in it)
	std::unique_lock<std::mutex> element_list_lock(engine* a_engine) {
		if (a_engine && detail::engine_access::parallel_region_active(*a_engine)) { return detail::engine_access::parallel_instance_registry_lock(*a_engine); }
		return {};
	}

	class_instance* inline_source_of_class(const script_value& a_value, const class_definition* a_class) noexcept {
		const script_value& value = a_value.is_reference() ? a_value.deref() : a_value;
		if (value.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		const auto& holder = value.unchecked_object_handle();
		if (!holder || !holder->is_instance()) { return nullptr; }
		class_instance* instance = holder->unchecked_instance();
		return instance->get_class_definition() == a_class ? instance : nullptr;
	}

	// ... whose cells a new element takes. A field reference names its object: that object is the element, which a boxed array holds
	class_instance* inline_element_source(const script_value& a_value, const class_definition* a_class) noexcept {
		class_instance* instance = inline_source_of_class(a_value, a_class);
		return instance && !class_definition::inline_view_named(*instance) ? instance : nullptr;
	}

	// a boxed slot's object that something besides the array holds: it outlives its removal, standalone from then on
	void boxed_survivor_relinks(const obj_slot& a_slot) {
		if (!a_slot.handle || a_slot.handle.use_count() < 2 || !a_slot.handle->is_instance()) { return; }
		class_instance* instance = a_slot.handle->unchecked_instance();
		if (class_definition* cls = instance->get_class_definition()) { cls->relink_standalone(instance); }
	}
}

const type_info* script_array::inline_tag() const noexcept { return rec().tag.get(); }

const script_array::class_record* script_array::next_record(const class_record* a_record) noexcept { return a_record->next; }

const script_array& script_array::record_node(const class_record* a_record) noexcept { return *a_record->node; }

size_t script_array::inline_view_count() const noexcept { return inline_ ? rec().views.size() : 0; }

void script_array::register_class_elements(class_definition* a_class, const type_info* a_tag) {
	assert(kind_ == kind_t::obj && !class_record_);
	class_record* made = new class_record();
	class_record_ = made;
	made->node = this;
	made->pin = a_class->shared_from_this();
	made->tag = type_info_ptr(const_cast<type_info*>(a_tag));
	made->cls = a_class;
	enlist(*made);
}

detail::region_links<script_array::class_record> detail::region_links_of(script_array::class_record& made) noexcept { return { made.prev, made.next }; }

// One made in a region waits in its chunk's list for the join, so the class's list has the serial loop's order at every worker count
void script_array::enlist(class_record& a_record) {
	assert(!a_record.listed);
	if (owner && detail::engine_access::parallel_region_active(*owner)) {
		const detail::parallel_region_table* region = detail::engine_access::parallel_state(*owner).active_region;
		const detail::parallel_region_table::entry* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
		if (chunk) { return chunk->births->arrays.park(chunk->element(), a_record); }
	}
	auto lock = element_list_lock(owner);
	a_record.link();
}

void script_array::leave_lists(class_record& a_record) noexcept {
	if (!a_record.listed) { return detail::region_list<class_record>::leave(a_record, owner); }
	auto lock = element_list_lock(owner);
	a_record.unlink();
}

void script_array::list_after_region(class_record& a_record) noexcept {
	detail::region_list<class_record>::leave(a_record, nullptr);
	a_record.link();
}

void script_array::register_class_elements_like(const script_array& a_source) {
	if (class_record_ || !a_source.class_record_ || a_source.rec().orphaned) { return; }
	register_class_elements(a_source.rec().pin.get(), a_source.rec().tag.get());
}

void script_array::make_inline(class_definition* a_class, const type_info* a_tag) {
	assert(kind_ == kind_t::obj && !inline_ && objs_.empty());
	register_class_elements(a_class, a_tag);
	objs_.~vector();
	new (&values_) std::vector<script_value>();
	inline_ = true;
	inl_stride_ = a_class->field_slot_count();
}

void script_array::record_copy(const script_array& a_other, bool a_listed) {
	class_record* made = new class_record();
	class_record_ = made;
	made->node = this;
	made->pin = a_other.rec().pin;
	made->tag = a_other.rec().tag;
	made->orphaned = a_other.rec().orphaned;
	made->cls = a_other.class_record_->cls;
	if (a_other.inline_) {
		inline_ = true;
		inl_stride_ = a_other.inl_stride_;
		made->count = a_other.class_record_->count;
	}
	if (a_listed && !made->orphaned) { enlist(*made); }
}

void script_array::record_take(script_array& a_other) noexcept {
	class_record_ = a_other.class_record_;
	rec().node = this;
	a_other.class_record_ = nullptr;
	if (!a_other.inline_) { return; }
	inline_ = true;
	inl_stride_ = a_other.inl_stride_;
	a_other.values_.~vector();
	new (&a_other.objs_) std::vector<obj_slot>();
	a_other.inline_ = false;
	a_other.inl_stride_ = 0;
}

// The buffer is safe from this node; its elements are the admission's to guard: a push into spare room and a pop ask nothing here (a Debug region's join
// compares what its lanes only read, and the sizes of what they write)
void script_array::borrow_elements(const script_array& a_source) {
	assert(kind_ == kind_t::hetero && values_.empty() && !borrowed_ && !a_source.borrowed_);
	if (a_source.class_record_) { record_copy(a_source, /*a_listed*/ false); }
	values_.~vector();
	kind_ = a_source.kind_;
	// Every lane is a std::vector, three words on the element buffer: this node reads and writes elements through a copy of a_source's words, and
	// return_elements forgets them, so a_source alone ever frees or moves the buffer. A Debug MSVC vector starts with a fourth, its proxy: the copy's
	// names a_source's vector, the one an iterator over this buffer has to be checked against, and locks as any two threads' reads of one vector do
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
	constexpr size_t k_vector_words = 4;
#else
	constexpr size_t k_vector_words = 3;
#endif
	const auto borrow = [](auto& a_lane, const auto& a_from) {
		static_assert(sizeof(a_from) == k_vector_words * sizeof(void*), "this standard library's vector is more than its buffer's words: borrow_elements cannot copy it");
		std::memcpy(static_cast<void*>(&a_lane), static_cast<const void*>(&a_from), sizeof(a_from));
		assert(a_lane.data() == a_from.data() && a_lane.size() == a_from.size() && a_lane.capacity() == a_from.capacity());
	};
	switch (lane()) {
		case lane_t::values: borrow(values_, a_source.values_); break;
		case lane_t::ints: borrow(ints_, a_source.ints_); break;
		case lane_t::floats: borrow(floats_, a_source.floats_); break;
		case lane_t::bytes: borrow(bytes_, a_source.bytes_); break;
		case lane_t::strs: borrow(strs_, a_source.strs_); break;
		case lane_t::objs: borrow(objs_, a_source.objs_); break;
	}
	borrowed_ = true;
}

namespace {
	// A vector's last three words are its buffer's first, last and end, or in libc++'s newer layout (Emscripten's) the first, the size and the capacity
	template <class T> void point_slots(std::vector<T>& a_lane, std::type_identity_t<T>* a_first, size_t a_count) noexcept {
#ifdef _LIBCPP_ABI_VECTOR_LAYOUT_SIZE_BASED
		const uintptr_t words[] = { reinterpret_cast<uintptr_t>(a_first), a_count, a_count };
#else
		T* const words[] = { a_first, a_first + a_count, a_first + a_count };
#endif
		std::memcpy(reinterpret_cast<unsigned char*>(&a_lane) + sizeof(a_lane) - sizeof(words), words, sizeof(words));
		assert(a_lane.data() == a_first && a_lane.size() == a_count && a_lane.capacity() == a_count);
	}
}

void script_array::borrow_range(size_t a_first, size_t a_count) {
	const script_array& program = detail::program_array(*this);
	assert(borrowed_ && !lent_from() && a_first + a_count <= program.size());
	if (live_elem_refs) { views_removed_from(0); }
	if (inline_) {
		rec().leave_where([](size_t) { return true; }, inl_stride_);
		rec().count = a_count;
	}
	++elem_version;
	const auto point = [a_first, a_count](auto& a_lane, const auto& a_from, size_t a_width) {
		point_slots(a_lane, const_cast<std::remove_cvref_t<decltype(a_lane[0])>*>(a_from.data()) + a_first * a_width, a_count * a_width);
	};
	switch (lane()) {
		case lane_t::values: point(values_, program.values_, inline_ ? inl_stride_ : 1); break;
		case lane_t::ints: point(ints_, program.ints_, 1); break;
		case lane_t::floats: point(floats_, program.floats_, 1); break;
		case lane_t::bytes: point(bytes_, program.bytes_, is_vec_kind(kind_) ? vec_stride(kind_) * 4 : 1); break;
		case lane_t::strs: point(strs_, program.strs_, 1); break;
		case lane_t::objs: point(objs_, program.objs_, 1); break;
	}
}

void script_array::lend_elements(const script_array& a_source, detail::worker_view& a_view) {
	assert(kind_ == kind_t::hetero && values_.empty() && !borrowed_ && !a_source.borrowed_ && !a_source.inline_ && a_source.class_record_);
	static_assert(sizeof(obj_slot) == 2 * sizeof(void*), "an empty slot is two words of zero");
	const size_t count = a_source.boxed_objs().size();
	switch_lane(kind_t::obj);
	record_copy(a_source, /*a_listed*/ false);
	rec().lent.reset(new class_record::lent_elements{ &a_source, &a_view, {} });
	obj_slot* const slots = static_cast<obj_slot*>(std::calloc(count + 1, sizeof(obj_slot)));   // a page no read gets to is never touched
	if (!slots) { throw std::bad_alloc(); }
	point_slots(objs_, slots, count);
	borrowed_ = true;
}

const script_array* script_array::lent_from() const noexcept { return borrowed_ && class_record_ && rec().lent ? rec().lent->program : nullptr; }

void script_array::lend_object(size_t i) const {
	if (!lent_from()) { return; }   // a null of the program's
	detail::cb_from_object(const_cast<script_array*>(this))->note_lane();   // the one lane that reads this node
	class_record::lent_elements& lent = *rec().lent;
	const obj_slot& source = lent.program->boxed_objs()[i];
	obj_slot& own = const_cast<obj_slot&>(objs_[i]);
	own.tag = source.tag;
	if (!source.handle) { return; }
	lent.filled.push_back(i);
	detail::deep_copy_work work;
	work.view = lent.view;
	own.handle = script_value::parallel_detached_object(source.handle.get(), source.tag, owner, nullptr, work, 0).unchecked_object_handle();
}

void script_array::every_object() const {
	if (inline_) { return demote_inline(); }
	for (size_t i = 0, count = lent_from() ? objs_.size() : 0; i < count; ++i) { (void)object_slot(i); }
}

// The last made first
void script_array::drop_lent_copies() noexcept {
	if (!lent_from()) { return; }
	class_record::lent_elements& lent = *rec().lent;
	lent.view->objects_copied += lent.filled.size();
	for (size_t k = lent.filled.size(); k-- > 0;) { objs_[lent.filled[k]].handle = nullptr; }
	lent.filled.clear();
}

// A lent node's copies and its buffer: the lane is left unmade
void script_array::drop_lent_objects() noexcept {
	drop_lent_copies();
	std::free(objs_.data());
	point_slots(objs_, nullptr, 0);
	objs_.~vector();
	rec().lent.reset();
}

void script_array::return_elements() noexcept {
	if (!borrowed_) { return; }
	if (live_elem_refs) { views_removed_from(0); }
	if (lent_from()) { drop_lent_objects(); }
	if (class_record_) { record_release(); }
	borrowed_ = false;
	construct_lane();
}

void script_array::own_elements() {
	if (!borrowed_) { return; }
	const auto copy = [](auto& a_lane) {
		using lane_vector = std::remove_reference_t<decltype(a_lane)>;
		lane_vector own(std::as_const(a_lane));
		new (&a_lane) lane_vector(std::move(own));
	};
	switch (lane()) {
		case lane_t::values: copy(values_); break;
		case lane_t::ints: copy(ints_); break;
		case lane_t::floats: copy(floats_); break;
		case lane_t::bytes: copy(bytes_); break;
		case lane_t::strs: copy(strs_); break;
		case lane_t::objs:
			if (lent_from()) {
				std::vector<obj_slot> all(objs());
				drop_lent_objects();
				new (&objs_) std::vector<obj_slot>(std::move(all));
			} else {
				copy(objs_);
			}
			break;
	}
	borrowed_ = false;
	note_grown();
	if (!class_record_) { return; }
	if (inline_) { inline_rebase_views(); }
	if (!rec().orphaned) { enlist(rec()); }
}

void script_array::inline_copy_from(const script_array& a_other) {
	if (borrowed_) { return_elements(); }
	destroy_lane();
	kind_ = kind_t::obj;
	new (&values_) std::vector<script_value>(a_other.values_);
	record_copy(a_other);
}

void script_array::inline_watch_structure(std::vector<script_value>* a_sink) noexcept {
	if (!class_record_) { return; }
	rec().structure_sink = inline_ ? a_sink : nullptr;
	inline_watched_ = rec().structure_sink != nullptr;
}

void script_array::record_release() noexcept {
	if (inline_watched_) { demote_inline(); }
	class_record* r = &rec();
	if (inline_) {
		inline_table_turn turn(*r, owner);
		r->leave_where([](size_t) { return true; }, inl_stride_);
	} else if (!borrowed_) {
		boxed_elements_leave(0, objs_.size());
	}
	leave_lists(*r);
	inline_ = false;
	inl_stride_ = 0;
	class_record_ = nullptr;
	delete r;
}

void script_array::boxed_elements_leave(size_t a_first, size_t a_end, const std::vector<uint8_t>* a_kept) noexcept {
	if (a_kept) {
		for (size_t i = objs_.size(); i-- > 0;) {
			if (i >= a_kept->size() || !(*a_kept)[i]) { boxed_survivor_relinks(objs_[i]); }
		}
		return;
	}
	for (size_t i = (std::min)(a_end, objs_.size()); i-- > a_first;) { boxed_survivor_relinks(objs_[i]); }
}

void script_array::boxed_elements_release() noexcept {
	for (const obj_slot& slot : objs_) {
		if (!slot.handle || !slot.handle->is_instance()) { continue; }
		class_instance* instance = slot.handle->unchecked_instance();
		if (class_definition* cls = instance->get_class_definition()) { cls->relink_standalone(instance); }
	}
	class_record* r = &rec();
	leave_lists(*r);
	class_record_ = nullptr;
	delete r;
}

script_value script_array::inline_view(size_t i, engine* eng) const {
	class_record& r = rec();
	inline_table_turn turn(r, owner);
	return script_value(r.entry_for(i, const_cast<script_array*>(this)->inline_element(i), inl_stride_, turn.shared()).handle, r.tag, eng);
}

class_instance* script_array::inline_view_instance(size_t i) const {
	class_record& r = rec();
	inline_table_turn turn(r, owner);
	return r.entry_for(i, const_cast<script_array*>(this)->inline_element(i), inl_stride_, turn.shared()).view;
}

bool script_array::inline_view_current(size_t i, const script_value& a_view) const noexcept {
	if (a_view.raw_storage_index() != script_value::TYPEID_OBJECT) { return false; }
	const auto& holder = a_view.unchecked_object_handle();
	return holder && holder->is_instance() && class_definition::inline_view_base(*holder->unchecked_instance()) == inline_element(i);
}

script_value script_array::inline_copy_out(size_t i, engine* eng) const {
	return script_value(inline_view_handle(rec().pin->inline_box(inline_element(i), inl_stride_)), rec().tag, eng);
}

script_value script_array::inline_pop_value(engine* eng) {
	const size_t last = class_record_->count - 1;
	script_value result(std::monostate{}, eng);
	{
		inline_table_turn turn(rec(), owner);
		class_record& r = rec();
		class_record::view_entry* held = r.find(last);
		if (!held && !r.spares.empty()) {
			// a parked view takes the element: the truncate below evacuates it into the popped object, and no instance is made
			class_record::view_entry spare = std::move(r.spares.back());
			r.spares.pop_back();
			class_definition::inline_point_view(*spare.view, inline_element(last), inl_stride_);
			spare.index = last;
			r.add(std::move(spare));
			held = r.find(last);
		}
		if (held) { result = script_value(held->handle, r.tag, eng); }   // the popped object: the view its holders and references see, or one the evacuation makes its own
	}
	if (result.raw_storage_index() != script_value::TYPEID_OBJECT) { result = inline_copy_out(last, eng); }
	inline_truncate(last);
	return result;
}

bool script_array::inline_admits(const script_value& a_source) const noexcept {
	return inline_element_source(a_source, class_record_->cls) != nullptr;
}

bool script_array::inline_assign(size_t i, const script_value& a_source) {
	class_instance* source = inline_source_of_class(a_source, class_record_->cls);
	if (!source) { return false; }
	class_definition::inline_assign_cells(inline_element(i), *source, inl_stride_);
	return true;
}

void script_array::inline_grow(size_t a_count) {
	if (borrowed_) [[unlikely]] { own_elements(); }
	const script_value* before = values_.data();
	values_.reserve(a_count * inl_stride_);
	if (values_.data() != before) {
		++elem_version;
		inline_rebase_views();
		note_grown();
	}
}

bool script_array::inline_append(script_value& a_source) {
	class_instance* source = inline_element_source(a_source, class_record_->cls);
	if (!source) { return false; }
	if (class_record_->count == capacity()) [[unlikely]] { inline_grow((std::max)(k_first_room, class_record_->count * 2)); }
	const size_t at = values_.size();
	for (uint32_t slot = 0; slot < inl_stride_; ++slot) { values_.emplace_back(script_value::make_invalid(owner)); }
	++class_record_->count;
	class_definition::inline_assign_cells(values_.data() + at, *source, inl_stride_);
	return true;
}

bool script_array::inline_replace(size_t i, const script_value& a_source) {
	class_instance* source = inline_source_of_class(a_source, class_record_->cls);
	if (!source) { return false; }
	if (class_definition::inline_view_base(*source) == inline_element(i)) { return true; }   // the element itself
	{
		inline_table_turn turn(rec(), owner);
		rec().leave_where([i](size_t index) { return index == i; }, inl_stride_);
	}
	class_definition::inline_assign_cells(inline_element(i), *source, inl_stride_);
	return true;
}

bool script_array::inline_insert(size_t i, const script_value& a_source) {
	class_instance* source = inline_element_source(a_source, class_record_->cls);
	if (!source) { return false; }
	if (class_record_->count == capacity()) [[unlikely]] { inline_grow((std::max)(k_first_room, class_record_->count * 2)); }
	const auto end = static_cast<std::ptrdiff_t>(values_.size()), at = static_cast<std::ptrdiff_t>(i * inl_stride_);
	for (uint32_t slot = 0; slot < inl_stride_; ++slot) { values_.emplace_back(script_value::make_invalid(owner)); }
	std::move_backward(values_.begin() + at, values_.begin() + end, values_.end());
	for (uint32_t slot = 0; slot < inl_stride_; ++slot) { values_[static_cast<size_t>(at) + slot] = script_value::make_invalid(owner); }
	++class_record_->count;
	++elem_version;
	inline_table_turn turn(rec(), owner);
	for (auto& e : rec().views) {
		if (e.index >= i) { ++e.index; }
	}
	rec().reindex();
	for (auto& e : rec().views) { class_definition::inline_repoint_view(*e.view, inline_element(e.index), inl_stride_); }
	class_definition::inline_assign_cells(inline_element(i), *source, inl_stride_);   // a source among the elements is read where it moved to
	return true;
}

void script_array::inline_truncate(size_t a_first) {
	{
		inline_table_turn turn(rec(), owner);
		rec().leave_where([a_first](size_t index) { return index >= a_first; }, inl_stride_);
	}
	detail::drop_elements_from(values_, a_first * inl_stride_);
	class_record_->count = a_first;
	++elem_version;
}

void script_array::inline_erase(size_t i) {
	{
		inline_table_turn turn(rec(), owner);
		class_record& r = rec();
		r.leave_where([i](size_t index) { return index == i; }, inl_stride_);
		for (auto& e : r.views) {
			if (e.index > i) { --e.index; }
		}
		r.reindex();
	}
	const auto first = values_.begin() + static_cast<std::ptrdiff_t>(i * inl_stride_);
	values_.erase(first, first + inl_stride_);
	--class_record_->count;
	++elem_version;
	inline_rebase_views();
}

void script_array::inline_retain(const std::vector<uint8_t>& a_kept) {
	const size_t count = class_record_->count;
	auto kept = [&](size_t i) { return i < a_kept.size() && a_kept[i]; };
	std::vector<size_t> moved_to(count, 0);
	size_t out = 0;
	for (size_t i = 0; i < count; ++i) {
		moved_to[i] = out;
		if (kept(i)) { ++out; }
	}
	{
		inline_table_turn turn(rec(), owner);
		class_record& r = rec();
		r.leave_where([&](size_t index) { return !kept(index); }, inl_stride_);
		for (auto& e : r.views) { e.index = moved_to[e.index]; }
		r.reindex();
	}
	const size_t stride = inl_stride_;
	for (size_t i = 0; i < count; ++i) {
		if (!kept(i) || moved_to[i] == i) { continue; }
		for (size_t c = 0; c < stride; ++c) { values_[moved_to[i] * stride + c] = std::move(values_[i * stride + c]); }
	}
	detail::drop_elements_from(values_, out * stride);
	class_record_->count = out;
	++elem_version;
	inline_rebase_views();
}

void script_array::inline_permute(const std::vector<size_t>& a_order) {
	if (borrowed_) [[unlikely]] { own_elements(); }
	const size_t count = class_record_->count;
	const size_t stride = inl_stride_;
	std::vector<script_value> moved;
	moved.reserve(values_.size());
	std::vector<size_t> now_at(count, 0);
	for (size_t i = 0; i < count; ++i) {
		now_at[a_order[i]] = i;
		for (size_t c = 0; c < stride; ++c) { moved.push_back(std::move(values_[a_order[i] * stride + c])); }
	}
	values_.swap(moved);
	++elem_version;
	inline_table_turn turn(rec(), owner);
	for (auto& e : rec().views) { e.index = now_at[e.index]; }
	rec().reindex();
	for (auto& e : rec().views) { class_definition::inline_repoint_view(*e.view, inline_element(e.index), static_cast<uint32_t>(stride)); }
}

void script_array::inline_swap(size_t i, size_t j) {
	if (i == j) { return; }
	for (size_t c = 0; c < inl_stride_; ++c) { std::swap(values_[i * inl_stride_ + c], values_[j * inl_stride_ + c]); }
	++elem_version;
	inline_table_turn turn(rec(), owner);
	bool moved = false;
	for (auto& e : rec().views) {
		if (e.index == i || e.index == j) {
			e.index = e.index == i ? j : i;
			class_definition::inline_repoint_view(*e.view, inline_element(e.index), inl_stride_);
			moved = true;
		}
	}
	if (moved) { rec().reindex(); }
}

void script_array::inline_rebase_views() noexcept {
	inline_table_turn turn(rec(), owner);
	for (auto& e : rec().views) { class_definition::inline_repoint_view(*e.view, inline_element(e.index), inl_stride_); }
}

void script_array::demote_inline() const {
	auto* self = const_cast<script_array*>(this);
	if (!inline_) { return; }
	if (borrowed_) { self->own_elements(); }
	class_record* r = &rec();
	const uint32_t stride = inl_stride_;
	const size_t count = class_record_->count;
	std::vector<obj_slot> slots;
	slots.reserve(count);
	std::vector<class_record::view_entry> spares;
	{
		inline_table_turn turn(*r, owner);
		for (size_t i = 0; i < count; ++i) {
			if (class_record::view_entry* viewed = r->find(i)) {
				// the element's view is its object from now on: whatever holds it keeps holding the element
				r->pin->inline_evacuate_view(*viewed->view, stride);
				slots.push_back(obj_slot{viewed->handle, r->tag});
				continue;
			}
			slots.push_back(obj_slot{inline_view_handle(r->pin->inline_box(self->inline_element(i), stride)), r->tag});
		}
		r->views.clear();
		r->where.reset();
		r->indexed = false;
		spares.swap(r->spares);
	}
	self->values_.~vector();
	new (&self->objs_) std::vector<obj_slot>(std::move(slots));
	self->inline_ = false;
	self->inl_stride_ = 0;
	++self->elem_version;
	r->count = 0;
	if (std::vector<script_value>* sink = r->structure_sink) {
		for (const obj_slot& slot : self->objs_) { sink->push_back(script_value(slot.handle, slot.tag, owner)); }
		r->structure_sink = nullptr;
		self->inline_watched_ = false;
	}
}

bool script_array::promote_inline() {
	if (inline_ || !class_record_ || kind_ != kind_t::obj || rec().orphaned) { return false; }
	class_definition* cls = rec().pin.get();
	for (const obj_slot& slot : objs_) {
		if (!slot.handle || slot.handle.use_count() > 1 || !slot.handle->is_instance()) { return false; }
		const class_instance& element = *slot.handle->unchecked_instance();
		if (element.get_class_definition() != cls || class_definition::inline_view_named(element)) { return false; }
	}
	const uint32_t stride = cls->field_slot_count();
	std::vector<script_value> cells;
	cells.reserve(objs_.size() * stride);
	for (const obj_slot& slot : objs_) {
		class_instance& instance = *slot.handle->unchecked_instance();
		for (uint32_t c = 0; c < stride; ++c) {
			cells.push_back(script_value::make_invalid(owner));
			if (const script_value* from = instance.field_slot_value(c)) { class_definition::inline_copy_cell(&cells.back(), from); }
		}
	}
	const size_t count = objs_.size();
	std::vector<obj_slot> dying;
	dying.swap(objs_);
	objs_.~vector();
	new (&values_) std::vector<script_value>(std::move(cells));
	inline_ = true;
	inl_stride_ = stride;
	++elem_version;
	class_record_->count = count;
	detail::drop_elements_from(dying, 0);   // nothing else holds them: they die, last first
	return true;
}

size_t script_array::inline_index_of(const script_value& a_view) const noexcept {
	const script_value* base = class_definition::inline_view_base(*a_view.unchecked_object_handle()->unchecked_instance());
	return static_cast<size_t>(base - values_.data()) / inl_stride_;
}

script_value* script_array::inline_append_made(const std::pair<uint32_t, script_value>* a_plan) {
	if (values_.capacity() - values_.size() < inl_stride_) [[unlikely]] { inline_grow((std::max)(k_first_room, class_record_->count * 2)); }
	const size_t at = values_.size();
	for (uint32_t slot = 0; slot < inl_stride_; ++slot) { values_.push_back(a_plan[slot].second); }
	++class_record_->count;
	return values_.data() + at;
}

void script_array::inline_assign_from_cells(size_t i, const script_value* a_cells) {
	script_value* to = inline_element(i);
	for (uint32_t slot = 0; slot < inl_stride_; ++slot) { class_definition::inline_copy_cell(to + slot, a_cells + slot); }
}

static class_definition* inline_values_element_class(const type_info* a_element, const engine* a_engine) {
	if (!a_engine || !a_element || a_element->is_enum || a_element->type_name.empty()) { return nullptr; }
	return a_element->id ? detail::engine_access::registered_class(*a_engine, a_element->id)
	                     : detail::engine_access::get_class_definition(*a_engine, a_element->type_name).get();
}

static bool inline_values_keep_inline(const class_definition& a_class, const engine& a_engine) {
	// A deferred post_load still names the restored object. Packing its fields now would strand the hook on a copy.
	return detail::engine_access::inline_elements(a_engine) && a_engine.get_backend_type() == backend_type::vm &&
	       !detail::engine_access::parallel_region_active(a_engine) && a_class.inline_eligible() &&
	       !(detail::engine_access::restoring_data(a_engine) && a_class.method_ptr(detail::engine_access::symbolize(a_engine, "post_load")));
}

// make_array's choice: an array of an inline-eligible class in a VM engine keeps its elements inline (an interpreter engine stays
// boxed: the parity oracle; a region's arrays too, whose memos only the barrier fills); either way it joins its class's arrays
void inline_values_choose(script_array& a_node, const type_info* a_element, engine* a_engine) {
	class_definition* const element_class = inline_values_element_class(a_element, a_engine);
	if (!element_class) { return; }
	if (inline_values_keep_inline(*element_class, *a_engine)) {
		a_node.make_inline(element_class, a_element);
		return;
	}
	a_node.register_class_elements(element_class, a_element);
}

// inline_values_choose's verdict for an array of this element type made now: 2 inline, 1 boxed instances, 0 no class of that name (yet)
uint8_t inline_values_verdict(const type_info* a_element, const engine* a_engine) {
	const class_definition* const element_class = inline_values_element_class(a_element, a_engine);
	if (!element_class) { return 0; }
	return inline_values_keep_inline(*element_class, *a_engine) ? 2 : 1;
}

} // namespace jai
