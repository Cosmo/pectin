#pragma once
#include <stdint.h>

// Reads the flattened device tree of the Raspberry Pi bootloader (Devicetree
// Specification v0.4, chapter 5). The MMU is off, so every access is an
// aligned word or a byte. Volatile stops the compiler from merging them.
enum { TreeBegin = 1, TreeEnd = 2, TreeProperty = 3, TreeNop = 4 };

static inline uint32_t tree_word(const volatile uint8_t *tree, uint32_t offset) {
    return __builtin_bswap32(*(const volatile uint32_t *)(tree + offset));
}

// Compares a terminated string in the tree. Returns its size with the
// terminator, or 0 if it leaves the tree.
static inline uint32_t tree_string(const volatile uint8_t *tree, uint32_t offset, uint32_t limit,
                                   const char *name, int *same) {
    *same = 1;
    for (uint32_t i = 0; offset + i < limit; ++i) {
        const char c = (char)tree[offset + i];
        if (*same && c != name[i]) *same = 0;
        if (!c) return i + 1;
    }
    return 0;
}

// 1 if /chosen/bootloader/suspend-to-ram holds the value 1.
static inline int tree_allows_sleep(const volatile uint8_t *tree, uint32_t size) {
    if (size < 40 || tree_word(tree, 0) != 0xd00dfeed || tree_word(tree, 4) > size) return 0;
    const uint32_t limit = tree_word(tree, 4), strings = tree_word(tree, 12);
    uint32_t at = tree_word(tree, 8), depth = 0, matched = 0;
    if (at % 4 || strings >= limit) return 0;
    static const char *const path[] = {"", "chosen", "bootloader"};
    while (at < limit && limit - at >= 4) {
        const uint32_t token = tree_word(tree, at);
        int same;
        at += 4;
        if (token == TreeNop) continue;
        if (token == TreeBegin) {
            const uint32_t length = tree_string(tree, at, limit, depth < 3 ? path[depth] : "", &same);
            if (!length) return 0;
            if (depth < 3 && matched == depth && same) ++matched;
            ++depth;
            at += (length + 3) & ~3u;
        } else if (token == TreeEnd) {
            if (!depth) return 0;
            if (matched == depth) --matched;
            --depth;
        } else if (token == TreeProperty) {
            if (limit - at < 8) return 0;
            const uint32_t length = tree_word(tree, at), name = tree_word(tree, at + 4);
            at += 8;
            if (length > limit - at || name >= limit - strings) return 0;
            if (depth == 3 && matched == 3 && length == 4 &&
                tree_string(tree, strings + name, limit, "suspend-to-ram", &same) && same)
                return tree_word(tree, at) == 1;
            at += (length + 3) & ~3u;
        } else {
            return 0;
        }
    }
    return 0;
}
