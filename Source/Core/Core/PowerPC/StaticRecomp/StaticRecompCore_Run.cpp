// RecompCore: StaticRecomp CPU core - Main execution loop.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/PowerPC/StaticRecomp/StaticRecompCore.h"
#include "Core/System.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/PowerPC/Interpreter/Interpreter.h"
#include "Core/PowerPC/StaticRecomp/StaticRecompLockstep.h"
#include "Core/CoreTiming.h"
#include "Core/HW/CPU.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/ConfigManager.h"
#include "Core/HW/SystemTimers.h"
#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace
{
constexpr u32 SYNC_EXCEPTION_MASK = ~static_cast<u32>(
    EXCEPTION_EXTERNAL_INT | EXCEPTION_DECREMENTER | EXCEPTION_PERFORMANCE_MONITOR);
}

void StaticRecompCore::Run()
{
  auto& core_timing = m_system.GetCoreTiming();
  auto& power_pc = m_system.GetPowerPC();
  auto& ppc = power_pc.GetPPCState();
  auto& interpreter = m_system.GetInterpreter();
  auto& memory = m_system.GetMemory();
  const CPU::State* state_ptr = m_system.GetCPU().GetStatePtr();

  m_guest.ram = memory.GetRAM();
  m_guest.exram = memory.GetEXRAM();

  // Recompiled guest memory accesses are direct host loads/stores, not
  // interpreter calls.  Back them with Dolphin's 4 GiB fastmem arena when it
  // is available: that reservation maps MEM1 and MEM2 at their PPC physical
  // offsets, so the module's address translation becomes a plain virtual
  // memory access into one mapping instead of two standalone views.  The
  // arena maps the same shared pages as GetRAM()/GetEXRAM(), so guest and
  // emulated hardware remain coherent.  If the reservation cannot be made,
  // fall back to the standalone views.
  if (memory.GetPhysicalBase() || memory.InitFastmemArena())
  {
    m_guest.ram = memory.GetPhysicalBase();
    m_guest.exram = memory.GetPhysicalBase() + 0x10000000u;
  }

  m_guest.ram_size = memory.GetRamSizeReal();
  m_guest.exram_size = memory.GetExRamSizeReal();
#if defined(__linux__) && defined(MADV_HUGEPAGE)
  if (m_guest.ram && m_guest.ram_size)
    madvise(m_guest.ram, m_guest.ram_size, MADV_HUGEPAGE);
  if (m_guest.exram && m_guest.exram_size)
    madvise(m_guest.exram, m_guest.exram_size, MADV_HUGEPAGE);
#endif
  InitLookupTable(m_guest.ram_size, m_guest.exram_size);

  const std::string initial_game_id = SConfig::GetInstance().GetGameID();
  m_module_active =
      m_module && (initial_game_id.empty() || GameIdMatchesModule(initial_game_id, m_module->game_id));

  if (!m_module_active && m_fallback_jit)
  {
    m_fallback_jit->Run();
    return;
  }

  while (*state_ptr == CPU::State::Running)
  {
    core_timing.Advance();
    const std::string current_game_id = SConfig::GetInstance().GetGameID();
    m_module_active =
        m_module && (current_game_id.empty() || GameIdMatchesModule(current_game_id, m_module->game_id));
    // Physical-mode guest code (for example an rfi into a MEM1 address with
    // translation off) uses 0x0xxxxxxx; the module's text is described at the
    // cached 0x8xxxxxxx alias.
    if (m_module_active && ppc.pc < 0x80000000u && !DispatchableAt(ppc.pc))
    {
      const u32 cached = ppc.pc | 0x80000000u;
      if (DispatchableAt(cached))
      {
        ppc.pc = cached;
      }
    }

    do
    {
      if (m_module_active && ppc.pc < 0x80000000u && !DispatchableAt(ppc.pc))
      {
        const u32 cached = ppc.pc | 0x80000000u;
        if (DispatchableAt(cached))
        {
          ppc.pc = cached;
        }
      }
      // MSR.FP needs no gate here: generated FPU instructions raise the
      // FP-unavailable exception themselves (ppc_fp_available).
      if (m_module_active && DispatchableAt(ppc.pc))
      {
        SyncIn();
        ++m_bursts;
        do
        {
          const bool do_ls = m_lockstep_verifier->ShouldCheck(m_guest.pc);
          if (do_ls)
          {
            m_lockstep_verifier->Prepare(m_guest);
          }

          m_module->dispatch(&m_guest, m_guest.pc);
          ++m_native_dispatches;

          if (do_ls)
          {
            m_lockstep_verifier->Verify(m_guest);
          }

          // Flush the module's per-block cycle charges into Dolphin's
          // downcount. A dispatch that charged nothing (PC-switch default,
          // pure embedded data) still costs 1 so the burst always makes
          // downcount progress; this per-dispatch flush is also the
          // dispatcher back-edge timing check — CoreTiming regains control
          // with at least CachedInterpreter's per-block frequency, so
          // external-interrupt latency matches stock.
          const s64 charge = -m_guest.downcount;
          m_guest.downcount = 0;
          ppc.downcount -= static_cast<int>(charge > 0 ? charge : 1);
          m_charged_cycles += static_cast<u64>(charge > 0 ? charge : 1);
          m_guest.timebase += static_cast<u64>(charge > 0 ? charge : 1);

          // Idle loop skipping for configured target loops (e.g. Wii Menu OSIdleThread)
          if (m_guest.pc == m_idle_pc && m_idle_pc != 0)
          {
            m_system.GetCoreTiming().Idle();
          }

          // ctx->timebase is refreshed at burst start (SyncIn), and here we
          // incrementally advance it by the exact block cycle charges to
          // prevent guest busy-wait loops from spinning on a stale timebase.
          if (m_guest.exception)
          {
            // DolRecomp's runtime already redirected pc/msr/srr to the guest
            // exception vector; the flag only signals that it happened.
            m_guest.exception = 0;
            m_guest.program_exception = 0;
            ++m_native_exceptions;
          }
          if ((ppc.Exceptions & SYNC_EXCEPTION_MASK) != 0)
            break;  // Hook-raised synchronous exception: deliver via Dolphin below.
        } while (m_module_active && FastDispatchableAt(m_guest.pc) && ppc.downcount > 0 &&
                 *state_ptr == CPU::State::Running);
        SyncOut();
        if ((ppc.Exceptions & SYNC_EXCEPTION_MASK) != 0)
          power_pc.CheckExceptions();
      }
      else
      {
        // SingleStepInner delivers synchronous exceptions itself; external
        // interrupts are delivered at slice start, as in Interpreter::Run.
        // With a static module active, exception vectors in low memory (the
        // guest OS installs its handler stubs there) and dynamic code (RSO
        // modules relocated to MEM2) are stepped by the interpreter until
        // control returns to module-covered code.  Handing those to the
        // fallback JIT would abandon the static core's guest-state contract.
        // Without a module the fallback JIT keeps its normal whole-CPU loop.
        if (m_fallback_jit && !m_module_active)
        {
          m_fallback_jit->Run();
        }
        else
        {
          do
          {
            ppc.downcount -= interpreter.SingleStepInner();
            ++m_fallback_steps;
          } while (!(m_module_active && DispatchableAt(ppc.pc)) && ppc.downcount > 0 &&
                   *state_ptr == CPU::State::Running);
        }
      }
    } while (ppc.downcount > 0 && *state_ptr == CPU::State::Running);
  }
}

void StaticRecompCore::SingleStep()
{
  // Debugger stepping runs through the interpreter; state outside Run() lives
  // in PowerPCState, so no sync is needed.
  auto& system = m_system;
  system.GetCoreTiming().Advance();
  system.GetPPCState().downcount -= system.GetInterpreter().SingleStepInner();
}
