// SPDX-License-Identifier: MIT
#pragma once
#include "firmware_tree.hpp"
#include "pcie.hpp"

namespace pectin::rp1 {

// The priorities that the tree gives RP1's root complex, four bits each, or 0. Another policy stays in place.
inline uint32_t priorities(firmware::Tree tree) noexcept {
    constexpr auto root = "/axi/pcie@1000120000";
    const auto qos = tree.get(root, "brcm,vdm-qos-map");
    if (qos.size != 8 || tree.get(root, "brcm,fifo-qos-map").bytes) return 0;
    uint32_t map = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (qos.bytes[i] > 15) return 0;
        map |= uint32_t(qos.bytes[i]) << (4 * i);
    }
    return map;
}

// RP1 reports FIFO pressure through PCIe vendor-defined messages. The
// two banks translate the same eight firmware priorities to AXI QoS.
// Written by Viet Nhat Thai after Linux's drivers/pci/controller/pcie-brcmstb.c.
template<class IO> bool enable_priorities(IO &host, uint32_t priorities) {
    constexpr unsigned axi = 0x416c, misc = 0x40a0, receive = 0xa20;
    constexpr uint32_t enable = 1u << 5, accept = 7u << 16;
    constexpr uint32_t forwarding = 1u << 7, timing = 7u << 11;
    if (!priorities ||
        (host.rd32(platform::kPcieMiscPcieStatus) & platform::kPcieLinkReady) != platform::kPcieLinkReady)
        return false;
    const auto control = host.rd32(misc), interface = host.rd32(axi), messages = host.rd32(receive);
    if (control == UINT32_MAX || interface == UINT32_MAX || messages == UINT32_MAX) return false;

    // Keep the request limit and latency settings. Disable FIFO propagation
    // and enable the BCM2712 QoS timing corrections where implemented.
    host.wr32(axi, (interface & ~forwarding) | timing);
    host.wr32(0x4168, priorities);
    host.wr32(0x4164, priorities);
    // This root has only the integrated RP1. Accept its priority messages
    // independent of the message tag and vendor ID.
    host.wr32(receive, messages | accept);
    host.wr32(misc, control | enable);
    return (host.rd32(misc) & enable) && (host.rd32(receive) & accept) == accept &&
           host.rd32(0x4168) == priorities && host.rd32(0x4164) == priorities;
}

} // namespace pectin::rp1
