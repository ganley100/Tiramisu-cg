// Force-included into Xenia when built inside Tiramisu (UWP / WINAPI_FAMILY_APP).
// Desktop-partition kernel32 APIs Xenia needs that the SDK hides from app
// builds but that exist on the console: resolved from kernelbase at runtime,
// the same way Tiramisu's own trt layer does (bridge_kernel32.cpp).
#pragma once
#ifdef __cplusplus
#include <windows.h>
namespace xe_uwp_compat {
inline FARPROC kbase(const char* name) {
  HMODULE m = ::GetModuleHandleW(L"kernelbase.dll");
  if (!m) m = ::GetModuleHandleW(L"kernel32.dll");
  return m ? ::GetProcAddress(m, name) : nullptr;
}
}  // namespace xe_uwp_compat
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
inline PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER h) {
  using fn_t = PVOID(WINAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
  static auto fn = (fn_t)xe_uwp_compat::kbase("AddVectoredExceptionHandler");
  return fn ? fn(first, h) : nullptr;
}
inline ULONG RemoveVectoredExceptionHandler(PVOID h) {
  using fn_t = ULONG(WINAPI*)(PVOID);
  static auto fn = (fn_t)xe_uwp_compat::kbase("RemoveVectoredExceptionHandler");
  return fn ? fn(h) : 0;
}
inline PVOID AddVectoredContinueHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER h) {
  using fn_t = PVOID(WINAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
  static auto fn = (fn_t)xe_uwp_compat::kbase("AddVectoredContinueHandler");
  return fn ? fn(first, h) : nullptr;
}
inline ULONG RemoveVectoredContinueHandler(PVOID h) {
  using fn_t = ULONG(WINAPI*)(PVOID);
  static auto fn = (fn_t)xe_uwp_compat::kbase("RemoveVectoredContinueHandler");
  return fn ? fn(h) : 0;
}
// CreateFileW is outside the app partition; CreateFile2 takes the same
// arguments with attributes, flags and SQOS split into one struct.
inline HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                          DWORD disposition, DWORD flags_and_attributes, HANDLE templ) {
  CREATEFILE2_EXTENDED_PARAMETERS p{};
  p.dwSize = sizeof(p);
  p.dwFileAttributes = flags_and_attributes & 0x0000FFFFu;
  p.dwFileFlags = flags_and_attributes & 0xFFF00000u;
  p.dwSecurityQosFlags = flags_and_attributes & 0x000F0000u;
  p.lpSecurityAttributes = sa;
  p.hTemplateFile = templ;
  return ::CreateFile2(name, access, share, disposition, &p);
}
#ifndef CreateFile
#define CreateFile CreateFileW
#endif
inline DWORD GetFileSize(HANDLE h, LPDWORD high) {
  LARGE_INTEGER sz{};
  if (!::GetFileSizeEx(h, &sz)) return INVALID_FILE_SIZE;
  if (high) *high = (DWORD)sz.HighPart;
  return sz.LowPart;
}
// shell32 is not available to apps; Tiramisu passes Xenia its game path
// directly, so the Win32 command-line parser reports "no arguments".
inline LPWSTR* CommandLineToArgvW(LPCWSTR, int* argc) {
  if (argc) *argc = 0;
  return nullptr;
}
inline BOOL TerminateThread(HANDLE thread, DWORD exit_code) {
  using fn_t = BOOL(WINAPI*)(HANDLE, DWORD);
  static auto fn = (fn_t)xe_uwp_compat::kbase("TerminateThread");
  return fn ? fn(thread, exit_code) : FALSE;
}
// Growable unwind tables for JIT code: declared here only so Xenia's
// decltype(&Rtl...) function-pointer types compile. Xenia looks the functions
// up in ntdll at runtime and copes when they are absent; nothing links them.
extern "C" {
NTSYSAPI DWORD NTAPI RtlAddGrowableFunctionTable(PVOID* DynamicTable,
                                                 PRUNTIME_FUNCTION FunctionTable,
                                                 DWORD EntryCount, DWORD MaximumEntryCount,
                                                 ULONG_PTR RangeBase, ULONG_PTR RangeEnd);
NTSYSAPI VOID NTAPI RtlGrowFunctionTable(PVOID DynamicTable, DWORD NewEntryCount);
NTSYSAPI VOID NTAPI RtlDeleteGrowableFunctionTable(PVOID DynamicTable);
}
#endif
#endif
