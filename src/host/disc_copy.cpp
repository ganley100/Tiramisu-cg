// tiramisu/src/host/disc_copy.cpp - see disc_copy.h
#include "disc_copy.h"

#include "host_log.h"
#include "usb_storage.h"

#include <winrt/base.h>
#include <winrt/Windows.Devices.Custom.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>

#include <windows.h>

// ntddscsi.h hides these from UWP builds; the layout is the documented one.
struct SCSI_PASS_THROUGH {
  USHORT Length;
  UCHAR ScsiStatus, PathId, TargetId, Lun, CdbLength, SenseInfoLength, DataIn;
  ULONG DataTransferLength, TimeOutValue;
  ULONG_PTR DataBufferOffset;
  ULONG SenseInfoOffset;
  UCHAR Cdb[16];
};
static_assert(sizeof(SCSI_PASS_THROUGH) == 56, "x64 SCSI_PASS_THROUGH");
constexpr UCHAR SCSI_IOCTL_DATA_IN = 1;
constexpr uint16_t IOCTL_SCSI_BASE = 0x0004;  // FILE_DEVICE_CONTROLLER

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace longan {

namespace {

namespace wdc = winrt::Windows::Devices::Custom;
namespace wde = winrt::Windows::Devices::Enumeration;
namespace wss = winrt::Windows::Storage::Streams;

// GUID_DEVINTERFACE_CDROM
constexpr winrt::guid kCdromClass{0x53f56308, 0xb6bf, 0x11d0,
                                  {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
constexpr uint32_t kSector = 2048;
constexpr uint32_t kChunk = 32;  // sectors per READ(10): 64 KB

std::mutex g_mu;
disc_copy_state g_st;
std::string g_result_pending;
std::atomic<bool> g_cancel{false};

void set_state(bool busy, float pct, const std::string& label) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_st.busy = busy;
  g_st.pct = pct;
  g_st.label = label;
}

void finish(const std::string& msg) {
  longan::log_line(("disc_copy: " + msg).c_str());
  std::lock_guard<std::mutex> lk(g_mu);
  g_st.busy = false;
  g_st.result = msg;
  g_result_pending = msg;
}

struct scsi_dev {
  wdc::CustomDevice dev{nullptr};
  wdc::IOControlCode code{nullptr};

  // One SCSI command; data (when `in_len` > 0) comes back in *out.
  bool cmd(const uint8_t* cdb, uint8_t cdb_len, uint32_t in_len, std::vector<uint8_t>* out,
           std::string* err) {
    const uint32_t sense_len = 32;
    const uint32_t sense_off = sizeof(SCSI_PASS_THROUGH);
    const uint32_t data_off = (sense_off + sense_len + 15) & ~15u;
    const uint32_t total = data_off + in_len;
    std::vector<uint8_t> req(total, 0);
    SCSI_PASS_THROUGH spt{};
    spt.Length = sizeof(SCSI_PASS_THROUGH);
    spt.CdbLength = cdb_len;
    spt.SenseInfoLength = (UCHAR)sense_len;
    spt.DataIn = SCSI_IOCTL_DATA_IN;
    spt.DataTransferLength = in_len;
    spt.TimeOutValue = 30;
    spt.DataBufferOffset = data_off;
    spt.SenseInfoOffset = sense_off;
    memcpy(spt.Cdb, cdb, cdb_len);
    memcpy(req.data(), &spt, sizeof(spt));

    wss::Buffer inb(total), outb(total);
    memcpy(inb.data(), req.data(), total);
    inb.Length(total);
    uint32_t got = 0;
    try {
      got = dev.SendIOControlAsync(code, inb, outb).get();
    } catch (const winrt::hresult_error& e) {
      if (err) {
        char b[96];
        snprintf(b, sizeof(b), "IOCTL failed 0x%08X", (unsigned)e.code());
        *err = b;
      }
      return false;
    }
    if (got < sizeof(SCSI_PASS_THROUGH)) {
      if (err) *err = "short IOCTL reply";
      return false;
    }
    SCSI_PASS_THROUGH rsp{};
    memcpy(&rsp, outb.data(), sizeof(rsp));
    if (rsp.ScsiStatus != 0) {
      if (err) {
        const uint8_t* s = outb.data() + sense_off;
        char b[96];
        snprintf(b, sizeof(b), "SCSI status %u sense %02X/%02X/%02X", rsp.ScsiStatus,
                 s[2] & 0x0F, s[12], s[13]);
        *err = b;
      }
      return false;
    }
    if (out) out->assign(outb.data() + data_off, outb.data() + data_off + in_len);
    return true;
  }
};

bool open_drive(scsi_dev* d, std::string* err) {
  try {
    const auto sel = wdc::CustomDevice::GetDeviceSelector(kCdromClass);
    const auto list = wde::DeviceInformation::FindAllAsync(sel).get();
    longan::log_line(("disc_copy: " + std::to_string(list.Size()) + " CD-ROM interface(s)").c_str());
    for (const auto& info : list) {
      try {
        d->dev = wdc::CustomDevice::FromIdAsync(info.Id(), wdc::DeviceAccessMode::ReadWrite,
                                                wdc::DeviceSharingMode::Shared).get();
      } catch (...) {
        d->dev = nullptr;
      }
      if (!d->dev) {
        try {
          d->dev = wdc::CustomDevice::FromIdAsync(info.Id(), wdc::DeviceAccessMode::Read,
                                                  wdc::DeviceSharingMode::Shared).get();
        } catch (...) {
          d->dev = nullptr;
        }
      }
      if (d->dev) break;
    }
  } catch (const winrt::hresult_error& e) {
    char b[96];
    snprintf(b, sizeof(b), "device search failed 0x%08X", (unsigned)e.code());
    *err = b;
    return false;
  }
  if (!d->dev) {
    *err = "the disc drive could not be opened";
    return false;
  }
  // IOCTL_SCSI_PASS_THROUGH = CTL_CODE(IOCTL_SCSI_BASE, 0x0401, METHOD_BUFFERED,
  //                                    FILE_READ_ACCESS | FILE_WRITE_ACCESS)
  d->code = wdc::IOControlCode(IOCTL_SCSI_BASE, 0x0401, wdc::IOControlAccessMode::ReadWrite,
                               wdc::IOControlBufferingMethod::Buffered);
  return true;
}

std::string clean_name(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == 0)) s.pop_back();
  std::string o;
  for (char c : s) {
    const unsigned char u = (unsigned char)c;
    if (u < 32 || strchr("<>:\"/\\|?*", c)) continue;
    o += c;
  }
  return o.empty() ? "Disc" : o;
}

void copy_worker(std::string games_dir) {
  set_state(true, 0.0f, "");
  scsi_dev d;
  std::string err;
  if (!open_drive(&d, &err)) return finish("Disc copy failed: " + err);

  // TEST UNIT READY a few times while the drive spins up.
  {
    const uint8_t tur[6] = {0x00, 0, 0, 0, 0, 0};
    for (int i = 0; i < 20 && !d.cmd(tur, 6, 0, nullptr, &err); ++i) Sleep(500);
  }
  // READ CAPACITY(10): last LBA and block size.
  std::vector<uint8_t> cap;
  const uint8_t rc[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  if (!d.cmd(rc, 10, 8, &cap, &err)) return finish("No readable disc in the drive (" + err + ")");
  const uint32_t last = (uint32_t)cap[0] << 24 | (uint32_t)cap[1] << 16 | (uint32_t)cap[2] << 8 | cap[3];
  const uint32_t blk = (uint32_t)cap[4] << 24 | (uint32_t)cap[5] << 16 | (uint32_t)cap[6] << 8 | cap[7];
  const uint64_t count = (uint64_t)last + 1;
  {
    char b[128];
    snprintf(b, sizeof(b), "disc_copy: capacity %llu sectors x %u bytes",
             (unsigned long long)count, blk);
    longan::log_line(b);
  }
  if (blk != kSector) return finish("This disc uses " + std::to_string(blk) +
                                    "-byte sectors; only DVD-style discs are copied for now.");

  auto read_sectors = [&](uint32_t lba, uint32_t n, std::vector<uint8_t>* out) {
    const uint8_t cdb[10] = {0x28, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
                             (uint8_t)(lba >> 8), (uint8_t)lba, 0, (uint8_t)(n >> 8),
                             (uint8_t)n, 0};
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (d.cmd(cdb, 10, n * kSector, out, &err)) return true;
      Sleep(200);
    }
    return false;
  };

  // Name from the ISO 9660 volume descriptor (sector 16, volume id at 40).
  std::string label = "Disc";
  {
    std::vector<uint8_t> pvd;
    if (read_sectors(16, 1, &pvd) && memcmp(pvd.data() + 1, "CD001", 5) == 0)
      label = clean_name(std::string((const char*)pvd.data() + 40, 32));
  }
  set_state(true, 0.0f, label);

  std::string path = games_dir + "\\" + label + ".iso";
  for (int i = 2; GetFileAttributesW(host_u82ws(path).c_str()) != INVALID_FILE_ATTRIBUTES; ++i)
    path = games_dir + "\\" + label + " (" + std::to_string(i) + ").iso";
  const std::string part = path + ".part";
  HANDLE f = CreateFile2(host_u82ws(part).c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
  if (f == INVALID_HANDLE_VALUE)
    return finish("Disc copy failed: cannot write to the games folder");
  longan::log_line(("disc_copy: " + label + " -> " + path).c_str());

  std::vector<uint8_t> buf;
  bool ok = true;
  const ULONGLONG t0 = GetTickCount64();
  for (uint64_t lba = 0; lba < count; lba += kChunk) {
    if (g_cancel.load()) { ok = false; err = "cancelled"; break; }
    const uint32_t n = (uint32_t)((count - lba) < kChunk ? (count - lba) : kChunk);
    if (!read_sectors((uint32_t)lba, n, &buf)) {
      char b[64];
      snprintf(b, sizeof(b), " at sector %llu", (unsigned long long)lba);
      err += b;
      ok = false;
      break;
    }
    DWORD wr = 0;
    if (!WriteFile(f, buf.data(), (DWORD)buf.size(), &wr, nullptr) || wr != buf.size()) {
      ok = false;
      err = "write failed (is the drive full?)";
      break;
    }
    set_state(true, (float)(lba + n) / (float)count, label);
  }
  CloseHandle(f);
  if (!ok) {
    DeleteFileW(host_u82ws(part).c_str());
    return finish("Disc copy stopped: " + err);
  }
  MoveFileExW(host_u82ws(part).c_str(), host_u82ws(path).c_str(), MOVEFILE_REPLACE_EXISTING);
  char b[160];
  snprintf(b, sizeof(b), "Copied %s to your Xbox (%llu MB in %llu s)", label.c_str(),
           (unsigned long long)(count * kSector >> 20),
           (unsigned long long)((GetTickCount64() - t0) / 1000));
  finish(b);
}

}  // namespace

bool disc_copy_start(const std::string& games_dir) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_st.busy) return false;
    g_st.busy = true;
    g_st.pct = 0;
  }
  g_cancel = false;
  std::thread([games_dir] {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    try {
      copy_worker(games_dir);
    } catch (...) {
      finish("Disc copy failed (unexpected error)");
    }
  }).detach();
  return true;
}

void disc_copy_cancel() { g_cancel = true; }

disc_copy_state disc_copy_status() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_st;
}

bool disc_copy_take_result(std::string* out) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (g_result_pending.empty()) return false;
  *out = g_result_pending;
  g_result_pending.clear();
  return true;
}

}  // namespace longan
