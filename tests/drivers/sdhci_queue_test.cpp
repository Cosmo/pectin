#include "sdhci_model.hpp"
#include <cstdio>
#include <functional>
#include <memory>
#include <random>
#include <thread>

using namespace pectin;
using namespace pectin::sdhci;

struct Information {
    uint8_t bytes[2 * card::page]{};

    Information(unsigned length, unsigned count) { put(2, length, 2); bytes[4] = uint8_t(count); }
    void put(unsigned at, uint32_t value, unsigned size) {
        for (unsigned i = 0; i < size; ++i) bytes[at + i] = uint8_t(value >> 8 * i);
    }
    void extension(unsigned at, unsigned code, uint32_t address, unsigned next, unsigned sets = 1) {
        put(at, code, 2);
        put(at + 40, next, 2);
        bytes[at + 42] = uint8_t(sets);
        put(at + 44, address, 4);
    }
    card::Functions parse(unsigned size = 2 * card::page) const { return card::functions(bytes, size); }
};

static Information usual() {
    Information i(112, 2);
    i.extension(16, 1, 1 << 18, 64);
    i.extension(64, 2, 2 << 18 | 512, 0);
    return i;
}

static void general_information() {
    auto found = usual().parse(card::page);
    assert(found.power.valid && found.power.function == 1 && !found.power.offset);
    assert(found.performance.valid && found.performance.function == 2 && found.performance.offset == 512);
    static_assert(card::extension({2, 512, true}, card::queue_enable, 1) == (2u << 27 | 774u << 9));
    static_assert(card::extension({}, 0, 512) == 511);

    const auto refused = [](auto change, unsigned size = 2 * card::page) {
        auto i = usual();
        change(i);
        const auto f = i.parse(size);
        return !f.power.valid && !f.performance.valid;
    };
    assert(refused([](auto &i) { i.put(0, 1, 2); }));                       // unknown layout
    assert(refused([](auto &i) { i.put(2, 0, 2); }));
    assert(refused([](auto &i) { i.put(2, 1025, 2); }));
    assert(refused([](auto &i) { i.put(2, 0xffff, 2); }));
    assert(refused([](auto &i) { i.put(2, 600, 2); }, card::page));         // longer than what was read
    assert(refused([](auto &i) { i.put(2, 111, 2); }));                     // the last extension is cut off
    assert(refused([](auto &i) { i.put(16 + 40, 16, 2); }));                // a loop
    assert(refused([](auto &i) { i.put(16 + 40, 63, 2); }));                // overlapping extensions
    assert(refused([](auto &i) { i.put(16 + 40, 0xfff0, 2); }));
    assert(refused([](auto &i) { i.extension(64, 1, 1 << 18, 0); }));       // two power functions
    assert(refused([](auto &i) { i.extension(64, 2, 2 << 18 | 256, 0); })); // registers across a page
    assert(refused([](auto &i) { i.extension(16, 1, 1 << 18 | 510, 64); }));
    assert(refused([](auto &i) { i.extension(64, 2, 1u << 31, 0); }));

    auto two = usual();
    two.extension(64, 2, 2 << 18, 0, 2);                                    // not one register set
    assert(two.parse().power.valid && !two.parse().performance.valid);
    auto one = usual();
    one.bytes[4] = 1;
    assert(one.parse().power.valid && !one.parse().performance.valid);

    // Any content stays within the bytes that were read.
    uint32_t seed = 1;
    for (unsigned round = 0; round < 200000; ++round) {
        auto i = usual();
        for (unsigned n = 0; n < 4; ++n) {
            seed = seed * 1664525 + 1013904223;
            i.bytes[seed >> 8 & 127] = uint8_t(seed >> 24);
        }
        uint8_t exact[card::page];
        memcpy(exact, i.bytes, sizeof exact);
        const auto f = card::functions(exact, sizeof exact);
        assert(!f.performance.valid || !(f.performance.offset % card::page));
    }
}

static void support() {
    uint8_t power[card::page]{}, performance[card::page]{};
    power[card::power_status] = 0x10;
    performance[card::cache_support] = 1;
    assert(!card::queue_tasks(power, performance));
    performance[card::queue_depth] = 1;
    assert(card::queue_tasks(power, performance) == 2);
    performance[card::queue_depth] = 31;
    assert(card::queue_tasks(power, performance) == 32);
    performance[card::queue_depth] = 32;
    assert(!card::queue_tasks(power, performance));
    performance[card::queue_depth] = 31;
    performance[card::cache_support] = 0xfe;
    assert(!card::queue_tasks(power, performance));
    performance[card::cache_support] = 1;
    power[card::power_status] = 0xef;
    assert(!card::queue_tasks(power, performance));
}

static card::Identity made(unsigned maker, unsigned oem, unsigned revision, unsigned year, unsigned month,
                           const char *name = "CARD1") {
    const auto c = [&](int i) { return uint32_t(uint8_t(name[i])); };
    const uint32_t cid[4] = {0x12340000u | (year - 2000) << 4 | month, c(4) << 24 | revision << 16 | 0xabcd,
                             c(0) << 24 | c(1) << 16 | c(2) << 8 | c(3), maker << 16 | oem};
    return card::Identity(cid);
}

static void policy() {
    using sd::Queueing;
    const auto good = made(0xad, 0x4c53, 0x10, 2024, 9), other = made(0x03, 0x5344, 0x80, 2024, 1);
    assert(good.manufacturer == 0xad && good.oem == 0x4c53 && good.revision == 0x10 && good.year == 2024 &&
           good.month == 9 && good.name == 0x43415244);
    assert(card::may_queue(Queueing::trusted, good) && card::may_queue(Queueing::capable, good));
    assert(!card::may_queue(Queueing::off, good));
    assert(!card::may_queue(Queueing::trusted, other) && card::may_queue(Queueing::capable, other));

    assert(!card::trusted(made(0xad, 0x4c53, 0x0f, 2026, 1)));
    assert(!card::trusted(made(0xad, 0x4c54, 0x10, 2026, 1)));
    assert(!card::trusted(made(0x74, 0x4a60, 0x20, 2026, 3)));
    assert(card::trusted(made(0x74, 0x4a60, 0x20, 2026, 4)));
    assert(card::trusted(made(0x74, 0x4a60, 0x21, 2025, 1)));   // a newer revision counts before the date
    assert(!card::trusted(made(0x74, 0x4a60, 0x1f, 2027, 1)));  // hardware before firmware revision
    assert(card::trusted(made(0x74, 0x4a60, 0x20, 2027, 1)));   // year before month

    const auto bad = [](const card::Identity &c) { return !card::may_queue(Queueing::capable, c); };
    for (unsigned year = 2018; year < 2025; ++year) {
        assert(bad(made(0x9f, 0x5449, 0, year, 5)) == (year >= 2019 && year <= 2022));
        assert(bad(made(0x1b, 0x534d, 0, year, 5)) == (year == 2023));
        assert(bad(made(0x03, 0x5344, 0, year, 5)) == (year == 2019 || year == 2020));
    }
    assert(bad(made(0x12, 0x3456, 0, 2022, 2, "ASTC\0")) && !bad(made(0x12, 0x3456, 0, 2022, 3, "ASTC\0")));
    assert(!bad(made(0x12, 0x3456, 0, 2022, 2, "OTHER")));
}

// One thread plays the clients, the worker and the hardware in turn, so that
// every run is the same.
struct Turns {
    std::recursive_mutex irq;
    std::function<void()> others;   // what happens while this thread sleeps
    std::atomic<uint64_t> *clock = nullptr;
    bool working = false, locked = false, owned = false, signalled = false, woken = false;

    bool worker() const { return working; }
    void lock() { assert(!locked); locked = true; }
    void unlock() { assert(locked); locked = false; }
    struct Blocked {};              // the worker would sleep until the card is free
    void own() {
        assert(!locked);
        if (owned) { assert(working); throw Blocked{}; }
        owned = true;
    }
    void disown() { assert(owned && !locked); owned = false; }
    void wake() { assert(locked); woken = true; }
    void kick() { signalled = true; }
    void signal() { signalled = true; }
    void sleep(uint64_t until) {
        unlock();
        for (woken = false; !woken && *clock < until;) others();
        lock();
    }
    void nap(uint64_t until) {
        assert(!locked);
        while (!signalled && *clock < until) others();
        signalled = false;
    }
};

using model::Work, model::sector;

struct Bench {
    model::Machine m;
    model::Port<Turns> port{m};
    queue::Queue<model::Port<Turns>> q{port};
    std::mt19937 random{7};
    std::vector<std::vector<uint8_t>> memory;
    std::vector<std::unique_ptr<Work>> work;
    uint64_t alarm = 0;     // when the worker looks again by itself

    bool blocked = false;

    explicit Bench(std::function<void(model::Machine &)> change = {}) {
        for (size_t i = 0; i < m.media.size(); ++i) m.media[i] = uint8_t(i / sector * 7 + i % 251);
        m.flash = m.media;
        if (change) change(m);
        port.clock = &m.time;
        port.others = [this] { hardware(); if (!port.working) serve(); };
        port.own();
        assert(port.open(q) == 32);
        port.disown();
    }
    void hardware() {
        const auto before = m.finished;
        m.step(random());
        port.interrupt();
        m.time += m.finished == before ? 1000 : 50;
    }
    void serve() {
        if (!port.signalled && !blocked && !(alarm && m.time >= alarm)) return;
        port.signalled = blocked = false;
        port.working = true;
        try {
            q.serve();
            alarm = q.rest();
        } catch (Turns::Blocked) {
            blocked = true;
        }
        port.working = false;
    }
    Work &make(uint64_t lba, uint64_t blocks, bool write) {
        auto &data = memory.emplace_back(blocks * sector);
        for (size_t i = 0; i < data.size(); ++i) data[i] = write ? uint8_t(i / 3 + lba) : 0;
        auto &w = *work.emplace_back(std::make_unique<Work>());
        w.lba = lba, w.blocks = blocks, w.write = write, w.memory = data.data();
        w.began = m.time;
        return w;
    }
    Work &send(uint64_t lba, uint64_t blocks, bool write) {
        auto &w = make(lba, blocks, write);
        assert(q.submit(w));
        return w;
    }
    // Reads and writes that touch different sectors.
    void mixture(unsigned count, bool writes = true) {
        for (unsigned i = 0; i < count; ++i) send(i * 40, 1 + i % 40, writes && i % 3 == 0);
    }
    void settle() {
        for (unsigned i = 0; port.completed != work.size(); ++i) {
            assert(i < 100000);
            hardware();
            serve();
        }
    }
    void check(bool ok = true) {
        for (auto &w : work) {
            // Nobody had to wait for a time limit to get going again.
            if (!m.stuck) assert(w->ended - w->began < queue::task_limit / 2);
            assert(w->completions == 1 && w->ok == ok && (!ok || w->done == w->blocks));
            if (ok) assert(!memcmp(w->memory, &m.media[w->lba * sector], w->blocks * sector));
        }
        assert(!port.activity && !port.locked && !port.owned);
    }
    // Finished writes may be lost, so the card keeps its power and stays away.
    void offline(unsigned good) {
        assert(!port.online && port.cache.lost && !m.cuts && !port.restarts && !q.queueing());
        for (auto &w : work) {
            assert(w->completions == 1);
            good -= w->ok;
        }
        assert(!good);
        assert(!card::save(q, port.host, port.functions.performance, port.cache));
        assert(!card::retire(q, port.host, port.functions, port.cache) && !m.cuts);
    }
    unsigned finished() const {
        return unsigned(std::count_if(work.begin(), work.end(), [](auto &w) { return w->finished && w->ok; }));
    }
    bool save() {
        port.own();
        const bool ok = card::save(q, port.host, port.functions.performance, port.cache);
        port.disown();
        return ok;
    }
    bool retire() {
        port.own();
        const bool ok = card::retire(q, port.host, port.functions, port.cache);
        port.disown();
        return ok;
    }
    void left() {
        assert(!q.queueing() && !m.queue_mode && !m.inside && !(m.config & cq::enabled) && !port.listening);
        auto &w = make(0, 1, false);
        assert(!q.submit(w));
        work.pop_back();
    }
};

static void descriptors_and_order() {
    static_assert(cq::task(0x12345678, 8, false, 0x5000).task == 0x123456780008102f);
    static_assert(cq::task(1, 1024, true, 0).task == 0x10400002f);
    static_assert(cq::task(0, 1, true, 0x1'0000'2000).low == 0x2000 && cq::task(0, 1, true, 0x1'0000'2000).high == 1);
    Bench b;
    b.mixture(200);
    assert(b.m.running());
    b.settle();
    b.check();
    assert(b.m.most_reads == 31 && b.m.most_writes == 1 && b.m.out_of_order && b.q.queueing());

    // Larger than one task can be.
    Bench large;
    large.send(0, 3000, false);
    large.send(3000, 2049, true);
    large.settle();
    large.check();
    assert(large.m.finished == 6);
}

static void waiting_writes() {
    Bench b;
    b.m.stuck = 1u << 31;
    for (unsigned i = 0; i < 10; ++i) b.send(4000 + i, 1, true);
    for (unsigned i = 0; i < 100; ++i) b.send(i, 1, false);
    while (b.port.completed != 100) {
        assert(b.m.time < queue::task_limit);
        b.hardware();
        b.serve();
    }
    for (auto &w : b.work) assert(w->completions == !w->write);
    b.m.stuck = 0;
    b.settle();
    b.check();
}

// The worker rests after a while without requests. The next one has to wake
// it, or nobody would notice that it never finishes.
static void quiet_card() {
    Bench b;
    for (unsigned i = 0; i < 3; ++i) {
        b.send(i, 1, false);
        b.settle();
        while (b.alarm) b.hardware(), b.serve();
        b.port.signalled = false;
    }
    b.check();
    b.port.foreign = true;                      // the request was for the previous card
    Work w;
    w.blocks = 1;
    assert(!b.q.submit(w) && !b.m.running());
    b.port.foreign = false;
    b.m.stuck = 1;
    b.send(3, 1, false);
    b.settle();
    b.check();
    b.left();
}

// A thread that waits for its request wakes up when it is done, whatever else
// the card still works on.
static void waiting_thread() {
    Bench b;
    b.m.stuck = 1;
    b.send(0, 1, false);
    auto &w = b.make(1, 1, false);
    w.waited = true;
    assert(b.q.submit(w));
    b.q.await(w);
    assert(w.ok && !w.completions && b.m.time < queue::task_limit / 2);
    b.port.complete(w);
    b.m.stuck = 0;
    b.settle();
    b.check();
}

// Whatever goes wrong, every request ends once and correctly.
static void errors() {
    using Change = std::function<void(model::Machine &)>;
    // `silent` cards can't be asked to save their cache any more.
    const struct { Change change; unsigned restarts; bool silent = false; } cases[] = {
        {[](auto &) {}, 0},
        {[](auto &m) { m.error = 0x00010000; }, 0},             // a command got no reply
        {[](auto &m) { m.error = 0x02000000; }, 0},             // DMA
        {[](auto &m) { m.halts = false; }, 0},
        {[](auto &m) { m.deaf_after = true; }, 1, true},
        {[](auto &m) { m.aborts = false; }, 1, true},
        {[](auto &m) { m.leaves = false; }, 1},
    };
    for (auto &c : cases) {
        for (int after : {0, 1, 17, 60}) {
            for (const bool writes : {false, true}) {
                Bench b([&](auto &m) { c.change(m); m.fail_in = after; });
                b.mixture(100, writes);
                b.settle();
                assert(b.port.stops == 1);
                if (writes && c.silent) {
                    b.offline(after);
                    continue;
                }
                b.check();
                b.left();
                assert(b.port.online && b.m.unsaved.empty() && !b.port.cache.on);
                assert(b.port.restarts == c.restarts && b.port.retries == 100u - after);
            }
        }
    }
}

// The card may report a lost write with any reply, once. While writes are
// unsaved, an error of its own takes the disk offline.
static void reported_errors() {
    struct Case { uint32_t bits; bool harmful; };
    for (const Case c : {Case{0x00080000, true}, {0x00100000, true}, {0x00200000, true}, {0x04000000, true},
                         {0, true},                             // the controller doesn't tell which
                         {0x00800000, false}, {0x00400000, false}}) {   // a command got damaged on its way
        for (const bool writes : {false, true}) {
            for (const unsigned index : {0, 12, 13, 43}) {      // 0 is the controller's own command
                if (index && !c.bits) continue;
                for (const bool damages : {false, true}) {
                    if (damages && !index) continue;
                    Bench b;
                    b.mixture(100, writes);
                    while (b.port.completed < 50) b.hardware(), b.serve();
                    if (index) {
                        b.m.late_index = index, b.m.late_error = c.bits, b.m.damages = damages;
                        b.m.fail_in = 0;
                    } else {
                        b.m.refuse(c.bits);
                    }
                    const unsigned good = b.finished();
                    b.settle();
                    assert(!b.m.late_index && b.port.stops == 1);
                    if (writes && c.harmful) {
                        b.offline(good);
                        assert(b.m.unsaved.empty());            // the rest was still worth saving
                        continue;
                    }
                    b.check();
                    b.left();
                    assert(b.port.online);
                }
            }
        }
    }
    // Between the last task and the flush, with no interrupt for it.
    for (const bool retire : {false, true}) {
        Bench b([](auto &m) { m.late_halt = true, m.late_error = 0x00080000; });
        b.mixture(100);
        while (b.port.completed < 50) b.hardware(), b.serve();
        assert(!(retire ? b.retire() : b.save()));
        const unsigned good = b.finished();
        b.settle();
        b.offline(good);
    }
}

static void endless_task() {
    for (unsigned slot : {0u, 5u, 31u}) {
        Bench b;
        b.m.stuck = 1u << slot;
        b.mixture(100);
        b.settle();
        b.check();
        b.left();
        assert(b.m.time >= queue::task_limit && b.m.time < 3 * queue::task_limit && b.port.stops == 1);
    }
}

static void removal() {
    for (const bool noticed : {false, true}) {
        Bench b;
        b.mixture(100);
        for (unsigned i = 0; i < 20; ++i) b.hardware();
        b.serve();
        const unsigned before = b.port.completed;
        assert(before && before < 100);
        b.m.pull();
        if (noticed) {                          // the queue sees an error before card detection does
            b.m.raised |= 0x00100000;
            b.port.interrupt();
            b.serve();
        }
        b.port.own();
        b.q.close();
        b.port.disown();
        b.serve();
        unsigned good = 0;
        for (auto &w : b.work) {
            assert(w->completions == 1);
            good += w->ok;
        }
        assert(good == before && b.port.stops == noticed && b.port.abandoned == 1);
        assert(!b.port.activity && !(b.m.config & cq::enabled));
        // The next card starts with an empty queue.
        b.m.removed = false;
        b.m.cut();
        b.port.own();
        assert(b.port.open(b.q) == 32);
        b.port.disown();
        b.work.clear();
        b.port.completed = 0;
        b.mixture(50);
        b.settle();
        b.check();
    }
}

static void pauses() {
    Bench b;
    b.mixture(80);
    b.port.own();
    assert(b.q.pause() && !b.m.running());
    uint8_t data[card::page];
    assert(card::read(b.port.host, b.port.functions.performance, 0, card::page, data));
    b.send(5000, 1, true);
    assert(!b.m.running());                     // kept back
    b.q.resume();
    b.port.disown();
    b.settle();
    b.check();

    Bench stuck;                                // the owner has to recover by itself
    stuck.m.stuck = 2;
    stuck.mixture(80);
    stuck.port.own();
    assert(!stuck.q.pause());
    stuck.port.disown();
    stuck.settle();
    stuck.check();
    stuck.left();

    Bench closed;                               // eject: running tasks finish, the others fail
    closed.mixture(80);
    closed.port.own();
    assert(closed.q.pause());
    closed.q.close();
    closed.port.disown();
    closed.settle();
    for (auto &w : closed.work) assert(w->completions == 1);
    closed.port.own();
    closed.q.close();
    closed.port.disown();
}

// A write that finished before the flush is in the flash after it.
static void flushes() {
    Bench b;
    b.mixture(100);
    while (b.port.completed < 50) b.hardware(), b.serve();
    std::vector<Work *> saved;
    for (auto &w : b.work) if (w->write && w->ok) saved.push_back(w.get());
    assert(!saved.empty() && b.save() && b.q.queueing() && b.m.flushes == 1);
    for (auto *w : saved) assert(!memcmp(&b.m.flash[w->lba * sector], w->memory, w->blocks * sector));
    b.settle();
    b.check();
    assert(!b.m.unsaved.empty() && b.save() && b.m.unsaved.empty() && b.m.flushes == 2);
    b.send(7000, 1, false);
    b.settle();
    assert(b.save() && b.m.flushes == 2);       // nothing new to save

    for (unsigned times : {1, 2}) {             // the command gets damaged on its way
        Bench again([&](auto &m) { m.flush_misses = times; });
        again.mixture(50);
        again.settle();
        assert(again.save() && again.m.unsaved.empty() && again.q.queueing() && again.m.flushes == 1);
    }
    for (const uint64_t time : {500000, 1500000, 2500000, 3000000}) {   // the controller gives up first
        for (const bool retire : {false, true}) {
            Bench slow([&](auto &m) { m.flush_time = time; });
            slow.mixture(50);
            slow.settle();
            assert((retire ? slow.retire() : slow.save()) && slow.m.unsaved.empty() && slow.port.online);
            assert(slow.m.flushes == 1 && slow.q.queueing() == (!retire && time < 2000000));
        }
    }
    Bench fast([](auto &m) { m.flush_misses = 100; m.only_fast = true; });
    fast.mixture(100);
    while (fast.port.completed < 50) fast.hardware(), fast.serve();
    assert(fast.save());
    fast.settle();
    fast.check();
    fast.left();
    assert(fast.m.unsaved.empty() && !fast.port.restarts);
}

static void failed_flushes() {
    const std::function<void(model::Machine &)> cases[] = {
        [](auto &m) { m.flush_ends = false; },
        [](auto &m) { m.flush_error = 0x00080000; },    // a second try would seem to work
        [](auto &m) { m.flush_misses = 100; },
        [](auto &m) { m.flush_time = 100000000; },
        // Slow, and the error comes when the queue already recovers.
        [](auto &m) { m.flush_time = 2500000, m.flush_error = 0x00080000; },
        [](auto &m) { m.flush_time = 1500000, m.flush_error = 0x00100000; },
    };
    for (unsigned i = 0; i < std::size(cases); ++i) {
        for (const bool retire : {false, true}) {
            Bench b(cases[i]);
            b.mixture(100);
            while (b.port.completed < 50) b.hardware(), b.serve();
            assert(!(retire ? b.retire() : b.save()));
            const unsigned good = b.finished();
            b.settle();
            b.offline(good);
            assert(!b.m.unsaved.empty() && !b.m.notified && (i == 2 || b.m.flushes == 1));
        }
    }
}

// Nobody has noticed yet that the card is gone. Its last writes went with it.
static void pulled() {
    for (const bool retire : {false, true}) {
        for (const bool saved : {false, true}) {
            Bench b;
            b.mixture(100);
            while (b.port.completed < 50) b.hardware(), b.serve();
            if (saved) {
                b.settle();
                assert(b.save());
            }
            b.m.pull();
            assert((retire ? b.retire() : b.save()) == saved && b.m.unsaved.empty() == saved);
            b.settle();
            for (auto &w : b.work) assert(w->completions == 1);
        }
    }
}

static void power_off() {
    Bench b;
    b.mixture(100);
    while (b.port.completed < 50) b.hardware(), b.serve();
    assert(b.retire() && b.m.notified && !b.q.queueing());
    b.m.cut();
    b.settle();
    for (auto &w : b.work) {
        assert(w->completions == 1);
        if (w->ok) assert(!memcmp(w->memory, &b.m.media[w->lba * sector], w->blocks * sector));
    }

    // A card that doesn't turn its cache on goes back to single requests.
    model::Machine m;
    m.caches = false;
    model::Port<Turns> port{m};
    port.clock = &m.time;
    queue::Queue<model::Port<Turns>> q{port};
    assert(!port.open(q) && !m.queue_mode && !port.cache.on && !port.cache.lost && port.online && !m.cuts);
}

// The machine sleeps: the card loses its power while requests wait, and they
// go on once it is set up again.
static void sleep() {
    Bench b;
    b.mixture(100);
    while (b.port.completed < 50) b.hardware(), b.serve();
    b.port.own();
    assert(b.q.pause() && card::power_down(b.port.host, b.port.functions, b.port.cache));
    assert(b.m.notified && b.m.unsaved.empty() && b.q.queueing() && b.port.completed < 100);
    b.m.cut();
    b.port.cache = {};
    b.send(7, 1, false);
    assert(!b.m.running());
    assert(card::enter(b.port.host, b.port.functions.performance, b.port.cache));
    b.q.resume();
    b.port.disown();
    b.settle();
    b.check();
    assert(b.q.queueing());
}

// A completion may send the next request, and wait for it.
static void nested() {
    for (const int after : {-1, 3}) {
        Bench b([&](auto &m) { m.fail_in = after; });
        struct Next { Bench &b; Work own; bool sent; } next{b, {}, false};
        std::vector<uint8_t> data(sector);
        next.own.lba = 9;
        next.own.blocks = 1;
        next.own.memory = data.data();
        next.own.waited = true;
        auto &first = b.make(1, 1, false);
        first.context = &next;
        first.then = [](void *p, Work &) {
            auto &n = *static_cast<Next *>(p);
            assert(n.b.port.working);
            bool taken = false;
            n.b.q.acquire(taken);
            n.sent = n.b.q.submit(n.own);
            if (n.sent) n.b.q.await(n.own);
            n.b.q.release(taken);
            assert(!taken);
        };
        assert(b.q.submit(first));
        b.mixture(60);
        b.settle();
        b.check();
        assert(!next.sent || (next.own.ok && !memcmp(data.data(), &b.m.media[9 * sector], sector)));
        assert(after >= 0 || next.sent);
    }
}

// Real threads: clients, the worker, the hardware and threads that take the
// card for themselves.
struct Threads {
    std::recursive_mutex irq;
    std::mutex guard, card;
    std::condition_variable changed;
    std::condition_variable_any signalled;
    std::atomic<std::thread::id> thread;
    uint64_t wakes = 0;             // under guard
    bool pending = false;           // under irq
    std::atomic<uint64_t> *clock = nullptr;

    bool worker() const { return thread == std::this_thread::get_id(); }
    void lock() { guard.lock(); }
    void unlock() { guard.unlock(); }
    void own() { card.lock(); }
    void disown() { card.unlock(); }
    void wake() { ++wakes; changed.notify_all(); }
    void signal() { pending = true; signalled.notify_all(); }
    void kick() { std::lock_guard lock(irq); signal(); }
    void sleep(uint64_t until) {
        std::unique_lock lock(guard, std::adopt_lock);
        const auto seen = wakes;
        while (wakes == seen && *clock < until) changed.wait_for(lock, std::chrono::milliseconds(20));
        lock.release();
    }
    void nap(uint64_t until) {
        std::unique_lock lock(irq);
        while (!pending && (!until || *clock < until)) signalled.wait_for(lock, std::chrono::milliseconds(20));
        pending = false;
    }
};

static void threads(unsigned seed, int fail_in, bool pull) {
    model::Machine m;
    m.fail_in = fail_in;
    model::Port<Threads> port{m};
    port.clock = &m.time;
    queue::Queue<model::Port<Threads>> q{port};
    port.own();
    assert(port.open(q) == 32);
    port.disown();
    std::atomic<bool> stop{false};
    std::atomic<unsigned> direct{0};
    std::vector<std::thread> running;
    std::thread worker([&] {
        port.thread = std::this_thread::get_id();
        while (!stop) {
            q.serve();
            port.nap(q.rest());
        }
    });
    std::thread hardware([&] {
        std::mt19937 random(seed);
        while (!stop) {
            for (unsigned i = random() % 6; i; --i) m.step(random());
            port.interrupt();
            m.time += 20;
            if (random() % 8 == 0) std::this_thread::yield();
        }
    });
    constexpr unsigned clients = 6, rounds = 150, region = 600;
    for (unsigned c = 0; c < clients; ++c) running.emplace_back([&, c] {
        std::mt19937 random(seed * 31 + c);
        std::vector<uint8_t> expected(region * sector), memory[4];
        for (unsigned round = 0; round < rounds; ++round) {
            Work work[4];
            unsigned sent = 0;
            for (unsigned i = 0; i < 4; ++i) {
                auto &w = work[i];
                w.write = random() % 3 == 0;
                w.blocks = 1 + random() % 100;
                w.lba = c * region + i * 150 + random() % 50;
                w.waited = i == 3;
                w.began = m.time;
                memory[i].assign(w.blocks * sector, 0);
                if (w.write) for (auto &b : memory[i]) b = uint8_t(random());
                w.memory = memory[i].data();
                if (!q.submit(w)) {
                    port.own();
                    assert(!q.queueing());
                    w.ok = port.retry(w);
                    port.disown();
                    ++w.completions;
                    ++direct;
                } else if (w.waited) {
                    q.await(w);
                    port.complete(w);
                }
                ++sent;
            }
            for (unsigned i = 0; i < sent; ++i) {
                auto &w = work[i];
                while (!w.completions) std::this_thread::yield();
                assert(w.completions == 1 && (w.ok || pull));
                if (!pull && fail_in < 0) assert(w.ended - w.began < queue::task_limit / 2);   // no lost wakeup
                if (!w.ok) continue;
                auto *bytes = &expected[(w.lba - c * region) * sector];
                if (w.write) memcpy(bytes, w.memory, w.blocks * sector);
                else assert(!memcmp(bytes, w.memory, w.blocks * sector));
            }
        }
    });
    running.emplace_back([&] {
        for (unsigned i = 0; i < 60; ++i) {
            port.own();
            if (i % 2) {
                const bool ok = card::save(q, port.host, port.functions.performance, port.cache);
                assert(ok || pull);
            } else if (q.pause()) {
                assert(!m.running() || m.removed);
                uint8_t data[card::page];
                if (!m.removed) (void)card::read(port.host, port.functions.performance, 0, 1, data);
                q.resume();
            }
            port.disown();
            std::this_thread::yield();
        }
        if (pull) {
            m.pull();
            port.own();
            q.close();
            port.disown();
        }
    });
    for (auto &t : running) t.join();
    stop = true;
    port.kick();
    worker.join();
    hardware.join();
    assert(!port.activity && (fail_in < 0 || pull || (port.stops == 1 && direct)));
}

int main() {
    general_information();
    support();
    policy();
    descriptors_and_order();
    waiting_writes();
    quiet_card();
    waiting_thread();
    errors();
    reported_errors();
    endless_task();
    removal();
    pauses();
    flushes();
    failed_flushes();
    pulled();
    power_off();
    sleep();
    nested();
    for (unsigned seed = 1; seed <= 3; ++seed) {
        threads(seed, -1, false);
        threads(seed, 200, false);
        threads(seed, -1, true);
    }
    puts("PASS SD extension registers, queueing policy, task order, errors, removal, cache and threads");
}
