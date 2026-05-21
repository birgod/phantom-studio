#include "PhSceneHierarchyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhResourceServer.hpp>
#include <PhScene3d.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhTexture.hpp>
#include <PhUnlitMaterial3d.hpp>
#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QQmlEngine>
#include <algorithm>
#include <cstring>

PhSceneHierarchyModel::PhSceneHierarchyModel(QObject *parent)
    : QAbstractItemModel(parent) {}

PhScene3d *PhSceneHierarchyModel::scene() const { return m_scene; }

void PhSceneHierarchyModel::setScene(PhScene3d *scene) {
  if (m_scene == scene)
    return;
  beginResetModel();
  m_scene = scene;
  endResetModel();
  emit sceneChanged();
}

void PhSceneHierarchyModel::setAssetServer(PhAssetServer *as) { m_as = as; }
void PhSceneHierarchyModel::setResourceServer(PhResourceServer *rs) {
  m_rs = rs;
}

PhNode3d *PhSceneHierarchyModel::rootNode() const {
  return m_scene ? m_scene->getRootNode() : nullptr;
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

// ============================================================================
// QAbstractItemModel interface
// ============================================================================

QModelIndex PhSceneHierarchyModel::index(int row, int column,
                                         const QModelIndex &parent) const {
  if (!m_scene || column != 0)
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
  if (!m_scene)
    return 0;
  auto *node = nodeFromIndex(parent);
  return visibleChildCount(node);
}

int PhSceneHierarchyModel::columnCount(const QModelIndex &) const { return 1; }

QVariant PhSceneHierarchyModel::data(const QModelIndex &index, int role) const {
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
  auto *node = nodeFromIndex(index);
  if (!node)
    return false;
  if (role == Qt::EditRole || role == NameRole) {
    node->setName(value.toString().toStdString());
    emit dataChanged(index, index, {role, Qt::DisplayRole});
    return true;
  }
  if (role == ActiveRole) {
    node->setActive(value.toBool());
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

// ============================================================================
// Scene editing
// ============================================================================

QModelIndex PhSceneHierarchyModel::addNode(const QModelIndex &parentIndex,
                                           const QString &name) {
  PhNode3d *parentNode = nodeFromIndex(parentIndex);
  if (!parentNode)
    return {};

  int row = visibleChildCount(parentNode);
  beginInsertRows(parentIndex, row, row);
  auto *newNode = new PhNode3d(name.toStdString());
  parentNode->addChild(newNode);
  endInsertRows();

  return createIndex(row, 0, newNode);
}

QModelIndex
PhSceneHierarchyModel::addNodeWithSceneContainer(const QString &filePath) {
  PhNode3d *root = rootNode();
  if (!root)
    return {};

  const int fragmentPos = filePath.indexOf('#');
  const QString assetPath =
      fragmentPos >= 0 ? filePath.left(fragmentPos) : filePath;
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
  auto *node = new PhNode3d(name);
  root->addChild(node);

  auto mr = std::make_shared<PhMeshRendererComponent3d>();
  auto *rs =
      m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (rs && m_as) {
    const PhAsset *asset = m_as->getByPath(assetPath.toStdString());
    if (asset) {
      auto sceneContainer = rs->create<PhSceneContainer3d>(asset->id);
      if (sceneContainer && !sceneContainer->isLoaded())
        sceneContainer->loadFromFile(PhAssetServer::resolveSource(*asset));
      mr->setSceneContainer(sceneContainer);
    }
  } else if (rs) {
    std::string p = assetPath.toStdString();
    auto sceneContainer = rs->create<PhSceneContainer3d>(p);
    if (!sceneContainer->isLoaded())
      sceneContainer->loadFromFile(rs->resolvePath(p));
    mr->setSceneContainer(sceneContainer);
  }
  if (!primitiveId.isEmpty()) {
    mr->setPrimitiveIds({primitiveId.toStdString()});
  }

  // Default unlit material with 1x1 white color fallback
  auto mat = std::make_shared<PhUnlitMaterial3d>();
  auto whiteImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  uint8_t white[4] = {255, 255, 255, 255};
  std::memcpy(whiteImg->data(), white, 4);
  auto whiteTex = std::make_shared<PhTexture>();
  whiteTex->setImage(whiteImg);
  whiteTex->prepareGpuResources();
  mat->setColorMap(whiteTex);
  mr->setMaterial(mat);

  node->addComponent(mr);
  endInsertRows();

  return createIndex(row, 0, node);
}

void PhSceneHierarchyModel::removeNode(const QModelIndex &index) {
  auto *node = nodeFromIndex(index);
  if (!node || !node->getParent())
    return;

  if (m_scene) {
    // removeNodeSafe blocks until render is not running, then detaches from
    // parent. Actual delete is deferred to updatePaintNode sync point via
    // flushPendingDeletions.
    m_scene->removeNodeSafe(node);
  } else {
    node->getParent()->removeChild(node);
    delete node;
  }

  beginResetModel();
  endResetModel();
}

void PhSceneHierarchyModel::renameNode(const QModelIndex &index,
                                       const QString &name) {
  setData(index, name, NameRole);
}

QModelIndex
PhSceneHierarchyModel::reparentNode(const QModelIndex &index,
                                    const QModelIndex &newParentIndex) {
  auto *newParent = nodeFromIndex(newParentIndex);
  if (!newParent)
    return {};

  return moveNode(index, newParentIndex, visibleChildCount(newParent));
}

QModelIndex PhSceneHierarchyModel::moveNode(const QModelIndex &index,
                                            const QModelIndex &newParentIndex,
                                            int row) {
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
  const auto worldMatrix = node->transform().worldMatrix();
  const auto localMatrix =
      newParent == rootNode()
          ? worldMatrix
          : newParent->transform().worldMatrix().inverse() * worldMatrix;

  if (!beginMoveRows(oldParentIndex, oldRow, oldRow, newParentIndex,
                     destinationRow)) {
    return {};
  }
  newParent->insertChild(node, rawDestinationIndex);
  node->transform().decompose(localMatrix);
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
  auto *node = nodeFromIndex(index);
  return node ? rowOfChild(node->getParent(), node) : -1;
}

int PhSceneHierarchyModel::childCount(const QModelIndex &index) const {
  return rowCount(index);
}

QVariant PhSceneHierarchyModel::nodePointer(const QModelIndex &index) const {
  auto *node = nodeFromIndex(index);
  if (!node || node == rootNode())
    return QVariant::fromValue(static_cast<void *>(nullptr));
  return QVariant::fromValue(static_cast<void *>(node));
}

void PhSceneHierarchyModel::selectNode(const QModelIndex &index) {
  PhNode3d *node = nodeFromIndex(index);
  if (node == rootNode())
    node = nullptr;
  if (node && node->hasFlag(PhNodeFlag::NotSelectable))
    node = nullptr;
  emit nodeSelected(node);
}

void PhSceneHierarchyModel::refresh() {
  beginResetModel();
  endResetModel();
}

static void registerQmlTypes_PhSceneHierarchyModel() {
  qmlRegisterUncreatableType<PhSceneHierarchyModel>(
      "Phantom", 1, 0, "PhSceneHierarchyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhSceneHierarchyModel)
