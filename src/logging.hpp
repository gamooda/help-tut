#pragma once

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cstring>

namespace synergylog {
inline bool MakePath(HMODULE owner, const wchar_t* filename, bool temporary, wchar_t* output, size_t capacity) {
    if (!output || capacity == 0 || !filename) return false;
    output[0] = L'\0';
    if (temporary) {
        const DWORD length = GetTempPathW(static_cast<DWORD>(capacity), output);
        if (length == 0 || length >= capacity) return false;
        return wcscat_s(output, capacity, filename) == 0;
    }

    wchar_t image[32768]{};
    const DWORD length = GetModuleFileNameW(owner ? owner : GetModuleHandleW(nullptr), image,
        static_cast<DWORD>(sizeof(image) / sizeof(image[0])));
    if (length == 0 || length >= sizeof(image) / sizeof(image[0])) return false;
    wchar_t* slash = wcsrchr(image, L'\\');
    if (!slash) return false;
    *(slash + 1) = L'\0';
    if (wcscpy_s(output, capacity, image) != 0) return false;
    return wcscat_s(output, capacity, filename) == 0;
}

inline bool Append(const wchar_t* path, const char* data, DWORD size) {
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool writeOk = WriteFile(file, data, size, &written, nullptr) && written == size;
    const bool flushOk = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    return writeOk && flushOk;
}

inline void Write(HMODULE owner, const wchar_t* filename, const char* format, ...) {
    char message[3072]{};
    va_list args;
    va_start(args, format);
    _vsnprintf_s(message, sizeof(message), _TRUNCATE, format ? format : "", args);
    va_end(args);

    SYSTEMTIME time{};
    GetLocalTime(&time);
    char line[3584]{};
    const int length = _snprintf_s(line, sizeof(line), _TRUNCATE,
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u] PID=%lu TID=%lu %s\r\n",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
        time.wMilliseconds, GetCurrentProcessId(), GetCurrentThreadId(), message);
    if (length <= 0) return;

    wchar_t path[32768]{};
    if (MakePath(owner, filename, false, path, sizeof(path) / sizeof(path[0])) &&
        Append(path, line, static_cast<DWORD>(length))) return;
    if (MakePath(owner, filename, true, path, sizeof(path) / sizeof(path[0]))) {
        Append(path, line, static_cast<DWORD>(length));
    }
}

inline bool OpenLogPath(HMODULE owner, const wchar_t* filename, wchar_t* output, size_t capacity) {
    if (MakePath(owner, filename, false, output, capacity)) {
        const DWORD attributes = GetFileAttributesW(output);
        if (attributes != INVALID_FILE_ATTRIBUTES) return true;
    }
    return MakePath(owner, filename, true, output, capacity);
}

inline void CopyLastLines(HMODULE owner, const wchar_t* filename, HANDLE destination, unsigned int count) {
    wchar_t sourcePath[32768]{};
    if (!OpenLogPath(owner, filename, sourcePath, sizeof(sourcePath) / sizeof(sourcePath[0]))) return;
    HANDLE source = CreateFileW(sourcePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (source == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(source, &size) || size.QuadPart <= 0) {
        CloseHandle(source);
        return;
    }

    constexpr DWORD capacity = 131072;
    char* buffer = static_cast<char*>(VirtualAlloc(nullptr, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!buffer) {
        CloseHandle(source);
        return;
    }
    const LONGLONG startOffset = size.QuadPart > capacity ? size.QuadPart - capacity : 0;
    LARGE_INTEGER offset{};
    offset.QuadPart = startOffset;
    if (!SetFilePointerEx(source, offset, nullptr, FILE_BEGIN)) {
        VirtualFree(buffer, 0, MEM_RELEASE);
        CloseHandle(source);
        return;
    }

    DWORD bytesRead = 0;
    const bool readOk = ReadFile(source, buffer, capacity, &bytesRead, nullptr) != FALSE;
    CloseHandle(source);
    if (!readOk || bytesRead == 0) {
        VirtualFree(buffer, 0, MEM_RELEASE);
        return;
    }

    DWORD start = 0;
    unsigned int found = 0;
    for (DWORD index = bytesRead; index > 0; --index) {
        if (buffer[index - 1] == '\n') {
            ++found;
            if (found == count) {
                start = index;
                break;
            }
        }
    }

    DWORD written = 0;
    WriteFile(destination, buffer + start, bytesRead - start, &written, nullptr);
    VirtualFree(buffer, 0, MEM_RELEASE);
}

inline void WriteCrash(HMODULE owner, const char* details) {
    char message[3072]{};
    SYSTEMTIME time{};
    GetLocalTime(&time);
    const int length = _snprintf_s(message, sizeof(message), _TRUNCATE,
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u] PID=%lu TID=%lu %s\r\n",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
        time.wMilliseconds, GetCurrentProcessId(), GetCurrentThreadId(),
        details ? details : "Unhandled exception");
    if (length <= 0) return;

    wchar_t path[32768]{};
    bool primary = MakePath(owner, L"SynergyInternal_crash.log", false, path,
        sizeof(path) / sizeof(path[0]));
    HANDLE file = primary ? CreateFileW(path, FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr) : INVALID_HANDLE_VALUE;
    if (file == INVALID_HANDLE_VALUE) {
        if (!MakePath(owner, L"SynergyInternal_crash.log", true, path,
            sizeof(path) / sizeof(path[0]))) return;
        file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (file == INVALID_HANDLE_VALUE) return;

    DWORD written = 0;
    WriteFile(file, message, static_cast<DWORD>(length), &written, nullptr);
    FlushFileBuffers(file);
    CopyLastLines(owner, L"SynergyInternal.log", file, 50);
    FlushFileBuffers(file);
    CloseHandle(file);
}
}
