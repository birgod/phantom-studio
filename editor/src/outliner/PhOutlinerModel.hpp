#pragma once

#include "common/PhSelectionModel.hpp"
#include <scene/3d/PhSceneExporter3d.hpp>
#include <scene/PhScene.hpp>

#include <QAbstractItemModel>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct PhDragItem;

class PhAssetServer;
class PhCommandServer;
class PhSelectionModel;
class PhGraphNode;
class PhGraphScene;
class PhLayer;
class PhNode3d;
class PhResourceServer;
class PhScene;
struct PhSceneInfo;
struct PhSceneObjectDirectory;
struct PhSceneObjectDirectoryEntry;
class PhSceneRuntime;
class PhSceneServer;

struct PhDropPayload;
struct PhDragItem;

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
    OfModelRole,
    LockedRole,
    LockedInHierarchyRole,
    StableKeyRole,
    SelectedRole,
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

  // A node is one of any kind (3D, layer, 2D): the scene says which.
  enum class ItemKind { Scene, Node, GraphNode };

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
  // Create the catalog entry `presetId` under `parentIndex`. Handles every
  // scene kind: a tagged component becomes a node carrying it, a graph node
  // type becomes that node.
  Q_INVOKABLE QModelIndex instantiatePreset(const QString &presetId,
                                            const QModelIndex &parentIndex);
  Q_INVOKABLE QModelIndex addGraphNode(const QModelIndex &parentIndex,
                                       const QString &typeName);
  // Drop a unified drag descriptor (see PhDragItem / PhEditor::makeAssetDrag)
  // onto `parentIndex`; PhDropServer decides what it becomes. A node row
  // parents the result under that node, a scene row under that scene's root.
  // The target is required: dropping "onto the outliner" is not a thing.
  // Attach a script class to an existing node (the component drop path).
  // Asks which class when the script defines several.
  bool addScriptComponent(const std::string &sceneId, const std::string &nodeId,
                          PhScene::SceneType sceneType,
                          const PhDropPayload &payload, const PhDragItem &item);

  // Every item of a selection's descriptor is dropped, as one step to undo,
  // and what was made is selected. Returns the first.
  Q_INVOKABLE QModelIndex dropItem(const QString &descriptor,
                                   const QModelIndex &parentIndex);
  // Whether such a drop would produce anything, for drop-target feedback.
  Q_INVOKABLE bool canDropItem(const QString &descriptor,
                               const QModelIndex &parentIndex) const;
  Q_INVOKABLE QString saveNodeAsPrefab(const QModelIndex &index,
                                       const QString &destFolder);
  // Tells partOffered().
  Q_INVOKABLE void offerAsPart(const QModelIndex &index);
  // Whether the row is a 3D scene, or a node of one, and something writes those
  // for other programs (PhSceneExporter3dInterface).
  bool canExport(const QModelIndex &index) const;
  PhSceneExport3d exportTo(const QModelIndex &index, const QString &path);
  // The same to a file a person is asked for, who is told how it went.
  void exportAs(const QModelIndex &index);
  Q_INVOKABLE void removeNode(const QModelIndex &index);
  // Copy the item next to itself, under fresh object ids. References inside the
  // copied subtree follow the copy; references leaving it are preserved.
  Q_INVOKABLE QModelIndex duplicateNode(const QModelIndex &index);
  // Clipboard: the item is serialized as a text archive, so a copy survives
  // across scenes and outside the editor. Paste lands under the target item
  // (a scene row pastes at its root), rejecting mismatched scene kinds.
  Q_INVOKABLE bool copyNode(const QModelIndex &index);
  Q_INVOKABLE bool cutNode(const QModelIndex &index);
  Q_INVOKABLE QModelIndex pasteNode(const QModelIndex &index);
  Q_INVOKABLE bool canDuplicate(const QModelIndex &index) const;
  Q_INVOKABLE bool canPaste(const QModelIndex &index) const;
  Q_INVOKABLE void renameNode(const QModelIndex &index, const QString &name);
  // Rename dispatch shared by the inline editor: nodes rename in place, scenes
  // delegate to the main window (the name is asset-backed).
  Q_INVOKABLE void renameItem(const QModelIndex &index, const QString &name);
  // The row's name as the model holds it (what a rename starts from).
  Q_INVOKABLE QString nameOf(const QModelIndex &index) const;
  // The name a node is given in the rename it is created with. While nothing
  // else has happened since, it is part of the step that added the node (one
  // undo removes it, named); otherwise it is an ordinary rename.
  Q_INVOKABLE void nameNewItem(const QModelIndex &index, const QString &name);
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
  // Of the prefab used on the node, or the one being edited that it is in:
  // "linked", "editing", or nothing. "model" for a model used as one part,
  // "modelShown" for one whose parts are shown, "modelPart" for one of those.
  Q_INVOKABLE QString prefabState(const QModelIndex &index) const;
  // "edit" and "detach" for a linked one, "save" and "discard" for one that is
  // being edited. For a model "detach", "show" and "hide" for its parts, and
  // "reset", also for one of them, to have it as in its file.
  Q_INVOKABLE bool isModelChanged(const QModelIndex &index) const;
  Q_INVOKABLE void changePrefab(const QModelIndex &index,
                                const QString &action);
  // Whether there is an SVG on the node, and what makes it Shape layers under
  // it.
  Q_INVOKABLE bool canConvertToShapes(const QModelIndex &index) const;
  Q_INVOKABLE void convertToShapes(const QModelIndex &index);
  Q_INVOKABLE bool isGraphSceneItem(const QModelIndex &index) const;

  // Per-scene playback control for the outliner row buttons. The index may be a
  // scene row or any descendant node (resolved up to its owning scene).
  Q_INVOKABLE void startScene(const QModelIndex &index);
  Q_INVOKABLE void stopScene(const QModelIndex &index);
  Q_INVOKABLE void pauseScene(const QModelIndex &index); // toggles pause/resume
  Q_INVOKABLE void stepScene(const QModelIndex &index);
  Q_INVOKABLE QString stableKey(const QModelIndex &index) const;
  Q_INVOKABLE QModelIndex indexForStableKey(const QString &key) const;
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
  // A mouse click on a row. `toggle` (Ctrl) adds or removes the row, `range`
  // (Shift) selects from the last clicked row to this one along `rowKeys`,
  // the stable keys of the rows as the view shows them; both together add
  // the range.
  Q_INVOKABLE void clickItem(const QModelIndex &index, bool toggle, bool range,
                             const QStringList &rowKeys);
  // Ctrl+A: every node of the scene the row belongs to.
  Q_INVOKABLE void selectAllIn(const QModelIndex &index);
  // Double-click "focus": for a graph node, ask the graph canvas to frame it
  // (navigating into its group if needed). Other kinds just select.
  Q_INVOKABLE void activateItem(const QModelIndex &index);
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
  // A row property (name/active/lock) was edited here, so other views of the
  // same object (e.g. the Inspector) should refresh.
  void objectEdited();

  void requestCreateEmpty(const QModelIndex &parent);
  void requestCreatePreset(const QString &presetId, const QModelIndex &parent);
  void requestDelete(const QModelIndex &index);
  void requestDuplicate(const QModelIndex &index);
  void requestCopy(const QModelIndex &index);
  void requestCut(const QModelIndex &index);
  void requestPaste(const QModelIndex &index);
  void requestSavePrefab(const QModelIndex &index);
  void prefabSaveFinished(const QString &path, bool saved);
  // A prefab is to go into the library: the one the row uses, or one made of
  // the row for that.
  void partOffered(const QString &prefab, const QString &name);
  // A context-menu action asked the view to start inline-renaming a row.
  void renameRequested(const QModelIndex &index);
  // Scene lifecycle handled by the main window (owns docks and open order).
  void requestCloseScene(const QString &assetPath);
  void requestRenameScene(const QString &assetPath, const QString &newName);
  void requestMoveScene(const QString &sourcePath, const QString &targetPath,
                        bool after);

private:
  // Put a window output device on a display, by the screen's name on the
  // device asset: an SDL_DisplayID is only valid for this run.
  void sendOutputToScreen(const std::string &targetId,
                          const std::string &screen, bool fullscreen);

  struct Item {
    ItemKind kind = ItemKind::Scene;
    QString sceneName;
    std::string sceneId;
    QString objectId;
    QString displayName;
    QString objectType;
    QString sceneType;
    QString sceneState;
    QString tag;
    bool active = true;
    bool locked = false;
    bool lockedInHierarchy = false;
    bool ofModel = false; // its name and its place are a model's file's
    Item *parent = nullptr;
    std::vector<Item *> children;
    // Stable key cached at build time: reconciliation must never dereference
    // engine pointers on stale items (a closed scene's objects are gone).
    QString key;
  };

  // Highlight the rows of the hub's current selection and make its active
  // row current.
  void reflectSelection(const PhSelectionModel::Selection &selection);
  bool isItemSelected(const Item *item) const;
  // The rows an operation on `index` acts on, in tree order: the whole
  // selection when the row is part of it, otherwise the row alone. A row under
  // another one in the list is left out: the operation on its ancestor already
  // carries it.
  std::vector<Item *> operationTargets(const QModelIndex &index) const;
  void emitSelectedChanged();

  Item *itemFromIndex(const QModelIndex &index) const;
  QModelIndex indexFromItem(const Item *item) const;
  QModelIndex indexFromObjectId(const QString &objectId) const;
  QModelIndex indexFromSceneId(const std::string &sceneId) const;
  std::string sceneIdForItem(const Item *item) const;
  std::string targetSceneId(const QModelIndex &index) const;
  bool hasSceneId(const std::string &sceneId) const;
  Item *targetItemForNodeParent(const QModelIndex &index) const;
  std::shared_ptr<PhSceneRuntime>
  runtimeForSceneId(const std::string &sceneId) const;
  bool runSceneTask(const std::string &sceneId,
                    std::function<void(PhScene &)> task,
                    bool refreshWhenThreaded = true);
  // Blocking variant for edits whose result the caller needs before returning
  // (the new node's id, the copied text). Threaded runtimes marshal the task to
  // their loop thread and wait for it.
  bool runSceneTaskSync(const std::string &sceneId,
                        std::function<void(PhScene &)> task);
  // A component dragged off a property card onto the node row at `index`,
  // moved there (a copy with Ctrl held): nullopt when `item` is not a
  // component of this scene, else why it cannot go -- empty when it can.
  std::optional<std::string>
  componentDropRefusal(const PhDragItem &item, const QModelIndex &index) const;
  QModelIndex dropComponent(const PhDragItem &item, const QModelIndex &index);

  bool acceptsScene(const std::string &sceneId, const QString &name) const;
  bool itemMatchesSearch(const Item *item) const;
  QString stableKeyForItem(const Item *item) const;
  void build();
  // Scene registration DTOs in display order (alphabetical, then reordered by
  // the scene-order provider when one is set). Shared by build() and the
  // change-detection signature so a reorder is picked up.
  std::vector<PhSceneInfo> orderedSceneInfos() const;
  // Granular tree sync: builds the wanted tree into scratch storage and
  // reconciles the live tree toward it by stable key, emitting row
  // insert/remove/move instead of a full reset (a reset collapses the QML
  // TreeView and flashes a collapsed frame).
  void syncTree();
  // Of `shown`, selected and listed until now, those the scene has no more (an
  // undo took them out) leave the selection. Not those a search hides.
  void deselectGone(std::span<const std::string> shown);
  void reconcileChildren(Item *liveParent, const std::vector<Item *> &wanted,
                         std::vector<std::unique_ptr<Item>> &scratch);
  void adoptSubtree(Item *root, std::vector<std::unique_ptr<Item>> &from);
  void removeSubtree(Item *root);
  std::vector<QString> buildSignature() const;
  std::vector<QString> buildLiveSignature() const;
  std::shared_ptr<const PhSceneObjectDirectory>
  latestObjectDirectoryForSceneId(const std::string &sceneId) const;
  void applyObjectDirectory(Item *item,
                            const PhSceneObjectDirectory *directory) const;
  void refreshItemDirectory();
  // Re-pull the tree from the directory and tell other views to refresh. Runs
  // after an edit has actually applied so they read fresh state.
  void notifyObjectEdited();
  void emitDataChangedForVisible();
  Item *appendItem(std::unique_ptr<Item> item);
  std::vector<Item *> detachItemTree(Item *item);
  void eraseDetachedItems(const std::vector<Item *> &items);
  Item *appendScene(const PhSceneInfo &sceneInfo);
  bool buildDirectoryTree(Item *sceneItem,
                          const PhSceneObjectDirectory *directory);
  bool appendDirectoryChildren(Item *parent,
                               const PhSceneObjectDirectory *directory,
                               const std::string &parentId, ItemKind kind);
  std::string sceneIdForName(const QString &name) const;

  // Every node the outliner makes goes in through this: a new node of the
  // scene's kind (carrying `preset`'s component when one is named, else
  // called `name`), one step to undo, named apart from its siblings, placed
  // where the view looks (PhScene::placeNewNode).
  QModelIndex insertNode(const std::string &sceneId,
                         const std::string &parentId, const std::string &preset,
                         const std::string &name, const std::string &label);
  void beginNaming(const QString &objectId);

  std::function<std::vector<std::string>()> _sceneOrderProvider;
  PhSceneServer *_ss = nullptr;
  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  PhCommandServer *_cs = nullptr;
  void refreshAfterPublish();
  QModelIndex dropOne(const PhDragItem &item, const QModelIndex &parentIndex);
  PhSelectionModel *_selection = nullptr;
  uint64_t _historyCallbackId = 0;
  // History changes so far, counted on the thread that made them.
  std::shared_ptr<std::atomic<uint64_t>> _historyChanges =
      std::make_shared<std::atomic<uint64_t>>(0);
  // The node just made, and the history count right after making it.
  QString _namingObjectId;
  uint64_t _namingHistoryMark = 0;
  QString _searchText;
  SceneFilter _sceneFilter = SceneFilter::AllScenes;
  QString _activeSceneName;
  std::string _activeSceneId;
  QSet<QString> _expandedKeys;
  std::vector<QString> _lastSignature;
  std::vector<std::unique_ptr<Item>> _items;
  std::vector<Item *> _roots;
};
