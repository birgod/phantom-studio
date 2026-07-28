#include "PhPluginManifest.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include <sstream>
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
  manifest.defaultEnabled = plugin["default_enabled"].value_or(true);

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
  PhType<PhPluginDependency>("PhPluginDependency")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhPluginDependency::id)
      .property("version", &PhPluginDependency::version)
      .property("optional", &PhPluginDependency::optional)
      .property("link", &PhPluginDependency::link);

  PhType<PhPluginLicense>("PhPluginLicense")
      .module("Plugin")
      .constructor<>()
      .property("name", &PhPluginLicense::name)
      .property("spdx", &PhPluginLicense::spdx)
      .property("file", &PhPluginLicense::file);

  PhType<PhPluginManifest>("PhPluginManifest")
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
      .property("defaultEnabled", &PhPluginManifest::defaultEnabled)
      .property("depends", &PhPluginManifest::depends)
      .property("licenses", &PhPluginManifest::licenses)
      .property("assetRoot", &PhPluginManifest::assetRoot);
}
