#include "asset/PhAssetImporter.hpp"

#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

PhImportProbe PhImportProbe::forPath(const std::string &sourcePath) {
  PhImportProbe probe;
  probe.sourcePath = sourcePath;
  probe.isDirectory = PhFile::isDirectory(sourcePath);
  if (probe.isDirectory)
    return probe;

  std::string ext =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(sourcePath).extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::ranges::transform(ext, ext.begin(),
                         [](unsigned char c) { return std::tolower(c); });
  probe.extension = std::move(ext);

  PhFile file(sourcePath);
  if (file.open(PhFile::ReadOnly)) {
    uint8_t bytes[16] = {};
    const size_t read = file.read(bytes, sizeof(bytes));
    probe.header.assign(reinterpret_cast<const char *>(bytes), read);
  }
  return probe;
}

PH_REGISTRATION {
  PhType<PhImportedAsset>("ImportedAsset")
      .module("Asset")
      .constructor<>()
      .property("asset", &PhImportedAsset::asset)
      .property("assetPath", &PhImportedAsset::assetPath);

  PhType<PhImportResult>("ImportResult")
      .module("Asset")
      .constructor<>()
      .property("succeeded", &PhImportResult::succeeded)
      .property("assets", &PhImportResult::assets)
      .property("mainAssetId", &PhImportResult::mainAssetId);
}
