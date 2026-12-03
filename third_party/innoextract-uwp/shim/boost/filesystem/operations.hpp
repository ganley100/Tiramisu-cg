// see path.hpp
#ifndef TIRAMISU_BOOSTFS_SHIM_OPERATIONS_HPP
#define TIRAMISU_BOOSTFS_SHIM_OPERATIONS_HPP

#include <boost/filesystem/path.hpp>
#include <ctime>
#include <system_error>

namespace boost {
namespace filesystem {

typedef std::filesystem::filesystem_error filesystem_error;
inline bool exists(const path& p) { std::error_code ec; return std::filesystem::exists(p, ec); }
inline bool is_directory(const path& p) { std::error_code ec; return std::filesystem::is_directory(p, ec); }
inline bool is_regular_file(const path& p) { std::error_code ec; return std::filesystem::is_regular_file(p, ec); }
inline bool create_directory(const path& p) { return std::filesystem::create_directory(p); }
inline bool create_directories(const path& p) { return std::filesystem::create_directories(p); }
inline bool remove(const path& p) { return std::filesystem::remove(p); }
inline std::uintmax_t remove_all(const path& p) { return std::filesystem::remove_all(p); }
inline path current_path() { return path(std::filesystem::current_path()); }
// no symbolic links in the app container (only the RAR path asks for one)
inline void create_symlink(const path&, const path&) {
  throw std::filesystem::filesystem_error("symbolic links are not available",
                                          std::make_error_code(std::errc::operation_not_supported));
}
inline std::uintmax_t file_size(const path& p) { return std::filesystem::file_size(p); }
// innoextract sets each file's original time; not kept on the console
inline void last_write_time(const path&, std::time_t) {}

}  // namespace filesystem
}  // namespace boost

#endif
