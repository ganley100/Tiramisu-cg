// tiramisu/src/host/disc_install.cpp - see disc_install.h.
//
// Most single-CD Windows games from 1998-2005 install with InstallShield 5-12:
// setup.exe reads data1.hdr + data1.cab (+ data2.cab ...) and unpacks the
// game. The Xbox cannot run setup.exe, so unshield (third_party/unshield-uwp)
// unpacks those cabinets straight out of the disc image. Files keep the
// installer's folder layout; destination markers such as <TARGETDIR> are
// dropped, so everything lands under the new game folder. The image then
// moves into that folder and the library mounts it as drive D: at launch,
// for games that look for their CD.
#include "disc_install.h"

#include "game_versions.h"
#include "host_log.h"
#include "../trt/iso.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
// Same layout as third_party/unshield-uwp/shim/dirent.h, which unshield was built with.
struct dirent { char d_name[260]; };
#else
#include <dirent.h>
#endif
#include "libunshield.h"

namespace {

std::wstring u8w(const std::string& s) {
  if (s.empty()) return std::wstring();
  // Cabinet names from old installers are ANSI (code page 1252), not UTF-8.
  UINT cp = CP_UTF8;
  int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) {
    cp = 1252;
    n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
  }
  std::wstring w((size_t)std::max(n, 0), L'\0');
  if (n > 0) MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, s.data(),
                                 (int)s.size(), &w[0], n);
  return w;
}

std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

bool ends_with_ci(const std::string& s, const char* suf) {
  const size_t n = strlen(suf);
  return s.size() >= n && lower(s.substr(s.size() - n)) == suf;
}

bool is_image_name(const std::string& n) {
  return ends_with_ci(n, ".iso") || ends_with_ci(n, ".bin") || ends_with_ci(n, ".img") ||
         ends_with_ci(n, ".mdf") || ends_with_ci(n, ".nrg") || ends_with_ci(n, ".cue");
}

struct ent { std::string name; bool dir; uint64_t size; };

std::vector<ent> iso_list(const trt_iso* iso, const std::string& dir) {
  std::vector<ent> out;
  trt_iso_enum(iso, dir.empty() ? "/" : dir.c_str(),
               [](void* u, const char* name, int is_dir, uint64_t size) {
                 static_cast<std::vector<ent>*>(u)->push_back({name, is_dir != 0, size});
               },
               &out);
  return out;
}

std::string join(const std::string& dir, const std::string& name) {
  if (dir.empty() || dir == "/") return "/" + name;
  return dir + "/" + name;
}

// Where the InstallShield cabinets are ("" root, "/DISK1"...), up to two
// folders deep. *kind is "installshield", "installshield3", "msi" or "none".
std::string find_installer(const trt_iso* iso, std::string* kind, std::string* cab) {
  *kind = "none";
  std::vector<std::string> dirs = {""};
  std::string is3, msi;
  for (size_t level = 0, start = 0; level < 3; ++level) {
    const size_t end = dirs.size();
    for (size_t i = start; i < end; ++i) {
      std::string hdr, cab1;
      for (const ent& e : iso_list(iso, dirs[i])) {
        const std::string l = lower(e.name);
        if (e.dir) {
          if (level < 2) dirs.push_back(join(dirs[i], e.name));
          continue;
        }
        if (l == "data1.hdr") hdr = e.name;
        else if (l == "data1.cab") cab1 = e.name;
        else if (l == "data.z" && is3.empty()) is3 = dirs[i];
        else if (ends_with_ci(l, ".msi") && msi.empty()) msi = dirs[i];
      }
      if (!hdr.empty() || !cab1.empty()) {
        *kind = "installshield";
        *cab = join(dirs[i], cab1.empty() ? hdr : cab1);
        return dirs[i];
      }
    }
    start = end;
  }
  if (!is3.empty()) *kind = "installshield3";
  else if (!msi.empty()) *kind = "msi";
  return std::string();
}

// ---- unshield I/O over the disc image -------------------------------------
// Paths that start with "iso:" are inside the image; anything else is a host
// file the cabinet is being unpacked into.
struct io_file {
  FILE* host = nullptr;
  std::string iso_path;
  uint64_t pos = 0, size = 0;
};
struct io_dir {
  std::vector<std::string> names;
  size_t next = 0;
  dirent cur{};
};
struct io_ctx {
  const trt_iso* iso = nullptr;
};

std::string iso_part(const char* name) {
  std::string p(name + 4);  // after "iso:"
  for (char& c : p) if (c == '\\') c = '/';
  if (p.empty()) p = "/";
  return p;
}

void* io_fopen(const char* filename, const char* modes, void* ud) {
  io_ctx* c = static_cast<io_ctx*>(ud);
  auto* f = new io_file();
  if (strncmp(filename, "iso:", 4) == 0) {
    if (strchr(modes, 'w')) { delete f; return nullptr; }
    int is_dir = 0;
    f->iso_path = iso_part(filename);
    if (trt_iso_stat(c->iso, f->iso_path.c_str(), &is_dir, &f->size) != 0 || is_dir) {
      delete f;
      return nullptr;
    }
    return f;
  }
  f->host = _wfopen(u8w(filename).c_str(), strchr(modes, 'w') ? L"wb" : L"rb");
  if (!f->host) { delete f; return nullptr; }
  return f;
}
int io_fseek(void* file, long int off, int whence, void*) {
  io_file* f = static_cast<io_file*>(file);
  if (f->host) return _fseeki64(f->host, off, whence);
  int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)f->pos : (int64_t)f->size;
  const int64_t np = base + off;
  if (np < 0) return -1;
  f->pos = (uint64_t)np;
  return 0;
}
long int io_ftell(void* file, void*) {
  io_file* f = static_cast<io_file*>(file);
  if (f->host) return (long)_ftelli64(f->host);
  return (long)f->pos;
}
size_t io_fread(void* ptr, size_t size, size_t n, void* file, void* ud) {
  io_file* f = static_cast<io_file*>(file);
  if (f->host) return fread(ptr, size, n, f->host);
  if (!size || !n || f->pos >= f->size) return 0;
  uint64_t want = (uint64_t)size * n;
  if (want > f->size - f->pos) want = f->size - f->pos;
  uint8_t* dst = static_cast<uint8_t*>(ptr);
  uint64_t got = 0;
  while (got < want) {
    const uint32_t chunk = (uint32_t)std::min<uint64_t>(want - got, 1u << 30);
    const uint32_t r = trt_iso_read(static_cast<io_ctx*>(ud)->iso, f->iso_path.c_str(),
                                    f->pos + got, dst + got, chunk);
    if (!r) break;
    got += r;
  }
  f->pos += got;
  return (size_t)(got / size);
}
size_t io_fwrite(const void* ptr, size_t size, size_t n, void* file, void*) {
  io_file* f = static_cast<io_file*>(file);
  return f->host ? fwrite(ptr, size, n, f->host) : 0;
}
int io_fclose(void* file, void*) {
  io_file* f = static_cast<io_file*>(file);
  int r = 0;
  if (f->host) r = fclose(f->host);
  delete f;
  return r;
}
void* io_opendir(const char* name, void* ud) {
  if (strncmp(name, "iso:", 4) != 0) return nullptr;
  io_ctx* c = static_cast<io_ctx*>(ud);
  auto* d = new io_dir();
  for (const ent& e : iso_list(c->iso, iso_part(name))) d->names.push_back(e.name);
  return d;
}
int io_closedir(void* dir, void*) {
  delete static_cast<io_dir*>(dir);
  return 0;
}
dirent* io_readdir(void* dir, void*) {
  io_dir* d = static_cast<io_dir*>(dir);
  if (d->next >= d->names.size()) return nullptr;
  snprintf(d->cur.d_name, sizeof(d->cur.d_name), "%s", d->names[d->next++].c_str());
  return &d->cur;
}
const UnshieldIoCallbacks k_io = {io_fopen, io_fseek, io_ftell, io_fread, io_fwrite,
                                  io_fclose, io_opendir, io_closedir, io_readdir};

// "<TARGETDIR>\Data\Sound" -> "Data\Sound"; drops <...> markers, "." and "..".
std::string clean_rel_dir(const char* dir) {
  std::string out, part;
  const std::string s = dir ? dir : "";
  auto flush = [&]() {
    if (!part.empty() && part.front() != '<' && part != "." && part != "..") {
      if (!out.empty()) out += "\\";
      out += part;
    }
    part.clear();
  };
  for (char ch : s) {
    if (ch == '\\' || ch == '/') flush();
    else if (ch != ':' && ch != '*' && ch != '?' && ch != '"' && ch != '|') part += ch;
  }
  flush();
  return out;
}

bool make_dirs(const std::wstring& path) {
  if (path.empty()) return true;
  DWORD a = GetFileAttributesW(path.c_str());
  if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
  const size_t cut = path.find_last_of(L"\\/");
  if (cut != std::wstring::npos && cut > 2 && !make_dirs(path.substr(0, cut))) return false;
  return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool exists(const std::string& p) {
  return GetFileAttributesW(u8w(p).c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string clean_game_name(std::string n) {
  std::string out;
  for (char ch : n) {
    if ((unsigned char)ch < 32 || strchr("<>:\"/\\|?*", ch)) out += ' ';
    else out += ch;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(0, 1);
  return out;
}

// Volume labels are often SHOUTY_WITH_UNDERSCORES: "SPONGEBOB_EOTM" -> "Spongebob Eotm".
std::string pretty_label(std::string l) {
  bool up = true;
  for (char& c : l) {
    if (c == '_') c = ' ';
    if (c == ' ') { up = true; continue; }
    c = up ? (char)std::toupper((unsigned char)c) : (char)std::tolower((unsigned char)c);
    up = false;
  }
  return l;
}

// ---- job state -------------------------------------------------------------
std::mutex g_mu;
std::atomic<bool> g_active{false};
std::string g_phase;
bool g_has_result = false;
std::string g_result_game, g_result_error;

void set_phase(const std::string& p) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_phase = p;
}

void finish(const std::string& game, const std::string& error) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_phase.clear();
    g_has_result = true;
    g_result_game = game;
    g_result_error = error;
  }
  char line[600];
  snprintf(line, sizeof(line), "disc-install: %s %s", game.c_str(),
           error.empty() ? "installed" : ("FAILED: " + error).c_str());
  longan::log_line(line);
  g_active = false;
}

void install_job(std::string games_dir, std::string image, std::string name) {
  std::unique_ptr<trt_iso, void (*)(trt_iso*)> iso(trt_iso_open(image.c_str()), trt_iso_close);
  if (!iso) return finish(name, "the disc image could not be read");
  std::string kind, cab;
  find_installer(iso.get(), &kind, &cab);
  if (kind != "installshield") {
    if (kind == "installshield3")
      return finish(name, "this disc uses InstallShield 3 (data.z), which isn't supported yet");
    if (kind == "msi")
      return finish(name, "this disc uses Windows Installer (.msi), which isn't supported yet");
    return finish(name, "no InstallShield setup (data1.cab) on this disc; if the game runs "
                        "from the CD it is already in your library");
  }
  io_ctx ctx;
  ctx.iso = iso.get();
  unshield_set_log_level(0);
  const std::string open_name = "iso:" + cab;
  Unshield* u = unshield_open2(open_name.c_str(), &k_io, &ctx);
  if (!u) return finish(name, "the InstallShield cabinets on this disc could not be opened");

  const std::string dest = games_dir + "\\" + name;
  if (!make_dirs(u8w(dest))) {
    unshield_close(u);
    return finish(name, "could not create the game folder");
  }
  const int count = unshield_file_count(u);
  int saved = 0, failed = 0, valid = 0;
  for (int i = 0; i < count; ++i)
    if (unshield_file_is_valid(u, i)) ++valid;
  char line[512];
  snprintf(line, sizeof(line), "disc-install: '%s' %s -> %s (%d files)", image.c_str(),
           cab.c_str(), dest.c_str(), valid);
  longan::log_line(line);
  int done = 0;
  for (int i = 0; i < count; ++i) {
    if (!unshield_file_is_valid(u, i)) continue;
    ++done;
    if ((done & 7) == 1 || done == valid)
      set_phase("Installing from disc: " + std::to_string(done) + "/" + std::to_string(valid) +
                " files");
    const char* fname = unshield_file_name(u, i);
    if (!fname || !*fname) { ++failed; continue; }
    std::string rel = clean_rel_dir(unshield_directory_name(u, unshield_file_directory(u, i)));
    std::string dir = rel.empty() ? dest : dest + "\\" + rel;
    make_dirs(u8w(dir));
    std::string leaf = clean_rel_dir(fname);  // a bare name; strips anything odd
    const size_t cut = leaf.find_last_of('\\');
    if (cut != std::string::npos) leaf = leaf.substr(cut + 1);
    if (leaf.empty()) { ++failed; continue; }
    const std::string out = dir + "\\" + leaf;
    // Pre-1999 cabinets use the "old" compression layout; try that when the
    // normal one fails.
    if (unshield_file_save(u, i, out.c_str()) || unshield_file_save_old(u, i, out.c_str())) {
      ++saved;
    } else {
      ++failed;
      if (failed <= 5) {
        snprintf(line, sizeof(line), "disc-install: could not unpack %s\\%s", rel.c_str(),
                 leaf.c_str());
        longan::log_line(line);
      }
    }
  }
  unshield_close(u);
  iso.reset();
  snprintf(line, sizeof(line), "disc-install: %d unpacked, %d failed", saved, failed);
  longan::log_line(line);
  if (saved == 0) return finish(name, "nothing could be unpacked from the disc's cabinets");

  // The disc goes with the game: the library mounts it as D: at launch.
  set_phase("Moving the disc image into the game folder");
  auto move_into = [&](const std::string& src) {
    const size_t c = src.find_last_of("\\/");
    const std::string to = dest + "\\" + (c == std::string::npos ? src : src.substr(c + 1));
    if (!MoveFileExW(u8w(src).c_str(), u8w(to).c_str(), MOVEFILE_COPY_ALLOWED)) {
      snprintf(line, sizeof(line), "disc-install: could not move %s (error %lu)", src.c_str(),
               GetLastError());
      longan::log_line(line);
    }
  };
  const size_t ic = image.find_last_of('\\');
  if (ic == std::string::npos || lower(image.substr(0, ic)) != lower(dest)) {
    if (ends_with_ci(image, ".bin") || ends_with_ci(image, ".img")) {
      const std::string cue = image.substr(0, image.size() - 4) + ".cue";
      if (exists(cue)) move_into(cue);
    }
    move_into(image);
  }
  // A partial install still plays more often than not; the log names what failed.
  finish(name, std::string());
}

void list_dir(const std::string& dir, std::vector<std::pair<std::string, bool>>* out) {
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileExW(u8w(dir + "\\*").c_str(), FindExInfoBasic, &fd,
                              FindExSearchNameMatch, nullptr, 0);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
    char buf[MAX_PATH * 3];
    const int n = WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, buf, sizeof(buf), nullptr,
                                      nullptr);
    if (n <= 0) continue;
    out->push_back({buf, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}

}  // namespace

std::vector<disc_image_info> disc_install_list(const std::string& games_dir) {
  std::vector<disc_image_info> out;
  std::vector<std::pair<std::string, bool>> top;
  list_dir(games_dir, &top);
  std::vector<std::string> rels, installed_rels;
  for (const auto& e : top) {
    if (e.first.empty() || e.first[0] == '.') continue;
    if (!e.second) {
      if (is_image_name(e.first)) rels.push_back(e.first);
      continue;
    }
    std::vector<std::pair<std::string, bool>> sub;
    list_dir(games_dir + "\\" + e.first, &sub);
    bool game_files = false;
    for (const auto& s : sub)
      if (s.second || ends_with_ci(s.first, ".exe")) game_files = true;
    for (const auto& s : sub)
      if (!s.second && is_image_name(s.first)) {
        rels.push_back(e.first + "\\" + s.first);
        if (game_files) installed_rels.push_back(rels.back());
      }
  }
  for (const std::string& rel : rels) {
    std::string path = games_dir + "\\" + rel;
    // A .cue stands for its track; a .bin/.img that a .cue beside it names is listed once.
    if (ends_with_ci(rel, ".cue")) continue;
    disc_image_info info;
    info.rel = rel;
    info.path = path;
    info.installed = std::find(installed_rels.begin(), installed_rels.end(), rel) != installed_rels.end();
    trt_iso* iso = trt_iso_open(path.c_str());
    if (!iso) continue;  // not a disc image (a .bin that is something else)
    trt_iso_info ii{};
    trt_iso_get_info(iso, &ii);
    info.bytes = ii.image_bytes;
    char label[64] = {0};
    if (trt_iso_volume_label(iso, label, sizeof(label)) > 0) info.label = label;
    std::string cab;
    find_installer(iso, &info.installer, &cab);
    trt_iso_close(iso);
    out.push_back(info);
  }
  return out;
}

bool disc_install_start(const std::string& games_dir, const std::string& rel,
                        const std::string& name_in, std::string* err) {
  if (rel.empty() || rel.find("..") != std::string::npos || rel[0] == '\\' || rel[0] == '/' ||
      rel.find(':') != std::string::npos || !is_image_name(rel) || ends_with_ci(rel, ".cue")) {
    *err = "unknown disc image";
    return false;
  }
  const std::string image = games_dir + "\\" + rel;
  if (!exists(image)) {
    *err = "disc image not found";
    return false;
  }
  bool expected = false;
  if (!g_active.compare_exchange_strong(expected, true)) {
    *err = "another disc install is already running";
    return false;
  }
  std::string name = clean_game_name(name_in);
  // The image already sits in its own folder with nothing else to run there
  // ("Tonka\\Tonka.iso"): install into that folder instead of a new one.
  bool in_place = false;
  const size_t slash = rel.find('\\');
  if (slash != std::string::npos) {
    std::vector<std::pair<std::string, bool>> sub;
    list_dir(games_dir + "\\" + rel.substr(0, slash), &sub);
    in_place = true;
    for (const auto& e : sub)
      if (e.second || !(is_image_name(e.first) || ends_with_ci(e.first, ".txt") ||
                        ends_with_ci(e.first, ".jpg") || ends_with_ci(e.first, ".png")))
        in_place = false;
    if (in_place) name = rel.substr(0, slash);
  }
  if (name.empty()) {
    trt_iso* iso = trt_iso_open(image.c_str());
    if (iso) {
      char label[64] = {0};
      if (trt_iso_volume_label(iso, label, sizeof(label)) > 0) name = clean_game_name(pretty_label(label));
      trt_iso_close(iso);
    }
  }
  if (name.empty()) {
    const size_t c = rel.find_last_of('\\');
    std::string f = c == std::string::npos ? rel : rel.substr(c + 1);
    name = clean_game_name(f.substr(0, f.size() - 4));
  }
  if (name.empty()) name = "Disc game";
  if (!in_place)
    name = longan::unique_install_name(name, [&](const std::string& n) {
      return exists(games_dir + "\\" + n);
    });
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_phase = "Opening the disc";
    g_has_result = false;
  }
  std::thread(install_job, games_dir, image, name).detach();
  return true;
}

bool disc_install_phase(std::string* phase) {
  if (!g_active) return false;
  std::lock_guard<std::mutex> lk(g_mu);
  *phase = g_phase;
  return true;
}

bool disc_install_take_result(std::string* game, std::string* error) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (!g_has_result) return false;
  g_has_result = false;
  *game = g_result_game;
  *error = g_result_error;
  return true;
}
