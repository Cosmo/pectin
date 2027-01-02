#include "pcie_link.hpp"
#include "rp1_msi.hpp"
#include "sleep.hpp"
#include <cassert>
#include <cstdio>
#include <map>
#include <utility>
#include <vector>

using namespace pectin;
namespace link = platform::pcie;

// A root complex with one device. Both lose their registers in a bridge
// reset, and the device also while PERST# is low.
struct Board {
    struct Port {
        Board &board;
        bool resets;
        uint32_t rd32(uint32_t offset) const { return resets ? board.reset_word(offset) : board.read(offset); }
        void wr32(uint32_t offset, uint32_t value) const {
            resets ? board.write_reset(offset, value) : board.write(offset, value);
        }
    };
    std::map<uint32_t, uint32_t> regs, device, lines;
    bool present = true, in_reset = false;
    unsigned mdio_writes = 0;
    uint64_t waited = 0;
    Port rc{*this, false}, resets{*this, true};

    Board() { power_on_device(); }
    void power_on_device() {
        device.clear();
        device[0x00] = 0x00011de4;
        device[0x04] = 0x00100000;
        device[0x34] = 0x40;
        device[0x40] = 0x00025010; // PCI Express, next at 0x50
        device[0x50] = 0x003f0011; // MSI-X, 64 entries
    }
    bool powered() { return !(regs[link::kHardDebug] & link::serdes_off); }
    bool up() { return present && !in_reset && powered() && (regs[link::kMiscPcieCtrl] & link::perst_high); }
    uint32_t reset_word(uint32_t offset) { return lines[offset]; }
    void write_reset(uint32_t offset, uint32_t value) {
        assert(value == 1u << (link::pcie2_reset % 32));
        if (offset == (link::pcie2_reset / 32) * 0x18) {
            in_reset = true;
            regs.clear();
            power_on_device();
        } else {
            assert(offset == (link::pcie2_reset / 32) * 0x18 + 4);
            in_reset = false;
        }
    }
    uint32_t read(uint32_t offset) {
        assert(!in_reset);
        if (offset == platform::kPcieMiscPcieStatus) {
            if (up()) return regs[link::kMiscPcieCtrl] & link::l23_request ? 0x40 : 0x30;
            return 0;
        }
        if (offset == link::kMdioWrite) return regs[offset] & 0x7fffffff;
        if (offset >= 0x8000 && offset < 0x9000) {
            assert(regs[platform::kPcieExtCfgIndex] == 1u << 20);
            return up() ? device[offset - 0x8000] : UINT32_MAX;
        }
        return regs[offset];
    }
    void write(uint32_t offset, uint32_t value) {
        assert(!in_reset);
        if (offset == link::kMdioWrite) ++mdio_writes;
        if (offset >= 0x8000 && offset < 0x9000) {
            assert(up());
            const uint32_t at = offset - 0x8000;
            // The upper half of these is status, cleared by writing ones.
            if (at == 0x04 || at == 0x48 || at == 0x50 || at == 0x68)
                device[at] = at == 0x50 ? (value & 0xc0000000) | (device[at] & 0x3fffffff)
                                        : (device[at] & ~(value & 0xffff0000) & 0xffff0000) | (value & 0xffff);
            else device[at] = value;
            return;
        }
        if (offset == link::kMiscPcieCtrl && !(value & link::perst_high)) power_on_device();
        regs[offset] = value;
    }
    void lose_power() {
        regs.clear();
        power_on_device();
    }
    void set_up() {
        regs[link::kMiscPcieCtrl] = link::perst_high;
        regs[platform::kPcieBusNumbers] = 0x10100;
        for (const auto &range : link::detail::early)
            for (unsigned i = 0; i < range.words; ++i) regs[range.offset + 4 * i] = 0x5a000000 + range.offset + 4 * i;
        for (const auto &range : link::detail::late)
            for (unsigned i = 0; i < range.words; ++i) regs[range.offset + 4 * i] = 0x00001000 + range.offset + 4 * i;
        regs[0xdc] = 0x00010002;
        regs[link::kHardDebug] = 0x00200000;
        regs[platform::kPcieExtCfgIndex] = 0x00300000;
        device[0x04] = 0x00100006;
        device[0x10] = 0x00410000;
        device[0x14] = 0;
        device[0x48] = 0x2830;
        device[0x50] = 0xc03f0011;
    }
};

static void check_link() {
    Board board;
    const auto pause = [&](uint32_t us) { board.waited += us; };
    board.set_up();
    board.waited = 0;
    const auto regs = board.regs, device = board.device;
    for (const uint32_t offset : {0x40a0, 0x4164, 0x4168, 0x416c, 0xa20}) assert(regs.count(offset)); // RP1's priorities
    link::Settings settings{};
    assert(settings.save(board.rc) && settings.saved());
    assert(board.regs == regs); // selectors are back
    link::turn_off(board.rc, pause);
    assert(!link::link_ready(board.rc) && !(board.regs[link::kMiscPcieCtrl] & (link::perst_high | link::l23_request)));
    board.lose_power();

    // The device gets its power while the bridge is ready and PERST# still low.
    static unsigned powered_on = 0;
    const auto power_on = +[](void *context) {
        auto &board = *static_cast<Board *>(context);
        assert(board.mdio_writes == 8 && !board.in_reset && board.powered());
        assert(!(board.regs[link::kMiscPcieCtrl] & link::perst_high));
        ++powered_on;
    };
    assert(settings.restore(board.rc, board.resets, link::pcie2_reset, pause, power_on, &board));
    assert(powered_on == 1);
    assert(board.mdio_writes == 8 && link::link_ready(board.rc));
    assert(board.waited >= 100000 && board.waited < 200000);
    for (const auto &[offset, value] : regs)
        if (offset != link::kMiscPcieCtrl && offset != platform::kPcieMiscPcieStatus) {
            const bool half = link::detail::has_status(offset);
            assert(board.regs[offset] == (half ? value & 0xffff : value));
        }
    for (const auto &[offset, value] : device) assert(board.device[offset] == value);

    // A device that is gone ends the attempt in bounded time.
    board.waited = 0;
    board.present = false;
    assert(!settings.restore(board.rc, board.resets, link::pcie2_reset, pause));
    assert(board.waited < 500000);
    assert(!settings.save(board.rc) && !settings.saved());
    assert(!settings.restore(board.rc, board.resets, link::pcie2_reset, pause));
}

struct Words {
    std::map<uint32_t, uint32_t> values;
    std::vector<std::pair<uint32_t, uint32_t>> writes;
    uint32_t rd32(uint32_t offset) { return values[offset]; }
    void wr32(uint32_t offset, uint32_t value) {
        values[offset] = value;
        writes.push_back({offset, value});
    }
};

static void check_routes() {
    namespace msi = rp1::msi;
    Words table, bridge, mip;
    constexpr unsigned entries = 61;
    for (unsigned i = 0; i < entries; ++i) table.values[msi::msix::control(i)] = msi::msix::masked;
    assert(msi::program(table, bridge, mip, entries, msi::eth, 6, msi::Trigger::level));
    // The set alias is a separate address here.
    bridge.values[msi::apbs::config(msi::eth)] = msi::apbs::enable | msi::apbs::iackEnable;
    static uint32_t saved[5 * msi::vectorCount];
    msi::read_routes(table, bridge, entries, saved);
    const auto before = table.values;
    table = {};
    bridge = {};
    msi::write_routes(table, bridge, entries, saved);
    assert(table.values == before);
    // An entry is unmasked last, and the source acknowledged after that.
    const unsigned at = msi::msix::stride * msi::eth;
    unsigned step = 0;
    for (const auto &[offset, value] : table.writes) {
        if (offset == at) step = 1;
        if (offset == at + msi::msix::data) assert(step++ == 1);
        if (offset == msi::msix::control(msi::eth) && !value) assert(step++ == 2);
    }
    assert(step == 3);
    unsigned acknowledged = 0;
    for (const auto &[offset, value] : bridge.writes)
        if (offset >= msi::apbs::set) {
            assert(offset == msi::apbs::set + msi::apbs::config(msi::eth) && value == msi::apbs::iack);
            ++acknowledged;
        }
    assert(acknowledged == 1);
}

static void check_shared_blocks() {
    constexpr sleep::Block pins{0, 16, true}, pads{0, 12, false};
    static_assert(is_kept(pins, 6) && !is_kept(pins, 7) && !is_kept(pins, 15) && is_kept(pads, 7));
    Words mask;
    sleep::write_mask(mask, {0, 0x0c, 0x10, 0x14}, 0xffff00f0);
    assert(mask.values[0x10] == 0xffff00f0 && mask.values[0x14] == 0x0000ff0f);

    struct Calibration : Words {
        bool done = true;
        uint32_t rd32(uint32_t offset) { return offset == 8 ? done : Words::rd32(offset); }
    } block;
    uint32_t waited = 0;
    assert(sleep::calibrate(block, [&](uint32_t us) { waited += us; }) && !waited && !block.values[0]);
    block.done = false;
    assert(!sleep::calibrate(block, [&](uint32_t us) { waited += us; }) && waited == 1000 && !block.values[0]);
}

static_assert(sleep::keeps_memory(""));
static_assert(sleep::keeps_memory("[all]\nBOOT_UART=1\nBOOT_ORDER=0xf72641\n"));
static_assert(sleep::keeps_memory("[all]\nSDRAM_BANKLOW=1\nBOOT_UART=1\n"));
static_assert(sleep::keeps_memory("SDRAM_BANKLOW=1\r\n"));
static_assert(!sleep::keeps_memory("[all]\nBOOT_UART=1\nSDRAM_BANKLOW=3\n"));
static_assert(!sleep::keeps_memory("SDRAM_BANKLOW=3"));
static_assert(!sleep::keeps_memory("SDRAM_BANKLOW = 3\n"));
static_assert(!sleep::keeps_memory("SDRAM_BANKLOW=1\nSDRAM_BANKLOW=0\n"));
static_assert(!sleep::keeps_memory("SDRAM_BANKLOW=10\n"));
static_assert(!sleep::keeps_memory("SDRAM_BANKLOW=\n"));

static_assert(sleep::read_standby(true, true, 3600).on && sleep::read_standby(true, true, 3600).seconds == 3600);
static_assert(sleep::read_standby(true, true, 0).on && sleep::read_standby(true, true, 0).seconds == 0); // always deep
static_assert(!sleep::read_standby(true, false, 0).on); // macOS gave no delay
static_assert(!sleep::read_standby(false, true, 0).on);
static_assert(!sleep::keeps_memory("[pi4]\nSDRAM_BANKLOW=3\n[all]\n"));
static_assert(sleep::keeps_memory("#SDRAM_BANKLOW=3\n# SDRAM_BANKLOW=3\n"));
static_assert(sleep::keeps_memory("OLD_SDRAM_BANKLOW=3\nSDRAM_BANKLOW2=3\n"));

// A wake with the screen off and the sleep after it. Losing only the screen is neither.
using Change = sleep::CapabilityChange;
static_assert(Change{0, 0, 1, 0, 0, 9}.wakes() && Change{0, 0, 1, 0, 9, 0}.falls_asleep());
static_assert(!Change{0, 0, 1, 0, 15, 9}.falls_asleep() && !Change{0, 0, 2, 0, 0, 9}.wakes());

static_assert(sleep::sooner(5, 7) == 5 && sleep::sooner(7, 5) == 5);
static_assert(sleep::sooner(0, 7) == 7 && sleep::sooner(7, 0) == 7 && sleep::sooner(0, 0) == 0); // zero is never

int main() {
    check_link();
    check_routes();
    check_shared_blocks();
    puts("sleep: PASS");
}
