// tiramisu/src/desktop/desktop_stubs.cpp
// What the shared Library code calls from the Xbox engine, for the Windows
// build (filled in as the link asks for it).
#include "../trt/bridge_audio.h"
#include "../trt/bridge_dsound.h"
#include "../trt/trt_trace.h"

#define STB_IMAGE_IMPLEMENTATION
#include "../host/vendor/stb_image.h"

// No translated games run here (Windows runs them itself), so the engine's
// audio and trace hooks have nothing to connect to.
extern "C" {
void trt_audio_set_hooks(int (*)(const void*, u32, u32, u32, u32, void*), void*) {}
void trt_audio_set_voice_hook(trt_audio_voice_submit_fn, void*) {}
void trt_dsound_bind_sink(int (*)(const void*, u32, u32, u32, u32, void*), void*) {}
void trt_trace_init(const char*) {}
void trt_trace(const char*) {}
void trt_trace_close(void) {}
}
