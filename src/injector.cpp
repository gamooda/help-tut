#include <windows.h>
#include <TlHelp32.h>
#include <filesystem>
#include <string>
#include <vector>
#include <cwchar>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <array>
#include "internal_api.hpp"
#include "logging.hpp"

namespace {
std::mutex g_diagnosticsMutex;
HANDLE g_diagnosticsMapping = nullptr;
InternalDiagnosticsHeader* g_diagnosticsView = nullptr;
SIZE_T g_diagnosticsMappedSize = 0;
std::array<InternalDiagnostics*, kDiagnosticsSlotCount> g_diagnosticsSlots{};
DWORD g_diagnosticsProcessId = 0;
std::wstring g_diagnosticsName;
std::mutex g_remotePathMutex;
LPVOID g_remoteDllPath = nullptr;
DWORD g_remoteDllPathProcessId = 0;
SIZE_T g_remoteDllPathSize = 0;
bool g_remoteDllPathLoaderFinished = false;

void RetainRemoteDllPath(DWORD processId, LPVOID address, SIZE_T size, bool loaderFinished) {
    std::lock_guard<std::mutex> lock(g_remotePathMutex);
    if (g_remoteDllPath && g_remoteDllPathProcessId != processId) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Previous retained DLL path allocation abandoned pid=%lu address=%p size=%llu",
            g_remoteDllPathProcessId, g_remoteDllPath,
            static_cast<unsigned long long>(g_remoteDllPathSize));
    }
    g_remoteDllPath = address;
    g_remoteDllPathProcessId = processId;
    g_remoteDllPathSize = size;
    g_remoteDllPathLoaderFinished = loaderFinished;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "DLL path allocation retained until Unload owner=injector pid=%lu address=%p size=%llu loader_finished=%u",
        processId, address, static_cast<unsigned long long>(size), loaderFinished ? 1u : 0u);
}

void MarkRemoteDllPathLoaderFinished(DWORD processId) {
    std::lock_guard<std::mutex> lock(g_remotePathMutex);
    if (g_remoteDllPath && g_remoteDllPathProcessId == processId)
        g_remoteDllPathLoaderFinished = true;
}

bool RemoteDllPathPending(DWORD processId) {
    std::lock_guard<std::mutex> lock(g_remotePathMutex);
    return g_remoteDllPath && g_remoteDllPathProcessId == processId &&
        !g_remoteDllPathLoaderFinished;
}

void ReleaseRemoteDllPath(HANDLE process, DWORD processId) {
    std::lock_guard<std::mutex> lock(g_remotePathMutex);
    if (!g_remoteDllPath || g_remoteDllPathProcessId != processId) return;
    if (!g_remoteDllPathLoaderFinished) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "DLL path allocation release skipped pid=%lu address=%p: LoadLibraryW thread did not complete",
            processId, g_remoteDllPath);
        return;
    }
    const LPVOID address = g_remoteDllPath;
    const SIZE_T size = g_remoteDllPathSize;
    const BOOL released = process && VirtualFreeEx(process, address, 0, MEM_RELEASE);
    const DWORD error = released ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "DLL path allocation release owner=injector pid=%lu address=%p size=%llu result=%u error=%lu",
        processId, address, static_cast<unsigned long long>(size), released ? 1u : 0u, error);
    if (released) {
        g_remoteDllPath = nullptr;
        g_remoteDllPathProcessId = 0;
        g_remoteDllPathSize = 0;
        g_remoteDllPathLoaderFinished = false;
    }
}

void CloseDiagnosticsMappingLocked() {
    if (g_diagnosticsView) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics mapping released owner=injector base=%p mapped_size=%llu slot_count=%lu slot_stride=%lu pid=%lu",
            g_diagnosticsView, static_cast<unsigned long long>(g_diagnosticsMappedSize),
            g_diagnosticsView->slotCount, g_diagnosticsView->slotStride, g_diagnosticsProcessId);
        UnmapViewOfFile(g_diagnosticsView);
        g_diagnosticsView = nullptr;
        g_diagnosticsMappedSize = 0;
        g_diagnosticsSlots.fill(nullptr);
    }
    if (g_diagnosticsMapping) {
        CloseHandle(g_diagnosticsMapping);
        g_diagnosticsMapping = nullptr;
    }
    g_diagnosticsProcessId = 0;
    g_diagnosticsName.clear();
}

bool EnsureDiagnosticsMapping(DWORD processId) {
    std::lock_guard<std::mutex> lock(g_diagnosticsMutex);
    if (g_diagnosticsView && g_diagnosticsProcessId == processId &&
        IsInternalDiagnosticsLayoutValid(g_diagnosticsView, g_diagnosticsMappedSize)) return true;
    CloseDiagnosticsMappingLocked();

    wchar_t name[128]{};
    BuildInternalDiagnosticsMappingName(processId, name, _countof(name));
    const SIZE_T requiredSize = kDiagnosticsRequiredSize;
    SetLastError(ERROR_SUCCESS);
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        static_cast<DWORD>(requiredSize), name);
    const DWORD createError = GetLastError();
    if (!mapping) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics CreateFileMapping failed name=%ls required_size=%llu error=%lu",
            name, static_cast<unsigned long long>(requiredSize), createError);
        return false;
    }

    auto* view = static_cast<InternalDiagnosticsHeader*>(
        MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, requiredSize));
    if (!view) {
        const DWORD error = GetLastError();
        CloseHandle(mapping);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics MapViewOfFile failed name=%ls required_size=%llu error=%lu",
            name, static_cast<unsigned long long>(requiredSize), error);
        return false;
    }

    const bool existed = createError == ERROR_ALREADY_EXISTS;
    if (!IsMappedRangeValid(view, requiredSize, view, requiredSize)) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "diagnostics write out of bounds operation=initialize_mapping base=%p mapped_size=%llu slot_index=0 ptr=%p size=%llu RVA=0x0",
            view, static_cast<unsigned long long>(requiredSize), view,
            static_cast<unsigned long long>(requiredSize));
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return false;
    }
    if (!existed) {
        std::memset(view, 0, requiredSize);
        if (!IsMappedRangeValid(view, requiredSize, &view->magic, sizeof(view->magic)) ||
            !IsMappedRangeValid(view, requiredSize, &view->version, sizeof(view->version)) ||
            !IsMappedRangeValid(view, requiredSize, &view->totalSize, sizeof(view->totalSize)) ||
            !IsMappedRangeValid(view, requiredSize, &view->slotCount, sizeof(view->slotCount)) ||
            !IsMappedRangeValid(view, requiredSize, &view->slotStride, sizeof(view->slotStride)) ||
            !IsMappedRangeValid(view, requiredSize, &view->sequence, sizeof(view->sequence)) ||
            !IsMappedRangeValid(view, requiredSize, &view->activeSlot, sizeof(view->activeSlot))) {
            synergylog::Write(nullptr, L"SynergyOverlay.log",
                "diagnostics write out of bounds operation=initialize_header base=%p mapped_size=%llu slot_index=0 ptr=%p size=%llu RVA=0x0",
                view, static_cast<unsigned long long>(requiredSize), &view->magic,
                static_cast<unsigned long long>(sizeof(*view)));
            UnmapViewOfFile(view);
            CloseHandle(mapping);
            return false;
        }
        view->magic = kDiagnosticsMagic;
        view->version = kDiagnosticsVersion;
        view->totalSize = static_cast<std::uint32_t>(requiredSize);
        view->slotCount = kDiagnosticsSlotCount;
        view->slotStride = static_cast<std::uint32_t>(sizeof(InternalDiagnostics));
        view->sequence = 0;
        view->activeSlot = 0;
        MemoryBarrier();
    } else if (!IsInternalDiagnosticsLayoutValid(view, requiredSize)) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics mapping rejected name=%ls base=%p mapped_size=%llu magic=0x%08lX version=%lu total_size=%lu slot_count=%lu slot_stride=%lu required_size=%llu",
            name, view, static_cast<unsigned long long>(requiredSize), view->magic, view->version,
            view->totalSize, view->slotCount, view->slotStride,
            static_cast<unsigned long long>(kDiagnosticsRequiredSize));
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return false;
    }

    InternalDiagnostics* slot0 = GetInternalDiagnosticsSlot(view, requiredSize, 0);
    InternalDiagnostics* slot1 = GetInternalDiagnosticsSlot(view, requiredSize, 1);
    InternalDiagnostics* slot2 = GetInternalDiagnosticsSlot(view, requiredSize, 2);
    if (!slot0 || !slot1 || !slot2 ||
        !IsMappedRangeValid(view, requiredSize, slot0, sizeof(InternalDiagnostics)) ||
        !IsMappedRangeValid(view, requiredSize, slot1, sizeof(InternalDiagnostics)) ||
        !IsMappedRangeValid(view, requiredSize, slot2, sizeof(InternalDiagnostics))) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "diagnostics write out of bounds operation=cache_slots base=%p mapped_size=%llu slot_index=invalid slot0=%p slot1=%p slot2=%p",
            view, static_cast<unsigned long long>(requiredSize), slot0, slot1, slot2);
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return false;
    }
    g_diagnosticsMapping = mapping;
    g_diagnosticsView = view;
    g_diagnosticsMappedSize = requiredSize;
    g_diagnosticsSlots = {slot0, slot1, slot2};
    g_diagnosticsProcessId = processId;
    g_diagnosticsName = name;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Diagnostics mapping ready name=%ls base=%p mapped_size=%llu slot_count=%lu slot_stride=%lu slot0=%p slot1=%p slot2=%p owner=injector pid=%lu existing=%u",
        g_diagnosticsName.c_str(), g_diagnosticsView, static_cast<unsigned long long>(g_diagnosticsMappedSize),
        view->slotCount, view->slotStride, slot0, slot1, slot2, processId, existed ? 1u : 0u);
    return true;
}

void CloseDiagnosticsMapping(DWORD processId) {
    std::lock_guard<std::mutex> lock(g_diagnosticsMutex);
    if (g_diagnosticsView && (processId == 0 || processId == g_diagnosticsProcessId)) {
        CloseDiagnosticsMappingLocked();
    }
}

struct RemoteModule {
    std::wstring name;
    std::uintptr_t base = 0;
};

std::vector<RemoteModule> Modules(DWORD processId) {
    std::vector<RemoteModule> modules;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
    if (snapshot == INVALID_HANDLE_VALUE) return modules;

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            modules.push_back({entry.szModule, reinterpret_cast<std::uintptr_t>(entry.modBaseAddr)});
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return modules;
}

std::uintptr_t FindModule(DWORD processId, const wchar_t* name) {
    for (const auto& module : Modules(processId)) {
        if (_wcsicmp(module.name.c_str(), name) == 0) return module.base;
    }
    return 0;
}

unsigned int TargetBitness(HANDLE process) {
    BOOL wow64 = FALSE;
    if (!IsWow64Process(process, &wow64)) return 0;
    if (wow64) return 32;
    SYSTEM_INFO system{};
    GetNativeSystemInfo(&system);
    return system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? 32u : 64u;
}

std::uintptr_t ResolveRemoteFunction(DWORD processId, const wchar_t* sourceModule, const char* functionName) {
    HMODULE localModule = GetModuleHandleW(sourceModule);
    bool loaded = false;
    if (!localModule) {
        localModule = LoadLibraryW(sourceModule);
        loaded = localModule != nullptr;
    }
    if (!localModule) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "GetModuleHandle/LoadLibrary failed module=%ls error=%lu", sourceModule, GetLastError());
        return 0;
    }

    FARPROC localFunction = GetProcAddress(localModule, functionName);
    const DWORD procError = localFunction ? ERROR_SUCCESS : GetLastError();
    if (!localFunction) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "GetProcAddress failed module=%ls function=%s error=%lu", sourceModule, functionName, procError);
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    HMODULE ownerModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(localFunction), &ownerModule)) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "GetModuleHandleEx failed function=%s error=%lu", functionName, GetLastError());
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    wchar_t ownerPath[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(ownerModule, ownerPath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "GetModuleFileName failed function=%s error=%lu", functionName, GetLastError());
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    const std::wstring ownerName = std::filesystem::path(ownerPath).filename().wstring();
    const std::uintptr_t remoteOwner = FindModule(processId, ownerName.c_str());
    const auto offset = reinterpret_cast<std::uintptr_t>(localFunction) -
        reinterpret_cast<std::uintptr_t>(ownerModule);
    const std::uintptr_t remoteAddress = remoteOwner ? remoteOwner + offset : 0;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "GetProcAddress remote function=%s local=%p owner=%ls remoteBase=0x%08lX remote=0x%08lX",
        functionName, localFunction, ownerName.c_str(),
        static_cast<unsigned long>(remoteOwner), static_cast<unsigned long>(remoteAddress));
    if (loaded) FreeLibrary(localModule);
    return remoteAddress;
}

bool RunRemoteThread(HANDLE process, const char* operation, std::uintptr_t address, LPVOID parameter,
    DWORD timeout, DWORD* exitCode = nullptr, bool logSuccess = true) {
    DWORD threadId = 0;
    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(address), parameter, 0, &threadId);
    const DWORD createError = thread ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "CreateRemoteThread operation=%s start=0x%08lX parameter=%p handle=%p tid=%lu error=%lu",
        operation, static_cast<unsigned long>(address), parameter, thread, threadId, createError);
    if (!thread) return false;

    const DWORD waitResult = WaitForSingleObject(thread, timeout);
    const DWORD waitError = waitResult == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
    DWORD code = 0;
    const BOOL gotCode = GetExitCodeThread(thread, &code);
    const DWORD exitError = gotCode ? ERROR_SUCCESS : GetLastError();
    const bool completed = waitResult == WAIT_OBJECT_0 && gotCode;
    if (logSuccess || !completed || waitResult == WAIT_TIMEOUT) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "WaitForSingleObject operation=%s timeout_ms=%lu result=0x%08lX timed_out=%u wait_error=%lu GetExitCodeThread=%u code=0x%08lX exit_error=%lu",
            operation, timeout, waitResult, waitResult == WAIT_TIMEOUT ? 1u : 0u, waitError,
            gotCode ? 1u : 0u, code, exitError);
    }

    CloseHandle(thread);
    if (!completed) return false;
    if (exitCode) *exitCode = code;
    return true;
}

bool Inject(DWORD processId, const std::wstring& dllPath) {
    if (!processId) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject rejected: Synergy process is not attached");
        return false;
    }

    const std::wstring absolutePath = std::filesystem::absolute(dllPath).wstring();
    wchar_t injectorPath[32768]{};
    GetModuleFileNameW(nullptr, injectorPath,
        static_cast<DWORD>(sizeof(injectorPath) / sizeof(injectorPath[0])));
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, processId);
    const DWORD openError = process ? ERROR_SUCCESS : GetLastError();
    if (!process) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject begin process=synergy.exe pid=%lu injector_bits=%u target_bits=unknown dll=%ls OpenProcess rights=0x%08lX handle=null error=%lu",
            processId, static_cast<unsigned int>(sizeof(void*) * 8), absolutePath.c_str(),
            PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
            openError);
        return false;
    }

    const unsigned int targetBits = TargetBitness(process);
    wchar_t targetPath[32768]{};
    DWORD targetPathLength = static_cast<DWORD>(sizeof(targetPath) / sizeof(targetPath[0]));
    QueryFullProcessImageNameW(process, 0, targetPath, &targetPathLength);
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Inject begin process=%ls pid=%lu injector=%ls injector_bits=%u target_bits=%u dll=%ls OpenProcess rights=0x%08lX handle=%p error=%lu",
        targetPath[0] ? targetPath : L"synergy.exe", processId, injectorPath,
        static_cast<unsigned int>(sizeof(void*) * 8), targetBits, absolutePath.c_str(),
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        process, openError);

    if (targetBits != 32 || sizeof(void*) != 4) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject rejected: x86 injector requires x86 target; target_bits=%u", targetBits);
        CloseHandle(process);
        return false;
    }

    EnsureDiagnosticsMapping(processId);
    const std::uintptr_t existing = FindModule(processId, L"SynergyInternal.dll");
    if (existing) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "SynergyInternal.dll already loaded base=0x%08lX", static_cast<unsigned long>(existing));
        HMODULE localDll = LoadLibraryExW(absolutePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!localDll) {
            synergylog::Write(nullptr, L"SynergyOverlay.log",
                "LoadLibraryEx export lookup failed error=%lu", GetLastError());
            CloseHandle(process);
            return false;
        }
        FARPROC startFunction = GetProcAddress(localDll, "SynergyInternalStart");
        const DWORD procError = startFunction ? ERROR_SUCCESS : GetLastError();
        const std::uintptr_t remoteStart = startFunction ?
            existing + reinterpret_cast<std::uintptr_t>(startFunction) -
                reinterpret_cast<std::uintptr_t>(localDll) : 0;
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "GetProcAddress SynergyInternalStart local=%p remote=0x%08lX error=%lu",
            startFunction, static_cast<unsigned long>(remoteStart), procError);
        DWORD startResult = 0;
        const bool completed = remoteStart &&
            RunRemoteThread(process, "SynergyInternalStart", remoteStart, nullptr, 8000, &startResult);
        FreeLibrary(localDll);
        CloseHandle(process);
        const bool success = completed && startResult == 1;
        if (!success) synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Internal start on existing module failed; diagnostics mapping retained for retry");
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject result existing_module=%u started=%u code=%lu",
            existing ? 1u : 0u, success ? 1u : 0u, startResult);
        return success;
    }

    if (RemoteDllPathPending(processId)) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject rejected: previous LoadLibraryW thread is still pending pid=%lu path_buffer=%p",
            processId, g_remoteDllPath);
        CloseHandle(process);
        return false;
    }

    const SIZE_T pathBytes = (absolutePath.size() + 1) * sizeof(wchar_t);
    LPVOID remotePath = VirtualAllocEx(process, nullptr, pathBytes,
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    const DWORD allocError = remotePath ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "VirtualAllocEx address=%p size=%llu protection=PAGE_READWRITE error=%lu",
        remotePath, static_cast<unsigned long long>(pathBytes), allocError);
    if (!remotePath) {
        CloseHandle(process);
        return false;
    }

    SIZE_T written = 0;
    const BOOL writeResult = WriteProcessMemory(process, remotePath, absolutePath.c_str(), pathBytes, &written);
    const bool pathWritten = writeResult != FALSE && written == pathBytes;
    const DWORD writeError = pathWritten ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "WriteProcessMemory dll_path=%ls address=%p result=%u bytes=%llu/%llu error=%lu",
        absolutePath.c_str(), remotePath, writeResult ? 1u : 0u,
        static_cast<unsigned long long>(written), static_cast<unsigned long long>(pathBytes), writeError);
    if (!pathWritten) {
        VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
        CloseHandle(process);
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Inject result=failed stage=WriteProcessMemory");
        return false;
    }

    const std::uintptr_t remoteLoadLibrary = ResolveRemoteFunction(processId, L"kernel32.dll", "LoadLibraryW");
    DWORD loadedModule = 0;
    const bool loadFinished = remoteLoadLibrary &&
        RunRemoteThread(process, "LoadLibraryW", remoteLoadLibrary, remotePath, 8000, &loadedModule);
    const bool loaded = loadFinished && loadedModule != 0;
    if (loaded) {
        RetainRemoteDllPath(processId, remotePath, pathBytes, true);
    } else if (loadFinished) {
        const BOOL released = VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Failed LoadLibraryW path allocation released address=%p size=%llu result=%u error=%lu",
            remotePath, static_cast<unsigned long long>(pathBytes), released ? 1u : 0u,
            released ? 0ul : GetLastError());
    } else {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "LoadLibraryW wait timed out; remote path allocation retained at=%p size=%llu",
            remotePath, static_cast<unsigned long long>(pathBytes));
        RetainRemoteDllPath(processId, remotePath, pathBytes, false);
    }
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "LoadLibraryW result=%u module=0x%08lX timeout_ms=8000",
        loaded ? 1u : 0u, loadedModule);
    if (!loaded) {
        CloseHandle(process);
        if (loadFinished) CloseDiagnosticsMapping(processId);
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Inject result=failed stage=LoadLibraryW");
        return false;
    }

    HMODULE localDll = LoadLibraryExW(absolutePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localDll) {
        synergylog::Write(nullptr, L"SynergyOverlay.log", "LoadLibraryEx export lookup failed error=%lu", GetLastError());
        CloseHandle(process);
        return false;
    }

    FARPROC startFunction = GetProcAddress(localDll, "SynergyInternalStart");
    const DWORD procError = startFunction ? ERROR_SUCCESS : GetLastError();
    const std::uintptr_t remoteDll = FindModule(processId, L"SynergyInternal.dll");
    const std::uintptr_t remoteStart = startFunction && remoteDll ?
        remoteDll + reinterpret_cast<std::uintptr_t>(startFunction) -
            reinterpret_cast<std::uintptr_t>(localDll) : 0;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "GetProcAddress SynergyInternalStart local=%p remote_dll=0x%08lX remote=0x%08lX error=%lu",
        startFunction, static_cast<unsigned long>(remoteDll),
        static_cast<unsigned long>(remoteStart), procError);

    DWORD startResult = 0;
    const bool startFinished = remoteStart &&
        RunRemoteThread(process, "SynergyInternalStart", remoteStart, nullptr, 8000, &startResult);
    if (startFinished) MarkRemoteDllPathLoaderFinished(processId);
    FreeLibrary(localDll);
    CloseHandle(process);
    const bool success = startFinished && startResult == 1;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Inject result=%s dll_base=0x%08lX start_finished=%u start_code=%lu",
        success ? "started" : "failed", loadedModule, startFinished ? 1u : 0u, startResult);
    return success;
}

bool Unload(DWORD processId, const std::wstring& dllPath) {
    if (!processId) {
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Unload rejected: Synergy process is not attached");
        return false;
    }

    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, processId);
    const DWORD openError = process ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Unload OpenProcess pid=%lu handle=%p error=%lu", processId, process, openError);
    if (!process) return false;

    const std::uintptr_t remoteDll = FindModule(processId, L"SynergyInternal.dll");
    if (!remoteDll) {
        if (RemoteDllPathPending(processId)) {
            CloseHandle(process);
            synergylog::Write(nullptr, L"SynergyOverlay.log",
                "Unload deferred: LoadLibraryW thread is still pending; diagnostics mapping and remote path allocation retained");
            return false;
        }
        ReleaseRemoteDllPath(process, processId);
        CloseHandle(process);
        CloseDiagnosticsMapping(processId);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Unload: module is not loaded; retained buffers released");
        return true;
    }

    HMODULE localDll = LoadLibraryExW(dllPath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localDll) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Unload export lookup LoadLibraryEx failed error=%lu", GetLastError());
        CloseHandle(process);
        return false;
    }

    FARPROC stopFunction = GetProcAddress(localDll, "SynergyInternalStop");
    const std::uintptr_t remoteStop = stopFunction ?
        remoteDll + reinterpret_cast<std::uintptr_t>(stopFunction) -
            reinterpret_cast<std::uintptr_t>(localDll) : 0;
    DWORD stopResult = 0;
    const bool stopped = remoteStop &&
        RunRemoteThread(process, "SynergyInternalStop", remoteStop, nullptr, 8000, &stopResult);
    FreeLibrary(localDll);

    const std::uintptr_t remoteFreeLibrary = ResolveRemoteFunction(processId, L"kernel32.dll", "FreeLibrary");
    DWORD freeResult = 0;
    const bool freeFinished = stopped && stopResult == 1 && remoteFreeLibrary &&
        RunRemoteThread(process, "FreeLibrary", remoteFreeLibrary,
            reinterpret_cast<LPVOID>(remoteDll), 8000, &freeResult);
    const bool success = freeFinished && freeResult != 0;
    if (success) ReleaseRemoteDllPath(process, processId);
    CloseHandle(process);
    if (success) CloseDiagnosticsMapping(processId);
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Unload result=%u stop_code=%lu FreeLibrary_code=%lu",
        success ? 1u : 0u, stopResult, freeResult);
    return success;
}
}

bool IsInternalLoaded(DWORD processId) {
    return FindModule(processId, L"SynergyInternal.dll") != 0;
}

bool InjectInternal(DWORD processId, const std::wstring& dllPath) {
    try {
        return Inject(processId, dllPath);
    } catch (...) {
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Inject failed with C++ exception");
        return false;
    }
}

bool UnloadInternal(DWORD processId, const std::wstring& dllPath) {
    try {
        return Unload(processId, dllPath);
    } catch (...) {
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Unload failed with C++ exception");
        return false;
    }
}

bool GetInternalDiagnostics(DWORD processId, InternalDiagnostics& diagnostics) {
    diagnostics = {};
    std::lock_guard<std::mutex> lock(g_diagnosticsMutex);
    if (!g_diagnosticsView || g_diagnosticsProcessId != processId) return false;

    InternalDiagnosticsHeader* header = g_diagnosticsView;
    if (!IsInternalDiagnosticsLayoutValid(header, g_diagnosticsMappedSize)) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics read rejected base=%p mapped_size=%llu magic=0x%08lX version=%lu total_size=%lu slot_count=%lu slot_stride=%lu required_size=%llu",
            header, static_cast<unsigned long long>(g_diagnosticsMappedSize), header->magic, header->version,
            header->totalSize, header->slotCount, header->slotStride,
            static_cast<unsigned long long>(kDiagnosticsRequiredSize));
        return false;
    }

    if (!IsMappedRangeValid(header, g_diagnosticsMappedSize, &header->sequence, sizeof(header->sequence)) ||
        !IsMappedRangeValid(header, g_diagnosticsMappedSize, &header->activeSlot, sizeof(header->activeSlot))) {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Diagnostics read skipped: header fields out of bounds base=%p mapped_size=%llu",
            header, static_cast<unsigned long long>(g_diagnosticsMappedSize));
        return false;
    }
    for (int attempt = 0; attempt < 32; ++attempt) {
        const LONG sequenceBefore = InterlockedCompareExchange(&header->sequence, 0, 0);
        if ((sequenceBefore & 1) != 0) continue;
        const LONG active = InterlockedCompareExchange(&header->activeSlot, 0, 0);
        if (active < 0 || active >= static_cast<LONG>(header->slotCount) ||
            static_cast<std::size_t>(active) >= g_diagnosticsSlots.size()) return false;
        InternalDiagnostics* slot = g_diagnosticsSlots[static_cast<std::size_t>(active)];
        if (!IsMappedRangeValid(header, g_diagnosticsMappedSize, slot, sizeof(InternalDiagnostics))) {
            const auto baseAddress = reinterpret_cast<std::uintptr_t>(header);
            const auto slotAddress = reinterpret_cast<std::uintptr_t>(slot);
            const auto rva = slot && slotAddress >= baseAddress ? slotAddress - baseAddress :
                std::numeric_limits<std::uintptr_t>::max();
            synergylog::Write(nullptr, L"SynergyOverlay.log",
                "Diagnostics read skipped: cached slot out of bounds base=%p mapped_size=%llu slot_index=%ld ptr=%p RVA=0x%llX",
                header, static_cast<unsigned long long>(g_diagnosticsMappedSize), active, slot,
                static_cast<unsigned long long>(rva));
            return false;
        }
        InternalDiagnostics snapshot{};
        std::memcpy(&snapshot, slot, sizeof(snapshot));
        MemoryBarrier();
        const LONG sequenceAfter = InterlockedCompareExchange(&header->sequence, 0, 0);
        if (sequenceBefore == sequenceAfter && (sequenceAfter & 1) == 0) {
            diagnostics = snapshot;
            return true;
        }
    }
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Diagnostics seqlock read retries exhausted base=%p mapped_size=%llu sequence=%ld",
        header, static_cast<unsigned long long>(g_diagnosticsMappedSize),
        InterlockedCompareExchange(&header->sequence, 0, 0));
    return false;
}
