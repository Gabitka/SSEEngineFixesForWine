#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <intrin.h>

namespace V126NewGameReturnObserver
{
    namespace detail
    {
        // SkyrimSE.exe 1.6.1170 exact identity:
        // SHA256 80c1ea737d33c6bfac09b101b8d77ab0f9f6630128c3ed052f9d945bed54e7e4
        //
        // Proven static call chain:
        //
        //   0x9426D9: E8 C2 DA 89 FF    call 0x1E01A0
        //   0x9426DE: 48 85 C0          test rax,rax
        //   0x9426E1: 74 5F             je 0x942742
        //   0x9426E3: 80 78 1A 4D       cmp byte ptr [rax+0x1A],0x4D
        //   0x9426E7: 75 59             jne 0x942742
        //
        // V126 is observation-only:
        // - chains the exact original 0x1E01A0 target
        // - preserves the returned RAX value exactly
        // - logs RAX
        // - when RAX != 0, observes byte [RAX+0x1A]
        // - does not alter the byte or returned pointer
        // - does not touch the independent V117 patch at 0x9426F9

        constexpr std::uintptr_t kPatchRva = 0x9426D9;
        constexpr std::uintptr_t kExpectedTargetRva = 0x1E01A0;
        constexpr std::uintptr_t kExpectedReturnRva = 0x9426DE;
        constexpr std::uintptr_t kObservedByteOffset = 0x1A;
        constexpr std::uint8_t kExpectedObservedByte = 0x4D;
        constexpr std::uint32_t kMq101FormId = 0x0003372B;

        // Immediately before the original call:
        //
        //   8B 4C 24 40    mov ecx,[rsp+0x40]
        //
        // so the observed call has one explicit 32-bit RCX argument.
        // Using uint32_t preserves the exact zero-extended RCX value.
        using OriginalTarget_t =
            std::uintptr_t (*)(std::uint32_t);

        inline OriginalTarget_t g_originalTarget = nullptr;
        inline std::atomic<std::uint64_t> g_sequence{ 0 };
        inline bool g_installed = false;

        inline void LogMq101LookupSnapshotImpl(const char* a_boundary)
        {
            if (!g_originalTarget) {
                logger::warn(
                    "V127_MQ101_LOOKUP boundary={} formID=0x{:08X} "
                    "targetReady=false lookupOnly=true",
                    a_boundary ? a_boundary : "(null)",
                    kMq101FormId);
                spdlog::default_logger()->flush();
                return;
            }

            // V128: runtime controls for the exact same lookup target.
            // If these known forms resolve while MQ101 remains null, the lookup
            // function itself is alive and the problem is specific to MQ101.
            const auto logKnownForm = [](const char* a_name, std::uint32_t a_formId) {
                const auto controlResult = g_originalTarget(a_formId);
                logger::warn(
                    "V128_KNOWN_FORM_LOOKUP name={} formID=0x{:08X} "
                    "rax=0x{:X} raxNonNull={} lookupOnly=true",
                    a_name ? a_name : "(null)",
                    a_formId,
                    controlResult,
                    controlResult != 0);
            };

            logKnownForm("PlayerRef", 0x00000014);
            logKnownForm("PlayerBase", 0x00000007);
            logKnownForm("Gold001", 0x0000003B);

            // V129: inspect the engine's raw global form-by-ID map directly,
            // without changing cache/loading state and without performing an
            // additional native lookup. This distinguishes "MQ101 absent from
            // the map" from "MQ101 present but GetFormByNumericId rejects it".
            const auto allFormsAccess = RE::TESForm::GetAllForms();
            const auto* allForms = allFormsAccess.first;
            std::uintptr_t rawMapForm = 0;
            std::size_t rawMapSize = 0;
            bool rawMapFound = false;
            if (allForms) {
                rawMapSize = allForms->size();
                const auto it = allForms->find(kMq101FormId);
                if (it != allForms->end()) {
                    rawMapFound = true;
                    rawMapForm = reinterpret_cast<std::uintptr_t>(it->second);
                }
            }

            logger::warn(
                "V129_MQ101_RAW_FORM_MAP boundary={} formID=0x{:08X} "
                "mapReady={} mapSize={} found={} form=0x{:X} nonNull={} lookupOnly=true",
                a_boundary ? a_boundary : "(null)",
                kMq101FormId,
                allForms != nullptr,
                rawMapSize,
                rawMapFound,
                rawMapForm,
                rawMapForm != 0);

            const auto result =
                g_originalTarget(kMq101FormId);

            bool byte1ARead = false;
            std::uint8_t byte1A = 0;

            if (result != 0) {
                std::memcpy(
                    &byte1A,
                    reinterpret_cast<const void*>(
                        result + kObservedByteOffset),
                    sizeof(byte1A));
                byte1ARead = true;
            }

            logger::warn(
                "V127_MQ101_LOOKUP boundary={} formID=0x{:08X} "
                "targetReady=true rax=0x{:X} raxNonNull={} "
                "byte1ARead={} byte1A=0x{:02X} byte1AEquals4D={} "
                "lookupOnly=true",
                a_boundary ? a_boundary : "(null)",
                kMq101FormId,
                result,
                result != 0,
                byte1ARead,
                static_cast<unsigned>(byte1A),
                byte1ARead && byte1A == kExpectedObservedByte);

            spdlog::default_logger()->flush();
        }

        inline bool DecodeDirectCall(
            std::uintptr_t a_site,
            std::uintptr_t& a_target,
            std::int32_t& a_rel32)
        {
            const auto* bytes =
                reinterpret_cast<const std::uint8_t*>(a_site);

            if (bytes[0] != 0xE8) {
                logger::error(
                    "V126_NEWGAME_RETURN_INSTALL installed=false "
                    "reason=opcode_mismatch site=0x{:X} "
                    "opcode=0x{:02X} expected=E8 "
                    "NO_PATCH_PERFORMED=true",
                    a_site,
                    bytes[0]);
                spdlog::default_logger()->flush();
                return false;
            }

            std::memcpy(
                &a_rel32,
                bytes + 1,
                sizeof(a_rel32));

            a_target =
                static_cast<std::uintptr_t>(
                    static_cast<std::intptr_t>(a_site + 5) +
                    static_cast<std::intptr_t>(a_rel32));

            return true;
        }

        inline std::uintptr_t ObserveReturn(
            std::uint32_t a_arg)
        {
            const auto seq =
                g_sequence.fetch_add(
                    1,
                    std::memory_order_relaxed) + 1;

            const auto base =
                REL::Module::get().base();

            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(
                    _ReturnAddress());

            const auto returnRva =
                returnAddress >= base ?
                returnAddress - base :
                0;

            logger::warn(
                "V126_NEWGAME_RETURN seq={} phase=enter "
                "arg=0x{:08X} "
                "returnAddress=0x{:X} returnRva=0x{:X} "
                "expectedReturnRva=0x{:X} exactPatchSiteCaller={} "
                "originalTarget=0x{:X}",
                seq,
                a_arg,
                returnAddress,
                returnRva,
                kExpectedReturnRva,
                returnRva == kExpectedReturnRva,
                reinterpret_cast<std::uintptr_t>(
                    g_originalTarget));

            spdlog::default_logger()->flush();

            // Execute the exact original target.
            const auto result =
                g_originalTarget(a_arg);

            bool byte1ARead = false;
            std::uint8_t byte1A = 0;

            if (result != 0) {
                // The untouched vanilla code immediately performs:
                //
                //   cmp byte ptr [rax+0x1A],0x4D
                //
                // after this call. Observe the same byte without mutating it.
                std::memcpy(
                    &byte1A,
                    reinterpret_cast<const void*>(
                        result + kObservedByteOffset),
                    sizeof(byte1A));

                byte1ARead = true;
            }

            logger::warn(
                "V126_NEWGAME_RETURN seq={} phase=return "
                "rax=0x{:X} raxNonNull={} "
                "byte1ARead={} byte1A=0x{:02X} "
                "byte1AEquals4D={} "
                "returnRva=0x{:X} exactPatchSiteCaller={}",
                seq,
                result,
                result != 0,
                byte1ARead,
                static_cast<unsigned>(byte1A),
                byte1ARead &&
                    byte1A == kExpectedObservedByte,
                returnRva,
                returnRva == kExpectedReturnRva);

            spdlog::default_logger()->flush();

            // Behavior-neutral: return the exact original RAX.
            return result;
        }
    }

    inline void LogMq101LookupSnapshot(const char* a_boundary)
    {
#ifdef SKYRIM_AE
        detail::LogMq101LookupSnapshotImpl(a_boundary);
#else
        (void)a_boundary;
#endif
    }

    inline bool Install()
    {
#ifdef SKYRIM_AE
        using namespace detail;

        if (g_installed) {
            logger::info(
                "V126_NEWGAME_RETURN_INSTALL "
                "installed=true alreadyInstalled=true");
            return true;
        }

        const auto base =
            REL::Module::get().base();

        const auto site =
            base + kPatchRva;

        const auto expectedTarget =
            base + kExpectedTargetRva;

        std::uintptr_t currentTarget = 0;
        std::int32_t currentRel32 = 0;

        if (!DecodeDirectCall(
                site,
                currentTarget,
                currentRel32)) {
            return false;
        }

        logger::warn(
            "V126_NEWGAME_RETURN_INSTALL prepatch=true "
            "siteRva=0x{:X} site=0x{:X} "
            "opcode=E8 rel32={} "
            "currentTarget=0x{:X} "
            "expectedTarget=0x{:X} "
            "exactTarget={}",
            kPatchRva,
            site,
            currentRel32,
            currentTarget,
            expectedTarget,
            currentTarget == expectedTarget);

        spdlog::default_logger()->flush();

        // Critical identity gate.
        // Never hook an unexpected call target.
        if (currentTarget != expectedTarget) {
            logger::error(
                "V126_NEWGAME_RETURN_INSTALL "
                "installed=false "
                "reason=target_identity_mismatch "
                "NO_PATCH_PERFORMED=true");
            spdlog::default_logger()->flush();
            return false;
        }

        g_originalTarget =
            reinterpret_cast<OriginalTarget_t>(
                currentTarget);

        auto& trampoline =
            SKSE::GetTrampoline();

        trampoline.write_call<5>(
            site,
            ObserveReturn);

        std::uintptr_t postInstallTarget = 0;
        std::int32_t postInstallRel32 = 0;

        if (!DecodeDirectCall(
                site,
                postInstallTarget,
                postInstallRel32)) {
            logger::critical(
                "V126_NEWGAME_RETURN_INSTALL "
                "installed=unknown "
                "reason=postpatch_decode_failed");
            spdlog::default_logger()->flush();
            return false;
        }

        g_installed = true;

        logger::warn(
            "V126_NEWGAME_RETURN_INSTALL "
            "installed=true "
            "mode=chain-exact-original-target "
            "siteRva=0x{:X} "
            "capturedOriginalTarget=0x{:X} "
            "postInstallDirectTarget=0x{:X} "
            "expectedOriginalTarget=0x{:X} "
            "preservesReturnRax=true "
            "v117SiteUntouched=0x9426F9",
            kPatchRva,
            currentTarget,
            postInstallTarget,
            expectedTarget);

        spdlog::default_logger()->flush();

        // V127: one read-only control lookup at the kDataLoaded install boundary.
        LogMq101LookupSnapshotImpl("kDataLoaded-post-install");

        return true;
#else
        logger::info(
            "V126_NEWGAME_RETURN_INSTALL "
            "installed=false reason=not_AE_build");
        return false;
#endif
    }
}
