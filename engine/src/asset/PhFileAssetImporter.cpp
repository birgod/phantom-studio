#include "asset/PhFileAssetImporter.hpp"

#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::string pathString(const fs::path &path) {
  return PhFilePath::toUtf8(path);
}

// Build the .asset record for one data file already sitting at `dataPath`.
PhImportedAsset makeAssetFor(const fs::path &dataPath,
                             const fs::path &assetPath, PhAssetMode mode,
                             std::string originalName = {}) {
  PhImportedAsset imported;
  imported.assetPath = pathString(assetPath);
  imported.asset.id = PhAsset::generateId();
  imported.asset.typeName = PhAssetTypes::typeForFile(pathString(dataPath));
  imported.asset.mode = mode;
  // A project-owned file is addressed through assets://; an external reference
  // by where it is from the project when they share a repository (a clone
  // finds it), by its absolute path otherwise.
  imported.asset.source =
      mode == PhAssetMode::Reference
          ? PhAssetServer::makeReferenceSourcePath(pathString(dataPath))
          : PhAssetServer::makeAssetSourcePath(pathString(dataPath));
  imported.asset.originalName = originalName.empty()
                                    ? pathString(dataPath.stem())
                                    : std::move(originalName);
  // Only what comes in from here on: one that is there already is placed again
  // as it was before.
  if (imported.asset.typeName == "SceneContainer3dResource")
    imported.asset.overrides["foldEmptyNodes"] = true;
  return imported;
}

std::string resourceType(const fs::path &path) {
  const std::string typeName = PhAssetTypes::typeForFile(pathString(path));
  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  PhTypeInfo *base = PhTypeRegistry::findType("Resource");
  return type && type->isDerivedFrom(base) && !type->isAbstract() &&
                 type->constructorCount() > 0
             ? typeName
             : std::string{};
}

bool isSameFile(const fs::path &a, const fs::path &b) {
  std::error_code ec;
  return fs::equivalent(a, b, ec) && !ec;
}

// Where one file goes: its data -- the source itself when it is not copied, or
// lies there already -- and the .asset beside it, and what is copied with it.
struct FileTarget {
  struct Companion {
    fs::path source;
    fs::path data;
  };
  fs::path source;
  fs::path data;
  fs::path asset;
  bool copied = false;
  std::vector<Companion> companions;
};

// The files beside `src` that belong to it by their names (PhMeta::Companions),
// by their extensions.
std::vector<FileTarget::Companion> namesakesOf(const fs::path &src,
                                               const fs::path &data) {
  std::vector<FileTarget::Companion> found;
  const PhTypeInfo *type =
      PhTypeRegistry::findType(PhAssetTypes::typeForFile(pathString(src)));
  if (!type)
    return found;
  std::istringstream extensions(type->inheritedMeta(PhMeta::Companions));
  std::error_code ec;
  for (std::string extension; extensions >> extension;) {
    fs::path companion = src;
    companion.replace_extension(extension);
    if (fs::is_regular_file(companion, ec) && !isSameFile(companion, src))
      found.push_back(
          {companion, fs::path(data).replace_extension(companion.extension())});
  }
  return found;
}

// The files a model cannot do without, and where each is looked for from its
// folder.
std::vector<Ph3dCompanionFile> neededBy(const fs::path &src) {
  const auto *codec = Ph3dCodecForExtension(pathString(src.extension()));
  auto files = codec ? codec->companionsOf(pathString(src))
                     : std::vector<Ph3dCompanionFile>{};
  std::erase_if(files, [&](const Ph3dCompanionFile &file) {
    if (!file.place.empty())
      return false;
    PH_LOG_WARN("'{}' reads '{}', which is out of its folder and is not copied "
                "with it: import the folder both are in",
                pathString(src), file.path);
    return true;
  });
  return files;
}

// What is there already and would be written over. The .asset that is this
// data's own is not: it is the same asset, imported again.
std::vector<std::string> inTheWay(const FileTarget &target) {
  std::vector<std::string> taken;
  std::error_code ec;
  if (target.copied && fs::exists(target.data, ec))
    taken.push_back(pathString(target.data));
  for (const auto &companion : target.companions)
    if (fs::exists(companion.data, ec) &&
        !isSameFile(companion.source, companion.data))
      taken.push_back(pathString(companion.data));
  if (fs::exists(target.asset, ec)) {
    const PhAsset there = PhAsset::load(pathString(target.asset));
    const auto canonical = [](const fs::path &path) {
      std::error_code failed;
      const fs::path found = fs::weakly_canonical(path, failed);
      return failed ? path : found;
    };
    if (!there.isValid() ||
        canonical(PhFilePath::resolve(there.source)) != canonical(target.data))
      taken.push_back(pathString(target.asset));
  }
  return taken;
}

FileTarget fileTarget(const PhImportContext &context) {
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  const fs::path dir = PhFilePath::resolve(context.targetDir);
  const std::string stem = pathString(src.stem());
  const std::string extension = pathString(src.extension());
  const bool copied = context.mode != PhAssetMode::Reference &&
                      !isSameFile(src, dir / src.filename());
  // A model of several files gets a folder of its own, where they keep the
  // places it looks for them in: two may have pictures of the same names.
  if (const auto needed =
          copied ? neededBy(src) : std::vector<Ph3dCompanionFile>{};
      !needed.empty()) {
    const auto within = [&](const std::string &name) {
      const fs::path home = dir / PhFilePath::fromUtf8(name);
      FileTarget target{src,
                        home / src.filename(),
                        home / PhFilePath::fromUtf8(stem + ".asset"),
                        !isSameFile(src, home / src.filename()),
                        {}};
      for (const auto &file : needed)
        target.companions.push_back({PhFilePath::fromUtf8(file.path),
                                     home / PhFilePath::fromUtf8(file.place)});
      return target;
    };
    FileTarget target = within(stem);
    if (context.keepExisting)
      for (int n = 1; !inTheWay(target).empty(); ++n)
        target = within(stem + " " + std::to_string(n));
    return target;
  }
  const auto named = [&](const std::string &data, const std::string &asset) {
    FileTarget target{src,
                      copied ? dir / PhFilePath::fromUtf8(data + extension)
                             : src,
                      dir / PhFilePath::fromUtf8(asset + ".asset"),
                      copied,
                      {}};
    if (copied)
      target.companions = namesakesOf(src, target.data);
    return target;
  };
  FileTarget target = named(stem, stem);
  if (!context.keepExisting || inTheWay(target).empty())
    return target;
  // Only the .asset's name is another's (mug.png's, for a mug.obj): the data
  // keeps the name other files know it by, as in an imported folder.
  target = named(stem, stem + extension);
  for (int n = 1; !inTheWay(target).empty(); ++n) {
    const std::string name = stem + " " + std::to_string(n);
    target = named(name, name);
  }
  return target;
}

fs::path folderTarget(const PhImportContext &context) {
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  const fs::path dir = PhFilePath::resolve(context.targetDir);
  const std::string name = pathString(src.filename());
  fs::path target = dir / src.filename();
  std::error_code ec;
  if (context.keepExisting && !isSameFile(src, target))
    for (int n = 1; fs::exists(target, ec); ++n)
      target = dir / PhFilePath::fromUtf8(name + " " + std::to_string(n));
  return target;
}

struct FolderCandidate {
  fs::path dataPath;
  std::string typeName;
};

// A folder can legitimately contain mug.xml, mug.obj and mug.png. They cannot
// all own mug.asset. Prefer the uniquely most-specific container type for the
// clean name (the MuJoCo container derives from the generic OBJ container),
// and extension-qualify every other descriptor.
const FolderCandidate *
canonicalCandidate(const std::vector<FolderCandidate> &candidates) {
  if (candidates.size() == 1)
    return &candidates.front();

  const FolderCandidate *best = nullptr;
  for (const auto &candidate : candidates) {
    PhTypeInfo *type = PhTypeRegistry::findType(candidate.typeName);
    if (!type || !PhAssetTypes::describe(candidate.typeName).isContainer)
      continue;
    const bool moreSpecificThanAll =
        std::ranges::all_of(candidates, [&](const auto &other) {
          if (&candidate == &other)
            return true;
          if (!PhAssetTypes::describe(other.typeName).isContainer)
            return true;
          PhTypeInfo *otherType = PhTypeRegistry::findType(other.typeName);
          return type != otherType && type->isDerivedFrom(otherType);
        });
    if (!moreSpecificThanAll)
      continue;
    if (best)
      return nullptr;
    best = &candidate;
  }
  return best;
}

} // namespace

std::vector<std::string>
PhFileAssetImporter::wouldReplace(const PhImportContext &context) const {
  return inTheWay(fileTarget(context));
}

PhImportResult PhFileAssetImporter::import(const PhImportContext &context) {
  PhImportResult result;
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  if (!PhFile::exists(context.sourcePath) ||
      PhFile::isDirectory(context.sourcePath))
    return result;

  // A copy brings the data file into the project; a reference leaves it where
  // it is and only records the path.
  const FileTarget target = fileTarget(context);
  std::error_code ec;
  if (target.copied) {
    fs::create_directories(target.data.parent_path(), ec);
    if (!PhFile::copy(pathString(src), pathString(target.data)))
      return result;
  }
  for (const auto &[from, to] : target.companions) {
    // One of the project's own may lie there already.
    if (isSameFile(from, to))
      continue;
    fs::create_directories(to.parent_path(), ec);
    if (!PhFile::copy(pathString(from), pathString(to))) {
      PH_LOG_ERROR("Could not copy '{}', which '{}' needs", pathString(from),
                   pathString(src));
      return result;
    }
  }

  result.assets.push_back(makeAssetFor(target.data, target.asset, context.mode,
                                       pathString(target.asset.stem())));
  result.mainAssetId = result.assets.front().asset.id;
  result.path = result.assets.front().assetPath;
  result.succeeded = true;
  return result;
}

// The whole folder, whatever is in it: what comes in is mixed with it.
std::vector<std::string>
PhFolderAssetImporter::wouldReplace(const PhImportContext &context) const {
  const fs::path target = folderTarget(context);
  std::error_code ec;
  if (!fs::exists(target, ec) ||
      isSameFile(PhFilePath::resolve(context.sourcePath), target))
    return {};
  return {pathString(target)};
}

PhImportResult PhFolderAssetImporter::import(const PhImportContext &context) {
  PhImportResult result;
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  if (!PhFile::exists(context.sourcePath) ||
      !PhFile::isDirectory(context.sourcePath))
    return result;

  const fs::path destRoot = folderTarget(context);
  result.path = pathString(destRoot);

  std::error_code ec;
  // Bring the whole tree so a model's sibling data (meshes/textures referenced
  // through a relative assetdir) resolves from the copy -- a single-file copy
  // would leave the scene unable to load them.
  fs::copy(src, destRoot,
           fs::copy_options::recursive | fs::copy_options::overwrite_existing,
           ec);
  if (ec)
    return result;

  // Every importable file in the tree becomes its own ordinary asset. Plan all
  // names first because different extensions can share a stem.
  std::map<fs::path, std::vector<FolderCandidate>> groups;
  for (const auto &entry : fs::recursive_directory_iterator(destRoot, ec)) {
    if (!entry.is_regular_file())
      continue;
    const std::string typeName = resourceType(entry.path());
    if (typeName.empty())
      continue;
    groups[entry.path().parent_path() / entry.path().stem()].push_back(
        {entry.path(), typeName});
  }

  for (auto &[basePath, candidates] : groups) {
    std::ranges::sort(candidates, {}, [](const auto &candidate) {
      return pathString(candidate.dataPath.filename());
    });
    const FolderCandidate *canonical = canonicalCandidate(candidates);
    for (const auto &candidate : candidates) {
      const bool cleanName = &candidate == canonical;
      const fs::path assetPath =
          cleanName
              ? fs::path(pathString(basePath) + ".asset")
              : candidate.dataPath.parent_path() /
                    PhFilePath::fromUtf8(
                        pathString(candidate.dataPath.filename()) + ".asset");
      result.assets.push_back(
          makeAssetFor(candidate.dataPath, assetPath, PhAssetMode::Copy,
                       cleanName ? pathString(candidate.dataPath.stem())
                                 : pathString(candidate.dataPath.filename())));
    }
  }

  // A folder has no single main asset; the caller reveals the folder itself. A
  // tree of plain data files imports fine and simply yields none.
  result.succeeded = true;
  return result;
}
