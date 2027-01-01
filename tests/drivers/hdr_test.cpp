// SPDX-License-Identifier: MIT
#include <assert.h>
#include <initializer_list>
#include <math.h>
#include <string.h>
#include "cursor.hpp"
#include "hdr.hpp"
#include "hdr_offer.hpp"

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
double encode(double v) { return 255 * (v > 0.0031308 ? 1.055 * pow(v, 1 / 2.4) - 0.055 : 12.92 * v); }
bool near(double a, double b, double by) { return fabs(a - b) <= by; }
double clamp(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// What macOS 26 sends for Night Shift at 2700 K.
constexpr double warm[3][3] = {{0.6756, 0.2876, 0.0368}, {-0.0138, 0.4278, 0.0033}, {-0.0178, -0.0574, 0.1696}};

void tint_request() {
    using namespace tint;
    Matrix out = Matrix::identity();
    int64_t sent[9]{};
    assert(read(9, sent, sizeof(sent), out) == Request::zero && out == Matrix::identity());
    for (unsigned i = 0; i < 9; ++i) sent[i] = static_cast<int64_t>(warm[i / 3][i % 3] * 4294967296.0);
    for (uint32_t bytes : {0u, 36u, 71u, 73u, 144u}) assert(read(9, sent, bytes, out) == Request::bad);
    assert(read(8, sent, sizeof(sent), out) == Request::bad && read(9, nullptr, sizeof(sent), out) == Request::bad);
    assert(out == Matrix::identity());
    assert(read(9, sent, sizeof(sent), out) == Request::set && !memcmp(out.m, sent, sizeof(sent)) && out.m[3] < 0);
    for (int64_t far : {INT64_MAX, INT64_MIN, Matrix::largest + 1, -Matrix::largest - 1}) {
        int64_t bad[9]{far};
        assert(read(9, bad, sizeof(bad), out) == Request::bad && !memcmp(out.m, sent, sizeof(sent)));
    }
    const Matrix one = Matrix::identity();
    assert(read(9, one.m, sizeof(one.m), out) == Request::set && out == one && !Light(out).on);
}

struct Part { unsigned at; uint8_t bit; };

// RGB wherever ten bits fit through the cable, then 4:2:2, then no HDR.
void offers(const hdr::Sink &sink) {
    using namespace pectin;
    mbox::EdidMode mode{};
    mode.is_hdmi = mode.scdc_supported = true;
    mode.max_tmds_mhz = 600;
    mode.hdr = sink;
    const auto check = [&](uint32_t hz, bool shown, bool ycc422, uint32_t link) {
        mbox::EdidTiming t{};
        t.pclk_hz = hz;
        assert(hdr::offer(mode, t) == shown && t.ycc422 == ycc422 && t.link_hz() == link);
        assert(t.hdr_peak == (shown ? sink.peak : 0));
    };
    check(148'500'000, true, false, 185'625'000);
    check(480'000'000, true, false, 600'000'000);
    check(594'000'000, true, true, 594'000'000);
    mode.max_tmds_mhz = 300;
    check(297'000'000, true, true, 297'000'000);
    check(594'000'000, false, false, 594'000'000);
    mode.max_tmds_mhz = 600;
    mode.hdr.ycc422 = false;
    check(148'500'000, true, false, 185'625'000);
    check(594'000'000, false, false, 594'000'000);
    mode.hdr = sink;
    mode.hdr.pq = false;
    check(594'000'000, false, false, 594'000'000);
}

tint::Matrix fixed(const double (&from)[3][3]) {
    tint::Matrix m;
    for (unsigned i = 0; i < 9; ++i) m.m[i] = static_cast<int64_t>(from[i / 3][i % 3] * 4294967296.0);
    return m;
}

// Color Filters: what macOS sends for them, alone and together with Night Shift.
void color_filter() {
    using namespace tint;
    constexpr double gray[3][3] = {{0.3, 0.59, 0.11}, {0.3, 0.59, 0.11}, {0.3, 0.59, 0.11}};
    const Matrix one = Matrix::identity(), grayscale = fixed(gray), night = fixed(warm);
    Filter sent{};
    memcpy(sent.m, grayscale.m, sizeof(sent.m));
    sent.where = 2;
    uint8_t wire[0x88];
    memcpy(wire, &sent, sizeof(wire));
    int64_t first;
    memcpy(&first, wire + 0x20, sizeof(first));
    assert(first == grayscale.m[0] && wire[0x80] == 2);
    Matrix out = one;
    assert(read_filter(wire, sizeof(wire), out) == Request::set && out == grayscale);
    const auto refused = [&](auto change) {
        Filter bad = sent;
        change(bad);
        assert(read_filter(&bad, sizeof(bad), out) == Request::bad && out == grayscale);
    };
    assert(read_filter(nullptr, sizeof(sent), out) == Request::bad && read_filter(&sent, 0x87, out) == Request::bad);
    refused([](Filter &f) { f.where = 9; });
    refused([](Filter &f) { f.option = 1; });
    refused([](Filter &f) { f.before[2] = 1; });
    refused([](Filter &f) { f.behind[0] = 1; });
    refused([](Filter &f) { f.m[4] = Matrix::largest + 1; });
    Filter off{};
    off.none = 1;
    off.where = 2;
    assert(read_filter(&off, sizeof(off), out) == Request::set && out == one);

    // The identity changes no bit on either side.
    assert(one.after(one) == one && night.after(one) == night && one.after(grayscale) == grayscale);
    // The filter comes first: white is as warm as without it, and every color becomes a shade of that white.
    const Matrix both = night.after(grayscale);
    for (unsigned i = 0; i < 9; ++i) {
        const double white = warm[i / 3][0] + warm[i / 3][1] + warm[i / 3][2];
        assert(near(both.m[i] / 4294967296.0, white * gray[0][i % 3], 1e-8));
    }
    // The largest entries that are let through.
    Matrix far;
    for (auto &v : far.m) v = -Matrix::largest;
    for (int64_t v : far.after(far).m) assert(v == 768 * Matrix::one);
    assert(Light(far.after(far)).m[0] == 768 * 65536);
}

void tinted_pointer() {
    const tint::Matrix m = fixed(warm);
    const tint::Light tint(m);
    uint32_t white[3] = {65535, 65535, 65535};
    tint.apply(white);
    const double expected[3] = {1, 0.4173, 0.0944};
    for (unsigned i = 0; i < 3; ++i) assert(near(white[i] / 65535.0, expected[i], 0.0002));

    for (unsigned r = 0; r < 256; r += 15) for (unsigned g = 0; g < 256; g += 15) for (unsigned b = 0; b < 256; b += 15) {
        const uint32_t pixel = 0x80000000u | r << 16 | g << 8 | b;
        assert(hdr::sdr_pointer(pixel, {}) == pixel && hdr::pointer(pixel, 200, {}) == hdr::pointer(pixel, 200));
        const uint32_t out = hdr::sdr_pointer(pixel, tint);
        assert(out >> 24 == 0x80);
        const double in[3] = {light(r), light(g), light(b)};
        for (unsigned i = 0; i < 3; ++i) {
            const double want = clamp(warm[i][0] * in[0] + warm[i][1] * in[1] + warm[i][2] * in[2]);
            assert(near(out >> (16 - 8 * i) & 255, encode(want), 0.8));
        }
    }
    // An HDR display has the matrix in its own primaries. White is the same in both.
    const uint32_t out = hdr::pointer(0xffffffff, 200, tint);
    for (unsigned i = 0; i < 3; ++i) assert(near(out >> (16 - 8 * i) & 255, pq(expected[i] * 200), 1.5));
}

// The table that the IOMobileFramebuffer of macOS 27.2.1 makes for a contrast, from one that changes nothing.
double contrast_table(double level, unsigned at) {
    const int low = int(256 * level / 2), high = int(256 * (1 - level / 2));
    if (int(at) < low) return 0;
    return int(at) < high ? floor((at - low) * 256.0 / (high - low)) / 256 : 1;
}

void contrast() {
    using namespace tint;
    uint32_t level = 7;
    const auto sent = [&](float v) { return read_contrast(&v, sizeof(v), level); };
    for (float bad : {-0.5f, 1.0001f, float(INFINITY), float(NAN), -float(NAN)}) assert(!sent(bad) && level == 7);
    float half = 0.5f;
    assert(!read_contrast(&half, 3, level) && !read_contrast(&half, 8, level) && !read_contrast(nullptr, 4, level));
    for (int i = 0; i <= 1000; ++i) assert(sent(i / 1000.0f) && level == uint32_t(i / 1000.0f * 65536));
    assert(sent(-0.0f) && !level && sent(1e-30f) && !level && sent(1e-42f) && !level && sent(1.0f) && level == Colors::full);

    for (int step = 0; step <= 20; ++step) {
        const double c = step / 20.0;
        const Light plain(Colors(Matrix::identity(), uint32_t(c * 65536))), inverse(Colors(Matrix::identity(), uint32_t(c * 65536), true));
        assert(plain.on == (step != 0) && inverse.on);
        for (unsigned code = 0; code < 256; ++code) {
            const double want = 255 * clamp(0.5 + (code / 255.0 - 0.5) / fmax(1 - c, 1 / 256.0));
            assert(near(plain.tone(code), want, 0.51) && inverse.tone(code) == plain.tone(255 - code));
            // At the highest levels one step of the table is most of the way from black to white.
            if (c <= 0.9) assert(near(plain.tone(code) / 255.0, contrast_table(c, code), 2.0 / 256 / (1 - c)));
        }
    }
    const Light invert(Colors(Matrix::identity(), 0, true));
    assert(hdr::sdr_pointer(0x80ff0040, invert) == 0x8000ffbf && hdr::pointer(0xff000000, 200, invert) == hdr::pointer(0xffffffff, 200));
    // Black is as warm as white after the inversion, which comes first.
    const Light warm_inverse(Colors(fixed(warm), 0, true));
    assert(hdr::sdr_pointer(0xff000000, warm_inverse) == hdr::sdr_pointer(0xffffffff, Light(fixed(warm))));
    for (uint32_t code = 0; code < 256; ++code)   // no other rounding than that of the contrast itself
        assert((hdr::sdr_pointer(0xff000000 | code, Light(Colors(Matrix::identity(), 20000))) & 255) ==
               Light(Colors(Matrix::identity(), 20000)).tone(code));
}

} // namespace

int main() {
    tint_request();
    color_filter();
    tinted_pointer();
    contrast();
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

    // 4:2:2 needs the format and BT.2020 for it. Without either, HDR stays RGB only.
    assert(sink.ycc422);
    for (auto [at, bit] : {Part{3, 0x10}, Part{14, 0x40}}) {
        cta[at] ^= bit;
        hdr::Sink rgb{};
        rgb.read(cta);
        assert(rgb.ready() && !rgb.ycc422);
        cta[at] ^= bit;
    }
    offers(sink);

    // The matrix for it: grays carry no color, and black to white is 64 to 940 of 1023.
    constexpr auto &matrix = hdr::ycc_matrix;
    const auto cell = [&](unsigned row, unsigned at) {
        return static_cast<int16_t>(matrix.words[row * 2 + at / 2] >> (at % 2 * 16));
    };
    const double gray[3] = {876.0 / 1023, 0, 0}, first[3] = {64.0 / 1024, 0.5, 0.5};
    for (unsigned row = 0; row < 3; ++row) {
        assert(near((cell(row, 0) + cell(row, 1) + cell(row, 2)) / 8192.0, gray[row], 1.0 / 8192));
        assert(cell(row, 3) / 16384.0 == first[row]);
    }
    assert(near(cell(1, 2) / 8192.0, 448.0 / 1023, 1e-4) && near(cell(2, 0) / 8192.0, 448.0 / 1023, 1e-4));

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
    tint::Matrix half = tint::Matrix::identity();
    half.m[8] /= 2;
    one.upload(&shown, 0, tint::Light(half));
    assert(shown == 0xffffffbc);
}
