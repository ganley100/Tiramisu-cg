// tiramisu/src/trt/x86_com.h
// 32-bit COM bridge: lets a 32-bit (PE32) guest use the 64-bit host's COM
// objects (D3D9 today).
//
// A 64-bit object pointer does not fit a 32-bit register, and its vtable holds
// 64-bit code addresses. So each host object the guest sees is represented by
// a small PROXY in guest memory: { guest vtable VA, magic }. The guest vtable
// is an array of import traps, one per method; calling one lands in
// x86_com_dispatch, which converts the 32-bit stack arguments with the
// method's recipe (generated from the SDK header, x86_com_d3d9.inc), calls the
// host method and converts the results back:
//   * interface pointers in/out are unwrapped/wrapped (one proxy per object),
//   * structs whose layout differs between x86 and x64 (D3DPRESENT_PARAMETERS,
//     D3DDEVICE_CREATION_PARAMETERS, D3DLOCKED_RECT/BOX) are converted,
//   * memory a Lock returns outside the guest's 4 GB window is mirrored into a
//     guest-heap shadow and written back on Unlock.
#ifndef TRT_X86_COM_H
#define TRT_X86_COM_H

#include "x86_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

// Guest proxy VA for a host COM object (0 for null). `code` names the
// interface (see tools/gen-x86-com.py); 'A' asks the object for its type.
uint32_t x86_com_wrap(x86_context* ctx, void* host, char code);
// Host object behind a guest proxy, or nullptr when `guest` is not a proxy.
void* x86_com_unwrap(x86_context* ctx, uint32_t guest);

// True when trap `trap_index` is a COM method trap.
int x86_com_is_trap(int trap_index);
// Runs the COM method bound to `trap_index`. *out_nargs = stack slots to pop
// (this + arguments; COM methods are stdcall).
uint32_t x86_com_dispatch(x86_context* ctx, int trap_index, int* out_nargs);

// Flat exports that hand out COM objects (Direct3DCreate9/9Ex). Returns 1
// when handled.
int x86_com_special_import(x86_context* ctx, const char* module,
                           const char* symbol, const uint32_t* args,
                           uint32_t* out, int* out_nargs);

// Test seam: forget every proxy (a new guest context starts empty).
void x86_com_reset(void);
// Diagnostics: live proxies, guest bytes held in lock shadows.
void x86_com_stats(uint32_t* proxies, uint32_t* shadow_bytes);

#ifdef __cplusplus
}
#endif

#endif
