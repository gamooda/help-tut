#include <windows.h>
#include <TlHelp32.h>
#include <filesystem>
#include <string>
#include <vector>
#include <cwchar>
#include <cstdint>
#include "internal_api.hpp"
#include "logging.hpp"

namespace {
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
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject result existing_module=%u started=%u code=%lu",
            existing ? 1u : 0u, success ? 1u : 0u, startResult);
        return success;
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
    if (loadFinished) {
        VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
    } else {
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "LoadLibraryW wait timed out or failed; remote path allocation retained at=%p",
            remotePath);
    }
    const bool loaded = loadFinished && loadedModule != 0;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "LoadLibraryW result=%u module=0x%08lX timeout_ms=8000",
        loaded ? 1u : 0u, loadedModule);
    if (!loaded) {
        CloseHandle(process);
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
        CloseHandle(process);
        synergylog::Write(nullptr, L"SynergyOverlay.log", "Unload: module is not loaded");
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
    CloseHandle(process);
    const bool success = freeFinished && freeResult != 0;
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

bool GetInternalDiagnostics(DWORD processId, const std::wstring& dllPath, InternalDiagnostics& diagnostics) {
    diagnostics = {};
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, processId);
    if (!process) return false;

    const std::uintptr_t remoteDll = FindModule(processId, L"SynergyInternal.dll");
    if (!remoteDll) {
        CloseHandle(process);
        return false;
    }

    HMODULE localDll = LoadLibraryExW(dllPath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localDll) {
        CloseHandle(process);
        return false;
    }

    FARPROC function = GetProcAddress(localDll, "SynergyInternalGetDiagnostics");
    const std::uintptr_t remoteFunction = function ?
        remoteDll + reinterpret_cast<std::uintptr_t>(function) -
            reinterpret_cast<std::uintptr_t>(localDll) : 0;
    LPVOID remoteBuffer = VirtualAllocEx(process, nullptr, sizeof(InternalDiagnostics),
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

    bool success = false;
    if (remoteFunction && remoteBuffer) {
        DWORD result = 0;
        const bool completed = RunRemoteThread(process, "GetDiagnostics",
            remoteFunction, remoteBuffer, 2500, &result, false);
        if (completed && result == 1) {
            SIZE_T bytesRead = 0;
            success = ReadProcessMemory(process, remoteBuffer, &diagnostics,
                sizeof(diagnostics), &bytesRead) && bytesRead == sizeof(diagnostics);
        } else if (!completed) {
            synergylog::Write(nullptr, L"SynergyOverlay.log",
                "GetDiagnostics thread timed out; remote buffer retained at=%p", remoteBuffer);
            remoteBuffer = nullptr;
        }
    }

    if (remoteBuffer) VirtualFreeEx(process, remoteBuffer, 0, MEM_RELEASE);
    FreeLibrary(localDll);
    CloseHandle(process);
    return success;
}
