#pragma once

#include "common/PhEditorApi.hpp"

#include <QColor>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// The fonts of this computer, as a field that takes one offers them beside
// those of the project (FontSearchForm.qml).
namespace PhFontChoices {

// Looks for fonts that were installed or removed since the last time
// (PhFontSystem::refresh). Those of the project that had to be stood in for and
// are there now are shown as they are.
PH_EDITOR_API void refresh();

// Each family once: { "family", "local" (what the user's language calls it, or
// ""), "styles" (lightest first, one that leans after the upright one), "style"
// (the plain one), "hasJapanese" }.
PH_EDITOR_API QVariantList families();

// { "family", "style" } of an asset that is one of these by its name; empty for
// any other.
PH_EDITOR_API QVariantMap of(const QString &assetId);

// A picture (a data: URL) of a font of the project by those of `parts` that it
// has letters for, as a Text shows them: for one Qt does not know by a name, a
// file or a font set. Empty where there is nothing to show.
PH_EDITOR_API QString sampleOf(const QString &assetId, const QStringList &parts,
                               int pixels, const QColor &color);

// The id of the project's asset for it, made where there is none yet; empty
// where it cannot be.
PH_EDITOR_API QString assetOf(const QString &family, const QString &style);

} // namespace PhFontChoices
