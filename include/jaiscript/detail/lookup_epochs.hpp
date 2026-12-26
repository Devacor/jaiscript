#pragma once

#include <cstdint>
#include <iterator>
#include <limits>
#include <map>

namespace jai::detail {

// What the vm's lookup caches are kept under. Every number is given once, by one 64-bit counter, for one thing: an environment's change, or a
// view's turn since the last change. A remembered number that is met again therefore means what it meant.
//
// A view is a range of runs (unit_stamp::seq) that see the same cells of every name several units declare: one begins at each run that
// declared such a cell. The functions two runs of a unit make of one body share its compiled code, so where their views differ the numbers do.
class lookup_epochs {
public:
	lookup_epochs() = default;
	lookup_epochs(const lookup_epochs&) = delete;
	lookup_epochs& operator=(const lookup_epochs&) = delete;

	// Holds while no environment changes and the running code's view is the same; it holds again when that view's code runs again
	[[nodiscard]] std::uint64_t now() const noexcept { return now_; }
	std::uint64_t change() noexcept { return now_ = ++given_; }

	void enter(std::uint64_t a_run) noexcept {
		if (a_run >= view_begin_ && a_run < view_end_) { return; }
		change_view(a_run);
	}

	// What an answer that rests on one environment (its own number) and on the view is kept under: it outlives other environments' changes
	[[nodiscard]] std::uint64_t as_seen(std::uint64_t a_environment) noexcept {
		if (!view_) { return a_environment; }
		if (view_->environment != a_environment || view_->seen < moved_) {
			view_->environment = a_environment;
			view_->seen = ++given_;
		}
		return view_->seen;
	}

	// A run's cell joins those of the names several units declare, or leaves them; bindings_moved follows, before any code runs
	void add_cell(std::uint64_t a_run) {
		leave_view();
		views_.try_emplace(0);
		++views_[a_run].cells;
	}
	void drop_cell(std::uint64_t a_run) noexcept {
		leave_view();
		if (const auto held = views_.find(a_run); held != views_.end() && --held->second.cells == 0 && a_run != 0) { views_.erase(held); }
	}
	void bindings_moved(std::uint64_t a_running) noexcept {
		leave_view();
		changed_ = moved_ = ++given_;
		if (views_.empty()) {
			now_ = given_;
			view_end_ = std::numeric_limits<std::uint64_t>::max();
			return;
		}
		change_view(a_running);
	}

	// An engine that has given this many numbers goes on from there
	void skip_to(std::uint64_t a_given) noexcept { if (a_given > given_) { given_ = a_given; change(); } }

private:
	struct view {
		std::uint64_t cells = 0;         // the view goes with its run's last one; the first view, of the runs before any of them, stays
		std::uint64_t epoch = 0;         // now() when its code last ran
		std::uint64_t environment = 0;   // as_seen's last question
		std::uint64_t seen = 0;          // and its answer
	};

	void leave_view() noexcept {
		if (view_ && now_ != view_->epoch) { view_->epoch = changed_ = now_; }   // an environment changed since it was entered
		view_ = nullptr;
		view_begin_ = view_end_ = 0;
	}
	void change_view(std::uint64_t a_run) noexcept {
		leave_view();
		const auto next = views_.upper_bound(a_run);
		const auto entered = std::prev(next);
		view_begin_ = entered->first;
		view_end_ = next == views_.end() ? std::numeric_limits<std::uint64_t>::max() : next->first;
		view_ = &entered->second;
		if (view_->epoch < changed_) { view_->epoch = ++given_; }
		now_ = view_->epoch;
	}

	std::uint64_t now_ = 1;
	std::uint64_t given_ = 1;
	std::uint64_t view_begin_ = 0;
	std::uint64_t view_end_ = std::numeric_limits<std::uint64_t>::max();   // one view, until several units declare a name
	view* view_ = nullptr;
	std::uint64_t changed_ = 0;   // the last environment change, as of the last change of view
	std::uint64_t moved_ = 0;     // the last bindings_moved
	std::map<std::uint64_t, view> views_;   // by its first run
};

} // namespace jai::detail
