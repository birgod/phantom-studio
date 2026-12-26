#include "asset/PhAssetOrigins.hpp"

#include <QDesktopServices>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace {

bool isWebPage(const QUrl &url) {
  return url.isValid() && url.scheme() == QStringLiteral("https");
}

QString webPage(const std::string &url) {
  const QString text = QString::fromStdString(url);
  return isWebPage(QUrl(text)) ? text : QString();
}

} // namespace

namespace PhAssetOrigins {

QString licenseLabel(const PhAssetOrigin &origin) {
  const QString license = QString::fromStdString(origin.license);
  static const QRegularExpression commons(
      QStringLiteral("^CC(0|-BY(?:-[A-Z]+)*)(?:-[0-9.]+)?$"));
  if (const auto match = commons.match(license); match.hasMatch()) {
    const QString terms = match.captured(1);
    return terms.startsWith('-') ? "CC " + terms.mid(1) : "CC" + terms;
  }
  const QString site = QString::fromStdString(origin.provider) + ' ';
  return license.startsWith(site) ? license.mid(site.size()) : license;
}

QVariantMap describe(const PhAssetOrigin &origin) {
  if (origin.isEmpty())
    return {};
  QStringList authors;
  for (const std::string &author : origin.authors)
    authors << QString::fromStdString(author);
  return {{"provider", QString::fromStdString(origin.provider)},
          {"url", webPage(origin.url)},
          {"authors", authors.join(QStringLiteral(", "))},
          {"license", QString::fromStdString(origin.license)},
          {"licenseLabel", licenseLabel(origin)},
          {"licenseUrl", webPage(origin.licenseUrl)},
          {"isRestricted", origin.isRestricted()},
          {"isProtected", origin.isProtected},
          {"isNonCommercial", origin.isNonCommercial}};
}

void openPage(const QString &url) {
  if (const QUrl page(url); isWebPage(page))
    QDesktopServices::openUrl(page);
}

} // namespace PhAssetOrigins
