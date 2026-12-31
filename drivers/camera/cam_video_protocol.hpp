#pragma once
/* What macOS's own camera service and a camera driver say to each other.
 *
 * com.apple.cmio.videodriverkithostextension connects to every driver built with VideoDriverKit
 * and offers its cameras to all apps. Apple's framework answers these calls inside a DriverKit
 * process. Pectin answers them in the kernel, so the camera needs neither an extension nor a USB
 * imitation. Names, codes and structures come from the DriverKit 27.0 SDK (VideoDriverKitTypes.h,
 * IOUserVideoBuffer.iig). The order of the calls and the control memory are not documented and
 * were read from macOS 27.2.1 (26B131).
 *
 * Has no kernel dependencies, for the host tests.
 */

#include <stddef.h>
#include <stdint.h>

namespace pectin::cam::video {

constexpr uint32_t code(const char (&text)[5]) noexcept {
    return static_cast<uint32_t>(static_cast<uint8_t>(text[0])) << 24 | static_cast<uint32_t>(static_cast<uint8_t>(text[1])) << 16 |
           static_cast<uint32_t>(static_cast<uint8_t>(text[2])) << 8 | static_cast<uint8_t>(text[3]);
}

inline constexpr uint32_t kConnection = code("CVid"); /* kIOUserVideoDriverUserClientType */

enum Call : uint32_t {
    kOpen = 0,
    kOnBufferQueue = 2,     /* 2, 3, 4 and 26 leave an address for callbacks */
    kOnProperties = 3,
    kOnChangeRequest = 4,
    kInputQueue = 9,        /* returned buffers, host to driver */
    kOutputQueue = 10,      /* pictures, driver to host */
    kBufferCount = 11,
    kPictureMemory = 12,
    kControlMemory = 13,
    kStart = 14,
    kStop = 15,
    kHasProperty = 16,
    kIsSettable = 17,
    kPropertySize = 18,
    kGetProperty = 19,
    kBuffersReturned = 25,
    kOnPicture = 26,
};

/* A camera has a driver, one device and one stream. The driver is always object 1. */
inline constexpr uint32_t kDriver = 1u, kDevice = 2u, kStream = 3u;

inline constexpr uint32_t kPictures = 4u;           /* buffers in turn */
inline constexpr uint32_t kControlBytes = 256u;     /* the first 8 hold the time of the picture */

/* Types for IOConnectMapMemory64. */
inline constexpr uint32_t kInputQueueMemory = 0x10u, kOutputQueueMemory = 0x11u;
inline constexpr uint32_t kFirstPictureMemory = 0x20u, kFirstControlMemory = 0x30u;

/* IOUserVideoStreamBasicDescription */
struct Format {
    uint64_t frame_rate;    /* the bits of a double, because the kernel has no FP registers */
    uint64_t frame_time;
    uint32_t time_scale;
    uint32_t codec;
    uint32_t flags;
    uint32_t width, height;
    uint32_t reserved[2];
    uint32_t padding;
    constexpr uint32_t bytes() const noexcept { return width * height * 2u; }
};
static_assert(sizeof(Format) == 48u && offsetof(Format, codec) == 0x14u && offsetof(Format, height) == 0x20u);

/* The host rounds the time of a picture to the time scale, so 1/30 would be too coarse. */
inline constexpr uint64_t kThirtyPerSecond = 0x403e000000000000ull;
/* The only format. macOS scales it for apps that want another size. */
inline constexpr Format kFormat = {kThirtyPerSecond, 1000u, 30000u, code("2vuy"), 0u, 1280u, 720u, {0u, 0u}, 0u};

inline void copy_bytes(void *to, const void *from, size_t bytes) noexcept {
    for (size_t i = 0; i < bytes; ++i) static_cast<uint8_t *>(to)[i] = static_cast<const uint8_t *>(from)[i];
}

/* The host makes NSUUIDs of the two IDs, so they have to be UUIDs. */
struct Identity { const char *name, *device, *stream; };

/* A sensor says which chip it is, but not which module it is on. The port tells two of them apart. */
struct Name {
    char text[40];

    void set(const char *sensor, uint32_t port) noexcept {
        uint32_t at = 0u;
        const auto add = [&](const char *part) noexcept {
            while (*part && at + 1u < sizeof text) text[at++] = *part++;
            text[at] = 0;
        };
        const char digit[] = {static_cast<char>('0' + port), 0};
        add("Raspberry Pi Camera (");
        add(sensor);
        add(", CAM");
        add(digit);
        add(")");
    }
};
static_assert(8u + sizeof(Name::text) <= sizeof(Format)); /* fits into a Value */

struct Address { uint32_t object, selector, scope, element; };

/* A property's value as the host expects it. */
struct Value {
    uint8_t bytes[sizeof(Format)];
    uint32_t count;

    void add(const void *data, uint32_t size) noexcept {
        copy_bytes(bytes + count, data, size);
        count += size;
    }
    void add(uint32_t number) noexcept { add(&number, sizeof number); }
    /* A string in the binary form of OSSerialize: signature, last object | type | length, text. */
    void add(const char *text) noexcept {
        uint32_t length = 0u;
        while (text[length]) ++length;
        add(0x000000d3u);
        add(0x89000000u | length);
        add(text, length);
        while (count & 3u) bytes[count++] = 0u;
    }
};

/* False for everything that a camera doesn't have. Lists can be empty. */
inline bool read_property(const Identity &camera, const Address &at, Value &value) noexcept {
    value.count = 0u;
    if (at.element != 0u) return false;
    const bool global = at.scope == code("glob");
    switch (at.object) {
        case kDriver:
            if (!global || at.selector != code("dev#")) return false;
            value.add(kDevice);
            return true;
        case kDevice:
            if (at.selector == code("stm#")) {
                if (at.scope == code("inpt")) value.add(kStream);
                else if (at.scope != code("outp")) return false;
                return true;
            }
            if (!global) return false;
            if (at.selector == code("uid ")) value.add(camera.device);
            else if (at.selector == code("lnam")) value.add(camera.name);
            else if (at.selector != code("ctrl")) return false;
            return true;
        case kStream:
            if (!global) return false;
            if (at.selector == code("suid")) value.add(camera.stream);
            else if (at.selector == code("lnam")) value.add(camera.name);
            else if (at.selector == code("pft ") || at.selector == code("pfta")) value.add(&kFormat, sizeof kFormat);
            else return false;
            return true;
        default: return false;
    }
}

struct QueueEntry { uint32_t buffer, data_offset, data_bytes, control_offset, control_bytes, reserved[3]; };
/* Empty if head equals tail. The reader moves the head, the writer the tail. */
struct Queue {
    static constexpr uint32_t kEntries = kPictures + 1u;
    uint32_t entries, head, tail, reserved;
    QueueEntry entry[kEntries];

    void clear() noexcept {
        entries = kEntries;
        head = tail = 0u;
    }
};
static_assert(offsetof(Queue, entry) == 16u && sizeof(QueueEntry) == 32u);

/* Knows who has which buffer. Both queues are shared with the host, so nothing read from them is
 * trusted, and our own positions are kept here. */
struct Buffers {
    static constexpr uint32_t kNone = kPictures;

    Queue *to_host, *from_host;
    uint32_t tail, head, out; /* out has one bit for each buffer that the host holds */

    void reset() noexcept {
        tail = head = out = 0u;
        to_host->clear();
        from_host->clear();
    }
    /* Takes back what the host has finished with. Returns the number of buffers. */
    uint32_t reclaim() noexcept {
        const uint32_t end = __atomic_load_n(&from_host->tail, __ATOMIC_ACQUIRE);
        if (end >= Queue::kEntries) return 0u;
        uint32_t returned = 0u;
        while (head != end) {
            const uint32_t buffer = __atomic_load_n(&from_host->entry[head].buffer, __ATOMIC_RELAXED);
            if (buffer < kPictures && (out & 1u << buffer)) {
                out &= ~(1u << buffer);
                ++returned;
            }
            head = (head + 1u) % Queue::kEntries;
        }
        __atomic_store_n(&from_host->head, head, __ATOMIC_RELEASE);
        return returned;
    }
    uint32_t free() const noexcept {
        for (uint32_t i = 0; i < kPictures; ++i)
            if (!(out & 1u << i)) return i;
        return kNone;
    }
    /* False if the host hasn't read its queue. The buffer then stays ours. */
    bool send(uint32_t buffer, uint32_t bytes) noexcept {
        const uint32_t next = (tail + 1u) % Queue::kEntries;
        if (next == __atomic_load_n(&to_host->head, __ATOMIC_ACQUIRE)) return false;
        QueueEntry &entry = to_host->entry[tail];
        entry.buffer = buffer;
        entry.data_offset = 0u;
        entry.data_bytes = bytes;
        entry.control_offset = 0u;
        entry.control_bytes = kControlBytes;
        out |= 1u << buffer;
        tail = next;
        __atomic_store_n(&to_host->tail, tail, __ATOMIC_RELEASE);
        return true;
    }
};

}  // namespace pectin::cam::video
