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
// actor-processing helper. Restore only the exact vanilla Actor::InitItemImpl
// pre-base race assignment, then run TESObjectREFR::InitItemImpl (REL19507),
// which contains the legitimate Player kStillLoading clear, while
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

#ifdef SKYRIM_AE
        // V107: exact AE 1.6.1170 unconditional REL37791 post-slot109 step.
        // V106 instruction-aware CFG proves every path after the save/load
        // conditional block converges on REL::ID(38019) / RVA 0x6A2690.
        // Do not assign an unproven semantic name to this function.
        using V107Rel38019Fn = void (*)(RE::Actor*);
        static inline REL::Relocation<V107Rel38019Fn> _v107Rel38019{ REL::ID(38019) };

        // V108: exact AE 1.6.1170 data relocations used only to observe
        // the four conditional REL37791 tail predicates in one pass.
        static inline REL::Relocation<std::uintptr_t> _v108SaveLoadGlobal{
            REL::ID(403330)
        };
        static inline REL::Relocation<std::uintptr_t> _v108SpecialActorGlobal{
            REL::ID(401069)
        };
        static inline REL::Relocation<std::uintptr_t> _v108ProcessDefaultDword{
            REL::ID(400312)
        };
        static inline REL::Relocation<std::uintptr_t> _v108ProcessListsGlobal{
            REL::ID(400315)
        };

        // V110: restore only the one conditional REL37791 action whose exact
        // vanilla predicate was observed true in V108.
        //
        // ID24682 / RVA 0x3B7E90:
        //   write-lock global registry
        //   -> read Actor+0x40 ActorBase via ID37683
        //   -> insert/update global container via ID24834
        //   -> unlock
        //
        // V109/V109B found no parentCell/currentProcess/controller dependency.
        using V110Rel24682Fn = void (*)(RE::Actor*);
        static inline REL::Relocation<V110Rel24682Fn> _v110Rel24682{
            REL::ID(24682)
        };
#endif

        inline void Hook36630(void* a1, void* a2, void* a3, void* a4)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player && !player->GetParentCell()) {
                // V88: restore the exact pre-base prefix from vanilla
                // Actor::InitItemImpl (AE 1.6.1170 REL37791):
                //   [Actor+0x40] -> ActorBase
                //   [ActorBase+0x158] -> race pointer
                //   race pointer -> [Actor+0x1F8]
                // then execute only the already-guarded TESObjectREFR base
                // lifecycle and return before the known Actor post-base hazards.
                const auto playerAddr = reinterpret_cast<std::uintptr_t>(player);
                const auto actorBase =
                    *reinterpret_cast<const std::uintptr_t*>(playerAddr + 0x40);
                if (actorBase != 0) {
                    const auto race =
                        *reinterpret_cast<const std::uintptr_t*>(actorBase + 0x158);
                    *reinterpret_cast<std::uintptr_t*>(playerAddr + 0x1F8) = race;
                    logger::warn(
                        "V88_WINE_NULL_BASEINIT "
                        "primary36630_actorRacePreseed_base19507 "
                        "playerNoCell=true actorBaseNonNull=true");
                } else {
                    logger::warn(
                        "V88_WINE_NULL_BASEINIT "
                        "primary36630_actorRacePreseed_base19507 "
                        "playerNoCell=true actorBaseNonNull=false");
                }

                _base19507(player);

                // V100_RESTORE_PLAYER_CREATE_MOVEMENT_CONTROLLER
                //
                // AE 1.6.1170 static closure:
                //   REL37791 / RVA 0x692560:
                //     +0x00  preseed Actor+0x1F8 from ActorBase+0x158
                //     +0x20  call TESObjectREFR::InitItemImpl / REL19507
                //     +0x2B  call Player virtual slot 0x109
                //
                // V88 intentionally reproduced the preseed + guarded base REL19507
                // and returned before unsafe post-base Actor work, but that also
                // omitted the immediately-adjacent vanilla slot109 call.
                //
                // V97 later proved Player Actor+0x150 is null when REL37355/37356
                // need it. V98 proved no Player slot109 dispatch occurred in the
                // observed New Game window. Restore ONLY this one omitted vanilla
                // lifecycle step, then still return before the known unsafe
                // REL37791 post-base region.
                const auto playerAddrAfterBase =
                    reinterpret_cast<std::uintptr_t>(player);
                const auto movementControllerBefore =
                    *reinterpret_cast<const std::uintptr_t*>(
                        playerAddrAfterBase + 0x150);
                const auto playerVtable =
                    *reinterpret_cast<const std::uintptr_t*>(playerAddrAfterBase);
                const auto slot109Target =
                    *reinterpret_cast<const std::uintptr_t*>(
                        playerVtable + (sizeof(std::uintptr_t) * 0x109));

                logger::warn(
                    "V100_RESTORE_PLAYER_CREATE_MOVEMENT_CONTROLLER "
                    "phase=before playerNoCell=true "
                    "movementControllerRaw=0x{:X} "
                    "vtable=0x{:X} slot109Target=0x{:X}",
                    movementControllerBefore,
                    playerVtable,
                    slot109Target);
                spdlog::default_logger()->flush();

                if (slot109Target != 0) {
                    using CreateMovementControllerFn =
                        void (*)(RE::PlayerCharacter*);
                    reinterpret_cast<CreateMovementControllerFn>(
                        slot109Target)(player);
                } else {
                    logger::error(
                        "V100_RESTORE_PLAYER_CREATE_MOVEMENT_CONTROLLER "
                        "phase=call slot109Target=null");
                    spdlog::default_logger()->flush();
                }

                const auto movementControllerAfter =
                    *reinterpret_cast<const std::uintptr_t*>(
                        playerAddrAfterBase + 0x150);

                logger::warn(
                    "V100_RESTORE_PLAYER_CREATE_MOVEMENT_CONTROLLER "
                    "phase=after playerNoCell=true "
                    "beforeRaw=0x{:X} afterRaw=0x{:X} "
                    "changed={} becameNonNull={}",
                    movementControllerBefore,
                    movementControllerAfter,
                    movementControllerBefore != movementControllerAfter,
                    movementControllerBefore == 0 &&
                        movementControllerAfter != 0);
                spdlog::default_logger()->flush();

#ifdef SKYRIM_AE
                // V107_REL37791_POST_SLOT109_ID38019_RESTORE
                //
                // V106 whole-tail CFG proves that after vanilla slot0x109:
                // - four remaining direct calls are conditional;
                // - REL::ID(38019) / RVA 0x6A2690 is the only direct call
                //   reached on every path before those later flag-conditional steps.
                //
                // ID38019 first checks Actor+0xF8/currentProcess and returns when
                // absent/disabled. On a deeper active path it reads Actor+0x150.
                // V100 has just restored that movement controller through slot0x109.
                //
                // Restore ONLY this one unconditional vanilla step.
                const auto currentProcessRaw =
                    *reinterpret_cast<const std::uintptr_t*>(
                        playerAddrAfterBase + 0xF8);

                logger::warn(
                    "V107_REL37791_POST_SLOT109_ID38019_RESTORE "
                    "phase=before playerNoCell=true "
                    "currentProcessRaw=0x{:X} movementControllerRaw=0x{:X}",
                    currentProcessRaw,
                    movementControllerAfter);
                spdlog::default_logger()->flush();

                if (movementControllerAfter != 0) {
                    _v107Rel38019(static_cast<RE::Actor*>(player));

                    const auto movementControllerAfterId38019 =
                        *reinterpret_cast<const std::uintptr_t*>(
                            playerAddrAfterBase + 0x150);
                    const auto currentProcessAfterId38019 =
                        *reinterpret_cast<const std::uintptr_t*>(
                            playerAddrAfterBase + 0xF8);

                    logger::warn(
                        "V107_REL37791_POST_SLOT109_ID38019_RESTORE "
                        "phase=after playerNoCell=true "
                        "currentProcessRaw=0x{:X} movementControllerRaw=0x{:X} "
                        "controllerChanged={}",
                        currentProcessAfterId38019,
                        movementControllerAfterId38019,
                        movementControllerAfterId38019 != movementControllerAfter);
                    spdlog::default_logger()->flush();
                } else {
                    logger::error(
                        "V107_REL37791_POST_SLOT109_ID38019_RESTORE "
                        "phase=skip reason=movementControllerStillNull");
                    spdlog::default_logger()->flush();
                }

                // V108_REL37791_CONDITIONAL_TAIL_PREDICATES
                //
                // Behavior-neutral observer for ALL remaining conditional pieces
                // of vanilla AE 1.6.1170 REL37791 after ID38019.
                const auto actorBaseForPredicates =
                    *reinterpret_cast<const std::uintptr_t*>(
                        playerAddrAfterBase + 0x40);
                const auto actorFormFlags =
                    *reinterpret_cast<const std::uint32_t*>(
                        playerAddrAfterBase + 0x10);
                const auto actorFlags28 =
                    *reinterpret_cast<const std::uint32_t*>(
                        playerAddrAfterBase + 0x28);

                std::uint32_t actorBaseFlags38 = 0;
                if (actorBaseForPredicates != 0) {
                    actorBaseFlags38 =
                        *reinterpret_cast<const std::uint32_t*>(
                            actorBaseForPredicates + 0x38);
                }

                const auto saveLoadSingleton =
                    *reinterpret_cast<const std::uintptr_t*>(
                        _v108SaveLoadGlobal.address());

                std::uint32_t saveLoadFlags340 = 0;
                if (saveLoadSingleton != 0) {
                    saveLoadFlags340 =
                        *reinterpret_cast<const std::uint32_t*>(
                            saveLoadSingleton + 0x340);
                }

                const auto specialActorRaw =
                    *reinterpret_cast<const std::uintptr_t*>(
                        _v108SpecialActorGlobal.address());
                const auto processDefaultDword =
                    *reinterpret_cast<const std::uint32_t*>(
                        _v108ProcessDefaultDword.address());
                const auto processListsRaw =
                    *reinterpret_cast<const std::uintptr_t*>(
                        _v108ProcessListsGlobal.address());

                const bool saveLoadBit1 =
                    ((saveLoadFlags340 >> 1) & 0x1u) != 0;
                const bool playerMatchesSpecialActor =
                    playerAddrAfterBase == specialActorRaw;
                const bool actor28MaskNonZero =
                    (actorFlags28 & 0x3FFu) != 0;

                const bool wouldCall41433 =
                    !saveLoadBit1 && !playerMatchesSpecialActor;
                const bool wouldCall12325 =
                    wouldCall41433 && actor28MaskNonZero;
                const bool wouldCall24682 =
                    ((actorBaseFlags38 >> 5) & 0x1u) != 0;
                const bool wouldCall41343 =
                    ((actorFormFlags >> 11) & 0x1u) != 0;
                const bool wouldSetActor204Bit =
                    ((actorBaseFlags38 >> 6) & 0x1u) != 0;

                logger::warn(
                    "V108_REL37791_CONDITIONAL_TAIL_PREDICATES "
                    "player=0x{:X} actorBase=0x{:X} "
                    "saveLoadSingleton=0x{:X} saveLoadFlags340=0x{:08X} "
                    "saveLoadBit1={} specialActorRaw=0x{:X} "
                    "playerMatchesSpecialActor={} actorFlags28=0x{:08X} "
                    "actor28MaskNonZero={} actorBaseFlags38=0x{:08X} "
                    "actorFormFlags=0x{:08X} processDefaultDword=0x{:08X} "
                    "processListsRaw=0x{:X} wouldCall12325={} "
                    "wouldCall41433={} wouldCall24682={} wouldCall41343={} "
                    "wouldSetActor204Bit={}",
                    playerAddrAfterBase,
                    actorBaseForPredicates,
                    saveLoadSingleton,
                    saveLoadFlags340,
                    saveLoadBit1,
                    specialActorRaw,
                    playerMatchesSpecialActor,
                    actorFlags28,
                    actor28MaskNonZero,
                    actorBaseFlags38,
                    actorFormFlags,
                    processDefaultDword,
                    processListsRaw,
                    wouldCall12325,
                    wouldCall41433,
                    wouldCall24682,
                    wouldCall41343,
                    wouldSetActor204Bit);
                spdlog::default_logger()->flush();

                // V110_REL37791_ID24682_RESTORE
                //
                // Restore ONLY the exact conditional vanilla call whose predicate
                // V108 observed true for the Player startup state:
                //   ActorBase+0x38 bit5 == 1.
                //
                // Do not call the other omitted conditional pieces because
                // V108 observed all of their predicates false.
                if (wouldCall24682 && actorBaseForPredicates != 0) {
                    logger::warn(
                        "V110_REL37791_ID24682_RESTORE "
                        "phase=before actorBase=0x{:X} actorBaseFlags38=0x{:08X}",
                        actorBaseForPredicates,
                        actorBaseFlags38);
                    spdlog::default_logger()->flush();

                    _v110Rel24682(static_cast<RE::Actor*>(player));

                    const auto actorBaseAfter24682 =
                        *reinterpret_cast<const std::uintptr_t*>(
                            playerAddrAfterBase + 0x40);

                    logger::warn(
                        "V110_REL37791_ID24682_RESTORE "
                        "phase=after actorBase=0x{:X} actorBaseChanged={}",
                        actorBaseAfter24682,
                        actorBaseAfter24682 != actorBaseForPredicates);
                    spdlog::default_logger()->flush();
                } else {
                    logger::warn(
                        "V110_REL37791_ID24682_RESTORE "
                        "phase=skip wouldCall24682={} actorBase=0x{:X}",
                        wouldCall24682,
                        actorBaseForPredicates);
                    spdlog::default_logger()->flush();
                }
#endif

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
        // V83: PlayerCharacter slot 0x48 / Actor::HasKeywordHelper guard.
        //
        // Exact V82 startup evidence proves that, for Player with no parentCell,
        // Actor::HasKeywordHelper reaches:
        //   nested = [Player+0x1F8]       (non-null)
        //   interface = [nested+0x70]     (null)
        //   call [interface+0x20]         -> access violation
        //
        // CommonLibSSE identifies Actor/TESObjectREFR virtual slot 0x48 as
        // HasKeywordHelper(const BGSKeyword*) const. Preserve the original
        // inherited Actor implementation for every unaffected Player call. Only for the exact
        // Player/no-cell/null-interface state, return through the original
        // TESObjectREFR slot 0x48, matching the vanilla base-result fallback.
        using HasKeywordHelper_t = bool (*)(const RE::TESObjectREFR*, const RE::BGSKeyword*);
        static inline REL::Relocation<HasKeywordHelper_t> _originalPlayerHasKeywordHelper;
        static inline REL::Relocation<HasKeywordHelper_t> _baseTESObjectREFRHasKeywordHelper;

        inline bool HookPlayerHasKeywordHelper(
            const RE::TESObjectREFR* a_self,
            const RE::BGSKeyword* a_keyword)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player &&
                a_self == static_cast<const RE::TESObjectREFR*>(player) &&
                !player->GetParentCell()) {
                const auto selfAddr = reinterpret_cast<std::uintptr_t>(a_self);
                const auto nested = *reinterpret_cast<const std::uintptr_t*>(selfAddr + 0x1F8);
                if (nested != 0) {
                    const auto nestedInterface =
                        *reinterpret_cast<const std::uintptr_t*>(nested + 0x70);
                    if (nestedInterface == 0) {
                        logger::warn(
                            "V83_WINE_NULL_HASKEYWORD_INTERFACE_GUARD "
                            "playerNoCell=true nestedNonNull=true interfaceNull=true "
                            "fallback=TESObjectREFR_slot48");
                        return _baseTESObjectREFRHasKeywordHelper(a_self, a_keyword);
                    }
                }
            }

            return _originalPlayerHasKeywordHelper(a_self, a_keyword);
        }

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

        // V83 narrow Player HasKeywordHelper guard on PlayerCharacter vtable.
        //
        // Actor inherits TESObjectREFR as its primary base, and CommonLibSSE
        // identifies HasKeywordHelper as virtual slot 0x48 in both classes.
        // Capture the untouched TESObjectREFR base implementation first, then
        // replace only PlayerCharacter primary-vtable slot 0x48.
        {
            REL::Relocation<std::uintptr_t> baseVtable{ RE::TESObjectREFR::VTABLE[0] };
            const auto baseAddr =
                *reinterpret_cast<std::uintptr_t*>(
                    baseVtable.address() + sizeof(void*) * 0x48);
            detail::_baseTESObjectREFRHasKeywordHelper = baseAddr;

            REL::Relocation<std::uintptr_t> playerVtable{ RE::PlayerCharacter::VTABLE[0] };
            detail::_originalPlayerHasKeywordHelper =
                playerVtable.write_vfunc(0x48, detail::HookPlayerHasKeywordHelper);
        }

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
            "V88_WINE_NULL_BASEINIT install primary36630=actorRacePreseed_base19507 "
            "haskeywordSlot48Guard=true safety37791=true safety19507=false "
            "guard26457=true safety14371=true");
#endif
    }
}
