#pragma once
#include <llvm/BinaryFormat/MachO.h>
namespace pectin::metal {
// The SDK's loader.h also pulls Darwin system types into the host C library. Use LLVM's
// Mach-O load commands on the build host and the SDK fixup records above.
using llvm::MachO::mach_header_64;
using llvm::MachO::segment_command_64;
using llvm::MachO::load_command;
using llvm::MachO::linkedit_data_command;
using llvm::MachO::MH_MAGIC_64;
using llvm::MachO::MH_BUNDLE;
using llvm::MachO::LC_SEGMENT_64;
using llvm::MachO::LC_DYLD_CHAINED_FIXUPS;
using llvm::MachO::CPU_TYPE_ARM64;
using llvm::MachO::CPU_SUBTYPE_ARM64_ALL;
using llvm::MachO::CPU_SUBTYPE_ARM64E;
using cpu_subtype_t = uint32_t;
constexpr cpu_subtype_t CPU_SUBTYPE_PTRAUTH_ABI = 0x80000000u; // SDK mach/machine.h

}
