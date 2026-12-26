#pragma once

#include <QString>
#include <functional>

class QFileInfo;

// Where a new asset goes and what it is called, asked in one save dialog that
// opens on the asset tree: the places that make one (a property's choices, Add
// Component, a graph's menu) have no folder of their own to work from. Asked
// again, with what was typed, when the answer cannot be used -- outside the
// assets folder, or what `refuse` says (the reason, shown as it is). The file
// as chosen; empty when the person cancelled.
QString
phAskNewAssetFile(const QString &title, const QString &filter,
                  const QString &suggestedFile,
                  const std::function<QString(const QFileInfo &)> &refuse = {});

// Make an asset of `typeName` where the person says. Its .asset path; empty
// when they cancelled or it could not be made (said in a dialog). `name` is
// what it is offered as, "New <type>" without one.
QString phCreateAskedAsset(const QString &typeName, const QString &name = {});

// Open an asset just made, once whoever made it has used it: opening moves the
// documents, and the panel that asked may not be there after. What was selected
// stays, being what it was made for.
void phOpenMadeAsset(const QString &assetPath);

// "New Graph..." for GraphResource: the entry that makes one.
QString phNewAssetLabel(const QString &typeName);
