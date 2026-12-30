#include "common/PhFontChoices.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhFontAssets.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <font/PhFontSample.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/font/PhSystemFontResource.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QFontDatabase>
#include <QIODevice>
#include <QImage>
#include <QStringList>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {

// Qt lists what is installed for itself, and need not have heard of a font that
// just was. What it is not told of here, a sample would show in another one.
void showToQt(const std::vector<PhFontFaceInfo> &before,
              const std::vector<PhFontFaceInfo> &now) {
  std::set<std::string> known;
  for (const PhFontFaceInfo &font : before)
    known.insert(font.file);
  const QStringList shown = QFontDatabase::families();
  std::set<std::string> unshown;
  for (const PhFontFaceInfo &font : now)
    if (!known.contains(font.file) &&
        !shown.contains(QString::fromStdString(font.family)) &&
        !shown.contains(QString::fromStdString(font.localFamily)))
      unshown.insert(font.file);
  // Its content, as Qt keeps a file in use: it could not be uninstalled.
  for (const std::string &file : unshown)
    if (QFile content(QString::fromStdString(file));
        content.open(QIODevice::ReadOnly))
      QFontDatabase::addApplicationFontFromData(content.readAll());
}

} // namespace

void PhFontChoices::refresh() {
  const auto before = PhFontSystem::listFonts();
  if (!PhFontSystem::refresh())
    return;
  showToQt(before, PhFontSystem::listFonts());
  phFollowInstalledFonts(PhEditor::engine().getSubsystem<PhResourceServer>());
}

QVariantList PhFontChoices::families() {
  const std::vector<PhFontFaceInfo> fonts = PhFontSystem::listFonts();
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

QString PhFontChoices::sampleOf(const QString &assetId, const QString &letters,
                                int pixels, const QColor &color) {
  const auto resource = std::dynamic_pointer_cast<PhFontResource>(
      PhEditor::engine().getSubsystem<PhAssetServer>().openAssetById(
          assetId.toStdString()));
  if (!resource)
    return {};
  resource->load();
  const PhFontChoice font = resource->choice();
  if (!font.isReady())
    return {};
  QString text;
  // Another font would have the rest, and it would say nothing of this one.
  for (const char32_t letter : letters.toStdU32String())
    if (font.face->hasGlyph(letter) ||
        (font.fallback && font.fallback->hasGlyph(letter)))
      text += QString::fromUcs4(&letter, 1);
  text = text.trimmed();
  const auto sample = phFontSample(
      font, text.toStdString(), std::clamp(pixels, 1, 256),
      PhColor(color.redF(), color.greenF(), color.blueF(), color.alphaF()));
  if (!sample)
    return {};
  QByteArray png;
  QBuffer to(&png);
  if (!QImage(sample->data(), sample->width(), sample->height(),
              sample->width() * 4, QImage::Format_RGBA8888)
           .save(&to, "PNG"))
    return {};
  return QStringLiteral("data:image/png;base64,") +
         QString::fromLatin1(png.toBase64());
}

QString PhFontChoices::assetOf(const QString &family, const QString &style) {
  auto font = std::make_shared<PhSystemFontResource>();
  font->setFamily(family.toStdString());
  font->setStyle(style.toStdString());
  const auto asset =
      phFontAssetOf(PhEditor::engine().getSubsystem<PhAssetServer>(), font);
  return asset ? QString::fromStdString(asset->id()) : QString();
}
