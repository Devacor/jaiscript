#pragma once

#ifndef __JAISCRIPT_DETAIL_THREAD_POOL_ACCESS_HPP__
#define __JAISCRIPT_DETAIL_THREAD_POOL_ACCESS_HPP__

// The library's own reach into jai::thread_pool, for parallel regions and their tests: construction
// with fault checkpoints, a region's pinned task set in one submission, and the workers' thread ids.

#include <jaiscript/thread_pool.hpp>
#include <memory>
#include <thread>
#include <utility>

namespace jai::detail {

    struct thread_pool_access {
        static std::unique_ptr<thread_pool> make(size_t worker_count, const fault_injection* faults,
                                                 thread_pool::thread_speed speed = thread_pool::normal_threads);

        // A fork-join region's whole pinned task set in one lock and at most one wake; order within
        // a worker's queue matches the span's order. Moves each task out of the span.
        static void submit_pinned_batch(thread_pool& pool, std::pair<size_t, thread_pool::task_type>* tasks, size_t count,
                                        const fault_injection* faults = nullptr);

        // thread_pool::submit_batch with fault checkpoints
        static void submit_batch(thread_pool& pool, std::vector<thread_pool::task_type> tasks, thread_pool::task_type then,
                                 thread_pool::then_on where, const fault_injection* faults);

        // How long a joiner spins before it parks: the spin budget while batches arrive that densely, else 0
        static int64_t join_spin_ns(const thread_pool& pool) noexcept;
        // Opens or extends a window `nanoseconds` long in which no worker parks; parked ones wake and spin
        static void spinup(thread_pool& pool, int64_t nanoseconds);
        // The pool's wake counts under its lock (a parked worker is waiting, never between its count and its check): workers a spinup
        // woke, pinned tasks that found their worker parked, workers parked now, tasks submitted and not finished (a revoked one included)
        struct wake_counts {
            uint64_t spinup_wakes = 0;
            uint64_t submit_wakes = 0;
            size_t parked = 0;
            size_t outstanding = 0;
        };
        static wake_counts wakes(const thread_pool& pool);
        // One step of a spin wait: pause hints for a burst, then a yield to the OS each step
        static void spin_pause(uint32_t& spins) noexcept;
        // Every submit_to(worker, ...) task observes exactly this id from std::this_thread::get_id().
        static std::thread::id worker_thread_id(const thread_pool& pool, size_t worker);
    };

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_THREAD_POOL_ACCESS_HPP__
