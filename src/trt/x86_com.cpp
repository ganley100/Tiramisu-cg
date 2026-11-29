// tiramisu/src/trt/x86_com.cpp - see x86_com.h.
#include "x86_com.h"

#include "trt.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#if defined(_WIN32) && !defined(strncasecmp)
#define strncasecmp _strnicmp
#endif

extern "C" uint32_t trt_pe32_bind_dynamic(const char* module, const char* symbol,
                                          uint32_t ordinal, void* host_fn);
extern "C" void* trt_resolve_symbol(const char* module, const char* symbol);

namespace {

struct x86_com_guid { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; };
struct x86_com_method { const char* name; char ret; const char* args; };
struct x86_com_iface {
  const char* name;
  char code;
  const x86_com_method* methods;
  int count;
  x86_com_guid iid;
};

#include "x86_com_d3d9.inc"

constexpr int kIfaces = (int)(sizeof(k_x86_com_ifaces) / sizeof(k_x86_com_ifaces[0]));
constexpr uint32_t kProxyMagic = 0x4D4F4354u;  // "TCOM"
constexpr uint32_t E_POINTER_ = 0x80004003u;
constexpr uint32_t E_NOINTERFACE_ = 0x80004002u;
constexpr uint32_t D3DERR_INVALIDCALL_ = 0x8876086Cu;
constexpr uint32_t D3DLOCK_READONLY_ = 0x10u;
constexpr uint32_t D3DLOCK_DISCARD_ = 0x2000u;

#if defined(__x86_64__) && defined(__clang__)
#define X86_COM_ABI __attribute__((ms_abi))
#else
#define X86_COM_ABI
#endif

int iface_index(char code) {
  for (int i = 0; i < kIfaces; ++i)
    if (k_x86_com_ifaces[i].code == code) return i;
  return -1;
}

int method_slot(int iface, const char* name) {
  const x86_com_iface& I = k_x86_com_ifaces[iface];
  for (int s = 0; s < I.count; ++s)
    if (strcmp(I.methods[s].name, name) == 0) return s;
  return -1;
}

struct proxy {
  void* host;
  char code;
};

struct lock_shadow {
  uint32_t va = 0;      // guest shadow
  uint32_t cap = 0;     // bytes allocated
  uint32_t span = 0;    // bytes mirrored by the active lock
  uint8_t* host = nullptr;
  bool active = false;
  bool readonly = false;
};

struct trap_slot {
  int iface = -1;
  int slot = -1;
};

std::mutex g_mu;
x86_context* g_ctx = nullptr;
std::unordered_map<uint32_t, proxy> g_by_va;
std::unordered_map<void*, uint32_t> g_by_host;
std::unordered_map<uint64_t, lock_shadow> g_shadows;  // (host ptr ^ key)
std::vector<trap_slot> g_traps;                       // by trap index
// Trap VAs per interface, minted once (the trap table is process-wide).
std::vector<std::vector<uint32_t>> g_iface_traps(kIfaces);
// Guest vtable VA per interface for the current context.
std::vector<uint32_t> g_iface_vtbl(kIfaces, 0);
uint32_t g_shadow_bytes = 0;

void log(x86_context* ctx, const char* s) {
  if (ctx && ctx->log) ctx->log(s);
}

void bind_context(x86_context* ctx) {
  if (g_ctx == ctx) return;
  // A different guest address space: proxies and vtables of the old one are
  // meaningless here. Trap VAs stay (they are process-wide).
  g_ctx = ctx;
  g_by_va.clear();
  g_by_host.clear();
  g_shadows.clear();
  g_shadow_bytes = 0;
  std::fill(g_iface_vtbl.begin(), g_iface_vtbl.end(), 0u);
}

uint32_t guest_vtbl(x86_context* ctx, int iface) {
  if (g_iface_vtbl[(size_t)iface]) return g_iface_vtbl[(size_t)iface];
  const x86_com_iface& I = k_x86_com_ifaces[iface];
  std::vector<uint32_t>& traps = g_iface_traps[(size_t)iface];
  if (traps.empty()) {
    traps.resize((size_t)I.count, 0);
    for (int s = 0; s < I.count; ++s) {
      char sym[96];
      snprintf(sym, sizeof(sym), "%s::%s", I.name, I.methods[s].name);
      // host_fn is unused for COM traps (x86_com_dispatch owns them) but
      // must be non-null so the loader treats the binding as resolved.
      const uint32_t va = trt_pe32_bind_dynamic("com32", sym, 0, (void*)&kProxyMagic);
      traps[(size_t)s] = va;
      if (va) {
        const int idx = (int)((va - 0xF0000000u) / 4u);
        if (idx >= 0) {
          if ((size_t)idx >= g_traps.size()) g_traps.resize((size_t)idx + 1);
          g_traps[(size_t)idx] = {iface, s};
        }
      }
    }
  }
  const uint32_t vt = x86_guest_alloc(ctx, (uint32_t)I.count * 4u, 1);
  if (!vt) return 0;
  for (int s = 0; s < I.count; ++s)
    x86_mem_write32(ctx, vt + (uint32_t)s * 4u, traps[(size_t)s]);
  g_iface_vtbl[(size_t)iface] = vt;
  return vt;
}

uint64_t call_host(void* fn, const uint64_t* a, int n) {
  typedef uint64_t(X86_COM_ABI * g)(...);
  g f = (g)fn;
  switch (n) {
    case 1: return f(a[0]);
    case 2: return f(a[0], a[1]);
    case 3: return f(a[0], a[1], a[2]);
    case 4: return f(a[0], a[1], a[2], a[3]);
    case 5: return f(a[0], a[1], a[2], a[3], a[4]);
    case 6: return f(a[0], a[1], a[2], a[3], a[4], a[5]);
    case 7: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    case 8: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    case 9: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
    case 10: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
    case 11: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]);
    case 12: return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
    default: return D3DERR_INVALIDCALL_;
  }
}

void* host_method(void* host, int slot) {
  void** vt = *(void***)host;
  return vt[slot];
}

// Calls a host method by name on `host` of interface `iface` with up to 3
// extra pointer/int args. Returns the HRESULT (or ~0u when absent).
uint32_t call_named(void* host, int iface, const char* name, uint64_t a1 = 0,
                    uint64_t a2 = 0, int extra = 0) {
  const int s = method_slot(iface, name);
  if (s < 0) return ~0u;
  uint64_t a[3] = {(uint64_t)(uintptr_t)host, a1, a2};
  return (uint32_t)call_host(host_method(host, s), a, 1 + extra);
}

char resolve_dynamic_code(void* host) {
  // IDirect3DResource9::GetType (slot 10) names the concrete interface.
  const int base = iface_index('A');
  const uint32_t t = call_named(host, base, "GetType");
  switch (t) {
    case 1: return 'S';
    case 2: return 'U';
    case 3: return 'T';
    case 4: return 'V';
    case 5: return 'C';
    case 6: return 'B';
    case 7: return 'I';
    default: return 'A';
  }
}

uint64_t shadow_key(void* host, uint32_t sub) {
  return ((uint64_t)(uintptr_t)host << 8) ^ (uint64_t)(sub & 0xFFu);
}

uint32_t wrap_locked(x86_context* ctx, void* host, char code, bool fresh) {
  if (!host) return 0;
  auto it = g_by_host.find(host);
  if (it != g_by_host.end()) {
    proxy& p = g_by_va[it->second];
    if (!fresh || code == 'A' || p.code == code) return it->second;
    // The host recycled this address for a new object of another type.
    p.code = code;
    const int idx = iface_index(code);
    if (idx >= 0) x86_mem_write32(ctx, it->second, guest_vtbl(ctx, idx));
    return it->second;
  }
  if (code == 'A') code = resolve_dynamic_code(host);
  const int idx = iface_index(code);
  if (idx < 0) return 0;
  const uint32_t vt = guest_vtbl(ctx, idx);
  const uint32_t va = vt ? x86_guest_alloc(ctx, 8, 1) : 0;
  if (!va) {
    log(ctx, "x86 com: guest heap exhausted - cannot hand a COM object to the game");
    return 0;
  }
  x86_mem_write32(ctx, va, vt);
  x86_mem_write32(ctx, va + 4, kProxyMagic);
  g_by_va[va] = {host, code};
  g_by_host[host] = va;
  return va;
}

void* unwrap_locked(uint32_t va) {
  if (!va) return nullptr;
  auto it = g_by_va.find(va);
  return it == g_by_va.end() ? nullptr : it->second.host;
}

void forget_locked(x86_context* ctx, uint32_t va) {
  auto it = g_by_va.find(va);
  if (it == g_by_va.end()) return;
  void* host = it->second.host;
  // shadows of this object: keys share the object's address in the high bits
  for (auto s = g_shadows.begin(); s != g_shadows.end();) {
    if ((s->first ^ (s->first & 0xFFu)) == ((uint64_t)(uintptr_t)host << 8)) {
      if (s->second.va) x86_guest_free(ctx, s->second.va);
      g_shadow_bytes -= s->second.cap;
      s = g_shadows.erase(s);
    } else {
      ++s;
    }
  }
  g_by_host.erase(host);
  x86_guest_free(ctx, va);
  g_by_va.erase(it);
}

// ---- argument recipes ----
struct arg_spec {
  char kind;
  char ocode;
};

int parse_recipe(const char* s, arg_spec* out, int cap) {
  int n = 0;
  for (; *s && n < cap; ++s) {
    if (*s == 'o') {
      out[n++] = {'o', s[1]};
      if (s[1]) ++s;
    } else {
      out[n++] = {*s, 0};
    }
  }
  return n;
}

// Bytes of one row of `w` pixels in D3DFORMAT `fmt` (block formats: one row
// of 4x4 blocks).
uint32_t row_bytes(uint32_t w, uint32_t fmt) {
  switch (fmt) {
    case 28: case 50: case 41: return w;                         // A8, L8, P8
    case 23: case 24: case 25: case 26: case 51: case 80: case 81:
    case 75: case 70: case 77: return w * 2;                     // 16-bit
    case 20: return w * 3;                                       // R8G8B8
    case 36: case 113: return w * 8;                             // A16B16G16R16(F)
    case 116: return w * 16;                                     // A32B32G32R32F
    case 114: return w * 2;                                      // R16F
    case 115: return w * 4;                                      // G16R16F
    case 0x31545844u: case 0x31495441u: return ((w + 3) / 4) * 8;   // DXT1, ATI1
    case 0x32545844u: case 0x33545844u: case 0x34545844u:
    case 0x35545844u: case 0x32495441u: return ((w + 3) / 4) * 16;  // DXT2-5, ATI2
    default: return w * 4;
  }
}

bool is_block(uint32_t fmt) {
  return fmt == 0x31545844u || fmt == 0x32545844u || fmt == 0x33545844u ||
         fmt == 0x34545844u || fmt == 0x35545844u || fmt == 0x31495441u ||
         fmt == 0x32495441u;
}

uint32_t present_shadow(x86_context* ctx, void* host, uint32_t sub, uint8_t* bits,
                        uint32_t span, uint32_t flags) {
  if (!bits || !span) return 0;
  uint8_t* base = ctx->mem.base;
  if (base && bits >= base && bits + span <= base + 0x100000000ull)
    return (uint32_t)(bits - base);  // already inside the guest window
  lock_shadow& sh = g_shadows[shadow_key(host, sub)];
  if (sh.cap < span) {
    if (sh.va) {
      x86_guest_free(ctx, sh.va);
      g_shadow_bytes -= sh.cap;
    }
    sh.va = x86_guest_alloc(ctx, span, 0);
    sh.cap = sh.va ? span : 0;
    g_shadow_bytes += sh.cap;
  }
  if (!sh.va) {
    log(ctx, "x86 com: no guest memory for a lock shadow");
    return 0;
  }
  sh.host = bits;
  sh.span = span;
  sh.active = true;
  sh.readonly = (flags & D3DLOCK_READONLY_) != 0;
  if (!(flags & D3DLOCK_DISCARD_)) memcpy(base + sh.va, bits, span);
  return sh.va;
}

void flush_shadow(x86_context* ctx, void* host, uint32_t sub) {
  auto it = g_shadows.find(shadow_key(host, sub));
  if (it == g_shadows.end() || !it->second.active) return;
  lock_shadow& sh = it->second;
  if (!sh.readonly && sh.host) memcpy(sh.host, ctx->mem.base + sh.va, sh.span);
  sh.active = false;
}

// The subresource a Lock/Unlock names, from its interface and arguments.
uint32_t lock_sub(char code, const uint32_t* args, bool unlock) {
  switch (code) {
    case 'T': case 'V': return args[0] & 0x3Fu;                        // level
    case 'C': return ((args[0] & 3u) << 6 | (args[1] & 0x3Fu)) & 0xFFu;  // face, level
    default: (void)unlock; return 0;
  }
}

// Span of a locked rect/box in bytes, from the object's description.
uint32_t rect_span(void* host, int iface, char code, const uint32_t* args,
                   x86_context* ctx, int32_t pitch, int32_t slice, uint32_t rect_va,
                   bool box) {
  uint32_t desc[8] = {};
  uint32_t hr;
  if (code == 'T' || code == 'C' || code == 'V')
    hr = call_named(host, iface, "GetLevelDesc", code == 'C' ? args[1] : args[0],
                    (uint64_t)(uintptr_t)desc, 2);
  else
    hr = call_named(host, iface, "GetDesc", (uint64_t)(uintptr_t)desc, 0, 1);
  if (hr != 0) return 0;
  const uint32_t fmt = desc[0];
  // D3DSURFACE_DESC: Width +24, Height +28; D3DVOLUME_DESC: Width +16,
  // Height +20, Depth +24.
  uint32_t W = box ? desc[4] : desc[6];
  uint32_t H = box ? desc[5] : desc[7];
  uint32_t D = box ? desc[6] : 1;
  uint32_t left = 0, top = 0, right = W, bottom = H, front = 0, back = D;
  if (rect_va) {
    uint32_t r[6] = {};
    for (int i = 0; i < (box ? 6 : 4); ++i) r[i] = x86_mem_read32(ctx, rect_va + 4u * (uint32_t)i);
    left = r[0]; top = r[1]; right = r[2]; bottom = r[3];
    if (box) { front = r[4]; back = r[5]; }
  }
  if (right > W || left >= right || bottom > H || top >= bottom || back > D || front >= back)
    return 0;
  uint32_t rows = bottom - top;
  if (is_block(fmt)) rows = (rows + 3) / 4;
  const uint32_t rb = row_bytes(W - left, fmt);
  uint64_t span = (uint64_t)(rows - 1) * (uint32_t)(pitch > 0 ? pitch : 0) + rb;
  if (box) span += (uint64_t)(back - front - 1) * (uint32_t)(slice > 0 ? slice : 0);
  return span > 0x40000000ull ? 0 : (uint32_t)span;
}

const uint8_t kIIDUnknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};

char code_for_iid(x86_context* ctx, uint32_t iid_va, char self_code) {
  uint8_t g[16];
  for (int i = 0; i < 16; ++i) g[i] = x86_mem_read8(ctx, iid_va + (uint32_t)i);
  if (memcmp(g, kIIDUnknown, 16) == 0) return self_code;
  for (int i = 0; i < kIfaces; ++i) {
    const x86_com_guid& G = k_x86_com_ifaces[i].iid;
    uint8_t b[16];
    memcpy(b, &G.d1, 4);
    memcpy(b + 4, &G.d2, 2);
    memcpy(b + 6, &G.d3, 2);
    memcpy(b + 8, G.d4, 8);
    if (memcmp(g, b, 16) == 0) return k_x86_com_ifaces[i].code;
  }
  // IDirect3DResource9 {05EEC05D-8F7D-4362-B999-D1BAF357C704}
  static const uint8_t kRes[16] = {0x5D, 0xC0, 0xEE, 0x05, 0x7D, 0x8F, 0x62, 0x43,
                                   0xB9, 0x99, 0xD1, 0xBA, 0xF3, 0x57, 0xC7, 0x04};
  if (memcmp(g, kRes, 16) == 0) return 'A';
  return self_code;
}

}  // namespace

extern "C" uint32_t x86_com_wrap(x86_context* ctx, void* host, char code) {
  std::lock_guard<std::mutex> lk(g_mu);
  bind_context(ctx);
  return wrap_locked(ctx, host, code, true);
}

extern "C" void* x86_com_unwrap(x86_context* ctx, uint32_t guest) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (g_ctx != ctx) return nullptr;
  return unwrap_locked(guest);
}

extern "C" int x86_com_is_trap(int trap_index) {
  std::lock_guard<std::mutex> lk(g_mu);
  return trap_index >= 0 && (size_t)trap_index < g_traps.size() &&
         g_traps[(size_t)trap_index].iface >= 0;
}

extern "C" void x86_com_reset(void) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_ctx = nullptr;
  bind_context(nullptr);
}

extern "C" void x86_com_stats(uint32_t* proxies, uint32_t* shadow_bytes) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (proxies) *proxies = (uint32_t)g_by_va.size();
  if (shadow_bytes) *shadow_bytes = g_shadow_bytes;
}

extern "C" uint32_t x86_com_dispatch(x86_context* ctx, int trap_index, int* out_nargs) {
  std::unique_lock<std::mutex> lk(g_mu);
  bind_context(ctx);
  const trap_slot ts = g_traps[(size_t)trap_index];
  const x86_com_iface& I = k_x86_com_ifaces[ts.iface];
  const x86_com_method& M = I.methods[ts.slot];
  arg_spec spec[12];
  const int n = parse_recipe(M.args, spec, 11);
  *out_nargs = 1 + n;

  const uint32_t esp = ctx->regs.esp + 4;  // past the return address
  const uint32_t self_va = x86_mem_read32(ctx, esp);
  uint32_t g[12] = {};
  for (int i = 0; i < n; ++i) g[i] = x86_mem_read32(ctx, esp + 4u + 4u * (uint32_t)i);

  auto pit = g_by_va.find(self_va);
  if (pit == g_by_va.end()) {
    char b[192];
    snprintf(b, sizeof(b), "x86 com: %s::%s called on 0x%08X, which is not a COM object",
             I.name, M.name, self_va);
    log(ctx, b);
    return E_POINTER_;
  }
  void* host = pit->second.host;
  const char self_code = pit->second.code;
  uint8_t* base = ctx->mem.base;
  auto hp = [&](uint32_t va) -> uint64_t {
    return va ? (uint64_t)(uintptr_t)(base + va) : 0;
  };

  // Unlock: write the guest's shadow back before the host unlocks.
  const bool is_unlock = !strcmp(M.name, "UnlockRect") || !strcmp(M.name, "UnlockBox") ||
                         !strcmp(M.name, "Unlock");
  if (is_unlock) flush_shadow(ctx, host, lock_sub(I.code, g, true));

  uint64_t a[12] = {};
  a[0] = (uint64_t)(uintptr_t)host;
  void* out_obj[12] = {};
  uint8_t pp_host[12][64];  // P / K / L / X temporaries
  uint64_t out_u64[12] = {};
  std::vector<void*> res_array;
  int iid_arg = -1;
  for (int i = 0; i < n; ++i) {
    const uint32_t v = g[i];
    switch (spec[i].kind) {
      case 'i': case 'f': a[1 + i] = v; break;
      case 'p': a[1 + i] = hp(v); if (iid_arg < 0) iid_arg = i; break;
      case 'c': {
        void* h = unwrap_locked(v);
        if (v && !h) {
          char b[192];
          snprintf(b, sizeof(b), "x86 com: %s::%s arg %d (0x%08X) is not a COM object - passed as NULL",
                   I.name, M.name, i + 1, v);
          log(ctx, b);
        }
        a[1 + i] = (uint64_t)(uintptr_t)h;
        break;
      }
      case 'o': case 'q':
        a[1 + i] = v ? (uint64_t)(uintptr_t)&out_obj[i] : 0;
        break;
      case 'n':
        if (v) x86_mem_write32(ctx, v, 0);
        a[1 + i] = 0;
        break;
      case 'P': {
        if (!v) { a[1 + i] = 0; break; }
        uint8_t* h = pp_host[i];
        memset(h, 0, 64);
        // x86: 14 dwords, hDeviceWindow is dword 7. x64: dwords 0-6, pad,
        // hDeviceWindow (8 bytes) at +32, dwords 8-13 at +40.
        for (int k = 0; k < 7; ++k) {
          const uint32_t d = x86_mem_read32(ctx, v + 4u * (uint32_t)k);
          memcpy(h + 4 * k, &d, 4);
        }
        const uint64_t hwnd = x86_mem_read32(ctx, v + 28);
        memcpy(h + 32, &hwnd, 8);
        for (int k = 8; k < 14; ++k) {
          const uint32_t d = x86_mem_read32(ctx, v + 4u * (uint32_t)k);
          memcpy(h + 40 + 4 * (k - 8), &d, 4);
        }
        a[1 + i] = (uint64_t)(uintptr_t)h;
        break;
      }
      case 'K': case 'L': case 'X':
        memset(pp_host[i], 0, 64);
        a[1 + i] = v ? (uint64_t)(uintptr_t)pp_host[i] : 0;
        break;
      case 'B': case 'H':
        a[1 + i] = v ? (uint64_t)(uintptr_t)&out_u64[i] : 0;
        break;
      case 'R': {
        const uint32_t count = (i + 1 < n) ? g[i + 1] : 0;
        res_array.assign(count < 4096 ? count : 0, nullptr);
        for (uint32_t k = 0; k < res_array.size(); ++k)
          res_array[k] = unwrap_locked(x86_mem_read32(ctx, v + 4u * k));
        a[1 + i] = res_array.empty() ? 0 : (uint64_t)(uintptr_t)res_array.data();
        break;
      }
      default: a[1 + i] = v; break;
    }
  }

  void* fn = host_method(host, ts.slot);
  // Host methods run without the bridge lock: they may call back into
  // allocation paths, and objects are only looked up again afterwards.
  lk.unlock();
  uint32_t hr;
  if (M.ret == 'f') {
    typedef float(X86_COM_ABI * ffn)(void*);
    const float f = ((ffn)fn)(host);
    ctx->regs.fpu_top = (ctx->regs.fpu_top - 1 + 8) & 7;
    ctx->regs.fpu[ctx->regs.fpu_top] = f;
    ctx->regs.fpu_tags[ctx->regs.fpu_top] = 0;
    hr = 0;
  } else if (n >= 1 && spec[0].kind == 'f') {
    // a float in the first register slot travels in XMM1, not RDX
    float f;
    memcpy(&f, &g[0], 4);
    typedef uint32_t(X86_COM_ABI * f1)(void*, float, uint64_t, uint64_t);
    hr = ((f1)fn)(host, f, a[2], a[3]);
  } else {
    hr = (uint32_t)call_host(fn, a, 1 + n);
  }
  lk.lock();
  bind_context(ctx);

  // ---- results back into guest terms ----
  for (int i = 0; i < n; ++i) {
    const uint32_t v = g[i];
    if (!v) continue;
    switch (spec[i].kind) {
      case 'o':
        x86_mem_write32(ctx, v, out_obj[i] ? wrap_locked(ctx, out_obj[i], spec[i].ocode, true) : 0);
        break;
      case 'q': {
        const char c = (iid_arg >= 0 && g[iid_arg]) ? code_for_iid(ctx, g[iid_arg], self_code) : self_code;
        x86_mem_write32(ctx, v, out_obj[i] ? wrap_locked(ctx, out_obj[i], c, false) : 0);
        if (!out_obj[i] && hr == 0) hr = E_NOINTERFACE_;
        break;
      }
      case 'P': {
        const uint8_t* h = pp_host[i];
        for (int k = 0; k < 7; ++k) { uint32_t d; memcpy(&d, h + 4 * k, 4); x86_mem_write32(ctx, v + 4u * (uint32_t)k, d); }
        uint64_t hwnd; memcpy(&hwnd, h + 32, 8);
        x86_mem_write32(ctx, v + 28, (uint32_t)hwnd);
        for (int k = 8; k < 14; ++k) { uint32_t d; memcpy(&d, h + 40 + 4 * (k - 8), 4); x86_mem_write32(ctx, v + 4u * (uint32_t)k, d); }
        break;
      }
      case 'K': {
        // x64 {Adapter, DeviceType, (pad) hFocusWindow @8, BehaviorFlags @16}
        const uint8_t* h = pp_host[i];
        uint32_t ad, dt, fl; uint64_t hw;
        memcpy(&ad, h, 4); memcpy(&dt, h + 4, 4); memcpy(&hw, h + 8, 8); memcpy(&fl, h + 16, 4);
        x86_mem_write32(ctx, v, ad); x86_mem_write32(ctx, v + 4, dt);
        x86_mem_write32(ctx, v + 8, (uint32_t)hw); x86_mem_write32(ctx, v + 12, fl);
        break;
      }
      case 'H':
        x86_mem_write32(ctx, v, (uint32_t)out_u64[i]);
        break;
      case 'L': case 'X': {
        if (hr != 0) break;
        const uint8_t* h = pp_host[i];
        int32_t pitch, slice = 0; uint8_t* bits;
        memcpy(&pitch, h, 4);
        if (spec[i].kind == 'X') { memcpy(&slice, h + 4, 4); }
        memcpy(&bits, h + 8, 8);
        // the rect/box pointer follows the out struct; flags follow it
        const uint32_t rect_va = (i + 1 < n) ? g[i + 1] : 0;
        const uint32_t flags = (i + 2 < n) ? g[i + 2] : 0;
        const uint32_t span = rect_span(host, ts.iface, I.code, g, ctx, pitch, slice, rect_va,
                                        spec[i].kind == 'X');
        const uint32_t gva = present_shadow(ctx, host, lock_sub(I.code, g, false), bits, span, flags);
        x86_mem_write32(ctx, v, (uint32_t)pitch);
        if (spec[i].kind == 'X') {
          x86_mem_write32(ctx, v + 4, (uint32_t)slice);
          x86_mem_write32(ctx, v + 8, gva);
        } else {
          x86_mem_write32(ctx, v + 4, gva);
        }
        if (!gva && bits) hr = D3DERR_INVALIDCALL_;
        break;
      }
      case 'B': {
        if (hr != 0) break;
        // Lock(OffsetToLock, SizeToLock, ppbData, Flags)
        uint32_t size = g[1];
        if (!size) {
          uint32_t desc[6] = {};
          if (call_named(host, ts.iface, "GetDesc", (uint64_t)(uintptr_t)desc, 0, 1) == 0 &&
              desc[4] > g[0])
            size = desc[4] - g[0];
        }
        const uint32_t gva = present_shadow(ctx, host, 0, (uint8_t*)(uintptr_t)out_u64[i], size, g[3]);
        x86_mem_write32(ctx, v, gva);
        if (!gva && out_u64[i]) hr = D3DERR_INVALIDCALL_;
        break;
      }
      default: break;
    }
  }
  // Release to zero: the host object is gone, so is its proxy.
  if (ts.slot == 2 && hr == 0) forget_locked(ctx, self_va);
  return hr;
}

namespace {
// COM factories whose interfaces the 32-bit bridge does not describe yet.
// Their 64-bit bridges would write a 64-bit object pointer into the game's
// 32-bit out-parameter; the game then calls through the truncated pointer and
// the whole app dies. Until each is bridged they fail cleanly, the way a PC
// without that component would, so games fall back (SDL: DirectDraw -> GDI;
// no DirectSound -> no sound). {module prefix, symbol, stack args, out-param
// index (-1: returns the object), failure HRESULT}
struct com_factory_gap {
  const char* module;
  const char* symbol;
  int nargs;
  int out_arg;
  uint32_t hr;
};
const com_factory_gap k_factory_gaps[] = {
    {"ddraw", "DirectDrawCreate", 3, 1, 0x80004001u},        // E_NOTIMPL
    {"ddraw", "DirectDrawCreateEx", 4, 1, 0x80004001u},
    {"ddraw", "DirectDrawCreateClipper", 3, 1, 0x80004001u},
    {"dsound", "DirectSoundCreate", 3, 1, 0x88780078u},      // DSERR_NODRIVER
    {"dsound", "DirectSoundCreate8", 3, 1, 0x88780078u},
    {"dsound", "DirectSoundCaptureCreate", 3, 1, 0x88780078u},
    {"dsound", "DirectSoundCaptureCreate8", 3, 1, 0x88780078u},
    {"dsound", "DirectSoundFullDuplexCreate", 10, 8, 0x88780078u},
    {"dinput8", "DirectInput8Create", 5, 3, 0x80040154u},    // REGDB_E_CLASSNOTREG
    {"dinput", "DirectInputCreateA", 4, 2, 0x80040154u},
    {"dinput", "DirectInputCreateW", 4, 2, 0x80040154u},
    {"dinput", "DirectInputCreateEx", 5, 3, 0x80040154u},
    {"d3d8", "Direct3DCreate8", 1, -1, 0},
    {"xaudio2", "XAudio2Create", 3, 0, 0x88960001u},         // XAUDIO2_E_INVALID_CALL
    {"ole32", "CoCreateInstance", 5, 4, 0x80040154u},
    {"combase", "CoCreateInstance", 5, 4, 0x80040154u},
    {"ole32", "CoGetClassObject", 5, 4, 0x80040154u},
};

bool module_is(const char* module, const char* prefix) {
  const size_t n = strlen(prefix);
  if (strncasecmp(module, prefix, n) != 0) return false;
  // "dinput8.dll" must not match "dinput"; "xaudio2_9.dll" matches "xaudio2"
  const char c = module[n];
  if (c == 0 || c == '.') return true;
  return !strcmp(prefix, "xaudio2") && c == '_';
}
}  // namespace

extern "C" int x86_com_special_import(x86_context* ctx, const char* module,
                                      const char* symbol, const uint32_t* args,
                                      uint32_t* out, int* out_nargs) {
  if (!module || !symbol) return 0;
  for (const auto& g : k_factory_gaps) {
    if (strcmp(symbol, g.symbol) != 0 || !module_is(module, g.module)) continue;
    if (g.out_arg >= 0 && args[g.out_arg]) x86_mem_write32(ctx, args[g.out_arg], 0);
    *out = g.hr;
    *out_nargs = g.nargs;
    char b[192];
    snprintf(b, sizeof(b),
             "x86 com: %s!%s is not bridged for 32-bit games yet - failed cleanly (0x%08X)",
             module, symbol, g.hr);
    log(ctx, b);
    return 1;
  }
  const bool d3d9 = !strncasecmp(module, "d3d9", 4) && (module[4] == 0 || module[4] == '.');
  if (!d3d9) return 0;
  if (!strcmp(symbol, "Direct3DCreate9")) {
    typedef void*(X86_COM_ABI * fn_t)(uint32_t);
    fn_t fn = (fn_t)trt_resolve_symbol("d3d9.dll", "Direct3DCreate9");
    void* h = fn ? fn(args[0]) : nullptr;
    *out = x86_com_wrap(ctx, h, '9');
    *out_nargs = 1;
    return 1;
  }
  if (!strcmp(symbol, "Direct3DCreate9Ex")) {
    typedef uint32_t(X86_COM_ABI * fn_t)(uint32_t, void**);
    fn_t fn = (fn_t)trt_resolve_symbol("d3d9.dll", "Direct3DCreate9Ex");
    void* h = nullptr;
    const uint32_t hr = fn ? fn(args[0], &h) : 0x80004001u;
    if (args[1]) x86_mem_write32(ctx, args[1], h ? x86_com_wrap(ctx, h, 'E') : 0);
    *out = hr;
    *out_nargs = 2;
    return 1;
  }
  return 0;
}
