#include "asset/PhAssetTreeModel.hpp"

#include <QCoreApplication>
#include <QQmlEngine>
#include <functional>

PhAssetTreeModel::PhAssetTreeModel(PhAssetBrowserModel *source, QObject *parent)
    : QAbstractItemModel(parent), _source(source) {
  if (_source) {
    connect(_source, &PhAssetBrowserModel::treeAboutToRebuild, this,
            [this] { beginResetModel(); });
    connect(_source, &PhAssetBrowserModel::treeRebuilt, this,
            [this] { endResetModel(); });
    connect(_source, &PhAssetBrowserModel::thumbnailReady, this,
            [this](const QString &path) {
              const QModelIndex idx = indexForPath(path);
              if (idx.isValid())
                emit dataChanged(idx, idx,
                                 {PhAssetBrowserModel::ThumbnailUrlRole});
            });
  }
}

const PhAssetTreeModel::AssetNode *
PhAssetTreeModel::nodeFromIndex(const QModelIndex &index) const {
  if (index.isValid())
    return static_cast<const AssetNode *>(index.internalPointer());
  return _source ? _source->rootNode() : nullptr;
}

QModelIndex PhAssetTreeModel::index(int row, int column,
                                    const QModelIndex &parent) const {
  if (column != 0 || row < 0)
    return {};
  const AssetNode *parentNode = nodeFromIndex(parent);
  if (!parentNode || row >= static_cast<int>(parentNode->children.size()))
    return {};
  return createIndex(row, column, parentNode->children[row].get());
}

QModelIndex PhAssetTreeModel::parent(const QModelIndex &child) const {
  if (!child.isValid())
    return {};
  const auto *node = static_cast<const AssetNode *>(child.internalPointer());
  const AssetNode *parentNode = node ? node->parent : nullptr;
  const AssetNode *root = _source ? _source->rootNode() : nullptr;
  if (!parentNode || parentNode == root)
    return {};

  // Row of parentNode within its own parent's child list.
  const AssetNode *grandParent = parentNode->parent;
  if (!grandParent)
    return {};
  for (size_t i = 0; i < grandParent->children.size(); ++i)
    if (grandParent->children[i].get() == parentNode)
      return createIndex(static_cast<int>(i), 0,
                         const_cast<AssetNode *>(parentNode));
  return {};
}

int PhAssetTreeModel::rowCount(const QModelIndex &parent) const {
  if (parent.column() > 0)
    return 0;
  const AssetNode *node = nodeFromIndex(parent);
  return node ? static_cast<int>(node->children.size()) : 0;
}

int PhAssetTreeModel::columnCount(const QModelIndex &) const { return 1; }

QVariant PhAssetTreeModel::data(const QModelIndex &index, int role) const {
  const auto *node = static_cast<const AssetNode *>(index.internalPointer());
  if (!node)
    return {};
  switch (role) {
  case Qt::DisplayRole:
  case PhAssetBrowserModel::NameRole:
    return node->name;
  case PhAssetBrowserModel::PathRole:
    return node->absolutePath;
  case PhAssetBrowserModel::IsDirectoryRole:
    return node->isDirectory;
  case PhAssetBrowserModel::IsLoadedRole:
    return node->isLoaded;
  case PhAssetBrowserModel::AssetTypeRole:
    return node->assetType;
  case PhAssetBrowserModel::TypeNameRole:
    return node->typeName;
  case PhAssetBrowserModel::ThumbnailUrlRole:
    return node->thumbnailUrl;
  case PhAssetBrowserModel::IconRole:
    return node->icon;
  case PhAssetBrowserModel::IconColorRole:
    return node->iconColor;
  case PhAssetBrowserModel::BadgeRole:
    return node->badge;
  case PhAssetBrowserModel::IsSceneRole:
    return node->isScene;
  case PhAssetBrowserModel::IsContainerRole:
    return node->isContainer;
  default:
    return {};
  }
}

QString PhAssetTreeModel::pathAt(const QModelIndex &index) const {
  const auto *node = static_cast<const AssetNode *>(index.internalPointer());
  return node ? node->absolutePath : QString{};
}

bool PhAssetTreeModel::isDirAt(const QModelIndex &index) const {
  const auto *node = static_cast<const AssetNode *>(index.internalPointer());
  return node && node->isDirectory;
}

QModelIndex PhAssetTreeModel::parentOf(const QModelIndex &index) const {
  return parent(index);
}

QModelIndex PhAssetTreeModel::indexForPath(const QString &path) const {
  const AssetNode *root = _source ? _source->rootNode() : nullptr;
  if (!root || path.isEmpty())
    return {};
  std::function<const AssetNode *(const AssetNode *)> find =
      [&](const AssetNode *n) -> const AssetNode * {
    if (n->absolutePath == path)
      return n;
    for (const auto &c : n->children)
      if (const AssetNode *r = find(c.get()))
        return r;
    return nullptr;
  };
  const AssetNode *node = find(root);
  if (!node || node == root || !node->parent)
    return {};
  const AssetNode *p = node->parent;
  for (size_t i = 0; i < p->children.size(); ++i)
    if (p->children[i].get() == node)
      return createIndex(static_cast<int>(i), 0, const_cast<AssetNode *>(node));
  return {};
}

QStringList PhAssetTreeModel::expandedPaths() const {
  QStringList paths(_expandedPaths.begin(), _expandedPaths.end());
  paths.sort();
  return paths;
}

void PhAssetTreeModel::setExpandedPaths(const QStringList &paths) {
  _expandedPaths = QSet<QString>(paths.begin(), paths.end());
  _expandedPaths.remove({});
  emit expandedPathsRestored();
}

bool PhAssetTreeModel::isPathExpanded(const QString &path) const {
  return _expandedPaths.contains(path);
}

void PhAssetTreeModel::setPathExpanded(const QString &path, bool expanded) {
  if (path.isEmpty() || expanded == _expandedPaths.contains(path))
    return;
  if (expanded)
    _expandedPaths.insert(path);
  else
    _expandedPaths.remove(path);
  emit expandedPathsChanged();
}

QHash<int, QByteArray> PhAssetTreeModel::roleNames() const {
  // Mirror the list model's role names so the tree delegate can reuse the same
  // icon/color expressions as the grid delegate.
  return {
      {PhAssetBrowserModel::NameRole, "fileName"},
      {PhAssetBrowserModel::PathRole, "filePath"},
      {PhAssetBrowserModel::IsDirectoryRole, "isDirectory"},
      {PhAssetBrowserModel::IsLoadedRole, "isLoaded"},
      {PhAssetBrowserModel::AssetTypeRole, "assetType"},
      {PhAssetBrowserModel::TypeNameRole, "typeName"},
      {PhAssetBrowserModel::ThumbnailUrlRole, "thumbnailUrl"},
      {PhAssetBrowserModel::IconRole, "icon"},
      {PhAssetBrowserModel::IconColorRole, "iconColor"},
      {PhAssetBrowserModel::BadgeRole, "badge"},
      {PhAssetBrowserModel::IsSceneRole, "isScene"},
      {PhAssetBrowserModel::IsContainerRole, "isContainer"},
  };
}

static void registerQmlTypes_PhAssetTreeModel() {
  qmlRegisterUncreatableType<PhAssetTreeModel>(
      "Phantom", 1, 0, "PhAssetTreeModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetTreeModel)
