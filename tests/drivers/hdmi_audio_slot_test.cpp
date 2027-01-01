// SPDX-License-Identifier: MIT
#include "platform.hpp"
#include "stereo_reader.hpp"
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace pectin {
std::string log_line[2], dma_timeout[2];
template<class... Args> void capture(unsigned index, const char *format, Args... args) {
    char text[512];
    if constexpr (sizeof...(args)) std::snprintf(text, sizeof(text), format, args...);
    else std::snprintf(text, sizeof(text), "%s", format);
    log_line[index] = text;
    if (log_line[index].find("did not start") != std::string::npos) dma_timeout[index] = text;
}
template<class... Args> void klog(const char *format, Args... args) { capture(0, format, args...); }
namespace uartlog {
template<class... Args> void log(const char *format, Args... args) { capture(1, format, args...); }
}
}
#include "hdmi_audio_bcm2712.cpp"

static_assert(pectin::hdmi_audio::mai_running(2) == 0x3028);
static_assert(pectin::hdmi_audio::mai_running(6) == 0x3068);
static_assert(pectin::hdmi_audio::mai_running(8) == 0x3088);
static_assert(pectin::hdmi_audio::channel_map(2) == 0x10);
static_assert(pectin::hdmi_audio::channel_map(6) == 0x543210);
static_assert(pectin::hdmi_audio::channel_map(8) == 0x76543210);
static_assert(pectin::hdmi_audio::resolve_dreq(0, 0x53, 10) == 10);
static_assert(pectin::hdmi_audio::resolve_dreq(1, 0x53, 17) == 17);
static_assert(pectin::hdmi_audio::resolve_dreq(0, 0x54, 10) == 12);
static_assert(pectin::hdmi_audio::resolve_dreq(1, 0x54, 17) == 13);
static_assert(pectin::hdmi_audio::resolve_dreq(0, 0x54, 12) == 12);
static_assert(pectin::hdmi_audio::resolve_dreq(1, 0x54, 13) == 13);
static_assert([] {
    using namespace pectin::hdmi_audio;
    constexpr struct { uint32_t hz, divider; } expected[] = {
        {32000, 0x000d2f00}, {44100, 0x01d4c030}, {48000, 0x0008ca00},
        {88200, 0x00ea6030}, {96000, 0x00046500}, {176400, 0x00753030}, {192000, 0x00046501}
    };
    for (const auto& sample : expected) {
        auto rate = supported_rate(0x7f, sample.hz);
        if (!rate || rate->mai_divider != sample.divider) return false;
    }
    return true;
}());

using namespace pectin;
using namespace pectin::hdmi_audio;
namespace {
// Most cases are about the packet and the link, so they play 16-bit stereo.
Port *t = &g_ports[0]; // The port of the case
bool start(const StreamFormat &format) { return start(*t, format); }
bool start(uint32_t hz) { return start(StreamFormat{hz, 2, 16}); }
bool stop() { return stop(*t); }
bool stop_transport() { return stop_transport(*t); }
bool prepare() { return prepare(*t); }
bool link_ok() { return link_ok(*t); }
bool link_clock_unchanged() { return link_clock_unchanged(*t); }
bool offered_rates(LpcmRates &rates) { return offered_rates(*t, rates); }
bool dma_frame(uint32_t &frame) { return dma_frame(*t, frame); }
void write_frame(uint32_t frame, const int32_t *samples) { write_frame(*t, frame, samples); }
void log_transport_state(bool active) { log_transport_state(*t, active); }
std::string dma_fault() { return t->number ? "DMA9 fault" : "DMA10 fault"; }
uint32_t *ring() { return reinterpret_cast<uint32_t *>(t->buffer.uncached_va); }
constexpr LpcmRates kEverything{{{0x7f, 0x7f, 0x7f}, {0x7f, 0x7f, 0x7f}, {0x7f, 0x7f, 0x7f}}};
constexpr uint32_t kHotplug = 0x1c8; // The driver must not depend on it.
constexpr uint64_t kDmaBases[] = {0x1000010a00ULL, 0x1000010900ULL}; // Channels 10 and 9
static_assert(hdmi_dma::registers(0).address == kDmaBases[0] && hdmi_dma::registers(1).address == kDmaBases[1]);
static_assert(hdmi_dma::interrupt(10) == 122 && hdmi_dma::interrupt(9) == 121); // GIC SPI 90 and 89
static_assert(hdmi_dma::available(1, 0x7c0) && !hdmi_dma::available(1, 0x400) && hdmi_dma::available(0, 0x400));
enum class Event {
    none, status, config, packet, saved_word, clock, gate, delay, setup, descriptor, activate, confirmation, pause, fault
};
std::map<uint64_t, uint32_t> regs;
struct Trial {
    Event change;
    unsigned occurrence;
    bool reconnect;
    unsigned hits{}, words{}, starts{}, stale{}, sleeps{}, busy{}, polls{};
    bool changed{}, transient{}, fail_dma{};
    unsigned dma_reads{}, pauses{}, resets{}, shutdown_writes{};
    bool stuck{}, after_reset_busy{}, change_clock_on_acquire{};
    unsigned busy_on_dma_error{};
    unsigned drop_word{}, drop_config{}, configs{}, arms{}, other_writes{};
    unsigned change_on_poll{}, corrupt_after{}, clock_on_read{}, packet_reads{};
    bool refuse_active{};
} trial{};

IOLock sink_lock; // Not the lock of the registers

void signal(Event event) {
    if (trial.change != event || ++trial.hits != trial.occurrence) return;
    trial.changed = true;
    invalidate_link(t->number);
    if (trial.reconnect) reconnect_sink(t->number, t->edid, t->edid_length, "Test");
    assert(!same_stream_link(*t));
}

void prepare_case(unsigned port, unsigned chip, bool armed) {
    const auto &h = port ? banks::hdmi1 : banks::hdmi0;
    regs.clear();
    regs[h.hdmi.base + kHotplug] = 1;
    regs[h.hdmi.base + kScheduler] = pectin::scheduler::mode_active;
    regs[h.hdmi.base + kPacketConfig] = kPacketEnable | 4u | (armed ? kAudioSlotMask : 0u);
    regs[kDvpClock + kDvpGateReg] = kPorts[port].clock_gate;
    regs[h.rm.base + kRmOffset] = 0x98100000;
    regs[h.phy.base + kPhyRef] = 0x2036;
    regs[h.phy.base + kPhyPost] = 9;
    regs[h.phy.base + kPhyVco] = 0x407;
    regs[h.hdmi.base + kHorizontalA] = 88u << 16 | 1920; // 1080p at 60 Hz
    regs[h.hdmi.base + kHorizontalB] = 148u << 16 | 44;
    for (unsigned i = 0; i < 9; ++i) regs[h.packet.base + kAudioSlotOffset + 4*i] = 123 + i;
    t = &g_ports[port];
    t->sink_state = kSinkReady;
    t->connection = ++g_connections;
    t->edid_length = 128;
    g_hvs_version = chip;
    g_sink_lock = &sink_lock;
    t->rates = kEverything;
    t->owned = t->ungated = t->dma_stuck = t->mai_ours = false;
    t->packet_return = {};
    t->enable_only = t->armed = t->quiesced = false;
    trial = {};
    assert(prepare());
}
}

uint32_t MmioRegion::rd32(uint32_t offset) const noexcept {
    assert(offset % 4 == 0 && offset + 4 <= bytes);
    if (trial.changed && this != &t->dma) ++trial.stale;
    uint32_t value = regs[base + offset];
    if (this == &t->dma && trial.transient) {
        ++trial.dma_reads;
        regs[base + offset] = 0; // Simulate a transient status that clears on read.
    }
    if (this == &t->dma && offset == kDmaCs && trial.fail_dma && (value & kDmaActive))
        value = ++trial.dma_reads <= 100 ? kDmaError : kDmaActive;
    if (this == &t->dma && offset == kDmaCs && (regs[base + offset] & kDmaActive))
        signal(Event::confirmation);
    if (this == &t->hdmi && offset == kPacketStatus) {
        if (trial.change_clock_on_acquire && trial.polls == 0) regs[t->rm.base + kRmOffset] ^= 1;
        ++trial.polls;
        value = regs[base + kPacketConfig] & 0xffff;
        if (trial.refuse_active) value &= ~kAudioSlotMask;
        if (trial.change_on_poll == trial.polls) regs[t->packet.base + kAudioSlotOffset + 32] ^= 1;
        if (trial.busy) {
            --trial.busy;
            value |= kAudioSlotMask;
        }
        signal(Event::status);
    }
    if (this == &t->packet) {
        if (++trial.packet_reads == trial.clock_on_read) regs[t->phy.base + kPhyVco] ^= 1;
        signal(Event::saved_word);
    }
    if (this == &t->hdmi && offset == kPacketConfig) signal(Event::config);
    if (this == &t->phy && offset == kPhyVco) signal(Event::clock);
    if (this == &g_clock) signal(Event::gate);
    signal(Event::fault);
    return value;
}

void MmioRegion::wr32(uint32_t offset, uint32_t value) const noexcept {
    assert(offset % 4 == 0 && offset + 4 <= bytes);
    if (trial.changed && this != &t->dma) ++trial.stale;
    assert(mock_lock.held);
    if (this != &t->dma) ++trial.other_writes;
    if (this == &t->hdmi && offset == kPacketConfig) {
        if (++trial.configs == trial.drop_config) return;
        if (value & kAudioSlotMask) ++trial.arms;
    }
    if (this == &t->packet) {
        assert(!(regs[t->hdmi.base + kPacketConfig] & kAudioSlotMask));
        assert(regs[t->hdmi.base + kPacketConfig] & kPacketEnable);
        if (++trial.words == trial.drop_word) return;
        if (trial.words == trial.corrupt_after) regs[base + kAudioSlotOffset] ^= 1;
    }
    regs[base + offset] = value;
    if (this == &t->packet) signal(Event::packet);
    if (this == &t->mai || (this == &t->hdmi && offset != kPacketConfig)) signal(Event::setup);
    if (this != &t->dma) return;
    if (offset == kDmaCb) {
        assert(!trial.changed);
        signal(Event::descriptor);
    } else if (offset == kDmaCs && (value & kDmaActive)) {
        assert(!trial.changed);
        ++trial.starts;
        signal(Event::activate);
    } else if (offset == kDmaCs) {
        assert(value == (trial.shutdown_writes == 0 ? t->dma_config : kDmaProtection));
        ++trial.shutdown_writes;
    } else {
        assert(offset == kDmaDebug && (value & kDmaReset) && trial.shutdown_writes == 2);
        ++trial.resets;
        if (trial.fail_dma) trial.busy = trial.busy_on_dma_error;
        if (!trial.stuck) regs[base + kDmaCb] = 0;
        if (trial.after_reset_busy) regs[base + kDmaCs] |= kDmaOutstanding;
    }
}

void pectin::kpi_IOSleep(uint32_t ms) {
    assert(ms == 1);
    ++trial.sleeps;
    signal(Event::delay);
}
void pectin::kpi_IODelay(uint32_t us) {
    assert(us == 10);
    ++trial.pauses;
    signal(Event::pause);
}

namespace {
void prepare_both(unsigned chip) {
    prepare_case(1, chip, false);
    const auto other = regs;
    prepare_case(0, chip, false);
    regs.insert(other.begin(), other.end());
    regs[kDvpClock + kDvpGateReg] = kPorts[0].clock_gate | kPorts[1].clock_gate;
}

// Decode all seven rates independently of the driver encoder.
void check_pcm_ring() {
    struct Rate { uint32_t hz; uint8_t status; };
    constexpr Rate rates[] = {
        {32000, 3}, {44100, 0}, {48000, 2}, {88200, 8}, {96000, 10}, {176400, 12}, {192000, 14}
    };
    static_assert(kRingFrames % 192 == 0);
    for (unsigned port : {0, 1}) for (unsigned chip : {0x53, 0x54}) {
        prepare_case(port, chip, false);
        const auto descriptor = ring() + 8 * kRingFrames;
        unsigned char saved[sizeof(DmaControlBlock)];
        for (const auto rate : rates) {
            trial = {};
            assert(start(rate.hz) && trial.starts == 1);
            std::memcpy(saved, descriptor, sizeof saved);
            assert(descriptor[5] == 2 * 4 * kRingFrames);
            const uint8_t status[24]{4, 0, 0, rate.status, 2};
            const auto check = [&](unsigned frame, int16_t left, int16_t right) {
                const auto index = frame % 192;
                stereo_reader::Pair pair{};
                assert(stereo_reader::decode(ring()[2 * frame], ring()[2 * frame + 1], index, pair));
                assert(pair.left == left && pair.right == right);
                const bool expected = (status[index / 8] >> (index % 8)) & 1;
                assert(pair.left_status == expected && pair.right_status == expected);
            };
            for (unsigned frame = 0; frame < kRingFrames; ++frame) check(frame, 0, 0);
            for (unsigned i = 0; i <= 0xffffu; ++i) {
                const unsigned frame = (i + kRingFrames - 1) % kRingFrames;
                const auto left = static_cast<int16_t>(i);
                const auto right = static_cast<int16_t>(i ^ 0xaaaa);
                const int32_t samples[2]{left * 256, right * 256};
                write_frame(frame, samples);
                check(frame, left, right);
            }
            assert(std::memcmp(saved, descriptor, sizeof saved) == 0);
            assert(stop() && !t->owned && !t->dma_stuck && trial.resets == 1);
            assert(std::memcmp(saved, descriptor, sizeof saved) == 0);
        }
    }
    std::puts("PASS stereo ring, startup silence, seven status codes and all PCM16 values");
}
}

namespace {
unsigned g_sink_changes;
void count_sink_change(void *) noexcept { ++g_sink_changes; }

// Surround: every slot, the registers and the packet that tells the receiver about it.
void check_surround() {
    constexpr struct { uint8_t bits, status; } sizes[] = {{16, 0x02}, {20, 0x0a}, {24, 0x0b}};
    constexpr struct { uint8_t channels; uint32_t control, mask, map, info[3]; } layouts[] = {
        {2, 0x3028, 0x03, 0x10, {0x000a0184, 0x0170, 0}},
        {6, 0x3068, 0x3f, 0x543210, {0x000a0184, 0x0561, 0x0b}},
        {8, 0x3088, 0xff, 0x76543210, {0x000a0184, 0x0757, 0x13}},
    };
    constexpr unsigned slots[] = {0, 1, 3, 2, 4, 5, 6, 7}; // Center and LFE change places.
    for (unsigned port : {0, 1}) for (const auto &layout : layouts) for (const auto size : sizes) {
        prepare_case(port, 0x54, true);
        const auto n = layout.channels;
        for (uint32_t hz : {48000, 192000}) {
            trial = {};
            assert(start(StreamFormat{hz, n, size.bits}));
            assert(ring()[8 * kRingFrames + 5] == kRingFrames * n * 4);
            assert(regs[t->mai.base + kMaiCtl] == layout.control);
            assert(regs[t->mai.base + kMaiFmt] == (2u << 16 | (hz == 48000 ? 9u : 15u) << 8));
            assert(regs[t->hdmi.base + kMaiConfig] == (0x0c000000 | layout.mask));
            assert(regs[t->hdmi.base + kAudioPacket] == (0x21002000 | layout.mask));
            assert(regs[t->hdmi.base + kChannelMap] == layout.map);
            for (unsigned i = 0; i < 9; ++i)
                assert(regs[t->packet.base + kAudioSlotOffset + 4 * i] == (i < 3 ? layout.info[i] : 0));
            const uint8_t status[24]{4, 0, 0, uint8_t(hz == 48000 ? 2 : 14), size.status};
            const auto check = [&](unsigned frame, unsigned channel, int32_t sample) {
                const unsigned slot = n > 2 ? slots[channel] : channel;
                const uint32_t word = ring()[frame * n + slot];
                const unsigned index = frame % 192;
                assert((word & 15) == (slot ? 4u : index ? 2u : 8u));
                assert((word >> 4 & 0xffffff) == (uint32_t(sample) & 0xffffff));
                assert((word >> 28 & 3) == 0 && (word >> 30 & 1) == (status[index / 8] >> (index % 8) & 1u));
                assert(__builtin_parity(word >> 4) == 0);
            };
            for (unsigned frame = 0; frame < kRingFrames; ++frame)
                for (unsigned channel = 0; channel < n; ++channel) check(frame, channel, 0);
            for (unsigned frame = 0; frame < kRingFrames; ++frame) {
                int32_t samples[8];
                for (unsigned channel = 0; channel < n; ++channel)
                    samples[channel] = (int32_t((frame * 8 + channel) * 2654435761u) >> (32 - size.bits)) *
                                       (1 << (24 - size.bits));
                write_frame(frame, samples);
                for (unsigned channel = 0; channel < n; ++channel) check(frame, channel, samples[channel]);
            }
            for (unsigned frame : {0u, 1u, kRingFrames - 1, kRingFrames}) {
                const uint64_t at = t->buffer.phys + uint64_t{frame} * n * 4;
                regs[t->dma.base + kDmaSrc] = uint32_t(at);
                regs[t->dma.base + kDmaSrcInfo] = uint32_t(at >> 32);
                uint32_t position;
                assert(dma_frame(position) && position == (frame == kRingFrames ? kRingFrames - 1 : frame));
            }
            assert(stop());
        }
    }

    // A mode with a short blanking, such as 1440p with reduced blanking, has room for fewer packets.
    prepare_case(0, 0x54, true);
    LpcmRates rates;
    assert(offered_rates(rates) && rates == kEverything);
    regs[t->hdmi.base + kHorizontalA] = 8u << 16 | 2560;
    regs[t->hdmi.base + kHorizontalB] = 40u << 16 | 32;
    trial = {};
    assert(offered_rates(rates) && rates == (LpcmRates{{{0x7f, 0x7f, 0x7f}}}));
    assert(!start(StreamFormat{48000, 8, 24}) && !trial.other_writes && !t->owned);
    assert(start(StreamFormat{192000, 2, 24}) && stop());
    regs[t->hdmi.base + kScheduler] = 0;
    assert(!offered_rates(rates));

    // Only formats that the monitor lists.
    prepare_case(0, 0x54, true);
    t->rates = {{{0x04, 0, 0x04}, {0x04, 0, 0}}};
    assert(!start(StreamFormat{48000, 2, 20}) && !start(StreamFormat{48000, 8, 16}) && !start(StreamFormat{48000, 6, 24}) && !start(StreamFormat{0, 2, 16}));
    assert(!start(StreamFormat{48000, 4, 16}) && !start(StreamFormat{96000, 6, 16}) && !trial.other_writes);
    assert(start(StreamFormat{48000, 6, 16}) && stop());

    set_sink_callback(count_sink_change, nullptr);
    reconnect_sink(0, t->edid, t->edid_length, "Test");
    assert(g_sink_changes == 0);
    invalidate_link(t->number);
    assert(g_sink_changes == 0);
    reconnect_sink(0, t->edid, t->edid_length, "Test");
    assert(g_sink_changes == 1);
    set_sink_callback(nullptr, nullptr);
    std::puts("PASS stereo, 5.1 and 7.1 at 16, 20 and 24 bits, and modes without room for them");
}
}

namespace {
void checksum(uint8_t (&edid)[256]) {
    for (unsigned block : {0, 128}) {
        uint8_t sum = 0;
        for (unsigned i = 0; i < 127; ++i) sum += edid[block + i];
        edid[block + 127] = static_cast<uint8_t>(-sum);
    }
}

// Monitors come and go on both ports. Nothing touches the registers of a port without one that takes sound.
void check_connections() {
    uint8_t silent[256]{};
    for (unsigned i = 1; i < 7; ++i) silent[i] = 0xff;
    silent[126] = 1;
    silent[128] = 2, silent[129] = 3, silent[130] = 8;
    silent[132] = 0x83, silent[133] = 1; // A speaker layout, but no formats
    uint8_t sound[256], other[256];
    std::memcpy(sound, silent, sizeof sound);
    sound[130] = 12;
    sound[132] = 0x23, sound[133] = 0x09, sound[134] = 0x04, sound[135] = 0x01; // 16-bit stereo at 48 kHz
    sound[136] = 0x83, sound[137] = 1, sound[138] = sound[139] = 0;
    std::memcpy(other, sound, sizeof other);
    other[12] = 1; // Another serial number
    checksum(silent), checksum(sound), checksum(other);
    const auto changed = [](auto &&step) {
        g_sink_changes = 0;
        step();
        return g_sink_changes;
    };
    const auto name = [](unsigned port) { return std::string(sink_name(g_ports[port])); };
    const auto connected = [](unsigned port) { return connected_sink(g_ports[port]); };
    const auto plays = [](unsigned port) {
        trial = {};
        t = &g_ports[port];
        LpcmRates rates;
        return prepare() && link_ok() && offered_rates(rates) && rates == LpcmRates{{{0x04, 0, 0}}} && start(48000) && stop();
    };
    for (unsigned port : {0, 1}) {
        prepare_both(0x54);
        t = &g_ports[port];
        // As after a start without a monitor
        for (auto &p : g_ports) p.sink_state = p.connection = 0, p.edid_length = 0;
        set_sink_callback(count_sink_change, nullptr);
        trial.changed = true; // Counts any access except to the DMA channel.
        LpcmRates rates;
        assert(!connected(port) && !link_ok() && !offered_rates(rates) && !start(48000));
        assert(changed([&] { reconnect_sink(port, silent, sizeof silent, "Silent"); }) == 0);
        assert(!connected(port) && !link_ok() && !start(48000) && !trial.stale);

        trial = {};
        assert(changed([&] { reconnect_sink(port, sound, sizeof sound, "First"); }) == 1);
        const uint32_t first = connected(port);
        assert(first && name(port) == "First" && plays(port));
        assert(std::memcmp(sink_identity(*t), sound + 8, 16) == 0);

        // Another video mode on the same monitor
        invalidate_link(port);
        assert(connected(port) == first && !link_ok());
        assert(changed([&] { reconnect_sink(port, sound, sizeof sound, "First"); }) == 1);
        assert(connected(port) == first && plays(port));
        assert(changed([&] { reconnect_sink(port, sound, sizeof sound, "First"); }) == 0);

        // Unplugged, and the same monitor again
        assert(changed([&] { remove_sink(port); }) == 1 && !connected(port) && !link_ok());
        assert(changed([&] { remove_sink(port); }) == 0);
        reconnect_sink(port, sound, sizeof sound, "First");
        const uint32_t second = connected(port);
        assert(second && second != first && plays(port));

        // Another monitor, and one without sound
        reconnect_sink(port, other, sizeof other, "");
        assert(connected(port) != second && name(port) == "HDMI" && plays(port));
        assert(changed([&] { reconnect_sink(port, silent, sizeof silent, "Silent"); }) == 1 && !connected(port));

        // A monitor on the other port changes nothing here, whatever happens to it.
        reconnect_sink(port, sound, sizeof sound, "First");
        const uint32_t kept = connected(port);
        const unsigned second_port = port ^ 1;
        assert(changed([&] { reconnect_sink(second_port, other, sizeof other, "Second"); }) == 1);
        const uint32_t beside = connected(second_port);
        assert(beside && beside != kept && name(second_port) == "Second" && plays(second_port) && plays(port));
        invalidate_link(second_port);
        assert(link_ok(g_ports[port]) && !link_ok(g_ports[second_port]) && plays(port));
        assert(changed([&] { reconnect_sink(second_port, other, sizeof other, "Second"); }) == 1 && plays(second_port));
        assert(changed([&] { remove_sink(second_port); }) == 1 && !connected(second_port));
        assert(connected(port) == kept && name(port) == "First" && plays(port));

        // Pulled while an app plays, and back. The sound unit still runs.
        t = &g_ports[port];
        trial = {};
        assert(start(48000));
        remove_sink(port);
        assert(stop_transport());
        regs[kPorts[port].hdmi + kPacketConfig] = kPacketEnable | 4u; // As the mode setter leaves it
        reconnect_sink(port, sound, sizeof sound, "First");
        assert(plays(port));
        set_sink_callback(nullptr, nullptr);

        // A link without packets, as for DVI, carries no sound.
        regs[t->hdmi.base + kPacketConfig] &= ~kPacketEnable;
        assert(!link_ok());
    }
    // Without known display hardware there is no output.
    g_hvs_version = 0;
    for (auto &p : g_ports) p.sink_state = p.connection = 0;
    reconnect_sink(1, sound, sizeof sound, "First");
    assert(!prepare() && !connected(1) && g_ports[1].sink_state == 0);
    std::puts("PASS monitors that come and go on both ports");
}

// Both ports play different formats. Starting, stopping and losing one leaves the other alone.
void check_both_ports() {
    const auto snapshot = [](unsigned port) {
        std::map<uint64_t, uint32_t> own;
        const auto &p = g_ports[port];
        for (const MmioRegion *region : {&p.hdmi, &p.mai, &p.packet, &p.dma})
            for (auto at = regs.lower_bound(region->base); at != regs.end() && at->first < region->base + region->bytes; ++at) own.insert(*at);
        return own;
    };
    constexpr StreamFormat formats[] = {{48000, 2, 16}, {192000, 8, 24}};
    for (unsigned chip : {0x53, 0x54}) for (unsigned first : {0, 1}) {
        prepare_both(chip);
        const auto idle = regs;
        Port &a = g_ports[first], &b = g_ports[first ^ 1];
        assert(a.buffer.uncached_va != b.buffer.uncached_va && a.buffer.phys != b.buffer.phys && a.dma_request != b.dma_request);
        t = &a;
        trial = {};
        assert(start(formats[first]));
        const auto a_plays = snapshot(first);
        assert(a_plays.at(kDmaBases[first] + kDmaCb) && !regs[kDmaBases[first ^ 1] + kDmaCb]);
        t = &b;
        trial = {};
        assert(start(formats[first ^ 1]) && snapshot(first) == a_plays);
        const auto b_plays = snapshot(first ^ 1);
        assert(b_plays.at(kDmaBases[first ^ 1] + kDmaCb) != a_plays.at(kDmaBases[first] + kDmaCb));
        assert(!(regs[kDvpClock + kDvpGateReg] & (kPorts[0].clock_gate | kPorts[1].clock_gate)));

        // Samples go to the ring of their own port.
        const auto words = [](const Port &p) {
            const auto *at = reinterpret_cast<const uint32_t *>(p.buffer.uncached_va);
            return std::vector<uint32_t>(at, at + kMaxDmaBytes / 4 + sizeof(DmaControlBlock) / 4);
        };
        const auto silence = words(b);
        constexpr int32_t samples[8]{0x123400, 0x234500, 0x345600, 0x456700, 0x567800, 0x678900, 0x789a00, 0x012300};
        for (unsigned frame = 0; frame < kRingFrames; ++frame) write_frame(a, frame, samples);
        assert(words(b) == silence);

        // The first port loses its monitor, and gets it back. The second plays on.
        const uint32_t kept = connected_sink(b);
        remove_sink(first);
        t = &a;
        trial = {};
        assert(stop_transport());
        assert(snapshot(first ^ 1) == b_plays && link_clock_unchanged(b) && connected_sink(b) == kept);
        regs[a.hdmi.base + kPacketConfig] = kPacketEnable | 4u;
        // The empty EDID of this case lists no sound, so connect by hand.
        a.sink_state = (a.sink_state & ~kSinkFlags) + kSinkGenerationStep + kSinkReady;
        a.connection = ++g_connections;
        trial = {};
        assert(start(formats[first]) && snapshot(first ^ 1) == b_plays);

        // The clock of the port that plays on stays.
        trial = {};
        assert(stop() && snapshot(first ^ 1) == b_plays);
        assert(!(regs[kDvpClock + kDvpGateReg] & kPorts[first ^ 1].clock_gate));
        t = &b;
        trial = {};
        assert(stop() && !regs[kDmaBases[first ^ 1] + kDmaCb]);
        assert(regs[kPorts[first ^ 1].hdmi + kPacketConfig] == idle.at(kPorts[first ^ 1].hdmi + kPacketConfig));
    }
    std::puts("PASS both ports at once, each with its own format, ring and monitor");
}
}

namespace {
// The cable goes while an app plays, and the same monitor comes back. The display driver has found
// it over DDC and set its mode, so the hot-plug bit does not matter. It can stay low.
void check_same_monitor_returns() {
    for (unsigned port : {0, 1}) for (unsigned chip : {0x53, 0x54}) for (uint32_t hotplug : {1u, 0u}) {
        prepare_case(port, chip, false);
        assert(link_ok() && start(48000));
        regs[t->hdmi.base + kHotplug] = 0;
        assert(link_ok() && link_clock_unchanged());
        invalidate_link(t->number);
        assert(!link_ok() && !link_clock_unchanged() && stop_transport());
        assert(regs[t->mai.base + kMaiCtl] & kMaiEnable); // Out of reach without a link.
        assert(!start(48000));
        regs[t->hdmi.base + kPacketConfig] = kPacketEnable | 4u; // As the mode setter leaves it.
        regs[t->hdmi.base + kHotplug] = hotplug;
        reconnect_sink(port, t->edid, t->edid_length, "Test");
        trial = {};
        LpcmRates rates;
        assert(link_ok() && offered_rates(rates) && rates == kEverything);
        assert(start(48000) && trial.starts == 1 && link_clock_unchanged());
        assert(stop() && !(regs[t->mai.base + kMaiCtl] & kMaiEnable));

        // A sound unit that something else runs stays untouched.
        regs[t->mai.base + kMaiCtl] = kMaiEnable;
        trial = {};
        assert(!start(48000) && !trial.starts && regs[t->mai.base + kMaiCtl] == kMaiEnable);
    }
    std::puts("PASS the same monitor again after a cable pulled during playback");
}
}

int main() {
    lock_available = false;
    prepare_case(0, 0x53, true);
    const auto untouched = regs;
    assert(!start(48000) && !stop() && !stop_transport());
    assert(regs == untouched && !mock_lock.held);
    lock_available = true;
    check_pcm_ring();
    check_surround();
    check_connections();
    check_both_ports();
    check_same_monitor_returns();
    unsigned cases = 0;
    for (unsigned port : {0, 1}) for (unsigned chip : {0x53, 0x54})
    for (bool armed : {false, true}) for (auto rate : kPcmRates) {
        const auto init = [&] { prepare_case(port, chip, armed); };
        for (bool reconnect : {false, true}) {
            auto change = [&](bool restoring, Event event, unsigned occurrence, unsigned busy = 0) {
                init();
                if (restoring) assert(start(rate.hz));
                trial = {event, occurrence, reconnect};
                trial.busy = busy;
                if (restoring) assert(stop());
                else assert(!start(rate.hz));
                assert(trial.changed && !trial.stale && !trial.starts);
                assert(!t->owned && !t->dma_stuck && t->buffer.valid());
                assert(!regs[kDmaBases[t->number] + kDmaCb]);
                ++cases;
            };
            // Disconnect after each link or transmitter read. Even an
            // immediate reconnect to the same EDID must invalidate this start.
            for (unsigned word = 1; word <= 9; ++word) {
                change(false, Event::fault, word);
                assert(trial.hits == word && !trial.words && !trial.resets);
            }
            // Inject cancellation after each read and write, including the final confirmation.
            for (bool restoring : {false, true}) {
                for (auto event : {Event::packet, Event::status, Event::config,
                                   Event::saved_word, Event::clock, Event::gate}) {
                    init();
                    if (restoring) assert(start(rate.hz));
                    trial = {event, ~0u, false};
                    assert(restoring ? stop() : start(rate.hz));
                    const unsigned count = trial.hits;
                    assert(count > 0);
                    if (!restoring) {
                        trial = {};
                        assert(stop());
                    }
                    for (unsigned index = 1; index <= count; ++index)
                        change(restoring, event, index);
                }
            }
            if (armed) {
                init();
                trial = {Event::config, ~0u, false};
                trial.busy = 101;
                assert(!start(rate.hz) && trial.arms == 1);
                const unsigned count = trial.hits;
                for (unsigned index = 1; index <= count; ++index)
                    change(false, Event::config, index, 101);
            }
            change(true, Event::delay, 1, 1);
            // The complete MAI and clock-regeneration sequence has 11 writes.
            for (unsigned step = 1; step <= 11; ++step) {
                change(false, Event::setup, step);
                assert(!trial.words && !trial.resets && trial.hits == step);
            }
            for (unsigned missed : {1, 50, 100}) {
                change(false, Event::delay, missed, 101);
                assert(trial.polls == missed && trial.sleeps == missed);
            }
            for (auto event : {Event::descriptor, Event::activate, Event::confirmation, Event::pause})
            for (unsigned failure : {0, 1, 2}) {
                init();
                trial = {event, 1, reconnect};
                trial.fail_dma = event == Event::pause;
                trial.stuck = failure == 1;
                trial.after_reset_busy = failure == 2;
                assert(!start(rate.hz) && trial.changed && !trial.stale);
                assert(trial.starts == unsigned(event != Event::descriptor));
                assert(trial.resets == 1 && trial.shutdown_writes == 2);
                assert(trial.pauses == unsigned(event == Event::pause) + (trial.stuck ? 100u : 0u));
                assert(!t->owned && t->dma_stuck == bool(failure) && t->buffer.valid());
                assert(bool(regs[kDmaBases[t->number] + kDmaCb]) == trial.stuck);
                // A failed DMA cleanup blocks retry even if MAI has since become idle.
                // On a healthy channel, the next start resets the MAI that this one left on.
                if (!reconnect) reconnect_sink(port, t->edid, t->edid_length, "Test");
                if (failure) regs[t->mai.base + kMaiCtl] = 0;
                trial = {};
                if (failure) assert(!start(rate.hz) && !trial.starts && !trial.resets && !trial.words);
                else assert(start(rate.hz) && trial.starts == 1 && stop());
                ++cases;
            }
            // Eight DMA reads, one link read and five MAI/packet reads.
            for (unsigned step = 1; step <= 14; ++step) {
                init();
                assert(start(rate.hz));
                trial = {Event::fault, step, reconnect};
                log_transport_state(true);
                assert(trial.changed && !trial.stale && trial.hits == (step < 8 ? 8 : step));
                assert(log_line[0] == log_line[1] && log_line[0].find(dma_fault()) != std::string::npos);
                assert(stop() && !trial.stale);
                ++cases;
            }
        }
        for (bool active : {false, true}) {
            init();
            assert(start(rate.hz));
            trial = {Event::fault, 15, false};
            log_transport_state(active);
            assert(!trial.changed && trial.hits == (active ? 14u : 8u));
            assert(log_line[0] == log_line[1]);
            assert(log_line[0].find(active ? "fault MAI_CTL=" : dma_fault()) != std::string::npos);
            trial = {};
            assert(stop());
            ++cases;
        }
        for (auto offset : {kDmaCb, kDmaCs}) {
            init();
            regs[kDmaBases[t->number] + offset] = 1;
            trial.transient = true;
            assert(!start(rate.hz) && !trial.starts && !trial.words && trial.dma_reads == 3);
            assert(log_line[0] == log_line[1]);
            assert(log_line[0].find(offset == kDmaCb ? "CB=0x00000001" : "CS=0x00000001") != std::string::npos);
            ++cases;
        }
        init();
        dma_timeout[0].clear();
        dma_timeout[1].clear();
        trial.fail_dma = true;
        assert(!start(rate.hz) && trial.starts == 1 && !t->owned && !t->dma_stuck);
        assert(trial.dma_reads == 100 && trial.pauses == 100);
        assert(dma_timeout[0] == dma_timeout[1] && dma_timeout[0].find("CS=0x00000400") != std::string::npos);
        assert(log_line[0] == log_line[1]);
        ++cases;
        auto original_packet = [&] {
            for (unsigned i = 0; i < 9; ++i)
                assert(regs[t->packet.base + kAudioSlotOffset + 4*i] == 123 + i);
            assert(bool(regs[t->hdmi.base + kPacketConfig] & kAudioSlotMask) == armed);
        };
        init();
        assert(start(rate.hz) && t->packet_return.pending());
        assert(stop_transport() && !mock_lock.held && !t->packet_return.pending());
        original_packet();
        ++cases;

        // A missing payload store must not be hidden by a successful control write.
        for (unsigned word = 1; word <= 9; ++word) {
            init();
            trial.drop_word = word;
            assert(!start(rate.hz) && !trial.starts && !t->packet_return.pending());
            assert(trial.words == word + 9 && trial.arms == unsigned(armed));
            original_packet();
            ++cases;

            init();
            assert(start(rate.hz));
            trial = {};
            trial.drop_word = word;
            assert(!stop() && t->packet_return.pending() && trial.words == word && !trial.arms);
            assert(!(regs[t->hdmi.base + kPacketConfig] & kAudioSlotMask));
            trial = {};
            assert(stop() && !trial.resets && trial.words == 9 && !t->packet_return.pending());
            original_packet();
            ++cases;

            // Interference before the first return must not even clear the flag.
            init();
            assert(start(rate.hz));
            regs[t->packet.base + kAudioSlotOffset + (word - 1) * 4] ^= 1;
            trial = {};
            assert(!stop_transport() && !trial.other_writes && trial.resets == 1);
            assert(!stop() && !start(rate.hz) && !trial.other_writes);
            invalidate_link(t->number);
            reconnect_sink(port, t->edid, t->edid_length, "Test");
            assert(stop() && !trial.other_writes && !t->packet_return.pending());
            ++cases;

            // The clock moved during the parked snapshot, without a generation change.
            init();
            trial.clock_on_read = word + 9;
            assert(!start(rate.hz) && !trial.words && !trial.starts && !trial.arms);
            assert(t->packet_return.pending() == armed);
            invalidate_link(t->number);
            assert(stop() && !t->packet_return.pending());
            ++cases;
        }
        for (unsigned foreign = 0; foreign < 4; ++foreign) {
            init();
            assert(start(rate.hz));
            if (foreign == 0) regs[t->hdmi.base + kPacketConfig] &= ~kAudioSlotMask;
            if (foreign == 1) regs[t->hdmi.base + kPacketConfig] &= ~kPacketEnable;
            if (foreign == 2) regs[t->rm.base + kRmOffset] ^= 1;
            if (foreign == 3) regs[t->phy.base + kPhyVco] ^= 1;
            trial = {};
            assert(!stop_transport() && !trial.other_writes && t->packet_return.pending());
            assert(!start(rate.hz) && !trial.other_writes && !trial.starts);
            invalidate_link(t->number);
            assert(stop() && !trial.other_writes && !t->packet_return.pending());
            ++cases;
        }
        for (unsigned poll : {1, 2}) {
            init();
            trial.change_on_poll = poll;
            assert(!start(rate.hz) && !trial.words && !trial.arms && !trial.starts);
            assert(t->packet_return.pending() == (poll == 2 || armed));
            invalidate_link(t->number);
            assert(stop() && !t->packet_return.pending());
            ++cases;
        }
        for (bool during_stop : {false, true}) {
            init();
            if (during_stop) assert(start(rate.hz));
            trial = {};
            trial.corrupt_after = 9; // Earlier verified word changed beneath us.
            assert(!(during_stop ? stop() : start(rate.hz)));
            assert(!trial.arms && !trial.starts && t->packet_return.pending());
            trial = {};
            assert(!start(rate.hz) && !trial.other_writes);
            invalidate_link(t->number);
            assert(stop() && !trial.other_writes);
            ++cases;
        }

        init();
        trial.drop_config = 2;
        assert(!start(rate.hz) && !trial.starts && !t->packet_return.pending());
        original_packet();
        ++cases;

        init();
        assert(start(rate.hz));
        trial = {};
        trial.drop_config = 1;
        assert(!stop_transport() && !trial.words && !t->quiesced && t->packet_return.pending());
        assert(!start(rate.hz) && trial.configs == 1 && trial.resets == 1);
        invalidate_link(t->number);
        assert(stop() && !t->packet_return.pending());
        ++cases;

        if (armed) {
            init();
            trial.drop_config = 1;
            assert(!start(rate.hz) && !trial.words && !trial.starts);
            original_packet();
            ++cases;

            init();
            assert(start(rate.hz));
            trial = {};
            trial.drop_config = 2;
            assert(!stop() && trial.words == 9 && t->packet_return.pending() && !trial.arms);
            trial = {};
            assert(stop() && !trial.resets && !t->packet_return.pending());
            original_packet();
            ++cases;
        }

        init();
        trial.refuse_active = true;
        assert(!start(rate.hz) && !trial.starts && trial.sleeps == 100);
        original_packet();
        ++cases;

        init();
        assert(start(rate.hz));
        trial = {};
        trial.change_on_poll = 1;
        assert(!stop() && !trial.words && !trial.arms);
        invalidate_link(t->number);
        assert(stop() && !trial.words);
        ++cases;

        init();
        trial.busy = 101;
        assert(!start(rate.hz) && !trial.words && !t->owned);
        original_packet();
        ++cases;

        init();
        trial.change_clock_on_acquire = true;
        assert(!start(rate.hz) && !trial.words && !t->owned);
        assert(t->packet_return.pending() == armed);
        regs[t->rm.base + kRmOffset] ^= 1;
        if (armed) {
            regs[t->packet.base + kAudioSlotOffset] ^= 1;
            const auto changed = regs;
            assert(!stop() && !start(rate.hz) && regs == changed);
            regs[t->hdmi.base + kPacketConfig] |= kAudioSlotMask;
            const auto rearmed = regs;
            assert(stop() && !trial.words && regs == rearmed);
        } else {
            assert(stop() && !trial.words);
            original_packet();
        }
        ++cases;

        {
            init();
            assert(start(rate.hz));
            const auto saved = regs[t->hdmi.base + kScheduler];
            regs[t->hdmi.base + kScheduler] = 0;
            assert(stop_transport() && !t->quiesced && t->packet_return.pending());
            regs[t->hdmi.base + kScheduler] = saved;
            regs[t->packet.base + kAudioSlotOffset] ^= 1;
            const auto changed = regs;
            trial = {};
            assert(!stop() && !start(rate.hz) && !trial.words && !trial.resets && regs == changed);
            invalidate_link(t->number);
            assert(stop() && regs == changed);
            ++cases;
        }

        init();
        trial.fail_dma = true;
        trial.busy_on_dma_error = 100;
        assert(!start(rate.hz) && t->packet_return.pending() && !t->owned);
        trial = {};
        assert(stop() && !trial.resets && trial.words == 9);
        original_packet();
        ++cases;

        init();
        assert(start(rate.hz));
        trial = {};
        trial.busy = 100;
        assert(!stop() && t->packet_return.pending());
        trial = {};
        assert(start(rate.hz) && trial.starts == 1 && trial.words == 18);
        assert(stop());
        original_packet();
        ++cases;

        // Refuse to overwrite any changed word, a rearmed slot, a disabled
        // packet bank, or the same receiver on a different clock.
        for (unsigned change = 0; change < 12; ++change) {
            init();
            assert(start(rate.hz));
            trial = {};
            trial.busy = 100;
            assert(!stop());
            if (change < 9) regs[t->packet.base + kAudioSlotOffset + 4*change] ^= 1;
            if (change == 9) regs[t->hdmi.base + kPacketConfig] |= kAudioSlotMask;
            if (change == 10) regs[t->hdmi.base + kPacketConfig] &= ~kPacketEnable;
            if (change == 11) regs[t->rm.base + kRmOffset] ^= 1;
            const auto snapshot = regs;
            trial = {};
            assert(!stop() && !start(rate.hz) && t->packet_return.pending());
            assert(!trial.words && !trial.resets && !trial.starts && regs == snapshot);
            invalidate_link(t->number);
            assert(stop() && !t->packet_return.pending() && regs == snapshot);
            ++cases;
        }
        init();
        assert(start(rate.hz));
        trial = {};
        trial.busy = 100;
        assert(stop_transport() && !t->owned && !t->dma_stuck && t->packet_return.pending());
        trial = {};
        assert(start(rate.hz) && stop_transport() && !t->packet_return.pending());
        original_packet();
        ++cases;

        init();
        assert(start(rate.hz));
        trial = {};
        trial.stuck = true;
        trial.busy = 100;
        assert(!stop_transport() && t->dma_stuck && t->packet_return.pending());
        trial = {};
        assert(!stop_transport() && !t->packet_return.pending() && !start(rate.hz));
        original_packet();
        ++cases;

        // A notification during any delayed data read cancels the retry.
        for (unsigned word = 1; word <= 9; ++word) {
            init();
            assert(start(rate.hz));
            trial = {};
            trial.busy = 100;
            assert(!stop());
            trial = {Event::saved_word, word, true};
            assert(stop() && trial.changed && !trial.stale && !trial.words);
            assert(!t->packet_return.pending());
            ++cases;
        }

        // The same EDID on a fresh connection is still a different owner.
        for (bool reconnect : {false, true}) {
            init();
            assert(start(rate.hz));
            trial = {};
            trial.busy = 100;
            assert(!stop() && t->packet_return.pending());
            invalidate_link(t->number);
            if (reconnect) reconnect_sink(port, t->edid, t->edid_length, "Test");
            const auto snapshot = regs;
            trial = {};
            trial.changed = true;
            assert(stop() && !t->packet_return.pending());
            assert(!trial.stale && !trial.words && !trial.polls && regs == snapshot);
            ++cases;
        }
        for (unsigned busy : {0, 99, 100, 101, 102}) {
            init();
            assert(start(rate.hz));
            trial = {};
            trial.busy = busy;
            assert(stop() == (busy < 100));
            assert(t->packet_return.pending() == (busy >= 100));
            assert(log_line[0] == log_line[1]);
            assert(trial.polls == (busy < 100 ? busy + 1 : 100));
            assert(trial.sleeps == (busy < 100 ? busy : 100));
            if (busy < 100) {
                assert(trial.words == 9);
                for (unsigned i = 0; i < 9; ++i)
                    assert(regs[t->packet.base + kAudioSlotOffset + 4*i] == 123 + i);
                assert(bool(regs[t->hdmi.base + kPacketConfig] & kAudioSlotMask) == armed);
            } else {
                assert(!trial.words);
                assert(log_line[0].find("restore timed out, status=0x00000014") != std::string::npos);
                trial = {};
                trial.busy = 200;
                assert(!stop() && !start(rate.hz));
                assert(!trial.words && !trial.starts && !trial.resets && trial.polls == 200);
                assert(t->packet_return.pending() && !t->owned);
                trial = {};
                assert(stop() && !t->packet_return.pending());
                assert(trial.words == 9 && !trial.resets && !trial.starts);
                for (unsigned i = 0; i < 9; ++i)
                    assert(regs[t->packet.base + kAudioSlotOffset + 4*i] == 123 + i);
                assert(bool(regs[t->hdmi.base + kPacketConfig] & kAudioSlotMask) == armed);
                assert(stop() && trial.words == 9);
                trial = {};
                assert(start(rate.hz) && stop());
            }
            ++cases;
        }
    }
    std::printf("PASS %u HDMI audio packet and timeout cases\n", cases);
}
