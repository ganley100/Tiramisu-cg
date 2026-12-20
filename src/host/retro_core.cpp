// tiramisu/src/host/retro_core.cpp - see retro_core.h.
#include "retro_core.h"

#include "audio.h"
#include "host_log.h"
#include "platforms.h"
#include "vendor/libretro.h"
#include "../trt/input.h"

#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

// DOSBox Pure, linked with its entry points renamed (third_party/dosbox-pure-uwp).
extern "C" {
#define DECLARE_CORE(p)                                                                 \
  void p##retro_set_environment(retro_environment_t);                                  \
  void p##retro_set_video_refresh(retro_video_refresh_t);                              \
  void p##retro_set_audio_sample(retro_audio_sample_t);                                \
  void p##retro_set_audio_sample_batch(retro_audio_sample_batch_t);                    \
  void p##retro_set_input_poll(retro_input_poll_t);                                    \
  void p##retro_set_input_state(retro_input_state_t);                                  \
  void p##retro_init(void);                                                            \
  void p##retro_deinit(void);                                                          \
  void p##retro_get_system_info(struct retro_system_info*);                            \
  void p##retro_get_system_av_info(struct retro_system_av_info*);                      \
  void p##retro_set_controller_port_device(unsigned, unsigned);                        \
  void p##retro_run(void);                                                             \
  bool p##retro_load_game(const struct retro_game_info*);                              \
  void p##retro_unload_game(void);
DECLARE_CORE(dbp_)
}

namespace longan {
namespace retro_core {
namespace {

struct core_api {
  const char* platform;
  const char* name;
  void (*set_environment)(retro_environment_t);
  void (*set_video_refresh)(retro_video_refresh_t);
  void (*set_audio_sample)(retro_audio_sample_t);
  void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
  void (*set_input_poll)(retro_input_poll_t);
  void (*set_input_state)(retro_input_state_t);
  void (*init)(void);
  void (*deinit)(void);
  void (*get_system_info)(struct retro_system_info*);
  void (*get_system_av_info)(struct retro_system_av_info*);
  void (*set_controller_port_device)(unsigned, unsigned);
  void (*run)(void);
  bool (*load_game)(const struct retro_game_info*);
  void (*unload_game)(void);
};

#define CORE_ENTRY(plat, nm, p)                                                          \
  {plat, nm, p##retro_set_environment, p##retro_set_video_refresh,                      \
   p##retro_set_audio_sample, p##retro_set_audio_sample_batch, p##retro_set_input_poll, \
   p##retro_set_input_state, p##retro_init, p##retro_deinit, p##retro_get_system_info,  \
   p##retro_get_system_av_info, p##retro_set_controller_port_device, p##retro_run,      \
   p##retro_load_game, p##retro_unload_game}

const core_api k_cores[] = {
    CORE_ENTRY(kPlatformDOS, "DOSBox Pure", dbp_),
    CORE_ENTRY(kPlatformWin16, "DOSBox Pure", dbp_),  // content: a generated .conf
};

const core_api* find_core(const std::string& platform) {
  for (const core_api& c : k_cores)
    if (platform == c.platform) return &c;
  return nullptr;
}

// ---- session state ---------------------------------------------------------
const core_api* g_core = nullptr;
std::thread g_thread;
std::atomic<int> g_state{(int)state::idle};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_core_shutdown{false};
std::string g_system_dir, g_save_dir, g_content, g_content_dir;
retro_pixel_format g_pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
double g_fps = 60.0, g_rate = 44100.0;
retro_keyboard_event_t g_kb_cb = nullptr;

std::mutex g_frame_mu;
std::vector<uint8_t> g_frame;
uint32_t g_fw = 0, g_fh = 0;
uint64_t g_serial = 0;

std::mutex g_msg_mu;
std::string g_msg;

const uint64_t k_voice = 0x52455452'4f434f52ull;  // "RETROCOR"

void log(const char* fmt, ...) {
  char b[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  log_line(b);
}

void RETRO_CALLCONV core_log(enum retro_log_level level, const char* fmt, ...) {
  if (level < RETRO_LOG_INFO) return;
  char b[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  size_t n = strlen(b);
  while (n && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = 0;
  char line[640];
  snprintf(line, sizeof(line), "retro[%s]: %s", g_core ? g_core->name : "?", b);
  log_line(line);
}

retro_time_t RETRO_CALLCONV perf_usec() {
  return (retro_time_t)std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}
retro_perf_tick_t RETRO_CALLCONV perf_counter() {
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return (retro_perf_tick_t)c.QuadPart;
}
uint64_t RETRO_CALLCONV perf_cpu_features() { return 0; }
void RETRO_CALLCONV perf_noop(struct retro_perf_counter*) {}
void RETRO_CALLCONV perf_noop0() {}

void set_message(const char* m) {
  if (!m || !*m) return;
  std::lock_guard<std::mutex> lk(g_msg_mu);
  g_msg = m;
}

bool RETRO_CALLCONV environment(unsigned cmd, void* data) {
  switch (cmd & ~RETRO_ENVIRONMENT_EXPERIMENTAL) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      *(const char**)data = g_system_dir.c_str();
      return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      *(const char**)data = g_save_dir.c_str();
      return true;
    case RETRO_ENVIRONMENT_GET_CONTENT_DIRECTORY:
      *(const char**)data = g_content_dir.c_str();
      return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
      const auto f = *(const retro_pixel_format*)data;
      if (f != RETRO_PIXEL_FORMAT_0RGB1555 && f != RETRO_PIXEL_FORMAT_XRGB8888 &&
          f != RETRO_PIXEL_FORMAT_RGB565)
        return false;
      g_pixfmt = f;
      return true;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      ((retro_log_callback*)data)->log = core_log;
      return true;
    case RETRO_ENVIRONMENT_GET_PERF_INTERFACE: {
      auto* p = (retro_perf_callback*)data;
      p->get_time_usec = perf_usec;
      p->get_cpu_features = perf_cpu_features;
      p->get_perf_counter = perf_counter;
      p->perf_register = perf_noop;
      p->perf_start = perf_noop;
      p->perf_stop = perf_noop;
      p->perf_log = perf_noop0;
      return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE:
      set_message(((const retro_message*)data)->msg);
      return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
      set_message(((const retro_message_ext*)data)->msg);
      return true;
    case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
      g_kb_cb = ((const retro_keyboard_callback*)data)->callback;
      return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: {
      const auto* av = (const retro_system_av_info*)data;
      if (av->timing.fps > 1.0) g_fps = av->timing.fps;
      if (av->timing.sample_rate > 1000.0) g_rate = av->timing.sample_rate;
      return true;
    }
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
      return true;
    case RETRO_ENVIRONMENT_SHUTDOWN:
      g_core_shutdown = true;
      return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
      return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *(bool*)data = true;
      return true;
    case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
      *(int*)data = 3;
      return true;
    case RETRO_ENVIRONMENT_GET_FASTFORWARDING:
      *(bool*)data = false;
      return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      *(unsigned*)data = 0;  // legacy SET_VARIABLES; every option keeps its default
      return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE:
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
    case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
      return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
      ((retro_variable*)data)->value = nullptr;
      return false;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      *(bool*)data = false;
      return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
      *(unsigned*)data = RETRO_LANGUAGE_ENGLISH;
      return true;
    default:
      return false;  // HW render, VFS, MIDI, rumble...: not offered
  }
}

// ---- video -------------------------------------------------------------------
void RETRO_CALLCONV video_refresh(const void* data, unsigned w, unsigned h, size_t pitch) {
  if (!data || !w || !h) return;  // frame dupe
  std::lock_guard<std::mutex> lk(g_frame_mu);
  g_frame.resize((size_t)w * h * 4);
  uint8_t* dst = g_frame.data();
  for (unsigned y = 0; y < h; ++y) {
    const uint8_t* row = (const uint8_t*)data + (size_t)y * pitch;
    uint8_t* o = dst + (size_t)y * w * 4;
    if (g_pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) {
      const uint32_t* s = (const uint32_t*)row;
      for (unsigned x = 0; x < w; ++x) {
        const uint32_t p = s[x];
        o[x * 4 + 0] = (uint8_t)p;
        o[x * 4 + 1] = (uint8_t)(p >> 8);
        o[x * 4 + 2] = (uint8_t)(p >> 16);
        o[x * 4 + 3] = 255;
      }
    } else {
      const uint16_t* s = (const uint16_t*)row;
      const bool rgb565 = g_pixfmt == RETRO_PIXEL_FORMAT_RGB565;
      for (unsigned x = 0; x < w; ++x) {
        const uint16_t p = s[x];
        uint32_t r, g, b;
        if (rgb565) {
          r = (p >> 11) & 31; g = (p >> 5) & 63; b = p & 31;
          g = (g << 2) | (g >> 4);
        } else {
          r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31;
          g = (g << 3) | (g >> 2);
        }
        o[x * 4 + 0] = (uint8_t)((b << 3) | (b >> 2));
        o[x * 4 + 1] = (uint8_t)g;
        o[x * 4 + 2] = (uint8_t)((r << 3) | (r >> 2));
        o[x * 4 + 3] = 255;
      }
    }
  }
  g_fw = w;
  g_fh = h;
  ++g_serial;
}

// ---- audio -------------------------------------------------------------------
std::vector<int16_t> g_audio;
void flush_audio() {
  if (g_audio.empty()) return;
  audio_play_pcm_chunk(k_voice, g_audio.data(), (uint32_t)(g_audio.size() * 2),
                       (uint32_t)(g_rate + 0.5), 2, 16);
  g_audio.clear();
}
void RETRO_CALLCONV audio_sample(int16_t l, int16_t r) {
  g_audio.push_back(l);
  g_audio.push_back(r);
}
size_t RETRO_CALLCONV audio_batch(const int16_t* d, size_t frames) {
  g_audio.insert(g_audio.end(), d, d + frames * 2);
  return frames;
}

// ---- input -------------------------------------------------------------------
XINPUT_STATE g_pad{};
bool g_pad_ok = false;

void RETRO_CALLCONV input_poll() {
  ZeroMemory(&g_pad, sizeof(g_pad));
  g_pad_ok = XInputGetState(0, &g_pad) == ERROR_SUCCESS;
}

int16_t pad_button(unsigned id) {
  if (!g_pad_ok) return 0;
  const WORD b = g_pad.Gamepad.wButtons;
  switch (id) {
    // RetroPad uses the SNES layout: B is the bottom face button.
    case RETRO_DEVICE_ID_JOYPAD_B: return (b & XINPUT_GAMEPAD_A) != 0;
    case RETRO_DEVICE_ID_JOYPAD_A: return (b & XINPUT_GAMEPAD_B) != 0;
    case RETRO_DEVICE_ID_JOYPAD_Y: return (b & XINPUT_GAMEPAD_X) != 0;
    case RETRO_DEVICE_ID_JOYPAD_X: return (b & XINPUT_GAMEPAD_Y) != 0;
    case RETRO_DEVICE_ID_JOYPAD_UP: return (b & XINPUT_GAMEPAD_DPAD_UP) != 0;
    case RETRO_DEVICE_ID_JOYPAD_DOWN: return (b & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
    case RETRO_DEVICE_ID_JOYPAD_LEFT: return (b & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT: return (b & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;
    case RETRO_DEVICE_ID_JOYPAD_SELECT: return (b & XINPUT_GAMEPAD_BACK) != 0;
    case RETRO_DEVICE_ID_JOYPAD_START: return (b & XINPUT_GAMEPAD_START) != 0;
    case RETRO_DEVICE_ID_JOYPAD_L: return (b & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
    case RETRO_DEVICE_ID_JOYPAD_R: return (b & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;
    case RETRO_DEVICE_ID_JOYPAD_L2: return g_pad.Gamepad.bLeftTrigger > 64;
    case RETRO_DEVICE_ID_JOYPAD_R2: return g_pad.Gamepad.bRightTrigger > 64;
    case RETRO_DEVICE_ID_JOYPAD_L3: return (b & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
    case RETRO_DEVICE_ID_JOYPAD_R3: return (b & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
  }
  return 0;
}

// libretro keycode -> Windows virtual key (USB keyboard on the Xbox).
unsigned retrok_to_vk(unsigned k) {
  if (k >= RETROK_a && k <= RETROK_z) return 'A' + (k - RETROK_a);
  if (k >= RETROK_0 && k <= RETROK_9) return '0' + (k - RETROK_0);
  if (k >= RETROK_F1 && k <= RETROK_F12) return 0x70 + (k - RETROK_F1);
  if (k >= RETROK_KP0 && k <= RETROK_KP9) return 0x60 + (k - RETROK_KP0);
  switch (k) {
    case RETROK_BACKSPACE: return 0x08; case RETROK_TAB: return 0x09;
    case RETROK_RETURN: return 0x0D; case RETROK_ESCAPE: return 0x1B;
    case RETROK_SPACE: return 0x20; case RETROK_PAGEUP: return 0x21;
    case RETROK_PAGEDOWN: return 0x22; case RETROK_END: return 0x23;
    case RETROK_HOME: return 0x24; case RETROK_LEFT: return 0x25;
    case RETROK_UP: return 0x26; case RETROK_RIGHT: return 0x27;
    case RETROK_DOWN: return 0x28; case RETROK_INSERT: return 0x2D;
    case RETROK_DELETE: return 0x2E; case RETROK_CAPSLOCK: return 0x14;
    case RETROK_LSHIFT: return 0xA0; case RETROK_RSHIFT: return 0xA1;
    case RETROK_LCTRL: return 0xA2; case RETROK_RCTRL: return 0xA3;
    case RETROK_LALT: return 0xA4; case RETROK_RALT: return 0xA5;
    case RETROK_SEMICOLON: return 0xBA; case RETROK_EQUALS: return 0xBB;
    case RETROK_COMMA: return 0xBC; case RETROK_MINUS: return 0xBD;
    case RETROK_PERIOD: return 0xBE; case RETROK_SLASH: return 0xBF;
    case RETROK_BACKQUOTE: return 0xC0; case RETROK_LEFTBRACKET: return 0xDB;
    case RETROK_BACKSLASH: return 0xDC; case RETROK_RIGHTBRACKET: return 0xDD;
    case RETROK_QUOTE: return 0xDE; case RETROK_KP_ENTER: return 0x0D;
    case RETROK_KP_PLUS: return 0x6B; case RETROK_KP_MINUS: return 0x6D;
    case RETROK_KP_MULTIPLY: return 0x6A; case RETROK_KP_DIVIDE: return 0x6F;
    case RETROK_KP_PERIOD: return 0x6E; case RETROK_NUMLOCK: return 0x90;
    case RETROK_SCROLLOCK: return 0x91; case RETROK_PAUSE: return 0x13;
  }
  return 0;
}

bool key_down(unsigned k) {
  const unsigned vk = retrok_to_vk(k);
  if (!vk) return false;
  if (trt_key_down((u16)vk)) return true;
  // left/right modifiers may only be reported as the generic key
  if (vk == 0xA0 || vk == 0xA1) return trt_key_down(0x10);
  if (vk == 0xA2 || vk == 0xA3) return trt_key_down(0x11);
  if (vk == 0xA4 || vk == 0xA5) return trt_key_down(0x12);
  return false;
}

int16_t RETRO_CALLCONV input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
  if (device == RETRO_DEVICE_KEYBOARD) return port == 0 && key_down(id);
  if (port != 0) return 0;
  if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD) {
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
      int16_t m = 0;
      for (unsigned i = 0; i <= RETRO_DEVICE_ID_JOYPAD_R3; ++i)
        if (pad_button(i)) m |= (int16_t)(1 << i);
      return m;
    }
    return pad_button(id);
  }
  if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_ANALOG && g_pad_ok) {
    if (index == RETRO_DEVICE_INDEX_ANALOG_BUTTON) {
      if (id == RETRO_DEVICE_ID_JOYPAD_L2) return (int16_t)(g_pad.Gamepad.bLeftTrigger * 128);
      if (id == RETRO_DEVICE_ID_JOYPAD_R2) return (int16_t)(g_pad.Gamepad.bRightTrigger * 128);
      return pad_button(id) ? 0x7fff : 0;
    }
    const bool left = index == RETRO_DEVICE_INDEX_ANALOG_LEFT;
    const SHORT x = left ? g_pad.Gamepad.sThumbLX : g_pad.Gamepad.sThumbRX;
    const SHORT y = left ? g_pad.Gamepad.sThumbLY : g_pad.Gamepad.sThumbRY;
    if (id == RETRO_DEVICE_ID_ANALOG_X) return x;
    if (id == RETRO_DEVICE_ID_ANALOG_Y) return (int16_t)(y == -32768 ? 32767 : -y);
  }
  return 0;
}

// Keyboard events for cores that take them (DOSBox Pure): key changes since
// the last frame.
bool g_keys[512];
void pump_keyboard() {
  if (!g_kb_cb) return;
  for (unsigned k = 1; k < RETROK_LAST && k < 512; ++k) {
    if (!retrok_to_vk(k)) continue;
    const bool d = key_down(k);
    if (d == g_keys[k]) continue;
    g_keys[k] = d;
    uint32_t ch = 0;
    if (d && k < 128 && k >= 32) ch = k;
    g_kb_cb(d, k, ch, 0);
  }
}

// ---- the core thread -----------------------------------------------------------
void core_thread() {
  const core_api* c = g_core;
  // Linked-in cores are never unloaded the way a frontend dlclose()s a core
  // DLL, and DOSBox Pure crashes when init runs again after deinit. So each
  // core is initialised once per app run and only games load and unload.
  static std::vector<void (*)(void)> inited;  // by init entry: platforms can share a core
  c->set_environment(environment);
  if (std::find(inited.begin(), inited.end(), c->init) == inited.end()) {
    c->init();
    inited.push_back(c->init);
  }
  c->set_video_refresh(video_refresh);
  c->set_audio_sample(audio_sample);
  c->set_audio_sample_batch(audio_batch);
  c->set_input_poll(input_poll);
  c->set_input_state(input_state);

  retro_system_info si{};
  c->get_system_info(&si);
  retro_game_info gi{};
  gi.path = g_content.c_str();
  std::vector<uint8_t> blob;
  if (!si.need_fullpath) {
    if (FILE* f = fopen(g_content.c_str(), "rb")) {
      fseek(f, 0, SEEK_END);
      const long n = ftell(f);
      fseek(f, 0, SEEK_SET);
      if (n > 0 && n < (512l << 20)) {
        blob.resize((size_t)n);
        if (fread(blob.data(), 1, blob.size(), f) != blob.size()) blob.clear();
      }
      fclose(f);
    }
    gi.data = blob.empty() ? nullptr : blob.data();
    gi.size = blob.size();
  }
  log("retro: %s %s loading %s", si.library_name ? si.library_name : c->name,
      si.library_version ? si.library_version : "", g_content.c_str());
  if (!c->load_game(&gi)) {
    log("retro: %s did not accept %s", c->name, g_content.c_str());
    g_state = (int)state::failed;
    return;
  }
  retro_system_av_info av{};
  c->get_system_av_info(&av);
  if (av.timing.fps > 1.0) g_fps = av.timing.fps;
  if (av.timing.sample_rate > 1000.0) g_rate = av.timing.sample_rate;
  c->set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
  log("retro: running at %.2f fps, audio %.0f Hz, %ux%u", g_fps, g_rate,
      av.geometry.base_width, av.geometry.base_height);
  g_state = (int)state::running;

  using clock = std::chrono::steady_clock;
  auto next = clock::now();
  while (!g_stop && !g_core_shutdown) {
    pump_keyboard();
    c->run();
    flush_audio();
    next += std::chrono::nanoseconds((long long)(1e9 / g_fps));
    const auto now = clock::now();
    if (next > now) std::this_thread::sleep_until(next);
    else if (now - next > std::chrono::milliseconds(100)) next = now;  // fell behind: no catch-up burst
  }
  c->unload_game();
  audio_stop_voice(k_voice);
  log("retro: %s stopped", c->name);
  g_state = (int)state::idle;
}

}  // namespace

const char* core_name_for(const std::string& platform) {
  const core_api* c = find_core(platform);
  return c ? c->name : "";
}

bool start(const std::string& platform, const std::string& content,
           const std::string& system_dir, const std::string& save_dir) {
  const core_api* c = find_core(platform);
  if (!c) return false;
  if (g_thread.joinable()) {
    g_stop = true;
    g_thread.join();
  }
  g_core = c;
  g_content = content;
  const size_t sl = content.find_last_of("\\/");
  g_content_dir = sl == std::string::npos ? std::string() : content.substr(0, sl);
  g_system_dir = system_dir;
  g_save_dir = save_dir;
  CreateDirectoryA(system_dir.c_str(), nullptr);
  CreateDirectoryA(save_dir.c_str(), nullptr);
  g_pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
  g_fps = 60.0;
  g_rate = 44100.0;
  g_kb_cb = nullptr;
  memset(g_keys, 0, sizeof(g_keys));
  {
    std::lock_guard<std::mutex> lk(g_frame_mu);
    g_frame.clear();
    g_fw = g_fh = 0;
  }
  g_stop = false;
  g_core_shutdown = false;
  g_state = (int)state::starting;
  g_thread = std::thread(core_thread);
  return true;
}

state current_state() { return (state)g_state.load(); }

bool frame(std::vector<uint8_t>* bgra, uint32_t* w, uint32_t* h, uint64_t* serial) {
  std::lock_guard<std::mutex> lk(g_frame_mu);
  if (g_frame.empty() || g_serial == *serial) return false;
  *bgra = g_frame;
  *w = g_fw;
  *h = g_fh;
  *serial = g_serial;
  return true;
}

bool take_message(std::string* msg) {
  std::lock_guard<std::mutex> lk(g_msg_mu);
  if (g_msg.empty()) return false;
  *msg = g_msg;
  g_msg.clear();
  return true;
}

void stop() {
  g_stop = true;
  if (g_thread.joinable()) g_thread.join();
}

}  // namespace retro_core
}  // namespace longan
