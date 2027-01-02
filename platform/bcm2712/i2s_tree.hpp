// SPDX-License-Identifier: MIT
#pragma once
#include "rp1_interrupts.hpp"

// The sound card on the I2S pins of the header, as config.txt describes it with Raspberry Pi's overlays.
namespace pectin::i2s {

enum class Kind : uint8_t { none, hifiberry_dac, i2s_dac, max98357a, voicehat };

struct Card {
    Kind kind;
    bool wired;               // The tree gives the pins to I2S, even without a card that Pectin knows.
    bool switched;            // The card's amplifier is on while this GPIO is high.
    uint8_t amplifier;

    static constexpr unsigned firstPin = 18, lastPin = 21;
    static constexpr uint32_t bus = 15u << firstPin; // Bit clock, word select, data in, data out
    static constexpr unsigned function = 2;
    constexpr uint32_t pins() const noexcept { return wired ? bus | (switched ? 1u << amplifier : 0) : 0; }
};

// gpio and clocks are the handles of their nodes.
inline Card discover(firmware::Tree tree, uint32_t gpio, uint32_t clocks) noexcept {
    using namespace firmware;
    constexpr auto host = "/axi/pcie@1000120000/rp1/i2s@a0000", dma = "/axi/pcie@1000120000/rp1/dma@188000";
    constexpr auto pins = "/axi/pcie@1000120000/rp1/gpio@d0000/rp1_i2s0_18_21";
    constexpr auto sound = "/soc@107c000000/sound";
    Card card{};
    if (!tree.enabled(host) || !tree.get(host, "reg").bytes) return card;
    card.wired = true;
    const auto controller = tree.ph(host), requests = tree.ph(dma), group = tree.ph(pins);
    if (!gpio || !clocks || !controller || !requests || !group || !rp1::dmaInterrupt(tree) || !tree.enabled(sound) ||
        !text(tree.get(host, "compatible"), "snps,designware-i2s") ||
        !cells(tree.get(host, "reg"), {0xc0u, 0x400a0000u, 0u, 0x1000u}) ||
        !cells(tree.get(host, "clocks"), {clocks, 21u}) || !cells(tree.get(host, "pinctrl-0"), {group}) ||
        !cells(tree.get(host, "dmas"), {requests, 32u, requests, 31u})) return card;

    const auto is = [&](const auto &compatible, const char *codec, const auto &chip) {
        return text(tree.get(sound, "compatible"), compatible) && tree.enabled(codec) &&
               text(tree.get(codec, "compatible"), chip);
    };
    const bool direct = cells(tree.get(sound, "i2s-controller"), {controller});
    const char *codec = nullptr;
    Kind kind = Kind::none;
    if (direct && is("hifiberry,hifiberry-dac", "/pcm5102a-codec", "ti,pcm5102a")) kind = Kind::hifiberry_dac;
    else if (direct && is("rpi,rpi-dac", "/pcm1794a-codec", "ti,pcm1794a")) kind = Kind::i2s_dac;
    else if (direct && is("googlevoicehat,googlevoicehat-soundcard", codec = "/voicehat-codec", "google,voicehat"))
        kind = Kind::voicehat;
    else if (is("simple-audio-card", codec = "/max98357a", "maxim,max98357a") && tree.ph(codec) &&
             text(tree.get(sound, "simple-audio-card,format"), "i2s") &&
             cells(tree.get("/soc@107c000000/sound/simple-audio-card,cpu", "sound-dai"), {controller}) &&
             cells(tree.get("/soc@107c000000/sound/simple-audio-card,codec", "sound-dai"), {tree.ph(codec)}))
        kind = Kind::max98357a;
    if (kind == Kind::none) return card;

    if (const auto pin = codec ? tree.get(codec, "sdmode-gpios") : FdtValue{}; pin.bytes) {
        const uint32_t n = pin.size == 12 ? load_be32(pin.bytes + 4) : 28;
        if (n >= 28 || !cells(pin, {gpio, n, 0u}) || (Card::bus & (1u << n))) return card;
        card.switched = true;
        card.amplifier = static_cast<uint8_t>(n);
    }
    card.kind = kind;
    return card;
}

} // namespace pectin::i2s
