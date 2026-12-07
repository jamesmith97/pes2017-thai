#pragma once
// Force-included into every recompiled translation unit (see CMakeLists.txt).
//
// The recompiler emits PPC_MM_STORE_* for a store it can tell is aimed at a
// hardware register -- one followed by eieio. In this runtime those registers
// are ordinary memory, so the store still lands there (the title reads some of
// them back), and the XMA decoder's window is additionally reported to the
// runtime: its kick, lock and clear registers are commands, not state, and
// nothing could poll a bit mask for a second write of the same value.
//
// Values passed to the diagnostic callback are in the recompiler's guest-store
// representation, before the normal memory-store byte swap. Only aligned
// 32-bit writes are dispatched as XMA commands; other widths and unaligned
// dword writes are observed, not executed.
#include <cstdint>
#include "guest_memory.h"

extern "C" void pes17_xma_register_store(uint32_t address, uint32_t value);
extern "C" void pes17_xma_register_store_width(uint32_t address, uint64_t value, uint32_t width);

#define PES17_XMA_MMIO_WINDOW(ea) (((ea) & 0xFFFF0000u) == 0x7FEA0000u)
#define PPC_MM_STORE_U8(x, y)                                               \
    do {                                                                    \
        const uint32_t pes17_ea = (x);                                      \
        const uint8_t pes17_value = (y);                                    \
        PPC_STORE_U8(pes17_ea, pes17_value);                                 \
        if (PES17_XMA_MMIO_WINDOW(pes17_ea))                                 \
            pes17_xma_register_store_width(pes17_ea, pes17_value, 1);        \
    } while (0)

#define PPC_MM_STORE_U16(x, y)                                              \
    do {                                                                    \
        const uint32_t pes17_ea = (x);                                      \
        const uint16_t pes17_value = (y);                                   \
        PPC_STORE_U16(pes17_ea, pes17_value);                               \
        if (PES17_XMA_MMIO_WINDOW(pes17_ea))                                 \
            pes17_xma_register_store_width(pes17_ea, pes17_value, 2);        \
    } while (0)

#define PPC_MM_STORE_U64(x, y)                                              \
    do {                                                                    \
        const uint32_t pes17_ea = (x);                                      \
        const uint64_t pes17_value = (y);                                   \
        PPC_STORE_U64(pes17_ea, pes17_value);                               \
        if (PES17_XMA_MMIO_WINDOW(pes17_ea))                                 \
            pes17_xma_register_store_width(pes17_ea, pes17_value, 8);        \
    } while (0)

// PPC_STORE_U32 already observes all dword writes in the XMA window.
// Keep the MMIO spelling as an alias so a marked store is dispatched once.
#define PPC_MM_STORE_U32(x, y) PPC_STORE_U32(x, y)

// Diagnostics: a stored +/-infinity, which a title computing 1/0 leaves where
// it was meant to leave a scale. Armed at run time (`touch .../files/trap_inf`),
// so the check costs a load and a compare per 32-bit store.
#ifdef PES_TRAP_INF
extern "C" void pes_trap_inf_store(uint32_t address, uint32_t value);
extern "C" volatile int pes_trap_inf_armed;
#endif

// Intercept every guest stw-family dword store, not only the subset the
// recompiler classifies as MMIO (a store followed by eieio). XMA's command
// window is ordinary mapped memory, and the title also reaches it through
// indexed/update stores that compile to PPC_STORE_U32. The normal guest write
// still happens first; only aligned dwords dispatch a hardware command.
#undef PPC_STORE_U32
#ifdef PES_TRAP_INF
#define PPC_STORE_U32(x, y)                                                 \
    do {                                                                    \
        const uint32_t pes17_ea = (x);                                      \
        const uint32_t pes17_value = (y);                                   \
        if (__builtin_expect(pes_trap_inf_armed &&                          \
                             (pes17_value & 0x7FFFFFFFu) == 0x7F800000u, 0))\
            pes_trap_inf_store(pes17_ea, pes17_value);                      \
        *(volatile uint32_t*)(base + pes17_ea) = __builtin_bswap32(pes17_value); \
        if (PES17_XMA_MMIO_WINDOW(pes17_ea)) {                               \
            if ((pes17_ea & 3u) == 0)                                       \
                pes17_xma_register_store(pes17_ea, pes17_value);            \
            else                                                           \
                pes17_xma_register_store_width(pes17_ea, pes17_value, 4);   \
        }                                                                   \
    } while (0)
#else
#define PPC_STORE_U32(x, y)                                                 \
    do {                                                                    \
        const uint32_t pes17_ea = (x);                                      \
        const uint32_t pes17_value = (y);                                   \
        *(volatile uint32_t*)(base + pes17_ea) = __builtin_bswap32(pes17_value); \
        if (PES17_XMA_MMIO_WINDOW(pes17_ea)) {                               \
            if ((pes17_ea & 3u) == 0)                                       \
                pes17_xma_register_store(pes17_ea, pes17_value);            \
            else                                                           \
                pes17_xma_register_store_width(pes17_ea, pes17_value, 4);   \
        }                                                                   \
    } while (0)
#endif

// The function lookup table sits at guest::kFuncTableBase, not after the image
// where ppc_context.h's PPC_LOOKUP_FUNC looks (that spot is bank memory the
// title needs). ppc_recomp_shared.h's tracing PPC_CALL_INDIRECT_FUNC goes
// through PPC_FUNC_SLOT; ppc_context.h's plain one is only defined when it is
// not defined already.
#define PPC_FUNC_SLOT(b, x)                                                 \
    (*(PPCFunc**)((b) + guest::FunctionSlotOffset(uint32_t(x), uint32_t(PPC_CODE_BASE))))
#ifndef PES17_TRACE_INDIRECT
#define PPC_CALL_INDIRECT_FUNC(x) (PPC_FUNC_SLOT(base, x))(ctx, base)
#endif
