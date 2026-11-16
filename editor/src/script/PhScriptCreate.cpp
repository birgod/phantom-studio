#include "script/PhScriptCreate.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QDir>
#include <QFileInfo>
#include <QMenu>

QList<QPair<QString, QString>> phScriptLanguageChoices() {
  QList<QPair<QString, QString>> choices;
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting)
    return choices;
  for (const PhScriptLanguageInfo &info :
       scripting->getRegisteredLanguageInfos()) {
    const QString label = QString::fromStdString(
        info.displayName.empty() ? info.name : info.displayName);
    choices.append({label, QString::fromStdString(info.extension)});
  }
  return choices;
}

PhNewScript phCreateScriptAsset(const QString &languageExtension,
                                const QString &languageLabel,
                                const QString &baseTypeName) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  const QString assetsRoot =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
  if (assetsRoot.isEmpty())
    return {};

  // Where the file goes and what it is called, asked in one native dialog.
  //
  // The routes that come through here have no folder to work from -- Add
  // Component is standing on a node, the graph on a canvas -- and asking only
  // for a name meant every script they made landed in assets/scripts whatever
  // the project's own layout was. The browser opens on the asset tree, so the
  // answer to "where" is the tree itself rather than a rule written here.
  //
  // The name is what the class is called inside the file, and renaming the
  // asset afterwards does not rewrite that -- another reason to ask now.
  QString suggestion =
      QDir(assetsRoot)
          .filePath(QStringLiteral("NewScript") + languageExtension);
  QString directory;
  QString base;
  // Asked again rather than abandoned when the answer cannot be used: the
  // dialog comes back with what was typed, which is what a person about to
  // change one word expects.
  while (true) {
    const QString chosen = PhEditor::getInstance().pickPath(
        QStringLiteral("save"), QObject::tr("New Script"),
        QStringLiteral("%1 (*%2)")
            .arg(languageLabel.isEmpty() ? QObject::tr("Script")
                                         : languageLabel,
                 languageExtension),
        suggestion);
    if (chosen.isEmpty())
      return {};
    suggestion = chosen;

    const QFileInfo info(chosen);
    directory = info.absolutePath();

    // Inside the asset tree, because an asset outside it is not one: nothing
    // would import it, watch it or find it by id. An absolute answer from
    // relativeFilePath means another drive, which is as outside as "..".
    const QString relative = QDir(assetsRoot).relativeFilePath(directory);
    if (relative.startsWith(QStringLiteral("..")) ||
        QDir::isAbsolutePath(relative)) {
      PhEditor::getInstance().warn(
          QObject::tr("New Script"),
          QObject::tr("Scripts live under the project's assets folder.\n\n%1")
              .arg(QDir::toNativeSeparators(assetsRoot)));
      continue;
    }

    // The name becomes a class, and a class name is one namespace shared with
    // the engine's own types and every other script. Asked here because the
    // refusal would otherwise arrive after the file was written, as a line in
    // the log and an asset that never loads.
    base = info.completeBaseName();
    const std::string className =
        PhScriptNaming::classIdentifier(base.toStdString());
    if (const std::string conflict = PhScriptType::nameConflict(className);
        !conflict.empty()) {
      PhEditor::getInstance().warn(QObject::tr("New Script"),
                                   QObject::tr("%1.\n\nPick another name.")
                                       .arg(QString::fromStdString(conflict)));
      continue;
    }
    break;
  }

  if (!QDir().mkpath(directory))
    return {};

  // The file name is free of collisions in its folder even though the class
  // name is: an asset of another type could be sitting on it.
  base = QString::fromStdString(
      assets->uniqueAssetBaseName(directory.toStdString(), base.toStdString()));
  const QString assetPath = QDir(directory).filePath(base + ".asset");
  if (!assets->createAsset("ScriptResource", assetPath.toStdString(),
                           languageExtension.toStdString(),
                           baseTypeName.toStdString()))
    return {};

  // Described here rather than left to whoever uses it, so a template that does
  // not compile has already said so. The class name comes back from the same
  // call: what the file declares is what a node kind is named by, and deriving
  // it from the asset name again would be a second rule to keep in step.
  //
  // A refused class is not a failure: the asset exists either way, and a script
  // the compiler rejected is still what the user asked for -- it goes where it
  // was going and shows the error there, which is where they can fix it.
  PhNewScript created{assetPath, {}};
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (auto script = std::dynamic_pointer_cast<PhScriptResource>(
          assets->openAsset(assetPath.toStdString()));
      scripting && script) {
    const std::vector<PhScriptClass> classes =
        scripting->classesOfScript(script);
    if (!classes.empty())
      created.className = QString::fromStdString(classes.front().name);
  }
  return created;
}

QList<QPair<QString, QString>> phScriptBaseChoices(const QString &derivedFrom) {
  PhTypeInfo *family =
      derivedFrom.isEmpty()
          ? nullptr
          : PhTypeRegistry::getTypeByName(derivedFrom.toStdString());

  QList<QPair<QString, QString>> bases;
  for (const std::string &name : PhScriptType::allowedBaseTypes()) {
    const QString typeName = QString::fromStdString(name);
    if (family) {
      PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
      if (!type ||
          (type != family && !PhTypeRegistry::isDerivedFrom(type, family)))
        continue;
    }

    // Split into words, rather than the asset browser's display rule: that one
    // strips "Component3d" as a suffix, which is the whole name here and would
    // leave the entry blank.
    QString label;
    for (int i = 0; i < typeName.size(); ++i) {
      const QChar c = typeName[i];
      if (i > 0) {
        const QChar previous = typeName[i - 1];
        if ((previous.isLower() && c.isUpper()) ||
            (previous.isLetter() && c.isDigit()))
          label += ' ';
      }
      label += c;
    }
    // "3d" reads as a word here, not as a spelling: Node 3D.
    label.replace(QStringLiteral("2d"), QStringLiteral("2D"));
    label.replace(QStringLiteral("3d"), QStringLiteral("3D"));
    bases.append({label, typeName});
  }
  return bases;
}

void phAddNewScriptEntry(QMenu &menu, const QString &title,
                         const QList<QPair<QString, QString>> &bases,
                         std::function<void(const PhNewScript &)> made,
                         std::function<void()> notify) {
  const auto languages = phScriptLanguageChoices();
  if (languages.isEmpty() || bases.isEmpty())
    return;
  // Set apart from whatever is already there, and nothing to set apart when it
  // is the first thing in the menu.
  if (!menu.isEmpty())
    menu.addSeparator();

  auto make = [made, notify](const QString &language, const QString &extension,
                             const QString &baseTypeName) {
    const PhNewScript created =
        phCreateScriptAsset(extension, language, baseTypeName);
    if (notify)
      notify();
    if (created.isValid() && made)
      made(created);
  };

  // One language and one base is not a choice, so it stays a single action
  // rather than a menu to open.
  if (languages.size() == 1 && bases.size() == 1) {
    QObject::connect(
        menu.addAction(title + QStringLiteral("...")), &QAction::triggered,
        &menu, [make, language = languages.front(), base = bases.front()] {
          make(language.first, language.second, base.second);
        });
    return;
  }

  QMenu *sub = menu.addMenu(title);
  for (const auto &[language, extension] : languages) {
    // The language leads, as it does in the asset browser's New menu. A single
    // base adds no level: what would be asked has one answer.
    if (bases.size() == 1) {
      QObject::connect(sub->addAction(language + QStringLiteral("...")),
                       &QAction::triggered, sub,
                       [make, language, extension, base = bases.front()] {
                         make(language, extension, base.second);
                       });
      continue;
    }
    QMenu *languageMenu = sub->addMenu(language);
    for (const auto &[baseLabel, baseType] : bases)
      QObject::connect(
          languageMenu->addAction(baseLabel + QStringLiteral("...")),
          &QAction::triggered, languageMenu,
          [make, language, extension, baseType] {
            make(language, extension, baseType);
          });
  }
}
