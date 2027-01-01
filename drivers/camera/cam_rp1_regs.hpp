#pragma once
/* Raspberry Pi 5 (RP1) MIPI CSI-2 Camera register definitions,
 * Synopsys DesignWare I2C polling master, Synopsys D-PHY
 * programming, and multi-sensor auto-probe dispatch (IMX219, OV5647, IMX708 + DW9807,
 * IMX477, IMX296).
 *
 * Pure freestanding C++20 header with ZERO kernelcache dependencies so identical
 * code compiles in both the ARM64 macOS 27.2.1 kext (-mgeneral-regs-only) and
 * the host ASan/UBSan verification test suite.
 *
 * No code comes from Linux. Register offsets, pin functions, clock offsets, I2C addresses,
 * chip IDs, and D-PHY / CSI-2 bitfields were compared with raspberrypi/linux:
 *   - arch/arm64/boot/dts/broadcom/rp1.dtsi & bcm2712-rpi-5-b.dts
 *   - drivers/pinctrl/pinctrl-rp1.c
 *   - drivers/clk/clk-rp1.c
 *   - drivers/i2c/busses/i2c-designware-core.h
 *   - drivers/media/platform/raspberrypi/rp1-cfe/{dphy.c,csi2.c,cfe.c}
 *   - drivers/media/i2c/{imx219.c,ov5647.c,imx708.c,imx477.c,imx296.c}
 */

#include <stddef.h>
#include "../i2c/designware.hpp"
#include <stdint.h>

namespace pectin::cam {

/* =========================================================================
 * 1. RP1 Southbridge Peripheral Offsets (relative to RP1 BAR1 @ 0x1f00000000)
 * ========================================================================= */
inline constexpr uint32_t kNumCamPorts = 2u;

/* RP1 Clocks (rp1.dtsi: clocks_main @ 0x40018000 -> BAR1 + 0x18000) */
inline constexpr uint64_t kRp1ClocksOffset      = 0x018000ULL;
inline constexpr uint32_t kClkMipi0CfgCtrl      = 0x000c4u;
inline constexpr uint32_t kClkMipi0CfgDivInt    = 0x000c8u;
inline constexpr uint32_t kClkMipi0CfgSel       = 0x000d0u;
inline constexpr uint32_t kClkMipi1CfgCtrl      = 0x000d4u;
inline constexpr uint32_t kClkMipi1CfgDivInt    = 0x000d8u;
inline constexpr uint32_t kClkMipi1CfgSel       = 0x000e0u;
inline constexpr uint32_t kClkCtrlEnable        = 1u << 11;
inline constexpr uint32_t kClkCtrlAuxSrcShift   = 5u;
inline constexpr uint32_t kClkCtrlAuxSrcMask    = 0x1Fu << kClkCtrlAuxSrcShift;
inline constexpr uint32_t kRp1ClkSysHz          = 200000000u; /* rp1.dtsi clk_sys = 200 MHz */

/* RP1 Bank 2 GPIO / SYS_RIO / PADS (GPIO 34..53, verified from pinctrl-rp1.c & fan_rp1.cpp) */
inline constexpr uint64_t kRp1IoBank2Offset     = 0x0d8000ULL;
inline constexpr uint64_t kRp1SysRio2Offset     = 0x0e8000ULL;
inline constexpr uint64_t kRp1PadsBank2Offset   = 0x0f8000ULL;
inline constexpr uint32_t kRp1Bank2FirstGpio    = 34u;
inline constexpr uint32_t kRp1Bank2GpioCount    = 20u; /* GPIO 34..53 */

inline constexpr uint32_t kGpioCtrlFuncselMask  = 0x1Fu;
inline constexpr uint32_t kFuncselI2c6          = 3u; /* GPIO 38/39: a3 = i2c6 */
inline constexpr uint32_t kFuncselI2c4          = 2u; /* GPIO 40/41: a2 = i2c4 (a3 = spi6) */
inline constexpr uint32_t kFuncselSysRio        = 5u; /* a5 = SYS_RIO (GPIO) */

inline constexpr uint32_t kRioOut               = 0x00u;
inline constexpr uint32_t kRioOe                = 0x04u;
inline constexpr uint32_t kRioSetAlias          = 0x2000u;
inline constexpr uint32_t kRioClrAlias          = 0x3000u;

/* RP1 Pads Bank 2 register bits (rp1-peripherals / pinctrl-rp1.c) */
inline constexpr uint32_t kPadOutDisable        = 1u << 7;
inline constexpr uint32_t kPadInputEnable       = 1u << 6;
inline constexpr uint32_t kPadDriveMask         = 3u << 4;
inline constexpr uint32_t kPadDrive4mA          = 1u << 4;
inline constexpr uint32_t kPadPullUpEnable      = 1u << 3;
inline constexpr uint32_t kPadPullDownEnable    = 1u << 2;
inline constexpr uint32_t kPadSchmittEnable     = 1u << 1;

inline constexpr uint32_t bank2_gpio_ctrl_off(uint32_t gpio) noexcept {
    return (gpio - kRp1Bank2FirstGpio) * 8u + 4u;
}
inline constexpr uint32_t bank2_pad_off(uint32_t gpio) noexcept {
    return 0x04u + (gpio - kRp1Bank2FirstGpio) * 4u;
}
inline constexpr uint32_t bank2_rio_bit(uint32_t gpio) noexcept {
    return 1u << (gpio - kRp1Bank2FirstGpio);
}

/* Dual-port Pi 5 CAM0 & CAM1 hardware configuration (rp1.dtsi + bcm2712-rpi-5-b.dts) */
struct CamPortConfig {
    uint32_t port_index;
    const char *name;
    uint32_t power_gpio;       /* cam0_reg=GPIO34, cam1_reg=GPIO46 (enable-active-high) */
    uint32_t i2c_sda_gpio;     /* CAM0=GPIO38 (i2c6), CAM1=GPIO40 (i2c4) */
    uint32_t i2c_scl_gpio;     /* CAM0=GPIO39 (i2c6), CAM1=GPIO41 (i2c4) */
    uint32_t i2c_funcsel;      /* i2c6 or i2c4 on these pins */
    uint64_t i2c_offset;       /* rp1_i2c6=0x088000, rp1_i2c4=0x080000 */
    uint64_t csi2_offset;      /* rp1_csi0=0x110000, rp1_csi1=0x128000 */
    uint64_t dphy_offset;      /* rp1_csi0=0x114000, rp1_csi1=0x12c000 */
    uint64_t mipicfg_offset;   /* rp1_csi0=0x120000, rp1_csi1=0x138000 */
    uint64_t pisp_fe_offset;   /* rp1_csi0=0x124000, rp1_csi1=0x13c000 */
    uint32_t clk_ctrl_off;     /* CLK_MIPI0_CFG_CTRL / CLK_MIPI1_CFG_CTRL */
    uint32_t clk_div_int_off;  /* CLK_MIPI0_CFG_DIV_INT / CLK_MIPI1_CFG_DIV_INT */
    uint32_t clk_sel_off;      /* CLK_MIPI0_CFG_SEL / CLK_MIPI1_CFG_SEL */
    uint32_t rp1_irq;          /* 47 (CSI0), 48 (CSI1) */
};

inline constexpr CamPortConfig kCamPorts[kNumCamPorts] = {
    {
        0u, "CAM0",
        34u, 38u, 39u, kFuncselI2c6,
        0x088000ULL, /* rp1_i2c6 (i2c_csi_dsi0) */
        0x110000ULL, /* rp1_csi0 CSI2 DMA */
        0x114000ULL, /* rp1_csi0 DW D-PHY / CSI Host */
        0x120000ULL, /* rp1_csi0 MIPICFG */
        0x124000ULL, /* rp1_csi0 PiSP FE */
        kClkMipi0CfgCtrl, kClkMipi0CfgDivInt, kClkMipi0CfgSel,
        47u,
    },
    {
        1u, "CAM1",
        46u, 40u, 41u, kFuncselI2c4,
        0x080000ULL, /* rp1_i2c4 (i2c_csi_dsi1) */
        0x128000ULL, /* rp1_csi1 CSI2 DMA */
        0x12c000ULL, /* rp1_csi1 DW D-PHY / CSI Host */
        0x138000ULL, /* rp1_csi1 MIPICFG */
        0x13c000ULL, /* rp1_csi1 PiSP FE */
        kClkMipi1CfgCtrl, kClkMipi1CfgDivInt, kClkMipi1CfgSel,
        48u,
    },
};

/* =========================================================================
 * 2. Synopsys DesignWare I2C Master (drivers/i2c/busses/i2c-designware-core.h)
 * ========================================================================= */
using namespace pectin::i2c;

enum class I2cStatus : uint32_t {
    Ok = 0,
    BusNotReady = 1,
    InvalidArg = 2,
    TxAbort = 3,
    Timeout = 4,
};

/* Pure freestanding DesignWare I2C polling master templated on a register bus:
 *   Bus must provide: uint32_t rd32(uint32_t off) const; void wr32(uint32_t off, uint32_t val);
 *   DelayUs must be callable as delay_us(uint32_t us).
 */
template <typename Bus, typename DelayUs>
class DwI2cMaster {
  public:
    DwI2cMaster(Bus &bus, DelayUs delay_us, uint32_t ic_clk_hz = kRp1ClkSysHz) noexcept
        : bus_(bus), delay_us_(delay_us), ic_clk_hz_(ic_clk_hz) {}

    bool init(bool fast_mode = false) noexcept {
        if (!disable()) return false;
        const auto ss = compute_dw_i2c_timing(ic_clk_hz_, false);
        const auto fs = compute_dw_i2c_timing(ic_clk_hz_, true);
        const uint32_t con = kDwConMaster | kDwConSlaveDisable | kDwConRestartEn |
                             (fast_mode ? kDwConSpeedFast : kDwConSpeedStd);
        bus_.wr32(kDwIcIntrMask, 0u);
        bus_.wr32(kDwIcCon, con);
        bus_.wr32(kDwIcSsSclHcnt, ss.hcnt);
        bus_.wr32(kDwIcSsSclLcnt, ss.lcnt);
        bus_.wr32(kDwIcFsSclHcnt, fs.hcnt);
        bus_.wr32(kDwIcFsSclLcnt, fs.lcnt);
        bus_.wr32(kDwIcFsSpklen, fs.spklen);
        bus_.wr32(kDwIcSdaHold, fs.sda_hold);
        (void)bus_.rd32(kDwIcClrIntr);
        last_abrt_source_ = 0u;
        cur_addr_ = 0xFFu;
        fast_mode_ = fast_mode;
        return true;
    }

    uint32_t last_abort_source() const noexcept { return last_abrt_source_; }

    /* Raw combined write-then-read transaction (repeated START if both wr_len & rd_len > 0). */
    I2cStatus xfer(uint8_t addr7, const uint8_t *wr, size_t wr_len,
                   uint8_t *rd, size_t rd_len) noexcept {
        if (addr7 > 0x7Fu || (wr_len == 0u && rd_len == 0u)) return I2cStatus::InvalidArg;
        if ((wr_len > 0u && !wr) || (rd_len > 0u && !rd)) return I2cStatus::InvalidArg;

        if (!select_target(addr7)) return I2cStatus::BusNotReady;
        (void)bus_.rd32(kDwIcClrIntr);
        last_abrt_source_ = 0u;

        /* Write phase */
        for (size_t i = 0; i < wr_len; ++i) {
            if (!wait_tx_not_full()) {
                const I2cStatus st = check_abort_or_timeout();
                recover();
                return st;
            }
            uint32_t cmd = static_cast<uint32_t>(wr[i]);
            if (rd_len == 0u && i + 1u == wr_len) cmd |= kDwCmdStop;
            bus_.wr32(kDwIcDataCmd, cmd);
        }

        /* Read phase */
        size_t rx_issued = 0u;
        size_t rx_done = 0u;
        uint32_t spin = 0u;
        while (rx_done < rd_len) {
            if (bus_.rd32(kDwIcRawIntrStat) & kDwIntrTxAbrt) {
                last_abrt_source_ = bus_.rd32(kDwIcTxAbrtSource);
                (void)bus_.rd32(kDwIcClrTxAbrt);
                recover();
                return I2cStatus::TxAbort;
            }
            if (rx_issued < rd_len && (bus_.rd32(kDwIcStatus) & kDwStatusTfnf)) {
                uint32_t cmd = kDwCmdRead;
                if (rx_issued == 0u && wr_len > 0u) cmd |= kDwCmdRestart;
                if (rx_issued + 1u == rd_len) cmd |= kDwCmdStop;
                bus_.wr32(kDwIcDataCmd, cmd);
                ++rx_issued;
            }
            if (bus_.rd32(kDwIcStatus) & kDwStatusRfne) {
                rd[rx_done++] = static_cast<uint8_t>(bus_.rd32(kDwIcDataCmd) & 0xFFu);
                spin = 0u;
            } else {
                delay_us_(10u);
                if (++spin > 2500u) { /* 25 ms bounded timeout */
                    const I2cStatus st = check_abort_or_timeout();
                    recover();
                    return st;
                }
            }
        }

        /* Wait for TX FIFO drain + master idle */
        if (!wait_idle()) {
            const I2cStatus st = check_abort_or_timeout();
            recover();
            return st;
        }
        if (bus_.rd32(kDwIcRawIntrStat) & kDwIntrTxAbrt) {
            last_abrt_source_ = bus_.rd32(kDwIcTxAbrtSource);
            (void)bus_.rd32(kDwIcClrTxAbrt);
            return I2cStatus::TxAbort;
        }
        return I2cStatus::Ok;
    }

    /* 16-bit big-endian register address -> 8-bit value write/read (IMX219/477/708/296/OV5647) */
    I2cStatus write_reg16_u8(uint8_t addr7, uint16_t reg, uint8_t val) noexcept {
        const uint8_t buf[3] = {
            static_cast<uint8_t>((reg >> 8) & 0xFFu),
            static_cast<uint8_t>(reg & 0xFFu),
            val,
        };
        return xfer(addr7, buf, 3u, nullptr, 0u);
    }

    I2cStatus write_reg16_u16be(uint8_t addr7, uint16_t reg, uint16_t val) noexcept {
        const uint8_t buf[4] = {
            static_cast<uint8_t>((reg >> 8) & 0xFFu),
            static_cast<uint8_t>(reg & 0xFFu),
            static_cast<uint8_t>((val >> 8) & 0xFFu),
            static_cast<uint8_t>(val & 0xFFu),
        };
        return xfer(addr7, buf, 4u, nullptr, 0u);
    }

    I2cStatus read_reg16_u8(uint8_t addr7, uint16_t reg, uint8_t &out) noexcept {
        const uint8_t wbuf[2] = {
            static_cast<uint8_t>((reg >> 8) & 0xFFu),
            static_cast<uint8_t>(reg & 0xFFu),
        };
        return xfer(addr7, wbuf, 2u, &out, 1u);
    }

    I2cStatus read_reg16_u16be(uint8_t addr7, uint16_t reg, uint16_t &out) noexcept {
        const uint8_t wbuf[2] = {
            static_cast<uint8_t>((reg >> 8) & 0xFFu),
            static_cast<uint8_t>(reg & 0xFFu),
        };
        uint8_t rbuf[2] = {0u, 0u};
        const I2cStatus st = xfer(addr7, wbuf, 2u, rbuf, 2u);
        if (st == I2cStatus::Ok) {
            out = static_cast<uint16_t>((static_cast<uint16_t>(rbuf[0]) << 8) | rbuf[1]);
        }
        return st;
    }

    I2cStatus read_reg16_u16le(uint8_t addr7, uint16_t reg, uint16_t &out) noexcept {
        const uint8_t wbuf[2] = {
            static_cast<uint8_t>((reg >> 8) & 0xFFu),
            static_cast<uint8_t>(reg & 0xFFu),
        };
        uint8_t rbuf[2] = {0u, 0u};
        const I2cStatus st = xfer(addr7, wbuf, 2u, rbuf, 2u);
        if (st == I2cStatus::Ok) {
            out = static_cast<uint16_t>((static_cast<uint16_t>(rbuf[1]) << 8) | rbuf[0]);
        }
        return st;
    }

    /* 8-bit register address -> 8-bit value write/read (DW9807 VCM, EEPROMs, etc.) */
    I2cStatus write_reg8_u8(uint8_t addr7, uint8_t reg, uint8_t val) noexcept {
        const uint8_t buf[2] = {reg, val};
        return xfer(addr7, buf, 2u, nullptr, 0u);
    }

    I2cStatus read_reg8_u8(uint8_t addr7, uint8_t reg, uint8_t &out) noexcept {
        return xfer(addr7, &reg, 1u, &out, 1u);
    }

  private:
    bool disable() noexcept {
        bus_.wr32(kDwIcEnable, 0u);
        for (uint32_t i = 0; i < 100u; ++i) {
            if ((bus_.rd32(kDwIcEnableStatus) & 1u) == 0u) return true;
            delay_us_(25u);
        }
        return false;
    }

    bool enable() noexcept {
        bus_.wr32(kDwIcEnable, 1u);
        for (uint32_t i = 0; i < 100u; ++i) {
            if ((bus_.rd32(kDwIcEnableStatus) & 1u) != 0u) return true;
            delay_us_(25u);
        }
        return false;
    }

    bool select_target(uint8_t addr7) noexcept {
        if (cur_addr_ == addr7 && (bus_.rd32(kDwIcEnableStatus) & 1u) != 0u) return true;
        if (!disable()) return false;
        bus_.wr32(kDwIcTar, static_cast<uint32_t>(addr7) & 0x7Fu);
        if (!enable()) return false;
        cur_addr_ = addr7;
        return true;
    }

    bool wait_tx_not_full() noexcept {
        for (uint32_t i = 0; i < 2000u; ++i) {
            if (bus_.rd32(kDwIcRawIntrStat) & kDwIntrTxAbrt) return false;
            if (bus_.rd32(kDwIcStatus) & kDwStatusTfnf) return true;
            delay_us_(10u);
        }
        return false;
    }

    bool wait_idle() noexcept {
        for (uint32_t i = 0; i < 3000u; ++i) {
            if (bus_.rd32(kDwIcRawIntrStat) & kDwIntrTxAbrt) return false;
            const uint32_t st = bus_.rd32(kDwIcStatus);
            if ((st & kDwStatusTfe) != 0u && (st & (kDwStatusActivity | kDwStatusMstAct)) == 0u) {
                return true;
            }
            delay_us_(10u);
        }
        return false;
    }

    I2cStatus check_abort_or_timeout() noexcept {
        if (bus_.rd32(kDwIcRawIntrStat) & kDwIntrTxAbrt) {
            last_abrt_source_ = bus_.rd32(kDwIcTxAbrtSource);
            (void)bus_.rd32(kDwIcClrTxAbrt);
            return I2cStatus::TxAbort;
        }
        return I2cStatus::Timeout;
    }

    void recover() noexcept {
        const uint32_t saved_abrt = last_abrt_source_;
        (void)disable();
        (void)bus_.rd32(kDwIcClrIntr);
        cur_addr_ = 0xFFu;
        (void)init(fast_mode_);
        last_abrt_source_ = saved_abrt;
    }

    Bus &bus_;
    DelayUs delay_us_;
    uint32_t ic_clk_hz_;
    uint32_t last_abrt_source_ = 0u;
    uint8_t cur_addr_ = 0xFFu;
    bool fast_mode_ = false;
};

/* =========================================================================
 * 3. RP1 Synopsys DesignWare MIPI D-PHY (rp1-cfe/dphy.c)
 * ========================================================================= */
inline constexpr uint32_t kDphyVersion          = 0x000u;
inline constexpr uint32_t kDphyNLanes           = 0x004u;
inline constexpr uint32_t kDphyResetN           = 0x008u;
inline constexpr uint32_t kDphyPhyShutdownZ     = 0x040u;
inline constexpr uint32_t kDphyDphyRstZ         = 0x044u;
inline constexpr uint32_t kDphyPhyRx            = 0x048u;
inline constexpr uint32_t kDphyPhyStopState     = 0x04cu;
inline constexpr uint32_t kDphyPhyTstCtrl0      = 0x050u;
inline constexpr uint32_t kDphyPhyTstCtrl1      = 0x054u;

inline constexpr uint32_t kDphyTstCtrl0Clr      = 1u << 0;
inline constexpr uint32_t kDphyTstCtrl0Clk      = 1u << 1;
inline constexpr uint32_t kDphyTstCtrl1TestEn   = 1u << 16;

/* The receiver has to know roughly how fast a lane is. The codes and the way to write them are in
 * the manual of Microchip's SAMA7D65, which has the same Synopsys receiver ("High-Speed Frequency
 * Range Control Operation"). */
inline constexpr uint8_t kDphyLaneSpeed         = 0x44u;
inline constexpr uint8_t kDphy400To449Mbps      = 0x0cu;
inline constexpr uint8_t kDphy900To949Mbps      = 0x14u;

/* Write a register behind the test bus of the receiver. */
template <typename Bus, typename DelayUs>
inline uint8_t dphy_test_transaction(Bus &dphy, DelayUs delay_us, uint8_t reg, uint8_t data) noexcept {
    /* 1. Drive TESTCLK high, TESTEN low, present address byte */
    dphy.wr32(kDphyPhyTstCtrl0, kDphyTstCtrl0Clk);
    dphy.wr32(kDphyPhyTstCtrl1, static_cast<uint32_t>(reg));
    /* 2. Assert TESTEN = 1, latch address on falling edge of TESTCLK */
    dphy.wr32(kDphyPhyTstCtrl1, kDphyTstCtrl1TestEn | static_cast<uint32_t>(reg));
    delay_us(1u);
    dphy.wr32(kDphyPhyTstCtrl0, 0u);
    delay_us(1u);
    /* 3. Deassert TESTEN = 0, present data byte, latch on rising edge of TESTCLK */
    dphy.wr32(kDphyPhyTstCtrl1, static_cast<uint32_t>(data));
    delay_us(1u);
    dphy.wr32(kDphyPhyTstCtrl0, kDphyTstCtrl0Clk);
    delay_us(1u);
    const uint8_t readback = static_cast<uint8_t>((dphy.rd32(kDphyPhyTstCtrl1) >> 8) & 0xFFu);
    dphy.wr32(kDphyPhyTstCtrl0, 0u);
    return readback;
}

/* Start the receiver from reset, with the sensor still in standby. */
template <typename Bus, typename DelayUs>
inline bool dphy_start_rx(Bus &dphy, DelayUs delay_us, uint32_t active_lanes,
                          uint8_t speed) noexcept {
    if (active_lanes == 0u || active_lanes > 4u) return false;

    /* Keep the receiver isolated while changing lane count and clock range.
     * Each control edge needs its own settling interval before the next edge. */
    auto settle = [&](uint32_t reg, uint32_t value, uint32_t us) {
        dphy.wr32(reg, value);
        delay_us(us);
    };
    dphy.wr32(kDphyResetN, 0);
    dphy.wr32(kDphyPhyShutdownZ, 0);
    dphy.wr32(kDphyDphyRstZ, 0);
    settle(kDphyPhyTstCtrl0, kDphyTstCtrl0Clr, 5);
    settle(kDphyPhyTstCtrl0, 0, 5);
    dphy.wr32(kDphyNLanes, active_lanes - 1);
    dphy_test_transaction(dphy, delay_us, kDphyLaneSpeed, speed);

    settle(kDphyPhyShutdownZ, 1, 15);
    settle(kDphyDphyRstZ, 1, 15);
    settle(kDphyResetN, 0xffffffffu, 20);
    return true;
}

template <typename Bus>
inline void dphy_stop_rx(Bus &dphy) noexcept {
    dphy.wr32(kDphyResetN, 0u);
    dphy.wr32(kDphyDphyRstZ, 0u);
    dphy.wr32(kDphyPhyShutdownZ, 0u);
}

/* =========================================================================
 * 4. RP1 MIPICFG & CSI-2 DMA Receiver (rp1-cfe/cfe.c & rp1-cfe/csi2.c)
 * ========================================================================= */
/* MIPICFG registers */
inline constexpr uint32_t kMipiCfgCfg           = 0x004u;
inline constexpr uint32_t kMipiCfgIntr          = 0x028u;
inline constexpr uint32_t kMipiCfgInte          = 0x02cu;
inline constexpr uint32_t kMipiCfgIntf          = 0x030u;
inline constexpr uint32_t kMipiCfgInts          = 0x034u;
inline constexpr uint32_t kMipiCfgSelCsi        = 1u << 0;
inline constexpr uint32_t kMipiCfgIntCsiDma     = 1u << 0;
inline constexpr uint32_t kMipiCfgIntCsiHost    = 1u << 2;

/* CSI-2 global registers (verified against drivers/media/platform/raspberrypi/rp1-cfe/csi2.c) */
inline constexpr uint32_t kCsi2Status           = 0x000u;
inline constexpr uint32_t kCsi2Qos              = 0x004u;
inline constexpr uint32_t kCsi2DiscardsOverflow = 0x008u;
inline constexpr uint32_t kCsi2DiscardsInactive = 0x00cu;
inline constexpr uint32_t kCsi2DiscardsUnmatch  = 0x010u; /* [31:24]=last unmatched VC/DT, [23:0]=count */
inline constexpr uint32_t kCsi2DiscardsLenLim   = 0x014u;
inline constexpr uint32_t kCsi2LlevPanic0       = 0x018u;
inline constexpr uint32_t kCsi2LlevPanic1       = 0x01cu;
inline constexpr uint32_t kCsi2IrqMask          = 0x020u;
inline constexpr uint32_t kCsi2Ctrl             = 0x024u;
inline constexpr uint32_t kCsi2CtrlEopIsEol     = 1u << 0;

/* CSI2_IRQ_MASK error interrupt enable bits (rp1-cfe/csi2.c) */
inline constexpr uint32_t kCsi2IrqMaskOverflow        = 1u << 0;
inline constexpr uint32_t kCsi2IrqMaskDiscardOverflow = 1u << 1;
inline constexpr uint32_t kCsi2IrqMaskDiscardLenLim   = 1u << 2;
inline constexpr uint32_t kCsi2IrqMaskDiscardUnmatch  = 1u << 3;
inline constexpr uint32_t kCsi2IrqMaskDiscardInactive = 1u << 4;
inline constexpr uint32_t kCsi2IrqMaskAll             = 0x1Fu;

/* CSI2_STATUS per-channel & global IRQ bits (ch = 0..3) */
inline constexpr uint32_t csi2_status_irq_fs(uint32_t ch) noexcept     { return 1u << (0u + ch); }
inline constexpr uint32_t csi2_status_irq_fe(uint32_t ch) noexcept     { return 1u << (4u + ch); }
inline constexpr uint32_t csi2_status_irq_fe_ack(uint32_t ch) noexcept { return 1u << (8u + ch); }
inline constexpr uint32_t csi2_status_irq_le(uint32_t ch) noexcept     { return 1u << (12u + ch); }
inline constexpr uint32_t csi2_status_irq_le_ack(uint32_t ch) noexcept { return 1u << (16u + ch); }
inline constexpr uint32_t kCsi2StatusIrqOverflow        = 1u << 20;
inline constexpr uint32_t kCsi2StatusIrqDiscardOverflow = 1u << 21;
inline constexpr uint32_t kCsi2StatusIrqDiscardLenLim   = 1u << 22;
inline constexpr uint32_t kCsi2StatusIrqDiscardUnmatch  = 1u << 23;
inline constexpr uint32_t kCsi2StatusIrqDiscardInactive = 1u << 24;
inline constexpr uint32_t csi2_status_irq_ch_mask(uint32_t ch) noexcept {
    return csi2_status_irq_fs(ch) | csi2_status_irq_fe(ch) | csi2_status_irq_fe_ack(ch) |
           csi2_status_irq_le(ch) | csi2_status_irq_le_ack(ch);
}

/* CSI-2 per-channel registers (ch = 0..3, stride 0x40) */
inline constexpr uint32_t csi2_ch_ctrl(uint32_t ch) noexcept       { return ch * 0x40u + 0x28u; }
inline constexpr uint32_t csi2_ch_addr0(uint32_t ch) noexcept      { return ch * 0x40u + 0x2cu; }
inline constexpr uint32_t csi2_ch_stride(uint32_t ch) noexcept     { return ch * 0x40u + 0x30u; }
inline constexpr uint32_t csi2_ch_length(uint32_t ch) noexcept     { return ch * 0x40u + 0x34u; }
inline constexpr uint32_t csi2_ch_debug(uint32_t ch) noexcept      { return ch * 0x40u + 0x38u; }
inline constexpr uint32_t csi2_ch_addr1(uint32_t ch) noexcept      { return ch * 0x40u + 0x3cu; }
inline constexpr uint32_t csi2_ch_frame_size(uint32_t ch) noexcept { return ch * 0x40u + 0x40u; }
inline constexpr uint32_t csi2_ch_comp_ctrl(uint32_t ch) noexcept  { return ch * 0x40u + 0x44u; }

/* MIPI CSI-2 Data Types */
inline constexpr uint8_t kMipiDtRaw8  = 0x2Au;
inline constexpr uint8_t kMipiDtRaw10 = 0x2Bu;
inline constexpr uint8_t kMipiDtRaw12 = 0x2Cu;

/* Only VC0, packed lines and explicit re-arming are used by the capture ring. Each pixel is
 * stored in the upper bits of 16, as the camera processor reads it (CSI2_MODE_REMAP in Linux).
 * The CSI-2 packet type occupies bits 12:7. Request only the end-acknowledge event,
 * which comes once per picture when all of it is in memory. As in rp1-cfe/csi2.c, the
 * plain end event doesn't count as a finished picture. */
inline constexpr uint32_t csi2_capture_word(uint8_t packet_type) noexcept {
    constexpr uint32_t frame_events = 4u << 13;
    constexpr uint32_t packed_dma = (1u << 29) | 1u, store_16_bits = 1u << 1;
    return packed_dma | store_16_bits | frame_events | ((packet_type & 63u) << 7);
}

/* Program 16-byte aligned 64-bit RP1 DMA address (ADDR1 upper first, ADDR0 lower latches!). */
template <typename Bus>
inline void csi2_program_dma_buffer(Bus &csi2, uint32_t ch, uint64_t rp1_dma_addr,
                                    uint32_t stride_bytes, uint32_t size_bytes) noexcept {
    csi2.wr32(csi2_ch_stride(ch), stride_bytes >> 4);
    csi2.wr32(csi2_ch_length(ch), size_bytes >> 4);
    csi2.wr32(csi2_ch_addr1(ch), static_cast<uint32_t>(rp1_dma_addr >> 36));
    csi2.wr32(csi2_ch_addr0(ch), static_cast<uint32_t>((rp1_dma_addr >> 4) & 0xFFFFFFFFu));
}

/* A stopped receiver must have no DMA destination pending. FORCE disables
 * capture. The channel shutdown sequence commits two zero low addresses.
 * Keep the two MMIO transactions distinct. */
template <typename Bus>
inline void csi2_stop_channel(Bus &csi2, uint32_t ch) noexcept {
    constexpr uint32_t force_idle = 1u << 3;
    csi2.wr32(csi2_ch_ctrl(ch), force_idle);
    for (unsigned latch = 0; latch < 2; ++latch)
        csi2.wr32(csi2_ch_addr0(ch), 0);
}

/* Start a CSI-2 channel and latch its configuration by arming the initial DMA buffer
 * AFTER writing CSI2_CH_CTRL (required by RP1 CSI2AXI shadow-register latching!). */
template <typename Bus>
inline uint32_t csi2_start_channel_and_arm(Bus &csi2, uint32_t ch, uint8_t dt,
                                           uint32_t width, uint32_t height, uint64_t rp1_dma_addr,
                                           uint32_t stride_bytes, uint32_t size_bytes) noexcept {
    csi2.wr32(csi2_ch_comp_ctrl(ch), 0u);
    csi2.wr32(csi2_ch_frame_size(ch), (height << 16) | (width & 0xFFFFu));
    const uint32_t ctrl = csi2_capture_word(dt);
    csi2.wr32(csi2_ch_ctrl(ch), ctrl);
    csi2_program_dma_buffer(csi2, ch, rp1_dma_addr, stride_bytes, size_bytes);
    return ctrl;
}

/* =========================================================================
 * 5. Multi-Sensor Auto-Probe Table (All 5 Official Raspberry Pi Cameras)
 * ========================================================================= */
enum class SensorId : uint32_t {
    None   = 0,
    Imx219 = 1, /* Pi Camera Module v2 / v2.1 (8 MP) */
    Ov5647 = 2, /* Pi Camera Module v1 / v1.3 (5 MP) */
    Imx708 = 3, /* Pi Camera Module 3 (12 MP + DW9807 AF VCM) */
    Imx477 = 4, /* Pi High Quality Camera (12.3 MP) */
    Imx296 = 5, /* Pi Global Shutter Camera (1.6 MP) */
};

enum class SensorReadOrder : uint8_t {
    BigEndian16 = 0,
    LittleEndian16 = 1,
};

struct CamModeSpec {
    const char *name;
    uint16_t width;
    uint16_t height;
    uint16_t fps;
    uint16_t crop_left;      /* sensor array offset from active area */
    uint16_t crop_top;
    uint16_t crop_width;
    uint16_t crop_height;
    uint8_t bin_h;           /* IMX219: 0=none, 1=2x2, 3=2x2 analog */
    uint8_t bin_v;
    uint16_t line_length_pck;
    uint16_t vts_default;
    uint8_t mipi_dt;         /* 0x2b = RAW10, 0x2c = RAW12 */
    uint8_t bpp;             /* 10 or 12 */
};

/* Each pixel takes 16 bits, each line a multiple of 64 bytes. */
inline constexpr uint32_t csi_stride(uint32_t width) noexcept { return (width * 2u + 63u) & ~63u; }

struct SensorProbeEntry {
    SensorId id;
    const char *name;
    const char *model_label;
    uint8_t i2c_addr;
    uint16_t chip_id_reg;
    SensorReadOrder id_order;
    uint16_t id_mask;
    uint16_t id_shift;
    uint16_t expected_id;
    uint8_t vcm_i2c_addr;    /* 0x0c for DW9807 on IMX708, 0 otherwise */
    uint8_t mipi_lanes;
    uint32_t link_freq_mhz;  /* each lane sends two bits per period */
    uint8_t lane_speed;      /* kDphy..., 0 for sensors without a mode */
    uint8_t default_dt;
    bool full_mode_init_ready;
};

inline constexpr SensorProbeEntry kSensorProbeTable[] = {
    {
        SensorId::Imx219, "imx219", "Raspberry Pi Camera Module v2 (IMX219)",
        0x10u, 0x0000u, SensorReadOrder::BigEndian16, 0xFFFFu, 0u, 0x0219u,
        0x00u, 2u, 456u, kDphy900To949Mbps, kMipiDtRaw10, true,
    },
    {
        SensorId::Ov5647, "ov5647", "Raspberry Pi Camera Module v1 (OV5647)",
        0x36u, 0x300Au, SensorReadOrder::BigEndian16, 0xFFFFu, 0u, 0x5647u,
        0x00u, 2u, 221u, kDphy400To449Mbps, kMipiDtRaw10, true,
    },
    {
        SensorId::Imx708, "imx708", "Raspberry Pi Camera Module 3 (IMX708)",
        0x1Au, 0x0016u, SensorReadOrder::BigEndian16, 0xFFFFu, 0u, 0x0708u,
        0x0Cu /* DW9807 VCM */, 2u, 450u, 0u, kMipiDtRaw10, false, /* probe + VCM verified */
    },
    {
        SensorId::Imx477, "imx477", "Raspberry Pi HQ Camera (IMX477)",
        0x1Au, 0x0016u, SensorReadOrder::BigEndian16, 0xFFFFu, 0u, 0x0477u,
        0x00u, 2u, 450u, 0u, kMipiDtRaw12, false, /* probe verified */
    },
    {
        SensorId::Imx296, "imx296", "Raspberry Pi Global Shutter Camera (IMX296)",
        0x1Au, 0x3148u, SensorReadOrder::LittleEndian16, 0x01FFu, 6u, 296u,
        0x00u, 1u, 594u, 0u, kMipiDtRaw10, false, /* probe verified (BIT(15) = mono flag) */
    },
};

/* =========================================================================
 * 6. Sony IMX219 Register Map, Mode Tables & Exposure/Gain Math (imx219.c)
 * ========================================================================= */
inline constexpr uint8_t  kImx219I2cAddr         = 0x10u;
inline constexpr uint16_t kImx219RegChipId       = 0x0000u;
inline constexpr uint16_t kImx219RegModeSelect   = 0x0100u; /* 0=standby, 1=stream */
inline constexpr uint16_t kImx219RegCsiLaneMode  = 0x0114u; /* 0x01=2-lane, 0x03=4-lane */
inline constexpr uint16_t kImx219RegExckFreq     = 0x012au; /* 16-bit: (MHz << 8) */
inline constexpr uint16_t kImx219RegAnalogGain   = 0x0157u; /* 8-bit: 0..232 */
inline constexpr uint16_t kImx219RegDigitalGain  = 0x0158u; /* 16-bit: 0x0100 = 1.0x */
inline constexpr uint16_t kImx219RegExposure     = 0x015au; /* 16-bit coarse integration lines */
inline constexpr uint16_t kImx219RegFrmLengthA   = 0x0160u; /* 16-bit VTS */
inline constexpr uint16_t kImx219RegLineLengthA  = 0x0162u; /* 16-bit HTS (3448) */
inline constexpr uint16_t kImx219RegXAddStaA     = 0x0164u;
inline constexpr uint16_t kImx219RegXAddEndA     = 0x0166u;
inline constexpr uint16_t kImx219RegYAddStaA     = 0x0168u;
inline constexpr uint16_t kImx219RegYAddEndA     = 0x016au;
inline constexpr uint16_t kImx219RegXOutputSize  = 0x016cu;
inline constexpr uint16_t kImx219RegYOutputSize  = 0x016eu;
inline constexpr uint16_t kImx219RegOrientation  = 0x0172u; /* bit0=HFLIP, bit1=VFLIP */
inline constexpr uint16_t kImx219RegBinningH     = 0x0174u;
inline constexpr uint16_t kImx219RegBinningV     = 0x0175u;
inline constexpr uint16_t kImx219RegCsiDataFmtA  = 0x018cu; /* 0x0a0a = RAW10, 0x0808 = RAW8 */
inline constexpr uint16_t kImx219RegVtpxckDiv    = 0x0301u;
inline constexpr uint16_t kImx219RegVtsyckDiv    = 0x0303u;
inline constexpr uint16_t kImx219RegPrepllVtDiv  = 0x0304u;
inline constexpr uint16_t kImx219RegPrepllOpDiv  = 0x0305u;
inline constexpr uint16_t kImx219RegPllVtMpy     = 0x0306u; /* 16-bit */
inline constexpr uint16_t kImx219RegOppxckDiv    = 0x0309u;
inline constexpr uint16_t kImx219RegOpsyckDiv    = 0x030bu;
inline constexpr uint16_t kImx219RegPllOpMpy     = 0x030cu; /* 16-bit */
inline constexpr uint16_t kImx219RegTpMode       = 0x0600u; /* 16-bit: 0=off, 2=color bars */
inline constexpr uint16_t kImx219RegTpWidth      = 0x0624u;
inline constexpr uint16_t kImx219RegTpHeight     = 0x0626u;

inline constexpr uint16_t kImx219LineLength      = 3448u; /* Verified from imx219.c */
inline constexpr uint32_t kImx219PixelRateHz     = 182400000u; /* 24 MHz / 3 * 57 / 5 * 2 = 182.4 MHz */
inline constexpr uint16_t kImx219ExposureMin     = 4u;
inline constexpr uint16_t kImx219ExposureMargin  = 4u;
inline constexpr uint8_t  kImx219AnalogGainMax   = 232u; /* 256/(256-232) = 10.67x */

/* Sony IMX219PQH5-C, register access sequence on p. 41. Keep the two
 * command pairs around the access mask as separate I2C transactions. */
template <class Sensor>
inline I2cStatus imx219_unlock(Sensor &sensor) noexcept {
    auto command = [&](uint8_t key) {
        I2cStatus st = sensor.write_reg16_u8(kImx219I2cAddr, 0x30eb, 5);
        if (st != I2cStatus::Ok) return st;
        return sensor.write_reg16_u8(kImx219I2cAddr, 0x30eb, key);
    };
    I2cStatus st = command(12);
    if (st != I2cStatus::Ok) return st;
    for (uint16_t reg = 0x300a; reg <= 0x300b; ++reg) {
        st = sensor.write_reg16_u8(kImx219I2cAddr, reg, 0xff);
        if (st != I2cStatus::Ok) return st;
    }
    return command(9);
}

/* Modified from Zephyr's imx219_vendor_regs. Only the vendor tuning values
 * are retained, separated from the documented access sequence and clocks.
 * Copyright (c) 2022-2023 Circuit Valley
 * Copyright (c) 2024-2025 tinyVision.ai Inc.
 * Apache-2.0, see third_party/licenses/zephyr.txt. */
template <class Sensor>
inline I2cStatus imx219_tune(Sensor &sensor) noexcept {
    struct Setting { uint16_t address; uint8_t value; };
    constexpr Setting vendor[] = {
        {0x455e, 0x00}, {0x471e, 0x4b}, {0x4767, 0x0f},
        {0x4750, 0x14}, {0x4540, 0x00}, {0x47b4, 0x14},
        {0x4713, 0x30}, {0x478b, 0x10}, {0x478f, 0x10},
        {0x4793, 0x10}, {0x4797, 0x0e}, {0x479b, 0x0e},
    };
    for (auto setting : vendor) {
        auto st = sensor.write_reg16_u8(kImx219I2cAddr, setting.address, setting.value);
        if (st != I2cStatus::Ok) return st;
    }
    return I2cStatus::Ok;
}

/* The Pi's 24 MHz input feeds both PLLs through a divide-by-three stage.
 * Program multi-byte parameters high byte first on the sensor's control bus. */
template <class Sensor>
inline I2cStatus imx219_standby(Sensor &sensor) noexcept {
    auto set = [&](uint16_t reg, uint8_t value) {
        return sensor.write_reg16_u8(kImx219I2cAddr, reg, value);
    };
    auto pair = [&](uint16_t reg, uint16_t value) {
        auto st = set(reg, static_cast<uint8_t>(value >> 8));
        if (st != I2cStatus::Ok) return st;
        return set(reg + 1, static_cast<uint8_t>(value));
    };
    constexpr unsigned input_mhz = 24, divider = 3, link_mhz = 456;
    constexpr unsigned reference = input_mhz / divider;
    constexpr unsigned pixels = 5;
    static_assert(link_mhz * 2000000u / pixels == kImx219PixelRateHz);
    auto st = set(kImx219RegModeSelect, 0);
    if (st == I2cStatus::Ok) st = imx219_unlock(sensor);
    if (st == I2cStatus::Ok) st = imx219_tune(sensor);
    if (st == I2cStatus::Ok) st = pair(kImx219RegExckFreq, input_mhz << 8);
    if (st == I2cStatus::Ok) st = set(kImx219RegVtpxckDiv, pixels);
    if (st == I2cStatus::Ok) st = set(kImx219RegVtsyckDiv, 1);
    if (st == I2cStatus::Ok) st = set(kImx219RegPrepllVtDiv, divider);
    if (st == I2cStatus::Ok) st = set(kImx219RegPrepllOpDiv, divider);
    if (st == I2cStatus::Ok) st = pair(kImx219RegPllVtMpy, link_mhz / reference);
    if (st == I2cStatus::Ok) st = set(kImx219RegOpsyckDiv, 1);
    if (st == I2cStatus::Ok) st = pair(kImx219RegPllOpMpy, 2 * link_mhz / reference);
    if (st == I2cStatus::Ok) st = set(kImx219RegCsiLaneMode, 1);
    if (st == I2cStatus::Ok) st = pair(kImx219RegDigitalGain, 1u << 8);
    if (st == I2cStatus::Ok) st = set(kImx219RegOrientation, 0);
    return st;
}

/* IMX219 modes:
 *   Mode 0: 1640x1232 @ 30 fps (2x2 binned full 3280x2464 sensor FoV; VTS = 1763 -> 30.00 fps)
 *   Mode 1: 1280x720  @ 30 fps (2x2 binned centered 2560x1440 window; VTS = 1763 -> 30.00 fps)
 * Note: 182,400,000 / (3448 * 1763) = 30.0057 fps!
 */
inline constexpr CamModeSpec kImx219Modes[2] = {
    {
        "1640x1232@30 (2x2 full-FoV)",
        1640u, 1232u, 30u,
        0u, 0u, 3280u, 2464u,
        1u, 1u, kImx219LineLength, 1763u,
        kMipiDtRaw10, 10u,
    },
    {
        "1280x720@30 (2x2 16:9)",
        1280u, 720u, 30u,
        360u, 512u, 2560u, 1440u,
        1u, 1u, kImx219LineLength, 1763u,
        kMipiDtRaw10, 10u,
    },
};

/* IMX219 analog gain conversion (datasheet: gain = 256 / (256 - reg), reg in [0, 232]).
 * Input gain_x256 is fixed-point 8.8 (256 = 1.0x, 512 = 2.0x, 2731 = 10.67x). */
inline constexpr uint8_t imx219_gain_x256_to_reg(uint32_t gain_x256) noexcept {
    if (gain_x256 <= 256u) return 0u;
    /* reg = 256 - round(65536 / gain_x256) */
    const uint32_t denom = (65536u + (gain_x256 / 2u)) / gain_x256;
    if (denom >= 256u) return 0u;
    const uint32_t reg = 256u - denom;
    return (reg > kImx219AnalogGainMax) ? kImx219AnalogGainMax : static_cast<uint8_t>(reg);
}

inline constexpr uint32_t imx219_reg_to_gain_x256(uint8_t reg) noexcept {
    const uint32_t clamped = (reg > kImx219AnalogGainMax) ? kImx219AnalogGainMax : reg;
    return (65536u + ((256u - clamped) / 2u)) / (256u - clamped);
}

/* Clamp IMX219 coarse exposure lines to hardware-safe [4, vts - 4]. */
inline constexpr uint16_t imx219_clamp_exposure(uint32_t lines, uint16_t vts) noexcept {
    const uint16_t max_exp = (vts > (kImx219ExposureMin + kImx219ExposureMargin))
                                 ? static_cast<uint16_t>(vts - kImx219ExposureMargin)
                                 : kImx219ExposureMin;
    if (lines < kImx219ExposureMin) return kImx219ExposureMin;
    if (lines > max_exp) return max_exp;
    return static_cast<uint16_t>(lines);
}

/* Program IMX219 common + 2-lane PLL + mode geometry + RAW10 format (stays in standby). */
template <typename Bus, typename DelayUs>
inline I2cStatus imx219_configure_mode(DwI2cMaster<Bus, DelayUs> &i2c, const CamModeSpec &mode,
                                       bool test_pattern_bars = false) noexcept {
    I2cStatus st = imx219_standby(i2c);
    if (st != I2cStatus::Ok) return st;
    const uint16_t x_end = static_cast<uint16_t>(mode.crop_left + mode.crop_width - 1u);
    const uint16_t y_end = static_cast<uint16_t>(mode.crop_top + mode.crop_height - 1u);
    const uint16_t fmt = static_cast<uint16_t>((static_cast<uint16_t>(mode.bpp) << 8) | mode.bpp);
    const uint16_t default_exp = imx219_clamp_exposure(mode.vts_default / 2u, mode.vts_default);

    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegFrmLengthA, mode.vts_default);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegLineLengthA, mode.line_length_pck);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegXAddStaA, mode.crop_left);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegXAddEndA, x_end);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegYAddStaA, mode.crop_top);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegYAddEndA, y_end);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegXOutputSize, mode.width);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegYOutputSize, mode.height);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u8(kImx219I2cAddr, kImx219RegBinningH, mode.bin_h);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u8(kImx219I2cAddr, kImx219RegBinningV, mode.bin_v);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegCsiDataFmtA, fmt);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u8(kImx219I2cAddr, kImx219RegOppxckDiv, mode.bpp);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegTpWidth, mode.width);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegTpHeight, mode.height);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegTpMode, test_pattern_bars ? 2u : 0u);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u16be(kImx219I2cAddr, kImx219RegExposure, default_exp);
    if (st != I2cStatus::Ok) return st;
    st = i2c.write_reg16_u8(kImx219I2cAddr, kImx219RegAnalogGain, 0u);
    return st;
}

/* Three buffers: the sensor fills one, one holds the newest picture and the reader keeps
 * one. So the sensor never writes into the picture that is being converted. */
struct CamFrameRing {
    static constexpr uint32_t kBuffers = 3u;
    static constexpr uint32_t kNone = kBuffers;

    uint32_t filling = 0u;
    uint32_t newest = kNone;
    uint32_t reading = kNone;

    /* A reader may still hold a picture of the previous stream. */
    void start() noexcept {
        filling = (reading == 0u) ? 1u : 0u;
        newest = kNone;
    }
    /* The sensor finished a picture. Returns the buffer for the next one. */
    uint32_t complete() noexcept {
        newest = filling;
        filling = 0u;
        while (filling == newest || filling == reading) ++filling;
        return filling;
    }
    /* Hand the newest picture to the reader, who keeps it until the next call. */
    uint32_t read() noexcept {
        reading = newest;
        return reading;
    }
};

/* Auto-probe result for a camera port */
struct SensorProbeResult {
    SensorId id = SensorId::None;
    const SensorProbeEntry *entry = nullptr;
    uint16_t raw_id_reg = 0u;
    bool mono = false;         /* IMX296LL monochrome bit */
    bool vcm_present = false;  /* DW9807 VCM detected at 0x0c (IMX708) */
};

/* Probe all 5 official Raspberry Pi sensors cleanly in order. */
template <typename Bus, typename DelayUs>
inline bool probe_known_sensors(DwI2cMaster<Bus, DelayUs> &i2c, SensorProbeResult &out) noexcept {
    out = {};
    for (const auto &s : kSensorProbeTable) {
        uint16_t raw = 0u;
        const I2cStatus st = (s.id_order == SensorReadOrder::LittleEndian16)
                                 ? i2c.read_reg16_u16le(s.i2c_addr, s.chip_id_reg, raw)
                                 : i2c.read_reg16_u16be(s.i2c_addr, s.chip_id_reg, raw);
        if (st != I2cStatus::Ok) continue;
        const uint16_t extracted = static_cast<uint16_t>((raw >> s.id_shift) & s.id_mask);
        if (extracted != s.expected_id) continue;

        out.id = s.id;
        out.entry = &s;
        out.raw_id_reg = raw;
        if (s.id == SensorId::Imx296) {
            out.mono = (raw & 0x8000u) != 0u;
        }
        if (s.vcm_i2c_addr != 0u) {
            uint8_t vcm_ctrl = 0u;
            /* DW9807 control register 0x02 probe */
            out.vcm_present = (i2c.read_reg8_u8(s.vcm_i2c_addr, 0x02u, vcm_ctrl) == I2cStatus::Ok);
        }
        return true;
    }
    return false;
}

/* =========================================================================
 * 7. OmniVision OV5647 Mode Table & Exposure/Gain Math (Camera Module 1)
 * ========================================================================= */
inline constexpr uint8_t  kOv5647I2cAddr         = 0x36u;
inline constexpr uint16_t kOv5647RegStandby      = 0x0100u; /* 0=standby, 1=stream */
inline constexpr uint16_t kOv5647RegReset        = 0x0103u;
inline constexpr uint16_t kOv5647RegExposure     = 0x3500u; /* 20 bits, in 1/16 lines */
inline constexpr uint16_t kOv5647RegManual       = 0x3503u; /* bit0=exposure, bit1=gain */
inline constexpr uint16_t kOv5647RegGain         = 0x350au; /* 10 bits, 16 = 1.0x */
inline constexpr uint16_t kOv5647RegYStart       = 0x3802u;
inline constexpr uint16_t kOv5647RegYEnd         = 0x3806u;
inline constexpr uint16_t kOv5647RegXOutputSize  = 0x3808u;
inline constexpr uint16_t kOv5647RegYOutputSize  = 0x380au;
inline constexpr uint16_t kOv5647RegLineLength   = 0x380cu;
inline constexpr uint16_t kOv5647RegFrameLength  = 0x380eu;
inline constexpr uint16_t kOv5647RegYOffset      = 0x3812u;
inline constexpr uint16_t kOv5647RegFrameOff     = 0x4202u; /* 0x0f = send no frames */
inline constexpr uint16_t kOv5647RegMipiCtrl     = 0x4800u;
inline constexpr uint16_t kOv5647RegAwb          = 0x5001u;
inline constexpr uint16_t kOv5647RegTestPattern  = 0x503du; /* 0x80 = color bars */

/* MIPI_CTRL00: the clock lane rests between lines, and is off while stopped. */
inline constexpr uint8_t kOv5647MipiStream       = 0x24u;
inline constexpr uint8_t kOv5647MipiStop         = 0x25u;

inline constexpr uint32_t kOv5647PixelRateHz     = 88333333u; /* 24 MHz input, multiplier 106 */

/* 1280x720 @ 30 fps: 2x2 binned, the middle 1440 of the 1920 rows that the 4:3 mode reads.
 * 88,333,333 / (1796 * 1639) = 30.008 fps. */
inline constexpr CamModeSpec kOv5647Mode = {
    "1280x720@30 (2x2 16:9)",
    1280u, 720u, 30u,
    32u, 258u, 2560u, 1440u,
    1u, 1u, 1796u, 1639u,
    kMipiDtRaw10, 10u,
};
static_assert(kOv5647PixelRateHz / (kOv5647Mode.line_length_pck * kOv5647Mode.vts_default) == kOv5647Mode.fps);

/* Modified from the 1280x960 mode of Espressif's ov5647 driver. The sensor's own
 * exposure control is left out, because Pectin controls exposure and gain.
 * Copyright (c) 2025 Espressif Systems (Shanghai) CO LTD
 * Apache-2.0, see third_party/licenses/espressif.txt. */
template <class Sensor>
inline I2cStatus ov5647_tune(Sensor &sensor) noexcept {
    struct Setting { uint16_t address; uint8_t value; };
    constexpr Setting settings[] = {
        /* 10-bit output, PLL, two MIPI lanes */
        {0x3034, 0x1a}, {0x3035, 0x21}, {0x3036, 0x6a}, {0x303c, 0x11}, {0x3106, 0xf5},
        {0x3000, 0x00}, {0x3001, 0x00}, {0x3002, 0x00}, {0x3016, 0x08}, {0x3017, 0xe0},
        {0x3018, 0x44}, {0x301c, 0xf8}, {0x301d, 0xf0}, {0x3b07, 0x0c}, {0x4837, 0x16},
        /* 2x2 binning, picture upright */
        {0x3820, 0x01}, {0x3821, 0x03}, {0x3814, 0x31}, {0x3815, 0x31}, {0x3827, 0xec},
        {0x370c, 0x03}, {0x3612, 0x59}, {0x3618, 0x00}, {0x3212, 0xa0},
        /* columns */
        {0x3800, 0x00}, {0x3801, 0x18}, {0x3804, 0x0a}, {0x3805, 0x27}, {0x3811, 0x04},
        /* no correction of the lens in the sensor, as in Linux, because the values in
         * cam_tuning.hpp were measured without it. Then the black level. */
        {0x5000, 0x06}, {0x5003, 0x08}, {0x5a00, 0x08},
        {0x4000, 0x09}, {0x4001, 0x02}, {0x4004, 0x04},
        /* analog tuning */
        {0x3630, 0x2e}, {0x3632, 0xe2}, {0x3633, 0x23}, {0x3634, 0x44}, {0x3636, 0x06},
        {0x3620, 0x64}, {0x3621, 0xe0}, {0x3600, 0x37}, {0x3704, 0xa0}, {0x3703, 0x5a},
        {0x3715, 0x78}, {0x3717, 0x01}, {0x3731, 0x02}, {0x370b, 0x60}, {0x3705, 0x1a},
        {0x3f05, 0x02}, {0x3f06, 0x10}, {0x3f01, 0x0a},
    };
    for (auto setting : settings) {
        auto st = sensor.write_reg16_u8(kOv5647I2cAddr, setting.address, setting.value);
        if (st != I2cStatus::Ok) return st;
    }
    return I2cStatus::Ok;
}

template <class Sensor>
inline I2cStatus ov5647_set_exposure(Sensor &sensor, uint32_t lines, uint16_t vts) noexcept {
    /* The same margin of four lines to the end of the frame as on the IMX219 */
    const uint32_t value = static_cast<uint32_t>(imx219_clamp_exposure(lines, vts)) << 4;
    const auto st = sensor.write_reg16_u8(kOv5647I2cAddr, kOv5647RegExposure, static_cast<uint8_t>(value >> 16));
    if (st != I2cStatus::Ok) return st;
    return sensor.write_reg16_u16be(kOv5647I2cAddr, kOv5647RegExposure + 1u, static_cast<uint16_t>(value));
}

inline constexpr uint16_t ov5647_gain_x256_to_reg(uint32_t gain_x256) noexcept {
    const uint32_t reg = gain_x256 / 16u;
    return static_cast<uint16_t>((reg < 16u) ? 16u : ((reg > 1023u) ? 1023u : reg));
}

/* Program the mode after a reset. The sensor stays in standby with its lanes idle. */
template <class Sensor>
inline I2cStatus ov5647_configure_mode(Sensor &sensor, bool test_pattern_bars = false) noexcept {
    constexpr const CamModeSpec &mode = kOv5647Mode;
    auto set = [&](uint16_t reg, uint8_t value) {
        return sensor.write_reg16_u8(kOv5647I2cAddr, reg, value);
    };
    auto pair = [&](uint16_t reg, uint16_t value) {
        return sensor.write_reg16_u16be(kOv5647I2cAddr, reg, value);
    };
    /* The 4:3 mode reads rows 12 to 1943. Drop 240 of them at each end. */
    constexpr uint16_t y_start = 12u + 240u, y_end = 1943u - 240u;
    auto st = set(kOv5647RegMipiCtrl, kOv5647MipiStop);
    if (st == I2cStatus::Ok) st = set(kOv5647RegFrameOff, 0x0fu);
    if (st == I2cStatus::Ok) st = ov5647_tune(sensor);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegYStart, y_start);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegYEnd, y_end);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegXOutputSize, mode.width);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegYOutputSize, mode.height);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegLineLength, mode.line_length_pck);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegFrameLength, mode.vts_default);
    /* Upright, the sensor sends GBRG at the even offset 2. One row further down it's RGGB. */
    if (st == I2cStatus::Ok) st = pair(kOv5647RegYOffset, 3u);
    if (st == I2cStatus::Ok) st = set(kOv5647RegManual, 3u);
    if (st == I2cStatus::Ok) st = set(kOv5647RegAwb, 0u);
    if (st == I2cStatus::Ok) st = set(kOv5647RegTestPattern, test_pattern_bars ? 0x80u : 0u);
    if (st == I2cStatus::Ok) st = ov5647_set_exposure(sensor, mode.vts_default / 2u, mode.vts_default);
    if (st == I2cStatus::Ok) st = pair(kOv5647RegGain, ov5647_gain_x256_to_reg(256u));
    return st;
}

template <class Sensor>
inline I2cStatus ov5647_set_stream(Sensor &sensor, bool on) noexcept {
    auto set = [&](uint16_t reg, uint8_t value) {
        return sensor.write_reg16_u8(kOv5647I2cAddr, reg, value);
    };
    auto st = set(kOv5647RegMipiCtrl, on ? kOv5647MipiStream : kOv5647MipiStop);
    if (st == I2cStatus::Ok) st = set(kOv5647RegFrameOff, on ? 0u : 0x0fu);
    if (st == I2cStatus::Ok) st = set(kOv5647RegStandby, on ? 1u : 0u);
    return st;
}

}  // namespace pectin::cam
