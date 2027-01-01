#include "ioaudio.hpp"
#include "uart_log.hpp"
#include "volume.hpp"

namespace pectin::ioaudio {
namespace {

constexpr char kAudioFamily[] = "com.apple.iokit.IOAudioFamily";
constexpr uint32_t kTimerOnWorkLoop = 0xff; // kIOTimerEventSourceOptionsPriorityWorkLoop
constexpr uint32_t kControlOutput = 0x6f757470; // 'outp'
constexpr uint32_t kControlAllChannels = 0;
constexpr char kControlAllChannelsName[] = "All Channels";

OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }

bool add_control(AudioEngine *engine, AudioControl *control, ValueAction changed) noexcept {
    if (!control) return false;
    kpi_IOAudioControl_setValueChangeHandler(control, changed, reinterpret_cast<OSObject *>(engine));
    const bool ok = kpi_IOAudioEngine_addDefaultAudioControl(engine, control) == kIOReturnSuccess;
    release(control);
    return ok;
}

} // namespace

bool make_classes(Classes &classes, const char *device, const char *engine) noexcept {
    // The kernel collection contains the classes even before the kext initializes them.
    const int load_rc = kpi_OSKextLoadKextWithIdentifier(kAudioFamily);
    const uint32_t device_size = kpi_OSMetaClass_getClassSize(&kpi_gMetaClass_IOAudioDevice);
    const uint32_t engine_size = kpi_OSMetaClass_getClassSize(&kpi_gMetaClass_IOAudioEngine);
    const uint32_t stream_size = kpi_OSMetaClass_getClassSize(&kpi_gMetaClass_IOAudioStream);
    if (load_rc != 0 || device_size != kDeviceSize || engine_size != kEngineSize || stream_size != kStreamSize) {
        klog("[pectin:audio] IOAudioFamily load rc=0x%x: device=0x%x engine=0x%x stream=0x%x\n",
             load_rc, device_size, engine_size, stream_size);
        return false;
    }
    // Register the injected subclasses against their initialized parent kext.
    void *mod = kpi_OSMetaClass_preModLoad(kAudioFamily);
    if (!mod) {
        klog("[pectin:audio] IOAudioFamily preModLoad failed\n");
        return false;
    }
    const bool made = classes.device_meta.init(device, &kpi_gMetaClass_IOAudioDevice, kDeviceSize, no_factory) &&
                      classes.engine_meta.init(engine, &kpi_gMetaClass_IOAudioEngine, classes.engine_bytes, no_factory);
    const int post_rc = kpi_OSMetaClass_postModLoad(mod);
    if (post_rc != 0 || !made) {
        klog("[pectin:audio] IOAudioFamily postModLoad rc=0x%x subclasses=%u\n", post_rc, made ? 1u : 0u);
        return false;
    }
    classes.device_vtable = clone_vtable(kpi_vtable_IOAudioDevice, kpi::kVtableSlotsIOAudioDevice);
    classes.engine_vtable = clone_vtable(kpi_vtable_IOAudioEngine, kpi::kVtableSlotsIOAudioEngine);
    return classes.device_vtable && classes.engine_vtable;
}

AudioDevice *publish(Classes &classes, const char *name, const char *compatible) noexcept {
    IOService *resources = kpi_IOService_getResourceService();
    auto *device = resources ? static_cast<AudioDevice *>(kpi_IOMallocData(kDeviceSize)) : nullptr;
    if (!device) return nullptr;
    mem_zero(device, kDeviceSize);
    kpi_IOAudioDevice_ctor(device, classes.device_meta.as_meta());
    install_vptr(device, classes.device_vtable);
    kpi_OSMetaClass_instanceConstructed(classes.device_meta.as_meta());
    auto *service = reinterpret_cast<IOService *>(device);
    if (!kpi_IOAudioDevice_init(device, nullptr) || !kpi_IOService_attach(service, resources)) {
        release(device);
        return nullptr;
    }
    kpi_IORegistryEntry_setName(service, name, nullptr);
    if (compatible) kpi_IORegistryEntry_setPropStr(service, "compatible", compatible);
    if (!kpi_IOAudioDevice_start(device, resources)) {
        kpi_IOService_detach(service, resources);
        release(device);
        return nullptr;
    }
    kpi_IOService_registerService(service, 0);
    return device;
}

AudioEngine *add_engine(Classes &classes, AudioDevice *device, const char *location) noexcept {
    auto *engine = static_cast<AudioEngine *>(kpi_IOMallocData(classes.engine_bytes));
    if (!engine) return nullptr;
    mem_zero(engine, classes.engine_bytes);
    kpi_IOAudioEngine_ctor(engine, classes.engine_meta.as_meta());
    install_vptr(engine, classes.engine_vtable);
    kpi_OSMetaClass_instanceConstructed(classes.engine_meta.as_meta());
    const bool ready = kpi_IOAudioEngine_init(engine, nullptr);
    if (ready && location) kpi_IORegistryEntry_setLocation(engine, location, nullptr);
    const bool ok = ready && kpi_IOAudioDevice_activateAudioEngine(device, engine) == kIOReturnSuccess;
    release(engine); // The device keeps it.
    return ok ? engine : nullptr;
}

IOReturn add_timer(AudioEngine *engine, TimerAction action, IOTimerEventSource *&out) noexcept {
    if (out) return kIOReturnSuccess;
    auto *loop = kpi_IOAudioEngine_getWorkLoop(engine);
    if (!loop) return kIOReturnNoResources;
    auto *timer = kpi_IOTimerEventSource_create(kTimerOnWorkLoop, reinterpret_cast<OSObject *>(engine), action);
    if (!timer) return kIOReturnNoMemory;
    const IOReturn ret = kpi_IOWorkLoop_addEventSource(loop, reinterpret_cast<IOEventSource *>(timer));
    if (ret == kIOReturnSuccess) out = timer;
    else release(timer);
    return ret;
}

void remove_timer(AudioEngine *engine, IOTimerEventSource *&timer) noexcept {
    if (!timer) return;
    kpi_IOTimerEventSource_cancelTimeout(timer);
    auto *loop = kpi_IOAudioEngine_getWorkLoop(engine);
    (void)kpi_IOWorkLoop_removeEventSource(loop, reinterpret_cast<IOEventSource *>(timer));
    release(timer);
    timer = nullptr;
}

bool add_controls(AudioEngine *engine, ValueAction volume, ValueAction mute) noexcept {
    return add_control(engine, kpi_IOAudioLevelControl_createVolumeControl(
                           volume::kMaxLevel, 0, volume::kMaxLevel, volume::kMinDecibels, 0,
                           kControlAllChannels, kControlAllChannelsName, 0, kControlOutput), volume) &&
           add_control(engine, kpi_IOAudioToggleControl_createMuteControl(
                           false, kControlAllChannels, kControlAllChannelsName, 1, kControlOutput), mute);
}

uint64_t SilentRun::ns() const noexcept {
    uint64_t ns = 0;
    kpi_absolutetime_to_nanoseconds(kpi_mach_absolute_time() - start, &ns);
    return ns;
}

uint32_t SilentRun::tick(AudioEngine *engine, silent_clock::Ring ring) noexcept {
    const uint64_t now = ns();
    while (wraps < ring.wraps(now)) {
        uint64_t timestamp = 0;
        kpi_nanoseconds_to_absolutetime(ring.wrap_time(++wraps), &timestamp);
        timestamp += start;
        kpi_IOAudioEngine_takeTimeStamp(engine, true, &timestamp);
    }
    return ring.ms_to_next_wrap(now);
}

} // namespace pectin::ioaudio
