#include "i2s_rp1.hpp"
#include "i2s_block.hpp"
#include "i2s_clock.hpp"
#include "platform.hpp"
#include "rp1.hpp"
#include "rp1_dma.hpp"
#include "uart_log.hpp"

namespace pectin::i2s {
namespace {

using axi_dmac::Direction;

constexpr uint32_t kBlockOffset = 0xa0000, kClockOffset = 0x180b4, kPllOffset = 0x24000;
constexpr uint64_t kLockUs = 100000;
constexpr uint32_t kBlocks = kRingFrames / kBlockFrames;

constexpr axi_dmac::Device kSender{rp1::dma::register_address(kBlockOffset + block::kSendData), 32,
                                   Direction::to_device, axi_dmac::Width::bits32, axi_dmac::Burst::items4};
constexpr axi_dmac::Device kReceiver{rp1::dma::register_address(kBlockOffset + block::kReceiveData), 31,
                                     Direction::to_memory, axi_dmac::Width::bits32, axi_dmac::Burst::items4};

struct Stream {
    const axi_dmac::Device *device;
    int channel;
    platform::UncachedDmaRegion samples, list;
    axi_dmac::Ring ring;
    uint32_t block, finished, seen, errors;
};

struct State {
    MmioRegion io, clock, pll;
    Stream out, in;
    bool record, running;
    uint32_t hz;
    WrapHandler on_wrap;
    void *context;
};
constinit State g{};

uint32_t offset_of(const Stream &s) noexcept {
    return s.ring.offset(rp1::dma::position(s.channel, s.device->direction));
}

void on_events(void *context, uint32_t events, uint64_t now) noexcept {
    Stream &s = *static_cast<Stream *>(context);
    if (events & axi_dmac::kErrors) __atomic_fetch_or(&s.errors, events, __ATOMIC_RELAXED);
    const uint32_t offset = offset_of(s), block = offset / s.ring.block_bytes;
    s.ring.renew(offset);
    platform::dsb_st();
    const bool wrapped = block < s.block;
    s.block = block;
    if (events & axi_dmac::kBlockDone) __atomic_fetch_add(&s.finished, 1u, __ATOMIC_RELAXED);
    if (&s != &g.out || !wrapped) return;
    // A late interrupt finds the output further on.
    uint64_t late = 0;
    if (block) kpi_nanoseconds_to_absolutetime(uint64_t{offset / kFrameBytes} * 1'000'000'000 / g.hz, &late);
    g.on_wrap(g.context, now - late);
}

bool open(Stream &s, const axi_dmac::Device &device) noexcept {
    s.device = &device;
    s.channel = rp1::dma::kNoChannel;
    if (!s.samples.alloc(kRingBytes) || !s.list.alloc(kBlocks * sizeof(axi_dmac::Item))) return false;
    s.ring = {s.list.as<volatile axi_dmac::Item>(), platform::phys_to_rp1_dma(s.list.phys),
              platform::phys_to_rp1_dma(s.samples.phys), kBlocks, kBlockFrames * kFrameBytes};
    s.channel = rp1::dma::take(on_events, &s);
    return s.channel != rp1::dma::kNoChannel;
}

void close(Stream &s) noexcept {
    if (!s.device) return;
    rp1::dma::give_back(s.channel);
    s.samples.release();
    s.list.release();
    s = {};
}

bool start(Stream &s) noexcept {
    s.block = s.finished = s.seen = s.errors = 0;
    s.ring.build(*s.device, static_cast<unsigned>(s.channel));
    return rp1::dma::start(s.channel, *s.device, s.ring.list);
}

bool has_advanced(Stream &s) noexcept {
    const uint32_t finished = __atomic_load_n(&s.finished, __ATOMIC_RELAXED);
    const bool moved = finished != s.seen;
    s.seen = finished;
    return moved;
}

} // namespace

bool prepare(bool record, WrapHandler on_wrap, void *context) noexcept {
    g.record = record;
    g.on_wrap = on_wrap;
    g.context = context;
    if (g.io.map(rp1::base() + kBlockOffset, 0x1000) && g.clock.map(rp1::base() + kClockOffset, bit_clock::kBytes) &&
        g.pll.map(rp1::base() + kPllOffset, pll::kBytes) && open(g.out, kSender) && (!record || open(g.in, kReceiver))) {
        rp1::prioritize(); // Otherwise a busy GPU makes gaps in the sound.
        return true;
    }
    close(g.out);
    close(g.in);
    return false;
}

int32_t *output_samples() noexcept { return g.out.samples.as<int32_t>(); }
const int32_t *input_samples() noexcept { return g.in.samples.as<int32_t>(); }

bool start(uint32_t hz) noexcept {
    if (g.running) return false;
    const auto wait = [](auto &&done) { return platform::wait_us_until(kLockUs, 1, done); };
    if (!start_clock(g.pll, g.clock, hz, wait)) {
        klog("[pectin:audio] the audio PLL does not lock\n");
        return false;
    }
    g.hz = hz;
    g.running = true;
    if (start(g.out) && (!g.record || start(g.in))) {
        block::start(g.io, g.record);
        return true;
    }
    klog("[pectin:audio] I2S DMA is still busy\n");
    (void)stop();
    return false;
}

bool stop() noexcept {
    if (!g.running) return true;
    // A channel only stops once the block has taken or delivered what it is moving, so the block runs on until then.
    const bool out = rp1::dma::stop(g.out.channel), in = !g.record || rp1::dma::stop(g.in.channel);
    block::stop(g.io);
    stop_clock(g.clock);
    if (!out || !in) klog("[pectin:audio] I2S DMA does not stop\n");
    g.running = false;
    return out && in;
}

uint32_t frame() noexcept { return offset_of(g.out) / kFrameBytes; }

bool advanced() noexcept {
    const bool out = has_advanced(g.out), in = !g.record || has_advanced(g.in);
    return out && in;
}

void log_state() noexcept {
    klog("[pectin:audio] I2S stalled: DMA errors %#x out, %#x in, %u and %u blocks\n",
         g.out.errors, g.in.errors, g.out.finished, g.in.finished);
}

} // namespace pectin::i2s
