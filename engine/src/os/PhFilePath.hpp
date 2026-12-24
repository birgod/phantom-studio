#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>
#include <string_view>

class PH_API PhFilePath {
public:
  static constexpr std::string_view AssetsPrefix = "assets://";
  static constexpr std::string_view ProjectPrefix = "project://";
  static constexpr std::string_view UserPrefix = "user://";
  // The user's files that belong to this machine: plugin binaries, logs. On
  // Windows they stay out of the roaming profile (%APPDATA%), which is copied
  // at every sign-in; elsewhere, and once the user root is set (--user-dir, a
  // test), this is the user root.
  static constexpr std::string_view LocalPrefix = "local://";
  static constexpr std::string_view CachePrefix = "cache://";
  static constexpr std::string_view ExePrefix = "exe://";
  // "plugin://<id>/..." -- the only prefix with a name in it, because a plugin
  // root is one per loaded plugin rather than one per process.
  static constexpr std::string_view PluginPrefix = "plugin://";

  static void setApplicationInfo(std::string organizationName,
                                 std::string applicationName);

  static void setAssetsRoot(std::filesystem::path rootPath);
  static void setProjectRoot(std::filesystem::path rootPath);
  static void setUserRoot(std::filesystem::path rootPath);
  static void setLocalRoot(std::filesystem::path rootPath);
  static void setCacheRoot(std::filesystem::path rootPath);
  static void setExeRoot(std::filesystem::path rootPath);
  // Where PhFile::moveToTrash puts what it removes. Empty, the default, is the
  // OS trash; a test sets its own so it does not fill the user's.
  static void setTrashRoot(std::filesystem::path rootPath);

  // Bundle directory of a loaded plugin, so "plugin://<id>/..." resolves.
  // PhPluginServer registers one as it maps each plugin and drops it on
  // unload; nothing else should be writing here.
  static void setPluginRoot(const std::string &id,
                            std::filesystem::path rootPath);
  static void clearPluginRoot(const std::string &id);
  // Empty when no plugin of that id is loaded.
  static std::filesystem::path pluginRoot(const std::string &id);

  static std::filesystem::path assetsRoot();
  static std::filesystem::path projectRoot();
  // Whether setProjectRoot named one. Without, projectRoot() is the current
  // directory, which is no project's.
  static bool isProjectRootChosen();
  static std::filesystem::path userRoot();
  static std::filesystem::path localRoot();
  static std::filesystem::path cacheRoot();
  static std::filesystem::path exeRoot();
  static std::filesystem::path trashRoot();

  // In an exported project (PhFileMounts) this is where the file is to be
  // read; one that is about to be written over is at resolveForWriting().
  static std::filesystem::path resolve(std::string_view path);
  static std::filesystem::path resolveForWriting(std::string_view path);
  static std::string resolveString(std::string_view path);

  // Reverse of resolve(): rewrite an absolute path that lives inside a project
  // root back to its virtual form (assets:// preferred over project://). Paths
  // already virtual, or outside every project root, are returned unchanged so
  // external references keep their absolute path.
  static std::string shorten(std::string_view path);
  static std::filesystem::path fromUtf8(std::string_view path);
  static std::string toUtf8(const std::filesystem::path &path);
  static bool hasVirtualPrefix(std::string_view path);

private:
  static std::filesystem::path locate(std::string_view path);
  static std::filesystem::path defaultAssetsRoot();
  static std::filesystem::path defaultProjectRoot();
  static std::filesystem::path defaultUserRoot();
  static std::filesystem::path defaultCacheRoot();
  static std::filesystem::path defaultExeRoot();
};
