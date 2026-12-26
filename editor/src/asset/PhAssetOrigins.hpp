#pragma once

#include <asset/PhAsset.hpp>

#include <QString>
#include <QVariantMap>

// Where an asset is from, as the panels say it: the asset browser and the one
// of the sites.
namespace PhAssetOrigins {

// Short enough to stand on a picture: "CC BY-NC" for CC-BY-NC-4.0, and what a
// site calls a licence of its own without the site's name.
QString licenseLabel(const PhAssetOrigin &origin);
// {provider, url, authors, license, licenseLabel, licenseUrl, isRestricted,
// isProtected, isNonCommercial}, or empty for what is from nowhere. The two
// addresses are of web pages, or empty.
QVariantMap describe(const PhAssetOrigin &origin);
// In the browser, and only a web page: the address is what a site, or a file of
// the project, says.
void openPage(const QString &url);

} // namespace PhAssetOrigins
