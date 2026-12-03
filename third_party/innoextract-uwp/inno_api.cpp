// third_party/innoextract-uwp/inno_api.cpp - the host's entry point into
// innoextract: unpack an Inno Setup installer (a GOG offline installer, with
// its setup-*.bin parts beside it) into a folder, without running it.
#include "inno_api.h"

#include <exception>
#include <mutex>
#include <string>

#include <boost/cstdint.hpp>

#include "cli/extract.hpp"
#include "util/console.hpp"
#include "util/log.hpp"

#include <cstdio>

extern void (*inno_progress_hook)(boost::uint64_t, boost::uint64_t);
extern void (*inno_log_hook)(int, const std::string&);

// util/windows.cpp (wmain, console set-up) is not built: no console on the
// Xbox. These are the two pieces of it the rest of innoextract calls.
namespace util {
int isatty(int) { return 0; }
int console_width() { return 80; }
}  // namespace util

namespace {
std::mutex g_one;  // innoextract keeps global state: one unpack at a time
inno_progress_fn g_progress = nullptr;
void* g_ctx = nullptr;
std::string g_last_error;
std::string g_log;
void on_progress(boost::uint64_t done, boost::uint64_t total) {
  if (g_progress) g_progress(g_ctx, (unsigned long long)done, (unsigned long long)total);
}
void on_log(int level, const std::string& text) {
  if (level >= 2) g_last_error = text;  // Warning = 2, Error = 3
  if (g_log.size() < 16384) g_log += (level >= 3 ? "error: " : level == 2 ? "warning: " : "") + text + "\n";
}
}  // namespace

extern "C" int inno_extract(const char* installer_utf8, const char* out_dir_utf8,
                            inno_progress_fn progress, void* ctx, char* err, size_t err_size,
                            char* log, size_t log_size) {
  std::lock_guard<std::mutex> lk(g_one);
  g_progress = progress;
  g_ctx = ctx;
  g_last_error.clear();
  g_log.clear();
  inno_progress_hook = on_progress;
  inno_log_hook = on_log;
  int rc = 0;
  std::string what;
  const size_t errors_before = logger::total_errors;
  try {
    color::init(color::disable, color::disable);
    progress::set_enabled(false);  // no console bar; the hook still sees every update
    extract_options o;
    o.extract = true;
    o.silent = true;
    o.gog = true;          // GOG installers: setup-*.bin parts
    o.gog_galaxy = true;   // GOG Galaxy-style split files, re-assembled
    o.language_only = false;
    o.collisions = OverwriteCollisions;
    o.filenames.set_expand(true);  // {app}\x -> app/x (the host moves app/ up)
    o.output_dir = boost::filesystem::path(std::string(out_dir_utf8));
    process_file(boost::filesystem::path(std::string(installer_utf8)), o);
    if (logger::total_errors != errors_before) {
      rc = 2;
      what = g_last_error.empty() ? "some files could not be unpacked" : g_last_error;
    }
  } catch (const std::exception& e) {
    rc = 1;
    what = e.what();
  } catch (...) {
    rc = 1;
    what = "unknown error";
  }
  inno_progress_hook = nullptr;
  inno_log_hook = nullptr;
  g_progress = nullptr;
  if (err && err_size) {
    snprintf(err, err_size, "%s", what.c_str());
  }
  if (log && log_size) snprintf(log, log_size, "%s", g_log.c_str());
  return rc;
}
