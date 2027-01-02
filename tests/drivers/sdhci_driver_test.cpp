// Writes through the real microSD driver to a model controller and card. The card fails at full speed,
// so the driver sets it up again one speed lower and repeats the write.
#include "vma2_kpi.hpp"
#include "../../drivers/storage/sdhci/transfer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <utility>
#include <vector>

#define CHECK(x) ((x) ? (void)0 : (fprintf(stderr, "line %d: %s\n", __LINE__, #x), abort()))

// ---- The controller and its card. Every word of a sector is the same, because programmed I/O moves
// a sector through a single register. ----
struct Card {
    static constexpr unsigned kSectors = 4096, kWords = 128;
    std::vector<uint32_t> media = std::vector<uint32_t>(kSectors * kWords);
    unsigned failures = 0;       // so many data commands for sectors from 8 on fail
    bool counted_dma = false;    // whether such a command used DMA

    uint32_t raised = 0, argument = 0, blocks = 0, clock = 0, control = 0, port = 0, info = 0, reply[4]{};
    uint64_t table = 0;
    uint16_t control2 = 0;
    bool application = false;
    // Programmed I/O in progress
    unsigned left = 0;
    uint32_t *sector = nullptr;
    bool input = false, open = false;

    void next() { raised |= !left ? 2 : input ? 0x20 : 0x10; }
    void programmed(bool read, uint32_t *from, unsigned count) {
        input = read;
        open = false;
        sector = from;
        left = count;
        next();
    }
    void answer(uint32_t word) {     // a short data block
        info = word;
        programmed(true, &info, 1);
    }

    void data(unsigned index, bool dma) {
        const unsigned count = index == 17 || index == 24 ? 1 : blocks;
        const bool read = index < 20;
        CHECK(argument + count <= kSectors);
        if (argument >= 8 && failures) {
            --failures;
            raised |= 0x208000;      // data CRC
            return;
        }
        auto *disk = &media[argument * kWords];
        if (argument >= 8) counted_dma = dma;
        if (!dma) return programmed(read, disk, count);
        size_t bytes = count * 512;
        for (auto *d = reinterpret_cast<const pectin::sdhci::Descriptor *>(table); bytes; ++d) {
            const size_t n = d->control >> 16 ? d->control >> 16 : 65536;
            auto *memory = reinterpret_cast<uint32_t *>(uint64_t(d->high) << 32 | d->low);
            CHECK((d->control & 0x21) == 0x21 && n <= bytes);
            if (read) memcpy(memory, disk, n);
            else memcpy(disk, memory, n);
            disk += n / 4;
            bytes -= n;
            CHECK(!!(d->control & 2) == !bytes);
        }
        raised |= 2;
    }

    void command(uint32_t code) {
        const unsigned index = code >> 24;
        const bool app = std::exchange(application, index == 55), busy = (code >> 16 & 3) == 3;
        left = 0;
        raised = busy ? 3 : 1;
        memset(reply, 0, sizeof reply);
        switch (index) {
        case 2: reply[3] = 0x1234; break;
        case 3: reply[0] = 0x10000; break;
        case 6:
            // Everything up to SDR104 and 800 mA, or the mode that was asked for.
            if (!app) answer(argument >> 31 ? argument & 15 : 0x0f001f00);
            break;
        case 8: reply[0] = 0x1aa; break;
        case 9: reply[3] = 1u << 22; reply[1] = (kSectors / 1024 - 1) << 8; break;
        case 13: if (app) answer(0); break;
        case 17: case 18: case 24: case 25: data(index, code & 1); break;
        case 19: raised |= 0x20; control2 = uint16_t((control2 & ~0x40) | 0x80); break;
        case 41: reply[0] = 0xc1000000; break;
        case 51: answer(0x02000000); break;      // CMD23
        }
    }

    uint32_t read(uint32_t at) {
        switch (at) {
        case 0x24: return clock & 4 ? 0xf00000 : 0;
        case 0x28: return control;
        case 0x2c: return clock;
        case 0x30:
            if (open) {                          // the driver has filled a sector
                open = false;
                std::fill_n(sector, kWords, port);
                sector += kWords;
                --left;
                next();
            }
            return raised;
        case 0x40: return 200 << 8;
        case 0x10: case 0x14: case 0x18: case 0x1c: return reply[(at - 0x10) / 4];
        }
        return 0;
    }
    void write(uint32_t at, uint32_t value) {
        switch (at) {
        case 0x04: blocks = value >> 16; break;
        case 0x08: argument = value; break;
        case 0x0c: command(value); break;
        case 0x28: control = value; break;
        case 0x2c: clock = (value & 0xffffff) | (value & 1) << 1; break;
        case 0x58: table = (table & ~0xffffffffull) | value; break;
        case 0x5c: table = (table & 0xffffffff) | uint64_t(value) << 32; break;
        case 0x30: {
            const bool ready = raised & value & 0x30;
            raised &= ~value;
            if (!ready || !left) break;
            if (!input) { open = true; break; }
            port = *sector;
            sector += kWords;
            --left;
            next();
            break;
        }
        }
    }
};
static std::unique_ptr<Card> card_model;

namespace pectin {
class ModelRegion {
    bool mapped = false;
public:
    void attach() { mapped = true; }
    bool map(uint64_t, size_t) noexcept { return false; }
    bool valid() const noexcept { return mapped; }
    volatile uint8_t *raw() const noexcept { return reinterpret_cast<volatile uint8_t *>(&card_model->port) - 0x20; }
    uint32_t rd32(uint32_t at) const noexcept { return card_model->read(at); }
    void wr32(uint32_t at, uint32_t value) const noexcept {
        if (at == 0x20) card_model->port = value;
        else card_model->write(at, value);
    }
    uint16_t rd16(uint32_t at) const noexcept { return at == 0x3e ? card_model->control2 : 0; }
    void wr16(uint32_t at, uint16_t value) const noexcept { if (at == 0x3e) card_model->control2 = value; }
};
}
#define MmioRegion ModelRegion
#include "../../drivers/storage/sdhci/sdhci_bcm2712.cpp"

using namespace pectin;
using namespace pectin::sdhci;

// ---- The kernel ----
struct Memory {
    uint8_t *bytes;
    uint64_t length;
};
static bool programmed;

extern "C" {
void pectin_darwin_iolog_tramp(const char *fmt, const uint64_t *, size_t) { if (getenv("LOG")) fputs(fmt, stderr); }
void kpi_IODelay(unsigned) {}
void kpi_clock_get_uptime(uint64_t *time) { *time = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
void kpi_absolutetime_to_nanoseconds(uint64_t time, uint64_t *ns) { *ns = time; }
int kpi_PE_parse_boot_argn(const char *name, void *value, int) {
    if (!programmed || strcmp(name, "pectin_sdhci_no_dma")) return false;
    *static_cast<int *>(value) = 1;
    return true;
}
void kpi_IOLockLock(IOLock *) {}
void kpi_IOLockUnlock(IOLock *) {}
// Only interrupts and the command queue use these, and both are off.
void kpi_IOSleep(unsigned) { abort(); }
uint64_t kpi_mach_absolute_time() { abort(); }
void kpi_nanoseconds_to_absolutetime(uint64_t, uint64_t *) { abort(); }
void kpi_IOSimpleLockLock(IOSimpleLock *) { abort(); }
void kpi_IOSimpleLockUnlock(IOSimpleLock *) { abort(); }
bool kpi_ml_set_interrupts_enabled(bool) { abort(); }
int kpi_IOLockSleepDeadline(IOLock *, void *, uint64_t, uint32_t) { abort(); }
void kpi_IOLockWakeup(IOLock *, void *, bool) { abort(); }
int kpi_assert_wait_deadline(void *, uint32_t, uint64_t) { abort(); }
int kpi_thread_block(void (*)(void *, int)) { abort(); }
int kpi_thread_wakeup_prim(void *, bool, int) { abort(); }
void *kpi_IOMallocData(size_t) { abort(); }
IOByteCount kpi_IOMemoryDescriptor_readBytes(IOMemoryDescriptor *, IOByteCount, void *, IOByteCount) { abort(); }
IOByteCount kpi_IOMemoryDescriptor_writeBytes(IOMemoryDescriptor *, IOByteCount, const void *, IOByteCount) { abort(); }
IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_withOptions(IOOptionBits, size_t bytes, size_t alignment) {
    return reinterpret_cast<IOBufferMemoryDescriptor *>(
        new Memory{static_cast<uint8_t *>(aligned_alloc(alignment, bytes)), bytes});
}
void *kpi_IOBufferMemoryDescriptor_getBytesNoCopy(IOBufferMemoryDescriptor *m) { return reinterpret_cast<Memory *>(m)->bytes; }
IOReturn kpi_IOGeneralMemoryDescriptor_prepare(IOMemoryDescriptor *, IODirection) { return kIOReturnSuccess; }
uint64_t kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(IOMemoryDescriptor *m, IOByteCount offset, IOByteCount *length, IOOptionBits) {
    // The memory is contiguous only within a page.
    const auto &memory = *reinterpret_cast<Memory *>(m);
    *length = std::min<uint64_t>(kHostPageSize - offset % kHostPageSize, memory.length - offset);
    return uintptr_t(memory.bytes + offset);
}
}
void mbox::query_telemetry(Telemetry &) noexcept { abort(); }
void led::sd_request(bool) noexcept {}
void aon_gpio::modify(const ModelRegion &, uint32_t, uint32_t, uint32_t) noexcept {}

static void write(bool dma, unsigned sectors, unsigned failures) {
    constexpr unsigned lba = 40;
    card_model = std::make_unique<Card>();
    for (unsigned i = 0; i < card_model->media.size(); ++i) card_model->media[i] = 0xaa000000 | i / Card::kWords;
    auto expected = card_model->media;
    g_ctl = {};
    g_ctl.mmio.attach();
    g_ctl.lock = reinterpret_cast<IOLock *>(&g_ctl);
    programmed = !dma;
    CHECK(setup_dma_buffers() && g_ctl.use_adma2 == dma);
    CHECK(init_card_locked(true) && g_ctl.active_mhz == 200 && g_ctl.block_count == Card::kSectors);
    g_ctl.online = g_ctl.is_root_card = true;
    g_ctl.active_gen = 1;
    // One more failed command, and the card counts as too fast.
    g_ctl.health = {99, 3};

    std::vector<uint32_t> data(sectors * Card::kWords);
    for (unsigned i = 0; i < data.size(); ++i) data[i] = 0x55000000 | i / Card::kWords;
    std::copy(data.begin(), data.end(), expected.begin() + lba * Card::kWords);
    card_model->failures = failures;
    CHECK(raw_write({0, 1, 512, Card::kSectors, 0, 0}, lba, sectors, data.data()));
    CHECK(!card_model->failures && g_ctl.active_mhz == (failures ? 100 : 200) && card_model->counted_dma == dma);
    CHECK(card_model->media == expected);
}

int main() {
    for (const bool dma : {true, false})
        for (const unsigned sectors : {1u, 16u, 1024u})
            for (const unsigned failures : {0u, 3u}) write(dma, sectors, failures);
    puts("PASS microSD writes arrive unchanged when the card has to be slowed down");
}
