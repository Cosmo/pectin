// Freestanding ARM64 target. Clang 18 may emit memmove for overlapping matrices.
// Linked only if a driver object needs the symbol and none defines it.
#include <stddef.h>
#include <stdint.h>

extern "C" __attribute__((visibility("hidden")))
void *memmove(void *dest, const void *src, size_t count) noexcept {
    auto *out = static_cast<unsigned char *>(dest);
    const auto *in = static_cast<const unsigned char *>(src);
    if (out == in || !count) return dest;
    if (reinterpret_cast<uintptr_t>(out) < reinterpret_cast<uintptr_t>(in)) {
        for (size_t i = 0; i < count; ++i) out[i] = in[i];
    } else {
        while (count) {
            --count;
            out[count] = in[count];
        }
    }
    return dest;
}
