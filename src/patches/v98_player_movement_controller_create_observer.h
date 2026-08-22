#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <intrin.h>

// V98_PLAYER_MOVEMENT_CONTROLLER_CREATE_OBSERVER
//
// AE-only, behavior-neutral PlayerCharacter observer.
//
// V97 proved that when the New Game path reaches REL37355/REL37356,
// Player movementController at the AE runtime slot Actor+0x150 is null.
// V98 asks the upstream lifecycle question instead of skipping another
// downstream call:
//
//   Was PlayerCharacter::CreateMovementController() called?
//   If so, did the normal engine implementation populate Actor+0x150?
//
// This observer never writes Actor+0x150, never constructs a controller,
// never substitutes a result, and calls the original virtual exactly once.

#ifdef SKYRIM_AE
namespace V98PlayerMovementControllerCreateObserver
{
    namespace detail
    {
        inline std::atomic<std::uint64_t> g_sequence{ 0 };
        inline bool g_installed = false;

        inline std::uint64_t NextSequence()
        {
            return g_sequence.fetch_add(
                       1, std::memory_order_relaxed) +
                   1;
        }

        inline std::uintptr_t ReadMovementControllerRaw(
            RE::PlayerCharacter* a_self)
        {
            std::uintptr_t raw = 0;
            if (a_self) {
                std::memcpy(
                    &raw,
                    reinterpret_cast<const std::uint8_t*>(a_self) + 0x150,
                    sizeof(raw));
            }
            return raw;
        }

        struct CreateMovementControllerHook
        {
            static void Thunk(RE::PlayerCharacter* a_self)
            {
                const auto seq = NextSequence();
                const auto caller =
                    reinterpret_cast<std::uintptr_t>(_ReturnAddress());
                const auto base = REL::Module::get().base();
                const auto callerRva =
                    caller >= base ? caller - base : 0;

                auto* singletonBefore =
                    RE::PlayerCharacter::GetSingleton();
                const auto beforeRaw =
                    ReadMovementControllerRaw(a_self);

                logger::warn(
                    "V98_PLAYER_MOVEMENT_CONTROLLER_CREATE "
                    "seq={} phase=enter "
                    "self=0x{:X} formID=0x{:08X} "
                    "singleton=0x{:X} selfIsSingleton={} "
                    "caller=0x{:X} callerMinusSkyrimBase=0x{:X} "
                    "movementControllerRaw=0x{:X}",
                    seq,
                    reinterpret_cast<std::uintptr_t>(a_self),
                    a_self ? a_self->GetFormID() : 0,
                    reinterpret_cast<std::uintptr_t>(singletonBefore),
                    a_self != nullptr && a_self == singletonBefore,
                    caller,
                    callerRva,
                    beforeRaw);
                spdlog::default_logger()->flush();

                _original(a_self);

                auto* singletonAfter =
                    RE::PlayerCharacter::GetSingleton();
                const auto afterRaw =
                    ReadMovementControllerRaw(a_self);

                logger::warn(
                    "V98_PLAYER_MOVEMENT_CONTROLLER_CREATE "
                    "seq={} phase=exit "
                    "self=0x{:X} formID=0x{:08X} "
                    "singleton=0x{:X} selfIsSingleton={} "
                    "caller=0x{:X} callerMinusSkyrimBase=0x{:X} "
                    "beforeRaw=0x{:X} afterRaw=0x{:X} "
                    "changed={} becameNonNull={} becameNull={}",
                    seq,
                    reinterpret_cast<std::uintptr_t>(a_self),
                    a_self ? a_self->GetFormID() : 0,
                    reinterpret_cast<std::uintptr_t>(singletonAfter),
                    a_self != nullptr && a_self == singletonAfter,
                    caller,
                    callerRva,
                    beforeRaw,
                    afterRaw,
                    beforeRaw != afterRaw,
                    beforeRaw == 0 && afterRaw != 0,
                    beforeRaw != 0 && afterRaw == 0);
                spdlog::default_logger()->flush();
            }

            inline static REL::Relocation<decltype(Thunk)> _original;
        };
    }

    inline void Install()
    {
        if (detail::g_installed) {
            logger::info(
                "V98_PLAYER_MOVEMENT_CONTROLLER_CREATE_OBSERVER_INSTALL "
                "installed=true alreadyInstalled=true");
            spdlog::default_logger()->flush();
            return;
        }

        REL::Relocation<std::uintptr_t> playerVtable{
            RE::PlayerCharacter::VTABLE[0]
        };

        constexpr std::size_t kCreateMovementControllerSlot = 0x109;
        const auto slotAddress =
            playerVtable.address() +
            (kCreateMovementControllerSlot * sizeof(std::uintptr_t));

        detail::CreateMovementControllerHook::_original =
            playerVtable.write_vfunc(
                kCreateMovementControllerSlot,
                &detail::CreateMovementControllerHook::Thunk);

        detail::g_installed = true;

        const auto base = REL::Module::get().base();
        const auto original =
            detail::CreateMovementControllerHook::_original.address();
        const auto originalRva =
            original >= base ? original - base : 0;

        logger::warn(
            "V98_PLAYER_MOVEMENT_CONTROLLER_CREATE_OBSERVER_INSTALL "
            "installed=true slot=0x109 "
            "playerVtable=0x{:X} slotAddress=0x{:X} "
            "original=0x{:X} originalRva=0x{:X}",
            playerVtable.address(),
            slotAddress,
            original,
            originalRva);
        spdlog::default_logger()->flush();
    }
}
#else
namespace V98PlayerMovementControllerCreateObserver
{
    inline void Install()
    {
    }
}
#endif
