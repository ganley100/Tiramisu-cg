// tiramisu/src/trt/x86_user32.cpp
// The window layer for 32-bit (PE32) games.
//
// The user32 bridge speaks the 64-bit ABI: WNDCLASS / MSG / CREATESTRUCT in
// their x64 layouts, window procedures as 64-bit code. A 32-bit game passes
// x86 layouts and its window procedure is x86 code in guest memory, so these
// calls are answered here:
//   * RegisterClass(Ex)A/W: the guest class is converted; the host class gets
//     wndproc32_trampoline as its procedure, which runs the guest procedure
//     on the x86 engine (x86_call_guest).
//   * Get/PeekMessage, TranslateMessage, DispatchMessage: MSG converted both
//     ways (28 bytes on x86, 48 on x64).
//   * Messages whose lParam points at host memory (WM_CREATE / WM_NCCREATE
//     CREATESTRUCT, WM_GETMINMAXINFO) reach the guest as guest-memory copies;
//     DefWindowProc gets the host original back when the guest forwards them.
// Before this, the host wrote a 48-byte MSG to a raw 32-bit address and the
// whole app crashed (DOSBox / SDL's message pump).
#include "x86_cpu.h"
#include "trt.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#if defined(_WIN32) && !defined(strcasecmp)
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

extern "C" void* trt_resolve_symbol(const char* module, const char* symbol);

namespace {

#if defined(__x86_64__) && defined(__clang__)
#define X86U_ABI __attribute__((ms_abi))
#else
#define X86U_ABI
#endif

x86_context* g_ctx = nullptr;
std::mutex g_mu;
// class name (lower case) or "#atom" -> guest window procedure VA
std::unordered_map<std::string, uint32_t> g_class_proc;
// host window -> guest window procedure VA
std::unordered_map<uint64_t, uint32_t> g_hwnd_proc;
// guest procedure of the window being created (WM_NCCREATE arrives before
// CreateWindowEx returns its handle)
uint32_t g_creating_proc = 0;
// guest copies of host lParam structs: guest VA -> host pointer
std::unordered_map<uint32_t, uint64_t> g_lparam_copies;
uint32_t g_scratch = 0;  // guest scratch for lParam copies (one per nesting level)
int g_depth = 0;

void* host_fn(const char* sym) { return trt_resolve_symbol("user32.dll", sym); }

void log(x86_context* ctx, const std::string& s) {
  if (ctx && ctx->log) ctx->log(s.c_str());
}

std::string guest_class_key(x86_context* ctx, uint32_t name, bool wide) {
  if (name && name < 0x10000) return "#" + std::to_string(name);  // MAKEINTATOM
  std::string k;
  for (uint32_t i = 0; name && i < 255; ++i) {
    uint32_t c = wide ? x86_mem_read16(ctx, name + 2 * i) : x86_mem_read8(ctx, name + i);
    if (!c) break;
    if (c >= 'A' && c <= 'Z') c += 32;
    k.push_back(c < 128 ? (char)c : '?');
  }
  return k;
}

uint64_t hp(x86_context* ctx, uint32_t va) {
  return va >= 0x10000 ? (uint64_t)(uintptr_t)(ctx->mem.base + va) : va;
}

uint32_t to_guest_ptr(x86_context* ctx, uint64_t host) {
  const uint64_t b = (uint64_t)(uintptr_t)ctx->mem.base;
  return host >= b && host < b + 0x100000000ull ? (uint32_t)(host - b) : 0;
}

uint32_t scratch(x86_context* ctx) {
  if (!g_scratch) g_scratch = x86_guest_alloc(ctx, 16 * 256, 1);
  return g_scratch ? g_scratch + (uint32_t)(g_depth & 15) * 256u : 0;
}

// lParam the guest procedure sees for `msg` (host pointer -> guest copy).
uint32_t lparam_to_guest(x86_context* ctx, uint32_t msg, int64_t lp, uint32_t* copy_va) {
  *copy_va = 0;
  const uint64_t h = (uint64_t)lp;
  if (!h) return 0;
  if (const uint32_t g = to_guest_ptr(ctx, h)) return g;  // already guest memory
  if ((msg == 0x0001 || msg == 0x0081) && h > 0xFFFFFFFFull) {
    // CREATESTRUCT: x64 {params@0 inst@8 menu@16 parent@24 cy@32 cx@36 y@40
    // x@44 style@48 name@56 class@64 exstyle@72} -> x86 48 bytes
    const uint32_t s = scratch(ctx);
    if (!s) return 0;
    const uint8_t* c = (const uint8_t*)(uintptr_t)h;
    auto q = [&](int off) { uint64_t v; memcpy(&v, c + off, 8); return v; };
    auto d = [&](int off) { uint32_t v; memcpy(&v, c + off, 4); return v; };
    const uint64_t params = q(0);
    x86_mem_write32(ctx, s + 0, to_guest_ptr(ctx, params) ? to_guest_ptr(ctx, params) : (uint32_t)params);
    x86_mem_write32(ctx, s + 4, (uint32_t)q(8));
    x86_mem_write32(ctx, s + 8, (uint32_t)q(16));
    x86_mem_write32(ctx, s + 12, (uint32_t)q(24));
    x86_mem_write32(ctx, s + 16, d(32));
    x86_mem_write32(ctx, s + 20, d(36));
    x86_mem_write32(ctx, s + 24, d(40));
    x86_mem_write32(ctx, s + 28, d(44));
    x86_mem_write32(ctx, s + 32, d(48));
    x86_mem_write32(ctx, s + 36, to_guest_ptr(ctx, q(56)));
    const uint64_t cls = q(64);
    x86_mem_write32(ctx, s + 40, cls < 0x10000 ? (uint32_t)cls : to_guest_ptr(ctx, cls));
    x86_mem_write32(ctx, s + 44, d(72));
    *copy_va = s;
    return s;
  }
  if (msg == 0x0024 && h > 0xFFFFFFFFull) {
    // MINMAXINFO: five POINTs, identical on x86 and x64 (40 bytes)
    const uint32_t s = scratch(ctx);
    if (!s) return 0;
    memcpy(ctx->mem.base + s, (const void*)(uintptr_t)h, 40);
    *copy_va = s;
    return s;
  }
  return (uint32_t)h;  // values, handles; other host pointers stay opaque
}

// The host procedure of every 32-bit game's window class.
X86U_ABI int64_t wndproc32_trampoline(void* hwnd, uint32_t msg, uint64_t wp, int64_t lp) {
  x86_context* ctx;
  uint32_t proc = 0;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    ctx = g_ctx;
    auto it = g_hwnd_proc.find((uint64_t)(uintptr_t)hwnd);
    if (it != g_hwnd_proc.end()) {
      proc = it->second;
    } else if (g_creating_proc) {
      proc = g_creating_proc;
      g_hwnd_proc[(uint64_t)(uintptr_t)hwnd] = proc;
    }
  }
  if (!ctx || !proc || !ctx->running) {
    typedef int64_t(X86U_ABI * def_t)(void*, uint32_t, uint64_t, int64_t);
    def_t def = (def_t)host_fn("DefWindowProcW");
    return def ? def(hwnd, msg, wp, lp) : 0;
  }
  ++g_depth;
  uint32_t copy_va = 0;
  const uint32_t glp = lparam_to_guest(ctx, msg, lp, &copy_va);
  if (copy_va) g_lparam_copies[copy_va] = (uint64_t)lp;
  const uint32_t args[4] = {(uint32_t)(uintptr_t)hwnd, msg, (uint32_t)wp, glp};
  const uint32_t r = x86_call_guest(ctx, proc, args, 4);
  if (copy_va) {
    if (msg == 0x0024) memcpy((void*)(uintptr_t)lp, ctx->mem.base + copy_va, 40);
    g_lparam_copies.erase(copy_va);
  }
  --g_depth;
  return (int64_t)(int32_t)r;  // LRESULT is 32-bit for the guest
}

// x86 MSG {hwnd, message, wParam, lParam, time, pt.x, pt.y} (28 bytes) <->
// x64 MSG {hwnd@0, message@8, wParam@16, lParam@24, time@32, pt@36} (48).
void msg_to_host(x86_context* ctx, uint32_t g, uint8_t* h) {
  memset(h, 0, 48);
  const uint64_t hwnd = x86_mem_read32(ctx, g);
  const uint32_t message = x86_mem_read32(ctx, g + 4);
  const uint64_t wp = x86_mem_read32(ctx, g + 8);
  const int64_t lp = (int32_t)x86_mem_read32(ctx, g + 12);
  const uint32_t time = x86_mem_read32(ctx, g + 16);
  const uint32_t px = x86_mem_read32(ctx, g + 20), py = x86_mem_read32(ctx, g + 24);
  memcpy(h, &hwnd, 8);
  memcpy(h + 8, &message, 4);
  memcpy(h + 16, &wp, 8);
  memcpy(h + 24, &lp, 8);
  memcpy(h + 32, &time, 4);
  memcpy(h + 36, &px, 4);
  memcpy(h + 40, &py, 4);
}
void msg_to_guest(x86_context* ctx, const uint8_t* h, uint32_t g) {
  uint64_t hwnd, wp;
  int64_t lp;
  uint32_t message, time, px, py;
  memcpy(&hwnd, h, 8);
  memcpy(&message, h + 8, 4);
  memcpy(&wp, h + 16, 8);
  memcpy(&lp, h + 24, 8);
  memcpy(&time, h + 32, 4);
  memcpy(&px, h + 36, 4);
  memcpy(&py, h + 40, 4);
  // a timer callback in lParam (WM_TIMER) or a host pointer must not reach
  // the guest as a truncated address
  uint32_t glp = (uint32_t)lp;
  if ((uint64_t)lp > 0xFFFFFFFFull) glp = to_guest_ptr(ctx, (uint64_t)lp);
  x86_mem_write32(ctx, g, (uint32_t)hwnd);
  x86_mem_write32(ctx, g + 4, message);
  x86_mem_write32(ctx, g + 8, (uint32_t)wp);
  x86_mem_write32(ctx, g + 12, glp);
  x86_mem_write32(ctx, g + 16, time);
  x86_mem_write32(ctx, g + 20, px);
  x86_mem_write32(ctx, g + 24, py);
}

typedef uint64_t(X86U_ABI* fn1)(uint64_t);
typedef uint64_t(X86U_ABI* fn4)(uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t(X86U_ABI* fn5)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t(X86U_ABI* fn12)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                 uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

}  // namespace

// Returns 1 when the call was handled; *out is EAX.
extern "C" int x86_user32_special(x86_context* ctx, const char* module, const char* symbol,
                                  const uint32_t* a, uint32_t* out) {
  if (!ctx->mem.base || !module || !symbol || strncasecmp(module, "user32", 6) != 0) return 0;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_ctx != ctx) {
      g_ctx = ctx;
      g_class_proc.clear();
      g_hwnd_proc.clear();
      g_lparam_copies.clear();
      g_scratch = 0;
    }
  }
  const bool wide = symbol[strlen(symbol) - 1] == 'W';

  // ---- window classes ----
  const bool reg_ex = !strcmp(symbol, "RegisterClassExA") || !strcmp(symbol, "RegisterClassExW");
  const bool reg = !strcmp(symbol, "RegisterClassA") || !strcmp(symbol, "RegisterClassW");
  if (reg || reg_ex) {
    const uint32_t g = a[0];
    if (!g) { *out = 0; return 1; }
    // x86 WNDCLASS: style, proc, cls, wnd, inst, icon, cursor, brush, menu, name
    // x86 WNDCLASSEX: cbSize first, hIconSm last
    const uint32_t o = reg_ex ? 4 : 0;
    const uint32_t style = x86_mem_read32(ctx, g + o);
    const uint32_t proc = x86_mem_read32(ctx, g + o + 4);
    uint32_t f[8];
    for (int i = 0; i < 8; ++i) f[i] = x86_mem_read32(ctx, g + o + 8 + 4u * (uint32_t)i);
    const uint32_t icon_sm = reg_ex ? x86_mem_read32(ctx, g + 44) : 0;
    // x64 WNDCLASSEX: cbSize, style, proc@8, cls@16, wnd@20, inst@24, icon@32,
    // cursor@40, brush@48, menu@56, name@64, iconsm@72
    uint8_t h[80] = {};
    const uint32_t cb = 80;
    memcpy(h, &cb, 4);
    memcpy(h + 4, &style, 4);
    const uint64_t tramp = (uint64_t)(uintptr_t)&wndproc32_trampoline;
    memcpy(h + 8, &tramp, 8);
    memcpy(h + 16, &f[0], 4);
    memcpy(h + 20, &f[1], 4);
    const uint64_t inst = f[2], icon = f[3], cursor = f[4], brush = f[5];
    const uint64_t menu = f[6] < 0x10000 ? f[6] : hp(ctx, f[6]);
    const uint64_t name = f[7] < 0x10000 ? f[7] : hp(ctx, f[7]);
    const uint64_t ism = icon_sm;
    memcpy(h + 24, &inst, 8);
    memcpy(h + 32, &icon, 8);
    memcpy(h + 40, &cursor, 8);
    memcpy(h + 48, &brush, 8);
    memcpy(h + 56, &menu, 8);
    memcpy(h + 64, &name, 8);
    memcpy(h + 72, &ism, 8);
    fn1 fn = (fn1)host_fn(wide ? "RegisterClassExW" : "RegisterClassExA");
    const uint32_t atom = fn ? (uint32_t)(fn((uint64_t)(uintptr_t)h) & 0xFFFF) : 0;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      g_class_proc[guest_class_key(ctx, f[7], wide)] = proc;
      if (atom) g_class_proc["#" + std::to_string(atom)] = proc;
    }
    log(ctx, std::string("x86 user32: ") + symbol + " \"" + guest_class_key(ctx, f[7], wide) +
                 "\" -> 32-bit window procedure");
    *out = atom;
    return 1;
  }

  // ---- window creation: bind the class procedure before WM_NCCREATE ----
  if (!strcmp(symbol, "CreateWindowExA") || !strcmp(symbol, "CreateWindowExW")) {
    uint32_t proc = 0;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      auto it = g_class_proc.find(guest_class_key(ctx, a[1], wide));
      if (it != g_class_proc.end()) proc = it->second;
      g_creating_proc = proc;
    }
    uint64_t h[12];
    for (int i = 0; i < 12; ++i) h[i] = a[i];
    h[1] = a[1] < 0x10000 ? a[1] : hp(ctx, a[1]);
    h[2] = a[2] ? hp(ctx, a[2]) : 0;
    h[11] = a[11] ? hp(ctx, a[11]) : 0;  // lpParam: guest data
    fn12 fn = (fn12)host_fn(wide ? "CreateWindowExW" : "CreateWindowExA");
    const uint64_t hwnd = fn ? fn(h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8], h[9],
                                   h[10], h[11])
                             : 0;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (hwnd && proc) g_hwnd_proc[hwnd] = proc;
      g_creating_proc = 0;
    }
    if (hwnd > 0xFFFFFFFFull)
      log(ctx, "x86 user32: host window handle does not fit 32 bits");
    *out = (uint32_t)hwnd;
    return 1;
  }

  // ---- message pump ----
  const bool get = !strcmp(symbol, "GetMessageA") || !strcmp(symbol, "GetMessageW");
  const bool peek = !strcmp(symbol, "PeekMessageA") || !strcmp(symbol, "PeekMessageW");
  if (get || peek) {
    uint8_t h[48] = {};
    uint64_t r;
    if (get) {
      fn4 fn = (fn4)host_fn(symbol);
      r = fn ? fn((uint64_t)(uintptr_t)h, a[1], a[2], a[3]) : 0;
    } else {
      fn5 fn = (fn5)host_fn(symbol);
      r = fn ? fn((uint64_t)(uintptr_t)h, a[1], a[2], a[3], a[4]) : 0;
    }
    if (a[0] && (get || r)) msg_to_guest(ctx, h, a[0]);
    *out = (uint32_t)r;
    return 1;
  }
  if (!strcmp(symbol, "TranslateMessage") || !strcmp(symbol, "DispatchMessageA") ||
      !strcmp(symbol, "DispatchMessageW") || !strcmp(symbol, "IsDialogMessageA") ||
      !strcmp(symbol, "IsDialogMessageW")) {
    const bool dlg = !strncmp(symbol, "IsDialogMessage", 15);
    const uint32_t gm = dlg ? a[1] : a[0];
    if (!gm) { *out = 0; return 1; }
    uint8_t h[48];
    msg_to_host(ctx, gm, h);
    uint64_t r = 0;
    if (dlg) {
      typedef uint64_t(X86U_ABI * f2)(uint64_t, uint64_t);
      f2 fn = (f2)host_fn(symbol);
      r = fn ? fn(a[0], (uint64_t)(uintptr_t)h) : 0;
    } else {
      fn1 fn = (fn1)host_fn(symbol);
      r = fn ? fn((uint64_t)(uintptr_t)h) : 0;
    }
    *out = (uint32_t)r;
    return 1;
  }

  // ---- GetClassInfo(Ex): the x64 WNDCLASS would overrun the x86 buffer ----
  const bool gci = !strcmp(symbol, "GetClassInfoA") || !strcmp(symbol, "GetClassInfoW");
  const bool gcix = !strcmp(symbol, "GetClassInfoExA") || !strcmp(symbol, "GetClassInfoExW");
  if (gci || gcix) {
    // x64 WNDCLASS: style@0 proc@8 cls@16 wnd@20 inst@24 icon@32 cursor@40
    // brush@48 menu@56 name@64; WNDCLASSEX: cbSize@0 style@4, the rest at
    // the same offsets, iconsm@72.
    uint8_t h[80] = {};
    if (gcix) { const uint32_t cb = 80; memcpy(h, &cb, 4); }
    typedef uint64_t(X86U_ABI * f3)(uint64_t, uint64_t, uint64_t);
    f3 fn = (f3)host_fn(symbol);
    const uint64_t name = a[1] < 0x10000 ? a[1] : hp(ctx, a[1]);
    const uint64_t r = fn ? fn(a[0], name, (uint64_t)(uintptr_t)h) : 0;
    if (r && a[2]) {
      auto q = [&](int off) { uint64_t v; memcpy(&v, h + off, 8); return v; };
      auto d = [&](int off) { uint32_t v; memcpy(&v, h + off, 4); return v; };
      uint32_t proc = 0;
      {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_class_proc.find(guest_class_key(ctx, a[1], wide));
        if (it != g_class_proc.end()) proc = it->second;
      }
      // x86 WNDCLASS: style proc cls wnd inst icon cursor brush menu name (40);
      // WNDCLASSEX: cbSize first, iconsm last (48)
      const uint32_t g = a[2];
      const uint32_t o = gcix ? 4 : 0;
      if (gcix) x86_mem_write32(ctx, g, 48);
      x86_mem_write32(ctx, g + o + 0, d(gcix ? 4 : 0));
      x86_mem_write32(ctx, g + o + 4, proc);
      x86_mem_write32(ctx, g + o + 8, d(16));
      x86_mem_write32(ctx, g + o + 12, d(20));
      x86_mem_write32(ctx, g + o + 16, (uint32_t)q(24));
      x86_mem_write32(ctx, g + o + 20, (uint32_t)q(32));
      x86_mem_write32(ctx, g + o + 24, (uint32_t)q(40));
      x86_mem_write32(ctx, g + o + 28, (uint32_t)q(48));
      const uint64_t menu = q(56), cname = q(64);
      x86_mem_write32(ctx, g + o + 32, menu < 0x10000 ? (uint32_t)menu : to_guest_ptr(ctx, menu));
      x86_mem_write32(ctx, g + o + 36,
                      cname < 0x10000 ? (uint32_t)cname : (to_guest_ptr(ctx, cname) ? to_guest_ptr(ctx, cname) : a[1]));
      if (gcix) x86_mem_write32(ctx, g + 44, (uint32_t)q(72));
    }
    *out = gcix ? (uint32_t)(r & 0xFFFF) : (r ? 1u : 0u);
    return 1;
  }

  // ---- window procedure get / subclass (GWL_WNDPROC = -4) ----
  const bool gwl = !strcmp(symbol, "GetWindowLongA") || !strcmp(symbol, "GetWindowLongW") ||
                   !strcmp(symbol, "GetClassLongA") || !strcmp(symbol, "GetClassLongW");
  const bool swl = !strcmp(symbol, "SetWindowLongA") || !strcmp(symbol, "SetWindowLongW");
  const bool is_class = !strncmp(symbol, "GetClassLong", 12);
  if ((gwl || swl) && (int32_t)a[1] == (is_class ? -24 /*GCL_WNDPROC*/ : -4)) {
    std::lock_guard<std::mutex> lk(g_mu);
    uint32_t& p = g_hwnd_proc[a[0]];
    const uint32_t old = p;
    if (swl) p = a[2];
    *out = old;
    return 1;
  }

  // ---- CallWindowProc: the guest's previous procedure ----
  if (!strcmp(symbol, "CallWindowProcA") || !strcmp(symbol, "CallWindowProcW")) {
    const uint32_t args4[4] = {a[1], a[2], a[3], a[4]};
    if (a[0] >= 0x10000 && x86_page_mapped(ctx, a[0] >> X86_PAGE_SHIFT)) {
      *out = x86_call_guest(ctx, a[0], args4, 4);
    } else {
      fn4 fn = (fn4)host_fn(wide ? "DefWindowProcW" : "DefWindowProcA");
      *out = fn ? (uint32_t)fn(a[1], a[2], a[3], a[4]) : 0;
    }
    return 1;
  }

  // ---- DefWindowProc: hand back the host struct behind a guest copy ----
  if (!strcmp(symbol, "DefWindowProcA") || !strcmp(symbol, "DefWindowProcW")) {
    uint64_t lp = (uint64_t)(int64_t)(int32_t)a[3];
    {
      std::lock_guard<std::mutex> lk(g_mu);
      auto it = g_lparam_copies.find(a[3]);
      if (it != g_lparam_copies.end()) {
        if (a[1] == 0x0024) memcpy((void*)(uintptr_t)it->second, ctx->mem.base + a[3], 40);
        lp = it->second;
      } else if (a[3] >= 0x10000 && x86_page_mapped(ctx, a[3] >> X86_PAGE_SHIFT) &&
                 (a[1] == 0x000C /*WM_SETTEXT*/ || a[1] == 0x000D /*WM_GETTEXT*/)) {
        lp = hp(ctx, a[3]);
      } else {
        lp = a[3];
      }
    }
    fn4 fn = (fn4)host_fn(symbol);
    *out = fn ? (uint32_t)fn(a[0], a[1], a[2], lp) : 0;
    return 1;
  }
  return 0;
}
