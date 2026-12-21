#pragma once

#include "queue.hpp"
#include <stdint.h>

// Several I/O commands in flight on the one I/O queue pair. A slot is free,
// owned (its page is being written, outside the lock) or issued. One lock
// serializes every call but done(). A command ID is its slot in the low six
// bits and a sequence number above, so a late or stray completion is never
// credited to the slot's next command. An SQ of N entries holds N - 1.
namespace pectin::nvme::protocol {

enum class Slot : uint8_t { free, owned, issued };
constexpr uint16_t aborted = 0xffff; // status of a command a reset ended

template<unsigned N>
struct Slots {
    static_assert(N >= 1 && N <= 64, "the slot is the command ID's low six bits");
    struct Entry {
        Slot state;
        uint32_t done; // set with release order once status is final
        uint16_t id, status;
    } entry[N];
    uint16_t sequence;

    int take() noexcept {
        for (unsigned i = 0; i < N; ++i) {
            if (entry[i].state != Slot::free) continue;
            entry[i].state = Slot::owned;
            __atomic_store_n(&entry[i].done, 0u, __ATOMIC_RELAXED);
            return int(i);
        }
        return -1;
    }

    // Marks an owned slot issued and tags its command. Also used for a retry.
    void issue(int i, Command &command) noexcept {
        auto &e = entry[i];
        sequence = uint16_t(sequence + 1);
        e.id = uint16_t((sequence & 0x3ffu) << 6 | unsigned(i));
        e.status = 0;
        __atomic_store_n(&e.done, 0u, __ATOMIC_RELAXED);
        e.state = Slot::issued;
        command.tag(e.id);
    }

    // False for a completion that matches no command in flight.
    bool complete(uint16_t id, uint16_t status) noexcept {
        const unsigned i = id & 0x3fu;
        if (i >= N) return false;
        auto &e = entry[i];
        if (e.state != Slot::issued || e.id != id || done(int(i))) return false;
        e.status = status;
        __atomic_store_n(&e.done, 1u, __ATOMIC_RELEASE);
        return true;
    }

    // After a controller reset nothing in flight will complete.
    void abort() noexcept {
        for (unsigned i = 0; i < N; ++i) {
            if (entry[i].state != Slot::issued || done(int(i))) continue;
            entry[i].status = aborted;
            __atomic_store_n(&entry[i].done, 1u, __ATOMIC_RELEASE);
        }
    }

    void release(int i) noexcept { entry[i].state = Slot::free; }
    bool done(int i) const noexcept { return __atomic_load_n(&entry[i].done, __ATOMIC_ACQUIRE); }

    // A reset ended slot i's command before it completed.
    bool aborted_by_reset(int i) const noexcept { return entry[i].status == aborted; }

    Outcome outcome(int i) const noexcept {
        return entry[i].status == aborted ? Outcome::timeout : decode_status(entry[i].status);
    }

    unsigned in_flight() const noexcept {
        unsigned n = 0;
        for (unsigned i = 0; i < N; ++i) n += entry[i].state == Slot::issued && !done(int(i));
        return n;
    }
};

// Credits every posted completion to its slot and advances the cursor's
// head and phase. barrier() runs before each phase check. Returns how many
// were consumed (ring the CQ doorbell if any) and counts strays.
template<class Table, class Barrier>
unsigned reap(const volatile Completion *queue, uint32_t depth, Cursor &cursor, Table &slots,
              unsigned &strays, Barrier barrier) noexcept {
    unsigned n = 0;
    for (;;) {
        barrier();
        const uint16_t status = queue[cursor.head].status;
        if (bool(status & 1u) != cursor.phase) break;
        // decode_status ignores the phase bit; keep the whole word.
        if (!slots.complete(queue[cursor.head].id, uint16_t(status & ~1u))) ++strays;
        if (++cursor.head == depth) {
            cursor.head = 0;
            cursor.phase = !cursor.phase;
        }
        ++n;
    }
    return n;
}

} // namespace pectin::nvme::protocol
