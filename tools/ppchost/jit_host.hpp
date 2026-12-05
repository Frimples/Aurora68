// SPDX-License-Identifier: MPL-2.0
//
// The translator's memory on the development machine (docs/ppc/08-speed.md section 5): on an arm64 Mac,
// executable memory is mapped with MAP_JIT and each thread switches it between writable and executable
// with pthread_jit_write_protect_np; the instruction cache is invalidated with sys_icache_invalidate. On
// AArch64 Linux the memory is mapped RWX and __builtin___clear_cache does the cache maintenance. The
// kernel has its own version of this in emu68/src/psmac/psmac_ppc.cpp.

#pragma once

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#endif

#include "emu68/ppc/jit.hpp"

namespace JitNativeHost {

inline void writeBegin()
{
#if defined(__APPLE__) && defined(__aarch64__)
    pthread_jit_write_protect_np(0);
#endif
}

inline void writeEnd()
{
#if defined(__APPLE__) && defined(__aarch64__)
    pthread_jit_write_protect_np(1);
#endif
}

inline void flushCode(void* start, size_t bytes)
{
#if defined(__APPLE__)
    sys_icache_invalidate(start, bytes);
#else
    __builtin___clear_cache((char*)start, (char*)start + bytes);
#endif
}

inline void log(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
}

// Fills `host` with fresh memory: `code_mib` of code and the tables; false where there is no such memory
inline bool make(Emu68::PPC::JitHost* host, size_t code_mib)
{
#if defined(__aarch64__)
    const size_t code_bytes = code_mib << 20;
#if defined(__APPLE__)
    void* code = mmap(nullptr, code_bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
#else
    void* code = mmap(nullptr, code_bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (code == MAP_FAILED) {
        return false;
    }
    host->code = (uint32_t*)code;
    host->code_bytes = code_bytes;
    host->data_bytes = Emu68::PPC::jitDataBytes(code_bytes);
    host->data = calloc(1, host->data_bytes);
    host->write_begin = writeBegin;
    host->write_end = writeEnd;
    host->flush_code = flushCode;
    host->log = log;
    return host->data != nullptr;
#else
    (void)host;
    (void)code_mib;
    return false;
#endif
}

}  // namespace JitNativeHost
