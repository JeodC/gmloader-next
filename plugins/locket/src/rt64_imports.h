#pragma once

#define RT64_IMPORTS(X) \
    X(GetLastError) X(SetLastError) \
    X(HeapAlloc) X(HeapFree) X(HeapReAlloc) X(HeapSize) \
    X(EnterCriticalSection) X(LeaveCriticalSection) \
    X(TlsGetValue) X(TlsSetValue) \
    X(IsProcessorFeaturePresent) X(IsDebuggerPresent) \
    X(GetCurrentProcess) X(TerminateProcess) X(ExitProcess) \
    X(GetModuleHandleW) X(GetModuleHandleExW) X(LoadLibraryExW) X(GetProcAddress) X(FreeLibrary) \
    X(RaiseException) X(RtlCaptureContext) X(RtlLookupFunctionEntry) X(RtlVirtualUnwind) \
    X(SetUnhandledExceptionFilter) X(UnhandledExceptionFilter) \
    X(MultiByteToWideChar) X(IsValidCodePage) X(GetCPInfo) X(GetStringTypeW)
