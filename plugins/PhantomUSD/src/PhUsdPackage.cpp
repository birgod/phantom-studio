#include "PhUsdPackage.hpp"

#include "os/PhFilePath.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <system_error>
#include <vector>

#include <pxr/usd/sdf/zipFile.h>

namespace fs = std::filesystem;

namespace {

std::string genericUtf8(const fs::path &path) {
  std::string text = PhFilePath::toUtf8(path);
  std::ranges::replace(text, '\\', '/');
  return text;
}

} // namespace

fs::path phUsdFreshFolder() {
  static std::atomic<int> count{0};
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return fs::temp_directory_path() /
         ("ph-usd-" + std::to_string(now) + "-" + std::to_string(++count));
}

bool phUsdPack(const fs::path &folder, const fs::path &root,
               const std::string &package) {
  std::vector<fs::path> others;
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(folder, error);
       !error && it != fs::recursive_directory_iterator(); it.increment(error))
    if (it->is_regular_file() && it->path() != folder / root)
      others.push_back(it->path().lexically_relative(folder));
  if (error)
    return false;
  std::ranges::sort(others);
  auto writer = pxr::SdfZipFileWriter::CreateNew(package);
  const auto add = [&](const fs::path &file) {
    return !writer.AddFile(PhFilePath::toUtf8(folder / file), genericUtf8(file))
                .empty();
  };
  return writer && add(root) && std::ranges::all_of(others, add) &&
         writer.Save();
}
