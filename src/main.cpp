// SSE Engine Fixes for Wine — Wine/Proton/CrossOver-compatible fork of SSE Engine Fixes
//
// All credit for the original reverse engineering and bug fixes goes to
// aers and contributors of SSE Engine Fixes:
//   https://github.com/aers/EngineFixesSkyrim64
//   https://www.nexusmods.com/skyrimspecialedition/mods/17230
//
// This fork removes the d3dx9_42.dll preloader requirement and installs
// all hooks during normal SKSE plugin load instead. The TBB dependency
// is replaced with standard C++ synchronization primitives, and the
// memory allocator uses HeapAlloc/HeapFree (Wine-compatible) instead of TBB.
//
// License: MIT (same as upstream SSE Engine Fixes)

#include <atomic>
#include <cstring>

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/msvc_sink.h>
#include <spdlog/spdlog.h>

#include "clean_cosaves.h"
#include "fixes/bslightingshader_parallax_bug.h"
#include "fixes/fixes.h"
#include "fixes/save_screenshots.h"
#include "fixes/tree_reflections.h"
#include "fixes/wine_null_actor_base_crash.h"
#include "patches/editor_id_cache.h"
#include "patches/form_caching.h"
#include "patches/v74_player14_vm_lifecycle_observer.h"
#include "patches/v117_skse_newgame_boundary_observer.h"
#include "patches/v126_newgame_return_observer.h"
#include "patches/v77_player14_form_lifecycle_observer.h"
#include "patches/v98_player_movement_controller_create_observer.h"
#include "patches/memory_manager.h"
#include "patches/patches.h"
#include "patches/save_added_sound_categories.h"
#include "patches/suppress_address_library_dialog.h"
#include "settings.h"
#include "warnings/warnings.h"

std::chrono::high_resolution_clock::time_point start;

static std::atomic_bool g_v96MainMenuHideQueued{ false };

// V95_MENU_TRANSITION_OBSERVER
// Behavior-neutral observer only: never opens/closes menus and never mutates UI.
class V95MenuTransitionObserver final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
{
public:
    static V95MenuTransitionObserver* GetSingleton()
    {
        static V95MenuTransitionObserver singleton;
        return std::addressof(singleton);
    }

    RE::BSEventNotifyControl ProcessEvent(
        const RE::MenuOpenCloseEvent* a_event,
        RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
    {
        if (!a_event) {
            return RE::BSEventNotifyControl::kContinue;
        }
        logger::info("V95_MENU_EVENT name={} opening={}",
            a_event->menuName.c_str() ? a_event->menuName.c_str() : "(null)",
            a_event->opening);

        // V127: behavior-neutral control lookup before any New Game action.
        if (a_event->opening && a_event->menuName == RE::MainMenu::MENU_NAME) {
            V126NewGameReturnObserver::LogMq101LookupSnapshot("main-menu-open");
        }

        // V96: V95 proved HUD can open while Main Menu remains open.
        // Queue one normal engine kHide message only in that exact state.
        static bool v96HideIssued = false;
        if (!v96HideIssued && a_event->opening &&
            a_event->menuName == RE::HUDMenu::MENU_NAME) {
            auto* ui = RE::UI::GetSingleton();
            const bool mainMenuStillOpen =
                ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
            logger::warn(
                "V96_HUD_TRANSITION hudOpening=true mainMenuStillOpen={}",
                mainMenuStillOpen);
            if (mainMenuStillOpen) {
                if (auto* queue = RE::UIMessageQueue::GetSingleton()) {
                    v96HideIssued = true;
                    g_v96MainMenuHideQueued.store(
                        true, std::memory_order_release);
                    queue->AddMessage(
                        RE::BSFixedString(RE::MainMenu::MENU_NAME),
                        RE::UI_MESSAGE_TYPE::kHide,
                        nullptr);
                    logger::warn(
                        "V96_MAINMENU_HIDE_QUEUED reason=hud_open_while_mainmenu_open");
                } else {
                    logger::warn(
                        "V96_MAINMENU_HIDE_NOT_QUEUED reason=ui_message_queue_null");
                }
            }
        }

        spdlog::default_logger()->flush();
        return RE::BSEventNotifyControl::kContinue;
    }

private:
    V95MenuTransitionObserver() = default;
};

static bool g_v95MenuObserverInstalled = false;

static void V95InstallMenuObserver()
{
    if (g_v95MenuObserverInstalled) return;
    auto* ui = RE::UI::GetSingleton();
    if (!ui) {
        logger::warn("V95_MENU_OBSERVER_INSTALL ui=null");
        spdlog::default_logger()->flush();
        return;
    }
    ui->AddEventSink(V95MenuTransitionObserver::GetSingleton());
    g_v95MenuObserverInstalled = true;
    logger::info("V95_MENU_OBSERVER_INSTALL success=true");
    spdlog::default_logger()->flush();
}


// V97_PLAYER_MOVEMENT_CONTROLLER_NULL_GUARD
//
// V96 proved that forcing the stalled Main Menu transition allows New Game
// to reach Loading Menu. The next observed failure is a native Player crash:
//
//   REL 37355 + 0x17: mov rcx, [Actor + 0x150]
//   REL 37355 + 0x1E: mov rax, [rcx]       <-- AV when rcx == nullptr
//
// On AE 1.6.1170 Actor+0x150 is movementController.
//
// Static analysis also proved that the sole caller, REL 37350, immediately
// invokes REL 37356 after REL 37355, and REL 37356 contains another
// unguarded movementController dereference at +0x2DE/+0x2E5.
//
// Therefore V97 intercepts ONLY the two direct calls in REL 37350:
//   REL37350 + 0xF0 -> REL37355
//   REL37350 + 0xFB -> REL37356
//
// Normal behavior is untouched unless ALL are true:
//   - actor is exactly PlayerCharacter
//   - V96 actually queued the Main Menu hide
//   - Player movementController is null
//
// This is intentionally NOT a generic VEH and does not enable Patches::Install().

#ifdef SKYRIM_AE
namespace
{
    using V97Rel37355Fn = void (*)(RE::Actor*);
    using V97Rel37356Fn = void (*)(RE::Actor*, float);

    static std::atomic<unsigned> g_v97Rel37355SkipCount{ 0 };
    static std::atomic<unsigned> g_v97Rel37356SkipCount{ 0 };

    bool V97ShouldSkipPlayerMovementControllerPath(RE::Actor* a_actor)
    {
        if (!a_actor) {
            return false;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || a_actor != player) {
            return false;
        }

        if (!g_v96MainMenuHideQueued.load(std::memory_order_acquire)) {
            return false;
        }

        // Pinned CommonLibSSE is pre-NG and has no GetActorRuntimeData().
        // For AE >= 1.6.629, Actor runtime data shifts from +0xE0 to +0xE8;
        // movementController is +0x68 inside that block => Actor+0x150.
        // Read the exact pointer-sized slot used by the native code instead of
        // the pinned header's SE-layout member at Actor+0x148.
        std::uintptr_t movementControllerRaw = 0;
        std::memcpy(
            &movementControllerRaw,
            reinterpret_cast<const std::uint8_t*>(a_actor) + 0x150,
            sizeof(movementControllerRaw));
        return movementControllerRaw == 0;
    }

    void V97Rel37355Thunk(RE::Actor* a_actor)
    {
        if (V97ShouldSkipPlayerMovementControllerPath(a_actor)) {
            const auto count =
                g_v97Rel37355SkipCount.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            logger::warn(
                "V97_REL37355_SKIPPED count={} "
                "actor=0x{:X} formID=0x{:08X} "
                "v96HideQueued=true movementController=null",
                count,
                reinterpret_cast<std::uintptr_t>(a_actor),
                a_actor ? a_actor->GetFormID() : 0);

            spdlog::default_logger()->flush();
            return;
        }

        static REL::Relocation<V97Rel37355Fn> original{
            REL::ID(37355)
        };
        original(a_actor);
    }

    void V97Rel37356Thunk(RE::Actor* a_actor, float a_arg)
    {
        if (V97ShouldSkipPlayerMovementControllerPath(a_actor)) {
            const auto count =
                g_v97Rel37356SkipCount.fetch_add(
                    1, std::memory_order_relaxed) + 1;

            logger::warn(
                "V97_REL37356_SKIPPED count={} "
                "actor=0x{:X} formID=0x{:08X} "
                "arg={} v96HideQueued=true movementController=null",
                count,
                reinterpret_cast<std::uintptr_t>(a_actor),
                a_actor ? a_actor->GetFormID() : 0,
                a_arg);

            spdlog::default_logger()->flush();
            return;
        }

        static REL::Relocation<V97Rel37356Fn> original{
            REL::ID(37356)
        };
        original(a_actor, a_arg);
    }

    bool V97VerifyDirectCall(
        std::uintptr_t a_site,
        std::uintptr_t a_expectedTarget,
        const char* a_name)
    {
        const auto* bytes =
            reinterpret_cast<const std::uint8_t*>(a_site);

        if (bytes[0] != 0xE8) {
            logger::error(
                "V97_INSTALL_FAIL site={} addr=0x{:X} "
                "opcode=0x{:02X} expected=E8",
                a_name, a_site, bytes[0]);
            return false;
        }

        std::int32_t rel = 0;
        std::memcpy(&rel, bytes + 1, sizeof(rel));

        const auto actualTarget =
            static_cast<std::uintptr_t>(
                static_cast<std::intptr_t>(a_site + 5) +
                static_cast<std::intptr_t>(rel));

        if (actualTarget != a_expectedTarget) {
            logger::error(
                "V97_INSTALL_FAIL site={} addr=0x{:X} "
                "actualTarget=0x{:X} expectedTarget=0x{:X}",
                a_name,
                a_site,
                actualTarget,
                a_expectedTarget);
            return false;
        }

        return true;
    }

    void V97InstallPlayerMovementControllerNullGuard()
    {
        static bool installed = false;
        if (installed) {
            return;
        }

        REL::Relocation<std::uintptr_t> caller{
            REL::ID(37350)
        };
        REL::Relocation<std::uintptr_t> rel37355{
            REL::ID(37355)
        };
        REL::Relocation<std::uintptr_t> rel37356{
            REL::ID(37356)
        };

        const auto site37355 = caller.address() + 0xF0;
        const auto site37356 = caller.address() + 0xFB;

        const bool site55OK =
            V97VerifyDirectCall(
                site37355,
                rel37355.address(),
                "REL37350+0xF0->REL37355");

        const bool site56OK =
            V97VerifyDirectCall(
                site37356,
                rel37356.address(),
                "REL37350+0xFB->REL37356");

        if (!site55OK || !site56OK) {
            logger::error(
                "V97_PLAYER_MOVEMENT_CONTROLLER_NULL_GUARD "
                "installed=false reason=callsite_identity_mismatch");
            spdlog::default_logger()->flush();
            return;
        }

        auto& trampoline = SKSE::GetTrampoline();

        trampoline.write_call<5>(
            site37355,
            V97Rel37355Thunk);

        trampoline.write_call<5>(
            site37356,
            V97Rel37356Thunk);

        installed = true;

        logger::warn(
            "V97_PLAYER_MOVEMENT_CONTROLLER_NULL_GUARD "
            "installed=true "
            "callerREL=37350 "
            "site55=0x{:X} original55=0x{:X} "
            "site56=0x{:X} original56=0x{:X}",
            site37355,
            rel37355.address(),
            site37356,
            rel37356.address());

        spdlog::default_logger()->flush();
    }
}
#else
static void V97InstallPlayerMovementControllerNullGuard()
{
}
#endif

// V73_PLAYER14_VM_BIND_STATE
// Diagnostic queries only. This function never calls BindObject/CreateObject,
// MoveBoundObjects/ResetAllBoundObjects, never writes g_formCache, and never
// substitutes any game return value.
void V73LogPlayer14VMBindingState(const char* a_boundary)
{
    auto* player = RE::PlayerCharacter::GetSingleton();

    RE::TESForm* cachePtr = nullptr;
    const bool cacheHas =
        Patches::FormCaching::detail::V6U_CacheLookup(
            Patches::FormCaching::detail::kV72PlayerFormId,
            cachePtr);

    auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
    auto* handlePolicy = vm ? vm->GetObjectHandlePolicy() : nullptr;

    RE::VMHandle emptyHandle = 0;
    RE::VMHandle playerHandle = 0;
    bool handleNonEmpty = false;
    bool handleIsActor = false;
    bool handleAvailable = false;
    RE::TESForm* handleRoundTrip = nullptr;

    RE::BSTSmartPointer<RE::BSScript::Object> actorObject;
    bool boundActorFound = false;
    RE::VMHandle boundActorHandle = 0;
    bool boundActorConstructed = false;
    bool boundActorInitialized = false;
    bool boundActorValid = false;

    if (handlePolicy) {
        emptyHandle = handlePolicy->EmptyHandle();

        // GetHandleForObject is a const handle-policy query. V73 does not bind
        // the returned handle or create a script object.
        if (player) {
            playerHandle =
                handlePolicy->GetHandleForObject(
                    RE::PlayerCharacter::FORMTYPE, player);
            handleNonEmpty = playerHandle != emptyHandle;
            if (handleNonEmpty) {
                handleIsActor =
                    handlePolicy->HandleIsType(
                        RE::PlayerCharacter::FORMTYPE, playerHandle);
                handleAvailable =
                    handlePolicy->IsHandleObjectAvailable(playerHandle);
                handleRoundTrip =
                    handlePolicy->GetObjectForHandle(
                        RE::PlayerCharacter::FORMTYPE, playerHandle);
            }
        }
    }

    if (vm && handleNonEmpty) {
        boundActorFound =
            vm->FindBoundObject(playerHandle, "Actor", actorObject);
        if (boundActorFound && actorObject) {
            boundActorHandle = actorObject->GetHandle();
            boundActorConstructed = actorObject->IsConstructed();
            boundActorInitialized = actorObject->IsInitialized();
            boundActorValid = actorObject->IsValid();
        }
    }

    const bool singletonEqualsCache =
        player != nullptr && cacheHas &&
        static_cast<RE::TESForm*>(player) == cachePtr;
    const bool roundTripEqualsSingleton =
        player != nullptr && handleRoundTrip != nullptr &&
        handleRoundTrip == static_cast<RE::TESForm*>(player);

    logger::info(
        "V73_PLAYER14_VM_BIND_STATE boundary={} "
        "singleton=0x{:X} singletonFormID=0x{:08X} "
        "cacheHas={} cachePtr=0x{:X} singletonEqualsCache={} "
        "vm=0x{:X} handlePolicy=0x{:X} "
        "emptyHandle=0x{:X} playerHandle=0x{:X} handleNonEmpty={} "
        "handleIsActor={} handleAvailable={} handleRoundTrip=0x{:X} "
        "roundTripEqualsSingleton={} boundActorFound={} "
        "boundActorObject=0x{:X} boundActorHandle=0x{:X} "
        "boundHandleMatches={} objectConstructed={} objectInitialized={} "
        "objectValid={}",
        a_boundary ? a_boundary : "(null)",
        reinterpret_cast<std::uintptr_t>(player),
        player ? player->GetFormID() : 0,
        cacheHas,
        reinterpret_cast<std::uintptr_t>(cachePtr),
        singletonEqualsCache,
        reinterpret_cast<std::uintptr_t>(vm),
        reinterpret_cast<std::uintptr_t>(handlePolicy),
        static_cast<std::uint64_t>(emptyHandle),
        static_cast<std::uint64_t>(playerHandle),
        handleNonEmpty,
        handleIsActor,
        handleAvailable,
        reinterpret_cast<std::uintptr_t>(handleRoundTrip),
        roundTripEqualsSingleton,
        boundActorFound,
        reinterpret_cast<std::uintptr_t>(actorObject.get()),
        static_cast<std::uint64_t>(boundActorHandle),
        boundActorFound && boundActorHandle == playerHandle,
        boundActorConstructed,
        boundActorInitialized,
        boundActorValid);
    spdlog::default_logger()->flush();
}

// V79_V2_ENGINEFIXES_OBSERVER_MINIMAL
// Read-only Player14 boundary snapshot. This intentionally does not query the
// custom form cache and does not initiate any VM lifecycle mutation.
void V79LogPlayer14ObserverState(const char* a_boundary)
{
    constexpr RE::VMHandle kObservedPlayerHandle =
        static_cast<RE::VMHandle>(0xFFFF00000014ULL);

    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
    auto* handlePolicy = vm ? vm->GetObjectHandlePolicy() : nullptr;

    bool handleIsActor = false;
    bool handleAvailable = false;
    RE::TESForm* handleRoundTrip = nullptr;

    RE::BSTSmartPointer<RE::BSScript::Object> actorObject;
    bool boundActorFound = false;
    RE::VMHandle boundActorHandle = 0;
    bool objectConstructed = false;
    bool objectInitialized = false;
    bool objectValid = false;

    if (handlePolicy) {
        handleIsActor = handlePolicy->HandleIsType(
            RE::PlayerCharacter::FORMTYPE, kObservedPlayerHandle);
        handleAvailable =
            handlePolicy->IsHandleObjectAvailable(kObservedPlayerHandle);
        handleRoundTrip = static_cast<RE::TESForm*>(
            handlePolicy->GetObjectForHandle(
                RE::PlayerCharacter::FORMTYPE, kObservedPlayerHandle));
    }

    if (vm) {
        boundActorFound =
            vm->FindBoundObject(kObservedPlayerHandle, "Actor", actorObject);
        if (boundActorFound && actorObject) {
            boundActorHandle = actorObject->GetHandle();
            objectConstructed = actorObject->IsConstructed();
            objectInitialized = actorObject->IsInitialized();
            objectValid = actorObject->IsValid();
        }
    }

    logger::info(
        "V79_PLAYER14_OBSERVER_STATE boundary={} singleton=0x{:X} "
        "singletonFormID=0x{:08X} handle=0x{:X} handleIsActor={} "
        "handleAvailable={} handleRoundTrip=0x{:X} roundTripEqualsSingleton={} "
        "boundActorFound={} boundActorObject=0x{:X} boundActorHandle=0x{:X} "
        "boundHandleMatches={} objectConstructed={} objectInitialized={} objectValid={}",
        a_boundary ? a_boundary : "(null)",
        reinterpret_cast<std::uintptr_t>(player),
        player ? player->GetFormID() : 0,
        static_cast<std::uint64_t>(kObservedPlayerHandle),
        handleIsActor,
        handleAvailable,
        reinterpret_cast<std::uintptr_t>(handleRoundTrip),
        player != nullptr && handleRoundTrip == static_cast<RE::TESForm*>(player),
        boundActorFound,
        reinterpret_cast<std::uintptr_t>(actorObject.get()),
        static_cast<std::uint64_t>(boundActorHandle),
        boundActorFound && boundActorHandle == kObservedPlayerHandle,
        objectConstructed,
        objectInitialized,
        objectValid);
    spdlog::default_logger()->flush();
}

void V79ObserverOnlyMessageHandler(SKSE::MessagingInterface::Message* a_msg)
{
    switch (a_msg->type) {
    case SKSE::MessagingInterface::kDataLoaded:
        {
            // V130_LOADING_ONLY_NARROW_LOADER:
            // V80 intentionally leaves FormCaching/runtime map hooks disabled.
            // At the existing kDataLoaded recovery boundary, rebuild only the
            // compiled-file collections and invoke the existing direct loader.
            // Do not install form-map hooks and do not make the cache authoritative.
            auto* v130Tdh = RE::TESDataHandler::GetSingleton();
            if (v130Tdh) {
                logger::warn(
                    "V130_LOADING_ONLY_NARROW_LOADER begin files={} compiled={} small={}",
                    v130Tdh->files.size(),
                    v130Tdh->compiledFileCollection.files.size(),
                    v130Tdh->compiledFileCollection.smallFiles.size());
                // V133_DELAYED_MAGIC_STATIC_DATALOADED:
                // V132 proved that applying the historical Wine/MSVC magic-static
                // workaround during SKSEPlugin_Load exits before kDataLoaded.
                // Apply the identical narrow prerequisite only here, immediately
                // before the direct loader path that hangs in AE 13753 pass 2.
                logger::warn("V133_DELAYED_MAGIC_STATIC_DATALOADED applying prerequisite before narrow loader");
                Patches::FormCaching::InstallMagicStaticLoadingPrerequisite();
                Patches::FormCaching::detail::ManuallyCompileFiles();
                Patches::FormCaching::detail::ForceLoadAllForms();
                logger::warn("V146_CONTROL_RECOMPILE_AFTER_FORCELOAD begin");
                Patches::FormCaching::detail::ManuallyCompileFiles();
                logger::warn(
                    "V146_CONTROL_RECOMPILE_AFTER_FORCELOAD end compiled={} small={}",
                    v130Tdh->compiledFileCollection.files.size(),
                    v130Tdh->compiledFileCollection.smallFiles.size());
                logger::warn(
                    "V130_LOADING_ONLY_NARROW_LOADER end compiled={} small={}",
                    v130Tdh->compiledFileCollection.files.size(),
                    v130Tdh->compiledFileCollection.smallFiles.size());
                spdlog::default_logger()->flush();
            } else {
                logger::error("V130_LOADING_ONLY_NARROW_LOADER TDH=null; loader not invoked");
                spdlog::default_logger()->flush();
            }
        }
        V74Player14VMLifecycleObserver::Install();
        V117SkseNewGameBoundaryObserver::Install();
        V126NewGameReturnObserver::Install();
        V95InstallMenuObserver();
        V97InstallPlayerMovementControllerNullGuard();
        V79LogPlayer14ObserverState("kDataLoaded");
        break;

    case SKSE::MessagingInterface::kNewGame:
        V79LogPlayer14ObserverState("kNewGame-enter");
        V79LogPlayer14ObserverState("kNewGame-exit");
        if (auto* taskInterface = SKSE::GetTaskInterface()) {
            taskInterface->AddTask([]() {
                V79LogPlayer14ObserverState("kNewGame-task");
            });
            logger::info("V79_V2_ENGINEFIXES_OBSERVER_MINIMAL queued read-only post-kNewGame task snapshot");
            spdlog::default_logger()->flush();
        }
        break;

    default:
        break;
    }
}

void MessageHandler(SKSE::MessagingInterface::Message* a_msg)
{
    switch (a_msg->type) {
    case SKSE::MessagingInterface::kDataLoaded:
        {
            V74Player14VMLifecycleObserver::Install();
            V117SkseNewGameBoundaryObserver::Install();
            V126NewGameReturnObserver::Install();
            V95InstallMenuObserver();

            // v1.22.0: Stop loading monitor and log final pipeline state
            Patches::EditorIdCache::LoadingMonitor::Stop();
            Patches::EditorIdCache::LoadingMonitor::LogFinalState();

            // Log memory allocator stats before other kDataLoaded work
            if (Settings::Memory::bReplaceAllocator.GetValue())
                Patches::WineMemoryManager::LogStats();

            // v1.22.22: Force form loading if the engine skipped it.
            // Under Wine with 600+ plugins, CompileFiles is skipped, which
            // causes the entire form loading pipeline to be skipped too.
            // ManuallyCompileFiles (CloseTES hook) populates compiledFileCollection,
            // but the engine's code path already branched past form loading.
            // We detect this by checking AddFormToDataHandler count: if zero,
            // we invoke the engine's form loading functions directly.
            {
                auto addFormCount = Patches::FormCaching::detail::g_addFormCalls.load(std::memory_order_relaxed);
                if (addFormCount == 0) {
                    logger::warn(">>> kDataLoaded: ZERO AddFormToDataHandler calls — form loading was SKIPPED <<<");
                    logger::warn(">>> Invoking ForceLoadAllForms to load forms from compiled files <<<");
                    if (Settings::Patches::bFormCaching.GetValue()) {
                        Patches::FormCaching::detail::ForceLoadAllForms();
                    }
                } else {
                    logger::info("kDataLoaded: {} AddFormToDataHandler calls — forms loaded normally", addFormCount);
                }
            }

            // v1.22.86: Make form cache authoritative — from this point, cache
            // misses return nullptr instead of falling through to the native
            // BSTHashMap::find (which has corrupted bucket chains under Wine).
            if (Settings::Patches::bFormCaching.GetValue()) {
                Patches::FormCaching::detail::g_cacheAuthoritative.store(true, std::memory_order_release);
                logger::info("v1.22.86: Form cache is now AUTHORITATIVE — no native map fallback");

                // V72_PLAYER14_CACHE_PATH_PROBE: custom-cache snapshot only.
                // No native lookup and no cache mutation.
                {
                    RE::TESForm* player14CachePtr = nullptr;
                    const bool player14CacheHas =
                        Patches::FormCaching::detail::V6U_CacheLookup(
                            Patches::FormCaching::detail::kV72PlayerFormId,
                            player14CachePtr);
                    logger::info(
                        "V72_PLAYER14_CACHE_BOUNDARY boundary=kDataLoaded "
                        "formID=0x00000014 cacheHas={} cachePtr=0x{:X} "
                        "cacheAuthoritative={}",
                        player14CacheHas,
                        reinterpret_cast<std::uintptr_t>(player14CachePtr),
                        Patches::FormCaching::detail::g_cacheAuthoritative.load(
                            std::memory_order_acquire));
                }
                V73LogPlayer14VMBindingState("kDataLoaded");

                // v1.22.96: Diagnostic — verify sentinel state at kDataLoaded
                logger::info("v1.22.96: sentinel={} grows={} zeroPage=0x{:X} zp+0x10=0x{:X}",
                    Patches::FormCaching::detail::g_bstSentinel.load(std::memory_order_acquire) ?
                        fmt::format("0x{:X}", reinterpret_cast<std::uintptr_t>(Patches::FormCaching::detail::g_bstSentinel.load(std::memory_order_relaxed))) : "null",
                    Patches::FormCaching::detail::g_growCallCount.load(std::memory_order_relaxed),
                    Patches::FormCaching::detail::g_zeroPage ?
                        reinterpret_cast<std::uintptr_t>(Patches::FormCaching::detail::g_zeroPage) : 0,
                    Patches::FormCaching::detail::g_zeroPage ?
                        *reinterpret_cast<std::uint64_t*>(
                            reinterpret_cast<std::uint8_t*>(Patches::FormCaching::detail::g_zeroPage) + 0x10) : 0);
            }

            // Editor ID cache: populate NOW at kDataLoaded, BEFORE other plugins.
            // Our handler fires first (alphabetical: 0_ < C < p), so we MUST
            // populate before CoreImpactFramework (C) tries LookupByEditorID.
            // po3_Tweaks installed its "Load EditorIDs" hook at kPostLoad (before
            // ESM loading), so forms should have editor IDs by now.
            // We enumerate via TESDataHandler (BSTArray, no hashing — Wine-safe).
            if (Settings::Patches::bEditorIdCache.GetValue())
                Patches::EditorIdCache::OnDataLoaded();

            if (Settings::General::bCleanSKSECoSaves.GetValue())
                Util::CoSaves::Clean();
            if (Settings::Patches::bSaveAddedSoundCategories.GetValue())
                Patches::SaveAddedSoundCategories::LoadVolumes();
            // need ini settings
            if (Settings::Fixes::bSaveScreenshots.GetValue())
                Fixes::SaveScreenshots::Install();
            // need to make sure enb dll has loaded
            if (Settings::Fixes::bTreeReflections.GetValue())
                Fixes::TreeReflections::Install();
            // need to detect community shaders
            if (Settings::Fixes::bBSLightingShaderParallaxBug.GetValue())
                Fixes::BSLightingShaderParallaxBug::Install();
            if (Settings::Warnings::bRefHandleLimit.GetValue()) {
                Warnings::WarnActiveRefrHandleCount(Settings::Warnings::uRefrMainMenuLimit.GetValue());
            }

            auto timeElapsed = std::chrono::high_resolution_clock::now() - start;
            logger::info("time to main menu {}"sv, std::chrono::duration_cast<std::chrono::milliseconds>(timeElapsed).count());

            break;
        }
    case SKSE::MessagingInterface::kInputLoaded:
        {
            // kInputLoaded fires BEFORE kDataLoaded (confirmed by timestamps).
            // Cannot use it to defer work past kDataLoaded handlers.
            break;
        }
    case SKSE::MessagingInterface::kPostLoadGame:
        {
            logger::info(">>> kPostLoadGame fired <<<");
            // Fallback: retry editor ID cache if kDataLoaded found nothing.
            if (Settings::Patches::bEditorIdCache.GetValue())
                Patches::EditorIdCache::OnDataLoaded();

            if (Settings::Warnings::bRefHandleLimit.GetValue()) {
                Warnings::WarnActiveRefrHandleCount(Settings::Warnings::uRefrLoadedGameLimit.GetValue());
            }
            break;
        }
    case SKSE::MessagingInterface::kNewGame:
        {
            // V72_PLAYER14_CACHE_PATH_PROBE: custom-cache snapshot only.
            // No native lookup and no cache mutation.
            {
                RE::TESForm* player14CachePtr = nullptr;
                const bool player14CacheHas =
                    Patches::FormCaching::detail::V6U_CacheLookup(
                        Patches::FormCaching::detail::kV72PlayerFormId,
                        player14CachePtr);
                logger::info(
                    "V72_PLAYER14_CACHE_BOUNDARY boundary=kNewGame "
                    "formID=0x00000014 cacheHas={} cachePtr=0x{:X} "
                    "cacheAuthoritative={}",
                    player14CacheHas,
                    reinterpret_cast<std::uintptr_t>(player14CachePtr),
                    Patches::FormCaching::detail::g_cacheAuthoritative.load(
                        std::memory_order_acquire));
                spdlog::default_logger()->flush();
            }
            V73LogPlayer14VMBindingState("kNewGame-enter");

            // v1.22.86: Do NOT clear form cache on New Game.
            // Manual New Game does NOT call ClearData — ESM forms persist in memory
            // at the same addresses. Clearing the cache forced 900+ lookups to fall
            // through to the native BSTHashMap (corrupted under Wine) → freeze.
            // New forms from New Game come through SetAt hooks → cache updated.

            logger::info(">>> kNewGame fired — zp={} ws={} ca={} fi={} setAt={} cacheUpd={} contention={} grows={} formMapInner={} <<<",
                Patches::FormCaching::detail::g_zeroPageUseCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_zeroPageWriteSkips.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_catchAllCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_formIdSkipCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_setAtCallCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_setAtCacheUpdates.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_setAtContentionCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_growCallCount.load(std::memory_order_relaxed),
                Patches::FormCaching::detail::g_formMapInner.load(std::memory_order_relaxed));

            // Also write to crash log for guaranteed capture
            {
                FILE* f = nullptr;
                fopen_s(&f, Patches::FormCaching::detail::g_crashLogPath, "a");
                if (f) {
                    fprintf(f, "\n=== kNewGame (v1.22.98) === zp=%llu ws=%llu cf=%llu er=%llu ca=%llu "
                        "setAt=%llu cacheUpd=%llu contention=%llu grows=%llu "
                        "cacheAuth=%d sentinel=%p formMapInner=%p\n",
                        (unsigned long long)Patches::FormCaching::detail::g_zeroPageUseCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_zeroPageWriteSkips.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_caveFaultCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_execRecoverCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_catchAllCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_setAtCallCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_setAtCacheUpdates.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_setAtContentionCount.load(std::memory_order_relaxed),
                        (unsigned long long)Patches::FormCaching::detail::g_growCallCount.load(std::memory_order_relaxed),
                        Patches::FormCaching::detail::g_cacheAuthoritative.load(std::memory_order_relaxed) ? 1 : 0,
                        Patches::FormCaching::detail::g_bstSentinel.load(std::memory_order_relaxed),
                        Patches::FormCaching::detail::g_formMapInner.load(std::memory_order_relaxed));
                    fflush(f);
                    fclose(f);
                }
            }

            // v1.22.78: Install INT3 probes immediately at kNewGame.
            // The freeze happens within seconds of New Game — waiting for
            // watchdog freeze detection (30s) is too slow. By installing
            // probes now, the breakpoints are in place BEFORE the tight
            // loop starts, catching it on the very first iteration.
            // V71_KNEWGAME_INT3_GUARD
            // Never plant diagnostic INT3 probes unless the VEH that consumes
            // those breakpoints is already installed and marked active.
            // V70 runtime evidence proved that +0x1AF612 can otherwise escape
            // as an unhandled EXCEPTION_BREAKPOINT under CrossOver/Wine.
            const bool v71ProbeVehReady =
                Patches::FormCaching::detail::g_crashLoggerActive.load(std::memory_order_acquire) &&
                Patches::FormCaching::detail::g_vehCrashLogger != nullptr;

            if (v71ProbeVehReady &&
                !Patches::FormCaching::detail::g_probesInstalled.load(std::memory_order_acquire)) {
                auto imgBase = REL::Module::get().base();
                int installed = 0;
                for (int i = 0; i < Patches::FormCaching::detail::g_numProbes; ++i) {
                    auto* site = reinterpret_cast<std::uint8_t*>(
                        imgBase + Patches::FormCaching::detail::g_probes[i].offset);
                    DWORD oldProt;
                    if (VirtualProtect(site, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                        Patches::FormCaching::detail::g_probes[i].origByte = *site;
                        Patches::FormCaching::detail::g_probes[i].active.store(true, std::memory_order_release);
                        *site = 0xCC;  // INT3 — VEH already recognizes this probe
                        FlushInstructionCache(GetCurrentProcess(), site, 1);
                        installed++;
                    }
                }
                Patches::FormCaching::detail::g_probesInstalled.store(true, std::memory_order_release);
                logger::info("kNewGame: installed {}/{} INT3 probes for freeze detection",
                    installed, Patches::FormCaching::detail::g_numProbes);
                {
                    FILE* f2 = nullptr;
                    fopen_s(&f2, Patches::FormCaching::detail::g_crashLogPath, "a");
                    if (f2) {
                        fprintf(f2, "PROBES: installed %d/%d INT3 probes at kNewGame\n",
                            installed, Patches::FormCaching::detail::g_numProbes);
                        fflush(f2);
                        fclose(f2);
                    }
                }
            } else if (!Patches::FormCaching::detail::g_probesInstalled.load(std::memory_order_acquire)) {
                logger::warn(
                    "V71_KNEWGAME_INT3_GUARD: freeze probes SKIPPED because "
                    "CrashLoggerVEH is not ready (active={} handle={})",
                    Patches::FormCaching::detail::g_crashLoggerActive.load(std::memory_order_acquire),
                    Patches::FormCaching::detail::g_vehCrashLogger != nullptr);
            }

            // Fallback: retry editor ID cache if kDataLoaded found nothing.
            if (Settings::Patches::bEditorIdCache.GetValue())
                Patches::EditorIdCache::OnDataLoaded();

            if (Settings::Warnings::bRefHandleLimit.GetValue()) {
                Warnings::WarnActiveRefrHandleCount(Settings::Warnings::uRefrLoadedGameLimit.GetValue());
            }

            V73LogPlayer14VMBindingState("kNewGame-exit");
            if (auto* taskInterface = SKSE::GetTaskInterface()) {
                taskInterface->AddTask([]() {
                    V73LogPlayer14VMBindingState("kNewGame-task");
                });
                logger::info(
                    "V73_PLAYER14_VM_BIND_STATE queued one read-only "
                    "post-kNewGame SKSE task snapshot");
                spdlog::default_logger()->flush();
            } else {
                logger::warn(
                    "V73_PLAYER14_VM_BIND_STATE SKSE task interface unavailable; "
                    "post-kNewGame task snapshot not queued");
            }
            break;
        }
    default:
        break;
    }
}

void OpenLog()
{
    auto path = SKSE::log::log_directory();

    if (!path)
        return;

    *path /= "SSEEngineFixesForWine.log";

    std::vector<spdlog::sink_ptr> sinks{
        std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true),
        std::make_shared<spdlog::sinks::msvc_sink_mt>()
    };

    auto logger = std::make_shared<spdlog::logger>("global", sinks.begin(), sinks.end());

#ifndef NDEBUG
    logger->set_level(spdlog::level::debug);
    logger->flush_on(spdlog::level::debug);
#else
    logger->set_level(spdlog::level::info);
    logger->flush_on(spdlog::level::info);
#endif

    spdlog::set_default_logger(std::move(logger));
    spdlog::set_pattern("[%Y-%m-%d %T.%e][%-16s:%-4#][%L]: %v");
}

#ifdef SKYRIM_AE
extern "C" __declspec(dllexport) constinit auto SKSEPlugin_Version = []() {
    SKSE::PluginVersionData v;
    v.PluginVersion({ Version::MAJOR, Version::MINOR, Version::PATCH, 0 });
    v.PluginName(Version::PROJECT);
    v.AuthorName("Corkscrew");
    v.UsesAddressLibrary();
    v.UsesUpdatedStructs();
    v.CompatibleVersions({ SKSE::RUNTIME_SSE_1_6_1170 });

    return v;
}();
#else
extern "C" __declspec(dllexport) bool SKSEAPI SKSEPlugin_Query(const SKSE::QueryInterface*, SKSE::PluginInfo* a_info)
{
    a_info->infoVersion = SKSE::PluginInfo::kVersion;
    a_info->name = Version::PROJECT.data();
    a_info->version = Version::MAJOR * 10000 + Version::MINOR * 100 + Version::PATCH;

    return true;
}
#endif

extern "C" __declspec(dllexport) bool SKSEAPI SKSEPlugin_Load(const SKSE::LoadInterface* a_skse)
{
    start = std::chrono::high_resolution_clock::now();

    SKSE::Init(a_skse);
    OpenLog();

    logger::info("SSE Engine Fixes for Wine v{}.{}.{}"sv,
        Version::MAJOR, Version::MINOR, Version::PATCH);
    logger::info("Wine/Proton/CrossOver-compatible fork of SSE Engine Fixes by aers"sv);
    logger::info("Original: https://github.com/aers/EngineFixesSkyrim64"sv);

    const auto ver = REL::Module::get().version();
    if (ver < VAR_NUM(SKSE::RUNTIME_SSE_1_5_97, SKSE::RUNTIME_SSE_1_6_1170)) {
        logger::error("Unsupported runtime version {}"sv, ver);
        return false;
    }

    // V80_WINE_NULL_ACTOR_BASE_ONLY
    // Restore only the hook-trampoline infrastructure required by the single
    // causal candidate below. No other EngineFixes patch/fix group is restored.
    auto& trampoline = SKSE::GetTrampoline();
    trampoline.create(1 << 13);

    Settings::Load();

    if (Settings::General::bVerboseLogging.GetValue()) {
        spdlog::set_level(spdlog::level::trace);
        spdlog::flush_on(spdlog::level::trace);
        logger::trace("enabled verbose logging"sv);
    }

    // V80_WINE_NULL_ACTOR_BASE_ONLY
    // Keep the V79 observer-minimal boundary and restore exactly one semantic
    // EngineFixes candidate: WineNullActorBaseCrash. V78 proved this fix was
    // active and that its parentCell guard skipped REL 36630 immediately before
    // Player14 original availability was observed false at kDataLoaded.
    //
    // Deliberately still omit:
    //   - WineMemoryManager replacement
    //   - Patches::Install()
    //   - bulk Fixes::Install()
    //   - EditorIdCache verification/loading monitor
    // Retain the orthogonal Address Library warning-dialog suppressor.
    Patches::SuppressAddressLibraryDialog::Install();

    const bool wineNullActorBaseCrashEnabled =
        Settings::Fixes::bWineNullActorBaseCrash.GetValue();
    if (wineNullActorBaseCrashEnabled)
        Fixes::WineNullActorBaseCrash::Install();

    logger::warn(
        "V80_WINE_NULL_ACTOR_BASE_ONLY active=true "
        "addressLibraryDialogSuppressor=true trampoline=true "
        "wineNullActorBaseCrashSetting={} wineMemoryManager=false "
        "patches=false fixesBulk=false editorId=false originalHandlePolicy=true",
        wineNullActorBaseCrashEnabled);

    // V77_PLAYER14_FORM_LIFECYCLE_OBSERVER:
    // Install before ESM loading. Read-only PlayerCharacter vtable wrappers for
    // Load(slot06), Revert(slot12), InitItemImpl(slot13). No flag/VM/cache writes.
    V77Player14FormLifecycleObserver::Install();

    // V98_PLAYER_MOVEMENT_CONTROLLER_CREATE_OBSERVER:
    // AE-only, behavior-neutral PlayerCharacter vtable observer for
    // CreateMovementController(slot 0x109). Logs Actor+0x150 before/after
    // the unmodified original call; never creates or writes a controller.
    V98PlayerMovementControllerCreateObserver::Install();

    // V79 observer-minimal: do not start EditorIdCache verification/loading monitor.

    const auto messaging = SKSE::GetMessagingInterface();
    if (!messaging->RegisterListener("SKSE", V79ObserverOnlyMessageHandler)) {
        logger::error("Failed to register messaging interface listener"sv);
        return false;
    }

    logger::info("SSE Engine Fixes for Wine loaded successfully"sv);

    return true;
}
