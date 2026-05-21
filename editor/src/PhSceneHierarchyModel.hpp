#pragma once

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <cstddef>
#include <memory>

class PhNode3d;
class PhScene3d;
class PhComponent3d;
class PhAssetServer;
class PhResourceServer;

Q_DECLARE_OPAQUE_POINTER(PhScene3d *)

/**
 * @brief QAbstractItemModel wrapping a PhNode3d hierarchy.
 *
 * Each QModelIndex holds a PhNode3d* as internal pointer.
 * The root item is PhScene3d::getRootNode() (invisible in the view).
 *
 * Exposed roles:
 *   Qt::DisplayRole / NameRole  - node name
 *   ActiveRole                  - bool active
 *   TagRole                     - string tag
 *   TypeRole                    - "node" or "root"
 */
class PhSceneHierarchyModel : public QAbstractItemModel {
  Q_OBJECT
  Q_PROPERTY(PhScene3d *scene READ scene WRITE setScene NOTIFY sceneChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    ActiveRole,
    TagRole,
    TypeRole,
  };

  explicit PhSceneHierarchyModel(QObject *parent = nullptr);

  // Scene binding
  PhScene3d *scene() const;
  void setScene(PhScene3d *scene);

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);

  // --- QAbstractItemModel interface ---
  QModelIndex index(int row, int column,
                    const QModelIndex &parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex &child) const override;
  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  int columnCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  bool setData(const QModelIndex &index, const QVariant &value,
               int role = Qt::EditRole) override;
  Qt::ItemFlags flags(const QModelIndex &index) const override;
  QHash<int, QByteArray> roleNames() const override;

  // --- Scene editing (callable from QML) ---
  Q_INVOKABLE QModelIndex addNode(const QModelIndex &parentIndex,
                                  const QString &name = "Node");
  Q_INVOKABLE QModelIndex addNodeWithSceneContainer(const QString &filePath);
  Q_INVOKABLE void removeNode(const QModelIndex &index);
  Q_INVOKABLE void renameNode(const QModelIndex &index, const QString &name);
  Q_INVOKABLE QModelIndex reparentNode(const QModelIndex &index,
                                       const QModelIndex &newParentIndex);
  Q_INVOKABLE QModelIndex moveNode(const QModelIndex &index,
                                   const QModelIndex &newParentIndex, int row);
  Q_INVOKABLE QModelIndex parentIndex(const QModelIndex &index) const;
  Q_INVOKABLE int rowInParent(const QModelIndex &index) const;
  Q_INVOKABLE int childCount(const QModelIndex &index) const;

  // Returns the PhNode3d* for a given index (for property panel binding)
  Q_INVOKABLE QVariant nodePointer(const QModelIndex &index) const;

  // Select node at the given index — emits nodeSelected signal (C++ chain)
  Q_INVOKABLE void selectNode(const QModelIndex &index);

  // Refresh the whole view (call after external changes)
  Q_INVOKABLE void refresh();

signals:
  void sceneChanged();
  void nodeSelected(PhNode3d *node);

private:
  PhNode3d *nodeFromIndex(const QModelIndex &index) const;
  QModelIndex indexFromNode(PhNode3d *node) const;
  bool isDescendantOf(PhNode3d *node, PhNode3d *ancestor) const;
  bool isVisibleNode(PhNode3d *node) const;
  int rowOfChild(PhNode3d *parent, PhNode3d *child) const;
  int visibleChildCount(PhNode3d *parent) const;
  PhNode3d *visibleChildAt(PhNode3d *parent, int row) const;
  size_t rawInsertIndexForVisibleRow(PhNode3d *parent, int row) const;
  PhNode3d *rootNode() const;

  PhScene3d *m_scene = nullptr;
  PhAssetServer *m_as = nullptr;
  PhResourceServer *m_rs = nullptr;
};
