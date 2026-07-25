#include "PhFileAssetImporter.hpp"

#include "PhAssetServer.hpp"
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

std::string pathString(const fs::path &path) {
  return PhFilePath::toUtf8(path);
}

// Build the .asset record for one data file already sitting at `dataPath`.
PhImportedAsset makeAssetFor(const fs::path &dataPath,
                             const fs::path &assetPath, PhAssetMode mode) {
  PhImportedAsset imported;
  imported.assetPath = pathString(assetPath);
  imported.asset.id = PhAsset::generateId();
  imported.asset.typeName =
      PhAssetServer::typeForExtension(pathString(dataPath.extension()));
  imported.asset.mode = mode;
  // A project-owned file is addressed through assets://; an external reference
  // keeps its absolute path.
  imported.asset.source =
      mode == PhAssetMode::Reference
          ? pathString(fs::absolute(dataPath))
          : PhAssetServer::makeAssetSourcePath(pathString(dataPath));
  imported.asset.originalName = pathString(dataPath.stem());
  return imported;
}

bool hasResourceType(const fs::path &path) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(
      PhAssetServer::typeForExtension(pathString(path.extension())));
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
  return type && base && PhTypeRegistry::isDerivedFrom(type, base) &&
         !type->isAbstract() && type->getConstructorCount() > 0;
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

  // Every importable file in the tree becomes its own ordinary asset, so the
  // folder browses as folders of resources rather than one opaque bundle.
  // Non-resource files stay as plain data.
  for (const auto &entry : fs::recursive_directory_iterator(destRoot, ec)) {
    if (!entry.is_regular_file() || !hasResourceType(entry.path()))
      continue;

    const fs::path assetPath =
        entry.path().parent_path() /
        PhFilePath::fromUtf8(pathString(entry.path().stem()) + ".asset");
    if (fs::exists(assetPath))
      continue;

    result.assets.push_back(
        makeAssetFor(entry.path(), assetPath, PhAssetMode::Copy));
  }

  // A folder has no single main asset; the caller reveals the folder itself. A
  // tree of plain data files imports fine and simply yields none.
  result.succeeded = true;
  return result;
}
