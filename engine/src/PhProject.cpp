#include "PhProject.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginServer.hpp"
#include "plugin/PhPluginSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <tuple>

namespace fs = std::filesystem;

namespace {

constexpr const char *kFileName = "phantom.toml";
constexpr const char *kTemplateFile = "template.toml";
constexpr const char *kTemplatesFolder = "templates";

// What a new project keeps out of version control: what only this machine
// has, and what the engine writes again by itself. The rest -- phantom.toml,
// the assets, the project's settings (settings.toml, editor.toml), the script
// tooling's configuration (pyrightconfig.json, .vscode/settings.json, written
// with relative paths), the script packages' locks (pylock.*.toml,
// packages.lock.json, Cargo.lock) -- is the project and is shared.
constexpr const char *kGitIgnore =
    "# Phantom Studio project. Written once, when the project was made: yours\n"
    "# to edit.\n"
    "\n"
    "# This machine's: the editor's session and layout, the generated type\n"
    "# stubs, AI agent sessions, script build output.\n"
    "/.phantom/\n"
    "\n"
    "# Written again by the script plugins at each build, with this machine's\n"
    "# paths in them.\n"
    "/PhantomScripts.csproj\n"
    "/Cargo.toml\n"
    "\n"
    "# The operating system's.\n"
    ".DS_Store\n"
    "Thumbs.db\n"
    "desktop.ini\n";

// The .gitignore beside phantom.toml, unless the folder has one already (a
// project made inside a repository keeps the repository's).
bool writeGitIgnore(const fs::path &root) {
  const fs::path file = root / ".gitignore";
  std::error_code error;
  if (fs::exists(file, error))
    return true;
  PhFile out(PhFilePath::toUtf8(file));
  return out.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) &&
         out.write(std::string(kGitIgnore));
}

bool write(const std::string &name, const std::string &assets,
           const fs::path &file) {
  PhArchive project = PhArchive::object();
  project["phantom"]["name"] = name;
  project["paths"]["assets"] = assets;
  return PhArchiveFile::write(PhFilePath::toUtf8(file), std::move(project),
                              PhArchive::Format::TOML);
}

bool fail(std::string *error, std::string reason) {
  PH_LOG_WARN("{}", reason);
  if (error)
    *error = std::move(reason);
  return false;
}

// What a template's or a project's folder holds that a new project does not
// take: what describes the template, and what is only that machine's.
bool leftBehind(const fs::path &relative) {
  const fs::path first = *relative.begin();
  return first == kTemplateFile || first == ".phantom";
}

// `source`'s files into `root`, those already there kept. Not by
// fs::copy(recursive): it cannot leave anything out.
bool copyFiles(const fs::path &source, const fs::path &root) {
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(source, error);
       !error && it != fs::recursive_directory_iterator();
       it.increment(error)) {
    const fs::path relative = it->path().lexically_relative(source);
    if (leftBehind(relative)) {
      if (it->is_directory())
        it.disable_recursion_pending();
      continue;
    }
    const fs::path target = root / relative;
    if (it->is_directory())
      fs::create_directories(target, error);
    else if (!fs::exists(target))
      fs::copy_file(it->path(), target, error);
  }
  return !error;
}

// phantom.toml under `name`, keeping where the assets are when the source said.
bool writeProjectFile(const fs::path &root, const std::string &name) {
  std::string assets = "assets";
  if (const auto copied = PhArchiveFile::read(
          PhFilePath::toUtf8(root / kFileName), PhArchive::Format::TOML))
    assets = (*copied)["paths"].value("assets", assets);
  std::error_code error;
  fs::create_directories(root / PhFilePath::fromUtf8(assets), error);
  if (error)
    return false;
  return write(name.empty() ? std::string("MyProject") : name, assets,
               root / kFileName);
}

// The plugins a new project uses: what its template lists, and the plugin the
// template came with. A copy of a project (Save As) keeps what it was, a list
// from before PhPluginSettings.enabled included: opening it settles that.
bool writePluginList(const fs::path &root, const std::string &plugin,
                     bool copyOfProject) {
  if (copyOfProject)
    return true;
  const std::string project = PhFilePath::toUtf8(root);
  PhPluginSettings settings = PhPluginSettings::of(project);
  if (settings.isLegacy()) {
    settings = {};
    settings.format = PhPluginSettings::kFormat;
  }
  if (!plugin.empty() && !settings.isEnabled(plugin))
    settings.enabled.push_back(plugin);
  return PhPluginSettings::write(project, settings);
}

bool createAt(const std::string &folder, const std::string &name,
              const fs::path &source, const std::string &plugin,
              bool copyOfProject, std::string *error) {
  const fs::path root = fs::absolute(PhFilePath::fromUtf8(folder));
  std::error_code ec;
  // Its phantom.toml would be written over, and its assets mixed with these.
  if (fs::exists(root / kFileName, ec))
    return fail(error,
                "'" + PhFilePath::toUtf8(root) + "' already holds a project");
  fs::create_directories(root, ec);
  if (ec || (!source.empty() && !copyFiles(source, root)) ||
      !writeProjectFile(root, name) || !writeGitIgnore(root) ||
      !writePluginList(root, plugin, copyOfProject))
    return fail(error, "could not write a project in '" +
                           PhFilePath::toUtf8(root) + "'");
  return true;
}

// The templates in the folders under `dir`; a plugin's ids say whose they are.
void collectTemplates(const fs::path &dir, const std::string &plugin,
                      std::vector<PhProjectTemplate> &out) {
  std::error_code error;
  for (const auto &entry : fs::directory_iterator(dir, error)) {
    const auto description =
        PhArchiveFile::read(PhFilePath::toUtf8(entry.path() / kTemplateFile),
                            PhArchive::Format::TOML);
    if (!description)
      continue;
    const PhArchive &about = (*description)["template"];
    const std::string folderName = PhFilePath::toUtf8(entry.path().filename());
    PhProjectTemplate item;
    item.id = plugin.empty() ? folderName : plugin + "/" + folderName;
    item.name = about.value("name", folderName);
    item.description = about.value("description", "");
    item.order = static_cast<int>(about.value<int64_t>("order", 0));
    item.plugin = plugin;
    item.folder = PhFilePath::toUtf8(entry.path());
    out.push_back(std::move(item));
  }
}

} // namespace

std::string PhProject::file() const {
  return PhFilePath::toUtf8(PhFilePath::fromUtf8(_root) / kFileName);
}

bool PhProject::read(const std::string &folderOrFile) {
  fs::path file = fs::absolute(PhFile::resolvePath(folderOrFile));
  std::error_code error;
  if (fs::is_directory(file, error))
    file /= kFileName;
  const std::optional<PhArchive> project =
      PhArchiveFile::read(PhFilePath::toUtf8(file), PhArchive::Format::TOML);
  if (!project)
    return false;
  if (const PhArchive *phantom = project->find("phantom"))
    if (const PhArchive *name = phantom->find("name"); name && name->isString())
      _name = name->asString();
  if (const PhArchive *paths = project->find("paths"))
    if (const PhArchive *assets = paths->find("assets");
        assets && assets->isString())
      _assets = assets->asString();
  const fs::path root = file.parent_path();
  _root = PhFilePath::toUtf8(root);
  _assetsRoot = PhFilePath::toUtf8(root / PhFilePath::fromUtf8(_assets));
  return true;
}

bool PhProject::save() const {
  if (auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>())
    settings->saveAll();
  return write(_name, _assets, PhFilePath::fromUtf8(file()));
}

bool PhProject::create(const std::string &folder, const std::string &name,
                       const std::string &templateId, std::string *error) {
  fs::path source;
  std::string plugin;
  if (!templateId.empty()) {
    const auto all = templates();
    const auto it = std::ranges::find(all, templateId, &PhProjectTemplate::id);
    if (it == all.end())
      return fail(error, "there is no project template '" + templateId + "'");
    source = PhFilePath::fromUtf8(it->folder);
    plugin = it->plugin;
  }
  return createAt(folder, name, source, plugin, false, error);
}

bool PhProject::createFrom(const std::string &folder, const std::string &name,
                           const std::string &sourceRoot, std::string *error) {
  const fs::path source = fs::absolute(PhFilePath::fromUtf8(sourceRoot));
  std::error_code ec;
  if (!fs::exists(source / kFileName, ec))
    return fail(error, "'" + sourceRoot + "' holds no project");
  // Copying a folder into itself never ends.
  const fs::path target = fs::absolute(PhFilePath::fromUtf8(folder));
  const fs::path inside =
      target.lexically_normal().lexically_relative(source.lexically_normal());
  if (!inside.empty() && *inside.begin() != "..")
    return fail(error, "a project cannot be saved inside itself");
  return createAt(folder, name, source, {}, true, error);
}

std::vector<PhProjectTemplate> PhProject::templates() {
  std::vector<PhProjectTemplate> all;
  collectTemplates(PhFilePath::resolve("exe://templates"), {}, all);
  // Every installed plugin's, running or not: a template is files, and a
  // project made from one uses its plugin (create()).
  if (auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>())
    for (const PhPluginInfo &plugin : plugins->plugins())
      if (plugin.state != PhPluginState::Unsupported &&
          plugin.state != PhPluginState::Incompatible)
        collectTemplates(PhFilePath::fromUtf8(plugin.bundleDir) /
                             kTemplatesFolder,
                         plugin.id, all);
  std::ranges::sort(all, [](const auto &a, const auto &b) {
    return std::tie(a.order, a.name) < std::tie(b.order, b.name);
  });
  PhProjectTemplate empty;
  empty.name = "Empty";
  empty.description = "A project with nothing in it yet";
  all.insert(all.begin(), std::move(empty));
  return all;
}

namespace {

void saveRecent() {
  if (auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::User);
}

// The same folder however it was written (a trailing separator, "..").
std::string normalRoot(const std::string &root) {
  fs::path normal = fs::absolute(PhFilePath::fromUtf8(root)).lexically_normal();
  // lexically_normal keeps a trailing separator: "Show/" is still "Show".
  if (normal.filename().empty() && normal.has_parent_path())
    normal = normal.parent_path();
  return PhFilePath::toUtf8(normal);
}

} // namespace

bool PhRecentProjects::remember(const std::string &root) {
  auto *recent = PhSettingsServer::section<PhRecentProjects>();
  if (!recent)
    return false;
  const std::string normal = normalRoot(root);
  std::erase(recent->roots, normal);
  recent->roots.insert(recent->roots.begin(), normal);
  if (recent->roots.size() > kLimit)
    recent->roots.resize(kLimit);
  saveRecent();
  return true;
}

bool PhRecentProjects::forget(const std::string &root) {
  auto *recent = PhSettingsServer::section<PhRecentProjects>();
  if (!recent || std::erase(recent->roots, normalRoot(root)) == 0)
    return false;
  saveRecent();
  return true;
}

std::vector<PhRecentProject> PhRecentProjects::list() {
  std::vector<PhRecentProject> result;
  const auto *recent = PhSettingsServer::section<PhRecentProjects>();
  if (!recent)
    return result;
  for (const std::string &root : recent->roots) {
    PhRecentProject item;
    item.root = root;
    PhProject project;
    item.exists = project.read(root);
    item.name = item.exists
                    ? project.name()
                    : PhFilePath::toUtf8(PhFilePath::fromUtf8(root).filename());
    result.push_back(std::move(item));
  }
  return result;
}

PH_REGISTRATION {
  PhType<PhProject>("Project")
      .module("Core")
      .typeMeta(PhMeta::Description,
                "The project the engine has open: a folder with a "
                "phantom.toml and its assets")
      .readOnlyProperty("name", &PhProject::name)
      .readOnlyProperty("root", &PhProject::root)
      .meta(PhMeta::Description, "The folder phantom.toml is in")
      .readOnlyProperty("assetsRoot", &PhProject::assetsRoot)
      .method("save", &PhProject::save)
      .meta(PhMeta::Description,
            "Writes phantom.toml and the project's settings");

  PhEnum<PhUnsavedChanges>("UnsavedChanges")
      .module("Core")
      .value("Refuse", PhUnsavedChanges::Refuse)
      .value("Save", PhUnsavedChanges::Save)
      .value("Discard", PhUnsavedChanges::Discard);

  PhType<PhProjectEvent>("ProjectEvent")
      .module("Core")
      .constructor<>()
      .property("name", &PhProjectEvent::name)
      .property("root", &PhProjectEvent::root);

  PhType<PhProjectTemplate>("ProjectTemplate")
      .module("Core")
      .typeMeta(PhMeta::Description,
                "What a new project can start from (Engine.createProject)")
      .constructor<>()
      .property("id", &PhProjectTemplate::id)
      .meta(PhMeta::Description,
            "What createProject takes: empty for the empty project")
      .property("name", &PhProjectTemplate::name)
      .property("description", &PhProjectTemplate::description)
      .property("plugin", &PhProjectTemplate::plugin)
      .meta(PhMeta::Description,
            "The plugin it came with; empty for the engine's own")
      .property("folder", &PhProjectTemplate::folder)
      .property("order", &PhProjectTemplate::order);

  PhType<PhRecentProject>("RecentProject")
      .module("Core")
      .constructor<>()
      .property("name", &PhRecentProject::name)
      .property("root", &PhRecentProject::root)
      .property("exists", &PhRecentProject::exists)
      .meta(PhMeta::Description,
            "False once its phantom.toml is gone (moved, deleted, a drive "
            "not there)");

  // Hidden: it is kept by opening projects, not chosen in a list.
  PhType<PhRecentProjects>("RecentProjects")
      .module("Core")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::EditorVisible, false)
      .property("roots", &PhRecentProjects::roots)
      .meta(PhMeta::EditorVisible, false);
}
