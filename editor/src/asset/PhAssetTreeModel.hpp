#pragma once

#include "asset/PhAssetBrowserModel.hpp"

#include <QAbstractItemModel>
#include <QSet>
#include <QStringList>

// Read-only tree view over the asset hierarchy owned by PhAssetBrowserModel.
// It does not scan the disk or build any data of its own: it walks the same
// AssetNode tree the list model already constructs, so directory scanning,
// thumbnails and scene-container expansion are shared. It is in a reset for as
// long as the source rebuilds (treeAboutToRebuild to treeRebuilt), because the
// AssetNode pointers it references are freed by every refresh().
class PhAssetTreeModel : public QAbstractItemModel {
  Q_OBJECT

public:
  explicit PhAssetTreeModel(PhAssetBrowserModel *source,
                            QObject *parent = nullptr);

  QModelIndex index(int row, int column,
                    const QModelIndex &parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex &child) const override;
  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  int columnCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  // Lightweight accessors for keyboard navigation, which addresses rows by
  // QModelIndex (from TreeView.index(row, 0)) rather than by delegate.
  Q_INVOKABLE QString pathAt(const QModelIndex &index) const;
  Q_INVOKABLE bool isDirAt(const QModelIndex &index) const;
  // Parent index for keyboard Left-to-parent navigation (QObject::parent would
  // shadow the QAbstractItemModel override from QML).
  Q_INVOKABLE QModelIndex parentOf(const QModelIndex &index) const;
  // Index for an absolute path, so a freshly created item can be revealed
  // (expandToIndex) and inline-renamed in the tree.
  Q_INVOKABLE QModelIndex indexForPath(const QString &path) const;

  // Expansion belongs to the project session, not to TreeView delegates. Paths
  // remain stable across model resets and let the main window persist the same
  // tree shape across editor restarts.
  QStringList expandedPaths() const;
  void setExpandedPaths(const QStringList &paths);
  Q_INVOKABLE bool isPathExpanded(const QString &path) const;
  Q_INVOKABLE void setPathExpanded(const QString &path, bool expanded);

signals:
  void expandedPathsChanged();
  void expandedPathsRestored();

private:
  using AssetNode = PhAssetBrowserModel::AssetNode;

  const AssetNode *nodeFromIndex(const QModelIndex &index) const;

  PhAssetBrowserModel *_source = nullptr;
  QSet<QString> _expandedPaths;
};
