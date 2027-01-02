#include "i2s_audio.hpp"
#include "cta_rates.hpp"
#include "header.hpp"
#include "i2s_rp1.hpp"
#include "ioaudio.hpp"
#include "io_sync.hpp"
#include "uart_log.hpp"
#include "volume.hpp"

namespace pectin::i2s_audio {
namespace {

using namespace ioaudio;
using i2s::kChannelCount;
using i2s::kRingFrames;

struct Model {
    const char *name;
    uint8_t rates; // cta_rates::flag
    bool records;
};

template <class... Hz>
constexpr uint8_t rates(Hz... hz) noexcept {
    return (cta_rates::flag(hz) | ...);
}

// With 64 bit clocks for each frame, from the data sheets: PCM5102A table 11, PCM1794A and MAX98357A. Raspberry
// Pi's Linux driver limits the voiceHAT to 48 kHz.
constexpr Model model(i2s::Kind kind) noexcept {
    switch (kind) {
    case i2s::Kind::hifiberry_dac: return {"HiFiBerry DAC", rates(44100u, 48000u, 96000u, 192000u), false};
    case i2s::Kind::i2s_dac: return {"I2S DAC", rates(44100u, 48000u, 88200u, 96000u, 176400u, 192000u), false};
    case i2s::Kind::max98357a: return {"MAX98357A", rates(44100u, 48000u, 88200u, 96000u), false};
    case i2s::Kind::voicehat: return {"Google voiceHAT", rates(48000u), true};
    default: return {};
    }
}

constexpr uint32_t kRates[] = {44100, 48000, 88200, 96000, 176400, 192000};
constexpr uint32_t kDefaultRate = 48000;
// All of these chips take 24 bits. They come first in a 32-bit word.
constexpr uint8_t kBits = 24;
constexpr AudioFormat kFormat{kChannelCount, kLinearPcm, kSignedInt, kBits, 32, 1, 1, 1, 0};
// How far CoreAudio stays away from the DMA position, for the samples in FIFOs. As for HDMI.
constexpr uint32_t kLeadFrames = 192;
constexpr uint32_t kWatchdogMs = 100; // Many blocks at every rate
constexpr uint32_t kAmplifierMs = 5;  // It turns on after the clock, or it clicks. As in Raspberry Pi's Linux driver.

struct Engine {
    AudioStream *output, *input;
    IOTimerEventSource *watchdog;
    uint32_t hz;
    uint32_t running;
    // macOS remembers the volume of each output and sets it when the output appears.
    uint32_t volume, muted, applied_gain;
};

constinit Classes g_classes{};
constinit Model g_model{};

Engine &self(AudioEngine *engine) noexcept { return state_of<Engine>(engine); }

bool matches(const AudioFormat &f) noexcept {
    return f.channels == kFormat.channels && f.format == kFormat.format && f.representation == kFormat.representation &&
           f.depth == kFormat.depth && f.width == kFormat.width && f.alignment == kFormat.alignment &&
           f.byte_order == kFormat.byte_order && f.mixable == kFormat.mixable;
}

bool valid_range(uint32_t first, uint32_t count, const AudioFormat *format) noexcept {
    return format && matches(*format) && first < kRingFrames && count <= kRingFrames - first;
}

IOReturn clip(AudioEngine *engine, const void *mix, void *pcm, uint32_t first, uint32_t count,
              const AudioFormat *format, AudioStream *stream) noexcept {
    Engine &e = self(engine);
    if (!mix || stream != e.output || pcm != i2s::output_samples() || !valid_range(first, count, format))
        return kIOReturnBadArgument;
    const auto *bits = static_cast<const uint8_t *>(mix);
    const uint32_t gain = __atomic_load_n(&e.muted, __ATOMIC_RELAXED) ? 0 : __atomic_load_n(&e.volume, __ATOMIC_RELAXED);
    for (uint32_t frame = first; frame < first + count; ++frame) {
        e.applied_gain = volume::approach(e.applied_gain, gain);
        for (uint32_t index = frame * kChannelCount; index < (frame + 1) * kChannelCount; ++index) {
            uint32_t word;
            mem_copy(&word, bits + index * sizeof(word), sizeof(word));
            static_cast<int32_t *>(pcm)[index] = volume::to_pcm(word, e.applied_gain, kBits) << (32 - kBits);
        }
    }
    platform::dsb_st();
    return kIOReturnSuccess;
}

// Fills the app's buffer from its start.
IOReturn convert_input(AudioEngine *engine, const void *pcm, void *to, uint32_t first, uint32_t count,
                       const AudioFormat *format, AudioStream *stream) noexcept {
    if (!to || stream != self(engine).input || pcm != i2s::input_samples() || !valid_range(first, count, format))
        return kIOReturnBadArgument;
    platform::dsb_ld();
    const auto *samples = static_cast<const int32_t *>(pcm) + first * kChannelCount;
    for (uint32_t i = 0; i < count * kChannelCount; ++i) {
        const uint32_t word = volume::to_float(samples[i] >> (32 - kBits), kBits);
        mem_copy(static_cast<uint8_t *>(to) + i * sizeof(word), &word, sizeof(word));
    }
    return kIOReturnSuccess;
}

void on_wrap(void *context, uint64_t time) noexcept {
    kpi_IOAudioEngine_takeTimeStamp(static_cast<AudioEngine *>(context), true, &time);
}

// Pausing takes the clients offline, and CoreAudio starts them again after the resume. The app sees no error.
void watch(OSObject *target, IOTimerEventSource *timer) noexcept {
    auto *engine = reinterpret_cast<AudioEngine *>(target);
    if (!self(engine).running) return;
    if (i2s::advanced()) {
        (void)kpi_IOTimerEventSource_setTimeoutMS(timer, kWatchdogMs);
        return;
    }
    i2s::log_state();
    (void)kpi_IOAudioEngine_pauseAudioEngine(engine);
    (void)kpi_IOAudioEngine_resumeAudioEngine(engine);
}

IOReturn stop(AudioEngine *engine) noexcept {
    Engine &e = self(engine);
    if (!e.running) return kIOReturnSuccess;
    __atomic_store_n(&e.running, 0, __ATOMIC_RELEASE);
    kpi_IOTimerEventSource_cancelTimeout(e.watchdog);
    header::switch_amplifier(false);
    return i2s::stop() ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn start(AudioEngine *engine) noexcept {
    Engine &e = self(engine);
    if (e.running) return kIOReturnBusy;
    mem_zero(i2s::output_samples(), i2s::kRingBytes);
    if (!i2s::start(e.hz)) return kIOReturnIOError;
    uint64_t now = kpi_mach_absolute_time();
    kpi_IOAudioEngine_takeTimeStamp(engine, false, &now);
    __atomic_store_n(&e.running, 1, __ATOMIC_RELEASE);
    kpi_IOSleep(kAmplifierMs);
    header::switch_amplifier(true);
    const IOReturn ret = kpi_IOTimerEventSource_setTimeoutMS(e.watchdog, kWatchdogMs);
    if (ret != kIOReturnSuccess) (void)stop(engine);
    return ret;
}

uint32_t current_frame(AudioEngine *engine) noexcept {
    return __atomic_load_n(&self(engine).running, __ATOMIC_ACQUIRE) ? i2s::frame() : 0;
}

// Both directions share the clock, so this is about both.
IOReturn format_changed(AudioEngine *engine, AudioStream *, const AudioFormat *format,
                        const SampleRate *rate) noexcept {
    Engine &e = self(engine);
    if (format && !matches(*format)) return kIOReturnUnsupported;
    if (!rate || (rate->whole == e.hz && !rate->fraction)) return kIOReturnSuccess;
    if (rate->fraction || !cta_rates::accepts(g_model.rates, rate->whole)) return kIOReturnUnsupported;
    if (e.running) return kIOReturnBusy; // IOAudioFamily pauses the engine first.
    e.hz = rate->whole;
    return kIOReturnSuccess;
}

IOReturn format_changed_extended(AudioEngine *engine, AudioStream *stream, const AudioFormat *format,
                                 const FormatExtension *, const SampleRate *rate) noexcept {
    return format_changed(engine, stream, format, rate);
}

IOReturn volume_changed(OSObject *target, AudioControl *, int32_t, int32_t level) noexcept {
    if (level < 0 || level > volume::kMaxLevel) return kIOReturnBadArgument;
    __atomic_store_n(&self(reinterpret_cast<AudioEngine *>(target)).volume, volume::gain(level), __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}

IOReturn mute_changed(OSObject *target, AudioControl *, int32_t, int32_t muted) noexcept {
    __atomic_store_n(&self(reinterpret_cast<AudioEngine *>(target)).muted, muted != 0 ? 1u : 0u, __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}

void free_engine(AudioEngine *engine) noexcept {
    remove_timer(engine, self(engine).watchdog);
    kpi_IOAudioEngine_free(engine);
}

AudioStream *add_stream(AudioEngine *engine, uint32_t direction, const void *samples) noexcept {
    auto *stream = kpi_IOAudioStream_alloc(&kpi_gMetaClass_IOAudioStream);
    if (!stream) return nullptr;
    bool ok = kpi_IOAudioStream_initWithAudioEngine(stream, engine, direction, 1, g_model.name, nullptr);
    if (ok) {
        kpi_IOAudioStream_setSampleBuffer(stream, const_cast<void *>(samples), i2s::kRingBytes);
        for (const uint32_t hz : kRates) {
            const SampleRate rate{hz, 0};
            if (cta_rates::accepts(g_model.rates, hz))
                kpi_IOAudioStream_addAvailableFormat(stream, &kFormat, &rate, &rate, nullptr, 0);
        }
        ok = kpi_IOAudioStream_setFormat(stream, &kFormat, false) == kIOReturnSuccess &&
             kpi_IOAudioEngine_addAudioStream(engine, stream) == kIOReturnSuccess;
    }
    release(stream); // The engine keeps it.
    return ok ? stream : nullptr;
}

bool init_engine(AudioEngine *engine, IOService *provider) noexcept {
    if (!kpi_IOAudioEngine_initHardware(engine, provider)) return false;
    Engine &e = self(engine);
    e.volume = e.applied_gain = volume::kUnity;
    e.hz = kDefaultRate;
    const SampleRate rate{e.hz, 0};
    kpi_IOAudioEngine_setDescription(engine, g_model.name);
    kpi_IOAudioEngine_setNumSampleFramesPerBuffer(engine, kRingFrames);
    kpi_IOAudioEngine_setSampleOffset(engine, kLeadFrames);
    kpi_IOAudioEngine_setSampleRate(engine, &rate);
    if (!i2s::prepare(g_model.records, on_wrap, engine)) return false;
    e.output = add_stream(engine, kDirectionOutput, i2s::output_samples());
    if (g_model.records) e.input = add_stream(engine, kDirectionInput, i2s::input_samples());
    return e.output && (e.input || !g_model.records) && add_controls(engine, volume_changed, mute_changed) &&
           add_timer(engine, watch, e.watchdog) == kIOReturnSuccess;
}

bool init_device(AudioDevice *device, IOService *provider) noexcept {
    if (!kpi_IOAudioDevice_initHardware(device, provider)) return false;
    kpi_IOAudioDevice_setDeviceName(device, g_model.name);
    kpi_IOAudioDevice_setDeviceModelName(device, g_model.name);
    kpi_IOAudioDevice_setDeviceTransportType(device, kOtherTransport);
    return add_engine(g_classes, device) != nullptr;
}

bool make() noexcept {
    if (!make_classes<g_classes, Engine>("PectinI2SAudio", "PectinI2SAudioEngine")) return false;
    set_vslot(g_classes.device_vtable, kpi::kSlotAudioDeviceInitHardware, init_device);
    auto *engine = g_classes.engine_vtable;
    set_vslot(engine, kpi::kSlotFree, free_engine);
    set_vslot(engine, kpi::kSlotAudioEngineInitHardware, init_engine);
    set_vslot(engine, kpi::kSlotAudioCurrentFrame, current_frame);
    set_vslot(engine, kpi::kSlotAudioStartEngine, start);
    set_vslot(engine, kpi::kSlotAudioStopEngine, stop);
    set_vslot(engine, kpi::kSlotAudioFormat, format_changed);
    set_vslot(engine, kpi::kSlotAudioFormatExtended, format_changed_extended);
    set_vslot(engine, kpi::kSlotAudioClip, clip);
    set_vslot(engine, kpi::kSlotAudioConvertInput, convert_input);
    return true;
}

} // namespace

void register_device() noexcept {
    static bool attempted = false;
    const auto kind = header::sound_card().kind;
    if (kind == i2s::Kind::none || __atomic_exchange_n(&attempted, true, __ATOMIC_ACQ_REL)) return;
    g_model = model(kind);
    const bool ok = make() && publish(g_classes, "PectinI2SAudio", nullptr);
    klog("[pectin:audio] %s on the header %s\n", g_model.name, ok ? "registered" : "failed");
}

} // namespace pectin::i2s_audio
