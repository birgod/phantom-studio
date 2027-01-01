#include "PhUsdAssetImporter.hpp"

#include "asset/PhFileAssetImporter.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "PhUsdPackage.hpp"

#include <algorithm>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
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

// Brings in the file, with one that it takes the place of left whole for who is
// reading it: a stage stays open while something in it moves, its file mapped,
// and to cut that short ends the process.
PhImportResult importFile(const PhImportContext &context) {
  PhFileAssetImporter files;
#ifdef _WIN32
  return files.import(context); // none is mapped (phUsdKeepFilesFree)
#else
  std::vector<std::pair<fs::path, fs::path>> aside;
  std::error_code error;
  for (const std::string &path : files.wouldReplace(context)) {
    const fs::path from = PhFilePath::resolve(path);
    if (!from.extension().string().starts_with(".usd"))
      continue;
    const fs::path to =
        from.parent_path() / ("." + from.filename().string() + ".replaced");
    fs::rename(from, to, error);
    if (!error)
      aside.emplace_back(to, from);
  }
  PhImportResult result = files.import(context);
  for (const auto &[to, from] : aside)
    if (result.assets.empty())
      fs::rename(to, from, error);
    else
      fs::remove(to, error);
  return result;
#endif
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
      isPacked(context) ? packedContext(context, phUsdFreshFolder()) : context);
}

PhImportResult PhUsdAssetImporter::import(const PhImportContext &context) {
  if (!isPacked(context))
    return importFile(context);

  const std::string source = PhFilePath::resolveString(context.sourcePath);
  if (!PhFile::isFile(source))
    return PhImportResult::failure();
  const fs::path folder = phUsdFreshFolder();
  std::error_code error;
  fs::create_directories(folder, error);
  const PhImportContext packed = packedContext(context, folder);
  PhImportResult result;
  const fs::path parts = folder / "parts";
  if (!error && gather(source, parts) &&
      phUsdPack(parts, PhFilePath::fromUtf8(source).filename(),
                packed.sourcePath))
    result = importFile(packed);
  else
    PH_LOG_ERROR("PhUsdAssetImporter: cannot pack '{}' with what it names",
                 source);
  fs::remove_all(folder, error);
  return result;
}
