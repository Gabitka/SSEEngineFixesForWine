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
        inline bool g_installed = false;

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
            const bool effectiveResult = hit && !originalResult ? true : originalResult;
            if (hit) {
                LogHandlePolicyResult("IsHandleObjectAvailable", seq, caller, 0, a_handle, originalResult, nullptr);
                if (!originalResult) {
                    const auto base = REL::Module::get().base();
                    const auto callerRva = caller >= base ? caller - base : 0;
                    logger::info(
                        "V76_PLAYER14_AVAILABILITY_SHIM seq={} caller=0x{:X} callerMinusSkyrimBase=0x{:X} "
                        "handle=0x{:X} originalResult=false effectiveResult=true",
                        seq,
                        caller,
                        callerRva,
                        static_cast<std::uint64_t>(a_handle));
                    spdlog::default_logger()->flush();
                }
            }
            return effectiveResult;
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
