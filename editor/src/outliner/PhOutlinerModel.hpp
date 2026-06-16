#pragma once

#include "PhSelectionModel.hpp"
#include <QAbstractItemModel>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhAssetServer;
class PhCommandServer;
class PhSelectionModel;
class PhGraphNode;
class PhGraphScene;
class PhNode2d;
class PhNode3d;
class PhObject;
class PhResourceServer;
class PhScene;
struct PhSceneObjectSnapshot;
struct PhSceneObjectSnapshotEntry;
class PhSceneRuntime;
class PhSceneServer;

class PhOutlinerModel : public QAbstractItemModel {
  Q_OBJECT
  Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY
                 searchTextChanged)
  Q_PROPERTY(int sceneFilter READ sceneFilter WRITE setSceneFilter NOTIFY
                 sceneFilterChanged)
  Q_PROPERTY(QString activeSceneName READ activeSceneName WRITE
                 setActiveSceneName NOTIFY activeSceneNameChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    ActiveRole,
    TagRole,
    ItemKindRole,
    ObjectTypeRole,
    SceneTypeRole,
    SceneStateRole,
    ActiveSceneRole,
    MovableRole,
    EditableRole,
    StableKeyRole,
  };
  Q_ENUM(Roles)

  enum class SceneFilter {
    AllScenes = 0,
    ObjectScenes,
    GraphScenes,
    ActiveScene,
    BoundToSelection,
  };
  Q_ENUM(SceneFilter)

  enum class ItemKind { Scene, Node3d, Node2d, GraphNode };

  explicit PhOutlinerModel(QObject *parent = nullptr);

  void setSceneServer(PhSceneServer *ss);
  // Optional stable scene ordering (e.g. viewport-tab order). When set, scenes
  // follow this order instead of an alphabetical sort, so a rename does not
  // move a scene. Scenes absent from the provided order sort alphabetically
  // after the known ones.
  void
  setSceneOrderProvider(std::function<std::vector<std::string>()> provider);
  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);
  void setCommandServer(PhCommandServer *cs);
  // Shared selection hub: the outliner reports row picks to it and highlights
  // the row matching its current selection.
  void setSelectionModel(PhSelectionModel *selection);

  QString searchText() const;
  void setSearchText(const QString &text);

  int sceneFilter() const;
  void setSceneFilter(int filter);

  QString activeSceneName() const;
  void setActiveSceneName(const QString &name);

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
  Q_INVOKABLE QVariantList presetCatalog(const QModelIndex &parentIndex) const;
  Q_INVOKABLE QModelIndex instantiatePreset(const QString &componentTypeName,
                                            const QModelIndex &parentIndex);
  Q_INVOKABLE QModelIndex addGraphNode(const QModelIndex &parentIndex,
                                       const QString &typeName);
  Q_INVOKABLE QStringList
  graphNodeCatalog(const QModelIndex &parentIndex) const;
  // Drop a unified drag descriptor (see PhDragItem / PhEditor::makeAssetDrag)
  // onto the active scene's root; the engine instancer decides what it becomes.
  Q_INVOKABLE QModelIndex dropItem(const QString &descriptor);
  Q_INVOKABLE QString saveNodeAsPrefab(const QModelIndex &index,
                                       const QString &destFolder);
  Q_INVOKABLE void removeNode(const QModelIndex &index);
  Q_INVOKABLE void renameNode(const QModelIndex &index, const QString &name);
  // Rename dispatch shared by the inline editor: nodes rename in place, scenes
  // delegate to the main window (the name is asset-backed).
  Q_INVOKABLE void renameItem(const QModelIndex &index, const QString &name);
  // Reorder a scene relative to another top-level scene (outliner drag). The
  // actual ordering lives in the main window's open-order list.
  Q_INVOKABLE void reorderScene(const QModelIndex &source,
                                const QModelIndex &target, bool after);
  Q_INVOKABLE QModelIndex reparentNode(const QModelIndex &index,
                                       const QModelIndex &newParentIndex);
  Q_INVOKABLE QModelIndex moveNode(const QModelIndex &index,
                                   const QModelIndex &newParentIndex, int row);
  Q_INVOKABLE QModelIndex parentIndex(const QModelIndex &index) const;
  Q_INVOKABLE int rowInParent(const QModelIndex &index) const;
  Q_INVOKABLE int childCount(const QModelIndex &index) const;
  Q_INVOKABLE bool canCreateChild(const QModelIndex &index) const;
  Q_INVOKABLE bool canDelete(const QModelIndex &index) const;
  Q_INVOKABLE bool canSavePrefab(const QModelIndex &index) const;
  Q_INVOKABLE bool isGraphSceneItem(const QModelIndex &index) const;
  Q_INVOKABLE QString stableKey(const QModelIndex &index) const;
  // Expansion state by stable key. Owned here (not in QML) so the main window
  // can persist it per project and restore it on load.
  Q_INVOKABLE void setKeyExpanded(const QString &key, bool expanded);
  Q_INVOKABLE bool isKeyExpanded(const QString &key) const;
  QStringList expandedKeys() const;
  void setExpandedKeys(const QStringList &keys);
  // Re-prefix expansion keys when a scene's registration path changes so a
  // rename keeps the tree expanded (item keys embed the scene path).
  void renameSceneKeys(const QString &oldName, const QString &newName);
  // Full model reset + expansion re-apply. Use after a structural change (scene
  // rename) where the incremental rebuild would leave the view holding stale
  // Item pointers in cached indexes.
  void resetTree();
  Q_INVOKABLE void selectItem(const QModelIndex &index);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void refreshData();
  Q_INVOKABLE void rebuild();

  // Native context menu shown at the global cursor (escapes the panel without
  // clipping). The actions emit the request* signals below so the panel keeps
  // ownership of the TreeView expansion/selection bookkeeping.
  Q_INVOKABLE void showContextMenu(const QModelIndex &index);
  Q_INVOKABLE void showFilterMenu();

signals:
  // Emitted after a granular tree sync so the view can apply the pending
  // structural rebuild (forceLayout) and re-query data in the same event,
  // before the next frame is painted.
  void syncCompleted();
  // User toggled a row: the session should be re-persisted.
  void expandedKeysChanged();
  // Keys were replaced wholesale (project load): the view should re-apply.
  void expandedKeysRestored();
  // An external editor asked to select a row; the view applies it by stable
  // key (empty clears the current selection).
  void externalSelectionRequested(const QString &stableKey);
  void searchTextChanged();
  void sceneFilterChanged();
  void activeSceneNameChanged();

  void requestCreateEmpty(const QModelIndex &parent);
  void requestCreatePreset(const QString &presetId, const QModelIndex &parent);
  void requestCreateGraphNode(const QString &typeName,
                              const QModelIndex &parent);
  void requestDelete(const QModelIndex &index);
  void requestSavePrefab(const QModelIndex &index);
  // A context-menu action asked the view to start inline-renaming a row.
  void renameRequested(const QModelIndex &index);
  // Scene lifecycle handled by the main window (owns docks and open order).
  void requestCloseScene(const QString &assetPath);
  void requestRenameScene(const QString &assetPath, const QString &newName);
  void requestMoveScene(const QString &sourcePath, const QString &targetPath,
                        bool after);

private:
  struct Item {
    ItemKind kind = ItemKind::Scene;
    QString sceneName;
    QString objectId;
    QString displayName;
    QString objectType;
    QString sceneType;
    QString sceneState;
    QString tag;
    bool active = true;
    PhScene *scene = nullptr;
    PhObject *object = nullptr;
    Item *parent = nullptr;
    std::vector<Item *> children;
    // Stable key cached at build time: reconciliation must never dereference
    // engine pointers on stale items (a closed scene's objects are gone).
    QString key;
  };

  // Highlight the row matching the hub's current selection (or clear it).
  void reflectSelection(const PhSelectionModel::Selection &selection);

  Item *itemFromIndex(const QModelIndex &index) const;
  QModelIndex indexFromItem(const Item *item) const;
  QModelIndex indexFromObject(const PhObject *object) const;
  QModelIndex indexFromScene(PhScene *scene) const;
  PhScene *sceneForItem(const Item *item) const;
  PhScene *targetScene(const QModelIndex &index) const;
  Item *targetItemForNodeParent(const QModelIndex &index) const;
  std::shared_ptr<PhSceneRuntime> runtimeForScene(PhScene *scene) const;
  bool runSceneTask(PhScene *scene, std::function<void(PhScene &)> task,
                    bool refreshWhenThreaded = true);

  bool acceptsScene(const QString &name, PhScene *scene) const;
  bool itemMatchesSearch(const Item *item) const;
  bool isVisibleNode(PhNode3d *node) const;
  bool isVisibleNode2d(PhNode2d *node) const;
  QString stableKeyForItem(const Item *item) const;
  void build();
  // Scene registration keys in display order (alphabetical, then reordered by
  // the scene-order provider when one is set). Shared by build() and the
  // change-detection signature so a reorder is picked up.
  std::vector<std::string> orderedSceneNames() const;
  // Granular tree sync: builds the wanted tree into scratch storage and
  // reconciles the live tree toward it by stable key, emitting row
  // insert/remove/move instead of a full reset (a reset collapses the QML
  // TreeView and flashes a collapsed frame).
  void syncTree();
  void reconcileChildren(Item *liveParent, const std::vector<Item *> &wanted,
                         std::vector<std::unique_ptr<Item>> &scratch);
  void adoptSubtree(Item *root, std::vector<std::unique_ptr<Item>> &from);
  void removeSubtree(Item *root);
  std::vector<QString> buildSignature() const;
  std::vector<QString> buildLiveSignature() const;
  std::shared_ptr<const PhSceneObjectSnapshot>
  latestObjectSnapshotForScene(PhScene *scene) const;
  const PhSceneObjectSnapshotEntry *
  findObjectSnapshotEntry(const PhSceneObjectSnapshot *snapshot,
                          const QString &objectId) const;
  void applyObjectSnapshot(Item *item,
                           const PhSceneObjectSnapshot *snapshot) const;
  void refreshItemSnapshots();
  void emitDataChangedForVisible();
  Item *appendItem(std::unique_ptr<Item> item);
  std::vector<Item *> detachItemTree(Item *item);
  void eraseDetachedItems(const std::vector<Item *> &items);
  Item *appendScene(const QString &name, PhScene *scene);
  bool buildSnapshotTree(Item *sceneItem, PhScene *scene,
                         const PhSceneObjectSnapshot *snapshot);
  bool appendSnapshotChildren(Item *parent,
                              const PhSceneObjectSnapshot *snapshot,
                              const std::string &parentId, ItemKind kind);
  void appendNode3dChildren(Item *parent, PhNode3d *node,
                            const PhSceneObjectSnapshot *snapshot);
  void appendNode2dChildren(Item *parent, PhNode2d *node,
                            const PhSceneObjectSnapshot *snapshot);
  void appendGraphNodes(Item *parent, PhGraphScene *scene,
                        const PhSceneObjectSnapshot *snapshot);

  PhNode3d *node3d(const QModelIndex &index) const;
  PhNode2d *node2d(const QModelIndex &index) const;
  PhGraphNode *graphNode(const QModelIndex &index) const;
  PhNode3d *rootNode3d(PhScene *scene) const;
  PhNode2d *rootNode2d(PhScene *scene) const;
  PhGraphScene *graphScene(PhScene *scene) const;
  PhScene *activeScene() const;

  int rowOfChild(PhNode3d *parent, PhNode3d *child) const;
  int rowOfChild2d(PhNode2d *parent, PhNode2d *child) const;
  bool isDescendantOf(PhNode3d *node, PhNode3d *ancestor) const;
  bool isDescendantOf2d(PhNode2d *node, PhNode2d *ancestor) const;
  size_t rawInsertIndexForVisibleRow(PhNode3d *parent, int row) const;
  size_t rawInsertIndexForVisibleRow2d(PhNode2d *parent, int row) const;

  QModelIndex addNode3d(PhScene *scene, PhNode3d *parentNode,
                        const QString &name);
  QModelIndex addNode2d(PhScene *scene, PhNode2d *parentNode,
                        const QString &name);
  QModelIndex insertNode3dItem(PhScene *scene, PhNode3d *parentNode,
                               PhNode3d *node, int row);
  QModelIndex insertNode2dItem(PhScene *scene, PhNode2d *parentNode,
                               PhNode2d *node, int row);
  QModelIndex insertGraphNodeItem(PhGraphScene *scene, PhGraphNode *node,
                                  int row);

  std::function<std::vector<std::string>()> _sceneOrderProvider;
  PhSceneServer *_ss = nullptr;
  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  PhCommandServer *_cs = nullptr;
  PhSelectionModel *_selection = nullptr;
  size_t _historyCallbackId = 0;
  QString _searchText;
  SceneFilter _sceneFilter = SceneFilter::AllScenes;
  QString _activeSceneName;
  QSet<QString> _expandedKeys;
  std::vector<QString> _lastSignature;
  std::vector<std::unique_ptr<Item>> _items;
  std::vector<Item *> _roots;
};
