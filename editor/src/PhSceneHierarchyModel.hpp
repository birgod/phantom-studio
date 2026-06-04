#pragma once

#include <PhNode2d.hpp>
#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <cstddef>
#include <memory>
#include <vector>

class PhNode3d;
class PhScene3d;
class PhScene2d;
class PhComponent3d;
class PhAssetServer;
class PhResourceServer;
class PhCommandServer;

Q_DECLARE_OPAQUE_POINTER(PhScene3d *)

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

  PhScene3d *scene() const;
  void setScene(PhScene3d *scene);
  void setScene2d(PhScene2d *scene);

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);
  void setCommandServer(PhCommandServer *cs);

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

  Q_INVOKABLE QModelIndex addNode(const QModelIndex &parentIndex,
                                  const QString &name = "Node");
  // Reflection-driven node presets (component types tagged nodePreset). Each
  // entry is a map {id, name, category}; instantiatePreset creates a node
  // carrying that component under parentIndex.
  Q_INVOKABLE QVariantList presetCatalog() const;
  Q_INVOKABLE QModelIndex instantiatePreset(const QString &componentTypeName,
                                            const QModelIndex &parentIndex);
  Q_INVOKABLE QModelIndex addNodeWithSceneContainer(const QString &filePath);
  Q_INVOKABLE QModelIndex instantiatePrefab(const QString &filePath);
  // Save a node subtree as <destFolder>/<nodeName>.prefab; returns the written
  // path (empty on failure).
  Q_INVOKABLE QString saveNodeAsPrefab(const QModelIndex &index,
                                       const QString &destFolder);
  Q_INVOKABLE QModelIndex addNodeWithTexture(const QString &filePath);
  Q_INVOKABLE QModelIndex addNodeWithWebCam();
  Q_INVOKABLE void removeNode(const QModelIndex &index);
  Q_INVOKABLE void renameNode(const QModelIndex &index, const QString &name);
  Q_INVOKABLE QModelIndex reparentNode(const QModelIndex &index,
                                       const QModelIndex &newParentIndex);
  Q_INVOKABLE QModelIndex moveNode(const QModelIndex &index,
                                   const QModelIndex &newParentIndex, int row);
  Q_INVOKABLE QModelIndex parentIndex(const QModelIndex &index) const;
  Q_INVOKABLE int rowInParent(const QModelIndex &index) const;
  Q_INVOKABLE int childCount(const QModelIndex &index) const;

  Q_INVOKABLE QVariant nodePointer(const QModelIndex &index) const;
  Q_INVOKABLE void selectNode(const QModelIndex &index);
  Q_INVOKABLE void refresh();

signals:
  void sceneChanged();
  void nodeSelected(PhNode3d *node);
  void nodeSelected2d(PhNode2d *node);

private:
  // 3D helpers
  PhNode3d *nodeFromIndex(const QModelIndex &index) const;
  QModelIndex indexFromNode(PhNode3d *node) const;
  bool isDescendantOf(PhNode3d *node, PhNode3d *ancestor) const;
  bool isVisibleNode(PhNode3d *node) const;
  int rowOfChild(PhNode3d *parent, PhNode3d *child) const;
  int visibleChildCount(PhNode3d *parent) const;
  PhNode3d *visibleChildAt(PhNode3d *parent, int row) const;
  size_t rawInsertIndexForVisibleRow(PhNode3d *parent, int row) const;
  PhNode3d *rootNode() const;

  // 2D helpers
  PhNode2d *nodeFromIndex2d(const QModelIndex &index) const;
  QModelIndex indexFromNode2d(PhNode2d *node) const;
  bool isDescendantOf2d(PhNode2d *node, PhNode2d *ancestor) const;
  bool isVisibleNode2d(PhNode2d *node) const;
  int rowOfChild2d(PhNode2d *parent, PhNode2d *child) const;
  int visibleChildCount2d(PhNode2d *parent) const;
  PhNode2d *visibleChildAt2d(PhNode2d *parent, int row) const;
  size_t rawInsertIndexForVisibleRow2d(PhNode2d *parent, int row) const;
  PhNode2d *rootNode2d() const;

  // Snapshot of the visible tree (node pointers in DFS order) from the last
  // refresh; used to detect whether a refresh needs a structural reset.
  void buildVisibleSignature(std::vector<const void *> &out) const;
  void emitDataChangedForVisible();
  std::vector<const void *> _lastSignature;

  PhScene3d *_scene = nullptr;
  PhScene2d *_scene2d = nullptr;
  bool _is2d = false;
  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  PhCommandServer *_cs = nullptr;
  size_t _historyCallbackId = 0;
};
