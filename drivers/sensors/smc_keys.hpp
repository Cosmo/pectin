#pragma once
#include "fan_rp1.hpp"

namespace pectin::smc {
inline constexpr uint8_t kSmcAttrReadable      = 0x80u;

constexpr uint32_t fourcc(char a, char b, char c, char d) noexcept {
    return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) |
           static_cast<uint32_t>(static_cast<uint8_t>(d));
}

inline constexpr uint32_t kTypeFlt  = fourcc('f', 'l', 't', ' ');
inline constexpr uint32_t kTypeSp78 = fourcc('s', 'p', '7', '8');
inline constexpr uint32_t kTypeUi32 = fourcc('u', 'i', '3', '2');
inline constexpr uint32_t kTypeSi32 = fourcc('s', 'i', '3', '2');
inline constexpr uint32_t kTypeUi8  = fourcc('u', 'i', '8', ' ');
inline constexpr uint32_t kTypeHex  = fourcc('h', 'e', 'x', '_');

enum class KeyKind : uint8_t {
    KeyCount,
    SocTempFlt,
    SocTempSp78,
    NvmeTempFlt,
    InputVolt,
    FanNum,
    FanActualRpm,
    FanMinRpm,
    FanMaxRpm,
    FanTargetRpm,
    FanMode,
    HeatLevel,
    HighPowerSupport,
    PowerModes,
};

struct KeyDef {
    uint32_t key;
    uint32_t data_type;
    uint32_t data_size;
    KeyKind kind;
    bool require_nvme;
    bool require_fan;
};

inline constexpr KeyDef kAllKeys[] = {
    {fourcc('#', 'K', 'E', 'Y'), kTypeUi32, 4u,  KeyKind::KeyCount,     false, false},
    {fourcc('T', 'p', '0', '1'), kTypeFlt,  4u,  KeyKind::SocTempFlt,   false, false},
    {fourcc('T', 'p', '0', '5'), kTypeFlt,  4u,  KeyKind::SocTempFlt,   false, false},
    {fourcc('T', 'C', '0', 'P'), kTypeSp78, 2u,  KeyKind::SocTempSp78,  false, false},
    {fourcc('T', 'C', '0', 'D'), kTypeSp78, 2u,  KeyKind::SocTempSp78,  false, false},
    {fourcc('T', 'g', '0', 'f'), kTypeFlt,  4u,  KeyKind::SocTempFlt,   false, false},
    {fourcc('T', 'H', '0', 'A'), kTypeFlt,  4u,  KeyKind::NvmeTempFlt,  true,  false},
    {fourcc('V', 'D', '0', 'R'), kTypeFlt,  4u,  KeyKind::InputVolt,    false, false},
    {fourcc('F', 'N', 'u', 'm'), kTypeUi8,  1u,  KeyKind::FanNum,       false, false},
    {fourcc('F', '0', 'A', 'c'), kTypeFlt,  4u,  KeyKind::FanActualRpm, false, true},
    {fourcc('F', '0', 'M', 'n'), kTypeFlt,  4u,  KeyKind::FanMinRpm,    false, true},
    {fourcc('F', '0', 'M', 'x'), kTypeFlt,  4u,  KeyKind::FanMaxRpm,    false, true},
    {fourcc('F', '0', 'T', 'g'), kTypeFlt,  4u,  KeyKind::FanTargetRpm, false, true},
    {fourcc('F', '0', 'm', 'd'), kTypeUi8,  1u,  KeyKind::FanMode,      false, true},
    {fourcc('m', 'T', 'P', 'L'), kTypeSi32, 4u,  KeyKind::HeatLevel,    false, false},
    {fourcc('M', 'S', 'H', 'P'), kTypeUi8,  1u,  KeyKind::HighPowerSupport, false, false},
    {fourcc('z', 'E', 'T', 'M'), kTypeHex,  120u, KeyKind::PowerModes,  false, false},
};


inline bool key_active(const KeyDef &k, bool has_nvme, const fan::Telemetry &ft) noexcept {
    if (k.require_nvme && !has_nvme) return false;
    // A fan without a speed signal still follows the curve, but there is nothing to show.
    if (k.require_fan && !ft.measured) return false;
    if (k.kind == KeyKind::FanMinRpm || k.kind == KeyKind::FanMaxRpm || k.kind == KeyKind::FanTargetRpm)
        return ft.max_rpm != 0;
    // High Power cools earlier, so macOS offers it only where the fan follows our curve.
    if (k.kind == KeyKind::FanMode || k.kind == KeyKind::HighPowerSupport) return ft.automatic;
    return true;
}

inline uint32_t active_key_count(bool has_nvme, const fan::Telemetry &ft) noexcept {
    uint32_t n = 0u;
    for (const auto &k : kAllKeys) {
        if (key_active(k, has_nvme, ft)) ++n;
    }
    return n;
}

inline const KeyDef *find_key_by_index(uint32_t index, bool has_nvme, const fan::Telemetry &ft) noexcept {
    uint32_t cur = 0u;
    for (const auto &k : kAllKeys) {
        if (!key_active(k, has_nvme, ft)) continue;
        if (cur == index) return &k;
        ++cur;
    }
    return nullptr;
}

inline const KeyDef *find_key_by_code(uint32_t code, bool has_nvme, const fan::Telemetry &ft) noexcept {
    for (const auto &k : kAllKeys) {
        if (!key_active(k, has_nvme, ft)) continue;
        if (k.key == code) return &k;
    }
    return nullptr;
}

// Observed on Mac17,7. Only advertise writable attributes for real controls.
inline uint8_t attributes(KeyKind kind, const fan::Telemetry &ft) noexcept {
    if (kind == KeyKind::FanActualRpm || kind == KeyKind::FanMinRpm) return 0x84;
    if (kind == KeyKind::FanMaxRpm || kind == KeyKind::HeatLevel) return 0x85;
    if (kind == KeyKind::FanMode && (ft.controllable || ft.manual)) return 0xd0;
    if (kind == KeyKind::FanTargetRpm) return ft.controllable ? 0xd4 : 0x84;
    if (kind == KeyKind::PowerModes) return 0x40; // 0xc0 on a Mac, but nothing reads it back
    return kSmcAttrReadable;
}

// Apple Silicon flt is little-endian binary32. Accept zero and positive finite
// RPM, rounding to whole revolutions without using FP in the kernel. Anything
// else is UINT32_MAX.
inline uint32_t target_rpm(const uint8_t *bytes) noexcept {
    uint32_t bits = 0;
    for (unsigned i=0; i<4; ++i) bits |= uint32_t(bytes[i]) << (8*i);
    if (!bits) return 0;
    const auto exponent = bits >> 23;
    if (exponent < 127 || exponent > 150) return UINT32_MAX;
    const auto shift = 150 - exponent;
    return ((bits & 0x7fffff) + 0x800000 + ((1u << shift) >> 1)) >> shift;
}

// thermalmonitord hands the energy mode on in zETM: the number of entries, a counter, and one
// little-endian float per entry, which is 1 for a mode that is on. The other entries aren't used here.
struct EnergyMode {
    bool low, high;
};

inline bool energy_mode(const uint8_t *modes, EnergyMode &mode) noexcept {
    constexpr unsigned kLowPower = 18, kHighPower = 27;
    if (modes[0] <= kHighPower) return false;
    const auto on = [modes](unsigned entry) {
        const auto *value = modes + 4 + 4*entry;
        return !value[0] && !value[1] && value[2] == 0x80 && value[3] == 0x3f;
    };
    mode = {on(kLowPower), on(kHighPower)};
    return true;
}

} // namespace pectin::smc
