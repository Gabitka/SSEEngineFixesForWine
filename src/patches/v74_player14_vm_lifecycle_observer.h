#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <intrin.h>

namespace V74Player14VMLifecycleObserver
{
    namespace detail
    {
        constexpr RE::VMHandle kObservedPlayerHandle =
            static_cast<RE::VMHandle>(0xFFFF00000014ULL);

        constexpr std::size_t kIVirtualMachineVfuncCount = 0x36;  // 00..35
        constexpr std::size_t kBindInterfaceVfuncCount = 0x0B;   // 00..0A
        constexpr std::size_t kHandlePolicyVfuncCount = 0x0C;    // 00..0B

        inline std::array<std::uintptr_t, kIVirtualMachineVfuncCount + 1> g_vmShadow{};
        inline std::array<std::uintptr_t, kBindInterfaceVfuncCount + 1> g_bindShadow{};
        inline std::array<std::uintptr_t, kHandlePolicyVfuncCount + 1> g_handleShadow{};

        inline std::uintptr_t** g_vmVptrSlot = nullptr;
        inline std::uintptr_t** g_bindVptrSlot = nullptr;
        inline std::uintptr_t** g_handleVptrSlot = nullptr;
        inline std::uintptr_t* g_vmOriginalVtable = nullptr;
        inline std::uintptr_t* g_bindOriginalVtable = nullptr;
        inline std::uintptr_t* g_handleOriginalVtable = nullptr;

        inline std::atomic<std::uint64_t> g_sequence{ 0 };
        inline std::atomic<std::uint64_t> g_policySequence{ 0 };
        inline std::atomic<std::uint64_t> g_v114RelaySequence{ 0 };
        inline bool g_installed = false;

#ifdef SKYRIM_AE
        // V114_PLAYER_RELAYEVENT
        // Behavior-neutral exact-Player RelayEvent observer.
        using V114RelayEvent_t = void (*)(
            RE::SkyrimVM*,
            RE::VMHandle,
            RE::BSFixedString*,
            RE::BSScript::IFunctionArguments*,
            RE::SkyrimVM::ISendEventFilter*);

        inline REL::Relocation<V114RelayEvent_t> g_v114RelayEventOriginal{
            REL::ID(54033)
        };

        constexpr std::array<std::uintptr_t, 49> kV114RelayEventCallsiteRvas{
            0x9C382F,
            0x9C3B0E,
            0x9C3C99,
            0x9C3CE2,
            0x9C3E75,
            0x9C40F3,
            0x9C433E,
            0x9C440E,
            0x9C44C3,
            0x9C4707,
            0x9C47A2,
            0x9C497B,
            0x9C4ACD,
            0x9C4C7E,
            0x9C4DDB,
            0x9C4E6A,
            0x9C5170,
            0x9C520B,
            0x9C53EC,
            0x9C558E,
            0x9C5740,
            0x9C5890,
            0x9C59EE,
            0x9C5B4E,
            0x9C5CC6,
            0x9C5E61,
            0x9C5EBA,
            0x9C6083,
            0x9C60D8,
            0x9C612A,
            0x9C633F,
            0x9C66CA,
            0x9C6F10,
            0x9C7873,
            0x9C7DFE,
            0x9C847F,
            0x9C84FC,
            0x9C8588,
            0x9C87A2,
            0x9C8942,
            0x9C8AE2,
            0x9C8FC0,
            0x9C9332,
            0x9C94A2,
            0x9C98B6,
            0x9C9A1F,
            0x9C9BC3,
            0x9C9D23,
            0x9D313E
        };
#endif

        using MoveBoundObjects_t = void (*)(RE::BSScript::IVirtualMachine*, RE::VMHandle, RE::VMHandle);
        using ResetAllBoundObjects_t = void (*)(RE::BSScript::IVirtualMachine*, RE::VMHandle);
        using BindObject_t = void (*)(RE::BSScript::IVMObjectBindInterface*, RE::BSTSmartPointer<RE::BSScript::Object>&, RE::VMHandle, bool);
        using HandleLoadedBinding_t = void (*)(RE::BSScript::IVMObjectBindInterface*, RE::BSTSmartPointer<RE::BSScript::Object>&, RE::VMHandle, bool);
        using RemoveAllBoundObjects_t = void (*)(RE::BSScript::IVMObjectBindInterface*, RE::VMHandle);
        using RemoveAllDiskLoadedBoundObjects_t = void (*)(RE::BSScript::IVMObjectBindInterface*, RE::VMHandle);
        using HandleCObjectDeletion_t = void (*)(RE::BSScript::IVMObjectBindInterface*, RE::VMHandle);
        using UnbindObject_t = void (*)(RE::BSScript::IVMObjectBindInterface*, const RE::BSTSmartPointer<RE::BSScript::Object>&);
        using HandleIsType_t = bool (*)(const RE::BSScript::IObjectHandlePolicy*, RE::VMTypeID, RE::VMHandle);
        using IsHandleObjectAvailable_t = bool (*)(const RE::BSScript::IObjectHandlePolicy*, RE::VMHandle);
        using GetObjectForHandle_t = void* (*)(const RE::BSScript::IObjectHandlePolicy*, RE::VMTypeID, RE::VMHandle);
        using PersistHandle_t = void (*)(RE::BSScript::IObjectHandlePolicy*, RE::VMHandle);
        using ReleaseHandle_t = void (*)(RE::BSScript::IObjectHandlePolicy*, RE::VMHandle);

        inline MoveBoundObjects_t g_moveBoundObjects = nullptr;
        inline ResetAllBoundObjects_t g_resetAllBoundObjects = nullptr;
        inline BindObject_t g_bindObject = nullptr;
        inline HandleLoadedBinding_t g_handleLoadedBinding = nullptr;
        inline RemoveAllBoundObjects_t g_removeAllBoundObjects = nullptr;
        inline RemoveAllDiskLoadedBoundObjects_t g_removeAllDiskLoadedBoundObjects = nullptr;
        inline HandleCObjectDeletion_t g_handleCObjectDeletion = nullptr;
        inline UnbindObject_t g_unbindObject = nullptr;
        inline HandleIsType_t g_handleIsType = nullptr;
        inline IsHandleObjectAvailable_t g_isHandleObjectAvailable = nullptr;
        inline GetObjectForHandle_t g_getObjectForHandle = nullptr;
        inline PersistHandle_t g_persistHandle = nullptr;
        inline ReleaseHandle_t g_releaseHandle = nullptr;

        inline bool IsObservedHandle(RE::VMHandle a_handle)
        {
            return static_cast<std::uint64_t>(a_handle) ==
                   static_cast<std::uint64_t>(kObservedPlayerHandle);
        }

        inline std::uint64_t NextSequence()
        {
            return g_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        inline std::uint64_t NextPolicySequence()
        {
            return g_policySequence.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        template <std::size_t N>
        inline bool PrepareShadow(
            void* a_object,
            std::array<std::uintptr_t, N + 1>& a_shadow,
            std::uintptr_t**& a_vptrSlot,
            std::uintptr_t*& a_originalVtable)
        {
            if (!a_object) {
                return false;
            }
            a_vptrSlot = reinterpret_cast<std::uintptr_t**>(a_object);
            a_originalVtable = *a_vptrSlot;
            if (!a_originalVtable) {
                return false;
            }

            // MSVC stores the complete-object-locator at addressPoint[-1].
            // Preserve it so RTTI/dynamic_cast users of this live instance retain
            // the original metadata. Only this instance's vptr is redirected.
            a_shadow[0] = a_originalVtable[-1];
            for (std::size_t i = 0; i < N; ++i) {
                a_shadow[i + 1] = a_originalVtable[i];
            }
            return true;
        }

        template <class T>
        inline T Entry(std::uintptr_t* a_vtable, std::size_t a_index)
        {
            return reinterpret_cast<T>(a_vtable[a_index]);
        }

        inline void LogLifecycleEvent(
            const char* a_event,
            const char* a_phase,
            std::uint64_t a_sequence,
            std::uintptr_t a_caller,
            RE::VMHandle a_argHandle1 = 0,
            RE::VMHandle a_argHandle2 = 0,
            const RE::BSScript::Object* a_argObject = nullptr)
        {
            // IMPORTANT V74 V2 constraint: this logger intentionally performs NO
            // VM/bind-map/handle-policy query. It only records wrapper arguments,
            // direct public Object state, and the call site. This avoids re-entering
            // VM locks while an intercepted lifecycle operation may already hold them.
            const RE::VMHandle objectHandle = a_argObject ? a_argObject->handle : RE::VMHandle{ 0 };
            const bool objectConstructed = a_argObject ? a_argObject->IsConstructed() : false;
            const bool objectInitialized = a_argObject ? a_argObject->IsInitialized() : false;
            const bool objectValid = a_argObject ? a_argObject->IsValid() : false;
            const auto base = REL::Module::get().base();
            const auto callerRva = a_caller >= base ? a_caller - base : 0;

            logger::info(
                "V74_PLAYER14_VM_LIFECYCLE seq={} event={} phase={} "
                "caller=0x{:X} callerMinusSkyrimBase=0x{:X} "
                "argHandle1=0x{:X} argHandle2=0x{:X} observedArg1={} observedArg2={} "
                "argObject=0x{:X} objectHandle=0x{:X} observedObjectHandle={} "
                "objectConstructed={} objectInitialized={} objectValid={}",
                a_sequence,
                a_event ? a_event : "(null)",
                a_phase ? a_phase : "(null)",
                a_caller,
                callerRva,
                static_cast<std::uint64_t>(a_argHandle1),
                static_cast<std::uint64_t>(a_argHandle2),
                IsObservedHandle(a_argHandle1),
                IsObservedHandle(a_argHandle2),
                reinterpret_cast<std::uintptr_t>(a_argObject),
                static_cast<std::uint64_t>(objectHandle),
                IsObservedHandle(objectHandle),
                objectConstructed,
                objectInitialized,
                objectValid);
            spdlog::default_logger()->flush();
        }

        inline void MoveBoundObjects(
            RE::BSScript::IVirtualMachine* a_self,
            RE::VMHandle a_from,
            RE::VMHandle a_to)
        {
            const bool hit = IsObservedHandle(a_from) || IsObservedHandle(a_to);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("MoveBoundObjects", "enter", seq, caller, a_from, a_to);
            g_moveBoundObjects(a_self, a_from, a_to);
            if (hit) LogLifecycleEvent("MoveBoundObjects", "exit", seq, caller, a_from, a_to);
        }

        inline void ResetAllBoundObjects(
            RE::BSScript::IVirtualMachine* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("ResetAllBoundObjects", "enter", seq, caller, a_handle);
            g_resetAllBoundObjects(a_self, a_handle);
            if (hit) LogLifecycleEvent("ResetAllBoundObjects", "exit", seq, caller, a_handle);
        }

        inline void BindObject(
            RE::BSScript::IVMObjectBindInterface* a_self,
            RE::BSTSmartPointer<RE::BSScript::Object>& a_object,
            RE::VMHandle a_handle,
            bool a_conditional)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("BindObject", a_conditional ? "enter-conditional" : "enter", seq, caller, a_handle, 0, a_object.get());
            g_bindObject(a_self, a_object, a_handle, a_conditional);
            if (hit) LogLifecycleEvent("BindObject", a_conditional ? "exit-conditional" : "exit", seq, caller, a_handle, 0, a_object.get());
        }

        inline void HandleLoadedBinding(
            RE::BSScript::IVMObjectBindInterface* a_self,
            RE::BSTSmartPointer<RE::BSScript::Object>& a_object,
            RE::VMHandle a_handle,
            bool a_conditional)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("HandleLoadedBinding", a_conditional ? "enter-conditional" : "enter", seq, caller, a_handle, 0, a_object.get());
            g_handleLoadedBinding(a_self, a_object, a_handle, a_conditional);
            if (hit) LogLifecycleEvent("HandleLoadedBinding", a_conditional ? "exit-conditional" : "exit", seq, caller, a_handle, 0, a_object.get());
        }

        inline void RemoveAllBoundObjects(
            RE::BSScript::IVMObjectBindInterface* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("RemoveAllBoundObjects", "enter", seq, caller, a_handle);
            g_removeAllBoundObjects(a_self, a_handle);
            if (hit) LogLifecycleEvent("RemoveAllBoundObjects", "exit", seq, caller, a_handle);
        }

        inline void RemoveAllDiskLoadedBoundObjects(
            RE::BSScript::IVMObjectBindInterface* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("RemoveAllDiskLoadedBoundObjects", "enter", seq, caller, a_handle);
            g_removeAllDiskLoadedBoundObjects(a_self, a_handle);
            if (hit) LogLifecycleEvent("RemoveAllDiskLoadedBoundObjects", "exit", seq, caller, a_handle);
        }

        inline void HandleCObjectDeletion(
            RE::BSScript::IVMObjectBindInterface* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("HandleCObjectDeletion", "enter", seq, caller, a_handle);
            g_handleCObjectDeletion(a_self, a_handle);
            if (hit) LogLifecycleEvent("HandleCObjectDeletion", "exit", seq, caller, a_handle);
        }

        inline void UnbindObject(
            RE::BSScript::IVMObjectBindInterface* a_self,
            const RE::BSTSmartPointer<RE::BSScript::Object>& a_object)
        {
            const auto objectHandle = a_object ? static_cast<RE::VMHandle>(a_object->handle) : RE::VMHandle{ 0 };
            const bool hit = IsObservedHandle(objectHandle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("UnbindObject", "enter", seq, caller, objectHandle, 0, a_object.get());
            g_unbindObject(a_self, a_object);
            if (hit) LogLifecycleEvent("UnbindObject", "exit", seq, caller, objectHandle, 0, a_object.get());
        }

        inline void LogHandlePolicyResult(
            const char* a_event,
            std::uint64_t a_sequence,
            std::uintptr_t a_caller,
            RE::VMTypeID a_typeID,
            RE::VMHandle a_handle,
            bool a_boolResult,
            const void* a_ptrResult)
        {
            const auto base = REL::Module::get().base();
            const auto callerRva = a_caller >= base ? a_caller - base : 0;
            logger::info(
                "V75_PLAYER14_HANDLEPOLICY seq={} event={} phase=exit "
                "caller=0x{:X} callerMinusSkyrimBase=0x{:X} "
                "typeID=0x{:X} handle=0x{:X} boolResult={} ptrResult=0x{:X}",
                a_sequence,
                a_event ? a_event : "(null)",
                a_caller,
                callerRva,
                static_cast<std::uint64_t>(a_typeID),
                static_cast<std::uint64_t>(a_handle),
                a_boolResult,
                reinterpret_cast<std::uintptr_t>(a_ptrResult));
            spdlog::default_logger()->flush();
        }

        inline bool HandleIsType(
            const RE::BSScript::IObjectHandlePolicy* a_self,
            RE::VMTypeID a_typeID,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextPolicySequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            const bool result = g_handleIsType(a_self, a_typeID, a_handle);
            if (hit) LogHandlePolicyResult("HandleIsType", seq, caller, a_typeID, a_handle, result, nullptr);
            return result;
        }

        inline bool IsHandleObjectAvailable(
            const RE::BSScript::IObjectHandlePolicy* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextPolicySequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            const bool originalResult = g_isHandleObjectAvailable(a_self, a_handle);
            if (hit) {
                LogHandlePolicyResult("IsHandleObjectAvailable", seq, caller, 0, a_handle, originalResult, nullptr);
                logger::info(
                    "V77_PLAYER14_AVAILABILITY_ORIGINAL_PRESERVED seq={} handle=0x{:X} result={}",
                    seq,
                    static_cast<std::uint64_t>(a_handle),
                    originalResult);
                spdlog::default_logger()->flush();
            }
            return originalResult;
        }

        inline void* GetObjectForHandle(
            const RE::BSScript::IObjectHandlePolicy* a_self,
            RE::VMTypeID a_typeID,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextPolicySequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            void* result = g_getObjectForHandle(a_self, a_typeID, a_handle);
            if (hit) LogHandlePolicyResult("GetObjectForHandle", seq, caller, a_typeID, a_handle, result != nullptr, result);
            return result;
        }

        inline void PersistHandle(
            RE::BSScript::IObjectHandlePolicy* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("PersistHandle", "enter", seq, caller, a_handle);
            g_persistHandle(a_self, a_handle);
            if (hit) LogLifecycleEvent("PersistHandle", "exit", seq, caller, a_handle);
        }

        inline void ReleaseHandle(
            RE::BSScript::IObjectHandlePolicy* a_self,
            RE::VMHandle a_handle)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq = hit ? NextSequence() : 0;
            const auto caller = hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            if (hit) LogLifecycleEvent("ReleaseHandle", "enter", seq, caller, a_handle);
            g_releaseHandle(a_self, a_handle);
            if (hit) LogLifecycleEvent("ReleaseHandle", "exit", seq, caller, a_handle);
        }

#ifdef SKYRIM_AE
        inline bool V114VerifyDirectCall(
            std::uintptr_t a_site,
            std::uintptr_t a_expectedTarget)
        {
            const auto* bytes =
                reinterpret_cast<const std::uint8_t*>(a_site);
            if (bytes[0] != 0xE8) {
                logger::error(
                    "V114_PLAYER_RELAYEVENT_INSTALL verify=false "
                    "site=0x{:X} opcode=0x{:02X} expected=E8",
                    a_site, bytes[0]);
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
                    "V114_PLAYER_RELAYEVENT_INSTALL verify=false "
                    "site=0x{:X} actualTarget=0x{:X} expectedTarget=0x{:X}",
                    a_site, actualTarget, a_expectedTarget);
                return false;
            }
            return true;
        }

        inline void V114RelayEvent(
            RE::SkyrimVM* a_self,
            RE::VMHandle a_handle,
            RE::BSFixedString* a_event,
            RE::BSScript::IFunctionArguments* a_args,
            RE::SkyrimVM::ISendEventFilter* a_optionalFilter)
        {
            const bool hit = IsObservedHandle(a_handle);
            const auto seq =
                hit ? g_v114RelaySequence.fetch_add(
                          1, std::memory_order_relaxed) + 1
                    : 0;

            const auto returnAddress =
                hit ? reinterpret_cast<std::uintptr_t>(_ReturnAddress()) : 0;
            const auto base = hit ? REL::Module::get().base() : 0;
            const auto returnRva =
                hit && returnAddress >= base ? returnAddress - base : 0;
            const auto callsiteRva =
                returnRva >= 5 ? returnRva - 5 : 0;

            const char* eventName =
                a_event && a_event->c_str() ? a_event->c_str() : "(null)";

            if (hit) {
                logger::warn(
                    "V114_PLAYER_RELAYEVENT seq={} phase=enter "
                    "handle=0x{:X} event={} eventPtr=0x{:X} "
                    "args=0x{:X} filter=0x{:X} "
                    "callsiteRva=0x{:X} returnRva=0x{:X}",
                    seq,
                    static_cast<std::uint64_t>(a_handle),
                    eventName,
                    reinterpret_cast<std::uintptr_t>(a_event),
                    reinterpret_cast<std::uintptr_t>(a_args),
                    reinterpret_cast<std::uintptr_t>(a_optionalFilter),
                    callsiteRva,
                    returnRva);
                spdlog::default_logger()->flush();
            }

            g_v114RelayEventOriginal(
                a_self, a_handle, a_event, a_args, a_optionalFilter);

            if (hit) {
                logger::warn(
                    "V114_PLAYER_RELAYEVENT seq={} phase=exit "
                    "handle=0x{:X} event={} callsiteRva=0x{:X}",
                    seq,
                    static_cast<std::uint64_t>(a_handle),
                    eventName,
                    callsiteRva);
                spdlog::default_logger()->flush();
            }
        }

        inline bool V114InstallRelayEventObserver()
        {
            const auto base = REL::Module::get().base();
            const auto target = g_v114RelayEventOriginal.address();

            for (const auto rva : kV114RelayEventCallsiteRvas) {
                if (!V114VerifyDirectCall(base + rva, target)) {
                    logger::error(
                        "V114_PLAYER_RELAYEVENT_INSTALL installed=false "
                        "reason=callsite_identity_mismatch rva=0x{:X}",
                        rva);
                    spdlog::default_logger()->flush();
                    return false;
                }
            }

            auto& trampoline = SKSE::GetTrampoline();
            for (const auto rva : kV114RelayEventCallsiteRvas) {
                trampoline.write_call<5>(
                    base + rva,
                    V114RelayEvent);
            }

            logger::warn(
                "V114_PLAYER_RELAYEVENT_INSTALL installed=true "
                "directCallsites={} targetID=54033 observedHandle=0x{:X}",
                kV114RelayEventCallsiteRvas.size(),
                static_cast<std::uint64_t>(kObservedPlayerHandle));
            spdlog::default_logger()->flush();
            return true;
        }
#endif
    }

    inline bool Install()
    {
        using namespace detail;

        if (g_installed) {
            logger::info("V74_PLAYER14_VM_LIFECYCLE_INSTALL alreadyInstalled=true variant=V2_NONREENTRANT");
            return true;
        }

        auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        if (!vm) {
            logger::error("V74_PLAYER14_VM_LIFECYCLE_INSTALL vm=null variant=V2_NONREENTRANT");
            return false;
        }

        auto* vmInterface = static_cast<RE::BSScript::IVirtualMachine*>(vm);
        auto* bindInterface = static_cast<RE::BSScript::IVMObjectBindInterface*>(vm);
        auto* handlePolicy = vm->GetObjectHandlePolicy();
        if (!vmInterface || !bindInterface || !handlePolicy) {
            logger::error(
                "V74_PLAYER14_VM_LIFECYCLE_INSTALL missingInterface=true variant=V2_NONREENTRANT "
                "vm=0x{:X} vmInterface=0x{:X} bindInterface=0x{:X} handlePolicy=0x{:X}",
                reinterpret_cast<std::uintptr_t>(vm),
                reinterpret_cast<std::uintptr_t>(vmInterface),
                reinterpret_cast<std::uintptr_t>(bindInterface),
                reinterpret_cast<std::uintptr_t>(handlePolicy));
            return false;
        }

        if (!PrepareShadow<kIVirtualMachineVfuncCount>(vmInterface, g_vmShadow, g_vmVptrSlot, g_vmOriginalVtable) ||
            !PrepareShadow<kBindInterfaceVfuncCount>(bindInterface, g_bindShadow, g_bindVptrSlot, g_bindOriginalVtable) ||
            !PrepareShadow<kHandlePolicyVfuncCount>(handlePolicy, g_handleShadow, g_handleVptrSlot, g_handleOriginalVtable)) {
            logger::error("V74_PLAYER14_VM_LIFECYCLE_INSTALL shadowPreparationFailed=true variant=V2_NONREENTRANT");
            return false;
        }

        g_moveBoundObjects = Entry<MoveBoundObjects_t>(g_vmOriginalVtable, 0x1D);
        g_resetAllBoundObjects = Entry<ResetAllBoundObjects_t>(g_vmOriginalVtable, 0x1E);
        g_bindObject = Entry<BindObject_t>(g_bindOriginalVtable, 0x03);
        g_handleLoadedBinding = Entry<HandleLoadedBinding_t>(g_bindOriginalVtable, 0x04);
        g_removeAllBoundObjects = Entry<RemoveAllBoundObjects_t>(g_bindOriginalVtable, 0x05);
        g_removeAllDiskLoadedBoundObjects = Entry<RemoveAllDiskLoadedBoundObjects_t>(g_bindOriginalVtable, 0x06);
        g_handleCObjectDeletion = Entry<HandleCObjectDeletion_t>(g_bindOriginalVtable, 0x07);
        g_unbindObject = Entry<UnbindObject_t>(g_bindOriginalVtable, 0x08);
        g_handleIsType = Entry<HandleIsType_t>(g_handleOriginalVtable, 0x01);
        g_isHandleObjectAvailable = Entry<IsHandleObjectAvailable_t>(g_handleOriginalVtable, 0x02);
        g_getObjectForHandle = Entry<GetObjectForHandle_t>(g_handleOriginalVtable, 0x08);
        g_persistHandle = Entry<PersistHandle_t>(g_handleOriginalVtable, 0x09);
        g_releaseHandle = Entry<ReleaseHandle_t>(g_handleOriginalVtable, 0x0A);

        if (!g_moveBoundObjects || !g_resetAllBoundObjects || !g_bindObject ||
            !g_handleLoadedBinding || !g_removeAllBoundObjects ||
            !g_removeAllDiskLoadedBoundObjects || !g_handleCObjectDeletion ||
            !g_unbindObject || !g_handleIsType || !g_isHandleObjectAvailable ||
            !g_getObjectForHandle || !g_persistHandle || !g_releaseHandle) {
            logger::error("V74_PLAYER14_VM_LIFECYCLE_INSTALL originalEntryNull=true variant=V2_NONREENTRANT");
            return false;
        }

        g_vmShadow[1 + 0x1D] = reinterpret_cast<std::uintptr_t>(&MoveBoundObjects);
        g_vmShadow[1 + 0x1E] = reinterpret_cast<std::uintptr_t>(&ResetAllBoundObjects);
        g_bindShadow[1 + 0x03] = reinterpret_cast<std::uintptr_t>(&BindObject);
        g_bindShadow[1 + 0x04] = reinterpret_cast<std::uintptr_t>(&HandleLoadedBinding);
        g_bindShadow[1 + 0x05] = reinterpret_cast<std::uintptr_t>(&RemoveAllBoundObjects);
        g_bindShadow[1 + 0x06] = reinterpret_cast<std::uintptr_t>(&RemoveAllDiskLoadedBoundObjects);
        g_bindShadow[1 + 0x07] = reinterpret_cast<std::uintptr_t>(&HandleCObjectDeletion);
        g_bindShadow[1 + 0x08] = reinterpret_cast<std::uintptr_t>(&UnbindObject);
        g_handleShadow[1 + 0x01] = reinterpret_cast<std::uintptr_t>(&HandleIsType);
        g_handleShadow[1 + 0x02] = reinterpret_cast<std::uintptr_t>(&IsHandleObjectAvailable);
        g_handleShadow[1 + 0x08] = reinterpret_cast<std::uintptr_t>(&GetObjectForHandle);
        g_handleShadow[1 + 0x09] = reinterpret_cast<std::uintptr_t>(&PersistHandle);
        g_handleShadow[1 + 0x0A] = reinterpret_cast<std::uintptr_t>(&ReleaseHandle);

        // Observer-only: no lifecycle operation is initiated here. We redirect
        // only the three live interface vptrs, preserve every original entry,
        // and every intercepted call is forwarded exactly once.
        *g_vmVptrSlot = g_vmShadow.data() + 1;
        *g_bindVptrSlot = g_bindShadow.data() + 1;
        *g_handleVptrSlot = g_handleShadow.data() + 1;

#ifdef SKYRIM_AE
        const bool v114RelayObserverInstalled =
            V114InstallRelayEventObserver();
        if (!v114RelayObserverInstalled) {
            logger::error(
                "V114_PLAYER_RELAYEVENT_INSTALL installed=false "
                "V74_base_observer_remains_installed=true");
            spdlog::default_logger()->flush();
        }
#endif

        g_installed = true;

        logger::info(
            "V75_PLAYER14_HANDLEPOLICY_INSTALL installed=true slots=01,02,08 "
            "mode=exact-handle-postforward-result-only observedHandle=0x{:X}",
            static_cast<std::uint64_t>(kObservedPlayerHandle));
        spdlog::default_logger()->flush();

        logger::info(
            "V74_PLAYER14_VM_LIFECYCLE_INSTALL installed=true variant=V2_NONREENTRANT "
            "vm=0x{:X} vmInterface=0x{:X} bindInterface=0x{:X} handlePolicy=0x{:X} "
            "vmOriginalVtable=0x{:X} bindOriginalVtable=0x{:X} handleOriginalVtable=0x{:X} "
            "observedHandle=0x{:X}",
            reinterpret_cast<std::uintptr_t>(vm),
            reinterpret_cast<std::uintptr_t>(vmInterface),
            reinterpret_cast<std::uintptr_t>(bindInterface),
            reinterpret_cast<std::uintptr_t>(handlePolicy),
            reinterpret_cast<std::uintptr_t>(g_vmOriginalVtable),
            reinterpret_cast<std::uintptr_t>(g_bindOriginalVtable),
            reinterpret_cast<std::uintptr_t>(g_handleOriginalVtable),
            static_cast<std::uint64_t>(kObservedPlayerHandle));
        spdlog::default_logger()->flush();
        return true;
    }
}
