// tests/test_x86_com.cpp
// The 32-bit COM bridge (src/trt/x86_com.cpp): a 32-bit guest creates a D3D9
// device, buffers and textures through guest vtables, and every call goes
// through the interpreter's real trap path (x86_step -> x86_trap_dispatch ->
// x86_com_dispatch). Lock memory comes from a HOST buffer outside the guest's
// 4 GB window, so the shadow copy (lock -> guest, unlock -> host) is what the
// test proves.
#include "../src/trt/x86_cpu.h"
#include "../src/trt/x86_com.h"
#include "../src/trt/bridge_d3d9.h"
#include "../src/trt/trt.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <sys/mman.h>

extern "C" uint32_t trt_pe32_bind_dynamic(const char* module, const char* symbol,
                                          uint32_t ordinal, void* host_fn);
extern "C" void* trt_resolve_symbol(const char* module, const char* symbol);

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("  PASS %s\n", msg); } \
    else { printf("  FAIL %s\n", msg); ++g_fail; } \
} while (0)

namespace {

void* be_alloc(size_t bytes, u64) {
  void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : p;
}
int be_protect(void*, size_t, unsigned) { return 0; }
void be_release(void* p, size_t n) { munmap(p, n); }
void be_log(const char* s) { printf("    log: %s\n", s); }

// Host-side "GPU" memory, deliberately outside the guest window.
uint8_t g_host_mem[8][4096];
uint32_t g_next = 1;
uint32_t g_unlocks = 0;
d3d9_handle hk_create_tex(u32, u32, u32, u32, u32, void*) { return g_next++; }
d3d9_handle hk_create_buf(u32, u32, void*) { return g_next++; }
void* hk_lock(d3d9_handle h, u32, u32 off, u32, void*) { return g_host_mem[h & 7] + off; }
void hk_unlock(d3d9_handle, void*) { ++g_unlocks; }
uint32_t g_presents = 0;
void hk_present(void*) { ++g_presents; }

constexpr uint32_t kRet = 0x00011000;  // HLT: where guest calls "return" to

x86_context g_ctx;

// Calls guest function `fn` (a trap VA) the stdcall way, through x86_step.
uint32_t gcall(uint32_t fn, std::initializer_list<uint32_t> args, bool* stack_ok = nullptr) {
  x86_context* c = &g_ctx;
  const uint32_t sp0 = c->regs.esp;
  const uint32_t* a = args.begin();
  for (int i = (int)args.size() - 1; i >= 0; --i) {
    c->regs.esp -= 4;
    x86_mem_write32(c, c->regs.esp, a[i]);
  }
  c->regs.esp -= 4;
  x86_mem_write32(c, c->regs.esp, kRet);
  c->regs.eip = fn;
  c->running = 1;
  x86_step(c);
  if (stack_ok) *stack_ok = c->regs.esp == sp0 && c->regs.eip == kRet;
  c->regs.esp = sp0;
  return c->regs.eax;
}

uint32_t vslot(uint32_t obj, int slot) {
  return x86_mem_read32(&g_ctx, x86_mem_read32(&g_ctx, obj) + 4u * (uint32_t)slot);
}

}  // namespace

int main() {
  printf("tiramisu 32-bit COM bridge (D3D9) test\n");
  trt_backend be{&be_alloc, &be_protect, &be_release, &be_log, nullptr};
  trt_bridge_boot(&be);
  trt_bridge_register_d3d9();
  d3d9_hooks hk;
  memset(&hk, 0, sizeof(hk));
  hk.width = 1280;
  hk.height = 720;
  hk.create_tex = &hk_create_tex;
  hk.create_buf = &hk_create_buf;
  hk.lock = &hk_lock;
  hk.unlock = &hk_unlock;
  hk.present = &hk_present;
  trt_d3d9_set_hooks(&hk);

  x86_context* c = &g_ctx;
  memset(c, 0, sizeof(*c));
  x86_cpu_init(c);
  c->log = &be_log;
  x86_mem_commit(c, 0x00010000, 0x2000);
  x86_mem_commit(c, 0x00100000, 0x10000);
  x86_mem_write8(c, kRet, 0xF4);
  c->regs.esp = 0x0010F000;
  c->insn_limit = 1000000;
  c->running = 1;

  void* host_create = trt_resolve_symbol("d3d9.dll", "Direct3DCreate9");
  CHECK(host_create != nullptr, "d3d9!Direct3DCreate9 resolves on the host");
  const uint32_t create9 = trt_pe32_bind_dynamic("d3d9.dll", "Direct3DCreate9", 0, host_create);

  bool st = false;
  const uint32_t d3d = gcall(create9, {32}, &st);
  CHECK(d3d != 0, "Direct3DCreate9 returns a 32-bit guest object");
  CHECK(st, "Direct3DCreate9 pops its argument (stdcall)");
  CHECK(x86_mem_read32(c, d3d + 4) == 0x4D4F4354u, "the object is a COM proxy in guest memory");

  const uint32_t adapters = gcall(vslot(d3d, 4), {d3d}, &st);  // GetAdapterCount
  CHECK(adapters >= 1 && st, "IDirect3D9::GetAdapterCount through the guest vtable");

  // CreateDevice(adapter, HAL, hwnd, flags, pp, &dev) with the 56-byte
  // x86 D3DPRESENT_PARAMETERS
  const uint32_t pp = 0x00010400, out = 0x00010500;
  for (uint32_t i = 0; i < 14; ++i) x86_mem_write32(c, pp + 4 * i, 0);
  x86_mem_write32(c, pp + 0, 0);       // BackBufferWidth 0 -> filled in
  x86_mem_write32(c, pp + 8, 21);      // X8R8G8B8... (A8R8G8B8 = 21)
  x86_mem_write32(c, pp + 28, 0x1234); // hDeviceWindow (32-bit)
  x86_mem_write32(c, pp + 32, 1);      // Windowed
  x86_mem_write32(c, out, 0);
  const uint32_t hr_dev = gcall(vslot(d3d, 16), {d3d, 0, 1, 0x1234, 0x40, pp, out}, &st);
  const uint32_t dev = x86_mem_read32(c, out);
  CHECK(hr_dev == 0 && dev != 0 && st, "IDirect3D9::CreateDevice -> device proxy (7 slots popped)");
  CHECK(x86_mem_read32(c, pp + 28) == 0x1234 && x86_mem_read32(c, pp + 32) == 1,
        "D3DPRESENT_PARAMETERS round-trips with the x86 layout (hwnd, Windowed)");

  // device QueryInterface(IID_IUnknown) -> the same proxy, AddRef'd
  const uint32_t iid = 0x00010600;
  const uint8_t unk[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
  for (int i = 0; i < 16; ++i) x86_mem_write8(c, iid + (uint32_t)i, unk[i]);
  const uint32_t qhr = gcall(vslot(dev, 0), {dev, iid, out}, &st);
  CHECK(qhr == 0 && x86_mem_read32(c, out) == dev && st, "QueryInterface(IUnknown) keeps object identity");

  // vertex buffer: CreateVertexBuffer(len, usage, fvf, pool, &vb, NULL)
  const uint32_t hr_vb = gcall(vslot(dev, 26), {dev, 256, 0, 0x2, 1, out, 0}, &st);
  const uint32_t vb = x86_mem_read32(c, out);
  CHECK(hr_vb == 0 && vb && st, "CreateVertexBuffer -> vertex buffer proxy");
  // GetDesc (slot 13): Size at +16
  const uint32_t desc = 0x00010700;
  gcall(vslot(vb, 13), {vb, desc}, &st);
  CHECK(x86_mem_read32(c, desc + 16) == 256 && x86_mem_read32(c, desc + 20) == 0x2,
        "IDirect3DVertexBuffer9::GetDesc (slot 13) reports Size and FVF");
  // Lock(0, 0, &p, 0): pointer must be a guest VA
  const uint32_t lhr = gcall(vslot(vb, 11), {vb, 0, 0, out, 0}, &st);
  const uint32_t pv = x86_mem_read32(c, out);
  CHECK(lhr == 0 && pv >= 0x10000 && st, "vertex buffer Lock hands the guest a guest-memory pointer");
  for (uint32_t i = 0; i < 256; ++i) x86_mem_write8(c, pv + i, (uint8_t)(i ^ 0x5A));
  gcall(vslot(vb, 12), {vb}, &st);  // Unlock
  const uint8_t* host_vb = nullptr;
  for (int k = 0; k < 8; ++k)
    if (g_host_mem[k][0] == 0x5A && g_host_mem[k][255] == (uint8_t)(255 ^ 0x5A)) host_vb = g_host_mem[k];
  CHECK(host_vb != nullptr && g_unlocks >= 1, "Unlock wrote the guest's 256 bytes into host buffer memory");
  // READONLY lock reads host contents back
  gcall(vslot(vb, 11), {vb, 16, 16, out, 0x10}, &st);
  const uint32_t pv2 = x86_mem_read32(c, out);
  CHECK(pv2 && x86_mem_read8(c, pv2) == (uint8_t)(16 ^ 0x5A), "a later Lock(offset 16) sees the host data");
  gcall(vslot(vb, 12), {vb}, &st);

  // texture: CreateTexture(16, 16, 1, 0, A8R8G8B8, MANAGED, &tex, NULL)
  const uint32_t hr_tex = gcall(vslot(dev, 23), {dev, 16, 16, 1, 0, 21, 1, out, 0}, &st);
  const uint32_t tex = x86_mem_read32(c, out);
  CHECK(hr_tex == 0 && tex && st, "CreateTexture -> texture proxy (9 slots popped)");
  // LockRect(0, &lr, NULL, 0): x86 D3DLOCKED_RECT {Pitch, pBits}
  const uint32_t lr = 0x00010800;
  const uint32_t thr = gcall(vslot(tex, 19), {tex, 0, lr, 0, 0}, &st);
  const uint32_t pitch = x86_mem_read32(c, lr), bits = x86_mem_read32(c, lr + 4);
  CHECK(thr == 0 && pitch == 64 && bits >= 0x10000 && st,
        "LockRect fills the 8-byte x86 D3DLOCKED_RECT (pitch 64, guest bits)");
  if (bits) x86_mem_write32(c, bits + 15 * 64 + 60, 0xCAFEBABE);  // last pixel
  gcall(vslot(tex, 20), {tex, 0}, &st);  // UnlockRect(0)
  bool px = false;
  for (int k = 0; k < 8; ++k) {
    uint32_t v; memcpy(&v, g_host_mem[k] + 15 * 64 + 60, 4);
    if (v == 0xCAFEBABE) px = true;
  }
  CHECK(px, "UnlockRect wrote the last pixel row back to the host texture");

  // GetSurfaceLevel -> a surface proxy; SetTexture takes the texture proxy
  gcall(vslot(tex, 18), {tex, 0, out}, &st);
  const uint32_t surf = x86_mem_read32(c, out);
  CHECK(surf && surf != tex, "GetSurfaceLevel -> its own surface proxy");
  CHECK(gcall(vslot(dev, 65), {dev, 0, tex}, &st) == 0 && st, "SetTexture accepts the guest texture proxy");
  CHECK(gcall(vslot(dev, 65), {dev, 0, 0x00012345}, &st) == 0, "SetTexture with a non-object is passed as NULL (named in the log)");

  // Clear(0, NULL, TARGET, color, 1.0f, 0) + Present
  float one = 1.0f; uint32_t onebits; memcpy(&onebits, &one, 4);
  CHECK(gcall(vslot(dev, 43), {dev, 0, 0, 1, 0xFF00FF00u, onebits, 0}, &st) == 0 && st, "Clear (float Z on the stack)");
  CHECK(gcall(vslot(dev, 17), {dev, 0, 0, 0, 0}, &st) == 0 && st && g_presents == 1, "Present reaches the host");

  // a call on something that is not an object fails named, not crashes
  CHECK(gcall(vslot(dev, 41), {0x00010900}, &st) == 0x80004003u, "a method on a non-object returns E_POINTER");

  uint32_t proxies = 0, shadow = 0;
  x86_com_stats(&proxies, &shadow);
  CHECK(proxies >= 5 && shadow >= 256, "proxies and lock shadows are tracked");
  // Release the vertex buffer to zero: its proxy and shadow go away
  const uint32_t before = proxies;
  gcall(vslot(vb, 2), {vb}, &st);
  x86_com_stats(&proxies, &shadow);
  CHECK(proxies == before - 1 && st, "Release to zero drops the proxy");

  printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
