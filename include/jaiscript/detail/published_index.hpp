#pragma once

#ifndef __JAISCRIPT_DETAIL_PUBLISHED_INDEX_HPP__
#define __JAISCRIPT_DETAIL_PUBLISHED_INDEX_HPP__

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace jai::detail {

	// A process-wide index engines read on their own threads while a registration may add to it: a read takes no lock, a change is made
	// under its owner's. A full table is followed by one twice its size, so those kept for a thread still reading one never outgrow it.
	// It holds pointers: its owner keeps each value alive
	template<typename Key, typename Value>
	class published_index {
	public:
		Value* find(const Key& a_key) const {
			const entry* found = entry_of(a_key);
			return found ? found->value.load(std::memory_order_acquire) : nullptr;
		}

		template<typename Visit>
		void for_each(Visit a_visit) const {
			const table* current = current_.load(std::memory_order_acquire);
			for (size_t i = 0; current && i <= current->mask; ++i) {
				const entry* held = current->slots[i].load(std::memory_order_acquire);
				if (Value* value = held ? held->value.load(std::memory_order_acquire) : nullptr) { a_visit(held->key, *value); }
			}
		}

		void set(const Key& a_key, Value* a_value) {
			if (entry* known = entry_of(a_key)) {
				known->value.store(a_value, std::memory_order_release);
				return;
			}
			if (tables_.empty() || (entries_.size() + 1) * 2 > tables_.back()->mask + 1) { grow(); }
			entries_.push_back(std::make_unique<entry>(a_key, a_value));
			place(*tables_.back(), entries_.back().get());
		}

		void erase(const Key& a_key) { if (entry* known = entry_of(a_key)) { known->value.store(nullptr, std::memory_order_release); } }

	private:
		struct entry {
			entry(const Key& a_key, Value* a_value) : key(a_key), value(a_value) {}
			const Key key;
			std::atomic<Value*> value;   // null once erased
		};

		struct table {
			explicit table(size_t a_size) : mask(a_size - 1), slots(std::make_unique<std::atomic<entry*>[]>(a_size)) {}
			const size_t mask;
			std::unique_ptr<std::atomic<entry*>[]> slots;   // at most half full: a probe ends at an empty one
		};

		entry* entry_of(const Key& a_key) const {
			const table* current = current_.load(std::memory_order_acquire);
			if (!current) { return nullptr; }
			for (size_t i = first_slot(a_key, *current);; i = (i + 1) & current->mask) {
				entry* held = current->slots[i].load(std::memory_order_acquire);
				if (!held || held->key == a_key) { return held; }
			}
		}

		// Spread before masking: std::hash may hand back an address, whose low bits are all alike
		static size_t first_slot(const Key& a_key, const table& a_table) {
			const size_t hash = std::hash<Key>{}(a_key);
			return (hash ^ (hash >> 7) ^ (hash >> 17)) & a_table.mask;
		}

		static void place(table& a_table, entry* a_entry) {
			size_t i = first_slot(a_entry->key, a_table);
			while (a_table.slots[i].load(std::memory_order_relaxed)) { i = (i + 1) & a_table.mask; }
			a_table.slots[i].store(a_entry, std::memory_order_release);
		}

		void grow() {
			auto larger = std::make_unique<table>(tables_.empty() ? 16 : (tables_.back()->mask + 1) * 2);
			for (const auto& held : entries_) { place(*larger, held.get()); }
			tables_.push_back(std::move(larger));
			current_.store(tables_.back().get(), std::memory_order_release);
		}

		std::atomic<const table*> current_{nullptr};
		std::vector<std::unique_ptr<table>> tables_;
		std::vector<std::unique_ptr<entry>> entries_;
	};

}

#endif
