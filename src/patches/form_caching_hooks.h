#pragma once

#include <intrin.h>
#include <string_view>

#include "form_caching_globals.h"
#include "form_caching_veh.h"

namespace Patches::FormCaching
{
    namespace detail
    {

        // v1.22.90: grow/rehash hooks — passthrough + sentinel capture.
        // BSTHashMap::grow is NOT thread-safe under Wine. When grow() steals
        // entries (sets next = nullptr), concurrent find() threads follow the
        // null chain pointer. The deallocate call inside grow is NOP'd (see
        // Install()) so old arrays stay allocated with next = nullptr.
        // The first grow call captures the BST sentinel pointer and writes it
        // into the low null guard page, so null chain follows read sentinel
        // and the find loop exits cleanly.
        inline SafetyHookInline g_hk_growA{};
        inline SafetyHookInline g_hk_growB{};

        // grow signature: __fastcall(this) — rcx = BSTHashMap inner struct
        // Layout: +0x04 = capacity (uint32), +0x10 = sentinel ptr, +0x20 = buckets pointer
        inline void __fastcall BSTHashMap_grow_A(void* a_this)
        {
            g_growCallCount.fetch_add(1, std::memory_order_relaxed);

            // Capture BST sentinel on first call (atomic CAS — first writer wins)
            if (!g_bstSentinel.load(std::memory_order_acquire)) {
                auto* sentinel = *reinterpret_cast<void**>(
                    reinterpret_cast<std::uint8_t*>(a_this) + 0x10);
                if (sentinel) {
                    void* expected = nullptr;
                    if (g_bstSentinel.compare_exchange_strong(expected, sentinel, std::memory_order_release, std::memory_order_relaxed)) {
                        logger::info("v1.22.90: Captured BST sentinel = 0x{:X}",
                            reinterpret_cast<std::uintptr_t>(sentinel));
                        PatchNullPageWithSentinel();
                    }
                }
            }

            // Passthrough — call original grow (deallocate is NOP'd)
            g_hk_growA.call<void>(a_this);
        }

        inline void __fastcall BSTHashMap_grow_B(void* a_this)
        {
            g_growCallCount.fetch_add(1, std::memory_order_relaxed);

            if (!g_bstSentinel.load(std::memory_order_acquire)) {
                auto* sentinel = *reinterpret_cast<void**>(
                    reinterpret_cast<std::uint8_t*>(a_this) + 0x10);
                if (sentinel) {
                    void* expected = nullptr;
                    if (g_bstSentinel.compare_exchange_strong(expected, sentinel, std::memory_order_release, std::memory_order_relaxed)) {
                        logger::info("v1.22.90: Captured BST sentinel = 0x{:X} (grow_B)",
                            reinterpret_cast<std::uintptr_t>(sentinel));
                        PatchNullPageWithSentinel();
                    }
                }
            }

            g_hk_growB.call<void>(a_this);
        }

#ifdef SKYRIM_AE
        // V6B_HANDLE_PATH_PROBE
        // Diagnostic-only observer for the exact New Game path:
        //   +44C5BC -> +179710 (32-bit handle resolver)
        //   +44C612 -> +4414C0 (consumer)
        //
        // No crash-site patch, no VEH recovery, no executable-byte NOPs.
        // The hooks are global inline detours, but logging is restricted to the
        // two exact caller return addresses and only after kDataLoaded made the
        // form cache authoritative.
        inline SafetyHookInline g_hk_V6BResolveHandle{};
        inline SafetyHookInline g_hk_V6BConsumeCandidate{};
        inline std::atomic<std::uint32_t> g_v6bResolveLogs{ 0 };
        inline std::atomic<std::uint32_t> g_v6bConsumeLogs{ 0 };
        inline SafetyHookInline g_hk_V6CAssignHandleSlot{};
        inline std::atomic<std::uint32_t> g_v6cInterestingStores{ 0 };
        inline SafetyHookInline g_hk_V6DRegisterHandle{};
        inline std::atomic<std::uint32_t> g_v6dInterestingRegs{ 0 };

        // V6E_PRODUCER_SOURCE_PROBE
        // Observational-only probe for the proven +49E500 type-3 producer:
        //   +49E58B call +2FBA50
        //   +2FBA50: RCX += 0x70; tail-jmp +161EC0
        //
        // +161EC0 exact effective ABI on this path:
        //   RCX = owner/context + 0x70
        //   RDX = lookup key
        //   RAX = selected object pointer
        //
        // +179250 is the selector->node accessor used by +161EC0 for selectors
        // 0x50 and 0x30. We observe the pointers it actually returns while the
        // exact +49E500 call is active, then inspect the already-selected
        // containers after +161EC0 returns. No extra engine calls are made.
        inline SafetyHookInline g_hk_V6EProducerLookup{};
        inline SafetyHookInline g_hk_V6ESelectorAccessor{};
        inline std::atomic<std::uint32_t> g_v6eKnownResults{ 0 };

        struct V6EThreadState
        {
            bool active{ false };
            std::uintptr_t owner70{ 0 };
            std::uintptr_t key{ 0 };
            std::uintptr_t selector50{ 0 };
            std::uintptr_t selector30{ 0 };
        };

        inline thread_local V6EThreadState g_v6eThreadState{};

        // V6F_SELECTOR50_WRITER_PROBE
        // Observational-only origin probe for the exact bad selector-0x50 pair
        // proven by V6E:
        //   key   = 0
        //   value = 0x0000000002011D07
        //
        // +162030 exact statically proven ABI:
        //   RCX = owner/context for selector 0x50
        //   RDX = direct qword value
        //   R8  = qword key
        //
        // No extra engine calls are made. All non-target writes pass straight
        // through without logging.
        inline SafetyHookInline g_hk_V6FSelector50Writer{};
        inline std::atomic<std::uint32_t> g_v6fBadWrites{ 0 };

        // V6G_LINKEDREF_FIXUP_LIFECYCLE
        // Observational-only lifecycle probe for AE 1.6.1170 +1580C0.
        // V6F arms this probe with the exact ExtraDataList owner that received
        // { key=0, value=0x02011D07 } from the 8-byte XLKR parser.  V6G then
        // observes whether the native fixup dispatcher is called for that SAME
        // owner after the raw pair has been written.  No extra engine calls.
        inline SafetyHookInline g_hk_V6GFixupDispatcher{};
        inline std::atomic<std::uint64_t> g_v6gDispatcherCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v6gDispatcherCallsAtWrite{ 0 };
        inline std::atomic<std::uint64_t> g_v6gTargetCallsAfterWrite{ 0 };
        inline std::atomic<std::uintptr_t> g_v6gTargetOwner70{ 0 };

        // V6H_INITITEM_LIFECYCLE
        // Observational-only probe for the TESObjectREFR/reference-family
        // InitItemImpl entry at AE 1.6.1170 +0x2D8730. V6F/V6G arm the
        // exact target dynamically; targetObject = armedOwner70 - 0x70.
        // No InitItem replay, no selector mutation, no recovery.
        inline SafetyHookInline g_hk_V6HReferenceInitItem{};
        inline std::atomic<std::uint64_t> g_v6hInitItemCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v6hInitItemCallsAtWrite{ 0 };
        inline std::atomic<std::uint64_t> g_v6hTargetInitItemCallsAfterWrite{ 0 };

        // V6J_CHARACTER_INITITEM_LIFECYCLE
        // Observational-only probe for the actual Character vtable slot 0x13
        // identified for the V6F-armed target on AE 1.6.1170:
        //   Character vtable = base + 0x18A5558
        //   slot 0x13        = base + 0x692560
        //
        // No InitItem replay, no selector mutation, no recovery.
        // V6L_CHARACTER_CALLSITE
        // Observational-only mid hook at AE 1.6.1170 +0x2B35A2.
        // Static instruction:
        //   call qword ptr [rax+0x98]
        // where RCX=RBX=this and RAX=[RBX] vtable.
        // 0x98 / 8 = Character virtual slot 0x13.
        //
        // V6J Character entry inline hook remains disabled.
        // No replay, mutation, recovery, or register modification.
        inline SafetyHookMid g_hk_V6LCharacterCallsite{};
        inline std::atomic<std::uint64_t> g_v6lCharacterCallsiteCalls{ 0 };
        inline std::atomic<std::uint64_t>
            g_v6lTargetCharacterCallsiteCallsAfterWrite{ 0 };

        // V6M_POSTCALL_DECONFLICT
        //
        // Neither call instruction is hooked:
        //   +0x2B35A2 call [rax+0x98]
        //   +0x692580 call +0x2D8730
        //
        // Observers are installed only on the first instructions
        // AFTER those calls return:
        //   +0x2B35A8 caller post-Character
        //   +0x692585 Character post-base
        //
        // RBX preserves the target object at both locations.
        inline SafetyHookMid g_hk_V6MCallerPostCharacter{};
        inline SafetyHookMid g_hk_V6MCharacterPostBase{};

        // V6P_PRE_VFUNC10_FIELD90_NULL
        //
        // Observational-only mid hook at AE 1.6.1170 +0x692757,
        // immediately before:
        //
        //   mov rcx,[rbx+0x150]
        //   add rcx,0x128
        //   mov rax,[rcx]
        //   call qword ptr [rax+0x10]
        //
        // The V6O crash at +0x783642 proved that the +0x10 virtual
        // target can be +0x783620 and that its [this+0x90] field can
        // be NULL before a qword read at [field90+0x1F8].
        //
        // No register writes, no memory writes, no call replay,
        // no call suppression, no recovery.
        inline SafetyHookMid g_hk_V6PPreVfunc10{};

        inline std::atomic<std::uint64_t>
            g_v6pPreVfunc10Calls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6pExpectedVfuncCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6pField90NullRiskCalls{ 0 };

        // V6T_POST_LOOKUP_OWNER_FORMID
        //
        // Observational-only mid hook at AE 1.6.1170 +0x781FFF.
        //
        // Native sequence:
        //   +0x781FF8 mov ecx,edi
        //   +0x781FFA call +0x1E01A0
        //   +0x781FFF test rax,rax
        //   +0x782002 je +0x78200C
        //   +0x782004 cmp byte ptr [rax+0x1A],0x3E
        //   +0x782008 cmove rsi,rax
        //   +0x78200C mov [r14+0x1B8],rsi
        //
        // At +0x781FFF:
        //   R14 = MovementControllerNPC*
        //   EDI = owner TESForm::formID
        //   RAX = exact native +0x1E01A0 lookup result
        //
        // No register writes, no memory writes, no extra LookupByID,
        // no result substitution, no recovery.
        inline SafetyHookMid g_hk_V6TPostOwnerFormLookup{};

        inline std::atomic<std::uint64_t>
            g_v6tPostLookupCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6tRejectedLookupCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6tUnreadableLookupCalls{ 0 };


        inline std::atomic<std::uint64_t>
            g_v6mCallerPostCharacterCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6mCallerPostCharacterTargetCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6mCharacterPostBaseCalls{ 0 };

        inline std::atomic<std::uint64_t>
            g_v6mCharacterPostBaseTargetCalls{ 0 };

        inline std::uint64_t
            g_v6mBaseHookQ0AtInstall{ 0 };

        inline std::uint64_t
            g_v6mBaseHookQ1AtInstall{ 0 };

        inline bool
            g_v6mBaseHookQ0OkAtInstall{ false };

        inline bool
            g_v6mBaseHookQ1OkAtInstall{ false };


        inline SafetyHookInline g_hk_V6JCharacterInitItem{};
        inline std::atomic<std::uint64_t> g_v6jCharacterInitItemCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v6jCharacterCallsAtWrite{ 0 };
        inline std::atomic<std::uint64_t> g_v6jCharacterTargetCallsAfterWrite{ 0 };

        template <class T>
        inline bool V6B_TryRead(std::uintptr_t a_address, T& a_out)
        {
            if (a_address == 0) {
                return false;
            }

            SIZE_T bytesRead = 0;
            return ReadProcessMemory(
                       GetCurrentProcess(),
                       reinterpret_cast<LPCVOID>(a_address),
                       &a_out,
                       sizeof(T),
                       &bytesRead) != FALSE &&
                   bytesRead == sizeof(T);
        }

        // V6N_RUNTIME_CALLSITE_REDIRECT_IDENTITY
        //
        // Read-only identity probe for AE +0x692580.
        //
        // On-disk exact executable bytes are proven to be:
        //   E8 AB 61 C4 FF -> +0x2D8730
        //
        // V6M observed runtime bytes:
        //   E8 91 DE 95 BF -> 0x00000000FFFF0416
        //
        // This helper NEVER executes the decoded target and NEVER writes code.
        // It only:
        //   - reads the five-byte call instruction;
        //   - decodes an E8 rel32 destination;
        //   - queries the target memory region;
        //   - resolves a loaded module if one owns the address;
        //   - reads a bounded 32-byte prefix via V6B_TryRead.
        inline void V6N_LogCallsiteSnapshot(std::string_view a_tag)
        {
            const auto base =
                REL::Module::get().base();

            constexpr std::uintptr_t kCallRva = 0x692580;
            const auto callsite =
                base + kCallRva;

            std::uint32_t callLo = 0;
            std::uint8_t callHi = 0;
            std::uint8_t opcode = 0;
            std::int32_t rel32 = 0;

            const bool callLoOk =
                V6B_TryRead(callsite, callLo);

            const bool callHiOk =
                V6B_TryRead(callsite + 4, callHi);

            const bool opcodeOk =
                V6B_TryRead(callsite, opcode);

            const bool rel32Ok =
                V6B_TryRead(callsite + 1, rel32);

            std::uintptr_t target = 0;
            bool targetDecoded = false;

            if (opcodeOk &&
                rel32Ok &&
                opcode == 0xE8) {
                const auto signedNext =
                    static_cast<std::int64_t>(
                        callsite + 5);

                const auto signedTarget =
                    signedNext +
                    static_cast<std::int64_t>(rel32);

                target =
                    static_cast<std::uintptr_t>(
                        signedTarget);

                targetDecoded = true;
            }

            MEMORY_BASIC_INFORMATION mbi{};
            const SIZE_T virtualQuerySize =
                targetDecoded
                    ? VirtualQuery(
                          reinterpret_cast<LPCVOID>(target),
                          &mbi,
                          sizeof(mbi))
                    : 0;

            const bool virtualQueryOk =
                virtualQuerySize == sizeof(mbi);

            HMODULE targetModule = nullptr;

            const bool moduleOk =
                targetDecoded &&
                GetModuleHandleExA(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCSTR>(target),
                    &targetModule) != FALSE;

            char modulePath[MAX_PATH]{};
            DWORD modulePathLen = 0;

            if (moduleOk) {
                modulePathLen =
                    GetModuleFileNameA(
                        targetModule,
                        modulePath,
                        static_cast<DWORD>(
                            sizeof(modulePath)));
            }

            modulePath[sizeof(modulePath) - 1] = '\0';

            std::uint64_t targetQ0 = 0;
            std::uint64_t targetQ1 = 0;
            std::uint64_t targetQ2 = 0;
            std::uint64_t targetQ3 = 0;

            const bool targetQ0Ok =
                targetDecoded &&
                V6B_TryRead(
                    target + 0x00,
                    targetQ0);

            const bool targetQ1Ok =
                targetDecoded &&
                V6B_TryRead(
                    target + 0x08,
                    targetQ1);

            const bool targetQ2Ok =
                targetDecoded &&
                V6B_TryRead(
                    target + 0x10,
                    targetQ2);

            const bool targetQ3Ok =
                targetDecoded &&
                V6B_TryRead(
                    target + 0x18,
                    targetQ3);

            logger::info(
                "V6N_RUNTIME_CALLSITE_REDIRECT_IDENTITY tag={} "
                "callsite=0x{:X} "
                "callLoOk={} callLo=0x{:08X} "
                "callHiOk={} callHi=0x{:02X} "
                "opcodeOk={} opcode=0x{:02X} "
                "rel32Ok={} rel32={} "
                "targetDecoded={} target=0x{:X} "
                "virtualQueryOk={} "
                "regionBase=0x{:X} "
                "allocationBase=0x{:X} "
                "regionSize={} "
                "state=0x{:X} "
                "protect=0x{:X} "
                "allocationProtect=0x{:X} "
                "type=0x{:X} "
                "moduleOk={} module=0x{:X} "
                "modulePathLen={} modulePath='{}' "
                "targetBytesOk={}/{}/{}/{} "
                "q0=0x{:016X} q1=0x{:016X} "
                "q2=0x{:016X} q3=0x{:016X}",
                a_tag,
                callsite,
                callLoOk,
                callLo,
                callHiOk,
                static_cast<unsigned>(callHi),
                opcodeOk,
                static_cast<unsigned>(opcode),
                rel32Ok,
                rel32,
                targetDecoded,
                target,
                virtualQueryOk,
                virtualQueryOk
                    ? reinterpret_cast<std::uintptr_t>(
                          mbi.BaseAddress)
                    : 0,
                virtualQueryOk
                    ? reinterpret_cast<std::uintptr_t>(
                          mbi.AllocationBase)
                    : 0,
                virtualQueryOk
                    ? static_cast<std::uint64_t>(
                          mbi.RegionSize)
                    : 0,
                virtualQueryOk ? mbi.State : 0,
                virtualQueryOk ? mbi.Protect : 0,
                virtualQueryOk
                    ? mbi.AllocationProtect
                    : 0,
                virtualQueryOk ? mbi.Type : 0,
                moduleOk,
                reinterpret_cast<std::uintptr_t>(
                    targetModule),
                modulePathLen,
                modulePath,
                targetQ0Ok,
                targetQ1Ok,
                targetQ2Ok,
                targetQ3Ok,
                targetQ0,
                targetQ1,
                targetQ2,
                targetQ3);

            spdlog::default_logger()->flush();
        }

        // V6B_ANOMALY_FILTER
        // Keep a few baseline records, then retain logging bandwidth for
        // candidates that look abnormal for this handle-table representation.
        inline bool V6B_IsSuspiciousCandidate(std::uintptr_t a_candidate)
        {
            if (a_candidate == 0) {
                return false;
            }

            // The table stores object+0x20 and the resolver subtracts 0x20.
            // A resolved object pointer that is not even 8-byte aligned is
            // diagnostically unusual.  The known crash candidate
            // 0x02011D07 is caught by this test.  Keep this predicate cheap:
            // do not ReadProcessMemory on every normal callsite hit.
            return (a_candidate & 0x7) != 0;
        }

        inline void V6B_LogCandidateFields(
            std::string_view a_tag,
            std::uintptr_t a_candidate)
        {
            std::uint32_t candidate28 = 0;
            std::uint8_t candidate1A = 0;
            std::uintptr_t candidate40 = 0;
            std::uint8_t pointee1A = 0;

            const bool candidate28Ok =
                V6B_TryRead(a_candidate + 0x28, candidate28);
            const bool candidate1AOk =
                V6B_TryRead(a_candidate + 0x1A, candidate1A);
            const bool candidate40Ok =
                V6B_TryRead(a_candidate + 0x40, candidate40);
            const bool pointee1AOk =
                candidate40Ok && candidate40 != 0 &&
                V6B_TryRead(candidate40 + 0x1A, pointee1A);

            logger::info(
                "{} candidate=0x{:X} cand28Ok={} cand28=0x{:08X} "
                "cand1AOk={} cand1A=0x{:02X} cand40Ok={} cand40=0x{:X} "
                "pointee1AOk={} pointee1A=0x{:02X}",
                a_tag,
                a_candidate,
                candidate28Ok,
                candidate28,
                candidate1AOk,
                static_cast<unsigned>(candidate1A),
                candidate40Ok,
                candidate40,
                pointee1AOk,
                static_cast<unsigned>(pointee1A));
        }

        inline bool __fastcall V6B_ResolveHandle(
            std::uint32_t* a_handle,
            void** a_out)
        {
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();

            std::uint32_t handle = 0;
            const bool handleOk = V6B_TryRead(
                reinterpret_cast<std::uintptr_t>(a_handle), handle);

            const bool result =
                g_hk_V6BResolveHandle.call<bool>(a_handle, a_out);

            if (returnAddress != base + 0x44C5C1 ||
                !g_cacheAuthoritative.load(std::memory_order_acquire)) {
                return result;
            }

            std::uintptr_t candidate = 0;
            const bool outOk = V6B_TryRead(
                reinterpret_cast<std::uintptr_t>(a_out), candidate);

            const auto seenNo =
                g_v6bResolveLogs.fetch_add(1, std::memory_order_relaxed);
            const bool suspicious =
                outOk && V6B_IsSuspiciousCandidate(candidate);

            // First 8 exact-callsite records establish normal baseline.
            // After that, only log suspicious candidates. This avoids burning
            // the diagnostic budget before the user presses New Game.
            if (seenNo >= 8 && !suspicious) {
                return result;
            }

            std::uint32_t entryMeta = 0;
            std::uintptr_t entryStored = 0;
            bool entryMetaOk = false;
            bool entryStoredOk = false;
            std::uintptr_t entryAddress = 0;

            if (handleOk && handle != 0) {
                const std::uint32_t index = handle & 0x000FFFFF;
                entryAddress = base + 0x20FC600 +
                    static_cast<std::uintptr_t>(index) * 0x10;
                entryMetaOk = V6B_TryRead(entryAddress, entryMeta);
                entryStoredOk =
                    V6B_TryRead(entryAddress + 0x8, entryStored);
            }

            logger::info(
                "V6B_HANDLE_PATH_PROBE resolve#{} caller=0x{:X} suspicious={} "
                "handleOk={} handle=0x{:08X} result={} outOk={} "
                "candidate=0x{:X} entry=0x{:X} metaOk={} meta=0x{:08X} "
                "storedOk={} stored=0x{:X}",
                seenNo + 1,
                returnAddress,
                suspicious,
                handleOk,
                handle,
                result,
                outOk,
                candidate,
                entryAddress,
                entryMetaOk,
                entryMeta,
                entryStoredOk,
                entryStored);

            if (outOk && candidate != 0) {
                V6B_LogCandidateFields(
                    "V6B_HANDLE_PATH_PROBE resolve-fields",
                    candidate);
            }

            spdlog::default_logger()->flush();
            return result;
        }

        inline void* __fastcall V6B_ConsumeCandidate(
            void** a_slot,
            float a_value)
        {
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();

            if (returnAddress == base + 0x44C617 &&
                g_cacheAuthoritative.load(std::memory_order_acquire)) {
                std::uintptr_t candidate = 0;
                const bool slotOk = V6B_TryRead(
                    reinterpret_cast<std::uintptr_t>(a_slot),
                    candidate);

                const auto seenNo =
                    g_v6bConsumeLogs.fetch_add(1, std::memory_order_relaxed);
                const bool suspicious =
                    slotOk && V6B_IsSuspiciousCandidate(candidate);

                if (seenNo < 8 || suspicious) {
                    logger::info(
                        "V6B_HANDLE_PATH_PROBE consume#{} caller=0x{:X} "
                        "suspicious={} slot=0x{:X} slotOk={} "
                        "candidate=0x{:X} value={}",
                        seenNo + 1,
                        returnAddress,
                        suspicious,
                        reinterpret_cast<std::uintptr_t>(a_slot),
                        slotOk,
                        candidate,
                        a_value);

                    if (slotOk && candidate != 0) {
                        V6B_LogCandidateFields(
                            "V6B_HANDLE_PATH_PROBE consume-fields",
                            candidate);
                    }

                    spdlog::default_logger()->flush();
                }
            }

            return g_hk_V6BConsumeCandidate.call<void*>(a_slot, a_value);
        }

        // V6C_HANDLE_REG_PROBE
        // Diagnostic-only observer for the registration side of the exact
        // handle-table path. No crash recovery and no executable-byte patching.
        //
        // +1767C0 ABI on AE 1.6.1170:
        //   RCX = pointer to qword slot
        //   RDX = new stored pointer
        //   RAX = RCX on return
        //
        // At the +179050 registration callsite (+17915D):
        //   RCX = &table[index].entry+8
        //   RDX = object+0x20
        //   return address = imageBase+0x179162
        inline void* __fastcall V6C_AssignHandleSlot(
            void** a_slot,
            void* a_newStoredPtr)
        {
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();

            const auto slotAddress =
                reinterpret_cast<std::uintptr_t>(a_slot);
            const auto newStored =
                reinterpret_cast<std::uintptr_t>(a_newStoredPtr);

            constexpr std::uintptr_t kEntryCount = 0x100000;
            constexpr std::uintptr_t kEntryStride = 0x10;
            constexpr std::uint32_t kTargetIndex = 0x5E55B;

            const auto tableBase = base + 0x20FC600;
            const auto firstStoredSlot = tableBase + 0x8;
            const auto tableBytes = kEntryCount * kEntryStride;

            bool tableSlot = false;
            std::uint32_t index = 0xFFFFFFFF;

            if (slotAddress >= firstStoredSlot) {
                const auto rel = slotAddress - firstStoredSlot;
                if (rel < tableBytes && (rel % kEntryStride) == 0) {
                    tableSlot = true;
                    index = static_cast<std::uint32_t>(rel / kEntryStride);
                }
            }

            const std::uintptr_t object =
                newStored >= 0x20 ? newStored - 0x20 : 0;

            const bool exactCaller =
                returnAddress == base + 0x179162;
            const bool targetIndex =
                tableSlot && index == kTargetIndex;
            const bool suspiciousObject =
                object != 0 && V6B_IsSuspiciousCandidate(object);

            bool interesting =
                exactCaller && tableSlot &&
                (targetIndex || suspiciousObject);

            const auto seenNo =
                interesting
                    ? g_v6cInterestingStores.fetch_add(
                          1, std::memory_order_relaxed)
                    : 0;

            // Exact target-index records are never capped. Non-target suspicious
            // registrations are capped to avoid flooding the diagnostic log.
            if (interesting && !targetIndex && seenNo >= 32) {
                interesting = false;
            }

            std::uintptr_t oldStored = 0;
            bool oldStoredOk = false;

            if (interesting) {
                oldStoredOk = V6B_TryRead(slotAddress, oldStored);

                logger::info(
                    "V6C_HANDLE_REG_PROBE pre#{} caller=0x{:X} "
                    "targetIndex={} suspiciousObject={} "
                    "slot=0x{:X} index=0x{:05X} "
                    "oldOk={} oldStored=0x{:X} "
                    "newStored=0x{:X} object=0x{:X}",
                    seenNo + 1,
                    returnAddress,
                    targetIndex,
                    suspiciousObject,
                    slotAddress,
                    index,
                    oldStoredOk,
                    oldStored,
                    newStored,
                    object);

                if (object != 0) {
                    V6B_LogCandidateFields(
                        "V6C_HANDLE_REG_PROBE pre-fields",
                        object);
                }
            }

            const auto result =
                g_hk_V6CAssignHandleSlot.call<void*>(
                    a_slot, a_newStoredPtr);

            if (interesting) {
                std::uintptr_t postStored = 0;
                const bool postStoredOk =
                    V6B_TryRead(slotAddress, postStored);

                logger::info(
                    "V6C_HANDLE_REG_PROBE post#{} "
                    "slot=0x{:X} index=0x{:05X} "
                    "postOk={} postStored=0x{:X} return=0x{:X}",
                    seenNo + 1,
                    slotAddress,
                    index,
                    postStoredOk,
                    postStored,
                    reinterpret_cast<std::uintptr_t>(result));

                if (object != 0) {
                    V6B_LogCandidateFields(
                        "V6C_HANDLE_REG_PROBE post-fields",
                        object);
                }

                spdlog::default_logger()->flush();
            }

            return result;
        }

        // V6D_REGISTRATION_CALLER_PROBE
        // Diagnostic-only observer at the pointer->handle registration entry.
        //
        // AE 1.6.1170 +179050 ABI:
        //   RCX = uint32_t* output handle
        //   RDX = object pointer
        //   RAX = output-handle pointer on return
        //
        // We are discovering the immediate producer of the known bad object.
        // Do not filter by caller: record suspicious unaligned objects and
        // always retain the historically stable object 0x02011D07.
        inline std::uint32_t* __fastcall V6D_RegisterHandle(
            std::uint32_t* a_outHandle,
            void* a_object)
        {
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();
            const auto object =
                reinterpret_cast<std::uintptr_t>(a_object);
            const auto outAddress =
                reinterpret_cast<std::uintptr_t>(a_outHandle);

            constexpr std::uintptr_t kKnownObject = 0x02011D07;

            const bool authoritative =
                g_cacheAuthoritative.load(std::memory_order_acquire);
            const bool knownObject = object == kKnownObject;
            const bool suspiciousObject =
                object != 0 && V6B_IsSuspiciousCandidate(object);
            const bool direct49E500 =
                returnAddress == base + 0x49E5BC;

            bool interesting =
                authoritative && (knownObject || suspiciousObject);

            const auto seenNo =
                interesting
                    ? g_v6dInterestingRegs.fetch_add(
                          1, std::memory_order_relaxed)
                    : 0;

            // Never suppress the known object. Cap other unaligned objects.
            if (interesting && !knownObject && seenNo >= 32) {
                interesting = false;
            }

            std::uint32_t outBefore = 0;
            bool outBeforeOk = false;

            if (interesting) {
                outBeforeOk = V6B_TryRead(outAddress, outBefore);

                logger::info(
                    "V6D_REGISTRATION_CALLER_PROBE pre#{} "
                    "caller=0x{:X} direct49E500={} "
                    "knownObject={} suspiciousObject={} "
                    "out=0x{:X} outBeforeOk={} outBefore=0x{:08X} "
                    "object=0x{:X}",
                    seenNo + 1,
                    returnAddress,
                    direct49E500,
                    knownObject,
                    suspiciousObject,
                    outAddress,
                    outBeforeOk,
                    outBefore,
                    object);

                if (object != 0) {
                    V6B_LogCandidateFields(
                        "V6D_REGISTRATION_CALLER_PROBE pre-fields",
                        object);
                }

                spdlog::default_logger()->flush();
            }

            const auto result =
                g_hk_V6DRegisterHandle.call<std::uint32_t*>(
                    a_outHandle, a_object);

            if (interesting) {
                std::uint32_t outAfter = 0;
                const bool outAfterOk =
                    V6B_TryRead(outAddress, outAfter);

                logger::info(
                    "V6D_REGISTRATION_CALLER_PROBE post#{} "
                    "caller=0x{:X} direct49E500={} "
                    "outAfterOk={} outAfter=0x{:08X} return=0x{:X} "
                    "object=0x{:X}",
                    seenNo + 1,
                    returnAddress,
                    direct49E500,
                    outAfterOk,
                    outAfter,
                    reinterpret_cast<std::uintptr_t>(result),
                    object);

                if (object != 0) {
                    V6B_LogCandidateFields(
                        "V6D_REGISTRATION_CALLER_PROBE post-fields",
                        object);
                }

                spdlog::default_logger()->flush();
            }

            return result;
        }

        struct V6ESelector50Summary
        {
            bool headerOk{ false };
            std::uint32_t count{ 0 };
            std::uint32_t scanned{ 0 };
            std::uint32_t keyMatches{ 0 };
            std::uint32_t nullMatches{ 0 };
            std::uint32_t resultMatches{ 0 };
            std::uint32_t firstNullIndex{ 0xFFFFFFFFu };
            std::uint32_t firstResultIndex{ 0xFFFFFFFFu };
        };

        struct V6ESelector30Summary
        {
            bool headerOk{ false };
            std::uint32_t count{ 0 };
            std::uint32_t scanned{ 0 };
            std::uint32_t keyMatches{ 0 };
            std::uint32_t firstFormId{ 0 };
        };

        inline V6ESelector50Summary V6E_InspectSelector50(
            std::uintptr_t a_collection,
            std::uintptr_t a_key,
            std::uintptr_t a_result)
        {
            V6ESelector50Summary summary{};

            if (a_collection == 0) {
                logger::info(
                    "V6E_PRODUCER_SOURCE_PROBE selector50 collection=NULL");
                return summary;
            }

            std::int32_t storageMode = 0;
            std::uint32_t count = 0;
            const bool modeOk = V6B_TryRead(
                a_collection + 0x10, storageMode);
            const bool countOk = V6B_TryRead(
                a_collection + 0x28, count);

            std::uintptr_t storageBase = 0;
            bool storageOk = false;

            if (modeOk) {
                if (storageMode < 0) {
                    storageBase = a_collection + 0x18;
                    storageOk = true;
                } else {
                    storageOk = V6B_TryRead(
                        a_collection + 0x18, storageBase);
                }
            }

            summary.headerOk =
                modeOk && countOk && storageOk && storageBase != 0;
            summary.count = count;

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE selector50-header "
                "collection=0x{:X} modeOk={} mode={} countOk={} count={} "
                "storageOk={} storage=0x{:X}",
                a_collection,
                modeOk,
                storageMode,
                countOk,
                count,
                storageOk,
                storageBase);

            if (!summary.headerOk) {
                return summary;
            }

            constexpr std::uint32_t kScanCap = 4096;
            const auto scanCount = count < kScanCap ? count : kScanCap;

            for (std::uint32_t i = 0; i < scanCount; ++i) {
                const auto entry =
                    storageBase + static_cast<std::uintptr_t>(i) * 0x10;

                std::uintptr_t key = 0;
                if (!V6B_TryRead(entry, key)) {
                    continue;
                }

                ++summary.scanned;

                if (key != a_key) {
                    continue;
                }

                ++summary.keyMatches;

                std::uintptr_t value = 0;
                const bool valueOk = V6B_TryRead(entry + 0x8, value);

                if (valueOk && value == 0) {
                    ++summary.nullMatches;
                    if (summary.firstNullIndex == 0xFFFFFFFFu) {
                        summary.firstNullIndex = i;
                    }
                }

                if (valueOk && value == a_result) {
                    ++summary.resultMatches;
                    if (summary.firstResultIndex == 0xFFFFFFFFu) {
                        summary.firstResultIndex = i;
                    }
                }

                logger::info(
                    "V6E_PRODUCER_SOURCE_PROBE selector50-match "
                    "index={} entry=0x{:X} key=0x{:X} "
                    "valueOk={} value=0x{:X} resultMatch={}",
                    i,
                    entry,
                    key,
                    valueOk,
                    value,
                    valueOk && value == a_result);
            }

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE selector50-summary "
                "count={} scanned={} keyMatches={} nullMatches={} "
                "resultMatches={} firstNull={} firstResult={} truncated={}",
                summary.count,
                summary.scanned,
                summary.keyMatches,
                summary.nullMatches,
                summary.resultMatches,
                summary.firstNullIndex,
                summary.firstResultIndex,
                count > kScanCap);

            return summary;
        }

        inline V6ESelector30Summary V6E_InspectSelector30(
            std::uintptr_t a_collection,
            std::uintptr_t a_key)
        {
            V6ESelector30Summary summary{};

            if (a_collection == 0) {
                logger::info(
                    "V6E_PRODUCER_SOURCE_PROBE selector30 collection=NULL");
                return summary;
            }

            std::uint32_t count = 0;
            const bool countOk = V6B_TryRead(
                a_collection + 0x20, count);

            std::uintptr_t storageBase = 0;
            bool storageOk = false;

            if (countOk) {
                if (count <= 1) {
                    storageBase = a_collection + 0x10;
                    storageOk = true;
                } else {
                    storageOk = V6B_TryRead(
                        a_collection + 0x10, storageBase);
                }
            }

            summary.headerOk =
                countOk && storageOk && storageBase != 0;
            summary.count = count;

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE selector30-header "
                "collection=0x{:X} countOk={} count={} "
                "storageOk={} storage=0x{:X}",
                a_collection,
                countOk,
                count,
                storageOk,
                storageBase);

            if (!summary.headerOk) {
                return summary;
            }

            constexpr std::uint32_t kScanCap = 4096;
            const auto scanCount = count < kScanCap ? count : kScanCap;

            for (std::uint32_t i = 0; i < scanCount; ++i) {
                const auto entry =
                    storageBase + static_cast<std::uintptr_t>(i) * 0x10;

                std::uintptr_t key = 0;
                if (!V6B_TryRead(entry, key)) {
                    continue;
                }

                ++summary.scanned;

                if (key != a_key) {
                    continue;
                }

                ++summary.keyMatches;

                std::uint32_t formId = 0;
                const bool formIdOk =
                    V6B_TryRead(entry + 0x8, formId);

                if (formIdOk && summary.keyMatches == 1) {
                    summary.firstFormId = formId;
                }

                logger::info(
                    "V6E_PRODUCER_SOURCE_PROBE selector30-match "
                    "index={} entry=0x{:X} key=0x{:X} "
                    "formIdOk={} formId=0x{:08X}",
                    i,
                    entry,
                    key,
                    formIdOk,
                    formId);
            }

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE selector30-summary "
                "count={} scanned={} keyMatches={} firstFormId=0x{:08X} "
                "truncated={}",
                summary.count,
                summary.scanned,
                summary.keyMatches,
                summary.firstFormId,
                count > kScanCap);

            return summary;
        }

        inline void* __fastcall V6E_SelectorAccessor(
            void* a_owner,
            std::int32_t a_selector)
        {
            const auto result =
                g_hk_V6ESelectorAccessor.call<void*>(a_owner, a_selector);

            auto& state = g_v6eThreadState;

            if (state.active &&
                reinterpret_cast<std::uintptr_t>(a_owner) == state.owner70) {
                if (a_selector == 0x50) {
                    state.selector50 =
                        reinterpret_cast<std::uintptr_t>(result);
                } else if (a_selector == 0x30) {
                    state.selector30 =
                        reinterpret_cast<std::uintptr_t>(result);
                }
            }

            return result;
        }

        inline void* __fastcall V6E_ProducerLookup(
            void* a_owner70,
            void* a_key)
        {
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();

            // +2FBA50 is a tail JMP, so +161EC0 sees the original return
            // address of the +49E58B CALL: imageBase + 0x49E590.
            const bool exact49E500 =
                returnAddress == base + 0x49E590;

            if (!exact49E500 ||
                !g_cacheAuthoritative.load(std::memory_order_acquire)) {
                return g_hk_V6EProducerLookup.call<void*>(
                    a_owner70, a_key);
            }

            const auto previousState = g_v6eThreadState;

            g_v6eThreadState = V6EThreadState{
                true,
                reinterpret_cast<std::uintptr_t>(a_owner70),
                reinterpret_cast<std::uintptr_t>(a_key),
                0,
                0
            };

            const auto result =
                g_hk_V6EProducerLookup.call<void*>(a_owner70, a_key);

            const auto completedState = g_v6eThreadState;
            g_v6eThreadState = previousState;

            constexpr std::uintptr_t kKnownObject = 0x02011D07;
            const auto resultAddress =
                reinterpret_cast<std::uintptr_t>(result);

            if (resultAddress != kKnownObject) {
                return result;
            }

            const auto seenNo =
                g_v6eKnownResults.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE result#{} "
                "caller=0x{:X} owner70=0x{:X} originalOwner=0x{:X} "
                "key=0x{:X} result=0x{:X} "
                "selector50=0x{:X} selector30=0x{:X}",
                seenNo,
                returnAddress,
                completedState.owner70,
                completedState.owner70 >= 0x70
                    ? completedState.owner70 - 0x70
                    : 0,
                completedState.key,
                resultAddress,
                completedState.selector50,
                completedState.selector30);

            V6B_LogCandidateFields(
                "V6E_PRODUCER_SOURCE_PROBE result-fields",
                resultAddress);

            const auto s50 = V6E_InspectSelector50(
                completedState.selector50,
                completedState.key,
                resultAddress);

            const auto s30 = V6E_InspectSelector30(
                completedState.selector30,
                completedState.key);

            const bool directProven =
                s50.resultMatches != 0 &&
                (s50.firstNullIndex == 0xFFFFFFFFu ||
                 s50.firstResultIndex < s50.firstNullIndex);

            const bool fallbackProven =
                s50.resultMatches == 0 &&
                s50.nullMatches != 0 &&
                completedState.selector30 != 0 &&
                s30.keyMatches != 0;

            const bool fallbackAttempted =
                completedState.selector30 != 0;

            const char* source =
                directProven
                    ? "SELECTOR50_DIRECT_PROVEN"
                    : fallbackProven
                        ? "SELECTOR30_FALLBACK_PROVEN"
                        : (s50.resultMatches != 0 && fallbackAttempted)
                            ? "AMBIGUOUS_DIRECT_VALUE_AND_FALLBACK_ATTEMPT"
                            : "UNRESOLVED";

            logger::info(
                "V6E_PRODUCER_SOURCE_PROBE classification#{} "
                "source={} directResultMatches={} directNullMatches={} "
                "fallbackAttempted={} fallbackKeyMatches={} "
                "fallbackFirstFormId=0x{:08X}",
                seenNo,
                source,
                s50.resultMatches,
                s50.nullMatches,
                fallbackAttempted,
                s30.keyMatches,
                s30.firstFormId);

            // V6G_LINKEDREF_FIXUP_LIFECYCLE summary at the proven bad consume.
            // If targetCallsAfterWrite is zero here, the target owner never
            // traversed +1580C0 after V6F observed the XLKR raw write.
            const auto v6gArmedOwner70 =
                g_v6gTargetOwner70.load(std::memory_order_acquire);
            const auto v6gDispatcherCalls =
                g_v6gDispatcherCalls.load(std::memory_order_relaxed);
            const auto v6gCallsAtWrite =
                g_v6gDispatcherCallsAtWrite.load(std::memory_order_relaxed);
            const auto v6gTargetCalls =
                g_v6gTargetCallsAfterWrite.load(std::memory_order_relaxed);
            const auto v6gCallsAfterWrite =
                v6gDispatcherCalls >= v6gCallsAtWrite
                    ? v6gDispatcherCalls - v6gCallsAtWrite
                    : 0;

            const char* v6gLifecycle =
                v6gArmedOwner70 == 0
                    ? "TARGET_NOT_ARMED"
                    : v6gArmedOwner70 != completedState.owner70
                        ? "ARMED_OWNER_MISMATCH"
                        : v6gTargetCalls != 0
                            ? "TARGET_DISPATCHER_SEEN_AFTER_XLKR"
                            : v6gCallsAfterWrite != 0
                                ? "OTHER_DISPATCH_ONLY_AFTER_XLKR"
                                : "NO_DISPATCH_AFTER_XLKR";

            logger::info(
                "V6G_LINKEDREF_FIXUP_LIFECYCLE summary#{} "
                "observedOwner70=0x{:X} armedOwner70=0x{:X} "
                "dispatcherCalls={} callsAtWrite={} callsAfterWrite={} "
                "targetCallsAfterWrite={} classification={}",
                seenNo,
                completedState.owner70,
                v6gArmedOwner70,
                v6gDispatcherCalls,
                v6gCallsAtWrite,
                v6gCallsAfterWrite,
                v6gTargetCalls,
                v6gLifecycle);

            const auto v6hInitItemCalls =
                g_v6hInitItemCalls.load(std::memory_order_relaxed);
            const auto v6hInitItemCallsAtWrite =
                g_v6hInitItemCallsAtWrite.load(std::memory_order_relaxed);
            const auto v6hTargetInitItemCalls =
                g_v6hTargetInitItemCallsAfterWrite.load(std::memory_order_relaxed);
            const auto v6hInitItemCallsAfterWrite =
                v6hInitItemCalls >= v6hInitItemCallsAtWrite
                    ? v6hInitItemCalls - v6hInitItemCallsAtWrite
                    : 0;
            const auto v6hTargetObject =
                v6gArmedOwner70 >= 0x70 ? v6gArmedOwner70 - 0x70 : 0;
            const auto v6hObservedObject =
                completedState.owner70 >= 0x70 ? completedState.owner70 - 0x70 : 0;

            const char* v6hLifecycle =
                v6gArmedOwner70 == 0
                    ? "TARGET_NOT_ARMED"
                    : v6hTargetObject != v6hObservedObject
                        ? "ARMED_OWNER_MISMATCH"
                        : v6gTargetCalls != 0
                            ? "TARGET_FIXUP_REACHED"
                            : v6hTargetInitItemCalls != 0
                                ? "TARGET_INITITEM_EARLY_EXIT"
                                : "TARGET_INITITEM_OMITTED";

            logger::info(
                "V6H_INITITEM_LIFECYCLE summary#{} "
                "observedObject=0x{:X} targetObject=0x{:X} "
                "initItemCalls={} callsAtWrite={} callsAfterWrite={} "
                "targetInitItemCallsAfterWrite={} "
                "targetDispatcherCallsAfterWrite={} classification={}",
                seenNo,
                v6hObservedObject,
                v6hTargetObject,
                v6hInitItemCalls,
                v6hInitItemCallsAtWrite,
                v6hInitItemCallsAfterWrite,
                v6hTargetInitItemCalls,
                v6gTargetCalls,
                v6hLifecycle);

            const auto v6jCharacterCalls =
                g_v6jCharacterInitItemCalls.load(std::memory_order_relaxed);
            const auto v6jCharacterCallsAtWrite =
                g_v6jCharacterCallsAtWrite.load(std::memory_order_relaxed);
            const auto v6jCharacterCallsAfterWrite =
                v6jCharacterCalls >= v6jCharacterCallsAtWrite
                    ? v6jCharacterCalls - v6jCharacterCallsAtWrite
                    : 0;
            const auto v6jCharacterTargetCalls =
                g_v6jCharacterTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            const char* v6jLifecycle =
                v6gArmedOwner70 == 0
                    ? "TARGET_NOT_ARMED"
                    : v6hTargetObject != v6hObservedObject
                        ? "ARMED_OWNER_MISMATCH"
                        : v6jCharacterTargetCalls == 0
                            ? "TARGET_CHARACTER_INITITEM_OMITTED"
                            : v6gTargetCalls != 0
                                ? "TARGET_CHARACTER_FIXUP_REACHED"
                                : v6hTargetInitItemCalls != 0
                                    ? "TARGET_CHARACTER_INITITEM_BASE_REACHED_NO_FIXUP"
                                    : "TARGET_CHARACTER_INITITEM_NO_BASE_NO_FIXUP";

            logger::info(
                "V6J_CHARACTER_INITITEM_LIFECYCLE summary#{} "
                "observedObject=0x{:X} targetObject=0x{:X} "
                "characterCalls={} callsAtWrite={} callsAfterWrite={} "
                "targetCharacterCallsAfterWrite={} "
                "targetBaseInitItemCallsAfterWrite={} "
                "targetDispatcherCallsAfterWrite={} classification={}",
                seenNo,
                v6hObservedObject,
                v6hTargetObject,
                v6jCharacterCalls,
                v6jCharacterCallsAtWrite,
                v6jCharacterCallsAfterWrite,
                v6jCharacterTargetCalls,
                v6hTargetInitItemCalls,
                v6gTargetCalls,
                v6jLifecycle);

            spdlog::default_logger()->flush();

            return result;
        }

        inline std::uintptr_t __fastcall V6F_Selector50Writer(
            void* a_owner,
            std::uintptr_t a_value,
            std::uintptr_t a_key)
        {
            constexpr std::uintptr_t kTargetKey = 0;
            constexpr std::uintptr_t kTargetValue = 0x02011D07;

            if (a_key != kTargetKey || a_value != kTargetValue) {
                return g_hk_V6FSelector50Writer.call<std::uintptr_t>(
                    a_owner, a_value, a_key);
            }

            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();
            const auto callerOffset =
                returnAddress >= base ? returnAddress - base : 0;

            const char* source =
                returnAddress == base + 0x15730D
                    ? "XLKR_4BYTE_FILE_READ"
                    : returnAddress == base + 0x15736A
                        ? "XLKR_8BYTE_FILE_READ"
                        : returnAddress == base + 0x1534F9
                            ? "PAIR_COPY_PROPAGATION"
                            : returnAddress == base + 0x36E8DA
                                ? "THUNK_36E8D5"
                                : returnAddress == base + 0x3CB3ED
                                    ? "THUNK_3CB3E8"
                                    : returnAddress == base + 0x3CFD3A
                                        ? "DIRECT_3CFD35"
                                        : "OTHER";

            const auto seenNo =
                g_v6fBadWrites.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            logger::info(
                "V6F_SELECTOR50_WRITER_PROBE pre#{} "
                "caller=0x{:X} callerOffset=+0x{:X} source={} "
                "owner=0x{:X} key=0x{:X} value=0x{:X}",
                seenNo,
                returnAddress,
                callerOffset,
                source,
                reinterpret_cast<std::uintptr_t>(a_owner),
                a_key,
                a_value);

            spdlog::default_logger()->flush();

            const auto result =
                g_hk_V6FSelector50Writer.call<std::uintptr_t>(
                    a_owner, a_value, a_key);

            // V6G_LINKEDREF_FIXUP_LIFECYCLE: arm on the first proven bad
            // selector50 write.  The V6F owner is the ExtraDataList itself
            // (TESObjectREFR + 0x70 on the reference lifecycle path).
            if (g_v6gTargetOwner70.load(std::memory_order_acquire) == 0) {
                const auto owner70 =
                    reinterpret_cast<std::uintptr_t>(a_owner);
                const auto callsAtWrite =
                    g_v6gDispatcherCalls.load(std::memory_order_relaxed);
                const auto initItemCallsAtWrite =
                    g_v6hInitItemCalls.load(std::memory_order_relaxed);

                g_v6gDispatcherCallsAtWrite.store(
                    callsAtWrite, std::memory_order_relaxed);
                g_v6gTargetCallsAfterWrite.store(
                    0, std::memory_order_relaxed);

                std::uintptr_t expected = 0;
                if (g_v6gTargetOwner70.compare_exchange_strong(
                        expected,
                        owner70,
                        std::memory_order_release,
                        std::memory_order_relaxed)) {
                    V6N_LogCallsiteSnapshot(
                        "V6F_TARGET_ARM");

                    g_v6hInitItemCallsAtWrite.store(
                        initItemCallsAtWrite, std::memory_order_relaxed);
                    g_v6hTargetInitItemCallsAfterWrite.store(
                        0, std::memory_order_relaxed);
                    g_v6jCharacterCallsAtWrite.store(
                        g_v6jCharacterInitItemCalls.load(std::memory_order_relaxed),
                        std::memory_order_relaxed);
                    g_v6jCharacterTargetCallsAfterWrite.store(
                        0, std::memory_order_relaxed);

                    const auto targetObject =
                        owner70 >= 0x70 ? owner70 - 0x70 : 0;

                    std::uintptr_t v6jTargetVtable = 0;
                    std::uintptr_t v6jTargetSlot13 = 0;
                    const bool v6jTargetVtableOk =
                        V6B_TryRead(targetObject, v6jTargetVtable);
                    const bool v6jTargetSlot13Ok =
                        v6jTargetVtableOk &&
                        V6B_TryRead(
                            v6jTargetVtable +
                                0x13 * sizeof(std::uintptr_t),
                            v6jTargetSlot13);

                    logger::info(
                        "V6J_CHARACTER_INITITEM_LIFECYCLE armed "
                        "object=0x{:X} owner70=0x{:X} "
                        "vtableOk={} vtable=0x{:X} "
                        "slot13Ok={} slot13=0x{:X}",
                        targetObject,
                        owner70,
                        v6jTargetVtableOk,
                        v6jTargetVtable,
                        v6jTargetSlot13Ok,
                        v6jTargetSlot13);

                    logger::info(
                        "V6H_INITITEM_LIFECYCLE armed "
                        "owner70=0x{:X} targetObject=0x{:X} "
                        "initItemCallsAtWrite={} v6fWrite#={}",
                        owner70,
                        targetObject,
                        initItemCallsAtWrite,
                        seenNo);

                    logger::info(
                        "V6G_LINKEDREF_FIXUP_LIFECYCLE armed "
                        "owner70=0x{:X} dispatcherCallsAtWrite={} "
                        "v6fWrite#={} result=0x{:X}",
                        owner70,
                        callsAtWrite,
                        seenNo,
                        result);
                }
            }

            logger::info(
                "V6F_SELECTOR50_WRITER_PROBE post#{} "
                "caller=0x{:X} callerOffset=+0x{:X} source={} "
                "owner=0x{:X} key=0x{:X} value=0x{:X} return=0x{:X}",
                seenNo,
                returnAddress,
                callerOffset,
                source,
                reinterpret_cast<std::uintptr_t>(a_owner),
                a_key,
                a_value,
                result);

            spdlog::default_logger()->flush();

            return result;
        }

        inline void __fastcall V6G_FixupDispatcher(
            void* a_extraDataList,
            void* a_owner)
        {
            const auto globalNo =
                g_v6gDispatcherCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto owner70 =
                reinterpret_cast<std::uintptr_t>(a_extraDataList);
            const auto armedOwner70 =
                g_v6gTargetOwner70.load(std::memory_order_acquire);
            const bool isTargetAfterWrite =
                armedOwner70 != 0 && owner70 == armedOwner70;

            std::uint64_t targetNo = 0;
            std::uintptr_t returnAddress = 0;
            std::uintptr_t callerOffset = 0;
            const char* callerClass = "NOT_TARGET";

            if (isTargetAfterWrite) {
                targetNo =
                    g_v6gTargetCallsAfterWrite.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                returnAddress =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto base = REL::Module::get().base();
                callerOffset =
                    returnAddress >= base ? returnAddress - base : 0;
                callerClass =
                    returnAddress == base + 0x2D88F9
                        ? "REFR_LIFECYCLE_2D88F4"
                        : returnAddress == base + 0x2B32F5
                            ? "ALT_LIFECYCLE_2B32F0"
                            : "OTHER_CALLER";

                logger::info(
                    "V6G_LINKEDREF_FIXUP_LIFECYCLE pre#{} global#{} "
                    "caller=0x{:X} callerOffset=+0x{:X} callerClass={} "
                    "owner70=0x{:X} originalOwner=0x{:X} armedOwner70=0x{:X}",
                    targetNo,
                    globalNo,
                    returnAddress,
                    callerOffset,
                    callerClass,
                    owner70,
                    reinterpret_cast<std::uintptr_t>(a_owner),
                    armedOwner70);
                spdlog::default_logger()->flush();
            }

            // Exactly one call to the native dispatcher. No recovery, no
            // selector accessor, no LookupByID, no InitItem replay.
            g_hk_V6GFixupDispatcher.call<void>(
                a_extraDataList, a_owner);

            if (isTargetAfterWrite) {
                logger::info(
                    "V6G_LINKEDREF_FIXUP_LIFECYCLE post#{} global#{} "
                    "callerOffset=+0x{:X} callerClass={} "
                    "owner70=0x{:X} originalOwner=0x{:X}",
                    targetNo,
                    globalNo,
                    callerOffset,
                    callerClass,
                    owner70,
                    reinterpret_cast<std::uintptr_t>(a_owner));
                spdlog::default_logger()->flush();
            }
        }

        inline void __fastcall V6H_ReferenceInitItem(void* a_owner)
        {
            const auto globalNo =
                g_v6hInitItemCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto ownerObject =
                reinterpret_cast<std::uintptr_t>(a_owner);
            const auto armedOwner70 =
                g_v6gTargetOwner70.load(std::memory_order_acquire);
            const auto targetObject =
                armedOwner70 >= 0x70 ? armedOwner70 - 0x70 : 0;
            const bool isTargetAfterWrite =
                targetObject != 0 && ownerObject == targetObject;

            std::uint64_t targetNo = 0;
            std::uintptr_t returnAddress = 0;
            std::uintptr_t callerOffset = 0;

            if (isTargetAfterWrite) {
                targetNo =
                    g_v6hTargetInitItemCallsAfterWrite.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                returnAddress =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto base = REL::Module::get().base();
                callerOffset =
                    returnAddress >= base ? returnAddress - base : 0;

                logger::info(
                    "V6H_INITITEM_LIFECYCLE pre#{} global#{} "
                    "caller=0x{:X} callerOffset=+0x{:X} "
                    "object=0x{:X} owner70=0x{:X}",
                    targetNo,
                    globalNo,
                    returnAddress,
                    callerOffset,
                    ownerObject,
                    armedOwner70);
                spdlog::default_logger()->flush();
            }

            // Exactly one call to the original reference InitItemImpl.
            // Observational only: no replay, no mutation, no recovery.
            g_hk_V6HReferenceInitItem.call<void>(a_owner);

            if (isTargetAfterWrite) {
                logger::info(
                    "V6H_INITITEM_LIFECYCLE post#{} global#{} "
                    "callerOffset=+0x{:X} object=0x{:X} owner70=0x{:X}",
                    targetNo,
                    globalNo,
                    callerOffset,
                    ownerObject,
                    armedOwner70);
                spdlog::default_logger()->flush();
            }
        }


        inline void V6P_PreVfunc10(
            SafetyHookContext& a_ctx)
        {
            const auto globalNo =
                g_v6pPreVfunc10Calls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto base =
                REL::Module::get().base();

            // At +0x692757 RBX is the containing object.
            // Observational only: never modify a_ctx.
            const auto ownerObject =
                static_cast<std::uintptr_t>(a_ctx.rbx);

            std::uintptr_t component = 0;

            const bool componentOk =
                ownerObject != 0 &&
                V6B_TryRead(
                    ownerObject + 0x150,
                    component);

            const auto subObject =
                componentOk && component != 0
                    ? component + 0x128
                    : 0;

            std::uintptr_t vtable = 0;
            std::uintptr_t vfunc10 = 0;

            const bool vtableOk =
                subObject != 0 &&
                V6B_TryRead(
                    subObject,
                    vtable);

            const bool vfunc10Ok =
                vtableOk &&
                vtable != 0 &&
                V6B_TryRead(
                    vtable + 0x10,
                    vfunc10);

            std::uint8_t flagA0 = 0;
            std::uint8_t flagA1 = 0;

            const bool flagA0Ok =
                subObject != 0 &&
                V6B_TryRead(
                    subObject + 0xA0,
                    flagA0);

            const bool flagA1Ok =
                subObject != 0 &&
                V6B_TryRead(
                    subObject + 0xA1,
                    flagA1);

            std::uintptr_t field90 = 0;

            const bool field90Ok =
                subObject != 0 &&
                V6B_TryRead(
                    subObject + 0x90,
                    field90);

            std::uint64_t field1F8 = 0;

            const bool field1F8Ok =
                field90Ok &&
                field90 != 0 &&
                V6B_TryRead(
                    field90 + 0x1F8,
                    field1F8);

            const auto expectedVfunc =
                base + 0x783620;

            const bool isExpectedVfunc =
                vfunc10Ok &&
                vfunc10 == expectedVfunc;

            const bool wouldUseField90 =
                flagA0Ok &&
                (flagA0 == 0 ||
                 (flagA1Ok && flagA1 != 0));

            const bool field90Null =
                field90Ok &&
                field90 == 0;

            const bool exactRisk =
                isExpectedVfunc &&
                field90Null;

            const auto expectedNo =
                isExpectedVfunc
                    ? g_v6pExpectedVfuncCalls.fetch_add(
                          1, std::memory_order_relaxed) + 1
                    : 0;

            const auto riskNo =
                exactRisk
                    ? g_v6pField90NullRiskCalls.fetch_add(
                          1, std::memory_order_relaxed) + 1
                    : 0;

            // Bound ordinary logging, but ALWAYS log the exact
            // +0x783620 / field90-NULL risk case.
            const bool shouldLog =
                globalNo <= 32 ||
                (isExpectedVfunc && expectedNo <= 64) ||
                exactRisk;

            if (!shouldLog) {
                return;
            }

            logger::info(
                "V6P_PRE_VFUNC10_FIELD90_NULL "
                "global#{} expectedVfunc#{} risk#{} "
                "owner=0x{:X} "
                "componentOk={} component=0x{:X} "
                "subObject=0x{:X} "
                "vtableOk={} vtable=0x{:X} "
                "vfunc10Ok={} vfunc10=0x{:X} "
                "expectedVfunc=0x{:X} isExpectedVfunc={} "
                "flagA0Ok={} flagA0=0x{:02X} "
                "flagA1Ok={} flagA1=0x{:02X} "
                "wouldUseField90={} "
                "field90Ok={} field90=0x{:X} "
                "field90Null={} "
                "field1F8Ok={} field1F8=0x{:016X}",
                globalNo,
                expectedNo,
                riskNo,
                ownerObject,
                componentOk,
                component,
                subObject,
                vtableOk,
                vtable,
                vfunc10Ok,
                vfunc10,
                expectedVfunc,
                isExpectedVfunc,
                flagA0Ok,
                static_cast<unsigned>(flagA0),
                flagA1Ok,
                static_cast<unsigned>(flagA1),
                wouldUseField90,
                field90Ok,
                field90,
                field90Null,
                field1F8Ok,
                field1F8);

            spdlog::default_logger()->flush();
        }

        inline void V6T_PostOwnerFormLookup(
            SafetyHookContext& a_ctx)
        {
            const auto globalNo =
                g_v6tPostLookupCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            // Exact state at +0x781FFF, immediately after the
            // native +0x1E01A0 call and before test rax,rax.
            //
            // Observational only: never modify a_ctx.
            const auto controller =
                static_cast<std::uintptr_t>(a_ctx.r14);

            const auto ownerFormId =
                static_cast<std::uint32_t>(a_ctx.rdi);

            const auto lookupResult =
                static_cast<std::uintptr_t>(a_ctx.rax);

            std::uint32_t lookupFormId = 0;
            std::uint8_t lookupFormType = 0;

            const bool lookupFormIdOk =
                lookupResult != 0 &&
                V6B_TryRead(
                    lookupResult + 0x14,
                    lookupFormId);

            const bool lookupFormTypeOk =
                lookupResult != 0 &&
                V6B_TryRead(
                    lookupResult + 0x1A,
                    lookupFormType);

            std::uintptr_t unk1B8 = 0;

            const bool unk1B8Ok =
                controller != 0 &&
                V6B_TryRead(
                    controller + 0x1B8,
                    unk1B8);

            const bool lookupNull =
                lookupResult == 0;

            const bool actorCharacterType =
                lookupFormTypeOk &&
                lookupFormType == 0x3E;

            const bool wouldAccept =
                !lookupNull &&
                actorCharacterType;

            const bool lookupFormIdMatchesOwner =
                lookupFormIdOk &&
                lookupFormId == ownerFormId;

            // Native constructor rejects either NULL or a
            // non-ACHR form.  A non-NULL unreadable result is
            // logged separately rather than being misclassified.
            const bool rejectedLookup =
                lookupNull ||
                (lookupFormTypeOk &&
                 lookupFormType != 0x3E);

            const bool unreadableLookup =
                !lookupNull &&
                !lookupFormTypeOk;

            const auto rejectedNo =
                rejectedLookup
                    ? g_v6tRejectedLookupCalls.fetch_add(
                          1,
                          std::memory_order_relaxed) + 1
                    : 0;

            const auto unreadableNo =
                unreadableLookup
                    ? g_v6tUnreadableLookupCalls.fetch_add(
                          1,
                          std::memory_order_relaxed) + 1
                    : 0;

            // Keep ordinary observations bounded, but always
            // log any native rejection or unreadable result.
            //
            // 8192 constructor observations is intentionally
            // generous so later V6P component-pointer correlation
            // is very unlikely to be lost.
            const bool shouldLog =
                globalNo <= 8192 ||
                rejectedLookup ||
                unreadableLookup;

            if (!shouldLog) {
                return;
            }

            logger::info(
                "V6T_POST_LOOKUP_OWNER_FORMID "
                "global#{} rejected#{} unreadable#{} "
                "controller=0x{:X} "
                "ownerFormId=0x{:08X} "
                "lookup=0x{:X} lookupNull={} "
                "lookupFormIdOk={} lookupFormId=0x{:08X} "
                "lookupFormIdMatchesOwner={} "
                "lookupFormTypeOk={} lookupFormType=0x{:02X} "
                "actorCharacterType={} wouldAccept={} "
                "unk1B8Ok={} unk1B8=0x{:X}",
                globalNo,
                rejectedNo,
                unreadableNo,
                controller,
                ownerFormId,
                lookupResult,
                lookupNull,
                lookupFormIdOk,
                lookupFormId,
                lookupFormIdMatchesOwner,
                lookupFormTypeOk,
                static_cast<unsigned>(lookupFormType),
                actorCharacterType,
                wouldAccept,
                unk1B8Ok,
                unk1B8);

            if (rejectedLookup || unreadableLookup) {
                spdlog::default_logger()->flush();
            }
        }

        inline void V6M_CallerPostCharacter(
            SafetyHookContext& a_ctx)
        {
            const auto globalNo =
                g_v6mCallerPostCharacterCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto ownerObject =
                static_cast<std::uintptr_t>(a_ctx.rbx);

            const auto armedOwner70 =
                g_v6gTargetOwner70.load(
                    std::memory_order_acquire);

            const auto targetObject =
                armedOwner70 >= 0x70
                    ? armedOwner70 - 0x70
                    : 0;

            if (targetObject == 0 ||
                ownerObject != targetObject) {
                return;
            }

            const auto targetNo =
                g_v6mCallerPostCharacterTargetCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto base =
                REL::Module::get().base();

            std::uintptr_t vtable = 0;
            std::uintptr_t slot13 = 0;

            const bool vtableOk =
                V6B_TryRead(
                    ownerObject,
                    vtable);

            const bool slot13Ok =
                vtableOk &&
                V6B_TryRead(
                    vtable + 0x98,
                    slot13);

            std::uint64_t q0 = 0;
            std::uint64_t q1 = 0;
            std::uint64_t q2 = 0;
            std::uint64_t q3 = 0;

            const bool q0Ok =
                V6B_TryRead(
                    base + 0x692560,
                    q0);

            const bool q1Ok =
                V6B_TryRead(
                    base + 0x692568,
                    q1);

            const bool q2Ok =
                V6B_TryRead(
                    base + 0x692570,
                    q2);

            const bool q3Ok =
                V6B_TryRead(
                    base + 0x692578,
                    q3);

            std::uint32_t baseCallLo = 0;
            std::uint8_t baseCallHi = 0;

            const bool baseCallLoOk =
                V6B_TryRead(
                    base + 0x692580,
                    baseCallLo);

            const bool baseCallHiOk =
                V6B_TryRead(
                    base + 0x692584,
                    baseCallHi);

            const bool baseCallBytesOk =
                baseCallLoOk &&
                baseCallHiOk &&
                baseCallLo == 0xC461ABE8u &&
                baseCallHi == 0xFFu;

            const auto baseTargetCalls =
                g_v6hTargetInitItemCallsAfterWrite.load(
                    std::memory_order_relaxed);

            const auto dispatcherTargetCalls =
                g_v6gTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            V6N_LogCallsiteSnapshot(
                "V6N_CALLER_POST_CHARACTER");

            logger::info(
                "V6M_CALLER_POST_CHARACTER target#{} global#{} "
                "return=+0x2B35A8 "
                "object=0x{:X} owner70=0x{:X} "
                "rbx=0x{:X} "
                "vtableOk={} vtable=0x{:X} "
                "slot13Ok={} slot13=0x{:X} "
                "expectedSlot13=0x{:X} "
                "characterBytesOk={}/{}/{}/{} "
                "q0=0x{:016X} q1=0x{:016X} "
                "q2=0x{:016X} q3=0x{:016X} "
                "baseCallBytesOk={} "
                "baseCallLo=0x{:08X} baseCallHi=0x{:02X} "
                "baseTargetCalls={} dispatcherTargetCalls={}",
                targetNo,
                globalNo,
                ownerObject,
                armedOwner70,
                static_cast<std::uintptr_t>(a_ctx.rbx),
                vtableOk,
                vtable,
                slot13Ok,
                slot13,
                base + 0x692560,
                q0Ok,
                q1Ok,
                q2Ok,
                q3Ok,
                q0,
                q1,
                q2,
                q3,
                baseCallBytesOk,
                baseCallLo,
                baseCallHi,
                baseTargetCalls,
                dispatcherTargetCalls);

            spdlog::default_logger()->flush();
        }

        inline void V6M_CharacterPostBase(
            SafetyHookContext& a_ctx)
        {
            const auto globalNo =
                g_v6mCharacterPostBaseCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto ownerObject =
                static_cast<std::uintptr_t>(a_ctx.rbx);

            const auto armedOwner70 =
                g_v6gTargetOwner70.load(
                    std::memory_order_acquire);

            const auto targetObject =
                armedOwner70 >= 0x70
                    ? armedOwner70 - 0x70
                    : 0;

            if (targetObject == 0 ||
                ownerObject != targetObject) {
                return;
            }

            const auto targetNo =
                g_v6mCharacterPostBaseTargetCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto base =
                REL::Module::get().base();

            std::uint64_t baseHookQ0 = 0;
            std::uint64_t baseHookQ1 = 0;

            const bool q0Ok =
                V6B_TryRead(
                    base + 0x2D8730,
                    baseHookQ0);

            const bool q1Ok =
                V6B_TryRead(
                    base + 0x2D8738,
                    baseHookQ1);

            const bool v6hEntryStable =
                g_v6mBaseHookQ0OkAtInstall &&
                g_v6mBaseHookQ1OkAtInstall &&
                q0Ok &&
                q1Ok &&
                baseHookQ0 ==
                    g_v6mBaseHookQ0AtInstall &&
                baseHookQ1 ==
                    g_v6mBaseHookQ1AtInstall;

            const auto baseTargetCalls =
                g_v6hTargetInitItemCallsAfterWrite.load(
                    std::memory_order_relaxed);

            const auto dispatcherTargetCalls =
                g_v6gTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            V6N_LogCallsiteSnapshot(
                "V6N_CHARACTER_POST_BASE");

            logger::info(
                "V6M_CHARACTER_POST_BASE target#{} global#{} "
                "return=+0x692585 "
                "object=0x{:X} owner70=0x{:X} "
                "rbx=0x{:X} "
                "v6hEntryStable={} "
                "baseHookQ0=0x{:016X} "
                "baseHookQ1=0x{:016X} "
                "baseTargetCalls={} "
                "dispatcherTargetCalls={}",
                targetNo,
                globalNo,
                ownerObject,
                armedOwner70,
                static_cast<std::uintptr_t>(a_ctx.rbx),
                v6hEntryStable,
                baseHookQ0,
                baseHookQ1,
                baseTargetCalls,
                dispatcherTargetCalls);

            spdlog::default_logger()->flush();
        }

        inline void V6L_CharacterCallsite(
            SafetyHookContext& a_ctx)
        {
            const auto globalNo =
                g_v6lCharacterCallsiteCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto ownerObject =
                static_cast<std::uintptr_t>(a_ctx.rcx);

            const auto armedOwner70 =
                g_v6gTargetOwner70.load(
                    std::memory_order_acquire);

            const auto targetObject =
                armedOwner70 >= 0x70
                    ? armedOwner70 - 0x70
                    : 0;

            if (targetObject == 0 ||
                ownerObject != targetObject) {
                return;
            }

            const auto targetNo =
                g_v6lTargetCharacterCallsiteCallsAfterWrite.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto vtable =
                static_cast<std::uintptr_t>(a_ctx.rax);

            std::uintptr_t slot13 = 0;

            const bool slot13Ok =
                vtable != 0 &&
                V6B_TryRead(
                    vtable + 0x98,
                    slot13);

            const auto base =
                REL::Module::get().base();

            const auto baseTargetCalls =
                g_v6hTargetInitItemCallsAfterWrite.load(
                    std::memory_order_relaxed);

            const auto dispatcherTargetCalls =
                g_v6gTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            logger::info(
                "V6L_CHARACTER_CALLSITE target#{} global#{} "
                "object=0x{:X} owner70=0x{:X} "
                "rcx=0x{:X} rbx=0x{:X} "
                "raxVtable=0x{:X} "
                "slot13Ok={} slot13=0x{:X} "
                "expectedSlot13=0x{:X} "
                "baseTargetCalls={} dispatcherTargetCalls={}",
                targetNo,
                globalNo,
                ownerObject,
                armedOwner70,
                static_cast<std::uintptr_t>(a_ctx.rcx),
                static_cast<std::uintptr_t>(a_ctx.rbx),
                vtable,
                slot13Ok,
                slot13,
                base + 0x692560,
                baseTargetCalls,
                dispatcherTargetCalls);

            spdlog::default_logger()->flush();
        }

        inline void __fastcall V6J_CharacterInitItem(void* a_owner)
        {
            const auto globalNo =
                g_v6jCharacterInitItemCalls.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto ownerObject =
                reinterpret_cast<std::uintptr_t>(a_owner);
            const auto armedOwner70 =
                g_v6gTargetOwner70.load(std::memory_order_acquire);
            const auto targetObject =
                armedOwner70 >= 0x70 ? armedOwner70 - 0x70 : 0;
            const bool isTargetAfterWrite =
                targetObject != 0 && ownerObject == targetObject;

            if (!isTargetAfterWrite) {
                g_hk_V6JCharacterInitItem.call<void>(a_owner);
                return;
            }

            const auto targetNo =
                g_v6jCharacterTargetCallsAfterWrite.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto base = REL::Module::get().base();
            const auto callerOffset =
                returnAddress >= base ? returnAddress - base : 0;

            std::uintptr_t vtable = 0;
            std::uintptr_t slot13 = 0;
            const bool vtableOk =
                V6B_TryRead(ownerObject, vtable);
            const bool slot13Ok =
                vtableOk &&
                V6B_TryRead(
                    vtable + 0x13 * sizeof(std::uintptr_t),
                    slot13);

            const auto baseBefore =
                g_v6hTargetInitItemCallsAfterWrite.load(
                    std::memory_order_relaxed);
            const auto dispatcherBefore =
                g_v6gTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            logger::info(
                "V6J_CHARACTER_INITITEM_LIFECYCLE pre#{} global#{} "
                "caller=0x{:X} callerOffset=+0x{:X} "
                "object=0x{:X} owner70=0x{:X} "
                "vtableOk={} vtable=0x{:X} "
                "slot13Ok={} slot13=0x{:X} "
                "baseCallsBefore={} dispatcherCallsBefore={}",
                targetNo,
                globalNo,
                returnAddress,
                callerOffset,
                ownerObject,
                armedOwner70,
                vtableOk,
                vtable,
                slot13Ok,
                slot13,
                baseBefore,
                dispatcherBefore);
            spdlog::default_logger()->flush();

            // Exactly one call to the original Character slot-13 method.
            // Observational only: no replay, no mutation, no recovery.
            g_hk_V6JCharacterInitItem.call<void>(a_owner);

            const auto baseAfter =
                g_v6hTargetInitItemCallsAfterWrite.load(
                    std::memory_order_relaxed);
            const auto dispatcherAfter =
                g_v6gTargetCallsAfterWrite.load(
                    std::memory_order_relaxed);

            logger::info(
                "V6J_CHARACTER_INITITEM_LIFECYCLE post#{} global#{} "
                "callerOffset=+0x{:X} object=0x{:X} owner70=0x{:X} "
                "baseCallsBefore={} baseCallsAfter={} "
                "dispatcherCallsBefore={} dispatcherCallsAfter={}",
                targetNo,
                globalNo,
                callerOffset,
                ownerObject,
                armedOwner70,
                baseBefore,
                baseAfter,
                dispatcherBefore,
                dispatcherAfter);
            spdlog::default_logger()->flush();
        }
#endif

        // v1.22.84: Captured form map inner pointer for cache-update-on-SetAt.
        // The global form map pointer is at RVA +0x20FBB88 (from GetFormByNumericId).
        // SetAt receives this+8 (inner struct past vtable/header). Set lazily on
        // first GetFormByNumericId call that sees a non-null form map.
        inline std::atomic<void*> g_formMapInner{ nullptr };

        // V6U_RUNTIME_FORM_CACHE_TRACE
        // Observational only. Trace runtime 0xFFxxxxxx form cache lifecycle,
        // especially the V6T-proven failing owner form 0xFF00116A.
        inline constexpr std::uint32_t kV6UTargetFormId = 0xFF00116Au;

        // V72_PLAYER14_CACHE_PATH_PROBE
        // Observational-only probe for the special Player reference form 0x00000014.
        // No extra native lookups, no cache writes, no result substitution.
        inline constexpr std::uint32_t kV72PlayerFormId = 0x00000014u;
        inline std::atomic<std::uint64_t> g_v72PlayerGetFormCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v72PlayerAddFormCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v72PlayerRemoveCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v72PlayerSetAtCalls{ 0 };
        inline std::atomic<std::uint64_t> g_v72PlayerNativeInsertPosts{ 0 };

        // V73_PLAYER14_SINGLETON_COMPARE
        // Read-only comparison between the authoritative custom-cache pointer and
        // PlayerCharacter::GetSingleton(). Never writes either object or cache.
        inline std::atomic<std::uint64_t> g_v73PlayerSingletonMismatchCount{ 0 };

        // V6V_TARGET_CALLER_TRACE
        // Observational only. For the exact V6T/V6U target 0xFF00116A,
        // record caller identity and RemoveAt map identity. No extra engine
        // lookups, no register/memory writes, no result substitution.
        inline std::atomic<std::uint64_t> g_v6uSetAtRuntimeLogs{ 0 };
        inline std::atomic<std::uint64_t> g_v6uAddFormRuntimeLogs{ 0 };
        inline std::atomic<std::uint64_t> g_v6uRemoveRuntimeLogs{ 0 };
        inline std::atomic<std::uint64_t> g_v6uAuthoritativeMissLogs{ 0 };

        inline bool V6U_IsRuntimeFormId(std::uint32_t a_formId)
        {
            return (a_formId & 0xFF000000u) == 0xFF000000u;
        }

        inline bool V6U_CacheLookup(
            std::uint32_t a_formId,
            RE::TESForm*& a_out)
        {
            const std::uint8_t masterId =
                static_cast<std::uint8_t>((a_formId >> 24) & 0xFFu);
            const std::uint32_t baseId = a_formId & 0x00FFFFFFu;
            auto& shard = g_formCache[masterId];
            std::shared_lock lock(shard.mutex);
            auto it = shard.map.find(baseId);
            if (it == shard.map.end()) {
                a_out = nullptr;
                return false;
            }
            a_out = it->second;
            return true;
        }

        template <class T>
        inline bool V6U_TryRead(const void* a_address, T& a_out)
        {
            if (!a_address) {
                return false;
            }

            SIZE_T bytesRead = 0;
            return ReadProcessMemory(
                       GetCurrentProcess(),
                       a_address,
                       &a_out,
                       sizeof(T),
                       &bytesRead) != FALSE &&
                   bytesRead == sizeof(T);
        }

        // V6Z_NATIVE_INSERT_POSTCALL_TRACE
        //
        // Observational-only post-call probes for the three AE 1.6.1170
        // canonical form-map insertion callsites statically confirmed by V6Y:
        //   +0x1DDC10 -> +0x1E1CF0, post at +0x1DDC15, form in RSI
        //   +0x1DDC61 -> +0x1E1CF0, post at +0x1DDC66, form in RSI
        //   +0x1E160E -> +0x1E1CF0, post at +0x1E1613, form in R14
        //
        // The native insert has already returned at each hook point. V6Z logs
        // the preserved form pointer, formID, RAX/AL, and PRE-mirror cache state.
        // V70 then mirrors successful runtime-form inserts into g_formCache only.
        // No register writes, no engine-memory writes, no call replay, no result
        // substitution, and no native lookup are performed by these post-call hooks.
        inline SafetyHookMid g_hk_V6ZInsertPost1DDC15{};
        inline SafetyHookMid g_hk_V6ZInsertPost1DDC66{};
        inline SafetyHookMid g_hk_V6ZInsertPost1E1613{};
        inline std::atomic<std::uint64_t> g_v6zInsertPost1DDC15Logs{ 0 };
        inline std::atomic<std::uint64_t> g_v6zInsertPost1DDC66Logs{ 0 };
        inline std::atomic<std::uint64_t> g_v6zInsertPost1E1613Logs{ 0 };

        // V70_CANONICAL_RUNTIME_INSERT_CACHE_MIRROR
        // Repair-side counters only; the existing V6Z counters remain diagnostic.
        inline std::atomic<std::uint64_t> g_v70RuntimeInsertMirrors{ 0 };
        inline std::atomic<std::uint64_t> g_v70TargetInsertMirrors{ 0 };
        inline std::atomic<std::uint64_t> g_v70NativeResultRejects{ 0 };

        inline void V6Z_LogNativeInsertPost(
            SafetyHookContext& a_ctx,
            std::uintptr_t a_form,
            std::uintptr_t a_siteRva,
            std::atomic<std::uint64_t>& a_counter)
        {
            std::uint32_t formId = 0;
            const bool formIdOk =
                a_form != 0 &&
                V6U_TryRead(
                    reinterpret_cast<const void*>(a_form + 0x14),
                    formId);

            const bool v72Player14 =
                formIdOk && formId == kV72PlayerFormId;

            if (v72Player14) {
                RE::TESForm* v72CachePtr = nullptr;
                const bool v72CacheHas =
                    V6U_CacheLookup(formId, v72CachePtr);
                const auto v72No =
                    g_v72PlayerNativeInsertPosts.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=NativeInsertPost "
                    "call#{} site=+0x{:X} nativeResultRax=0x{:X} "
                    "nativeResultAl=0x{:02X} formID=0x{:08X} form=0x{:X} "
                    "cacheHas={} cachePtr=0x{:X} cacheAuthoritative={}",
                    v72No, a_siteRva,
                    static_cast<std::uintptr_t>(a_ctx.rax),
                    static_cast<unsigned>(static_cast<std::uint8_t>(a_ctx.rax)),
                    formId, a_form, v72CacheHas,
                    reinterpret_cast<std::uintptr_t>(v72CachePtr),
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                spdlog::default_logger()->flush();

                auto* v73PlayerSingleton = RE::PlayerCharacter::GetSingleton();
                logger::info(
                    "V73_PLAYER14_SINGLETON_COMPARE path=NativeInsertPost "
                    "form=0x{:X} singleton=0x{:X} same={}",
                    a_form,
                    reinterpret_cast<std::uintptr_t>(v73PlayerSingleton),
                    v73PlayerSingleton != nullptr &&
                        reinterpret_cast<std::uintptr_t>(v73PlayerSingleton) == a_form);
                spdlog::default_logger()->flush();
            }

            // V70 mirror remains runtime-form-only. Player 0x14 is observed but
            // never inserted into the custom cache by this V72 diagnostic.
            if (!formIdOk || !V6U_IsRuntimeFormId(formId)) {
                return;
            }

            const auto runtimeNo =
                a_counter.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            RE::TESForm* cachePtr = nullptr;
            const bool cacheHas =
                V6U_CacheLookup(formId, cachePtr);

            const bool exactTarget =
                formId == kV6UTargetFormId;

            const auto nativeResultAl =
                static_cast<std::uint8_t>(a_ctx.rax);

            // Preserve V6Z as a PRE-mirror observation. Logging is bounded, but
            // the V70 coherence repair below is NOT bounded by this log throttle.
            const bool shouldLogV6Z =
                exactTarget || runtimeNo <= 128;

            if (shouldLogV6Z) {
                logger::info(
                    "V6Z_NATIVE_INSERT_POSTCALL_TRACE "
                    "site=+0x{:X} runtime#{} exactTarget={} "
                    "nativeResultRax=0x{:X} nativeResultAl=0x{:02X} "
                    "formID=0x{:08X} form=0x{:X} "
                    "cacheHas={} cachePtr=0x{:X} "
                    "cacheAuthoritative={}",
                    a_siteRva,
                    runtimeNo,
                    exactTarget,
                    static_cast<std::uintptr_t>(a_ctx.rax),
                    static_cast<unsigned>(nativeResultAl),
                    formId,
                    a_form,
                    cacheHas,
                    reinterpret_cast<std::uintptr_t>(cachePtr),
                    g_cacheAuthoritative.load(
                        std::memory_order_acquire));
            }

            // V70_CANONICAL_RUNTIME_INSERT_CACHE_MIRROR
            //
            // V6Y statically proved these three post-call sites are canonical
            // global form-map insertion callsites. V6Z runtime proved the crash
            // target is inserted successfully at +0x1DDC66 with AL=1 while the
            // authoritative custom cache remains empty. Mirror only successful
            // 0xFFxxxxxx runtime inserts, AFTER the native call has completed.
            // RemoveAt already erases the same cache entry on native removal.
            bool mirrored = false;
            bool cacheAfter = cacheHas;
            RE::TESForm* cacheAfterPtr = cachePtr;
            std::uint64_t mirrorNo = 0;

            if (nativeResultAl == 0x01) {
                const auto masterId =
                    static_cast<std::uint8_t>((formId >> 24) & 0xFFu);
                const auto baseId =
                    static_cast<std::uint32_t>(formId & 0x00FFFFFFu);
                auto* const formPtr =
                    reinterpret_cast<RE::TESForm*>(a_form);

                {
                    auto& shard = g_formCache[masterId];
                    std::unique_lock lock(shard.mutex);
                    shard.map.insert_or_assign(baseId, formPtr);
                }

                mirrored = true;
                mirrorNo =
                    g_v70RuntimeInsertMirrors.fetch_add(
                        1, std::memory_order_relaxed) + 1;

                if (exactTarget) {
                    g_v70TargetInsertMirrors.fetch_add(
                        1, std::memory_order_relaxed);
                }

                cacheAfter =
                    V6U_CacheLookup(formId, cacheAfterPtr);
            } else {
                g_v70NativeResultRejects.fetch_add(
                    1, std::memory_order_relaxed);
            }

            if (mirrored && (exactTarget || mirrorNo <= 128)) {
                logger::info(
                    "V70_CANONICAL_RUNTIME_INSERT_CACHE_MIRROR "
                    "site=+0x{:X} mirror#{} exactTarget={} "
                    "nativeResultAl=0x{:02X} "
                    "formID=0x{:08X} form=0x{:X} "
                    "cacheBefore={} cacheBeforePtr=0x{:X} "
                    "cacheAfter={} cacheAfterPtr=0x{:X} "
                    "cacheAuthoritative={}",
                    a_siteRva,
                    mirrorNo,
                    exactTarget,
                    static_cast<unsigned>(nativeResultAl),
                    formId,
                    a_form,
                    cacheHas,
                    reinterpret_cast<std::uintptr_t>(cachePtr),
                    cacheAfter,
                    reinterpret_cast<std::uintptr_t>(cacheAfterPtr),
                    g_cacheAuthoritative.load(
                        std::memory_order_acquire));
            }

            if (!mirrored && exactTarget) {
                logger::warn(
                    "V70_CANONICAL_RUNTIME_INSERT_CACHE_MIRROR "
                    "TARGET_NOT_MIRRORED site=+0x{:X} "
                    "nativeResultAl=0x{:02X} formID=0x{:08X} form=0x{:X}",
                    a_siteRva,
                    static_cast<unsigned>(nativeResultAl),
                    formId,
                    a_form);
            }

            if (exactTarget) {
                spdlog::default_logger()->flush();
            }
        }

        inline void V6Z_InsertPost1DDC15(
            SafetyHookContext& a_ctx)
        {
            V6Z_LogNativeInsertPost(
                a_ctx,
                static_cast<std::uintptr_t>(a_ctx.rsi),
                0x1DDC15,
                g_v6zInsertPost1DDC15Logs);
        }

        inline void V6Z_InsertPost1DDC66(
            SafetyHookContext& a_ctx)
        {
            V6Z_LogNativeInsertPost(
                a_ctx,
                static_cast<std::uintptr_t>(a_ctx.rsi),
                0x1DDC66,
                g_v6zInsertPost1DDC66Logs);
        }

        inline void V6Z_InsertPost1E1613(
            SafetyHookContext& a_ctx)
        {
            V6Z_LogNativeInsertPost(
                a_ctx,
                static_cast<std::uintptr_t>(a_ctx.r14),
                0x1E1613,
                g_v6zInsertPost1E1613Logs);
        }

        inline SafetyHookInline g_hk_SetAtA{};
        inline SafetyHookInline g_hk_SetAtB{};

        // SetAt signature: __fastcall(this, key_ptr, value_ptr_or_functor)
        // We use a generic 4-arg signature to forward all register args.
        // Return value is in RAX (varies by template: bool, iterator pair, etc.)
        inline std::uint64_t __fastcall BSTHashMap_SetAt_A(
            void* a_this, void* a_key, void* a_value, void* a_extra)
        {
            g_setAtCallCount.fetch_add(1, std::memory_order_relaxed);

            std::uint32_t v6uFormId = 0;
            RE::TESForm* v6uFormPtr = nullptr;
            const bool v6uKeyReadOk =
                V6U_TryRead(a_key, v6uFormId);
            const bool v6uValueReadOk =
                V6U_TryRead(a_value, v6uFormPtr);
            if (v6uKeyReadOk && v6uFormId == kV72PlayerFormId) {
                RE::TESForm* v72CachePtr = nullptr;
                const bool v72CacheHas =
                    V6U_CacheLookup(v6uFormId, v72CachePtr);
                const auto v72No =
                    g_v72PlayerSetAtCalls.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=SetAtPre call#{} "
                    "formID=0x{:08X} form=0x{:X} aThis=0x{:X} "
                    "formMapInner=0x{:X} targetMap={} valueReadOk={} "
                    "cacheHas={} cachePtr=0x{:X} cacheAuthoritative={}",
                    v72No, v6uFormId,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(
                        g_formMapInner.load(std::memory_order_acquire)),
                    a_this == g_formMapInner.load(std::memory_order_acquire),
                    v6uValueReadOk, v72CacheHas,
                    reinterpret_cast<std::uintptr_t>(v72CachePtr),
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                spdlog::default_logger()->flush();
            }
            const bool v6uRuntime =
                v6uKeyReadOk && V6U_IsRuntimeFormId(v6uFormId);
            const auto v6uMapInnerBefore =
                g_formMapInner.load(std::memory_order_acquire);
            RE::TESForm* v6uCacheBeforePtr = nullptr;
            const bool v6uCacheBefore =
                v6uRuntime && V6U_CacheLookup(v6uFormId, v6uCacheBeforePtr);
            const auto v6uLogNo = v6uRuntime
                ? g_v6uSetAtRuntimeLogs.fetch_add(1, std::memory_order_relaxed) + 1
                : 0;
            const bool v6uShouldLog = v6uRuntime &&
                (v6uFormId == kV6UTargetFormId || v6uLogNo <= 256);

            if (v6uFormId == kV6UTargetFormId) {
                const auto v6vCaller =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto v6vBase = REL::Module::get().base();
                const auto v6vCallerRva =
                    v6vCaller >= v6vBase ? v6vCaller - v6vBase : 0;
                logger::info(
                    "V6V_TARGET_CALLER_TRACE path=SetAtA "
                    "caller=0x{:X} callerRva=+0x{:X} "
                    "aThis=0x{:X} formMapInner=0x{:X} targetMap={} "
                    "form=0x{:X} keyReadOk={} valueReadOk={}",
                    v6vCaller, v6vCallerRva,
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(v6uMapInnerBefore),
                    a_this == v6uMapInnerBefore,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    v6uKeyReadOk, v6uValueReadOk);
                spdlog::default_logger()->flush();
            }

            if (v6uShouldLog) {
                logger::info(
                    "V6U_RUNTIME_FORM_CACHE_TRACE path=SetAtA phase=PRE "
                    "runtime#{} formID=0x{:08X} keyReadOk={} valueReadOk={} "
                    "form=0x{:X} aThis=0x{:X} formMapInner=0x{:X} "
                    "targetMap={} cacheBefore={} cacheBeforePtr=0x{:X}",
                    v6uLogNo, v6uFormId,
                    v6uKeyReadOk, v6uValueReadOk,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(v6uMapInnerBefore),
                    a_this == v6uMapInnerBefore,
                    v6uCacheBefore,
                    reinterpret_cast<std::uintptr_t>(v6uCacheBeforePtr));
            }

            if (g_hashMapSetAtLock.test_and_set(std::memory_order_acquire)) {
                // Contended — spin with pause + backoff (Sleep(0) yields after 64 spins)
                g_setAtContentionCount.fetch_add(1, std::memory_order_relaxed);
                int spins = 0;
                do {
                    _mm_pause();
                    if (++spins > 64) { Sleep(0); spins = 0; }
                } while (g_hashMapSetAtLock.test_and_set(std::memory_order_acquire));
            }
            auto result = g_hk_SetAtA.call<std::uint64_t>(a_this, a_key, a_value, a_extra);
            g_hashMapSetAtLock.clear(std::memory_order_release);

            // v1.22.84: If this SetAt targets the global form map, update our
            // sharded cache so GetFormByNumericId never falls through to the
            // native unbounded find loop for newly-inserted forms.
            void* expectedInner = g_formMapInner.load(std::memory_order_acquire);
            if (expectedInner != nullptr && a_this == expectedInner) {
                auto formId = *reinterpret_cast<std::uint32_t*>(a_key);
                auto* formPtr = *reinterpret_cast<RE::TESForm**>(a_value);
                if (formPtr != nullptr) {
                    const std::uint8_t  masterId = (formId & 0xFF000000) >> 24;
                    const std::uint32_t baseId   = (formId & 0x00FFFFFF);
                    std::unique_lock lock(g_formCache[masterId].mutex);
                    g_formCache[masterId].map.insert_or_assign(baseId, formPtr);
                    g_setAtCacheUpdates.fetch_add(1, std::memory_order_relaxed);
                }
            }

            if (v6uShouldLog) {
                RE::TESForm* v6uCacheAfterPtr = nullptr;
                const bool v6uCacheAfter =
                    V6U_CacheLookup(v6uFormId, v6uCacheAfterPtr);
                logger::info(
                    "V6U_RUNTIME_FORM_CACHE_TRACE path=SetAtA phase=POST "
                    "runtime#{} formID=0x{:08X} keyReadOk={} valueReadOk={} "
                    "form=0x{:X} aThis=0x{:X} formMapInner=0x{:X} "
                    "targetMap={} cacheBefore={} cacheAfter={} "
                    "cacheAfterPtr=0x{:X}",
                    v6uLogNo, v6uFormId,
                    v6uKeyReadOk, v6uValueReadOk,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(expectedInner),
                    a_this == expectedInner,
                    v6uCacheBefore, v6uCacheAfter,
                    reinterpret_cast<std::uintptr_t>(v6uCacheAfterPtr));
                if (v6uFormId == kV6UTargetFormId) {
                    spdlog::default_logger()->flush();
                }
            }

            return result;
        }

        inline std::uint64_t __fastcall BSTHashMap_SetAt_B(
            void* a_this, void* a_key, void* a_value, void* a_extra)
        {
            g_setAtCallCount.fetch_add(1, std::memory_order_relaxed);

            std::uint32_t v6uFormId = 0;
            RE::TESForm* v6uFormPtr = nullptr;
            const bool v6uKeyReadOk =
                V6U_TryRead(a_key, v6uFormId);
            const bool v6uValueReadOk =
                V6U_TryRead(a_value, v6uFormPtr);
            if (v6uKeyReadOk && v6uFormId == kV72PlayerFormId) {
                RE::TESForm* v72CachePtr = nullptr;
                const bool v72CacheHas =
                    V6U_CacheLookup(v6uFormId, v72CachePtr);
                const auto v72No =
                    g_v72PlayerSetAtCalls.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=SetAtPre call#{} "
                    "formID=0x{:08X} form=0x{:X} aThis=0x{:X} "
                    "formMapInner=0x{:X} targetMap={} valueReadOk={} "
                    "cacheHas={} cachePtr=0x{:X} cacheAuthoritative={}",
                    v72No, v6uFormId,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(
                        g_formMapInner.load(std::memory_order_acquire)),
                    a_this == g_formMapInner.load(std::memory_order_acquire),
                    v6uValueReadOk, v72CacheHas,
                    reinterpret_cast<std::uintptr_t>(v72CachePtr),
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                spdlog::default_logger()->flush();
            }
            const bool v6uRuntime =
                v6uKeyReadOk && V6U_IsRuntimeFormId(v6uFormId);
            const auto v6uMapInnerBefore =
                g_formMapInner.load(std::memory_order_acquire);
            RE::TESForm* v6uCacheBeforePtr = nullptr;
            const bool v6uCacheBefore =
                v6uRuntime && V6U_CacheLookup(v6uFormId, v6uCacheBeforePtr);
            const auto v6uLogNo = v6uRuntime
                ? g_v6uSetAtRuntimeLogs.fetch_add(1, std::memory_order_relaxed) + 1
                : 0;
            const bool v6uShouldLog = v6uRuntime &&
                (v6uFormId == kV6UTargetFormId || v6uLogNo <= 256);

            if (v6uFormId == kV6UTargetFormId) {
                const auto v6vCaller =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto v6vBase = REL::Module::get().base();
                const auto v6vCallerRva =
                    v6vCaller >= v6vBase ? v6vCaller - v6vBase : 0;
                logger::info(
                    "V6V_TARGET_CALLER_TRACE path=SetAtB "
                    "caller=0x{:X} callerRva=+0x{:X} "
                    "aThis=0x{:X} formMapInner=0x{:X} targetMap={} "
                    "form=0x{:X} keyReadOk={} valueReadOk={}",
                    v6vCaller, v6vCallerRva,
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(v6uMapInnerBefore),
                    a_this == v6uMapInnerBefore,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    v6uKeyReadOk, v6uValueReadOk);
                spdlog::default_logger()->flush();
            }

            if (v6uShouldLog) {
                logger::info(
                    "V6U_RUNTIME_FORM_CACHE_TRACE path=SetAtB phase=PRE "
                    "runtime#{} formID=0x{:08X} keyReadOk={} valueReadOk={} "
                    "form=0x{:X} aThis=0x{:X} formMapInner=0x{:X} "
                    "targetMap={} cacheBefore={} cacheBeforePtr=0x{:X}",
                    v6uLogNo, v6uFormId,
                    v6uKeyReadOk, v6uValueReadOk,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(v6uMapInnerBefore),
                    a_this == v6uMapInnerBefore,
                    v6uCacheBefore,
                    reinterpret_cast<std::uintptr_t>(v6uCacheBeforePtr));
            }

            if (g_hashMapSetAtLock.test_and_set(std::memory_order_acquire)) {
                g_setAtContentionCount.fetch_add(1, std::memory_order_relaxed);
                int spins = 0;
                do {
                    _mm_pause();
                    if (++spins > 64) { Sleep(0); spins = 0; }
                } while (g_hashMapSetAtLock.test_and_set(std::memory_order_acquire));
            }
            auto result = g_hk_SetAtB.call<std::uint64_t>(a_this, a_key, a_value, a_extra);
            g_hashMapSetAtLock.clear(std::memory_order_release);

            // v1.22.84: Same form-map cache update as SetAt_A above.
            void* expectedInner = g_formMapInner.load(std::memory_order_acquire);
            if (expectedInner != nullptr && a_this == expectedInner) {
                auto formId = *reinterpret_cast<std::uint32_t*>(a_key);
                auto* formPtr = *reinterpret_cast<RE::TESForm**>(a_value);
                if (formPtr != nullptr) {
                    const std::uint8_t  masterId = (formId & 0xFF000000) >> 24;
                    const std::uint32_t baseId   = (formId & 0x00FFFFFF);
                    std::unique_lock lock(g_formCache[masterId].mutex);
                    g_formCache[masterId].map.insert_or_assign(baseId, formPtr);
                    g_setAtCacheUpdates.fetch_add(1, std::memory_order_relaxed);
                }
            }

            if (v6uShouldLog) {
                RE::TESForm* v6uCacheAfterPtr = nullptr;
                const bool v6uCacheAfter =
                    V6U_CacheLookup(v6uFormId, v6uCacheAfterPtr);
                logger::info(
                    "V6U_RUNTIME_FORM_CACHE_TRACE path=SetAtB phase=POST "
                    "runtime#{} formID=0x{:08X} keyReadOk={} valueReadOk={} "
                    "form=0x{:X} aThis=0x{:X} formMapInner=0x{:X} "
                    "targetMap={} cacheBefore={} cacheAfter={} "
                    "cacheAfterPtr=0x{:X}",
                    v6uLogNo, v6uFormId,
                    v6uKeyReadOk, v6uValueReadOk,
                    reinterpret_cast<std::uintptr_t>(v6uFormPtr),
                    reinterpret_cast<std::uintptr_t>(a_this),
                    reinterpret_cast<std::uintptr_t>(expectedInner),
                    a_this == expectedInner,
                    v6uCacheBefore, v6uCacheAfter,
                    reinterpret_cast<std::uintptr_t>(v6uCacheAfterPtr));
                if (v6uFormId == kV6UTargetFormId) {
                    spdlog::default_logger()->flush();
                }
            }

            return result;
        }

        inline SafetyHookInline g_hk_GetFormByNumericId{};

        inline RE::TESForm* TESForm_GetFormByNumericId(RE::FormID a_formId)
        {
            const std::uint8_t  masterId = (a_formId & 0xFF000000) >> 24;
            const std::uint32_t baseId = (a_formId & 0x00FFFFFF);

            auto& shard = g_formCache[masterId];

            // lookup form in our cache first (shared/read lock)
            {
                std::shared_lock lock(shard.mutex);
                auto it = shard.map.find(baseId);
                if (it != shard.map.end()) {
                    if (a_formId == kV72PlayerFormId) {
                        const auto v72No =
                            g_v72PlayerGetFormCalls.fetch_add(
                                1, std::memory_order_relaxed) + 1;
                        auto* v73PlayerSingleton = RE::PlayerCharacter::GetSingleton();
                        const bool v73SingletonPresent = v73PlayerSingleton != nullptr;
                        const bool v73Same =
                            v73SingletonPresent &&
                            static_cast<RE::TESForm*>(v73PlayerSingleton) == it->second;
                        std::uint64_t v73MismatchNo = 0;
                        if (v73SingletonPresent && !v73Same) {
                            v73MismatchNo =
                                g_v73PlayerSingletonMismatchCount.fetch_add(
                                    1, std::memory_order_relaxed) + 1;
                        }

                        // V73 reduces V72's 56k-per-run cache-hit logging: keep
                        // the first few hits, every 10kth hit, and every genuine
                        // singleton/cache mismatch. Pointer comparison still runs
                        // on every natural Player14 cache hit and is read-only.
                        const bool v73Sample =
                            v72No <= 4 || (v72No % 10000u) == 0u ||
                            (v73SingletonPresent && !v73Same);
                        if (v73Sample) {
                            logger::info(
                                "V72_PLAYER14_CACHE_PATH path=GetForm call#{} "
                                "phase=CacheHit formID=0x{:08X} cachePtr=0x{:X} "
                                "cacheAuthoritative={}",
                                v72No, a_formId,
                                reinterpret_cast<std::uintptr_t>(it->second),
                                g_cacheAuthoritative.load(std::memory_order_acquire));
                            logger::info(
                                "V73_PLAYER14_SINGLETON_COMPARE path=GetFormCacheHit "
                                "call#{} cachePtr=0x{:X} singleton=0x{:X} "
                                "singletonPresent={} same={} mismatch#={}",
                                v72No,
                                reinterpret_cast<std::uintptr_t>(it->second),
                                reinterpret_cast<std::uintptr_t>(v73PlayerSingleton),
                                v73SingletonPresent, v73Same, v73MismatchNo);
                            spdlog::default_logger()->flush();
                        }
                    }
                    return it->second;
                }
            }

            if (a_formId == kV72PlayerFormId) {
                const auto v72No =
                    g_v72PlayerGetFormCalls.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                const auto v72Caller =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto v72Base = REL::Module::get().base();
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=GetForm call#{} "
                    "phase=CacheMiss callerRva=+0x{:X} formID=0x{:08X} "
                    "cacheAuthoritative={}",
                    v72No,
                    v72Caller >= v72Base ? v72Caller - v72Base : 0,
                    a_formId,
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                spdlog::default_logger()->flush();
            }

            // v1.22.86: After kDataLoaded, the cache is authoritative.
            // All ESM forms were cached during loading (AddFormToDataHandler).
            // New forms from New Game come through SetAt hooks.
            // NEVER fall through to native BSTHashMap::find — its bucket chains
            // are corrupted by grow/rehash races under Wine (freed bucket arrays
            // get reused for string allocations → ASCII data read as pointers →
            // infinite loop in unpatched find sites → freeze).
            if (g_cacheAuthoritative.load(std::memory_order_acquire)) {
                if (V6U_IsRuntimeFormId(a_formId)) {
                    const auto missNo =
                        g_v6uAuthoritativeMissLogs.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    if (a_formId == kV6UTargetFormId) {
                        const auto v6vCaller =
                            reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                        const auto v6vBase = REL::Module::get().base();
                        const auto v6vCallerRva =
                            v6vCaller >= v6vBase ? v6vCaller - v6vBase : 0;
                        logger::info(
                            "V6V_TARGET_CALLER_TRACE path=GetForm "
                            "miss#{} caller=0x{:X} callerRva=+0x{:X} "
                            "formID=0x{:08X}",
                            missNo, v6vCaller, v6vCallerRva, a_formId);
                        spdlog::default_logger()->flush();
                    }

                    if (a_formId == kV6UTargetFormId || missNo <= 256) {
                        logger::info(
                            "V6U_RUNTIME_FORM_CACHE_TRACE path=GetForm "
                            "authoritativeMiss#{} formID=0x{:08X} "
                            "master=0x{:02X} base=0x{:06X} returningNull=true",
                            missNo, a_formId,
                            static_cast<unsigned>(masterId), baseId);
                        if (a_formId == kV6UTargetFormId) {
                            spdlog::default_logger()->flush();
                        }
                    }
                }
                return nullptr;
            }

            // v1.22.84: Lazily capture the form map inner pointer so SetAt
            // cache-update can identify calls targeting the global form map.
            // The global form map pointer lives at RVA +0x20FBB88.  SetAt
            // receives (formMap + 8) — the inner struct past the vtable header.
            if (g_formMapInner.load(std::memory_order_acquire) == nullptr) {
                auto fmBase = REL::Module::get().base();
                auto* formMapGlobal = reinterpret_cast<void**>(fmBase + 0x20FBB88);
                void* formMap = *formMapGlobal;
                if (formMap) {
                    void* inner = reinterpret_cast<std::uint8_t*>(formMap) + 8;
                    void* expected = nullptr;
                    if (g_formMapInner.compare_exchange_strong(expected, inner,
                            std::memory_order_release, std::memory_order_relaxed)) {
                        logger::info("v1.22.84: Captured g_formMapInner = 0x{:X} "
                            "(formMap=0x{:X})",
                            reinterpret_cast<std::uintptr_t>(inner),
                            reinterpret_cast<std::uintptr_t>(formMap));

                        // v1.22.91: Capture BST sentinel from form map inner struct.
                        // inner = formMap + 8, sentinel is at inner + 0x10 = formMap + 0x18.
                        // This is the game's BSTScatterTableSentinel address.
                        if (!g_bstSentinel.load(std::memory_order_acquire)) {
                            auto* sentPtr = *reinterpret_cast<void**>(
                                reinterpret_cast<std::uint8_t*>(inner) + 0x10);
                            if (sentPtr) {
                                void* expected = nullptr;
                                if (g_bstSentinel.compare_exchange_strong(expected, sentPtr, std::memory_order_release, std::memory_order_relaxed)) {
                                    logger::info("v1.22.91: Captured BST sentinel = 0x{:X} from form map",
                                        reinterpret_cast<std::uintptr_t>(sentPtr));
                                    PatchNullPageWithSentinel();
                                }
                            }
                        }
                    }
                }
            }

            // During loading only: fall through to native GetFormByNumericId.
            RE::TESForm* formPointer = g_hk_GetFormByNumericId.call<RE::TESForm*>(a_formId);

            if (a_formId == kV72PlayerFormId) {
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=GetForm "
                    "phase=NaturalNativeResult formID=0x{:08X} result=0x{:X} "
                    "willCache={} cacheAuthoritative={}",
                    a_formId,
                    reinterpret_cast<std::uintptr_t>(formPointer),
                    formPointer != nullptr,
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                auto* v73PlayerSingleton = RE::PlayerCharacter::GetSingleton();
                logger::info(
                    "V73_PLAYER14_SINGLETON_COMPARE path=NaturalNativeResult "
                    "result=0x{:X} singleton=0x{:X} same={}",
                    reinterpret_cast<std::uintptr_t>(formPointer),
                    reinterpret_cast<std::uintptr_t>(v73PlayerSingleton),
                    formPointer != nullptr && v73PlayerSingleton != nullptr &&
                        formPointer == static_cast<RE::TESForm*>(v73PlayerSingleton));
                spdlog::default_logger()->flush();
            }

            if (formPointer != nullptr) {
                std::unique_lock lock(shard.mutex);
                shard.map.emplace(baseId, formPointer);
            }

            return formPointer;
        }

        // Call the game's native GetFormByNumericId directly (via trampoline).
        // Used by editor_id_cache.h for brute-force form enumeration.
        inline RE::TESForm* GameLookupFormByID(RE::FormID a_formId)
        {
            return g_hk_GetFormByNumericId.call<RE::TESForm*>(a_formId);
        }

#ifdef SKYRIM_AE
        inline SafetyHookInline g_hk_RemoveAt{};

        inline std::uint64_t FormMap_RemoveAt(RE::BSTHashMap<RE::FormID, RE::TESForm*>* a_self, RE::FormID* a_formIdPtr, void* a_prevValueFunctor)
        {
            const auto v6uFormId = *a_formIdPtr;
            RE::TESForm* v6uCacheBeforePtr = nullptr;
            const bool v6uCacheBefore =
                (V6U_IsRuntimeFormId(v6uFormId) ||
                    v6uFormId == kV72PlayerFormId) &&
                V6U_CacheLookup(v6uFormId, v6uCacheBeforePtr);

            const auto v6vCaller =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto v6vBase = REL::Module::get().base();
            const auto v6vCallerRva =
                v6vCaller >= v6vBase ? v6vCaller - v6vBase : 0;
            void* const v6vFormMapInner =
                g_formMapInner.load(std::memory_order_acquire);
            void* const v6vFormMap =
                v6vFormMapInner
                    ? reinterpret_cast<void*>(
                          reinterpret_cast<std::uintptr_t>(v6vFormMapInner) - 8)
                    : nullptr;

            const auto result = g_hk_RemoveAt.call<std::uint64_t>(a_self, a_formIdPtr, a_prevValueFunctor);

            if (v6uFormId == kV72PlayerFormId) {
                const auto v72No =
                    g_v72PlayerRemoveCalls.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                logger::info(
                    "V72_PLAYER14_CACHE_PATH path=RemoveAt call#{} "
                    "formID=0x{:08X} result={} aSelf=0x{:X} "
                    "formMap=0x{:X} formMapInner=0x{:X} "
                    "selfIsFormMap={} selfIsInner={} "
                    "cacheBefore={} cacheBeforePtr=0x{:X} "
                    "cacheAuthoritative={}",
                    v72No, v6uFormId, result,
                    reinterpret_cast<std::uintptr_t>(a_self),
                    reinterpret_cast<std::uintptr_t>(v6vFormMap),
                    reinterpret_cast<std::uintptr_t>(v6vFormMapInner),
                    reinterpret_cast<void*>(a_self) == v6vFormMap,
                    reinterpret_cast<void*>(a_self) == v6vFormMapInner,
                    v6uCacheBefore,
                    reinterpret_cast<std::uintptr_t>(v6uCacheBeforePtr),
                    g_cacheAuthoritative.load(std::memory_order_acquire));
                spdlog::default_logger()->flush();
            }

            if (v6uFormId == kV6UTargetFormId) {
                logger::info(
                    "V6V_TARGET_CALLER_TRACE path=RemoveAt "
                    "caller=0x{:X} callerRva=+0x{:X} "
                    "aSelf=0x{:X} formMap=0x{:X} formMapInner=0x{:X} "
                    "selfIsFormMap={} selfIsInner={} prevFunctor=0x{:X} "
                    "result={} cacheBefore={} cacheBeforePtr=0x{:X}",
                    v6vCaller, v6vCallerRva,
                    reinterpret_cast<std::uintptr_t>(a_self),
                    reinterpret_cast<std::uintptr_t>(v6vFormMap),
                    reinterpret_cast<std::uintptr_t>(v6vFormMapInner),
                    reinterpret_cast<void*>(a_self) == v6vFormMap,
                    reinterpret_cast<void*>(a_self) == v6vFormMapInner,
                    reinterpret_cast<std::uintptr_t>(a_prevValueFunctor),
                    result, v6uCacheBefore,
                    reinterpret_cast<std::uintptr_t>(v6uCacheBeforePtr));
                spdlog::default_logger()->flush();
            }

            if (V6U_IsRuntimeFormId(v6uFormId)) {
                const auto removeNo =
                    g_v6uRemoveRuntimeLogs.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                if (v6uFormId == kV6UTargetFormId || removeNo <= 256) {
                    logger::info(
                        "V6U_RUNTIME_FORM_CACHE_TRACE path=RemoveAt "
                        "runtime#{} formID=0x{:08X} result={} "
                        "cacheBefore={} cacheBeforePtr=0x{:X}",
                        removeNo, v6uFormId, result, v6uCacheBefore,
                        reinterpret_cast<std::uintptr_t>(v6uCacheBeforePtr));
                    if (v6uFormId == kV6UTargetFormId) {
                        spdlog::default_logger()->flush();
                    }
                }
            }

            const std::uint8_t  masterId = (*a_formIdPtr & 0xFF000000) >> 24;
            const std::uint32_t baseId = (*a_formIdPtr & 0x00FFFFFF);

            if (result == 1) {
                {
                    std::unique_lock lock(g_formCache[masterId].mutex);
                    g_formCache[masterId].map.erase(baseId);
                }
                TreeLodReferenceCaching::detail::RemoveCachedForm(baseId);
            }

            return result;
        }

        static inline REL::Relocation<bool(std::uintptr_t a_self, RE::FormID* a_formIdPtr, RE::TESForm** a_valueFunctor, void* a_unk)> orig_FormScatterTable_SetAt;

        // the functor stores the TESForm to set as the first field
        inline bool FormScatterTable_SetAt(std::uintptr_t a_self, RE::FormID* a_formIdPtr, RE::TESForm** a_valueFunctor, void* a_unk)
        {
            const std::uint8_t  masterId = (*a_formIdPtr & 0xFF000000) >> 24;
            const std::uint32_t baseId = (*a_formIdPtr & 0x00FFFFFF);

            RE::TESForm* formPointer = *a_valueFunctor;

            if (formPointer != nullptr) {
                std::unique_lock lock(g_formCache[masterId].mutex);
                g_formCache[masterId].map.insert_or_assign(baseId, formPointer);

                TreeLodReferenceCaching::detail::RemoveCachedForm(baseId);
            }

            return orig_FormScatterTable_SetAt(a_self, a_formIdPtr, a_valueFunctor, a_unk);
        }
#else
        inline SafetyHookInline g_hk_RemoveAt{};

        inline std::uint32_t FormMap_RemoveAt(std::uintptr_t a_self, std::uintptr_t a_arg2, std::uint32_t a_crc, RE::FormID* a_formIdPtr, void* a_prevValueFunctor)
        {
            const auto result = g_hk_RemoveAt.call<std::uint32_t>(a_self, a_arg2, a_crc, a_formIdPtr, a_prevValueFunctor);

            const std::uint8_t  masterId = (*a_formIdPtr & 0xFF000000) >> 24;
            const std::uint32_t baseId = (*a_formIdPtr & 0x00FFFFFF);

            if (result == 1) {
                {
                    std::unique_lock lock(g_formCache[masterId].mutex);
                    g_formCache[masterId].map.erase(baseId);
                }
                TreeLodReferenceCaching::detail::RemoveCachedForm(baseId);
            }

            return result;
        }

        static inline REL::Relocation<bool(std::uintptr_t a_self, std::uintptr_t a_arg2, std::uint32_t a_crc, RE::FormID* a_formIdPtr, RE::TESForm** a_valueFunctor, void* a_unk)> orig_FormScatterTable_SetAt;

        // the functor stores the TESForm to set as the first field
        inline bool FormScatterTable_SetAt(std::uintptr_t a_self, std::uintptr_t a_arg2, std::uint32_t a_crc, RE::FormID* a_formIdPtr, RE::TESForm** a_valueFunctor, void* a_unk)
        {
            const std::uint8_t  masterId = (*a_formIdPtr & 0xFF000000) >> 24;
            const std::uint32_t baseId = (*a_formIdPtr & 0x00FFFFFF);

            RE::TESForm* formPointer = *a_valueFunctor;

            if (formPointer != nullptr) {
                std::unique_lock lock(g_formCache[masterId].mutex);
                g_formCache[masterId].map.insert_or_assign(baseId, formPointer);

                TreeLodReferenceCaching::detail::RemoveCachedForm(baseId);
            }

            return orig_FormScatterTable_SetAt(a_self, a_arg2, a_crc, a_formIdPtr, a_valueFunctor, a_unk);
        }
#endif

        inline SafetyHookInline g_hk_ClearData;

        inline void ManuallyCompileFiles();  // forward decl for ClearData hook

        // the game does not lock the form table on these clears so we won't either
        // maybe fix later if it causes issues
        inline void TESDataHandler_ClearData(RE::TESDataHandler* a_self)
        {
            auto count = g_clearDataCalls.fetch_add(1, std::memory_order_relaxed) + 1;
            logger::info(">>> ClearData called (call #{}) — dumping state BEFORE clear"sv, count);

            // v1.22.10: Dump files list state before ClearData wipes it
            DumpFilesListState(a_self, "PRE-ClearData");

            for (auto& shard : g_formCache) {
                std::unique_lock lock(shard.mutex);
                shard.map.clear();
            }

            TreeLodReferenceCaching::detail::ClearCache();

            // v1.22.50: Do NOT set PAGE_READWRITE during ClearData.
            // ClearData calls virtual functions on forms (destructors, cleanup).
            // With PAGE_READWRITE, the vtable on the sentinel page gets
            // corrupted by engine writes, and virtual calls enter infinite loops.
            // The write-skip flood (~7K/s) under PAGE_READONLY is preferable
            // to a hang. NOTE: manual "New Game" from UI does NOT call
            // ClearData — only resetGame=true (auto_newgame) triggers this path.
            g_hk_ClearData.call(a_self);

            // Dump state after ClearData too
            DumpFilesListState(a_self, "POST-ClearData");

            // v1.22.42: After ClearData, recompile all plugins.
            // During New Game (resetGame=true), ClearData clears compile
            // indices. Under Wine, the engine's CompileFiles is skipped
            // (the original 600-file bug), so without recompilation the
            // engine can't load forms and hangs on the loading screen.
            // Also reset AddForm counter so ForceLoadAllForms triggers
            // again if kDataLoaded fires during the reload.
            logger::info(">>> Post-ClearData: recompiling plugins for Wine reload");
            g_addFormCalls.store(0, std::memory_order_relaxed);
            ManuallyCompileFiles();
            logger::info(">>> Post-ClearData: recompilation done");
        }

        inline SafetyHookInline g_hk_InitializeFormDataStructures;

        inline void TESForm_InitializeFormDataStructures()
        {
            auto count = g_initFormDataCalls.fetch_add(1, std::memory_order_relaxed) + 1;
            logger::info(">>> InitializeFormDataStructures called (call #{})"sv, count);

            // v1.22.10: Check TDH state at init time
            auto* tdh = RE::TESDataHandler::GetSingleton();
            if (tdh) {
                DumpFilesListState(tdh, "PRE-InitFormData");
            }

            for (auto& shard : g_formCache) {
                std::unique_lock lock(shard.mutex);
                shard.map.clear();
            }

            TreeLodReferenceCaching::detail::ClearCache();

            g_hk_InitializeFormDataStructures.call();
        }

        // ================================================================
        // v1.22.0: AddFormToDataHandler hook — counts form registrations
        // This is the CRITICAL function: if this is never called, the
        // engine never creates forms from plugin files.
        // ================================================================
        inline SafetyHookInline g_hk_AddFormToDataHandler;

        inline bool TESDataHandler_AddFormToDataHandler(RE::TESDataHandler* a_self, RE::TESForm* a_form)
        {
            if (!a_form) {
                g_addFormNullCalls.fetch_add(1, std::memory_order_relaxed);
            } else {
                const auto v6uFormId = a_form->GetFormID();
                if (v6uFormId == kV72PlayerFormId) {
                    RE::TESForm* v72CachePtr = nullptr;
                    const bool v72CacheHas =
                        V6U_CacheLookup(v6uFormId, v72CachePtr);
                    const auto v72No =
                        g_v72PlayerAddFormCalls.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    const auto v72Caller =
                        reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                    const auto v72Base = REL::Module::get().base();
                    logger::info(
                        "V72_PLAYER14_CACHE_PATH path=AddForm call#{} "
                        "callerRva=+0x{:X} formID=0x{:08X} form=0x{:X} "
                        "formType=0x{:02X} cacheHas={} cachePtr=0x{:X} "
                        "cacheAuthoritative={}",
                        v72No,
                        v72Caller >= v72Base ? v72Caller - v72Base : 0,
                        v6uFormId,
                        reinterpret_cast<std::uintptr_t>(a_form),
                        static_cast<unsigned>(
                            static_cast<std::uint8_t>(a_form->GetFormType())),
                        v72CacheHas,
                        reinterpret_cast<std::uintptr_t>(v72CachePtr),
                        g_cacheAuthoritative.load(std::memory_order_acquire));
                    spdlog::default_logger()->flush();
                }
                if (V6U_IsRuntimeFormId(v6uFormId)) {
                    RE::TESForm* v6uCachedPtr = nullptr;
                    const bool v6uCacheHas =
                        V6U_CacheLookup(v6uFormId, v6uCachedPtr);
                    const auto addNo =
                        g_v6uAddFormRuntimeLogs.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    if (v6uFormId == kV6UTargetFormId) {
                        const auto v6vCaller =
                            reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                        const auto v6vBase = REL::Module::get().base();
                        const auto v6vCallerRva =
                            v6vCaller >= v6vBase ? v6vCaller - v6vBase : 0;
                        logger::info(
                            "V6V_TARGET_CALLER_TRACE path=AddForm "
                            "caller=0x{:X} callerRva=+0x{:X} "
                            "formID=0x{:08X} form=0x{:X} formType=0x{:02X}",
                            v6vCaller, v6vCallerRva,
                            v6uFormId,
                            reinterpret_cast<std::uintptr_t>(a_form),
                            static_cast<unsigned>(
                                static_cast<std::uint8_t>(a_form->GetFormType())));
                        spdlog::default_logger()->flush();
                    }

                    if (v6uFormId == kV6UTargetFormId || addNo <= 256) {
                        logger::info(
                            "V6U_RUNTIME_FORM_CACHE_TRACE path=AddForm "
                            "runtime#{} formID=0x{:08X} form=0x{:X} "
                            "formType=0x{:02X} cacheHas={} cachePtr=0x{:X}",
                            addNo, v6uFormId,
                            reinterpret_cast<std::uintptr_t>(a_form),
                            static_cast<unsigned>(
                                static_cast<std::uint8_t>(a_form->GetFormType())),
                            v6uCacheHas,
                            reinterpret_cast<std::uintptr_t>(v6uCachedPtr));
                        if (v6uFormId == kV6UTargetFormId) {
                            spdlog::default_logger()->flush();
                        }
                    }
                }

                auto count = g_addFormCalls.fetch_add(1, std::memory_order_relaxed);
                // Log the first 20 forms added, then every 10000th
                if (count < 20 || (count > 0 && count % 10000 == 0)) {
                    auto formId = a_form->GetFormID();
                    auto formType = static_cast<std::uint8_t>(a_form->GetFormType());
                    logger::info("  AddForm #{}: formID=0x{:08X} type=0x{:02X}",
                        count + 1, formId, formType);
                }
            }
            return g_hk_AddFormToDataHandler.call<bool>(a_self, a_form);
        }

        // ================================================================
        // v1.22.1: TESFile::OpenTES hook — counts file opens
        // If files are never opened for reading, the loading loop didn't run.
        // ================================================================
        inline SafetyHookInline g_hk_OpenTES;

        inline bool TESFile_OpenTES(RE::TESFile* a_self, std::uint32_t a_mode, bool a_lock)
        {
            auto count = g_openTESCalls.fetch_add(1, std::memory_order_relaxed);
            bool result = g_hk_OpenTES.call<bool>(a_self, a_mode, a_lock);
            if (result) {
                auto successes = g_openTESSuccesses.fetch_add(1, std::memory_order_relaxed);
                if (successes < 10 || (successes > 0 && successes % 500 == 0)) {
                    logger::info("  OpenTES #{}: '{}' mode={} lock={} -> SUCCESS",
                        count + 1, a_self->fileName, a_mode, a_lock);
                }
            } else {
                logger::warn("  OpenTES #{}: '{}' mode={} lock={} -> FAILED",
                    count + 1, a_self->fileName, a_mode, a_lock);
            }
            return result;
        }

        // ================================================================
        // v1.22.2: Hook TESForm::AddCompileIndex — counts compile index assignments
        // If this is never called, compile indices are never assigned.
        // ================================================================
        inline SafetyHookInline g_hk_AddCompileIndex;

        inline void TESForm_AddCompileIndex(RE::FormID* a_id, RE::TESFile* a_file)
        {
            auto count = g_addCompileIndexCalls.fetch_add(1, std::memory_order_relaxed);
            if (count < 10 || (count > 0 && count % 50000 == 0)) {
                logger::info("  AddCompileIndex #{}: file='{}' formID=0x{:08X}",
                    count + 1, a_file ? a_file->fileName : "null",
                    a_id ? *a_id : 0);
            }
            g_hk_AddCompileIndex.call(a_id, a_file);
        }

        // ================================================================
        // v1.22.2: Hook TESFile::SeekNextForm — counts record iteration
        // This is called repeatedly during record reading. If it's never
        // called, the game never attempts to read any records.
        // ================================================================
        inline SafetyHookInline g_hk_SeekNextForm;

        inline bool TESFile_SeekNextForm(RE::TESFile* a_self, bool a_skipIgnored)
        {
            auto count = g_seekNextFormCalls.fetch_add(1, std::memory_order_relaxed);
            if (count < 5 || (count > 0 && count % 100000 == 0)) {
                logger::info("  SeekNextForm #{}: file='{}'",
                    count + 1, a_self ? a_self->fileName : "null");
            }
            return g_hk_SeekNextForm.call<bool>(a_self, a_skipIgnored);
        }

        // VEH handlers (x86_instr_len, ForceLoadVEH, FormReferenceFixupVEH,
        // CrashLoggerVEH, SafeInitItem, classifyInstruction) are defined in
        // form_caching_veh.h — do NOT duplicate them here.

        // Forward declarations (defined after CloseTES hook)
        inline void ManuallyCompileFiles();
        inline std::atomic<bool> g_manualCompileDone{ false };

        // ================================================================
        // v1.22.3: Hook TESFile::CloseTES — detect if files are closed
        // after catalog scan (would indicate catalog is a separate pass)
        //
        // v1.22.15: MAIN-THREAD COMPILATION TRIGGER
        // Under Wine with 600+ files, CompileFiles is skipped entirely.
        // The form loading decision is made on the main thread AFTER the
        // catalog scan. Previously, ManuallyCompileFiles ran from a
        // background monitor thread — too late (the decision was already
        // made). Now we trigger it from this CloseTES hook which runs on
        // the main thread DURING the catalog scan. We call it repeatedly
        // (idempotent) to compile files as they're cataloged, and keep
        // re-asserting loadingFiles=true so the engine sees it when it
        // checks on the main thread after the catalog scan ends.
        // ================================================================
        inline SafetyHookInline g_hk_CloseTES;

        inline void TESFile_CloseTES(RE::TESFile* a_self, bool a_force)
        {
            auto count = g_closeTESCalls.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count <= 5 || (count % 1000 == 0)) {
                logger::info("  CloseTES #{}: file='{}' force={}",
                    count, a_self ? a_self->fileName : "null", a_force);
            }
            g_hk_CloseTES.call(a_self, a_force);

            // --- v1.22.15: Main-thread compilation trigger ---
            // Static locals are safe here: CloseTES is called from the main thread only.
            static bool s_firstCompileDone = false;
            static std::size_t s_lastCompileAtClose = 0;

            // After first compile: keep re-asserting loadingFiles=true on the main
            // thread until form loading actually starts (OpenTES > 0). This ensures
            // the engine's main-thread check sees it before the form loading decision.
            if (s_firstCompileDone) {
                if (g_openTESCalls.load(std::memory_order_relaxed) == 0) {
                    auto* tdh = RE::TESDataHandler::GetSingleton();
                    if (tdh) {
                        tdh->loadingFiles = true;
                    }
                }

                // Re-compile every 1000 CloseTES calls to pick up newly-cataloged files.
                // SUPPRESSED during ForceLoadAllForms: AE 13753 iterates compiledFileCollection
                // and calling ManuallyCompileFiles here would clear+rebuild it (iterator invalidation).
                if (!g_forceLoadInProgress.load(std::memory_order_acquire) &&
                    count >= s_lastCompileAtClose + 1000) {
                    s_lastCompileAtClose = count;
                    ManuallyCompileFiles();
                }
                return;
            }

            // First compile: trigger when enough catalog work is done.
            // Check every 200 CloseTES calls starting from 2000 (enough files to matter).
            // Conditions: no normal compilation, no form loading yet, TDH exists with files.
            if (count >= 2000 && count % 200 == 0 &&
                g_addCompileIndexCalls.load(std::memory_order_relaxed) == 0 &&
                g_openTESCalls.load(std::memory_order_relaxed) == 0)
            {
                auto* tdh = RE::TESDataHandler::GetSingleton();
                if (tdh && !tdh->loadingFiles) {
                    // Count current files
                    std::size_t fileCount = 0;
                    for (auto& file : tdh->files) {
                        if (file) ++fileCount;
                    }

                    // Trigger when we have substantial files (>100) and have seen
                    // enough CloseTES calls to have processed them (>= fileCount)
                    if (fileCount > 100 && count >= fileCount) {
                        logger::warn(">>> MAIN-THREAD COMPILE TRIGGER: CloseTES #{}, {} files cataloged, "
                                     "0 AddCompileIndex, 0 OpenTES — triggering ManuallyCompileFiles <<<",
                            count, fileCount);

                        // Prevent monitor thread from also triggering
                        g_manualCompileDone.store(true, std::memory_order_release);

                        ManuallyCompileFiles();

                        s_firstCompileDone = true;
                        s_lastCompileAtClose = count;

                        logger::info(">>> MAIN-THREAD COMPILE DONE: loadingFiles={}, "
                                     "compiledCollection={} reg + {} ESL <<<",
                            tdh->loadingFiles,
                            tdh->compiledFileCollection.files.size(),
                            tdh->compiledFileCollection.smallFiles.size());
                    }
                }
            }
        }

        // ================================================================
        // v1.22.3: Hook TESFile::SeekNextSubrecord — counts subrecord
        // iteration. The loading pass reads subrecords within each form.
        // A high count means the game is reading form data, not just headers.
        // ================================================================
        inline SafetyHookInline g_hk_SeekNextSubrecord;

        inline bool TESFile_SeekNextSubrecord(RE::TESFile* a_self)
        {
            g_seekNextSubrecordCalls.fetch_add(1, std::memory_order_relaxed);
            return g_hk_SeekNextSubrecord.call<bool>(a_self);
        }

        // ================================================================
        // v1.22.3: Hook TESFile::ReadData — counts bytes read from files.
        // Shows total I/O volume (header-only = small, full load = huge).
        // ================================================================
        inline SafetyHookInline g_hk_ReadData;

        inline bool TESFile_ReadData(RE::TESFile* a_self, void* a_buf, std::uint32_t a_inLength)
        {
            g_readDataCalls.fetch_add(1, std::memory_order_relaxed);
            g_readDataBytes.fetch_add(a_inLength, std::memory_order_relaxed);
            return g_hk_ReadData.call<bool>(a_self, a_buf, a_inLength);
        }

        // v1.22.16: AE 11596 hook REMOVED — confirmed never called during initial loading.
        // The initial data load uses a different code path than AE 11596.

        // v1.22.17: Multi-target .text scanner REMOVED in v1.22.18 — served its
        // purpose identifying AE 13698 (form loading, 54 AddForm call sites) and
        // AE 13753 (loading orchestration, 2 OpenTES calls). Scanner caused
        // zero-activity startup (possible Offset2ID allocation interference).

        inline void ReplaceFormMapFunctions()
        {
            const REL::Relocation getForm{ RELOCATION_ID(14461, 14617) };
            g_hk_GetFormByNumericId = safetyhook::create_inline(getForm.address(), TESForm_GetFormByNumericId);

            const REL::Relocation RemoveAt{ RELOCATION_ID(14514, 14710) };
            g_hk_RemoveAt = safetyhook::create_inline(RemoveAt.address(), FormMap_RemoveAt);

            // DISABLED: SetAt callsite hooks may corrupt TESForm::ctor with wrong
            // offsets for AE 1.6.1170, preventing all form creation after SKSE loads.
            // The 166 pre-existing forms (created before SKSE) are the only ones that
            // survive, while all ESM form creation silently fails.
            // TODO: Verify correct offsets for AE 1.6.1170 before re-enabling.
            logger::info("form caching: SetAt callsite hooks DISABLED (investigating form creation failure)"sv);
#if 0
            // there is one call that is not the form table so we will callsite hook
#ifdef SKYRIM_AE
            constexpr std::array todoSetAt = {
                std::pair(14593, 0x2B0),
                std::pair(14593, 0x301),
                std::pair(14666, 0xFE)
            };
#else
            constexpr std::array todoSetAt = {
                std::pair(14438, 0x1DE),
                std::pair(14438, 0x214),
                std::pair(14508, 0x16C),
                std::pair(14508, 0x1A2)
            };
#endif

            for (auto& [id, offset] : todoSetAt) {
                REL::Relocation target{ REL::ID(id), offset };
                orig_FormScatterTable_SetAt = target.write_call<5>(FormScatterTable_SetAt);
            }
#endif

#ifdef SKYRIM_AE
            // V6Y proved that the old disabled AE callsite offsets resolve to
            // these three exact canonical form-map inserts.  V6Z does NOT hook
            // the calls themselves; it observes only the first instruction
            // after each native +0x1E1CF0 return.
            const auto v6zBase = REL::Module::get().base();

            std::uint64_t v6z1DDC15Q0 = 0;
            std::uint64_t v6z1DDC66Q0 = 0;
            std::uint64_t v6z1E1613Q0 = 0;

            const bool v6z1DDC15Exact =
                V6B_TryRead(
                    v6zBase + 0x1DDC15,
                    v6z1DDC15Q0) &&
                v6z1DDC15Q0 == 0xAEB772E8CD8B4890ULL;

            const bool v6z1DDC66Exact =
                V6B_TryRead(
                    v6zBase + 0x1DDC66,
                    v6z1DDC66Q0) &&
                v6z1DDC66Q0 == 0xAEB721E8CD8B4890ULL;

            const bool v6z1E1613Exact =
                V6B_TryRead(
                    v6zBase + 0x1E1613,
                    v6z1E1613Q0) &&
                v6z1E1613Q0 == 0xAE7D74E8CC8B4990ULL;

            if (v6z1DDC15Exact) {
                g_hk_V6ZInsertPost1DDC15 =
                    safetyhook::create_mid(
                        reinterpret_cast<void*>(
                            v6zBase + 0x1DDC15),
                        V6Z_InsertPost1DDC15);
            }

            if (v6z1DDC66Exact) {
                g_hk_V6ZInsertPost1DDC66 =
                    safetyhook::create_mid(
                        reinterpret_cast<void*>(
                            v6zBase + 0x1DDC66),
                        V6Z_InsertPost1DDC66);
            }

            if (v6z1E1613Exact) {
                g_hk_V6ZInsertPost1E1613 =
                    safetyhook::create_mid(
                        reinterpret_cast<void*>(
                            v6zBase + 0x1E1613),
                        V6Z_InsertPost1E1613);
            }

            logger::info(
                "V6Z_NATIVE_INSERT_POSTCALL_TRACE installed: "
                "post1DDC15Exact={} post1DDC66Exact={} post1E1613Exact={} "
                "observationalOnly=true hooks={}/{}/{}",
                v6z1DDC15Exact,
                v6z1DDC66Exact,
                v6z1E1613Exact,
                static_cast<bool>(g_hk_V6ZInsertPost1DDC15),
                static_cast<bool>(g_hk_V6ZInsertPost1DDC66),
                static_cast<bool>(g_hk_V6ZInsertPost1E1613));
#endif

            const REL::Relocation ClearData{ RELOCATION_ID(13646, 13754) };
            g_hk_ClearData = safetyhook::create_inline(ClearData.address(), TESDataHandler_ClearData);

            const REL::Relocation InitializeFormDataStructures{ RELOCATION_ID(14511, 14669) };
            g_hk_InitializeFormDataStructures = safetyhook::create_inline(InitializeFormDataStructures.address(), TESForm_InitializeFormDataStructures);

            // v1.22.0: Hook AddFormToDataHandler to count form registrations
            const REL::Relocation AddForm{ RELOCATION_ID(13597, 13693) };
            g_hk_AddFormToDataHandler = safetyhook::create_inline(AddForm.address(), TESDataHandler_AddFormToDataHandler);
            logger::info("form caching: AddFormToDataHandler hook installed (counting form registrations)"sv);

            // v1.22.1: Hook TESFile::OpenTES to count file opens
            const REL::Relocation OpenTES{ RELOCATION_ID(13855, 13931) };
            g_hk_OpenTES = safetyhook::create_inline(OpenTES.address(), TESFile_OpenTES);
            logger::info("form caching: OpenTES hook at 0x{:X} (offset 0x{:X})"sv,
                OpenTES.address(), OpenTES.address() - REL::Module::get().base());

            // v1.22.2: Hook AddCompileIndex to count compile index assignments
            const REL::Relocation AddCompileIndex{ RELOCATION_ID(14509, 14667) };
            g_hk_AddCompileIndex = safetyhook::create_inline(AddCompileIndex.address(), TESForm_AddCompileIndex);
            logger::info("form caching: AddCompileIndex hook at 0x{:X} (offset 0x{:X})"sv,
                AddCompileIndex.address(), AddCompileIndex.address() - REL::Module::get().base());

            // v1.22.2: Hook SeekNextForm to count record iteration
            const REL::Relocation SeekNextForm{ RELOCATION_ID(13894, 13979) };
            g_hk_SeekNextForm = safetyhook::create_inline(SeekNextForm.address(), TESFile_SeekNextForm);
            logger::info("form caching: SeekNextForm hook at 0x{:X} (offset 0x{:X})"sv,
                SeekNextForm.address(), SeekNextForm.address() - REL::Module::get().base());

            // v1.22.3: Hook CloseTES to detect file close after catalog
            const REL::Relocation CloseTES{ RELOCATION_ID(13857, 13933) };
            g_hk_CloseTES = safetyhook::create_inline(CloseTES.address(), TESFile_CloseTES);
            logger::info("form caching: CloseTES hook at 0x{:X} (offset 0x{:X})"sv,
                CloseTES.address(), CloseTES.address() - REL::Module::get().base());

            // v1.22.3: Hook SeekNextSubrecord to count subrecord reads
            const REL::Relocation SeekNextSubrecord{ RELOCATION_ID(13903, 13990) };
            g_hk_SeekNextSubrecord = safetyhook::create_inline(SeekNextSubrecord.address(), TESFile_SeekNextSubrecord);
            logger::info("form caching: SeekNextSubrecord hook at 0x{:X}"sv, SeekNextSubrecord.address());

            // v1.22.3: Hook ReadData to count bytes read
            const REL::Relocation ReadData{ RELOCATION_ID(13904, 13991) };
            g_hk_ReadData = safetyhook::create_inline(ReadData.address(), TESFile_ReadData);
            logger::info("form caching: ReadData hook at 0x{:X}"sv, ReadData.address());

            // Log all hook addresses for verification
            logger::info("form caching: hook summary — GetForm=0x{:X} AddForm=0x{:X} OpenTES=0x{:X} AddCompileIdx=0x{:X} SeekNextForm=0x{:X} CloseTES=0x{:X}"sv,
                getForm.address(), AddForm.address(), OpenTES.address(),
                AddCompileIndex.address(), SeekNextForm.address(), CloseTES.address());

            // v1.22.17 scanner results (now removed — caused startup hang):
            //   AE 13698 at 0x1B1D30: 54 AddFormToDataHandler calls = FORM LOADING FUNCTION
            //   AE 13753 at 0x1B96E0: 2 OpenTES calls = LOADING ORCHESTRATION
            //   AE 13785 at 0x1BE460: 3 OpenTES calls = HotLoadPlugin (irrelevant)
            // See ForceLoadAllForms() for the actual fix.

            // v1.22.82: BSTHashMap::SetAt serialization — prevents circular bucket chains
            // under Wine's threading model. Both template variants share a single spinlock.
            {
                auto base = REL::Module::get().base();
                g_hk_SetAtA = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x1945D0), BSTHashMap_SetAt_A);
                g_hk_SetAtB = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x1947C0), BSTHashMap_SetAt_B);
            }
            logger::info("form caching: BSTHashMap::SetAt spinlock hooks installed at +0x1945D0, +0x1947C0 (A={}, B={})"sv,
                static_cast<bool>(g_hk_SetAtA), static_cast<bool>(g_hk_SetAtB));

#ifdef SKYRIM_AE
            {
                const auto base = REL::Module::get().base();

                g_hk_V6BResolveHandle = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x179710),
                    V6B_ResolveHandle);

                g_hk_V6BConsumeCandidate = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x4414C0),
                    V6B_ConsumeCandidate);

                logger::info(
                    "V6B_HANDLE_PATH_PROBE installed: resolver=+0x179710 "
                    "consumer=+0x4414C0 caller filters=+0x44C5C1/+0x44C617 "
                    "(resolverHook={} consumerHook={})",
                    static_cast<bool>(g_hk_V6BResolveHandle),
                    static_cast<bool>(g_hk_V6BConsumeCandidate));
            }

            {
                const auto base = REL::Module::get().base();

                g_hk_V6CAssignHandleSlot = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x1767C0),
                    V6C_AssignHandleSlot);

                logger::info(
                    "V6C_HANDLE_REG_PROBE installed: helper=+0x1767C0 "
                    "callerFilter=+0x179162 targetIndex=0x5E55B "
                    "(hook={})",
                    static_cast<bool>(g_hk_V6CAssignHandleSlot));
            }

            {
                const auto base = REL::Module::get().base();

                g_hk_V6DRegisterHandle = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x179050),
                    V6D_RegisterHandle);

                logger::info(
                    "V6D_REGISTRATION_CALLER_PROBE installed: "
                    "register=+0x179050 direct49E500Return=+0x49E5BC "
                    "(hook={})",
                    static_cast<bool>(g_hk_V6DRegisterHandle));
            }

            {
                const auto base = REL::Module::get().base();

                g_hk_V6EProducerLookup = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x161EC0),
                    V6E_ProducerLookup);

                g_hk_V6ESelectorAccessor = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x179250),
                    V6E_SelectorAccessor);

                logger::info(
                    "V6E_PRODUCER_SOURCE_PROBE installed: "
                    "producer=+0x161EC0 selectorAccessor=+0x179250 "
                    "callerFilter=+0x49E590 knownResult=0x02011D07 "
                    "(producerHook={} selectorHook={})",
                    static_cast<bool>(g_hk_V6EProducerLookup),
                    static_cast<bool>(g_hk_V6ESelectorAccessor));
            }

            {
                const auto base = REL::Module::get().base();

                g_hk_V6FSelector50Writer = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x162030),
                    V6F_Selector50Writer);

                logger::info(
                    "V6F_SELECTOR50_WRITER_PROBE installed: "
                    "writer=+0x162030 filterKey=0x0 "
                    "filterValue=0x02011D07 "
                    "XLKRReturns=+0x15730D/+0x15736A "
                    "(hook={})",
                    static_cast<bool>(g_hk_V6FSelector50Writer));
            }

            {
                const auto base = REL::Module::get().base();

                g_hk_V6GFixupDispatcher = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x1580C0),
                    V6G_FixupDispatcher);

                logger::info(
                    "V6G_LINKEDREF_FIXUP_LIFECYCLE installed: "
                    "dispatcher=+0x1580C0 "
                    "target armed dynamically by V6F bad XLKR writer "
                    "knownReturns=+0x2D88F9/+0x2B32F5 "
                    "(hook={})",
                    static_cast<bool>(g_hk_V6GFixupDispatcher));
            }

            {
                const auto base = REL::Module::get().base();

                V6N_LogCallsiteSnapshot(
                    "INSTALL_PRE_V6H");

                g_hk_V6HReferenceInitItem = safetyhook::create_inline(
                    reinterpret_cast<void*>(base + 0x2D8730),
                    V6H_ReferenceInitItem);

                V6N_LogCallsiteSnapshot(
                    "INSTALL_POST_V6H");

                logger::info(
                    "V6H_INITITEM_LIFECYCLE installed: "
                    "referenceInitItem=+0x2D8730 "
                    "targetObject=armedOwner70-0x70 observationalOnly=true "
                    "(hook={})",
                    static_cast<bool>(g_hk_V6HReferenceInitItem));
            }

            {
                const auto base = REL::Module::get().base();
                constexpr std::uintptr_t kCharacterVtableRva = 0x18A5558;
                constexpr std::uintptr_t kCharacterInitItemRva = 0x692560;
                constexpr std::uintptr_t kSlot13Offset =
                    0x13 * sizeof(std::uintptr_t);

                std::uintptr_t slot13 = 0;
                const bool slot13Ok =
                    V6B_TryRead(
                        base + kCharacterVtableRva + kSlot13Offset,
                        slot13);
                const auto expectedSlot13 =
                    base + kCharacterInitItemRva;

                std::uint64_t q0 = 0;
                std::uint64_t q1 = 0;
                std::uint64_t q2 = 0;
                std::uint64_t q3 = 0;
                const bool q0Ok =
                    V6B_TryRead(expectedSlot13 + 0x00, q0);
                const bool q1Ok =
                    V6B_TryRead(expectedSlot13 + 0x08, q1);
                const bool q2Ok =
                    V6B_TryRead(expectedSlot13 + 0x10, q2);
                const bool q3Ok =
                    V6B_TryRead(expectedSlot13 + 0x18, q3);

                logger::info(
                    "V6J_CHARACTER_INITITEM_LIFECYCLE runtime-slot "
                    "vtable=+0x{:X} slot=0x13 slotOk={} "
                    "slot13=0x{:X} expected=0x{:X}",
                    kCharacterVtableRva,
                    slot13Ok,
                    slot13,
                    expectedSlot13);

                logger::info(
                    "V6J_CHARACTER_INITITEM_LIFECYCLE runtime-bytes "
                    "addr=0x{:X} "
                    "q0Ok={} q0=0x{:016X} "
                    "q1Ok={} q1=0x{:016X} "
                    "q2Ok={} q2=0x{:016X} "
                    "q3Ok={} q3=0x{:016X}",
                    expectedSlot13,
                    q0Ok,
                    q0,
                    q1Ok,
                    q1,
                    q2Ok,
                    q2,
                    q3Ok,
                    q3);

                if (!slot13Ok || slot13 != expectedSlot13) {
                    logger::error(
                        "V6J_CHARACTER_INITITEM_LIFECYCLE NOT installed: "
                        "runtime slot13 mismatch");
                } else {
                    logger::info(
                        "V6K_CHARACTER_ENTRYHOOK_DECONFLICT active: "
                        "characterInitItem=+0x692560 "
                        "callerCall=+0x2B35A2 return=+0x2B35A8 "
                        "referenceInitItem=+0x2D8730 "
                        "V6JEntryInlineHook=false observationalOnly=true");
                }
            }
            {
                const auto base =
                    REL::Module::get().base();

                g_v6mBaseHookQ0OkAtInstall =
                    V6B_TryRead(
                        base + 0x2D8730,
                        g_v6mBaseHookQ0AtInstall);

                g_v6mBaseHookQ1OkAtInstall =
                    V6B_TryRead(
                        base + 0x2D8738,
                        g_v6mBaseHookQ1AtInstall);

                V6N_LogCallsiteSnapshot(
                    "INSTALL_PRE_V6M_POSTHOOKS");

                g_hk_V6MCallerPostCharacter =
                    safetyhook::create_mid(
                        reinterpret_cast<void*>(
                            base + 0x2B35A8),
                        V6M_CallerPostCharacter);

                V6N_LogCallsiteSnapshot(
                    "INSTALL_POST_CALLER_POSTHOOK");

                V6N_LogCallsiteSnapshot(
                    "INSTALL_PRE_CHARACTER_POSTBASE_HOOK");

                g_hk_V6MCharacterPostBase =
                    safetyhook::create_mid(
                        reinterpret_cast<void*>(
                            base + 0x692585),
                        V6M_CharacterPostBase);

                V6N_LogCallsiteSnapshot(
                    "INSTALL_POST_CHARACTER_POSTBASE_HOOK");


                // V6P hook site is an exact instruction boundary:
                //
                // +0x692757  mov rcx,[rbx+0x150]
                // +0x69275E  add rcx,0x128
                // +0x692765  mov rax,[rcx]
                // +0x692768  call qword ptr [rax+0x10]
                //
                // Guard the native bytes BEFORE SafetyHook touches
                // the first instruction.
                std::uint64_t v6pSiteQ0 = 0;
                std::uint64_t v6pSiteQ1 = 0;
                std::uint64_t v6pSiteQ2 = 0;

                const bool v6pQ0Ok =
                    V6B_TryRead(
                        base + 0x692757,
                        v6pSiteQ0);

                const bool v6pQ1Ok =
                    V6B_TryRead(
                        base + 0x69275E,
                        v6pSiteQ1);

                const bool v6pQ2Ok =
                    V6B_TryRead(
                        base + 0x692765,
                        v6pSiteQ2);

                constexpr std::uint64_t
                    kV6PExpectedQ0 =
                        0x48000001508B8B48ULL;

                constexpr std::uint64_t
                    kV6PExpectedQ1 =
                        0x4800000128C18148ULL;

                constexpr std::uint64_t
                    kV6PExpectedQ2 =
                        0x8B481050FF018B48ULL;

                const bool v6pSiteExact =
                    v6pQ0Ok &&
                    v6pQ1Ok &&
                    v6pQ2Ok &&
                    v6pSiteQ0 == kV6PExpectedQ0 &&
                    v6pSiteQ1 == kV6PExpectedQ1 &&
                    v6pSiteQ2 == kV6PExpectedQ2;

                if (!v6pSiteExact) {
                    logger::error(
                        "V6P_PRE_VFUNC10_FIELD90_NULL NOT installed: "
                        "site byte mismatch "
                        "q0Ok={} q0=0x{:016X} "
                        "q1Ok={} q1=0x{:016X} "
                        "q2Ok={} q2=0x{:016X}",
                        v6pQ0Ok,
                        v6pSiteQ0,
                        v6pQ1Ok,
                        v6pSiteQ1,
                        v6pQ2Ok,
                        v6pSiteQ2);
                } else {
                    g_hk_V6PPreVfunc10 =
                        safetyhook::create_mid(
                            reinterpret_cast<void*>(
                                base + 0x692757),
                            V6P_PreVfunc10);
                }

                logger::info(
                    "V6P_PRE_VFUNC10_FIELD90_NULL installed: "
                    "site=+0x692757 "
                    "crashVfunc=+0x783620 "
                    "field90=+0x90 field1F8=+0x1F8 "
                    "siteExact={} observationalOnly=true "
                    "(hook={})",
                    v6pSiteExact,
                    static_cast<bool>(
                        g_hk_V6PPreVfunc10));

                // V6T exact native post-lookup sequence:
                //
                // +0x781FF8  8B CF
                // +0x781FFA  E8 A1 E1 A5 FF
                // +0x781FFF  48 85 C0
                // +0x782002  74 08
                // +0x782004  80 78 1A 3E
                // +0x782008  48 0F 44 F0
                //
                // The CALL at +0x781FFA is deliberately NOT hooked.
                // Guard exact native bytes before installing the
                // observational mid hook at +0x781FFF.
                std::uint64_t v6tSiteQ0 = 0;
                std::uint64_t v6tSiteQ1 = 0;
                std::uint64_t v6tSiteQ2 = 0;

                const bool v6tQ0Ok =
                    V6B_TryRead(
                        base + 0x781FF8,
                        v6tSiteQ0);

                const bool v6tQ1Ok =
                    V6B_TryRead(
                        base + 0x781FFF,
                        v6tSiteQ1);

                const bool v6tQ2Ok =
                    V6B_TryRead(
                        base + 0x782004,
                        v6tSiteQ2);

                constexpr std::uint64_t
                    kV6TExpectedQ0 =
                        0x48FFA5E1A1E8CF8BULL;

                constexpr std::uint64_t
                    kV6TExpectedQ1 =
                        0x1A78800874C08548ULL;

                constexpr std::uint64_t
                    kV6TExpectedQ2 =
                        0xF0440F483E1A7880ULL;

                const bool v6tSiteExact =
                    v6tQ0Ok &&
                    v6tQ1Ok &&
                    v6tQ2Ok &&
                    v6tSiteQ0 == kV6TExpectedQ0 &&
                    v6tSiteQ1 == kV6TExpectedQ1 &&
                    v6tSiteQ2 == kV6TExpectedQ2;

                if (!v6tSiteExact) {
                    logger::error(
                        "V6T_POST_LOOKUP_OWNER_FORMID NOT installed: "
                        "site byte mismatch "
                        "q0Ok={} q0=0x{:016X} "
                        "q1Ok={} q1=0x{:016X} "
                        "q2Ok={} q2=0x{:016X}",
                        v6tQ0Ok,
                        v6tSiteQ0,
                        v6tQ1Ok,
                        v6tSiteQ1,
                        v6tQ2Ok,
                        v6tSiteQ2);
                } else {
                    g_hk_V6TPostOwnerFormLookup =
                        safetyhook::create_mid(
                            reinterpret_cast<void*>(
                                base + 0x781FFF),
                            V6T_PostOwnerFormLookup);
                }

                logger::info(
                    "V6T_POST_LOOKUP_OWNER_FORMID installed: "
                    "site=+0x781FFF "
                    "nativeLookupCall=+0x781FFA "
                    "nativeLookupTarget=+0x1E01A0 "
                    "ActorCharacterType=0x3E "
                    "siteExact={} observationalOnly=true "
                    "(hook={})",
                    v6tSiteExact,
                    static_cast<bool>(
                        g_hk_V6TPostOwnerFormLookup));

                logger::info(
                    "V6M_POSTCALL_DECONFLICT installed: "
                    "callerPostCharacter=+0x2B35A8 "
                    "characterPostBase=+0x692585 "
                    "virtualCallHook=false "
                    "characterEntryHook=false "
                    "baseCallHook=false "
                    "V6HEntryQ0Ok={} "
                    "V6HEntryQ0=0x{:016X} "
                    "V6HEntryQ1Ok={} "
                    "V6HEntryQ1=0x{:016X} "
                    "(callerPostHook={} characterPostBaseHook={})",
                    g_v6mBaseHookQ0OkAtInstall,
                    g_v6mBaseHookQ0AtInstall,
                    g_v6mBaseHookQ1OkAtInstall,
                    g_v6mBaseHookQ1AtInstall,
                    static_cast<bool>(
                        g_hk_V6MCallerPostCharacter),
                    static_cast<bool>(
                        g_hk_V6MCharacterPostBase));
            }

#endif
        }

        // Cached plugins.txt data (parsed once, reused across idempotent calls)
        inline std::set<std::string> g_enabledNames;   // lowercase enabled plugin names
        inline std::set<std::string> g_disabledNames;  // lowercase disabled plugin names
        inline std::atomic<bool> g_pluginsTxtParsed{false};
        inline std::atomic<bool> g_pluginsTxtLoaded{false};

        inline void EnsurePluginsTxtLoaded()
        {
            if (g_pluginsTxtLoaded.load(std::memory_order_acquire)) return;
            g_pluginsTxtLoaded.store(true, std::memory_order_release);

            WCHAR localAppData[MAX_PATH] = {};
            HRESULT hr = SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localAppData);
            if (hr != S_OK) return;

            std::wstring pluginsPath = localAppData;
            pluginsPath += L"\\Skyrim Special Edition\\Plugins.txt";

            HANDLE hFile = CreateFileW(pluginsPath.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

            if (hFile == INVALID_HANDLE_VALUE) return;

            DWORD fileSize = GetFileSize(hFile, NULL);
            if (fileSize > 0 && fileSize < 10 * 1024 * 1024) {
                std::vector<char> buf(fileSize + 1, 0);
                DWORD bytesRead = 0;
                if (ReadFile(hFile, buf.data(), fileSize, &bytesRead, NULL) && bytesRead > 0) {
                    std::string content(buf.data(), bytesRead);
                    std::istringstream stream(content);
                    std::string line;
                    while (std::getline(stream, line)) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.empty() || line[0] == '#') continue;

                        if (line[0] == '*') {
                            std::string name = line.substr(1);
                            std::transform(name.begin(), name.end(), name.begin(),
                                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                            g_enabledNames.insert(std::move(name));
                        } else {
                            std::string name = line;
                            std::transform(name.begin(), name.end(), name.begin(),
                                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                            g_disabledNames.insert(std::move(name));
                        }
                    }
                    // V131_STARLESS_PLUGINS_TXT:
                    // Some Wine/CrossOver launchers emit Plugins.txt as a plain
                    // enabled-plugin list with no leading '*'.  The old parser
                    // interpreted every such entry as disabled, leaving the
                    // narrow loader with zero newly compilable plugins.
                    if (g_enabledNames.empty() && !g_disabledNames.empty()) {
                        logger::warn(
                            "V131_STARLESS_PLUGINS_TXT detected: no starred entries; "
                            "treating {} plain entries as enabled",
                            g_disabledNames.size());
                        g_enabledNames.swap(g_disabledNames);
                    }

                    g_pluginsTxtParsed.store(true, std::memory_order_release);
                }
            }
            CloseHandle(hFile);

            logger::info("ManuallyCompileFiles: plugins.txt parsed={}, {} enabled, {} disabled",
                g_pluginsTxtParsed.load(std::memory_order_relaxed), g_enabledNames.size(), g_disabledNames.size());
        }

        // Manual compilation: assign compile indices to all enabled files
        // and populate compiledFileCollection. This replicates what the
        // engine's CompileFiles does when it doesn't skip.
        //
        // v1.22.14: The kActive flag is set BY the compilation process, so it's
        // always 0 when compilation is skipped. Instead, we parse plugins.txt
        // to determine which files are enabled (same source the engine uses).
        //
        // v1.22.15: IDEMPOTENT — safe to call multiple times. Skips files that
        // already have a compile index assigned (compileIndex != 0xFF). This
        // allows incremental compilation during the catalog scan: each call
        // processes any newly-cataloged files since the previous call.
        inline void ManuallyCompileFiles()
        {
            auto* tdh = RE::TESDataHandler::GetSingleton();
            if (!tdh) {
                logger::error("ManuallyCompileFiles: TDH is null!"sv);
                return;
            }

            // Parse plugins.txt once (cached for subsequent calls)
            EnsurePluginsTxtLoaded();

            // --- Find current max compile indices (for idempotent re-entry) ---
            std::uint8_t nextRegIdx = 0;
            std::uint16_t nextEslIdx = 0;

            for (auto& file : tdh->files) {
                if (!file || file->compileIndex == 0xFF) continue;
                if (file->compileIndex == 0xFE) {
                    // ESL — track highest smallFileCompileIndex
                    if (file->smallFileCompileIndex >= nextEslIdx)
                        nextEslIdx = file->smallFileCompileIndex + 1;
                } else {
                    // Regular — track highest compileIndex
                    if (file->compileIndex >= nextRegIdx)
                        nextRegIdx = file->compileIndex + 1;
                }
            }

            // --- Assign compile indices to NEW files only ---
            std::size_t regCount = 0;
            std::size_t eslCount = 0;
            std::size_t skippedAlready = 0;
            std::size_t skippedDisabled = 0;

            for (auto& file : tdh->files) {
                if (!file) continue;

                // Skip files already compiled (idempotent guard)
                if (file->compileIndex != 0xFF) {
                    ++skippedAlready;
                    continue;
                }

                // Determine if this file should be compiled
                bool shouldCompile;
                if (g_pluginsTxtParsed.load(std::memory_order_acquire)) {
                    std::string lowerName(file->fileName);
                    std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    bool isEnabled = g_enabledNames.count(lowerName) > 0;
                    bool isDisabled = g_disabledNames.count(lowerName) > 0;
                    shouldCompile = isEnabled || !isDisabled;
                } else {
                    shouldCompile = true;  // fallback: compile everything
                }

                if (!shouldCompile) {
                    ++skippedDisabled;
                    continue;
                }

                // V155: AE 13753 gates candidate files on TESFile::RecordFlag::kChecked
                // (module+0x1C8E40 reads bit 2 of recordFlags at +0x438).
                // Wine's starless plugins.txt path leaves newly-enabled files unchecked,
                // so AE 13753 skips them before its native compilation/loading pass.
                // Mark only the manually-enabled, still-uncompiled files as checked;
                // do not set kActive (that remains owned by native CompileFiles).
                file->recordFlags.set(RE::TESFile::RecordFlag::kChecked);

                if (file->IsLight()) {
                    if (nextEslIdx <= 0xFFF) {
                        file->compileIndex = 0xFE;
                        file->smallFileCompileIndex = nextEslIdx++;
                        tdh->compiledFileCollection.smallFiles.push_back(file);
                        ++eslCount;
                    } else {
                        logger::warn("ManualCompile: ESL limit exceeded at '{}'", file->fileName);
                    }
                } else {
                    if (nextRegIdx <= 0xFD) {
                        file->compileIndex = nextRegIdx++;
                        tdh->compiledFileCollection.files.push_back(file);
                        ++regCount;
                    } else {
                        logger::warn("ManualCompile: regular plugin limit exceeded at '{}'", file->fileName);
                    }
                }
            }

            // Set loadingFiles = true so the engine proceeds with form loading
            tdh->loadingFiles = true;

            logger::info("ManuallyCompileFiles: assigned {} reg + {} ESL = {} NEW (skipped {} already-compiled, {} disabled)",
                regCount, eslCount, regCount + eslCount, skippedAlready, skippedDisabled);
            logger::info("ManuallyCompileFiles: compiledFileCollection.files={} .smallFiles={} | loadingFiles=TRUE",
                tdh->compiledFileCollection.files.size(),
                tdh->compiledFileCollection.smallFiles.size());
        }

    } // namespace detail
} // namespace Patches::FormCaching
