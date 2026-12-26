// SPDX-License-Identifier: MIT
#include <assert.h>
#include <initializer_list>
#include <math.h>
#include <string.h>
#include "cursor.hpp"
#include "hdr.hpp"

using namespace pectin::display;

namespace {

double pq(double nits) {
    const double y = pow(nits / 10000, 0.1593017578125);
    return 255 * pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
double light(unsigned code) {
    const double v = code / 255.0;
    return v > 0.04045 ? pow((v + 0.055) / 1.055, 2.4) : v / 12.92;
}
bool near(double a, double b, double by) { return fabs(a - b) <= by; }

} // namespace

int main() {
    // A 1440p HDR monitor: HDMI block with 30 and 36 bits, HDR metadata, BT.2020.
    uint8_t cta[128] = {2, 3, 0, 0x70, 0x67, 0x03, 0x0c, 0x00, 0x10, 0x00, 0x38, 0x44,
                        0xe3, 0x05, 0xc0, 0x00, 0xe6, 0x06, 0x05, 0x01, 0x62, 0x62, 0x00};
    cta[2] = 23;
    hdr::Sink sink{};
    sink.read(cta);
    assert(sink.ready() && sink.peak == 0x62 && sink.average == 0x62 && sink.darkest == 0);
    for (unsigned end = 0; end < 23; ++end) {   // blocks cut off by the end of the list do not count
        cta[2] = static_cast<uint8_t>(end);
        hdr::Sink cut{};
        cut.read(cta);
        assert(!cut.ready());
    }
    cta[2] = 23;
    for (unsigned at : {10u, 14u, 18u, 19u}) {   // ten bits, BT.2020, PQ and the metadata are all needed
        const uint8_t kept = cta[at];
        cta[at] = 0;
        hdr::Sink less{};
        less.read(cta);
        assert(!less.ready());
        cta[at] = kept;
    }

    for (unsigned code = 0; code < 256; ++code)
        assert(near(hdr::nits(static_cast<uint8_t>(code)), 50 * pow(2, code / 32.0), 1 + 50 * pow(2, code / 32.0) / 300));

    const auto image = hdr::infoframe(0x62);
    uint8_t bytes[36]{};
    for (unsigned i = 0; i < 9; ++i)
        for (unsigned b = 0; b < (i & 1u ? 4u : 3u); ++b)
            bytes[i / 2 * 7 + (i & 1u) * 3 + b] = static_cast<uint8_t>(image.words[i] >> 8 * b);
    unsigned sum = 0;
    for (uint8_t byte : bytes) sum += byte;
    assert(!(sum & 255u) && bytes[0] == 0x87 && bytes[1] == 1 && bytes[2] == 26 && bytes[4] == 2 && bytes[5] == 0);
    assert(bytes[22] + 256 * bytes[23] == int(hdr::nits(0x62)));

    // The pointer: gray keeps its brightness, transparent stays transparent, opaque stays opaque.
    for (uint32_t white : {80u, 200u, 417u, 1000u}) {
        for (unsigned code = 0; code < 256; ++code) {
            const uint32_t out = hdr::pointer(0xff000000u | code * 0x10101u, white);
            assert(out >> 24 == 255);
            for (unsigned shift : {0u, 8u, 16u}) assert(near(out >> shift & 255, pq(light(code) * white), 1.5));
        }
        assert(hdr::pointer(0x00ffffff, white) >> 24 == 0);
        const double shadow = pq(light(255 - 77) * white) / pq(white);   // black at 30 percent on white
        assert(near(1 - (hdr::pointer(77u << 24, white) >> 24) / 255.0, shadow, 0.012));
    }
    // sRGB red lies inside BT.2020.
    const uint32_t red = hdr::pointer(0xffff0000, 200);
    assert(near(red >> 16 & 255, pq(0.6274 * 200), 1.5) && near(red >> 8 & 255, pq(0.0691 * 200), 1.5) &&
           near(red & 255, pq(0.0164 * 200), 1.5));

    uint32_t pixel = 0xffffffff, shown = 0;
    cursor::Snapshot one{&pixel, {0, 0, 1, 1}, 1, 1};
    one.upload(&shown, 0);
    assert(shown == 0xffffffff);
    one.upload(&shown, 200);
    assert(shown == hdr::pointer(pixel, 200) && shown != 0xffffffff);
}
