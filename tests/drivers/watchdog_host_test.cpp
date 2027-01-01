#include "watchdog.hpp"
#include "watchdog_checkins.hpp"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <vector>

using namespace pectin::watchdog;

namespace {

struct Write { uint32_t offset, value; };

// The registers of one block. The counter runs on while stop() waits.
struct Block {
    uint32_t values[16]{};
    std::vector<Write> writes;
    void (*on_write)(uint32_t) = nullptr;

    void wr32(uint32_t offset, uint32_t value) {
        if (on_write) on_write(offset);
        writes.push_back({offset, value});
        values[offset / 4] = value;
    }
    uint32_t rd32(uint32_t offset) { return offset == kCounter ? values[1] += 7 : values[offset / 4]; }
};
using Dog = Watchdog<Block>;

Dog *running;

void test_not_armed_by_itself() {
    Dog dog;
    dog.schedule(1000);
    for (int i = 0; i < 5; ++i) dog.tick(true);
    assert(dog.ticks() == 5 && !dog.armed() && dog.power().writes.empty());
}

void test_interrupt() {
    Dog dog;
    dog.timer().values[1] = 0xffffff00u;      // the counter overflows every 71 minutes
    dog.tick(true);
    const auto &writes = dog.timer().writes;
    assert(writes.size() == 2 && writes[0].offset == kStatus && writes[0].value == kMatch);
    assert(writes[1].offset == kCompare && writes[1].value == 0xffffff00u + 7u + kPeriodUs);
    static_assert(kPeriodUs == 5000000 && kIntId == 32 + 67);
}

void test_countdown() {
    static_assert(kLimit / 65536 == 15 && kLimit < 1u << 20);
    static_assert(2ull * kPeriodUs < 15000000);     // one late interrupt does no harm
    Dog dog;
    dog.power().values[kControl / 4] = 0x112u;      // another action is selected
    dog.arm();
    const auto &writes = dog.power().writes;
    // The full countdown first: arming with an old value could reset at once.
    assert(writes.size() == 2 && writes[0].offset == kCountdown && writes[0].value == 0x5a0f0000u);
    assert(writes[1].offset == kControl && writes[1].value == 0x5a000122u && dog.armed());
    dog.tick(true);
    assert(writes.size() == 3 && writes[2].offset == kCountdown && writes[2].value == 0x5a0f0000u);
}

void test_stop_is_final() {
    Dog dog;
    dog.arm();
    dog.stop();
    const auto before = dog.power().writes.size();
    dog.tick(true);
    dog.arm();
    dog.stop();
    // The countdown isn't touched again and not turned off either.
    assert(dog.power().writes.size() == before);

    Dog early;
    early.stop();
    early.arm();
    assert(early.power().writes.empty() && !early.armed());
}

// A core that never finishes its refill can delay a restart by a millisecond only.
void test_stop_is_bounded() {
    Dog dog;
    dog.arm();
    running = &dog;
    dog.power().on_write = [](uint32_t) {
        const uint32_t begin = running->timer().values[1];
        running->stop();
        const uint32_t waited = running->timer().values[1] - begin;
        assert(waited >= 1000 && waited < 1100);
    };
    dog.tick(true);
}

void test_panic() {
    Dog dog;
    dog.arm();
    const auto &writes = dog.power().writes;
    dog.last_refill();
    assert(writes.size() == 3 && writes[2].offset == kCountdown && writes[2].value == 0x5a0f0000u);
    dog.last_refill();                  // a second panic during the first
    dog.tick(true);
    assert(writes.size() == 3);

    Dog off;
    off.last_refill();
    assert(off.power().writes.empty());
}

void test_sleep() {
    Dog dog;
    dog.arm();
    dog.pause();
    const auto &writes = dog.power().writes;
    assert(writes.back().offset == kControl && writes.back().value == 0x5a000000u && !dog.running());
    dog.timer().values[kCompare / 4] = 0;
    dog.resume();
    // The full countdown first, as in arm(). The timer runs again.
    assert(writes.size() == 5 && writes[3].offset == kCountdown && writes[3].value == 0x5a0f0000u);
    assert(writes[4].offset == kControl && writes[4].value == 0x5a000020u);
    assert(dog.timer().values[kCompare / 4] >= kPeriodUs);

    // A watchdog that is off stays off.
    Dog off;
    off.pause();
    off.resume();
    assert(off.power().writes.empty() && off.timer().writes.empty());
}

// What the next start finds in RAM.
void test_marker() {
    alignas(16) char end[17]{};
    const auto marked = [&] { return !memcmp(end, "PectinWatchdogOn", 16); };
    const auto clear = [&] { return std::all_of(end, end + 16, [](char c) { return !c; }); };
    const auto on = [&](Dog &dog) {
        dog.arm();
        assert(clear());
        dog.mark(end);
        dog.tick(true);
        assert(marked() && !end[16]);
    };
    Dog restart;
    on(restart);
    restart.stop();
    assert(clear());

    Dog panic;
    on(panic);
    // Gone before the last refill, so a hang in the middle of the panic leaves none either.
    static char *place = end;
    panic.power().on_write = [](uint32_t) { assert(!*place); };
    panic.last_refill();
    assert(clear());

    // The watchdog doesn't run during sleep, so a failed wake isn't its doing.
    Dog sleep;
    on(sleep);
    sleep.pause();
    assert(clear());
    sleep.resume();
    assert(marked());
}

constexpr uint64_t kSecond = 1000000;

void test_already_running() {
    Dog dog;
    assert(!dog.running());
    dog.power().values[kControl / 4] = 0x102u;      // after a normal start
    assert(!dog.running());
    dog.power().values[kControl / 4] = 0x122u;
    assert(dog.running() && !dog.armed());
    dog.arm();
    const auto &writes = dog.power().writes;
    assert(writes.size() == 2 && writes[0].offset == kCountdown && writes[0].value == 0x5a0f0000u);
    assert(writes[1].offset == kControl && writes[1].value == 0x5a000122u);
}

// The interrupt runs every 5 seconds. Returns the time of the last refill.
uint64_t last_refill(Checkins &checkins, uint64_t check_in, uint64_t end) {
    Dog dog;
    dog.arm();
    uint64_t last = 0;
    for (uint64_t now = 5; now <= end; now += 5) {
        if (now == check_in) checkins.check_in(now * kSecond);
        const auto before = dog.power().writes.size();
        dog.tick(!checkins.never_started(now * kSecond));
        if (dog.power().writes.size() > before) last = now;
    }
    return last;
}

void test_open_timeout() {
    Checkins never, in_time, late, unlimited;
    for (auto *checkins : {&never, &in_time, &late}) checkins->start_by(60 * kSecond);
    assert(last_refill(never, 0, 300) == 55);
    assert(last_refill(in_time, 55, 300) == 300);
    assert(last_refill(late, 70, 300) == 300);          // the countdown hadn't ended yet
    assert(last_refill(unlimited, 0, 300) == 300);
    // watchdogd has started once, so the time limit is over for good.
    in_time.disable();
    assert(!in_time.never_started(1000 * kSecond));
    in_time.enable(1000 * kSecond);
    assert(!in_time.count() && !in_time.never_started(1001 * kSecond));
}

void test_no_limit_before_the_first_check_in() {
    Checkins checkins;
    assert(checkins.enabled() && !checkins.overdue(86400 * kSecond, {}));
}

void test_late_check_in() {
    Checkins checkins;
    checkins.check_in(100 * kSecond);
    assert(!checkins.overdue(190 * kSecond, {}) && checkins.overdue(191 * kSecond, {}) == 91);
    checkins.check_in(191 * kSecond);
    assert(!checkins.overdue(281 * kSecond, {}) && checkins.count() == 2);
    assert(!checkins.overdue(190 * kSecond, {}));     // the interrupt read the clock before the check-in
}

void test_monitoring_off() {
    Checkins checkins;
    checkins.check_in(1 * kSecond);
    checkins.disable();
    assert(!checkins.enabled() && !checkins.overdue(1000 * kSecond, {}));
    checkins.enable(1000 * kSecond);
    assert(checkins.enabled() && !checkins.count() && !checkins.overdue(1090 * kSecond, {}));
    assert(checkins.overdue(1100 * kSecond, {}) == 100);
}

void test_shutdown() {
    Checkins checkins;
    checkins.check_in(1000 * kSecond);
    const auto overdue = [&](uint64_t after, Shutdown shutdown) {
        return checkins.overdue((1000 + after) * kSecond, shutdown);
    };
    const auto disk = [](uint64_t after) { return Shutdown{true, true, (1000 + after) * kSecond}; };
    assert(!overdue(180, {true, false, 0}) && overdue(181, {true, false, 0}) == 181);
    // A disk that still works gets more time, but not forever.
    assert(!overdue(500, disk(380)) && overdue(501, disk(380)) == 501);
    assert(!overdue(1200, disk(1200)) && overdue(1201, disk(1201)) == 1201);
}

}  // namespace

int main() {
    test_not_armed_by_itself();
    test_interrupt();
    test_countdown();
    test_stop_is_final();
    test_stop_is_bounded();
    test_panic();
    test_sleep();
    test_marker();
    test_already_running();
    test_open_timeout();
    test_no_limit_before_the_first_check_in();
    test_late_check_in();
    test_monitoring_off();
    test_shutdown();
    puts("[WATCHDOG-TEST] PASS");
}
