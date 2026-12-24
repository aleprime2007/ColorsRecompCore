// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DOLRECOMP_CPU_H
#define DOLRECOMP_CPU_H

#include "types.h"
// more msvc shit fuck msvc
#if defined(_MSC_VER)
#define GXRUNTIME_ALWAYS_INLINE __forceinline
#define GXRUNTIME_INLINE __forceinline
#define GXRUNTIME_NOINLINE __declspec(noinline)
#define GXRUNTIME_PUBLIC
#define GXRUNTIME_LIKELY(x) (x)
#elif defined(__GNUC__) || defined(__clang__)
#define GXRUNTIME_ALWAYS_INLINE inline __attribute__((always_inline))
#define GXRUNTIME_INLINE inline __attribute__((always_inline))
#define GXRUNTIME_NOINLINE __attribute__((noinline, cold))
#define GXRUNTIME_PUBLIC __attribute__((visibility("default")))
#define GXRUNTIME_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define GXRUNTIME_ALWAYS_INLINE inline
#define GXRUNTIME_INLINE inline
#define GXRUNTIME_NOINLINE
#define GXRUNTIME_PUBLIC
#define GXRUNTIME_LIKELY(x) (x)
#endif

// Minimal CPU support ABI for generated code and CPU tests.
//
// ABI status:
// - Fields up through `ram_size` intentionally mirror DolRecomp's current
//   generated-code CPUState contract.
// - GXRuntime extends that contract only at the tail with `external_pointer`,
//   used as a fast path for host-backed external memory such as locked cache.
// - Do not insert fields into the mirrored prefix without coordinating a
//   generated-code ABI bump with DolRecomp.
// - ABI v2 adds `downcount` at the tail: a guest-cycle charge accumulator.
//   Generated code subtracts each basic block's Gekko cycle cost (mirroring
//   Dolphin's PPCTables costs) at block entry; the embedding environment
//   consumes and resets it (Dolphin chassis: per-dispatch flush into
//   ppc_state.downcount). Hosts that do not meter guest time may ignore it
//   (s64: it cannot wrap in any realistic session).
#define GXRUNTIME_CPU_ABI_VERSION 2u
#define GXRUNTIME_CPU_ABI_DOLRECOMP_PREFIX 1u
#define GXRUNTIME_CPU_ABI_EXTERNAL_POINTER_EXTENSION 1u

#define GC_MAIN_RAM_SIZE    (24 * 1024 * 1024)
#define GC_RAM_BASE         0x80000000u
#define GC_RAM_UNCACHED     0xC0000000u

#define PPC_EXC_PROGRAM        0x00000001u
#define PPC_EXC_DSI            0x00000002u
#define PPC_EXC_ALIGNMENT      0x00000004u
#define PPC_EXC_SYSTEM_CALL    0x00000008u
#define PPC_EXC_MACHINE_CHECK  0x00000010u
#define PPC_EXC_FP_UNAVAILABLE 0x00000020u

#define PPC_PROGRAM_FP        0x00100000u
#define PPC_PROGRAM_ILLEGAL   0x00080000u
#define PPC_PROGRAM_PRIV      0x00040000u
#define PPC_PROGRAM_TRAP      0x00020000u

#define PPC_DSI_EAR_DISABLED  0x00100000u

#define PPC_VECTOR_MACHINE_CHECK  0x00200u
#define PPC_VECTOR_DSI            0x00300u
#define PPC_VECTOR_ALIGNMENT      0x00600u
#define PPC_VECTOR_PROGRAM        0x00700u
#define PPC_VECTOR_FP_UNAVAILABLE 0x00800u
#define PPC_VECTOR_SYSTEM_CALL    0x00C00u

#define PPC_HID2_LSQE   0x80000000u
#define PPC_HID2_PSE    0x20000000u
#define PPC_HID2_LCE    0x10000000u
#define PPC_HID2_DCHERR 0x00800000u
#define PPC_HID2_DCHEE  0x00080000u

#define PPC_BIT(n) (1u << (31u - (n)))
#define PPC_MSR_RFI_MASK 0x87C0FFFFu
#define PPC_MSR_POW PPC_BIT(13)
#define PPC_MSR_ILE PPC_BIT(15)
#define PPC_MSR_EE  PPC_BIT(16)
#define PPC_MSR_PR  PPC_BIT(17)
#define PPC_MSR_FP  PPC_BIT(18)
#define PPC_MSR_ME  PPC_BIT(19)
#define PPC_MSR_FE0 PPC_BIT(20)
#define PPC_MSR_SE  PPC_BIT(21)
#define PPC_MSR_BE  PPC_BIT(22)
#define PPC_MSR_FE1 PPC_BIT(23)
#define PPC_MSR_IP  PPC_BIT(25)
#define PPC_MSR_IR  PPC_BIT(26)
#define PPC_MSR_DR  PPC_BIT(27)
#define PPC_MSR_PM  PPC_BIT(29)
#define PPC_MSR_RI  PPC_BIT(30)
#define PPC_MSR_LE  PPC_BIT(31)

#define PPC_EAR_ENABLE 0x80000000u
#define PPC_SRR1_MACHINE_CHECK_DCBZL PPC_BIT(10)

typedef struct CPUState CPUState;

typedef u64 (*PPCExternalRead)(CPUState* cpu, u32 ea, u8 size);
typedef void (*PPCExternalWrite)(CPUState* cpu, u32 ea, u64 value, u8 size);
typedef u32 (*PPCExternalRead32)(CPUState* cpu, u32 ea, u8 rid);
typedef void (*PPCExternalWrite32)(CPUState* cpu, u32 ea, u32 value, u8 rid);
typedef void* (*PPCExternalPointer)(CPUState* cpu, u32 ea, u32 size);
typedef void (*PPCInstructionFallback)(CPUState* cpu, u32 raw, u32 cia);
typedef bool (*PPCHostCall)(CPUState* cpu, u32 address);

struct CPUState {
    u32 gpr[32];
    f64 fpr[32];
    f64 ps1[32];
    u32 pc;
    u32 lr;
    u32 ctr;
    u32 cr;
    u32 xer;
    u32 fpscr;
    u32 msr;
    u32 srr0;
    u32 srr1;
    u32 dar;
    u32 dsisr;
    u32 ear;
    u32 hid2;
    u64 timebase;
    u32 sr[16];
    u32 gqr[8];
    u32 exception;
    u32 program_exception;
    u32 tlb_last_vps;
    u32 tlb_last_index;
    u32 tlb_invalidate_count;
    u32 external_addr;
    u32 external_value;
    u8 external_rid;
    u8 external_read_count;
    u8 external_write_count;
    u32 reserve_addr;
    bool reserve_valid;
    u32 locked_cache_tag[512];
    bool locked_cache_valid[512];
    PPCExternalRead external_read;
    PPCExternalWrite external_write;
    PPCExternalRead32 external_read32;
    PPCExternalWrite32 external_write32;
    PPCInstructionFallback instruction_fallback;
    PPCHostCall host_call;
    void* external_user_data;

    u8* ram;
    u32 ram_size;
    PPCExternalPointer external_pointer;
    s64 downcount;
    u8* exram;
    u32 exram_size;
};

#include <stdio.h>

typedef void (*PPCMemWriteJournal)(u32 offset, u32 size, void* user);
#if defined(__GNUC__) || defined(__clang__)
#define GXRUNTIME_INTERNAL_VAR __attribute__((visibility("hidden")))
#else
#define GXRUNTIME_INTERNAL_VAR
#endif
extern GXRUNTIME_INTERNAL_VAR PPCMemWriteJournal g_mem_write_journal;
extern GXRUNTIME_INTERNAL_VAR void* g_mem_write_journal_user;
/* Fastmem page table, installed by the embedding module dispatch when the
 * chassis RAM/exram views share Dolphin's physical fastmem reservation.
 * Each u16 entry is the number of valid bytes in that 4 KiB page (4096 for
 * a fully mapped page, 0 for an invalid page). Index encodes bit31 as bit18
 * and ignores bit30, matching the cached/uncached aliases. A zeroed table
 * disables the shortcut and falls back to the generic translation. */
#define PPC_FASTMEM_PAGE_TABLE_ENTRIES (1u << 20)
extern GXRUNTIME_INTERNAL_VAR u16 g_ppc_fastmem_pages[PPC_FASTMEM_PAGE_TABLE_ENTRIES];
void ppc_set_fastmem_arena(u8* ram, u8* exram, u32 ram_size, u32 exram_size);

static GXRUNTIME_NOINLINE u8* get_ram_ptr_slow(CPUState* cpu, u32 addr, u32 size, u32* out_offset) {
    const u32 offset = addr & 0x3FFFFFFFu;
    if ((addr & 0x80000000u) != 0u) {
        if (offset <= cpu->ram_size - size) {
            if (out_offset) *out_offset = offset;
            return cpu->ram + offset;
        }
        if (cpu->exram && offset - 0x10000000u <= cpu->exram_size - size) {
            if (out_offset) *out_offset = (u32)-1;
            if (GXRUNTIME_LIKELY(cpu->exram == cpu->ram + 0x10000000u))
                return cpu->ram + offset;
            return cpu->exram + (offset - 0x10000000u);
        }
    }
    return NULL;
}

static GXRUNTIME_ALWAYS_INLINE bool fastmem_ok(u32 addr, u32 size) {
    return (addr & 0xFFFu) + size <= (u32)g_ppc_fastmem_pages[addr >> 12];
}

static GXRUNTIME_ALWAYS_INLINE u8* get_ram_ptr(CPUState* cpu, u32 addr, u32 size, u32* out_offset) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, size))) {
        const u32 offset = addr & 0x3FFFFFFFu;
        if (out_offset) *out_offset = (offset < 0x10000000u) ? offset : (u32)-1;
        return cpu->ram + offset;
    }
    return get_ram_ptr_slow(cpu, addr, size, out_offset);
}

static GXRUNTIME_NOINLINE u64 mem_read64_slow(CPUState* cpu, u32 addr) {
    u8* ptr = get_ram_ptr_slow(cpu, addr, 8, NULL);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_read) return cpu->external_read(cpu, addr, 8);
        return 0;
    }
    return read_be64(ptr);
}
static GXRUNTIME_ALWAYS_INLINE u64 mem_read64(CPUState* cpu, u32 addr) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 8)))
        return read_be64(cpu->ram + (addr & 0x3FFFFFFFu));
    return mem_read64_slow(cpu, addr);
}
static GXRUNTIME_NOINLINE void mem_write64_slow(CPUState* cpu, u32 addr, u64 value) {
    u32 offset;
    u8* ptr = get_ram_ptr_slow(cpu, addr, 8, &offset);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_write) cpu->external_write(cpu, addr, value, 8);
        return;
    }
    if (!GXRUNTIME_LIKELY(!g_mem_write_journal) && offset != (u32)-1)
        g_mem_write_journal(offset, 8, g_mem_write_journal_user);
    write_be64(ptr, value);
}
static GXRUNTIME_ALWAYS_INLINE void mem_write64(CPUState* cpu, u32 addr, u64 value) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 8) && !g_mem_write_journal)) {
        write_be64(cpu->ram + (addr & 0x3FFFFFFFu), value);
        return;
    }
    mem_write64_slow(cpu, addr, value);
}

static GXRUNTIME_NOINLINE u32 mem_read32_slow(CPUState* cpu, u32 addr) {
    u8* ptr = get_ram_ptr_slow(cpu, addr, 4, NULL);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_read) return (u32)cpu->external_read(cpu, addr, 4);
        return 0;
    }
    return read_be32(ptr);
}
static GXRUNTIME_ALWAYS_INLINE u32 mem_read32(CPUState* cpu, u32 addr) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 4)))
        return read_be32(cpu->ram + (addr & 0x3FFFFFFFu));
    return mem_read32_slow(cpu, addr);
}
static GXRUNTIME_NOINLINE void mem_write32_slow(CPUState* cpu, u32 addr, u32 value) {
    u32 offset;
    u8* ptr = get_ram_ptr_slow(cpu, addr, 4, &offset);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_write) cpu->external_write(cpu, addr, value, 4);
        return;
    }
    if (!GXRUNTIME_LIKELY(!g_mem_write_journal) && offset != (u32)-1)
        g_mem_write_journal(offset, 4, g_mem_write_journal_user);
    write_be32(ptr, value);
}
static GXRUNTIME_ALWAYS_INLINE void mem_write32(CPUState* cpu, u32 addr, u32 value) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 4) && !g_mem_write_journal)) {
        write_be32(cpu->ram + (addr & 0x3FFFFFFFu), value);
        return;
    }
    mem_write32_slow(cpu, addr, value);
}

static GXRUNTIME_NOINLINE u16 mem_read16_slow(CPUState* cpu, u32 addr) {
    u8* ptr = get_ram_ptr_slow(cpu, addr, 2, NULL);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_read) return (u16)cpu->external_read(cpu, addr, 2);
        return 0;
    }
    return read_be16(ptr);
}
static GXRUNTIME_ALWAYS_INLINE u16 mem_read16(CPUState* cpu, u32 addr) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 2)))
        return read_be16(cpu->ram + (addr & 0x3FFFFFFFu));
    return mem_read16_slow(cpu, addr);
}
static GXRUNTIME_NOINLINE void mem_write16_slow(CPUState* cpu, u32 addr, u16 value) {
    u32 offset;
    u8* ptr = get_ram_ptr_slow(cpu, addr, 2, &offset);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_write) cpu->external_write(cpu, addr, value, 2);
        return;
    }
    if (!GXRUNTIME_LIKELY(!g_mem_write_journal) && offset != (u32)-1)
        g_mem_write_journal(offset, 2, g_mem_write_journal_user);
    write_be16(ptr, value);
}
static GXRUNTIME_ALWAYS_INLINE void mem_write16(CPUState* cpu, u32 addr, u16 value) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 2) && !g_mem_write_journal)) {
        write_be16(cpu->ram + (addr & 0x3FFFFFFFu), value);
        return;
    }
    mem_write16_slow(cpu, addr, value);
}

static GXRUNTIME_NOINLINE u8 mem_read8_slow(CPUState* cpu, u32 addr) {
    u8* ptr = get_ram_ptr_slow(cpu, addr, 1, NULL);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_read) return (u8)cpu->external_read(cpu, addr, 1);
        return 0;
    }
    return *ptr;
}
static GXRUNTIME_ALWAYS_INLINE u8 mem_read8(CPUState* cpu, u32 addr) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 1)))
        return ((const GuestMemAccess*)(cpu->ram + (addr & 0x3FFFFFFFu)))->b;
    return mem_read8_slow(cpu, addr);
}
static GXRUNTIME_NOINLINE void mem_write8_slow(CPUState* cpu, u32 addr, u8 value) {
    u32 offset;
    u8* ptr = get_ram_ptr_slow(cpu, addr, 1, &offset);
    if (!GXRUNTIME_LIKELY(ptr != NULL)) {
        if (cpu->external_write) cpu->external_write(cpu, addr, value, 1);
        return;
    }
    if (!GXRUNTIME_LIKELY(!g_mem_write_journal) && offset != (u32)-1)
        g_mem_write_journal(offset, 1, g_mem_write_journal_user);
    *ptr = value;
}
static GXRUNTIME_ALWAYS_INLINE void mem_write8(CPUState* cpu, u32 addr, u8 value) {
    if (GXRUNTIME_LIKELY(fastmem_ok(addr, 1) && !g_mem_write_journal)) {
        ((GuestMemAccess*)(cpu->ram + (addr & 0x3FFFFFFFu)))->b = value;
        return;
    }
    mem_write8_slow(cpu, addr, value);
}

#undef GXRUNTIME_ALWAYS_INLINE

bool cpu_init(CPUState* cpu);
void cpu_free(CPUState* cpu);
void cpu_reset(CPUState* cpu);

f64 ppc_approx_reciprocal(f64 value);
f64 ppc_approx_rsqrt(f64 value);
bool ppc_fres(CPUState* cpu, f64 value, f64* result);
bool ppc_frsqrte(CPUState* cpu, f64 value, f64* result);
void ppc_ps_res(CPUState* cpu, f64 a, f64 b, f64* result_a, f64* result_b);
void ppc_ps_rsqrte(CPUState* cpu, f64 a, f64 b, f64* result_a, f64* result_b);
bool ppc_fma(CPUState* cpu, f64 a, f64 c, f64 b, bool single,
             bool subtract, bool negative, f64* output);
bool ppc_fctiw(CPUState* cpu, f64 value, bool toward_zero, u64* result);

/* Instruction-shaped FP unit mirroring Dolphin's interpreter bit-exactly
 * (Interpreter_FloatingPoint/Paired + Interpreter_FPUtils NI_* semantics:
 * PPC NaN propagation, Force25Bit frC rounding, single-precision Fill of
 * both PS lanes, FPSCR FPRF/FI/FR/exception updates, VE/ZE write gating).
 * Generated code calls these; the register indices select CPUState lanes. */
void ppc_fadds(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fsubs(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fmuls(CPUState* cpu, u8 d, u8 a, u8 c);
void ppc_fdivs(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fadd(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fsub(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fmul(CPUState* cpu, u8 d, u8 a, u8 c);
void ppc_fdiv(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_fmadd_op(CPUState* cpu, u8 d, u8 a, u8 c, u8 b,
                  bool single, bool subtract, bool negative);
void ppc_frsp(CPUState* cpu, u8 d, u8 b);
void ppc_fres_op(CPUState* cpu, u8 d, u8 b);
void ppc_frsqrte_op(CPUState* cpu, u8 d, u8 b);
void ppc_fctiw_op(CPUState* cpu, u8 d, u8 b, bool toward_zero);
void ppc_fcmp(CPUState* cpu, u8 crfd, f64 a, f64 b, bool ordered);
void ppc_ps_add_op(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_ps_sub_op(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_ps_mul_op(CPUState* cpu, u8 d, u8 a, u8 c);
void ppc_ps_div_op(CPUState* cpu, u8 d, u8 a, u8 b);
void ppc_ps_madd_op(CPUState* cpu, u8 d, u8 a, u8 c, u8 b,
                    bool subtract, bool negative);
void ppc_ps_madds0(CPUState* cpu, u8 d, u8 a, u8 c, u8 b);
void ppc_ps_madds1(CPUState* cpu, u8 d, u8 a, u8 c, u8 b);
void ppc_ps_sum0(CPUState* cpu, u8 d, u8 a, u8 c, u8 b);
void ppc_ps_sum1(CPUState* cpu, u8 d, u8 a, u8 c, u8 b);
void ppc_ps_muls0(CPUState* cpu, u8 d, u8 a, u8 c);
void ppc_ps_muls1(CPUState* cpu, u8 d, u8 a, u8 c);
void ppc_ps_res_op(CPUState* cpu, u8 d, u8 b);
void ppc_ps_rsqrte_op(CPUState* cpu, u8 d, u8 b);
/* FP loads/stores with Dolphin's alignment exception + lfs/stfs ConvertTo*
 * bit repack. Return false when an exception was taken (callers skip the
 * update-form RA write-back). */
bool ppc_lfs_op(CPUState* cpu, u8 d, u32 ea, u32 cia);
bool ppc_lfd_op(CPUState* cpu, u8 d, u32 ea, u32 cia);
bool ppc_stfs_op(CPUState* cpu, u8 s, u32 ea, u32 cia);
bool ppc_stfd_op(CPUState* cpu, u8 s, u32 ea, u32 cia);
bool ppc_lwarx_op(CPUState* cpu, u8 d, u32 ea, u32 cia);
void ppc_stwcx_op(CPUState* cpu, u8 s, u32 ea, u32 cia);
/* stswi/stswx store-string: mirrors Dolphin's Helper_StoreString word-based
 * read-modify-write of the head/tail partial words. n = byte count, r =
 * first source GPR (wraps). */
void ppc_stsw(CPUState* cpu, u32 ea, u32 n, u8 r, u32 cia);
/* FPSCR control write (mtfsf/mtfsb/mtfsfi/mcrfs): recompute VX/FEX and re-arm
 * the host FPU rounding/flush mode from RN/NI (Dolphin FPSCRUpdated chain). */
void ppc_fpscr_control_updated(CPUState* cpu);
void ppc_mtfsb0_op(CPUState* cpu, u8 bit);
void ppc_mtfsb1_op(CPUState* cpu, u8 bit);

bool ppc_add_overflowed(u32 a, u32 b, u32 result);
bool ppc_trap_condition(u8 to, u32 a, u32 b);
void ppc_set_xer_ov(CPUState* cpu, bool ov);
void ppc_take_exception(CPUState* cpu, u32 exception, u32 vector, u32 srr0, u32 srr1_info);
void ppc_program_exception(CPUState* cpu, u32 cause, u32 cia);

/* Gekko lazy FP: generated FPU instructions call this first. Returns true
 * when MSR[FP] is set; otherwise raises the FP-unavailable exception (srr0 =
 * cia so the instruction retries after the OS restores the FP context) and
 * returns false. ppc_lazy_fp_set_enabled(false) restores the historical
 * execute-regardless behavior for hosts that eagerly restore FP state
 * themselves (StrikersRecomp standalone; see recomp-codegen.md Lazy FPU). */
bool ppc_fp_available(CPUState* cpu, u32 cia);
void ppc_lazy_fp_set_enabled(bool enabled);
extern GXRUNTIME_INTERNAL_VAR bool g_ppc_lazy_fp_enabled;
void ppc_fallback_instruction(CPUState* cpu, u32 raw, u32 cia);
bool ppc_host_call(CPUState* cpu, u32 address);
void ppc_system_call_exception(CPUState* cpu, u32 cia);
void ppc_dsi_exception(CPUState* cpu, u32 ea, u32 cia, u32 dsisr);
void ppc_alignment_exception(CPUState* cpu, u32 ea, u32 cia);
u32 ppc_mftb(CPUState* cpu, u16 tbr, u32 cia);
void ppc_rfi(CPUState* cpu, u32 cia);
void ppc_dcbz_l(CPUState* cpu, u32 ea, u32 cia);
bool ppc_psq_load(CPUState* cpu, u8 frD, u32 ea, bool w, u8 gqr, bool indexed, u32 cia);
bool ppc_psq_store(CPUState* cpu, u8 frS, u32 ea, bool w, u8 gqr, bool indexed, u32 cia);
u32 ppc_eciwx(CPUState* cpu, u32 ea, u32 cia);
void ppc_ecowx(CPUState* cpu, u32 ea, u32 value, u32 cia);
void ppc_tlbie(CPUState* cpu, u32 ea, u32 cia);
void ppc_fpscr_updated(CPUState* cpu);
void ppc_memory_fence(void);

/* DolRecomp output calls the *_inline spelling for these three helpers.  The
 * implementations live in cpu.c; forwarding keeps older generated code
 * compiling against this runtime without changing semantics. */
static GXRUNTIME_INLINE bool ppc_fp_available_inline(CPUState* cpu, u32 cia) {
    if (GXRUNTIME_LIKELY((cpu->msr & PPC_MSR_FP) != 0u || !g_ppc_lazy_fp_enabled))
        return true;
    return ppc_fp_available(cpu, cia);
}

static inline f64 ppc_psq_load_f32_hdr(u32 bits) {
    const u32 a = bits & 0x7FFFFFFFu;
    if (GXRUNTIME_LIKELY(a - 0x7F800001u > 0x003FFFFEu))
        return (f64)f32_value(bits);
    return f64_value(convert_to_double(bits));
}

static GXRUNTIME_INLINE bool ppc_psq_load_inline(CPUState* cpu, u8 frD, u32 ea, bool w,
                                       u8 gqr_index, bool indexed, u32 cia) {
    if (GXRUNTIME_LIKELY(!indexed && (cpu->hid2 & PPC_HID2_LSQE) != 0u)) {
        const u32 gqr = cpu->gqr[gqr_index & 7u];
        if (GXRUNTIME_LIKELY((u8)((gqr >> 16) & 7u) == 0u)) {
            const u32 _off = ea & 0x3FFFFFFFu;
            const u32 _sz = w ? 4u : 8u;
            if (GXRUNTIME_LIKELY(fastmem_ok(ea, _sz))) {
                u8* ptr = cpu->ram + _off;
                cpu->fpr[frD] = ppc_psq_load_f32_hdr(read_be32(ptr));
                cpu->ps1[frD] = w ? 1.0 : ppc_psq_load_f32_hdr(read_be32(ptr + 4u));
                return true;
            }
        }
    }
    return ppc_psq_load(cpu, frD, ea, w, gqr_index, indexed, cia);
}

static GXRUNTIME_INLINE bool ppc_psq_store_inline(CPUState* cpu, u8 frS, u32 ea, bool w,
                                        u8 gqr_index, bool indexed, u32 cia) {
    if (GXRUNTIME_LIKELY(!g_mem_write_journal && !indexed &&
                         (cpu->hid2 & PPC_HID2_LSQE) != 0u)) {
        const u32 gqr = cpu->gqr[gqr_index & 7u];
        if (GXRUNTIME_LIKELY((gqr & 7u) == 0u)) {
            const u32 _off = ea & 0x3FFFFFFFu;
            const u32 _sz = w ? 4u : 8u;
            if (GXRUNTIME_LIKELY(fastmem_ok(ea, _sz))) {
                u8* ptr = cpu->ram + _off;
                write_be32(ptr, convert_to_single_ftz(f64_bits(cpu->fpr[frS])));
                if (!w)
                    write_be32(ptr + 4u, convert_to_single_ftz(f64_bits(cpu->ps1[frS])));
                return true;
            }
        }
    }
    return ppc_psq_store(cpu, frS, ea, w, gqr_index, indexed, cia);
}

#endif /* DOLRECOMP_CPU_H */
