#include "PhFilePath.hpp"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <cstdlib>
#include <mutex>

namespace {

struct PathState {
  std::string organizationName = "PhantomStudio";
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

bool startsWith(std::string_view value, std::string_view prefix) {
  return value.size() >= prefix.size() &&
         value.substr(0, prefix.size()) == prefix;
}

std::filesystem::path joinRoot(std::filesystem::path root,
                               std::string_view prefix, std::string_view path) {
  std::string_view relative = path.substr(prefix.size());
  while (!relative.empty() &&
         (relative.front() == '/' || relative.front() == '\\'))
    relative.remove_prefix(1);
  return relative.empty() ? std::move(root)
                          : (std::move(root) / std::string(relative));
}

std::filesystem::path userHome() {
  if (const char *home = std::getenv("HOME"); home && *home)
    return home;
  if (const char *profile = std::getenv("USERPROFILE"); profile && *profile)
    return profile;
  return std::filesystem::current_path();
}

std::filesystem::path userCacheRoot(const std::string &appName) {
#if defined(PH_PLATFORM_WINDOWS)
  if (const char *localAppData = std::getenv("LOCALAPPDATA");
      localAppData && *localAppData)
    return std::filesystem::path(localAppData) / appName;
  return userHome() / "AppData" / "Local" / appName;
#elif defined(PH_PLATFORM_MACOS)
  return userHome() / "Library" / "Caches" / appName;
#else
  if (const char *xdgCacheHome = std::getenv("XDG_CACHE_HOME");
      xdgCacheHome && *xdgCacheHome)
    return std::filesystem::path(xdgCacheHome) / appName;
  return userHome() / ".cache" / appName;
#endif
}

} // namespace

void PhFilePath::setApplicationInfo(std::string organizationName,
                                    std::string applicationName) {
  std::lock_guard lock(stateMutex());
  auto &s = state();
  s.organizationName =
      organizationName.empty() ? "PhantomStudio" : std::move(organizationName);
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
  if (startsWith(path, AssetsPrefix))
    return joinRoot(assetsRoot(), AssetsPrefix, path);
  if (startsWith(path, ProjectPrefix))
    return joinRoot(projectRoot(), ProjectPrefix, path);
  if (startsWith(path, UserPrefix))
    return joinRoot(userRoot(), UserPrefix, path);
  if (startsWith(path, CachePrefix))
    return joinRoot(cacheRoot(), CachePrefix, path);
  if (startsWith(path, ExePrefix))
    return joinRoot(exeRoot(), ExePrefix, path);
  return std::filesystem::path(std::string(path));
}

std::string PhFilePath::resolveString(std::string_view path) {
  return resolve(path).string();
}

bool PhFilePath::hasVirtualPrefix(std::string_view path) {
  return startsWith(path, AssetsPrefix) || startsWith(path, ProjectPrefix) ||
         startsWith(path, UserPrefix) || startsWith(path, CachePrefix) ||
         startsWith(path, ExePrefix);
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
    return userHome() / s.applicationName;

  std::filesystem::path result(pref);
  SDL_free(pref);
  return result;
}

std::filesystem::path PhFilePath::defaultCacheRoot() {
  return userCacheRoot(state().applicationName);
}

std::filesystem::path PhFilePath::defaultExeRoot() {
  const char *basePath = SDL_GetBasePath();
  if (basePath && *basePath)
    return basePath;
  return std::filesystem::current_path();
}
