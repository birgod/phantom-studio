#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// What becomes of edits not yet written when the project they belong to
// closes (PhEngine::openProject / closeProject).
enum class PhUnsavedChanges {
  // Nothing closes while there are any: the call fails, naming them.
  Refuse,
  Save,
  Discard,
};

// The project a PhEngine signal is about.
struct PH_API PhProjectEvent {
  std::string name;
  std::string root;
};

// What a new project can start from (PhProject::create): a folder holding a
// project's files and a template.toml saying what it is.
struct PH_API PhProjectTemplate {
  // Empty for the empty project; the folder's name for the engine's own;
  // "<plugin id>/<folder>" for a plugin's.
  std::string id;
  std::string name;
  std::string description;
  // The plugin it came with; empty for the engine's own.
  std::string plugin;
  // Where its files are; empty for the empty project.
  std::string folder;
  // Lower first; ties by name.
  int order = 0;
};

struct PH_API PhRecentProject {
  std::string name;
  std::string root;
  // False once its phantom.toml is gone (moved, deleted, a drive not there).
  bool exists = false;
};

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

  // A new project in `folder`, made if it is not there: the files of the
  // template named `templateId` (templates(); empty for none), phantom.toml
  // under `name`, an assets folder, and a .gitignore for what is this
  // machine's (unless the folder has one). Files already in the folder are
  // kept. False, with the reason in `error`, when the folder already holds a
  // project, there is no such template, or it cannot be written.
  static bool create(const std::string &folder, const std::string &name,
                     const std::string &templateId = {},
                     std::string *error = nullptr);
  // The same, from the files of another project (Save As): what is only this
  // machine's (.phantom) stays behind.
  static bool createFrom(const std::string &folder, const std::string &name,
                         const std::string &sourceRoot,
                         std::string *error = nullptr);

  // The empty project first, then the engine's own (exe://templates) and
  // those of the loaded plugins (<bundle>/templates), by order then name.
  static std::vector<PhProjectTemplate> templates();

private:
  friend class PhEngine;
  friend class PhRecentProjects;
  // Reads `folderOrFile` (a folder, or its phantom.toml); false when there is
  // no project file there or it cannot be read.
  bool read(const std::string &folderOrFile);

  std::string _name = "MyProject";
  std::string _root;
  // As phantom.toml says it: relative to the root.
  std::string _assets = "assets";
  std::string _assetsRoot;
};

// The projects this person opened, latest first. Kept by the front end a
// person opens projects in (the editor), so a show machine's runtime and the
// tests leave the list alone.
class PH_API PhRecentProjects : public PhSettings {
public:
  static constexpr size_t kLimit = 12;

  std::vector<std::string> roots;

  // `root` to the front; false before the settings server is up.
  static bool remember(const std::string &root);
  static bool forget(const std::string &root);
  static std::vector<PhRecentProject> list();
};
