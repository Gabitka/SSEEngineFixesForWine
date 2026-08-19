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


// FA870A_RUNTIME_RECOVERY_V4
// Narrow VEH recovery experiment for the V3-confirmed deterministic startup AV at
// SkyrimSE.exe+0xFA870A.
//
// Static xref analysis identified these normal local predecessors:
//   +FA86BC: je +FA870A  after test rdx,rdx          => RDX == 0
//   +FA86DC: je +FA870A  after cmp [rax+0x10],rbx  => [RAX+0x10] == RBX
//   +FA86F4: je +FA870A  after cmp rax,rdx          => RAX == RDX
//   +FA86FF: je +FA870A  after test rcx,rcx         => RCX == 0
//   +FA8707: mov rbx,rax then fallthrough           => RBX == RAX
//
// For +FA86DC, the preceding address construction is:
//   RAX = RDX + RCX*0x18
//
// IMPORTANT:
// - No SafetyHook mid/inline hooks are installed by this diagnostic.
// - The actual +FA870A faulting instruction remains untouched.
// - V4 recovers only the exact V3-confirmed NULL flag-write signature.
// - Every other exception remains untouched and returns CONTINUE_SEARCH.
namespace Patches::FormCaching::diag_fa870a
{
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
        if (regionEnd < regionStart ||
            address < regionStart ||
            address > regionEnd ||
            regionEnd - address < sizeof(std::uintptr_t)) {
            return false;
        }

        memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
        return true;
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

        const auto rax = static_cast<std::uintptr_t>(c->Rax);
        const auto rbx = static_cast<std::uintptr_t>(c->Rbx);
        const auto rcx = static_cast<std::uintptr_t>(c->Rcx);
        const auto rdx = static_cast<std::uintptr_t>(c->Rdx);

        // Local predecessor compatibility checks reconstructed from the exact
        // disassembly around +FA870A.
        const bool fa86bc = (rdx == 0);
        const bool fa86f4 = (rax == rdx);
        const bool fa86ff = (rcx == 0);
        const bool fa8707 = (rbx == rax);

        // +FA86C4..+FA86D4 produces:
        //   RAX = RDX + RCX*0x18
        const auto reconstructedRax = rdx + rcx * std::uintptr_t{ 0x18 };
        const bool fa86dcAddress = (rax == reconstructedRax);

        std::uintptr_t fa86dcMemAddress = 0;
        std::uintptr_t fa86dcMemValue = 0;
        bool fa86dcMemReadable = false;

        if (rax <= (~std::uintptr_t{ 0 }) - std::uintptr_t{ 0x10 }) {
            fa86dcMemAddress = rax + 0x10;
            fa86dcMemReadable = TryReadPtr(fa86dcMemAddress, fa86dcMemValue);
        }

        const bool fa86dcPredicate =
            fa86dcMemReadable && (fa86dcMemValue == rbx);

        const bool fa86dcConfirmed =
            fa86dcAddress &&
            fa86dcPredicate &&
            !fa86bc &&
            !fa86f4 &&
            !fa86ff &&
            !fa8707;

        const char* verdict = "NO_LOCAL_PREDECESSOR_CONFIRMED";
        if (fa86dcConfirmed) {
            verdict = "FA86DC_CONFIRMED";
        } else if (fa86bc) {
            verdict = "FA86BC_COMPATIBLE_RDX_ZERO";
        } else if (fa86f4) {
            verdict = "FA86F4_COMPATIBLE_RAX_EQ_RDX";
        } else if (fa86ff) {
            verdict = "FA86FF_COMPATIBLE_RCX_ZERO";
        } else if (fa8707) {
            verdict = "FA8707_FALLTHROUGH_COMPATIBLE_RBX_EQ_RAX";
        } else if (fa86dcAddress && !fa86dcMemReadable) {
            verdict = "FA86DC_ADDRESS_MATCH_MEM_UNREADABLE";
        } else if (fa86dcAddress && fa86dcMemReadable && !fa86dcPredicate) {
            verdict = "FA86DC_ADDRESS_MATCH_PREDICATE_FALSE";
        }

        logger::critical(
            "FA870A-PROBE-V3 verdict={} tid={} accessType={} target=0x{:X} "
            "faultRIP=0x{:X} "
            "fa86bc={} fa86dcAddr={} fa86dcMemReadable={} fa86dcPred={} "
            "fa86f4={} fa86ff={} fa8707={} "
            "reconstructedRAX=0x{:X} memAddr=0x{:X} memValue=0x{:X}",
            verdict,
            GetCurrentThreadId(),
            accessType,
            target,
            c->Rip,
            fa86bc,
            fa86dcAddress,
            fa86dcMemReadable,
            fa86dcPredicate,
            fa86f4,
            fa86ff,
            fa8707,
            reconstructedRax,
            fa86dcMemAddress,
            fa86dcMemValue);

        logger::critical(
            "FA870A-PROBE-V3 regs: RAX=0x{:X} RBX=0x{:X} RCX=0x{:X} RDX=0x{:X} "
            "RSI=0x{:X} RDI=0x{:X} R8=0x{:X} R9=0x{:X} "
            "R10=0x{:X} R11=0x{:X} R12=0x{:X} R13=0x{:X} R14=0x{:X} R15=0x{:X}",
            c->Rax, c->Rbx, c->Rcx, c->Rdx,
            c->Rsi, c->Rdi, c->R8, c->R9,
            c->R10, c->R11, c->R12, c->R13, c->R14, c->R15);

        const bool recoverFa86dcNullWrite =
            fa86dcConfirmed &&
            accessType == 1 &&
            target == 0x9 &&
            rbx == 0;

        if (recoverFa86dcNullWrite) {
            const auto resumeRip = g_imgBase + 0xFA870E;
            logger::critical(
                "FA870A-RECOVERY-V4 action=SKIP_NULL_FLAG_WRITE "
                "tid={} faultRIP=0x{:X} resumeRIP=0x{:X} "
                "accessType={} target=0x{:X} RBX=0x{:X}",
                GetCurrentThreadId(),
                c->Rip,
                resumeRip,
                accessType,
                target,
                c->Rbx);
            c->Rip = resumeRip;
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        return EXCEPTION_CONTINUE_SEARCH;
    }

    inline void Install(std::uintptr_t imgBase)
    {
        g_imgBase = imgBase;
        g_probeVeh = AddVectoredExceptionHandler(1, ProbeVEH);

        logger::info(
            "FA870A_RUNTIME_RECOVERY_V4 installed: narrowly gated VEH recovery; +FA870A bytes untouched");

        if (!g_probeVeh) {
            logger::error("FA870A_RUNTIME_RECOVERY_V4: FAILED to install recovery VEH");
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
        diag_fa870a::Install(imgBase);  // FA870A_RUNTIME_RECOVERY_V4

        // FA870A_V5_SETAT_SERIALIZATION
        // Minimal A/B experiment: install ONLY the two native BSTHashMap::SetAt
        // serialization hooks. Keep ReplaceFormMapFunctions(), GetFormByNumericId,
        // RemoveAt, legacy SetAt callsite hooks, and grow hooks disabled.
        //
        // Because GetFormByNumericId remains unhooked, g_formMapInner stays null;
        // therefore BSTHashMap_SetAt_A/B act only as serialized passthrough wrappers
        // and do not update the sharded replacement cache in this experiment.
        {
            auto base = REL::Module::get().base();
            detail::g_hk_SetAtA = safetyhook::create_inline(
                reinterpret_cast<void*>(base + 0x1945D0), detail::BSTHashMap_SetAt_A);
            detail::g_hk_SetAtB = safetyhook::create_inline(
                reinterpret_cast<void*>(base + 0x1947C0), detail::BSTHashMap_SetAt_B);

            logger::critical(
                "FA870A_V5_SETAT_SERIALIZATION installed: SetAt A={} B={}; "
                "ReplaceFormMapFunctions/GetForm/RemoveAt/grow remain disabled",
                static_cast<bool>(detail::g_hk_SetAtA),
                static_cast<bool>(detail::g_hk_SetAtB));
        }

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
