#include "os/PhFilePath.hpp"

#include "os/PhEnvironment.hpp"
#include "os/PhFileMounts.hpp"

#include <algorithm>
#include <map>
#include <mutex>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

namespace {

struct PathState {
  std::string organizationName;
  std::string applicationName = "PhantomStudio";

  std::filesystem::path assetsRoot;
  std::filesystem::path projectRoot;
  // As userRootChosen: project:// is the current directory until one is set.
  bool projectRootChosen = false;
  std::filesystem::path userRoot;
  // Set by setUserRoot, unlike userRoot, which also caches the default:
  // local:// follows a root someone chose.
  bool userRootChosen = false;
  std::filesystem::path localRoot;
  std::filesystem::path cacheRoot;
  std::filesystem::path exeRoot;
  std::filesystem::path trashRoot;
  // One per loaded plugin, keyed by manifest id.
  std::map<std::string, std::filesystem::path, std::less<>> pluginRoots;
};

PathState &state() {
  static PathState s;
  return s;
}

std::mutex &stateMutex() {
  static std::mutex m;
  return m;
}

std::filesystem::path joinRoot(std::filesystem::path root,
                               std::string_view prefix, std::string_view path) {
  std::string_view relative = path.substr(prefix.size());
  while (!relative.empty() &&
         (relative.front() == '/' || relative.front() == '\\'))
    relative.remove_prefix(1);
  if (relative.empty())
    return std::move(root);

  std::string normalized(relative);
  std::replace(normalized.begin(), normalized.end(), '\\', '/');
  return std::move(root) / PhFilePath::fromUtf8(normalized);
}

// The folder an application's files are in, under that of its organization
// when it has one: two called the same, from two of them, stay apart.
std::filesystem::path applicationFolder(const PathState &s) {
  return PhFilePath::fromUtf8(s.organizationName) /
         PhFilePath::fromUtf8(s.applicationName);
}

std::filesystem::path userHome() {
#if defined(PH_PLATFORM_WINDOWS)
  const auto home = PhEnvironment::get("USERPROFILE");
#else
  const auto home = PhEnvironment::get("HOME");
#endif
  return home ? PhFilePath::fromUtf8(*home) : std::filesystem::current_path();
}

#if defined(PH_PLATFORM_WINDOWS)
std::filesystem::path machineDataRoot(const PathState &s) {
  if (const auto localAppData = PhEnvironment::get("LOCALAPPDATA"))
    return PhFilePath::fromUtf8(*localAppData) / applicationFolder(s);
  return userHome() / "AppData" / "Local" / applicationFolder(s);
}
#endif

std::filesystem::path userCacheRoot(const PathState &s) {
#if defined(PH_PLATFORM_WINDOWS)
  // Beside local://, whose plugins/ would otherwise share cache://plugins.
  return machineDataRoot(s) / "cache";
#elif defined(PH_PLATFORM_MACOS)
  return userHome() / "Library" / "Caches" / applicationFolder(s);
#else
  if (const auto xdgCacheHome = PhEnvironment::get("XDG_CACHE_HOME"))
    return PhFilePath::fromUtf8(*xdgCacheHome) / applicationFolder(s);
  return userHome() / ".cache" / applicationFolder(s);
#endif
}

} // namespace

void PhFilePath::setApplicationInfo(std::string organizationName,
                                    std::string applicationName) {
  std::lock_guard lock(stateMutex());
  auto &s = state();
  s.organizationName = std::move(organizationName);
  s.applicationName =
      applicationName.empty() ? "PhantomStudio" : std::move(applicationName);
  s.userRoot.clear();
  s.cacheRoot.clear();
}

void PhFilePath::setAssetsRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().assetsRoot = std::move(rootPath);
}

void PhFilePath::setPluginRoot(const std::string &id,
                               std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().pluginRoots[id] = std::move(rootPath);
}

void PhFilePath::clearPluginRoot(const std::string &id) {
  std::lock_guard lock(stateMutex());
  state().pluginRoots.erase(id);
}

std::filesystem::path PhFilePath::pluginRoot(const std::string &id) {
  std::lock_guard lock(stateMutex());
  auto it = state().pluginRoots.find(id);
  return it != state().pluginRoots.end() ? it->second : std::filesystem::path{};
}

void PhFilePath::setProjectRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  auto &s = state();
  s.projectRoot = std::move(rootPath);
  s.projectRootChosen = !s.projectRoot.empty();
}

bool PhFilePath::isProjectRootChosen() {
  std::lock_guard lock(stateMutex());
  return state().projectRootChosen;
}

void PhFilePath::setUserRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  auto &s = state();
  s.userRoot = std::move(rootPath);
  s.userRootChosen = !s.userRoot.empty();
}

void PhFilePath::setLocalRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().localRoot = std::move(rootPath);
}

void PhFilePath::setCacheRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().cacheRoot = std::move(rootPath);
}

void PhFilePath::setExeRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().exeRoot = std::move(rootPath);
}

void PhFilePath::setTrashRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().trashRoot = std::move(rootPath);
}

std::filesystem::path PhFilePath::trashRoot() {
  std::lock_guard lock(stateMutex());
  return state().trashRoot;
}

std::filesystem::path PhFilePath::assetsRoot() {
  std::lock_guard lock(stateMutex());
  auto &root = state().assetsRoot;
  if (root.empty())
    root = defaultAssetsRoot();
  return root;
}

std::filesystem::path PhFilePath::projectRoot() {
  std::lock_guard lock(stateMutex());
  auto &root = state().projectRoot;
  if (root.empty())
    root = defaultProjectRoot();
  return root;
}

std::filesystem::path PhFilePath::userRoot() {
  std::lock_guard lock(stateMutex());
  auto &root = state().userRoot;
  if (root.empty())
    root = defaultUserRoot();
  return root;
}

std::filesystem::path PhFilePath::localRoot() {
  {
    std::lock_guard lock(stateMutex());
    const auto &s = state();
    if (!s.localRoot.empty())
      return s.localRoot;
#if defined(PH_PLATFORM_WINDOWS)
    if (!s.userRootChosen)
      return machineDataRoot(s);
#endif
  }
  return userRoot();
}

std::filesystem::path PhFilePath::cacheRoot() {
  std::lock_guard lock(stateMutex());
  auto &root = state().cacheRoot;
  if (root.empty())
    root = defaultCacheRoot();
  return root;
}

std::filesystem::path PhFilePath::exeRoot() {
  std::lock_guard lock(stateMutex());
  auto &root = state().exeRoot;
  if (root.empty())
    root = defaultExeRoot();
  return root;
}

std::filesystem::path PhFilePath::resolve(std::string_view path) {
  return PhFileMounts::toRead(locate(path));
}

std::filesystem::path PhFilePath::resolveForWriting(std::string_view path) {
  return PhFileMounts::toWrite(locate(path));
}

std::filesystem::path PhFilePath::locate(std::string_view path) {
  if (path.starts_with(AssetsPrefix))
    return joinRoot(assetsRoot(), AssetsPrefix, path);
  if (path.starts_with(ProjectPrefix))
    return joinRoot(projectRoot(), ProjectPrefix, path);
  if (path.starts_with(UserPrefix))
    return joinRoot(userRoot(), UserPrefix, path);
  if (path.starts_with(LocalPrefix))
    return joinRoot(localRoot(), LocalPrefix, path);
  if (path.starts_with(CachePrefix))
    return joinRoot(cacheRoot(), CachePrefix, path);
  if (path.starts_with(ExePrefix))
    return joinRoot(exeRoot(), ExePrefix, path);
  if (path.starts_with(PluginPrefix)) {
    // The id is the first segment after the prefix; the rest is relative to
    // that plugin's bundle.
    std::string_view rest = path.substr(PluginPrefix.size());
    const size_t slash = rest.find('/');
    const std::string id(
        slash == std::string_view::npos ? rest : rest.substr(0, slash));
    const auto root = pluginRoot(id);
    if (root.empty())
      return fromUtf8(path);
    return slash == std::string_view::npos
               ? root
               : joinRoot(root, "", rest.substr(slash + 1));
  }
  return fromUtf8(path);
}

std::string PhFilePath::resolveString(std::string_view path) {
  return toUtf8(resolve(path));
}

std::string PhFilePath::shorten(std::string_view path) {
  if (path.empty() || hasVirtualPrefix(path))
    return std::string(path);

  std::error_code ec;
  std::filesystem::path absolute =
      std::filesystem::weakly_canonical(fromUtf8(path), ec);
  if (ec)
    absolute = std::filesystem::absolute(fromUtf8(path), ec);
  if (ec)
    return std::string(path);
  absolute = PhFileMounts::toFolder(absolute);

  // Most specific root first: assets:// lives inside project://.
  const std::pair<std::string_view, std::filesystem::path> roots[] = {
      {AssetsPrefix, assetsRoot()},
      {ProjectPrefix, projectRoot()},
  };

  for (const auto &[prefix, root] : roots) {
    if (root.empty())
      continue;
    std::error_code rec;
    std::filesystem::path rootAbs =
        std::filesystem::weakly_canonical(root, rec);
    if (rec)
      rootAbs = root;

    const std::filesystem::path relative = absolute.lexically_relative(rootAbs);
    if (relative.empty())
      continue;
    const std::string first = toUtf8(*relative.begin());
    if (first.empty() || first == "." || first == "..")
      continue;

    std::string result(prefix);
    std::string rel = toUtf8(relative);
    std::replace(rel.begin(), rel.end(), '\\', '/');
    result += rel;
    return result;
  }
  return std::string(path);
}

std::filesystem::path PhFilePath::fromUtf8(std::string_view path) {
#if defined(__cpp_char8_t)
  std::u8string u8;
  u8.reserve(path.size());
  for (char c : path)
    u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(c)));
  return std::filesystem::path(u8);
#else
  return std::filesystem::u8path(path.begin(), path.end());
#endif
}

std::string PhFilePath::toUtf8(const std::filesystem::path &path) {
  const auto u8 = path.u8string();
#if defined(__cpp_char8_t)
  return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
#else
  return std::string(u8.begin(), u8.end());
#endif
}

bool PhFilePath::hasVirtualPrefix(std::string_view path) {
  return path.starts_with(AssetsPrefix) || path.starts_with(ProjectPrefix) ||
         path.starts_with(UserPrefix) || path.starts_with(LocalPrefix) ||
         path.starts_with(CachePrefix) || path.starts_with(ExePrefix) ||
         path.starts_with(PluginPrefix);
}

std::filesystem::path PhFilePath::defaultAssetsRoot() {
  auto &project = state().projectRoot;
  return (project.empty() ? std::filesystem::current_path() : project) /
         "assets";
}

std::filesystem::path PhFilePath::defaultProjectRoot() {
  return std::filesystem::current_path();
}

std::filesystem::path PhFilePath::defaultUserRoot() {
  auto &s = state();
  char *pref =
      SDL_GetPrefPath(s.organizationName.c_str(), s.applicationName.c_str());
  if (!pref)
    return userHome() / fromUtf8(s.applicationName);

  std::filesystem::path result = fromUtf8(pref);
  SDL_free(pref);
  return result;
}

std::filesystem::path PhFilePath::defaultCacheRoot() {
  return userCacheRoot(state());
}

std::filesystem::path PhFilePath::defaultExeRoot() {
  const char *basePath = SDL_GetBasePath();
  if (basePath && *basePath) {
    // SDL ends it with a separator, after which a path has no filename and is
    // its own folder's parent.
    std::filesystem::path root = fromUtf8(basePath);
    return root.has_filename() ? root : root.parent_path();
  }
  return std::filesystem::current_path();
}
