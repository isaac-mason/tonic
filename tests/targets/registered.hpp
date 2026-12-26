#pragma once

#if (defined(__x86_64__) || defined(__aarch64__) || defined(__riscv)) && defined(__ELF__)
#define CAN_REGISTER_FRAMES

#include <cstdint>
#include <cstring>
#include <sys/mman.h>

#ifndef PROT_MPROTECT
#define PROT_MPROTECT(protection) 0
#endif

struct FrameBases {
    void *text;
    void *data;
    void *function;
};
extern "C" const void *_Unwind_Find_FDE(const void *address, FrameBases *bases);
extern "C" void __register_frame(const void *frame);
extern "C" void __deregister_frame(const void *frame);

__attribute__((noinline, no_sanitize("undefined"))) inline int call_through(int (*function)(int), int value) {
    return function(value) + 1;
}

// Runs call_through from a copy that only __register_frame describes, as a program that generates code does. Whoever throws
// has to unwind through it, so the unwinder of the library must be the one that this image registers with.
template <typename Body> bool with_registered_copy(Body body) {
    FrameBases bases;
    auto *code = reinterpret_cast<const char *>(&call_through);
    auto *frame = static_cast<const char *>(_Unwind_Find_FDE(code + 1, &bases));
    if (!frame) return false;
    std::uint32_t frame_size, common_offset, common_size, code_size;
    std::memcpy(&frame_size, frame, 4);
    std::memcpy(&common_offset, frame + 4, 4);
    const char *common = frame + 4 - common_offset;
    std::memcpy(&common_size, common, 4);
    std::memcpy(&code_size, frame + 12, 4);
    const std::size_t size = 65536, tables = 32768, before = 64;
    void *memory = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_MPROTECT(PROT_EXEC), MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED || code_size > tables - before) return false;
    // UBSan looks for the type of a function in front of it.
    char *start = static_cast<char *>(memory) + before;
    std::memcpy(start, code, code_size);
    char *new_common = static_cast<char *>(memory) + tables, *new_frame = new_common + common_size + 4;
    std::memcpy(new_common, common, common_size + 4);
    std::memcpy(new_frame, frame, frame_size + 4);
    std::uint32_t back = static_cast<std::uint32_t>(new_frame + 4 - new_common);
    std::int32_t where = static_cast<std::int32_t>(start - (new_frame + 8));
    std::memcpy(new_frame + 4, &back, 4);
    std::memcpy(new_frame + 8, &where, 4);
    if (mprotect(memory, size, PROT_READ | PROT_EXEC) != 0) return false;
#if defined(__riscv) && !defined(__linux__) && !defined(__OpenBSD__)
    __asm__ volatile("fence.i"); // __clear_cache of compiler-rt aborts here, as it knows no call of these systems.
#else
    __builtin___clear_cache(start, start + code_size);
#endif
#ifdef __GLIBC__
    const void *registered = new_common; // libgcc_s takes a whole section, libunwind one frame.
#else
    const void *registered = new_frame;
#endif
    __register_frame(registered);
    bool held = body(reinterpret_cast<int (*)(int (*)(int), int)>(start));
    __deregister_frame(registered);
    munmap(memory, size);
    return held;
}

#endif
