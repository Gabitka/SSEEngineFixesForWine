#pragma once

#include <atomic>
#include <cstdint>
#include <intrin.h>

namespace V77Player14FormLifecycleObserver
{
    namespace detail
    {
        constexpr RE::FormID kPlayerFormID = 0x00000014;
        constexpr std::uint32_t kInitializedMask = 1u << 3;
        constexpr std::uint32_t kStillLoadingMask = 1u << 21;

        inline std::atomic<std::uint64_t> g_sequence{ 0 };
        inline bool g_installed = false;

        inline std::uint64_t NextSequence()
        {
            return g_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        inline void LogState(
            const char* a_event,
            const char* a_phase,
            std::uint64_t a_sequence,
            RE::PlayerCharacter* a_self,
            std::uintptr_t a_caller,
            const void* a_aux = nullptr,
            int a_result = -1)
        {
            const auto flags = a_self ? a_self->formFlags : 0u;
            const auto formID = a_self ? a_self->formID : 0u;
            auto* singleton = RE::PlayerCharacter::GetSingleton();
            const auto base = REL::Module::get().base();
            const auto callerRva = a_caller >= base ? a_caller - base : 0;

            logger::info(
                "V77_PLAYER14_FORM_LIFECYCLE seq={} event={} phase={} "
                "self=0x{:X} formID=0x{:08X} flags=0x{:08X} "
                "initialized={} stillLoading={} singleton=0x{:X} selfIsSingleton={} "
                "caller=0x{:X} callerMinusSkyrimBase=0x{:X} aux=0x{:X} result={}",
                a_sequence,
                a_event ? a_event : "(null)",
                a_phase ? a_phase : "(null)",
                reinterpret_cast<std::uintptr_t>(a_self),
                formID,
                flags,
                (flags & kInitializedMask) != 0,
                (flags & kStillLoadingMask) != 0,
                reinterpret_cast<std::uintptr_t>(singleton),
                a_self != nullptr && a_self == singleton,
                a_caller,
                callerRva,
                reinterpret_cast<std::uintptr_t>(a_aux),
                a_result);
            spdlog::default_logger()->flush();
        }

        struct LoadHook
        {
            static bool Thunk(RE::PlayerCharacter* a_self, RE::TESFile* a_mod)
            {
                const auto seq = NextSequence();
                const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                LogState("Load", "enter", seq, a_self, caller, a_mod);

                const bool result = _original(a_self, a_mod);

                LogState("Load", "exit", seq, a_self, caller, a_mod, result ? 1 : 0);
                return result;
            }

            inline static REL::Relocation<decltype(Thunk)> _original;
        };

        struct RevertHook
        {
            static void Thunk(RE::PlayerCharacter* a_self, RE::BGSLoadFormBuffer* a_buf)
            {
                const auto seq = NextSequence();
                const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                LogState("Revert", "enter", seq, a_self, caller, a_buf);

                _original(a_self, a_buf);

                LogState("Revert", "exit", seq, a_self, caller, a_buf);
            }

            inline static REL::Relocation<decltype(Thunk)> _original;
        };

        struct InitItemHook
        {
            static void Thunk(RE::PlayerCharacter* a_self)
            {
                const auto seq = NextSequence();
                const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                LogState("InitItemImpl", "enter", seq, a_self, caller);

                _original(a_self);

                LogState("InitItemImpl", "exit", seq, a_self, caller);
            }

            inline static REL::Relocation<decltype(Thunk)> _original;
        };
    }

    inline void Install()
    {
        if (detail::g_installed) {
            logger::info("V77_PLAYER14_FORM_LIFECYCLE_INSTALL installed=true alreadyInstalled=true");
            return;
        }

        REL::Relocation<std::uintptr_t> playerVtable{ RE::PlayerCharacter::VTABLE[0] };

        const auto beforeLoad = playerVtable.address() + (0x06 * sizeof(std::uintptr_t));
        const auto beforeRevert = playerVtable.address() + (0x12 * sizeof(std::uintptr_t));
        const auto beforeInit = playerVtable.address() + (0x13 * sizeof(std::uintptr_t));

        detail::LoadHook::_original = playerVtable.write_vfunc(0x06, &detail::LoadHook::Thunk);
        detail::RevertHook::_original = playerVtable.write_vfunc(0x12, &detail::RevertHook::Thunk);
        detail::InitItemHook::_original = playerVtable.write_vfunc(0x13, &detail::InitItemHook::Thunk);

        detail::g_installed = true;

        const auto base = REL::Module::get().base();
        logger::info(
            "V77_PLAYER14_FORM_LIFECYCLE_INSTALL installed=true "
            "playerVtable=0x{:X} "
            "originalLoad=0x{:X} originalLoadRva=0x{:X} "
            "originalRevert=0x{:X} originalRevertRva=0x{:X} "
            "originalInitItem=0x{:X} originalInitItemRva=0x{:X} "
            "slot06Address=0x{:X} slot12Address=0x{:X} slot13Address=0x{:X}",
            playerVtable.address(),
            detail::LoadHook::_original.address(),
            detail::LoadHook::_original.address() >= base ? detail::LoadHook::_original.address() - base : 0,
            detail::RevertHook::_original.address(),
            detail::RevertHook::_original.address() >= base ? detail::RevertHook::_original.address() - base : 0,
            detail::InitItemHook::_original.address(),
            detail::InitItemHook::_original.address() >= base ? detail::InitItemHook::_original.address() - base : 0,
            beforeLoad,
            beforeRevert,
            beforeInit);
        spdlog::default_logger()->flush();
    }
}
