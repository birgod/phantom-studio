#include "asset/PhFontAssets.hpp"

#include "asset/PhAssetServer.hpp"
#include "asset/PhOnlineAssetFiles.hpp"
#include "os/PhFile.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "resource/font/PhFontSetResource.hpp"
#include "resource/font/PhSystemFontResource.hpp"

#include <optional>
#include <string>
#include <utility>

namespace {

constexpr const char *kPlace = "assets://Fonts";

std::shared_ptr<PhFontResource> systemFont(PhAssetServer &assets,
                                           const PhSystemFontResource &font) {
  constexpr const char *kType = "SystemFontResource";
  for (const std::string &path : assets.assetPathsOfType(kType)) {
    if (!assets.isOffered(path))
      continue;
    auto there =
        std::dynamic_pointer_cast<PhSystemFontResource>(assets.openAsset(path));
    if (there && there->family() == font.family() &&
        there->style() == font.style())
      return there;
  }
  PhFile::makePath(kPlace);
  const std::string name = assets.uniqueNewAssetName(
      kType, kPlace,
      phAssetFileName(font.style().empty()
                          ? font.family()
                          : font.family() + " " + font.style()));
  const std::string path = std::string(kPlace) + "/" + name + ".asset";
  if (!assets.createAsset(kType, path))
    return nullptr;
  auto made =
      std::dynamic_pointer_cast<PhSystemFontResource>(assets.openAsset(path));
  if (!made)
    return nullptr;
  made->setFamily(font.family());
  made->setStyle(font.style());
  return assets.saveInstanceAsset(path) ? made : nullptr;
}

std::optional<std::string> contentOf(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return std::nullopt;
  return file.readAll();
}

std::shared_ptr<PhFontResource> fileFont(PhAssetServer &assets,
                                         const PhFileFontResource &font) {
  const auto content = contentOf(font.sourcePath());
  if (!content)
    return nullptr;
  const auto open = [&](const std::string &path) {
    return std::dynamic_pointer_cast<PhFontResource>(assets.openAsset(path));
  };
  for (const std::string &path : assets.assetPathsOfType("FileFontResource")) {
    const std::string source =
        PhAssetServer::resolveSource(assets.assetByPath(path));
    if (assets.isOffered(path) && PhFile::isFile(source) &&
        PhFile::size(source) == content->size() && contentOf(source) == content)
      if (auto there = open(path))
        return there;
  }
  PhFile::makePath(kPlace);
  const PhImportResult result =
      assets.importBeside(PhFile::resolvePath(font.sourcePath()), kPlace);
  return result.succeeded && !result.assets.empty()
             ? open(result.assets.front().assetPath)
             : nullptr;
}

} // namespace

std::shared_ptr<PhFontResource>
phFontAssetOf(PhAssetServer &assets,
              const std::shared_ptr<PhFontResource> &font) {
  if (!font || !assets.pathForId(font->id()).empty())
    return font;
  if (const auto *system =
          dynamic_cast<const PhSystemFontResource *>(font.get()))
    return systemFont(assets, *system);
  if (const auto *file = dynamic_cast<const PhFileFontResource *>(font.get()))
    return fileFont(assets, *file);
  return nullptr;
}

std::shared_ptr<PhFontSetResource>
phKeepFontSet(PhAssetServer &assets, const std::string &path, PhFontSet set) {
  set = PhFontSetResource::unfolded(std::move(set));
  const auto made =
      std::dynamic_pointer_cast<PhFontSetResource>(assets.openAsset(path));
  if (!made)
    return nullptr;
  made->setFont(
      PhRef<PhFontResource>(phFontAssetOf(assets, set.font.shared())));
  made->setFallbackFont(
      PhRef<PhFontResource>(phFontAssetOf(assets, set.fallbackFont.shared())));
  made->setFallbackSize(set.fallbackSize);
  made->setFallbackOffset(set.fallbackOffset);
  return assets.saveInstanceAsset(path) ? made : nullptr;
}
