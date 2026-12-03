// see path.hpp
#ifndef TIRAMISU_BOOSTFS_SHIM_FSTREAM_HPP
#define TIRAMISU_BOOSTFS_SHIM_FSTREAM_HPP

#include <boost/filesystem/path.hpp>
#include <fstream>

namespace boost {
namespace filesystem {

template <class Base, std::ios_base::openmode Default>
class path_stream : public Base {
 public:
  path_stream() {}
  explicit path_stream(const path& p, std::ios_base::openmode m = Default) : Base(p, m) {}
  void open(const path& p, std::ios_base::openmode m = Default) { Base::open(p, m); }
};
typedef path_stream<std::ifstream, std::ios_base::in> ifstream;
typedef path_stream<std::ofstream, std::ios_base::out> ofstream;
typedef path_stream<std::fstream, std::ios_base::in | std::ios_base::out> fstream;

}  // namespace filesystem
}  // namespace boost

#endif
