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
uint64_t g_fault_addr_rec = 0;

LONG WINAPI probe_veh(EXCEPTION_POINTERS* ep) {
  if (!g_in_probe || !g_code) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* c = ep->ContextRecord;
  const uint64_t rip = c->Rip & 0xFFFFFFFFull;  // EIP in 32-bit mode
  if (rip < (uint64_t)(uintptr_t)g_code || rip >= (uint64_t)(uintptr_t)g_code + 0x1000)
    return EXCEPTION_CONTINUE_SEARCH;
  g_fault_code = ep->ExceptionRecord->ExceptionCode;
  g_fault_cs = c->SegCs;
  g_fault_rip = c->Rip;
  g_fault_addr_rec = ep->ExceptionRecord->NumberParameters >= 2
                         ? (uint64_t)ep->ExceptionRecord->ExceptionInformation[1] : 0;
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

namespace {
// One 64->32->64 round trip around `code32` (which leaves its answer in EAX).
// Layout per stub: 64-bit entry, the 32-bit body, 64-bit exit.
uint8_t* build_stub(uint8_t*& p, const uint8_t* code32, size_t n32, uint64_t* resume_out) {
  uint8_t* entry = p;
  auto emit = [&](std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; };
  auto emit32 = [&](uint32_t v) { memcpy(p, &v, 4); p += 4; };
  emit({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57});
  emit({0x48, 0x89, 0xE0});   // mov rax, rsp
  emit({0x48, 0x89, 0xCC});   // mov rsp, rcx (low stack top)
  emit({0x50});               // push rax
  emit({0x6A, 0x23});         // push 0x23
  uint8_t* fix32 = p + 1;
  emit({0x68}); emit32(0);    // push code32
  emit({0x48, 0xCB});         // retfq
  const uint32_t c32 = (uint32_t)(uintptr_t)p;
  memcpy(fix32, &c32, 4);
  memcpy(p, code32, n32); p += n32;
  emit({0x6A, 0x33});         // push 0x33
  uint8_t* fix64 = p + 1;
  emit({0x68}); emit32(0);    // push back64
  emit({0xCB});               // retf
  const uint32_t b64 = (uint32_t)(uintptr_t)p;
  memcpy(fix64, &b64, 4);
  emit({0x5C});               // pop rsp
  *resume_out = (uint64_t)(uintptr_t)p;
  emit({0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5F, 0x5E, 0x5D, 0x5B});
  emit({0xC3});
  while ((uintptr_t)p & 15) *p++ = 0xCC;
  return entry;
}

struct stub { uint8_t* entry; uint64_t resume; };
stub g_arith{}, g_fs_sel{}, g_fs_self{}, g_fs_seh{};

using alloc2x_fn = void*(WINAPI*)(HANDLE, void*, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER*, ULONG);

// Run one stub; true = no fault. *eax = its EAX.
bool run_stub(const stub& st, uint32_t* eax) {
  g_resume_rip = st.resume;
  g_fault_code = 0;
  g_fault_addr_rec = 0;
  InterlockedExchange(&g_in_probe, 1);
  using stub_fn = uint64_t (*)(void* low_stack_top);
  const uint64_t r = ((stub_fn)(void*)st.entry)(g_stack + 0x10000);
  InterlockedExchange(&g_in_probe, 0);
  *eax = (uint32_t)r;
  return g_fault_code == 0;
}

std::string try_reserve(uint64_t at, uint64_t size) {
  HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
  auto fn = kb ? (alloc2x_fn)GetProcAddress(kb, "VirtualAlloc2FromApp") : nullptr;
  char b[96];
  if (!fn) return "no VirtualAlloc2FromApp";
  void* v = fn(GetCurrentProcess(), (void*)(uintptr_t)at, (SIZE_T)size, MEM_RESERVE, PAGE_NOACCESS, nullptr, 0);
  if (v) {
    VirtualFree(v, 0, MEM_RELEASE);
    snprintf(b, sizeof(b), "0x%08llX+%lluMB ok", (unsigned long long)at, (unsigned long long)(size >> 20));
  } else {
    snprintf(b, sizeof(b), "0x%08llX+%lluMB refused(%lu)", (unsigned long long)at,
             (unsigned long long)(size >> 20), GetLastError());
  }
  return b;
}
}  // namespace

// Returns the dashboard/log answer: does 32-bit mode work, and the facts the
// native 32-bit engine is designed around (FS, switch cost, low memory).
std::string x86_native_probe() {
  char out[900];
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
    uint8_t* p = g_code;
    static const uint8_t arith[] = {0xB8, 0x78, 0x56, 0x34, 0x12,   // mov eax, 0x12345678
                                    0x05, 0x11, 0x11, 0x11, 0x11,   // add eax, 0x11111111
                                    0x0F, 0xC8};                    // bswap eax
    static const uint8_t fs_sel[] = {0x31, 0xC0, 0x66, 0x8C, 0xE0};          // xor eax,eax; mov ax, fs
    static const uint8_t fs_self[] = {0x64, 0xA1, 0x18, 0x00, 0x00, 0x00};   // mov eax, fs:[0x18]
    static const uint8_t fs_seh[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00};    // mov eax, fs:[0]
    g_arith.entry = build_stub(p, arith, sizeof(arith), &g_arith.resume);
    g_fs_sel.entry = build_stub(p, fs_sel, sizeof(fs_sel), &g_fs_sel.resume);
    g_fs_self.entry = build_stub(p, fs_self, sizeof(fs_self), &g_fs_self.resume);
    g_fs_seh.entry = build_stub(p, fs_seh, sizeof(fs_seh), &g_fs_seh.resume);
    DWORD old = 0;
    if (!VirtualProtectFromApp(g_code, 0x1000, PAGE_EXECUTE_READ, &old)) {
      snprintf(out, sizeof(out), "32-bit native mode: code page cannot be made executable (error %lu)",
               GetLastError());
      log_line(out);
      g_code = nullptr;
      return out;
    }
    FlushInstructionCache(GetCurrentProcess(), g_code, 0x1000);
  }
  void* veh = AddVectoredExceptionHandler(1, probe_veh);
  uint32_t v = 0;
  const bool ok = run_stub(g_arith, &v) && v == 0x89674523u;
  std::string facts;
  if (ok) {
    // FS in 32-bit mode: selector, what fs:[0x18] / fs:[0] read (or fault on)
    char b[200];
    uint32_t sel = 0, self = 0, seh = 0;
    const bool s_ok = run_stub(g_fs_sel, &sel);
    snprintf(b, sizeof(b), " | fs=0x%X%s", sel, s_ok ? "" : "(fault)");
    facts += b;
    if (run_stub(g_fs_self, &self)) {
      snprintf(b, sizeof(b), " fs:[18]=0x%08X", self);
    } else {
      snprintf(b, sizeof(b), " fs:[18] faults(0x%08lX at 0x%llX)", g_fault_code,
               (unsigned long long)g_fault_addr_rec);
    }
    facts += b;
    if (run_stub(g_fs_seh, &seh)) snprintf(b, sizeof(b), " fs:[0]=0x%08X", seh);
    else snprintf(b, sizeof(b), " fs:[0] faults(0x%08lX at 0x%llX)", g_fault_code, (unsigned long long)g_fault_addr_rec);
    facts += b;
    // the TEB of this thread, to compare with what fs points at
    snprintf(b, sizeof(b), " teb64=%p", NtCurrentTeb());
    facts += b;
    // cost of one 64->32->64 round trip
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const int n = 100000;
    for (int i = 0; i < n; ++i) run_stub(g_arith, &v);
    QueryPerformanceCounter(&t1);
    const double ns = (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / n;
    snprintf(b, sizeof(b), " | round trip %.0f ns", ns);
    facts += b;
    // can a 32-bit game's memory sit at the addresses it was built for?
    facts += " | low memory: " + try_reserve(0x00400000ull, 64ull << 20) + ", " +
             try_reserve(0x10000000ull, 256ull << 20) + ", " + try_reserve(0x00010000ull, 1ull << 20);
  }
  if (veh) RemoveVectoredExceptionHandler(veh);
  if (ok) {
    snprintf(out, sizeof(out), "32-bit native mode: WORKS%s", facts.c_str());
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
