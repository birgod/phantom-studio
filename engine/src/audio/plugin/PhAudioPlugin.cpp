#include "audio/plugin/PhAudioPlugin.hpp"

#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <system_error>

namespace fs = std::filesystem;

namespace {

int64_t writtenAt(const fs::path &path) {
  std::error_code error;
  const auto time = fs::last_write_time(path, error);
  return error ? 0 : static_cast<int64_t>(time.time_since_epoch().count());
}

// When what is there was last written: of a bundle, the newest of the files a
// plugin's installer replaces.
std::string stampOf(const fs::path &path) {
  int64_t newest = writtenAt(path);
  std::error_code error;
  int looked = 0;
  if (fs::is_directory(path, error)) {
    for (fs::recursive_directory_iterator
             at(path, fs::directory_options::skip_permission_denied, error),
         end;
         !error && at != end && looked < 200; at.increment(error), ++looked)
      if (at.depth() < 3) {
        newest = std::max(newest, writtenAt(at->path()));
      } else {
        at.disable_recursion_pending();
      }
  }
  return std::format("{}", newest);
}

} // namespace

std::vector<PhAudioPluginCandidate>
PhAudioPluginFormat::find(std::span<const std::string> folders,
                          std::string_view extension) {
  std::vector<PhAudioPluginCandidate> found;
  const std::string wanted = PhString::toLower(std::string(extension));
  for (const std::string &folder : folders) {
    std::error_code error;
    fs::recursive_directory_iterator at(
        PhFilePath::fromUtf8(folder),
        fs::directory_options::follow_directory_symlink |
            fs::directory_options::skip_permission_denied,
        error);
    for (const fs::recursive_directory_iterator end; !error && at != end;
         at.increment(error)) {
      if (PhString::toLower(PhFilePath::toUtf8(at->path().extension())) ==
          wanted) {
        // A bundle is a folder, and what is in it is its own business.
        at.disable_recursion_pending();
        const std::string path = PhFilePath::toUtf8(at->path());
        if (std::ranges::none_of(
                found, [&](const auto &each) { return each.path == path; }))
          found.push_back({path, stampOf(at->path())});
      } else if (at.depth() > 4) {
        at.disable_recursion_pending();
      }
    }
  }
  std::ranges::sort(found, {}, &PhAudioPluginCandidate::path);
  return found;
}
