#include "partlibrary/PhPartsModel.hpp"

#include "PhEditor.hpp"
#include "partlibrary/PhSavePartDialog.hpp"
#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFile.hpp>
#include <scene/prefab/PhPartLibrary.hpp>

#include <QCursor>
#include <QEvent>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

PhPartLibrary &library() {
  return PhEditor::engine().getSubsystem<PhPartLibrary>();
}

// With when it was drawn, for another one to be shown in its place.
QUrl pictureUrl(const std::string &path) {
  if (path.empty())
    return {};
  const QFileInfo file(QString::fromStdString(path));
  QUrl url = QUrl::fromLocalFile(file.absoluteFilePath());
  url.setQuery(QString::number(file.lastModified().toMSecsSinceEpoch()));
  return url;
}

// Those of one part only are found by typing them.
QStringList sharedTags(const std::vector<PhPart> &parts) {
  std::map<std::string, int> counts;
  for (const PhPart &part : parts)
    for (const std::string &tag : std::set(part.tags.begin(), part.tags.end()))
      ++counts[tag];
  std::vector<std::pair<std::string, int>> shared(counts.begin(), counts.end());
  std::erase_if(shared, [](const auto &each) { return each.second < 2; });
  std::ranges::stable_sort(shared, std::greater(),
                           &std::pair<std::string, int>::second);
  QStringList names;
  for (const auto &[name, count] : shared)
    names << QString::fromStdString(name);
  return names;
}

std::optional<PhPart> partOf(const QString &id) {
  const std::vector<PhPart> parts = library().parts();
  const auto found = std::ranges::find(parts, id.toStdString(), &PhPart::id);
  return found == parts.end() ? std::nullopt : std::optional(*found);
}

} // namespace

PhPartsModel::PhPartsModel(QObject *parent) : QObject(parent) {}

void PhPartsModel::setSearch(const QString &words) {
  if (words == _search)
    return;
  _search = words;
  refresh();
}

void PhPartsModel::setTag(const QString &tag) {
  if (tag == _tag)
    return;
  _tag = tag;
  refresh();
  emit changed(); // also where it leaves the same ones
}

void PhPartsModel::follow(QWidget *widget) {
  widget->installEventFilter(this);
  if (widget->isVisible())
    refresh();
}

bool PhPartsModel::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Show)
    refresh();
  return QObject::eventFilter(watched, event);
}

void PhPartsModel::refresh() {
  QVariantList rows;
  const std::vector<PhPart> all = library().parts();
  const QStringList shared = sharedTags(all);
  if (!shared.contains(_tag))
    _tag.clear();
  for (const PhPart &part : all) {
    if (!PhPartLibrary::fits(part, _search.toStdString()) ||
        (!_tag.isEmpty() &&
         std::ranges::find(part.tags, _tag.toStdString()) == part.tags.end()))
      continue;
    QStringList tags;
    for (const std::string &tag : part.tags)
      tags << QString::fromStdString(tag);
    rows << QVariantMap{
        {"id", QString::fromStdString(part.id)},
        {"name", QString::fromStdString(part.name)},
        {"description", QString::fromStdString(part.description)},
        {"tags", tags},
        {"own", part.isOwn},
        {"is3d", part.is3d},
        {"picture", pictureUrl(part.picture)},
        {"prefab", QString::fromStdString(part.prefab)}};
  }
  if (rows == _parts && shared == _tags && all.empty() == _isEmpty)
    return;
  _parts = rows;
  _tags = shared;
  _isEmpty = all.empty();
  emit changed();
}

bool PhPartsModel::save(const QString &prefab, const QString &name,
                        QWidget *parent) {
  PhSavePartDialog dialog(name, parent);
  if (dialog.exec() != QDialog::Accepted)
    return false;
  std::string error;
  const std::string folder =
      library().save(prefab.toStdString(), dialog.name().toStdString(),
                     dialog.description().toStdString(), dialog.tags(), error);
  if (folder.empty()) {
    QMessageBox::warning(parent, tr("Save to Library"),
                         QString::fromStdString(error));
    return false;
  }
  setTag({});
  setSearch({});
  refresh();
  return true;
}

void PhPartsModel::showContextMenu(const QString &id) {
  const auto part = partOf(id);
  if (!part)
    return refresh();
  // Popped up, as the asset browser's: what it does makes the rows anew.
  auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Add to Project"), this, [this, id] { addToProject(id); });
  if (part->isOwn) {
    menu->addSeparator();
    menu->addAction(tr("Delete"), this,
                    [this, id, name = QString::fromStdString(part->name)] {
                      removeAfterAsking(id, name);
                    });
  }
  menu->popup(QCursor::pos());
}

void PhPartsModel::addToProject(const QString &id) {
  const auto part = partOf(id);
  if (!part || !PhEditor::engine().project())
    return;
  std::string error;
  const std::string path = library().bring(part->prefab, error);
  if (path.empty())
    PH_LOG_ERROR("{}", error);
  else
    emit added(QString::fromStdString(PhFile::resolvePath(path)));
}

void PhPartsModel::removeAfterAsking(const QString &id, const QString &name) {
  if (QMessageBox::question(
          qobject_cast<QWidget *>(parent()), tr("Delete Part"),
          tr("Move \"%1\" to the trash? Projects that use it keep their own "
             "copy.")
              .arg(name)) != QMessageBox::Yes)
    return;
  if (!library().remove(id.toStdString()))
    PH_LOG_ERROR("{} could not be moved to the trash", id.toStdString());
  refresh();
}
