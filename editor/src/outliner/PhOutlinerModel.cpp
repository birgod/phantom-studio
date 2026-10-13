#include "PhOutlinerModel.hpp"

#include "PhDragItem.hpp"
#include <PhAddComponentCommand.hpp>
#include <PhAddGraphNodeCommand.hpp>
#include <PhArchive.hpp>
#include <PhAssetServer.hpp>
#include <PhCanvasComponent2d.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponent3d.hpp>
#include <PhDeleteNodeCommand.hpp>
#include <PhDisplay.hpp>
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhGraphArchive.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphScene.hpp>
#include <PhGroupNode.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhInstantiateNodePresetCommand.hpp>
#include <PhMoveNodeCommand.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhObjectPreset.hpp>
#include <PhOutputServer.hpp>
#include <PhPhysicsWorldComponent3d.hpp>
#include <PhRef.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <PhResourceServer.hpp>
#include <PhRigidBodyComponent3d.hpp>
#include <PhScene.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScriptClass.hpp>
#include <PhScriptResource.hpp>
#include <PhScriptingServer.hpp>
#include <PhSetPropertyCommand.hpp>
#include <PhSettingsServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhWindowOutputResource.hpp>
#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace {
void applyObjectPropertyFallback(PhCommandServer *cs, PhObject *target,
                                 std::string name, PhVariant value) {
  if (!target)
    return;
  if (cs) {
    cs->execute(std::make_unique<PhSetPropertyCommand>(target, std::move(name),
                                                       std::move(value)));
    return;
  }
  if (auto *t = target->getTypeInfo()) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, value);
  }
}

QString sceneTypeName(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return "3D";
  case PhScene::SceneType::Scene2D:
    return "2D";
  case PhScene::SceneType::SceneGraph:
    return "Graph";
  case PhScene::SceneType::Custom:
    return "Custom";
  }
  return "Custom";
}

QString sceneStateName(PhScene::SceneState state, bool loaded) {
  switch (state) {
  case PhScene::SceneState::Stopped:
    return loaded ? "Loaded" : "Stopped";
  case PhScene::SceneState::Running:
    return "Running";
  case PhScene::SceneState::Paused:
    return "Paused";
  }
  return "Stopped";
}

QString objectTypeName(PhObject *object) {
  if (!object)
    return {};
  if (auto *type = object->getTypeInfo())
    return QString::fromStdString(type->getName());
  return "Object";
}

PhObject *findSceneObjectById(PhScene &scene, const std::string &id) {
  return scene.findObjectById(id);
}

template <class NodeT>
NodeT *findSceneNodeById(PhScene &scene, const std::string &id) {
  return dynamic_cast<NodeT *>(findSceneObjectById(scene, id));
}

// Clipboard envelope: the node archive plus the scene kind it came from, so a
// paste can reject a 2D subtree dropped on a 3D scene. Text (TOML) keeps a copy
// readable and pasteable outside the editor.
constexpr auto CLIPBOARD_KIND_KEY = "phantomSceneKind";
constexpr auto CLIPBOARD_NODES_KEY = "nodes";

QString encodeClipboard(const QString &kind, PhArchive nodes) {
  PhArchive doc = PhArchive::object();
  doc[CLIPBOARD_KIND_KEY] = PhArchive(kind.toStdString());
  doc[CLIPBOARD_NODES_KEY] = std::move(nodes);
  return QString::fromStdString(doc.dump(PhArchive::Format::TOML));
}

bool decodeClipboard(const QString &text, QString &kind,
                     std::vector<PhArchive> &nodes) {
  if (text.isEmpty())
    return false;
  bool ok = false;
  PhArchive doc =
      PhArchive::parse(text.toStdString(), PhArchive::Format::TOML, &ok);
  if (!ok)
    return false;
  const PhArchive *kindNode = doc.find(CLIPBOARD_KIND_KEY);
  const PhArchive *nodesNode = doc.find(CLIPBOARD_NODES_KEY);
  if (!kindNode || !kindNode->isString() || !nodesNode ||
      !nodesNode->isArray() || nodesNode->size() == 0)
    return false;
  kind = QString::fromStdString(kindNode->asString());
  nodes = nodesNode->elements();
  return true;
}

// "Foo" -> "Foo (1)" when the parent already holds a "Foo". Copies keep their
// own name only if it is still free among their new siblings.
template <typename NodeT>
std::string uniqueChildName(NodeT *parent, const std::string &name) {
  auto taken = [&](const std::string &candidate) {
    for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
      if (parent->getChild(i)->getName() == candidate)
        return true;
    return false;
  };
  if (!taken(name))
    return name;
  for (int n = 1;; ++n) {
    const std::string candidate = name + " (" + std::to_string(n) + ")";
    if (!taken(candidate))
      return candidate;
  }
}

template <typename NodeT> size_t childIndexOf(NodeT *parent, NodeT *child) {
  for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
    if (parent->getChild(i) == child)
      return i;
  return parent ? parent->getChildCount() : 0;
}

std::optional<PhSelectionModel::Kind>
selectionKindFor(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Node3d:
    return PhSelectionModel::Kind::Node3d;
  case PhOutlinerModel::ItemKind::Node2d:
    return PhSelectionModel::Kind::Node2d;
  case PhOutlinerModel::ItemKind::GraphNode:
    return PhSelectionModel::Kind::GraphNode;
  case PhOutlinerModel::ItemKind::Scene:
    break;
  }
  return std::nullopt;
}

bool runtimeVisibleNode(const PhNode3d *node) {
  return node && !node->hasFlag(PhNodeFlag::HiddenInHierarchy);
}

bool runtimeVisibleNode(const PhNode2d *node) {
  return node && !node->hasFlag(PhNode2dFlag::HiddenInHierarchy);
}

template <typename NodeT>
bool runtimeIsDescendantOf(NodeT *node, NodeT *ancestor) {
  for (auto *current = node; current; current = current->getParent())
    if (current == ancestor)
      return true;
  return false;
}

template <typename NodeT>
size_t runtimeRawInsertIndexForVisibleRow(NodeT *parent, int row) {
  int visibleRow = 0;
  for (size_t i = 0; parent && i < parent->getChildCount(); ++i) {
    if (!runtimeVisibleNode(parent->getChild(i)))
      continue;
    if (visibleRow == row)
      return i;
    ++visibleRow;
  }
  return parent ? parent->getChildCount() : 0;
}

QString objectKindName(std::string_view kind) {
  return QString::fromUtf8(kind.data(), static_cast<qsizetype>(kind.size()));
}

std::string_view objectKindForItemKind(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Node3d:
    return PhSceneObjectKind::Node3d;
  case PhOutlinerModel::ItemKind::Node2d:
    return PhSceneObjectKind::Node2d;
  case PhOutlinerModel::ItemKind::GraphNode:
    return PhSceneObjectKind::GraphNode;
  case PhOutlinerModel::ItemKind::Scene:
    break;
  }
  return {};
}

QString itemKindName(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Scene:
    return "scene";
  case PhOutlinerModel::ItemKind::Node3d:
    return objectKindName(PhSceneObjectKind::Node3d);
  case PhOutlinerModel::ItemKind::Node2d:
    return objectKindName(PhSceneObjectKind::Node2d);
  case PhOutlinerModel::ItemKind::GraphNode:
    return objectKindName(PhSceneObjectKind::GraphNode);
  }
  return "item";
}
} // namespace

PhOutlinerModel::PhOutlinerModel(QObject *parent) : QAbstractItemModel(parent) {
  _ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
}

void PhOutlinerModel::setSceneServer(PhSceneServer *ss) {
  if (_ss == ss)
    return;
  beginResetModel();
  _ss = ss;
  _activeSceneId = sceneIdForName(_activeSceneName);
  build();
  endResetModel();
  _lastSignature = buildSignature();
}

void PhOutlinerModel::setSceneOrderProvider(
    std::function<std::vector<std::string>()> provider) {
  _sceneOrderProvider = std::move(provider);
}

void PhOutlinerModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhOutlinerModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }

void PhOutlinerModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (_cs) {
    QPointer<PhOutlinerModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      if (guard)
        QMetaObject::invokeMethod(guard, &PhOutlinerModel::refresh,
                                  Qt::QueuedConnection);
    });
  }
}

QString PhOutlinerModel::searchText() const { return _searchText; }

void PhOutlinerModel::setSearchText(const QString &text) {
  if (_searchText == text)
    return;
  beginResetModel();
  _searchText = text;
  build();
  endResetModel();
  _lastSignature = buildSignature();
  emit searchTextChanged();
}

int PhOutlinerModel::sceneFilter() const {
  return static_cast<int>(_sceneFilter);
}

void PhOutlinerModel::setSceneFilter(int filter) {
  auto next = static_cast<SceneFilter>(filter);
  if (_sceneFilter == next)
    return;
  beginResetModel();
  _sceneFilter = next;
  build();
  endResetModel();
  _lastSignature = buildSignature();
  emit sceneFilterChanged();
}

QString PhOutlinerModel::activeSceneName() const { return _activeSceneName; }

void PhOutlinerModel::setActiveSceneName(const QString &name) {
  const std::string nextSceneId = sceneIdForName(name);
  if (_activeSceneName == name && _activeSceneId == nextSceneId)
    return;
  _activeSceneName = name;
  _activeSceneId = nextSceneId;
  if (_sceneFilter == SceneFilter::ActiveScene) {
    beginResetModel();
    build();
    endResetModel();
    _lastSignature = buildSignature();
  } else {
    refreshData();
  }
  emit activeSceneNameChanged();
}

QModelIndex PhOutlinerModel::index(int row, int column,
                                   const QModelIndex &parent) const {
  if (column != 0 || row < 0)
    return {};
  Item *parentItem = itemFromIndex(parent);
  const auto &children = parentItem ? parentItem->children : _roots;
  if (row >= static_cast<int>(children.size()))
    return {};
  return createIndex(row, column, children[static_cast<size_t>(row)]);
}

QModelIndex PhOutlinerModel::parent(const QModelIndex &child) const {
  auto *item = itemFromIndex(child);
  if (!item || !item->parent)
    return {};
  return indexFromItem(item->parent);
}

int PhOutlinerModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid() && parent.column() != 0)
    return 0;
  Item *item = itemFromIndex(parent);
  return static_cast<int>((item ? item->children : _roots).size());
}

int PhOutlinerModel::columnCount(const QModelIndex &) const { return 1; }

QVariant PhOutlinerModel::data(const QModelIndex &index, int role) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return {};

  switch (role) {
  case Qt::DisplayRole:
  case NameRole:
    return item->displayName;
  case ActiveRole:
    return item->active;
  case TagRole:
    return item->tag;
  case ItemKindRole:
    return itemKindName(item->kind);
  case ObjectTypeRole:
    return item->objectType;
  case SceneTypeRole:
    return item->sceneType;
  case SceneStateRole:
    return item->sceneState;
  case ActiveSceneRole:
    return !_activeSceneId.empty() ? item->sceneId == _activeSceneId
                                   : item->sceneName == _activeSceneName;
  case MovableRole:
    return (item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d) &&
           !item->lockedInHierarchy;
  case EditableRole:
    return item->kind != ItemKind::Scene && !item->lockedInHierarchy;
  case LockedRole:
    return item->locked;
  case LockedInHierarchyRole:
    return item->lockedInHierarchy;
  case StableKeyRole:
    return item->key;
  case SelectedRole:
    return isItemSelected(item);
  default:
    return {};
  }
}

bool PhOutlinerModel::setData(const QModelIndex &index, const QVariant &value,
                              int role) {
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return false;

  auto postObjectPropertyEdit = [this, item](std::string propertyName,
                                             PhVariant propertyValue) {
    const std::string sceneId = sceneIdForItem(item);
    const std::string objectId = item->objectId.toStdString();
    if (auto runtime = runtimeForSceneId(sceneId)) {
      const bool threaded = runtime->isThreaded();
      runtime->postPropertyEdit(
          0,
          [objectId, propertyName = std::move(propertyName),
           propertyValue = std::move(propertyValue)](PhScene &taskScene) mutable
              -> std::optional<PhScenePropertyEdit> {
            auto *target = findSceneObjectById(taskScene, objectId);
            if (!target)
              return std::nullopt;
            return PhScenePropertyEdit{PhRef<PhObject>(target),
                                       std::move(propertyName),
                                       std::move(propertyValue)};
          },
          _cs);
      if (threaded) {
        // Notify only after the edit is represented by the published object
        // directory, so dependent views read fresh state.
        QPointer<PhOutlinerModel> guard(this);
        runtime->postTask([](PhScene &) {},
                          [guard] {
                            if (guard)
                              QMetaObject::invokeMethod(
                                  guard, &PhOutlinerModel::notifyObjectEdited,
                                  Qt::QueuedConnection);
                          });
      } else {
        runtime->flush();
        notifyObjectEdited();
      }
      return;
    }

    runSceneTask(sceneId, [cs = _cs, objectId,
                           propertyName = std::move(propertyName),
                           propertyValue = std::move(propertyValue)](
                              PhScene &taskScene) mutable {
      applyObjectPropertyFallback(cs, findSceneObjectById(taskScene, objectId),
                                  std::move(propertyName),
                                  std::move(propertyValue));
    });
    notifyObjectEdited();
  };

  // Lock toggle is always allowed (otherwise a locked object could never be
  // unlocked); every other edit is rejected while locked.
  if (role == LockedRole) {
    const bool locked = value.toBool();
    item->locked = locked;
    emit dataChanged(index, index, {role, LockedInHierarchyRole});
    postObjectPropertyEdit("locked", PhVariant(locked));
    return true;
  }
  if (item->lockedInHierarchy)
    return false;

  if (role == Qt::EditRole || role == NameRole) {
    const std::string name = value.toString().toStdString();
    item->displayName = value.toString();
    emit dataChanged(index, index, {role, Qt::DisplayRole, NameRole});
    postObjectPropertyEdit("name", PhVariant(name));
    return true;
  }
  if (role == ActiveRole &&
      (item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d)) {
    const bool active = value.toBool();
    item->active = active;
    emit dataChanged(index, index, {role});
    postObjectPropertyEdit("active", PhVariant(active));
    return true;
  }
  return false;
}

Qt::ItemFlags PhOutlinerModel::flags(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return Qt::NoItemFlags;
  auto flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
  if (item->kind != ItemKind::Scene && !item->lockedInHierarchy)
    flags |= Qt::ItemIsEditable;
  return flags;
}

QHash<int, QByteArray> PhOutlinerModel::roleNames() const {
  return {{Qt::DisplayRole, "display"},
          {NameRole, "nodeName"},
          {ActiveRole, "active"},
          {TagRole, "tag"},
          {ItemKindRole, "itemKind"},
          {ObjectTypeRole, "objectType"},
          {SceneTypeRole, "sceneType"},
          {SceneStateRole, "sceneState"},
          {ActiveSceneRole, "activeScene"},
          {MovableRole, "movable"},
          {EditableRole, "editable"},
          {LockedRole, "locked"},
          {LockedInHierarchyRole, "lockedInHierarchy"},
          {StableKeyRole, "stableKey"},
          {SelectedRole, "selected"}};
}

QModelIndex PhOutlinerModel::addNode(const QModelIndex &parentIndex,
                                     const QString &name) {
  const std::string sceneId = targetSceneId(parentIndex);
  if (!_ss)
    return {};
  auto sceneType = _ss->getSceneTypeForId(sceneId);
  if (!sceneType)
    return {};
  auto *parentItem = itemFromIndex(parentIndex);
  if (*sceneType == PhScene::SceneType::Scene3D) {
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node3d
            ? parentItem->objectId.toStdString()
            : std::string{};
    return addNode3d(sceneId, parentId, name);
  }
  if (*sceneType == PhScene::SceneType::Scene2D) {
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node2d
            ? parentItem->objectId.toStdString()
            : std::string{};
    return addNode2d(sceneId, parentId, name);
  }
  if (*sceneType == PhScene::SceneType::SceneGraph)
    return addGraphNode(parentIndex, "GraphNode");
  return {};
}

// Everything creatable in the target scene, in one list: tagged components for
// 3D/2D and node types for a graph. The menu no longer cares which is which.
QVariantList
PhOutlinerModel::presetCatalog(const QModelIndex &parentIndex) const {
  QVariantList list;
  auto sceneType =
      _ss ? _ss->getSceneTypeForId(targetSceneId(parentIndex)) : std::nullopt;
  if (!sceneType)
    return list;

  PhSceneKind kind;
  switch (*sceneType) {
  case PhScene::SceneType::Scene2D:
    kind = PhSceneKind::Scene2d;
    break;
  case PhScene::SceneType::Scene3D:
    kind = PhSceneKind::Scene3d;
    break;
  case PhScene::SceneType::SceneGraph:
    kind = PhSceneKind::Graph;
    break;
  default:
    return list;
  }

  for (const auto &preset : PhObjectPresetRegistry::presets(kind)) {
    QVariantMap m;
    m["id"] = QString::fromStdString(preset.id);
    m["name"] = QString::fromStdString(preset.displayName);
    m["category"] = QString::fromStdString(preset.category);
    list.append(m);
  }
  return list;
}

// One entry point for every catalog entry; the scene kind decides whether the
// id names a component to wrap in a node or a graph node type.
QModelIndex PhOutlinerModel::instantiatePreset(const QString &componentTypeName,
                                               const QModelIndex &parentIndex) {
  const std::string sceneId = targetSceneId(parentIndex);
  if (!_ss)
    return {};
  auto sceneType = _ss->getSceneTypeForId(sceneId);
  if (!sceneType)
    return {};
  if (*sceneType == PhScene::SceneType::SceneGraph)
    return addGraphNode(parentIndex, componentTypeName);
  auto *typeInfo =
      PhTypeRegistry::getTypeByName(componentTypeName.toStdString());
  if (!typeInfo)
    return {};
  const std::string nodeName =
      typeInfo->hasMetadata("nodePreset")
          ? typeInfo->getMetadata("nodePreset").toString()
          : std::string("Node");

  // Companion components a preset also adds (e.g. a source preset adds the
  // renderer that draws it). Space-separated reflected type names.
  std::vector<std::string> companions;
  if (typeInfo->hasMetadata("presetCompanions")) {
    const std::string list =
        typeInfo->getMetadata("presetCompanions").toString();
    std::string t;
    for (char c : list) {
      if (c == ' ' || c == '\t' || c == '\n') {
        if (!t.empty()) {
          companions.push_back(t);
          t.clear();
        }
      } else {
        t.push_back(c);
      }
    }
    if (!t.empty())
      companions.push_back(t);
  }

  if (*sceneType == PhScene::SceneType::Scene2D) {
    auto *parentItem = itemFromIndex(parentIndex);
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node2d
            ? parentItem->objectId.toStdString()
            : std::string{};
    auto component = phCreateComponentInstance<PhComponent2d>(
        componentTypeName.toStdString());
    if (!component)
      return {};
    auto node = std::make_unique<PhNode2d>(nodeName);
    node->addComponent(component);
    for (const auto &companionType : companions)
      if (auto companion =
              phCreateComponentInstance<PhComponent2d>(companionType))
        node->addComponent(companion);
    const QString insertedId = QString::fromStdString(node->getId());
    auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(std::move(node));
    const bool synchronized = runSceneTask(
        sceneId, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
          auto *parent = parentId.empty()
                             ? static_cast<PhScene2d &>(taskScene).getRootNode()
                             : findSceneNodeById<PhNode2d>(taskScene, parentId);
          if (!parent || !*nodeBox)
            return;
          auto *inserted = nodeBox->get();
          if (cs) {
            cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
                parent, std::move(*nodeBox), "Add " + nodeName, 0));
          } else {
            parent->insertChild(nodeBox->release(), 0);
          }
          if (taskScene.getSceneState() == PhScene::SceneState::Running)
            inserted->start();
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }

  if (*sceneType == PhScene::SceneType::Scene3D) {
    auto *parentItem = itemFromIndex(parentIndex);
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node3d
            ? parentItem->objectId.toStdString()
            : std::string{};
    auto component = phCreateComponentInstance<PhComponent3d>(
        componentTypeName.toStdString());
    if (!component)
      return {};
    auto node = std::make_unique<PhNode3d>(nodeName);
    node->addComponent(component);
    const QString insertedId = QString::fromStdString(node->getId());
    auto nodeBox = std::make_shared<std::unique_ptr<PhNode3d>>(std::move(node));
    const bool synchronized = runSceneTask(
        sceneId, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
          auto *parent = parentId.empty()
                             ? static_cast<PhScene3d &>(taskScene).getRootNode()
                             : findSceneNodeById<PhNode3d>(taskScene, parentId);
          if (!parent || !*nodeBox)
            return;
          if (cs) {
            cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
                parent, std::move(*nodeBox), "Add " + nodeName, 0));
          } else {
            parent->insertChild(nodeBox->release(), 0);
          }
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }
  return {};
}

QModelIndex PhOutlinerModel::addGraphNode(const QModelIndex &parentIndex,
                                          const QString &typeName) {
  const std::string sceneId = targetSceneId(parentIndex);
  auto sceneType = _ss ? _ss->getSceneTypeForId(sceneId) : std::nullopt;
  if (!sceneType || *sceneType != PhScene::SceneType::SceneGraph)
    return {};
  std::shared_ptr<PhGraphNode> node;
  if (auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString())) {
    PhVariant v = ti->create(std::vector<PhVariant>{});
    if (auto sp = v.getObjectRef())
      node = std::static_pointer_cast<PhGraphNode>(sp);
  }
  if (!node)
    node = std::make_shared<PhGraphNode>(typeName.toStdString());
  if (node->getAllPorts().empty()) {
    node->addInput("in");
    node->addOutput("out");
  }
  const QString insertedId = QString::fromStdString(node->getId());
  const bool synchronized = runSceneTask(
      sceneId, [cs = _cs, node = std::move(node)](PhScene &taskScene) mutable {
        auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
        if (!graph || !node)
          return;
        if (cs)
          cs->execute(
              std::make_unique<PhAddGraphNodeCommand>(graph, std::move(node)));
        else
          graph->addNode(std::move(node));
      });
  if (!synchronized)
    return {};
  refresh();
  return indexFromObjectId(insertedId);
}

// Attach a script class to an existing node. Which class is the engine's
// decision (PhDropServer); an ambiguous script comes back empty and is asked
// about here rather than guessed at.
bool PhOutlinerModel::addScriptComponent(const std::string &sceneId,
                                         const std::string &nodeId,
                                         PhScene::SceneType sceneType,
                                         const PhDropPayload &payload,
                                         const PhDragItem &item) {
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!drops || !scripting)
    return false;

  const bool is2d = sceneType == PhScene::SceneType::Scene2D;
  const PhDropTarget target =
      is2d ? PhDropTarget::Component2d : PhDropTarget::Component3d;

  PhDropSlot slot;
  // A dragged class row already names one ("class:Spinner").
  const std::string fragment = item.fragment.toStdString();
  if (fragment.starts_with("class:"))
    slot.scriptClassName = fragment.substr(6);

  PhDropOutcome outcome = drops->resolve(target, payload, slot);
  if (!outcome.component3d && !outcome.component2d) {
    // Ambiguous: the script defines several classes and none was named. Ask,
    // then resolve again with the answer.
    auto script = std::dynamic_pointer_cast<PhScriptResource>(
        drops->resolveResource(payload));
    const auto classes = scripting->classesOfScript(script);
    if (classes.size() < 2)
      return false;

    auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
    QMenu menu(parentWidget);
    for (const PhScriptClass &cls : classes)
      menu.addAction(QString::fromStdString(cls.name));
    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen)
      return false;

    slot.scriptClassName = chosen->text().toStdString();
    outcome = drops->resolve(target, payload, slot);
    if (!outcome.component3d && !outcome.component2d)
      return false;
  }

  const bool synchronized = runSceneTaskSync(
      sceneId, [this, nodeId, is2d, &outcome](PhScene &taskScene) {
        if (is2d) {
          auto *node = findSceneNodeById<PhNode2d>(taskScene, nodeId);
          if (!node || !outcome.component2d)
            return;
          if (_cs)
            _cs->execute(std::make_unique<PhAddComponentCommand<PhNode2d>>(
                node, outcome.component2d));
          else
            node->addComponent(outcome.component2d);
        } else {
          auto *node = findSceneNodeById<PhNode3d>(taskScene, nodeId);
          if (!node || !outcome.component3d)
            return;
          if (_cs)
            _cs->execute(std::make_unique<PhAddComponentCommand<PhNode3d>>(
                node, outcome.component3d));
          else
            node->addComponent(outcome.component3d);
        }
      });

  if (!synchronized)
    return false;
  refresh();
  return true;
}

// Drop an asset (or object) onto the active scene's root. PhDropServer decides
// what the payload becomes (container/mesh/prefab → 3D node, texture → 2D
// sprite, …); this just picks the target by scene kind and commits the node.
QModelIndex PhOutlinerModel::dropItem(const QString &descriptor,
                                      const QModelIndex &parentIndex) {
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid())
    return {};

  // A drop always names its target row: a scene row parents at that scene's
  // root, a node row parents under that node. There is no "somewhere in the
  // outliner" target -- the scene row is how you ask for the root.
  auto *targetItem = itemFromIndex(parentIndex);
  if (!targetItem)
    return {};
  const std::string sceneId = sceneIdForItem(targetItem);
  const std::string parentId = targetItem->kind == ItemKind::Node3d ||
                                       targetItem->kind == ItemKind::Node2d
                                   ? targetItem->objectId.toStdString()
                                   : std::string{};

  auto sceneType = _ss ? _ss->getSceneTypeForId(sceneId) : std::nullopt;
  if (!sceneType)
    return {};
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return {};
  const PhDropPayload payload = item.toPayload();

  if (*sceneType == PhScene::SceneType::SceneGraph) {
    // Nothing generic becomes a graph node yet; a plugin registers a factory
    // through PhDropServer::registerGraph. Rejected explicitly instead of
    // silently falling through to the 3D path.
    return {};
  }

  // Dropped ON a node (rather than on the scene row) and the payload is a
  // script: the class becomes a component of that node instead of a new node.
  if (!parentId.empty() &&
      drops->canAccept(*sceneType == PhScene::SceneType::Scene2D
                           ? PhDropTarget::Component2d
                           : PhDropTarget::Component3d,
                       payload)) {
    if (addScriptComponent(sceneId, parentId, *sceneType, payload, item))
      return indexFromObjectId(QString::fromStdString(parentId));
    return {};
  }

  if (*sceneType == PhScene::SceneType::Scene2D) {
    auto outcome = drops->resolve(PhDropTarget::Scene2d, payload);
    PhNode2d *node = outcome.node2d.release();
    if (!node)
      return {};
    const QString insertedId = QString::fromStdString(node->getId());
    const std::string name = node->getName();
    auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(
        std::unique_ptr<PhNode2d>(node));
    const bool synchronized = runSceneTaskSync(
        sceneId, [cs = _cs, nodeBox, name, parentId](PhScene &taskScene) {
          if (taskScene.getSceneType() != PhScene::SceneType::Scene2D)
            return;
          auto &scene2d = static_cast<PhScene2d &>(taskScene);
          auto *root = scene2d.getRootNode();
          if (!root || !*nodeBox)
            return;
          auto *inserted = nodeBox->get();
          PhNode2d *parent = nullptr;
          if (!parentId.empty())
            parent = findSceneNodeById<PhNode2d>(taskScene, parentId);
          if (!parent) {
            // No explicit target: canvases live at the scene root, other
            // content goes into the first canvas so it is rendered.
            parent = root;
            if (!inserted->getComponent<PhCanvasComponent2d>()) {
              const auto canvases = scene2d.getCanvases();
              if (!canvases.empty())
                parent = canvases.front();
            }
          }
          if (cs) {
            cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
                parent, std::move(*nodeBox), "Add " + name, 0));
          } else {
            parent->insertChild(nodeBox->release(), 0);
          }
          if (taskScene.getSceneState() == PhScene::SceneState::Running)
            inserted->start();
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }

  auto outcome = drops->resolve(PhDropTarget::Scene3d, payload);
  PhNode3d *node = outcome.node3d.release();
  if (!node)
    return {};
  const QString insertedId = QString::fromStdString(node->getId());
  const std::string name = node->getName();
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode3d>>(
      std::unique_ptr<PhNode3d>(node));
  // dropItem returns the inserted model index immediately. Wait for the
  // runtime task so its object directory is published before refresh() reads
  // it; an async refresh can otherwise race the runtime snapshot publication.
  const bool synchronized = runSceneTaskSync(sceneId, [cs = _cs, nodeBox, name,
                                                       parentId](
                                                          PhScene &taskScene) {
    if (taskScene.getSceneType() != PhScene::SceneType::Scene3D)
      return;
    auto &scene3d = static_cast<PhScene3d &>(taskScene);
    auto *root = scene3d.getRootNode();
    if (!root || !*nodeBox)
      return;
    PhNode3d *parent = parentId.empty()
                           ? nullptr
                           : findSceneNodeById<PhNode3d>(taskScene, parentId);
    if (!parent)
      parent = root;
    // A dropped subtree that carries physics but no world of its own (a
    // prefab of loose bodies, say) needs one to simulate; an imported model
    // brings its own. Checked before the node is moved into the scene.
    const bool hasPhysics =
        (*nodeBox)->getComponentInChildren<PhRigidBodyComponent3d>() != nullptr;
    const bool bringsWorld =
        (*nodeBox)->getComponentInChildren<PhPhysicsWorldComponent3d>() !=
        nullptr;
    if (cs) {
      cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
          parent, std::move(*nodeBox), "Add " + name, 0));
    } else {
      parent->insertChild(nodeBox->release(), 0);
    }
    if (hasPhysics && !bringsWorld && scene3d.getPhysicsWorlds().empty())
      if (auto *worldNode = scene3d.createNode("Physics World"))
        worldNode->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
  });
  if (!synchronized)
    return {};
  refresh();
  return indexFromObjectId(insertedId);
}

// Whether an asset drag would produce anything under this target. Drives the
// per-row highlight so an incompatible drop reads as rejected before release.
bool PhOutlinerModel::canDropItem(const QString &descriptor,
                                  const QModelIndex &parentIndex) const {
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid() || !itemFromIndex(parentIndex) ||
      !canCreateChild(parentIndex))
    return false;
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  auto sceneType =
      _ss ? _ss->getSceneTypeForId(targetSceneId(parentIndex)) : std::nullopt;
  if (!drops || !sceneType)
    return false;

  switch (*sceneType) {
  case PhScene::SceneType::Scene2D:
    return drops->canAccept(PhDropTarget::Scene2d, item.toPayload());
  case PhScene::SceneType::Scene3D:
    return drops->canAccept(PhDropTarget::Scene3d, item.toPayload());
  case PhScene::SceneType::SceneGraph:
    return drops->canAccept(PhDropTarget::SceneGraph, item.toPayload());
  default:
    return false;
  }
}

QString PhOutlinerModel::saveNodeAsPrefab(const QModelIndex &index,
                                          const QString &destFolder) {
  if (destFolder.isEmpty())
    return {};
  auto *item = itemFromIndex(index);
  if (!item || item->objectId.isEmpty())
    return {};
  const std::string sceneId = sceneIdForItem(item);
  if (!hasSceneId(sceneId))
    return {};
  const QString name =
      item->displayName.isEmpty() ? "Prefab" : item->displayName;
  const QString path = destFolder + "/" + name + ".prefab";
  const std::string objectId = item->objectId.toStdString();
  const std::string outputPath = path.toStdString();
  auto finish = [this, path](bool saved) {
    emit prefabSaveFinished(path, saved);
  };

  if (auto runtime = runtimeForSceneId(sceneId);
      runtime && runtime->isThreaded()) {
    QPointer<PhOutlinerModel> guard(this);
    if (item->kind == ItemKind::Node2d) {
      runtime->postTask(
          [guard, objectId, outputPath, path](PhScene &taskScene) {
            bool saved = false;
            if (auto *node = findSceneNodeById<PhNode2d>(taskScene, objectId))
              saved = PhScene2dArchive::savePrefab(*node, outputPath);
            if (guard)
              QMetaObject::invokeMethod(
                  guard,
                  [guard, path, saved] {
                    if (guard)
                      emit guard->prefabSaveFinished(path, saved);
                  },
                  Qt::QueuedConnection);
          });
    } else if (item->kind == ItemKind::Node3d) {
      runtime->postTask(
          [guard, objectId, outputPath, path](PhScene &taskScene) {
            bool saved = false;
            if (auto *node = findSceneNodeById<PhNode3d>(taskScene, objectId))
              saved = PhScene3dArchive::savePrefab(*node, outputPath);
            if (guard)
              QMetaObject::invokeMethod(
                  guard,
                  [guard, path, saved] {
                    if (guard)
                      emit guard->prefabSaveFinished(path, saved);
                  },
                  Qt::QueuedConnection);
          });
    } else {
      finish(false);
    }
    return {};
  }

  bool saved = false;
  if (item->kind == ItemKind::Node2d) {
    const bool synchronized = runSceneTask(
        sceneId,
        [objectId, outputPath, &saved](PhScene &taskScene) {
          auto *node = findSceneNodeById<PhNode2d>(taskScene, objectId);
          saved = node && PhScene2dArchive::savePrefab(*node, outputPath);
        },
        false);
    finish(synchronized && saved);
    return synchronized && saved ? path : QString{};
  }
  if (item->kind == ItemKind::Node3d) {
    const bool synchronized = runSceneTask(
        sceneId,
        [objectId, outputPath, &saved](PhScene &taskScene) {
          auto *node = findSceneNodeById<PhNode3d>(taskScene, objectId);
          saved = node && PhScene3dArchive::savePrefab(*node, outputPath);
        },
        false);
    finish(synchronized && saved);
    return synchronized && saved ? path : QString{};
  }
  finish(false);
  return {};
}

void PhOutlinerModel::removeNode(const QModelIndex &index) {
  auto targets = operationTargets(index);
  // A locked object (or one under a locked ancestor) cannot be deleted.
  std::erase_if(targets, [](const Item *t) { return t->lockedInHierarchy; });
  if (targets.empty())
    return;

  const std::string sceneId = sceneIdForItem(targets.front());
  const ItemKind kind = targets.front()->kind;
  std::vector<std::string> objectIds;
  // A model reset after the runtime edit is intentional. TreeView keeps
  // QModelIndexes for every expanded descendant; granular removal can leave
  // those indexes pointing at Item objects from the deleted subtree.
  QSet<QString> removedKeys;
  auto collectKeys = [&removedKeys](const auto &self,
                                    const Item *node) -> void {
    removedKeys.insert(node->key);
    for (const Item *child : node->children)
      self(self, child);
  };
  for (const Item *target : targets) {
    objectIds.push_back(target->objectId.toStdString());
    collectKeys(collectKeys, target);
  }

  // The nodes are about to be deleted; drop them from the shared selection so
  // no reflector keeps a dangling pointer.
  if (_selection)
    _selection->clear();

  bool removed = false;
  auto removeOne = [cs = _cs, kind](PhScene &taskScene,
                                    const std::string &objectId) {
    auto removeNodeT = [&]<typename NodeT>() {
      auto *node = findSceneNodeById<NodeT>(taskScene, objectId);
      if (!node)
        return false;
      if (cs) {
        cs->execute(std::make_unique<PhDeleteNodeCommand<NodeT>>(node));
        return node->getParent() == nullptr;
      }
      auto *parent = node->getParent();
      if (!parent)
        return false;
      parent->removeChild(node);
      delete node;
      return true;
    };
    if (kind == ItemKind::Node2d)
      return removeNodeT.template operator()<PhNode2d>();
    if (kind == ItemKind::Node3d)
      return removeNodeT.template operator()<PhNode3d>();

    auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
    auto *node = graph ? graph->findNodeRecursive(objectId) : nullptr;
    if (!node)
      return false;
    const std::string groupId =
        node->getParent() ? node->getParent()->getId() : std::string{};
    if (cs)
      cs->execute(
          std::make_unique<PhRemoveGraphNodeCommand>(graph, node, groupId));
    else
      graph->removeNodeFromGroup(groupId, node);
    return graph->findNodeRecursive(objectId) == nullptr;
  };
  auto task = [cs = _cs, &objectIds, &removed, removeOne](PhScene &taskScene) {
    PhCommandGroupScope group(cs, objectIds.size(), "Delete Nodes");
    for (const auto &objectId : objectIds)
      removed |= removeOne(taskScene, objectId);
  };
  if (!runSceneTaskSync(sceneId, std::move(task)) || !removed)
    return;

  bool expansionChanged = false;
  for (const QString &key : removedKeys) {
    if (_expandedKeys.remove(key))
      expansionChanged = true;
  }
  resetTree();
  if (expansionChanged)
    emit expandedKeysChanged();
}

namespace {

QString clipboardKindFor(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Node3d:
    return "scene3d";
  case PhOutlinerModel::ItemKind::Node2d:
    return "scene2d";
  case PhOutlinerModel::ItemKind::GraphNode:
    return "graph";
  case PhOutlinerModel::ItemKind::Scene:
    break;
  }
  return {};
}

QString clipboardKindForScene(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return "scene3d";
  case PhScene::SceneType::Scene2D:
    return "scene2d";
  case PhScene::SceneType::SceneGraph:
    return "graph";
  case PhScene::SceneType::Custom:
    break;
  }
  return {};
}

} // namespace

QModelIndex PhOutlinerModel::duplicateNode(const QModelIndex &index) {
  if (!canDuplicate(index))
    return {};
  const auto targets = operationTargets(index);
  if (targets.empty())
    return {};
  const std::string sceneId = sceneIdForItem(targets.front());
  const ItemKind kind = targets.front()->kind;
  std::vector<std::string> objectIds;
  for (const Item *target : targets)
    objectIds.push_back(target->objectId.toStdString());

  std::vector<std::string> insertedIds;
  auto duplicateOne = [cs = _cs, kind, &insertedIds](
                          PhScene &taskScene, const std::string &objectId) {
    if (kind == ItemKind::GraphNode) {
      auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
      auto *src = graph ? graph->findNodeRecursive(objectId) : nullptr;
      if (!src)
        return;
      auto copy =
          PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(*src));
      if (!copy)
        return;
      auto *parent = src->getParent();
      const std::string groupId = parent ? parent->getId() : std::string{};
      insertedIds.push_back(copy->getId());
      if (cs)
        cs->execute(std::make_unique<PhAddGraphNodeCommand>(
            graph, std::move(copy), groupId));
      else
        graph->addNodeToGroup(groupId, std::move(copy));
      return;
    }

    // 2D/3D share the shape: archive the subtree, restore it under fresh ids,
    // and insert it right after the original so the copy lands next to it.
    auto duplicateInto = [&]<typename NodeT, typename ArchiveT>(NodeT *src) {
      auto *parent = src ? src->getParent() : nullptr;
      if (!parent)
        return;
      std::unique_ptr<NodeT> copy(
          ArchiveT::instantiateNode(ArchiveT::saveNode(*src)));
      if (!copy)
        return;
      copy->setName(uniqueChildName(parent, src->getName()));
      insertedIds.push_back(copy->getId());
      const size_t insertIndex = childIndexOf(parent, src) + 1;
      if (cs)
        cs->execute(std::make_unique<PhInsertNodeCommand<NodeT>>(
            parent, std::move(copy), "Duplicate Node", insertIndex));
      else
        parent->insertChild(copy.release(), insertIndex);
    };

    if (kind == ItemKind::Node3d)
      duplicateInto.template operator()<PhNode3d, PhScene3dArchive>(
          findSceneNodeById<PhNode3d>(taskScene, objectId));
    else if (kind == ItemKind::Node2d)
      duplicateInto.template operator()<PhNode2d, PhScene2dArchive>(
          findSceneNodeById<PhNode2d>(taskScene, objectId));
  };
  auto task = [cs = _cs, &objectIds, duplicateOne](PhScene &taskScene) {
    PhCommandGroupScope group(cs, objectIds.size(), "Duplicate Nodes");
    for (const auto &objectId : objectIds)
      duplicateOne(taskScene, objectId);
  };

  if (!runSceneTaskSync(sceneId, std::move(task)) || insertedIds.empty())
    return {};
  return selectCreated(kind, sceneId, insertedIds);
}

bool PhOutlinerModel::copyNode(const QModelIndex &index) {
  const auto targets = operationTargets(index);
  if (targets.empty())
    return false;
  const QString kind = clipboardKindFor(targets.front()->kind);
  if (kind.isEmpty())
    return false;
  const std::string sceneId = sceneIdForItem(targets.front());
  const ItemKind itemKind = targets.front()->kind;
  std::vector<std::string> objectIds;
  for (const Item *target : targets)
    objectIds.push_back(target->objectId.toStdString());

  PhArchive nodes = PhArchive::array();
  auto task = [&objectIds, itemKind, &nodes](PhScene &taskScene) {
    for (const auto &objectId : objectIds) {
      if (itemKind == ItemKind::Node3d) {
        if (auto *node = findSceneNodeById<PhNode3d>(taskScene, objectId))
          nodes.push(PhScene3dArchive::saveNode(*node));
      } else if (itemKind == ItemKind::Node2d) {
        if (auto *node = findSceneNodeById<PhNode2d>(taskScene, objectId))
          nodes.push(PhScene2dArchive::saveNode(*node));
      } else if (itemKind == ItemKind::GraphNode) {
        auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
        if (auto *node = graph ? graph->findNodeRecursive(objectId) : nullptr)
          nodes.push(PhGraphArchive::saveNode(*node));
      }
    }
  };

  if (!runSceneTaskSync(sceneId, std::move(task)) || nodes.size() == 0)
    return false;
  if (auto *clipboard = QGuiApplication::clipboard())
    clipboard->setText(encodeClipboard(kind, std::move(nodes)));
  return true;
}

bool PhOutlinerModel::cutNode(const QModelIndex &index) {
  if (!canDelete(index) || !copyNode(index))
    return false;
  removeNode(index);
  return true;
}

QModelIndex PhOutlinerModel::pasteNode(const QModelIndex &index) {
  auto *target = targetItemForNodeParent(index);
  if (!target)
    return {};
  const std::string sceneId = sceneIdForItem(target);
  auto sceneType = _ss ? _ss->getSceneTypeForId(sceneId) : std::nullopt;
  if (!sceneType)
    return {};

  auto *clipboard = QGuiApplication::clipboard();
  QString kind;
  std::vector<PhArchive> archives;
  if (!clipboard || !decodeClipboard(clipboard->text(), kind, archives))
    return {};
  // A subtree only means something in a scene of the kind it came from.
  if (kind != clipboardKindForScene(*sceneType))
    return {};

  // A scene row pastes at the root; a node row pastes as its child.
  const std::string parentId = target->kind == ItemKind::Scene
                                   ? std::string{}
                                   : target->objectId.toStdString();
  std::vector<std::string> insertedIds;
  auto pasteOne = [cs = _cs, &parentId, &kind,
                   &insertedIds](PhScene &taskScene, const PhArchive &archive) {
    if (kind == "graph") {
      auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
      if (!graph)
        return;
      auto node = PhGraphArchive::instantiateNode(archive);
      if (!node)
        return;
      insertedIds.push_back(node->getId());
      if (cs)
        cs->execute(std::make_unique<PhAddGraphNodeCommand>(
            graph, std::move(node), parentId));
      else
        graph->addNodeToGroup(parentId, std::move(node));
      return;
    }

    auto pasteInto = [&]<typename NodeT, typename ArchiveT>(NodeT *parent) {
      if (!parent)
        return;
      std::unique_ptr<NodeT> node(ArchiveT::instantiateNode(archive));
      if (!node)
        return;
      node->setName(uniqueChildName(parent, node->getName()));
      insertedIds.push_back(node->getId());
      if (cs)
        cs->execute(std::make_unique<PhInsertNodeCommand<NodeT>>(
            parent, std::move(node), "Paste Node"));
      else
        parent->insertChild(node.release(), parent->getChildCount());
    };

    if (kind == "scene3d")
      pasteInto.template operator()<PhNode3d, PhScene3dArchive>(
          parentId.empty() ? static_cast<PhScene3d &>(taskScene).getRootNode()
                           : findSceneNodeById<PhNode3d>(taskScene, parentId));
    else if (kind == "scene2d")
      pasteInto.template operator()<PhNode2d, PhScene2dArchive>(
          parentId.empty() ? static_cast<PhScene2d &>(taskScene).getRootNode()
                           : findSceneNodeById<PhNode2d>(taskScene, parentId));
  };
  auto task = [cs = _cs, &archives, pasteOne](PhScene &taskScene) {
    PhCommandGroupScope group(cs, archives.size(), "Paste Nodes");
    for (const auto &archive : archives)
      pasteOne(taskScene, archive);
  };

  if (!runSceneTaskSync(sceneId, std::move(task)) || insertedIds.empty())
    return {};
  const ItemKind pastedKind = kind == "scene3d"   ? ItemKind::Node3d
                              : kind == "scene2d" ? ItemKind::Node2d
                                                  : ItemKind::GraphNode;
  return selectCreated(pastedKind, sceneId, insertedIds);
}

QModelIndex
PhOutlinerModel::selectCreated(ItemKind kind, const std::string &sceneId,
                               const std::vector<std::string> &objectIds) {
  refresh();
  // The copies are what the user works on next, as a set when there are many.
  if (_selection)
    if (const auto selectionKind = selectionKindFor(kind))
      _selection->pick(*selectionKind, sceneId, objectIds, PhSelectOp::Replace);
  return indexFromObjectId(QString::fromStdString(objectIds.back()));
}

bool PhOutlinerModel::canDuplicate(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return false;
  // Duplicating writes a new sibling into the parent, so the edit-lock that
  // guards the original guards the copy too.
  return !item->lockedInHierarchy;
}

bool PhOutlinerModel::canPaste(const QModelIndex &index) const {
  auto *target = targetItemForNodeParent(index);
  if (!target || target->lockedInHierarchy)
    return false;
  auto sceneType =
      _ss ? _ss->getSceneTypeForId(sceneIdForItem(target)) : std::nullopt;
  if (!sceneType)
    return false;
  auto *clipboard = QGuiApplication::clipboard();
  QString kind;
  std::vector<PhArchive> nodes;
  if (!clipboard || !decodeClipboard(clipboard->text(), kind, nodes))
    return false;
  return kind == clipboardKindForScene(*sceneType);
}

void PhOutlinerModel::renameNode(const QModelIndex &index,
                                 const QString &name) {
  setData(index, name, NameRole);
}

void PhOutlinerModel::renameItem(const QModelIndex &index,
                                 const QString &name) {
  auto *item = itemFromIndex(index);
  if (!item || name.trimmed().isEmpty())
    return;
  if (item->kind == ItemKind::Scene)
    emit requestRenameScene(item->sceneName, name.trimmed());
  else
    renameNode(index, name.trimmed());
}

void PhOutlinerModel::reorderScene(const QModelIndex &source,
                                   const QModelIndex &target, bool after) {
  auto *s = itemFromIndex(source);
  auto *t = itemFromIndex(target);
  if (!s || !t || s == t || s->kind != ItemKind::Scene ||
      t->kind != ItemKind::Scene)
    return;
  emit requestMoveScene(s->sceneName, t->sceneName, after);
}

QModelIndex PhOutlinerModel::reparentNode(const QModelIndex &index,
                                          const QModelIndex &newParentIndex) {
  auto *target = targetItemForNodeParent(newParentIndex);
  if (!target)
    return {};
  return moveNode(index, newParentIndex, rowCount(newParentIndex));
}

QModelIndex PhOutlinerModel::moveNode(const QModelIndex &index,
                                      const QModelIndex &newParentIndex,
                                      int row) {
  auto *sourceItem = itemFromIndex(index);
  auto *parentItem = targetItemForNodeParent(newParentIndex);
  const std::string sourceSceneId = sceneIdForItem(sourceItem);
  const std::string destSceneId = targetSceneId(newParentIndex);
  if (!sourceItem || !parentItem || sourceSceneId.empty() ||
      sourceSceneId != destSceneId || sourceItem == parentItem ||
      sourceItem->objectId.isEmpty())
    return {};
  const ItemKind kind = sourceItem->kind;
  if (kind != ItemKind::Node2d && kind != ItemKind::Node3d)
    return {};
  // Nothing moves into a locked parent.
  if (parentItem->lockedInHierarchy)
    return {};

  // A dragged selection moves together. Rows that cannot go there stay: a
  // locked one, and the parent itself or anything above it.
  auto targets = operationTargets(index);
  std::erase_if(targets, [parentItem](const Item *target) {
    if (target->lockedInHierarchy)
      return true;
    for (auto *current = parentItem; current; current = current->parent)
      if (current == target)
        return true;
    return false;
  });
  if (targets.empty())
    return {};

  // The scene row moves to the root; a node row of the same kind as a child.
  const bool movingToSceneRoot = parentItem->kind == ItemKind::Scene;
  if (!movingToSceneRoot && parentItem->kind != kind)
    return {};
  const std::string newParentId =
      movingToSceneRoot ? std::string{} : parentItem->objectId.toStdString();
  const int visibleRow = std::clamp(row, 0, rowCount(newParentIndex));
  const QString movedId = sourceItem->objectId;
  std::vector<std::string> nodeIds;
  for (const Item *target : targets)
    nodeIds.push_back(target->objectId.toStdString());

  bool moved = false;
  auto task = [cs = _cs, kind, &nodeIds, &newParentId, visibleRow,
               &moved](PhScene &taskScene) {
    auto moveAll = [&]<typename NodeT, typename SceneT>() {
      auto *newParent = newParentId.empty()
                            ? static_cast<SceneT &>(taskScene).getRootNode()
                            : findSceneNodeById<NodeT>(taskScene, newParentId);
      if (!newParent)
        return;
      PhCommandGroupScope group(cs, nodeIds.size(), "Move Nodes");
      // The first lands on the dropped row, the rest follow it in tree order.
      NodeT *previous = nullptr;
      for (const auto &nodeId : nodeIds) {
        auto *node = findSceneNodeById<NodeT>(taskScene, nodeId);
        if (!node || node == newParent ||
            runtimeIsDescendantOf(newParent, node))
          continue;
        const size_t rawIndex =
            previous
                ? childIndexOf(newParent, previous) + 1
                : runtimeRawInsertIndexForVisibleRow(newParent, visibleRow);
        if (cs)
          cs->execute(std::make_unique<PhMoveNodeCommand<NodeT>>(
              node, newParent, rawIndex));
        else
          newParent->insertChild(node, rawIndex);
        previous = node;
        moved = true;
      }
    };
    if (kind == ItemKind::Node2d)
      moveAll.template operator()<PhNode2d, PhScene2d>();
    else
      moveAll.template operator()<PhNode3d, PhScene3d>();
  };
  if (!runSceneTaskSync(destSceneId, std::move(task)) || !moved)
    return {};
  refresh();
  return indexFromObjectId(movedId);
}

QModelIndex PhOutlinerModel::parentIndex(const QModelIndex &index) const {
  return parent(index);
}

int PhOutlinerModel::rowInParent(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return -1;
  const auto &siblings = item->parent ? item->parent->children : _roots;
  for (size_t i = 0; i < siblings.size(); ++i)
    if (siblings[i] == item)
      return static_cast<int>(i);
  return -1;
}

int PhOutlinerModel::childCount(const QModelIndex &index) const {
  return rowCount(index);
}

bool PhOutlinerModel::canCreateChild(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return hasSceneId(_activeSceneId);
  if (item->kind == ItemKind::GraphNode)
    return false;
  return item->kind == ItemKind::Scene || item->kind == ItemKind::Node3d ||
         item->kind == ItemKind::Node2d;
}

bool PhOutlinerModel::canDelete(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item && item->kind != ItemKind::Scene && !item->lockedInHierarchy;
}

bool PhOutlinerModel::canSavePrefab(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item &&
         (item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d);
}

bool PhOutlinerModel::isGraphSceneItem(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item || item->kind != ItemKind::Scene || !_ss)
    return false;
  auto sceneType = _ss->getSceneTypeForId(sceneIdForItem(item));
  return sceneType && *sceneType == PhScene::SceneType::SceneGraph;
}

void PhOutlinerModel::startScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!hasSceneId(sceneId))
    return;
  auto *sceneItem = itemFromIndex(index);
  while (sceneItem && sceneItem->kind != ItemKind::Scene)
    sceneItem = sceneItem->parent;
  // Stopped -> start; paused -> resume (mirrors the inspector playback bar).
  if (sceneItem && sceneItem->sceneState == "Paused") {
    _ss->resumeScene(sceneId);
  } else
    _ss->startScene(sceneId);
  refresh();
}

void PhOutlinerModel::stopScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!_ss || !_ss->stopScene(sceneId))
    return;
  refresh();
}

void PhOutlinerModel::pauseScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!hasSceneId(sceneId))
    return;
  auto *sceneItem = itemFromIndex(index);
  while (sceneItem && sceneItem->kind != ItemKind::Scene)
    sceneItem = sceneItem->parent;
  const QString state = sceneItem ? sceneItem->sceneState : QString{};
  if (state == "Running") {
    _ss->pauseScene(sceneId);
  } else if (state == "Paused") {
    _ss->resumeScene(sceneId);
  }
  refresh();
}

void PhOutlinerModel::stepScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!_ss || !_ss->stepScene(sceneId))
    return;
  refresh();
}

QString PhOutlinerModel::stableKey(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item ? item->key : QString{};
}

QModelIndex PhOutlinerModel::indexForStableKey(const QString &key) const {
  if (key.isEmpty())
    return {};
  for (const auto &item : _items)
    if (item && item->key == key)
      return indexFromItem(item.get());
  return {};
}

void PhOutlinerModel::setKeyExpanded(const QString &key, bool expanded) {
  if (key.isEmpty() || expanded == _expandedKeys.contains(key))
    return;
  if (expanded)
    _expandedKeys.insert(key);
  else
    _expandedKeys.remove(key);
  emit expandedKeysChanged();
}

bool PhOutlinerModel::isKeyExpanded(const QString &key) const {
  return _expandedKeys.contains(key);
}

QStringList PhOutlinerModel::expandedKeys() const {
  QStringList keys(_expandedKeys.begin(), _expandedKeys.end());
  keys.sort();
  return keys;
}

void PhOutlinerModel::setExpandedKeys(const QStringList &keys) {
  _expandedKeys = QSet<QString>(keys.begin(), keys.end());
  emit expandedKeysRestored();
}

void PhOutlinerModel::renameSceneKeys(const QString &oldName,
                                      const QString &newName) {
  if (oldName == newName)
    return;
  // Item keys are "scene:<path>" (scene rows) or "<path>:<kind>:<id>" (child
  // rows); both embed the scene path, so re-prefix every affected key.
  const QString sceneOld = "scene:" + oldName;
  const QString sceneNew = "scene:" + newName;
  const QString childPrefix = oldName + ":";
  QSet<QString> remapped;
  remapped.reserve(_expandedKeys.size());
  for (const QString &key : _expandedKeys) {
    if (key == sceneOld)
      remapped.insert(sceneNew);
    else if (key.startsWith(childPrefix))
      remapped.insert(newName + key.mid(oldName.size()));
    else
      remapped.insert(key);
  }
  _expandedKeys = std::move(remapped);
  emit expandedKeysChanged(); // persist the new keys
}

void PhOutlinerModel::resetTree() {
  // Full reset (vs. the incremental syncTree): the view drops every cached
  // QModelIndex/delegate and rebuilds, so no stale Item* survives a structural
  // change like a scene rename. Re-applies expansion to the fresh rows.
  beginResetModel();
  build();
  endResetModel();
  _lastSignature = buildSignature();
  emit expandedKeysRestored();
}

void PhOutlinerModel::setSelectionModel(PhSelectionModel *selection) {
  if (_selection == selection)
    return;
  if (_selection)
    disconnect(_selection, nullptr, this, nullptr);
  _selection = selection;
  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            &PhOutlinerModel::reflectSelection);
}

void PhOutlinerModel::activateItem(const QModelIndex &index) {
  if (!_selection)
    return;
  auto *item = itemFromIndex(index);
  if (!item || item->kind != ItemKind::GraphNode || item->sceneId.empty() ||
      item->objectId.isEmpty())
    return;
  _selection->requestFocus(PhSelectionModel::Kind::GraphNode,
                           item->objectId.toStdString(), item->sceneId);
}

void PhOutlinerModel::selectItem(const QModelIndex &index) {
  clickItem(index, false, false, {});
}

void PhOutlinerModel::clickItem(const QModelIndex &index, bool toggle,
                                bool range, const QStringList &rowKeys) {
  if (!_selection)
    return;
  auto *item = itemFromIndex(index);
  if (!item) {
    _selection->clear();
    return;
  }
  const std::string sceneId = item->sceneId;
  const auto kind = selectionKindFor(item->kind);
  if (!kind || sceneId.empty() || item->objectId.isEmpty()) {
    // A scene row is the selection of its own; it does not join a set.
    if (item->kind == ItemKind::Scene)
      _selection->selectSceneId(sceneId);
    return;
  }

  const std::string objectId = item->objectId.toStdString();
  if (!range) {
    _selection->pick(*kind, sceneId, std::span(&objectId, 1),
                     toggle ? PhSelectOp::Toggle : PhSelectOp::Replace);
    return;
  }
  // Only rows that could join this set count: the same kind in the same scene.
  std::vector<std::string> order;
  order.reserve(rowKeys.size());
  for (const QString &key : rowKeys) {
    const auto *row = itemFromIndex(indexForStableKey(key));
    if (row && row->kind == item->kind && row->sceneId == sceneId &&
        !row->objectId.isEmpty())
      order.push_back(row->objectId.toStdString());
  }
  _selection->pickRange(*kind, sceneId, objectId, order, toggle);
}

bool PhOutlinerModel::isItemSelected(const Item *item) const {
  if (!_selection || !item)
    return false;
  const auto &selection = _selection->current();
  if (item->kind == ItemKind::Scene)
    return selection.kind == PhSelectionModel::Kind::Scene &&
           selection.sceneId == item->sceneId;
  return selectionKindFor(item->kind) == selection.kind &&
         selection.sceneId == item->sceneId &&
         selection.contains(item->objectId.toStdString());
}

std::vector<PhOutlinerModel::Item *>
PhOutlinerModel::operationTargets(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return {};
  if (!isItemSelected(item))
    return {item};

  Item *sceneItem = item;
  while (sceneItem->parent)
    sceneItem = sceneItem->parent;
  std::vector<Item *> targets;
  auto walk = [&](const auto &self, const Item *parent) -> void {
    for (Item *child : parent->children) {
      if (isItemSelected(child))
        targets.push_back(child);
      else
        self(self, child);
    }
  };
  walk(walk, sceneItem);
  return targets;
}

void PhOutlinerModel::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  emitSelectedChanged();
  if (selection.kind == PhSelectionModel::Kind::None) {
    emit externalSelectionRequested({});
    return;
  }
  QModelIndex idx =
      selection.kind == PhSelectionModel::Kind::Scene
          ? indexFromSceneId(selection.sceneId)
          : indexFromObjectId(QString::fromStdString(selection.activeId()));
  if (!idx.isValid()) {
    // The item may not be built yet (scene just opened); rebuild and retry.
    refresh();
    idx = selection.kind == PhSelectionModel::Kind::Scene
              ? indexFromSceneId(selection.sceneId)
              : indexFromObjectId(QString::fromStdString(selection.activeId()));
  }
  auto *item = itemFromIndex(idx);
  if (!item)
    return;
  // Expand ancestors so every selected row is in the flattened view (a marquee
  // takes children of collapsed rows too), the active one before the panel
  // searches for it by stable key.
  for (const auto &id : selection.objectIds())
    if (auto *selected =
            itemFromIndex(indexFromObjectId(QString::fromStdString(id))))
      for (auto *p = selected->parent; p; p = p->parent)
        setKeyExpanded(p->key, true);
  for (auto *p = item->parent; p; p = p->parent)
    setKeyExpanded(p->key, true);
  emit externalSelectionRequested(item->key);
}

void PhOutlinerModel::refresh() {
  const auto liveSignature = buildLiveSignature();
  if (liveSignature == _lastSignature) {
    refreshItemDirectory();
    emitDataChangedForVisible();
    return;
  }
  syncTree();
}

void PhOutlinerModel::refreshData() {
  refreshItemDirectory();
  emitDataChangedForVisible();
}

void PhOutlinerModel::notifyObjectEdited() {
  refreshData();
  emit objectEdited();
}

void PhOutlinerModel::rebuild() { syncTree(); }

void PhOutlinerModel::syncTree() {
  // Build the wanted tree into scratch storage, then put the live tree back.
  auto liveItems = std::move(_items);
  auto liveRoots = std::move(_roots);
  build();
  auto scratchItems = std::move(_items);
  auto wantedRoots = std::move(_roots);
  _items = std::move(liveItems);
  _roots = std::move(liveRoots);

  reconcileChildren(nullptr, wantedRoots, scratchItems);
  // dataChanged emitted while a structural rebuild is pending gets swallowed
  // by it, and the rebuild does not rebind reused delegates — so let the view
  // apply the rebuild first (the QML side reacts to syncCompleted with
  // forceLayout), then refresh the rows with the explicit role list (an
  // empty-roles dataChanged invalidates every role and flickers the icons).
  // The deferred nudge is a backstop for view-timing edge cases.
  emit syncCompleted();
  emitDataChangedForVisible();
  QTimer::singleShot(0, this, [this] { emitDataChangedForVisible(); });
  _lastSignature = buildSignature();
}

void PhOutlinerModel::reconcileChildren(
    Item *liveParent, const std::vector<Item *> &wanted,
    std::vector<std::unique_ptr<Item>> &scratch) {
  auto &live = liveParent ? liveParent->children : _roots;
  const QModelIndex parentIdx =
      liveParent ? indexFromItem(liveParent) : QModelIndex();

  QSet<QString> wantedKeys;
  for (const Item *child : wanted)
    wantedKeys.insert(child->key);

  // Drop rows whose key disappeared.
  for (int i = static_cast<int>(live.size()) - 1; i >= 0; --i) {
    if (wantedKeys.contains(live[static_cast<size_t>(i)]->key))
      continue;
    beginRemoveRows(parentIdx, i, i);
    Item *gone = live[static_cast<size_t>(i)];
    live.erase(live.begin() + i);
    removeSubtree(gone);
    endRemoveRows();
  }

  // Insert / move / update toward the wanted order.
  for (int j = 0; j < static_cast<int>(wanted.size()); ++j) {
    Item *want = wanted[static_cast<size_t>(j)];

    int k = -1;
    for (int i = j; i < static_cast<int>(live.size()); ++i)
      if (live[static_cast<size_t>(i)]->key == want->key) {
        k = i;
        break;
      }

    if (k < 0) {
      beginInsertRows(parentIdx, j, j);
      adoptSubtree(want, scratch);
      want->parent = liveParent;
      live.insert(live.begin() + j, want);
      endInsertRows();
      continue; // the freshly adopted subtree is already final
    }
    if (k != j) {
      beginMoveRows(parentIdx, k, k, parentIdx, j);
      Item *moved = live[static_cast<size_t>(k)];
      live.erase(live.begin() + k);
      live.insert(live.begin() + j, moved);
      endMoveRows();
    }

    // Same identity: refresh the payload and recurse.
    Item *kept = live[static_cast<size_t>(j)];
    kept->sceneName = want->sceneName;
    kept->objectId = want->objectId;
    kept->displayName = want->displayName;
    kept->objectType = want->objectType;
    kept->sceneType = want->sceneType;
    kept->sceneState = want->sceneState;
    kept->tag = want->tag;
    kept->active = want->active;
    kept->locked = want->locked;
    kept->lockedInHierarchy = want->lockedInHierarchy;
    kept->sceneId = want->sceneId;
    reconcileChildren(kept, want->children, scratch);
  }
}

void PhOutlinerModel::adoptSubtree(Item *root,
                                   std::vector<std::unique_ptr<Item>> &from) {
  std::unordered_set<const Item *> subtree;
  auto collect = [&subtree](const auto &self, const Item *item) -> void {
    subtree.insert(item);
    for (const Item *child : item->children)
      self(self, child);
  };
  collect(collect, root);
  for (auto &owned : from)
    if (owned && subtree.count(owned.get()))
      _items.push_back(std::move(owned));
}

void PhOutlinerModel::removeSubtree(Item *root) {
  std::unordered_set<const Item *> subtree;
  auto collect = [&subtree](const auto &self, const Item *item) -> void {
    subtree.insert(item);
    for (const Item *child : item->children)
      self(self, child);
  };
  collect(collect, root);
  std::erase_if(_items, [&subtree](const std::unique_ptr<Item> &owned) {
    return subtree.count(owned.get()) > 0;
  });
}

// Put an output on a display: a shortcut for the two properties on its device
// asset, reached from the node someone is already looking at.
//
// The device is what is edited, not a per-machine binding -- which screen a
// show plays on is part of the show, the same way a mapping file in any other
// tool carries its own output setup.
void PhOutlinerModel::sendOutputToScreen(const std::string &targetId,
                                         const std::string &screen,
                                         bool fullscreen) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!assets)
    return;
  auto device = std::dynamic_pointer_cast<PhWindowOutputResource>(
      assets->openAssetById(targetId));
  if (!device)
    return;

  device->setScreen(screen);
  device->setFullscreen(fullscreen);

  // The device changed, so the window built from it is rebuilt on the spot
  // rather than at the next thing that happens to sync.
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->syncOutputs();
  refresh();
}

void PhOutlinerModel::showContextMenu(const QModelIndex &index) {
  auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
  QMenu menu(parentWidget);

  if (canCreateChild(index)) {
    QMenu *add = menu.addMenu(isGraphSceneItem(index) ? tr("Add Graph Node")
                                                      : tr("Add Object"));
    add->addAction(tr("Empty Node"), this,
                   [this, index] { emit requestCreateEmpty(index); });

    const QVariantList presets = presetCatalog(index);
    if (!presets.isEmpty()) {
      add->addSeparator();
      auto appendPreset = [this, index](QMenu *target,
                                        const QVariantMap &preset) {
        const QString id = preset.value("id").toString();
        target->addAction(
            preset.value("name").toString(), this,
            [this, id, index] { emit requestCreatePreset(id, index); });
      };

      if (isGraphSceneItem(index)) {
        std::map<QString, QList<QVariantMap>> byCategory;
        for (const QVariant &value : presets) {
          const QVariantMap preset = value.toMap();
          const QString category =
              preset.value("category", tr("Other")).toString();
          byCategory[category.isEmpty() ? tr("Other") : category].append(
              preset);
        }

        auto appendCategory = [&](const QString &category,
                                  const QList<QVariantMap> &entries) {
          QMenu *categoryMenu = add->addMenu(category);
          for (const QVariantMap &preset : entries)
            appendPreset(categoryMenu, preset);
        };
        for (const auto &[category, entries] : byCategory)
          if (category != tr("Other"))
            appendCategory(category, entries);
        if (auto other = byCategory.find(tr("Other"));
            other != byCategory.end())
          appendCategory(other->first, other->second);
      } else {
        for (const QVariant &value : presets)
          appendPreset(add, value.toMap());
      }
    }
  }

  auto *item = itemFromIndex(index);
  const bool isScene = item && item->kind == ItemKind::Scene;

  if (item) {
    if (!menu.isEmpty())
      menu.addSeparator();
    menu.addAction(tr("Rename"), this,
                   [this, index] { emit renameRequested(index); });
  }

  if (canDuplicate(index) || canPaste(index)) {
    if (!menu.isEmpty())
      menu.addSeparator();
    if (canDuplicate(index)) {
      menu.addAction(tr("Duplicate\tCtrl+D"), this,
                     [this, index] { emit requestDuplicate(index); });
      menu.addAction(tr("Copy\tCtrl+C"), this,
                     [this, index] { emit requestCopy(index); });
      if (canDelete(index))
        menu.addAction(tr("Cut\tCtrl+X"), this,
                       [this, index] { emit requestCut(index); });
    }
    if (canPaste(index))
      menu.addAction(tr("Paste\tCtrl+V"), this,
                     [this, index] { emit requestPaste(index); });
  }

  if (canDelete(index)) {
    menu.addSeparator();
    menu.addAction(tr("Delete"), this,
                   [this, index] { emit requestDelete(index); });
  }
  if (canSavePrefab(index))
    menu.addAction(tr("Save as Prefab"), this,
                   [this, index] { emit requestSavePrefab(index); });

  // A canvas going out to a window: this is where that window's screen is
  // chosen. One entry per window device, so a canvas sent to a stream and a
  // monitor offers only the monitor -- a stream has no screen to be put on.
  if (item && item->kind == ItemKind::Node2d) {
    const std::string sceneId = sceneIdForName(item->sceneName);
    const std::string nodeId = item->objectId.toStdString();
    // Keyed on the device, not on this node, so that renaming a canvas -- or
    // sending one device from two canvases -- does not move the show to
    // another display. An output pointed nowhere has nothing to place.
    struct WindowDevice {
      std::string id;
      std::string name;
    };
    std::vector<WindowDevice> windows;
    auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    const PhTypeInfo *windowType =
        PhTypeRegistry::getTypeByName("WindowOutputResource");
    if (auto dir = latestObjectDirectoryForSceneId(sceneId); dir && assets) {
      for (const auto *comp :
           dir->childObjects(nodeId, PhSceneObjectKind::Component2d, true)) {
        if (comp->typeName != "OutputComponent2d")
          continue;
        for (const auto &ref : comp->resourceReferences) {
          if (ref.propertyName != "target" || ref.resourceId.empty())
            continue;
          const PhAsset *asset = assets->getById(ref.resourceId);
          const PhTypeInfo *type =
              asset ? PhTypeRegistry::getTypeByName(asset->typeName) : nullptr;
          const bool listed = std::any_of(
              windows.begin(), windows.end(),
              [&](const WindowDevice &w) { return w.id == ref.resourceId; });
          if (type && windowType && type->isDerivedFrom(windowType) && !listed)
            windows.push_back({ref.resourceId, ref.resourceName});
        }
      }
    }
    if (!windows.empty()) {
      if (!menu.isEmpty())
        menu.addSeparator();
      QMenu *out = menu.addMenu(tr("Send to Display"));
      const std::vector<PhDisplayInfo> displays = PhDisplay::list();
      auto addDisplayItems = [&](QMenu *target, const std::string &targetId,
                                 bool fullscreen) {
        for (const auto &d : displays) {
          const QString label = QString::fromStdString(d.name) +
                                QString(" (%1×%2)").arg(d.width).arg(d.height) +
                                (d.primary ? tr(" — primary") : QString());
          // By name: an SDL_DisplayID is only valid for this run, so what is
          // written down has to be the thing that outlives it.
          const std::string screen = d.name;
          target->addAction(label, this, [this, targetId, screen, fullscreen] {
            sendOutputToScreen(targetId, screen, fullscreen);
          });
        }
      };
      auto addDevice = [&](QMenu *target, const std::string &targetId) {
        addDisplayItems(target, targetId, false);
        if (!displays.empty())
          addDisplayItems(target->addMenu(tr("Fullscreen")), targetId, true);
      };
      if (windows.size() == 1) {
        addDevice(out, windows.front().id);
      } else {
        for (const auto &window : windows)
          addDevice(out->addMenu(QString::fromStdString(window.name)),
                    window.id);
      }
    }
  }

  if (isScene) {
    if (!menu.isEmpty())
      menu.addSeparator();
    menu.addAction(tr("Close Scene"), this, [this, path = item->sceneName] {
      // Defer past menu.exec()'s nested event loop: closing the scene tears
      // it down (PhMainWindow::closeSceneByPath) and rebuilds this model
      // synchronously, under the menu that is still unwinding.
      QTimer::singleShot(0, this,
                         [this, path] { emit requestCloseScene(path); });
    });
  }

  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhOutlinerModel::showFilterMenu() {
  auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
  QMenu menu(parentWidget);
  const QStringList labels = {tr("All Scenes"), tr("Object Scenes"),
                              tr("Graph Scenes"), tr("Active Scene"),
                              tr("Bound to Selection")};
  for (int i = 0; i < labels.size(); ++i) {
    QAction *action = menu.addAction(labels[i]);
    action->setCheckable(true);
    action->setChecked(sceneFilter() == i);
    connect(action, &QAction::triggered, this,
            [this, i] { setSceneFilter(i); });
  }
  menu.exec(QCursor::pos());
}

PhOutlinerModel::Item *
PhOutlinerModel::itemFromIndex(const QModelIndex &index) const {
  if (!index.isValid())
    return nullptr;
  if (index.model() != this)
    return nullptr;
  return static_cast<Item *>(index.internalPointer());
}

QModelIndex PhOutlinerModel::indexFromItem(const Item *item) const {
  if (!item)
    return {};
  const auto &siblings = item->parent ? item->parent->children : _roots;
  for (size_t i = 0; i < siblings.size(); ++i)
    if (siblings[i] == item)
      return createIndex(static_cast<int>(i), 0, const_cast<Item *>(item));
  return {};
}

QModelIndex PhOutlinerModel::indexFromObjectId(const QString &objectId) const {
  if (objectId.isEmpty())
    return {};
  for (const auto &item : _items)
    if (item->kind != ItemKind::Scene && item->objectId == objectId)
      return indexFromItem(item.get());
  return {};
}

QModelIndex
PhOutlinerModel::indexFromSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return {};
  for (const auto &item : _items)
    if (item->kind == ItemKind::Scene && item->sceneId == sceneId)
      return indexFromItem(item.get());
  return {};
}

std::string PhOutlinerModel::sceneIdForItem(const Item *item) const {
  if (!item)
    return {};
  if (!item->sceneId.empty())
    return item->sceneId;
  return sceneIdForName(item->sceneName);
}

std::string PhOutlinerModel::targetSceneId(const QModelIndex &index) const {
  if (auto *item = itemFromIndex(index))
    return sceneIdForItem(item);
  return _activeSceneId;
}

bool PhOutlinerModel::hasSceneId(const std::string &sceneId) const {
  return _ss && _ss->hasSceneId(sceneId);
}

std::shared_ptr<PhSceneRuntime>
PhOutlinerModel::runtimeForSceneId(const std::string &sceneId) const {
  return _ss ? _ss->getRuntimeForSceneId(sceneId) : nullptr;
}

bool PhOutlinerModel::runSceneTaskSync(const std::string &sceneId,
                                       std::function<void(PhScene &)> task) {
  if (!hasSceneId(sceneId) || !task)
    return false;
  auto runtime = runtimeForSceneId(sceneId);
  if (!runtime)
    return false;
  if (!runtime->runTaskSync(std::move(task)))
    return false;
  if (!runtime->isThreaded())
    runtime->flush();
  return true;
}

bool PhOutlinerModel::runSceneTask(const std::string &sceneId,
                                   std::function<void(PhScene &)> task,
                                   bool refreshWhenThreaded) {
  if (!hasSceneId(sceneId) || !task)
    return false;

  if (auto runtime = runtimeForSceneId(sceneId)) {
    if (runtime->isThreaded()) {
      if (!refreshWhenThreaded) {
        runtime->postTask(std::move(task));
        return false;
      }
      QPointer<PhOutlinerModel> guard(this);
      runtime->postTask(std::move(task), [guard] {
        if (guard)
          QMetaObject::invokeMethod(guard, &PhOutlinerModel::refresh,
                                    Qt::QueuedConnection);
      });
      return false;
    }
    runtime->postTask(std::move(task));
    runtime->flush();
    return true;
  }
  return false;
}

std::string PhOutlinerModel::sceneIdForName(const QString &name) const {
  if (!_ss || name.isEmpty())
    return {};
  return _ss->getSceneId(name.toStdString());
}

bool PhOutlinerModel::acceptsScene(const std::string &sceneId,
                                   const QString &name) const {
  if (!_ss)
    return false;
  auto sceneType = _ss->getSceneTypeForId(sceneId);
  if (!sceneType)
    return false;
  switch (_sceneFilter) {
  case SceneFilter::AllScenes:
  case SceneFilter::BoundToSelection:
    return true;
  case SceneFilter::ObjectScenes:
    return *sceneType == PhScene::SceneType::Scene2D ||
           *sceneType == PhScene::SceneType::Scene3D;
  case SceneFilter::GraphScenes:
    return *sceneType == PhScene::SceneType::SceneGraph;
  case SceneFilter::ActiveScene:
    return !_activeSceneId.empty() ? sceneId == _activeSceneId
                                   : name == _activeSceneName;
  }
  return true;
}

bool PhOutlinerModel::itemMatchesSearch(const Item *item) const {
  if (_searchText.trimmed().isEmpty())
    return true;
  const QString needle = _searchText.trimmed();
  QString haystack = item->sceneName + " " + item->displayName + " " +
                     item->objectType + " " + item->sceneType + " " +
                     item->sceneState + " " + item->tag;
  return haystack.contains(needle, Qt::CaseInsensitive);
}

QString PhOutlinerModel::stableKeyForItem(const Item *item) const {
  if (!item)
    return {};
  if (item->kind == ItemKind::Scene)
    return "scene:" + item->sceneName;
  return item->sceneName + ":" + itemKindName(item->kind) + ":" +
         item->objectId;
}

std::vector<PhSceneInfo> PhOutlinerModel::orderedSceneInfos() const {
  std::vector<PhSceneInfo> infos =
      _ss ? _ss->getSceneInfos() : std::vector<PhSceneInfo>{};
  std::sort(infos.begin(), infos.end(),
            [](const PhSceneInfo &a, const PhSceneInfo &b) {
              return a.name < b.name;
            }); // base order: alphabetical
  if (_sceneOrderProvider) {
    // Stable ordering (e.g. viewport-tab order): known scenes follow the
    // provider's order; unknown ones keep their alphabetical tail.
    const std::vector<std::string> order = _sceneOrderProvider();
    std::stable_sort(infos.begin(), infos.end(),
                     [&order](const PhSceneInfo &a, const PhSceneInfo &b) {
                       const auto ia =
                           std::find(order.begin(), order.end(), a.name);
                       const auto ib =
                           std::find(order.begin(), order.end(), b.name);
                       return ia < ib; // both-missing (end==end) keeps a<b tail
                     });
  }
  return infos;
}

void PhOutlinerModel::build() {
  _items.clear();
  _roots.clear();
  if (!_ss)
    return;
  std::vector<PhSceneInfo> scenes = orderedSceneInfos();
  for (const auto &sceneInfo : scenes) {
    QString name = QString::fromStdString(sceneInfo.name);
    const std::string &sceneId = sceneInfo.id;
    if (!acceptsScene(sceneId, name))
      continue;
    auto directory = latestObjectDirectoryForSceneId(sceneId);
    Item *sceneItem = appendScene(sceneInfo);
    buildDirectoryTree(sceneItem, directory.get());
    if (!itemMatchesSearch(sceneItem) && sceneItem->children.empty()) {
      _roots.pop_back();
      _items.pop_back();
    }
  }
}

std::vector<QString> PhOutlinerModel::buildSignature() const {
  std::vector<QString> signature;
  auto walk = [&signature](const auto &self, const Item *item) -> void {
    signature.push_back(QStringLiteral("begin:") + item->key);
    for (auto *child : item->children)
      self(self, child);
    signature.push_back(QStringLiteral("end:") + item->key);
  };
  for (auto *root : _roots)
    walk(walk, root);
  return signature;
}

std::vector<QString> PhOutlinerModel::buildLiveSignature() const {
  std::vector<QString> signature;
  if (!_ss)
    return signature;

  auto appendBegin = [this, &signature](const Item &item) {
    signature.push_back(QStringLiteral("begin:") + stableKeyForItem(&item));
  };
  auto appendEnd = [this, &signature](const Item &item) {
    signature.push_back(QStringLiteral("end:") + stableKeyForItem(&item));
  };

  std::vector<PhSceneInfo> scenes = orderedSceneInfos();
  for (const auto &sceneInfo : scenes) {
    const QString name = QString::fromStdString(sceneInfo.name);
    const std::string &sceneId = sceneInfo.id;
    if (!acceptsScene(sceneId, name))
      continue;

    Item sceneItem;
    sceneItem.kind = ItemKind::Scene;
    sceneItem.sceneName = name;
    sceneItem.sceneId = sceneId;
    sceneItem.displayName = QFileInfo(name).completeBaseName().isEmpty()
                                ? name
                                : QFileInfo(name).completeBaseName();
    sceneItem.objectType = sceneTypeName(sceneInfo.type);
    sceneItem.sceneType = sceneItem.objectType;
    sceneItem.sceneState = sceneStateName(sceneInfo.state, sceneInfo.loaded);
    const size_t before = signature.size();
    appendBegin(sceneItem);
    bool acceptedChild = false;
    auto directory = latestObjectDirectoryForSceneId(sceneId);

    auto walkDirectory = [&](const auto &self, const std::string &parentId,
                             ItemKind kind, const Item &parentItem) -> bool {
      bool acceptedAny = false;
      if (!directory)
        return false;
      for (const auto *entry :
           directory->childObjects(parentId, objectKindForItemKind(kind))) {
        Item item;
        item.kind = kind;
        item.sceneName = parentItem.sceneName;
        item.sceneId = parentItem.sceneId;
        item.objectId = QString::fromStdString(entry->id);
        item.displayName = QString::fromStdString(entry->name);
        item.objectType = QString::fromStdString(entry->typeName);
        item.sceneType = parentItem.sceneType;
        item.sceneState = parentItem.sceneState;
        item.tag = QString::fromStdString(entry->tag);
        item.active = entry->active;
        item.locked = entry->locked;
        item.lockedInHierarchy = entry->lockedInHierarchy;
        const size_t childBefore = signature.size();
        appendBegin(item);
        // Recurse for every kind: graph groups nest their sub-graph.
        const bool acceptedChild = self(self, entry->id, kind, item);
        if (!itemMatchesSearch(&item) && !acceptedChild) {
          signature.resize(childBefore);
          continue;
        }
        appendEnd(item);
        acceptedAny = true;
      }
      return acceptedAny;
    };

    if (directory && directory->rootObjectKind == PhSceneObjectKind::Node3d) {
      acceptedChild = walkDirectory(walkDirectory, directory->rootObjectId,
                                    ItemKind::Node3d, sceneItem);
    } else if (directory &&
               directory->rootObjectKind == PhSceneObjectKind::Node2d) {
      acceptedChild = walkDirectory(walkDirectory, directory->rootObjectId,
                                    ItemKind::Node2d, sceneItem);
    } else if (directory &&
               directory->rootObjectKind == PhSceneObjectKind::GraphNode) {
      acceptedChild =
          walkDirectory(walkDirectory, {}, ItemKind::GraphNode, sceneItem);
    }

    if (!itemMatchesSearch(&sceneItem) && !acceptedChild) {
      signature.resize(before);
    } else {
      appendEnd(sceneItem);
    }
  }
  return signature;
}

std::shared_ptr<const PhSceneObjectDirectory>
PhOutlinerModel::latestObjectDirectoryForSceneId(
    const std::string &sceneId) const {
  if (auto runtime = runtimeForSceneId(sceneId))
    return runtime->latestObjectDirectory();
  return nullptr;
}

void PhOutlinerModel::applyObjectDirectory(
    Item *item, const PhSceneObjectDirectory *directory) const {
  if (!item)
    return;
  const auto *entry =
      directory ? directory->findObject(item->objectId.toStdString()) : nullptr;
  if (!entry)
    return;
  item->displayName = QString::fromStdString(entry->name);
  item->objectType = QString::fromStdString(entry->typeName);
  item->active = entry->active;
  item->tag = QString::fromStdString(entry->tag);
  item->locked = entry->locked;
  item->lockedInHierarchy = entry->lockedInHierarchy;
}

void PhOutlinerModel::refreshItemDirectory() {
  std::unordered_map<std::string, std::shared_ptr<const PhSceneObjectDirectory>>
      directories;
  std::unordered_map<std::string, PhSceneInfo> sceneInfos;
  if (_ss) {
    for (auto info : _ss->getSceneInfos())
      sceneInfos.emplace(info.id, std::move(info));
  }

  for (auto &owned : _items) {
    Item *item = owned.get();
    if (!item)
      continue;

    const std::string sceneId = sceneIdForItem(item);
    const auto sceneInfoIt = sceneInfos.find(sceneId);
    item->sceneType = sceneInfoIt != sceneInfos.end()
                          ? sceneTypeName(sceneInfoIt->second.type)
                          : "Custom";
    item->sceneState = sceneInfoIt != sceneInfos.end()
                           ? sceneStateName(sceneInfoIt->second.state,
                                            sceneInfoIt->second.loaded)
                           : "Stopped";

    if (item->kind == ItemKind::Scene) {
      item->displayName =
          QFileInfo(item->sceneName).completeBaseName().isEmpty()
              ? item->sceneName
              : QFileInfo(item->sceneName).completeBaseName();
      item->objectType = item->sceneType;
      item->active = true;
      item->tag.clear();
      continue;
    }

    if (item->objectId.isEmpty())
      continue;

    auto directoryIt = directories.find(sceneId);
    if (directoryIt == directories.end()) {
      auto directory = latestObjectDirectoryForSceneId(sceneId);
      directoryIt = directories.emplace(sceneId, std::move(directory)).first;
    }

    applyObjectDirectory(item, directoryIt->second.get());
  }
}

void PhOutlinerModel::emitDataChangedForVisible() {
  auto walk = [this](const auto &self, const QModelIndex &parent) -> void {
    const int count = rowCount(parent);
    if (count > 0)
      emit dataChanged(index(0, 0, parent), index(count - 1, 0, parent),
                       {Qt::DisplayRole, NameRole, ActiveRole, TagRole,
                        ItemKindRole, ObjectTypeRole, SceneTypeRole,
                        SceneStateRole, ActiveSceneRole, MovableRole,
                        EditableRole, LockedRole, LockedInHierarchyRole,
                        StableKeyRole, SelectedRole});
    for (int row = 0; row < count; ++row)
      self(self, index(row, 0, parent));
  };
  walk(walk, QModelIndex{});
}

void PhOutlinerModel::emitSelectedChanged() {
  auto walk = [this](const auto &self, const QModelIndex &parent) -> void {
    const int count = rowCount(parent);
    if (count > 0)
      emit dataChanged(index(0, 0, parent), index(count - 1, 0, parent),
                       {SelectedRole});
    for (int row = 0; row < count; ++row)
      self(self, index(row, 0, parent));
  };
  walk(walk, QModelIndex{});
}

PhOutlinerModel::Item *PhOutlinerModel::appendItem(std::unique_ptr<Item> item) {
  // Cache the stable key while the engine object is certainly alive (see
  // Item::key).
  item->key = stableKeyForItem(item.get());
  Item *raw = item.get();
  _items.push_back(std::move(item));
  return raw;
}

std::vector<PhOutlinerModel::Item *>
PhOutlinerModel::detachItemTree(Item *item) {
  std::vector<Item *> removedItems;
  if (!item)
    return removedItems;

  if (item->parent) {
    auto &siblings = item->parent->children;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), item),
                   siblings.end());
  } else {
    _roots.erase(std::remove(_roots.begin(), _roots.end(), item), _roots.end());
  }

  std::vector<Item *> stack{item};
  while (!stack.empty()) {
    Item *current = stack.back();
    stack.pop_back();
    removedItems.push_back(current);
    for (auto *child : current->children)
      stack.push_back(child);
  }
  return removedItems;
}

void PhOutlinerModel::eraseDetachedItems(const std::vector<Item *> &items) {
  std::unordered_set<Item *> removed(items.begin(), items.end());
  _items.erase(std::remove_if(_items.begin(), _items.end(),
                              [&removed](const auto &owned) {
                                return removed.contains(owned.get());
                              }),
               _items.end());
}

PhOutlinerModel::Item *
PhOutlinerModel::appendScene(const PhSceneInfo &sceneInfo) {
  const QString name = QString::fromStdString(sceneInfo.name);
  auto item = std::make_unique<Item>();
  item->kind = ItemKind::Scene;
  item->sceneName = name;
  item->displayName = QFileInfo(name).completeBaseName().isEmpty()
                          ? name
                          : QFileInfo(name).completeBaseName();
  item->objectType = sceneTypeName(sceneInfo.type);
  item->sceneType = item->objectType;
  item->sceneState = sceneStateName(sceneInfo.state, sceneInfo.loaded);
  item->sceneId = sceneInfo.id;
  Item *raw = appendItem(std::move(item));
  _roots.push_back(raw);
  return raw;
}

bool PhOutlinerModel::buildDirectoryTree(
    Item *sceneItem, const PhSceneObjectDirectory *directory) {
  if (!sceneItem || !directory)
    return false;
  if (directory->rootObjectKind == PhSceneObjectKind::Node3d) {
    appendDirectoryChildren(sceneItem, directory, directory->rootObjectId,
                            ItemKind::Node3d);
    return true;
  }
  if (directory->rootObjectKind == PhSceneObjectKind::Node2d) {
    appendDirectoryChildren(sceneItem, directory, directory->rootObjectId,
                            ItemKind::Node2d);
    return true;
  }
  if (directory->rootObjectKind == PhSceneObjectKind::GraphNode) {
    appendDirectoryChildren(sceneItem, directory, {}, ItemKind::GraphNode);
    return true;
  }
  return false;
}

bool PhOutlinerModel::appendDirectoryChildren(
    Item *parent, const PhSceneObjectDirectory *directory,
    const std::string &parentId, ItemKind kind) {
  if (!parent || !directory)
    return false;

  const std::string_view objectKind = objectKindForItemKind(kind);
  if (objectKind.empty())
    return false;

  for (const auto *entry : directory->childObjects(parentId, objectKind)) {
    auto item = std::make_unique<Item>();
    item->kind = kind;
    item->sceneName = parent->sceneName;
    item->sceneId = parent->sceneId;
    item->objectId = QString::fromStdString(entry->id);
    item->displayName = QString::fromStdString(entry->name);
    item->objectType = QString::fromStdString(entry->typeName);
    item->sceneType = parent->sceneType;
    item->sceneState = parent->sceneState;
    item->tag = QString::fromStdString(entry->tag);
    item->active = entry->active;
    item->parent = parent;
    Item *raw = appendItem(std::move(item));
    // Graph groups nest their sub-graph, so recurse for every kind now.
    appendDirectoryChildren(raw, directory, entry->id, kind);
    if (itemMatchesSearch(raw) || !raw->children.empty())
      parent->children.push_back(raw);
  }
  return true;
}

PhOutlinerModel::Item *
PhOutlinerModel::targetItemForNodeParent(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return nullptr;
  return item->kind == ItemKind::Scene || item->kind == ItemKind::Node3d ||
                 item->kind == ItemKind::Node2d
             ? item
             : nullptr;
}

QModelIndex PhOutlinerModel::addNode3d(const std::string &sceneId,
                                       const std::string &parentId,
                                       const QString &name) {
  const std::string nodeName = name.toStdString();
  auto node = std::make_unique<PhNode3d>(nodeName);
  const QString insertedId = QString::fromStdString(node->getId());
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode3d>>(std::move(node));
  // New nodes go to the top of their parent's children (index 0).
  const bool synchronized =
      runSceneTask(sceneId, [cs = _cs, parentId, nodeBox,
                             nodeName](PhScene &taskScene) mutable {
        auto *parent = parentId.empty()
                           ? static_cast<PhScene3d &>(taskScene).getRootNode()
                           : findSceneNodeById<PhNode3d>(taskScene, parentId);
        if (!parent || !*nodeBox)
          return;
        if (cs) {
          cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
              parent, std::move(*nodeBox), "Add " + nodeName, 0));
        } else {
          parent->insertChild(nodeBox->release(), 0);
        }
      });
  if (!synchronized)
    return {};
  refresh();
  return indexFromObjectId(insertedId);
}

QModelIndex PhOutlinerModel::addNode2d(const std::string &sceneId,
                                       const std::string &parentId,
                                       const QString &name) {
  const std::string nodeName = name.toStdString();
  auto node = std::make_unique<PhNode2d>(nodeName);
  const QString insertedId = QString::fromStdString(node->getId());
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(std::move(node));
  // New nodes go to the top of their parent's children (index 0).
  const bool synchronized = runSceneTask(
      sceneId, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
        auto *parent = parentId.empty()
                           ? static_cast<PhScene2d &>(taskScene).getRootNode()
                           : findSceneNodeById<PhNode2d>(taskScene, parentId);
        if (!parent || !*nodeBox)
          return;
        auto *inserted = nodeBox->get();
        if (cs) {
          cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
              parent, std::move(*nodeBox), "Add " + nodeName, 0));
        } else {
          parent->insertChild(nodeBox->release(), 0);
        }
        if (taskScene.getSceneState() == PhScene::SceneState::Running)
          inserted->start();
      });
  if (!synchronized)
    return {};
  refresh();
  return indexFromObjectId(insertedId);
}

static void registerQmlTypes_PhOutlinerModel() {
  qmlRegisterUncreatableType<PhOutlinerModel>(
      "Phantom", 1, 0, "PhOutlinerModel", "Created by editor");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhOutlinerModel)
