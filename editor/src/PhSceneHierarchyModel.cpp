#include "PhSceneHierarchyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponent3d.hpp>
#include <PhCreateNodeCommand.hpp>
#include <PhDeleteNodeCommand.hpp>
#include <PhEngine.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhInstantiateNodePresetCommand.hpp>
#include <PhFile.hpp>
#include <PhImage.hpp>
#include <PhImageTexture.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhMoveNodeCommand.hpp>
#include <PhNode3d.hpp>
#include <PhNodePreset.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhSetPropertyCommand.hpp>
#include <PhSpriteRendererComponent2d.hpp>
#include <PhTexture.hpp>
#include <PhWebCamTexture.hpp>
#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <functional>

namespace {
// Set a reflected node property through the command system when available.
void phSetNodeProperty(PhCommandServer *cs, PhObject *target, std::string name,
                       PhVariant value) {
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
} // namespace

PhSceneHierarchyModel::PhSceneHierarchyModel(QObject *parent)
    : QAbstractItemModel(parent) {}

PhScene3d *PhSceneHierarchyModel::scene() const { return _scene; }

void PhSceneHierarchyModel::setScene(PhScene3d *scene) {
  if (_scene == scene && !_is2d)
    return;
  beginResetModel();
  _scene = scene;
  _scene2d = nullptr;
  _is2d = false;
  endResetModel();
  _lastSignature.clear();
  buildVisibleSignature(_lastSignature);
  emit sceneChanged();
}

void PhSceneHierarchyModel::setScene2d(PhScene2d *scene) {
  if (_scene2d == scene && _is2d)
    return;
  beginResetModel();
  _scene = nullptr;
  _scene2d = scene;
  _is2d = true;
  endResetModel();
  _lastSignature.clear();
  buildVisibleSignature(_lastSignature);
  emit sceneChanged();
}

void PhSceneHierarchyModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhSceneHierarchyModel::setResourceServer(PhResourceServer *rs) {
  _rs = rs;
}
void PhSceneHierarchyModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);

  _cs = cs;
  _historyCallbackId = 0;

  if (_cs) {
    QPointer<PhSceneHierarchyModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      // 2D structural edits go through direct model signals, never the command
      // server; its history only holds transform commands that don't affect the
      // tree. Resetting on those would needlessly collapse the TreeView.
      if (guard && !guard->_is2d)
        QMetaObject::invokeMethod(guard, &PhSceneHierarchyModel::refresh,
                                  Qt::QueuedConnection);
    });
  }
}

PhNode3d *PhSceneHierarchyModel::rootNode() const {
  return _scene ? _scene->getRootNode() : nullptr;
}

// ---- 2D helpers ----

PhNode2d *PhSceneHierarchyModel::rootNode2d() const {
  return _scene2d ? _scene2d->getRootNode() : nullptr;
}

PhNode2d *
PhSceneHierarchyModel::nodeFromIndex2d(const QModelIndex &index) const {
  if (!index.isValid())
    return rootNode2d();
  if (index.model() != this)
    return nullptr;
  auto *node = static_cast<PhNode2d *>(index.internalPointer());
  return isVisibleNode2d(node) ? node : nullptr;
}

QModelIndex PhSceneHierarchyModel::indexFromNode2d(PhNode2d *node) const {
  if (!node || node == rootNode2d() || !isVisibleNode2d(node))
    return {};
  auto *parentNode = node->getParent();
  if (!parentNode)
    return {};
  const int row = rowOfChild2d(parentNode, node);
  return row >= 0 ? createIndex(row, 0, node) : QModelIndex{};
}

bool PhSceneHierarchyModel::isVisibleNode2d(PhNode2d *node) const {
  return node && !node->hasFlag(PhNode2dFlag::HiddenInHierarchy);
}

bool PhSceneHierarchyModel::isDescendantOf2d(PhNode2d *node,
                                             PhNode2d *ancestor) const {
  for (auto *current = node; current; current = current->getParent()) {
    if (current == ancestor)
      return true;
  }
  return false;
}

int PhSceneHierarchyModel::rowOfChild2d(PhNode2d *parent,
                                        PhNode2d *child) const {
  if (!parent || !child)
    return -1;
  int row = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *c = parent->getChild(i);
    if (!isVisibleNode2d(c))
      continue;
    if (c == child)
      return row;
    ++row;
  }
  return -1;
}

int PhSceneHierarchyModel::visibleChildCount2d(PhNode2d *parent) const {
  if (!parent)
    return 0;
  int count = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i)
    if (isVisibleNode2d(parent->getChild(i)))
      ++count;
  return count;
}

PhNode2d *PhSceneHierarchyModel::visibleChildAt2d(PhNode2d *parent,
                                                  int row) const {
  if (!parent || row < 0)
    return nullptr;
  int visRow = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *c = parent->getChild(i);
    if (!isVisibleNode2d(c))
      continue;
    if (visRow == row)
      return c;
    ++visRow;
  }
  return nullptr;
}

size_t PhSceneHierarchyModel::rawInsertIndexForVisibleRow2d(PhNode2d *parent,
                                                            int row) const {
  if (!parent || row < 0)
    return 0;
  int visRow = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    if (!isVisibleNode2d(parent->getChild(i)))
      continue;
    if (visRow == row)
      return i;
    ++visRow;
  }
  return parent->getChildCount();
}

PhNode3d *PhSceneHierarchyModel::nodeFromIndex(const QModelIndex &index) const {
  if (!index.isValid())
    return rootNode();
  if (index.model() != this)
    return nullptr;

  auto *node = static_cast<PhNode3d *>(index.internalPointer());
  return isVisibleNode(node) ? node : nullptr;
}

QModelIndex PhSceneHierarchyModel::indexFromNode(PhNode3d *node) const {
  if (!node || node == rootNode() || !isVisibleNode(node))
    return {};

  auto *parentNode = node->getParent();
  if (!parentNode)
    return {};

  const int row = rowOfChild(parentNode, node);
  if (row >= 0)
    return createIndex(row, 0, node);

  return {};
}

bool PhSceneHierarchyModel::isDescendantOf(PhNode3d *node,
                                           PhNode3d *ancestor) const {
  for (auto *current = node; current; current = current->getParent()) {
    if (current == ancestor)
      return true;
  }
  return false;
}

int PhSceneHierarchyModel::rowOfChild(PhNode3d *parent, PhNode3d *child) const {
  if (!parent || !child)
    return -1;

  int row = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *candidate = parent->getChild(i);
    if (!isVisibleNode(candidate))
      continue;

    if (candidate == child)
      return row;
    ++row;
  }

  return -1;
}

bool PhSceneHierarchyModel::isVisibleNode(PhNode3d *node) const {
  return node && !node->hasFlag(PhNodeFlag::HiddenInHierarchy);
}

int PhSceneHierarchyModel::visibleChildCount(PhNode3d *parent) const {
  if (!parent)
    return 0;

  int count = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i)
    if (isVisibleNode(parent->getChild(i)))
      ++count;

  return count;
}

PhNode3d *PhSceneHierarchyModel::visibleChildAt(PhNode3d *parent,
                                                int row) const {
  if (!parent || row < 0)
    return nullptr;

  int visibleRow = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *child = parent->getChild(i);
    if (!isVisibleNode(child))
      continue;

    if (visibleRow == row)
      return child;
    ++visibleRow;
  }

  return nullptr;
}

size_t PhSceneHierarchyModel::rawInsertIndexForVisibleRow(PhNode3d *parent,
                                                          int row) const {
  if (!parent || row < 0)
    return 0;

  int visibleRow = 0;
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *child = parent->getChild(i);
    if (!isVisibleNode(child))
      continue;

    if (visibleRow == row)
      return i;
    ++visibleRow;
  }

  return parent->getChildCount();
}

QModelIndex PhSceneHierarchyModel::index(int row, int column,
                                         const QModelIndex &parent) const {
  if (column != 0)
    return {};
  if (_is2d) {
    if (!_scene2d)
      return {};
    PhNode2d *parentNode = nodeFromIndex2d(parent);
    if (!parentNode || row < 0)
      return {};
    auto *child = visibleChildAt2d(parentNode, row);
    return child ? createIndex(row, 0, child) : QModelIndex{};
  }
  if (!_scene)
    return {};
  PhNode3d *parentNode = nodeFromIndex(parent);
  if (!parentNode || row < 0)
    return {};
  auto *child = visibleChildAt(parentNode, row);
  return child ? createIndex(row, 0, child) : QModelIndex{};
}

QModelIndex PhSceneHierarchyModel::parent(const QModelIndex &child) const {
  if (!child.isValid())
    return {};
  if (_is2d) {
    auto *node = nodeFromIndex2d(child);
    if (!node)
      return {};
    PhNode2d *parentNode = node->getParent();
    if (!parentNode || parentNode == rootNode2d())
      return {};
    PhNode2d *grandParent = parentNode->getParent();
    if (!grandParent)
      return {};
    const int row = rowOfChild2d(grandParent, parentNode);
    return row >= 0 ? createIndex(row, 0, parentNode) : QModelIndex{};
  }
  auto *node = nodeFromIndex(child);
  if (!node)
    return {};
  PhNode3d *parentNode = node->getParent();
  if (!parentNode || parentNode == rootNode())
    return {};
  PhNode3d *grandParent = parentNode->getParent();
  if (!grandParent)
    return {};

  const int row = rowOfChild(grandParent, parentNode);
  return row >= 0 ? createIndex(row, 0, parentNode) : QModelIndex{};
}

int PhSceneHierarchyModel::rowCount(const QModelIndex &parent) const {
  if (_is2d) {
    if (!_scene2d)
      return 0;
    return visibleChildCount2d(nodeFromIndex2d(parent));
  }
  if (!_scene)
    return 0;
  auto *node = nodeFromIndex(parent);
  return visibleChildCount(node);
}

int PhSceneHierarchyModel::columnCount(const QModelIndex &) const { return 1; }

QVariant PhSceneHierarchyModel::data(const QModelIndex &index, int role) const {
  if (_is2d) {
    auto *node = nodeFromIndex2d(index);
    if (!node)
      return {};
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
      return QString::fromStdString(node->getName());
    case ActiveRole:
      return node->isActive();
    case TagRole:
      return QString::fromStdString(node->getTag());
    case TypeRole:
      return QString("node2d");
    default:
      return {};
    }
  }
  auto *node = nodeFromIndex(index);
  if (!node)
    return {};
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:
    return QString::fromStdString(node->getName());
  case ActiveRole:
    return node->isActive();
  case TagRole:
    return QString::fromStdString(node->getTag());
  case TypeRole:
    return QString("node");
  default:
    return {};
  }
}

bool PhSceneHierarchyModel::setData(const QModelIndex &index,
                                    const QVariant &value, int role) {
  PhObject *node =
      _is2d ? static_cast<PhObject *>(nodeFromIndex2d(index))
            : static_cast<PhObject *>(nodeFromIndex(index));
  if (!node)
    return false;

  if (role == Qt::EditRole || role == NameRole) {
    phSetNodeProperty(_cs, node, "name",
                      PhVariant(value.toString().toStdString()));
    emit dataChanged(index, index, {role, Qt::DisplayRole});
    return true;
  }
  if (role == ActiveRole) {
    phSetNodeProperty(_cs, node, "active", PhVariant(value.toBool()));
    emit dataChanged(index, index, {role});
    return true;
  }
  return false;
}

Qt::ItemFlags PhSceneHierarchyModel::flags(const QModelIndex &index) const {
  if (!index.isValid())
    return Qt::NoItemFlags;
  return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
}

QHash<int, QByteArray> PhSceneHierarchyModel::roleNames() const {
  return {
      {Qt::DisplayRole, "display"}, {NameRole, "nodeName"},
      {ActiveRole, "active"},       {TagRole, "tag"},
      {TypeRole, "nodeType"},
  };
}

QModelIndex PhSceneHierarchyModel::addNode(const QModelIndex &parentIndex,
                                           const QString &name) {
  if (_is2d) {
    PhNode2d *parentNode = nodeFromIndex2d(parentIndex);
    if (!parentNode)
      parentNode = rootNode2d();
    if (!parentNode)
      return {};
    int row = visibleChildCount2d(parentNode);
    const QModelIndex parentIdx =
        (parentNode == rootNode2d()) ? QModelIndex{} : parentIndex;
    beginInsertRows(parentIdx, row, row);
    if (_cs) {
      _cs->execute(std::make_unique<PhCreateNodeCommand<PhNode2d>>(
          parentNode, name.toStdString()));
    } else {
      parentNode->addChild(new PhNode2d(name.toStdString()));
    }
    endInsertRows();
    auto *newNode = visibleChildAt2d(parentNode, row);
    if (newNode && _scene2d &&
        _scene2d->getSceneState() == PhScene::SceneState::Running)
      newNode->start();
    return newNode ? createIndex(row, 0, newNode) : QModelIndex{};
  }

  PhNode3d *parentNode = nodeFromIndex(parentIndex);
  if (!parentNode)
    return {};

  int row = visibleChildCount(parentNode);
  beginInsertRows(parentIndex, row, row);

  if (_cs) {
    _cs->execute(std::make_unique<PhCreateNodeCommand<PhNode3d>>(
        parentNode, name.toStdString()));
  } else {
    parentNode->addChild(new PhNode3d(name.toStdString()));
  }

  endInsertRows();

  auto *newNode = visibleChildAt(parentNode, row);
  return newNode ? createIndex(row, 0, newNode) : QModelIndex{};
}

QVariantList PhSceneHierarchyModel::presetCatalog() const {
  auto *base = _is2d ? PhTypeRegistry::getType<PhComponent2d>()
                     : PhTypeRegistry::getType<PhComponent3d>();
  QVariantList list;
  for (const auto &preset : PhNodePresetRegistry::presets(base)) {
    QVariantMap m;
    m["id"] = QString::fromStdString(preset.componentTypeName);
    m["name"] = QString::fromStdString(preset.displayName);
    m["category"] = QString::fromStdString(preset.category);
    list.append(m);
  }
  return list;
}

QModelIndex
PhSceneHierarchyModel::instantiatePreset(const QString &componentTypeName,
                                         const QModelIndex &parentIndex) {
  auto *typeInfo =
      PhTypeRegistry::getTypeByName(componentTypeName.toStdString());
  if (!typeInfo)
    return {};
  const std::string nodeName =
      typeInfo->hasMetadata("nodePreset")
          ? typeInfo->getMetadata("nodePreset").toString()
          : std::string("Node");

  if (_is2d) {
    PhNode2d *parentNode = nodeFromIndex2d(parentIndex);
    if (!parentNode)
      parentNode = rootNode2d();
    if (!parentNode)
      return {};
    auto component = phCreateComponentInstance<PhComponent2d>(
        componentTypeName.toStdString());
    if (!component)
      return {};

    int row = visibleChildCount2d(parentNode);
    const QModelIndex parentIdx =
        (parentNode == rootNode2d()) ? QModelIndex{} : parentIndex;
    beginInsertRows(parentIdx, row, row);
    if (_cs) {
      _cs->execute(std::make_unique<PhInstantiateNodePresetCommand<PhNode2d>>(
          parentNode, nodeName, component, "Create " + nodeName));
    } else {
      auto *node = new PhNode2d(nodeName);
      parentNode->addChild(node);
      node->addComponent(component);
    }
    endInsertRows();

    auto *newNode = visibleChildAt2d(parentNode, row);
    // Place new top-level nodes at the canvas center so they are visible
    // instead of sitting in the bottom-left corner at the origin.
    if (newNode && parentNode == rootNode2d() && _scene2d)
      newNode->setPosition(
          PhVector2f(_scene2d->getCanvasWidth() * 0.5f,
                     _scene2d->getCanvasHeight() * 0.5f));
    auto index = newNode ? createIndex(row, 0, newNode) : QModelIndex{};
    if (newNode && _scene2d &&
        _scene2d->getSceneState() == PhScene::SceneState::Running)
      newNode->start();
    emit nodeSelected2d(static_cast<PhNode2d *>(newNode));
    return index;
  }

  PhNode3d *parentNode = nodeFromIndex(parentIndex);
  if (!parentNode)
    return {};
  auto component =
      phCreateComponentInstance<PhComponent3d>(componentTypeName.toStdString());
  if (!component)
    return {};

  int row = visibleChildCount(parentNode);
  beginInsertRows(parentIndex, row, row);
  if (_cs) {
    _cs->execute(std::make_unique<PhInstantiateNodePresetCommand<PhNode3d>>(
        parentNode, nodeName, component, "Create " + nodeName));
  } else {
    auto *node = new PhNode3d(nodeName);
    parentNode->addChild(node);
    node->addComponent(component);
  }
  endInsertRows();

  auto *newNode = visibleChildAt(parentNode, row);
  return newNode ? createIndex(row, 0, newNode) : QModelIndex{};
}

QModelIndex
PhSceneHierarchyModel::addNodeWithSceneContainer(const QString &filePath) {
  const int fragmentPos = filePath.indexOf('#');
  const QString assetPath =
      fragmentPos >= 0 ? filePath.left(fragmentPos) : filePath;

  if (assetPath.endsWith(".prefab"))
    return instantiatePrefab(assetPath);

  PhNode3d *root = rootNode();
  if (!root)
    return {};
  const QString fragment =
      fragmentPos >= 0 ? filePath.mid(fragmentPos + 1) : QString{};
  QString primitiveId;
  if (fragment.startsWith("primitive:")) {
    primitiveId = fragment.mid(QString("primitive:").size());
  }

  QFileInfo fi(assetPath);
  std::string name = primitiveId.isEmpty()
                         ? fi.baseName().toStdString()
                         : QFileInfo(primitiveId).fileName().toStdString();

  int row = visibleChildCount(root);
  QModelIndex rootIdx; // invalid = root
  beginInsertRows(rootIdx, row, row);

  // Build the node and its mesh renderer fully before inserting, so the whole
  // drop is one undoable step.
  auto node = std::make_unique<PhNode3d>(name);

  auto mr = std::make_shared<PhMeshRendererComponent3d>();
  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  std::shared_ptr<PhSceneContainer3d> container;
  if (rs && _as) {
    const PhAsset *asset = _as->getByPath(assetPath.toStdString());
    if (asset) {
      container = rs->create<PhSceneContainer3d>(asset->id);
      if (container && !container->isLoaded())
        container->loadFromFile(PhAssetServer::resolveSource(*asset));
    }
  } else if (rs) {
    std::string p = assetPath.toStdString();
    container = rs->create<PhSceneContainer3d>(p);
    if (container && !container->isLoaded())
      container->loadFromFile(PhFile::resolvePath(p));
  }
  if (container && container->isLoaded())
    PhScene3dArchive::applyContainer(*mr, *container, container->getId());

  node->addComponent(mr);
  PhNode3d *nodePtr = node.get();
  if (_cs) {
    _cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
        root, std::move(node), "Add " + name));
  } else {
    root->addChild(node.release());
  }
  endInsertRows();

  return createIndex(row, 0, nodePtr);
}

QModelIndex PhSceneHierarchyModel::instantiatePrefab(const QString &filePath) {
  if (_is2d) {
    PhNode2d *root = rootNode2d();
    if (!root)
      return {};
    PhNode2d *node = PhScene2dArchive::loadPrefab(filePath.toStdString());
    if (!node)
      return {};
    const int row = visibleChildCount2d(root);
    beginInsertRows(QModelIndex{}, row, row);
    if (_cs) {
      _cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
          root, std::unique_ptr<PhNode2d>(node), "Add Prefab"));
    } else {
      root->addChild(node);
    }
    endInsertRows();
    if (_scene2d && _scene2d->getSceneState() == PhScene::SceneState::Running)
      node->start();
    auto index = createIndex(row, 0, node);
    emit nodeSelected2d(node);
    return index;
  }

  PhNode3d *root = rootNode();
  if (!root)
    return {};
  PhNode3d *node = PhScene3dArchive::loadPrefab(filePath.toStdString());
  if (!node)
    return {};
  const int row = visibleChildCount(root);
  beginInsertRows(QModelIndex{}, row, row);
  if (_cs) {
    _cs->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
        root, std::unique_ptr<PhNode3d>(node), "Add Prefab"));
  } else {
    root->addChild(node);
  }
  endInsertRows();
  return createIndex(row, 0, node);
}

QString PhSceneHierarchyModel::saveNodeAsPrefab(const QModelIndex &index,
                                                const QString &destFolder) {
  if (destFolder.isEmpty())
    return {};

  QString name;
  QString path;
  if (_is2d) {
    PhNode2d *node = nodeFromIndex2d(index);
    if (!node || node == rootNode2d())
      return {};
    name = QString::fromStdString(node->getName());
    if (name.isEmpty())
      name = "Prefab";
    path = destFolder + "/" + name + ".prefab";
    if (!PhScene2dArchive::savePrefab(*node, path.toStdString()))
      return {};
    return path;
  }

  PhNode3d *node = nodeFromIndex(index);
  if (!node || node == rootNode())
    return {};
  name = QString::fromStdString(node->getName());
  if (name.isEmpty())
    name = "Prefab";
  path = destFolder + "/" + name + ".prefab";
  if (!PhScene3dArchive::savePrefab(*node, path.toStdString()))
    return {};
  return path;
}

QModelIndex PhSceneHierarchyModel::addNodeWithTexture(const QString &filePath) {
  if (!_scene2d)
    return {};
  PhNode2d *root = rootNode2d();
  if (!root)
    return {};

  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  QFileInfo fi(filePath);
  std::string name = fi.completeBaseName().toStdString();

  int row = visibleChildCount2d(root);
  beginInsertRows(QModelIndex{}, row, row);

  auto node = std::make_unique<PhNode2d>(name.empty() ? "Node2d" : name);

  if (as) {
    const PhAsset *asset = as->getByPath(filePath.toStdString());
    if (asset) {
      std::string sourcePath = PhAssetServer::resolveSource(*asset);
      auto image = std::make_shared<PhImage>();
      if (image->load(sourcePath.c_str()) && image->isValid()) {
        node->setSize(PhVector2f(static_cast<float>(image->width()),
                                 static_cast<float>(image->height())));
        auto texture = std::make_shared<PhImageTexture>();
        texture->setImage(image);
        auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
        sprite->setOwnedTexture(texture);
        sprite->setTextureAssetPath(filePath.toStdString());
        node->addComponent(sprite);
      }
    }
  }

  PhNode2d *nodePtr = node.get();
  if (_cs) {
    _cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
        root, std::move(node), "Add Sprite"));
  } else {
    root->addChild(node.release());
  }

  if (_scene2d->getSceneState() == PhScene::SceneState::Running)
    nodePtr->start();

  endInsertRows();
  auto index = createIndex(row, 0, nodePtr);
  emit nodeSelected2d(nodePtr);
  return index;
}

QModelIndex PhSceneHierarchyModel::addNodeWithWebCam() {
  if (!_scene2d)
    return {};
  PhNode2d *root = rootNode2d();
  if (!root)
    return {};

  int row = visibleChildCount2d(root);
  beginInsertRows(QModelIndex{}, row, row);

  auto node = std::make_unique<PhNode2d>("WebCam");
  node->setSize(PhVector2f(640.0f, 480.0f));

  auto webCamTex = std::make_shared<PhWebCamTexture>();
  auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
  sprite->setOwnedTexture(webCamTex);
  node->addComponent(sprite);

  PhNode2d *nodePtr = node.get();
  if (_cs) {
    _cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
        root, std::move(node), "Add WebCam"));
  } else {
    root->addChild(node.release());
  }
  if (_scene2d->getSceneState() == PhScene::SceneState::Running)
    nodePtr->start();

  endInsertRows();
  auto index = createIndex(row, 0, nodePtr);
  emit nodeSelected2d(nodePtr);
  return index;
}

void PhSceneHierarchyModel::removeNode(const QModelIndex &index) {
  if (_is2d) {
    auto *node = nodeFromIndex2d(index);
    if (!node || !node->getParent())
      return;
    emit nodeSelected2d(nullptr);
    if (_cs) {
      _cs->execute(std::make_unique<PhDeleteNodeCommand<PhNode2d>>(node));
    } else if (_scene2d) {
      _scene2d->removeNodeSafe(node);
    } else {
      node->getParent()->removeChild(node);
      delete node;
    }
    beginResetModel();
    endResetModel();
    return;
  }

  auto *node = nodeFromIndex(index);
  if (!node || !node->getParent())
    return;

  if (_cs) {
    _cs->execute(std::make_unique<PhDeleteNodeCommand<PhNode3d>>(node));
  } else if (_scene) {
    _scene->removeNodeSafe(node);
  } else {
    node->getParent()->removeChild(node);
    delete node;
  }

  beginResetModel();
  endResetModel();
}

void PhSceneHierarchyModel::renameNode(const QModelIndex &index,
                                       const QString &name) {
  PhObject *node =
      _is2d ? static_cast<PhObject *>(nodeFromIndex2d(index))
            : static_cast<PhObject *>(nodeFromIndex(index));
  if (!node)
    return;
  phSetNodeProperty(_cs, node, "name", PhVariant(name.toStdString()));
  emit dataChanged(index, index, {NameRole, Qt::DisplayRole});
}

QModelIndex
PhSceneHierarchyModel::reparentNode(const QModelIndex &index,
                                    const QModelIndex &newParentIndex) {
  if (_is2d) {
    auto *newParent = nodeFromIndex2d(newParentIndex);
    if (!newParent)
      newParent = rootNode2d();
    if (!newParent)
      return {};
    return moveNode(index, newParentIndex, visibleChildCount2d(newParent));
  }
  auto *newParent = nodeFromIndex(newParentIndex);
  if (!newParent)
    return {};

  return moveNode(index, newParentIndex, visibleChildCount(newParent));
}

QModelIndex PhSceneHierarchyModel::moveNode(const QModelIndex &index,
                                            const QModelIndex &newParentIndex,
                                            int row) {
  if (_is2d) {
    auto *node = nodeFromIndex2d(index);
    auto *newParent = nodeFromIndex2d(newParentIndex);
    if (!newParent)
      newParent = rootNode2d();
    if (!node || !newParent || node == rootNode2d() || node == newParent ||
        isDescendantOf2d(newParent, node))
      return {};

    auto *oldParent = node->getParent();
    const int oldRow = rowOfChild2d(oldParent, node);
    if (!oldParent || oldRow < 0)
      return {};

    const QModelIndex oldParentIndex = indexFromNode2d(oldParent);
    const int childCount = visibleChildCount2d(newParent);
    const int destinationRow = std::clamp(row, 0, childCount);
    const size_t rawDestinationIndex =
        rawInsertIndexForVisibleRow2d(newParent, destinationRow);

    if (!beginMoveRows(oldParentIndex, oldRow, oldRow, newParentIndex,
                       destinationRow))
      return {};

    if (_cs) {
      _cs->execute(std::make_unique<PhMoveNodeCommand<PhNode2d>>(
          node, newParent, rawDestinationIndex));
    } else {
      newParent->insertChild(node, rawDestinationIndex);
    }

    endMoveRows();

    if (oldParentIndex.isValid())
      emit dataChanged(oldParentIndex, oldParentIndex);
    if (newParentIndex.isValid())
      emit dataChanged(newParentIndex, newParentIndex);

    auto newIndex = indexFromNode2d(node);
    emit nodeSelected2d(node);
    return newIndex;
  }

  auto *node = nodeFromIndex(index);
  auto *newParent = nodeFromIndex(newParentIndex);
  if (!node || !newParent || node == rootNode() || node == newParent ||
      isDescendantOf(newParent, node)) {
    return {};
  }

  auto *oldParent = node->getParent();
  const int oldRow = rowOfChild(oldParent, node);
  if (!oldParent || oldRow < 0)
    return {};

  const QModelIndex oldParentIndex = indexFromNode(oldParent);
  const int childCount = visibleChildCount(newParent);
  const int destinationRow = std::clamp(row, 0, childCount);
  const size_t rawDestinationIndex =
      rawInsertIndexForVisibleRow(newParent, destinationRow);

  if (!beginMoveRows(oldParentIndex, oldRow, oldRow, newParentIndex,
                     destinationRow)) {
    return {};
  }

  if (_cs) {
    _cs->execute(std::make_unique<PhMoveNodeCommand<PhNode3d>>(
        node, newParent, rawDestinationIndex));
  } else {
    const auto worldMatrix = node->transform().worldMatrix();
    const auto localMatrix =
        newParent == rootNode()
            ? worldMatrix
            : newParent->transform().worldMatrix().inverse() * worldMatrix;
    newParent->insertChild(node, rawDestinationIndex);
    node->transform().decompose(localMatrix);
  }

  endMoveRows();

  if (oldParentIndex.isValid())
    emit dataChanged(oldParentIndex, oldParentIndex);
  if (newParentIndex.isValid())
    emit dataChanged(newParentIndex, newParentIndex);

  auto newIndex = indexFromNode(node);
  emit nodeSelected(node);
  return newIndex;
}

QModelIndex PhSceneHierarchyModel::parentIndex(const QModelIndex &index) const {
  return parent(index);
}

int PhSceneHierarchyModel::rowInParent(const QModelIndex &index) const {
  if (_is2d) {
    auto *node = nodeFromIndex2d(index);
    return node ? rowOfChild2d(node->getParent(), node) : -1;
  }
  auto *node = nodeFromIndex(index);
  return node ? rowOfChild(node->getParent(), node) : -1;
}

int PhSceneHierarchyModel::childCount(const QModelIndex &index) const {
  return rowCount(index);
}

QVariant PhSceneHierarchyModel::nodePointer(const QModelIndex &index) const {
  if (_is2d) {
    auto *node = nodeFromIndex2d(index);
    if (!node || node == rootNode2d())
      return QVariant::fromValue(static_cast<void *>(nullptr));
    return QVariant::fromValue(static_cast<void *>(node));
  }
  auto *node = nodeFromIndex(index);
  if (!node || node == rootNode())
    return QVariant::fromValue(static_cast<void *>(nullptr));
  return QVariant::fromValue(static_cast<void *>(node));
}

void PhSceneHierarchyModel::selectNode(const QModelIndex &index) {
  if (_is2d) {
    PhNode2d *node = nodeFromIndex2d(index);
    if (node == rootNode2d())
      node = nullptr;
    if (node && node->hasFlag(PhNode2dFlag::NotSelectable))
      node = nullptr;
    emit nodeSelected2d(node);
    return;
  }
  PhNode3d *node = nodeFromIndex(index);
  if (node == rootNode())
    node = nullptr;
  if (node && node->hasFlag(PhNodeFlag::NotSelectable))
    node = nullptr;
  emit nodeSelected(node);
}

void PhSceneHierarchyModel::buildVisibleSignature(
    std::vector<const void *> &out) const {
  std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
    const int n = rowCount(parent);
    for (int r = 0; r < n; ++r) {
      const QModelIndex c = index(r, 0, parent);
      out.push_back(c.internalPointer());
      walk(c);
    }
  };
  walk(QModelIndex());
}

void PhSceneHierarchyModel::emitDataChangedForVisible() {
  std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
    const int n = rowCount(parent);
    if (n > 0)
      emit dataChanged(index(0, 0, parent), index(n - 1, 0, parent),
                       {Qt::DisplayRole, NameRole, ActiveRole, TagRole,
                        TypeRole});
    for (int r = 0; r < n; ++r)
      walk(index(r, 0, parent));
  };
  walk(QModelIndex());
}

void PhSceneHierarchyModel::refresh() {
  // If the visible tree shape is unchanged (e.g. a transform command), update
  // row data in place so the view keeps its expansion and selection. Only fall
  // back to a full reset when the structure actually changed.
  std::vector<const void *> sig;
  buildVisibleSignature(sig);
  if (sig == _lastSignature) {
    emitDataChangedForVisible();
    return;
  }
  _lastSignature = std::move(sig);
  beginResetModel();
  endResetModel();
}

static void registerQmlTypes_PhSceneHierarchyModel() {
  qmlRegisterUncreatableType<PhSceneHierarchyModel>(
      "Phantom", 1, 0, "PhSceneHierarchyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhSceneHierarchyModel)
