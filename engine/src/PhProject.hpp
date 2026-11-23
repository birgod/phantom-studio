#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// The project the engine has open (PhEngine::openProject): a folder with a
// phantom.toml, its assets under it. phantom.toml holds only what has to be
// read before any subsystem is up -- the name, where the assets are; the rest
// of a project is its settings (PhSettingsServer, Project scope).
class PH_API PhProject {
public:
  const std::string &getName() const { return _name; }
  // The folder phantom.toml is in.
  const std::string &getRoot() const { return _root; }
  const std::string &getAssetsRoot() const { return _assetsRoot; }
  std::string getFile() const;

  // phantom.toml and the project's settings, written.
  bool save() const;

  // A new project in `folder`, made if it is not there: phantom.toml, an
  // assets folder, and a .gitignore for what is this machine's (unless the
  // folder has one). False when it cannot be written.
  static bool create(const std::string &folder, const std::string &name);

private:
  friend class PhEngine;
  // Reads `folderOrFile` (a folder, or its phantom.toml); false when there is
  // no project file there or it cannot be read.
  bool read(const std::string &folderOrFile);

  std::string _name = "MyProject";
  std::string _root;
  // As phantom.toml says it: relative to the root.
  std::string _assets = "assets";
  std::string _assetsRoot;
};
