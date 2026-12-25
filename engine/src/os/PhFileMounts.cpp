#include "os/PhFileMounts.hpp"

#include "core/PhString.hpp"
#include "os/PhFilePack.hpp"
#include "os/PhFilePath.hpp"

#include <atomic>
#include <mutex>
#include <set>
#include <shared_mutex>

namespace fs = std::filesystem;

namespace {

struct Mount {
  // As it was given and, last, as the file system names it: paths come as
  // either.
  std::vector<fs::path> spellings;
  std::shared_ptr<const PhFilePack> pack;
  fs::path written;
  fs::path realWritten; // as the file system names it
};

std::shared_mutex g_mutex;
std::vector<Mount> g_mounts;
// Without any, which is everywhere but in an exported application, no path
// waits for the others.
std::atomic<bool> g_any{false};

bool isSamePart(const fs::path &a, const fs::path &b) {
#if defined(PH_PLATFORM_LINUX)
  return a == b;
#else
  return a == b || PhString::toLower(PhFilePath::toUtf8(a)) ==
                       PhString::toLower(PhFilePath::toUtf8(b));
#endif
}

// `path` from `folder`: "." is the folder itself, empty is not in it.
fs::path within(const fs::path &path, const fs::path &folder) {
  auto part = path.begin();
  for (const fs::path &expected : folder) {
    if (expected.empty()) // a separator at the end
      continue;
    if (part == path.end() || !isSamePart(*part, expected))
      return {};
    ++part;
  }
  fs::path rest;
  for (; part != path.end(); ++part)
    if (!part->empty())
      rest /= *part;
  return rest.empty() ? fs::path(".") : rest;
}

struct Place {
  Mount mount;
  fs::path rest;
};

std::optional<Place> find(const fs::path &given) {
  if (!g_any.load(std::memory_order_acquire) || !given.is_absolute())
    return std::nullopt;
  const fs::path path = given.lexically_normal();
  std::shared_lock lock(g_mutex);
  for (const Mount &mount : g_mounts)
    for (const fs::path &folder : mount.spellings)
      if (fs::path rest = within(path, folder); !rest.empty())
        return Place{mount, std::move(rest)};
  return std::nullopt;
}

std::string nameOf(const fs::path &rest) {
  std::string name = PhFilePath::toUtf8(rest.lexically_normal());
  for (char &c : name)
    if (c == '\\')
      c = '/';
  return name == "." ? std::string() : name;
}

} // namespace

void PhFileMounts::mount(const fs::path &folder,
                         std::shared_ptr<const PhFilePack> pack,
                         fs::path written) {
  Mount mount;
  mount.spellings.push_back(fs::absolute(folder).lexically_normal());
  std::error_code failed;
  if (const fs::path real = fs::weakly_canonical(folder, failed);
      !failed && real != mount.spellings.front())
    mount.spellings.push_back(real);
  mount.pack = std::move(pack);
  mount.written = fs::absolute(written).lexically_normal();
  mount.realWritten = fs::weakly_canonical(mount.written, failed);
  if (failed)
    mount.realWritten = mount.written;
  std::unique_lock lock(g_mutex);
  g_mounts.push_back(std::move(mount));
  g_any.store(true, std::memory_order_release);
}

void PhFileMounts::clear() {
  std::unique_lock lock(g_mutex);
  g_mounts.clear();
  g_any.store(false, std::memory_order_release);
}

fs::path PhFileMounts::toRead(const fs::path &path) {
  const auto place = find(path);
  if (!place || place->rest == ".")
    return path;
  const fs::path written = place->mount.written / place->rest;
  std::error_code none;
  if (fs::is_regular_file(written, none))
    return written;
  const std::string name = nameOf(place->rest);
  if (place->mount.pack->has(name) || place->mount.pack->isFolder(name) ||
      fs::exists(path, none))
    return path;
  return written;
}

fs::path PhFileMounts::toWrite(const fs::path &path) {
  const auto place = find(path);
  return place ? place->mount.written / place->rest : path;
}

fs::path PhFileMounts::toFolder(const fs::path &given) {
  if (!g_any.load(std::memory_order_acquire) || !given.is_absolute())
    return given;
  const fs::path path = given.lexically_normal();
  std::shared_lock lock(g_mutex);
  for (const Mount &mount : g_mounts)
    for (const fs::path &folder : {mount.written, mount.realWritten})
      if (const fs::path rest = within(path, folder); !rest.empty())
        return rest == "." ? mount.spellings.back()
                           : mount.spellings.back() / rest;
  return given;
}

std::optional<PhFileMounts::Packed> PhFileMounts::packed(const fs::path &path) {
  const auto place = find(path);
  if (!place)
    return std::nullopt;
  std::string name = nameOf(place->rest);
  if (!place->mount.pack->has(name) && !place->mount.pack->isFolder(name))
    return std::nullopt;
  return Packed{place->mount.pack, std::move(name)};
}

std::optional<std::vector<fs::path>>
PhFileMounts::list(const fs::path &folder) {
  const auto place = find(folder);
  if (!place)
    return std::nullopt;
  const std::string name = nameOf(place->rest);
  const std::string prefix = name.empty() ? name : name + "/";
  std::set<fs::path> found;
  for (const std::string &file : place->mount.pack->files())
    if (const fs::path rest =
            within(PhFilePath::fromUtf8(file), PhFilePath::fromUtf8(name));
        prefix.empty() || !rest.empty())
      found.insert(prefix.empty() ? PhFilePath::fromUtf8(file) : rest);
  for (const fs::path &root : {folder, place->mount.written / place->rest}) {
    std::error_code failed;
    for (auto it = fs::recursive_directory_iterator(
             root, fs::directory_options::skip_permission_denied, failed);
         !failed && it != fs::recursive_directory_iterator();
         it.increment(failed))
      if (std::error_code none; it->is_regular_file(none))
        found.insert(it->path().lexically_relative(root));
  }
  std::vector<fs::path> files;
  for (const fs::path &file : found)
    files.push_back(folder / file);
  return files;
}
