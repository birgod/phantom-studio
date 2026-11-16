#include "script/PhScriptToolingConfig.hpp"

#include <core/PhLog.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

namespace PhScriptToolingConfig {

bool writeVsCodeSettings(const QString &projectRoot) {
  if (projectRoot.isEmpty())
    return false;

  const QDir root(projectRoot);
  const QString dirPath = root.filePath(QStringLiteral(".vscode"));
  const QString filePath =
      QDir(dirPath).filePath(QStringLiteral("settings.json"));

  QJsonObject settings;
  QFile file(filePath);
  if (file.exists()) {
    if (!file.open(QIODevice::ReadOnly))
      return false;
    const QByteArray existing = file.readAll();
    file.close();

    if (!existing.trimmed().isEmpty()) {
      QJsonParseError error{};
      const QJsonDocument document = QJsonDocument::fromJson(existing, &error);
      if (error.error != QJsonParseError::NoError || !document.isObject()) {
        // Someone's hand-written file (VS Code tolerates comments in it, which
        // are not JSON). Rewriting it would throw away their settings.
        PH_LOG_WARN("Leaving {} alone: it is not plain JSON. Add "
                    "\"python.analysis.stubPath\": \".phantom/stubs\" to get "
                    "script completion.",
                    filePath.toStdString());
        return false;
      }
      settings = document.object();
    }
  }

  // Where PhEngine.pyi is. Pyright/Pylance look up "<stubPath>/<module>.pyi".
  settings[QStringLiteral("python.analysis.stubPath")] =
      QStringLiteral(".phantom/stubs");

  // Scripts import each other by file name, so the asset folder has to be on
  // the analyzer's path the same way it is on the engine's.
  QJsonArray extraPaths =
      settings.value(QStringLiteral("python.analysis.extraPaths")).toArray();
  const QStringList wanted = {QStringLiteral("assets"),
                              QStringLiteral(".phantom/stubs")};
  for (const QString &path : wanted) {
    bool present = false;
    for (const QJsonValue &value : extraPaths)
      if (value.toString() == path)
        present = true;
    if (!present)
      extraPaths.append(path);
  }
  settings[QStringLiteral("python.analysis.extraPaths")] = extraPaths;

  // Same reason as in pyrightconfig.json: stubs for a native module.
  QJsonObject overrides =
      settings
          .value(QStringLiteral("python.analysis.diagnosticSeverityOverrides"))
          .toObject();
  overrides[QStringLiteral("reportMissingModuleSource")] =
      QStringLiteral("none");
  settings[QStringLiteral("python.analysis.diagnosticSeverityOverrides")] =
      overrides;

  // Phantom's own bookkeeping, hidden from the file tree. Someone opening the
  // project in an editor is there for the scripts; the sidecar an asset carries
  // and the build directory are never opened by hand and only crowd the list.
  //
  // Each entry is written only when the file does not mention it, so anyone who
  // sets one to false keeps it -- unlike our own keys above, this is a matter
  // of taste rather than of the analyzer working.
  QJsonObject excluded =
      settings.value(QStringLiteral("files.exclude")).toObject();
  for (const QString &pattern :
       {QStringLiteral("**/*.asset"), QStringLiteral("**/*.res"),
        QStringLiteral(".phantom")})
    if (!excluded.contains(pattern))
      excluded[pattern] = true;
  settings[QStringLiteral("files.exclude")] = excluded;

  if (!root.mkpath(QStringLiteral(".vscode")))
    return false;
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return false;

  const QJsonDocument document(settings);
  return file.write(document.toJson(QJsonDocument::Indented)) != -1;
}

bool writePyrightConfig(const QString &projectRoot) {
  if (projectRoot.isEmpty())
    return false;

  const QString filePath =
      QDir(projectRoot).filePath(QStringLiteral("pyrightconfig.json"));

  QJsonObject config;
  QFile file(filePath);
  if (file.exists()) {
    if (!file.open(QIODevice::ReadOnly))
      return false;
    const QByteArray existing = file.readAll();
    file.close();
    if (!existing.trimmed().isEmpty()) {
      QJsonParseError error{};
      const QJsonDocument document = QJsonDocument::fromJson(existing, &error);
      if (error.error != QJsonParseError::NoError || !document.isObject()) {
        PH_LOG_WARN("Leaving {} alone: it is not plain JSON.",
                    filePath.toStdString());
        return false;
      }
      config = document.object();
    }
  }

  config[QStringLiteral("stubPath")] = QStringLiteral(".phantom/stubs");

  QJsonArray extraPaths = config.value(QStringLiteral("extraPaths")).toArray();
  for (const QString &path :
       {QStringLiteral("assets"), QStringLiteral(".phantom/stubs")}) {
    bool present = false;
    for (const QJsonValue &value : extraPaths)
      if (value.toString() == path)
        present = true;
    if (!present)
      extraPaths.append(path);
  }
  config[QStringLiteral("extraPaths")] = extraPaths;
  // PhEngine is a native module: there is no .py behind the stubs, and saying
  // so stops the checker reporting every engine import as unresolved.
  config[QStringLiteral("reportMissingModuleSource")] = QStringLiteral("none");

  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return false;
  return file.write(QJsonDocument(config).toJson(QJsonDocument::Indented)) !=
         -1;
}

bool writeAll(const QString &projectRoot) {
  // Both are wanted: the pyright config serves every tool, the VS Code one is
  // what an already-open workspace reads.
  const bool pyright = writePyrightConfig(projectRoot);
  const bool vscode = writeVsCodeSettings(projectRoot);
  return pyright && vscode;
}

} // namespace PhScriptToolingConfig
