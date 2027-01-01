#pragma once
#include "extension.hpp"

// The card's write cache. It is on only while the card queues. A write that
// has finished may be in this cache alone and is lost without power, so
// nothing may cut the power or restart the card before a flush is confirmed.
namespace pectin::sdhci::card {

constexpr uint64_t flush_limit = 1000000, off_limit = 1000000;

struct Cache {
    bool on = false;        // or may be
    bool unsaved = false;   // a write has started since the last flush
    bool lost = false;      // it can't be confirmed as saved: the disk stays offline
    bool saving = false;    // a flush was sent and may still run
    bool sent = false;      // and the card has it for sure

    // Every reply counts while something is unsaved. The card can report a
    // failed write with any later reply, once, and doesn't say which it was.
    void saw(uint32_t status) noexcept {
        // Write protected, unreadable, or failed inside the card.
        constexpr uint32_t failed = 0x04380000;
        if (unsaved && status & failed) lost = true;
    }

    // Only with no task in the card. After false, the next call goes on
    // waiting for the same flush: another one could succeed without the data
    // that the first one lost.
    template<class Host>
    bool flush(Host &host, Registers performance) noexcept {
        for (unsigned attempt = 0; !lost && attempt < 3; ++attempt) {
            if (!saving) {
                uint8_t data[page]{1};
                uint32_t reply = 0;
                saving = true;
                sent = host.data(command::write(49, extension(performance, cache_flush, 1), page), &reply, data) &&
                       !(reply & refused);
                saw(reply);
            }
            if (!ended(host, performance)) return false;
            saving = false;
            if (sent) {
                __atomic_store_n(&unsaved, false, __ATOMIC_RELEASE);
                return true;
            }
            // Nothing shows that the command has reached the card. If it did,
            // that flush has ended without an error, so another hides nothing.
        }
        return false;
    }

private:
    // The card isn't busy any more, has cleared the bit and reports no error.
    template<class Host>
    bool ended(Host &host, Registers performance) noexcept {
        constexpr uint32_t programming = 0xe00;     // the state of a busy card
        uint32_t status = 0;
        const bool done = cq::settled(host, flush_limit, &status) &&
                          shows(host, performance, cache_flush, 0, flush_limit, &status) &&
                          cq::settled(host, flush_limit, &status);
        saw(status);
        sent |= (status & programming) == programming;
        return done && !lost;
    }
};

// Turn the cache on, then the queue.
template<class Host>
bool enter(Host &host, Registers performance, Cache &cache) noexcept {
    cache = {.on = true};
    return turn(host, performance, cache_enable, true) && turn(host, performance, queue_enable, true);
}

// After an error: take the tasks away from the controller and the card.
// `errors` is what the card has reported so far. Returns whether it answers.
template<class IO, class Host>
bool stop(IO &io, Host &host, Cache &cache, uint32_t errors) noexcept {
    if (cache.saving) {
        // The card has no tasks, and nothing may interrupt it now.
        cq::abandon(io, host);
        return true;
    }
    const bool answers = cq::abort(io, host, &errors);
    cache.saw(errors);
    return answers;
}

enum class After { single, restart, lost };

// Back to single requests without a cache. `restart` means that the card
// didn't follow, but has nothing unsaved.
template<class Host>
After leave(Host &host, Registers performance, Cache &cache, bool answers) noexcept {
    if (cache.lost || (cache.unsaved && !(answers && cache.flush(host, performance)))) {
        // Still save what can be saved, although nothing can confirm it.
        if (answers && !cache.saving) (void)write(host, performance, cache_flush, 1);
        cache.lost = true;
        return After::lost;
    }
    if (!answers || !turn(host, performance, queue_enable, false) || !turn(host, performance, cache_enable, false))
        return After::restart;
    __atomic_store_n(&cache.on, false, __ATOMIC_RELEASE);
    return After::single;
}

// Save what the card has finished. The queue's owner calls this. When the
// flush isn't confirmed, the queue recovers, which waits for it once more at a
// lower speed and takes the disk offline if that fails too.
template<class Queue, class Host>
bool save(Queue &queue, Host &host, Registers performance, Cache &cache) noexcept {
    if (!cache.lost && !__atomic_load_n(&cache.unsaved, __ATOMIC_ACQUIRE)) return true;
    if (!cache.lost && queue.pause()) {
        if (cache.flush(host, performance)) {
            queue.resume();
            return true;
        }
        queue.fail();
        queue.recover();
    }
    // The queue is off, so no write can get into the cache any more.
    return !cache.lost && !cache.unsaved;
}

// Save everything and announce that the power goes off. The queue is halted.
template<class Host>
bool power_down(Host &host, const Functions &functions, Cache &cache) noexcept {
    if (cache.unsaved && !cache.flush(host, functions.performance)) return false;
    // Best effort: everything is saved already.
    (void)write(host, functions.power, power_setting, 1);
    (void)shows(host, functions.power, power_status, 1, off_limit);
    return true;
}

// Get the card ready to lose its power. Tasks that run may finish, waiting
// requests fail. Returns whether every finished write is saved. If not, the
// power has to stay on.
template<class Queue, class Host>
bool retire(Queue &queue, Host &host, const Functions &functions, Cache &cache) noexcept {
    if (queue.pause()) {
        if (power_down(host, functions, cache)) {
            queue.close();
        } else {
            queue.fail();
            queue.recover();
        }
    }
    return !cache.lost && !cache.unsaved;
}

} // namespace pectin::sdhci::card
