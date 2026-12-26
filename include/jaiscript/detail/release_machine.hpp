#pragma once

#ifndef __JAISCRIPT_DETAIL_RELEASE_MACHINE_HPP__
#define __JAISCRIPT_DETAIL_RELEASE_MACHINE_HPP__

// A dying object's members past a native destruction depth (engine::release_recursion_limit) die on this engine-owned
// stack instead of the native one, in exactly the order recursion would kill them: the stack's top dies first and
// everything one release step drops natively is deferred onto it in drop order, so a step's children die depth first
// before the next step. A dying instance whose chain declares a destructor is a frame: its levels' bodies and own fields
// run as actions, as class_definition::destroy_levels runs them. Script entered while a step drops values (a host
// destructor's callback) first finishes what the step deferred (release_sync), so script never sees a deferred death. Only what
// a destructor's body lets go of when the native stack is low waits here until the body has returned, and only an object that was
// there when the first of them waited: those the bodies make themselves would wait without end.

#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <memory>
#include <vector>
#include <cstdint>

namespace jai {

class class_instance;
class class_definition;

namespace detail {

struct release_action {
    const class_definition* level = nullptr;   // null: a field action
    uint64_t field = 0;
};

struct release_frame {
    class_instance* instance = nullptr;
    std::shared_ptr<class_definition> owner;   // the allocation's class (its deleter's capture)
    weaker_ptr<class_instance> allocation;  // keeps the instance's memory (it goes with its control block) until the frame ends
    const class_definition* root = nullptr;    // the level destroy_levels started from
    const class_definition* kept = nullptr;
    const class_definition* constructed = nullptr;   // a half-built instance's deepest completed level (null: every level)
    std::vector<release_action> actions;       // back = next
    bool delete_at_end = false;
    std::unique_ptr<coroutine_contents> coroutine;   // set: a dying coroutine's frame, whose release_next() is its actions
};

struct region_births;

struct release_machine {
    static constexpr uint32_t k_no_frame = UINT32_MAX;
    struct entry {
        script_value value;
        uint32_t frame = k_no_frame;
    };
    std::vector<entry> stack;
    std::vector<release_frame> frames;
    std::vector<uint32_t> free_frames;
    // destroy_levels' action lists and destructor-call argument lists, kept with their capacity (each nested destruction takes its own)
    std::vector<std::vector<release_action>> spare_actions;
    std::vector<std::vector<script_value>> spare_arguments;
    size_t step_mark = 0;
    uint32_t depth = 0;
    static constexpr uint32_t k_depth_limit = 64;
    uint32_t depth_limit = k_depth_limit;
    uint32_t bodies = 0;   // the destructor bodies running, each of whose callers drives what it left here
    bool deferring = false;
    size_t waiting_from = SIZE_MAX;   // the stack's size when the first waiting death came; back at it, none waits
    uint64_t newest = 0;              // the last birth by then; 0 in a parallel region, whose objects take none before the join:
    size_t region_made = 0;           // no more of those may wait than the chunk held by then
    const region_births* region = nullptr;
    bool defers(engine& eng, const class_instance& dying);
};

// A destructor's body runs: the native levels count from it, so what it lets go of dies natively down to an object that waits, a worker's too
class release_body {
public:
    explicit release_body(release_machine* a_machine) noexcept
        : machine_(a_machine), depth_(a_machine ? a_machine->depth : 0), limit_(a_machine ? a_machine->depth_limit : 0) {
        if (!machine_) { return; }
        ++machine_->bodies;
        machine_->depth = 0;
        if (machine_->region) { machine_->depth_limit = release_machine::k_depth_limit; }
    }
    ~release_body() {
        if (!machine_) { return; }
        --machine_->bodies;
        machine_->depth = depth_;
        machine_->depth_limit = limit_;
    }
    release_body(const release_body&) = delete;
    release_body& operator=(const release_body&) = delete;
private:
    release_machine* machine_;
    uint32_t depth_;
    uint32_t limit_;
};

// Runs the stack down to `mark`
void release_drive(engine& eng, release_machine& m, size_t mark);
// A dying instance's frame (deleter of a destructor class): runs now if the caller drives, else where its turn comes
void release_instance_frame(engine& eng, release_machine& m, class_instance* instance, std::shared_ptr<class_definition> owner,
                            bool run_chain, const class_definition* constructed, bool driver);
// A dying coroutine's
void release_coroutine_frame(engine& eng, release_machine& m, coroutine_contents&& contents);
// Before script runs inside a deferring step: the step's deferred deaths happen first, and drops inside the script are
// immediate until the guard ends. machine(): what the caller's own deaths use
class release_sync {
public:
    explicit release_sync(engine* eng) noexcept;
    ~release_sync();
    release_sync(const release_sync&) = delete;
    release_sync& operator=(const release_sync&) = delete;
    release_machine* machine() const noexcept { return machine_; }
private:
    release_machine* machine_ = nullptr;
    bool finished_step_ = false;
};

} // namespace detail
} // namespace jai

#endif
