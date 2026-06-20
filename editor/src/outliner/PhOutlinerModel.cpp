#include "PhOutlinerModel.hpp"

#include "PhDragItem.hpp"
#include <PhAddGraphNodeCommand.hpp>
#include <PhAssetInstancer.hpp>
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponent3d.hpp>
#include <PhDeleteNodeCommand.hpp>
#include <PhEngine.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphScene.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhInstantiateNodePresetCommand.hpp>
#include <PhMoveNodeCommand.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhNodePreset.hpp>
#include <PhRef.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhSetPropertyCommand.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <QAction>
#include <QCoreApplication>
#include <QCursor>
#include <QFileInfo>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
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
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, value);
  }
}

QString sceneTypeName(PhScene *scene) {
  if (!scene)
    return "Custom";
  switch (scene->getSceneType()) {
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

QString sceneStateName(PhScene *scene) {
  if (!scene)
    return "Stopped";
  switch (scene->getSceneState()) {
  case PhScene::SceneState::Stopped:
    return "Stopped";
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
  if (auto *type = PhTypeRegistry::getType(&typeid(*object)))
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
    return item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d;
  case EditableRole:
    return item->kind != ItemKind::Scene;
  case StableKeyRole:
    return item->key;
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
        QPointer<PhOutlinerModel> guard(this);
        runtime->postTask([guard](PhScene &) {
          if (guard)
            QMetaObject::invokeMethod(guard, &PhOutlinerModel::refreshData,
                                      Qt::QueuedConnection);
        });
      } else {
        runtime->tick();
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
  };

  if (role == Qt::EditRole || role == NameRole) {
    const std::string name = value.toString().toStdString();
    postObjectPropertyEdit("name", PhVariant(name));
    item->displayName = value.toString();
    emit dataChanged(index, index, {role, Qt::DisplayRole, NameRole});
    return true;
  }
  if (role == ActiveRole &&
      (item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d)) {
    const bool active = value.toBool();
    postObjectPropertyEdit("active", PhVariant(active));
    item->active = active;
    emit dataChanged(index, index, {role});
    return true;
  }
  return false;
}

Qt::ItemFlags PhOutlinerModel::flags(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  if (!item)
    return Qt::NoItemFlags;
  auto flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
  if (item->kind != ItemKind::Scene)
    flags |= Qt::ItemIsEditable;
  return flags;
}

QHash<int, QByteArray> PhOutlinerModel::roleNames() const {
  return {{Qt::DisplayRole, "display"},     {NameRole, "nodeName"},
          {ActiveRole, "active"},           {TagRole, "tag"},
          {ItemKindRole, "itemKind"},       {ObjectTypeRole, "objectType"},
          {SceneTypeRole, "sceneType"},     {SceneStateRole, "sceneState"},
          {ActiveSceneRole, "activeScene"}, {MovableRole, "movable"},
          {EditableRole, "editable"},       {StableKeyRole, "stableKey"}};
}

QModelIndex PhOutlinerModel::addNode(const QModelIndex &parentIndex,
                                     const QString &name) {
  PhScene *scene = targetScene(parentIndex);
  if (!scene)
    return {};
  auto *parentItem = itemFromIndex(parentIndex);
  if (scene->getSceneType() == PhScene::SceneType::Scene3D) {
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node3d
            ? parentItem->objectId.toStdString()
            : std::string{};
    return addNode3d(scene, parentId, name);
  }
  if (scene->getSceneType() == PhScene::SceneType::Scene2D) {
    const std::string parentId =
        parentItem && parentItem->kind == ItemKind::Node2d
            ? parentItem->objectId.toStdString()
            : std::string{};
    return addNode2d(scene, parentId, name);
  }
  if (scene->getSceneType() == PhScene::SceneType::SceneGraph)
    return addGraphNode(parentIndex, "PhGraphNode");
  return {};
}

QVariantList
PhOutlinerModel::presetCatalog(const QModelIndex &parentIndex) const {
  PhScene *scene = targetScene(parentIndex);
  PhTypeInfo *base = nullptr;
  if (scene && scene->getSceneType() == PhScene::SceneType::Scene2D)
    base = PhTypeRegistry::getType<PhComponent2d>();
  else if (scene && scene->getSceneType() == PhScene::SceneType::Scene3D)
    base = PhTypeRegistry::getType<PhComponent3d>();
  QVariantList list;
  if (!base)
    return list;
  for (const auto &preset : PhNodePresetRegistry::presets(base)) {
    QVariantMap m;
    m["id"] = QString::fromStdString(preset.componentTypeName);
    m["name"] = QString::fromStdString(preset.displayName);
    m["category"] = QString::fromStdString(preset.category);
    list.append(m);
  }
  return list;
}

QModelIndex PhOutlinerModel::instantiatePreset(const QString &componentTypeName,
                                               const QModelIndex &parentIndex) {
  PhScene *scene = targetScene(parentIndex);
  if (!scene)
    return {};
  auto *typeInfo =
      PhTypeRegistry::getTypeByName(componentTypeName.toStdString());
  if (!typeInfo)
    return {};
  const std::string nodeName =
      typeInfo->hasMetadata("nodePreset")
          ? typeInfo->getMetadata("nodePreset").toString()
          : std::string("Node");

  if (scene->getSceneType() == PhScene::SceneType::Scene2D) {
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
    const QString insertedId = QString::fromStdString(node->getId());
    auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(std::move(node));
    const bool synchronized = runSceneTask(
        scene, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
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

  if (scene->getSceneType() == PhScene::SceneType::Scene3D) {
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
        scene, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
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
  auto *scene = targetScene(parentIndex);
  if (!scene || scene->getSceneType() != PhScene::SceneType::SceneGraph)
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
      scene, [cs = _cs, node = std::move(node)](PhScene &taskScene) mutable {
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

QStringList
PhOutlinerModel::graphNodeCatalog(const QModelIndex &parentIndex) const {
  QStringList out;
  auto *scene = targetScene(parentIndex);
  if (!scene || scene->getSceneType() != PhScene::SceneType::SceneGraph)
    return out;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhGraphNode");
  if (!base)
    return out;
  if (!base->isAbstract() && base->getConstructorCount() > 0)
    out << "PhGraphNode";
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base))
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      out << QString::fromStdString(ti->getName());
  out.removeDuplicates();
  return out;
}

// Drop an asset (or object) onto the active scene's root. The engine's
// PhAssetInstancer decides what the payload becomes (container/mesh/prefab → 3D
// node, texture → 2D sprite, …); this just routes by the active scene kind and
// commits the new node.
QModelIndex PhOutlinerModel::dropItem(const QString &descriptor) {
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid())
    return {};
  PhScene *scene = activeScene();
  if (!scene)
    return {};
  auto *instancer = PhEngine::getInstance().getSubsystem<PhAssetInstancer>();
  if (!instancer)
    return {};
  const PhDropPayload payload = item.toPayload();

  if (scene->getSceneType() == PhScene::SceneType::Scene2D) {
    PhNode2d *node = instancer->instantiate2d(payload);
    if (!node)
      return {};
    const QString insertedId = QString::fromStdString(node->getId());
    const std::string name = node->getName();
    auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(
        std::unique_ptr<PhNode2d>(node));
    const bool synchronized =
        runSceneTask(scene, [cs = _cs, nodeBox, name](PhScene &taskScene) {
          if (taskScene.getSceneType() != PhScene::SceneType::Scene2D)
            return;
          auto *root = static_cast<PhScene2d &>(taskScene).getRootNode();
          if (!root || !*nodeBox)
            return;
          auto *inserted = nodeBox->get();
          if (cs) {
            cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
                root, std::move(*nodeBox), "Add " + name, 0));
          } else {
            root->insertChild(nodeBox->release(), 0);
          }
          if (taskScene.getSceneState() == PhScene::SceneState::Running)
            inserted->start();
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(insertedId);
  }

  PhNode3d *node = instancer->instantiate3d(payload);
  if (!node)
    return {};
  const QString insertedId = QString::fromStdString(node->getId());
  const std::string name = node->getName();
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode3d>>(
      std::unique_ptr<PhNode3d>(node));
  const bool synchronized =
      runSceneTask(scene, [cs = _cs, nodeBox, name](PhScene &taskScene) {
        if (taskScene.getSceneType() != PhScene::SceneType::Scene3D)
          return;
        auto *root = static_cast<PhScene3d &>(taskScene).getRootNode();
        if (!root || !*nodeBox)
          return;
        if (cs) {
          cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
              root, std::move(*nodeBox), "Add " + name, 0));
        } else {
          root->insertChild(nodeBox->release(), 0);
        }
      });
  if (!synchronized)
    return {};
  refresh();
  return indexFromObjectId(insertedId);
}

QString PhOutlinerModel::saveNodeAsPrefab(const QModelIndex &index,
                                          const QString &destFolder) {
  if (destFolder.isEmpty())
    return {};
  auto *item = itemFromIndex(index);
  if (!item || item->objectId.isEmpty())
    return {};
  const std::string sceneId = sceneIdForItem(item);
  if (!sceneById(sceneId))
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
  auto *item = itemFromIndex(index);
  if (!item || item->kind == ItemKind::Scene || item->objectId.isEmpty())
    return;

  // The node is about to be deleted; drop it from the shared selection so no
  // reflector keeps a dangling pointer.
  if (_selection)
    _selection->clear();

  const std::string sceneId = sceneIdForItem(item);
  const std::string objectId = item->objectId.toStdString();
  if (item->kind == ItemKind::Node2d) {
    auto task = [cs = _cs, objectId](PhScene &taskScene) {
      auto *node = findSceneNodeById<PhNode2d>(taskScene, objectId);
      if (!node)
        return;
      if (cs) {
        cs->execute(std::make_unique<PhDeleteNodeCommand<PhNode2d>>(node));
      } else if (auto *parent = node->getParent()) {
        parent->removeChild(node);
        delete node;
      }
    };
    if (auto runtime = runtimeForSceneId(sceneId);
        runtime && runtime->isThreaded()) {
      runSceneTask(sceneId, std::move(task));
      return;
    }
    beginResetModel();
    runSceneTask(sceneId, std::move(task));
    build();
    endResetModel();
    _lastSignature = buildSignature();
    return;
  }
  if (item->kind == ItemKind::Node3d) {
    auto task = [cs = _cs, objectId](PhScene &taskScene) {
      auto *node = findSceneNodeById<PhNode3d>(taskScene, objectId);
      if (!node)
        return;
      if (cs) {
        cs->execute(std::make_unique<PhDeleteNodeCommand<PhNode3d>>(node));
      } else if (auto *parent = node->getParent()) {
        parent->removeChild(node);
        delete node;
      }
    };
    if (auto runtime = runtimeForSceneId(sceneId);
        runtime && runtime->isThreaded()) {
      runSceneTask(sceneId, std::move(task));
      return;
    }
    beginResetModel();
    runSceneTask(sceneId, std::move(task));
    build();
    endResetModel();
    _lastSignature = buildSignature();
    return;
  }
  if (item->kind == ItemKind::GraphNode) {
    auto task = [cs = _cs, objectId](PhScene &taskScene) {
      auto *graph = dynamic_cast<PhGraphScene *>(&taskScene);
      auto *node = graph ? graph->findNode(objectId) : nullptr;
      if (!graph || !node)
        return;
      if (cs)
        cs->execute(std::make_unique<PhRemoveGraphNodeCommand>(graph, node));
      else
        graph->removeNode(node);
    };
    if (auto runtime = runtimeForSceneId(sceneId);
        runtime && runtime->isThreaded()) {
      runSceneTask(sceneId, std::move(task));
      return;
    }
    beginResetModel();
    runSceneTask(sceneId, std::move(task));
    build();
    endResetModel();
    _lastSignature = buildSignature();
  }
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

  for (auto *current = parentItem; current; current = current->parent)
    if (current == sourceItem)
      return {};

  auto rootIdFor = [this, sourceSceneId](ItemKind kind) -> std::string {
    if (auto directory =
            latestObjectDirectoryForScene(sceneById(sourceSceneId))) {
      const bool acceptsRoot =
          (kind == ItemKind::Node3d &&
           directory->rootObjectKind == PhSceneObjectKind::Node3d) ||
          (kind == ItemKind::Node2d &&
           directory->rootObjectKind == PhSceneObjectKind::Node2d);
      if (acceptsRoot)
        return directory->rootObjectId;
    }
    return {};
  };

  auto parentIdFor = [&](ItemKind kind) -> std::string {
    if (parentItem->kind == kind)
      return parentItem->objectId.toStdString();
    if (parentItem->kind == ItemKind::Scene)
      return rootIdFor(kind);
    return {};
  };

  const int visibleRow = std::clamp(row, 0, rowCount(newParentIndex));
  const bool movingToSceneRoot = parentItem->kind == ItemKind::Scene;
  const QString movedId = sourceItem->objectId;
  const std::string nodeId = sourceItem->objectId.toStdString();

  if (sourceItem->kind == ItemKind::Node2d) {
    const std::string newParentId = parentIdFor(ItemKind::Node2d);
    if (newParentId.empty() && !movingToSceneRoot)
      return {};
    const bool synchronized =
        runSceneTask(destSceneId, [cs = _cs, nodeId, newParentId,
                                   visibleRow](PhScene &taskScene) {
          auto *node = findSceneNodeById<PhNode2d>(taskScene, nodeId);
          auto *newParent =
              newParentId.empty()
                  ? static_cast<PhScene2d &>(taskScene).getRootNode()
                  : findSceneNodeById<PhNode2d>(taskScene, newParentId);
          if (!node || !newParent || node == newParent ||
              runtimeIsDescendantOf(newParent, node))
            return;
          const size_t rawIndex =
              runtimeRawInsertIndexForVisibleRow(newParent, visibleRow);
          if (cs)
            cs->execute(std::make_unique<PhMoveNodeCommand<PhNode2d>>(
                node, newParent, rawIndex));
          else
            newParent->insertChild(node, rawIndex);
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(movedId);
  }

  if (sourceItem->kind == ItemKind::Node3d) {
    const std::string newParentId = parentIdFor(ItemKind::Node3d);
    if (newParentId.empty() && !movingToSceneRoot)
      return {};
    const bool synchronized =
        runSceneTask(destSceneId, [cs = _cs, nodeId, newParentId,
                                   visibleRow](PhScene &taskScene) {
          auto *node = findSceneNodeById<PhNode3d>(taskScene, nodeId);
          auto *newParent =
              newParentId.empty()
                  ? static_cast<PhScene3d &>(taskScene).getRootNode()
                  : findSceneNodeById<PhNode3d>(taskScene, newParentId);
          if (!node || !newParent || node == newParent ||
              runtimeIsDescendantOf(newParent, node))
            return;
          const size_t rawIndex =
              runtimeRawInsertIndexForVisibleRow(newParent, visibleRow);
          if (cs)
            cs->execute(std::make_unique<PhMoveNodeCommand<PhNode3d>>(
                node, newParent, rawIndex));
          else
            newParent->insertChild(node, rawIndex);
        });
    if (!synchronized)
      return {};
    refresh();
    return indexFromObjectId(movedId);
  }
  return {};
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
    return sceneById(_activeSceneId) != nullptr;
  if (item->kind == ItemKind::GraphNode)
    return false;
  return item->kind == ItemKind::Scene || item->kind == ItemKind::Node3d ||
         item->kind == ItemKind::Node2d;
}

bool PhOutlinerModel::canDelete(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item && item->kind != ItemKind::Scene;
}

bool PhOutlinerModel::canSavePrefab(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item &&
         (item->kind == ItemKind::Node3d || item->kind == ItemKind::Node2d);
}

bool PhOutlinerModel::isGraphSceneItem(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  auto *scene = sceneForItem(item);
  return item && item->kind == ItemKind::Scene && scene &&
         scene->getSceneType() == PhScene::SceneType::SceneGraph;
}

void PhOutlinerModel::startScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  PhScene *scene = sceneById(sceneId);
  if (!scene)
    return;
  // Stopped -> start; paused -> resume (mirrors the inspector playback bar).
  if (scene->getSceneState() == PhScene::SceneState::Paused) {
    if (auto runtime = runtimeForSceneId(sceneId))
      runtime->resume();
    else
      runSceneTask(sceneId, [](PhScene &s) { s.resume(); });
  } else if (auto runtime = runtimeForSceneId(sceneId)) {
    runtime->start();
  } else {
    runSceneTask(sceneId, [](PhScene &s) { s.start(); });
  }
  refresh();
}

void PhOutlinerModel::stopScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!sceneById(sceneId))
    return;
  if (auto runtime = runtimeForSceneId(sceneId))
    runtime->stop();
  else
    runSceneTask(sceneId, [](PhScene &s) { s.stop(); });
  refresh();
}

void PhOutlinerModel::pauseScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  PhScene *scene = sceneById(sceneId);
  if (!scene)
    return;
  const auto state = scene->getSceneState();
  if (state == PhScene::SceneState::Running) {
    if (auto runtime = runtimeForSceneId(sceneId))
      runtime->pause();
    else
      runSceneTask(sceneId, [](PhScene &s) { s.pause(); });
  } else if (state == PhScene::SceneState::Paused) {
    if (auto runtime = runtimeForSceneId(sceneId))
      runtime->resume();
    else
      runSceneTask(sceneId, [](PhScene &s) { s.resume(); });
  }
  refresh();
}

void PhOutlinerModel::stepScene(const QModelIndex &index) {
  const std::string sceneId = targetSceneId(index);
  if (!sceneById(sceneId))
    return;
  runSceneTask(sceneId, [](PhScene &s) { s.step(); });
  refresh();
}

QString PhOutlinerModel::stableKey(const QModelIndex &index) const {
  auto *item = itemFromIndex(index);
  return item ? item->key : QString{};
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

void PhOutlinerModel::selectItem(const QModelIndex &index) {
  if (!_selection)
    return;
  auto *item = itemFromIndex(index);
  if (!item) {
    _selection->clear();
    return;
  }
  const std::string sceneId = item->sceneId;
  switch (item->kind) {
  case ItemKind::Scene:
    _selection->selectSceneId(sceneId);
    break;
  case ItemKind::Node3d:
  case ItemKind::Node2d:
  case ItemKind::GraphNode: {
    if (sceneId.empty() || item->objectId.isEmpty())
      return;
    const auto kind =
        item->kind == ItemKind::Node3d   ? PhSelectionModel::Kind::Node3d
        : item->kind == ItemKind::Node2d ? PhSelectionModel::Kind::Node2d
                                         : PhSelectionModel::Kind::GraphNode;
    const std::string objectId = item->objectId.toStdString();
    if (!_selection->selectObjectId(kind, objectId, sceneId))
      _selection->selectSceneId(sceneId);
    break;
  }
  }
}

void PhOutlinerModel::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  if (selection.kind == PhSelectionModel::Kind::None) {
    emit externalSelectionRequested({});
    return;
  }
  QModelIndex idx =
      selection.kind == PhSelectionModel::Kind::Scene
          ? indexFromSceneId(selection.sceneId)
          : indexFromObjectId(QString::fromStdString(selection.objectId));
  if (!idx.isValid()) {
    // The item may not be built yet (scene just opened); rebuild and retry.
    refresh();
    idx = selection.kind == PhSelectionModel::Kind::Scene
              ? indexFromSceneId(selection.sceneId)
              : indexFromObjectId(QString::fromStdString(selection.objectId));
  }
  auto *item = itemFromIndex(idx);
  if (!item)
    return;
  // Expand ancestors so the row is present in the flattened view before the
  // panel searches for it by stable key.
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
      for (const QVariant &v : presets) {
        const QVariantMap m = v.toMap();
        const QString id = m.value("id").toString();
        add->addAction(m.value("name").toString(), this, [this, id, index] {
          emit requestCreatePreset(id, index);
        });
      }
    }

    const QStringList graphNodes = graphNodeCatalog(index);
    if (!graphNodes.isEmpty()) {
      add->addSeparator();
      for (const QString &type : graphNodes)
        add->addAction(type, this, [this, type, index] {
          emit requestCreateGraphNode(type, index);
        });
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

  if (canDelete(index)) {
    menu.addAction(tr("Delete"), this,
                   [this, index] { emit requestDelete(index); });
  }
  if (canSavePrefab(index))
    menu.addAction(tr("Save as Prefab"), this,
                   [this, index] { emit requestSavePrefab(index); });

  if (isScene) {
    if (!menu.isEmpty())
      menu.addSeparator();
    menu.addAction(tr("Close Scene"), this, [this, path = item->sceneName] {
      emit requestCloseScene(path);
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

PhScene *PhOutlinerModel::sceneById(const std::string &sceneId) const {
  if (!_ss || sceneId.empty())
    return nullptr;
  return _ss->findSceneById(sceneId);
}

PhScene *PhOutlinerModel::sceneForItem(const Item *item) const {
  if (!item || !_ss)
    return nullptr;
  if (auto *scene = sceneById(sceneIdForItem(item)))
    return scene;
  if (!item->sceneName.isEmpty())
    if (auto *scene = _ss->getScene(item->sceneName.toStdString()))
      return scene;
  return nullptr;
}

PhScene *PhOutlinerModel::targetScene(const QModelIndex &index) const {
  if (auto *scene = sceneById(targetSceneId(index)))
    return scene;
  if (auto *item = itemFromIndex(index))
    return sceneForItem(item);
  return activeScene();
}

std::shared_ptr<PhSceneRuntime>
PhOutlinerModel::runtimeForSceneId(const std::string &sceneId) const {
  return _ss ? _ss->getRuntimeForScene(sceneById(sceneId)) : nullptr;
}

std::shared_ptr<PhSceneRuntime>
PhOutlinerModel::runtimeForScene(PhScene *scene) const {
  return _ss ? _ss->getRuntimeForScene(scene) : nullptr;
}

bool PhOutlinerModel::runSceneTask(const std::string &sceneId,
                                   std::function<void(PhScene &)> task,
                                   bool refreshWhenThreaded) {
  return runSceneTask(sceneById(sceneId), std::move(task), refreshWhenThreaded);
}

bool PhOutlinerModel::runSceneTask(PhScene *scene,
                                   std::function<void(PhScene &)> task,
                                   bool refreshWhenThreaded) {
  if (!scene || !task)
    return false;

  if (auto runtime = runtimeForScene(scene)) {
    if (runtime->isThreaded()) {
      QPointer<PhOutlinerModel> guard(this);
      runtime->postTask([guard, task = std::move(task),
                         refreshWhenThreaded](PhScene &taskScene) {
        task(taskScene);
        if (refreshWhenThreaded && guard)
          QMetaObject::invokeMethod(guard, &PhOutlinerModel::refresh,
                                    Qt::QueuedConnection);
      });
      return false;
    }
    runtime->postTask(std::move(task));
    runtime->tick();
    return true;
  }

  task(*scene);
  return true;
}

PhScene *PhOutlinerModel::activeScene() const {
  if (!_ss)
    return nullptr;
  if (!_activeSceneId.empty())
    if (auto *scene = _ss->findSceneById(_activeSceneId))
      return scene;
  if (_activeSceneName.isEmpty())
    return nullptr;
  return _ss->getScene(_activeSceneName.toStdString());
}

std::string PhOutlinerModel::sceneIdForName(const QString &name) const {
  if (!_ss || name.isEmpty())
    return {};
  if (auto *scene = _ss->getScene(name.toStdString()))
    return scene->getId();
  return {};
}

bool PhOutlinerModel::acceptsScene(const QString &name, PhScene *scene) const {
  if (!scene)
    return false;
  switch (_sceneFilter) {
  case SceneFilter::AllScenes:
  case SceneFilter::BoundToSelection:
    return true;
  case SceneFilter::ObjectScenes:
    return scene->getSceneType() == PhScene::SceneType::Scene2D ||
           scene->getSceneType() == PhScene::SceneType::Scene3D;
  case SceneFilter::GraphScenes:
    return scene->getSceneType() == PhScene::SceneType::SceneGraph;
  case SceneFilter::ActiveScene:
    return !_activeSceneId.empty() ? scene->getId() == _activeSceneId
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

std::vector<std::string> PhOutlinerModel::orderedSceneNames() const {
  std::vector<std::string> names =
      _ss ? _ss->getSceneNames() : std::vector<std::string>{};
  std::sort(names.begin(), names.end()); // base order: alphabetical
  if (_sceneOrderProvider) {
    // Stable ordering (e.g. viewport-tab order): known scenes follow the
    // provider's order; unknown ones keep their alphabetical tail.
    const std::vector<std::string> order = _sceneOrderProvider();
    std::stable_sort(names.begin(), names.end(),
                     [&order](const std::string &a, const std::string &b) {
                       const auto ia = std::find(order.begin(), order.end(), a);
                       const auto ib = std::find(order.begin(), order.end(), b);
                       return ia < ib; // both-missing (end==end) keeps a<b tail
                     });
  }
  return names;
}

void PhOutlinerModel::build() {
  _items.clear();
  _roots.clear();
  if (!_ss)
    return;
  std::vector<std::string> names = orderedSceneNames();
  for (const auto &rawName : names) {
    QString name = QString::fromStdString(rawName);
    PhScene *scene = _ss->getScene(rawName);
    if (!acceptsScene(name, scene))
      continue;
    auto directory = latestObjectDirectoryForScene(scene);
    const bool runtimeOwned = runtimeForScene(scene) != nullptr;
    Item *sceneItem = appendScene(name, scene);
    if (!buildDirectoryTree(sceneItem, directory.get()) && !runtimeOwned) {
      if (auto *root = rootNode3d(scene)) {
        appendNode3dChildren(sceneItem, root, directory.get());
      } else if (auto *root2d = rootNode2d(scene)) {
        appendNode2dChildren(sceneItem, root2d, directory.get());
      } else if (auto *graph = graphScene(scene)) {
        appendGraphNodes(sceneItem, graph, directory.get());
      }
    }
    if (!itemMatchesSearch(sceneItem) && sceneItem->children.empty()) {
      _roots.pop_back();
      _items.pop_back();
    }
  }
}

std::vector<QString> PhOutlinerModel::buildSignature() const {
  std::vector<QString> signature;
  auto walk = [&signature](const auto &self, const Item *item) -> void {
    signature.push_back(item->key);
    for (auto *child : item->children)
      self(self, child);
  };
  for (auto *root : _roots)
    walk(walk, root);
  return signature;
}

std::vector<QString> PhOutlinerModel::buildLiveSignature() const {
  std::vector<QString> signature;
  if (!_ss)
    return signature;

  auto append = [this, &signature](const Item &item) {
    signature.push_back(stableKeyForItem(&item));
  };

  auto walkNode3d = [&](const auto &self, PhNode3d *node,
                        const Item &parentItem,
                        const PhSceneObjectDirectory *directory) -> bool {
    bool acceptedAny = false;
    for (size_t i = 0; node && i < node->getChildCount(); ++i) {
      auto *child = node->getChild(i);
      if (!isVisibleNode(child))
        continue;
      Item item;
      item.kind = ItemKind::Node3d;
      item.sceneName = parentItem.sceneName;
      item.sceneId = parentItem.sceneId;
      item.objectId = QString::fromStdString(child->getId());
      item.displayName = QString::fromStdString(child->getName());
      item.objectType = objectTypeName(child);
      item.sceneType = parentItem.sceneType;
      item.sceneState = parentItem.sceneState;
      item.tag = QString::fromStdString(child->getTag());
      item.active = child->isActive();
      applyObjectDirectory(&item, directory);
      const size_t before = signature.size();
      append(item);
      const bool acceptedChild = self(self, child, item, directory);
      if (!itemMatchesSearch(&item) && !acceptedChild) {
        signature.resize(before);
        continue;
      }
      acceptedAny = true;
    }
    return acceptedAny;
  };

  auto walkNode2d = [&](const auto &self, PhNode2d *node,
                        const Item &parentItem,
                        const PhSceneObjectDirectory *directory) -> bool {
    bool acceptedAny = false;
    for (size_t i = 0; node && i < node->getChildCount(); ++i) {
      auto *child = node->getChild(i);
      if (!isVisibleNode2d(child))
        continue;
      Item item;
      item.kind = ItemKind::Node2d;
      item.sceneName = parentItem.sceneName;
      item.sceneId = parentItem.sceneId;
      item.objectId = QString::fromStdString(child->getId());
      item.displayName = QString::fromStdString(child->getName());
      item.objectType = objectTypeName(child);
      item.sceneType = parentItem.sceneType;
      item.sceneState = parentItem.sceneState;
      item.tag = QString::fromStdString(child->getTag());
      item.active = child->isActive();
      applyObjectDirectory(&item, directory);
      const size_t before = signature.size();
      append(item);
      const bool acceptedChild = self(self, child, item, directory);
      if (!itemMatchesSearch(&item) && !acceptedChild) {
        signature.resize(before);
        continue;
      }
      acceptedAny = true;
    }
    return acceptedAny;
  };

  std::vector<std::string> names = orderedSceneNames();
  for (const auto &rawName : names) {
    const QString name = QString::fromStdString(rawName);
    PhScene *scene = _ss->getScene(rawName);
    if (!acceptsScene(name, scene))
      continue;

    Item sceneItem;
    sceneItem.kind = ItemKind::Scene;
    sceneItem.sceneName = name;
    sceneItem.sceneId = scene ? scene->getId() : std::string{};
    sceneItem.displayName = QFileInfo(name).completeBaseName().isEmpty()
                                ? name
                                : QFileInfo(name).completeBaseName();
    sceneItem.objectType = sceneTypeName(scene);
    sceneItem.sceneType = sceneItem.objectType;
    sceneItem.sceneState = sceneStateName(scene);
    const size_t before = signature.size();
    append(sceneItem);
    bool acceptedChild = false;
    auto directory = latestObjectDirectoryForScene(scene);
    const bool runtimeOwned = runtimeForScene(scene) != nullptr;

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
        const size_t childBefore = signature.size();
        append(item);
        const bool acceptedChild = kind == ItemKind::GraphNode
                                       ? false
                                       : self(self, entry->id, kind, item);
        if (!itemMatchesSearch(&item) && !acceptedChild) {
          signature.resize(childBefore);
          continue;
        }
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
    } else if (!runtimeOwned && (rootNode3d(scene) != nullptr)) {
      auto *root = rootNode3d(scene);
      acceptedChild = walkNode3d(walkNode3d, root, sceneItem, directory.get());
    } else if (!runtimeOwned && (rootNode2d(scene) != nullptr)) {
      auto *root2d = rootNode2d(scene);
      acceptedChild =
          walkNode2d(walkNode2d, root2d, sceneItem, directory.get());
    } else if (!runtimeOwned && (graphScene(scene) != nullptr)) {
      auto *graph = graphScene(scene);
      for (auto *node : graph->getNodes()) {
        Item item;
        item.kind = ItemKind::GraphNode;
        item.sceneName = name;
        item.sceneId = scene ? scene->getId() : std::string{};
        item.objectId = QString::fromStdString(node->getId());
        item.displayName = QString::fromStdString(node->getName());
        item.objectType = objectTypeName(node);
        item.sceneType = sceneItem.sceneType;
        item.sceneState = sceneItem.sceneState;
        applyObjectDirectory(&item, directory.get());
        if (!itemMatchesSearch(&item))
          continue;
        append(item);
        acceptedChild = true;
      }
    }

    if (!itemMatchesSearch(&sceneItem) && !acceptedChild)
      signature.resize(before);
  }
  return signature;
}

std::shared_ptr<const PhSceneObjectDirectory>
PhOutlinerModel::latestObjectDirectoryForScene(PhScene *scene) const {
  if (auto runtime = runtimeForScene(scene))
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
}

void PhOutlinerModel::refreshItemDirectory() {
  std::unordered_map<PhScene *, std::shared_ptr<const PhSceneObjectDirectory>>
      directories;

  for (auto &owned : _items) {
    Item *item = owned.get();
    if (!item)
      continue;

    PhScene *scene = sceneForItem(item);
    item->sceneType = sceneTypeName(scene);
    item->sceneState = sceneStateName(scene);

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

    auto directoryIt = directories.find(scene);
    if (directoryIt == directories.end()) {
      auto directory = latestObjectDirectoryForScene(scene);
      directoryIt = directories.emplace(scene, std::move(directory)).first;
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
                        EditableRole, StableKeyRole});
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

PhOutlinerModel::Item *PhOutlinerModel::appendScene(const QString &name,
                                                    PhScene *scene) {
  auto item = std::make_unique<Item>();
  item->kind = ItemKind::Scene;
  item->sceneName = name;
  item->displayName = QFileInfo(name).completeBaseName().isEmpty()
                          ? name
                          : QFileInfo(name).completeBaseName();
  item->objectType = sceneTypeName(scene);
  item->sceneType = item->objectType;
  item->sceneState = sceneStateName(scene);
  item->sceneId = scene ? scene->getId() : std::string{};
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
    if (kind != ItemKind::GraphNode)
      appendDirectoryChildren(raw, directory, entry->id, kind);
    if (itemMatchesSearch(raw) || !raw->children.empty())
      parent->children.push_back(raw);
  }
  return true;
}

void PhOutlinerModel::appendNode3dChildren(
    Item *parent, PhNode3d *node, const PhSceneObjectDirectory *directory) {
  for (size_t i = 0; node && i < node->getChildCount(); ++i) {
    auto *child = node->getChild(i);
    if (!isVisibleNode(child))
      continue;
    auto item = std::make_unique<Item>();
    item->kind = ItemKind::Node3d;
    item->sceneName = parent->sceneName;
    item->objectId = QString::fromStdString(child->getId());
    item->displayName = QString::fromStdString(child->getName());
    item->objectType = objectTypeName(child);
    item->sceneType = parent->sceneType;
    item->sceneState = parent->sceneState;
    item->tag = QString::fromStdString(child->getTag());
    item->active = child->isActive();
    item->sceneId = parent->sceneId;
    item->parent = parent;
    applyObjectDirectory(item.get(), directory);
    Item *raw = appendItem(std::move(item));
    appendNode3dChildren(raw, child, directory);
    if (itemMatchesSearch(raw) || !raw->children.empty())
      parent->children.push_back(raw);
  }
}

void PhOutlinerModel::appendNode2dChildren(
    Item *parent, PhNode2d *node, const PhSceneObjectDirectory *directory) {
  for (size_t i = 0; node && i < node->getChildCount(); ++i) {
    auto *child = node->getChild(i);
    if (!isVisibleNode2d(child))
      continue;
    auto item = std::make_unique<Item>();
    item->kind = ItemKind::Node2d;
    item->sceneName = parent->sceneName;
    item->objectId = QString::fromStdString(child->getId());
    item->displayName = QString::fromStdString(child->getName());
    item->objectType = objectTypeName(child);
    item->sceneType = parent->sceneType;
    item->sceneState = parent->sceneState;
    item->tag = QString::fromStdString(child->getTag());
    item->active = child->isActive();
    item->sceneId = parent->sceneId;
    item->parent = parent;
    applyObjectDirectory(item.get(), directory);
    Item *raw = appendItem(std::move(item));
    appendNode2dChildren(raw, child, directory);
    if (itemMatchesSearch(raw) || !raw->children.empty())
      parent->children.push_back(raw);
  }
}

void PhOutlinerModel::appendGraphNodes(
    Item *parent, PhGraphScene *scene,
    const PhSceneObjectDirectory *directory) {
  for (auto *node : scene->getNodes()) {
    auto item = std::make_unique<Item>();
    item->kind = ItemKind::GraphNode;
    item->sceneName = parent->sceneName;
    item->objectId = QString::fromStdString(node->getId());
    item->displayName = QString::fromStdString(node->getName());
    item->objectType = objectTypeName(node);
    item->sceneType = parent->sceneType;
    item->sceneState = parent->sceneState;
    item->sceneId = parent->sceneId;
    item->parent = parent;
    applyObjectDirectory(item.get(), directory);
    Item *raw = appendItem(std::move(item));
    if (itemMatchesSearch(raw))
      parent->children.push_back(raw);
  }
}

bool PhOutlinerModel::isVisibleNode(PhNode3d *node) const {
  return node && !node->hasFlag(PhNodeFlag::HiddenInHierarchy);
}

bool PhOutlinerModel::isVisibleNode2d(PhNode2d *node) const {
  return node && !node->hasFlag(PhNode2dFlag::HiddenInHierarchy);
}

PhNode3d *PhOutlinerModel::rootNode3d(PhScene *scene) const {
  return scene && scene->getSceneType() == PhScene::SceneType::Scene3D
             ? static_cast<PhScene3d *>(scene)->getRootNode()
             : nullptr;
}

PhNode2d *PhOutlinerModel::rootNode2d(PhScene *scene) const {
  return scene && scene->getSceneType() == PhScene::SceneType::Scene2D
             ? static_cast<PhScene2d *>(scene)->getRootNode()
             : nullptr;
}

PhGraphScene *PhOutlinerModel::graphScene(PhScene *scene) const {
  return scene && scene->getSceneType() == PhScene::SceneType::SceneGraph
             ? static_cast<PhGraphScene *>(scene)
             : nullptr;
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

QModelIndex PhOutlinerModel::addNode3d(PhScene *scene,
                                       const std::string &parentId,
                                       const QString &name) {
  const std::string nodeName = name.toStdString();
  auto node = std::make_unique<PhNode3d>(nodeName);
  const QString insertedId = QString::fromStdString(node->getId());
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode3d>>(std::move(node));
  // New nodes go to the top of their parent's children (index 0).
  const bool synchronized =
      runSceneTask(scene, [cs = _cs, parentId, nodeBox,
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

QModelIndex PhOutlinerModel::addNode2d(PhScene *scene,
                                       const std::string &parentId,
                                       const QString &name) {
  const std::string nodeName = name.toStdString();
  auto node = std::make_unique<PhNode2d>(nodeName);
  const QString insertedId = QString::fromStdString(node->getId());
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(std::move(node));
  // New nodes go to the top of their parent's children (index 0).
  const bool synchronized = runSceneTask(
      scene, [cs = _cs, parentId, nodeBox, nodeName](PhScene &taskScene) {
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
