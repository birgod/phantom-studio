#include "PhFilePath.hpp"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <algorithm>
#include <cstdlib>
#include <mutex>

#if defined(PH_PLATFORM_WINDOWS)
#include <windows.h>
#endif

namespace {

struct PathState {
  std::string organizationName;
  std::string applicationName = "PhantomStudio";

  std::filesystem::path assetsRoot;
  std::filesystem::path projectRoot;
  std::filesystem::path userRoot;
  std::filesystem::path cacheRoot;
  std::filesystem::path exeRoot;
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

#if defined(PH_PLATFORM_WINDOWS)
std::filesystem::path windowsKnownFolderEnv(const wchar_t *name) {
  const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
  if (size == 0)
    return {};
  std::wstring value(size, L'\0');
  const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
  if (written == 0 || written >= size)
    return {};
  value.resize(written);
  return std::filesystem::path(value);
}
#endif

std::filesystem::path userHome() {
#if defined(PH_PLATFORM_WINDOWS)
  if (auto profile = windowsKnownFolderEnv(L"USERPROFILE"); !profile.empty())
    return profile;
#endif
  if (const char *home = std::getenv("HOME"); home && *home)
    return PhFilePath::fromUtf8(home);
  if (const char *profile = std::getenv("USERPROFILE"); profile && *profile)
    return PhFilePath::fromUtf8(profile);
  return std::filesystem::current_path();
}

std::filesystem::path userCacheRoot(const std::string &appName) {
#if defined(PH_PLATFORM_WINDOWS)
  if (auto localAppData = windowsKnownFolderEnv(L"LOCALAPPDATA");
      !localAppData.empty())
    return localAppData / PhFilePath::fromUtf8(appName);
  if (const char *localAppData = std::getenv("LOCALAPPDATA");
      localAppData && *localAppData)
    return PhFilePath::fromUtf8(localAppData) / PhFilePath::fromUtf8(appName);
  return userHome() / "AppData" / "Local" / PhFilePath::fromUtf8(appName);
#elif defined(PH_PLATFORM_MACOS)
  return userHome() / "Library" / "Caches" / PhFilePath::fromUtf8(appName);
#else
  if (const char *xdgCacheHome = std::getenv("XDG_CACHE_HOME");
      xdgCacheHome && *xdgCacheHome)
    return PhFilePath::fromUtf8(xdgCacheHome) / PhFilePath::fromUtf8(appName);
  return userHome() / ".cache" / PhFilePath::fromUtf8(appName);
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

void PhFilePath::setProjectRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().projectRoot = std::move(rootPath);
}

void PhFilePath::setUserRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().userRoot = std::move(rootPath);
}

void PhFilePath::setCacheRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().cacheRoot = std::move(rootPath);
}

void PhFilePath::setExeRoot(std::filesystem::path rootPath) {
  std::lock_guard lock(stateMutex());
  state().exeRoot = std::move(rootPath);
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
  if (path.starts_with(AssetsPrefix))
    return joinRoot(assetsRoot(), AssetsPrefix, path);
  if (path.starts_with(ProjectPrefix))
    return joinRoot(projectRoot(), ProjectPrefix, path);
  if (path.starts_with(UserPrefix))
    return joinRoot(userRoot(), UserPrefix, path);
  if (path.starts_with(CachePrefix))
    return joinRoot(cacheRoot(), CachePrefix, path);
  if (path.starts_with(ExePrefix))
    return joinRoot(exeRoot(), ExePrefix, path);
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

  // Most specific root first: assets:// lives inside project://.
  const std::pair<std::string_view, std::filesystem::path> roots[] = {
      {AssetsPrefix, assetsRoot()},
      {ProjectPrefix, projectRoot()},
  };

  for (const auto &[prefix, root] : roots) {
    if (root.empty())
      continue;
    std::error_code rec;
    std::filesystem::path rootAbs = std::filesystem::weakly_canonical(root, rec);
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
         path.starts_with(UserPrefix) || path.starts_with(CachePrefix) ||
         path.starts_with(ExePrefix);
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
  return userCacheRoot(state().applicationName);
}

std::filesystem::path PhFilePath::defaultExeRoot() {
  const char *basePath = SDL_GetBasePath();
  if (basePath && *basePath)
    return fromUtf8(basePath);
  return std::filesystem::current_path();
}
