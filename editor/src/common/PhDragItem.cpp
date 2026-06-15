#include "PhDragItem.hpp"

#include <QJsonDocument>
#include <QJsonObject>

PhDragItem PhDragItem::parse(const QString &json) {
  PhDragItem item;
  const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
  item.kind =
      o.value("kind").toString() == "object" ? Kind::Object : Kind::Asset;
  item.typeName = o.value("typeName").toString();
  item.path = o.value("path").toString();
  item.fragment = o.value("fragment").toString();
  item.objectId = o.value("objectId").toString();
  item.sceneId = o.value("sceneId").toString();
  item.label = o.value("label").toString();
  return item;
}
