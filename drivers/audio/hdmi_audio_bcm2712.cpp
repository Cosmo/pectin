#include "hdmi_audio_bcm2712.hpp"
#include "hdmi_audio_format.hpp"
#include "audio_wire.hpp"
#include "generation_sample.hpp"
#include "stream_transaction.hpp"
#include "mai_positions.hpp"
#include "core_positions.hpp"
#include "record_loan.hpp"
#include "dma4_channel.hpp"
#include "bounded_sample.hpp"
#include "bcm2712_resources.hpp"
#include "boot_device.hpp"
#include "hdmi_dma_route.hpp"
#include "platform.hpp"
#include "hdmi_access.hpp"
#include "uart_log.hpp"

namespace pectin::hdmi_audio {
namespace {

namespace banks = bcm2712_resources;

// MAI offsets and active-low gate bits are separate from DT clock selectors.
struct PortRegisters {
    uint64_t hdmi, phy, rate_manager, packets;
    uint32_t mai_offset, clock_gate;
};
constexpr PortRegisters audio_port(const banks::HdmiResources &bank, uint32_t mai_offset,
                                   uint32_t gate) noexcept {
    return {bank.hdmi.base, bank.phy.base, bank.rm.base, bank.packet.base, mai_offset, gate};
}
constexpr PortRegisters kPorts[] = {
    audio_port(banks::hdmi0, 0x10, 1u << 3),
    audio_port(banks::hdmi1, 0x30, 1u << 4),
};
constexpr uint64_t kHdAudio = banks::hd.base;
constexpr uint64_t kDvpClock = banks::dvp_controller.base;
constexpr uint32_t kDvpGateReg = 0x08;
constexpr uint32_t kMaiCtl = 0x00, kMaiThr = 0x04, kMaiFmt = 0x08, kMaiData = 0x0c, kMaiSmp = 0x10;
constexpr uint32_t kChannelMap = 0xa4, kMaiConfig = 0xa8, kAudioPacket = 0xc0;
constexpr uint32_t kPacketConfig = 0xc4, kPacketStatus = 0xcc, kCrp = 0xd0;
constexpr uint32_t kCts0 = 0xd4, kCts1 = 0xd8, kScheduler = 0xe8;
constexpr uint32_t kHorizontalA = 0xec, kHorizontalB = 0xf0; // Active width and front porch, sync and back porch.
constexpr uint32_t kColorDepth = 0x18c;
constexpr uint32_t kPhyRef = 0x1c, kPhyPost = 0x28, kPhyVco = 0x2c;
constexpr uint32_t kRmOffset = 0x18;
struct MaiImages {
    uint32_t enable, reset, c0_thresholds;
    bool valid;
};
constexpr auto kMai = [] {
    MaiImages images{};
    images.valid = mai::pack_thresholds(28, 28, 16, 16, images.c0_thresholds);
    images.enable = mai::enable;
    images.reset = mai::reset | mai::errorf | mai::errore | mai::flush | mai::dlate;
    return images;
}();
static_assert(kMai.valid);
constexpr uint32_t kMaiEnable = kMai.enable;

constexpr uint32_t mai_running(uint32_t channels) noexcept {
    uint32_t count{};
    (void)mai::pack_raw_channel(channels, count);
    return mai::whole_sample | mai::channel_alignment | count | mai::enable;
}

// One bit per channel, and one nibble that sends each sample to the slot with the same number.
constexpr uint32_t channel_mask(uint32_t channels) noexcept { return (1u << channels) - 1; }
constexpr uint32_t channel_map(uint32_t channels) noexcept { return 0x76543210u & (~0u >> (32 - 4 * channels)); }
constexpr uint32_t kMaiChannels = 0x0c000000;
constexpr uint32_t kPacketChannels = 0x21002000;
constexpr uint32_t kStartRecovery = 0x01000000u;
constexpr uint32_t kEndRecovery = 0x02000000u;

constexpr uint32_t recovery_request(const PcmRate &rate) noexcept {
    return kStartRecovery | rate.n;
}

static_assert((kStartRecovery & audio_wire::max_parameter) == 0);
static_assert([] {
    for (const auto &rate : kPcmRates) {
        if (!rate.n || rate.n > audio_wire::max_parameter) return false;
        constexpr uint32_t links[] = {25'000'000, 25'200'000, 148'500'000, 600'000'000};
        for (auto link : links) {
            uint32_t cts{};
            if (!hdmi_packets::nearest_cts(link, rate.hz, rate.n, cts) ||
                !audio_wire::valid_recovery(link, rate.hz, rate.n, cts,
                                            audio_wire::Rounding::nearest_cts)) return false;
        }
    }
    return true;
}());

using AudioLocation = pectin::packet::Slot<4, 4>;
constexpr uint32_t kPacketEnable = pectin::packet::configuration_only_bit;
constexpr uint32_t kAudioSlotMask = AudioLocation::mask;
constexpr uint32_t kAudioSlotOffset = AudioLocation::byte_offset;
static_assert(sizeof(AudioInfoFrame) == pectin::packet::group_bytes);

constexpr uint32_t kDmaCs = dma4_channel::cs_offset, kDmaCb = dma4_channel::cb_offset;
constexpr uint32_t kDmaDebug = dma4_channel::debug_offset, kDmaTi = dma4_channel::ti_offset;
constexpr uint32_t kDmaSrc = dma4_channel::src_offset, kDmaSrcInfo = dma4_channel::srci_offset;
constexpr uint32_t kDmaLen = dma4_channel::len_offset, kDmaNext = dma4_channel::next_cb_offset;
constexpr uint32_t kDmaActive = dma4_channel::active_mask, kDmaError = dma4_channel::error_mask;
constexpr uint32_t kDmaOutstanding = dma4_channel::outstanding_transactions_mask;
constexpr uint32_t kDmaReset = 1u << 23;
constexpr uint32_t kDmaProtection = 3u << 8;
constexpr uint32_t kDmaRequestCsFlags = dma4_channel::persistent_policy(~0u);

constexpr uint32_t kSinkReady = 1u;
constexpr uint32_t kSinkInvalidated = 2u;
constexpr uint32_t kSinkFlags = kSinkReady | kSinkInvalidated;
constexpr uint32_t kSinkGenerationStep = 4u;

MmioRegion g_clock;
uint32_t g_hvs_version;
IOLock *g_sink_lock; // Each display reports its own monitor, from its own thread.
uint32_t g_connections;
void (*g_sink_cb)(void *) noexcept;
void *g_sink_ctx;

} // namespace

// Each port has its own monitor, sound unit, DMA channel and ring, so both can play at once.
struct Port {
    uint32_t number;

    // The monitor
    uint32_t sink_state{};
    uint32_t connection{}; // 0 without a monitor that takes sound
    uint8_t edid[512]{};
    size_t edid_length{};
    char name[32]{};
    LpcmRates rates{};

    // The hardware
    MmioRegion hdmi{}, mai{}, packet{}, phy{}, rm{}, dma{};
    // Pinned for the boot. In particular, a failed DMA reset can never release an active ring.
    platform::UncachedDmaRegion buffer{};
    uint32_t dma_config{}, dma_request{};
    const char *controller_compatible{};
    void (*wrap_cb)(void *, uint64_t) noexcept = nullptr;
    void *wrap_ctx{};
    bool irq_enabled{};

    // The stream
    uint8_t iec_rate{}, word_length{}, channels{};
    uint32_t running_rm{}, running_vco{}, running_sink_state{};
    restoration::RecordLoan<pectin::packet::words_per_group> packet_return{};
    bool quiesced{}, enable_only{}, armed{};
    bool owned{}, ungated{}, dma_stuck{};
    // The sound unit (MAI) still runs for a stream of ours. It stays on if the link goes first, and the
    // setup of the next stream resets it.
    bool mai_ours{};
};

namespace {

constinit Port g_ports[kPortCount]{{.number = 0}, {.number = 1}};
static_assert(sizeof(kPorts) / sizeof(kPorts[0]) == kPortCount);

bool sink_ready(uint32_t state) noexcept { return (state & kSinkFlags) == kSinkReady; }

struct Current {
    const Port &p;
    bool operator()(uint32_t state) const noexcept { return __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE) == state; }
};

bool same_stream_link(const Port &p) noexcept { return Current{p}(p.running_sink_state); }

// Defer MMIO until the sink generation matches.
struct Sample {
    const MmioRegion &region;
    uint32_t offset;
    uint32_t operator()() const noexcept { return region.rd32(offset); }
};

// The display driver finds monitors over DDC. The hot-plug bit can stay low with a picture on
// screen, so it does not count here either.
bool active_link(const Port &p, uint32_t state) noexcept {
    using generation_sample::observation;
    return sink_ready(state) && generation_sample::observe(state, Current{p},
        observation{Sample{p.hdmi, kScheduler}, [](uint32_t word) noexcept {
            return (word & pectin::scheduler::mode_active) != 0;
        }});
}

bool idle_dma(const Port &p, bool report_busy = false) noexcept {
    const auto cb = p.dma.rd32(kDmaCb);
    if (cb != 0 && !report_busy) return false;
    const auto cs = p.dma.rd32(kDmaCs);
    if (cb == 0 && (cs & (kDmaActive | kDmaOutstanding | kDmaError)) == 0) return true;
    if (report_busy) {
        const auto debug = p.dma.rd32(kDmaDebug);
        vlog("[pectin:audio] start rejected: DMA%u busy or faulted, CS=0x%08x CB=0x%08x DEBUG=0x%08x\n",
             hdmi_dma::channels[p.number], cs, cb, debug);
    }
    return false;
}

// A changed sink cancels only work for that stream. DMA shutdown
// must observe the full drain/reset waits even after a disconnect.
enum class WaitScope { stream, shutdown };
using bounded_sample::outcome;
using bounded_sample::sampling_result;

sampling_result wait_bits(const Port &p, WaitScope scope, const MmioRegion &reg, uint32_t offset,
                          uint32_t mask, uint32_t expected, unsigned delay_us) noexcept {
    const auto current = [&p, scope] { return scope == WaitScope::shutdown || same_stream_link(p); };
    auto result = bounded_sample::run_while(100, bounded_sample::pause_policy::after_each_mismatch,
        [&] { return reg.rd32(offset); },
        [=](uint32_t value) { return (value & mask) == expected; },
        [=] {
            if (delay_us >= 1000) kpi_IOSleep(delay_us / 1000);
            else kpi_IODelay(delay_us);
        }, current);
    // The final timeout delay can itself span a notification.
    if (!current()) result.status = outcome::cancelled;
    return result;
}

bool enable_audio_clock(Port &p) noexcept {
    const uint32_t gate = g_clock.rd32(kDvpGateReg);
    if (!same_stream_link(p)) return false;
    const uint32_t mask = kPorts[p.number].clock_gate;
    p.ungated = (gate & mask) != 0; // Active low
    if (p.ungated) g_clock.wr32(kDvpGateReg, gate & ~mask);
    if (same_stream_link(p)) return true;
    p.ungated = false;
    return false;
}

void restore_audio_clock(Port &p) noexcept {
    if (p.ungated && active_link(p, p.running_sink_state)) {
        const auto gate = g_clock.rd32(kDvpGateReg);
        if (same_stream_link(p)) g_clock.wr32(kDvpGateReg, gate | kPorts[p.number].clock_gate);
    }
    p.ungated = false;
}

// All mutating paths hold the same lock as the mode setter. Notifications
// may still invalidate the generation between any two observations.
bool packet_link(const Port &p) noexcept {
    return active_link(p, p.running_sink_state) && link_clock_unchanged(p);
}

bool slot_config(const Port &p, bool enabled, uint32_t &config) noexcept {
    if (!same_stream_link(p)) return false;
    config = p.hdmi.rd32(kPacketConfig);
    return same_stream_link(p) && (config & kPacketEnable) &&
           bool(config & kAudioSlotMask) == enabled;
}

bool change_slot(Port &p, bool before, bool after) noexcept {
    uint32_t config;
    if (!packet_link(p) || !slot_config(p, before, config)) return false;
    p.hdmi.wr32(kPacketConfig, after ? AudioLocation::enable(config) : AudioLocation::disable(config));
    return slot_config(p, after, config);
}

// Read the complete opaque record, including unused bytes. A control bit
// alone cannot distinguish an audio packet from the prior owner's data.
bool read_packet(Port &p, bool enabled, AudioInfoFrame &info) noexcept {
    uint32_t config;
    if (!packet_link(p) || !slot_config(p, enabled, config)) return false;
    for (unsigned i = 0; i < pectin::packet::words_per_group; ++i) {
        if (!same_stream_link(p)) return false;
        info.words[i] = p.packet.rd32(kAudioSlotOffset + i * sizeof(uint32_t));
    }
    return slot_config(p, enabled, config) && packet_link(p);
}

bool expected_packet(Port &p, AudioInfoFrame &info) noexcept {
    return read_packet(p, p.armed, info) &&
           p.packet_return.matches(p.running_sink_state, info.words, p.armed);
}

bool set_loan_enabled(Port &p, bool enabled) noexcept {
    if (!change_slot(p, p.armed, enabled)) return false;
    p.armed = enabled;
    return p.packet_return.report_enabled(p.running_sink_state, enabled);
}

bool take_audio_slot(Port &p) noexcept {
    if (!same_stream_link(p)) return false;
    const auto config = p.hdmi.rd32(kPacketConfig);
    const bool armed = (config & kAudioSlotMask) != 0;
    AudioInfoFrame before, parked;
    if (!(config & kPacketEnable) || !read_packet(p, armed, before) ||
        !change_slot(p, armed, false)) return false;
    const auto idle = wait_bits(p, WaitScope::stream, p.hdmi, kPacketStatus, kAudioSlotMask, 0, 1000);
    bool unchanged = read_packet(p, false, parked);
    for (unsigned i = 0; unchanged && i < pectin::packet::words_per_group; ++i)
        unchanged = before.words[i] == parked.words[i];
    if (!unchanged || idle.status != outcome::matched) {
        // Only undo the flag change if the packet is intact. Never rearm on retry.
        if (armed && !(unchanged && change_slot(p, false, true)) && same_stream_link(p)) {
            p.enable_only = p.packet_return.note_missing(p.running_sink_state);
        }
        return false;
    }
    return p.packet_return.capture(p.running_sink_state, parked.words, armed);
}

// Track only confirmed writes so a retry can detect a change of ownership.
bool write_packet(Port &p, const AudioInfoFrame &info) noexcept {
    AudioInfoFrame observed;
    if (p.armed || !expected_packet(p, observed)) return false;
    for (unsigned i = 0; i < pectin::packet::words_per_group; ++i) {
        uint32_t config;
        if (!slot_config(p, false, config)) return false;
        const auto offset = kAudioSlotOffset + i * sizeof(uint32_t);
        p.packet.wr32(offset, info.words[i]);
        if (!same_stream_link(p) || p.packet.rd32(offset) != info.words[i] ||
            !same_stream_link(p) || !p.packet_return.report_word(p.running_sink_state, i, info.words[i]))
            return false;
    }
    return expected_packet(p, observed);
}

namespace transaction = pectin::audio::stream_transaction;
constexpr uint32_t kMaiBytes = kMaiSmp + sizeof(uint32_t);
constexpr uint32_t kAudioCoreBytes = 0x200;
constexpr transaction::Endpoints stream_registers{
    .divider = {0, kMaiSmp}, .control = {0, kMaiCtl}, .format = {0, kMaiFmt},
    .thresholds = {0, kMaiThr}, .config = {1, kMaiConfig}, .mapping = {1, kChannelMap},
    .packet = {1, kAudioPacket}, .recovery = {1, kCrp}, .cts0 = {1, kCts0}, .cts1 = {1, kCts1},
};

bool restore_audio_info_frame(Port &p) noexcept {
    AudioInfoFrame original, observed;
    if (!p.packet_return.saved(p.running_sink_state, original.words)) return false;
    if (!p.quiesced) {
        // The slot can change owners without a generation change. Never disable a foreign packet.
        if (!p.owned || !expected_packet(p, observed) || !set_loan_enabled(p, false)) return false;
        const auto stopped = transaction::quiesce<kMaiBytes, kAudioCoreBytes, stream_registers>(
            p.mai, p.hdmi, [&p] { return same_stream_link(p); }, kMai.reset, kEndRecovery);
        // Retirement after the final store must not repeat the shutdown.
        if (stopped.step != 2) return false;
        p.mai_ours = false;
        p.quiesced = true;
    }
    if (!packet_link(p)) return false;
    // A retry may find the flag already restored. Do not disable it again.
    if (!p.armed) {
        uint32_t config;
        if (!slot_config(p, false, config)) return false;
        const auto idle = wait_bits(p, WaitScope::stream, p.hdmi, kPacketStatus, kAudioSlotMask, 0, 1000);
        if (idle.status == outcome::exhausted) {
            vlog("[pectin:audio] firmware audio InfoFrame restore timed out, status=0x%08x\n",
                 idle.sample);
            return false;
        }
        if (idle.status != outcome::matched || !write_packet(p, original)) return false;
        if (p.packet_return.original_enabled(p.running_sink_state) && !set_loan_enabled(p, true)) return false;
    }
    if (!expected_packet(p, observed) ||
        !p.packet_return.finish(p.running_sink_state, observed.words, p.armed)) return false;
    return true;
}

bool finish_packet_return(Port &p) noexcept {
    if (!p.packet_return.pending()) return true;
    if (p.enable_only) {
        uint32_t config;
        if (packet_link(p) && slot_config(p, true, config))
            (void)p.packet_return.finish_missing(p.running_sink_state, true);
    } else {
        (void)restore_audio_info_frame(p);
    }
    (void)p.packet_return.retire_if_changed(__atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE));
    if (p.packet_return.pending()) return false;
    restore_audio_clock(p);
    return true;
}

bool enable_audio_info_frame(Port &p, uint32_t channels) noexcept {
    const auto idle = wait_bits(p, WaitScope::stream, p.hdmi, kPacketStatus, kAudioSlotMask, 0, 1000);
    if (idle.status != outcome::matched || !write_packet(p, info_frame(channels)) ||
        !set_loan_enabled(p, true)) return false;
    const auto started = wait_bits(p, WaitScope::stream, p.hdmi, kPacketStatus, kAudioSlotMask, kAudioSlotMask, 1000);
    AudioInfoFrame observed;
    return started.status == outcome::matched && expected_packet(p, observed);
}

uint32_t mai_thresholds() noexcept {
    if (g_hvs_version == 0x54) return (0x10u << 23) | (0x10u << 15) | (0x1cu << 7) | 0x1cu;
    return kMai.c0_thresholds;
}

constexpr uint32_t resolve_dreq(uint32_t port, uint32_t hvs_version, uint32_t fdt_dreq) noexcept {
    // BCM2712 D0 silicon (HVS version 0x54) remaps HDMI0/HDMI1 MAI DREQs from
    // C0's 10/17 to 12/13. The bootloader normally supplies the D0 values with
    // overlays/bcm2712d0.dtbo. This covers a boot volume without that overlay.
    if (hvs_version == 0x54u) {
        if (port == 0u && fdt_dreq == 10u) return 12u;
        if (port == 1u && fdt_dreq == 17u) return 13u;
    }
    return fdt_dreq;
}

} // namespace

bool enabled() noexcept {
    int pi = 0, audio = 1;
    (void)kpi_PE_parse_boot_argn("pectin_hdmi_audio", &audio, sizeof(audio));
    return kpi_PE_parse_boot_argn("pectin_pi5", &pi, sizeof(pi)) && pi == 1 && audio != 0;
}

Port &hdmi_port(uint32_t number) noexcept { return g_ports[number]; }

void use_display(uint32_t hvs_version) noexcept {
    if (!enabled()) return;
    if (hvs_version != 0x53 && hvs_version != 0x54) {
        klog("[pectin:audio] HVS revision 0x%x unsupported\n", hvs_version);
        return;
    }
    if (!g_sink_lock && !(g_sink_lock = kpi_IOLockAlloc())) return;
    g_hvs_version = hvs_version;
}

namespace {
struct SinkGuard {
    SinkGuard() noexcept { kpi_IOLockLock(g_sink_lock); }
    ~SinkGuard() { kpi_IOLockUnlock(g_sink_lock); }
    SinkGuard(const SinkGuard &) = delete;
    SinkGuard &operator=(const SinkGuard &) = delete;
};
}

uint32_t connected_sink(const Port &p) noexcept { return __atomic_load_n(&p.connection, __ATOMIC_ACQUIRE); }

static void report_sink() noexcept {
    if (auto *cb = __atomic_load_n(&g_sink_cb, __ATOMIC_ACQUIRE)) cb(__atomic_load_n(&g_sink_ctx, __ATOMIC_RELAXED));
}

const char *sink_name(const Port &p) noexcept { return p.name[0] ? p.name : "HDMI"; }
const uint8_t *sink_identity(const Port &p) noexcept { return p.edid + 8; }
const char *controller_compatible(const Port &p) noexcept { return p.controller_compatible; }

void set_sink_callback(void (*cb)(void *) noexcept, void *ctx) noexcept {
    __atomic_store_n(&g_sink_ctx, ctx, __ATOMIC_RELAXED);
    __atomic_store_n(&g_sink_cb, cb, __ATOMIC_RELEASE);
}

static void invalidate_locked(Port &p) noexcept {
    const uint32_t previous = __atomic_fetch_or(&p.sink_state, kSinkInvalidated, __ATOMIC_RELEASE);
    if (sink_ready(previous)) vlog("[pectin:audio] HDMI%u link down\n", p.number);
}

static void remove_locked(Port &p) noexcept {
    invalidate_locked(p);
    if (__atomic_exchange_n(&p.connection, 0, __ATOMIC_ACQ_REL)) report_sink();
}

static void reconnect_locked(Port &p, const uint8_t *edid, size_t length, const char *monitor) noexcept {
    const uint32_t before = __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE);
    bool same = connected_sink(p) && length == p.edid_length;
    for (size_t i = 0; same && i < length; ++i) same = edid[i] == p.edid[i];
    if (same && sink_ready(before)) return;
    if (!same) {
        remove_locked(p);
        const LpcmRates rates = hdmi_packets::lpcm_rates(edid, length);
        if (rates == LpcmRates{}) {
            klog("[pectin:audio] the monitor on HDMI%u takes no PCM sound\n", p.number);
            return;
        }
        p.rates = rates;
        mem_copy(p.edid, edid, length);
        p.edid_length = length;
        size_t n = 0;
        for (; n + 1 < sizeof(p.name) && monitor[n]; ++n) p.name[n] = monitor[n];
        p.name[n] = 0;
    }
    const uint32_t previous = __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE);
    const uint32_t generation = (previous & ~kSinkFlags) + kSinkGenerationStep;
    __atomic_store_n(&p.sink_state, generation | kSinkReady, __ATOMIC_RELEASE);
    vlog("[pectin:audio] HDMI%u link up, %s monitor\n", p.number, same ? "same" : "new");
    if (!same) {
        if (!++g_connections) ++g_connections;
        __atomic_store_n(&p.connection, g_connections, __ATOMIC_RELEASE);
    }
    report_sink();
}

void invalidate_link(uint32_t port) noexcept {
    if (!g_hvs_version) return;
    SinkGuard guard;
    invalidate_locked(g_ports[port]);
}

void remove_sink(uint32_t port) noexcept {
    if (!g_hvs_version) return;
    SinkGuard guard;
    remove_locked(g_ports[port]);
}

void reconnect_sink(uint32_t port, const uint8_t *edid, size_t length, const char *monitor) noexcept {
    if (!g_hvs_version || port >= kPortCount) return; // No supported display hardware
    if (!edid || length == 0 || length > sizeof(Port::edid)) return remove_sink(port);
    SinkGuard guard;
    reconnect_locked(g_ports[port], edid, length, monitor);
}

bool link_ok(const Port &p) noexcept {
    using generation_sample::observation;
    const uint32_t state = __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE);
    return active_link(p, state) && generation_sample::observe(state, Current{p},
        observation{Sample{p.hdmi, kPacketConfig}, [](uint32_t word) noexcept { return (word & kPacketEnable) != 0; }});
}

bool link_clock_unchanged(const Port &p) noexcept {
    using generation_sample::observation;
    return generation_sample::observe(p.running_sink_state, Current{p},
        observation{Sample{p.rm, kRmOffset}, [&p](uint32_t word) noexcept { return word == p.running_rm; }},
        observation{Sample{p.phy, kPhyVco}, [&p](uint32_t word) noexcept { return word == p.running_vco; }});
}

#ifndef PECTIN_HDMI_AUDIO_HOST_TEST
static constexpr uint32_t kDmaInt = 1u << 2;

static int64_t dma_relay(uint32_t intid, bool enable) noexcept {
    register uint64_t x0 __asm__("x0") = 0x77770008ULL;
    register uint64_t x1 __asm__("x1") = intid;
    register uint64_t x2 __asm__("x2") = enable ? 1u : 0u;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2) : "memory");
    return static_cast<int64_t>(x0);
}

static void dma_irq_handler(OSObject *, void *port, IOService *, int) noexcept {
    const Port &p = *static_cast<const Port *>(port);
    const uint32_t cs = p.dma.rd32(kDmaCs);
    if ((cs & kDmaInt) != 0u) {
        p.dma.wr32(kDmaCs, (cs & ~kDmaError) | kDmaInt);
        const uint64_t ts = kpi_mach_absolute_time();
        if (auto *cb = __atomic_load_n(&p.wrap_cb, __ATOMIC_ACQUIRE)) {
            cb(__atomic_load_n(&p.wrap_ctx, __ATOMIC_RELAXED), ts);
        }
    }
}

static void setup_dma_irq(Port &p) noexcept {
    if (p.irq_enabled) return;
    IORegistryEntry *entry = kpi_IOBSDRegistryEntryForDeviceTree(hdmi_dma::nodes[p.number]);
    if (!entry) return;
    auto *nub = static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry, "IOService"));
    if (!nub) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(entry));
        return;
    }
    const uint32_t channel = hdmi_dma::channels[p.number], intid = hdmi_dma::interrupt(channel);
    if (kpi_IOService_registerInterrupt(nub, 0, reinterpret_cast<OSObject *>(nub), dma_irq_handler, &p) != kIOReturnSuccess) return;
    if (kpi_IOService_enableInterrupt(nub, 0) != kIOReturnSuccess || dma_relay(intid, true) != 0) {
        (void)kpi_IOService_unregisterInterrupt(nub, 0);
        return;
    }
    p.irq_enabled = true;
    klog("[pectin:audio] DMA%u wrap interrupt enabled (GIC INTID=%u)\n", channel, intid);
}
#else
static void setup_dma_irq(Port &) noexcept {}
#endif

void set_wrap_callback(Port &p, void (*cb)(void *, uint64_t) noexcept, void *ctx) noexcept {
    __atomic_store_n(&p.wrap_ctx, ctx, __ATOMIC_RELAXED);
    __atomic_store_n(&p.wrap_cb, cb, __ATOMIC_RELEASE);
}

bool irq_active(const Port &p) noexcept { return p.irq_enabled; }

static uint64_t ring_fifo(const Port &p) noexcept { return kHdAudio + kPorts[p.number].mai_offset + kMaiData; }

// Fill the ring with silence and point the descriptor behind it at the part that these channels use.
static bool describe_ring(Port &p) noexcept {
    DmaControlBlock block{};
    const uint64_t at = p.buffer.phys + kMaxDmaBytes;
    if (!dma_block(p.buffer.phys, at, ring_fifo(p), p.dma_request, dma_bytes(p.channels), block, p.irq_enabled))
        return false;
    mem_copy(reinterpret_cast<void *>(p.buffer.uncached_va + kMaxDmaBytes), &block, sizeof(block));
    constexpr int32_t silence[kMaxChannels]{};
    for (uint32_t i = 0; i < kRingFrames; ++i) write_frame(p, i, silence);
    write_barrier();
    return true;
}

bool prepare(Port &p) noexcept {
    if (!g_hvs_version) return false;
    uint32_t dma_request = 0;
    p.controller_compatible = bootdev::hdmi_audio_route(p.number, dma_request);
    if (!p.controller_compatible) {
        klog("[pectin:audio] HDMI%u DMA40 route unavailable in firmware device tree\n", p.number);
        return false;
    }
    const PortRegisters &at = kPorts[p.number];
    const auto dma = hdmi_dma::registers(p.number);
    if (!p.rm.valid() &&
        !(p.hdmi.map(at.hdmi, kAudioCoreBytes) && p.mai.map(kHdAudio + at.mai_offset, kMaiBytes) &&
          p.packet.map(at.packets, kAudioSlotOffset + sizeof(AudioInfoFrame)) &&
          p.phy.map(at.phy, kPhyVco + sizeof(uint32_t)) &&
          p.rm.map(at.rate_manager, kRmOffset + sizeof(uint32_t)))) return false;
    if ((!g_clock.valid() && !g_clock.map(kDvpClock, 0x0c)) ||
        (!p.dma.valid() && !p.dma.map(dma.address, static_cast<uint32_t>(dma.size))) ||
        !idle_dma(p) ||
        (!p.buffer.valid() && !p.buffer.alloc(kMaxDmaBytes + sizeof(DmaControlBlock), kHostPageSize))) return false;
    setup_dma_irq(p);
    const uint32_t fdt_dreq = dma_request & 31u;
    const uint32_t dreq = resolve_dreq(p.number, g_hvs_version, fdt_dreq);
    if (dreq != fdt_dreq) {
        klog("[pectin:audio] HDMI%u BCM2712 D0 silicon overriding C0 FDT DREQ %u -> %u\n",
             p.number, fdt_dreq, dreq);
    }
    p.dma_request = dreq;
    p.channels = kMaxChannels; // Checks the ring at its largest size.
    if (!describe_ring(p)) return false;
    p.dma_config = kDmaProtection | (dma_request & kDmaRequestCsFlags);
    klog("[pectin:audio] HDMI%u %s: DMA%u DREQ=%u FIFO=0x%llx\n",
         p.number, p.controller_compatible, hdmi_dma::channels[p.number], dreq, static_cast<unsigned long long>(ring_fifo(p)));
    return true;
}

static bool stop_locked(Port &p) noexcept;

namespace {
struct StreamStart {
    Port &p;
    const PcmRate &rate;
    const StreamFormat &format;
    uint32_t cts, tmds;
    bool configured = false;

    bool current() const noexcept { return same_stream_link(p); }
    bool link_matches() const noexcept {
        if (active_link(p, p.running_sink_state) && link_clock_unchanged(p)) return true;
        vlog("[pectin:audio] start rejected: HDMI%u link or clock changed before %s\n",
             p.number, configured ? "DMA" : "MAI setup");
        return false;
    }
    bool program() noexcept {
        const transaction::Words settings{
            .divider = rate.mai_divider, .reset = kMai.reset, .run = mai_running(format.channels),
            .format = rate.mai_format(), .thresholds = mai_thresholds(),
            .config = kMaiChannels | channel_mask(format.channels), .mapping = channel_map(format.channels),
            .packet = kPacketChannels | channel_mask(format.channels), .recovery_n = recovery_request(rate), .cts = cts,
        };
        p.mai_ours = true;
        const auto result = transaction::setup<kMaiBytes, kAudioCoreBytes, stream_registers>(
            p.mai, p.hdmi, [this] { return current(); }, settings);
        configured = result.status == operations::Status::complete;
        return configured;
    }
    bool verify_packet() const noexcept { return enable_audio_info_frame(p, format.channels); }
    bool publish() const noexcept {
        p.dma.wr32(kDmaCb, static_cast<uint32_t>((p.buffer.phys + kMaxDmaBytes) >> 5));
        return true;
    }
    bool enable() const noexcept {
        p.dma.wr32(kDmaCs, p.dma_config | kDmaActive);
        return true;
    }
    bool poll_active() const noexcept {
        const auto state = wait_bits(p, WaitScope::stream, p.dma, kDmaCs,
                                     kDmaError | kDmaActive, kDmaActive, 10);
        if (state.status == outcome::exhausted) {
            const auto cb = p.dma.rd32(kDmaCb);
            const auto debug = p.dma.rd32(kDmaDebug);
            vlog("[pectin:audio] start rejected: DMA%u did not start, CS=0x%08x CB=0x%08x DEBUG=0x%08x\n",
                 hdmi_dma::channels[p.number], state.sample, cb, debug);
        }
        return state.status == outcome::matched;
    }
    void report() const noexcept {
        vlog("[pectin:audio] HDMI%u DMA channel %u started, PCM=%u Hz %u ch %u bit TMDS=%u Hz\n",
             p.number, hdmi_dma::channels[p.number], rate.hz, format.channels, format.bits, tmds);
    }
    void cleanup() const noexcept { (void)stop_locked(p); }
};
} // namespace

bool offered_rates(const Port &p, LpcmRates &out) noexcept {
    hdmi_access::Guard lock;
    const uint32_t state = __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE);
    uint32_t mode[7];
    if (!lock || !active_link(p, state) ||
        !generation_sample::collect(state, Current{p}, mode,
            Sample{p.rm, kRmOffset}, Sample{p.phy, kPhyRef}, Sample{p.phy, kPhyPost}, Sample{p.phy, kPhyVco},
            Sample{p.hdmi, kHorizontalA}, Sample{p.hdmi, kHorizontalB}, Sample{p.hdmi, kColorDepth})) return false;
    const auto &[rm, ref, post, vco, line_a, line_b, depth] = mode;
    out = fitting_rates(p.rates, packets_per_second(tmds_clock(rm, vco, ref, post), line_a, line_b, depth));
    return true;
}

bool start(Port &p, const StreamFormat &format) noexcept {
    hdmi_access::Guard lock;
    if (!lock) return false;
    const uint32_t sink_state = __atomic_load_n(&p.sink_state, __ATOMIC_ACQUIRE);
    if (p.owned || p.dma_stuck || !p.buffer.valid()) {
        vlog("[pectin:audio] start rejected: owned=%u dma_stuck=%u ring=%u\n",
             p.owned ? 1u : 0u, p.dma_stuck ? 1u : 0u, p.buffer.valid() ? 1u : 0u);
        return false;
    }
    // Resolve the previous loan before replacing its generation or saved bytes.
    if (!finish_packet_return(p)) return false;
    p.enable_only = p.quiesced = p.armed = false;
    if (!sink_ready(sink_state)) {
        vlog("[pectin:audio] start rejected: HDMI%u sink state=0x%x\n", p.number, sink_state);
        return false;
    }
    uint32_t link[1];
    if (!generation_sample::collect(sink_state, Current{p}, link, Sample{p.hdmi, kScheduler})) return false;
    if ((link[0] & pectin::scheduler::mode_active) == 0) {
        vlog("[pectin:audio] start rejected: inactive HDMI%u link, SCHED=0x%08x\n", p.number, link[0]);
        return false;
    }

    uint32_t transmitter[8];
    if (!generation_sample::collect(sink_state, Current{p}, transmitter,
            Sample{p.hdmi, kPacketConfig}, Sample{p.rm, kRmOffset},
            Sample{p.phy, kPhyRef}, Sample{p.phy, kPhyPost}, Sample{p.phy, kPhyVco},
            Sample{p.hdmi, kHorizontalA}, Sample{p.hdmi, kHorizontalB}, Sample{p.hdmi, kColorDepth})) return false;
    const auto &[config, rm, ref, post, vco, line_a, line_b, depth] = transmitter;
    const uint32_t tmds = tmds_clock(rm, vco, ref, post);
    if (!idle_dma(p, /*report_busy=*/true)) return false;
    if ((config & kPacketEnable) == 0) {
        vlog("[pectin:audio] start rejected: HDMI%u packet RAM disabled\n", p.number);
        return false;
    }
    const PcmRate *rate = supported_format(p.rates, format);
    if (!rate || !fits_link(format.channels, format.hz, packets_per_second(tmds, line_a, line_b, depth))) {
        vlog("[pectin:audio] start rejected: PCM %u Hz %u ch %u bit unavailable\n",
             format.hz, format.channels, format.bits);
        return false;
    }
    uint32_t cts = 0;
    if (!hdmi_packets::nearest_cts(tmds, rate->hz, rate->n, cts)) {
        vlog("[pectin:audio] start rejected: invalid HDMI%u clock for audio\n", p.number);
        return false;
    }
    p.running_sink_state = sink_state;
    p.running_rm = rm;
    p.running_vco = vco;
    if (!active_link(p, p.running_sink_state) || !link_clock_unchanged(p)) {
        vlog("[pectin:audio] start rejected: HDMI%u link or clock changed during probe\n", p.number);
        return false;
    }
    if (!enable_audio_clock(p)) return false;
    const uint32_t mai = p.mai.rd32(kMaiCtl);
    if ((mai & kMaiEnable) != 0 && !p.mai_ours) {
        vlog("[pectin:audio] start rejected: HDMI%u MAI already enabled, CTL=0x%08x\n", p.number, mai);
        restore_audio_clock(p);
        return false;
    }
    if (!take_audio_slot(p)) {
        restore_audio_clock(p);
        return false;
    }
    p.owned = true;
    __atomic_store_n(&p.iec_rate, rate->iec_code, __ATOMIC_RELAXED);
    __atomic_store_n(&p.word_length, iec_word_length(format.bits), __ATOMIC_RELAXED);
    __atomic_store_n(&p.channels, format.channels, __ATOMIC_RELAXED);
    if (!describe_ring(p)) {
        (void)stop_locked(p);
        return false;
    }
    StreamStart stream{p, *rate, format, cts, tmds};
    return transaction::start(stream);
}

static bool stop_locked(Port &p) noexcept {
    if (!p.owned) return finish_packet_return(p) && !p.dma_stuck;
    if (p.dma.rd32(kDmaCb) != 0 || !idle_dma(p)) {
        p.dma.wr32(kDmaCs, p.dma_config);
        (void)wait_bits(p, WaitScope::shutdown, p.dma, kDmaCs, kDmaOutstanding, 0, 10);
        p.dma.wr32(kDmaCs, kDmaProtection);
        p.dma.wr32(kDmaDebug, p.dma.rd32(kDmaDebug) | kDmaReset);
        const bool cb_cleared =
            wait_bits(p, WaitScope::shutdown, p.dma, kDmaCb, ~0u, 0, 10).status == outcome::matched;
        p.dma_stuck = !cb_cleared || !idle_dma(p);
    }
    const bool returned = finish_packet_return(p);
    p.owned = false;
    if (p.dma_stuck) vlog("[pectin:audio] DMA stop failed, keeping ring pinned\n");
    return returned && !p.dma_stuck;
}

bool stop(Port &p) noexcept {
    hdmi_access::Guard lock;
    return lock && stop_locked(p);
}

bool stop_transport(Port &p) noexcept {
    hdmi_access::Guard lock;
    if (!lock) return false;
    if (stop_locked(p)) return true;
    // The timer is already cancelled. Let the engine leave its running state
    // when the transport is down, even if a packet still needs a retry.
    // Without a link nothing plays, and the packet cannot be reached.
    if (p.dma_stuck || p.owned || !p.packet_return.pending() ||
        (!p.enable_only && !p.quiesced && active_link(p, p.running_sink_state))) return false;
    vlog("[pectin:audio] transport stopped, packet return pending\n");
    return true;
}

bool dma_frame(const Port &p, uint32_t &frame) noexcept {
    if ((p.dma.rd32(kDmaCs) & (kDmaActive | kDmaError)) != kDmaActive) return false;
    const uint32_t source = p.dma.rd32(kDmaSrc);
    const uint32_t info = p.dma.rd32(kDmaSrcInfo);
    const uint64_t pos = dma4_channel::source_address(source, info);
    if (pos < p.buffer.phys || pos > p.buffer.phys + dma_bytes(p.channels)) return false;
    // An end-of-descriptor read before reload still belongs to the old loop.
    const uint64_t index = (pos - p.buffer.phys) / (p.channels * sizeof(uint32_t));
    frame = index == kRingFrames ? kRingFrames - 1 : static_cast<uint32_t>(index);
    return true;
}

void log_transport_state(const Port &p, bool hdmi_active) noexcept {
    const uint32_t cs = p.dma.rd32(kDmaCs);
    const uint32_t cb = p.dma.rd32(kDmaCb);
    const uint32_t debug = p.dma.rd32(kDmaDebug);
    const uint32_t ti = p.dma.rd32(kDmaTi);
    const uint32_t src = p.dma.rd32(kDmaSrc);
    const uint32_t srci = p.dma.rd32(kDmaSrcInfo);
    const uint32_t length = p.dma.rd32(kDmaLen);
    const uint32_t next = p.dma.rd32(kDmaNext);
    // DMA belongs to the channel. The MAI snapshot belongs to this stream only.
    uint32_t stream[5];
    const bool read_mai = hdmi_active && active_link(p, p.running_sink_state) &&
        generation_sample::collect(p.running_sink_state, Current{p}, stream,
            Sample{p.mai, kMaiCtl}, Sample{p.mai, kMaiThr}, Sample{p.mai, kMaiFmt},
            Sample{p.mai, kMaiSmp}, Sample{p.hdmi, kPacketStatus});
    vlog("[pectin:audio] DMA%u fault CS=%08x CB=%08x DEBUG=%08x TI=%08x SRC=%08x SRCI=%08x LEN=%08x NEXT=%08x\n",
         hdmi_dma::channels[p.number], cs, cb, debug, ti, src, srci, length, next);
    if (!read_mai || !same_stream_link(p)) return;
    const auto &[ctl, threshold, format, divider, packets] = stream;
    vlog("[pectin:audio] HDMI%u fault MAI_CTL=%08x THR=%08x FMT=%08x SMP=%08x PACKET_STATUS=%08x\n", p.number,
         ctl, threshold, format, divider, packets);
}

void write_frame(const Port &p, uint32_t frame, const int32_t *samples) noexcept {
    auto *ring = reinterpret_cast<volatile uint32_t *>(p.buffer.uncached_va);
    const uint8_t iec_rate = __atomic_load_n(&p.iec_rate, __ATOMIC_RELAXED);
    const uint8_t word_length = __atomic_load_n(&p.word_length, __ATOMIC_RELAXED);
    const uint32_t channels = __atomic_load_n(&p.channels, __ATOMIC_RELAXED);
    for (uint32_t channel = 0; channel < channels; ++channel) {
        const uint32_t slot = hdmi_slot(channel);
        ring[frame * channels + slot] = subframe(samples[channel], frame, slot, iec_rate, word_length);
    }
}

void write_barrier() noexcept {
    platform::dsb_sy();
}

} // namespace pectin::hdmi_audio
