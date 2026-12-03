// see path.hpp
#ifndef TIRAMISU_BOOSTFS_SHIM_DIRECTORY_HPP
#define TIRAMISU_BOOSTFS_SHIM_DIRECTORY_HPP

#include <boost/filesystem/path.hpp>

namespace boost {
namespace filesystem {

class directory_entry {
 public:
  explicit directory_entry(const std::filesystem::directory_entry& e) : p_(e.path()) {}
  const filesystem::path& path() const { return p_; }
 private:
  filesystem::path p_;
};

class directory_iterator {
 public:
  directory_iterator() {}
  explicit directory_iterator(const path& p) : it_(p) { load(); }
  const directory_entry& operator*() const { return *cur_; }
  const directory_entry* operator->() const { return &*cur_; }
  directory_iterator& operator++() { ++it_; load(); return *this; }
  bool operator==(const directory_iterator& o) const { return it_ == o.it_; }
  bool operator!=(const directory_iterator& o) const { return it_ != o.it_; }
 private:
  void load() {
    if (it_ != std::filesystem::directory_iterator()) cur_ = std::make_shared<directory_entry>(*it_);
  }
  std::filesystem::directory_iterator it_;
  std::shared_ptr<directory_entry> cur_;
};

}  // namespace filesystem
}  // namespace boost

#endif
