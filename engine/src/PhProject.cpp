#include "PhProject.hpp"

#include "PhEngine.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "settings/PhSettingsServer.hpp"

#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace {

constexpr const char *kFileName = "phantom.toml";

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

} // namespace

std::string PhProject::getFile() const {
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
  if (auto *settings =
          PhEngine::getInstance().findSubsystem<PhSettingsServer>())
    settings->saveAll();
  return write(_name, _assets, PhFilePath::fromUtf8(getFile()));
}

bool PhProject::create(const std::string &folder, const std::string &name) {
  const fs::path root = fs::absolute(PhFilePath::fromUtf8(folder));
  std::error_code error;
  fs::create_directories(root / "assets", error);
  if (error)
    return false;
  if (!writeGitIgnore(root))
    return false;
  return write(name.empty() ? std::string("MyProject") : name, "assets",
               root / kFileName);
}

PH_REGISTRATION {
  PhType<PhProject>("Project")
      .module("Core")
      .type_meta(PhMeta::Description,
                 "The project the engine has open: a folder with a "
                 "phantom.toml and its assets")
      .readonly_property("name", &PhProject::getName)
      .readonly_property("root", &PhProject::getRoot)
      .meta(PhMeta::Description, "The folder phantom.toml is in")
      .readonly_property("assetsRoot", &PhProject::getAssetsRoot)
      .method("save", &PhProject::save)
      .meta(PhMeta::Description,
            "Writes phantom.toml and the project's settings");
}
