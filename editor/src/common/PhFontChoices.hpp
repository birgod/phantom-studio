#pragma once

#include "common/PhEditorApi.hpp"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

// The fonts of this computer, as a field that takes one offers them beside
// those of the project (FontSearchForm.qml).
namespace PhFontChoices {

// Each family once: { "family", "local" (what the user's language calls it, or
// ""), "styles" (lightest first, one that leans after the upright one), "style"
// (the plain one), "hasJapanese" }.
PH_EDITOR_API QVariantList families();

// { "family", "style" } of an asset that is one of these by its name; empty for
// any other.
PH_EDITOR_API QVariantMap of(const QString &assetId);

// The id of the project's asset for it, made where there is none yet; empty
// where it cannot be.
PH_EDITOR_API QString assetOf(const QString &family, const QString &style);

} // namespace PhFontChoices
