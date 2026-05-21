#include "PhSceneHierarchyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhMeshRenderer3d.hpp>
#include <PhModel3d.hpp>
#include <PhNode3d.hpp>
#include <PhResourceServer.hpp>
#include <PhScene3d.hpp>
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
  return static_cast<PhNode3d *>(index.internalPointer());
}

QModelIndex PhSceneHierarchyModel::indexFromNode(PhNode3d *node) const {
  if (!node || node == rootNode())
    return {};

  auto *parentNode = node->getParent();
  if (!parentNode)
    return {};

  for (size_t i = 0; i < parentNode->getChildCount(); ++i) {
    if (parentNode->getChild(i) == node)
      return createIndex(static_cast<int>(i), 0, node);
  }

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

  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    if (parent->getChild(i) == child)
      return static_cast<int>(i);
  }

  return -1;
}

// ============================================================================
// QAbstractItemModel interface
// ============================================================================

QModelIndex PhSceneHierarchyModel::index(int row, int column,
                                         const QModelIndex &parent) const {
  if (!m_scene || column != 0)
    return {};
  PhNode3d *parentNode = nodeFromIndex(parent);
  if (!parentNode || row < 0 ||
      static_cast<size_t>(row) >= parentNode->getChildCount())
    return {};
  return createIndex(row, 0, parentNode->getChild(row));
}

QModelIndex PhSceneHierarchyModel::parent(const QModelIndex &child) const {
  if (!child.isValid())
    return {};
  auto *node = static_cast<PhNode3d *>(child.internalPointer());
  if (!node)
    return {};
  PhNode3d *parentNode = node->getParent();
  if (!parentNode || parentNode == rootNode())
    return {};
  PhNode3d *grandParent = parentNode->getParent();
  if (!grandParent)
    return {};
  for (size_t i = 0; i < grandParent->getChildCount(); ++i) {
    if (grandParent->getChild(i) == parentNode)
      return createIndex(static_cast<int>(i), 0, parentNode);
  }
  return {};
}

int PhSceneHierarchyModel::rowCount(const QModelIndex &parent) const {
  if (!m_scene)
    return 0;
  auto *node = nodeFromIndex(parent);
  return node ? static_cast<int>(node->getChildCount()) : 0;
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

  int row = static_cast<int>(parentNode->getChildCount());
  beginInsertRows(parentIndex, row, row);
  auto *newNode = new PhNode3d(name.toStdString());
  parentNode->addChild(newNode);
  endInsertRows();

  return createIndex(row, 0, newNode);
}

QModelIndex PhSceneHierarchyModel::addNodeWithMesh(const QString &filePath) {
  PhNode3d *root = rootNode();
  if (!root)
    return {};

  QFileInfo fi(filePath);
  std::string name = fi.baseName().toStdString();

  int row = static_cast<int>(root->getChildCount());
  QModelIndex rootIdx; // invalid = root
  beginInsertRows(rootIdx, row, row);
  auto *node = new PhNode3d(name);
  root->addChild(node);

  auto mr = std::make_shared<PhMeshRenderer3d>();
  auto *rs =
      m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (rs && m_as) {
    const PhAsset *asset = m_as->getByPath(filePath.toStdString());
    if (asset) {
      auto model = rs->create<PhModel3d>(asset->id);
      if (model && !model->isLoaded())
        model->loadFromFile(asset->source);
      mr->setModel(model);
    }
  } else if (rs) {
    std::string p = filePath.toStdString();
    auto model = rs->create<PhModel3d>(p);
    if (!model->isLoaded())
      model->loadFromFile(rs->resolvePath(p));
    mr->setModel(model);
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

  return moveNode(index, newParentIndex,
                  static_cast<int>(newParent->getChildCount()));
}

QModelIndex PhSceneHierarchyModel::moveNode(const QModelIndex &index,
                                            const QModelIndex &newParentIndex,
                                            int row) {
  auto *node = index.isValid()
                   ? static_cast<PhNode3d *>(index.internalPointer())
                   : nullptr;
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
  const int childCount = static_cast<int>(newParent->getChildCount());
  const int destinationRow = std::clamp(row, 0, childCount);
  const auto worldMatrix = node->transform().worldMatrix();
  const auto localMatrix =
      newParent == rootNode()
          ? worldMatrix
          : newParent->transform().worldMatrix().inverse() * worldMatrix;

  if (!beginMoveRows(oldParentIndex, oldRow, oldRow, newParentIndex,
                     destinationRow)) {
    return {};
  }
  newParent->insertChild(node, static_cast<size_t>(destinationRow));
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
  auto *node = index.isValid()
                   ? static_cast<PhNode3d *>(index.internalPointer())
                   : nullptr;
  return node ? rowOfChild(node->getParent(), node) : -1;
}

int PhSceneHierarchyModel::childCount(const QModelIndex &index) const {
  return rowCount(index);
}

QVariant PhSceneHierarchyModel::nodePointer(const QModelIndex &index) const {
  if (!index.isValid())
    return QVariant::fromValue(static_cast<void *>(nullptr));
  return QVariant::fromValue(static_cast<void *>(index.internalPointer()));
}

void PhSceneHierarchyModel::selectNode(const QModelIndex &index) {
  PhNode3d *node = index.isValid()
                       ? static_cast<PhNode3d *>(index.internalPointer())
                       : nullptr;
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
