#pragma once

#ifndef __JAISCRIPT_DETAIL_PUBLISHED_COPY_HPP__
#define __JAISCRIPT_DETAIL_PUBLISHED_COPY_HPP__

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace jai::detail {

	// A process-wide table engines read on their own threads while a registration may change it: a read takes no lock, for it reads a
	// copy that never changes, made at the first read after a change
	template<typename Table>
	class published_copy {
	public:
		// The copy in force, null after a change until a read makes the next
		const Table* current() const noexcept { return current_.load(std::memory_order_acquire); }

		const Table& read(const Table& a_table, std::mutex& a_table_lock) const {
			if (const Table* result = current()) { return *result; }
			std::lock_guard guard(a_table_lock);
			if (const Table* result = current()) { return *result; }   // another thread made it meanwhile
			copies_.push_back(std::make_unique<const Table>(a_table));
			current_.store(copies_.back().get(), std::memory_order_release);
			return *copies_.back();
		}

		// The table changed: called under its lock
		void let_go() noexcept { current_.store(nullptr, std::memory_order_release); }

	private:
		mutable std::atomic<const Table*> current_{nullptr};
		mutable std::vector<std::unique_ptr<const Table>> copies_;   // another thread may still be reading an older one
	};

}

#endif
