/* The Raspberry Pi's cameras as macOS cameras.
 *
 * sensor -> CSI-2 receiver (cam_rp1_csi.cpp) -> camera processor (drivers/video/isp.cpp)
 *        -> shared buffers -> com.apple.cmio.videodriverkithostextension -> apps
 *
 * See cam_video_protocol.hpp for what the host expects. Tradeoffs of this way: macOS lists each
 * camera as a virtual one with the model "my model", because the host doesn't pass on what a
 * driver says about that. And the protocol is private, so check it with every new macOS build.
 */

#include "cam_service.hpp"

#include "cam_picture.hpp"
#include "cam_rp1_csi.hpp"
#include "cam_video_protocol.hpp"
#include "hevc_service.hpp"
#include "isp.hpp"
#include "platform.hpp"
#include "rp1.hpp"
#include "service_class.hpp"
#include "uart_log.hpp"
#include "vma2_kpi.hpp"

extern "C" uint32_t kpi_OSMetaClass_getClassSize(const pectin::OSMetaClass *);

namespace pectin::cam::video {
namespace {

constexpr uint32_t kServiceBytes = 0x88u;   /* sizeof(IOService), checked at startup */
constexpr uint32_t kClientBytes = 0x200u;
constexpr uint32_t kMeasureEvery = 4u;      /* pictures, so that the sensor has followed the last change */
constexpr uint64_t kPatienceUs = 100000u;   /* three pictures */
constexpr uint32_t kReferenceWords = 8u;    /* OSAsyncReference64 */
constexpr const char *kHostEntitlement = "com.apple.private.cmio.extension.configuration";

struct Ids { const char *device, *stream; };
constexpr Ids kIds[kNumCamPorts] = {
    {"562E3416-A2C1-40BB-945E-EE025C376693", "A386C565-9AA0-47BB-8E99-56EF96016C3D"},
    {"95526BB9-5034-4704-9A13-6129A335EE16", "B92C1928-6EDF-423E-9DC6-17B58D70FE4C"},
};

struct Memory {
    IOBufferMemoryDescriptor *descriptor;
    uint8_t *cpu;

    bool allocate(size_t bytes) noexcept {
        bytes = (bytes + kHostPageSize - 1u) & ~static_cast<size_t>(kHostPageSize - 1u);
        descriptor = kpi_IOBufferMemoryDescriptor_withOptions(kIOMemoryKernelUserShared | kIODirectionInOut, bytes,
                                                              kHostPageSize);
        if (!descriptor) return false;
        cpu = static_cast<uint8_t *>(kpi_IOBufferMemoryDescriptor_getBytesNoCopy(descriptor));
        if (cpu) mem_zero(cpu, bytes);
        /* Never completed, because the camera processor keeps its access to the pictures. */
        return cpu && kpi_IOGeneralMemoryDescriptor_prepare(reinterpret_cast<IOMemoryDescriptor *>(descriptor),
                                                            kIODirectionInOut) == kIOReturnSuccess;
    }
};

/* Where the host wants to be called. */
struct Callback {
    uint64_t reference[kReferenceWords];
    bool set;

    void clear() noexcept {
        if (set) kpi_IOUserClient_releaseAsyncReference64(reference);
        set = false;
    }
    bool send(uint64_t a, uint64_t b, uint64_t c) noexcept {
        uint64_t args[3] = {a, b, c};
        return set && kpi_IOUserClient_sendAsyncResult64WithOptions(reference, kIOReturnSuccess, args, 3u,
                                                                    1u /* kIOUserNotifyOptionCanDrop */) == kIOReturnSuccess;
    }
};

struct Camera {
    IOLock *lock;               /* everything below, except what only the picture thread uses */
    IOService *node;
    void *client;               /* the host's connection, only one at a time */
    uint32_t port;
    uint16_t lines;
    bool running;
    uint32_t run;               /* counts the starts */
    Callback on_queue, on_properties, on_change, on_picture;
    Memory to_host, from_host, picture[kPictures], control[kPictures];
    Buffers buffers;
    uint32_t sent, dropped, returned;

    const Tuning *tuning;
    Name name;
    hevc::service::Camera *processor;
    uint32_t pictures;          /* from here on only for the picture thread */
    Measurement measured;
    WhiteBalance white;
    Exposure exposure;

    void stop() noexcept {
        if (!running) return;
        running = false;
        (void)stop_capture(port);
        vlog("[pectin:camera] CAM%u: stopped after %u pictures (%u dropped, %u returned)\n", port, sent, dropped, returned);
    }
    void disconnect() noexcept {
        stop();
        on_queue.clear();
        on_properties.clear();
        on_change.clear();
        on_picture.clear();
        client = nullptr;
    }
};

Camera *cameras[kNumCamPorts];
ServiceClass<kServiceBytes> service_class;
ServiceClass<kClientBytes> client_class;

Camera *with_node(const void *node) noexcept {
    for (auto *camera : cameras) if (camera && camera->node == node) return camera;
    return nullptr;
}
/* Returns the camera with its lock held. */
Camera *lock_client(const void *client) noexcept {
    for (auto *camera : cameras) {
        if (!camera) continue;
        kpi_IOLockLock(camera->lock);
        if (camera->client == client) return camera;
        kpi_IOLockUnlock(camera->lock);
    }
    return nullptr;
}

/* Passes each picture of the sensor on, or drops it if the host still holds all buffers. */
void picture_thread(void *argument) noexcept {
    auto &camera = *static_cast<Camera *>(argument);
    const Tuning &tuning = *camera.tuning;
    uint32_t run = 0u;
    RawPicture raw{};
    Colors colors{};
    for (;;) {
        {
            platform::ScopedIoLock guard(camera.lock);
            while (!camera.running) (void)kpi_IOLockSleep(camera.lock, &camera.running, kThreadUnint);
            if (run != camera.run) {
                run = camera.run;
                raw.number = 0u;
                camera.pictures = 0u;
                camera.exposure.reset(camera.lines);
                colors = camera.white.colors(tuning);
            }
        }
        if (!wait_picture(camera.port, raw.number, now_usec() + kPatienceUs, raw)) continue;
        const uint64_t time = kpi_mach_absolute_time();
        uint32_t buffer;
        {
            platform::ScopedIoLock guard(camera.lock);
            if (!camera.running || run != camera.run) continue;
            camera.returned += camera.buffers.reclaim();
            buffer = camera.buffers.free();
            if (buffer == Buffers::kNone) {
                ++camera.dropped;
                continue;
            }
        }
        const bool look_closer = camera.pictures++ % kMeasureEvery == 0u &&
            measure(raw.bytes, raw.stride, raw.width, raw.height, tuning.black, camera.measured);
        if (look_closer) {
            camera.white.update(tuning, camera.measured);
            colors = camera.white.colors(tuning);
        }
        hevc::isp::Look look{0u /* RGGB */, tuning.black, colors.red, colors.green, colors.blue, {}, kGamma.point};
        for (uint32_t i = 0; i < 9u; ++i) look.matrix[i] = colors.matrix[i];
        uint32_t us;
        const bool developed = hevc::service::develop(*camera.processor, raw.buffer, buffer, look, us);
        if (developed) *reinterpret_cast<uint64_t *>(camera.control[buffer].cpu) = time;
        {
            platform::ScopedIoLock guard(camera.lock);
            if (!camera.running || run != camera.run) continue;
            if (developed && camera.buffers.send(buffer, kFormat.bytes())) ++camera.sent;
            else ++camera.dropped;
            /* The host empties its whole queue each time, so a lost call does no harm. */
            if (developed) (void)camera.on_picture.send(kDevice, 0u, kStream);
        }
        if (look_closer && camera.exposure.update(Exposure::brightness(camera.measured.all, colors), tuning.brightness, camera.lines)) {
            (void)set_exposure_lines(camera.port, camera.exposure.lines);
            (void)set_analog_gain_x256(camera.port, camera.exposure.gain_x256);
        }
    }
}

/* The camera processor gets the buffers of the sensor and of the video once, and keeps them. */
bool connect_processor(Camera &camera) noexcept {
    if (camera.processor) return true;
    hevc::service::CameraBuffers buffers;
    static_assert(hevc::service::camera_raws == CamFrameRing::kBuffers && hevc::service::camera_videos == kPictures);
    if (!capture_memory(camera.port, buffers.raw)) return false;
    for (uint32_t i = 0; i < kPictures; ++i) buffers.video[i] = camera.picture[i].descriptor;
    camera.processor = hevc::service::open_camera({kFormat.width, kFormat.height, csi_stride(kFormat.width), kFormat.width * 2u},
                                                  buffers);
    return camera.processor != nullptr;
}

IOReturn start(Camera &camera) noexcept {
    if (camera.running) return kIOReturnSuccess;
    if (!start_capture(camera.port, 1u /* 1280x720 */, false)) return kIOReturnIOError;
    if (!connect_processor(camera)) {
        (void)stop_capture(camera.port);
        klog("[pectin:camera] CAM%u: the camera processor is not available\n", camera.port);
        return kIOReturnNotReady;
    }
    camera.sent = camera.dropped = camera.returned = 0u;
    ++camera.run;
    camera.running = true;
    kpi_IOLockWakeup(camera.lock, &camera.running, true);
    return kIOReturnSuccess;
}

IOReturn connect_callback(Callback &callback, const IOExternalMethodArguments &args) noexcept {
    if (!args.asyncReference || args.asyncReferenceCount != kReferenceWords) return kIOReturnBadArgument;
    callback.clear();
    for (uint32_t i = 0; i < kReferenceWords; ++i) callback.reference[i] = args.asyncReference[i];
    callback.set = true;
    return kIOReturnSuccess;
}

IOReturn property(Camera &camera, uint32_t call, IOExternalMethodArguments &args) noexcept {
    const Address at{static_cast<uint32_t>(args.scalarInput[0]), static_cast<uint32_t>(args.scalarInput[1]),
                     static_cast<uint32_t>(args.scalarInput[2]), static_cast<uint32_t>(args.scalarInput[3])};
    Value value;
    const bool known = read_property({camera.name.text, kIds[camera.port].device, kIds[camera.port].stream}, at, value);
    if (call == kHasProperty) args.scalarOutput[0] = known;
    else if (call == kIsSettable) args.scalarOutput[0] = 0u;
    else {
        if (!known) return kIOReturnUnsupported;
        args.scalarOutput[0] = value.count;
        if (call == kGetProperty) {
            if (value.count && (!args.structureOutput || args.structureOutputSize < value.count)) return kIOReturnNoResources;
            mem_copy(args.structureOutput, value.bytes, value.count);
            args.structureOutputSize = value.count;
        }
    }
    return kIOReturnSuccess;
}

struct Shape { uint8_t inputs, outputs; };
/* How many numbers each call takes and returns. */
bool shape_of(uint32_t call, Shape &shape) noexcept {
    switch (call) {
        case kOpen: case kOnBufferQueue: case kOnProperties: case kOnChangeRequest: case kOnPicture: shape = {0, 0}; break;
        case kInputQueue: case kOutputQueue: case kBufferCount: shape = {2, 1}; break;
        case kPictureMemory: case kControlMemory: shape = {3, 1}; break;
        case kStart: case kStop: case kBuffersReturned: shape = {2, 0}; break;
        case kHasProperty: case kIsSettable: case kPropertySize: case kGetProperty: shape = {4, 1}; break;
        default: return false;
    }
    return true;
}

IOReturn dispatch(Camera &camera, uint32_t call, IOExternalMethodArguments &args) noexcept {
    Shape shape;
    if (!shape_of(call, shape)) return kIOReturnUnsupported;
    if (args.scalarInputCount != shape.inputs || args.scalarOutputCount != shape.outputs) return kIOReturnBadArgument;
    const uint64_t *in = args.scalarInput;
    if (call >= kInputQueue && call <= kStop && in[0] != kDevice) return kIOReturnBadArgument;
    if (call >= kInputQueue && call <= kControlMemory && in[1] != kStream) return kIOReturnBadArgument;
    switch (call) {
        case kOpen: return kIOReturnSuccess;
        case kOnBufferQueue: return connect_callback(camera.on_queue, args);
        case kOnProperties: return connect_callback(camera.on_properties, args);
        case kOnChangeRequest: return connect_callback(camera.on_change, args);
        case kOnPicture: return connect_callback(camera.on_picture, args);
        case kInputQueue: args.scalarOutput[0] = kInputQueueMemory; return kIOReturnSuccess;
        case kOutputQueue: args.scalarOutput[0] = kOutputQueueMemory; return kIOReturnSuccess;
        case kBufferCount: args.scalarOutput[0] = kPictures; return kIOReturnSuccess;
        case kPictureMemory:
        case kControlMemory:
            if (in[2] >= kPictures) return kIOReturnBadArgument;
            args.scalarOutput[0] = (call == kPictureMemory ? kFirstPictureMemory : kFirstControlMemory) + in[2];
            return kIOReturnSuccess;
        case kStart: return start(camera);
        case kStop: camera.stop(); return kIOReturnSuccess;
        case kBuffersReturned: camera.returned += camera.buffers.reclaim(); return kIOReturnSuccess;
        default: return property(camera, call, args);
    }
}

IOReturn client_call(void *self, uint32_t call, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
                     void *) noexcept {
    if (!args) return kIOReturnBadArgument;
    auto *camera = lock_client(self);
    if (!camera) return kIOReturnNotOpen;
    const IOReturn result = dispatch(*camera, call, *args);
    kpi_IOLockUnlock(camera->lock);
    return result;
}

IOReturn client_memory(void *self, uint32_t type, IOOptionBits *, IOMemoryDescriptor **memory) noexcept {
    if (!memory) return kIOReturnBadArgument;
    auto *camera = lock_client(self);
    if (!camera) return kIOReturnNotOpen;
    const Memory *found = nullptr;
    if (type == kInputQueueMemory) found = &camera->from_host;
    else if (type == kOutputQueueMemory) found = &camera->to_host;
    else if (type - kFirstPictureMemory < kPictures) found = &camera->picture[type - kFirstPictureMemory];
    else if (type - kFirstControlMemory < kPictures) found = &camera->control[type - kFirstControlMemory];
    if (found) {
        *memory = reinterpret_cast<IOMemoryDescriptor *>(found->descriptor);
        kpi_OSObject_retain(reinterpret_cast<const OSObject *>(found->descriptor));
    }
    kpi_IOLockUnlock(camera->lock);
    return found ? kIOReturnSuccess : kIOReturnNotFound;
}

void disconnect(void *client) noexcept {
    if (auto *camera = lock_client(client)) {
        camera->disconnect();
        kpi_IOLockUnlock(camera->lock);
    }
}
/* Also called when the host's process ends. */
IOReturn client_close(void *self) noexcept {
    disconnect(self);
    kpi_IOService_terminate(static_cast<IOService *>(self), 0u);
    return kIOReturnSuccess;
}
void client_destroy(void *self) noexcept {
    disconnect(self);
    reinterpret_cast<void (*)(void *)>(kpi_vtable_IOUserClient[2 + kpi::kSlotDtorD1])(self);
    kpi_IOFreeData(self, kClientBytes);
}

/* Programs get the camera from Apple's host, which asks for the user's permission. A direct
 * connection would go around that, so only the host may have one. */
bool is_host(task_t task) noexcept {
    auto *held = kpi_IOUserClient_copyClientEntitlement(task, kHostEntitlement);
    const bool allowed = held && held == kpi_OSBoolean_withBoolean(true);
    if (held) kpi_OSObject_release(held);
    return allowed;
}

IOReturn open(void *self, task_t task, void *security, uint32_t type, OSDictionary *properties,
              IOUserClient **reply) noexcept {
    auto *camera = with_node(self);
    if (!camera || type != kConnection) return kIOReturnUnsupported;
    if (!is_host(task)) return kIOReturnNotPrivileged;
    return client_class.open(camera->node, reply, [&](IOService *client) noexcept {
        if (!kpi_IOUserClient_initWithTask4(client, task, security, type, properties)) return false;
        platform::ScopedIoLock guard(camera->lock);
        if (camera->client) return false;
        camera->client = client;
        camera->buffers.reset();
        return true;
    });
}
IOReturn open_basic(void *self, task_t task, void *security, uint32_t type, IOUserClient **reply) noexcept {
    return open(self, task, security, type, nullptr, reply);
}

const OSMetaClass *service_meta(void *) noexcept { return service_class.type.as_meta(); }
const OSMetaClass *client_meta(void *) noexcept { return client_class.type.as_meta(); }
OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }

bool prepare_classes() noexcept {
    if (kpi_OSMetaClass_getClassSize(&kpi_gMetaClass_IOService) != kServiceBytes ||
        kpi_OSMetaClass_getClassSize(&kpi_gMetaClass_IOUserClient) > kClientBytes) return false;
    void *module = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!module) return false;
    const bool ready = service_class.type.init("PectinCamera", &kpi_gMetaClass_IOService, kServiceBytes, no_factory) &&
                       client_class.type.init("PectinCameraClient", &kpi_gMetaClass_IOUserClient, kClientBytes, no_factory);
    if (kpi_OSMetaClass_postModLoad(module) || !ready) return false;
    return service_class.prepare(kpi_vtable_IOService, kpi::kVtableSlotsIOService, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotGetMetaClass, service_meta);
        set_vslot(methods, kpi::kSlotNewUserClient5, open);
        set_vslot(methods, kpi::kSlotNewUserClient4, open_basic);
    }) && client_class.prepare(kpi_vtable_IOUserClient, kpi::kVtableSlotsIOUserClient, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotDtorD0, client_destroy);
        set_vslot(methods, kpi::kSlotGetMetaClass, client_meta);
        set_vslot(methods, kpi::kSlotUCClientClose, client_close);
        set_vslot(methods, kpi::kSlotUCExternalMethod, client_call);
        set_vslot(methods, kpi::kSlotUCClientMemoryForType, client_memory);
    });
}

/* The host looks for this property and nothing else. The names in it are those of Apple's
 * framework, whatever our own classes are called. */
bool describe(IOService *node) noexcept {
    static constexpr const char *kNames[2][2] = {{"IOClass", "IOUserUserClient"}, {"IOUserClass", "IOUserVideoDriverUserClient"}};
    auto *match = kpi_OSDictionary_withCapacity(2u);
    if (!match) return false;
    bool complete = true;
    for (const auto &name : kNames) {
        auto *text = kpi_OSString_withCString(name[1]);
        complete = complete && text && kpi_OSDictionary_setObject(match, name[0], text);
        if (text) kpi_OSObject_release(text);
    }
    complete = complete && kpi_IORegistryEntry_setPropObj(node, "IOUserVideoDriverUserClientProperties",
                                                          reinterpret_cast<OSObject *>(match));
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(match));
    return complete;
}

/* What a failed start has allocated stays until the next restart. It happens only once. */
bool publish_camera(uint32_t port, uint16_t lines, const Tuning *tuning) noexcept {
    if (!tuning) return false;
    auto *camera = static_cast<Camera *>(kpi_IOMallocData(sizeof(Camera)));
    if (!camera) return false;
    mem_zero(camera, sizeof(Camera));
    camera->port = port;
    camera->lines = lines;
    camera->tuning = tuning;
    camera->name.set(tuning->sensor, port);
    camera->lock = kpi_IOLockAlloc();
    if (!camera->lock) return false;
    if (!camera->to_host.allocate(sizeof(Queue)) || !camera->from_host.allocate(sizeof(Queue))) return false;
    for (uint32_t i = 0; i < kPictures; ++i)
        if (!camera->picture[i].allocate(kFormat.bytes()) || !camera->control[i].allocate(kControlBytes)) return false;
    camera->buffers.to_host = reinterpret_cast<Queue *>(camera->to_host.cpu);
    camera->buffers.from_host = reinterpret_cast<Queue *>(camera->from_host.cpu);
    camera->buffers.reset();

    auto *parent = rp1::provider();
    auto *node = parent ? service_class.create(kpi_IOService_ctor) : nullptr;
    if (!node || !kpi_IOService_init(node, nullptr) || !describe(node)) return false;
    camera->node = node;
    kpi_IORegistryEntry_setName(node, "camera", nullptr);
    kpi_IORegistryEntry_setPropStr(node, "IOClass", "PectinCamera");
    kpi_IORegistryEntry_setPropU64(node, "CameraPort", port, 32u);
    if (!kpi_IOCreateThread(picture_thread, camera)) return false;
    cameras[port] = camera;
    if (!kpi_IOService_attach(node, parent) || !kpi_IOService_start(node, parent)) return false;
    kpi_IOService_registerService(node, 0u);
    vlog("[pectin:camera] %s is ready\n", camera->name.text);
    return true;
}

}  // namespace

void publish() noexcept {
    bool prepared = false;
    for (uint32_t port = 0; port < kNumCamPorts; ++port) {
        CamPortStatus status;
        if (!get_port_info(port, status) || !status.present || !status.video_ready) continue;
        if (!prepared && !(prepared = prepare_classes())) {
            klog("[pectin:camera] cannot register the camera classes\n");
            return;
        }
        if (!publish_camera(port, status.video_lines, tuning_of(status.sensor_id))) klog("[pectin:camera] CAM%u: cannot publish the camera\n", port);
    }
}

}  // namespace pectin::cam::video
