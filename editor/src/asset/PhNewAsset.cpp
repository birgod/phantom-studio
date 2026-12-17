#include "asset/PhNewAsset.hpp"

#include "PhEditor.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeChain.hpp>

#include <QDir>
#include <QFileInfo>
#include <QTimer>

namespace {

QString assetsRoot() {
  return QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
}

// The type's own file format, which is what the person names: a .graph, not
// the .asset beside it.
QString sourceExtension(const QString &typeName) {
  const QString first = QString::fromStdString(
                            PhTypeChain::metadataString(typeName.toStdString(),
                                                        PhMeta::Extensions, ""))
                            .split(u',', Qt::SkipEmptyParts)
                            .value(0)
                            .trimmed();
  return first.isEmpty() ? QStringLiteral(".asset") : u'.' + first;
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
    const QString chosen = PhEditor::getInstance().pickPath(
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
      PhEditor::getInstance().warn(
          title, QObject::tr("Assets live under the project's assets "
                             "folder.\n\n%1")
                     .arg(QDir::toNativeSeparators(root)));
      continue;
    }
    if (refuse)
      if (const QString why = refuse(info); !why.isEmpty()) {
        PhEditor::getInstance().warn(title, why);
        continue;
      }
    return chosen;
  }
}

void phOpenMadeAsset(const QString &assetPath) {
  const PhAsset *asset =
      PhEditor::engine().getSubsystem<PhAssetServer>().getByPath(
          assetPath.toStdString());
  if (!asset)
    return;
  QTimer::singleShot(0, &PhEditor::getInstance(),
                     [id = QString::fromStdString(asset->id)] {
                       PhEditor::getInstance().revealResource(id);
                     });
}

QString phNewAssetLabel(const QString &typeName) {
  return QObject::tr("New %1...").arg(phDisplayTypeName(typeName));
}

QString phCreateAskedAsset(const QString &typeName) {
  const QString words = phDisplayTypeName(typeName);
  const QString extension = sourceExtension(typeName);
  const QString title = QObject::tr("New %1").arg(words);
  const QString chosen =
      phAskNewAssetFile(title, QStringLiteral("%1 (*%2)").arg(words, extension),
                        QObject::tr("New %1").arg(words) + extension);
  if (chosen.isEmpty())
    return {};
  const QFileInfo info(chosen);
  const QString directory = info.absolutePath();
  if (!QDir().mkpath(directory))
    return {};
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  // Free in its folder whatever it was called: an asset of another type could
  // be sitting on the name.
  const QString base = QString::fromStdString(assets.uniqueAssetBaseName(
      directory.toStdString(), info.completeBaseName().toStdString()));
  const QString assetPath = QDir(directory).filePath(base + ".asset");
  if (!assets.createAsset(typeName.toStdString(), assetPath.toStdString())) {
    PhEditor::getInstance().warn(title,
                                 QObject::tr("Could not make it:\n%1")
                                     .arg(QDir::toNativeSeparators(assetPath)));
    return {};
  }
  return assetPath;
}
