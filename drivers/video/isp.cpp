#include "isp.hpp"
#include "hevc_irq_bus.hpp"
#include "vma2_kpi.hpp"

// Registers and values from the PiSP specification, sections 5 and 7.5.
namespace pectin::hevc::isp {
namespace {
using namespace pectin;
constexpr uint64_t base=0x1000880000ull;
constexpr uint32_t intid=104;                       // GIC SPI 72
constexpr uint64_t limit_ns=500000000ull;           // a 4K picture needs about 9 ms
enum Reg : uint32_t {
    version=0x0, control=0x4, tile_address=0x8, status=0x10, batch=0x14, irq_enable=0x18, irq_status=0x1c, axi=0x20,
    input_address=0x40, other_address=0x58, output_address=0x78, last_address=0xa8,
    bayer_enable=0xb0, rgb_enable=0xb4, color_order=0xb8, input_size=0xbc, input_format=0xc0, input_stride=0xc4,
    black_level=0x11c, white_balance=0x1260, demosaic=0x14c4, color_matrix=0x14c8, gamma_curve=0x161c, video_matrix=0x171c,
    output_size=0x18f4, output_format=0x18f8, output_stride=0x18fc, output_transform=0x1904, output_clip=0x1908
};
constexpr uint32_t queue=1u, copy=2u;               // control, with the number of tiles from bit 16
constexpr uint32_t batch_done=1u;                   // both interrupt registers
constexpr uint32_t only_input_and_output0=1u|1u<<18;
// A camera picture: reads it, moves black to zero, balances white and completes the
// colors of each pixel. Then come the color matrix, gamma and the conversion to video.
constexpr uint32_t raw_blocks=1u|1u<<10|1u<<16|1u<<22, color_blocks=1u<<1|1u<<8|1u<<9|1u<<18;
constexpr uint32_t uyvy=0x40001100u;
constexpr uint32_t suppress_false_color=1u<<8;      // medium, without extra sharpness
// BT.601 with the range of video, 1024 is 1
constexpr int32_t bt601[9]={263,516,100, -152,-298,450, 450,-377,-73};
constexpr uint32_t video_black=16u<<8, no_color=128u<<8;
// Three channels in two planes, chroma halved in both directions. The decoder's
// 128-byte columns are what the specification calls wallpaper.
constexpr uint32_t nv12=0x40000210u, wallpaper=1u<<29, bits10=1u, bits16=3u;
constexpr uint32_t whole_range=0xffff0000u;         // clip: upper limit, lower limit
// Privileged, non-secure data in ordinary uncached memory, no priority, and the
// three write options that the D0 chip needs. C0 ignores those.
constexpr uint32_t bus=0x32703200u;

MmioRegion regs;
struct Line {
    IOSimpleLock *lock;
    IOService *nub;
    bool wanted,done,broken;
    uint64_t began,ended;
} line;
struct Guard {
    bool on;
    Guard() noexcept : on(kpi_ml_set_interrupts_enabled(false)) { kpi_IOSimpleLockLock(line.lock); }
    ~Guard() noexcept { kpi_IOSimpleLockUnlock(line.lock); kpi_ml_set_interrupts_enabled(on); }
};
void isr(OSObject *,void *,IOService *,int) noexcept {
    uint64_t now=0;
    kpi_clock_get_uptime(&now);
    kpi_IOSimpleLockLock(line.lock);
    const uint32_t value=regs.rd32(irq_status);
    regs.wr32(irq_status,value);
    (void)regs.rd32(irq_status);        // the line is low before the GIC looks again
    if (value&batch_done) {
        if (!line.wanted) line.broken=true;
        line.wanted=false;
        line.done=true;
        line.ended=now;
        (void)kpi_thread_wakeup_prim(&line.done,true,kThreadAwakened);
    }
    kpi_IOSimpleLockUnlock(line.lock);
}
struct Count { uint32_t done,started; };
Count jobs() noexcept { const auto v=regs.rd32(batch); return {v&255u,v>>8&255u}; }
void address(uint32_t reg,uint64_t v) noexcept {
    regs.wr32(reg,uint32_t(v));
    regs.wr32(reg+4u,uint32_t(v>>32));
}
bool is(uint32_t reg,uint64_t v) noexcept { return regs.rd32(reg)==uint32_t(v) && regs.rd32(reg+4u)==uint32_t(v>>32); }
// Everything else would be read or written at zero. False if a wrong address would write somewhere else.
bool addresses(uint64_t in0,uint64_t in1,uint64_t out0,uint64_t out1,uint64_t tiles) noexcept {
    for (uint32_t r=other_address;r<=last_address;r+=8u) address(r,0);
    address(input_address,in0);
    address(input_address+8u,in1);
    address(input_address+16u,0);
    address(output_address,out0);
    address(output_address+8u,out1);
    address(tile_address,tiles);
    return is(input_address,in0) && is(input_address+8u,in1) && is(output_address,out0) && is(output_address+8u,out1) &&
        is(tile_address,tiles);
}
bool configure(const Job &j) noexcept {
    const auto &p=j.picture;
    const bool deep=p.depth==10u;
    regs.wr32(bayer_enable,0);
    regs.wr32(rgb_enable,only_input_and_output0);
    regs.wr32(input_size,p.height<<16|p.width);
    regs.wr32(input_format,nv12|wallpaper|(deep ? bits10 : 0u));
    regs.wr32(input_stride,p.pitch);
    regs.wr32(input_stride+4u,p.pitch);
    regs.wr32(output_size,p.shown_height<<16|p.shown_width);
    regs.wr32(output_format,nv12|(deep ? bits16 : 0u));
    regs.wr32(output_stride,p.stride[0]);
    regs.wr32(output_stride+4u,p.stride[1]);
    regs.wr32(output_transform,0);
    regs.wr32(output_clip,whole_range);
    regs.wr32(output_clip+4u,whole_range);
    return addresses(j.input[0],j.input[1],j.output[0],j.output[1],j.tiles);
}
void matrix(uint32_t reg,const int32_t (&m)[9],uint32_t first,uint32_t others) noexcept {
    const auto pair=[](int32_t low,int32_t high) { return (uint32_t(high)&0x3fffu)<<16|(uint32_t(low)&0x3fffu); };
    for (uint32_t i=0;i<5u;++i) regs.wr32(reg+4u*i,pair(m[2u*i],i<4u ? m[2u*i+1u] : 0));
    regs.wr32(reg+20u,first<<10);
    regs.wr32(reg+24u,others<<10);
    regs.wr32(reg+28u,others<<10);
}
bool configure(const RawJob &j) noexcept {
    const auto &p=j.picture;
    const auto &l=j.look;
    regs.wr32(bayer_enable,raw_blocks);
    regs.wr32(rgb_enable,color_blocks);
    regs.wr32(color_order,l.order);
    regs.wr32(input_size,p.height<<16|p.width);
    regs.wr32(input_format,bits16);
    regs.wr32(input_stride,p.input_stride);
    regs.wr32(input_stride+4u,0);
    regs.wr32(black_level,l.black<<16|l.black);
    regs.wr32(black_level+4u,l.black<<16|l.black);
    regs.wr32(black_level+8u,0);
    regs.wr32(white_balance,l.green<<16|l.red);
    regs.wr32(white_balance+4u,l.blue);
    regs.wr32(demosaic,suppress_false_color);
    matrix(color_matrix,l.matrix,0,0);
    for (uint32_t i=0;i<64u;++i) regs.wr32(gamma_curve+4u*i,l.gamma[i]);
    matrix(video_matrix,bt601,video_black,no_color);
    regs.wr32(output_size,p.height<<16|p.width);
    regs.wr32(output_format,uyvy);
    regs.wr32(output_stride,p.output_stride);
    regs.wr32(output_stride+4u,0);
    regs.wr32(output_transform,0);
    regs.wr32(output_clip,whole_range);
    regs.wr32(output_clip+4u,whole_range);
    return addresses(j.input,0,j.output,0,j.tiles);
}
template<class AnyJob> bool finish(const AnyJob &j,uint32_t &us) noexcept {
    us=0;
    const auto before=jobs();
    if (before.done!=before.started || regs.rd32(status) || !configure(j)) return false;
    uint64_t limit=0,now=0;
    kpi_nanoseconds_to_absolutetime(limit_ns,&limit);
    {
        Guard g;
        if (line.broken || line.wanted || line.done) return false;
        line.wanted=true;
        kpi_clock_get_uptime(&now);
        line.began=now;
        regs.wr32(control,j.count<<16|copy|queue);
    }
    bool block=false;
    {
        Guard g;
        if (!line.done) block=kpi_assert_wait_deadline(&line.done,kThreadUnint,now+limit)==kThreadWaiting;
    }
    if (block) (void)kpi_thread_block(nullptr);
    {
        Guard g;
        // A late wake-up is not a timeout. Only a missing interrupt is.
        if (!line.done) line.broken=true;
        line.done=false;
        if (line.broken) return false;
    }
    uint64_t ns=0;
    if (line.ended>line.began) kpi_absolutetime_to_nanoseconds(line.ended-line.began,&ns);
    us=uint32_t(ns/1000u);
    const auto after=jobs();
    return after.done==after.started && after.done==((before.done+1u)&255u);
}
}

bool untouched() noexcept {
    if (!regs.valid() && !regs.map(base,0x2000u)) return false;
    // The last four bits are the minor revision: 0 on the 8 GB Pi 5, 1 on the Pi 500+.
    if ((regs.rd32(version)&~15u)!=0x02252700u) return false;
    for (unsigned i=0;i<2;++i) if (regs.rd32(batch) || regs.rd32(status)) return false;
    return true;
}
bool start() noexcept {
    if (!untouched()) return false;
    const bool bound=line.nub;      // before a sleep
    if (!bound) {
        auto *entry=kpi_IOBSDRegistryEntryForDeviceTree("/arm-io/pisp");
        if (!entry) return false;
        line.nub=static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry,"IOService"));
        line.lock=kpi_IOSimpleLockAlloc();
    }
    if (!line.nub || !line.lock) return false;
    regs.wr32(irq_enable,0);
    regs.wr32(irq_status,3u);
    regs.wr32(axi,bus);
    if (regs.rd32(irq_enable) || regs.rd32(irq_status)) return false;
    // The handler and its state are static and stay registered until reboot.
    if (!bound &&
        (kpi_IOService_registerInterrupt(line.nub,0,reinterpret_cast<OSObject *>(line.nub),isr,nullptr)!=kIOReturnSuccess ||
         kpi_IOService_enableInterrupt(line.nub,0)!=kIOReturnSuccess || !hw::irqbus::relay(intid,true))) return false;
    regs.wr32(irq_enable,batch_done);
    return regs.rd32(irq_enable)==batch_done;
}
bool run(const Job &j,uint32_t &us) noexcept { return finish(j,us); }
bool run(const RawJob &j,uint32_t &us) noexcept { return finish(j,us); }
}
