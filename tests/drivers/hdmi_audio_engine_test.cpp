// SPDX-License-Identifier: MIT
#include "vma2_kpi.hpp"
#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "ioaudio.cpp"
#include "dummy_audio.cpp"
#include "hdmi_audio_iokit.cpp"

// Runs the outputs against the parts of IOAudioFamily and CoreAudio that create, start, pause and remove
// them. The states and their order come from the IOAudioFamily of the target build.
namespace pectin {
namespace {

using namespace ioaudio;
using hdmi_audio::StreamFormat;
using hdmi_audio::LpcmRates;
constexpr uint32_t kRingFrames = hdmi_audio::kRingFrames;
constexpr uint32_t kStopped = 0, kRunning = 1, kPaused = 2, kResumed = 3;
constexpr LpcmRates kStereo48{{{0x04, 0, 0}}};
constexpr LpcmRates kEverything{{{0x7f, 0x7f, 0x7f}, {0x7f, 0x7f, 0x7f}, {0x7f, 0x7f, 0x7f}}};
constexpr uint64_t kMs = 54000;

struct Timer {
    TimerAction action;
    OSObject *owner;
    uint64_t due;
    bool armed, attached;
};

struct Monitor {
    uint32_t sink;
    std::string name;
    bool sound, clock, dma, interrupt, start_fails, stop_fails, stuck;
    uint64_t started, written;
    unsigned starts, prepared;
    uint32_t hz;
    LpcmRates rates;
    uint8_t identity[16];
    void *wrap_context;
};

// An engine and its device.
struct Unit {
    AudioDevice *device;
    AudioEngine *engine;
    std::string name, location;
    uint32_t transport;
    uint32_t state, pauses, clients, stops, config, hz;
    bool published, inactive;
    std::vector<uint64_t> stamps;
    std::vector<StreamFormat> formats;
    StreamFormat format;
    void *pcm;
};

struct App {
    bool playing, online; // What it wants, and what the kernel has.
    Unit *on;
    unsigned errors, moves;
};

uint64_t g_now;
std::vector<std::unique_ptr<Timer>> g_timers;
std::vector<std::unique_ptr<Unit>> g_units;
std::map<const void *, const uint64_t *> g_tables;
std::map<const void *, int> g_references;
AudioDevice *g_starting;
std::vector<AudioDevice *> g_leaving;
bool g_slow_removal, g_held, g_dummy;
std::vector<AudioEngine *> g_kept; // By CoreAudio, after their outputs have gone
void (*g_report)(void *) noexcept;
Monitor monitors[hdmi_audio::kPortCount];
Monitor &monitor = monitors[0];
App app;

template<class Result, class... Args> Result method(const void *object, uint32_t slot, Result (*family)(Args...), Args... args) {
    const uint64_t own = g_tables.at(object)[slot];
    return (own ? reinterpret_cast<Result (*)(Args...)>(own) : family)(args...);
}
Unit &unit(const AudioEngine *engine) {
    for (auto &u : g_units) if (u->engine == engine && engine) return *u;
    std::abort();
}
Unit &unit(const AudioDevice *device) {
    for (auto &u : g_units) if (u->device == device) return *u;
    std::abort();
}
Unit *output(const char *name) {
    for (auto &u : g_units) if (u->published && !u->inactive && u->name == name) return u.get();
    return nullptr;
}
size_t outputs() {
    return static_cast<size_t>(std::count_if(g_units.begin(), g_units.end(), [](auto &u) { return u->published && !u->inactive; }));
}

IOReturn family_start(AudioEngine *) { std::abort(); }
IOReturn family_stop(AudioEngine *) { std::abort(); }
IOReturn start_hardware(AudioEngine *engine) { return method(engine, kpi::kSlotAudioStartEngine, family_start, engine); }
IOReturn stop_hardware(AudioEngine *engine) { return method(engine, kpi::kSlotAudioStopEngine, family_stop, engine); }

void start_io() {
    if (app.online || !app.on) return;
    app.online = true;
    auto *client = static_cast<AudioEngineUserClient *>(nullptr);
    if (method(app.on->engine, kpi::kSlotAudioStartClient, kpi_IOAudioEngine_startClient, app.on->engine, client) == kIOReturnSuccess) return;
    app.online = false;
    ++app.errors;
}
void stop_client() {
    if (!app.online) return;
    app.online = false;
    (void)kpi_IOAudioEngine_decrementActiveUserClients(app.on->engine);
}

// CoreAudio without a saved choice: HDMI before virtual outputs, then the newest. Apps follow the default.
void choose_default() {
    Unit *best = nullptr;
    const auto rank = [](const Unit &u) { return u.transport == kHdmiTransport ? 4 : u.transport == kVirtualTransport ? 5 : 9; };
    for (auto &u : g_units)
        if (u->published && !u->inactive && (!best || rank(*u) <= rank(*best))) best = u.get();
    if (best == app.on) return;
    if (app.on) stop_client();
    app.on = best;
    ++app.moves;
    if (app.playing) start_io();
}

void play() { app.playing = true; start_io(); }
void quit() { app.playing = false; stop_client(); }

void drop(const void *object) {
    if (!g_references.count(object) || --g_references[object]) return;
    g_references.erase(object);
    for (auto &u : g_units) {
        if (u->engine == object && object) {
            auto *engine = u->engine;
            method(engine, kpi::kSlotFree, kpi_IOAudioEngine_free, engine);
            u->engine = nullptr;
            method(engine, kpi::kSlotDtorD0, kpi_IOAudioEngine_dtor, engine);
            return;
        }
        if (u->device == object) {
            auto *device = u->device;
            u->device = nullptr;
            method(device, kpi::kSlotDtorD0, kpi_IOAudioDevice_dtor, device);
            return;
        }
    }
    std::free(const_cast<void *>(object)); // A buffer
}

// What IOKit does on its own thread after terminate.
void finish_removal() {
    for (auto *device : std::exchange(g_leaving, {})) {
        Unit &u = unit(device);
        if (app.on == &u) stop_client();
        auto *engine = u.engine;
        auto *provider = reinterpret_cast<IOService *>(u.device);
        ++g_references[engine];
        g_kept.push_back(engine);
        method(engine, kpi::kSlotStop, kpi_IOAudioEngine_stop, engine, provider);
        assert(u.state == kStopped); // Or the stop of the device stops the engine again.
        drop(engine);
        drop(u.device);
        choose_default();
    }
}
void coreaudio_lets_go() { for (auto *engine : std::exchange(g_kept, {})) drop(engine); }

void run_output_thread() {
    auto &changes = hdmi_audio::g_changes;
    while (!g_held && changes.seen != changes.reported) {
        changes.seen = changes.reported;
        hdmi_audio::follow_connections();
        if (!g_slow_removal) finish_removal();
    }
}

void run_ms(uint64_t ms, uint64_t late = 0) {
    const uint64_t end = g_now + ms * kMs;
    for (;;) {
        run_output_thread();
        Timer *next = nullptr;
        for (auto &timer : g_timers)
            if (timer->armed && timer->due + late <= end && (!next || timer->due < next->due)) next = timer.get();
        if (!next) break;
        assert(next->attached);
        g_now = std::max(g_now, next->due + late);
        next->armed = false;
        next->action(next->owner, reinterpret_cast<IOTimerEventSource *>(next));
    }
    g_now = end;
}

void report() { if (g_report) g_report(nullptr); }
void link_up(Monitor &monitor = monitors[0]) {
    monitor.sound = monitor.clock = true;
    // The stream that was running belongs to the earlier link.
    if (monitor.dma) monitor.clock = false;
}
void link_down(Monitor &monitor = monitors[0]) { monitor.sound = monitor.clock = false; }
void plug(const LpcmRates &rates, const char *name = "ARZOPA", Monitor &monitor = monitors[0]) {
    static uint32_t connections;
    monitor.rates = rates;
    monitor.name = name;
    link_up(monitor);
    monitor.sink = ++connections;
    report();
}
void unplug(Monitor &monitor = monitors[0]) {
    link_down(monitor);
    monitor.sink = 0;
    report();
}
void new_mode(const LpcmRates &rates, Monitor &monitor = monitors[0]) {
    monitor.rates = rates;
    link_up(monitor);
    report();
}

extern "C" {
extern const OSMetaClass kpi_gMetaClass_IOAudioDevice, kpi_gMetaClass_IOAudioEngine, kpi_gMetaClass_IOAudioStream;
extern const uint64_t kpi_vtable_IOAudioDevice[], kpi_vtable_IOAudioEngine[];
const OSMetaClass kpi_gMetaClass_IOAudioDevice{}, kpi_gMetaClass_IOAudioEngine{}, kpi_gMetaClass_IOAudioStream{};
const uint64_t kpi_vtable_IOAudioDevice[1]{}, kpi_vtable_IOAudioEngine[1]{};
uint32_t kpi_OSMetaClass_getClassSize(const OSMetaClass *meta) {
    return meta == &kpi_gMetaClass_IOAudioDevice ? kDeviceSize : meta == &kpi_gMetaClass_IOAudioEngine ? kEngineSize : kStreamSize;
}
void kpi_OSObject_release(const OSObject *object) { drop(object); }
IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_withOptions(uint32_t, size_t bytes, size_t) {
    auto *memory = static_cast<IOBufferMemoryDescriptor *>(std::malloc(bytes));
    g_references[memory] = 1;
    return memory;
}
bool kpi_IOService_attach(IOService *service, IOService *) { ++g_references[service]; return true; }
void kpi_IOService_detach(IOService *service, IOService *) { drop(service); }
void kpi_IOService_registerService(IOService *service, uint32_t) {
    unit(reinterpret_cast<AudioDevice *>(service)).published = true;
    choose_default();
}
void kpi_IOService_terminate(IOService *service, uint32_t) {
    auto *device = reinterpret_cast<AudioDevice *>(service);
    assert(unit(device).published && !unit(device).inactive);
    unit(device).inactive = true;
    g_leaving.push_back(device);
}
void kpi_IORegistryEntry_setLocation(void *entry, const char *location, const void *) {
    unit(static_cast<AudioEngine *>(entry)).location = location;
}
uint64_t kpi_mach_absolute_time() { return g_now; }
void kpi_IOAudioDevice_ctor(AudioDevice *device, const OSMetaClass *) {
    g_references[device] = 1;
    g_units.push_back(std::make_unique<Unit>());
    g_units.back()->device = device;
}
void kpi_IOAudioDevice_dtor(AudioDevice *) {}
bool kpi_IOAudioDevice_init(AudioDevice *, OSDictionary *) { return true; }
bool kpi_IOAudioDevice_start(AudioDevice *device, IOService *provider) {
    g_starting = device;
    return method(device, kpi::kSlotAudioDeviceInitHardware, kpi_IOAudioDevice_initHardware, device, provider);
}
bool kpi_IOAudioDevice_initHardware(AudioDevice *, IOService *) { return true; }
void kpi_IOAudioDevice_setDeviceName(AudioDevice *device, const char *name) { unit(device).name = name; }
void kpi_IOAudioDevice_setManufacturerName(AudioDevice *, const char *) {}
void kpi_IOAudioDevice_setDeviceModelName(AudioDevice *, const char *) {}
void kpi_IOAudioDevice_setDeviceTransportType(AudioDevice *device, uint32_t type) { unit(device).transport = type; }
IOReturn kpi_IOAudioDevice_activateAudioEngine(AudioDevice *device, AudioEngine *engine) {
    auto *provider = reinterpret_cast<IOService *>(device);
    if (!method(engine, kpi::kSlotAudioEngineInitHardware, kpi_IOAudioEngine_initHardware, engine, provider)) return kIOReturnError;
    ++g_references[engine];
    return kIOReturnSuccess;
}
IOTimerEventSource *kpi_IOTimerEventSource_create(uint32_t, OSObject *owner, TimerAction action) {
    g_timers.push_back(std::make_unique<Timer>(Timer{action, owner, 0, false, false}));
    return reinterpret_cast<IOTimerEventSource *>(g_timers.back().get());
}
IOReturn kpi_IOTimerEventSource_setTimeoutMS(IOTimerEventSource *source, uint32_t ms) {
    auto &timer = *reinterpret_cast<Timer *>(source);
    assert(ms > 0 && timer.attached);
    timer.due = g_now + ms * kMs;
    timer.armed = true;
    return kIOReturnSuccess;
}
void kpi_IOTimerEventSource_cancelTimeout(IOTimerEventSource *source) { reinterpret_cast<Timer *>(source)->armed = false; }
IOReturn kpi_IOWorkLoop_addEventSource(IOWorkLoop *, IOEventSource *source) {
    reinterpret_cast<Timer *>(source)->attached = true;
    return kIOReturnSuccess;
}
IOReturn kpi_IOWorkLoop_removeEventSource(IOWorkLoop *, IOEventSource *source) {
    reinterpret_cast<Timer *>(source)->attached = false;
    return kIOReturnSuccess;
}
void kpi_IOAudioEngine_ctor(AudioEngine *engine, const OSMetaClass *) {
    g_references[engine] = 1;
    unit(g_starting).engine = engine;
}
void kpi_IOAudioEngine_dtor(AudioEngine *engine) {
    for (auto &m : monitors) assert(m.wrap_context != engine);
    for (auto &timer : g_timers) assert(timer->owner != reinterpret_cast<OSObject *>(engine) || !timer->attached);
}
void kpi_IOAudioEngine_free(AudioEngine *) {}
bool kpi_IOAudioEngine_init(AudioEngine *, OSDictionary *) { return true; }
bool kpi_IOAudioEngine_initHardware(AudioEngine *, IOService *) { return true; }
uint32_t kpi_IOAudioEngine_getState(AudioEngine *engine) { return unit(engine).state; }
IOWorkLoop *kpi_IOAudioEngine_getWorkLoop(const AudioEngine *) { return reinterpret_cast<IOWorkLoop *>(mock_vtable); }
void kpi_IOAudioEngine_stop(AudioEngine *engine, IOService *) { (void)kpi_IOAudioEngine_stopAudioEngine(engine); }
IOReturn kpi_IOAudioEngine_startAudioEngine(AudioEngine *engine) {
    Unit &u = unit(engine);
    if (u.state != kStopped && u.state != kResumed) return kIOReturnSuccess;
    u.pauses = 0;
    u.stamps.clear();
    const IOReturn ret = start_hardware(engine);
    if (ret == kIOReturnSuccess) u.state = kRunning;
    return ret;
}
IOReturn kpi_IOAudioEngine_stopAudioEngine(AudioEngine *engine) {
    Unit &u = unit(engine);
    if (u.state == kResumed) u.state = kStopped;
    if (u.state != kRunning) return kIOReturnSuccess;
    if (const IOReturn ret = stop_hardware(engine); ret != kIOReturnSuccess) return ret;
    u.state = kStopped;
    ++u.stops;
    return kIOReturnSuccess;
}
IOReturn kpi_IOAudioEngine_incrementActiveUserClients(AudioEngine *engine) {
    return ++unit(engine).clients == 1 ? kpi_IOAudioEngine_startAudioEngine(engine) : kIOReturnSuccess;
}
IOReturn kpi_IOAudioEngine_decrementActiveUserClients(AudioEngine *engine) {
    assert(unit(engine).clients > 0);
    return --unit(engine).clients == 0 ? kpi_IOAudioEngine_stopAudioEngine(engine) : kIOReturnSuccess;
}
IOReturn kpi_IOAudioEngine_startClient(AudioEngine *engine, AudioEngineUserClient *) {
    Unit &u = unit(engine);
    if (u.inactive) return kIOReturnError;
    const IOReturn ret = method(engine, kpi::kSlotAudioIncrementClients, kpi_IOAudioEngine_incrementActiveUserClients, engine);
    if (ret != kIOReturnSuccess && u.clients) --u.clients;
    return ret;
}
void kpi_IOAudioEngine_setSampleRate(AudioEngine *engine, const SampleRate *rate) { unit(engine).hz = rate->whole; }
IOReturn kpi_IOAudioEngine_pauseAudioEngine(AudioEngine *engine) {
    Unit &u = unit(engine);
    ++u.pauses;
    if (u.state != kRunning && u.state != kResumed) return kIOReturnSuccess;
    if (const IOReturn ret = stop_hardware(engine); ret != kIOReturnSuccess) return ret;
    u.state = kPaused;
    stop_client(); // The notification takes every client offline first.
    return kIOReturnSuccess;
}
IOReturn kpi_IOAudioEngine_resumeAudioEngine(AudioEngine *engine) {
    Unit &u = unit(engine);
    if (u.pauses && --u.pauses) return kIOReturnSuccess;
    if (u.state != kPaused) return kIOReturnSuccess;
    u.state = kResumed;
    if (!u.clients) (void)kpi_IOAudioEngine_stopAudioEngine(engine);
    if (app.playing && u.state != kRunning) start_io(); // CoreAudio, for a device in use.
    return kIOReturnSuccess;
}
void kpi_IOAudioEngine_beginConfigurationChange(AudioEngine *engine) { ++unit(engine).config; }
void kpi_IOAudioEngine_completeConfigurationChange(AudioEngine *engine) { assert(unit(engine).config == 1); unit(engine).config = 0; }
IOReturn kpi_IOAudioEngine_addAudioStream(AudioEngine *, AudioStream *) { return kIOReturnSuccess; }
void kpi_IOAudioEngine_setDescription(AudioEngine *engine, const char *name) { assert(unit(engine).name == name); }
void kpi_IOAudioEngine_setSampleOffset(AudioEngine *, uint32_t) {}
void kpi_IOAudioEngine_setNumSampleFramesPerBuffer(AudioEngine *, uint32_t frames) { assert(frames == kRingFrames); }
void kpi_IOAudioEngine_takeTimeStamp(AudioEngine *engine, bool increment, uint64_t *time) {
    Unit &u = unit(engine);
    assert(increment == !u.stamps.empty());
    u.stamps.push_back(time ? *time : g_now);
}
IOReturn kpi_IOAudioEngine_eraseOutputSamples(AudioEngine *, const void *, void *, uint32_t, uint32_t,
                                             const AudioFormat *, AudioStream *) { return kIOReturnSuccess; }
// The stream stands for the unit whose engine starts.
AudioStream *kpi_IOAudioStream_alloc(const OSMetaClass *) { return reinterpret_cast<AudioStream *>(&unit(g_starting)); }
Unit &unit(AudioStream *stream) { return *reinterpret_cast<Unit *>(stream); }
bool kpi_IOAudioStream_initWithAudioEngine(AudioStream *, AudioEngine *, uint32_t, uint32_t, const char *, OSDictionary *) { return true; }
void kpi_IOAudioStream_setSampleBuffer(AudioStream *stream, void *pcm, uint32_t) { unit(stream).pcm = pcm; }
void kpi_IOAudioStream_clearAvailableFormats(AudioStream *stream) { assert(unit(stream).config == 1); unit(stream).formats.clear(); }
void kpi_IOAudioStream_addAvailableFormat(AudioStream *stream, const AudioFormat *format, const SampleRate *rate,
                                         const SampleRate *, const AudioIoFunction *, uint32_t) {
    unit(stream).formats.push_back({rate->whole, static_cast<uint8_t>(format->channels), format->depth});
}
IOReturn kpi_IOAudioStream_setFormat(AudioStream *stream, const AudioFormat *format, bool) {
    Unit &u = unit(stream);
    assert(u.state != kRunning);
    u.format = {u.hz, static_cast<uint8_t>(format->channels), format->depth};
    return kIOReturnSuccess;
}
AudioControl *kpi_IOAudioLevelControl_createVolumeControl(int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, const char *,
                                                         uint32_t, uint32_t) { return reinterpret_cast<AudioControl *>(mock_vtable); }
AudioControl *kpi_IOAudioToggleControl_createMuteControl(bool, uint32_t, const char *, uint32_t, uint32_t) {
    return reinterpret_cast<AudioControl *>(mock_vtable);
}
void kpi_IOAudioControl_setValueChangeHandler(AudioControl *, ValueAction, OSObject *) {}
IOReturn kpi_IOAudioEngine_addDefaultAudioControl(AudioEngine *, AudioControl *) { return kIOReturnSuccess; }
}

} // namespace

void install_vptr(void *object, const uint64_t *table) noexcept { g_tables[object] = table; }
bool bootdev::dummy_audio() noexcept { return g_dummy; }

// The hardware half, reduced to what the engine can see of it.
namespace hdmi_audio {
struct Port { Monitor &monitor; };
constinit Port g_ports[]{{monitors[0]}, {monitors[1]}};
Port &hdmi_port(uint32_t number) noexcept { return g_ports[number]; }
const uint8_t *sink_identity(const Port &p) noexcept { return p.monitor.identity; }
bool enabled() noexcept { return true; }
bool prepare(Port &p) noexcept {
    assert(!p.monitor.dma);
    ++p.monitor.prepared;
    return true;
}
const char *controller_compatible(const Port &) noexcept { return "host"; }
const char *sink_name(const Port &p) noexcept { return p.monitor.name.c_str(); }
uint32_t connected_sink(const Port &p) noexcept { return p.monitor.sink; }
bool link_ok(const Port &p) noexcept { return p.monitor.sound; }
bool link_clock_unchanged(const Port &p) noexcept { return p.monitor.clock; }
bool offered_rates(const Port &p, LpcmRates &out) noexcept {
    if (p.monitor.sound) out = p.monitor.rates;
    return p.monitor.sound;
}
void set_sink_callback(void (*cb)(void *) noexcept, void *) noexcept { g_report = cb; }
void set_wrap_callback(Port &p, void (*)(void *, uint64_t) noexcept, void *context) noexcept { p.monitor.wrap_context = context; }
bool irq_active(const Port &p) noexcept { return p.monitor.interrupt; }
bool start(Port &p, const StreamFormat &format) noexcept {
    assert(!p.monitor.dma);
    if (!p.monitor.sound || p.monitor.start_fails || !supported_format(p.monitor.rates, format)) return false;
    p.monitor.dma = p.monitor.clock = true;
    p.monitor.hz = format.hz;
    p.monitor.started = g_now;
    ++p.monitor.starts;
    return true;
}
bool stop(Port &p) noexcept { return stop_transport(p); }
bool stop_transport(Port &p) noexcept {
    p.monitor.dma = false;
    return !p.monitor.stop_fails;
}
bool dma_frame(const Port &p, uint32_t &frame) noexcept {
    if (!p.monitor.dma || p.monitor.stuck) return false;
    frame = static_cast<uint32_t>(to_ns(g_now - p.monitor.started) / 1000 * p.monitor.hz / 1000000 % kRingFrames);
    return true;
}
void log_transport_state(const Port &, bool) noexcept {}
void write_frame(const Port &p, uint32_t, const int32_t *) noexcept { ++p.monitor.written; }
void write_barrier() noexcept {}
} // namespace hdmi_audio

namespace {
bool playing_on(const char *name) { return app.online && app.on == output(name) && app.on->state == kRunning; }
bool playing_sound(const char *name = "ARZOPA") { return playing_on(name) && monitor.dma; }
bool playing_silently(const char *name = "ARZOPA") { return playing_on(name) && !monitor.dma; }

void send_samples(Unit &u) {
    static float mix[2 * 512];
    const AudioFormat format = hdmi_audio::audio_format(u.format);
    const void *in = mix;
    const uint32_t first = 0, count = 512;
    const AudioFormat *f = &format;
    auto *stream = reinterpret_cast<AudioStream *>(&u);
    for (auto slot : {kpi::kSlotAudioClip, kpi::kSlotAudioErase})
        assert(method(u.engine, slot, kpi_IOAudioEngine_eraseOutputSamples, u.engine, in, u.pcm, first, count, f, stream) == kIOReturnSuccess);
}

// Every wrap has its own time, exactly where the sample rate puts it, however late the timer ran.
void check_stamps(const Unit &u, uint32_t hz) {
    for (size_t i = 0; i < u.stamps.size(); ++i) {
        const auto exact = static_cast<uint64_t>(static_cast<__uint128_t>(i) * kRingFrames * 54000000 / hz);
        const uint64_t at = u.stamps[i] - u.stamps[0];
        assert(at >= exact && at <= exact + 1);
    }
}

void check_silent_clock() {
    for (const auto &rate : hdmi_audio::kPcmRates) {
        const silent_clock::Ring ring{rate.hz, kRingFrames};
        // Up to a year.
        for (uint64_t wrap : {uint64_t{1}, uint64_t{2}, uint64_t{12345}, uint64_t{365} * 86400 * rate.hz / kRingFrames}) {
            const uint64_t at = ring.wrap_time(wrap);
            const auto frames = static_cast<__uint128_t>(wrap) * kRingFrames;
            assert(at == static_cast<uint64_t>((frames * 1000000000 + rate.hz - 1) / rate.hz));
            assert(ring.wraps(at) == wrap && ring.frame(at) == 0);
            assert(ring.wraps(at - 1) == wrap - 1 && ring.frame(at - 1) == kRingFrames - 1);
            assert(ring.ms_to_next_wrap(at - 1) == 1);
            const uint64_t next = at + uint64_t{ring.ms_to_next_wrap(at)} * 1000000;
            assert(ring.wraps(next) == wrap + 1);
        }
    }
    std::puts("PASS a silent clock without drift at every rate");
}

void check_dummy() {
    // Without snd-dummy there is none.
    dummy_audio::register_device();
    assert(!outputs());
    g_dummy = true;
    dummy_audio::register_device();
    dummy_audio::register_device();
    Unit *dummy = output("Dummy");
    assert(outputs() == 1 && dummy && dummy->transport == kVirtualTransport);
    assert(dummy->formats.size() == 1 && dummy->formats[0] == (StreamFormat{48000, 2, 16}) && dummy->format == dummy->formats[0]);
    play();
    assert(playing_silently("Dummy") && app.errors == 0);
    send_samples(*dummy);
    run_ms(60000, 3 * kMs);
    assert(dummy->stamps.size() == 1 + 60000 / 256);
    check_stamps(*dummy, 48000);
    const uint64_t since = to_ns(g_now - dummy->stamps[0]);
    assert(method(dummy->engine, kpi::kSlotAudioCurrentFrame, +[](AudioEngine *) { return ~0u; }, dummy->engine) ==
           since / 1000 * 48000 / 1000000 % kRingFrames);
    // A work loop that was held up for a second catches up with every wrap.
    run_ms(1000, 900 * kMs);
    run_ms(2000);
    check_stamps(*dummy, 48000);
    quit();
    assert(dummy->state == kStopped);
    run_ms(1000);
    play();
    assert(playing_silently("Dummy"));
    std::puts("PASS the Dummy output, only with snd-dummy");
}

void check_monitors() {
    // A start without a monitor adds no HDMI output.
    hdmi_audio::register_device();
    run_ms(1000);
    assert(outputs() == 1 && !monitor.prepared && playing_silently("Dummy"));

    // The first monitor takes over what plays, and offers what it lists.
    plug(kEverything);
    assert(outputs() == 1); // Not on the display driver's thread
    run_ms(5);
    Unit *hdmi = output("ARZOPA");
    assert(outputs() == 2 && hdmi && hdmi->transport == kHdmiTransport && hdmi->formats.size() == 63);
    assert(playing_sound() && monitor.starts == 1 && app.errors == 0);
    assert(hdmi->format == (StreamFormat{48000, 2, 24}));
    send_samples(*hdmi);
    assert(monitor.written == 1024);
    run_ms(5000);
    assert(playing_sound() && monitor.starts == 1);

    // Pulled while it plays, and back.
    for (int round = 0; round < 3; ++round) {
        unplug();
        run_ms(5);
        assert(outputs() == 1 && playing_silently("Dummy"));
        run_ms(1000);
        plug(kEverything);
        run_ms(5);
        assert(outputs() == 2 && playing_sound());
        coreaudio_lets_go(); // Of the old one, after the new one plays.
        run_ms(1000);
        assert(playing_sound());
        send_samples(*output("ARZOPA"));
    }
    // Gone and back before the thread has run, and while the old output still stops.
    unplug();
    plug(kEverything);
    run_ms(5);
    assert(outputs() == 2 && playing_sound());
    coreaudio_lets_go();
    g_slow_removal = true;
    unsigned starts = monitor.starts;
    unplug();
    run_ms(5);
    plug(kEverything);
    run_ms(500);
    assert(outputs() == 1 && monitor.starts == starts);
    unplug();
    plug(kStereo48, "Other");
    g_slow_removal = false;
    finish_removal();
    run_ms(5);
    assert(outputs() == 2 && playing_sound("Other") && output("Other")->formats.size() == 1);
    coreaudio_lets_go();

    // An old output never plays to the next monitor, even if its removal is late.
    g_held = true;
    starts = monitor.starts;
    unplug();
    plug(kEverything);
    run_ms(500);
    assert(monitor.starts == starts);
    g_held = false;
    run_ms(5);
    assert(outputs() == 2 && playing_sound());
    // Moved from port to port, faster than CoreAudio lets go, with a transport that reports a problem.
    monitor.stop_fails = true;
    for (int move = 0; move < 4; ++move) {
        unplug();
        plug(kEverything);
        run_ms(5);
        assert(outputs() == 2 && playing_sound());
    }
    monitor.stop_fails = false;
    assert(g_kept.size() == 5);
    coreaudio_lets_go();
    run_ms(500);
    assert(outputs() == 2 && playing_sound() && app.errors == 0);
    std::puts("PASS an HDMI output that comes and goes with the monitor");
}

void check_link() {
    Unit &hdmi = *output("ARZOPA");
    const unsigned moves = app.moves;
    // Another video mode takes the link away for a moment. The output stays, and the app plays on.
    for (int round = 0; round < 3; ++round) {
        link_down();
        run_ms(150);
        assert(playing_silently() && hdmi.formats.size() == 63);
        run_ms(1000);
        check_stamps(hdmi, 48000);
        new_mode(kEverything);
        run_ms(5);
        assert(playing_sound());
    }
    // The new mode is ready before the watchdog has seen the old one go.
    link_down();
    new_mode(kEverything);
    run_ms(5);
    assert(playing_sound() && monitor.clock);

    // It may leave no room for the format that plays. The timer of the running stream and the
    // silent clock can both see that before the driver has read the formats.
    constexpr StreamFormat surround{48000, 6, 24};
    for (bool silent : {false, true}) {
        new_mode(kEverything);
        run_ms(5);
        hdmi_audio::restart_engine(hdmi.engine, &surround);
        assert(playing_sound() && hdmi.format == surround);
        if (silent) {
            link_down();
            run_ms(150);
            assert(playing_silently());
        }
        g_held = true;
        new_mode(kStereo48);
        run_ms(300);
        g_held = false;
        assert(playing_sound() && hdmi.format == (StreamFormat{48000, 2, 16}) && hdmi.formats.size() == 1);
    }
    new_mode(kEverything);
    run_ms(5);
    // The link can dip without a new one. The stream goes on.
    const unsigned starts = monitor.starts;
    monitor.sound = false;
    run_ms(300);
    monitor.sound = true;
    run_ms(300);
    assert(playing_sound() && monitor.starts == starts);
    assert(app.moves == moves && app.errors == 0 && hdmi.stops == 0);

    // Nothing to restart while no app plays.
    quit();
    assert(hdmi.state == kStopped && hdmi.stops == 1);
    link_down();
    run_ms(500);
    new_mode(kStereo48);
    run_ms(5);
    assert(hdmi.state == kStopped && !monitor.dma && hdmi.formats.size() == 1);
    link_down();
    play();
    assert(playing_silently());
    // The link can also come back without a report.
    link_up();
    run_ms(300);
    assert(playing_sound() && app.errors == 0);
    std::puts("PASS video modes that change while an app plays");

    // A fault on a working link still ends in an error.
    monitor.stuck = true;
    run_ms(300);
    assert(hdmi.state == kStopped && !monitor.dma && hdmi.stops == 2 && app.errors == 0);
    monitor.stuck = false;
    quit();
    monitor.start_fails = true;
    play();
    assert(hdmi.state == kStopped && app.errors == 1);
    monitor.start_fails = false;
    quit();
    play();
    assert(playing_sound() && app.errors == 1);
    // As does a transport that cannot be stopped.
    monitor.stop_fails = true;
    link_down();
    run_ms(150);
    assert(!hdmi_audio::self(hdmi.engine).running && !hdmi_audio::self(hdmi.engine).timer_armed);
    std::puts("PASS DMA faults on a working link");
}

// Another app, which plays to one output whatever the default is.
void play_on(Unit &u) {
    auto *client = static_cast<AudioEngineUserClient *>(nullptr);
    assert(method(u.engine, kpi::kSlotAudioStartClient, kpi_IOAudioEngine_startClient, u.engine, client) == kIOReturnSuccess);
}

void check_two_monitors() {
    quit();
    for (auto &m : monitors) m.stop_fails = false, m.interrupt = true;
    unplug();
    run_ms(5);
    coreaudio_lets_go();
    assert(outputs() == 1);
    Monitor &left = monitors[0], &right = monitors[1];
    const auto idle = [](const Monitor &m) { return !m.dma; };
    const uint8_t lg[16]{0x1e, 0x6d, 0x4f, 0x77, 0, 0, 0, 0, 0x0b, 0x1f, 0x01, 0x03, 0x80, 0x46, 0x28, 0x78};
    const uint8_t msi[16]{0x36, 0x69, 0xb5, 0x40, 0, 0, 0, 0, 0x26, 0x23, 0x01, 0x04, 0xa5, 0x35, 0x1d, 0x78};
    mem_copy(left.identity, lg, 16);
    mem_copy(right.identity, msi, 16);

    // Both appear at once, each with its own name, formats and ID.
    plug(kEverything, "Left", left);
    plug(kStereo48, "Right", right);
    run_ms(5);
    Unit *l = output("Left"), *r = output("Right");
    assert(outputs() == 3 && l && r && l->formats.size() == 63 && r->formats.size() == 1);
    assert(l->location == "1E6D4F77-0000-0000-0B1F-010380462878" && r->location == "3669B540-0000-0000-2623-0104A5351D78");

    // Two apps play to them. Samples and time go to the right monitor.
    const uint64_t before[] = {left.written, right.written};
    play_on(*l);
    assert(left.dma && idle(right));
    play_on(*r);
    assert(left.dma && right.dma && left.hz == 48000 && l->format.bits == 24 && r->format.bits == 16);
    assert(left.wrap_context == l->engine && right.wrap_context == r->engine);
    send_samples(*l);
    assert(left.written == before[0] + 1024 && right.written == before[1]);
    send_samples(*r);
    assert(left.written == before[0] + 1024 && right.written == before[1] + 1024);
    run_ms(5000);

    // A new video mode, a fault and a pulled cable on one leave the other alone.
    const unsigned starts = left.starts;
    link_down(right);
    run_ms(150);
    assert(l->state == kRunning && left.dma && idle(right));
    new_mode(kStereo48, right);
    run_ms(300);
    right.stuck = true;
    run_ms(300);
    right.stuck = false;
    assert(l->state == kRunning && left.dma && left.starts == starts);
    unplug(right);
    run_ms(5);
    assert(outputs() == 2 && !output("Right") && l->state == kRunning && left.dma && left.starts == starts && left.wrap_context == l->engine);

    // Both go at once, and come back as two of the same kind. Their IDs differ, and stay with the ports.
    unplug(left);
    run_ms(5);
    coreaudio_lets_go();
    mem_copy(right.identity, lg, 16);
    const std::string id = "1E6D4F77-0000-0000-0B1F-010380462878";
    for (int round = 0; round < 2; ++round) {
        plug(kEverything, "Left", left);
        plug(kEverything, "Right", right);
        run_ms(5);
        assert(outputs() == 3 && output("Left")->location == id && output("Right")->location == id + "_1");
        unplug(left);
        run_ms(5);
        plug(kEverything, "Left", left);
        run_ms(5);
        assert(output("Left")->location == id && output("Right")->location == id + "_1");
        unplug(left);
        unplug(right);
        run_ms(5);
        coreaudio_lets_go();
        assert(outputs() == 1);
    }
    std::puts("PASS two monitors, each with its own output");
}
} // namespace
} // namespace pectin

int main() {
    pectin::check_silent_clock();
    pectin::monitor.interrupt = true;
    pectin::check_dummy();
    pectin::check_monitors();
    pectin::check_link();
    pectin::check_two_monitors();
}
