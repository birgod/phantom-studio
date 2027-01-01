#include "outliner/PhOutlinerModel.hpp"

#include "PhEditor.hpp"
#include "common/PhAddObjectMenu.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhSelectionEdits.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhDetachPrefabCommand.hpp>
#include <command/component/PhResetModelPartsCommand.hpp>
#include <command/graph/PhAddGraphNodeCommand.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <command/node/PhInsertNodeCommand.hpp>
#include <command/node/PhMoveNodeCommand.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhRef.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphNode.hpp>
#include <os/PhDisplay.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/output/PhWindowOutputResource.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhCameraControllerComponent3d.hpp>
#include <scene/3d/components/PhModelComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhComponentCatalog.hpp>
#include <scene/PhComponentEdits.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhPartHolder.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneNodeArchive.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/prefab/PhPrefabUse.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QProgressDialog>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <map>
#include <optional>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {
// What is left of an export, on a thread, with how far it is meanwhile.
PhSceneExport3d finishExport(const PhSceneExport3d &begun, const QString &what,
                             bool &isGivenUp) {
  QProgressDialog shown(what, QCoreApplication::translate("QObject", "Cancel"),
                        0, 100);
  shown.setWindowModality(Qt::ApplicationModal);
  shown.setAutoClose(false);
  shown.setAutoReset(false);
  std::atomic<int> percent{0};
  std::atomic<bool> stops{false};
  QObject::connect(&shown, &QProgressDialog::canceled, [&] { stops = true; });
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&] {
    if (!stops)
      shown.setValue(percent);
  });
  timer.start(100);
  PhSceneExport3d result;
  QEventLoop loop;
  std::thread worker([&] {
    result = begun.rest([&](float part) {
      percent = static_cast<int>(part * 100.0f);
      return !stops;
    });
    QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
  });
  loop.exec();
  worker.join();
  isGivenUp = stops && !result.done;
  return result;
}

void applyObjectPropertyFallback(PhCommandServer *cs, PhObject *target,
                                 std::string name, PhVariant value) {
  if (!target)
    return;
  if (cs) {
    cs->execute(std::make_unique<PhSetPropertyCommand>(target, std::move(name),
                                                       std::move(value)));
    return;
  }
  if (auto *t = target->typeInfo()) {
    void *o = target;
    if (auto *p = t->resolveProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, value);
  }
}

QString sceneTypeName(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return "3D";
  case PhScene::SceneType::Scene2D:
    return "2D";
  case PhScene::SceneType::SceneComposite:
    return "Composite";
  case PhScene::SceneType::SceneGraph:
    return "Graph";
  case PhScene::SceneType::Custom:
    return "Custom";
  }
  return "Custom";
}

QString sceneStateName(const PhSceneInfo &info) {
  // A Graph's model is never played.
  if (!info.plays)
    return "Model";
  switch (info.state) {
  case PhScene::SceneState::Stopped:
    return info.loaded ? "Loaded" : "Stopped";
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
  if (auto *type = object->typeInfo())
    return QString::fromStdString(type->name());
  return "Object";
}

PhObject *findSceneObjectById(PhScene &scene, const std::string &id) {
  return scene.findObjectById(id);
}

template <class NodeT>
NodeT *findSceneNodeById(PhScene &scene, const std::string &id) {
  return dynamic_cast<NodeT *>(findSceneObjectById(scene, id));
}

template <typename NodeT> size_t childIndexOf(NodeT *parent, NodeT *child) {
  for (size_t i = 0; parent && i < parent->childCount(); ++i)
    if (parent->childNode(i) == child)
      return i;
  return parent ? parent->childCount() : 0;
}

// What the "Add Object" catalog offers in a scene of this type.
std::optional<PhSceneKind> presetKindFor(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return PhSceneKind::Scene3d;
  case PhScene::SceneType::Scene2D:
    return PhSceneKind::Scene2d;
  case PhScene::SceneType::SceneComposite:
    return PhSceneKind::SceneComposite;
  case PhScene::SceneType::SceneGraph:
    return PhSceneKind::Graph;
  case PhScene::SceneType::Custom:
    break;
  }
  return std::nullopt;
}

std::optional<PhSelectionModel::Kind>
selectionKindFor(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Node:
    return PhSelectionModel::Kind::Node;
  case PhOutlinerModel::ItemKind::GraphNode:
    return PhSelectionModel::Kind::GraphNode;
  case PhOutlinerModel::ItemKind::Scene:
    break;
  }
  return std::nullopt;
}

bool runtimeVisibleNode(const PhSceneNode *node) {
  return node && phIsListed(*node);
}

// The prefab used on the node; else the one being edited that the node is in.
PhPrefabUse *prefabOf(const PhSceneNode &node) {
  for (PhComponent *component : node.nodeComponents())
    if (PhPrefabUse *use = component ? PhPrefabUse::of(*component) : nullptr;
        use && !use->path().empty())
      return use;
  PhPrefabUse *around = PhPrefabUse::around(node);
  return around && around->isEditing() ? around : nullptr;
}

// The model used as one part that is on the node; null for none.
PhModelComponent3d *modelOn(const PhSceneNode &node) {
  return dynamic_cast<PhModelComponent3d *>(PhPartHolder::of(node));
}

bool runtimeIsDescendantOf(PhSceneNode *node, PhSceneNode *ancestor) {
  for (auto *current = node; current; current = current->parentNode())
    if (current == ancestor)
      return true;
  return false;
}

size_t runtimeRawInsertIndexForVisibleRow(PhSceneNode *parent, int row) {
  int visibleRow = 0;
  for (size_t i = 0; parent && i < parent->childCount(); ++i) {
    if (!runtimeVisibleNode(parent->childNode(i)))
      continue;
    if (visibleRow == row)
      return i;
    ++visibleRow;
  }
  return parent ? parent->childCount() : 0;
}

QString objectKindName(std::string_view kind) {
  return QString::fromUtf8(kind.data(), static_cast<qsizetype>(kind.size()));
}

std::string_view objectKindForItemKind(PhOutlinerModel::ItemKind kind) {
  switch (kind) {
  case PhOutlinerModel::ItemKind::Node:
    return PhSceneObjectKind::Node;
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
  case PhOutlinerModel::ItemKind::Node:
    return objectKindName(PhSceneObjectKind::Node);
  case PhOutlinerModel::ItemKind::GraphNode:
    return objectKindName(PhSceneObjectKind::GraphNode);
  }
  return "item";
}
} // namespace

PhOutlinerModel::PhOutlinerModel(QObject *parent) : QAbstractItemModel(parent) {
  _ss = PhEditor::engine().findSubsystem<PhSceneServer>();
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
    _cs->historyChanged().disconnect(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (_cs) {
    QPointer<PhOutlinerModel> guard(this);
    _historyCallbackId = _cs->historyChanged().connect(
        [guard, changes = _historyChanges](const PhHistoryChangedEvent &) {
          // Counted here, on whichever thread changed it, not when the queued
          // refresh arrives: naming a new node asks what happened in between.
          ++*changes;
          if (guard)
            QMetaObject::invokeMethod(guard,
                                      &PhOutlinerModel::refreshAfterPublish,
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
    return item->kind == ItemKind::Node && !item->lockedInHierarchy &&
           !item->ofModel;
  case EditableRole:
    return item->kind != ItemKind::Scene && !item->lockedInHierarchy &&
           !item->ofModel;
  case OfModelRole:
    return item->ofModel;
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
    if (item->ofModel)
      return false;
    // Confirming a name unchanged (Enter in the rename a new node opens with)
    // is not an edit: it would leave an empty step in the undo history.
    if (value.toString() == item->displayName)
      return true;
    const std::string name = value.toString().toStdString();
    item->displayName = value.toString();
    emit dataChanged(index, index, {role, Qt::DisplayRole, NameRole});
    postObjectPropertyEdit("name", PhVariant(name));
    return true;
  }
  if (role == ActiveRole && item->kind == ItemKind::Node) {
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
  if (item->kind != ItemKind::Scene && !item->lockedInHierarchy &&
      !item->ofModel)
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
          {OfModelRole, "ofModel"},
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
  auto sceneType = _ss->findSceneTypeForId(sceneId);
  if (!sceneType)
    return {};
  if (*sceneType == PhScene::SceneType::SceneGraph)
    return addGraphNode(parentIndex, "GraphNode");
  auto *parentItem = itemFromIndex(parentIndex);
  const std::string parentId = parentItem && parentItem->kind == ItemKind::Node
                                   ? parentItem->objectId.toStdString()
                                   : std::string{};
  return insertNode(sceneId, parentId, {}, name.toStdString(),
                    "Add " + name.toStdString());
}

// Everything creatable in the target scene, in one list: tagged components for
// 3D/2D and node types for a graph. The menu no longer cares which is which.
QVariantList
PhOutlinerModel::presetCatalog(const QModelIndex &parentIndex) const {
  QVariantList list;
  auto sceneType =
      _ss ? _ss->findSceneTypeForId(targetSceneId(parentIndex)) : std::nullopt;
  if (!sceneType)
    return list;

  const auto kind = presetKindFor(*sceneType);
  if (!kind)
    return list;

  for (const auto &preset : PhObjectPresetRegistry::presets(*kind)) {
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
  auto sceneType = _ss->findSceneTypeForId(sceneId);
  if (!sceneType)
    return {};
  if (*sceneType == PhScene::SceneType::SceneGraph)
    return addGraphNode(parentIndex, componentTypeName);

  // The node is the engine's to make (PhObjectPreset), so the outliner and the
  // viewports make the same one.
  auto *parentItem = itemFromIndex(parentIndex);
  const std::string parentId = parentItem && parentItem->kind == ItemKind::Node
                                   ? parentItem->objectId.toStdString()
                                   : std::string{};
  return insertNode(sceneId, parentId, componentTypeName.toStdString(), {}, {});
}

QModelIndex PhOutlinerModel::addGraphNode(const QModelIndex &parentIndex,
                                          const QString &typeName) {
  const std::string sceneId = targetSceneId(parentIndex);
  auto sceneType = _ss ? _ss->findSceneTypeForId(sceneId) : std::nullopt;
  if (!sceneType || *sceneType != PhScene::SceneType::SceneGraph)
    return {};
  std::shared_ptr<PhGraphNode> node;
  if (auto *ti = PhTypeRegistry::findType(typeName.toStdString())) {
    PhVariant v = ti->create(std::vector<PhVariant>{});
    if (auto sp = v.objectRef())
      node = std::static_pointer_cast<PhGraphNode>(sp);
  }
  if (!node)
    node = std::make_shared<PhGraphNode>(typeName.toStdString());
  if (node->allPorts().empty()) {
    node->addInput("in");
    node->addOutput("out");
  }
  const QString insertedId = QString::fromStdString(node->id());
  const bool synchronized = runSceneTaskSync(
      sceneId, [cs = _cs, node = std::move(node)](PhScene &taskScene) mutable {
        auto *graphScene = dynamic_cast<PhGraphScene *>(&taskScene);
        auto *graph = graphScene ? &graphScene->graph() : nullptr;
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
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();

  const PhDropTarget target = PhDropTarget::Component;
  PhDropSlot slot;
  if (auto dir = latestObjectDirectoryForSceneId(sceneId))
    if (const auto *entry = dir->findObject(nodeId))
      slot.componentBase =
          phNodeComponentBase(PhTypeRegistry::findType(entry->typeName));
  // A dragged class row already names one ("class:Spinner").
  const std::string fragment = item.fragment.toStdString();
  if (fragment.starts_with("class:"))
    slot.scriptClassName = fragment.substr(6);

  PhDropOutcome outcome = drops.resolve(target, payload, slot);
  if (!outcome.component) {
    // Ambiguous: the script defines several classes and none was named. Ask,
    // then resolve again with the answer.
    auto script = std::dynamic_pointer_cast<PhScriptResource>(
        drops.resolveResource(payload));
    const auto classes = scripting.classesOfScript(script);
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
    outcome = drops.resolve(target, payload, slot);
    if (!outcome.component)
      return false;
  }

  const bool synchronized =
      runSceneTaskSync(sceneId, [this, nodeId, &outcome](PhScene &taskScene) {
        auto *node = findSceneNodeById<PhSceneNode>(taskScene, nodeId);
        if (!node || !outcome.component)
          return;
        if (_cs)
          _cs->execute(
              std::make_unique<PhAddComponentCommand>(node, outcome.component));
        else
          node->insertNodeComponent(outcome.component, SIZE_MAX);
      });

  if (!synchronized)
    return false;
  refresh();
  return true;
}

// Drop an asset (or object) onto the active scene's root. PhDropServer decides
// what the payload becomes (container/mesh/prefab → 3D node, texture → 2D
// sprite, …); this just picks the target by scene kind and commits the node.
namespace {
// Ctrl at the drop copies rather than moves, as for files.
bool copyingDrop() {
  return QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier;
}
} // namespace

std::optional<std::string>
PhOutlinerModel::componentDropRefusal(const PhDragItem &item,
                                      const QModelIndex &index) const {
  auto *target = itemFromIndex(index);
  if (item.kind != PhDragItem::Kind::Object || item.sceneId.isEmpty() ||
      !target || target->kind != ItemKind::Node)
    return std::nullopt;
  const std::string sceneId = sceneIdForItem(target);
  auto runtime = runtimeForSceneId(sceneId);
  if (!runtime)
    return std::nullopt;
  if (item.sceneId.toStdString() != sceneId)
    return std::string("A component stays in its own scene");
  const std::string componentId = item.objectId.toStdString();
  const std::string nodeId = target->objectId.toStdString();
  std::optional<std::string> answer;
  runtime->runTaskSync(
      [&](PhScene &scene) {
        PhObject *object = scene.findObjectByIdString(componentId);
        if (dynamic_cast<PhComponent *>(object))
          answer =
              phComponentDropRefusal(scene, componentId, nodeId, copyingDrop());
      },
      PhSceneRuntime::Publish::WithNextStep);
  return answer;
}

QModelIndex PhOutlinerModel::dropComponent(const PhDragItem &item,
                                           const QModelIndex &index) {
  auto *target = itemFromIndex(index);
  if (!target)
    return {};
  const std::string sceneId = sceneIdForItem(target);
  const std::string nodeId = target->objectId.toStdString();
  const std::string componentId = item.objectId.toStdString();
  const bool copy = copyingDrop();
  std::string landed;
  runSceneTaskSync(sceneId, [&](PhScene &scene) {
    landed = phDropComponentOnNode(scene, _cs, componentId, nodeId, copy);
  });
  if (landed.empty())
    return {};
  refresh();
  // The node it went to, so the property panel shows it there.
  const QModelIndex landedOn =
      indexFromObjectId(QString::fromStdString(nodeId));
  if (auto *node = itemFromIndex(landedOn); node && _selection)
    if (const auto kind = selectionKindFor(node->kind)) {
      const std::vector<std::string> ids{nodeId};
      _selection->pick(*kind, node->sceneId, ids, PhSelectOp::Replace);
    }
  return landedOn;
}

QModelIndex PhOutlinerModel::dropItem(const QString &descriptor,
                                      const QModelIndex &parentIndex) {
  const auto items = PhDragItem::parseAll(PhDragItem::brought(descriptor));
  if (items.size() == 1)
    if (auto refused = componentDropRefusal(items.front(), parentIndex))
      return refused->empty() ? dropComponent(items.front(), parentIndex)
                              : QModelIndex();
  // They end up in the order they were dragged. A 3D drop goes in at the top
  // of the target, so the last is dropped first; a 2D one goes in last (in
  // front), so the first is.
  const auto sceneType =
      _ss ? _ss->findSceneTypeForId(targetSceneId(parentIndex)) : std::nullopt;
  const bool atTop = sceneType == PhScene::SceneType::Scene3D;
  std::vector<QString> made;
  {
    PhCommandGroupScope group(_cs, items.size(), "Add Items");
    for (size_t i = 0; i < items.size(); ++i) {
      const QModelIndex index =
          dropOne(items[atTop ? items.size() - 1 - i : i], parentIndex);
      if (auto *item = itemFromIndex(index))
        made.insert(atTop ? made.begin() : made.end(), item->objectId);
    }
  }
  if (made.empty())
    return {};
  const QModelIndex first = indexFromObjectId(made.front());
  // What was made is what was just done, so it is selected -- all of it.
  auto *firstItem = itemFromIndex(first);
  const auto kind =
      firstItem ? selectionKindFor(firstItem->kind) : std::nullopt;
  if (_selection && kind) {
    std::vector<std::string> ids;
    for (const QString &id : made)
      ids.push_back(id.toStdString());
    _selection->pick(*kind, firstItem->sceneId, ids, PhSelectOp::Replace);
  }
  return first;
}

QModelIndex PhOutlinerModel::dropOne(const PhDragItem &item,
                                     const QModelIndex &parentIndex) {
  if (!item.isValid())
    return {};

  // A drop always names its target row: a scene row parents at that scene's
  // root, a node row parents under that node. There is no "somewhere in the
  // outliner" target -- the scene row is how you ask for the root.
  auto *targetItem = itemFromIndex(parentIndex);
  if (!targetItem)
    return {};
  const std::string sceneId = sceneIdForItem(targetItem);
  const std::string parentId = targetItem->kind == ItemKind::Node
                                   ? targetItem->objectId.toStdString()
                                   : std::string{};

  auto sceneType = _ss ? _ss->findSceneTypeForId(sceneId) : std::nullopt;
  if (!sceneType)
    return {};
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  const PhDropPayload payload = item.toPayload();

  if (*sceneType == PhScene::SceneType::SceneGraph) {
    // Nothing generic becomes a graph node yet; a plugin registers a factory
    // through PhDropServer::registerGraph. Rejected explicitly instead of
    // silently falling through to the 3D path.
    return {};
  }

  // Dropped ON a node (rather than on the scene row) and the payload is a
  // script: the class becomes a component of that node instead of a new node.
  if (!parentId.empty() && drops.canAccept(PhDropTarget::Component, payload)) {
    if (addScriptComponent(sceneId, parentId, *sceneType, payload, item))
      return indexFromObjectId(QString::fromStdString(parentId));
    return {};
  }

  if (*sceneType == PhScene::SceneType::SceneComposite) {
    auto outcome = drops.resolve(PhDropTarget::SceneComposite, payload);
    PhLayer *node = outcome.node2d.release();
    if (!node)
      return {};
    const QString insertedId = QString::fromStdString(node->id());
    const std::string name = node->name();
    auto nodeBox = std::make_shared<std::unique_ptr<PhLayer>>(
        std::unique_ptr<PhLayer>(node));
    const bool synchronized = runSceneTaskSync(
        sceneId, [cs = _cs, nodeBox, name, parentId](PhScene &taskScene) {
          if (taskScene.sceneType() != PhScene::SceneType::SceneComposite)
            return;
          auto &sceneComposite = static_cast<PhSceneComposite &>(taskScene);
          auto *root = sceneComposite.rootLayer();
          if (!root || !*nodeBox)
            return;
          auto *inserted = nodeBox->get();
          PhLayer *parent = nullptr;
          if (!parentId.empty())
            parent = findSceneNodeById<PhLayer>(taskScene, parentId);
          if (!parent) {
            // No explicit target: canvases live at the scene root, other
            // content goes into the first canvas so it is rendered.
            parent = root;
            if (!inserted->getComponent<PhCanvasLayerComponent>()) {
              const auto canvases = sceneComposite.canvases();
              if (!canvases.empty())
                parent = canvases.front();
            }
          }
          if (cs) {
            cs->execute(std::make_unique<PhInsertNodeCommand>(
                parent, std::move(*nodeBox), "Add " + name));
          } else {
            parent->addChild(std::move(*nodeBox));
          }
          if (taskScene.sceneState() == PhScene::SceneState::Running)
            inserted->startNode();
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }

  if (*sceneType == PhScene::SceneType::Scene2D) {
    auto outcome = drops.resolve(PhDropTarget::Scene2d, payload);
    if (!outcome.node)
      return {};
    const QString insertedId = QString::fromStdString(outcome.node->id());
    auto nodeBox =
        std::make_shared<std::unique_ptr<PhSceneNode>>(std::move(outcome.node));
    const bool synchronized = runSceneTaskSync(
        sceneId, [cs = _cs, nodeBox, parentId](PhScene &taskScene) {
          auto *parent =
              parentId.empty()
                  ? taskScene.rootSceneNode()
                  : findSceneNodeById<PhSceneNode>(taskScene, parentId);
          if (!parent || !*nodeBox)
            return;
          auto *inserted = nodeBox->get();
          inserted->setName(phUniqueChildName(parent, inserted->name()));
          const std::string label = "Add " + inserted->name();
          if (cs)
            cs->execute(std::make_unique<PhInsertNodeCommand>(
                parent, std::move(*nodeBox), label, taskScene.newNodeIndex()));
          else
            parent->insertChildNode(std::move(*nodeBox),
                                    taskScene.newNodeIndex());
          taskScene.placeNewNode(*parent, *inserted);
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }
  if (*sceneType != PhScene::SceneType::Scene3D)
    return {};
  auto outcome = drops.resolve(PhDropTarget::Scene3d, payload);
  if (!outcome.node3d)
    return {};
  const QString insertedId = QString::fromStdString(outcome.node3d->id());
  auto nodeBox =
      std::make_shared<std::unique_ptr<PhNode3d>>(std::move(outcome.node3d));
  // dropItem returns the inserted model index immediately. Wait for the
  // runtime task so its object directory is published before refresh() reads
  // it; an async refresh can otherwise race the runtime snapshot publication.
  const bool synchronized = runSceneTaskSync(
      sceneId, [cs = _cs, nodeBox, parentId](PhScene &taskScene) {
        phInsertDroppedNode3d(taskScene, cs, std::move(*nodeBox), parentId, 0);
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
  if (const auto items = PhDragItem::parseAll(descriptor); items.size() == 1)
    if (auto refused = componentDropRefusal(items.front(), parentIndex))
      return refused->empty();
  if (!itemFromIndex(parentIndex) || !canCreateChild(parentIndex))
    return false;
  const auto sceneType =
      _ss ? _ss->findSceneTypeForId(targetSceneId(parentIndex)) : std::nullopt;
  const auto target = sceneType ? PhDragItem::sceneTarget(*sceneType)
                                : std::optional<PhDropTarget>();
  return target && PhDragItem::canDropAny(descriptor, *target);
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
  auto finish = [this, path](const QString &saved) {
    emit prefabSaveFinished(saved.isEmpty() ? path : saved, !saved.isEmpty());
  };

  if (item->kind != ItemKind::Node) {
    finish({});
    return {};
  }
  auto save = [objectId, outputPath](PhScene &taskScene) {
    auto *node = findSceneNodeById<PhSceneNode>(taskScene, objectId);
    return QString::fromStdString(node ? PhPrefabUse::saveAs(*node, outputPath)
                                       : std::string());
  };
  if (auto runtime = runtimeForSceneId(sceneId);
      runtime && runtime->isThreaded()) {
    QPointer<PhOutlinerModel> guard(this);
    runtime->postTask([guard, save, path](PhScene &taskScene) {
      const QString saved = save(taskScene);
      if (guard)
        QMetaObject::invokeMethod(
            guard,
            [guard, path, saved] {
              if (guard)
                emit guard->prefabSaveFinished(saved.isEmpty() ? path : saved,
                                               !saved.isEmpty());
            },
            Qt::QueuedConnection);
    });
    return {};
  }

  QString saved;
  const bool synchronized = runSceneTask(
      sceneId, [&saved, save](PhScene &taskScene) { saved = save(taskScene); },
      false);
  if (!synchronized)
    saved.clear();
  finish(saved);
  return saved;
}

QString PhOutlinerModel::prefabState(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item || item->kind != ItemKind::Node)
    return {};
  const auto runtime = runtimeForSceneId(sceneIdForItem(item));
  QString state;
  if (runtime)
    runtime->runTaskSync(
        [&, id = item->objectId.toStdString()](PhScene &scene) {
          if (const auto *node = findSceneNodeById<PhSceneNode>(scene, id))
            if (const PhPrefabUse *use = prefabOf(*node))
              state = use->isEditing() ? "editing" : "linked";
            else if (const auto *model = modelOn(*node))
              state = model->showParts() ? "modelShown" : "model";
            else if (PhModelComponent3d::of(*node))
              state = "modelPart";
        });
  return state;
}

bool PhOutlinerModel::isModelChanged(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  const auto runtime = item && item->kind == ItemKind::Node
                           ? runtimeForSceneId(sceneIdForItem(item))
                           : nullptr;
  bool isChanged = false;
  if (runtime)
    runtime->runTaskSync(
        [&, id = item->objectId.toStdString()](PhScene &scene) {
          const auto *node = findSceneNodeById<PhSceneNode>(scene, id);
          if (!node)
            return;
          if (const auto *model = modelOn(*node))
            isChanged = model->isChanged();
          else if (const auto *around = PhModelComponent3d::of(*node))
            isChanged = around->isChanged(node);
        });
  return isChanged;
}

void PhOutlinerModel::offerAsPart(const QModelIndex &index) {
  auto *item = itemFromIndex(index);
  const auto runtime = item && item->kind == ItemKind::Node
                           ? runtimeForSceneId(sceneIdForItem(item))
                           : nullptr;
  if (!runtime)
    return;
  const QString name = item->displayName;
  std::string prefab;
  runtime->runTaskSync([&, id = item->objectId.toStdString()](PhScene &scene) {
    const auto *node = findSceneNodeById<PhSceneNode>(scene, id);
    if (!node)
      return;
    if (const PhPrefabUse *use = prefabOf(*node)) {
      prefab = use->path();
      return;
    }
    const std::string path = PhFilePath::resolveString("cache://Part.prefab");
    if (PhSceneNodeArchive::savePrefab(*node, path))
      prefab = path;
  });
  if (!prefab.empty())
    emit partOffered(QString::fromStdString(prefab), name);
}

bool PhOutlinerModel::canExport(const QModelIndex &index) const {
  const auto *item = itemFromIndex(index);
  return item && _ss &&
         _ss->findSceneTypeForId(sceneIdForItem(item)) ==
             PhScene::SceneType::Scene3D &&
         !PhSceneExporters3d().all().empty();
}

PhSceneExport3d PhOutlinerModel::exportTo(const QModelIndex &index,
                                          const QString &path) {
  PhSceneExport3d result;
  const std::string file = path.toStdString();
  auto *exporter =
      PhSceneExporter3dForExtension(QFileInfo(path).suffix().toStdString());
  if (!exporter) {
    result.error = tr("nothing here writes such a file").toStdString();
    return result;
  }
  auto *item = itemFromIndex(index);
  const auto runtime =
      canExport(index) ? runtimeForSceneId(sceneIdForItem(item)) : nullptr;
  if (!runtime) {
    result.error = tr("the scene is not open").toStdString();
    return result;
  }
  const bool whole = item->kind == ItemKind::Scene;
  runtime->runTaskSync([&, id = item->objectId.toStdString()](PhScene &scene) {
    const auto *scene3d = dynamic_cast<const PhScene3d *>(&scene);
    const PhNode3d *root = !scene3d ? nullptr
                           : whole  ? scene3d->rootNode()
                                    : findSceneNodeById<PhNode3d>(scene, id);
    if (root)
      result = exporter->write(*root, file);
    else
      result.error = tr("it is not there any more").toStdString();
  });
  return result;
}

void PhOutlinerModel::exportAs(const QModelIndex &index) {
  const auto *item = itemFromIndex(index);
  if (!item || !canExport(index))
    return;
  // It may be rebuilt while the dialog is up.
  const QString key = stableKey(index);
  const QString name = item->displayName;
  QStringList filters;
  QString first;
  for (const auto &exporter : PhSceneExporters3d().all())
    for (const std::string &extension : exporter->extensions()) {
      const QString suffix = QString::fromStdString(extension);
      if (first.isEmpty())
        first = suffix;
      filters << QStringLiteral("%1 (*.%2)")
                     .arg(QString::fromUtf8(exporter->name()), suffix);
    }
  QString chosen;
  QString path = QFileDialog::getSaveFileName(
      nullptr, tr("Export %1").arg(name), name + '.' + first,
      filters.join(QStringLiteral(";;")), &chosen);
  if (path.isEmpty())
    return;
  if (QFileInfo(path).suffix().isEmpty())
    path += chosen.section(QStringLiteral("*"), 1).chopped(1);
  PhSceneExport3d result = exportTo(indexForStableKey(key), path);
  bool isGivenUp = false;
  if (result.rest)
    result = finishExport(result, tr("Exporting %1...").arg(name), isGivenUp);
  if (isGivenUp)
    return;
  if (!result.done) {
    QMessageBox::warning(nullptr, tr("Export %1").arg(name),
                         tr("%1 could not be written: %2")
                             .arg(path, QString::fromStdString(result.error)));
    return;
  }
  QStringList left;
  for (const std::string &each : result.leftOut)
    left << QString::fromStdString(each);
  QStringList told;
  if (!result.note.empty())
    told << QString::fromStdString(result.note);
  if (!left.isEmpty())
    told << tr("%1 is written, without what such a file has no place for:"
               "\n\n%2")
                .arg(path, left.join('\n'));
  if (!told.isEmpty())
    QMessageBox::information(nullptr, tr("Export %1").arg(name),
                             told.join(QStringLiteral("\n\n")));
}

void PhOutlinerModel::changePrefab(const QModelIndex &index,
                                   const QString &action) {
  auto *item = itemFromIndex(index);
  if (!item || item->kind != ItemKind::Node)
    return;
  runSceneTask(
      sceneIdForItem(item),
      [cs = _cs, action, id = item->objectId.toStdString()](PhScene &scene) {
        auto *node = findSceneNodeById<PhSceneNode>(scene, id);
        PhPrefabUse *use = node ? prefabOf(*node) : nullptr;
        if (!node)
          return;
        const auto run = [cs](std::unique_ptr<PhCommand> command) {
          if (cs)
            cs->execute(std::move(command));
          else
            command->execute();
        };
        auto *model = modelOn(*node);
        if (action == "reset") {
          run(std::make_unique<PhResetModelPartsCommand>(node));
          return;
        }
        if (action == "show" || action == "hide") {
          if (model)
            run(std::make_unique<PhSetPropertyCommand>(
                model, "showParts", PhVariant(action == "show")));
          return;
        }
        if (!use && (action != "detach" || !model))
          return;
        if (use && use->isEditing()) {
          if (action == "save")
            use->save();
          else if (action == "discard")
            use->setEditing(false);
        } else if (action == "edit") {
          use->setEditing(true);
        } else if (action == "detach") {
          run(std::make_unique<PhDetachPrefabCommand>(node));
        }
      },
      true);
  refresh();
}

bool PhOutlinerModel::canConvertToShapes(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  const auto runtime = item && item->kind == ItemKind::Node
                           ? runtimeForSceneId(sceneIdForItem(item))
                           : nullptr;
  bool can = false;
  if (runtime)
    runtime->runTaskSync(
        [&, id = item->objectId.toStdString()](PhScene &scene) {
          const auto *node = findSceneNodeById<PhSceneNode>(scene, id);
          can = node && PhConvertToShapesCommand::isFor(*node);
        });
  return can;
}

void PhOutlinerModel::convertToShapes(const QModelIndex &index) {
  if (!canConvertToShapes(index))
    return;
  auto *item = itemFromIndex(index);
  // Waited for: it may make assets, which are otherwise changed here.
  runSceneTaskSync(
      sceneIdForItem(item),
      [cs = _cs, id = item->objectId.toStdString()](PhScene &scene) {
        auto *node = findSceneNodeById<PhSceneNode>(scene, id);
        if (!node)
          return;
        auto convert = std::make_unique<PhConvertToShapesCommand>(node);
        if (cs)
          cs->execute(std::move(convert));
        else if (convert->whyNot().empty())
          convert->execute();
      });
  refresh();
}

void PhOutlinerModel::removeNode(const QModelIndex &index) {
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return;
  const std::string sceneId = sceneIdForItem(item);
  PhSelectionEdits edits(_selection);
  const auto ids = edits.targetsFor(sceneId, item->objectId.toStdString());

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
  for (const auto &id : ids)
    if (const Item *target =
            itemFromIndex(indexFromObjectId(QString::fromStdString(id))))
      collectKeys(collectKeys, target);

  if (!edits.remove(sceneId, ids))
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

QModelIndex PhOutlinerModel::duplicateNode(const QModelIndex &index) {
  if (!canDuplicate(index))
    return {};
  auto *item = itemFromIndex(index);
  const std::string sceneId = sceneIdForItem(item);
  PhSelectionEdits edits(_selection);
  const auto copies = edits.duplicate(
      sceneId, edits.targetsFor(sceneId, item->objectId.toStdString()));
  if (copies.empty())
    return {};
  refresh();
  return indexFromObjectId(QString::fromStdString(copies.back()));
}

bool PhOutlinerModel::copyNode(const QModelIndex &index) {
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return false;
  const std::string sceneId = sceneIdForItem(item);
  PhSelectionEdits edits(_selection);
  return edits.copy(sceneId,
                    edits.targetsFor(sceneId, item->objectId.toStdString()));
}

bool PhOutlinerModel::cutNode(const QModelIndex &index) {
  if (!canDelete(index) || !copyNode(index))
    return false;
  removeNode(index);
  return true;
}

QModelIndex PhOutlinerModel::pasteNode(const QModelIndex &index) {
  if (!canPaste(index))
    return {};
  auto *target = targetItemForNodeParent(index);
  // A scene row pastes at the top level; a node row pastes as its child.
  const std::string parentId = target->kind == ItemKind::Scene
                                   ? std::string{}
                                   : target->objectId.toStdString();
  const auto pasted =
      PhSelectionEdits(_selection).paste(sceneIdForItem(target), parentId);
  if (pasted.empty())
    return {};
  refresh();
  return indexFromObjectId(QString::fromStdString(pasted.back()));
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
  return target && !target->lockedInHierarchy &&
         PhSelectionEdits(_selection).canPaste(sceneIdForItem(target));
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

QString PhOutlinerModel::nameOf(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item ? item->displayName : QString{};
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
  if (kind != ItemKind::Node)
    return {};
  // Nothing moves into a locked parent.
  if (parentItem->lockedInHierarchy)
    return {};

  // A dragged selection moves together. Rows that cannot go there stay: a
  // locked one, and the parent itself or anything above it.
  auto targets = operationTargets(index);
  std::erase_if(targets, [parentItem](const Item *target) {
    if (target->lockedInHierarchy || target->ofModel)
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
  auto task = [cs = _cs, &nodeIds, &newParentId, visibleRow,
               &moved](PhScene &taskScene) {
    auto *newParent =
        newParentId.empty()
            ? taskScene.rootSceneNode()
            : findSceneNodeById<PhSceneNode>(taskScene, newParentId);
    if (!newParent)
      return;
    PhCommandGroupScope group(cs, nodeIds.size(), "Move Nodes");
    // The first lands on the dropped row, the rest follow it in tree order.
    PhSceneNode *previous = nullptr;
    for (const auto &nodeId : nodeIds) {
      auto *node = findSceneNodeById<PhSceneNode>(taskScene, nodeId);
      if (!node || node == newParent || runtimeIsDescendantOf(newParent, node))
        continue;
      const size_t rawIndex =
          previous ? childIndexOf(newParent, previous) + 1
                   : runtimeRawInsertIndexForVisibleRow(newParent, visibleRow);
      if (cs)
        cs->execute(
            std::make_unique<PhMoveNodeCommand>(node, newParent, rawIndex));
      else
        node->moveKeepingPlace(*newParent, rawIndex);
      previous = node;
      moved = true;
    }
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
  return item->kind == ItemKind::Scene || item->kind == ItemKind::Node;
}

bool PhOutlinerModel::canDelete(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item && item->kind != ItemKind::Scene && !item->lockedInHierarchy &&
         !item->ofModel;
}

bool PhOutlinerModel::canSavePrefab(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item && item->kind == ItemKind::Node;
}

bool PhOutlinerModel::isGraphSceneItem(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item || item->kind != ItemKind::Scene || !_ss)
    return false;
  auto sceneType = _ss->findSceneTypeForId(sceneIdForItem(item));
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

void PhOutlinerModel::selectAllIn(const QModelIndex &index) {
  if (auto *item = itemFromIndex(index))
    PhSelectionEdits(_selection).selectAll(sceneIdForItem(item));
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

void PhOutlinerModel::refreshAfterPublish() {
  // An undo applies right away, but the tree is read from each scene's
  // directory, which only shows it once the scene's next step has published.
  refresh();
  if (!_ss)
    return;
  QPointer<PhOutlinerModel> guard(this);
  for (const PhSceneInfo &info : _ss->sceneInfos()) {
    auto runtime = info.hasRuntime ? runtimeForSceneId(info.id) : nullptr;
    if (!runtime)
      continue;
    runtime->postTask([](PhScene &) {},
                      [guard] {
                        if (guard)
                          QMetaObject::invokeMethod(guard,
                                                    &PhOutlinerModel::refresh,
                                                    Qt::QueuedConnection);
                      });
    if (!runtime->isThreaded())
      runtime->flush();
  }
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
  std::vector<std::string> shown;
  if (_selection)
    for (const auto &id : _selection->current().objectIds())
      if (indexFromObjectId(QString::fromStdString(id)).isValid())
        shown.push_back(id);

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
  deselectGone(shown);
}

void PhOutlinerModel::deselectGone(std::span<const std::string> shown) {
  if (shown.empty() || !_selection)
    return;
  const auto selection = _selection->current();
  const auto directory = latestObjectDirectoryForSceneId(selection.sceneId);
  if (!directory)
    return;
  std::vector<std::string> gone;
  for (const std::string &id : shown)
    if (!directory->findObject(id))
      gone.push_back(id);
  if (!gone.empty())
    _selection->pick(selection.kind, selection.sceneId, gone,
                     PhSelectOp::Remove);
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
    kept->ofModel = want->ofModel;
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
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  auto device = std::dynamic_pointer_cast<PhWindowOutputResource>(
      assets.openAssetById(targetId));
  if (!device)
    return;

  device->setScreen(screen);
  device->setFullscreen(fullscreen);

  // The device changed, so the window built from it is rebuilt on the spot
  // rather than at the next thing that happens to sync.
  PhEditor::engine().getSubsystem<PhOutputServer>().syncOutputs();
  refresh();
}

void PhOutlinerModel::showContextMenu(const QModelIndex &index) {
  auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
  // Popped up rather than exec'd: Delete, Cut and a refresh remove rows, and
  // a nested event loop would destroy the row whose click opened the menu
  // while its handler is still on the stack -- which Qt aborts on.
  auto *menuPtr = new QMenu(parentWidget);
  menuPtr->setAttribute(Qt::WA_DeleteOnClose);
  QMenu &menu = *menuPtr;

  // The actions run while the menu is up, when a queued refresh may already
  // have rebuilt the tree, so the row is found again by its key then:
  // `index` may point at an item that is gone. Nothing when the row went.
  const QString key = stableKey(index);
  auto rowNow = [this, key]() -> std::optional<QModelIndex> {
    if (key.isEmpty())
      return QModelIndex();
    const QModelIndex now = indexForStableKey(key);
    if (!now.isValid())
      return std::nullopt;
    return now;
  };

  const auto sceneType =
      _ss ? _ss->findSceneTypeForId(targetSceneId(index)) : std::nullopt;
  const auto presetKind = sceneType ? presetKindFor(*sceneType) : std::nullopt;
  if (canCreateChild(index) && !isGraphSceneItem(index) && presetKind &&
      *presetKind != PhSceneKind::Graph) {
    // The viewports' "Add Object", the same entries in the same submenus.
    phFillAddObjectMenu(menu.addMenu(tr("Add Object")), *presetKind,
                        [this, rowNow](const QString &presetId) {
                          if (auto row = rowNow()) {
                            if (presetId.isEmpty())
                              emit requestCreateEmpty(*row);
                            else
                              emit requestCreatePreset(presetId, *row);
                          }
                        });
  } else if (canCreateChild(index)) {
    QMenu *add = menu.addMenu(isGraphSceneItem(index) ? tr("Add Graph Node")
                                                      : tr("Add Object"));
    add->addAction(tr("Empty Node"), this, [this, rowNow] {
      if (auto row = rowNow())
        emit requestCreateEmpty(*row);
    });

    const QVariantList presets = presetCatalog(index);
    if (!presets.isEmpty()) {
      add->addSeparator();
      auto appendPreset = [this, rowNow](QMenu *target,
                                         const QVariantMap &preset) {
        const QString id = preset.value("id").toString();
        target->addAction(preset.value("name").toString(), this,
                          [this, id, rowNow] {
                            if (auto row = rowNow())
                              emit requestCreatePreset(id, *row);
                          });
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

  if (item && !item->ofModel) {
    if (!menu.isEmpty())
      menu.addSeparator();
    menu.addAction(tr("Rename"), this, [this, rowNow] {
      if (auto row = rowNow())
        emit renameRequested(*row);
    });
  }

  if (canDuplicate(index) || canPaste(index)) {
    if (!menu.isEmpty())
      menu.addSeparator();
    if (canDuplicate(index)) {
      menu.addAction(tr("Duplicate\tCtrl+D"), this, [this, rowNow] {
        if (auto row = rowNow())
          emit requestDuplicate(*row);
      });
      menu.addAction(tr("Copy\tCtrl+C"), this, [this, rowNow] {
        if (auto row = rowNow())
          emit requestCopy(*row);
      });
      if (canDelete(index))
        menu.addAction(tr("Cut\tCtrl+X"), this, [this, rowNow] {
          if (auto row = rowNow())
            emit requestCut(*row);
        });
    }
    if (canPaste(index))
      menu.addAction(tr("Paste\tCtrl+V"), this, [this, rowNow] {
        if (auto row = rowNow())
          emit requestPaste(*row);
      });
  }

  if (canDelete(index)) {
    menu.addSeparator();
    menu.addAction(tr("Delete"), this, [this, rowNow] {
      if (auto row = rowNow())
        emit requestDelete(*row);
    });
  }
  if (canSavePrefab(index))
    menu.addAction(tr("Save as Prefab"), this, [this, rowNow] {
      if (auto row = rowNow())
        emit requestSavePrefab(*row);
    });
  // One that is being edited is not in its file yet.
  if (canSavePrefab(index) && prefabState(index) != "editing")
    menu.addAction(tr("Save to Library..."), this, [this, rowNow] {
      if (auto row = rowNow())
        offerAsPart(*row);
    });
  if (canExport(index))
    menu.addAction(tr("Export..."), this, [this, rowNow] {
      if (auto row = rowNow())
        exportAs(*row);
    });
  if (canConvertToShapes(index)) {
    menu.addSeparator();
    menu.addAction(tr("Convert to Shapes"), this, [this, rowNow] {
      if (auto row = rowNow())
        convertToShapes(*row);
    });
  }
  if (const QString state = prefabState(index); !state.isEmpty()) {
    menu.addSeparator();
    const auto offer = [&](const QString &text, const QString &action) {
      menu.addAction(text, this, [this, rowNow, action] {
        if (auto row = rowNow())
          changePrefab(*row, action);
      });
    };
    if (state == "linked") {
      offer(tr("Edit Prefab"), "edit");
      offer(tr("Detach from Prefab"), "detach");
    } else if (state.startsWith("model")) {
      const bool isPart = state == "modelPart";
      if (!isPart)
        state == "model" ? offer(tr("Show the Model's Parts"), "show")
                         : offer(tr("Hide the Model's Parts"), "hide");
      if (isModelChanged(index))
        offer(isPart ? tr("Reset to the Model") : tr("Reset All Parts"),
              "reset");
      if (!isPart)
        offer(tr("Unpack Model"), "detach");
    } else {
      offer(tr("Save Prefab"), "save");
      offer(tr("Discard Changes to Prefab"), "discard");
    }
  }

  // A canvas going out to a window: this is where that window's screen is
  // chosen. One entry per window device, so a canvas sent to a stream and a
  // monitor offers only the monitor -- a stream has no screen to be put on.
  if (item && item->kind == ItemKind::Node) {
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
    auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
    const PhTypeInfo *windowType =
        PhTypeRegistry::findType("WindowOutputResource");
    if (auto dir = latestObjectDirectoryForSceneId(sceneId); dir) {
      for (const auto *comp :
           dir->childObjects(nodeId, PhSceneObjectKind::Component, true)) {
        if (comp->typeName != "OutputLayerComponent")
          continue;
        for (const auto &ref : comp->resourceReferences) {
          if (ref.propertyName != "target" || ref.resourceId.empty())
            continue;
          const PhAsset *asset = assets.findById(ref.resourceId);
          const PhTypeInfo *type =
              asset ? PhTypeRegistry::findType(asset->typeName) : nullptr;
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
          const QString label = QString::fromStdString(d.label) +
                                QString(" (%1×%2)").arg(d.width).arg(d.height) +
                                (d.primary ? tr(" — primary") : QString());
          // By label, not id: an SDL_DisplayID is only valid for this run. The
          // device writes down the name and connector the label stands for,
          // which outlive it and tell two of one model apart.
          const std::string screen = d.label;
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
      // Deferred past the menu's own handling of the click: closing the
      // scene tears it down (PhMainWindow::closeSceneByPath) and rebuilds
      // this model synchronously, under the menu that is still unwinding.
      QTimer::singleShot(0, this,
                         [this, path] { emit requestCloseScene(path); });
    });
  }

  if (menu.isEmpty())
    delete menuPtr;
  else
    menu.popup(QCursor::pos());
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
  return _ss ? _ss->findRuntimeForSceneId(sceneId) : nullptr;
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
  auto sceneType = _ss->findSceneTypeForId(sceneId);
  if (!sceneType)
    return false;
  switch (_sceneFilter) {
  case SceneFilter::AllScenes:
  case SceneFilter::BoundToSelection:
    return true;
  case SceneFilter::ObjectScenes:
    return *sceneType == PhScene::SceneType::SceneComposite ||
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
  // "tag:enemy": only what has just that tag, as the scene looks it up;
  // "tag:" alone, whatever has one.
  if (constexpr QLatin1String kTag("tag:");
      needle.startsWith(kTag, Qt::CaseInsensitive)) {
    const QString tag = needle.mid(kTag.size()).trimmed();
    return tag.isEmpty() ? !item->tag.isEmpty() : item->tag == tag;
  }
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
      _ss ? _ss->sceneInfos() : std::vector<PhSceneInfo>{};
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
    sceneItem.sceneState = sceneStateName(sceneInfo);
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

    if (directory && directory->rootObjectKind == PhSceneObjectKind::Node) {
      acceptedChild = walkDirectory(walkDirectory, directory->rootObjectId,
                                    ItemKind::Node, sceneItem);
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
  item->ofModel = entry->ofModel;
}

void PhOutlinerModel::refreshItemDirectory() {
  std::unordered_map<std::string, std::shared_ptr<const PhSceneObjectDirectory>>
      directories;
  std::unordered_map<std::string, PhSceneInfo> sceneInfos;
  if (_ss) {
    for (auto info : _ss->sceneInfos())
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
                           ? sceneStateName(sceneInfoIt->second)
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
                        EditableRole, OfModelRole, LockedRole,
                        LockedInHierarchyRole, StableKeyRole, SelectedRole});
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
  item->sceneState = sceneStateName(sceneInfo);
  item->sceneId = sceneInfo.id;
  Item *raw = appendItem(std::move(item));
  _roots.push_back(raw);
  return raw;
}

bool PhOutlinerModel::buildDirectoryTree(
    Item *sceneItem, const PhSceneObjectDirectory *directory) {
  if (!sceneItem || !directory)
    return false;
  if (directory->rootObjectKind == PhSceneObjectKind::Node) {
    appendDirectoryChildren(sceneItem, directory, directory->rootObjectId,
                            ItemKind::Node);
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
  return item->kind == ItemKind::Scene || item->kind == ItemKind::Node
             ? item
             : nullptr;
}

// The node is placed and named apart from its siblings inside the one step
// that adds it: they are the same object the command holds, so undo and redo
// keep them without steps of their own.
QModelIndex PhOutlinerModel::insertNode(const std::string &sceneId,
                                        const std::string &parentId,
                                        const std::string &preset,
                                        const std::string &name,
                                        const std::string &label) {
  std::string insertedId;
  const bool synchronized = runSceneTaskSync(sceneId, [&, cs = _cs](
                                                          PhScene &taskScene) {
    auto *parent = parentId.empty()
                       ? taskScene.rootSceneNode()
                       : findSceneNodeById<PhSceneNode>(taskScene, parentId);
    auto node =
        parent ? parent->makeNode(name.empty() ? "Node" : name) : nullptr;
    if (!node || (!preset.empty() && !phFillPresetNode(*node, preset)))
      return;
    auto *inserted = node.get();
    inserted->setName(phUniqueChildName(parent, inserted->name()));
    insertedId = inserted->id();
    const std::string step = label.empty() ? "Add " + inserted->name() : label;
    const size_t index = taskScene.newNodeIndex();
    if (cs)
      cs->execute(std::make_unique<PhInsertNodeCommand>(parent, std::move(node),
                                                        step, index));
    else
      parent->insertChildNode(std::move(node), index);
    // After insertion: a layer takes its parent's size on attaching.
    taskScene.placeNewNode(*parent, *inserted);
  });
  if (!synchronized || insertedId.empty())
    return {};
  const QString id = QString::fromStdString(insertedId);
  beginNaming(id);
  refresh();
  return indexFromObjectId(id);
}

void PhOutlinerModel::beginNaming(const QString &objectId) {
  _namingObjectId = objectId;
  _namingHistoryMark = _historyChanges->load();
}

void PhOutlinerModel::nameNewItem(const QModelIndex &index,
                                  const QString &name) {
  auto *item = itemFromIndex(index);
  const QString trimmed = name.trimmed();
  // Naming belongs to making the node only while nothing has happened since:
  // the step that adds it is still the last one, and holds the node itself.
  const bool partOfAdding = item && !_namingObjectId.isEmpty() &&
                            item->objectId == _namingObjectId &&
                            _historyChanges->load() == _namingHistoryMark;
  _namingObjectId.clear();
  if (!partOfAdding) {
    renameItem(index, name);
    return;
  }
  if (trimmed.isEmpty() || trimmed == item->displayName)
    return;
  const std::string objectId = item->objectId.toStdString();
  const std::string newName = trimmed.toStdString();
  if (runSceneTaskSync(
          sceneIdForItem(item), [objectId, newName](PhScene &taskScene) {
            if (auto *object = findSceneObjectById(taskScene, objectId))
              object->setName(newName);
          }))
    notifyObjectEdited();
}

static void registerQmlTypes_PhOutlinerModel() {
  qmlRegisterUncreatableType<PhOutlinerModel>(
      "Phantom", 1, 0, "PhOutlinerModel", "Created by editor");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhOutlinerModel)
