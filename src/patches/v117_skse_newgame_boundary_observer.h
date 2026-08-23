#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <intrin.h>

namespace V117SkseNewGameBoundaryObserver
{
    namespace detail
    {
        constexpr std::uintptr_t kPatchRva = 0x9426F9;
        constexpr std::uintptr_t kVanillaTargetRva = 0x3C9BF0;
        constexpr std::uintptr_t kExpectedReturnRva = 0x9426FE;

        using CurrentSkseTarget_t =
            std::uint8_t (*)(void*, std::uint8_t*, std::uint8_t);

        inline CurrentSkseTarget_t g_currentSkseTarget = nullptr;
        inline std::atomic<std::uint64_t> g_sequence{ 0 };
        inline bool g_installed = false;

        inline bool DecodeDirectCall(
            std::uintptr_t a_site,
            std::uintptr_t& a_target,
            std::int32_t& a_rel32)
        {
            const auto* bytes =
                reinterpret_cast<const std::uint8_t*>(a_site);

            if (bytes[0] != 0xE8) {
                logger::error(
                    "V117_SKSE_NEWGAME_INSTALL installed=false "
                    "reason=opcode_mismatch site=0x{:X} "
                    "opcode=0x{:02X} expected=E8",
                    a_site,
                    bytes[0]);
                spdlog::default_logger()->flush();
                return false;
            }

            std::memcpy(&a_rel32, bytes + 1, sizeof(a_rel32));
            a_target =
                static_cast<std::uintptr_t>(
                    static_cast<std::intptr_t>(a_site + 5) +
                    static_cast<std::intptr_t>(a_rel32));
            return true;
        }

        inline std::uint8_t ObserveSkseNewGameBoundary(
            void* a_self,
            std::uint8_t* a_unk1,
            std::uint8_t a_unk2)
        {
            const auto seq =
                g_sequence.fetch_add(1, std::memory_order_relaxed) + 1;

            const auto base = REL::Module::get().base();
            const auto returnAddress =
                reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto returnRva =
                returnAddress >= base ? returnAddress - base : 0;

            logger::warn(
                "V117_SKSE_NEWGAME_BOUNDARY seq={} phase=enter "
                "self=0x{:X} unk1=0x{:X} unk2={} "
                "returnAddress=0x{:X} returnRva=0x{:X} "
                "expectedReturnRva=0x{:X} exactPatchSiteCaller={} "
                "capturedSkseTarget=0x{:X}",
                seq,
                reinterpret_cast<std::uintptr_t>(a_self),
                reinterpret_cast<std::uintptr_t>(a_unk1),
                static_cast<unsigned>(a_unk2),
                returnAddress,
                returnRva,
                kExpectedReturnRva,
                returnRva == kExpectedReturnRva,
                reinterpret_cast<std::uintptr_t>(g_currentSkseTarget));
            spdlog::default_logger()->flush();

            const auto result =
                g_currentSkseTarget(a_self, a_unk1, a_unk2);

            logger::warn(
                "V117_SKSE_NEWGAME_BOUNDARY seq={} phase=return "
                "result={} returnRva=0x{:X} "
                "capturedSkseTarget=0x{:X}",
                seq,
                static_cast<unsigned>(result),
                returnRva,
                reinterpret_cast<std::uintptr_t>(g_currentSkseTarget));
            spdlog::default_logger()->flush();

            return result;
        }
    }

    inline bool Install()
    {
#ifdef SKYRIM_AE
        using namespace detail;

        if (g_installed) {
            logger::info(
                "V117_SKSE_NEWGAME_INSTALL installed=true "
                "alreadyInstalled=true");
            return true;
        }

        const auto base = REL::Module::get().base();
        const auto site = base + kPatchRva;
        const auto vanillaTarget = base + kVanillaTargetRva;

        std::uintptr_t currentTarget = 0;
        std::int32_t currentRel32 = 0;
        if (!DecodeDirectCall(site, currentTarget, currentRel32)) {
            return false;
        }

        logger::warn(
            "V117_SKSE_NEWGAME_INSTALL prepatch=true "
            "siteRva=0x{:X} site=0x{:X} opcode=E8 rel32={} "
            "currentTarget=0x{:X} vanillaTarget=0x{:X} "
            "skseChainPresent={}",
            kPatchRva,
            site,
            currentRel32,
            currentTarget,
            vanillaTarget,
            currentTarget != vanillaTarget);
        spdlog::default_logger()->flush();

        // Critical safety gate: V117 is only allowed to CHAIN an already
        // installed SKSE target. If the vanilla target is still present,
        // installing our observer would become a substitute for SKSE.
        if (currentTarget == vanillaTarget) {
            logger::error(
                "V117_SKSE_NEWGAME_INSTALL installed=false "
                "reason=skse_chain_not_present "
                "NO_PATCH_PERFORMED=true");
            spdlog::default_logger()->flush();
            return false;
        }

        g_currentSkseTarget =
            reinterpret_cast<CurrentSkseTarget_t>(currentTarget);

        auto& trampoline = SKSE::GetTrampoline();
        trampoline.write_call<5>(
            site,
            ObserveSkseNewGameBoundary);

        std::uintptr_t postInstallTarget = 0;
        std::int32_t postInstallRel32 = 0;
        if (!DecodeDirectCall(
                site,
                postInstallTarget,
                postInstallRel32)) {
            logger::critical(
                "V117_SKSE_NEWGAME_INSTALL installed=unknown "
                "reason=postpatch_decode_failed");
            spdlog::default_logger()->flush();
            return false;
        }

        g_installed = true;

        logger::warn(
            "V117_SKSE_NEWGAME_INSTALL installed=true "
            "mode=chain-current-skse-target "
            "siteRva=0x{:X} capturedSkseTarget=0x{:X} "
            "postInstallDirectTarget=0x{:X} "
            "vanillaTarget=0x{:X} "
            "bypassesSkse=false",
            kPatchRva,
            currentTarget,
            postInstallTarget,
            vanillaTarget);
        spdlog::default_logger()->flush();
        return true;
#else
        logger::info(
            "V117_SKSE_NEWGAME_INSTALL installed=false "
            "reason=not_AE_build");
        return false;
#endif
    }
}
