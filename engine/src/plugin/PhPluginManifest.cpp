#include "plugin/PhPluginManifest.hpp"

#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string_view>

#include <toml++/toml.hpp>

namespace {

// Templated on the view type: toml++ hands back a mutable view from a mutable
// table and a const one otherwise, and both read the same here.
template <typename View> std::string stringAt(const View &node) {
  return node.template value_or<std::string>(std::string{});
}

// Re-serialized rather than sliced out of the source text: toml++ does not hand
// back the original span, and a round trip is stable enough for something the
// engine only forwards.
std::string tableToString(const toml::table &table) {
  std::ostringstream text;
  text << table;
  return text.str();
}

std::vector<long> versionParts(std::string_view version) {
  std::vector<long> parts;
  size_t start = 0;
  while (start <= version.size()) {
    const size_t end = version.find('.', start);
    const auto piece = version.substr(
        start, end == std::string_view::npos ? end : end - start);
    parts.push_back(std::strtol(std::string(piece).c_str(), nullptr, 10));
    if (end == std::string_view::npos)
      break;
    start = end + 1;
  }
  return parts;
}

// -1, 0, 1. Missing components count as 0, so "1.2" and "1.2.0" are equal.
int compareVersions(const std::string &left, const std::string &right) {
  const auto a = versionParts(left);
  const auto b = versionParts(right);
  for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
    const long x = i < a.size() ? a[i] : 0;
    const long y = i < b.size() ? b[i] : 0;
    if (x != y)
      return x < y ? -1 : 1;
  }
  return 0;
}

std::string trim(std::string_view text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string_view::npos)
    return {};
  const auto last = text.find_last_not_of(" \t");
  return std::string(text.substr(first, last - first + 1));
}

} // namespace

const PhPluginLibrary *
PhPluginManifest::libraryFor(const std::string &platform) const {
  for (const auto &library : libraries)
    if (library.platform == platform)
      return &library;
  return nullptr;
}

std::string PhPluginManifest::extension(const std::string &name) const {
  for (const auto &[key, value] : extensions)
    if (key == name)
      return value;
  return {};
}

std::string PhPluginManifest::platformTag() {
#if defined(PH_PLATFORM_WINDOWS)
  const std::string os = "windows";
#elif defined(PH_PLATFORM_MACOS)
  const std::string os = "macos";
#elif defined(PH_PLATFORM_LINUX)
  const std::string os = "linux";
#else
  const std::string os = "unknown";
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
  const std::string arch = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
  const std::string arch = "x64";
#else
  const std::string arch = "unknown";
#endif

  return os + "-" + arch;
}

bool PhPluginManifest::satisfies(const std::string &version,
                                 const std::string &range) {
  if (range.empty())
    return true;

  size_t start = 0;
  while (start <= range.size()) {
    const size_t end = range.find(',', start);
    const auto piece =
        trim(range.substr(start, end == std::string::npos ? end : end - start));
    if (end == std::string::npos)
      start = range.size() + 1;
    else
      start = end + 1;
    if (piece.empty())
      continue;

    // Longest operators first, or ">=" reads as ">".
    std::string op = ">=";
    std::string bound = piece;
    for (const auto *candidate : {">=", "<=", "==", "!=", ">", "<", "="}) {
      if (piece.starts_with(candidate)) {
        op = candidate;
        bound = trim(piece.substr(std::string_view(candidate).size()));
        break;
      }
    }
    if (bound.empty())
      return false;

    const int order = compareVersions(version, bound);
    const bool ok = (op == ">=")   ? order >= 0
                    : (op == "<=") ? order <= 0
                    : (op == ">")  ? order > 0
                    : (op == "<")  ? order < 0
                    : (op == "!=") ? order != 0
                                   : order == 0;
    if (!ok)
      return false;
  }
  return true;
}

PhPluginManifest PhPluginManifest::load(const std::string &bundleDir,
                                        std::string *error) {
  PhPluginManifest manifest;
  const auto path = PhFilePath::resolve(bundleDir) / "plugin.toml";

  toml::table table;
  try {
    PhFile file(PhFilePath::toUtf8(path));
    if (!file.open(PhFile::ReadOnly | PhFile::Text)) {
      if (error)
        *error = "cannot read plugin.toml";
      return manifest;
    }
    table = toml::parse(file.readAll());
  } catch (const std::exception &e) {
    if (error)
      *error = e.what();
    return manifest;
  }

  const auto plugin = table["plugin"];
  manifest.id = stringAt(plugin["id"]);
  if (manifest.id.empty()) {
    if (error)
      *error = "plugin.id is missing";
    return manifest;
  }

  manifest.name = stringAt(plugin["name"]);
  manifest.version = stringAt(plugin["version"]);
  manifest.module = stringAt(plugin["module"]);
  manifest.api = stringAt(plugin["api"]);
  manifest.author = stringAt(plugin["author"]);
  manifest.description = stringAt(plugin["description"]);
  manifest.icon = stringAt(plugin["icon"]);
  manifest.category = stringAt(plugin["category"]);
  manifest.resident = plugin["resident"].value_or(false);

  if (manifest.name.empty())
    manifest.name = manifest.id;

  if (const auto *depends = table["depends"].as_array()) {
    for (const auto &entry : *depends) {
      const auto *item = entry.as_table();
      if (!item)
        continue;
      PhPluginDependency dependency;
      dependency.id = (*item)["id"].value_or(std::string{});
      if (dependency.id.empty())
        continue;
      dependency.version = (*item)["version"].value_or(std::string{});
      dependency.link = (*item)["link"].value_or(false);
      // A linked dependency is part of this plugin's own image; it cannot be
      // absent and still leave something loadable.
      dependency.optional =
          !dependency.link && (*item)["optional"].value_or(false);
      manifest.depends.push_back(std::move(dependency));
    }
  }

  if (const auto *libraries = table["library"].as_array()) {
    for (const auto &entry : *libraries) {
      const auto *item = entry.as_table();
      if (!item)
        continue;
      PhPluginLibrary library;
      library.platform = (*item)["platform"].value_or(std::string{});
      library.module = (*item)["module"].value_or(std::string{});
      if (library.platform.empty() || library.module.empty())
        continue;
      if (const auto *preload = (*item)["preload"].as_array())
        for (const auto &value : *preload)
          if (auto name = value.value<std::string>())
            library.preload.push_back(*name);
      manifest.libraries.push_back(std::move(library));
    }
  }

  if (const auto *licenses = table["license"].as_array()) {
    for (const auto &entry : *licenses) {
      const auto *item = entry.as_table();
      if (!item)
        continue;
      PhPluginLicense license;
      license.name = (*item)["name"].value_or(std::string{});
      license.spdx = (*item)["spdx"].value_or(std::string{});
      license.file = (*item)["file"].value_or(std::string{});
      manifest.licenses.push_back(std::move(license));
    }
  }

  if (const auto *files = table["export"]["project_files"].as_array())
    for (const auto &value : *files)
      if (auto path = value.value<std::string>())
        manifest.exportFiles.push_back(*path);
  manifest.exportShips = table["export"]["ship"].value_or(true);

  if (table["assets"].as_table())
    manifest.assetRoot = stringAt(table["assets"]["root"]);

  if (const auto *extensions = table["extensions"].as_table())
    for (const auto &[key, value] : *extensions)
      if (const auto *sub = value.as_table())
        manifest.extensions.emplace_back(std::string(key.str()),
                                         tableToString(*sub));

  return manifest;
}

PH_REGISTRATION {
  PhType<PhPluginDependency>("PluginDependency")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhPluginDependency::id)
      .property("version", &PhPluginDependency::version)
      .property("optional", &PhPluginDependency::optional)
      .property("link", &PhPluginDependency::link);

  PhType<PhPluginLicense>("PluginLicense")
      .module("Plugin")
      .constructor<>()
      .property("name", &PhPluginLicense::name)
      .property("spdx", &PhPluginLicense::spdx)
      .property("file", &PhPluginLicense::file);

  PhType<PhPluginManifest>("PluginManifest")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhPluginManifest::id)
      .property("name", &PhPluginManifest::name)
      .property("version", &PhPluginManifest::version)
      .property("module", &PhPluginManifest::module)
      .property("api", &PhPluginManifest::api)
      .property("author", &PhPluginManifest::author)
      .property("description", &PhPluginManifest::description)
      .property("icon", &PhPluginManifest::icon)
      .property("category", &PhPluginManifest::category)
      .property("resident", &PhPluginManifest::resident)
      .meta(PhMeta::Description,
            "Once loaded it stays until the process ends (a runtime that "
            "cannot leave the process)")
      .property("depends", &PhPluginManifest::depends)
      .property("licenses", &PhPluginManifest::licenses)
      .property("assetRoot", &PhPluginManifest::assetRoot)
      .property("exportFiles", &PhPluginManifest::exportFiles)
      .meta(PhMeta::Description,
            "What the plugin made in the open project and needs where an "
            "export of it runs, relative to the project; {platform} is the "
            "platform tag")
      .property("exportShips", &PhPluginManifest::exportShips)
      .meta(PhMeta::Description,
            "Whether an export carries the plugin where the project uses it; "
            "what it made for the project is carried either way");
}
