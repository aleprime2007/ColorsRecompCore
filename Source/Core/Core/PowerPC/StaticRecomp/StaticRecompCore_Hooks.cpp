// RecompCore: StaticRecomp CPU core - Memory and instruction fallback HLE hooks.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/PowerPC/StaticRecomp/StaticRecompCore.h"
#include "Core/System.h"
#include "Core/PowerPC/MMU.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/PowerPC/JitInterface.h"
#include "Core/PowerPC/Interpreter/Interpreter.h"
#include "Core/PowerPC/StaticRecomp/StaticRecompLockstep.h"
#include "Core/HW/GPFifo.h"
#include "Common/Logging/Log.h"
#include "Common/Swap.h"

#include <cstring>

namespace
{
constexpr u32 LOCKED_CACHE_BASE = 0xE0000000u;
}

u64 StaticRecompCore::HookExternalRead(CPUState* cpu, u32 ea, u8 size)
{
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  {
    auto& power_pc = core->m_system.GetPowerPC();
    auto& ppc_state = power_pc.GetPPCState();
    if (ppc_state.msr.Hex != cpu->msr)
    {
      ppc_state.msr.Hex = cpu->msr;
      power_pc.MSRUpdated();
    }
  }
  auto& mmu = core->m_system.GetMMU();
  u64 value;
  switch (size)
  {
  case 1:
    value = mmu.Read<u8>(ea);
    break;
  case 2:
    value = mmu.Read<u16>(ea);
    break;
  case 4:
    value = mmu.Read<u32>(ea);
    break;
  case 8:
    value = mmu.Read<u64>(ea);
    break;
  default:
    ERROR_LOG_FMT(POWERPC, "StaticRecomp: external read of bad size {} at 0x{:08X}", size, ea);
    return 0;
  }
  if (core->m_lockstep_verifier->m_ls_journaling &&
      StaticRecompLockstep::LsHwAccessInScope(mmu, ea))
  {
    core->m_lockstep_verifier->m_journal.native_reads.push_back({ea, static_cast<u32>(value), size});
  }
  return value;
}

void StaticRecompCore::HookExternalWrite(CPUState* cpu, u32 ea, u64 value, u8 size)
{
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);

  // Gather-pipe fast path: stores to the write-gather pipe page at effective
  // 0xCC008000 go straight to GPFifo, mirroring the MMU's masked-write
  // special case without an MMU round trip. Keying on the effective page is
  // the same shortcut Dolphin's JITs take (optimizeGatherPipe). GPFifo
  // maintains ppc_state.gather_pipe_ptr internally.
  if ((ea & 0xFFFFF000) == 0xCC008000u)
  {
    if (core->m_lockstep_verifier->m_ls_journaling)
      core->m_lockstep_verifier->m_journal.native_mmio.push_back({ea, static_cast<u32>(value), size});
    auto& ppc_state = core->m_system.GetPowerPC().GetPPCState();
    u8* const pipe = ppc_state.gather_pipe_ptr;
    switch (size)
    {
    case 1:
      *pipe = static_cast<u8>(value);
      ppc_state.gather_pipe_ptr = pipe + 1;
      break;
    case 2:
    {
      const u16 swapped = Common::swap16(static_cast<u16>(value));
      std::memcpy(pipe, &swapped, sizeof(swapped));
      ppc_state.gather_pipe_ptr = pipe + 2;
      break;
    }
    case 4:
    {
      const u32 swapped = Common::swap32(static_cast<u32>(value));
      std::memcpy(pipe, &swapped, sizeof(swapped));
      ppc_state.gather_pipe_ptr = pipe + 4;
      break;
    }
    default:
      for (u32 i = size * 8u; i > 0;)
      {
        i -= 8;
        *ppc_state.gather_pipe_ptr++ = static_cast<u8>(value >> i);
      }
      break;
    }
    if (static_cast<size_t>(ppc_state.gather_pipe_ptr - ppc_state.gather_pipe_base_ptr) >=
        GPFifo::GATHER_PIPE_SIZE)
    {
      core->m_system.GetGPFifo().UpdateGatherPipe();
      if (!core->m_module_active)
      {
        core->m_system.GetJitInterface().CompileExceptionCheck(
            JitInterface::ExceptionType::FIFOWrite);
      }
    }
    return;
  }

  {
    auto& power_pc = core->m_system.GetPowerPC();
    auto& ppc_state = power_pc.GetPPCState();
    if (ppc_state.msr.Hex != cpu->msr)
    {
      ppc_state.msr.Hex = cpu->msr;
      power_pc.MSRUpdated();
    }
  }
  auto& mmu = core->m_system.GetMMU();
  if (core->m_lockstep_verifier->m_ls_journaling &&
      StaticRecompLockstep::LsHwAccessInScope(mmu, ea))
  {
    core->m_lockstep_verifier->m_journal.native_mmio.push_back({ea, static_cast<u32>(value), size});
  }
  switch (size)
  {
  case 1:
    mmu.Write<u8>(static_cast<u8>(value), ea);
    break;
  case 2:
    mmu.Write<u16>(static_cast<u16>(value), ea);
    break;
  case 4:
    mmu.Write<u32>(static_cast<u32>(value), ea);
    break;
  case 8:
    mmu.Write<u64>(value, ea);
    break;
  default:
    ERROR_LOG_FMT(POWERPC, "StaticRecomp: external write of bad size {} at 0x{:08X}", size, ea);
    break;
  }
}

u32 StaticRecompCore::HookExternalRead32(CPUState* cpu, u32 ea, u8 rid)
{
  // eciwx external-control read. EAR-enable and alignment were checked by the
  // generated helper; Dolphin's interpreter services the access as a plain
  // MMU read (the rid is carried in EAR only).
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  {
    auto& power_pc = core->m_system.GetPowerPC();
    auto& ppc_state = power_pc.GetPPCState();
    if (ppc_state.msr.Hex != cpu->msr)
    {
      ppc_state.msr.Hex = cpu->msr;
      power_pc.MSRUpdated();
    }
  }
  auto& mmu = core->m_system.GetMMU();
  const u32 value = mmu.Read<u32>(ea);
  if (core->m_lockstep_verifier->m_ls_journaling &&
      StaticRecompLockstep::LsHwAccessInScope(mmu, ea))
  {
    core->m_lockstep_verifier->m_journal.native_reads.push_back({ea, value, 4});
  }
  return value;
}

void StaticRecompCore::HookExternalWrite32(CPUState* cpu, u32 ea, u32 value, u8 rid)
{
  // ecowx external-control write; see HookExternalRead32.
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  {
    auto& power_pc = core->m_system.GetPowerPC();
    auto& ppc_state = power_pc.GetPPCState();
    if (ppc_state.msr.Hex != cpu->msr)
    {
      ppc_state.msr.Hex = cpu->msr;
      power_pc.MSRUpdated();
    }
  }
  auto& mmu = core->m_system.GetMMU();
  if (core->m_lockstep_verifier->m_ls_journaling &&
      StaticRecompLockstep::LsHwAccessInScope(mmu, ea))
  {
    core->m_lockstep_verifier->m_journal.native_mmio.push_back({ea, value, 4});
  }
  mmu.Write<u32>(value, ea);
}

void StaticRecompCore::HookExternalWriteGxBytes(CPUState* cpu, const u8* data, u32 len)
{
  if (!cpu || !data || len == 0)
    return;
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  auto& ppc_state = core->m_system.GetPowerPC().GetPPCState();
  u8* const base = ppc_state.gather_pipe_base_ptr;
  while (len != 0)
  {
    u8* const pipe = ppc_state.gather_pipe_ptr;
    const size_t used = static_cast<size_t>(pipe - base);
    const size_t space = GPFifo::GATHER_PIPE_EXTRA_SIZE - used;
    const u32 take = len < space ? len : static_cast<u32>(space);
    std::memcpy(pipe, data, take);
    ppc_state.gather_pipe_ptr = pipe + take;
    data += take;
    len -= take;
    if (static_cast<size_t>(ppc_state.gather_pipe_ptr - base) >=
        GPFifo::GATHER_PIPE_EXTRA_SIZE)
    {
      core->m_system.GetGPFifo().UpdateGatherPipe();
      if (!core->m_module_active)
      {
        core->m_system.GetJitInterface().CompileExceptionCheck(
            JitInterface::ExceptionType::FIFOWrite);
      }
    }
  }
  if (static_cast<size_t>(ppc_state.gather_pipe_ptr - base) >= GPFifo::GATHER_PIPE_SIZE)
  {
    core->m_system.GetGPFifo().UpdateGatherPipe();
    if (!core->m_module_active)
    {
      core->m_system.GetJitInterface().CompileExceptionCheck(
          JitInterface::ExceptionType::FIFOWrite);
    }
  }
}

void* StaticRecompCore::HookExternalPointer(CPUState* cpu, u32 ea, u32 size)
{
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  auto& memory = core->m_system.GetMemory();
  if (ea >= LOCKED_CACHE_BASE && size != 0 &&
      (ea - LOCKED_CACHE_BASE) + size <= memory.GetL1CacheSize())
  {
    return memory.GetL1Cache() + (ea - LOCKED_CACHE_BASE);
  }
  // Everything else stays on the per-access MMU hooks: this hook receives
  // *effective* addresses, and whether one maps to RAM depends on live
  // MSR/BAT state that only the MMU can answer. Handing out a raw pointer
  // here would bypass MMIO and translation. (Memory::GetPointerForRange was
  // considered and rejected for exactly that reason.)
  return nullptr;
}

void StaticRecompCore::HookInstructionFallback(CPUState* cpu, u32 raw, u32 cia)
{
  auto* core = static_cast<StaticRecompCore*>(cpu->external_user_data);
  ++core->m_hook_fallback_instructions;

  // Lockstep: a block that fell back to the interpreter for an unmodeled
  // instruction (DMA mtspr, cache op, ...) performed side effects not captured
  // by the RAM journal / MMIO hooks, so re-running it on the shadow would
  // double-issue them. Mark it unsafe to differentially check.
  if (core->m_lockstep_verifier->m_ls_journaling)
    core->m_lockstep_verifier->m_ls_fallback_seen = true;

  auto& system = core->m_system;
  auto& ppc = system.GetPPCState();

  // Fast path for dcbf/dcbst/dcbi/icbi: streaming code flushes caches in
  // 32-byte loops (thousands per frame), and these ops read two GPRs and
  // change no CPU state, so they run straight off ctx without the full
  // SyncOut/interpreter/SyncIn round trip. This mirrors Dolphin's
  // interpreter with dcache emulation off: every one funnels into
  // InvalidateICacheLine (keeping the SMC guard exact). dcbi's PR!=0
  // privilege trap and dcache-on configs take the slow path.
  if ((raw >> 26) == 31u && !ppc.m_enable_dcache)
  {
    const u32 xo = (raw >> 1) & 0x3FFu;
    if (xo == 86u || xo == 54u || xo == 982u || (xo == 470u && (cpu->msr & 0x4000u) == 0))
    {
      const u32 ra = (raw >> 16) & 31u;
      const u32 rb = (raw >> 11) & 31u;
      const u32 ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
      if (xo == 982u)
      {
        system.GetJitInterface().InvalidateICacheLine(ea);
      }
      // These bypass SingleStepInner, so charge Dolphin's PPCTables cost
      // here (icbi 4, dcbf/dcbst/dcbi 5); their emitted block cost is zero.
      ppc.downcount -= (xo == 982u) ? 4 : 5;
      cpu->pc = cia + 4u;
      return;
    }
  }

  // The recompiled segment resumes via the dispatcher at the PC this leaves
  // behind, so this must execute exactly the instruction at cia via
  // Dolphin's interpreter and hand the register state back.
  core->SyncOut();
  ppc.pc = cia;
  ppc.npc = cia + 4;
  ppc.downcount -= system.GetInterpreter().SingleStepInner();
  core->SyncIn();
}
