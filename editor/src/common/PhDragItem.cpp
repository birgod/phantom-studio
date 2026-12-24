#include "common/PhDragItem.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <scene/prefab/PhPartLibrary.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace {

PhDragItem fromJson(const QJsonObject &o) {
  PhDragItem item;
  item.kind = o.value("kind").toString() == "object" ? PhDragItem::Kind::Object
                                                     : PhDragItem::Kind::Asset;
  item.typeName = o.value("typeName").toString();
  item.path = o.value("path").toString();
  item.fragment = o.value("fragment").toString();
  item.objectId = o.value("objectId").toString();
  item.sceneId = o.value("sceneId").toString();
  item.label = o.value("label").toString();
  return item;
}

} // namespace

PhDragItem PhDragItem::asset(const QString &filePath, const QString &typeName) {
  const std::string ref = filePath.toStdString();
  PhDragItem item;
  item.typeName = typeName;
  item.path = QString::fromStdString(PhSubAsset::ownerOf(ref));
  if (PhSubAsset::isSubAsset(ref))
    item.fragment = QString::fromStdString(PhSubAsset::localOf(ref));
  return item;
}

PhDragItem PhDragItem::parse(const QString &json) {
  auto items = parseAll(json);
  return items.empty() ? PhDragItem{} : items.front();
}

std::vector<PhDragItem> PhDragItem::parseAll(const QString &json) {
  const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
  std::vector<PhDragItem> items;
  if (!o.contains("items")) {
    if (PhDragItem item = fromJson(o); item.isValid())
      items.push_back(std::move(item));
    return items;
  }
  for (const QJsonValue &v : o.value("items").toArray())
    if (PhDragItem item = fromJson(v.toObject()); item.isValid())
      items.push_back(std::move(item));
  return items;
}

QString PhDragItem::brought(const QString &descriptor) {
  auto &library = PhEditor::engine().getSubsystem<PhPartLibrary>();
  std::vector<PhDragItem> items = parseAll(descriptor);
  bool isAny = false;
  std::erase_if(items, [&](PhDragItem &item) {
    const std::string path = item.path.toStdString();
    if (item.kind != Kind::Asset || !path.ends_with(".prefab") ||
        !library.holds(path))
      return false;
    isAny = true;
    std::string error;
    item.path = QString::fromStdString(
        PhFilePath::resolveString(library.bring(path, error)));
    if (!error.empty())
      PH_LOG_ERROR("{}", error);
    return !error.empty();
  });
  return isAny ? describe(items) : descriptor;
}

QString PhDragItem::describe(std::span<const PhDragItem> items) {
  QJsonObject o;
  if (items.size() == 1) {
    o = items.front().toJson();
  } else {
    QJsonArray list;
    for (const PhDragItem &item : items)
      list.append(item.toJson());
    o["items"] = list;
  }
  return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

bool PhDragItem::canDropAny(const QString &descriptor, PhDropTarget target,
                            const PhDropSlot &slot) {
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  return std::ranges::any_of(parseAll(descriptor), [&](const PhDragItem &item) {
    return drops.canAccept(target, item.toPayload(), slot);
  });
}

std::optional<PhDropTarget> PhDragItem::sceneTarget(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::SceneComposite:
    return PhDropTarget::SceneComposite;
  case PhScene::SceneType::Scene3D:
    return PhDropTarget::Scene3d;
  case PhScene::SceneType::Scene2D:
    return PhDropTarget::Scene2d;
  case PhScene::SceneType::SceneGraph:
    return PhDropTarget::SceneGraph;
  case PhScene::SceneType::Custom:
    break;
  }
  return std::nullopt;
}

QJsonObject PhDragItem::toJson() const {
  QJsonObject o;
  o["typeName"] = typeName;
  if (kind == Kind::Object) {
    o["kind"] = "object";
    o["objectId"] = objectId;
    o["sceneId"] = sceneId;
    o["label"] = label;
  } else {
    o["kind"] = "asset";
    o["path"] = path;
    if (!fragment.isEmpty())
      o["fragment"] = fragment;
  }
  return o;
}
