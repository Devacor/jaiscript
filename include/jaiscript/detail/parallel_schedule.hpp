#ifndef __JAISCRIPT_DETAIL_PARALLEL_SCHEDULE_HPP__
#define __JAISCRIPT_DETAIL_PARALLEL_SCHEDULE_HPP__

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace jai::detail {

// The counted form's range (parallel_for (int i = a; i < b; i += k)): element p is a + p * k, never stored. Every value is an int
// (parallel_counted_range refused a last step that would overflow), so the unsigned walk names it exactly
struct parallel_counted_sequence {
	int64_t start = 0;
	uint64_t size = 0;   // |k|
	bool up = true;
	size_t n = 0;
	int64_t step = 1;   // k as the statement writes it: what its own ++, --, += or -= takes
	int64_t at(size_t p) const noexcept {
		const uint64_t travel = static_cast<uint64_t>(p) * size;
		return static_cast<int64_t>(up ? static_cast<uint64_t>(start) + travel : static_cast<uint64_t>(start) - travel);
	}
};

// A region's blocks, handed out in increasing order to whichever worker finishes its block first: a busy core takes fewer blocks.
// A worker claims its first block when it starts, so one that starts late holds none back; owner records who ran each block (the
// join reads an index-written slot back from it).
// A worker stops at its first error, the least index it ran, and every lower block was taken and ran to its end or to a lower
// error, so the least failing iteration over the workers is the serial loop's
struct parallel_block_schedule {
	std::atomic<size_t> next{0};
	size_t block = 1;
	size_t blocks = 0;
	size_t n = 0;
	std::vector<uint32_t> owner;
};

// one worker's place in the schedule: the element it is on, whose stream a random draws from and whose number what the join puts in order
// carries, and its block's end
struct parallel_schedule_cursor {
	parallel_block_schedule* schedule = nullptr;   // null: the worker's part is one block
	uint32_t worker = 0;
	size_t index = std::numeric_limits<size_t>::max();   // the last one's from the worker's end on; before its start, no element's
	size_t block_end = 0;
	// Where the region counts or draws by the element, the statement's own loop runs one at a time (one_element), or it is the VM's walk of an
	// array, whose step says which one of the run it took (noted; vm_backend::note_walked_element)
	bool one_element = false;
	bool noted = false;
	size_t run_first = 0;
	size_t ran = 0;   // elements this worker took (the region's cost model)
	void (*block_begins)(void* lane, size_t first, size_t end) = nullptr;   // where elements share a map's key: the block's become the lane's own
	void* lane = nullptr;

	bool take(size_t b) {
		if (b >= schedule->blocks) { return false; }
		schedule->owner[b] = worker;
		index = b * schedule->block;
		block_end = index + schedule->block < schedule->n ? index + schedule->block : schedule->n;
		ran += block_end - index;
		if (block_begins) { block_begins(lane, index, block_end); }
		return true;
	}
	// false: no block is left
	bool advance() {
		if (index + 1 < block_end) { return ++index, true; }
		return schedule && take(schedule->next.fetch_add(1, std::memory_order_relaxed));
	}
	// The end of the elements the statement's own loop runs in one go. What the worker keeps for the join meanwhile stands at the last of them:
	// its own entries are in order, and it stops at its first error, so the join's order and its least failing element are the same
	size_t run_end() {
		if (one_element) { return index + 1; }
		run_first = index;
		if (!noted) { index = block_end - 1; }
		return block_end;
	}
};

}

#endif
