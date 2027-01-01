#pragma once
// Linux build of Pectin's host slice adapter. Use LLVM's Mach-O wire types
// alongside the SDK's dyld chained-fixup declarations.
#include <llvm/BinaryFormat/MachO.h>
using llvm::MachO::mach_header_64;
using llvm::MachO::load_command;
using llvm::MachO::segment_command_64;
using llvm::MachO::linkedit_data_command;
using llvm::MachO::CPU_TYPE_ARM64;
using llvm::MachO::CPU_SUBTYPE_ARM64_ALL;
using llvm::MachO::CPU_SUBTYPE_ARM64E;
using llvm::MachO::LC_SEGMENT_64;
using llvm::MachO::LC_DYLD_CHAINED_FIXUPS;
using llvm::MachO::MH_BUNDLE;
using llvm::MachO::MH_MAGIC_64;
using cpu_subtype_t = int32_t;
constexpr auto CPU_SUBTYPE_PTRAUTH_ABI = llvm::MachO::CPU_SUBTYPE_ARM64E_VERSIONED_PTRAUTH_ABI_MASK;
static_assert(sizeof(mach_header_64) == 32 && sizeof(segment_command_64) == 72);
