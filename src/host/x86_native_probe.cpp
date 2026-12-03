// tiramisu/src/host/x86_native_probe.cpp
// Can this console run 32-bit x86 code natively inside the 64-bit app?
//
// 32-bit games currently run on an x86 interpreter, hundreds of times too
// slow for a 3D game. 64-bit Windows can execute 32-bit code in any process
// by switching the CPU to compatibility mode: a far jump to the 32-bit code
// selector (0x23) and back to the 64-bit one (0x33). If the console's kernel
// allows it, 32-bit games could run at native speed.
//
// The probe builds a tiny stub below 2 GB: it switches to a low stack, far
// returns into 32-bit code that computes a value, far returns back to 64-bit
// and returns that value. A vectored exception handler catches a fault
// anywhere in the stub (no such selector, mode switch refused) and resumes at
// the stub's exit with a failure code, so the probe never takes the app down.
// Run on demand only (web dashboard), never at startup.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" void* __stdcall AddVectoredExceptionHandler(unsigned long First,
                                                      LONG(WINAPI* Handler)(EXCEPTION_POINTERS*));
extern "C" unsigned long __stdcall RemoveVectoredExceptionHandler(void* Handle);

namespace longan {
void log_line(const char* line);

namespace {
uint8_t* g_code = nullptr;       // RX page (< 2 GB)
uint8_t* g_stack = nullptr;      // RW low stack (< 4 GB)
uint64_t g_resume_rip = 0;       // the pop sequence after the 32-bit part
volatile LONG g_in_probe = 0;
DWORD g_fault_code = 0;
DWORD g_fault_cs = 0;
uint64_t g_fault_rip = 0;

LONG WINAPI probe_veh(EXCEPTION_POINTERS* ep) {
  if (!g_in_probe || !g_code) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* c = ep->ContextRecord;
  const uint64_t rip = c->Rip & 0xFFFFFFFFull;  // EIP in 32-bit mode
  if (rip < (uint64_t)(uintptr_t)g_code || rip >= (uint64_t)(uintptr_t)g_code + 0x1000)
    return EXCEPTION_CONTINUE_SEARCH;
  g_fault_code = ep->ExceptionRecord->ExceptionCode;
  g_fault_cs = c->SegCs;
  g_fault_rip = c->Rip;
  // the stub saved the caller's RSP at the top of the low stack
  const uint64_t top = (uint64_t)(uintptr_t)g_stack + 0x10000;
  c->Rsp = *(uint64_t*)(uintptr_t)(top - 8);
  c->Rax = 0xFFFFFFFFull;
  c->Rip = g_resume_rip;
  c->SegCs = 0x33;
  return EXCEPTION_CONTINUE_EXECUTION;
}

using alloc2_fn = void*(WINAPI*)(HANDLE, void*, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER*, ULONG);

void* alloc_low(SIZE_T size, uint64_t highest) {
  HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
  auto fn = kb ? (alloc2_fn)GetProcAddress(kb, "VirtualAlloc2FromApp") : nullptr;
  if (!fn) return nullptr;
  MEM_ADDRESS_REQUIREMENTS req = {};
  req.HighestEndingAddress = (void*)(uintptr_t)(highest - 1);
  req.Alignment = 0;
  MEM_EXTENDED_PARAMETER p = {};
  p.Type = MemExtendedParameterAddressRequirements;
  p.Pointer = &req;
  return fn(GetCurrentProcess(), nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, &p, 1);
}
}  // namespace

// Returns a one-line result for the dashboard and the log.
std::string x86_native_probe() {
  char out[320];
  if (!g_code) {
    g_code = (uint8_t*)alloc_low(0x1000, 0x80000000ull);
    g_stack = (uint8_t*)alloc_low(0x10000, 0x100000000ull);
    if (!g_code || !g_stack) {
      snprintf(out, sizeof(out),
               "32-bit native mode: cannot reserve memory below 2 GB (code=%p stack=%p, error %lu)",
               (void*)g_code, (void*)g_stack, GetLastError());
      log_line(out);
      return out;
    }
    const uint32_t base = (uint32_t)(uintptr_t)g_code;
    uint8_t* p = g_code;
    auto emit = [&](std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; };
    auto emit32 = [&](uint32_t v) { memcpy(p, &v, 4); p += 4; };
    // ---- 64-bit entry: rcx = low stack top ----
    emit({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57});  // push nonvolatiles
    emit({0x48, 0x89, 0xE0});        // mov rax, rsp
    emit({0x48, 0x89, 0xCC});        // mov rsp, rcx
    emit({0x50});                    // push rax        (caller RSP at top-8)
    emit({0x6A, 0x23});              // push 0x23       (32-bit code selector)
    uint8_t* fix32 = p + 1;
    emit({0x68}); emit32(0);         // push code32
    emit({0x48, 0xCB});              // retfq
    // ---- 32-bit code ----
    const uint32_t code32 = base + (uint32_t)(p - g_code);
    memcpy(fix32, &code32, 4);
    emit({0xB8}); emit32(0x12345678);   // mov eax, 0x12345678
    emit({0x05}); emit32(0x11111111);   // add eax, 0x11111111 -> 0x23456789
    emit({0x0F, 0xC8});                 // bswap eax          -> 0x89674523
    emit({0x6A, 0x33});                 // push 0x33
    uint8_t* fix64 = p + 1;
    emit({0x68}); emit32(0);            // push back64
    emit({0xCB});                       // retf (32-bit)
    // ---- back in 64-bit ----
    const uint32_t back64 = base + (uint32_t)(p - g_code);
    memcpy(fix64, &back64, 4);
    emit({0x5C});                       // pop rsp  (caller RSP)
    g_resume_rip = (uint64_t)(uintptr_t)p;  // the VEH resumes here with RSP restored
    emit({0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5F, 0x5E, 0x5D, 0x5B});  // pops
    emit({0xC3});                       // ret
    DWORD old = 0;
    if (!VirtualProtectFromApp(g_code, 0x1000, PAGE_EXECUTE_READ, &old)) {
      snprintf(out, sizeof(out), "32-bit native mode: code page cannot be made executable (error %lu)",
               GetLastError());
      log_line(out);
      g_code = nullptr;
      return out;
    }
    FlushInstructionCache(GetCurrentProcess(), g_code, 0x1000);
    // g_resume_rip points at the pops; a fault path must also restore RSP,
    // which the VEH does before resuming there.
  }
  void* veh = AddVectoredExceptionHandler(1, probe_veh);
  g_fault_code = 0;
  InterlockedExchange(&g_in_probe, 1);
  using stub_fn = uint64_t (*)(void* low_stack_top);
  const uint64_t r = ((stub_fn)(void*)g_code)(g_stack + 0x10000);
  InterlockedExchange(&g_in_probe, 0);
  if (veh) RemoveVectoredExceptionHandler(veh);
  const uint32_t v = (uint32_t)r;
  if (v == 0x89674523u) {
    snprintf(out, sizeof(out),
             "32-bit native mode: WORKS - the console ran 32-bit x86 code natively and came back "
             "(code at %p, stack at %p)", (void*)g_code, (void*)g_stack);
  } else if (g_fault_code) {
    snprintf(out, sizeof(out),
             "32-bit native mode: NOT AVAILABLE - the switch faulted (exception 0x%08lX, cs=0x%lX, rip=0x%llX)",
             g_fault_code, g_fault_cs, (unsigned long long)g_fault_rip);
  } else {
    snprintf(out, sizeof(out), "32-bit native mode: unexpected result 0x%08X", v);
  }
  log_line(out);
  return out;
}

}  // namespace longan
