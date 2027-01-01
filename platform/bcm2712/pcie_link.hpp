#pragma once
#include "pcie.hpp"

// Link control of the BCM2712 PCIe root complexes, in the order of Linux
// drivers/pci/controller/pcie-brcmstb.c (bcm2712_cfg). Registers has rd32 and
// wr32. Pause waits for a number of microseconds.
namespace pectin::platform::pcie {

constexpr uint64_t bridge_resets = 0x10'0150'4318; // reset-controller@1504318
constexpr unsigned pcie1_reset = 43, pcie2_reset = 44;

constexpr uint32_t kMdioAddress = 0x1100, kMdioWrite = 0x1104, kMiscPcieCtrl = 0x4064, kHardDebug = 0x4304;
constexpr uint32_t l23_request = 1, perst_high = 4;             // kMiscPcieCtrl
constexpr uint32_t link_in_l23 = 0x40;                          // kPcieMiscPcieStatus
constexpr uint32_t serdes_off = 1u << 27, perst_forced = 1u << 3, clkreq = 0x310002; // kHardDebug

template <class Registers> bool link_ready(Registers &rc) noexcept {
    return (rc.rd32(kPcieMiscPcieStatus) & kPcieLinkReady) == kPcieLinkReady;
}

// Pulse the bridge reset and power the SerDes.
template <class Registers, class Pause>
void reset_bridge(Registers &rc, Registers &resets, unsigned id, Pause pause) noexcept {
    const uint32_t bank = (id / 32) * 0x18, bit = 1u << (id % 32);
    resets.wr32(bank, bit);
    pause(200);
    resets.wr32(bank + 4, bit);
    pause(200);
    rc.wr32(kHardDebug, rc.rd32(kHardDebug) & ~serdes_off);
    pause(200);
}

// Set the PHY up for the 54 MHz reference clock.
template <class Registers, class Pause> void tune_phy(Registers &rc, Pause pause) noexcept {
    static constexpr uint16_t values[][2] = {{0x1f, 0x1600}, {0x16, 0x50b9}, {0x17, 0xbda1}, {0x18, 0x0094},
                                             {0x19, 0x97b4}, {0x1b, 0x5030}, {0x1c, 0x5030}, {0x1e, 0x0007}};
    constexpr uint32_t busy = 1u << 31;
    for (const auto &value : values) {
        rc.wr32(kMdioAddress, value[0]);
        (void)rc.rd32(kMdioAddress);
        rc.wr32(kMdioWrite, busy | value[1]);
        for (unsigned i = 0; i < 100 && (rc.rd32(kMdioWrite) & busy); ++i) pause(10);
        if (rc.rd32(kMdioWrite) & busy) break;
    }
    pause(200);
}

// Release PERST# with CLKREQ# ignored, and wait for the link.
template <class Registers, class Pause> bool train(Registers &rc, Pause pause) noexcept {
    rc.wr32(kHardDebug, rc.rd32(kHardDebug) & ~clkreq);
    rc.wr32(kMiscPcieCtrl, (rc.rd32(kMiscPcieCtrl) & ~l23_request) | perst_high);
    pause(100000); // PCIe CEM: 100 ms before the first configuration request
    for (unsigned i = 0; i < 50 && !link_ready(rc); ++i) pause(5000);
    return link_ready(rc);
}

// Put the link and its device to rest, as brcm_pcie_turn_off() does. The
// bridge stays out of reset, so its registers can still be accessed.
template <class Registers, class Pause> void turn_off(Registers &rc, Pause pause) noexcept {
    if (link_ready(rc)) {
        rc.wr32(kMiscPcieCtrl, rc.rd32(kMiscPcieCtrl) | l23_request);
        for (unsigned i = 0; i < 15 && !(rc.rd32(kPcieMiscPcieStatus) & link_in_l23); ++i) pause(2000);
    }
    rc.wr32(kMiscPcieCtrl, rc.rd32(kMiscPcieCtrl) & ~perst_high);
    rc.wr32(kMiscPcieCtrl, rc.rd32(kMiscPcieCtrl) & ~l23_request);
    rc.wr32(kHardDebug, rc.rd32(kHardDebug) | serdes_off);
}

namespace detail {

struct Range {
    uint16_t offset, words;
};
// Written before the link comes up.
constexpr Range early[] = {
    {0x4008, 9},  // MISC_CTRL, outbound windows
    {0x402c, 6},  // inbound windows 1 to 3
    {0x405c, 1},  // configuration retry timeout
    {0x4070, 4},  {0x4080, 8},  // outbound limits
    {0x40a0, 3},  // MISC_CTRL_1, UBUS control and timeout
    {0x40ac, 6},  // remap of inbound windows 1 to 3
    {0x40d4, 14}, {0x410c, 14}, // inbound windows 4 to 10 and their remap
    {0x4144, 12}, // quality of service maps, AXI interface, read error data
    {0x188, 1},   {0x43c, 1},   {0x4dc, 1},  {0x4f8, 1},  // endianness, class, link and root capabilities
    {0xa0c, 1},   {0xa20, 1},   {0x1804, 1}, {0x184c, 1}, // vendor messages, PHY
    {0xdc, 1},    // link speed limit
};
// The bridge's own configuration, written once the link is up. The upper
// half of some of these words is status, which a write would clear.
constexpr Range late[] = {{0x18, 1}, {0x20, 4}, {0x3c, 1}, {0xb4, 1}, {0xbc, 1}, {0xc8, 1}, {0xd4, 1}, {0x04, 1}};
constexpr unsigned header_words = 15; // 0x04 to 0x3c
constexpr uint32_t device_bus = 1u << 20;

constexpr unsigned count(const auto &ranges) noexcept {
    unsigned total = 0;
    for (const auto &range : ranges) total += range.words;
    return total;
}
constexpr bool has_status(unsigned offset) noexcept {
    return offset == 0x04 || offset == 0xb4 || offset == 0xbc || offset == 0xdc;
}

} // namespace detail

// The settings that a root complex and the one device behind it lose with
// their power. They come back as they were, whoever made them.
class Settings {
    // One list type, so that both lists share the two functions below.
    struct Ranges {
        const detail::Range *first, *last;
        template <unsigned N> constexpr Ranges(const detail::Range (&list)[N]) noexcept : first(list), last(list + N) {}
        const detail::Range *begin() const noexcept { return first; }
        const detail::Range *end() const noexcept { return last; }
    };
    template <class Registers>
    static void read(Registers &rc, Ranges ranges, uint32_t *to) noexcept {
        for (const auto &range : ranges)
            for (unsigned i = 0; i < range.words; ++i) *to++ = rc.rd32(range.offset + 4 * i);
    }
    template <class Registers>
    static void write(Registers &rc, Ranges ranges, const uint32_t *from) noexcept {
        for (const auto &range : ranges)
            for (unsigned i = 0; i < range.words; ++i, ++from)
                rc.wr32(range.offset + 4 * i, detail::has_status(range.offset) ? *from & 0xffff : *from);
    }

    uint32_t early_[detail::count(detail::early)], late_[detail::count(detail::late)], debug_, buses_, index_;
    uint32_t id_, header_[detail::header_words], express_[3], msix_;
    uint8_t express_at_, msix_at_;
    bool saved_;

    template <class Registers> struct Device {
        Registers &rc;
        explicit Device(Registers &r) noexcept : rc(r) {
            if (!((rc.rd32(kPcieBusNumbers) >> 8) & 255)) rc.wr32(kPcieBusNumbers, 0x10100);
            rc.wr32(kPcieExtCfgIndex, detail::device_bus);
        }
        uint32_t read(unsigned offset) noexcept { return rc.rd32(kPcieExtCfgData + offset); }
        void write(unsigned offset, uint32_t value) noexcept { rc.wr32(kPcieExtCfgData + offset, value); }
    };

public:
    bool saved() const noexcept { return saved_; }

    template <class Registers> bool save(Registers &rc) noexcept {
        saved_ = false;
        if (!link_ready(rc)) return false;
        read(rc, detail::early, early_);
        read(rc, detail::late, late_);
        debug_ = rc.rd32(kHardDebug);
        index_ = rc.rd32(kPcieExtCfgIndex);
        buses_ = rc.rd32(kPcieBusNumbers);

        Device device(rc);
        id_ = device.read(0);
        for (unsigned i = 0; i < detail::header_words; ++i) header_[i] = device.read(4 + 4 * i);
        express_at_ = msix_at_ = 0;
        unsigned at = (header_[0] & (1u << 20)) ? header_[12] & 0xfc : 0;
        for (unsigned hops = 0; at && hops < 48; ++hops) {
            const uint32_t capability = device.read(at);
            if ((capability & 255) == 0x10) express_at_ = uint8_t(at);
            if ((capability & 255) == 0x11) {
                msix_at_ = uint8_t(at);
                msix_ = capability;
            }
            at = (capability >> 8) & 0xfc;
        }
        // Device control, link control and device control 2.
        for (unsigned i = 0; express_at_ && i < 3; ++i) express_[i] = device.read(express_at_ + offsets[i]);
        rc.wr32(kPcieBusNumbers, buses_);
        rc.wr32(kPcieExtCfgIndex, index_);
        saved_ = id_ != UINT32_MAX;
        return saved_;
    }

    // Bring the link up again with the saved settings. power_on runs while the
    // bridge is ready and still holds PERST# low. It isn't a template argument,
    // because every link would get its own copy of this function then.
    template <class Registers, class Pause>
    bool restore(Registers &rc, Registers &resets, unsigned id, Pause pause,
                 void (*power_on)(void *) = nullptr, void *context = nullptr) noexcept {
        if (!saved_) return false;
        reset_bridge(rc, resets, id, pause);
        write(rc, detail::early, early_);
        tune_phy(rc, pause);
        if (power_on) power_on(context);
        if (!train(rc, pause)) return false;
        rc.wr32(kHardDebug, debug_ & ~(serdes_off | perst_forced));
        write(rc, detail::late, late_);

        Device device(rc);
        bool present = false;
        for (unsigned i = 0; i < 200 && !(present = device.read(0) == id_); ++i) pause(5000);
        if (present) {
            for (unsigned i = 0; express_at_ && i < 3; ++i)
                device.write(express_at_ + offsets[i], express_[i] & 0xffff);
            for (unsigned i = 1; i < detail::header_words; ++i) device.write(4 + 4 * i, header_[i]);
            if (msix_at_) device.write(msix_at_, msix_);
            device.write(4, header_[0] & 0xffff);
        }
        rc.wr32(kPcieBusNumbers, buses_);
        rc.wr32(kPcieExtCfgIndex, index_);
        return present;
    }

private:
    static constexpr uint8_t offsets[] = {0x08, 0x10, 0x28};
};

} // namespace pectin::platform::pcie
