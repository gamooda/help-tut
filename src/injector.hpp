#pragma once

#include <windows.h>
#include <string>
#include "internal_api.hpp"

bool IsInternalLoaded(DWORD processId);
bool InjectInternal(DWORD processId, const std::wstring& dllPath);
bool UnloadInternal(DWORD processId, const std::wstring& dllPath);

bool GetInternalDiagnostics(DWORD processId, const std::wstring& dllPath, InternalDiagnostics& diagnostics);
