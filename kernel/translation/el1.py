"""Build the EL1 support object and bind it to a fresh 26B131 image.

Existing platform integration derived from Cam396. See ACKNOWLEDGMENTS.md.
"""
from __future__ import annotations

from dataclasses import dataclass
import struct
import subprocess
from pathlib import Path

SRC = Path(__file__).resolve().parent

VIRT_BASE = 0xFFFFFE0007004000
SHIM_VA = 0xFFFFFE0009AE4000
SHIM_REGION = 0x4000  # 16 KiB in Apple's Xsan code, see interfaces/build.py
HOOK_VA = 0xFFFFFE000A0A450C  # sleh_synchronous, ESR_EC == 0 callout (10 instruction slots)
RET_OK_VA = 0xFFFFFE000A0A4C7C
FALL_VA = 0xFFFFFE000A0A4534
KEPT_SITES_VA = 0xFFFFFE000ADFC000  # first word of the driver's data, see interfaces/build.py

# XNU's direct map: eight {physical, virtual, length} ranges, then one range for all of memory
PTOV_TABLE = 0xFFFFFE00078A5110
REAL_PHYS_SIZE = 0xFFFFFE00078A51D0
GPHYS_BASE = 0xFFFFFE000796D210
GVIRT_BASE = 0xFFFFFE0007969508


@dataclass(frozen=True)
class InterruptSite:
    address: int
    original: int
    handler: str
    call: bool = False


FIQ = InterruptSite(0xFFFFFE000A7F7B24, 0xD53800A8, "platform_fiq")
# Every synchronous exception from EL0. The vector holds one branch to XNU's entry code.
EL0_SYNC = InterruptSite(0xFFFFFE0009EC8400, 0x140015B7, "platform_el0_sync")
XNU_EL0_SYNC = 0xFFFFFE0009ECDADC
IRQ = InterruptSite(0xFFFFFE000A0A7E38, 0xD0005EA8, "platform_irq")

# handle_user_abort calls the first for an alignment fault. The second is the comparison with the highest known
# fault code in handle_kernel_abort (unaligned.S).
XNU_ALIGNMENT_FAULT = 0xFFFFFE000A0A70B8
ALIGNMENT_FAULT = InterruptSite(0xFFFFFE000A0A5688, 0x9400068C, "platform_alignment_fault", call=True)
KERNEL_FAULT = InterruptSite(0xFFFFFE000A0A6008, 0x7100C07F, "platform_kernel_fault")

# XNU's copyio_recover_table: {first, end, recovery} of code that may fault on a program's memory, relative to the
# table. It has no free entry, so the neighboring copies of 4 and 8 bytes to a program share one.
RECOVER_TABLE = 0xFFFFFE0007040E20
RECOVERY = 0xFFFFFE0009ED52FC
COPYOUT_4 = 0xFFFFFE0009ED5548
COPYOUT_8 = COPYOUT_4 + 0x20
SHARED_ENTRIES = RECOVER_TABLE + 8 * 24


def interrupt_sites(symbols):
    # The 26B131 shared and banked loops issue stores without the mapped
    # register base. Preserve each method's initial BTI and replace the loop.
    def interface(method, expected, handler):
        name = f"__ZN13AppleARMGICv2{len(method)}{method}Ev"
        if name not in symbols:
            raise ValueError(f"Missing AppleARMGICv2::{method} in 26B131")
        return InterruptSite(symbols[name] + 4, expected, handler)

    return (
        FIQ, IRQ, EL0_SYNC, ALIGNMENT_FAULT, KERNEL_FAULT,
        InterruptSite(0xFFFFFE000A0A81B0, 0xD538C814, "platform_ack", call=True),
        InterruptSite(0xFFFFFE000A0A81D0, 0xD518C834, "platform_finish", call=True),
        interface("initSharedInterface", 0xB940A808, "gic_configure_shared"),
        interface("initBankedInterface", 0x52808008, "gic_configure_banked"),
    )


def off(va: int) -> int:
    return va - VIRT_BASE


def rd32(kc: bytearray, va: int) -> int:
    return struct.unpack_from("<I", kc, off(va))[0]


def wr32(kc: bytearray, va: int, insn: int) -> None:
    struct.pack_into("<I", kc, off(va), insn)


def branch(source, destination, *, link=False):
    delta = destination - source
    if (source | destination) & 3 or not -(1 << 27) <= delta < (1 << 27):
        raise ValueError(f"Invalid A64 branch from {source:#x} to {destination:#x}")
    return (0x94000000 if link else 0x14000000) | ((delta // 4) & 0x3ffffff)


@dataclass(frozen=True)
class Platform:
    body: bytes
    dispatch: bytes
    symbols: dict[str, int]
    sites: tuple[InterruptSite, ...]

    @property
    def cache_start(self):
        return SHIM_VA + len(self.body)

    def verify(self, image):
        start = off(SHIM_VA)
        if image[start:start + len(self.body)] != self.body:
            raise ValueError("The driver build changed the linked platform")
        if image[off(HOOK_VA):off(FALL_VA)] != self.dispatch:
            raise ValueError("The driver build changed exception dispatch")
        if image[off(SHARED_ENTRIES):off(SHARED_ENTRIES) + 48] != self.recover_entries():
            raise ValueError("The driver build changed the table of recoverable faults")
        for address, instruction in self.routes():
            if rd32(image, address) != instruction:
                raise ValueError(f"Interrupt route changed at {address:#x}")

    def routes(self):
        for site in self.sites:
            yield site.address, branch(site.address, self.symbols[site.handler], link=site.call)

    def recover_entries(self):
        return recover_entries((COPYOUT_4, COPYOUT_8 + 4),
                               (self.symbols["user_access_start"], self.symbols["user_access_end"]))

    def bind(self, image):
        check_fresh(image, self.sites)
        check_recover_entries(image)
        start = off(SHIM_VA)
        if len(self.dispatch) != FALL_VA - HOOK_VA:
            raise ValueError("Invalid dispatch size")
        room = SHIM_REGION - len(self.body)
        if not self.body or len(self.body) % 64 or room < 0 or start + SHIM_REGION > len(image):
            raise ValueError("Invalid EL1 support extent")
        image[start:start+SHIM_REGION] = self.body + struct.pack("<I", 0xd503201f) * (room // 4)
        for address, instruction in self.routes():
            wr32(image, address, instruction)
        image[off(HOOK_VA):off(FALL_VA)] = self.dispatch
        image[off(SHARED_ENTRIES):off(SHARED_ENTRIES) + 48] = self.recover_entries()
        one_time_patches(image)
        self.verify(image)


def recover_entries(*ranges):
    return struct.pack("<6q", *(address - RECOVER_TABLE for first, end in ranges
                                for address in (first, end, RECOVERY)))


def link(work: Path, sites: tuple[InterruptSite, ...]) -> Platform:
    """Let the target linker own code layout, interrupt continuations and padding."""
    definitions = dict(platform_base=SHIM_VA, platform_size=SHIM_REGION,
                       fault_site=HOOK_VA, resume_user=RET_OK_VA, dispatch_fault=FALL_VA,
                       fiq_resume=FIQ.address + 4, fiq_done=0xfffffe000a7f7c88,
                       irq_dispatch=IRQ.address + 8, irq_done=0xfffffe000a0a7e64,
                       xnu_el0_sync=XNU_EL0_SYNC, pectin_kept_sites=KEPT_SITES_VA,
                       ptov_table=PTOV_TABLE, real_phys_size=REAL_PHYS_SIZE,
                       gphys_base=GPHYS_BASE, gvirt_base=GVIRT_BASE,
                       xnu_phystokv=0xfffffe000a09e740, xnu_copyin=0xfffffe000a09909c,
                       xnu_user_abort=0xfffffe000a0a52b8,
                       xnu_alignment_fault=XNU_ALIGNMENT_FAULT, xnu_kernel_fault=KERNEL_FAULT.address + 8,
                       xnu_recover_fault=0xfffffe000a0a6020, xnu_unknown_fault=0xfffffe000a0a64e4)
    program = work / "platform.elf"
    binary = program.with_suffix(".bin")
    compiler = ["aarch64-elf-gcc", "-mcpu=cortex-a76", "-Wall", "-Wextra",
                "-mgeneral-regs-only", "-ffixed-x18", "-ffreestanding", "-nostdlib", "-fno-pic",
                "-fno-stack-protector", "-fno-tree-loop-distribute-patterns"]
    # The region has no room to optimize everything for speed.
    small = []
    for name in ("el1_shim", "unaligned"):
        small.append(work / f"platform_{name}.o")
        subprocess.run([*compiler, "-Os", "-c", SRC / f"{name}.c", "-o", small[-1]], check=True)
    subprocess.run([*compiler, "-O2", "-static", "-no-pie", "-Wl,--build-id=none",
                    *[f"-Wl,--defsym={key}={value:#x}" for key, value in definitions.items()],
                    "-T", SRC / "platform.ld", *small, SRC / "float_path.c",
                    SRC / "controller.c", SRC / "interrupts.S", SRC / "fast_path.S", SRC / "x86_float.S",
                    SRC / "complex_float.S", SRC / "unaligned.S",
                    "-o", program], check=True)
    names = subprocess.check_output(["aarch64-elf-nm", "--defined-only", "--extern-only",
                                     "--format=posix", program], text=True)
    symbols = {key: int(address, 16) for key, kind, address, *_ in
               (line.split() for line in names.splitlines()) if kind == "T"}
    subprocess.run(["aarch64-elf-objcopy", "-O", "binary", "-j", ".support",
                    program, binary], check=True)
    dispatch = program.with_suffix(".dispatch")
    subprocess.run(["aarch64-elf-objcopy", "-O", "binary", "-j", ".dispatch",
                    program, dispatch], check=True)
    return Platform(binary.read_bytes(), dispatch.read_bytes(), symbols, sites)


def check_fresh(image, sites):
    if len({site.address for site in sites}) != len(sites):
        raise ValueError("Overlapping interrupt sites")
    for site in sites:
        offset = off(site.address)
        if offset < 0 or offset + 4 > len(image) or offset % 4:
            raise ValueError(f"Invalid instruction location for {site.handler}")
        if rd32(image, site.address) != site.original:
            raise ValueError(f"Unexpected instruction for {site.handler} at {site.address:#x}")


def check_recover_entries(image):
    # str w0, [x1]; mov x0, #0; mov sp, x29; ldp x29, x30, [sp], #16; ret; pacibsp; stp; mov x29, sp; str x0, [x1]
    copyout = (0xB9000020, 0xD2800000, 0x910003BF, 0xA8C17BFD, 0xD65F03C0,
               0xD503237F, 0xA9BF7BFD, 0x910003FD, 0xF9000020)
    if (any(rd32(image, COPYOUT_4 + 4 * i) != word for i, word in enumerate(copyout)) or
            image[off(SHARED_ENTRIES):off(SHARED_ENTRIES) + 48] !=
            recover_entries((COPYOUT_4, COPYOUT_4 + 4), (COPYOUT_8, COPYOUT_8 + 4))):
        raise ValueError("Unexpected table of recoverable faults")


# Where XNU hands pointer signing keys to the hypervisor, and the number of the function it calls
KEY_CALLS = ((0xFFFFFE0009ED4504, 3), (0xFFFFFE0009ED4548, 4), (0xFFFFFE0009ED45E4, 3), (0xFFFFFE0009ED4628, 4),
             (0xFFFFFE0009ED4824, 3), (0xFFFFFE0009ED4868, 4), (0xFFFFFE0009ED4B3C, 3), (0xFFFFFE0009ED4B80, 4),
             (0xFFFFFE0009ED5140, 5), (0xFFFFFE0009ED5170, 5))


def skip_key_calls(kc: bytearray) -> None:
    """A thread of another program brings other keys: up to two calls per switch, and a pair around work with the kernel's
    own. The cores have no pointer authentication, and EL2 only answers 0. Do the same without the trap. Function 1 also
    returns values, so its calls stay."""
    for call, function in KEY_CALLS:
        # movk x0, #0xc100, lsl #16; movk x0, #function; one more register; hvc #0; cbnz x0, .
        words = struct.unpack_from("<5I", kc, off(call) - 12)
        if words[:2] + words[3:] != (0xF2B82000, 0xF2800000 | function << 5, 0xD4000002, 0xB5000000):
            raise ValueError(f"Unexpected hypervisor call at {call:#x}")
        wr32(kc, call, 0xD2800000)   # mov x0, #0


def one_time_patches(kc: bytearray) -> None:
    """Boot patches applied once to a fresh kernelcache (not shim relocation)."""
    def patch(va: int, expect: int, new_words: tuple[int, ...]) -> None:
        got = rd32(kc, va)
        if got != expect:
            raise RuntimeError(f"unexpected instruction at {va:#x}: {got:#010x} != {expect:#010x}")
        struct.pack_into(f"<{len(new_words)}I", kc, off(va), *new_words)

    # Deferred IPIs on AppleARMGICv2: cbnz w2, panic -> nop (immediate SGI #1); cancelDeferredIPI -> ret
    patch(0xFFFFFE0007FB0574, 0x35000242, (0xD503201F,))
    wr32(kc, 0xFFFFFE0007FB1408, 0xD65F03C0)
    # Standard ARM GICv2m MSI_TYPER (bit 31 clear) accepted by AppleVirtualPlatformPCIEMSIController
    patch(0xFFFFFE0008AACA64, 0x36F80468, (0xD503201F,))
    # IOPCIDevice::extendedFindPCICapability: always walk the real capability list
    patch(0xFFFFFE000952D1B8, 0xB40002C9, (0x14000016,))
    # SECURITY: SIP off (csr_active_config = 0x1fff), sealed-root hash authentication off, and the
    # mandatory sealed root snapshot lookup skipped. These remove integrity guarantees of a stock boot.
    struct.pack_into("<I", kc, off(0xFFFFFE000794A3F8), 0x1FFF)
    patch(0xFFFFFE0009BCC3EC, 0xD503237F, (0x52800000, 0xD65F03C0))
    patch(0xFFFFFE0009BD431C, 0x360016C0, (0xD503201F,))
    # __darwin_trap_ignition_get_blob: return ENOENT instead of waiting forever for an AVP/SEP blob
    patch(0xFFFFFE000844C74C, 0xD503237F, (0x52800040, 0xD65F03C0))
    # SECURITY: cs_validate_page accepts pages the shim rewrote in place (it would otherwise mark them
    # tainted and fail with EBADMACHO). This also hides any other modification of those pages.
    patch(0xFFFFFE000A52FE20, 0x340003C0, (0x1400001E,))
    # waitQuiet timeouts shortened (di_root_ramfile_init -1 -> ~1 s, post-mountroot 30 s -> ~1 s)
    patch(0xFFFFFE000A7BD7C0, 0x92800001, (0xD2A80001,))
    patch(0xFFFFFE000A7E811C, 0xD2958001, (0xD2A80001, 0xD503201F, 0xD503201F))
    # Skip blocking SecureRootName/xART callback and ARV rootvp check (ephemeral RestoreRamDisk)
    patch(0xFFFFFE000A474EDC, 0x940D1D9F, (0xD503201F,))
    patch(0xFFFFFE000A475128, 0x35004168, (0xD503201F,))
    # SECURITY: AMFI accepts Rosetta's translation of a system binary without an entry in the trust cache,
    # because the adapted translator (tools/rosetta) gives other results than Apple's. The signature that
    # oahd-helper gets from the kernel for each translation is still required, as for other programs.
    patch(0xFFFFFE0008616B38, 0x94001D5B, (0x52800000,))
    # With HCR_EL2.TIDCP, each of these traps to EL2, which reads 0 and ignores the write. Threads of
    # x86_64 programs do four on every system call, fault and shim trap. Do the same without the trap.
    for vector in (0xFFFFFE0009ECDB54, 0xFFFFFE0009ECDD94, 0xFFFFFE0009ECDFD8, 0xFFFFFE0009ECE21C):
        patch(vector, 0xD53EF860, (0xD2800000,))       # mrs x0, S3_6_C15_C8_3 -> mov x0, #0
        patch(vector + 12, 0xD53EF2A0, (0xD2800000,))  # mrs x0, S3_6_C15_C2_5 -> mov x0, #0
    skip_key_calls(kc)
    patch(0xFFFFFE0009ECE94C, 0xD51EF860, (0xD503201F,))
    patch(0xFFFFFE0009ECE954, 0xD51EF2A0, (0xD503201F,))
