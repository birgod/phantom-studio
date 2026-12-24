#include "workbench/PhDockArrangement.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <functional>
#include <utility>

namespace {

// Start page included: it stands where the documents go.
bool isAmongDocuments(const QString &panel) {
  return panel == kStartPanel || PhDockArrangement::isDocument(panel);
}

QStringList strings(const QJsonValue &value) {
  QStringList list;
  for (const QJsonValue &each : value.toArray())
    list << each.toString();
  return list;
}

struct Group {
  QStringList panels;
  QString active;
};
using GroupEdit = std::function<void(Group &)>;

// Every tab group under `node`, in order, as `edit` leaves it. A group left
// without panels goes, and a split without children. Null when nothing is left.
QJsonValue editGroups(const QJsonValue &value, const GroupEdit &edit) {
  if (!value.isObject())
    return value;
  QJsonObject node = value.toObject();
  if (node.contains("panels")) {
    Group group{strings(node.value("panels")), node.value("active").toString()};
    edit(group);
    if (group.panels.isEmpty())
      return {};
    node.insert("panels", QJsonArray::fromStringList(group.panels));
    node.insert("active", group.active);
  } else if (node.contains("children")) {
    QJsonArray children;
    for (const QJsonValue &child : node.value("children").toArray())
      if (const QJsonValue kept = editGroups(child, edit); !kept.isNull())
        children.append(kept);
    if (children.isEmpty())
      return {};
    node.insert("children", children);
  }
  return node;
}

// The groups of every window. One that is maximized stays so, by the panel in
// front of it now. `edit` is told whether the group is in a workspace, rather
// than in a floating window.
QJsonArray
editWindows(const QJsonArray &windows,
            const std::function<void(Group &, bool inWorkspace)> &edit) {
  QJsonArray result;
  for (const QJsonValue &value : windows) {
    QJsonObject window = value.toObject();
    const bool inWorkspace = window.value("kind").toString() != "floating";
    const QString maximized = window.value("maximizedPanel").toString();
    QString maximizedNow = maximized;
    const QJsonValue layout =
        editGroups(window.value("layout"), [&](Group &group) {
          const bool fills = group.panels.contains(maximized);
          edit(group, inWorkspace);
          if (fills)
            maximizedNow = group.panels.isEmpty() ? QString() : group.active;
        });
    if (layout.isNull() && !inWorkspace)
      continue;
    window.insert("layout", layout);
    window.insert("maximizedPanel", maximizedNow);
    result.append(window);
  }
  return result;
}

QByteArray compact(const QJsonObject &root) {
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

} // namespace

bool PhDockArrangement::isDocument(const QString &panel) {
  return panel.startsWith(kScenePanelPrefix) ||
         panel.startsWith(kTextPanelPrefix);
}

QByteArray PhDockArrangement::withDocuments(const QByteArray &arrangement,
                                            const QStringList &open,
                                            const QString &front) {
  QJsonObject root = QJsonDocument::fromJson(arrangement).object();
  if (!root.value("windows").isArray())
    return arrangement;
  const QStringList wanted = open.isEmpty() ? QStringList{kStartPanel} : open;

  // What it places, and the group most of the wanted ones are in -- or, with
  // none of them there, most of the documents it was left with.
  QStringList lacking = wanted;
  int index = 0;
  int home = -1;
  std::pair<qsizetype, qsizetype> most{0, 0};
  const QJsonArray windows = root.value("windows").toArray();
  editWindows(windows, [&](Group &group, bool inWorkspace) {
    const auto there =
        std::ranges::count_if(group.panels, [&](const QString &panel) {
          return wanted.contains(panel);
        });
    const auto documents =
        std::ranges::count_if(group.panels, isAmongDocuments);
    if (const std::pair score{there, documents}; inWorkspace && score > most) {
      most = score;
      home = index;
    }
    for (const QString &panel : std::as_const(group.panels))
      lacking.removeAll(panel);
    ++index;
  });
  for (const QJsonValue &window : windows)
    for (const QJsonValue &edge :
         window.toObject().value("autoHide").toObject())
      for (const QString &panel : strings(edge))
        lacking.removeAll(panel);

  index = 0;
  root.insert("windows", editWindows(windows, [&](Group &group, bool) {
                if (index++ == home)
                  group.panels += lacking;
                // A tool panel in front of the documents stays there.
                if (!isAmongDocuments(group.active))
                  return;
                if (group.panels.contains(front))
                  group.active = front;
                else if (!wanted.contains(group.active))
                  for (const QString &panel : std::as_const(group.panels))
                    if (wanted.contains(panel)) {
                      group.active = panel;
                      break;
                    }
              }));

  // Remembered as closed, a document that is open would have no tab.
  QJsonObject memory = root.value("panelMemory").toObject();
  for (const QString &panel : std::as_const(lacking))
    memory.remove(panel);
  root.insert("panelMemory", memory);
  return compact(root);
}

QByteArray PhDockArrangement::withoutDocuments(const QByteArray &arrangement) {
  QJsonObject root =
      QJsonDocument::fromJson(withDocuments(arrangement, {})).object();
  if (!root.value("windows").isArray())
    return arrangement;

  QJsonArray windows =
      editWindows(root.value("windows").toArray(), [](Group &group, bool) {
        group.panels.removeIf(isDocument);
        if (isDocument(group.active) && !group.panels.isEmpty())
          group.active = group.panels.contains(kStartPanel)
                             ? kStartPanel
                             : group.panels.front();
      });
  for (QJsonValueRef value : windows) {
    QJsonObject window = value.toObject();
    if (!window.contains("autoHide"))
      continue;
    QJsonObject edges = window.value("autoHide").toObject();
    for (const QString &edge : edges.keys()) {
      QStringList panels = strings(edges.value(edge));
      panels.removeIf(isDocument);
      edges.insert(edge, QJsonArray::fromStringList(panels));
    }
    window.insert("autoHide", edges);
    value = window;
  }
  root.insert("windows", windows);

  // The closed panels go back beside the Start page, for a document.
  QJsonObject memory;
  const QJsonObject remembered = root.value("panelMemory").toObject();
  for (auto it = remembered.begin(); it != remembered.end(); ++it) {
    if (isDocument(it.key()))
      continue;
    QJsonObject place = it.value().toObject();
    for (const QString &key :
         {QStringLiteral("tabSiblings"), QStringLiteral("neighbors")}) {
      QStringList panels = strings(place.value(key));
      for (QString &panel : panels)
        if (isDocument(panel))
          panel = kStartPanel;
      panels.removeDuplicates();
      place.insert(key, QJsonArray::fromStringList(panels));
    }
    memory.insert(it.key(), place);
  }
  root.insert("panelMemory", memory);
  return compact(root);
}
