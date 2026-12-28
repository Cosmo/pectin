// SPDX-License-Identifier: MIT
#pragma once
#include "pcie.hpp"

namespace pectin::rp1 {

// RP1 reports FIFO pressure through PCIe vendor-defined messages. The
// two banks translate the same eight firmware priorities to AXI QoS.
// Register references and the scope of this shared policy are in docs/displays.md.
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
