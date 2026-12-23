#if defined(__GNUC__) || defined(__clang__)
#define PPC_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define PPC_LIKELY(x) (x)
#endif
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <stdatomic.h>
#endif

/* --- Chassis lockstep journal (debug-only, NOT part of the CPU ABI) ---------
 * Optional callback fired just before every committed RAM write. The
 * dolphin-chassis differential ("lockstep") harness installs it to snapshot
 * pre-images, so it can restore a pre-block memory view before re-running a
 * block on Dolphin's interpreter (correct read-modify-write comparison).
 * NULL and zero-cost unless installed; the chassis resolves the setter by name
 * via dlsym, so its absence simply disables lockstep. `offset` is the RAM byte
 * offset (into cpu->ram) about to be written, `size` the width in bytes. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
PPCMemWriteJournal g_mem_write_journal = NULL;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
u16 g_ppc_fastmem_pages[PPC_FASTMEM_PAGE_TABLE_ENTRIES];
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
static u8* s_fastmem_ram_cached = NULL;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
static u8* s_fastmem_exram_cached = NULL;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
static u32 s_fastmem_ram_size = 0;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
static u32 s_fastmem_exram_size = 0;

void ppc_set_fastmem_arena(u8* ram, u8* exram, u32 ram_size, u32 exram_size) {
    const bool arena = exram == ram + 0x10000000u;
    const u32 rs = arena ? ram_size : 0u;
    const u32 xs = arena ? exram_size : 0u;
    if (s_fastmem_ram_cached == ram && s_fastmem_exram_cached == exram &&
        s_fastmem_ram_size == rs && s_fastmem_exram_size == xs)
        return;
    s_fastmem_ram_cached = ram;
    s_fastmem_exram_cached = exram;
    s_fastmem_ram_size = rs;
    s_fastmem_exram_size = xs;
    memset(g_ppc_fastmem_pages, 0, sizeof(g_ppc_fastmem_pages));
    if (!arena)
        return;
    const u32 pages1 = ram_size >> 12;
    const u32 pages2 = exram_size >> 12;
    /* Direct address>>12 table: cached and uncached aliases in 0x8/0xC and 0x9/0xD. */
    for (u32 i = 0; i < pages1; ++i) {
        g_ppc_fastmem_pages[0x80000u + i] = 4096u;
        g_ppc_fastmem_pages[0xC0000u + i] = 4096u;
    }
    for (u32 i = 0; i < pages2; ++i) {
        g_ppc_fastmem_pages[0x90000u + i] = 4096u;
        g_ppc_fastmem_pages[0xD0000u + i] = 4096u;
    }
}
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
void* g_mem_write_journal_user = NULL;
GXRUNTIME_PUBLIC void ppc_set_mem_write_journal(PPCMemWriteJournal fn, void* user) {
    g_mem_write_journal = fn;
    g_mem_write_journal_user = user;
}

bool cpu_init(CPUState* cpu) {
    memset(cpu, 0, sizeof(*cpu));

    cpu->ram_size = GC_MAIN_RAM_SIZE;
    cpu->ram = (u8*)calloc(1, cpu->ram_size);
    if (!cpu->ram) {
        fprintf(stderr, "error: failed to allocate %u bytes for RAM\n", cpu->ram_size);
        return false;
    }

    return true;
}

void cpu_free(CPUState* cpu) {
    if (cpu->ram) {
        free(cpu->ram);
        cpu->ram = NULL;
    }
}

void cpu_reset(CPUState* cpu) {
    u8* ram = cpu->ram;
    u32 ram_size = cpu->ram_size;
    PPCExternalRead external_read = cpu->external_read;
    PPCExternalWrite external_write = cpu->external_write;
    PPCExternalRead32 external_read32 = cpu->external_read32;
    PPCExternalWrite32 external_write32 = cpu->external_write32;
    PPCInstructionFallback instruction_fallback = cpu->instruction_fallback;
    PPCHostCall host_call = cpu->host_call;
    PPCExternalPointer external_pointer = cpu->external_pointer;
    void* external_user_data = cpu->external_user_data;
    u8* exram = cpu->exram;
    u32 exram_size = cpu->exram_size;

    memset(cpu, 0, sizeof(*cpu));
    cpu->ram = ram;
    cpu->ram_size = ram_size;
    cpu->external_read = external_read;
    cpu->external_write = external_write;
    cpu->external_read32 = external_read32;
    cpu->external_write32 = external_write32;
    cpu->instruction_fallback = instruction_fallback;
    cpu->host_call = host_call;
    cpu->external_pointer = external_pointer;
    cpu->external_user_data = external_user_data;
    cpu->exram = exram;
    cpu->exram_size = exram_size;

    if (cpu->ram)
        memset(cpu->ram, 0, cpu->ram_size);
}

static u32 exception_vector_address(u32 msr, u32 vector) {

    return ((msr & PPC_MSR_IP) ? 0xFFF00000u : 0u) + vector;
}

static u32 exception_msr(u32 old_msr, u32 exception) {
    u32 clear = PPC_MSR_POW | PPC_MSR_EE | PPC_MSR_PR | PPC_MSR_FP |
                PPC_MSR_FE0 | PPC_MSR_SE | PPC_MSR_BE | PPC_MSR_FE1 |
                PPC_MSR_IR | PPC_MSR_DR | PPC_MSR_PM | PPC_MSR_RI |
                PPC_MSR_LE;
    if (exception & PPC_EXC_MACHINE_CHECK)
        clear |= PPC_MSR_ME;

    u32 next = old_msr & ~clear;
    if (old_msr & PPC_MSR_ILE)
        next |= PPC_MSR_LE;
    return next;
}

bool ppc_add_overflowed(u32 a, u32 b, u32 result) {
    return (((a ^ result) & (b ^ result)) >> 31) != 0;
}

void ppc_set_xer_ov(CPUState* cpu, bool ov) {
    cpu->xer = (cpu->xer & ~0x40000000u) | (ov ? 0x40000000u : 0u);
    if (ov)
        cpu->xer |= 0x80000000u;
}

void ppc_take_exception(CPUState* cpu, u32 exception, u32 vector, u32 srr0, u32 srr1_info) {
    u32 old_msr = cpu->msr;
    cpu->srr0 = srr0;
    cpu->srr1 = (old_msr & PPC_MSR_RFI_MASK) | srr1_info;
    cpu->exception |= exception;
    cpu->msr = exception_msr(old_msr, exception);
    cpu->pc = exception_vector_address(cpu->msr, vector);
}

void ppc_program_exception(CPUState* cpu, u32 cause, u32 cia) {
    cpu->program_exception |= cause;
    ppc_take_exception(cpu, PPC_EXC_PROGRAM, PPC_VECTOR_PROGRAM, cia, cause);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
bool g_ppc_lazy_fp_enabled = true;

void ppc_lazy_fp_set_enabled(bool enabled) {
    g_ppc_lazy_fp_enabled = enabled;
}

bool ppc_fp_available(CPUState* cpu, u32 cia) {
    if (cpu->msr & PPC_MSR_FP)
        return true;
    if (!g_ppc_lazy_fp_enabled)
        return true;
    ppc_take_exception(cpu, PPC_EXC_FP_UNAVAILABLE, PPC_VECTOR_FP_UNAVAILABLE, cia, 0);
    return false;
}

void ppc_fallback_instruction(CPUState* cpu, u32 raw, u32 cia) {
    // dcbf/dcbst/dcbi are no-ops with dcache emulation off (the default), but
    // streaming code issues them thousands of times per frame.  Handle them
    // here without crossing into the chassis hook; keep the hook path for
    // lockstep journaling and enabled dcache emulation.
    if (!g_mem_write_journal && (raw >> 26) == 31u) {
        const u32 xo = (raw >> 1) & 0x3FFu;
        if (xo == 54u || xo == 86u || (xo == 470u && (cpu->msr & PPC_MSR_PR) == 0)) {
            cpu->downcount -= 5;
            cpu->pc = cia + 4u;
            return;
        }
    }
    if (cpu->instruction_fallback) {
        cpu->instruction_fallback(cpu, raw, cia);
        return;
    }

    ppc_program_exception(cpu, PPC_PROGRAM_ILLEGAL, cia);
}

bool ppc_host_call(CPUState* cpu, u32 address) {
    return cpu->host_call ? cpu->host_call(cpu, address) : false;
}

void ppc_system_call_exception(CPUState* cpu, u32 cia) {
    ppc_take_exception(cpu, PPC_EXC_SYSTEM_CALL, PPC_VECTOR_SYSTEM_CALL, cia + 4u, 0);
}

void ppc_dsi_exception(CPUState* cpu, u32 ea, u32 cia, u32 dsisr) {
    cpu->dar = ea;
    cpu->dsisr = dsisr;
    ppc_take_exception(cpu, PPC_EXC_DSI, PPC_VECTOR_DSI, cia, 0);
}

void ppc_alignment_exception(CPUState* cpu, u32 ea, u32 cia) {
    cpu->dar = ea;
    ppc_take_exception(cpu, PPC_EXC_ALIGNMENT, PPC_VECTOR_ALIGNMENT, cia, 0);
}

u32 ppc_mftb(CPUState* cpu, u16 tbr, u32 cia) {
    if (tbr == 268)
        return (u32)cpu->timebase;
    if (tbr == 269)
        return (u32)(cpu->timebase >> 32);

    ppc_program_exception(cpu, PPC_PROGRAM_ILLEGAL, cia);
    return 0;
}
#if defined(__GNUC__) || defined(__clang__)
#define PPC_PSQ_INLINE static inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define PPC_PSQ_INLINE static __forceinline
#else
#define PPC_PSQ_INLINE static inline
#endif

PPC_PSQ_INLINE u8* psq_fast_ptr(CPUState* cpu, u32 addr, u32 size) {
    const u32 masked = addr & ~0x40000000u;
    if (masked & 0x10000000u) {
        const u32 off = masked - 0x90000000u;
        if (off + size <= cpu->exram_size)
            return cpu->exram + off;
        return NULL;
    }
    const u32 off = masked - 0x80000000u;
    if (off + size <= cpu->ram_size)
        return cpu->ram + off;
    return NULL;
}

PPC_PSQ_INLINE u32 psq_mem_read32(CPUState* cpu, u32 addr) {
    u8* ptr = psq_fast_ptr(cpu, addr, 4u);
    return ptr ? read_be32(ptr) : mem_read32(cpu, addr);
}

PPC_PSQ_INLINE u16 psq_mem_read16(CPUState* cpu, u32 addr) {
    u8* ptr = psq_fast_ptr(cpu, addr, 2u);
    return ptr ? read_be16(ptr) : mem_read16(cpu, addr);
}

PPC_PSQ_INLINE u8 psq_mem_read8(CPUState* cpu, u32 addr) {
    u8* ptr = psq_fast_ptr(cpu, addr, 1u);
    return ptr ? *ptr : mem_read8(cpu, addr);
}

PPC_PSQ_INLINE void psq_mem_write32(CPUState* cpu, u32 addr, u32 value) {
    u8* ptr = g_mem_write_journal ? NULL : psq_fast_ptr(cpu, addr, 4u);
    if (ptr)
        write_be32(ptr, value);
    else
        mem_write32(cpu, addr, value);
}

PPC_PSQ_INLINE void psq_mem_write16(CPUState* cpu, u32 addr, u16 value) {
    u8* ptr = g_mem_write_journal ? NULL : psq_fast_ptr(cpu, addr, 2u);
    if (ptr)
        write_be16(ptr, value);
    else
        mem_write16(cpu, addr, value);
}

PPC_PSQ_INLINE void psq_mem_write8(CPUState* cpu, u32 addr, u8 value) {
    u8* ptr = g_mem_write_journal ? NULL : psq_fast_ptr(cpu, addr, 1u);
    if (ptr)
        *ptr = value;
    else
        mem_write8(cpu, addr, value);
}

PPC_PSQ_INLINE s32 gqr_scale(u32 value) {
    return sign_extend(value & 0x3Fu, 6);
}

/* Indexed by the low three GQR type bits. */
static const u8 s_psq_type_size[8] = {4, 0, 0, 0, 1, 2, 1, 2};

/* Exact 2^scale without a libm call.  GQR scales are six-bit signed, so every
 * result lies inside the normal float/double exponent range. */
PPC_PSQ_INLINE f32 psq_scale_f32(s32 scale) {
    return f32_value((u32)(scale + 127) << 23);
}

PPC_PSQ_INLINE f64 psq_scale_f64(s32 scale) {
    return f64_value((u64)(scale + 1023) << 52);
}

/* Quantized load/store semantics mirror Dolphin's interpreter (the chassis
 * lockstep oracle) exactly:
 *  - psq_l/psq_st (non-indexed) require only HID2.LSQE; the indexed forms
 *    are never gated. PSE is not checked, and no alignment exceptions are
 *    raised (unaligned accesses go straight to memory).
 *  - Invalid GQR types 1-3 load 0.0 into both lanes and store nothing.
 *  - Dequantization: f32(int) * f32 power-of-two, rounded once to f32.
 *  - Quantization: round the lane to f32 first, multiply by the f32
 *    power-of-two scale, clamp in f32, truncate. NaN quantizes to 0
 *    (matching SType(NaN-after-clamp) in release Dolphin on arm64). */
PPC_PSQ_INLINE f64 psq_dequant(f64 value, s32 scale) {
    if (scale == 0)
        return (f64)(f32)value;
    return (f64)(f32)(value * psq_scale_f64(-scale));
}

PPC_PSQ_INLINE f64 psq_load_f32_bits(u32 bits) {
    const u32 exponent = (bits >> 23) & 0xFFu;
    // Normal single values convert exactly with the host conversion; keep the
    // software path for zero/subnormal/NaN/infinity edge cases.
    if (PPC_LIKELY(exponent != 0u && exponent != 0xFFu))
        return (f64)f32_value(bits);
    return f64_value(convert_to_double(bits));
}

PPC_PSQ_INLINE f64 psq_load_f32(CPUState* cpu, u32 ea) {
    return psq_load_f32_bits(psq_mem_read32(cpu, ea));
}

PPC_PSQ_INLINE f64 psq_load_value(CPUState* cpu, u32 ea, u8 type, s32 scale) {
    switch (type) {
    case 0:
        return psq_load_f32(cpu, ea);
    case 4:
        return psq_dequant((f64)psq_mem_read8(cpu, ea), scale);
    case 5:
        return psq_dequant((f64)psq_mem_read16(cpu, ea), scale);
    case 6:
        return psq_dequant((f64)(s8)psq_mem_read8(cpu, ea), scale);
    case 7:
        return psq_dequant((f64)(s16)psq_mem_read16(cpu, ea), scale);
    default:
        return 0.0;
    }
}

PPC_PSQ_INLINE s64 psq_quantize_int(f64 value, f32 multiplier, s64 min_value, s64 max_value) {
    f32 conv = (f32)value * multiplier;
    if (isnan(conv))
        return 0;
    if (conv <= (f32)min_value)
        return min_value;
    if (conv >= (f32)max_value)
        return max_value;
    return (s64)conv;
}

/* Store both lanes under one type dispatch, so the GQR switch, the scale
 * multiplier and the min/max constants are resolved once per instruction
 * instead of once per lane. */
PPC_PSQ_INLINE void psq_store_pair(CPUState* cpu, u32 ea, u8 type, s32 scale, f64 lane0,
                                   f64 lane1, bool w) {
    switch (type) {
    case 0:
        psq_mem_write32(cpu, ea, convert_to_single_ftz(f64_bits(lane0)));
        if (!w)
            psq_mem_write32(cpu, ea + 4u, convert_to_single_ftz(f64_bits(lane1)));
        break;
    case 4: {
        const f32 multiplier = psq_scale_f32(scale);
        psq_mem_write8(cpu, ea, (u8)psq_quantize_int(lane0, multiplier, 0, 255));
        if (!w)
            psq_mem_write8(cpu, ea + 1u, (u8)psq_quantize_int(lane1, multiplier, 0, 255));
        break;
    }
    case 5: {
        const f32 multiplier = psq_scale_f32(scale);
        psq_mem_write16(cpu, ea, (u16)psq_quantize_int(lane0, multiplier, 0, 65535));
        if (!w)
            psq_mem_write16(cpu, ea + 2u, (u16)psq_quantize_int(lane1, multiplier, 0, 65535));
        break;
    }
    case 6: {
        const f32 multiplier = psq_scale_f32(scale);
        psq_mem_write8(cpu, ea, (u8)(s8)psq_quantize_int(lane0, multiplier, -128, 127));
        if (!w)
            psq_mem_write8(cpu, ea + 1u, (u8)(s8)psq_quantize_int(lane1, multiplier, -128, 127));
        break;
    }
    case 7: {
        const f32 multiplier = psq_scale_f32(scale);
        psq_mem_write16(cpu, ea, (u16)(s16)psq_quantize_int(lane0, multiplier, -32768, 32767));
        if (!w)
            psq_mem_write16(cpu, ea + 2u,
                        (u16)(s16)psq_quantize_int(lane1, multiplier, -32768, 32767));
        break;
    }
    }
}

PPC_PSQ_INLINE bool psq_check_enabled(CPUState* cpu, bool indexed, u32 cia) {
    if (!indexed && (cpu->hid2 & PPC_HID2_LSQE) == 0) {
        ppc_program_exception(cpu, PPC_PROGRAM_ILLEGAL, cia);
        return false;
    }
    return true;
}

bool ppc_psq_load(CPUState* cpu, u8 frD, u32 ea, bool w, u8 gqr_index, bool indexed, u32 cia) {
    if (!psq_check_enabled(cpu, indexed, cia))
        return false;

    u32 gqr = cpu->gqr[gqr_index & 7u];
    u8 type = (u8)((gqr >> 16) & 7u);
    if (PPC_LIKELY(type == 0u)) {
        // Common float GQR: translate both lanes in one RAM lookup.
        u8* ptr = psq_fast_ptr(cpu, ea, w ? 4u : 8u);
        if (PPC_LIKELY(ptr != NULL)) {
            cpu->fpr[frD] = psq_load_f32_bits(read_be32(ptr));
            cpu->ps1[frD] = w ? 1.0 : psq_load_f32_bits(read_be32(ptr + 4u));
        } else {
            cpu->fpr[frD] = psq_load_f32(cpu, ea);
            cpu->ps1[frD] = w ? 1.0 : psq_load_f32(cpu, ea + 4u);
        }
        return true;
    }
    s32 scale = gqr_scale(gqr >> 24);
    u32 size = s_psq_type_size[type];
    if (size == 0) { /* invalid GQR type: both lanes read as 0.0 */
        cpu->fpr[frD] = 0.0;
        cpu->ps1[frD] = 0.0;
        return true;
    }
    // Quantized load: resolve both lanes with one address translation.
    u8* ptr = psq_fast_ptr(cpu, ea, size * (w ? 1u : 2u));
    if (PPC_LIKELY(ptr != NULL)) {
        f64 lane0, lane1 = 1.0;
        switch (type) {
        case 4: lane0 = psq_dequant((f64)ptr[0], scale); if (!w) lane1 = psq_dequant((f64)ptr[1], scale); break;
        case 5: lane0 = psq_dequant((f64)read_be16(ptr), scale); if (!w) lane1 = psq_dequant((f64)read_be16(ptr + 2u), scale); break;
        case 6: lane0 = psq_dequant((f64)(s8)ptr[0], scale); if (!w) lane1 = psq_dequant((f64)(s8)ptr[1], scale); break;
        default: lane0 = psq_dequant((f64)(s16)read_be16(ptr), scale); if (!w) lane1 = psq_dequant((f64)(s16)read_be16(ptr + 2u), scale); break;
        }
        cpu->fpr[frD] = lane0;
        cpu->ps1[frD] = lane1;
        return true;
    }
    cpu->fpr[frD] = psq_load_value(cpu, ea, type, scale);
    cpu->ps1[frD] = w ? 1.0 : psq_load_value(cpu, ea + size, type, scale);
    return true;
}

bool ppc_psq_store(CPUState* cpu, u8 frS, u32 ea, bool w, u8 gqr_index, bool indexed, u32 cia) {
    if (!psq_check_enabled(cpu, indexed, cia))
        return false;

    u32 gqr = cpu->gqr[gqr_index & 7u];
    u8 type = (u8)(gqr & 7u);
    if (PPC_LIKELY(type == 0u)) {
        u8* ptr = g_mem_write_journal ? NULL : psq_fast_ptr(cpu, ea, w ? 4u : 8u);
        if (PPC_LIKELY(ptr != NULL)) {
            write_be32(ptr, convert_to_single_ftz(f64_bits(cpu->fpr[frS])));
            if (!w)
                write_be32(ptr + 4u, convert_to_single_ftz(f64_bits(cpu->ps1[frS])));
        } else {
            psq_mem_write32(cpu, ea, convert_to_single_ftz(f64_bits(cpu->fpr[frS])));
            if (!w)
                psq_mem_write32(cpu, ea + 4u, convert_to_single_ftz(f64_bits(cpu->ps1[frS])));
        }
        return true;
    }
    u32 size = s_psq_type_size[type];
    if (size == 0) /* invalid GQR type: nothing is stored */
        return true;
    if (PPC_LIKELY(!g_mem_write_journal)) {
        u8* ptr = psq_fast_ptr(cpu, ea, size * (w ? 1u : 2u));
        if (PPC_LIKELY(ptr != NULL)) {
            const s32 scale = gqr_scale(gqr >> 8);
            const f32 multiplier = psq_scale_f32(scale);
            for (u32 i = 0; i < (w ? 1u : 2u); ++i) {
                const f64 lane = i == 0 ? cpu->fpr[frS] : cpu->ps1[frS];
                s64 q;
                if (type == 4u)
                    q = psq_quantize_int(lane, multiplier, 0, 255);
                else if (type == 5u)
                    q = psq_quantize_int(lane, multiplier, 0, 65535);
                else if (type == 6u)
                    q = psq_quantize_int(lane, multiplier, -128, 127);
                else
                    q = psq_quantize_int(lane, multiplier, -32768, 32767);
                u8* dst = ptr + i * size;
                if (size == 1u)
                    *dst = (u8)q;
                else
                    write_be16(dst, (u16)q);
            }
            return true;
        }
    }
    const s32 scale = gqr_scale(gqr >> 8);
    psq_store_pair(cpu, ea, type, scale, cpu->fpr[frS], cpu->ps1[frS], w);
    return true;
}

#undef PPC_PSQ_INLINE

void ppc_rfi(CPUState* cpu, u32 cia) {
    if (cpu->msr & PPC_MSR_PR) {
        ppc_program_exception(cpu, PPC_PROGRAM_PRIV, cia);
        return;
    }

    cpu->msr = (cpu->msr & ~PPC_MSR_RFI_MASK) | (cpu->srr1 & PPC_MSR_RFI_MASK);
    cpu->msr &= ~PPC_MSR_POW;
    cpu->pc = cpu->srr0 & ~3u;
}

void ppc_dcbz_l(CPUState* cpu, u32 ea, u32 cia) {
    if (cpu->msr & PPC_MSR_PR) {
        ppc_program_exception(cpu, PPC_PROGRAM_PRIV, cia);
        return;
    }

    if ((cpu->hid2 & PPC_HID2_LCE) == 0) {
        ppc_program_exception(cpu, PPC_PROGRAM_ILLEGAL, cia);
        return;
    }

    u32 block = ea & ~31u;
    u32 slot = (block >> 5) & 511u;
    bool hit = cpu->locked_cache_valid[slot] && cpu->locked_cache_tag[slot] == block;
    bool first_hit_error = hit && (cpu->hid2 & PPC_HID2_DCHERR) == 0;

    if (hit) {
        cpu->hid2 |= PPC_HID2_DCHERR;
        if (first_hit_error && (cpu->hid2 & PPC_HID2_DCHEE) &&
            (cpu->msr & PPC_MSR_EE) && (cpu->msr & PPC_MSR_ME)) {
            ppc_take_exception(cpu, PPC_EXC_MACHINE_CHECK, PPC_VECTOR_MACHINE_CHECK,
                               cia, PPC_SRR1_MACHINE_CHECK_DCBZL);
        }
    } else {
        cpu->locked_cache_valid[slot] = true;
        cpu->locked_cache_tag[slot] = block;
    }

    for (u32 i = 0; i < 32; i += 4)
        mem_write32(cpu, block + i, 0);
}

u32 ppc_eciwx(CPUState* cpu, u32 ea, u32 cia) {
    if ((cpu->ear & PPC_EAR_ENABLE) == 0) {
        ppc_dsi_exception(cpu, ea, cia, PPC_DSI_EAR_DISABLED);
        return 0;
    }

    if ((ea & 3u) != 0) {
        ppc_alignment_exception(cpu, ea, cia);
        return 0;
    }

    u8 rid = (u8)(cpu->ear & 0xFu);
    cpu->external_addr = ea;
    cpu->external_rid = rid;
    cpu->external_read_count++;
    if (cpu->external_read32)
        return cpu->external_read32(cpu, ea, rid);
    return 0;
}

void ppc_ecowx(CPUState* cpu, u32 ea, u32 value, u32 cia) {
    if ((cpu->ear & PPC_EAR_ENABLE) == 0) {
        ppc_dsi_exception(cpu, ea, cia, PPC_DSI_EAR_DISABLED);
        return;
    }

    if ((ea & 3u) != 0) {
        ppc_alignment_exception(cpu, ea, cia);
        return;
    }

    u8 rid = (u8)(cpu->ear & 0xFu);
    cpu->external_addr = ea;
    cpu->external_value = value;
    cpu->external_rid = rid;
    cpu->external_write_count++;
    if (cpu->external_write32)
        cpu->external_write32(cpu, ea, value, rid);
}

void ppc_tlbie(CPUState* cpu, u32 ea, u32 cia) {
    if (cpu->msr & PPC_MSR_PR) {
        ppc_program_exception(cpu, PPC_PROGRAM_PRIV, cia);
        return;
    }

    cpu->tlb_last_vps = (ea >> 12) & 0xFFFFu;
    cpu->tlb_last_index = (ea >> 12) & 0x3Fu;
    cpu->tlb_invalidate_count++;
}

bool ppc_trap_condition(u8 to, u32 a, u32 b) {
    s32 sa = (s32)a;
    s32 sb = (s32)b;

    return ((sa < sb) && (to & 0x10u)) ||
           ((sa > sb) && (to & 0x08u)) ||
           ((sa == sb) && (to & 0x04u)) ||
           ((a < b) && (to & 0x02u)) ||
           ((a > b) && (to & 0x01u));
}
