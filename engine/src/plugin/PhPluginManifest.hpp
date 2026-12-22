#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <utility>
#include <vector>

// plugin.toml, parsed.
//
// The manifest is the one thing readable without mapping the plugin, which is
// what makes dependency resolution, platform selection and "why is this plugin
// not loading" answerable before any plugin code runs. Both the engine and the
// build read it: cmake/PhPlugin.cmake turns the same file into CMake variables
// (via tools/plugin/manifest.py), so a dependency is declared once.
struct PH_API PhPluginDependency {
  std::string id;
  std::string version; // semver range, empty for "any"
  bool optional = false;
  // The dependency's library is linked into this plugin (a shared base class,
  // not a registered implementation). Implies a hard dependency.
  bool link = false;
};

// One platform's binaries. `preload` names libraries to map, in order, before
// the plugin's own module -- the deterministic answer where RPATH cannot reach
// (Windows above all).
struct PH_API PhPluginLibrary {
  std::string platform; // "linux-x64", "windows-x64", ...
  std::string module;   // bundle-relative path to the plugin's shared object
  std::vector<std::string> preload;
};

struct PH_API PhPluginLicense {
  std::string name;
  std::string spdx;
  std::string file; // bundle-relative
};

struct PH_API PhPluginManifest {
  std::string id;
  std::string name;
  std::string version;
  std::string module; // reflection module name
  std::string api;    // engine ABI epoch this plugin was built against
  std::string author;
  std::string description;
  std::string icon;     // bundle-relative
  std::string category; // groups the plugin in the settings list
  // Once loaded it stays until the process ends: it starts a runtime that
  // cannot leave the process (CoreCLR, Go, an interpreter whose extension
  // modules cannot be imported twice). A project that does not use it leaves
  // it running, and the next start leaves it out.
  bool resident = false;

  std::vector<PhPluginDependency> depends;
  std::vector<PhPluginLibrary> libraries;
  std::vector<PhPluginLicense> licenses;

  std::string assetRoot; // bundle-relative; empty when the plugin ships none

  // [export] project_files: what this plugin made in the open project on this
  // machine and needs where an export of it runs (packages it installed, code
  // it compiled), relative to the project's root. "{platform}" is the platform
  // tag. The export copies those there are to the same place.
  std::vector<std::string> exportFiles;
  // [export] ship: whether an export carries the plugin where the project uses
  // it. False for one that is only for making things (a compiler), whose
  // exportFiles are what it leaves for the project to run on without it.
  // PhExportSettings::include ships it all the same.
  bool exportShips = true;

  // [extensions.*] verbatim, keyed by sub-table name. The engine never
  // interprets these: PhantomPython reads "python", an ML plugin reads its own.
  // Keeping them opaque is what stops this schema from growing a field per
  // consumer.
  std::vector<std::pair<std::string, std::string>> extensions;

  bool isValid() const { return !id.empty(); }

  // The library entry for `platform`, or null when the plugin does not ship
  // one -- which is a normal, quiet outcome for a plugin built elsewhere.
  const PhPluginLibrary *libraryFor(const std::string &platform) const;

  // The verbatim TOML of one [extensions.<name>] table, or empty.
  std::string extension(const std::string &name) const;

  // Parses <bundleDir>/plugin.toml. Returns an invalid manifest when the file
  // is missing or malformed; `error` receives the reason when non-null.
  static PhPluginManifest load(const std::string &bundleDir,
                               std::string *error = nullptr);

  // The tag this build matches against [[library]].platform.
  static std::string platformTag();

  // Does `version` satisfy `range`?
  //
  // A range is a comma-separated list of comparators, all of which must hold:
  // ">=0.2, <0.4". A bare version means ">=" of it, so "0.2" reads the way
  // people write it. An empty range accepts anything. Versions compare
  // component-wise as numbers, missing components as 0, so "1.2" < "1.2.1".
  static bool satisfies(const std::string &version, const std::string &range);
};
