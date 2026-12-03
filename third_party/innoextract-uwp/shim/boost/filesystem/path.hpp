// boost::filesystem for innoextract on the UWP host, on top of std::filesystem
// (Boost.Filesystem's Windows code is desktop-only: CreateFileW and friends are
// outside the app partition; the MSVC STL's std::filesystem is not).
// Narrow strings are UTF-8 both ways, as innoextract expects (it imbues a UTF-8
// codecvt into boost::filesystem::path on Windows).
#ifndef TIRAMISU_BOOSTFS_SHIM_PATH_HPP
#define TIRAMISU_BOOSTFS_SHIM_PATH_HPP

#include <filesystem>
#include <memory>
#include <string>

namespace boost {
namespace filesystem {

class path : public std::filesystem::path {
 public:
  typedef std::filesystem::path base;
  path() {}
  path(const base& p) : base(p) {}
  path(base&& p) : base(std::move(p)) {}
  path(const std::string& s) : base(from_u8(s)) {}
  path(const char* s) : base(from_u8(s)) {}
  path(const std::wstring& s) : base(s) {}
  path(const wchar_t* s) : base(s) {}
  path& operator=(const std::string& s) { base::operator=(from_u8(s)); return *this; }
  path& operator=(const char* s) { base::operator=(from_u8(s)); return *this; }

  std::string string() const { return to_u8(base::u8string()); }
  std::string generic_string() const { return to_u8(base::generic_u8string()); }
  path filename() const { return path(base::filename()); }
  path parent_path() const { return path(base::parent_path()); }
  path stem() const { return path(base::stem()); }
  path extension() const { return path(base::extension()); }
  path& operator/=(const path& p) { base::operator/=(static_cast<const base&>(p)); return *this; }
  path& operator/=(const std::string& s) { return *this /= path(s); }
  path& operator/=(const char* s) { return *this /= path(s); }
  friend path operator/(const path& a, const path& b) { path r(a); r /= b; return r; }
  friend path operator/(const path& a, const std::string& b) { path r(a); r /= path(b); return r; }
  friend path operator/(const path& a, const char* b) { path r(a); r /= path(b); return r; }

 private:
  static base from_u8(const std::string& s) {
    return base(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
  }
  static std::string to_u8(const std::u8string& s) {
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
  }
};

}  // namespace filesystem
}  // namespace boost

#endif
