#pragma once

#include "silent_clock.hpp"
#include "vma2_kpi.hpp"

// What the sound outputs share: IOAudioFamily's interface and subclasses of its device and engine.
namespace pectin::ioaudio {

// Kernel.framework IOAudioTypes.h, with Darwin ARM64 alignment.
struct AudioFormat {
    uint32_t channels, format, representation;
    uint8_t depth, width, alignment, byte_order, mixable;
    uint32_t driver_tag;
};
struct SampleRate {
    uint32_t whole, fraction;
};
struct FormatExtension;
struct AudioDevice;
struct AudioEngine;
struct AudioEngineUserClient;
struct AudioStream;
struct AudioControl;
struct IOWorkLoop;
struct IOEventSource;
struct IOTimerEventSource;
using AudioIoFunction = IOReturn (*)(const void *, void *, uint32_t, uint32_t, const AudioFormat *, AudioStream *);
using ValueAction = IOReturn (*)(OSObject *, AudioControl *, int32_t, int32_t);
using TimerAction = void (*)(OSObject *, IOTimerEventSource *);
static_assert(sizeof(AudioFormat) == 24 && offsetof(AudioFormat, driver_tag) == 20);
static_assert(sizeof(SampleRate) == 8);

extern "C" {
extern const OSMetaClass kpi_gMetaClass_IOAudioDevice;
extern const OSMetaClass kpi_gMetaClass_IOAudioEngine;
extern const OSMetaClass kpi_gMetaClass_IOAudioStream;
extern const uint64_t kpi_vtable_IOAudioDevice[];
extern const uint64_t kpi_vtable_IOAudioEngine[];
uint32_t kpi_OSMetaClass_getClassSize(const OSMetaClass *);
void kpi_IOService_detach(IOService *, IOService *);
uint64_t kpi_mach_absolute_time();
void kpi_IOAudioDevice_ctor(AudioDevice *, const OSMetaClass *);
void kpi_IOAudioDevice_dtor(AudioDevice *);
bool kpi_IOAudioDevice_init(AudioDevice *, OSDictionary *);
bool kpi_IOAudioDevice_start(AudioDevice *, IOService *);
bool kpi_IOAudioDevice_initHardware(AudioDevice *, IOService *);
void kpi_IOAudioDevice_setDeviceName(AudioDevice *, const char *);
void kpi_IOAudioDevice_setManufacturerName(AudioDevice *, const char *);
void kpi_IOAudioDevice_setDeviceModelName(AudioDevice *, const char *);
void kpi_IOAudioDevice_setDeviceTransportType(AudioDevice *, uint32_t);
IOReturn kpi_IOAudioDevice_activateAudioEngine(AudioDevice *, AudioEngine *);
IOTimerEventSource *kpi_IOTimerEventSource_create(uint32_t, OSObject *, TimerAction);
IOReturn kpi_IOTimerEventSource_setTimeoutMS(IOTimerEventSource *, uint32_t);
void kpi_IOTimerEventSource_cancelTimeout(IOTimerEventSource *);
IOReturn kpi_IOWorkLoop_addEventSource(IOWorkLoop *, IOEventSource *);
IOReturn kpi_IOWorkLoop_removeEventSource(IOWorkLoop *, IOEventSource *);
void kpi_IOAudioEngine_ctor(AudioEngine *, const OSMetaClass *);
void kpi_IOAudioEngine_dtor(AudioEngine *);
void kpi_IOAudioEngine_free(AudioEngine *);
bool kpi_IOAudioEngine_init(AudioEngine *, OSDictionary *);
bool kpi_IOAudioEngine_initHardware(AudioEngine *, IOService *);
uint32_t kpi_IOAudioEngine_getState(AudioEngine *);
IOWorkLoop *kpi_IOAudioEngine_getWorkLoop(const AudioEngine *);
void kpi_IOAudioEngine_stop(AudioEngine *, IOService *);
IOReturn kpi_IOAudioEngine_startAudioEngine(AudioEngine *);
IOReturn kpi_IOAudioEngine_stopAudioEngine(AudioEngine *);
IOReturn kpi_IOAudioEngine_incrementActiveUserClients(AudioEngine *);
IOReturn kpi_IOAudioEngine_decrementActiveUserClients(AudioEngine *);
IOReturn kpi_IOAudioEngine_startClient(AudioEngine *, AudioEngineUserClient *);
void kpi_IOAudioEngine_setSampleRate(AudioEngine *, const SampleRate *);
IOReturn kpi_IOAudioEngine_pauseAudioEngine(AudioEngine *);
IOReturn kpi_IOAudioEngine_resumeAudioEngine(AudioEngine *);
void kpi_IOAudioEngine_beginConfigurationChange(AudioEngine *);
void kpi_IOAudioEngine_completeConfigurationChange(AudioEngine *);
IOReturn kpi_IOAudioEngine_addAudioStream(AudioEngine *, AudioStream *);
void kpi_IOAudioEngine_setDescription(AudioEngine *, const char *);
void kpi_IOAudioEngine_setSampleOffset(AudioEngine *, uint32_t);
void kpi_IOAudioEngine_setNumSampleFramesPerBuffer(AudioEngine *, uint32_t);
void kpi_IOAudioEngine_takeTimeStamp(AudioEngine *, bool, uint64_t *);
IOReturn kpi_IOAudioEngine_eraseOutputSamples(AudioEngine *, const void *, void *, uint32_t, uint32_t,
                                             const AudioFormat *, AudioStream *);
AudioStream *kpi_IOAudioStream_alloc(const OSMetaClass *);
bool kpi_IOAudioStream_initWithAudioEngine(AudioStream *, AudioEngine *, uint32_t, uint32_t,
                                          const char *, OSDictionary *);
void kpi_IOAudioStream_setSampleBuffer(AudioStream *, void *, uint32_t);
void kpi_IOAudioStream_clearAvailableFormats(AudioStream *);
void kpi_IOAudioStream_addAvailableFormat(AudioStream *, const AudioFormat *, const SampleRate *,
                                         const SampleRate *, const AudioIoFunction *, uint32_t);
IOReturn kpi_IOAudioStream_setFormat(AudioStream *, const AudioFormat *, bool);
AudioControl *kpi_IOAudioLevelControl_createVolumeControl(int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t,
                                                         const char *, uint32_t, uint32_t);
AudioControl *kpi_IOAudioToggleControl_createMuteControl(bool, uint32_t, const char *, uint32_t, uint32_t);
void kpi_IOAudioControl_setValueChangeHandler(AudioControl *, ValueAction, OSObject *);
IOReturn kpi_IOAudioEngine_addDefaultAudioControl(AudioEngine *, AudioControl *);
}

inline constexpr uint32_t kLinearPcm = 0x6c70636d;  // 'lpcm'
inline constexpr uint32_t kSignedInt = 0x73696e74; // 'sint'
inline constexpr uint32_t kHdmiTransport = 0x68646d69; // 'hdmi'
inline constexpr uint32_t kVirtualTransport = 0x76697274; // 'virt'
inline constexpr uint32_t kOtherTransport = 0x6f746872; // 'othr'
inline constexpr uint32_t kDirectionOutput = 0;
inline constexpr uint32_t kDirectionInput = 1;
inline constexpr uint32_t kEngineStopped = 0;
inline constexpr uint32_t kDeviceSize = 0xe0;
inline constexpr uint32_t kEngineSize = 0x118;
inline constexpr uint32_t kStreamSize = 0x150;

template <typename Object>
void release(Object *object) noexcept {
    if (object) kpi_OSObject_release(reinterpret_cast<const OSObject *>(object));
}

// One kind of output. The state of an engine follows IOAudioFamily's part of the object: CoreAudio can
// hold on to an engine after a new one has taken its place.
struct Classes {
    CustomMetaClass device_meta, engine_meta;
    uint64_t *device_vtable, *engine_vtable;
    uint32_t engine_bytes;
};

template <typename State>
State &state_of(AudioEngine *engine) noexcept {
    static_assert(alignof(State) <= 8 && kEngineSize % 8 == 0);
    return *reinterpret_cast<State *>(reinterpret_cast<uint8_t *>(engine) + kEngineSize);
}

bool make_classes(Classes &classes, const char *device, const char *engine) noexcept;

// Adds the methods that every class needs. The state starts as zeros.
template <Classes &classes, typename State>
bool make_classes(const char *device, const char *engine) noexcept {
    classes.engine_bytes = kEngineSize + sizeof(State);
    if (!make_classes(classes, device, engine)) return false;
    set_vslot(classes.device_vtable, kpi::kSlotDtorD0, +[](AudioDevice *object) noexcept {
        kpi_IOAudioDevice_dtor(object);
        kpi_IOFreeData(object, kDeviceSize);
    });
    set_vslot(classes.device_vtable, kpi::kSlotGetMetaClass,
              +[](AudioDevice *) noexcept -> const OSMetaClass * { return classes.device_meta.as_meta(); });
    set_vslot(classes.engine_vtable, kpi::kSlotDtorD0, +[](AudioEngine *object) noexcept {
        kpi_IOAudioEngine_dtor(object);
        kpi_IOFreeData(object, classes.engine_bytes);
    });
    set_vslot(classes.engine_vtable, kpi::kSlotGetMetaClass,
              +[](AudioEngine *) noexcept -> const OSMetaClass * { return classes.engine_meta.as_meta(); });
    set_vslot(classes.engine_vtable, kpi::kSlotAudioHiRes, +[](AudioEngine *) noexcept { return false; });
    return true;
}

// Creates and publishes a device. The caller releases it.
AudioDevice *publish(Classes &classes, const char *name, const char *compatible) noexcept;
// Creates the engine of a device, from the device's initHardware. IOAudioFamily makes its ID from the names of
// the class and the location, so engines of one class need a location each.
AudioEngine *add_engine(Classes &classes, AudioDevice *device, const char *location = nullptr) noexcept;

IOReturn add_timer(AudioEngine *engine, TimerAction action, IOTimerEventSource *&out) noexcept;
void remove_timer(AudioEngine *engine, IOTimerEventSource *&timer) noexcept;

// Volume and mute, for outputs without controls of their own.
bool add_controls(AudioEngine *engine, ValueAction volume, ValueAction mute) noexcept;

// Plays to nothing on the system clock. The engine's timer calls tick when the buffer wraps.
struct SilentRun {
    uint64_t start, wraps;

    void begin(uint64_t now) noexcept {
        start = now;
        wraps = 0;
    }
    uint64_t ns() const noexcept;
    // Reports the wraps since the last call. Returns the time to the next one.
    uint32_t tick(AudioEngine *engine, silent_clock::Ring ring) noexcept;
};

} // namespace pectin::ioaudio
