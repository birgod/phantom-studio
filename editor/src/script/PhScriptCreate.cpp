#include "PhScriptCreate.hpp"

#include "PhEditor.hpp"

#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhScriptClass.hpp>
#include <PhScriptResource.hpp>
#include <QDir>
#include <QMenu>
#include <scripting/PhScriptingServer.hpp>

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
                                const QString &baseTypeName) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  const QString projectRoot =
      QString::fromStdString(PhEngine::getInstance().getProjectRoot());
  if (projectRoot.isEmpty())
    return {};

  const QString name = PhEditor::getInstance().promptText(
      QObject::tr("New Script"), QObject::tr("Class name:"),
      QStringLiteral("NewScript"));
  if (name.trimmed().isEmpty())
    return {};

  // Scripts made this way go where scripts go, so the asset browser shows them
  // together instead of scattering them at the root.
  const QDir dir(QDir(projectRoot).filePath("assets/scripts"));
  if (!dir.exists() && !QDir().mkpath(dir.absolutePath()))
    return {};

  const QString base = QString::fromStdString(assets->uniqueAssetBaseName(
      dir.absolutePath().toStdString(), name.trimmed().toStdString()));
  const QString assetPath = dir.filePath(base + ".asset");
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

void phAddNewScriptEntry(QMenu &menu, const QString &title,
                         const QString &baseTypeName,
                         std::function<void(const PhNewScript &)> made,
                         std::function<void()> notify) {
  const auto choices = phScriptLanguageChoices();
  if (choices.isEmpty())
    return;
  // Set apart from whatever is already there, and nothing to set apart when it
  // is the first thing in the menu.
  if (!menu.isEmpty())
    menu.addSeparator();

  auto make = [made, notify, baseTypeName](const QString &extension) {
    const PhNewScript created = phCreateScriptAsset(extension, baseTypeName);
    if (notify)
      notify();
    if (created.isValid() && made)
      made(created);
  };

  // One language is not a choice, so it is not made into a menu to open.
  if (choices.size() == 1) {
    QObject::connect(menu.addAction(title + QStringLiteral("...")),
                     &QAction::triggered, &menu,
                     [make, e = choices.front().second] { make(e); });
    return;
  }
  QMenu *sub = menu.addMenu(title);
  for (const auto &[label, extension] : choices)
    QObject::connect(sub->addAction(label), &QAction::triggered, sub,
                     [make, extension] { make(extension); });
}
