#include <windows.h>
#include <TlHelp32.h>
#include <filesystem>
#include <string>
#include <vector>
#include <cwchar>
#include <cstdint>
#include "internal_api.hpp"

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

std::uintptr_t ResolveRemoteFunction(DWORD processId, const wchar_t* sourceModule, const char* functionName) {
    HMODULE localModule = GetModuleHandleW(sourceModule);
    bool loaded = false;
    if (!localModule) {
        localModule = LoadLibraryW(sourceModule);
        loaded = localModule != nullptr;
    }
    if (!localModule) return 0;

    FARPROC localFunction = GetProcAddress(localModule, functionName);
    if (!localFunction) {
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    HMODULE ownerModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(localFunction), &ownerModule)) {
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    wchar_t ownerPath[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(ownerModule, ownerPath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    const std::wstring ownerName = std::filesystem::path(ownerPath).filename().wstring();
    std::uintptr_t remoteOwner = FindModule(processId, ownerName.c_str());
    if (!remoteOwner) {
        if (loaded) FreeLibrary(localModule);
        return 0;
    }

    const auto offset = reinterpret_cast<std::uintptr_t>(localFunction) -
        reinterpret_cast<std::uintptr_t>(ownerModule);
    if (loaded) FreeLibrary(localModule);
    return remoteOwner + offset;
}

bool RunRemoteThread(HANDLE process, std::uintptr_t address, LPVOID parameter, DWORD timeout, DWORD* exitCode = nullptr) {
    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(address), parameter, 0, nullptr);
    if (!thread) return false;

    const DWORD waitResult = WaitForSingleObject(thread, timeout);
    DWORD code = 0;
    const bool gotCode = GetExitCodeThread(thread, &code) != FALSE;
    CloseHandle(thread);

    if (waitResult != WAIT_OBJECT_0 || !gotCode) return false;
    if (exitCode) *exitCode = code;
    return true;
}

bool Inject(DWORD processId, const std::wstring& dllPath) {
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, processId);
    if (!process) return false;

    if (FindModule(processId, L"SynergyInternal.dll")) {
        CloseHandle(process);
        return true;
    }

    const auto absolutePath = std::filesystem::absolute(dllPath).wstring();
    const SIZE_T pathBytes = (absolutePath.size() + 1) * sizeof(wchar_t);
    LPVOID remotePath = VirtualAllocEx(process, nullptr, pathBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remotePath) {
        CloseHandle(process);
        return false;
    }

    SIZE_T written = 0;
    const bool pathWritten = WriteProcessMemory(process, remotePath, absolutePath.c_str(), pathBytes, &written) &&
        written == pathBytes;
    const std::uintptr_t remoteLoadLibrary = ResolveRemoteFunction(processId, L"kernel32.dll", "LoadLibraryW");
    DWORD loadedModule = 0;
    const bool loaded = pathWritten && remoteLoadLibrary &&
        RunRemoteThread(process, remoteLoadLibrary, remotePath, 15000, &loadedModule) && loadedModule != 0;
    VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);

    bool ready = false;
    if (loaded) {
        const auto localDll = LoadLibraryExW(absolutePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (localDll) {
            const auto readyFunction = GetProcAddress(localDll, "SynergyInternalReady");
            const auto remoteDll = FindModule(processId, L"SynergyInternal.dll");
            const auto remoteReady = readyFunction && remoteDll ?
                remoteDll + reinterpret_cast<std::uintptr_t>(readyFunction) -
                    reinterpret_cast<std::uintptr_t>(localDll) : 0;
            if (remoteReady) {
                for (int attempt = 0; attempt < 30 && !ready; ++attempt) {
                    DWORD result = 0;
                    ready = RunRemoteThread(process, remoteReady, nullptr, 2000, &result) && result == 1;
                    if (!ready) Sleep(100);
                }
            }
            FreeLibrary(localDll);
        }
    }

    CloseHandle(process);
    return ready;
}

bool Unload(DWORD processId, const std::wstring& dllPath) {
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, processId);
    if (!process) return false;

    const auto remoteDll = FindModule(processId, L"SynergyInternal.dll");
    if (!remoteDll) {
        CloseHandle(process);
        return true;
    }

    const auto absolutePath = std::filesystem::absolute(dllPath).wstring();
    HMODULE localDll = LoadLibraryExW(absolutePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localDll) {
        CloseHandle(process);
        return false;
    }

    const auto stopFunction = GetProcAddress(localDll, "SynergyInternalStop");
    const auto remoteStop = stopFunction ?
        remoteDll + reinterpret_cast<std::uintptr_t>(stopFunction) -
            reinterpret_cast<std::uintptr_t>(localDll) : 0;
    DWORD stopResult = 0;
    const bool stopped = remoteStop &&
        RunRemoteThread(process, remoteStop, nullptr, 15000, &stopResult) && stopResult == 1;
    FreeLibrary(localDll);

    const auto remoteFreeLibrary = ResolveRemoteFunction(processId, L"kernel32.dll", "FreeLibrary");
    const bool freed = stopped && remoteFreeLibrary &&
        RunRemoteThread(process, remoteFreeLibrary, reinterpret_cast<LPVOID>(remoteDll), 15000);

    CloseHandle(process);
    return freed;
}
}

bool IsInternalLoaded(DWORD processId) {
    return FindModule(processId, L"SynergyInternal.dll") != 0;
}

bool InjectInternal(DWORD processId, const std::wstring& dllPath) {
    return Inject(processId, dllPath);
}

bool UnloadInternal(DWORD processId, const std::wstring& dllPath) {
    return Unload(processId, dllPath);
}

bool GetInternalDiagnostics(DWORD processId, const std::wstring& dllPath, InternalDiagnostics& diagnostics) {
    diagnostics = {};
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, processId);
    if (!process) return false;

    const auto remoteDll = FindModule(processId, L"SynergyInternal.dll");
    if (!remoteDll) {
        CloseHandle(process);
        return false;
    }

    HMODULE localDll = LoadLibraryExW(dllPath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localDll) {
        CloseHandle(process);
        return false;
    }

    const auto function = GetProcAddress(localDll, "SynergyInternalGetDiagnostics");
    const auto remoteFunction = function ?
        remoteDll + reinterpret_cast<std::uintptr_t>(function) -
            reinterpret_cast<std::uintptr_t>(localDll) : 0;
    LPVOID remoteBuffer = VirtualAllocEx(process, nullptr, sizeof(InternalDiagnostics),
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

    bool success = false;
    if (remoteFunction && remoteBuffer) {
        DWORD result = 0;
        success = RunRemoteThread(process, remoteFunction, remoteBuffer, 3000, &result) &&
            result == 1;
        if (success) {
            SIZE_T bytesRead = 0;
            success = ReadProcessMemory(process, remoteBuffer, &diagnostics,
                sizeof(diagnostics), &bytesRead) && bytesRead == sizeof(diagnostics);
        }
    }

    if (remoteBuffer) VirtualFreeEx(process, remoteBuffer, 0, MEM_RELEASE);
    FreeLibrary(localDll);
    CloseHandle(process);
    return success;
}
