// SPDX-License-Identifier: MIT
#include "vma2_kpi.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>
#include "ioaudio.cpp"
#include "i2s_audio.cpp"
#include "i2s_rp1.cpp"
#include "rp1_dma.cpp"

// Runs the drivers for sound on the 40-pin header against a model of RP1's clocks, I2S block and DMA controller,
// written from the same register descriptions. GPIO20 and 21 are connected, so the input hears the output.
namespace pectin {
namespace {

using namespace ioaudio;
constexpr uint64_t kRp1 = 0x1f'0000'0000, kDmaWindow = 1ull << 36, kMs = 54000;
constexpr uint64_t kI2s = 0xa0000, kDmac = 0x188000, kClockBase = 0x180b4, kPllBase = 0x24000;
using i2s::kRingFrames;
using i2s::kBlockFrames;

uint64_t g_now = 1000 * kMs; // Ticks of 54 MHz

// Memory that devices see at other addresses than the CPU
struct Memory { void *cpu; uint64_t physical; size_t bytes; };
std::vector<Memory> g_memory;
void *from_bus(uint64_t bus, size_t bytes) {
    assert(bus & kDmaWindow);
    for (auto &m : g_memory)
        if (const uint64_t at = (bus & ~kDmaWindow) - m.physical; at < m.bytes && bytes <= m.bytes - at)
            return static_cast<uint8_t *>(m.cpu) + at;
    std::abort();
}

struct Model {
    std::map<uint64_t, uint32_t> registers;
    IOInterruptHandlerFn handler;
    bool routed, armed = true, masked, lock_fails, stuck, held; // held: the CPU doesn't take the interrupt.
    bool amplifier;
    uint64_t clock_since, amplifier_since;
    unsigned interrupts, pll_starts;
    double phase;
    // A channel that is told to stop first waits for the peripheral to finish the burst, as RP1's does.
    struct Channel { axi_dmac::Item *item; uint64_t moved, bytes; bool on, stopping; } channels[8];
    std::vector<int32_t> fifo_out, fifo_in, wire;

    uint32_t &reg(uint64_t offset) { return registers[offset]; }
    uint32_t &dma(unsigned n, uint32_t offset) { return reg(kDmac + 0x100 * (n + 1) + offset); }
    double bit_clock() {
        const uint32_t control = reg(kClockBase);
        if (!(control & 0x800)) return 0;
        assert((control >> 5 & 31) == 1 && reg(kPllBase) >> 31);
        const double core = 50e6 * (reg(kPllBase + 8) + reg(kPllBase + 12) / 16777216.0);
        assert(core >= 800e6 && core <= 2400e6);
        const uint32_t output = reg(kPllBase + 16);
        return core / (output >> 16 & 7) / (output >> 12 & 7) / reg(kClockBase + 4);
    }
    bool clocked() { return reg(kI2s + 0x0c) && reg(kI2s) && bit_clock() > 0; }

    void load(unsigned n, uint64_t address) {
        auto &c = channels[n];
        c.item = static_cast<axi_dmac::Item *>(from_bus(address, 64));
        if (!(c.item->control_hi >> 31)) { // It was used before.
            dma(n, 0x88) |= 1u << 13;
            c.on = false;
            return;
        }
        const uint32_t lo = c.item->control_lo;
        c.moved = 0;
        c.bytes = (c.item->count + 1) << (lo >> 8 & 7);
        dma(n, 0) = static_cast<uint32_t>(c.item->source);
        dma(n, 8) = static_cast<uint32_t>(c.item->destination);
    }
    // One 32-bit sample between the memory of a channel and a FIFO
    void move(unsigned n, bool out) {
        auto &c = channels[n];
        if (!c.on) return;
        const uint32_t request = dma(n, 0x20), flow = dma(n, 0x24), lo = c.item->control_lo, hi = c.item->control_hi;
        assert((request & 15) == 15 && flow == (out ? 1u : 2u) && (request >> (out ? 11 : 4) & 63) == (out ? 32u : 31u));
        assert((lo >> (out ? 11 : 8) & 7) == 2 && (lo >> (out ? 8 : 11) & 7) == 4); // 32 bits, and 128 for memory
        assert((lo >> (out ? 18 : 14) & 15) == 1 && (lo & 0x50) == (out ? 0x40u : 0x10u));
        assert((hi & 0x8040) == 0x8040 && (hi >> 7 & 255) == (n < 2 ? 7u : 3u) && (hi >> 16 & 255) == (n < 2 ? 7u : 3u));
        assert((out ? c.item->destination : c.item->source) == (out ? 0xc0'400a'01c8u + 0ull : 0xc0'400a'01c0u + 0ull));
        auto *memory = static_cast<int32_t *>(from_bus((out ? c.item->source : c.item->destination) + c.moved, 4));
        if (out) fifo_out.push_back(*memory);
        else {
            *memory = fifo_in.front();
            fifo_in.erase(fifo_in.begin());
        }
        c.moved += 4;
        dma(n, out ? 0 : 8) += 4;
        if (c.moved < c.bytes) return;
        c.item->control_hi &= ~(1u << 31);
        if (hi >> 26 & 1) dma(n, 0x88) |= 1;
        load(n, c.item->next);
    }
    void end_burst(unsigned n) {
        auto &c = channels[n];
        if (c.stopping && !stuck) c.on = c.stopping = false;
    }
    void serve() {
        if (!(reg(kDmac + 0x10) & 1)) return;
        const uint32_t requests = reg(kI2s + 0x200);
        for (unsigned n = 0; n < 8; ++n) {
            if (!channels[n].on) continue;
            const bool out = dma(n, 0x24) == 1;
            if (out && (requests & 0x20100) == 0x20100 && reg(kI2s + 0x2c))
                while (channels[n].on && fifo_out.size() <= reg(kI2s + 0x4c)) { for (int i = 0; i < 4; ++i) move(n, true); end_burst(n); }
            if (!out && (requests & 0x10001) == 0x10001)
                while (channels[n].on && fifo_in.size() > reg(kI2s + 0x48)) { for (int i = 0; i < 4; ++i) move(n, false); end_burst(n); }
        }
        interrupt();
    }
    uint32_t pending() {
        uint32_t bits = 0;
        for (unsigned n = 0; n < 8; ++n)
            if (dma(n, 0x88) & dma(n, 0x80) & dma(n, 0x90)) bits |= 1u << n;
        return bits;
    }
    void interrupt() {
        while (routed && armed && !masked && !held && (reg(kDmac + 0x10) & 2) && pending()) {
            armed = false;
            ++interrupts;
            handler(nullptr, nullptr, nullptr, 0);
        }
    }
    void frame() {
        serve();
        assert(reg(kI2s + 0x10) == 0x10 && reg(kI2s + 0x34) == 5 && reg(kI2s + 0x08) == 1);
        for (int side = 0; side < 2; ++side) {
            int32_t sample = 0;
            if (!fifo_out.empty()) { sample = fifo_out.front(); fifo_out.erase(fifo_out.begin()); }
            wire.push_back(sample);
            if (reg(kI2s + 4) && reg(kI2s + 0x28)) {
                assert(reg(kI2s + 0x30) == 5 && fifo_in.size() < 16);
                fifo_in.push_back(sample);
            }
        }
        serve();
    }
} rp1_model;

struct Timer { TimerAction action; OSObject *owner; uint64_t due; bool armed; } g_timer;
struct Stream { uint32_t direction; std::vector<uint32_t> rates; void *samples; };
struct Family {
    AudioDevice *device;
    AudioEngine *engine;
    std::vector<std::unique_ptr<Stream>> streams;
    std::vector<uint64_t> stamps;
    uint32_t hz, transport, pauses, lead, frames;
    unsigned started, stopped;
    ValueAction volume, mute;
} family;
std::map<const void *, const uint64_t *> g_tables;

template <class Result = IOReturn, class... Args> Result call(uint32_t slot, Args... args) {
    return reinterpret_cast<Result (*)(AudioEngine *, Args...) noexcept>(g_tables.at(family.engine)[slot])(family.engine, args...);
}

void run_ms(double ms) {
    const uint64_t end = g_now + static_cast<uint64_t>(ms * kMs);
    while (g_now < end) {
        g_now += 54; // 1 us
        if (rp1_model.clocked()) {
            rp1_model.phase += rp1_model.bit_clock() / 64 / 1e6;
            for (; rp1_model.phase >= 1; rp1_model.phase -= 1) rp1_model.frame();
        }
        if (g_timer.armed && g_timer.due <= g_now && !kpi_IOSimpleLockAlloc()->held) {
            g_timer.armed = false;
            g_timer.action(g_timer.owner, reinterpret_cast<IOTimerEventSource *>(&g_timer));
        }
    }
}

i2s::Card g_card;

} // namespace

// The hardware
uint32_t model_read(uint64_t address) {
    const uint64_t at = address - kRp1;
    if (at == kDmac + 0x30) return rp1_model.pending();
    if (at == kDmac + 0x18) {
        uint32_t on = 0;
        for (unsigned n = 0; n < 8; ++n) on |= rp1_model.channels[n].on << n;
        return on;
    }
    return rp1_model.reg(at);
}
void model_write(uint64_t address, uint32_t value) {
    const uint64_t at = address - kRp1;
    auto &m = rp1_model;
    if (at == kDmac + 0x18) {
        for (unsigned n = 0; n < 8; ++n) {
            if (!(value & 0x100u << n)) continue;
            const bool on = value & 1u << n;
            if (!on) { m.channels[n].stopping = m.channels[n].on; continue; }
            assert(!m.channels[n].on);
            m.channels[n].on = true;
            m.load(n, m.dma(n, 0x28) | uint64_t{m.dma(n, 0x2c)} << 32);
        }
        return;
    }
    if (at == kDmac + 0x58) {
        for (auto &c : m.channels) c = {};
        return; // The reset is over at once.
    }
    if (at > kDmac + 0x100 && at < kDmac + 0x900 && (at & 0xff) == 0x98) {
        m.reg(at - 0x10) &= ~value;
        return;
    }
    if (at == kPllBase + 4) {
        assert(value == 0x3f || value == 0);
        m.reg(kPllBase) = (m.reg(kPllBase) & ~(1u << 31)) | (value || m.lock_fails ? 0 : 1u << 31);
        m.pll_starts += !value;
        return;
    }
    // The multiple changes only while the PLL is off, and the frame and the FIFOs only while nothing runs.
    if (at == kPllBase + 8 || at == kPllBase + 12) assert(!(m.reg(kPllBase) >> 31));
    if (at == kClockBase + 4) assert(!(m.reg(kClockBase) & 0x800) && value && value < 256);
    if (at == kI2s + 0x10) assert(!m.reg(kI2s + 0x0c));
    if (at == kI2s + 0x18) { assert(!m.reg(kI2s + 8)); m.fifo_out.clear(); return; }
    if (at == kI2s + 0x14) { assert(!m.reg(kI2s + 4)); m.fifo_in.clear(); return; }
    if (at == kI2s + 0x0c && value != m.reg(at)) {
        m.clock_since = g_now;
        // What is left in the FIFOs must not get into the next start.
        if (!value) for (auto *fifo : {&m.fifo_out, &m.fifo_in}) fifo->insert(fifo->end(), 2, 0x5555'5500);
    }
    m.reg(at) = value;
}

namespace rp1 {
uint64_t base() noexcept { return kRp1; }
unsigned g_prioritized;
void prioritize() noexcept { ++g_prioritized; }
namespace msi {
bool prepare(uint64_t base) { return base == kRp1; }
bool route(unsigned line, unsigned vector, Trigger trigger, unsigned) {
    assert(line == 40 && vector == 16 && trigger == Trigger::level && rp1_model.handler);
    return rp1_model.routed = true;
}
void acknowledge(unsigned line) { assert(line == 40); rp1_model.armed = true; }
}
}
namespace header {
i2s::Card sound_card() noexcept { return g_card; }
void switch_amplifier(bool on) noexcept {
    assert(!on || rp1_model.clocked());
    if (!on && rp1_model.amplifier) assert(rp1_model.clocked()); // It goes off before the clock does.
    if (on != rp1_model.amplifier) rp1_model.amplifier_since = g_now;
    rp1_model.amplifier = on;
}
}

// The kernel and IOAudioFamily
uint64_t now_usec() noexcept { return g_now / 54; }
void install_vptr(void *object, const uint64_t *table) noexcept { g_tables[object] = table; }
extern "C" {
void kpi_IODelay(unsigned us) { run_ms(us / 1000.0); }
void kpi_IOSleep(unsigned ms) { run_ms(ms); }
uint64_t kpi_mach_absolute_time() { return g_now; }
bool kpi_ml_set_interrupts_enabled(bool on) {
    const bool before = !rp1_model.masked;
    rp1_model.masked = !on;
    if (on) rp1_model.interrupt();
    return before;
}
IOReturn kpi_IOService_registerInterrupt(IOService *, int vector, OSObject *, IOInterruptHandlerFn handler, void *) {
    assert(vector == 16);
    rp1_model.handler = handler;
    return kIOReturnSuccess;
}
IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_withOptions(uint32_t, size_t bytes, size_t alignment) {
    static uint64_t next = 0x2'fff0'0000; // The rings cross a 4 GB boundary.
    void *memory = std::aligned_alloc(alignment, (bytes + alignment - 1) & ~(alignment - 1));
    g_memory.push_back({memory, next, bytes});
    next += 0x20000;
    return static_cast<IOBufferMemoryDescriptor *>(memory);
}
uint64_t kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(IOMemoryDescriptor *memory, uint64_t, uint64_t *length, uint32_t) {
    for (auto &m : g_memory)
        if (m.cpu == memory) {
            *length = m.bytes;
            return m.physical;
        }
    std::abort();
}
void kpi_OSObject_release(const OSObject *) {}
bool kpi_IOService_attach(IOService *, IOService *) { return true; }
void kpi_IOService_detach(IOService *, IOService *) {}
void kpi_IOService_registerService(IOService *, uint32_t) {}
void kpi_IORegistryEntry_setLocation(void *, const char *, const void *) {}
extern const OSMetaClass kpi_gMetaClass_IOAudioDevice{}, kpi_gMetaClass_IOAudioEngine{}, kpi_gMetaClass_IOAudioStream{};
extern const uint64_t kpi_vtable_IOAudioDevice[1]{}, kpi_vtable_IOAudioEngine[1]{};
uint32_t kpi_OSMetaClass_getClassSize(const OSMetaClass *meta) {
    return meta == &kpi_gMetaClass_IOAudioDevice ? kDeviceSize : meta == &kpi_gMetaClass_IOAudioEngine ? kEngineSize : kStreamSize;
}
void kpi_IOAudioDevice_ctor(AudioDevice *, const OSMetaClass *) {}
void kpi_IOAudioDevice_dtor(AudioDevice *) {}
bool kpi_IOAudioDevice_init(AudioDevice *, OSDictionary *) { return true; }
bool kpi_IOAudioDevice_start(AudioDevice *device, IOService *provider) {
    family.device = device;
    return reinterpret_cast<bool (*)(AudioDevice *, IOService *)>(g_tables.at(device)[kpi::kSlotAudioDeviceInitHardware])(device, provider);
}
bool kpi_IOAudioDevice_initHardware(AudioDevice *, IOService *) { return true; }
void kpi_IOAudioDevice_setDeviceName(AudioDevice *, const char *) {}
void kpi_IOAudioDevice_setManufacturerName(AudioDevice *, const char *) {}
void kpi_IOAudioDevice_setDeviceModelName(AudioDevice *, const char *) {}
void kpi_IOAudioDevice_setDeviceTransportType(AudioDevice *, uint32_t type) { family.transport = type; }
IOReturn kpi_IOAudioDevice_activateAudioEngine(AudioDevice *, AudioEngine *engine) {
    family.engine = engine;
    return call<bool>(kpi::kSlotAudioEngineInitHardware, static_cast<IOService *>(nullptr)) ? kIOReturnSuccess : kIOReturnError;
}
IOTimerEventSource *kpi_IOTimerEventSource_create(uint32_t, OSObject *owner, TimerAction action) {
    g_timer = {action, owner, 0, false};
    return reinterpret_cast<IOTimerEventSource *>(&g_timer);
}
IOReturn kpi_IOTimerEventSource_setTimeoutMS(IOTimerEventSource *, uint32_t ms) {
    g_timer.due = g_now + ms * kMs;
    g_timer.armed = true;
    return kIOReturnSuccess;
}
void kpi_IOTimerEventSource_cancelTimeout(IOTimerEventSource *) { g_timer.armed = false; }
IOReturn kpi_IOWorkLoop_addEventSource(IOWorkLoop *, IOEventSource *) { return kIOReturnSuccess; }
IOReturn kpi_IOWorkLoop_removeEventSource(IOWorkLoop *, IOEventSource *) { return kIOReturnSuccess; }
void kpi_IOAudioEngine_ctor(AudioEngine *, const OSMetaClass *) {}
void kpi_IOAudioEngine_dtor(AudioEngine *) {}
void kpi_IOAudioEngine_free(AudioEngine *) {}
bool kpi_IOAudioEngine_init(AudioEngine *, OSDictionary *) { return true; }
bool kpi_IOAudioEngine_initHardware(AudioEngine *, IOService *) { return true; }
IOWorkLoop *kpi_IOAudioEngine_getWorkLoop(const AudioEngine *) { return reinterpret_cast<IOWorkLoop *>(mock_vtable); }
IOReturn kpi_IOAudioEngine_pauseAudioEngine(AudioEngine *) {
    ++family.pauses;
    return call(kpi::kSlotAudioStopEngine);
}
IOReturn kpi_IOAudioEngine_resumeAudioEngine(AudioEngine *) { return call(kpi::kSlotAudioStartEngine); }
void kpi_IOAudioEngine_setSampleRate(AudioEngine *, const SampleRate *rate) { family.hz = rate->whole; }
IOReturn kpi_IOAudioEngine_addAudioStream(AudioEngine *, AudioStream *) { return kIOReturnSuccess; }
void kpi_IOAudioEngine_setDescription(AudioEngine *, const char *) {}
void kpi_IOAudioEngine_setSampleOffset(AudioEngine *, uint32_t frames) { family.lead = frames; }
void kpi_IOAudioEngine_setNumSampleFramesPerBuffer(AudioEngine *, uint32_t frames) { family.frames = frames; }
void kpi_IOAudioEngine_takeTimeStamp(AudioEngine *, bool wrapped, uint64_t *time) {
    if (!wrapped) family.stamps.clear();
    family.stamps.push_back(*time);
}
AudioStream *kpi_IOAudioStream_alloc(const OSMetaClass *) {
    family.streams.push_back(std::make_unique<Stream>());
    return reinterpret_cast<AudioStream *>(family.streams.back().get());
}
bool kpi_IOAudioStream_initWithAudioEngine(AudioStream *stream, AudioEngine *, uint32_t direction, uint32_t, const char *, OSDictionary *) {
    reinterpret_cast<Stream *>(stream)->direction = direction;
    return true;
}
void kpi_IOAudioStream_setSampleBuffer(AudioStream *stream, void *samples, uint32_t bytes) {
    assert(samples && bytes == kRingFrames * 8);
    reinterpret_cast<Stream *>(stream)->samples = samples;
}
void kpi_IOAudioStream_addAvailableFormat(AudioStream *stream, const AudioFormat *format, const SampleRate *low,
                                          const SampleRate *high, const AudioIoFunction *, uint32_t) {
    assert(format->channels == 2 && format->depth == 24 && format->width == 32 && format->alignment == 1 && low->whole == high->whole);
    reinterpret_cast<Stream *>(stream)->rates.push_back(low->whole);
}
IOReturn kpi_IOAudioStream_setFormat(AudioStream *, const AudioFormat *, bool) { return kIOReturnSuccess; }
AudioControl *kpi_IOAudioLevelControl_createVolumeControl(int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, const char *, uint32_t, uint32_t) {
    return reinterpret_cast<AudioControl *>(&family.volume);
}
AudioControl *kpi_IOAudioToggleControl_createMuteControl(bool, uint32_t, const char *, uint32_t, uint32_t) {
    return reinterpret_cast<AudioControl *>(&family.mute);
}
void kpi_IOAudioControl_setValueChangeHandler(AudioControl *control, ValueAction action, OSObject *) {
    *reinterpret_cast<ValueAction *>(control) = action;
}
IOReturn kpi_IOAudioEngine_addDefaultAudioControl(AudioEngine *, AudioControl *) { return kIOReturnSuccess; }
}

namespace {

constexpr AudioFormat kFormat = i2s_audio::kFormat;
AudioStream *stream(uint32_t direction) {
    for (auto &s : family.streams) if (s->direction == direction) return reinterpret_cast<AudioStream *>(s.get());
    return nullptr;
}
float sample_at(uint64_t frame, int side) { // Different for each frame of eight rings, and exact in 24 bits
    return static_cast<float>(static_cast<int32_t>((frame * 2 + side + 1) * 2654435761u) >> 8) / 8388608.0f;
}

// CoreAudio: keeps ahead of the output, and reads behind the input.
struct App {
    std::vector<float> mix = std::vector<float>(kRingFrames * 2);
    uint64_t written = 0, read = 0, offset = 0;
    std::vector<float> heard;

    void write(uint64_t until) {
        while (written < until) {
            const uint32_t first = written % kRingFrames;
            const auto count = static_cast<uint32_t>(std::min<uint64_t>(until - written, kRingFrames - first));
            for (uint32_t i = 0; i < count; ++i)
                for (int side = 0; side < 2; ++side) mix[(first + i) * 2 + side] = sample_at(written + i, side);
            assert(!call(kpi::kSlotAudioClip, static_cast<const void *>(mix.data()),
                         static_cast<Stream *>(static_cast<void *>(stream(0)))->samples, first, count, &kFormat, stream(0)));
            written += count;
        }
    }
    void listen(uint64_t until) {
        while (read < until) {
            const uint32_t first = read % kRingFrames;
            const auto count = static_cast<uint32_t>(std::min<uint64_t>(until - read, kRingFrames - first));
            std::vector<float> part(count * 2);
            assert(!call(kpi::kSlotAudioConvertInput, static_cast<const void *>(reinterpret_cast<Stream *>(stream(1))->samples),
                         static_cast<void *>(part.data()), first, count, &kFormat, stream(1)));
            heard.insert(heard.end(), part.begin(), part.end());
            read += count;
        }
    }
    void run(double ms) {
        for (double done = 0; done < ms; done += 2) {
            run_ms(2);
            const uint64_t wraps = family.stamps.size() - 1;
            const uint64_t at = wraps * kRingFrames + call<uint32_t>(kpi::kSlotAudioCurrentFrame);
            write(at + family.lead + family.hz / 200);
            if (stream(1) && at > family.lead) listen(at - family.lead);
        }
    }
};

void check_wire(size_t least) {
    const auto &wire = rp1_model.wire;
    // Before the first write the ring is silent.
    size_t start = 0;
    while (start < wire.size() && !wire[start]) ++start;
    assert(wire.size() - start > least * 2);
    // The first samples come late, as in every app. From there on none is missing or repeated.
    uint64_t frame = start / 2;
    for (size_t i = frame * 2; i < wire.size(); ++i) {
        const int32_t expected = static_cast<int32_t>(sample_at(i / 2, i % 2) * 8388608.0f) * 256;
        if (wire[i] != expected) std::printf("frame %zu: %d instead of %d\n", i / 2, wire[i], expected);
        assert(wire[i] == expected);
    }
}

void set_rate(uint32_t hz, IOReturn expected = kIOReturnSuccess) {
    const SampleRate rate{hz, 0};
    assert(call(kpi::kSlotAudioFormat, stream(0), &kFormat, &rate) == expected);
    if (expected == kIOReturnSuccess) family.hz = hz;
}
void start() {
    rp1_model.wire.clear();
    assert(call(kpi::kSlotAudioStartEngine) == kIOReturnSuccess);
}
void stop() {
    assert(call(kpi::kSlotAudioStopEngine) == kIOReturnSuccess);
    assert(!rp1_model.clocked() && !model_read(kRp1 + kDmac + 0x18) && !(rp1_model.reg(kClockBase) & 0x800) && !rp1_model.amplifier);
    const unsigned interrupts = rp1_model.interrupts;
    const size_t stamps = family.stamps.size();
    run_ms(200);
    assert(rp1_model.interrupts == interrupts && family.stamps.size() == stamps);
}

// The time between two stamps is the length of the ring, within the block of 16 frames that DMA fetches.
void check_stamps(size_t least) {
    assert(family.stamps.size() > least);
    for (size_t i = 2; i < family.stamps.size(); ++i) {
        const double frames = static_cast<double>(family.stamps[i] - family.stamps[i - 1]) / 54e6 * family.hz;
        assert(std::fabs(frames - kRingFrames) < 16);
    }
}

void plays_and_records() {
    for (const uint32_t hz : reinterpret_cast<Stream *>(stream(0))->rates) {
        set_rate(hz);
        start();
        assert(std::fabs(rp1_model.bit_clock() / 64 / hz - 1) < 1e-9);
        assert(rp1_model.amplifier && rp1_model.amplifier_since - rp1_model.clock_since >= 5 * kMs);
        App app;
        app.run(kRingFrames * 1000.0 / hz * 5);
        check_wire(kRingFrames * 4);
        check_stamps(4);
        if (stream(1)) {
            // What was played arrives unchanged, a few frames later.
            size_t late = 0;
            const auto &heard = app.heard;
            const uint64_t from = kRingFrames;
            while (late < 64 && heard[(from + late) * 2] != sample_at(from, 0)) ++late;
            static size_t before = late;
            assert(late < 64 && late == before && heard.size() > kRingFrames * 6);
            for (size_t i = (from + late) * 2; i < heard.size(); ++i) assert(heard[i] == sample_at(i / 2 - late, i % 2));
        }
        const SampleRate other{hz == 48000 ? 44100u : 48000u, 0};
        if (reinterpret_cast<Stream *>(stream(0))->rates.size() > 1)
            assert(call(kpi::kSlotAudioFormat, stream(0), &kFormat, &other) == kIOReturnBusy);
        stop();
    }
    set_rate(48000);
}

void survives_late_interrupts() {
    start();
    App app;
    app.run(400);
    // Longer than a few blocks, across the end of the ring
    const size_t stamps = family.stamps.size();
    while (call<uint32_t>(kpi::kSlotAudioCurrentFrame) < kRingFrames - kBlockFrames) app.run(2);
    rp1_model.held = true;
    app.write(app.written + 4 * kBlockFrames);
    run_ms(3.0 * kBlockFrames * 1000 / 48000);
    rp1_model.held = false;
    app.run(600);
    assert(family.stamps.size() > stamps + 2 && family.pauses == 0);
    check_stamps(4);
    check_wire(kRingFrames * 4);
    stop();
}

void restarts_after_a_stall() {
    start();
    App app;
    app.run(100);
    rp1_model.held = true; // Until the controller has used every item
    run_ms(kRingFrames * 1000.0 / 48000 + 20);
    assert(family.pauses == 1 || g_timer.armed);
    rp1_model.held = false;
    run_ms(200);
    assert(family.pauses == 1 && rp1_model.clocked() && rp1_model.amplifier && family.stamps.size() == 2);
    rp1_model.wire.clear();
    App again;
    call(kpi::kSlotAudioStopEngine);
    start();
    again.run(400);
    check_wire(kRingFrames);
    stop();
    family.pauses = 0;
}

void reports_failures() {
    set_rate(96000);
    rp1_model.lock_fails = true;
    assert(call(kpi::kSlotAudioStartEngine) == kIOReturnSuccess); // The same multiple as before, already locked
    stop();
    set_rate(44100);
    assert(call(kpi::kSlotAudioStartEngine) == kIOReturnIOError && !rp1_model.clocked() && !rp1_model.amplifier);
    rp1_model.lock_fails = false;
    start();
    rp1_model.stuck = true;
    assert(call(kpi::kSlotAudioStopEngine) == kIOReturnIOError && !rp1_model.clocked());
    assert(call(kpi::kSlotAudioStartEngine) == kIOReturnIOError && !rp1_model.clocked());
    rp1_model.stuck = false;
    rp1_model.channels[7] = {};
    start();
    stop();
    set_rate(48000);
}

void changes_volume() {
    start();
    std::vector<float> mix(kRingFrames * 2, 0.5f);
    auto *ring = static_cast<int32_t *>(reinterpret_cast<Stream *>(stream(0))->samples);
    const auto clip = [&](uint32_t first, uint32_t count) {
        return call(kpi::kSlotAudioClip, static_cast<const void *>(mix.data()), static_cast<void *>(ring), first, count, &kFormat, stream(0));
    };
    assert(!clip(0, 512) && ring[1023] == 0x4000'0000);
    assert(!family.volume(reinterpret_cast<OSObject *>(family.engine), nullptr, 0, volume::kMaxLevel - 12)); // -6 dB
    assert(!clip(512, 512) && std::abs(ring[2047] / double(0x4000'0000) - 0.501187) < 1e-4);
    assert(!family.mute(reinterpret_cast<OSObject *>(family.engine), nullptr, 0, 1));
    assert(!clip(1024, 512) && ring[2048] && !ring[3071]);
    assert(clip(kRingFrames - 1, 2) == kIOReturnBadArgument);
    assert(!family.mute(reinterpret_cast<OSObject *>(family.engine), nullptr, 0, 0));
    assert(!family.volume(reinterpret_cast<OSObject *>(family.engine), nullptr, 0, volume::kMaxLevel));
    assert(!clip(0, 512));
    stop();
}

// Also across a 4 GB boundary, because the position has 32 bits. After the last block it can be the end of the ring.
void checks_ring_positions() {
    axi_dmac::Item items[4]{};
    const axi_dmac::Ring ring{items, 0x10'0000'0000, 0x10'ffff'f000, 4, 0x1000};
    assert(ring.offset(0xffff'f000) == 0 && ring.offset(0) == 0x1000 && ring.offset(0x2ffc) == 0x3ffc && ring.offset(0x3000) == 0);
    ring.renew(ring.offset(0x3000)); // Block 0 is active and block 3 was the last one.
    assert(!items[0].control_hi && items[1].control_hi && items[2].control_hi && !items[3].control_hi);
}

// Every channel has one owner, and the ones with long bursts go last.
void shares_channels(int used) {
    const auto handler = +[](void *, uint32_t, uint64_t) noexcept {};
    for (int n = 7 - used; n >= 0; --n) assert(rp1::dma::take(handler, nullptr) == n);
    assert(rp1::dma::take(handler, nullptr) == rp1::dma::kNoChannel);
    rp1::dma::give_back(3);
    assert(rp1::dma::take(handler, nullptr) == 3);
}

} // namespace
} // namespace pectin

int main(int argc, char **argv) {
    using namespace pectin;
    assert(argc == 2);
    const std::string card = argv[1];
    constexpr auto setting = i2s::clock_setting;
    static_assert(setting(48000) == i2s::ClockSetting{30, 12079596, 20} && setting(192000).divider == 5);
    static_assert(setting(44100) == i2s::ClockSetting{28, 3758096, 20} && setting(88200).divider == 10);
    static_assert(volume::to_float(0, 24) == 0 && volume::to_float(-8388608, 24) == 0xbf800000 &&
                  volume::to_float(4194304, 24) == 0x3f000000 && volume::to_float(-1, 24) == 0xb4000000);
    g_card = {i2s::Kind::none, true, false, 0};
    i2s_audio::register_device();
    assert(!family.device && !rp1_model.routed && !rp1::g_prioritized); // Without a card nothing is touched.
    std::vector<uint32_t> rates;
    if (card == "hifiberry-dac") { g_card.kind = i2s::Kind::hifiberry_dac; rates = {44100, 48000, 96000, 192000}; }
    else if (card == "i2s-dac") { g_card.kind = i2s::Kind::i2s_dac; rates = {44100, 48000, 88200, 96000, 176400, 192000}; }
    else if (card == "max98357a") { g_card.kind = i2s::Kind::max98357a; rates = {44100, 48000, 88200, 96000}; }
    else if (card == "voicehat") { g_card.kind = i2s::Kind::voicehat; rates = {48000}; }
    i2s_audio::register_device();
    assert(rp1::g_prioritized == 1);
    assert(family.engine && family.hz == 48000 && family.frames == kRingFrames && family.transport == 'othr');
    const bool records = card == "voicehat";
    assert(family.streams.size() == (records ? 2 : 1));
    for (auto &s : family.streams) assert(s->rates == rates);
    set_rate(32000, kIOReturnUnsupported);
    checks_ring_positions();
    plays_and_records();
    plays_and_records();
    changes_volume();
    survives_late_interrupts();
    restarts_after_a_stall();
    if (rates.size() > 1) reports_failures();
    shares_channels(records ? 2 : 1);
    std::printf("PASS sound on the 40-pin header: %s, %zu rates%s\n", card.c_str(), rates.size(), records ? ", recording" : "");
}
