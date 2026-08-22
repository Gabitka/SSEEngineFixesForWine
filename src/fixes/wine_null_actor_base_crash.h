#pragma once

// Wine-specific fix: null parentCell crashes during actor initialization
//
// Under Wine/CrossOver/Proton, a race condition during game initialization
// causes the PlayerCharacter to be processed before being placed in a cell.
// The actor processing chain (68445→36644→36553→36630→37791→19507→...)
// dereferences many pointers derived from the actor. When PlayerCharacter
// has no parentCell, these cascade into null-pointer crashes at multiple
// points within function 36630 and its callees (37791, 19507, 14371, etc.).
//
// Observed crash sites (all same root cause):
//   36630→41572→38464+0x67:  mov rax, [rcx]        (null ActorValueOwner)
//   36630→37791→19507: 14371+0x10 mov rax, [rcx+0x30]  (null TESActorBaseData)
//   36630→37791→19507: 38464+0x67 mov rax, [rcx]        (null ActorValueOwner)
//   36630→37791+0x8D:  mov ecx, [rax+0x38]              (null result in 37791)
//
// Fix: when PlayerCharacter has no parentCell, do not run the whole 36630
// actor-processing helper. Instead, run only TESObjectREFR::InitItemImpl
// (REL19507), which contains the legitimate Player kStillLoading clear, while
// guarding the two observed pre-clear hazards inside that base lifecycle:
// REL19507+0x59B -> REL14371+0x10 and REL19507+0x5F5 -> REL26457 ->
// ActorValueOwner::GetActorValue -> ActorValueOwner::GetBaseActorValue/REL38464.
// This avoids Actor::InitItemImpl post-base +0x8D and REL36630 post-slot13
// REL41572 crash paths while preserving the base Player initialization.
//
// 36553+0x3F0 is return from 36630, CALL at 36553+0x3EB (5-byte E8).
// 36630+0xD7 is return from 37791, FF 15 indirect CALL at 36630+0xD1 (6 bytes).
// 19507+0x5F5 is a 5-byte E8 CALL to REL26457.

namespace Fixes::WineNullActorBaseCrash
{
    namespace detail
    {
        // Primary fix: hook call to 36630 from 36553.
        // With no Player parentCell, preserve only the base TESObjectREFR
        // InitItem lifecycle and avoid the known Actor/36630 post-base hazards.
        static inline REL::Relocation<void (*)(void*, void*, void*, void*)> _original36630;
        static inline REL::Relocation<void (*)(void*)> _base19507{ REL::ID(19507) };

        inline void Hook36630(void* a1, void* a2, void* a3, void* a4)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player && !player->GetParentCell()) {
                logger::warn(
                    "V82_WINE_NULL_BASEINIT primary36630_base19507_only "
                    "playerNoCell=true");
                _base19507(player);
                return;
            }
            _original36630(a1, a2, a3, a4);
        }

        // Safety net #1: hook call to 37791 from 36630.
        static inline REL::Relocation<void (*)(void*, void*, void*, void*)> _original37791;

        inline void Hook37791(void* a1, void* a2, void* a3, void* a4)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player && !player->GetParentCell()) {
                logger::warn("V81_WINE_NULL_MECHANISM_TRACE safety37791_skip playerNoCell=true");
                return;
            }
            _original37791(a1, a2, a3, a4);
        }

        // Safety net #2: guard 19507 call within 37791
        static inline REL::Relocation<void (*)(void*, void*, void*, void*)> _original19507;

        inline void Hook19507(void* a1, void* a2, void* a3, void* a4)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player && !player->GetParentCell()) {
                return;
            }
            _original19507(a1, a2, a3, a4);
        }

        // Narrow Player-only guard for REL19507+0x5F5 -> REL26457.
        // Static V82 closure proves REL26457 dispatches ActorValueOwner slot1
        // (GetActorValue), which then dispatches slot3 (GetBaseActorValue /
        // REL38464). Returning 0.0f here makes the existing COMISS/JBE skip
        // only the conditional global-float update and continue to the
        // legitimate Player kStillLoading clear.
        static inline REL::Relocation<float (*)(void*, float, bool, bool)> _original26457;

        inline float Hook26457(
            void* a_actorValueOwner,
            float a_arg2,
            bool a_arg3,
            bool a_arg4)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player &&
                !player->GetParentCell() &&
                a_actorValueOwner == static_cast<RE::ActorValueOwner*>(player)) {
                logger::warn(
                    "V82_WINE_NULL_BASEINIT actorValueOwner_guard "
                    "playerNoCell=true return=0");
                return 0.0f;
            }
            return _original26457(a_actorValueOwner, a_arg2, a_arg3, a_arg4);
        }

        // Safety net #3: guard 14371 call within 19507
        static inline REL::Relocation<std::uintptr_t (*)(void*)> _original14371;

        inline std::uintptr_t Hook14371(void* a_this)
        {
            if (reinterpret_cast<std::uintptr_t>(a_this) < 0x10000) {
                logger::warn("V81_WINE_NULL_MECHANISM_TRACE safety14371_lowptr=true");
                return 0;
            }
            return _original14371(a_this);
        }
    }

    inline void Install()
    {
#ifdef SKYRIM_AE
        // Primary: when Player has no cell, run guarded base REL19507 only.
        // E8 CALL at 36553+0x3EB (return at 36553+0x3F0)
        {
            REL::Relocation target{ REL::ID(36553), 0x3EB };
            detail::_original36630 = target.write_call<5>(detail::Hook36630);
            logger::info(
                "installed Wine null parentcell fix "
                "(guarded base InitItem lifecycle)"sv);
        }

        // Safety: skip 37791 within 36630
        // FF 15 indirect CALL at 36630+0xD1 (6 bytes)
        {
            REL::Relocation target{ REL::ID(36630), 0xD1 };
            detail::_original37791 = target.write_call<6>(detail::Hook37791);
        }

        // V6O_WRONG_AE_HOOK19507_DISABLED
        // AE 1.6.1170: REL::ID(37791)+0x20 aliases
        // Character::InitItem+0x20 (SkyrimSE.exe+0x692580),
        // so installing Hook19507 here corrupts the base InitItem call.
        logger::warn(
            "V6O_WRONG_AE_HOOK19507_DISABLED: skipping Hook19507 install; "
            "REL::ID(37791)+0x20 aliases Character::InitItem+0x20 on AE 1.6.1170");

        // Narrow Player ActorValueOwner guard inside base REL19507.
        // CALL at REL19507+0x5F5 to REL26457.
        {
            REL::Relocation target{ REL::ID(19507), 0x5F5 };
            detail::_original26457 = target.write_call<5>(detail::Hook26457);
        }

        // Safety: guard 14371 within 19507
        // CALL at 19507+0x59B (return at 19507+0x5A0)
        {
            REL::Relocation target{ REL::ID(19507), 0x59B };
            detail::_original14371 = target.write_call<5>(detail::Hook14371);
        }

        logger::info("installed Wine null actor base crash fix"sv);
        logger::info(
            "V82_WINE_NULL_BASEINIT install primary36630=base19507_only "
            "safety37791=true safety19507=false guard26457=true "
            "safety14371=true");
#endif
    }
}
