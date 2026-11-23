#include "asset/PhFileAssetImporter.hpp"

#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <filesystem>
#include <map>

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
  return imported;
}

std::string resourceType(const fs::path &path) {
  const std::string typeName = PhAssetTypes::typeForFile(pathString(path));
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("Resource");
  return type && base && PhTypeRegistry::isDerivedFrom(type, base) &&
                 !type->isAbstract() && type->getConstructorCount() > 0
             ? typeName
             : std::string{};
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
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(candidate.typeName);
    if (!type || !PhAssetTypes::describe(candidate.typeName).isContainer)
      continue;
    const bool moreSpecificThanAll =
        std::ranges::all_of(candidates, [&](const auto &other) {
          if (&candidate == &other)
            return true;
          if (!PhAssetTypes::describe(other.typeName).isContainer)
            return true;
          PhTypeInfo *otherType = PhTypeRegistry::getTypeByName(other.typeName);
          return otherType && type != otherType &&
                 PhTypeRegistry::isDerivedFrom(type, otherType);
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

PhImportResult PhFileAssetImporter::import(const PhImportContext &context) {
  PhImportResult result;
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  if (!PhFile::exists(context.sourcePath) ||
      PhFile::isDirectory(context.sourcePath))
    return result;

  const fs::path targetDir = PhFilePath::resolve(context.targetDir);
  const fs::path assetPath =
      targetDir / PhFilePath::fromUtf8(pathString(src.stem()) + ".asset");

  // A copy brings the data file into the project; a reference leaves it where
  // it is and only records the path.
  fs::path dataPath = src;
  if (context.mode != PhAssetMode::Reference) {
    dataPath = targetDir / src.filename();
    std::error_code ec;
    if (!fs::equivalent(src, dataPath, ec) || ec)
      if (!PhFile::copy(pathString(src), pathString(dataPath)))
        return result;
  }

  result.assets.push_back(makeAssetFor(dataPath, assetPath, context.mode));
  result.mainAssetId = result.assets.front().asset.id;
  result.succeeded = true;
  return result;
}

PhImportResult PhFolderAssetImporter::import(const PhImportContext &context) {
  PhImportResult result;
  const fs::path src = PhFilePath::resolve(context.sourcePath);
  if (!PhFile::exists(context.sourcePath) ||
      !PhFile::isDirectory(context.sourcePath))
    return result;

  const fs::path destRoot =
      PhFilePath::resolve(context.targetDir) / src.filename();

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
