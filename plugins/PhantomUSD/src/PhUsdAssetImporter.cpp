#include "PhUsdAssetImporter.hpp"

#include "asset/PhFileAssetImporter.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usdUtils/localizeAsset.h>
#include <pxr/usd/usdUtils/userProcessingFunc.h>

namespace fs = std::filesystem;

namespace {

// Whether the source has to be packed to come in whole.
bool isPacked(const PhImportContext &context) {
  if (context.mode == PhAssetMode::Reference)
    return false;
  const fs::path source = PhFilePath::resolve(context.sourcePath);
  if (PhImportProbe::forPath(context.sourcePath).extension == "usdz")
    return false;
  // In its place already, with what it names around it.
  std::error_code error;
  return !fs::equivalent(source.parent_path(),
                         PhFilePath::resolve(context.targetDir), error);
}

// A folder nobody else has, for the package on its way.
fs::path freshFolder() {
  static std::atomic<int> count{0};
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return fs::temp_directory_path() / ("ph-usd-import-" + std::to_string(now) +
                                      "-" + std::to_string(++count));
}

// The import of the package that the source becomes.
PhImportContext packedContext(const PhImportContext &context,
                              const fs::path &folder) {
  PhImportContext packed = context;
  fs::path name = PhFilePath::resolve(context.sourcePath).filename();
  packed.sourcePath =
      PhFilePath::toUtf8(folder / name.replace_extension(".usdz"));
  return packed;
}

// Copies a stage and all it names into a folder of their own.
bool gather(const std::string &source, const fs::path &folder) {
  std::set<std::string> missing;
  // What is not there would make the whole of it fail, and is no loss: the
  // stage opens without it now.
  const auto keep = [&](const pxr::SdfLayerRefPtr &layer,
                        const pxr::UsdUtilsDependencyInfo &info) {
    // With dependencies, a pattern of names (UDIM tiles, clips) that some files
    // answer to. Nothing in a package can be changed.
    if (info.GetAssetPath().empty() || !info.GetDependencies().empty() ||
        pxr::ArIsPackageRelativePath(layer->GetIdentifier()))
      return info;
    const std::string path =
        pxr::SdfLayer::SplitIdentifier(
            pxr::SdfComputeAssetPathRelativeToLayer(layer, info.GetAssetPath()))
            .first;
    if (!pxr::ArGetResolver().Resolve(path).empty())
      return info;
    missing.insert(path);
    return pxr::UsdUtilsDependencyInfo();
  };
  const bool done = pxr::UsdUtilsLocalizeAsset(
      pxr::SdfAssetPath(source), PhFilePath::toUtf8(folder), false, keep);
  for (const std::string &path : missing)
    PH_LOG_WARN("PhUsdAssetImporter: '{}' names '{}', which is not there and "
                "is left out",
                source, path);
  return done;
}

std::string genericUtf8(const fs::path &path) {
  std::string text = PhFilePath::toUtf8(path);
  std::ranges::replace(text, '\\', '/');
  return text;
}

// Makes a .usdz of a folder. The stage to open goes first in one.
bool pack(const fs::path &folder, const fs::path &root,
          const std::string &package) {
  std::vector<fs::path> others;
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(folder, error);
       !error && it != fs::recursive_directory_iterator(); it.increment(error))
    if (it->is_regular_file() && it->path() != folder / root)
      others.push_back(it->path().lexically_relative(folder));
  if (error)
    return false;
  std::ranges::sort(others);
  auto writer = pxr::SdfZipFileWriter::CreateNew(package);
  const auto add = [&](const fs::path &file) {
    return !writer.AddFile(PhFilePath::toUtf8(folder / file), genericUtf8(file))
                .empty();
  };
  return writer && add(root) && std::ranges::all_of(others, add) &&
         writer.Save();
}

} // namespace

bool PhUsdAssetImporter::canImport(const PhImportProbe &probe) const {
  return !probe.isDirectory &&
         (probe.extension == "usd" || probe.extension == "usda" ||
          probe.extension == "usdc" || probe.extension == "usdz");
}

std::vector<std::string>
PhUsdAssetImporter::wouldReplace(const PhImportContext &context) const {
  const PhFileAssetImporter files;
  return files.wouldReplace(
      isPacked(context) ? packedContext(context, freshFolder()) : context);
}

PhImportResult PhUsdAssetImporter::import(const PhImportContext &context) {
  PhFileAssetImporter files;
  if (!isPacked(context))
    return files.import(context);

  const std::string source = PhFilePath::resolveString(context.sourcePath);
  if (!PhFile::isFile(source))
    return PhImportResult::failure();
  const fs::path folder = freshFolder();
  std::error_code error;
  fs::create_directories(folder, error);
  const PhImportContext packed = packedContext(context, folder);
  PhImportResult result;
  const fs::path parts = folder / "parts";
  if (!error && gather(source, parts) &&
      pack(parts, PhFilePath::fromUtf8(source).filename(), packed.sourcePath))
    result = files.import(packed);
  else
    PH_LOG_ERROR("PhUsdAssetImporter: cannot pack '{}' with what it names",
                 source);
  fs::remove_all(folder, error);
  return result;
}
