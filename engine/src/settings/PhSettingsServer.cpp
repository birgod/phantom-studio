#include "settings/PhSettingsServer.hpp"

#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhVariant.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"
#include "settings/PhSettingsMeta.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

// The active server, so section<T>() reads one line at a call site. Set by
// initialize() rather than looked up through PhEngine, so a headless test can
// stand a server up on its own.
PhSettingsServer *g_activeServer = nullptr;

bool archiveEquals(const PhArchive &a, const PhArchive &b) {
  if (a.type() != b.type())
    return false;
  switch (a.type()) {
  case PhArchive::Type::Null:
    return true;
  case PhArchive::Type::Bool:
    return a.asBool() == b.asBool();
  case PhArchive::Type::Int:
    return a.asInt() == b.asInt();
  case PhArchive::Type::Double:
    return a.asDouble() == b.asDouble();
  case PhArchive::Type::String:
    return a.asString() == b.asString();
  case PhArchive::Type::Array: {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (!archiveEquals(a.elements()[i], b.elements()[i]))
        return false;
    return true;
  }
  case PhArchive::Type::Object: {
    if (a.members().size() != b.members().size())
      return false;
    for (const auto &[key, value] : a.members()) {
      const PhArchive *other = b.find(key);
      if (!other || !archiveEquals(value, *other))
        return false;
    }
    return true;
  }
  }
  return false;
}

std::string fileKeyOf(PhSettingsScope scope, PhSettingsDomain domain) {
  return std::string(phSettingsScopeName(scope)) + "/" +
         std::string(phSettingsDomainName(domain));
}

// What the file says; empty when it is not there or not to be read.
std::optional<PhArchive> readTables(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return std::nullopt;
  bool ok = false;
  PhArchive parsed =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML, &ok);
  if (ok && parsed.isObject())
    return parsed;
  PH_LOG_ERROR("settings file '{}' could not be parsed", path);
  return std::nullopt;
}

} // namespace

struct PhSettingsServer::Impl {
  struct Section {
    PhTypeInfo *type = nullptr;
    PhVariant instance; // owns the object
    void *ptr = nullptr;
    PhSettings *settings = nullptr;
  };

  std::vector<Section> sections;
  // PhEngine initializes this server by hand, before the plugins, because which
  // plugins load is itself a setting. The regular subsystem pass then reaches
  // it a second time; the guard makes that a no-op rather than a re-read.
  bool initialized = false;

  // Entries read from a file that no registered section claims -- a plugin that
  // is not loaded. Kept so saving does not delete the settings of whoever opens
  // the same project with that plugin present, and for the section itself, when
  // its plugin comes.
  std::map<std::string, std::vector<PhArchive::Member>> preserved;

  PhSignal<PhSettingsChangedEvent> changed;

  std::string userDefaults;

  static std::string fileKeyOf(PhTypeInfo *type) {
    return ::fileKeyOf(scopeOf(type), domainOf(type));
  }

  static PhArchive changesOf(const Section &section, PhSettingsScope scope);

  Section *find(PhTypeInfo *type) {
    for (auto &section : sections)
      if (section.type == type)
        return &section;
    return nullptr;
  }

  const Section *findByName(const std::string &name) const {
    for (const auto &section : sections)
      if (section.type->name() == name)
        return &section;
    return nullptr;
  }
};

// What of a section goes into its file: the values that are not the defaults.
PhArchive PhSettingsServer::Impl::changesOf(const Section &section,
                                            PhSettingsScope scope) {
  PhArchive changed = PhArchive::object();
  PhTypeInfo *type = section.type;

  // A fresh instance is the definition of "default": comparing against it keeps
  // the file to what someone actually changed, and lets a default move later
  // without stale copies pinning the old value.
  PhVariant defaults = type->create();
  void *defaultPtr = defaults.objectRef().get();
  if (!defaultPtr)
    return changed;

  const PhArchive live = PhReflectionArchive::save(section.ptr, type);
  const PhArchive base = PhReflectionArchive::save(defaultPtr, type);
  for (const auto &[name, value] : live.members()) {
    if (name == "__type")
      continue; // the table is named after the type already
    const PhArchive *defaultValue = base.find(name);
    if (defaultValue && archiveEquals(value, *defaultValue))
      continue;

    PhPropertyInfo *prop = type->findProperty(name);
    if (scope == PhSettingsScope::Project && prop &&
        prop->meta(PhMeta::Secret)) {
      PH_LOG_ERROR("settings property '{}.{}' is a secret and cannot live in "
                   "a committed file -- declare the section as User scope",
                   type->name(), name);
      continue;
    }
    changed[name] = value;
  }
  return changed;
}

PhSettingsServer::PhSettingsServer() : _impl(std::make_unique<Impl>()) {}

PhSettingsServer::~PhSettingsServer() {
  if (g_activeServer == this)
    g_activeServer = nullptr;
}

bool PhSettingsServer::initialize() {
  if (_impl->initialized)
    return true;
  _impl->initialized = true;

  g_activeServer = this;
  discoverSections();
  // User settings answer to no project, so they are in force before the
  // subsystems that read them (GPU, AI) start up.
  loadScope(PhSettingsScope::User);
  return true;
}

void PhSettingsServer::finalize() {
  if (g_activeServer == this)
    g_activeServer = nullptr;
  _impl->preserved.clear();
  _impl->sections.clear();
  _impl->initialized = false;
}

void PhSettingsServer::discoverSections() {
  PhTypeInfo *base = PhTypeRegistry::getType<PhSettings>();
  if (!base)
    return;

  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!type || _impl->find(type))
      continue;

    PhVariant instance = type->create();
    void *ptr = instance.objectRef().get();
    if (!ptr) {
      PH_LOG_ERROR("settings section '{}' cannot be created -- it needs a "
                   "default constructor",
                   type->name());
      continue;
    }

    auto *settings = static_cast<PhSettings *>(type->castTo(ptr, base));
    if (!settings) {
      PH_LOG_ERROR("settings section '{}' does not declare its base "
                   "<PhSettings>",
                   type->name());
      continue;
    }

    if (type->meta(PhMeta::SettingsScope).empty() ||
        type->meta(PhMeta::SettingsDomain).empty()) {
      // Defaulting is deliberate: the safe reading is personal and editor-only,
      // so a forgotten declaration cannot leak into a committed file or change
      // what a build does.
      PH_LOG_WARN("settings section '{}' declares no SettingsScope/Domain "
                  "-- treating it as User/Editor",
                  type->name());
    }

    _impl->sections.push_back({type, std::move(instance), ptr, settings});

    auto &unclaimed = _impl->preserved[Impl::fileKeyOf(type)];
    const auto stored = std::ranges::find(
        unclaimed, type->name(), [](const auto &entry) { return entry.first; });
    if (stored == unclaimed.end())
      continue;
    PhReflectionArchive::load(ptr, type, stored->second);
    unclaimed.erase(stored);
    notifyChanged(type, {});
  }
}

void PhSettingsServer::forgetSectionsOf(const std::string &plugin) {
  std::erase_if(_impl->sections, [&](const Impl::Section &section) {
    if (section.type->owner() != plugin)
      return false;
    if (PhArchive changed = Impl::changesOf(section, scopeOf(section.type));
        !changed.members().empty())
      _impl->preserved[Impl::fileKeyOf(section.type)].emplace_back(
          section.type->name(), std::move(changed));
    return true;
  });
}

void *PhSettingsServer::sectionRaw(PhTypeInfo *type) {
  return g_activeServer ? g_activeServer->findSection(type) : nullptr;
}

void *PhSettingsServer::findSection(PhTypeInfo *type) const {
  const Impl::Section *section = _impl->find(type);
  return section ? section->ptr : nullptr;
}

std::vector<PhTypeInfo *> PhSettingsServer::sectionTypes() const {
  std::vector<PhTypeInfo *> out;
  out.reserve(_impl->sections.size());
  for (const auto &section : _impl->sections)
    out.push_back(section.type);
  return out;
}

std::vector<PhTypeInfo *>
PhSettingsServer::sectionTypes(PhSettingsScope scope,
                               PhSettingsDomain domain) const {
  std::vector<PhTypeInfo *> out;
  for (const auto &section : _impl->sections)
    if (scopeOf(section.type) == scope && domainOf(section.type) == domain)
      out.push_back(section.type);
  return out;
}

PhSettingsScope PhSettingsServer::scopeOf(PhTypeInfo *type) {
  return type ? phParseSettingsScope(type->meta(PhMeta::SettingsScope))
              : PhSettingsScope::User;
}

PhSettingsDomain PhSettingsServer::domainOf(PhTypeInfo *type) {
  return type ? phParseSettingsDomain(type->meta(PhMeta::SettingsDomain))
              : PhSettingsDomain::Editor;
}

std::string PhSettingsServer::fileName(PhSettingsDomain domain) {
  return domain == PhSettingsDomain::Runtime ? "settings.toml" : "editor.toml";
}

std::string PhSettingsServer::standardPath(PhSettingsScope scope,
                                           PhSettingsDomain domain) {
  const std::string file = fileName(domain);
  if (scope == PhSettingsScope::Project)
    return "project://" + file;
  return PhFilePath::toUtf8(PhFilePath::userRoot() /
                            PhFilePath::fromUtf8(file));
}

bool PhSettingsServer::loadFile(PhSettingsScope scope, PhSettingsDomain domain,
                                const std::string &path) {
  // A file only holds what differs from the defaults, so reading one has to
  // mean "this, and the default for everything it does not mention" -- not
  // "this, on top of whatever was here". The second reading is invisible until
  // a second file of the same kind is read: open a project after another one
  // and it runs with the first project's settings wherever its own are silent.
  // The same goes for the entries kept on behalf of sections this build does
  // not know, which would otherwise be written into the next project's file.
  std::optional<PhArchive> found = readTables(path);
  const bool readable = found.has_value();
  PhArchive root = found ? std::move(*found) : PhArchive::object();
  if (scope == PhSettingsScope::User && domain == PhSettingsDomain::Runtime &&
      !_impl->userDefaults.empty())
    if (const auto defaults = readTables(_impl->userDefaults))
      for (const auto &[name, node] : defaults->members())
        if (!root.has(name))
          root[name] = node;

  auto &preserved = _impl->preserved[fileKeyOf(scope, domain)];
  preserved.clear();
  for (const auto &[name, node] : root.members()) {
    const Impl::Section *section = _impl->findByName(name);
    if (!section) {
      preserved.emplace_back(name, node);
      continue;
    }
    // A section that moved scope leaves a stale entry behind; drop it rather
    // than apply it from the wrong file or preserve it forever.
    if (scopeOf(section->type) != scope || domainOf(section->type) != domain)
      PH_LOG_WARN("settings section '{}' found in {} but belongs to {}/{}",
                  name, path, phSettingsScopeName(scopeOf(section->type)),
                  phSettingsDomainName(domainOf(section->type)));
  }

  for (PhTypeInfo *type : sectionTypes(scope, domain)) {
    Impl::Section *section = _impl->find(type);
    if (!section)
      continue;
    PhVariant defaults = type->create();
    void *defaultPtr = defaults.objectRef().get();
    if (!defaultPtr)
      continue;

    const PhArchive before = PhReflectionArchive::save(section->ptr, type);
    PhReflectionArchive::load(section->ptr, type,
                              PhReflectionArchive::save(defaultPtr, type));
    const PhArchive *node = root.find(type->name());
    if (node)
      PhReflectionArchive::load(section->ptr, type, *node);

    // A section the file speaks about is announced, as it always was. One it
    // is silent about is announced only if going back to the defaults changed
    // it: most sections are at their defaults already, and telling every
    // subsystem that nothing happened is not free.
    if (node ||
        !archiveEquals(before, PhReflectionArchive::save(section->ptr, type)))
      notifyChanged(type, {});
  }

  return readable;
}

bool PhSettingsServer::saveFile(PhSettingsScope scope, PhSettingsDomain domain,
                                const std::string &path) const {
  const std::vector<PhTypeInfo *> owned = sectionTypes(scope, domain);
  if (owned.empty())
    return false; // not our file to write

  PhArchive root = PhArchive::object();

  for (PhTypeInfo *type : owned) {
    const Impl::Section *section = _impl->find(type);
    if (!section)
      continue;
    if (PhArchive changed = Impl::changesOf(*section, scope);
        !changed.members().empty())
      root[type->name()] = std::move(changed);
  }

  const auto preserved = _impl->preserved.find(fileKeyOf(scope, domain));
  if (preserved != _impl->preserved.end())
    for (const auto &[name, node] : preserved->second)
      if (!root.has(name))
        root[name] = node;

  // Whole or not at all: an unreadable settings file comes back as the
  // defaults, the project the machine opens at launch among them.
  return phWriteFileAtomically(path, root.dump(PhArchive::Format::TOML),
                               /*text=*/true);
}

// Without a project, project:// is the current directory: the defaults are
// read, and what is set stays in memory rather than in a file there.
void PhSettingsServer::loadScope(PhSettingsScope scope) {
  const bool noFile =
      scope == PhSettingsScope::Project && !PhFilePath::isProjectRootChosen();
  for (auto domain : {PhSettingsDomain::Runtime, PhSettingsDomain::Editor})
    loadFile(scope, domain,
             noFile ? std::string() : standardPath(scope, domain));
}

void PhSettingsServer::saveScope(PhSettingsScope scope) const {
  if (scope == PhSettingsScope::Project && !PhFilePath::isProjectRootChosen())
    return;
  for (auto domain : {PhSettingsDomain::Runtime, PhSettingsDomain::Editor})
    saveFile(scope, domain, standardPath(scope, domain));
}

PhArchive PhSettingsServer::changesOf(const std::string &section) const {
  const Impl::Section *found = _impl->findByName(section);
  return found ? Impl::changesOf(*found, scopeOf(found->type))
               : PhArchive::object();
}

void PhSettingsServer::setUserDefaults(const std::string &path) {
  _impl->userDefaults = path;
}

void PhSettingsServer::loadAll() {
  loadScope(PhSettingsScope::User);
  loadScope(PhSettingsScope::Project);
}

void PhSettingsServer::saveAll() const {
  saveScope(PhSettingsScope::User);
  saveScope(PhSettingsScope::Project);
}

bool PhSettingsServer::setValue(PhTypeInfo *type, const std::string &property,
                                const PhVariant &value) {
  Impl::Section *section = _impl->find(type);
  if (!section)
    return false;

  PhPropertyInfo *prop = type->findProperty(property);
  if (!prop || prop->isReadOnly())
    return false;

  if (const PhPropertyResult result = prop->trySetValue(section->ptr, value);
      !result.success) {
    PH_LOG_WARN("{}: {}", type->name(), result.diagnostic);
    return false;
  }
  notifyChanged(type, property);
  return true;
}

void PhSettingsServer::resetToDefaults(PhTypeInfo *type) {
  Impl::Section *section = _impl->find(type);
  if (!section)
    return;

  PhVariant defaults = type->create();
  void *defaultPtr = defaults.objectRef().get();
  if (!defaultPtr)
    return;

  PhReflectionArchive::load(section->ptr, type,
                            PhReflectionArchive::save(defaultPtr, type));
  notifyChanged(type, {});
}

void PhSettingsServer::notifyChanged(PhTypeInfo *type,
                                     const std::string &property) {
  Impl::Section *section = _impl->find(type);
  if (!section)
    return;

  section->settings->applied();
  _impl->changed.notify({type, type ? type->name() : std::string(), property});
}

PhSignal<PhSettingsChangedEvent> &PhSettingsServer::changed() {
  return _impl->changed;
}

std::vector<PhSettingsSectionInfo> PhSettingsServer::sections() const {
  std::vector<PhSettingsSectionInfo> out;
  for (PhTypeInfo *type : sectionTypes()) {
    PhSettingsSectionInfo info{
        .section = type->name(),
        .scope = std::string(phSettingsScopeName(scopeOf(type))),
        .domain = std::string(phSettingsDomainName(domainOf(type))),
        .description = type->meta(PhMeta::Description),
    };
    for (const auto &property : type->properties())
      info.properties.push_back(PhSettingsPropertyInfo{
          .name = property.name(),
          .type = property.type() ? property.type()->name() : std::string(),
          .description = property.meta(PhMeta::Description),
          .readOnly = property.isReadOnly(),
          .secret = property.meta(PhMeta::Secret),
      });
    out.push_back(std::move(info));
  }
  return out;
}

PH_REGISTRATION {
  PhType<PhSettingsPropertyInfo>("SettingsPropertyInfo")
      .module("Settings")
      .constructor<>()
      .property("name", &PhSettingsPropertyInfo::name)
      .property("type", &PhSettingsPropertyInfo::type)
      .property("description", &PhSettingsPropertyInfo::description)
      .property("readOnly", &PhSettingsPropertyInfo::readOnly)
      .property("secret", &PhSettingsPropertyInfo::secret);

  PhType<PhSettingsSectionInfo>("SettingsSectionInfo")
      .module("Settings")
      .constructor<>()
      .property("section", &PhSettingsSectionInfo::section)
      .property("scope", &PhSettingsSectionInfo::scope)
      .property("domain", &PhSettingsSectionInfo::domain)
      .property("description", &PhSettingsSectionInfo::description)
      .property("properties", &PhSettingsSectionInfo::properties);

  PhType<PhSettingsChangedEvent>("SettingsChangedEvent")
      .module("Settings")
      .constructor<>()
      .property("section", &PhSettingsChangedEvent::section)
      .property("property", &PhSettingsChangedEvent::property)
      .meta(PhMeta::Description,
            "Empty when the whole section changed (load, reset)");

  PhType<PhSettingsServer>("SettingsServer")
      .module("Settings")
      .base<PhSubsystem>()
      .signal("changed", &PhSettingsServer::changed)
      .method("discoverSections", &PhSettingsServer::discoverSections)
      .meta(PhMeta::Internal)
      .method("loadAll", &PhSettingsServer::loadAll)
      .method("saveAll", &PhSettingsServer::saveAll)
      .method("sections", &PhSettingsServer::sections)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Every settings section: where it is stored (scope Project = "
            "committed with the project, User = personal to this machine; "
            "domain Runtime = honoured by the engine, Editor = by the GUI "
            "only) and what it holds. A section is read and written as a "
            "target of its own: object_get / object_set { settings: "
            "<section>, property }. A property marked secret reads only as "
            "<set> or <unset> and refuses to be written.");
}
