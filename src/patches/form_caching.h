#pragma once

// Wine-compatible form caching — replaces tbb::concurrent_hash_map with
// std::shared_mutex + std::unordered_map (256 shards by master index)
//
// Split into focused modules (v1.22.97):
//   form_caching_globals.h  — All shared state, helpers, VehLog, IsReadableMemory
//   form_caching_veh.h      — VEH handlers (ForceLoadVEH, CrashLoggerVEH, etc.)
//   form_caching_hooks.h    — SafetyHook wrappers (SetAt, grow, GetForm, etc.)
//   form_caching_patches.h  — Code cave patches (A-L, N-P, Q1-Q8, R1-R6)
//   form_caching_loading.h  — ForceLoadAllForms + watchdog thread
//
// notes on form caching
// 14688 - SetAt - inserts form to map, replaces if it already exists
// 14710 - RemoveAt - removes form from map
// g_FormMap xrefs
// 13689 - TESDataHandler::dtor - clears entire form map, called by TES::dtor, this only happens on game shutdown
// 13754 - TESDataHandler::ClearData - clears entire form map, called on game shutdown but also on Main::PerformGameReset, hook to clear our cache
// 13785 - HotLoadPlugin command handler - no one should be using this, so don't worry about it
// 14593 - TESForm::ctor - calls RemoveAt and SetAt, so handled by those hooks
// 14594 - TESForm::dtor_1 - deallocs the form map if there are zero forms
// 14617 - TESForm::GetFormByNumericId - form lookup, hooked
// 14627 - TESForm::RemoveFromDataStructures - calls RemoveAt, handled by that hook
// 14666 - TESForm::SetFormId - changes formid of form, if form is NOT temporary, removes old id from map and adds new one, calls SetAt/RemoveAt
// 441564 - TESForm::ReleaseFormDataStructures - deletes form map, inlined in TESForm dtors
// 14669 - TESForm::InitializeFormDataStructures - creates new empty form map, hook to clear our cache
// 14703 - TESForm::dtor_2 - deallocs the form map if there are zero forms
// 22839 - ConsoleFunc::Help - inlined form reader
// 22869 - ConsoleFunc::TestCode - inlined form reader
// 35865 - LoadGameCleanup - inlined form reader

#include "form_caching_globals.h"
#include "form_caching_veh.h"
#include "form_caching_hooks.h"
#include "form_caching_patches.h"
#include "form_caching_loading.h"


// FA870A_RUNTIME_PROBE_V2
// Safer route probe for deterministic startup AV at SkyrimSE.exe+0xFA870A.
//
// IMPORTANT:
// - Do NOT hook +FA86F4: an inline detour there can overwrite +FA86F8,
//   which is a live branch target from +FA86EB.
// - Do NOT stack hooks at +FA86FF/+FA8701 or +FA8707/+FA870A.
// - Hook only basic-block entries +FA86E8 and +FA86F8.
// - Observe the actual +FA870A AV via VEH without patching the fault site.
namespace Patches::FormCaching::diag_fa870a
{
    enum class Route : std::uint32_t
    {
        kUnknown = 0,
        kLoopSearch,
        kCandidateNull,
        kCandidateNonNull,
        kCandidateUnreadable
    };

    struct ThreadState
    {
        Route route{ Route::kUnknown };
        std::uintptr_t loopNode{};
        std::uintptr_t loopKey{};
        std::uintptr_t preRbx{};
        std::uintptr_t candidate{};
        std::uintptr_t vtable{};
        std::uintptr_t vfunc1{};
    };

    inline thread_local ThreadState g_state{};

    inline SafetyHookMid g_loopHook{};
    inline SafetyHookMid g_candidateHook{};
    inline PVOID g_probeVeh{};
    inline std::uintptr_t g_imgBase{};

    inline bool TryReadPtr(std::uintptr_t address, std::uintptr_t& value)
    {
        value = 0;
        if (address < 0x10000) {
            return false;
        }

        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            return false;
        }
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
            return false;
        }

        const auto regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const auto regionEnd = regionStart + mbi.RegionSize;
        if (address < regionStart || address > regionEnd - sizeof(std::uintptr_t)) {
            return false;
        }

        memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
        return true;
    }

    inline const char* RouteName(Route route)
    {
        switch (route) {
        case Route::kLoopSearch:
            return "LOOP_SEARCH";
        case Route::kCandidateNull:
            return "CANDIDATE_NULL";
        case Route::kCandidateNonNull:
            return "CANDIDATE_NONNULL";
        case Route::kCandidateUnreadable:
            return "CANDIDATE_UNREADABLE";
        default:
            return "UNKNOWN";
        }
    }

    // +FA86E8:
    //   cmp qword ptr [rax], rcx
    //   je  +FA86F8
    // Also the loop-back target from +FA86F6.
    inline void OnLoopHead(SafetyHookContext& ctx)
    {
        g_state = {};
        g_state.route = Route::kLoopSearch;
        g_state.loopNode = ctx.rax;
        g_state.loopKey = ctx.rcx;
        g_state.preRbx = ctx.rbx;
    }

    // +FA86F8, BEFORE:
    //   mov rcx, [rax+8]
    //   test rcx,rcx
    //   je +FA870A
    // Read [RAX+8] ourselves before the block executes. This is exactly the
    // value the engine is about to put in RCX.
    inline void OnCandidateBlock(SafetyHookContext& ctx)
    {
        g_state.preRbx = ctx.rbx;
        g_state.candidate = 0;
        g_state.vtable = 0;
        g_state.vfunc1 = 0;

        std::uintptr_t candidate{};
        if (!TryReadPtr(ctx.rax + 8, candidate)) {
            g_state.route = Route::kCandidateUnreadable;
            return;
        }

        g_state.candidate = candidate;
        if (candidate == 0) {
            g_state.route = Route::kCandidateNull;
            return;
        }

        g_state.route = Route::kCandidateNonNull;

        std::uintptr_t vt{};
        if (TryReadPtr(candidate, vt)) {
            g_state.vtable = vt;
            std::uintptr_t fn{};
            if (TryReadPtr(vt + 8, fn)) {
                g_state.vfunc1 = fn;
            }
        }
    }

    inline LONG CALLBACK ProbeVEH(PEXCEPTION_POINTERS pep)
    {
        if (!pep || !pep->ExceptionRecord || !pep->ContextRecord) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        if (pep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        auto* c = pep->ContextRecord;
        const auto faultRip = g_imgBase + 0xFA870A;
        if (c->Rip != faultRip) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        ULONG_PTR accessType = 0;
        ULONG_PTR target = 0;
        if (pep->ExceptionRecord->NumberParameters >= 1) {
            accessType = pep->ExceptionRecord->ExceptionInformation[0];
        }
        if (pep->ExceptionRecord->NumberParameters >= 2) {
            target = pep->ExceptionRecord->ExceptionInformation[1];
        }

        const char* verdict = "UNKNOWN_OR_EXTERNAL_ENTRY";
        std::uintptr_t observedVCallReturn = 0;

        if (g_state.route == Route::kLoopSearch) {
            verdict = (c->Rax == c->Rdx)
                ? "CMP_EQUAL_DIRECT_JUMP"
                : "LOOP_ROUTE_BUT_RAX_NE_RDX";
        } else if (g_state.route == Route::kCandidateNull) {
            verdict = "RCX_NULL_DIRECT_JUMP";
        } else if (g_state.route == Route::kCandidateNonNull) {
            observedVCallReturn = static_cast<std::uintptr_t>(c->Rbx);

            if (c->Rax != c->Rbx) {
                verdict = "VCALL_PATH_BUT_RAX_RBX_MISMATCH";
            } else {
                verdict = (c->Rbx == 0)
                    ? "VCALL_EXECUTED_AND_RETURNED_NULL"
                    : "VCALL_EXECUTED_AND_RETURNED_NONNULL";
            }
        } else if (g_state.route == Route::kCandidateUnreadable) {
            verdict = "CANDIDATE_POINTER_UNREADABLE_AT_FA86F8";
        }

        logger::critical(
            "FA870A-PROBE-V2 verdict={} tid={} route={} accessType={} "
            "target=0x{:X} faultRIP=0x{:X} faultRBX=0x{:X} "
            "preRBX=0x{:X} loopNode=0x{:X} loopKey=0x{:X} "
            "candidate=0x{:X} vtable=0x{:X} vfunc[1]=0x{:X} vcallReturn=0x{:X}",
            verdict,
            GetCurrentThreadId(),
            RouteName(g_state.route),
            accessType,
            target,
            c->Rip,
            c->Rbx,
            g_state.preRbx,
            g_state.loopNode,
            g_state.loopKey,
            g_state.candidate,
            g_state.vtable,
            g_state.vfunc1,
            observedVCallReturn);

        logger::critical(
            "FA870A-PROBE-V2 regs: RAX=0x{:X} RBX=0x{:X} RCX=0x{:X} RDX=0x{:X} "
            "RSI=0x{:X} RDI=0x{:X} R8=0x{:X} R9=0x{:X} "
            "R10=0x{:X} R11=0x{:X} R12=0x{:X} R13=0x{:X} R14=0x{:X} R15=0x{:X}",
            c->Rax, c->Rbx, c->Rcx, c->Rdx,
            c->Rsi, c->Rdi, c->R8, c->R9,
            c->R10, c->R11, c->R12, c->R13, c->R14, c->R15);

        // Diagnostic only: never suppress or fix this AV.
        return EXCEPTION_CONTINUE_SEARCH;
    }

    inline void Install(std::uintptr_t imgBase)
    {
        g_imgBase = imgBase;

        g_loopHook = safetyhook::create_mid(
            reinterpret_cast<void*>(imgBase + 0xFA86E8), OnLoopHead);

        g_candidateHook = safetyhook::create_mid(
            reinterpret_cast<void*>(imgBase + 0xFA86F8), OnCandidateBlock);

        g_probeVeh = AddVectoredExceptionHandler(1, ProbeVEH);

        logger::info(
            "FA870A_RUNTIME_PROBE_V2 installed: mid +FA86E8 +FA86F8; VEH observes +FA870A");

        if (!g_loopHook) {
            logger::error("FA870A_RUNTIME_PROBE_V2: FAILED to install +FA86E8 mid hook");
        }
        if (!g_candidateHook) {
            logger::error("FA870A_RUNTIME_PROBE_V2: FAILED to install +FA86F8 mid hook");
        }
        if (!g_probeVeh) {
            logger::error("FA870A_RUNTIME_PROBE_V2: FAILED to install probe VEH");
        }
    }
}


namespace Patches::FormCaching
{
    inline void Install()
    {
        detail::InitPaths();
        // DIAGNOSTIC A/B: disable all ReplaceFormMapFunctions hooks.
        // detail::ReplaceFormMapFunctions();

        auto imgBase = REL::Module::get().base();
        diag_fa870a::Install(imgBase);  // FA870A_RUNTIME_PROBE_V2

        // v1.22.90: Hook grow_A and grow_B — passthrough + sentinel capture.
        // grow() steals entries (sets next = nullptr), but with NOP'd deallocate
        // the old array stays alive. The null page has sentinel at +0x10/+0x28,
        // so concurrent find() following a stolen null chain reads sentinel →
        // loop exits cleanly. The VEH also has chain-follow detection as backup.
        if constexpr (false) {
            auto* growA = reinterpret_cast<void*>(imgBase + 0x198390);
            auto* growB = reinterpret_cast<void*>(imgBase + 0x198610);

            detail::g_hk_growA = safetyhook::create_inline(growA, detail::BSTHashMap_grow_A);
            detail::g_hk_growB = safetyhook::create_inline(growB, detail::BSTHashMap_grow_B);

            // NOP the deallocate (free) CALL instructions inside grow_A and grow_B.
            // This prevents the old bucket array from being freed while concurrent
            // find() threads may still be traversing its chains. The old entries
            // have next = nullptr (from steal), and the null page returns sentinel,
            // so find loops exit cleanly.
            //
            // grow_A: CALL at +0x1985F8 (offset 0x268 into function)
            // grow_B: CALL at +0x198878 (offset 0x268 into function)
            // Both call the same deallocate function (ScrapHeap::Free or CRT free).
            auto nopCall = [&](std::uintptr_t callRva, const char* name) {
                auto* site = reinterpret_cast<std::uint8_t*>(imgBase + callRva);
                if (*site == 0xE8) {  // Verify it's a CALL rel32
                    DWORD oldProt = 0;
                    if (VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
                        memset(site, 0x90, 5);  // NOP × 5
                        FlushInstructionCache(GetCurrentProcess(), site, 5);
                        logger::info("v1.22.90: NOP'd {} deallocate CALL at +0x{:X}", name, callRva);
                    }
                } else {
                    logger::warn("v1.22.90: {} at +0x{:X} is 0x{:02X}, not CALL (0xE8) — skipping NOP",
                        name, callRva, *site);
                }
            };
            nopCall(0x1985F8, "grow_A");
            nopCall(0x198878, "grow_B");

            logger::info("v1.22.90: BSTHashMap::grow hooks installed — "
                "passthrough + NOP-free + sentinel capture");
        }

        logger::info("DIAGNOSTIC: FormCaching map hooks and grow hooks DISABLED; applying magic-static fix only");

        // v1.22.98: Fix MSVC magic-static deadlock in concurrent reader lock init.
        // +0xCEE130 is a lazily-initialized 512KB shard array used by the engine's
        // scalable reader-writer lock. MSVC's thread-safe static init uses
        // _Init_thread_header/_Init_thread_footer with a guard variable. Under Wine,
        // the initializing thread can die or deadlock during the init (memset of
        // 0x80000 bytes + atexit registration), leaving the guard at -1 permanently.
        // Any thread that then calls this function spins in Sleep(100) forever.
        //
        // Fix: NOP the `jg` branch at +0xCEE160 that enters the slow (lock) path.
        // The static object lives in .bss (zero-initialized by the PE loader), so
        // the memset(obj, 0, 0x80000) in the init path is redundant. With the jg
        // NOP'd, the function always returns the pointer to the pre-zeroed object.
        //
        // Also zero the guard variable (+0x3257ED8) from -1 to 0 in case a prior
        // session left it stuck. And explicitly zero the static object (+0x31D7DD0)
        // to be safe.
        {
            auto* jgSite = reinterpret_cast<std::uint8_t*>(imgBase + 0xCEE160);
            // Verify: 7F 0D (jg +0x0D)
            if (jgSite[0] == 0x7F && jgSite[1] == 0x0D) {
                DWORD oldProt = 0;
                if (VirtualProtect(jgSite, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
                    jgSite[0] = 0x90;  // NOP
                    jgSite[1] = 0x90;  // NOP
                    FlushInstructionCache(GetCurrentProcess(), jgSite, 2);
                    logger::info("v1.22.98: NOP'd magic-static jg at +0xCEE160 — bypasses _Init_thread_header deadlock");
                }
            } else {
                logger::warn("v1.22.98: +0xCEE160 bytes are {:02X} {:02X} (expected 7F 0D) — NOT patching",
                    jgSite[0], jgSite[1]);
            }

            // Zero the static object (0x80000 bytes at +0x31D7DD0) — replicates
            // what the init path does, ensuring the shard array is clean.
            auto* staticObj = reinterpret_cast<std::uint8_t*>(imgBase + 0x31D7DD0);
            DWORD oldProt2 = 0;
            if (VirtualProtect(staticObj, 0x80000, PAGE_READWRITE, &oldProt2)) {
                memset(staticObj, 0, 0x80000);
                logger::info("v1.22.98: Zeroed static shard array at +0x31D7DD0 (512KB)");
            }

            // Clear the guard variable (+0x3257ED8) — if a previous session left
            // it at -1, the NOP'd jg already bypasses it, but clear it anyway so
            // any other code checking the guard sees a clean state.
            auto* guard = reinterpret_cast<std::int32_t*>(imgBase + 0x3257ED8);
            DWORD oldProt3 = 0;
            if (VirtualProtect(guard, 4, PAGE_READWRITE, &oldProt3)) {
                // Set to 1 (positive = initialized) rather than 0 (= uninit)
                *guard = 1;
                logger::info("v1.22.98: Set magic-static guard at +0x3257ED8 to 1 (initialized)");
            }
        }

        logger::info("installed form caching patch"sv);
    }
}
