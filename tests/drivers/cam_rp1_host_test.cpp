/* Host ASan/UBSan unit test suite for RP1 CSI-2 Camera driver (cam_rp1_regs.hpp).
 *
 * Verifies:
 *   (a) Synopsys DesignWare I2C register framing, RESTART/STOP, NACK/TX_ABRT & recovery
 *   (b) Multi-sensor auto-probe dispatch (IMX219, OV5647, IMX708+DW9807, IMX477, IMX296)
 *       and IMX219 mode register sequences + exposure/gain math
 *   (c) RP1 Synopsys D-PHY lane speeds, test-bus 0x44
 *       transaction, LP-11 sequencing, and CSI-2 64-bit RP1 DMA address latching
 *   (d) White balance and colors, with a model of the sensor and the camera processor
 *   (e) Automatic exposure
 *   (f) Properties, formats and buffer queues for macOS's camera service
 */

#include "../../drivers/camera/cam_rp1_regs.hpp"
#include "../../drivers/camera/cam_picture.hpp"
#include "../../drivers/camera/cam_video_protocol.hpp"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <cstring>
#include <algorithm>
#include <map>
#include <random>
#include <utility>
#include <vector>

namespace {

using namespace pectin::cam;

void noop_delay_us(uint32_t) noexcept {}

/* =========================================================================
 * Mock Synopsys DesignWare I2C Controller with attached virtual I2C slaves
 * ========================================================================= */
struct MockI2cSlave {
    bool reg8_mode = false;
    std::map<uint16_t, uint8_t> regs;
};

struct MockDwI2cBus {
    uint32_t con = 0u;
    uint32_t tar = 0u;
    uint32_t enable = 0u;
    uint32_t ss_hcnt = 0u, ss_lcnt = 0u;
    uint32_t fs_hcnt = 0u, fs_lcnt = 0u;
    uint32_t sda_hold = 0u, spklen = 0u;
    uint32_t raw_intr = 0u;
    uint32_t tx_abrt_src = 0u;

    std::map<uint8_t, MockI2cSlave> slaves;
    std::vector<uint8_t> cur_tx;
    std::vector<uint8_t> rx_fifo;
    size_t rx_head = 0u;
    uint16_t read_cursor = 0u;
    bool have_addr = false;
    uint32_t restart_seen = 0u;
    uint32_t stop_seen = 0u;

    void flush_write() {
        auto it = slaves.find(static_cast<uint8_t>(tar & 0x7Fu));
        if (it == slaves.end()) {
            raw_intr |= kDwIntrTxAbrt;
            tx_abrt_src |= 1u; /* ABRT_7B_ADDR_NOACK */
            cur_tx.clear();
            return;
        }
        MockI2cSlave &sl = it->second;
        const size_t addr_len = sl.reg8_mode ? 1u : 2u;
        if (cur_tx.size() >= addr_len) {
            const uint16_t reg = sl.reg8_mode
                                     ? static_cast<uint16_t>(cur_tx[0])
                                     : static_cast<uint16_t>((static_cast<uint16_t>(cur_tx[0]) << 8) | cur_tx[1]);
            read_cursor = reg;
            have_addr = true;
            for (size_t i = addr_len; i < cur_tx.size(); ++i) {
                sl.regs[static_cast<uint16_t>(reg + (i - addr_len))] = cur_tx[i];
            }
        }
        cur_tx.clear();
    }

    uint32_t rd32(uint32_t off) noexcept {
        switch (off) {
            case kDwIcCon:          return con;
            case kDwIcTar:          return tar;
            case kDwIcEnable:       return enable;
            case kDwIcEnableStatus: return enable & 1u;
            case kDwIcRawIntrStat:  return raw_intr;
            case kDwIcTxAbrtSource: return tx_abrt_src;
            case kDwIcClrIntr:
                raw_intr = 0u;
                tx_abrt_src = 0u;
                return 0u;
            case kDwIcClrTxAbrt:
                raw_intr &= ~kDwIntrTxAbrt;
                tx_abrt_src = 0u;
                return 0u;
            case kDwIcStatus: {
                uint32_t st = kDwStatusTfnf | kDwStatusTfe;
                if (rx_head < rx_fifo.size()) st |= kDwStatusRfne;
                return st;
            }
            case kDwIcDataCmd: {
                assert(rx_head < rx_fifo.size());
                const uint8_t b = rx_fifo[rx_head++];
                if (rx_head == rx_fifo.size()) {
                    rx_fifo.clear();
                    rx_head = 0u;
                }
                return b;
            }
            default: return 0u;
        }
    }

    void wr32(uint32_t off, uint32_t val) noexcept {
        switch (off) {
            case kDwIcCon:       con = val; break;
            case kDwIcTar:       tar = val; break;
            case kDwIcEnable:    enable = val & 1u; break;
            case kDwIcSsSclHcnt: ss_hcnt = val; break;
            case kDwIcSsSclLcnt: ss_lcnt = val; break;
            case kDwIcFsSclHcnt: fs_hcnt = val; break;
            case kDwIcFsSclLcnt: fs_lcnt = val; break;
            case kDwIcSdaHold:   sda_hold = val; break;
            case kDwIcFsSpklen:  spklen = val; break;
            case kDwIcDataCmd: {
                if (val & kDwCmdRestart) ++restart_seen;
                if (val & kDwCmdRead) {
                    if (!cur_tx.empty()) flush_write();
                    auto it = slaves.find(static_cast<uint8_t>(tar & 0x7Fu));
                    if (it == slaves.end()) {
                        raw_intr |= kDwIntrTxAbrt;
                        tx_abrt_src |= 1u;
                    } else {
                        const uint8_t b = it->second.regs.count(read_cursor)
                                              ? it->second.regs[read_cursor]
                                              : 0u;
                        ++read_cursor;
                        rx_fifo.push_back(b);
                    }
                } else {
                    cur_tx.push_back(static_cast<uint8_t>(val & 0xFFu));
                }
                if (val & kDwCmdStop) {
                    ++stop_seen;
                    if (!cur_tx.empty()) flush_write();
                    have_addr = false;
                }
                break;
            }
            default: break;
        }
    }
};

/* =========================================================================
 * Mock D-PHY & CSI-2 Register File
 * ========================================================================= */
struct MockDphyBus {
    std::vector<std::pair<uint32_t, uint32_t>> log;
    uint32_t tst_ctrl0 = 0u;
    uint32_t tst_ctrl1 = 0u;
    uint8_t latched_addr = 0u;
    std::map<uint8_t, uint8_t> test_regs;

    uint32_t rd32(uint32_t off) const noexcept {
        if (off == kDphyPhyTstCtrl0) return tst_ctrl0;
        if (off == kDphyPhyTstCtrl1) {
            auto it = test_regs.find(latched_addr);
            const uint8_t rd = (it != test_regs.end()) ? it->second : 0u;
            return (tst_ctrl1 & ~0xFF00u) | (static_cast<uint32_t>(rd) << 8);
        }
        return 0u;
    }

    void wr32(uint32_t off, uint32_t val) noexcept {
        log.push_back({off, val});
        if (off == kDphyPhyTstCtrl1) {
            tst_ctrl1 = val;
        } else if (off == kDphyPhyTstCtrl0) {
            const bool prev_clk = (tst_ctrl0 & kDphyTstCtrl0Clk) != 0u;
            const bool new_clk  = (val & kDphyTstCtrl0Clk) != 0u;
            const bool testen   = (tst_ctrl1 & kDphyTstCtrl1TestEn) != 0u;
            /* Falling edge with TESTEN=1 latches address; rising edge with TESTEN=0 writes data */
            if (prev_clk && !new_clk && testen) {
                latched_addr = static_cast<uint8_t>(tst_ctrl1 & 0xFFu);
            } else if (!prev_clk && new_clk && !testen) {
                test_regs[latched_addr] = static_cast<uint8_t>(tst_ctrl1 & 0xFFu);
            }
            tst_ctrl0 = val;
        }
    }
};

struct MockCsi2Bus {
    std::vector<std::pair<uint32_t, uint32_t>> writes;
    uint32_t rd32(uint32_t) const noexcept { return 0u; }
    void wr32(uint32_t off, uint32_t val) noexcept { writes.push_back({off, val}); }
};

/* =========================================================================
 * Test (a): DW-I2C register framing, NACK/TX_ABRT, recovery, timing
 * ========================================================================= */
void test_dw_i2c_framing() {
    /* 1. Timing calculation sanity for 200 MHz clk_sys */
    const auto ss = compute_dw_i2c_timing(kRp1ClkSysHz, false);
    const auto fs = compute_dw_i2c_timing(kRp1ClkSysHz, true);
    assert(ss.hcnt > 800u && ss.hcnt < 900u);
    assert(ss.lcnt > 1100u && ss.lcnt < 1200u);
    assert(fs.hcnt > 150u && fs.hcnt < 210u);
    assert(fs.lcnt > 300u && fs.lcnt < 350u);
    assert(fs.spklen == 10u);

    MockDwI2cBus bus{};
    bus.slaves[0x10u] = MockI2cSlave{false, {}};
    bus.slaves[0x0Cu] = MockI2cSlave{true, {{0x02u, 0xA5u}}};

    DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us, kRp1ClkSysHz);
    assert(i2c.init(false));
    assert(bus.ss_hcnt == ss.hcnt && bus.ss_lcnt == ss.lcnt);

    /* 2. 16-bit reg address -> 8-bit & 16-bit BE write/read */
    assert(i2c.write_reg16_u8(0x10u, 0x0100u, 0x01u) == I2cStatus::Ok);
    uint8_t v8 = 0u;
    assert(i2c.read_reg16_u8(0x10u, 0x0100u, v8) == I2cStatus::Ok);
    assert(v8 == 0x01u);
    assert(bus.restart_seen >= 1u);
    assert(bus.stop_seen >= 2u);

    assert(i2c.write_reg16_u16be(0x10u, 0x0160u, 0x06E3u) == I2cStatus::Ok);
    assert(bus.slaves[0x10u].regs[0x0160u] == 0x06u);
    assert(bus.slaves[0x10u].regs[0x0161u] == 0xE3u);
    uint16_t v16 = 0u;
    assert(i2c.read_reg16_u16be(0x10u, 0x0160u, v16) == I2cStatus::Ok);
    assert(v16 == 0x06E3u);

    /* 3. 16-bit LE read (IMX296) */
    bus.slaves[0x10u].regs[0x3148u] = 0x00u;
    bus.slaves[0x10u].regs[0x3149u] = 0x4Au;
    uint16_t le16 = 0u;
    assert(i2c.read_reg16_u16le(0x10u, 0x3148u, le16) == I2cStatus::Ok);
    assert(le16 == 0x4A00u);

    /* 4. 8-bit reg address (DW9807 VCM) */
    uint8_t vcm = 0u;
    assert(i2c.read_reg8_u8(0x0Cu, 0x02u, vcm) == I2cStatus::Ok);
    assert(vcm == 0xA5u);
    assert(i2c.write_reg8_u8(0x0Cu, 0x03u, 0x3Fu) == I2cStatus::Ok);
    assert(bus.slaves[0x0Cu].regs[0x03u] == 0x3Fu);

    /* 5. NACK / TX_ABRT on missing device + clean recovery for subsequent valid xfer */
    uint16_t missing = 0u;
    assert(i2c.read_reg16_u16be(0x36u, 0x300Au, missing) == I2cStatus::TxAbort);
    assert((i2c.last_abort_source() & 1u) != 0u);
    assert(i2c.read_reg16_u16be(0x10u, 0x0160u, v16) == I2cStatus::Ok);
    assert(v16 == 0x06E3u);

    /* 6. Invalid argument guards */
    assert(i2c.xfer(0x80u, &v8, 1u, nullptr, 0u) == I2cStatus::InvalidArg);
    assert(i2c.xfer(0x10u, nullptr, 0u, nullptr, 0u) == I2cStatus::InvalidArg);
    printf("[PASS] test_dw_i2c_framing\n");
}

/* =========================================================================
 * Test (b): Multi-sensor auto-probe dispatch & IMX219 exposure/gain/mode math
 * ========================================================================= */
void test_sensor_probe_and_imx219() {
    /* The two ports reach their bus through different pin functions (pinctrl-rp1.c in Linux) */
    assert(kCamPorts[0].i2c_sda_gpio == 38u && kCamPorts[0].i2c_scl_gpio == 39u && kCamPorts[0].i2c_funcsel == 3u);
    assert(kCamPorts[1].i2c_sda_gpio == 40u && kCamPorts[1].i2c_scl_gpio == 41u && kCamPorts[1].i2c_funcsel == 2u);

    /* An interrupted unlock or PLL change must never continue programming. */
    struct Sensor {
        unsigned writes = 0, fail = 0;
        I2cStatus write_reg16_u8(uint8_t addr, uint16_t, uint8_t) {
            assert(addr == kImx219I2cAddr);
            return ++writes == fail ? I2cStatus::TxAbort : I2cStatus::Ok;
        }
    };
    Sensor success;
    assert(imx219_standby(success) == I2cStatus::Ok);
    for (unsigned i = 1; i <= success.writes; ++i) {
        Sensor interrupted{0, i};
        assert(imx219_standby(interrupted) == I2cStatus::TxAbort);
        assert(interrupted.writes == i);
    }

    /* 1. Empty bus -> probe returns false cleanly */
    {
        MockDwI2cBus bus{};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(!probe_known_sensors(i2c, res));
        assert(res.id == SensorId::None);
    }

    /* 2. IMX219 probe + full mode init (1640x1232 & 1280x720) */
    {
        MockDwI2cBus bus{};
        bus.slaves[0x10u] = MockI2cSlave{false, {{0x0000u, 0x02u}, {0x0001u, 0x19u}}};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(probe_known_sensors(i2c, res));
        assert(res.id == SensorId::Imx219);
        assert(res.raw_id_reg == 0x0219u);
        assert(res.entry->full_mode_init_ready);

        /* Configure mode 0: 1640x1232@30 */
        assert(imx219_configure_mode(i2c, kImx219Modes[0], false) == I2cStatus::Ok);
        auto &r = bus.slaves[0x10u].regs;
        assert(r[kImx219RegModeSelect] == 0x00u); /* stays in standby */
        assert(r[kImx219RegCsiLaneMode] == 0x01u); /* 2-lane */
        assert(r[0x018Cu] == 0x0Au && r[0x018Du] == 0x0Au); /* RAW10 */
        assert(r[kImx219RegOppxckDiv] == 10u);
        auto word = [&](uint16_t reg) { return r[reg] * 256u + r[reg + 1]; };
        assert(word(kImx219RegExckFreq) == 24u * 256);
        assert(word(kImx219RegPllVtMpy) == 57);
        assert(word(kImx219RegPllOpMpy) == 114);
        assert(word(kImx219RegDigitalGain) == 256);
        assert(r[0x30eb] == 9 && r[0x479b] == 14);
        assert(((static_cast<uint16_t>(r[0x016Cu]) << 8) | r[0x016Du]) == 1640u);
        assert(((static_cast<uint16_t>(r[0x016Eu]) << 8) | r[0x016Fu]) == 1232u);
        assert(((static_cast<uint16_t>(r[0x0160u]) << 8) | r[0x0161u]) == 1763u);
        assert(((static_cast<uint16_t>(r[0x0162u]) << 8) | r[0x0163u]) == 3448u);
        assert(r[kImx219RegBinningH] == 1u && r[kImx219RegBinningV] == 1u);

        /* Configure mode 1: 1280x720@30 with test pattern bars */
        assert(imx219_configure_mode(i2c, kImx219Modes[1], true) == I2cStatus::Ok);
        assert(((static_cast<uint16_t>(r[0x016Cu]) << 8) | r[0x016Du]) == 1280u);
        assert(((static_cast<uint16_t>(r[0x016Eu]) << 8) | r[0x016Fu]) == 720u);
        assert(((static_cast<uint16_t>(r[0x0164u]) << 8) | r[0x0165u]) == 360u);
        assert(((static_cast<uint16_t>(r[0x0166u]) << 8) | r[0x0167u]) == 360u + 2560u - 1u);
        assert(((static_cast<uint16_t>(r[0x0600u]) << 8) | r[0x0601u]) == 2u);
    }

    /* 3. OV5647 (v1) */
    {
        MockDwI2cBus bus{};
        bus.slaves[0x36u] = MockI2cSlave{false, {{0x300Au, 0x56u}, {0x300Bu, 0x47u}}};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(probe_known_sensors(i2c, res));
        assert(res.id == SensorId::Ov5647 && res.raw_id_reg == 0x5647u);
        assert(res.entry->full_mode_init_ready);

        /* 1280x720@30, still in standby with idle lanes */
        assert(ov5647_configure_mode(i2c) == I2cStatus::Ok);
        auto &r = bus.slaves[0x36u].regs;
        auto word = [&](uint16_t reg) { return r[reg] * 256u + r[reg + 1]; };
        assert(r.count(kOv5647RegStandby) == 0u);
        assert(r[kOv5647RegMipiCtrl] == 0x25u && r[kOv5647RegFrameOff] == 0x0fu);
        assert(word(kOv5647RegXOutputSize) == 1280u && word(kOv5647RegYOutputSize) == 720u);
        assert(word(kOv5647RegLineLength) == 1796u && word(kOv5647RegFrameLength) == 1639u);
        /* The binned window holds the picture and its offset, and an odd offset makes GBRG RGGB. */
        const uint32_t rows = (word(kOv5647RegYEnd) - word(kOv5647RegYStart) + 1u) / 2u;
        assert(word(kOv5647RegYOffset) % 2u == 1u && word(kOv5647RegYOffset) + 720u <= rows);
        assert(word(0x3804u) - word(0x3800u) + 1u >= (1280u + r[0x3811u]) * 2u);
        assert(r[kOv5647RegManual] == 3u && r[kOv5647RegAwb] == 0u && r[kOv5647RegTestPattern] == 0u);
        assert(word(kOv5647RegExposure + 1u) == (1639u / 2u) << 4 && word(kOv5647RegGain) == 16u);

        /* Exposure in 1/16 lines with four lines of margin, gain in 1/16 */
        assert(ov5647_set_exposure(i2c, 5000u, 1639u) == I2cStatus::Ok);
        assert(r[kOv5647RegExposure] == 0u && word(kOv5647RegExposure + 1u) == 1635u << 4);
        assert(ov5647_set_exposure(i2c, 0x1234u, 0x7fffu) == I2cStatus::Ok);
        assert(r[kOv5647RegExposure] == 1u && word(kOv5647RegExposure + 1u) == 0x2340u);
        assert(ov5647_gain_x256_to_reg(128u) == 16u && ov5647_gain_x256_to_reg(256u) == 16u);
        assert(ov5647_gain_x256_to_reg(2048u) == 128u && ov5647_gain_x256_to_reg(99999u) == 1023u);

        assert(ov5647_set_stream(i2c, true) == I2cStatus::Ok);
        assert(r[kOv5647RegStandby] == 1u && r[kOv5647RegMipiCtrl] == 0x24u && r[kOv5647RegFrameOff] == 0u);
        assert(ov5647_set_stream(i2c, false) == I2cStatus::Ok);
        assert(r[kOv5647RegStandby] == 0u && r[kOv5647RegMipiCtrl] == 0x25u && r[kOv5647RegFrameOff] == 0x0fu);
    }

    /* 4. IMX708 (v3) + DW9807 VCM */
    {
        MockDwI2cBus bus{};
        bus.slaves[0x1Au] = MockI2cSlave{false, {{0x0016u, 0x07u}, {0x0017u, 0x08u}}};
        bus.slaves[0x0Cu] = MockI2cSlave{true,  {{0x02u, 0x00u}}};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(probe_known_sensors(i2c, res));
        assert(res.id == SensorId::Imx708 && res.raw_id_reg == 0x0708u && res.vcm_present);
    }

    /* 5. IMX477 (HQ) */
    {
        MockDwI2cBus bus{};
        bus.slaves[0x1Au] = MockI2cSlave{false, {{0x0016u, 0x04u}, {0x0017u, 0x77u}}};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(probe_known_sensors(i2c, res));
        assert(res.id == SensorId::Imx477 && res.raw_id_reg == 0x0477u && !res.vcm_present);
    }

    /* 6. IMX296 (GS) color (0x4a00) and monochrome (0xca00) */
    for (int mono = 0; mono <= 1; ++mono) {
        MockDwI2cBus bus{};
        const uint8_t hi = mono ? 0xCAu : 0x4Au;
        bus.slaves[0x1Au] = MockI2cSlave{false, {{0x3148u, 0x00u}, {0x3149u, hi}}};
        DwI2cMaster<MockDwI2cBus, void (*)(uint32_t) noexcept> i2c(bus, noop_delay_us);
        assert(i2c.init(false));
        SensorProbeResult res{};
        assert(probe_known_sensors(i2c, res));
        assert(res.id == SensorId::Imx296 && res.mono == (mono == 1));
    }

    /* 7. IMX219 exposure clamping & analog gain math */
    assert(imx219_clamp_exposure(0u, 1763u) == 4u);
    assert(imx219_clamp_exposure(500u, 1763u) == 500u);
    assert(imx219_clamp_exposure(5000u, 1763u) == 1759u);

    assert(imx219_gain_x256_to_reg(128u) == 0u);   /* <1x clamps to 0 */
    assert(imx219_gain_x256_to_reg(256u) == 0u);   /* 1.0x -> 0 */
    assert(imx219_gain_x256_to_reg(512u) == 128u); /* 2.0x -> 128 */
    assert(imx219_gain_x256_to_reg(1024u) == 192u);/* 4.0x -> 192 */
    assert(imx219_gain_x256_to_reg(2048u) == 224u);/* 8.0x -> 224 */
    assert(imx219_gain_x256_to_reg(9999u) == 232u);/* max clamp -> 232 (10.67x) */
    assert(imx219_reg_to_gain_x256(0u) == 256u);
    assert(imx219_reg_to_gain_x256(128u) == 512u);
    assert(imx219_reg_to_gain_x256(192u) == 1024u);
    assert(imx219_reg_to_gain_x256(224u) == 2048u);
    printf("[PASS] test_sensor_probe_and_imx219\n");
}

/* =========================================================================
 * Test (c): D-PHY lane speed, LP-11 sequencing, and CSI-2 DMA latch
 * ========================================================================= */
void test_dphy_and_csi2() {
    /* A sensor with a mode has the code for its speed, as in the manual of the SAMA7D65. */
    for (const auto &sensor : kSensorProbeTable) {
        const uint32_t mbps = sensor.link_freq_mhz * 2u;
        if (!sensor.full_mode_init_ready) assert(sensor.lane_speed == 0u);
        else if (mbps >= 400u && mbps <= 449u) assert(sensor.lane_speed == 0b0001100u);
        else assert(mbps >= 900u && mbps <= 949u && sensor.lane_speed == 0b0010100u);
    }

    MockDphyBus dphy{};
    assert(!dphy_start_rx(dphy, noop_delay_us, 0u, kDphy900To949Mbps));
    assert(dphy.log.empty());
    assert(dphy_start_rx(dphy, noop_delay_us, 2u, kDphy900To949Mbps));
    assert(dphy.test_regs[0x44u] == 0x14u);
    /* Final writes must release PHY_SHUTDOWNZ=1, DPHY_RSTZ=1, RESETN=0xffffffff */
    assert(dphy.log.size() >= 10u);
    assert(dphy.log[dphy.log.size() - 3] == std::make_pair(kDphyPhyShutdownZ, 1u));
    assert(dphy.log[dphy.log.size() - 2] == std::make_pair(kDphyDphyRstZ, 1u));
    assert(dphy.log[dphy.log.size() - 1] == std::make_pair(kDphyResetN, 0xFFFFFFFFu));

    /* Verify CSI-2 16-byte shifted 64-bit RP1 DMA programming & ADDR1-before-ADDR0 latch order */
    MockCsi2Bus csi2{};
    const uint64_t rp1_dma = 0x1012345670ULL; /* phys 0x12345670 | 0x10_0000_0000 */
    const uint32_t stride = csi_stride(1640u);
    assert(stride == 3328u);
    const uint32_t frame_sz = stride * 1232u;
    csi2_program_dma_buffer(csi2, 0u, rp1_dma, stride, frame_sz);
    assert(csi2.writes.size() == 4u);
    assert(csi2.writes[0] == std::make_pair(csi2_ch_stride(0u), stride >> 4));
    assert(csi2.writes[1] == std::make_pair(csi2_ch_length(0u), frame_sz >> 4));
    assert(csi2.writes[2] == std::make_pair(csi2_ch_addr1(0u), 0x1u));
    assert(csi2.writes[3] == std::make_pair(csi2_ch_addr0(0u), 0x01234567u));

    constexpr uint32_t ctrl = 0x20009583u;
    static_assert(csi2_capture_word(kMipiDtRaw10) == ctrl);
    static_assert(csi2_capture_word(kMipiDtRaw12) == 0x20009603u);

    /* Verify csi2_start_channel_and_arm writes CH_CTRL BEFORE ADDR0 latch! */
    csi2.writes.clear();
    const uint32_t armed_ctrl = csi2_start_channel_and_arm(
        csi2, 0u, kMipiDtRaw10,
        1640u, 1232u, rp1_dma, stride, frame_sz);
    assert(armed_ctrl == ctrl);
    assert(csi2.writes.size() == 7u);
    assert(csi2.writes[0] == std::make_pair(csi2_ch_comp_ctrl(0u), 0u));
    assert(csi2.writes[1] == std::make_pair(csi2_ch_frame_size(0u), (1232u << 16) | 1640u));
    assert(csi2.writes[2] == std::make_pair(csi2_ch_ctrl(0u), ctrl));
    assert(csi2.writes[3] == std::make_pair(csi2_ch_stride(0u), stride >> 4));
    assert(csi2.writes[4] == std::make_pair(csi2_ch_length(0u), frame_sz >> 4));
    assert(csi2.writes[5] == std::make_pair(csi2_ch_addr1(0u), 0x1u));
    assert(csi2.writes[6] == std::make_pair(csi2_ch_addr0(0u), 0x01234567u));

    /* Both low-address commits must target the selected channel. */
    for (unsigned channel : {0u, 1u}) {
        csi2.writes.clear();
        csi2_stop_channel(csi2, channel);
        assert(csi2.writes.size() == 3);
        assert(csi2.writes.front() == std::make_pair(csi2_ch_ctrl(channel), 8u));
        for (size_t i = 1; i < csi2.writes.size(); ++i)
            assert(csi2.writes[i] == std::make_pair(csi2_ch_addr0(channel), 0u));
    }
    printf("[PASS] test_dphy_and_csi2\n");
}

/* =========================================================================
 * Test (d): Exposure and white balance, in a loop with a model of the sensor
 * and of the camera processor
 * ========================================================================= */
constexpr uint32_t kWidth = 1280u, kHeight = 720u;
struct Rgb { double c[3]; };

/* Colored fields in light of one color temperature, as the sensor sees them. The fields have
 * linear sRGB values, so the inverse of the sensor's matrix gives what it measures. */
struct Scene {
    std::vector<uint16_t> raw = std::vector<uint16_t>(kWidth * kHeight);
    Rgb field[9][16];

    void light(const Tuning &tuning, uint32_t kelvin, double brightness) {
        const White white = WhiteBalance::white_at(tuning, kelvin);
        const Colors at = WhiteBalance{kelvin, 0u}.colors(tuning);
        double m[3][3], inverse[3][3];
        for (int i = 0; i < 9; ++i) m[i / 3][i % 3] = at.matrix[i] / 1024.0;
        const auto minor = [&](int r, int c) {
            return m[(r + 1) % 3][(c + 1) % 3] * m[(r + 2) % 3][(c + 2) % 3] - m[(r + 1) % 3][(c + 2) % 3] * m[(r + 2) % 3][(c + 1) % 3];
        };
        const double determinant = m[0][0] * minor(0, 0) + m[0][1] * minor(0, 1) + m[0][2] * minor(0, 2);
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) inverse[r][c] = minor(c, r) / determinant;
        const double tint[3] = {white.red / 4096.0, 1.0, white.blue / 4096.0};
        for (uint32_t y = 0; y < kHeight; ++y) for (uint32_t x = 0; x < kWidth; ++x) {
            const Rgb &color = field[y / 80u][x / 80u];
            const int c = (y & 1u) + (x & 1u);
            double value = 0.0;
            for (int k = 0; k < 3; ++k) value += inverse[c][k] * color.c[k];
            value = tuning.black + value * tint[c] * brightness * (65536.0 - tuning.black);
            raw[y * kWidth + x] = static_cast<uint16_t>(value < 0.0 ? 0u : value > 65535.0 ? 65535u : static_cast<uint32_t>(value) & ~63u);
        }
    }
    const uint8_t *bytes() const { return reinterpret_cast<const uint8_t *>(raw.data()); }
    /* What the camera processor makes of the middle of a field: linear sRGB. */
    Rgb shown(const Tuning &tuning, const Colors &colors, uint32_t row, uint32_t column) const {
        const uint16_t *at = &raw[(row * 80u + 40u) * kWidth + column * 80u + 40u];
        const double gain[3] = {colors.red / 1024.0, colors.green / 1024.0, colors.blue / 1024.0};
        const double sensor[3] = {static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[kWidth + 1u])};
        Rgb out{};
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) {
            const double value = std::min(65535.0, std::max(0.0, sensor[c] - tuning.black) * gain[c]) / 65535.0;
            out.c[r] += colors.matrix[r * 3 + c] / 1024.0 * value;
        }
        return out;
    }
};

void test_colors() {
    static_assert(csi_stride(1280u) == 2560u && csi_stride(1290u) % 64u == 0u);
    assert(tuning_of(SensorId::Ov5647) == &kOv5647Tuning && tuning_of(SensorId::Imx219) == &kImx219Tuning && !tuning_of(SensorId::Imx708));
    /* The table is the curve: it rises everywhere, and each step ends where the next point begins. */
    assert((kGamma.point[0] & 0xffffu) == 0u && (kGamma.point[32] & 0xffffu) == 40642u && (kGamma.point[48] & 0xffffu) == 54876u);
    for (uint32_t n = 0; n < 64u; ++n) {
        const uint32_t end = (kGamma.point[n] & 0xffffu) + (kGamma.point[n] >> 16);
        assert(kGamma.point[n] >> 16 > 0u && kGamma.point[n] >> 30 == 0u);
        assert(end == (n < 63u ? kGamma.point[n + 1u] & 0xffffu : 65535u));
    }

    Scene scene;
    std::minstd_rand dice(5u);
    std::uniform_real_distribution<double> any(0.02, 0.6);
    for (const Tuning *tuning : {&kOv5647Tuning, &kImx219Tuning}) {
        for (const uint32_t kelvin : {2700u, 3600u, 4500u, 5600u, 7500u}) {
            /* A third is gray, a quarter one large green area, and the rest is anything. */
            for (uint32_t row = 0; row < 9u; ++row) for (uint32_t column = 0; column < 16u; ++column) {
                const double gray = any(dice);
                Rgb &field = scene.field[row][column];
                if (column < 4u) field = {{0.05, 0.30, 0.08}};
                else if (dice() % 2u) field = {{gray, gray, gray}};
                else field = {{any(dice), any(dice), any(dice)}};
            }
            scene.field[0][8] = {{0.25, 0.25, 0.25}};
            scene.field[0][9] = {{0.40, 0.10, 0.08}};
            WhiteBalance white{};
            Measurement measured;
            scene.light(*tuning, kelvin, 0.6);
            assert(measure(scene.bytes(), 2560u, kWidth, kHeight, tuning->black, measured));
            for (uint32_t i = 0; i < 20u; ++i) white.update(*tuning, measured);
            assert(white.kelvin > kelvin * 9u / 10u && white.kelvin < kelvin * 11u / 10u);
            const Colors colors = white.colors(*tuning);
            assert(colors.red >= 1024u && colors.green >= 1024u && colors.blue >= 1024u);
            const Rgb gray = scene.shown(*tuning, colors, 0u, 8u), red = scene.shown(*tuning, colors, 0u, 9u);
            for (const double c : gray.c) assert(c / gray.c[1] > 0.92 && c / gray.c[1] < 1.08);
            assert(red.c[0] > red.c[1] * 3.0 && red.c[0] > red.c[2] * 3.0);
        }
    }

    /* A slow change of the light, and darkness, which says nothing about the color */
    WhiteBalance white{5000u, 0u};
    Measurement measured;
    scene.light(kOv5647Tuning, 3000u, 0.6);
    assert(measure(scene.bytes(), 2560u, kWidth, kHeight, 1024u, measured));
    white.update(kOv5647Tuning, measured);
    assert(white.kelvin > 4600u && white.kelvin < 5000u);
    scene.light(kOv5647Tuning, 3000u, 0.0);
    assert(measure(scene.bytes(), 2560u, kWidth, kHeight, 1024u, measured) && measured.all.green == 0u);
    const uint32_t before = white.kelvin;
    white.update(kOv5647Tuning, measured);
    assert(white.kelvin == before);
    /* Overexposed: no zone counts, the brightness does. */
    scene.light(kOv5647Tuning, 3000u, 100.0);
    assert(measure(scene.bytes(), 2560u, kWidth, kHeight, 1024u, measured));
    assert(measured.zone[4][8].green == 0u && measured.all.green > 60000u);
    assert(!measure(nullptr, 2560u, kWidth, kHeight, 1024u, measured) && !measure(scene.bytes(), 2552u, kWidth, kHeight, 1024u, measured));
    printf("[PASS] test_colors\n");
}

/* =========================================================================
 * Test (e): Automatic exposure
 * ========================================================================= */
void test_exposure() {
    const Tuning &tuning = kOv5647Tuning;
    const uint16_t frame_lines = kOv5647Mode.vts_default;
    const Colors plain{1024u, 1024u, 1024u, {}};
    assert(Exposure::brightness({1000u, 1000u, 1000u}, plain) == 1000u);
    assert(Exposure::brightness({500u, 1000u, 250u}, {2048u, 1024u, 4096u, {}}) == 1000u);
    /* The sensor answers with a delay of two pictures, and clips. One is a candle, the last the sun. */
    for (const double light : {0.001, 0.05, 0.4, 3.0, 30.0}) {
        Exposure exposure;
        exposure.reset(frame_lines);
        const auto seen = [&] {
            const double value = light * 13107.0 * exposure.lines * exposure.gain_x256 / (400.0 * 256.0);
            return static_cast<uint32_t>(value < 64511.0 ? value : 64511.0);
        };
        uint32_t changes = 0u;
        for (uint32_t i = 0; i < 60u; ++i) changes = exposure.update(seen(), tuning.brightness, frame_lines) ? i : changes;
        assert(changes < 45u);      /* six seconds at most */
        assert(exposure.lines >= Exposure::kShortest && exposure.lines <= frame_lines && exposure.gain_x256 <= Exposure::kMostGain);
        if (light > 0.01) assert(seen() > 11500u && seen() < 14700u);
        else assert(exposure.gain_x256 == Exposure::kMostGain);
        if (light > 0.3) assert(exposure.gain_x256 == 256u);       /* time before gain */
    }
    printf("[PASS] test_exposure\n");
}

/* The picture in the reader's hands must never be the next one to fill. */
void test_frame_ring() {
    CamFrameRing ring{};
    ring.start();
    assert(ring.filling == 0u && ring.newest == CamFrameRing::kNone);
    for (uint32_t frame = 0; frame < 200u; ++frame) {
        const uint32_t done = ring.filling;
        const uint32_t next = ring.complete();
        assert(ring.newest == done && next < CamFrameRing::kBuffers);
        assert(next != ring.newest && next != ring.reading);
        /* The reader takes a picture at uneven intervals, sometimes twice in a row. */
        if (frame % 5u == 0u || frame % 7u == 0u) {
            assert(ring.read() == done);
            assert(ring.filling != ring.reading);
        }
        if (frame == 100u) {
            ring.start();
            assert(ring.filling != ring.reading && ring.newest == CamFrameRing::kNone);
        }
    }
    printf("[PASS] test_frame_ring\n");
}

/* =========================================================================
 * Test (f): What macOS's camera service asks for
 * ========================================================================= */
void test_video_properties() {
    using namespace video;
    const Identity camera{"CAM0", "562E3416-A2C1-40BB-945E-EE025C376693", "A386C565-9AA0-47BB-8E99-56EF96016C3D"};
    Value value;
    const auto read = [&](uint32_t object, const char (&selector)[5], const char (&scope)[5] = "glob", uint32_t element = 0u) {
        return read_property(camera, {object, code(selector), code(scope), element}, value);
    };
    const auto is_object = [&](uint32_t id) { return value.count == 4u && !memcmp(value.bytes, &id, 4u); };

    static_assert(kConnection == 0x43566964u && code("2vuy") == 0x32767579u);
    assert(read(kDriver, "dev#") && is_object(kDevice));
    assert(read(kDevice, "stm#", "inpt") && is_object(kStream));
    assert(read(kDevice, "stm#", "outp") && value.count == 0u); /* must be empty, not missing */
    assert(read(kDevice, "ctrl") && value.count == 0u);
    assert(!read(kDevice, "stm#") && !read(kDevice, "zzzz") && !read(9u, "dev#") && !read(kDriver, "dev#", "glob", 1u));

    /* As IOCFSerialize writes the string "CAM0" in binary form */
    const uint8_t name[] = {0xd3, 0, 0, 0, 4, 0, 0, 0x89, 'C', 'A', 'M', '0'};
    for (const uint32_t object : {kDevice, kStream}) /* the host aborts without either */
        assert(read(object, "lnam") && value.count == sizeof name && !memcmp(value.bytes, name, sizeof name));
    Value padded;
    padded.count = 0u;
    padded.add("abc");
    assert(padded.count == 12u && padded.bytes[4] == 3u && padded.bytes[10] == 'c' && padded.bytes[11] == 0u);
    Name shown;
    shown.set(kOv5647Tuning.sensor, 1u);
    assert(!strcmp(shown.text, "Raspberry Pi Camera (OV5647, CAM1)"));
    shown.set("a name that is longer than any sensor has", 1u);
    assert(strlen(shown.text) == sizeof shown.text - 1u);
    assert(read(kDevice, "uid ") && value.count == 44u && read(kStream, "suid") && value.count == 44u);

    assert(read(kStream, "pfta") && value.count == 48u && !memcmp(value.bytes, &kFormat, 48u));
    assert(read(kStream, "pft ") && value.count == 48u && !memcmp(value.bytes, &kFormat, 48u));
    const double rate = 30.0;
    assert(!memcmp(&kFormat.frame_rate, &rate, 8u));
    printf("[PASS] test_video_properties\n");
}

void test_video_buffers() {
    using namespace video;
    Queue to_host{}, from_host{};
    Buffers buffers{};
    buffers.to_host = &to_host;
    buffers.from_host = &from_host;
    buffers.reset();
    const auto give_back = [&](uint32_t buffer) {
        from_host.entry[from_host.tail].buffer = buffer;
        from_host.tail = (from_host.tail + 1u) % Queue::kEntries;
    };
    /* Many rounds, so that both queues wrap around */
    for (uint32_t round = 0; round < 23u; ++round) {
        for (uint32_t i = 0; i < kPictures; ++i) {
            const uint32_t buffer = buffers.free();
            assert(buffer == i && buffers.send(buffer, 100u + i));
            const auto &entry = to_host.entry[to_host.head];
            assert(entry.buffer == i && entry.data_bytes == 100u + i && entry.control_bytes == kControlBytes);
            to_host.head = (to_host.head + 1u) % Queue::kEntries;
        }
        /* The host holds everything: nothing may be overwritten. */
        assert(buffers.free() == Buffers::kNone && buffers.reclaim() == 0u);
        give_back(2u);
        assert(buffers.reclaim() == 1u && buffers.free() == 2u);
        give_back(0u);
        give_back(3u);
        give_back(1u);
        assert(buffers.reclaim() == 3u && buffers.out == 0u && from_host.head == from_host.tail);
    }
    /* A host that reads nothing fills its queue, and one that writes nonsense changes nothing. */
    buffers.reset();
    for (uint32_t i = 0; i < kPictures; ++i) assert(buffers.send(i, 1u));
    assert(!buffers.send(0u, 1u));
    give_back(77u);
    assert(buffers.reclaim() == 0u && buffers.free() == Buffers::kNone);
    from_host.tail = 1000u;
    assert(buffers.reclaim() == 0u);
    printf("[PASS] test_video_buffers\n");
}

}  // namespace

int main() {
    test_dw_i2c_framing();
    test_sensor_probe_and_imx219();
    test_dphy_and_csi2();
    test_colors();
    test_exposure();
    test_frame_ring();
    test_video_properties();
    test_video_buffers();
    printf("[ALL PASS] RP1 CSI-2 camera host unit tests (8/8) succeeded!\n");
    return 0;
}
