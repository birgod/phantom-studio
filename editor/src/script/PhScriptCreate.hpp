#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <functional>

class QMenu;

// Making a new script from inside the editor.
//
// Two places offer it and a third could: Add Component makes one to put on a
// node, and the graph's Add menu makes one to *be* a node. They ask the same
// two questions -- which language, what class name -- so they ask them with the
// same code rather than each growing its own dialog and its own language list.
struct PhNewScript {
  QString assetPath;
  // The class the file declares, which is what a node kind is named by. Empty
  // when the template did not compile, in which case the asset still exists and
  // the error is on it.
  QString className;

  bool isValid() const { return !assetPath.isEmpty(); }
};

// The languages a new script could be written in, as (label, extension). From
// the registered backends, so a language a plugin brings appears by itself.
QList<QPair<QString, QString>> phScriptLanguageChoices();

// Ask where the file goes and what it is called -- a native save dialog on the
// asset tree -- and create the asset there, extending `baseTypeName`. Invalid
// when the user cancelled, chose somewhere outside the assets folder, or the
// file could not be written.
//
// The name is asked for up front rather than auto-numbered, because it becomes
// the class name inside the file, and renaming the asset afterwards does not
// rewrite that.
PhNewScript phCreateScriptAsset(const QString &languageExtension,
                                const QString &languageLabel,
                                const QString &baseTypeName);

// Add the entry to `menu`: one action when the build has a single language, a
// submenu of them when it has more. `made` is called with the created script;
// `notify` after every attempt, so a panel can refresh whatever the dialog
// covered up.
void phAddNewScriptEntry(QMenu &menu, const QString &title,
                         const QString &baseTypeName,
                         std::function<void(const PhNewScript &)> made,
                         std::function<void()> notify = {});
