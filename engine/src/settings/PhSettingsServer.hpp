#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "settings/PhSettings.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhArchive;
class PhVariant;

// What one property of a section offers a caller outside the process.
struct PhSettingsPropertyInfo {
  std::string name;
  std::string type;
  std::string description;
  bool readOnly = false;
  // Reads only as "<set>" / "<unset>", and writes are refused.
  bool secret = false;
};

// A section as it is addressed from outside: { settings: <section> } for
// object_get / object_set / object_describe.
struct PhSettingsSectionInfo {
  std::string section; // the reflected type name
  std::string scope;   // Project (committed) / User (this machine)
  std::string domain;  // Runtime (honoured by the engine) / Editor (GUI only)
  std::string description;
  std::vector<PhSettingsPropertyInfo> properties;
};

// Owns one instance of every registered PhSettings section and moves their
// values to and from disk.
//
// Sections are discovered from the type registry, not from a list here, so a
// plugin that registers a section is saved, restored and shown without this
// file knowing it exists. Files are one per (scope, domain) pair:
//
//   Project / Runtime   <project>/settings.toml    committed
//   Project / Editor    <project>/editor.toml      committed
//   User    / Runtime   <user>/settings.toml       personal
//   User    / Editor    <user>/editor.toml         personal
//
// Only values that differ from the section's freshly constructed defaults are
// written, so a file stays small and a changed default reaches everyone who had
// not overridden it.
// What PhSettingsServer tells.
struct PH_API PhSettingsChangedEvent {
  // The section's type, for C++ to compare (not reflected).
  PhTypeInfo *type = nullptr;
  // Its reflected name ("AgentSettings").
  std::string section;
  // Empty when the whole section changed (load, reset).
  std::string property;
};

class PH_API PhSettingsServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSettingsServer();
  ~PhSettingsServer() override;

  PhSettingsServer(const PhSettingsServer &) = delete;
  PhSettingsServer &operator=(const PhSettingsServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Picks up sections registered after initialize() -- a plugin loaded later,
  // or a test's own type -- with what the files already read say of them.
  // Existing instances are kept.
  void discoverSections();
  // The reverse, before a plugin's library goes: its sections are its objects.
  // What they say is kept as the entries of an unknown section are.
  void forgetSectionsOf(const std::string &plugin);

  // The single instance of a section. Null before the server is initialized or
  // if the type is not a registered section.
  template <typename T> static T *section() {
    return static_cast<T *>(sectionRaw(PhTypeRegistry::getType<T>()));
  }
  static void *sectionRaw(PhTypeInfo *type);

  void *findSection(PhTypeInfo *type) const;
  std::vector<PhTypeInfo *> sectionTypes() const;

  // Every section described, without any of their values: what there is to
  // read, and which values are secrets.
  std::vector<PhSettingsSectionInfo> sections() const;
  std::vector<PhTypeInfo *> sectionTypes(PhSettingsScope scope,
                                         PhSettingsDomain domain) const;

  static PhSettingsScope scopeOf(PhTypeInfo *type);
  static PhSettingsDomain domainOf(PhTypeInfo *type);

  // The User / Runtime sections in the file at path hold wherever this
  // machine's own file does not speak of them. For an application that comes
  // with a first answer to what each machine says for itself, which hardware
  // its outputs go to above all. Before initialize().
  void setUserDefaults(const std::string &path);

  static std::string fileName(PhSettingsDomain domain);
  // Path a (scope, domain) pair is stored at. Project paths are virtual
  // ("project://..."), so they follow the loaded project.
  static std::string standardPath(PhSettingsScope scope,
                                  PhSettingsDomain domain);

  // Persistence. A file with no registered sections is left untouched rather
  // than rewritten empty. Entries the current build does not know (a plugin
  // that is not loaded) are preserved verbatim across a save.
  //
  // Loading replaces: the sections that live in a file end up as that file
  // says, and at their defaults wherever it says nothing -- including when it
  // does not exist. A file holds only differences from the defaults, so that
  // is the only reading under which opening one project after another gives
  // the second project its own settings. loadFile() returns whether the file
  // was there and readable; the sections are replaced either way.
  bool loadFile(PhSettingsScope scope, PhSettingsDomain domain,
                const std::string &path);
  bool saveFile(PhSettingsScope scope, PhSettingsDomain domain,
                const std::string &path) const;
  // What the file of section says of it: the values that are not the
  // defaults. An empty object for one that is not there.
  PhArchive changesOf(const std::string &section) const;

  // A scope's own files, both domains. The two scopes become readable at
  // different moments: User settings depend on nothing and are loaded as the
  // server initializes, so every subsystem can honour them while starting up.
  // Project settings need a loaded project and arrive with PhEngine::load().
  void loadScope(PhSettingsScope scope);
  void saveScope(PhSettingsScope scope) const;

  void loadAll();
  void saveAll() const;

  // The mutation entry point: applies the value, then notifies. Editing a
  // section's member directly skips both -- call notifyChanged() if you do.
  bool setValue(PhTypeInfo *type, const std::string &property,
                const PhVariant &value);
  void resetToDefaults(PhTypeInfo *type);
  void notifyChanged(PhTypeInfo *type, const std::string &property);

  // After a value is set (setValue, notifyChanged) or a whole section is
  // (load, reset), on the thread that set it.
  PhSignal<PhSettingsChangedEvent> &changed();
};
