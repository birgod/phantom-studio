#pragma once

#include "common/PhSelectionSet.hpp"
#include <asset/PhAsset.hpp>

#include <QAbstractListModel>
#include <QHash>
#include <QString>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class PhResourceServer;
class PhAssetServer;
class PhPreviewServer;

// What an import does about files of its names that are there already.
enum class PhImportClash { KeepBoth, Replace };

class PH_EDITOR_API PhAssetBrowserModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(
      QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
  Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)
  Q_PROPERTY(int selectedRow READ selectedRow NOTIFY selectedRowChanged)
  // Every selected item, by absolute path, across folders: what the tree and
  // the grid highlight and what Delete acts on.
  Q_PROPERTY(
      QStringList selectedPaths READ selectedPaths NOTIFY selectedPathsChanged)
  // Case-insensitive name filter. Non-empty prunes the whole tree to matches +
  // their ancestor folders (project-wide), like the outliner's search.
  Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY
                 searchTextChanged)
  // Persisted asset-view slider position (0 = tree, 1 = large grid). Stored in
  // PhEditorUiState so the chosen layout survives restarts.
  Q_PROPERTY(
      double viewZoom READ viewZoom WRITE setViewZoom NOTIFY viewZoomChanged)
  // Persisted sort: criterion + direction. Folders are always grouped first,
  // regardless of either (matches Unity/Unreal/Godot).
  Q_PROPERTY(int sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
  Q_PROPERTY(bool sortAscending READ sortAscending WRITE setSortAscending NOTIFY
                 sortChanged)
  // What a Cut put on the clipboard and the next paste will move, for the
  // views to dim. Empty once the clipboard holds anything else.
  Q_PROPERTY(QStringList cutPaths READ cutPaths NOTIFY cutPathsChanged)
  // The assets that hold something their files do not (PhAssetServer), by
  // canonical path: what the views mark as unsaved. Read through
  // isPathModified, which takes a path as the views have it.
  Q_PROPERTY(
      QStringList modifiedPaths READ modifiedPaths NOTIFY modifiedPathsChanged)
  // Where the last selected item is from (PhAssetOrigins::describe); empty for
  // what is from no asset site.
  Q_PROPERTY(QVariantMap selectedOrigin READ selectedOrigin NOTIFY
                 selectedPathsChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    PathRole,
    IsDirectoryRole,
    IsLoadedRole,
    AssetTypeRole,
    TypeNameRole,
    ThumbnailUrlRole,
    // Presentation resolved from the reflected type (see PhAssetTypeDesc), so
    // the delegates never branch on type names.
    IconRole,
    IconColorRole,
    BadgeRole,
    IsSceneRole,
    IsContainerRole,
    // Plugin-owned rows: shown, openable, never editable.
    IsReadOnlyRole,
    // Of what is from an asset site: PhAssetOrigins::licenseLabel, and whether
    // it is one to be agreed to.
    LicenseRole,
    IsRestrictedRole,
  };

  enum SortKey { SortName = 0, SortType, SortDate };
  Q_ENUM(SortKey)

  struct AssetNode {
    QString name;
    QString absolutePath;
    bool isDirectory = false;
    bool isVirtual = false;
    QString assetType;
    QString typeName; // raw reflected type name (empty for non-assets)
    QString thumbnailUrl;
    // Filled by styleNode() from the type's declared metadata.
    QString icon;
    QString iconColor;
    QString badge;
    QString license;
    bool isRestricted = false;
    bool isScene = false;
    bool isContainer = false;
    // Set on a plugin's whole subtree. Plugin assets belong to a bundle that a
    // plugin update replaces, so the browser offers no way to change them --
    // PhAssetServer refuses anyway, and an action that always fails is worse
    // than no action.
    bool readOnly = false;
    bool isLoaded = false;
    qint64 modifiedMs = 0; // file mtime, for date sorting (0 for virtual nodes)
    AssetNode *parent = nullptr;
    std::vector<std::unique_ptr<AssetNode>> children;
  };

  explicit PhAssetBrowserModel(QObject *parent = nullptr);

  void setResourceServer(PhResourceServer *rs);
  void setAssetServer(PhAssetServer *as);
  void setPreviewServer(PhPreviewServer *ts);

  QString rootPath() const;
  void setRootPath(const QString &path);
  QString currentPath() const;
  int selectedRow() const { return _selectedRow; }
  QStringList selectedPaths() const;
  QVariantMap selectedOrigin() const;
  Q_INVOKABLE void openLink(const QString &url);
  // The current folder's items in grid order: what a Shift range spans there.
  Q_INVOKABLE QStringList folderPaths() const;
  QString searchText() const { return _searchText; }
  void setSearchText(const QString &text);
  double viewZoom() const { return _viewZoom; }
  void setViewZoom(double zoom);
  int sortKey() const { return _sortKey; }
  void setSortKey(int key);
  bool sortAscending() const { return _sortAscending; }
  void setSortAscending(bool ascending);
  QStringList cutPaths() const { return _cutPaths; }
  QStringList modifiedPaths() const { return _modifiedPaths; }
  // `assetPath` as the engine tells it.
  void setAssetModified(const QString &assetPath, bool modified);
  // Has the picture of an asset made again if its file is newer.
  void renewThumbnail(const QString &canonicalPath);
  Q_INVOKABLE bool isPathModified(const QString &path) const;

  // Read-only access to the full asset tree for the companion tree model. The
  // pointer is owned here and is invalidated on every refresh(): the tree model
  // resets from treeAboutToRebuild() to treeRebuilt() and never caches child
  // pointers across it.
  const AssetNode *rootNode() const { return _rootNode.get(); }

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void navigateUp();
  Q_INVOKABLE void navigateInto(int row);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void selectAsset(int row);
  // Grid keyboard activation (Enter): folder -> navigate in, scene -> activate,
  // otherwise open. Mirrors the grid double-click dispatch.
  Q_INVOKABLE void activateRow(int row);

  // Path-based variants used by the tree view, which addresses items by
  // absolute path rather than by row in the current folder. Each resolves the
  // path to the current folder + row and reuses the row-based logic above.
  Q_INVOKABLE void navigateToPath(const QString &dirPath);
  Q_INVOKABLE void selectByPath(const QString &assetPath);
  // Lightweight tree selection: drives the inspector via assetSelected without
  // resetting the grid's list model, so rapid arrow-key navigation over folders
  // never thrashes (and corrupts) the tree's own row state.
  Q_INVOKABLE void previewSelectPath(const QString &path);
  // A click on `path`: `toggle` (Ctrl) adds or removes it, `range` (Shift)
  // selects from the last clicked item to it along `order`, the paths as the
  // view shows them; both together add the range. The last clicked item is
  // what the Property panel shows.
  Q_INVOKABLE void clickPath(const QString &path, bool toggle, bool range,
                             const QStringList &order);
  // The drag descriptor for a drag begun on `path`: the whole of `selected`
  // when the path is part of it (folders stay behind), otherwise the path
  // alone. The selection is an argument so that a QML binding on this
  // re-evaluates when it changes.
  Q_INVOKABLE QString dragFor(const QString &path, const QString &typeName,
                              const QStringList &selected) const;
  // Sync the grid's current folder to a tree path (folder -> into it, asset ->
  // its folder + select). Called once when the slider crosses into grid mode.
  Q_INVOKABLE void revealPath(const QString &path);
  // Whether the browser knows this path at all, so a caller can say why
  // nothing happened instead of failing quietly.
  Q_INVOKABLE bool hasPath(const QString &path) const;
  Q_INVOKABLE void activateByPath(const QString &assetPath);
  Q_INVOKABLE void openByPath(const QString &assetPath);
  // Tree keyboard/double-click activation for a non-folder: scene -> activate,
  // otherwise open.
  Q_INVOKABLE void openOrActivatePath(const QString &assetPath);
  // The one rename every panel goes through (browser, tree, outliner scene
  // rows, the Properties header): a script's class follows its file, and
  // assetRenamed tells whoever keys on the path.
  Q_INVOKABLE bool renameByPath(const QString &assetPath, const QString &name);
  Q_INVOKABLE void showContextMenuForPath(const QString &path);

  // Import through the engine's importer registry, into the folder the grid
  // shows. The mode-specific wrappers exist for QML; everything funnels into
  // importSources(), which takes a set at once: one refresh, one message for
  // what failed, and all of what came in selected. It asks first, once for the
  // set, when the import would write over something.
  using ImportSources = std::vector<std::pair<QString, PhAssetMode>>;
  bool importAsset(const QString &sourceUrl, PhAssetMode mode);
  bool importSources(const ImportSources &sources);
  // The same with the answer given. Replace is for what was there before:
  // of two files in the set with one name, the second is kept beside the first.
  // A file that takes long to read (a CAD file, Ph3dCodecInterface::
  // needsConversion) comes in by itself once it has been, in the background.
  bool importSources(const ImportSources &sources, PhImportClash clash);
  Q_INVOKABLE bool importAsReference(const QString &sourceUrl);
  Q_INVOKABLE bool importAsCopy(const QString &sourceUrl);
  // Re-run the importer that produced this asset, and read again what is open
  // of it.
  Q_INVOKABLE bool reimport(const QString &assetPath);
  // The same for what `path` stands for -- the whole selection when it is part
  // of it -- leaving out what no import made; says what failed.
  Q_INVOKABLE void reimportInteractive(const QString &path);
  Q_INVOKABLE void importWithDialog(const QStringList &sourceUrls);
  // Files dropped on `path` import into this folder: the folder itself, the
  // one an asset is in, or (empty path) the one the grid shows. Empty when
  // that folder cannot take them -- a plugin's, which is read-only. The same
  // answer a paste there gets.
  Q_INVOKABLE QString importDirFor(const QString &path) const;
  // importWithDialog into `destDir`, a folder importDirFor gave.
  Q_INVOKABLE void importInto(const QStringList &sourceUrls,
                              const QString &destDir);

  Q_INVOKABLE bool openAsset(const QString &assetPath);
  Q_INVOKABLE void activateScene(int row);
  Q_INVOKABLE QString displayTypeName(const QString &typeName) const;
  // Friendly default for a freshly created asset: "New " and the label above,
  // e.g. "PhWebcamTextureResource" -> "New Webcam Texture".
  Q_INVOKABLE QString defaultAssetName(const QString &typeName) const;

  Q_INVOKABLE QStringList availableAssetTypes() const;
  // `sourceExtension` picks the format for a type that offers several (a
  // script's language); empty takes the type's default. `variant` is the
  // engine class a new script extends, or what a new scene starts as; empty
  // takes the conventional one (PhAssetServer::createAsset).
  Q_INVOKABLE bool createAsset(const QString &typeName, const QString &fileName,
                               const QString &sourceExtension = {},
                               const QString &variant = {});
  Q_INVOKABLE bool createFolder(const QString &folderName);
  Q_INVOKABLE bool deleteItem(int row);
  Q_INVOKABLE bool renameItem(int row, const QString &newName);

  // Interactive create: no dialog — creates immediately then drops into inline
  // rename. `destDir` is the target folder (empty = the current folder); items
  // are always created into a folder, so the caller resolves a selected asset
  // to its containing folder (see createDirForPath).
  Q_INVOKABLE void createAssetInteractive(const QString &typeName,
                                          const QString &destDir = {},
                                          const QString &sourceExtension = {},
                                          const QString &variant = {});
  Q_INVOKABLE void createFolderInteractive(const QString &destDir = {});
  // Delete what `path` stands for -- the whole selection when it is part of
  // it -- after asking.
  Q_INVOKABLE void deleteInteractive(const QString &path);
  // The clipboard is the system's. Copy and Cut put what `path` stands for on
  // it -- the whole selection when it is part of it, and the selection when
  // `path` is empty. Paste lands it in the folder a create from `destPath`
  // would use (see createDirForPath): a copy as new assets, a cut by moving
  // the originals there, ids and all. Files copied in a file manager are
  // imported there instead.
  Q_INVOKABLE bool copyToClipboard(const QString &path = {});
  Q_INVOKABLE bool cutToClipboard(const QString &path = {});
  Q_INVOKABLE bool canPaste(const QString &destPath = {}) const;
  Q_INVOKABLE void pasteFromClipboard(const QString &destPath = {});
  // Copy what `path` stands for next to itself, without the clipboard.
  Q_INVOKABLE void duplicate(const QString &path = {});
  Q_INVOKABLE void importFileInteractive();
  // Containing-folder path for a create initiated from `path` (folder ->
  // itself, asset/container child -> nearest real folder, empty -> current
  // folder).
  Q_INVOKABLE QString createDirForPath(const QString &path) const;

  // Native context menus, shown at the global cursor position so they are not
  // clipped by the QQuickWidget panel. `row` is -1 for the empty area.
  Q_INVOKABLE void showContextMenu(int row);
  Q_INVOKABLE void showCreateAssetMenu(const QString &destDir = {});
  Q_INVOKABLE void showSortMenu();

signals:
  void rootPathChanged();
  void currentPathChanged();
  void selectedRowChanged();
  void selectedPathsChanged();
  void searchTextChanged();
  void viewZoomChanged();
  void sortChanged();
  void cutPathsChanged();
  void modifiedPathsChanged();
  // The asset tree is about to be rebuilt or reordered (refresh(), resort()):
  // every AssetNode pointer the companion tree model holds goes stale from
  // here, so it begins its reset now, before any is freed.
  void treeAboutToRebuild();
  // The new tree is in place; the tree model ends its reset.
  void treeRebuilt();
  void assetSelected(const QString &path);
  // Something outside the browser asked for this asset to be shown. Selecting
  // it in the model is not enough: whichever view is up has to put it on screen
  // and mark it, and the two views keep their own cursors.
  void assetRevealed(const QString &path, int row);
  void importFailed(const QString &message);
  void sceneAssetActivated(const QString &assetPath);
  // The opened asset's type declares an editor surface ("text", "script", ...).
  // The main window decides whether it has one and what to do with it.
  void assetEditorRequested(const QString &assetPath, const QString &surface);
  void renameRequested(int row);
  // Tree-view rename trigger: the inline editor there is addressed by path, not
  // by the grid's current-folder row.
  void renameRequestedPath(const QString &path);
  // A new asset/folder was just created. `row` addresses it in the current grid
  // folder; `path` is its absolute path for the tree. The panel routes the
  // inline rename to whichever view is visible.
  void createdItem(const QString &path, int row);
  // A paste landed; what it made is selected. `path` is the last of it and
  // `row` addresses that in the grid's folder, for the view to scroll to.
  void pastedItem(const QString &path, int row);
  void assetRenamed(const QString &oldPath, const QString &newPath);
  // An async thumbnail finished for the asset at this path; the node's
  // thumbnailUrl is already updated (the tree model refreshes from it).
  void thumbnailReady(const QString &path);

private:
  // GridView row (parent offset included) of the child asset with this base
  // name in the current folder, or -1. Used to focus a new/renamed asset.
  int rowForChildName(const QString &name) const;
  // Same, but for a sub-folder (directories are skipped by rowForChildName).
  int rowForChildDir(const QString &name) const;
  // Collision-free folder name in the current folder, auto-numbered like
  // uniqueAssetBaseName ("New Folder" -> "New Folder 1"). `excludePath` is the
  // folder being renamed, so its own name doesn't count as taken.
  QString uniqueFolderName(const QString &baseName,
                           const QString &excludePath = {}) const;

  int parentOffset() const;
  // Row (parent offset included) of the child in the current folder whose
  // absolute path matches, or -1. Used by the path-based tree helpers.
  int rowForPath(const QString &absolutePath) const;
  // Reference or Copy, asked once for all of `fileUrls`; none on Cancel.
  // `withFolders` says the drop also holds folders, which are always copied.
  std::optional<PhAssetMode> askImportMode(const QStringList &fileUrls,
                                           bool withFolders) const;
  // Replace or Keep Both, asked once for all of `paths`; none on Cancel.
  std::optional<PhImportClash> askImportClash(const QStringList &paths) const;
  // Build the shared asset context menu. `treePath` non-empty routes the Rename
  // action through renameRequestedPath (tree view); empty uses renameRequested
  // with `row` (grid view).
  void populateContextMenu(class QMenu &menu, int row, const QString &treePath);
  // Builds that menu and pops it up at the cursor without blocking.
  void popUpContextMenu(int row, const QString &treePath);
  QString pathForMenu(int row, const QString &treePath) const;
  bool isReadOnlyTarget(int row, const QString &treePath) const;
  // Returns those that failed.
  QStringList reimportAll(const QStringList &assetPaths);
  // What of targetsFor(path) can be reimported.
  QStringList reimportablesFor(const QString &path) const;
  // Append the verbs the asset's reflected type declares through
  // method_meta("assetAction"). No per-type editor code.
  void addAssetActions(class QMenu &menu, const QString &path);
  void runAssetAction(const QString &path, const struct PhAssetAction &action);
  QString pathForRow(int row) const;
  // Add "New <type>" actions to `parent`, grouped into category submenus
  // (reflection "category" metadata). Shared by both create-asset menus.
  void addCreateAssetActions(class QMenu *parent, const QString &dir);
  // Menu label and source extension per language, for a script type; empty for
  // every other type.
  std::vector<std::pair<QString, QString>>
  languagesFor(const QString &typeName) const;
  void buildTree(AssetNode *node);
  // Fill a node's icon/colour/badge/flags from its type's declared metadata.
  // Called once per node after assetType/typeName/isDirectory are set.
  static void styleNode(AssetNode &node);
  // True when the type (or one of its bases) is a PhScene.
  static bool isSceneType(const QString &typeName);
  // Coarse UI kind from the reflected type, e.g. "texture", "material".
  static QString displayCategory(const QString &typeName);
  // Prune the built tree to nodes matching _searchText (keeping ancestors of
  // matches). Returns whether `node` survives. No-op when the search is empty.
  bool pruneForSearch(AssetNode *node);
  // Sort a directory node's children by the current key, folders always first.
  void sortChildren(AssetNode *node);
  // Re-sort the whole tree in place and reset the views (no disk rescan).
  void resort();
  // Script assets list the classes they define as children. Unlike a container
  // asset this is NOT a directory: the script itself still opens in the editor
  // on double-click, and the classes are there to be expanded and dragged.
  void buildScriptClassChildren(AssetNode *assetNode,
                                const std::string &assetPath);
  void buildSceneContainerChildren(AssetNode *assetNode,
                                   const std::string &assetId);
  // Cached-thumbnail URL when fresh; otherwise queues async generation and
  // returns empty — applyThumbnail patches the node in when it lands.
  QString ensureThumbnail(const PhAsset &asset, const QString &assetPath);
  void applyThumbnail(const QString &assetPath, const QString &filePath);
  AssetNode *findNode(const QString &absolutePath) const;
  // Take `selection` as the selection and show its active item, when it is an
  // asset, in the Property panel.
  void applySelection(PhSelectionSet selection);
  // Drop the grid's row and the whole selection (the folder shown changed).
  void clearSelection();
  // After the tree is rebuilt: keep the selection, minus what is gone.
  void pruneSelection();
  // Delete one item without refreshing; false says why through importFailed.
  bool deleteNode(const AssetNode &node);
  // What an action begun on `path` acts on (the whole selection when it is
  // part of it), minus what is gone and what sits inside a folder in the set.
  QStringList targetsFor(const QString &path) const;
  // The folder a paste from `destPath` lands in, or empty when it can't land
  // anywhere (nothing open, or a plugin's read-only assets).
  QString pasteDirFor(const QString &destPath) const;
  bool putOnClipboard(const QString &path, bool cut);
  // The .asset files `node` is or holds, at any depth: what has a new path
  // when it moves or a folder above it is renamed.
  static QStringList assetPathsUnder(const AssetNode &node);
  // Re-read what a Cut left on the clipboard into _cutPaths.
  void syncCutPaths();
  // A paste or duplicate made `made` (the last one landing in `dir`): show
  // them, selected.
  void showPasted(const QString &dir, const QStringList &made);
  bool importSourcesTo(const QString &dir, const ImportSources &sources,
                       PhImportClash clash);
  // Whether reading `file` would hold the window up now: being converted in the
  // background, or in need of it. Asked once for each state of a file, so one
  // that cannot be converted is opened like any other and says why.
  bool needsConversion(const QString &file) const;
  // Converts it there unless that is under way; `done` comes on this thread.
  void convertInBackground(const QString &file, std::function<void()> done);

  static constexpr int kThumbnailSize = 128;

  PhResourceServer *_rs = nullptr;
  PhAssetServer *_as = nullptr;
  PhPreviewServer *_ts = nullptr;
  QString _rootPath;
  std::unique_ptr<AssetNode> _rootNode;
  AssetNode *_currentNode = nullptr;
  int _selectedRow = -1;
  PhSelectionSet _selection;
  QString _searchText;
  double _viewZoom = 0.4;
  int _sortKey = SortName;
  bool _sortAscending = true;
  QStringList _cutPaths;
  QStringList _modifiedPaths;
  // What waits for each file being converted, and when the files that have been
  // were last changed (ms).
  QHash<QString, std::vector<std::function<void()>>> _converting;
  QHash<QString, qint64> _converted;
};
