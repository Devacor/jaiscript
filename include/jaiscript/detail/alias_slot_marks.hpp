#pragma once

#ifndef __JAISCRIPT_DETAIL_ALIAS_SLOT_MARKS_HPP__
#define __JAISCRIPT_DETAIL_ALIAS_SLOT_MARKS_HPP__

#include <jaiscript/detail/environment.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace jai::detail {
    // The slots that hold their caller's object read-only (a by-value parameter or local bound without its copy, parallel_design.md 15),
    // kept by the backend so a frame carries only its padding's call_frame::alias_marked and alias_entry. A frame's entry is the one under
    // its key (the VM: its call_frame, which a record keeps across calls; the interpreter: its depth), which no other live frame has; its
    // marks were made under the entry's owner (the VM's chunk). An unmarked frame (fresh, or a new activation) holds none of them
    class alias_slot_marks {
    public:
        struct frame_marks {
            uintptr_t key = 0;
            const void* owner = nullptr;
            uint64_t slots = 0;
            std::vector<uint32_t> far_slots;   // past slot 63
        };

        void note(call_frame& frame, uintptr_t key, const void* owner, size_t slot) {
            if (frame.alias_entry == 0 || slot >= 64) {
                note_new(frame, key, owner, slot);
                return;
            }
            frame_marks& m = table_[frame.alias_entry - 1];
            if (!frame.alias_marked || m.owner != owner) { restart(frame, m, owner); }
            m.slots |= uint64_t{1} << slot;
        }

        // note() for the first slot of a new activation: what an earlier one marked goes
        void note_first(call_frame& frame, uintptr_t key, const void* owner, size_t slot) {
            if (!frame.alias_marked || frame.alias_entry == 0 || slot >= 64 || table_[frame.alias_entry - 1].owner != owner) {
                frame.alias_marked = false;
                note_new(frame, key, owner, slot);
                return;
            }
            frame_marks& m = table_[frame.alias_entry - 1];
            m.far_slots.clear();
            m.slots = uint64_t{1} << slot;
        }

        // The frame marked slot under owner in its activation
        bool marked(const call_frame& frame, const void* owner, size_t slot) const noexcept {
            if (!frame.alias_marked || frame.alias_entry == 0) { return false; }
            const frame_marks& m = table_[frame.alias_entry - 1];
            if (m.owner != owner) { return false; }
            if (slot < 64) { return ((m.slots >> slot) & 1u) != 0; }
            for (const uint32_t far_slot : m.far_slots) {
                if (far_slot == slot) { return true; }
            }
            return false;
        }

        // Takes the frame's marks made under owner (none: marks an earlier frame of other code left on a reused record)
        frame_marks take(const call_frame& frame, const void* owner) {
            frame_marks result;
            if (!frame.alias_marked || frame.alias_entry == 0) { return result; }
            frame_marks& m = table_[frame.alias_entry - 1];
            if (m.owner != owner) { return result; }
            result.slots = m.slots;
            result.far_slots.swap(m.far_slots);
            m.slots = 0;
            return result;
        }

    private:
        static void restart(call_frame& frame, frame_marks& m, const void* owner) {
            m.owner = owner;
            m.slots = 0;
            m.far_slots.clear();
            frame.alias_marked = true;
        }

        void note_new(call_frame& frame, uintptr_t key, const void* owner, size_t slot) {
            if (frame.alias_entry == 0) {
                size_t at = 0;
                while (at < table_.size() && table_[at].key != key) { ++at; }   // a dead frame's entry under the same key
                if (at == table_.size()) { table_.emplace_back().key = key; }
                frame.alias_entry = static_cast<uint32_t>(at + 1);
                frame.alias_marked = false;
            }
            frame_marks& m = table_[frame.alias_entry - 1];
            if (!frame.alias_marked || m.owner != owner) { restart(frame, m, owner); }
            if (slot < 64) {
                m.slots |= uint64_t{1} << slot;
                return;
            }
            for (const uint32_t marked : m.far_slots) {
                if (marked == slot) { return; }
            }
            m.far_slots.push_back(static_cast<uint32_t>(slot));
        }

        std::vector<frame_marks> table_;
    };
}

#endif // __JAISCRIPT_DETAIL_ALIAS_SLOT_MARKS_HPP__
