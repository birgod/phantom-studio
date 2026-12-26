#include "asset/PhNewAsset.hpp"

#include "PhEditor.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTimer>

namespace {

QString assetsRoot() {
  return QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
}

// What the person names is the file a new one is kept in, a .graph and not the
// .asset beside it: of the type's own format, or the .res of its properties.
QString sourceExtension(const QString &typeName) {
  const PhTypeInfo *type = PhTypeRegistry::findType(typeName.toStdString());
  if (!type || !type->inheritedMeta(PhMeta::CreatesSourceFile))
    return QStringLiteral(".res");
  const auto &extensions =
      PhAssetTypes::describe(typeName.toStdString()).extensions;
  return extensions.empty() ? QStringLiteral(".asset")
                            : u'.' + QString::fromStdString(extensions.front());
}

} // namespace

QString
phAskNewAssetFile(const QString &title, const QString &filter,
                  const QString &suggestedFile,
                  const std::function<QString(const QFileInfo &)> &refuse) {
  const QString root = assetsRoot();
  if (root.isEmpty())
    return {};
  QString suggestion = QDir(root).filePath(suggestedFile);
  while (true) {
    const QString chosen = PhEditor::instance().pickPath(
        QStringLiteral("save"), title, filter, suggestion);
    if (chosen.isEmpty())
      return {};
    suggestion = chosen;
    const QFileInfo info(chosen);
    // An asset outside the tree is not one: nothing would import it, watch it
    // or find it by id. An absolute answer means another drive.
    const QString relative = QDir(root).relativeFilePath(info.absolutePath());
    if (relative.startsWith(QStringLiteral("..")) ||
        QDir::isAbsolutePath(relative)) {
      PhEditor::instance().warn(
          title, QObject::tr("Assets live under the project's assets "
                             "folder.\n\n%1")
                     .arg(QDir::toNativeSeparators(root)));
      continue;
    }
    if (refuse)
      if (const QString why = refuse(info); !why.isEmpty()) {
        PhEditor::instance().warn(title, why);
        continue;
      }
    return chosen;
  }
}

void phOpenMadeAsset(const QString &assetPath) {
  QTimer::singleShot(0, &PhEditor::instance(), [assetPath] {
    PhEditor::instance().openAsset(assetPath);
  });
}

QString phNewAssetLabel(const QString &typeName) {
  return QObject::tr("New %1...").arg(phDisplayTypeName(typeName));
}

QString phCreateAskedAsset(const QString &typeName, const QString &name) {
  const QString words = phDisplayTypeName(typeName);
  const QString extension = sourceExtension(typeName);
  const QString title = QObject::tr("New %1").arg(words);
  static const QRegularExpression kNotInFileNames(
      QStringLiteral("[\\\\/:*?\"<>|]"));
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  // One that is free, or the dialog asks whether to replace what is there,
  // which this never does.
  const QString suggestion = QString::fromStdString(assets.uniqueNewAssetName(
      typeName.toStdString(), assetsRoot().toStdString(),
      (name.isEmpty() ? QObject::tr("New %1").arg(words)
                      : QString(name).replace(kNotInFileNames, " "))
          .toStdString()));
  const QString chosen =
      phAskNewAssetFile(title, QStringLiteral("%1 (*%2)").arg(words, extension),
                        suggestion + extension);
  if (chosen.isEmpty())
    return {};
  const QFileInfo info(chosen);
  const QString directory = info.absolutePath();
  if (!QDir().mkpath(directory))
    return {};
  // Free in its folder whatever it was called: an asset of another type could
  // be sitting on the name.
  const QString base = QString::fromStdString(
      assets.uniqueNewAssetName(typeName.toStdString(), directory.toStdString(),
                                info.completeBaseName().toStdString()));
  const QString assetPath = QDir(directory).filePath(base + ".asset");
  if (!assets.createAsset(typeName.toStdString(), assetPath.toStdString())) {
    PhEditor::instance().warn(title,
                              QObject::tr("Could not make it:\n%1")
                                  .arg(QDir::toNativeSeparators(assetPath)));
    return {};
  }
  return assetPath;
}
