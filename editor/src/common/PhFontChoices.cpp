#include "common/PhFontChoices.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhFontAssets.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/font/PhSystemFontResource.hpp>

#include <QStringList>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <tuple>
#include <vector>

QVariantList PhFontChoices::families() {
  const std::vector<PhFontFaceInfo> &fonts = PhFontSystem::listFonts();
  QVariantList made;
  for (auto from = fonts.begin(); from != fonts.end();) {
    std::vector<const PhFontFaceInfo *> faces;
    for (const std::string &family = from->family;
         from != fonts.end() && from->family == family; ++from)
      faces.push_back(&*from);
    std::ranges::stable_sort(faces, {}, [](const PhFontFaceInfo *font) {
      return std::tuple(font->weight, font->slanted);
    });
    const PhFontFaceInfo *plain =
        *std::ranges::min_element(faces, {}, [](const PhFontFaceInfo *font) {
          // A narrow one weighs as much.
          const bool isPlain =
              font->style == "Regular" || font->style == "Book";
          return std::tuple(!isPlain, font->slanted,
                            std::abs(font->weight - 400));
        });
    QStringList styles;
    for (const PhFontFaceInfo *font : faces)
      if (const QString style = QString::fromStdString(font->style);
          !styles.contains(style))
        styles << style;
    made << QVariantMap{{"family", QString::fromStdString(plain->family)},
                        {"local", QString::fromStdString(plain->localFamily)},
                        {"styles", styles},
                        {"style", QString::fromStdString(plain->style)},
                        {"hasJapanese", plain->hasJapanese}};
  }
  return made;
}

QVariantMap PhFontChoices::of(const QString &assetId) {
  if (assetId.isEmpty())
    return {};
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  const auto font = std::dynamic_pointer_cast<PhSystemFontResource>(
      assets.openAssetById(assetId.toStdString()));
  if (!font)
    return {};
  return {{"family", QString::fromStdString(font->family())},
          {"style", QString::fromStdString(font->style())}};
}

QString PhFontChoices::assetOf(const QString &family, const QString &style) {
  auto font = std::make_shared<PhSystemFontResource>();
  font->setFamily(family.toStdString());
  font->setStyle(style.toStdString());
  const auto asset =
      phFontAssetOf(PhEditor::engine().getSubsystem<PhAssetServer>(), font);
  return asset ? QString::fromStdString(asset->id()) : QString();
}
