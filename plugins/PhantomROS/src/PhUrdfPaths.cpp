#include "PhUrdfPaths.hpp"

#include <os/PhFilePath.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhRosRuntime.hpp"
#include "PhRosSettings.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string_view>

#include <pugixml.hpp>

namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
constexpr char kPathSeparator = ';';
#else
constexpr char kPathSeparator = ':';
#endif

std::vector<std::string> splitPaths(std::string_view list, char separator) {
  std::vector<std::string> paths;
  size_t start = 0;
  while (start <= list.size()) {
    const size_t end = list.find(separator, start);
    std::string_view part = list.substr(start, end == std::string_view::npos
                                                   ? std::string_view::npos
                                                   : end - start);
    while (!part.empty() && std::isspace(static_cast<unsigned char>(part[0])))
      part.remove_prefix(1);
    while (!part.empty() &&
           std::isspace(static_cast<unsigned char>(part.back())))
      part.remove_suffix(1);
    if (!part.empty())
      paths.emplace_back(part);
    if (end == std::string_view::npos)
      break;
    start = end + 1;
  }
  return paths;
}

std::vector<std::string> envPaths(const char *name) {
  const char *value = std::getenv(name);
  return value ? splitPaths(value, kPathSeparator) : std::vector<std::string>{};
}

bool isFile(const fs::path &path) {
  std::error_code ec;
  return fs::is_regular_file(path, ec);
}

// Whether `directory` is package `name`: its package.xml says so.
bool isPackage(const fs::path &directory, const std::string &name) {
  const fs::path manifest = directory / "package.xml";
  if (!isFile(manifest))
    return false;
  pugi::xml_document document;
  if (!document.load_file(manifest.c_str()))
    return false;
  return document.child("package").child_value("name") == name;
}

// Package `name` somewhere under `directory`, as colcon and rospack find one:
// by the name its package.xml gives, whatever its folder is called. A package
// is not looked inside, nor is a hidden folder; `depth` bounds the rest.
fs::path findPackageUnder(const fs::path &directory, const std::string &name,
                          int depth) {
  if (isPackage(directory, name))
    return directory;
  if (depth <= 0 || isFile(directory / "package.xml"))
    return {};
  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(
           directory, fs::directory_options::skip_permission_denied, ec)) {
    if (!entry.is_directory(ec) ||
        entry.path().filename().string().starts_with("."))
      continue;
    if (fs::path found = findPackageUnder(entry.path(), name, depth - 1);
        !found.empty())
      return found;
  }
  return {};
}

// The folder and every one above it.
std::vector<fs::path> ancestors(fs::path directory) {
  std::vector<fs::path> chain;
  while (!directory.empty()) {
    chain.push_back(directory);
    fs::path parent = directory.parent_path();
    if (parent == directory)
      break;
    directory = std::move(parent);
  }
  return chain;
}

// ROS's prefixes, where an installed package is share/<name>.
std::vector<std::string> rosPrefixes() {
  std::vector<std::string> prefixes = envPaths("AMENT_PREFIX_PATH");
  if (const auto *settings = PhSettingsServer::section<PhRosSettings>();
      settings && !settings->rosRoot.empty())
    prefixes.push_back(settings->rosRoot);
  if (const char *root = std::getenv("PH_ROS_ROOT"); root && *root)
    prefixes.emplace_back(root);
  if (std::string root = PhRosRuntime::rosRoot(); !root.empty())
    prefixes.push_back(std::move(root));
#ifdef PH_ROS_BUILD_ROOT
  prefixes.emplace_back(PH_ROS_BUILD_ROOT);
#endif
  return prefixes;
}

// "C:/meshes/arm.stl" out of "file:///C:/meshes/arm.stl", "/opt/arm.stl" out
// of "file:///opt/arm.stl".
std::string stripFileScheme(std::string_view uri) {
  uri.remove_prefix(std::string_view("file://").size());
  if (uri.size() >= 3 && uri[0] == '/' &&
      std::isalpha(static_cast<unsigned char>(uri[1])) && uri[2] == ':')
    uri.remove_prefix(1);
  return std::string(uri);
}

} // namespace

PhUrdfPaths::PhUrdfPaths(const std::string &urdfPath)
    : _urdfDirectory(PhFilePath::toUtf8(
          fs::absolute(PhFilePath::fromUtf8(urdfPath)).parent_path())) {}

void PhUrdfPaths::setSearchPaths(std::vector<std::string> paths) {
  _searchPaths = std::move(paths);
  _searchPathsSet = true;
}

std::string PhUrdfPaths::findPackage(const std::string &name) const {
  if (name.empty())
    return {};
  if (const auto it = _packages.find(name); it != _packages.end())
    return it->second;

  const auto found = [&]() -> fs::path {
    // Around the URDF: the package it is in, a sibling in a workspace's src,
    // an install space's share.
    for (const fs::path &directory :
         ancestors(PhFilePath::fromUtf8(_urdfDirectory))) {
      for (const fs::path &candidate :
           {directory, directory / name, directory / "share" / name})
        if (isPackage(candidate, name))
          return candidate;
    }

    std::vector<std::string> searchPaths = _searchPaths;
    if (!_searchPathsSet)
      if (const auto *settings = PhSettingsServer::section<PhRosSettings>())
        searchPaths = splitPaths(settings->packagePaths, ';');
    for (const std::string &path : envPaths("ROS_PACKAGE_PATH"))
      searchPaths.push_back(path);
    // A workspace's src holds packages a folder or two down, named however.
    constexpr int kSearchDepth = 3;
    for (const std::string &path : searchPaths) {
      const fs::path directory = PhFilePath::fromUtf8(path);
      if (const fs::path installed = directory / "share" / name;
          isPackage(installed, name))
        return installed;
      if (fs::path found = findPackageUnder(directory, name, kSearchDepth);
          !found.empty())
        return found;
    }

    for (const std::string &prefix : rosPrefixes()) {
      const fs::path candidate = PhFilePath::fromUtf8(prefix) / "share" / name;
      if (isPackage(candidate, name))
        return candidate;
    }
    return {};
  }();

  std::string directory = found.empty() ? "" : PhFilePath::toUtf8(found);
  _packages.emplace(name, directory);
  return directory;
}

std::string PhUrdfPaths::resolve(const std::string &uri) const {
  if (uri.empty())
    return {};

  constexpr std::string_view kPackage = "package://";
  if (uri.starts_with(kPackage)) {
    const std::string_view rest = std::string_view(uri).substr(kPackage.size());
    const size_t slash = rest.find('/');
    if (slash == std::string_view::npos)
      return {};
    const std::string package(rest.substr(0, slash));
    const fs::path relative = PhFilePath::fromUtf8(rest.substr(slash + 1));
    if (const std::string directory = findPackage(package); !directory.empty())
      if (const fs::path file = PhFilePath::fromUtf8(directory) / relative;
          isFile(file))
        return PhFilePath::toUtf8(file);
    // No package.xml to go by: a folder of that name around the URDF, or the
    // path within the package from one of the URDF's folders.
    for (const fs::path &directory :
         ancestors(PhFilePath::fromUtf8(_urdfDirectory))) {
      if (const fs::path file = directory / package / relative; isFile(file))
        return PhFilePath::toUtf8(file);
      if (const fs::path file = directory / relative; isFile(file))
        return PhFilePath::toUtf8(file);
    }
    return {};
  }

  fs::path path = PhFilePath::fromUtf8(
      uri.starts_with("file://") ? stripFileScheme(uri) : uri);
  if (path.is_relative())
    path = PhFilePath::fromUtf8(_urdfDirectory) / path;
  return isFile(path) ? PhFilePath::toUtf8(path.lexically_normal()) : "";
}
