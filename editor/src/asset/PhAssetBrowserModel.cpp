#include "asset/PhAssetBrowserModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhAssetOrigins.hpp"
#include "common/PhDragItem.hpp"
#include "property/PhReflectedProperties.hpp"
#include "script/PhScriptCreate.hpp"
#include "settings/PhEditorUiState.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetAction.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <codec/PhCodecs.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/PhDropServer.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QQmlEngine>
#include <QUrl>
#include <QWidget>
#include <algorithm>
#include <unordered_set>

namespace {

// Asset icon tints resolved from the theme (see [color.asset]).
QString assetColor(const char *token) {
  auto *theme = PhEditor::instance().theme();
  const QColor c =
      theme ? theme->color(QStringLiteral("asset.") + QLatin1String(token))
            : QColor();
  return c.isValid() ? c.name() : QString();
}

QString displayTypeName(QString typeName) {
  // What kind of scene this is, before the suffix rules below get to it: they
  // chop a trailing "2d" / "3d", which for SceneComposite and Scene3d is the
  // entire difference between them -- the New menu offered two entries both
  // reading "Scene". Taken from the type's own PhMeta::SceneKind, so a scene
  // kind a plugin adds names itself.
  const QString sceneKind = QString::fromStdString(
      PhAssetTypes::describe(typeName.toStdString()).sceneKind);

  typeName = phReflectedTypeName(typeName);

  for (const QString &suffix :
       {QStringLiteral("Resource"), QStringLiteral("LayerComponent"),
        QStringLiteral("Component3d"), QStringLiteral("Component"),
        QStringLiteral("2d"), QStringLiteral("3d")}) {
    if (typeName.endsWith(suffix)) {
      typeName.chop(suffix.size());
      if (suffix == QStringLiteral("Resource"))
        continue;
      break;
    }
  }

  QString out;
  for (int i = 0; i < typeName.size(); ++i) {
    const QChar c = typeName[i];
    if (i > 0) {
      const QChar p = typeName[i - 1];
      const bool boundary =
          (p.isLower() && c.isUpper()) || (p.isLetter() && c.isDigit());
      if (boundary)
        out += ' ';
    }
    out += c;
  }
  if (out.isEmpty())
    out = typeName;

  // The kind leads: "3D Scene" (whose "3d" the suffix rule ate), "Graph Scene",
  // "Composite Scene" (whose name puts it last).
  if (!sceneKind.isEmpty()) {
    out.remove(sceneKind);
    out = QStringLiteral("%1 %2").arg(sceneKind, out.simplified());
  }
  return out;
}

// "New Asset" submenu label. The group itself is resolved through the type's
// base-class chain (PhAssetTypeDesc), so a family's leaf types inherit the
// base's group; uncategorized types fall into the catch-all.
QString assetCategory(const QString &typeName) {
  const std::string &group =
      PhAssetTypes::describe(typeName.toStdString()).group;
  return group.empty() ? QStringLiteral("Other")
                       : QString::fromStdString(group);
}

} // namespace

PhAssetBrowserModel::PhAssetBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {
  if (const auto *ui = phUiState()) {
    _viewZoom = ui->assetViewZoom;
    _sortKey = std::clamp(ui->assetSortKey, int{SortName}, int{SortDate});
    _sortAscending = ui->assetSortAscending;
  }
  // A cut stays dimmed only while the clipboard still holds it: copying
  // anything else, here or in another application, calls it off.
  if (auto *clipboard = QGuiApplication::clipboard())
    connect(clipboard, &QClipboard::dataChanged, this,
            &PhAssetBrowserModel::syncCutPaths);
}

void PhAssetBrowserModel::setViewZoom(double zoom) {
  zoom = std::clamp(zoom, 0.0, 1.0);
  if (qFuzzyCompare(_viewZoom, zoom))
    return;
  _viewZoom = zoom;
  if (auto *ui = phUiState()) {
    ui->assetViewZoom = zoom;
    phPersistUiState();
  }
  emit viewZoomChanged();
}

void PhAssetBrowserModel::setSortKey(int key) {
  key = std::clamp(key, int{SortName}, int{SortDate});
  if (_sortKey == key)
    return;
  _sortKey = key;
  if (auto *ui = phUiState()) {
    ui->assetSortKey = key;
    phPersistUiState();
  }
  emit sortChanged();
  resort();
}

void PhAssetBrowserModel::setSortAscending(bool ascending) {
  if (_sortAscending == ascending)
    return;
  _sortAscending = ascending;
  if (auto *ui = phUiState()) {
    ui->assetSortAscending = ascending;
    phPersistUiState();
  }
  emit sortChanged();
  resort();
}

void PhAssetBrowserModel::sortChildren(AssetNode *node) {
  auto less = [this](const std::unique_ptr<AssetNode> &a,
                     const std::unique_ptr<AssetNode> &b) {
    // Real folders always group above everything else, in both directions.
    const bool af = a->assetType == "directory";
    const bool bf = b->assetType == "directory";
    if (af != bf)
      return af;
    int c = 0;
    switch (_sortKey) {
    case SortType:
      c = QString::compare(a->assetType, b->assetType, Qt::CaseInsensitive);
      break;
    case SortDate:
      c = a->modifiedMs < b->modifiedMs
              ? -1
              : (a->modifiedMs > b->modifiedMs ? 1 : 0);
      break;
    default:
      break;
    }
    if (c == 0)
      c = QString::localeAwareCompare(a->name, b->name);
    return _sortAscending ? c < 0 : c > 0;
  };
  std::stable_sort(node->children.begin(), node->children.end(), less);
}

void PhAssetBrowserModel::resort() {
  if (!_rootNode)
    return;
  emit treeAboutToRebuild();
  beginResetModel();
  std::function<void(AssetNode *)> rec = [&](AssetNode *n) {
    // Only re-sort levels populated from the filesystem; a scene container's
    // virtual children keep their natural mesh/material/texture grouping.
    if (n->assetType == "directory")
      sortChildren(n);
    for (auto &c : n->children)
      rec(c.get());
  };
  rec(_rootNode.get());
  emit treeRebuilt();
  endResetModel();
  pruneSelection();
}

void PhAssetBrowserModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }
void PhAssetBrowserModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhAssetBrowserModel::setPreviewServer(PhPreviewServer *ts) { _ts = ts; }

int PhAssetBrowserModel::parentOffset() const {
  return (_currentNode && _currentNode->parent) ? 1 : 0;
}

int PhAssetBrowserModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid() || !_currentNode)
    return 0;
  return static_cast<int>(_currentNode->children.size()) + parentOffset();
}

QVariant PhAssetBrowserModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || !_currentNode)
    return {};
  int row = index.row();
  const int offset = parentOffset();
  if (row == 0 && offset == 1) {
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
      return QString("..");
    case PathRole:
      return _currentNode->parent->absolutePath;
    case IsDirectoryRole:
      return true;
    case IsLoadedRole:
      return false;
    case AssetTypeRole:
      return QString("parent");
    case TypeNameRole:
      return QString{};
    case ThumbnailUrlRole:
      return QString{};
    case IconRole:
      return QString("folder-up");
    case IconColorRole:
      return assetColor("parentFolder");
    case BadgeRole:
      return QString("FILE");
    case IsSceneRole:
    case IsContainerRole:
    case IsReadOnlyRole:
    case IsRestrictedRole:
      return false;
    case LicenseRole:
      return QString{};
    default:
      return {};
    }
  }
  const int childRow = row - offset;
  if (childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return {};
  const AssetNode &n = *_currentNode->children[childRow];
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:
    return n.name;
  case PathRole:
    return n.absolutePath;
  case IsDirectoryRole:
    return n.isDirectory;
  case IsLoadedRole:
    return n.isLoaded;
  case AssetTypeRole:
    return n.assetType;
  case TypeNameRole:
    return n.typeName;
  case ThumbnailUrlRole:
    return n.thumbnailUrl;
  case IconRole:
    return n.icon;
  case IconColorRole:
    return n.iconColor;
  case BadgeRole:
    return n.badge;
  case IsSceneRole:
    return n.isScene;
  case IsContainerRole:
    return n.isContainer;
  case IsReadOnlyRole:
    return n.readOnly;
  case LicenseRole:
    return n.license;
  case IsRestrictedRole:
    return n.isRestricted;
  default:
    return {};
  }
}

QHash<int, QByteArray> PhAssetBrowserModel::roleNames() const {
  return {
      {NameRole, "fileName"},
      {PathRole, "filePath"},
      {IsDirectoryRole, "isDirectory"},
      {IsLoadedRole, "isLoaded"},
      {AssetTypeRole, "assetType"},
      {TypeNameRole, "typeName"},
      {ThumbnailUrlRole, "thumbnailUrl"},
      {IconRole, "icon"},
      {IconColorRole, "iconColor"},
      {BadgeRole, "badge"},
      {IsSceneRole, "isScene"},
      {IsContainerRole, "isContainer"},
      {IsReadOnlyRole, "isReadOnly"},
      {LicenseRole, "license"},
      {IsRestrictedRole, "isRestricted"},
  };
}

QString PhAssetBrowserModel::rootPath() const { return _rootPath; }

void PhAssetBrowserModel::setRootPath(const QString &path) {
  if (_rootPath == path)
    return;
  _rootPath = path;
  _converted.clear(); // what is made of a file is kept in the project
  QDir().mkpath(path);
  emit rootPathChanged();
  refresh();
}

QString PhAssetBrowserModel::currentPath() const {
  return _currentNode ? _currentNode->absolutePath : QString{};
}

void PhAssetBrowserModel::setSearchText(const QString &text) {
  if (_searchText == text)
    return;
  _searchText = text;
  emit searchTextChanged();
  refresh(); // rebuild + prune to matches
}

void PhAssetBrowserModel::navigateUp() {
  if (!_currentNode || !_currentNode->parent)
    return;
  beginResetModel();
  _currentNode = _currentNode->parent;
  endResetModel();
  emit currentPathChanged();
  clearSelection();
}

void PhAssetBrowserModel::navigateInto(int row) {
  if (!_currentNode)
    return;
  const int offset = parentOffset();
  if (row == 0 && offset == 1) {
    navigateUp();
    return;
  }
  const int childRow = row - offset;
  if (childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return;
  AssetNode *child = _currentNode->children[childRow].get();
  if (!child->isDirectory)
    return;
  beginResetModel();
  _currentNode = child;
  endResetModel();
  emit currentPathChanged();
  clearSelection();
}

void PhAssetBrowserModel::selectAsset(int row) {
  const int offset = parentOffset();
  const int childRow = row - offset;
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size())) {
    clearSelection();
    return;
  }
  const AssetNode &n = *_currentNode->children[childRow];
  const bool hasAsset = _as && _as->findByPath(n.absolutePath.toStdString());
  if (n.isDirectory && !hasAsset) {
    clearSelection();
    return;
  }
  _selectedRow = row;
  emit selectedRowChanged();
  applySelection(PhSelectionSet(n.absolutePath.toStdString()));
}

QString PhAssetBrowserModel::dragFor(const QString &path,
                                     const QString &typeName,
                                     const QStringList &selected) const {
  std::vector<PhDragItem> items;
  if (selected.contains(path)) {
    for (const QString &other : selected) {
      if (other == path) {
        items.push_back(PhDragItem::asset(path, typeName));
      } else if (const AssetNode *node = findNode(other);
                 node && !node->isDirectory && !node->typeName.isEmpty()) {
        items.push_back(PhDragItem::asset(other, node->typeName));
      }
    }
  } else {
    items.push_back(PhDragItem::asset(path, typeName));
  }
  return PhDragItem::describe(items);
}

QStringList PhAssetBrowserModel::selectedPaths() const {
  QStringList paths;
  for (const auto &path : _selection.ids())
    paths << QString::fromStdString(path);
  return paths;
}

QVariantMap PhAssetBrowserModel::selectedOrigin() const {
  const std::string &active = _selection.active();
  if (!_as || active.empty())
    return {};
  const PhAsset *asset = _as->findByPath(active);
  // A part of a model is from where the model is.
  if (!asset)
    asset = _as->findByPath(PhSubAsset::ownerOf(active));
  return asset ? PhAssetOrigins::describe(asset->origin) : QVariantMap();
}

void PhAssetBrowserModel::openLink(const QString &url) {
  PhAssetOrigins::openPage(url);
}

QStringList PhAssetBrowserModel::folderPaths() const {
  QStringList paths;
  if (_currentNode)
    for (const auto &child : _currentNode->children)
      paths << child->absolutePath;
  return paths;
}

void PhAssetBrowserModel::clickPath(const QString &path, bool toggle,
                                    bool range, const QStringList &order) {
  if (path.isEmpty() || !findNode(path))
    return;
  PhSelectionSet next = _selection;
  const std::string target = path.toStdString();
  if (range) {
    std::vector<std::string> rows;
    for (const QString &row : order)
      rows.push_back(row.toStdString());
    next.selectRange(target, rows, toggle);
  } else {
    next.apply(toggle ? PhSelectOp::Toggle : PhSelectOp::Replace,
               std::span(&target, 1));
  }
  applySelection(std::move(next));
}

void PhAssetBrowserModel::applySelection(PhSelectionSet selection) {
  const bool changed = selection != _selection;
  _selection = std::move(selection);
  if (changed)
    emit selectedPathsChanged();
  // Plain folders clear the asset inspector; assets show in it. A container
  // that expands like a folder (e.g. a 3D scene container) still backs a real
  // asset, so it selects like one.
  const QString active = QString::fromStdString(_selection.active());
  AssetNode *node = active.isEmpty() ? nullptr : findNode(active);
  const bool hasAsset =
      node && _as && _as->findByPath(node->absolutePath.toStdString());
  emit assetSelected(node && (!node->isDirectory || hasAsset) ? active
                                                              : QString{});
}

void PhAssetBrowserModel::pruneSelection() {
  _selectedRow = -1;
  emit selectedRowChanged();
  std::vector<std::string> gone;
  for (const auto &path : _selection.ids())
    if (!findNode(QString::fromStdString(path)))
      gone.push_back(path);
  if (gone.empty())
    return;
  const bool activeGone =
      std::ranges::find(gone, _selection.active()) != gone.end();
  _selection.apply(PhSelectOp::Remove, gone);
  emit selectedPathsChanged();
  // The Property panel may be showing the asset that went.
  if (activeGone)
    emit assetSelected({});
}

void PhAssetBrowserModel::clearSelection() {
  _selectedRow = -1;
  emit selectedRowChanged();
  applySelection({});
}

int PhAssetBrowserModel::rowForPath(const QString &absolutePath) const {
  if (!_currentNode)
    return -1;
  const int offset = parentOffset();
  for (size_t i = 0; i < _currentNode->children.size(); ++i)
    if (_currentNode->children[i]->absolutePath == absolutePath)
      return static_cast<int>(i) + offset;
  return -1;
}

void PhAssetBrowserModel::navigateToPath(const QString &dirPath) {
  AssetNode *node = findNode(dirPath);
  if (!node || !node->isDirectory || node == _currentNode)
    return;
  beginResetModel();
  _currentNode = node;
  endResetModel();
  emit currentPathChanged();
  // The grid's row is of the folder it left. The selection is by path and may
  // span folders (the tree's), so it stays.
  _selectedRow = -1;
  emit selectedRowChanged();
}

void PhAssetBrowserModel::selectByPath(const QString &assetPath) {
  AssetNode *node = findNode(assetPath);
  if (!node)
    return;
  // Mirror the grid onto the asset's folder, then select it there so the
  // inspector and selectedRow highlight stay consistent with the tree click.
  if (node->parent)
    navigateToPath(node->parent->absolutePath);
  const int row = rowForPath(assetPath);
  if (row >= 0)
    selectAsset(row);
  else
    emit assetSelected(assetPath);
  emit assetRevealed(assetPath, row);
}

void PhAssetBrowserModel::previewSelectPath(const QString &path) {
  // No model reset here -- that is what made arrow-navigation over folders
  // unstable.
  applySelection(path.isEmpty() || !findNode(path)
                     ? PhSelectionSet()
                     : PhSelectionSet(path.toStdString()));
}

bool PhAssetBrowserModel::hasPath(const QString &path) const {
  return !path.isEmpty() && findNode(path) != nullptr;
}

void PhAssetBrowserModel::revealPath(const QString &path) {
  AssetNode *node = path.isEmpty() ? nullptr : findNode(path);
  if (!node)
    return;
  if (node->isDirectory)
    navigateToPath(path);
  else
    selectByPath(path);
}

void PhAssetBrowserModel::activateByPath(const QString &assetPath) {
  AssetNode *node = findNode(assetPath);
  if (!node || node->isDirectory)
    return;
  emit sceneAssetActivated(node->absolutePath);
}

void PhAssetBrowserModel::openByPath(const QString &assetPath) {
  openAsset(assetPath);
}

void PhAssetBrowserModel::openOrActivatePath(const QString &assetPath) {
  AssetNode *node = findNode(assetPath);
  if (!node || node->isDirectory)
    return;
  if (isSceneType(node->typeName))
    emit sceneAssetActivated(node->absolutePath);
  else
    openAsset(node->absolutePath);
}

void PhAssetBrowserModel::activateRow(int row) {
  const int offset = parentOffset();
  if (row == 0 && offset == 1) {
    navigateUp();
    return;
  }
  const int childRow = row - offset;
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return;
  const AssetNode &n = *_currentNode->children[childRow];
  if (n.isDirectory)
    navigateInto(row);
  else if (isSceneType(n.typeName))
    emit sceneAssetActivated(n.absolutePath);
  else
    openAsset(n.absolutePath);
}

void PhAssetBrowserModel::showContextMenuForPath(const QString &path) {
  AssetNode *node = path.isEmpty() ? nullptr : findNode(path);
  if (!node) {
    showContextMenu(-1);
    return;
  }
  if (node->parent)
    navigateToPath(node->parent->absolutePath);
  popUpContextMenu(rowForPath(path), path);
}

void PhAssetBrowserModel::refresh() {
  if (_rootPath.isEmpty())
    return;

  const QString savedPath =
      _currentNode ? _currentNode->absolutePath : QString{};

  if (_as)
    _as->scanDirectory(_rootPath.toStdString());

  emit treeAboutToRebuild();
  beginResetModel();
  _currentNode = nullptr;

  // A holder above the real roots, not a directory of its own: the tree panel
  // shows its children as the top-level rows, so the project's assets and each
  // plugin's read-only bundle sit side by side (Unity's Assets / Packages).
  _rootNode = std::make_unique<AssetNode>();
  _rootNode->isDirectory = true;
  _rootNode->isVirtual = true;
  _rootNode->assetType = "directory";

  auto addRoot = [this](const QString &path, const QString &name,
                        bool readOnly) -> AssetNode * {
    auto node = std::make_unique<AssetNode>();
    node->name = name;
    node->absolutePath = QDir(path).absolutePath();
    node->isDirectory = true;
    node->assetType = "directory";
    node->readOnly = readOnly;
    node->parent = _rootNode.get();
    styleNode(*node);
    AssetNode *raw = node.get();
    _rootNode->children.push_back(std::move(node));
    buildTree(raw);
    return raw;
  };

  AssetNode *projectRoot =
      addRoot(_rootPath, QFileInfo(_rootPath).fileName(), false);

  // Plugin bundles the AssetServer has mounted. Named after the plugin rather
  // than after its directory, which is always called "assets".
  if (_as) {
    auto &plugins = PhEditor::engine().getSubsystem<PhPluginServer>();
    for (const PhAssetMount &mount : _as->mounts()) {
      // Of a plugin running on that the project does not use.
      if (!mount.offered)
        continue;
      const PhPluginInfo *info = plugins.pluginInfo(mount.pluginId);
      addRoot(QString::fromStdString(mount.root),
              QString::fromStdString(info ? info->name : mount.pluginId), true);
    }
  }

  // The project's folder stays, whatever the search leaves in it: it is where
  // the browser is when nothing else is, and freeing it left _currentNode on a
  // node that was gone.
  if (!_searchText.isEmpty())
    std::erase_if(_rootNode->children, [&](const auto &root) {
      return !pruneForSearch(root.get()) && root.get() != projectRoot;
    });

  _currentNode = savedPath.isEmpty() ? nullptr : findNode(savedPath);
  // The project's own assets, not the holder: the browser opens where it
  // always did, and the plugin sections are one step up.
  if (!_currentNode)
    _currentNode = projectRoot;

  // The tree is whole again before the list's reset runs QML, which may read
  // the tree (a rename field losing focus): reset after, it would still hold
  // indexes into the nodes just freed.
  emit treeRebuilt();
  endResetModel();
  emit currentPathChanged();
  pruneSelection();

  // Drop cached thumbnails for assets that no longer exist (deleted this
  // session or externally, or orphaned from a previous run).
  if (_ts && _as) {
    std::unordered_set<std::string> validIds;
    for (const PhAsset *asset : _as->allAssets())
      validIds.insert(asset->id);
    _ts->sweepCache(validIds);
  }
}

void PhAssetBrowserModel::buildTree(AssetNode *node) {
  QDir dir(node->absolutePath);
  if (!dir.exists())
    return;

  const auto entries =
      dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                        QDir::DirsFirst | QDir::Name);

  auto &instancer = PhEditor::engine().getSubsystem<PhDropServer>();
  for (const QFileInfo &fi : entries) {
    const QString suffix = fi.suffix().toLower();
    // Show engine asset/prefab files, plus any file a plugin can import into
    // the scene (e.g. a MuJoCo MJCF), so those can be dragged in.
    const bool importable = instancer.hasFileImporter3d(suffix.toStdString());
    // importAsCopy copies the source next to a <name>.asset; hide the raw copy
    // so the .asset entry (which routes to the same importer) is the only one.
    bool backedByAsset = false;
    if (importable && _as) {
      const QString assetPath =
          QDir(fi.absolutePath()).filePath(fi.completeBaseName() + ".asset");
      if (const PhAsset *asset = _as->findByPath(assetPath.toStdString())) {
        const QString source =
            QString::fromStdString(PhAssetServer::resolveSource(*asset));
        backedByAsset =
            QFileInfo(source).canonicalFilePath() == fi.canonicalFilePath();
      }
    }
    if (!fi.isDir() && suffix != "asset" && suffix != "prefab" &&
        (!importable || backedByAsset))
      continue;

    auto child = std::make_unique<AssetNode>();
    child->absolutePath = fi.absoluteFilePath();
    child->isDirectory = fi.isDir();
    child->modifiedMs = fi.lastModified().toMSecsSinceEpoch();
    child->parent = node;
    // Inherited down the whole subtree: read-only is a property of the root
    // a node sits under, not of the node.
    child->readOnly = node->readOnly;

    if (fi.isDir()) {
      child->name = fi.fileName();
      child->assetType = "directory";
      buildTree(child.get());
    } else {
      const PhAsset *asset =
          _as ? _as->findByPath(fi.absoluteFilePath().toStdString()) : nullptr;
      if (asset) {
        // originalName is the clean base name (no extension); use it verbatim
        // so dotted names aren't truncated. Fall back to the file's base name.
        child->name = asset->originalName.empty()
                          ? fi.completeBaseName()
                          : QString::fromStdString(asset->originalName);
        // Map the reflected type name to a coarse display category for the UI.
        child->typeName = QString::fromStdString(asset->typeName);
        child->assetType = displayCategory(child->typeName);
        child->isLoaded = _rs ? _rs->isCreated(asset->id) : false;
        child->license = PhAssetOrigins::licenseLabel(asset->origin);
        child->isRestricted = asset->origin.isRestricted();
        child->thumbnailUrl = ensureThumbnail(*asset, child->absolutePath);
        if (PhTypeRegistry::isDerivedFrom(asset->typeName, "ScriptResource"))
          buildScriptClassChildren(child.get(),
                                   fi.absoluteFilePath().toStdString());
        // A container browses as a folder of its published subresources.
        if (PhAssetTypes::describe(asset->typeName).isContainer) {
          child->isDirectory = true;
          const QString source =
              QString::fromStdString(PhAssetServer::resolveSource(*asset));
          if (_as && _rs && !_rs->isCreated(asset->id) &&
              needsConversion(source)) {
            // Listed empty until then.
            if (!_converting.contains(source))
              convertInBackground(source, [this] { refresh(); });
          } else if (_as && _rs) {
            _as->openAsset(fi.absoluteFilePath().toStdString());
            child->isLoaded = _rs->isCreated(asset->id);
            buildSceneContainerChildren(child.get(), asset->id);
          }
        }
      } else {
        child->name = fi.completeBaseName();
        child->assetType = suffix == "prefab" ? "prefab" : "file";
      }
    }

    styleNode(*child);
    node->children.push_back(std::move(child));
  }

  sortChildren(node);
}

bool PhAssetBrowserModel::pruneForSearch(AssetNode *node) {
  const bool selfMatch = node->name.contains(_searchText, Qt::CaseInsensitive);
  // A matching folder/container keeps all of its contents browsable.
  if (selfMatch && node->isDirectory)
    return true;
  auto &ch = node->children;
  for (auto it = ch.begin(); it != ch.end();) {
    if (pruneForSearch(it->get()))
      ++it;
    else
      it = ch.erase(it);
  }
  return selfMatch || !ch.empty();
}

void PhAssetBrowserModel::buildScriptClassChildren(
    AssetNode *assetNode, const std::string &assetPath) {
  if (!assetNode || !_as)
    return;
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();

  auto script =
      std::dynamic_pointer_cast<PhScriptResource>(_as->openAsset(assetPath));
  if (!script)
    return;

  const auto classes = scripting.classesOfScript(script);

  // Only when there is a choice to make. A file with one class *is* that class,
  // and expanding it to a single child named almost the same thing says nothing
  // -- dropping the file already attaches the class it holds, and the class
  // rows exist so a file with several can be told apart.
  if (classes.size() < 2)
    return;

  for (const PhScriptClass &cls : classes) {
    auto item = std::make_unique<AssetNode>();
    item->name = QString::fromStdString(cls.name);
    // Same "<asset>#<fragment>" shape the container subresources use, so drag
    // and drop needs nothing new to carry a class.
    item->absolutePath = QString::fromStdString(PhSubAsset::makeId(
        assetNode->absolutePath.toStdString(), "class:" + cls.name));
    item->isVirtual = true;
    item->typeName = assetNode->typeName;
    item->assetType = displayCategory(item->typeName);
    item->isLoaded = true;
    item->parent = assetNode;
    styleNode(*item);
    // The class, not the file: a distinct icon keeps the two apart in the tree.
    item->icon = QStringLiteral("code");
    assetNode->children.push_back(std::move(item));
  }
}

void PhAssetBrowserModel::buildSceneContainerChildren(
    AssetNode *assetNode, const std::string &assetId) {
  if (!assetNode || !_rs) {
    return;
  }

  auto sceneContainer = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      _rs->findById(assetId));
  if (!sceneContainer || !sceneContainer->isLoaded()) {
    return;
  }

  // Subresources are listed flat under the container (no Mesh/Material/Texture
  // folders); the per-item asset type still drives the icon. Thumbnails go
  // through a synthetic sub-asset keyed by the published global id
  // ("<containerId>#<localId>"), backed by the owner's source file.
  const PhAsset *owner = _as ? _as->findById(assetId) : nullptr;
  auto addItem = [&](const QString &name, const QString &fragment,
                     const char *typeName) {
    auto item = std::make_unique<AssetNode>();
    item->name = name;
    item->absolutePath = QString::fromStdString(PhSubAsset::makeId(
        assetNode->absolutePath.toStdString(), fragment.toStdString()));
    item->isDirectory = false;
    item->isVirtual = true;
    item->typeName = QString::fromLatin1(typeName);
    item->assetType = displayCategory(item->typeName);
    item->isLoaded = true;
    item->parent = assetNode;
    if (owner) {
      PhAsset subAsset;
      subAsset.id = PhSubAsset::makeId(assetId, fragment.toStdString());
      subAsset.typeName = typeName;
      subAsset.mode = owner->mode;
      subAsset.source = owner->source;
      item->thumbnailUrl = ensureThumbnail(subAsset, item->absolutePath);
    }
    styleNode(*item);
    assetNode->children.push_back(std::move(item));
  };

  for (const auto &mesh : sceneContainer->meshes())
    addItem(QString::fromStdString(mesh.name.empty() ? mesh.id : mesh.name),
            "mesh:" + QString::fromStdString(mesh.id), "Mesh3dResource");
  for (const auto &material : sceneContainer->materials())
    addItem(QString::fromStdString(material.name.empty() ? material.id
                                                         : material.name),
            "mat:" + QString::fromStdString(material.id),
            material.material->typeInfo()->name().c_str());
  for (const auto &texture : sceneContainer->textures())
    addItem(QString::fromStdString(texture.name.empty() ? texture.id
                                                        : texture.name),
            "tex:" + QString::fromStdString(texture.id), "TextureResource");
  for (const auto &animation : sceneContainer->animations())
    addItem(QString::fromStdString(animation.name.empty() ? animation.id
                                                          : animation.name),
            "anim:" + QString::fromStdString(animation.id),
            "AnimationClipResource");
}

namespace {

// Version query busts QML's image cache when a thumbnail is regenerated; the
// file reader itself ignores it.
QString thumbnailUrl(const QString &filePath) {
  if (filePath.isEmpty())
    return {};
  return QUrl::fromLocalFile(filePath).toString() + "?v=" +
         QString::number(
             QFileInfo(filePath).lastModified().toMSecsSinceEpoch());
}

} // namespace

QString PhAssetBrowserModel::ensureThumbnail(const PhAsset &asset,
                                             const QString &assetPath) {
  if (!_ts)
    return {};
  // A fresh cached file is served even for types without a provider: live
  // previews snapshot streaming textures (webcam / render targets) into the
  // cache via storeThumbnail.
  const std::string cached = _ts->cachedPath(asset, kThumbnailSize);
  if (!cached.empty())
    return thumbnailUrl(QString::fromStdString(cached));
  if (!_ts->supports(asset))
    return {};
  QPointer<PhAssetBrowserModel> self(this);
  const std::string generated = _ts->requestThumbnail(
      asset, kThumbnailSize, [self, assetPath](const std::string &file) {
        if (file.empty() || !self)
          return;
        const QString path = QString::fromStdString(file);
        QMetaObject::invokeMethod(
            self,
            [self, assetPath, path] {
              if (self)
                self->applyThumbnail(assetPath, path);
            },
            Qt::QueuedConnection);
      });
  return thumbnailUrl(QString::fromStdString(generated));
}

void PhAssetBrowserModel::applyThumbnail(const QString &assetPath,
                                         const QString &filePath) {
  AssetNode *node = findNode(assetPath);
  if (!node)
    return;
  node->thumbnailUrl = thumbnailUrl(filePath);
  const int row = rowForPath(assetPath);
  if (row >= 0)
    emit dataChanged(index(row), index(row), {ThumbnailUrlRole});
  emit thumbnailReady(assetPath);
}

PhAssetBrowserModel::AssetNode *
PhAssetBrowserModel::findNode(const QString &absolutePath) const {
  if (!_rootNode)
    return nullptr;
  std::function<AssetNode *(AssetNode *)> search =
      [&](AssetNode *node) -> AssetNode * {
    if (node->absolutePath == absolutePath)
      return node;
    for (auto &child : node->children)
      if (auto *found = search(child.get()))
        return found;
    return nullptr;
  };
  return search(_rootNode.get());
}

namespace {
QString normalizeUrl(const QString &url) {
  return url.startsWith("file://") ? QUrl(url).toLocalFile() : url;
}
} // namespace

// One import path for files, folders, copies and references: the engine picks
// the importer, we only choose the mode and reveal what came back.
bool PhAssetBrowserModel::importAsset(const QString &sourceUrl,
                                      PhAssetMode mode) {
  return importSources({{sourceUrl, mode}});
}

bool PhAssetBrowserModel::importSources(const ImportSources &sources) {
  QStringList clashing;
  if (_as && _currentNode)
    for (const auto &[url, mode] : sources)
      for (const std::string &path : _as->importWouldReplace(
               normalizeUrl(url).toStdString(),
               _currentNode->absolutePath.toStdString(), mode))
        clashing << QString::fromStdString(path);
  clashing.removeDuplicates();
  PhImportClash clash = PhImportClash::KeepBoth;
  if (!clashing.isEmpty()) {
    const std::optional<PhImportClash> chosen = askImportClash(clashing);
    if (!chosen)
      return false;
    clash = *chosen;
  }
  return importSources(sources, clash);
}

bool PhAssetBrowserModel::importSources(const ImportSources &sources,
                                        PhImportClash clash) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString dir = _currentNode->absolutePath;
  ImportSources ready;
  bool waits = false;
  for (const auto &source : sources) {
    const QString file = normalizeUrl(source.first);
    if (!needsConversion(file)) {
      ready.push_back(source);
      continue;
    }
    waits = true;
    convertInBackground(file, [this, dir, source, clash] {
      // Unless the folder went meanwhile, or the project with it.
      if (findNode(dir))
        importSourcesTo(dir, {source}, clash);
    });
  }
  return ready.empty() ? waits : importSourcesTo(dir, ready, clash);
}

bool PhAssetBrowserModel::needsConversion(const QString &file) const {
  if (_converting.contains(file))
    return true;
  const QFileInfo info(file);
  if (!info.isFile() ||
      _converted.value(file, -1) == info.lastModified().toMSecsSinceEpoch())
    return false;
  const Ph3dCodecInterface *codec =
      Ph3dCodecForExtension(info.suffix().toStdString());
  return codec && codec->needsConversion(file.toStdString());
}

void PhAssetBrowserModel::convertInBackground(const QString &file,
                                              std::function<void()> done) {
  auto &waiting = _converting[file];
  waiting.push_back(std::move(done));
  if (waiting.size() > 1)
    return;
  const qint64 changed = QFileInfo(file).lastModified().toMSecsSinceEpoch();
  auto finished = [self = QPointer<PhAssetBrowserModel>(this), file, changed,
                   root = _rootPath] {
    if (!self)
      return;
    if (self->_rootPath == root)
      self->_converted[file] = changed;
    for (const auto &each : self->_converting.take(file))
      each();
  };
  PhEngine &engine = PhEditor::engine();
  engine.getSubsystem<PhResourceServer>().runInBackground(
      [&engine, path = file.toStdString(), finished = std::move(finished)] {
        // For what the codec keeps of it; whoever opens the file reads that.
        const std::string extension =
            PhFilePath::toUtf8(PhFilePath::fromUtf8(path).extension());
        if (const Ph3dCodecInterface *codec =
                Ph3dCodecForExtension(extension)) {
          Ph3dDecodeResult result;
          codec->decode(path, result);
        }
        engine.post(finished);
      });
}

bool PhAssetBrowserModel::importSourcesTo(const QString &dir,
                                          const ImportSources &sources,
                                          PhImportClash clash) {
  const auto wouldReplace = [&](const QString &url, PhAssetMode mode) {
    return _as->importWouldReplace(normalizeUrl(url).toStdString(),
                                   dir.toStdString(), mode);
  };
  // What may go, each once: after that it is a file of this very import.
  std::unordered_set<std::string> replaceable;
  if (clash == PhImportClash::Replace)
    for (const auto &[url, mode] : sources)
      for (const std::string &path : wouldReplace(url, mode))
        replaceable.insert(path);

  QStringList landed;
  QStringList failed;
  for (const auto &[url, mode] : sources) {
    const QString src = normalizeUrl(url);
    const QFileInfo info(src);
    if (!info.exists()) {
      failed << info.fileName();
      continue;
    }
    const std::vector<std::string> there = wouldReplace(url, mode);
    const bool replace =
        std::ranges::all_of(there, [&](const std::string &path) {
          return replaceable.contains(path);
        });
    for (const std::string &path : there)
      replaceable.erase(path);
    const PhImportResult result =
        replace ? _as->importAsset(src.toStdString(), dir.toStdString(), mode)
                : _as->importBeside(src.toStdString(), dir.toStdString(), mode);
    if (!result.succeeded) {
      failed << info.fileName();
      continue;
    }
    // Open the produced assets so their resources (and any subresources) are
    // live; a folder import reveals the folder itself. What a folder held that
    // is slow to read, the refresh below has converted first.
    for (const auto &imported : result.assets)
      if (!needsConversion(QString::fromStdString(
              PhAssetServer::resolveSource(imported.asset))))
        _as->openAsset(imported.assetPath);
    // Always straight under `dir`, spelled the way the tree spells it.
    landed << QDir(dir).filePath(
        result.path.empty()
            ? info.completeBaseName() + ".asset"
            : QFileInfo(QString::fromStdString(result.path)).fileName());
  }
  // Said once for the lot, not once a file.
  if (!failed.isEmpty())
    emit importFailed(tr("Failed to import: %1").arg(failed.join(", ")));
  if (landed.isEmpty())
    return false;

  refresh();
  QStringList made;
  for (const QString &path : landed)
    if (findNode(path) && !made.contains(path))
      made << path;
  // All of it selected, the last shown where it landed in whichever view is
  // up -- the tree opens the folders above it, which a drop into a collapsed
  // folder needs. What a paste of the same files would show.
  if (!made.isEmpty())
    showPasted(dir, made);
  return true;
}

bool PhAssetBrowserModel::importAsReference(const QString &sourceUrl) {
  return importAsset(sourceUrl, PhAssetMode::Reference);
}

bool PhAssetBrowserModel::importAsCopy(const QString &sourceUrl) {
  return importAsset(sourceUrl, PhAssetMode::Copy);
}

void PhAssetBrowserModel::importWithDialog(const QStringList &sourceUrls) {
  // A folder is always copied whole (referencing a folder is ill-defined --
  // there is no single file to link), so only the files are asked about, and
  // all of them at once: a selection dropped together is one decision.
  QStringList folders;
  QStringList files;
  for (const QString &url : sourceUrls)
    (QFileInfo(normalizeUrl(url)).isDir() ? folders : files) << url;

  PhAssetMode fileMode = PhAssetMode::Reference;
  if (!files.isEmpty()) {
    const std::optional<PhAssetMode> chosen =
        askImportMode(files, !folders.isEmpty());
    // Cancel is for the whole drop, the folders in it too.
    if (!chosen)
      return;
    fileMode = *chosen;
  }

  std::vector<std::pair<QString, PhAssetMode>> sources;
  for (const QString &url : folders)
    sources.emplace_back(url, PhAssetMode::Copy);
  for (const QString &url : files)
    sources.emplace_back(url, fileMode);
  importSources(sources);
}

std::optional<PhAssetMode>
PhAssetBrowserModel::askImportMode(const QStringList &fileUrls,
                                   bool withFolders) const {
  // The names, as many as read at a glance; the rest are counted.
  constexpr qsizetype kNamesShown = 8;
  QStringList names;
  for (qsizetype i = 0; i < fileUrls.size() && i < kNamesShown; ++i)
    names << QFileInfo(normalizeUrl(fileUrls[i])).fileName();
  if (fileUrls.size() > kNamesShown)
    names << tr("and %1 more").arg(fileUrls.size() - kNamesShown);

  QMessageBox msgBox;
  msgBox.setWindowTitle(tr("Import Assets"));
  msgBox.setText(fileUrls.size() == 1
                     ? tr("Import \"%1\"").arg(names.front())
                     : tr("Import %1 files").arg(fileUrls.size()));
  QString info =
      tr("Reference — links to the original file.\n"
         "Copy — copies the file into the project's data directory.");
  if (fileUrls.size() > 1)
    info = names.join("\n") + "\n\n" +
           tr("The choice applies to all of them.") + "\n" + info;
  if (withFolders)
    info += "\n" + tr("Folders are always copied.");
  msgBox.setInformativeText(info);

  QPushButton *refBtn =
      msgBox.addButton(tr("Reference"), QMessageBox::AcceptRole);
  QPushButton *copyBtn = msgBox.addButton(tr("Copy"), QMessageBox::ActionRole);
  msgBox.addButton(tr("Cancel"), QMessageBox::RejectRole);
  msgBox.setDefaultButton(refBtn);

  PhEditor::instance().execDialog(msgBox);

  if (msgBox.clickedButton() == refBtn)
    return PhAssetMode::Reference;
  if (msgBox.clickedButton() == copyBtn)
    return PhAssetMode::Copy;
  return std::nullopt;
}

std::optional<PhImportClash>
PhAssetBrowserModel::askImportClash(const QStringList &paths) const {
  constexpr qsizetype kNamesShown = 8;
  QStringList names;
  bool folders = false;
  for (const QString &path : paths) {
    const QFileInfo info(path);
    folders |= info.isDir();
    if (names.size() < kNamesShown)
      names << info.fileName() + (info.isDir() ? "/" : "");
  }
  if (paths.size() > kNamesShown)
    names << tr("and %1 more").arg(paths.size() - kNamesShown);

  QMessageBox msgBox;
  msgBox.setIcon(QMessageBox::Warning);
  msgBox.setWindowTitle(tr("Import Assets"));
  msgBox.setText(
      paths.size() == 1
          ? tr("\"%1\" is already in this folder.").arg(names.front())
          : tr("%1 of these are already in this folder.").arg(paths.size()));
  QString info = tr("Keep Both — what comes in gets a name of its own.\n"
                    "Replace — what is there now is lost.");
  if (folders)
    info += "\n" + tr("A folder is not emptied: only files of the same names "
                      "in it are replaced.");
  if (paths.size() > 1)
    info = names.join("\n") + "\n\n" +
           tr("The choice applies to all of them.") + "\n" + info;
  msgBox.setInformativeText(info);

  QPushButton *keepBtn =
      msgBox.addButton(tr("Keep Both"), QMessageBox::AcceptRole);
  QPushButton *replaceBtn =
      msgBox.addButton(tr("Replace"), QMessageBox::ActionRole);
  msgBox.addButton(tr("Cancel"), QMessageBox::RejectRole);
  msgBox.setDefaultButton(keepBtn);

  PhEditor::instance().execDialog(msgBox);

  if (msgBox.clickedButton() == keepBtn)
    return PhImportClash::KeepBoth;
  if (msgBox.clickedButton() == replaceBtn)
    return PhImportClash::Replace;
  return std::nullopt;
}

QString PhAssetBrowserModel::importDirFor(const QString &path) const {
  return pasteDirFor(path);
}

void PhAssetBrowserModel::importInto(const QStringList &sourceUrls,
                                     const QString &destDir) {
  const QString dir = pasteDirFor(destDir);
  if (dir.isEmpty()) {
    emit importFailed(tr("Plugin assets are read-only."));
    return;
  }
  // Imports land in the folder the grid shows (importAsset).
  navigateToPath(dir);
  importWithDialog(sourceUrls);
}

bool PhAssetBrowserModel::reimport(const QString &assetPath) {
  return reimportAll({assetPath}).isEmpty();
}

QStringList PhAssetBrowserModel::reimportAll(const QStringList &assetPaths) {
  if (!_as)
    return assetPaths;
  QStringList failed;
  std::vector<std::string> done;
  for (const QString &assetPath : assetPaths) {
    const std::string path = assetPath.toStdString();
    if (const PhAsset *asset = _as->findByPath(path)) {
      const QString source =
          QString::fromStdString(PhAssetServer::resolveSource(*asset));
      if (needsConversion(source)) {
        convertInBackground(source, [this, assetPath] {
          // Unless it was deleted meanwhile, or the project closed.
          if (findNode(assetPath))
            reimport(assetPath);
        });
        continue;
      }
    }
    if (_as->reimport(path))
      done.push_back(path);
    else
      failed << assetPath;
  }
  if (done.empty())
    return failed;
  // Now, for the list below to be of what the files hold, as are the pictures.
  if (_rs)
    _rs->processQueuedReloads();
  for (const std::string &path : done) {
    _as->openAsset(path);
    if (const PhAsset *asset = _as->findByPath(path); asset && _ts)
      _ts->invalidate(asset->id);
  }
  refresh();
  return failed;
}
QStringList PhAssetBrowserModel::reimportablesFor(const QString &path) const {
  QStringList assets;
  if (_as)
    for (const QString &target : targetsFor(path))
      if (_as->isReimportable(target.toStdString()))
        assets << target;
  return assets;
}

void PhAssetBrowserModel::reimportInteractive(const QString &path) {
  QStringList failed;
  for (const QString &asset : reimportAll(reimportablesFor(path)))
    failed << QFileInfo(asset).completeBaseName();
  if (!failed.isEmpty())
    emit importFailed(tr("Failed to reimport: %1").arg(failed.join(", ")));
}

bool PhAssetBrowserModel::openAsset(const QString &assetPath) {
  // A scene asset has no resource to open; reaching the server is the success
  // condition here, not what came back.
  if (!_as)
    return false;
  _as->openAsset(assetPath.toStdString());

  // A type that names an editor surface wants a document opened for it. Which
  // surface exists is the window's business, so this only reports the request.
  if (const PhAsset *asset = _as->findByPath(assetPath.toStdString())) {
    const std::string &surface = PhAssetTypes::describe(*asset).editorSurface;
    if (!surface.empty())
      emit assetEditorRequested(assetPath, QString::fromStdString(surface));
  }
  return true;
}

bool PhAssetBrowserModel::isSceneType(const QString &typeName) {
  return PhAssetTypes::describe(typeName.toStdString()).isScene;
}

QString PhAssetBrowserModel::displayTypeName(const QString &typeName) const {
  return ::displayTypeName(typeName);
}

QString PhAssetBrowserModel::displayCategory(const QString &typeName) {
  return QString::fromStdString(
      PhAssetTypes::describe(typeName.toStdString()).kind);
}

void PhAssetBrowserModel::styleNode(AssetNode &node) {
  const PhAssetTypeDesc &desc =
      PhAssetTypes::describe(node.typeName.toStdString());
  node.isScene = desc.isScene;
  node.isContainer = desc.isContainer;

  // A type declares its own icon/colour; the kinds below are the ones the
  // browser invents for things that are not asset types.
  node.icon = QString::fromStdString(desc.icon);
  node.iconColor = QString::fromStdString(desc.color);
  if (node.icon.isEmpty() && node.isDirectory)
    node.icon = "folder";
  if (node.iconColor.isEmpty())
    node.iconColor = node.isDirectory             ? assetColor("folder")
                     : node.assetType == "prefab" ? assetColor("prefab")
                                                  : assetColor("default");

  node.badge = node.assetType == "prefab" ? "PRE"
               : desc.isScene             ? "SCN"
               : desc.kind == "script"    ? "SCR"
                                          : "FILE";
}

void PhAssetBrowserModel::activateScene(int row) {
  const int childRow = row - parentOffset();
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return;
  const AssetNode &n = *_currentNode->children[childRow];
  if (n.isDirectory)
    return;
  emit sceneAssetActivated(n.absolutePath);
}

QStringList PhAssetBrowserModel::availableAssetTypes() const {
  if (!_as)
    return {};
  QStringList result;
  for (const auto &t : _as->availableAssetTypes())
    result << QString::fromStdString(t);
  return result;
}

bool PhAssetBrowserModel::createAsset(const QString &typeName,
                                      const QString &fileName,
                                      const QString &sourceExtension,
                                      const QString &variant) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString assetPath = QDir(_currentNode->absolutePath).filePath(fileName);
  if (!_as->createAsset(typeName.toStdString(), assetPath.toStdString(),
                        sourceExtension.toStdString(), variant.toStdString())) {
    emit importFailed("Failed to create asset: " + fileName);
    return false;
  }
  refresh();
  return true;
}

// One wording for the menu entry and the file it creates: the entry that says
// "3D Scene" makes "New 3D Scene". A type spelling its own out here as well
// lets the menu disagree with the file it writes.
QString PhAssetBrowserModel::defaultAssetName(const QString &typeName) const {
  const QString words = displayTypeName(typeName);
  return QStringLiteral("New %1").arg(words.isEmpty() ? QStringLiteral("Asset")
                                                      : words);
}

int PhAssetBrowserModel::rowForChildName(const QString &name) const {
  if (!_currentNode)
    return -1;
  for (size_t i = 0; i < _currentNode->children.size(); ++i)
    if (!_currentNode->children[i]->isDirectory &&
        _currentNode->children[i]->name == name)
      return static_cast<int>(i) + parentOffset();
  return -1;
}

int PhAssetBrowserModel::rowForChildDir(const QString &name) const {
  if (!_currentNode)
    return -1;
  for (size_t i = 0; i < _currentNode->children.size(); ++i)
    if (_currentNode->children[i]->isDirectory &&
        _currentNode->children[i]->name == name)
      return static_cast<int>(i) + parentOffset();
  return -1;
}

QString
PhAssetBrowserModel::uniqueFolderName(const QString &baseName,
                                      const QString &excludePath) const {
  if (!_currentNode)
    return baseName;
  QDir dir(_currentNode->absolutePath);
  const QString excludeName =
      excludePath.isEmpty() ? QString{} : QFileInfo(excludePath).fileName();
  auto taken = [&](const QString &name) {
    return dir.exists(name) && name != excludeName;
  };
  if (!taken(baseName))
    return baseName;
  for (int n = 1;; ++n) {
    const QString candidate = baseName + " " + QString::number(n);
    if (!taken(candidate))
      return candidate;
  }
}

bool PhAssetBrowserModel::createFolder(const QString &folderName) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  if (!_as->createFolder(_currentNode->absolutePath.toStdString(),
                         folderName.toStdString())) {
    emit importFailed("Failed to create folder: " + folderName);
    return false;
  }
  refresh();
  return true;
}

bool PhAssetBrowserModel::deleteItem(int row) {
  const int childRow = row - parentOffset();
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return false;
  const bool ok = deleteNode(*_currentNode->children[childRow]);
  if (ok && _selectedRow == row)
    clearSelection();
  refresh();
  return ok;
}

bool PhAssetBrowserModel::deleteNode(const AssetNode &n) {
  if (!_as) {
    emit importFailed("No project open.");
    return false;
  }

  // A published subresource has no file of its own: what would be deleted is
  // part of the container, and it comes back the moment that file is read.
  if (n.isVirtual) {
    emit importFailed(n.name + " is part of the file that publishes it.");
    return false;
  }

  // A container asset (e.g. a MuJoCo/scene container) is marked isDirectory so
  // it expands in the tree, but it is backed by a single .asset file -- not a
  // real folder. Route by the real filesystem type so deleteAsset trashes its
  // source file too, instead of deleteFolder orphaning it.
  const bool realFolder = n.isDirectory && n.assetType == "directory";
  const bool ok = realFolder ? _as->deleteFolder(n.absolutePath.toStdString())
                             : _as->deleteAsset(n.absolutePath.toStdString());
  if (!ok)
    emit importFailed(QString("Failed to delete: %1").arg(n.name));
  return ok;
}

bool PhAssetBrowserModel::renameItem(int row, const QString &newName) {
  const QString path = pathForRow(row);
  return !path.isEmpty() && renameByPath(path, newName);
}

bool PhAssetBrowserModel::renameByPath(const QString &assetPath,
                                       const QString &newName) {
  const QString trimmed = newName.trimmed();
  const AssetNode *node = trimmed.isEmpty() ? nullptr : findNode(assetPath);
  if (!node)
    return false;
  const AssetNode &n = *node;

  if (!_as) {
    emit importFailed("No project open.");
    return false;
  }

  // Same reason the context menu does not offer it: a virtual row has no file
  // of its own. The engine refuses the rename too; this is what says why.
  if (n.isVirtual) {
    emit importFailed(n.name + " is named by the file that publishes it.");
    refresh();
    return false;
  }

  // Container assets expand like folders but are .asset-backed; only a real
  // filesystem folder takes the folder-rename path.
  const bool isDirectory = n.isDirectory && n.assetType == "directory";
  const QString oldPath = n.absolutePath;
  // Auto-number on collision for both folders and assets, so an inline rename
  // never fails on a duplicate (the folder keeps its own name when unchanged).
  const QString base =
      isDirectory ? uniqueFolderName(trimmed, oldPath)
                  : QString::fromStdString(_as->uniqueAssetBaseName(
                        QFileInfo(oldPath).dir().absolutePath().toStdString(),
                        trimmed.toStdString(), oldPath.toStdString()));
  const QString newPath = QFileInfo(oldPath).dir().filePath(base + ".asset");
  const QFileInfo oldInfo(oldPath);
  if (base == (isDirectory ? oldInfo.fileName() : oldInfo.completeBaseName()))
    return true;

  // A script's class is named after its asset, so renaming one renames the
  // other -- and a class name is a namespace shared with the engine's own
  // types, so the new one has to be free. Asked before the file moves: a
  // rename that half happened is worse than one that did not.
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();
  std::shared_ptr<PhScriptResource> script;
  std::string oldClass;
  if (!isDirectory && PhTypeRegistry::isDerivedFrom(n.typeName.toStdString(),
                                                    "ScriptResource")) {
    script = std::dynamic_pointer_cast<PhScriptResource>(
        _as->openAsset(oldPath.toStdString()));
    oldClass = scripting.classFollowingAsset(script, n.name.toStdString());
  }
  const std::string newClass =
      oldClass.empty() ? std::string()
                       : PhScriptNaming::classIdentifier(base.toStdString());
  if (!oldClass.empty() && newClass != oldClass) {
    if (const std::string conflict =
            PhScriptType::nameConflict(newClass, "asset:" + script->id());
        !conflict.empty()) {
      PhEditor::instance().warn(tr("Rename Script"),
                                tr("%1.\n\nPick another name.")
                                    .arg(QString::fromStdString(conflict)));
      refresh();
      return false;
    }
  }

  // Taken now: after the rename and refresh, `n` is gone.
  const QStringList contained =
      isDirectory ? assetPathsUnder(n) : QStringList{};
  const bool ok =
      isDirectory ? _as->renameFolder(oldPath.toStdString(), base.toStdString())
                  : _as->renameAsset(oldPath.toStdString(), base.toStdString());
  if (!ok) {
    emit importFailed("Failed to rename: " + n.name);
    refresh();
    return false;
  }

  // The file moved; now the class inside it follows. Anything running the old
  // class is re-pointed rather than left missing, so an open scene keeps its
  // scripts.
  if (!oldClass.empty() && newClass != oldClass)
    if (const std::string failed = scripting.renameScriptClass(
            script, oldClass, newClass, n.name.toStdString(),
            base.toStdString());
        !failed.empty())
      PhEditor::instance().warn(
          tr("Rename Script"),
          tr("The asset was renamed, but its class was not.\n\n%1")
              .arg(QString::fromStdString(failed)));

  // What was selected is still selected: under its new path, so the refresh
  // does not take it for something deleted and empty the Property panel.
  const QString movedPath =
      isDirectory ? oldInfo.dir().filePath(base) : newPath;
  _selection.remap([&](const std::string &id) {
    const QString path = QString::fromStdString(id);
    if (path == oldPath)
      return movedPath.toStdString();
    // A folder's contents, a container's subresources.
    for (const QChar separator : {QChar('/'), QChar(PhSubAsset::Separator)})
      if (path.startsWith(oldPath + separator))
        return (movedPath + path.mid(oldPath.size())).toStdString();
    return id;
  });
  emit selectedPathsChanged();
  refresh();
  if (!isDirectory)
    emit assetRenamed(oldPath, newPath);
  // Everything in a renamed folder has a new path too; an open scene in there
  // keys on it like on its own name.
  for (const QString &asset : contained)
    emit assetRenamed(asset, movedPath + asset.mid(oldPath.size()));
  return true;
}

QString PhAssetBrowserModel::createDirForPath(const QString &path) const {
  AssetNode *node = path.isEmpty() ? nullptr : findNode(path);
  // Items are created into a real folder: a selected asset (or a virtual
  // scene-container child) resolves up to its nearest plain directory.
  while (node && !(node->isDirectory && node->assetType == "directory"))
    node = node->parent;
  return node ? node->absolutePath : QString{};
}

void PhAssetBrowserModel::createAssetInteractive(const QString &typeName,
                                                 const QString &destDir,
                                                 const QString &sourceExtension,
                                                 const QString &variant) {
  if (!destDir.isEmpty())
    navigateToPath(destDir);
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return;
  }
  // No dialog: create immediately with an auto-numbered friendly default name,
  // then drop straight into inline rename (Unity-style).
  const QString base = QString::fromStdString(_as->uniqueNewAssetName(
      typeName.toStdString(), _currentNode->absolutePath.toStdString(),
      defaultAssetName(typeName).toStdString(), sourceExtension.toStdString()));
  const QString newPath =
      QDir(_currentNode->absolutePath).filePath(base + ".asset");
  if (!createAsset(typeName, base + ".asset", sourceExtension, variant))
    return;
  const int row = rowForChildName(base);
  if (row >= 0) {
    selectAsset(row);
    emit createdItem(newPath, row);
  }
}

void PhAssetBrowserModel::createFolderInteractive(const QString &destDir) {
  if (!destDir.isEmpty())
    navigateToPath(destDir);
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return;
  }
  // No dialog: create immediately with an auto-numbered default name, then drop
  // straight into inline rename — same flow as createAssetInteractive.
  const QString name = uniqueFolderName(tr("New Folder"));
  const QString newPath = QDir(_currentNode->absolutePath).filePath(name);
  if (!createFolder(name))
    return;
  const int row = rowForChildDir(name);
  if (row >= 0)
    emit createdItem(newPath, row);
}

QStringList PhAssetBrowserModel::targetsFor(const QString &path) const {
  const QStringList paths =
      path.isEmpty() || _selection.contains(path.toStdString())
          ? selectedPaths()
          : QStringList{path};
  // What is inside a folder in the set goes with the folder; acting on it
  // again would find nothing there (a delete) or make it twice (a copy).
  auto inside = [&](const QString &candidate) {
    return std::ranges::any_of(paths, [&](const QString &folder) {
      return candidate != folder && candidate.startsWith(folder + '/');
    });
  };
  QStringList targets;
  for (const QString &candidate : paths)
    if (findNode(candidate) && !inside(candidate))
      targets << candidate;
  return targets;
}

void PhAssetBrowserModel::deleteInteractive(const QString &path) {
  const QStringList targets = targetsFor(path);
  if (targets.isEmpty())
    return;

  const QString question =
      targets.size() == 1
          ? tr("Delete \"%1\"?").arg(findNode(targets.front())->name)
          : tr("Delete %1 items?").arg(targets.size());
  if (!PhEditor::instance().confirm(tr("Delete"), question))
    return;
  for (const QString &target : targets)
    if (const AssetNode *node = findNode(target))
      deleteNode(*node);
  clearSelection();
  refresh();
}

namespace {

// What the browser puts on the clipboard: the absolute paths it copied, one a
// line. A type of its own, so a paste tells them from files a file manager
// copied, which are imported instead.
const QString kAssetPathsMime =
    QStringLiteral("application/x-phantom-asset-paths");
// Present when those paths were cut: the paste moves them rather than copies.
const QString kAssetCutMime = QStringLiteral("application/x-phantom-asset-cut");

const QMimeData *clipboardData() {
  const QClipboard *clipboard = QGuiApplication::clipboard();
  return clipboard ? clipboard->mimeData() : nullptr;
}

QStringList localFileUrls(const QMimeData &data) {
  QStringList urls;
  for (const QUrl &url : data.urls())
    if (url.isLocalFile())
      urls << url.toString();
  return urls;
}

QStringList clipboardPaths(const QMimeData &data) {
  return QString::fromUtf8(data.data(kAssetPathsMime))
      .split('\n', Qt::SkipEmptyParts);
}

} // namespace

bool PhAssetBrowserModel::copyToClipboard(const QString &path) {
  return putOnClipboard(path, false);
}

bool PhAssetBrowserModel::cutToClipboard(const QString &path) {
  return putOnClipboard(path, true);
}

bool PhAssetBrowserModel::putOnClipboard(const QString &path, bool cut) {
  QStringList paths;
  // A published subresource or a script's class row is part of a file, with
  // nothing of its own to copy. A plugin's assets can be copied out but not
  // moved: a cut would take them from a bundle the next update restores.
  for (const QString &target : targetsFor(path))
    if (const AssetNode *node = findNode(target);
        node && !node->isVirtual && !(cut && node->readOnly))
      paths << target;
  auto *clipboard = QGuiApplication::clipboard();
  if (paths.isEmpty() || !clipboard)
    return false;
  auto *data = new QMimeData;
  data->setData(kAssetPathsMime, paths.join('\n').toUtf8());
  if (cut)
    data->setData(kAssetCutMime, QByteArray("1"));
  data->setText(paths.join('\n'));
  clipboard->setMimeData(data);
  syncCutPaths();
  return true;
}

QStringList PhAssetBrowserModel::assetPathsUnder(const AssetNode &node) {
  QStringList paths;
  if (!node.isVirtual && node.absolutePath.endsWith(QStringLiteral(".asset")))
    paths << node.absolutePath;
  for (const auto &child : node.children)
    paths << assetPathsUnder(*child);
  return paths;
}

void PhAssetBrowserModel::syncCutPaths() {
  const QMimeData *data = clipboardData();
  const QStringList paths = data && data->hasFormat(kAssetCutMime)
                                ? clipboardPaths(*data)
                                : QStringList{};
  if (paths == _cutPaths)
    return;
  _cutPaths = paths;
  emit cutPathsChanged();
}

void PhAssetBrowserModel::setAssetModified(const QString &assetPath,
                                           bool modified) {
  // The engine writes it as the system does, with backslashes on Windows.
  const QString canonicalPath = QDir::fromNativeSeparators(assetPath);
  if (_modifiedPaths.contains(canonicalPath) == modified)
    return;
  if (modified)
    _modifiedPaths << canonicalPath;
  else
    _modifiedPaths.removeAll(canonicalPath);
  emit modifiedPathsChanged();
  if (!modified)
    renewThumbnail(canonicalPath);
}

// The picture is of the file, so a save leaves the one shown behind.
void PhAssetBrowserModel::renewThumbnail(const QString &canonicalPath) {
  const PhAsset *asset =
      _as ? _as->findByPath(canonicalPath.toStdString()) : nullptr;
  if (!asset || !_rootNode)
    return;
  const QString fileName = QFileInfo(canonicalPath).fileName();
  const std::function<AssetNode *(AssetNode *)> search =
      [&](AssetNode *node) -> AssetNode * {
    const QFileInfo listed(node->absolutePath);
    if (listed.fileName() == fileName &&
        listed.canonicalFilePath() == canonicalPath)
      return node;
    for (auto &child : node->children)
      if (auto *found = search(child.get()))
        return found;
    return nullptr;
  };
  if (const AssetNode *node = search(_rootNode.get()))
    ensureThumbnail(*asset, node->absolutePath);
}

bool PhAssetBrowserModel::isPathModified(const QString &path) const {
  if (_modifiedPaths.isEmpty() || path.isEmpty())
    return false;
  // The engine names an asset by where its file really is; the views by the
  // path they listed it under, which can go through a link.
  const QString canonical = QFileInfo(path).canonicalFilePath();
  return _modifiedPaths.contains(canonical.isEmpty() ? path : canonical);
}

QString PhAssetBrowserModel::pasteDirFor(const QString &destPath) const {
  QString dir = createDirForPath(destPath);
  if (dir.isEmpty())
    dir = currentPath();
  const AssetNode *node = dir.isEmpty() ? nullptr : findNode(dir);
  return node && !node->readOnly ? dir : QString{};
}

bool PhAssetBrowserModel::canPaste(const QString &destPath) const {
  const QMimeData *data = clipboardData();
  return _as && data &&
         (data->hasFormat(kAssetPathsMime) ||
          !localFileUrls(*data).isEmpty()) &&
         !pasteDirFor(destPath).isEmpty();
}

void PhAssetBrowserModel::pasteFromClipboard(const QString &destPath) {
  const QMimeData *data = clipboardData();
  if (!_as || !data)
    return;
  const bool ours = data->hasFormat(kAssetPathsMime);
  const QStringList urls = ours ? QStringList{} : localFileUrls(*data);
  if (!ours && urls.isEmpty())
    return;
  const QString dir = pasteDirFor(destPath);
  if (dir.isEmpty()) {
    emit importFailed(tr("Plugin assets are read-only."));
    return;
  }

  // Files from a file manager come in the way a drop of them does.
  if (!ours) {
    navigateToPath(dir);
    importWithDialog(urls);
    return;
  }

  const bool cut = data->hasFormat(kAssetCutMime);
  QStringList pasted;
  QStringList failed;
  // Old and new path of every asset a cut moved, the ones inside a moved
  // folder included: whoever keys on a path -- an open scene, the Property
  // panel -- is told, as for a rename.
  QList<std::pair<QString, QString>> moved;
  for (const QString &source : clipboardPaths(*data)) {
    // Only what this browser shows: a path copied in another project names its
    // data relative to that project, not to this one.
    const AssetNode *node = findNode(source);
    if (!node) {
      failed << QFileInfo(source).fileName();
      continue;
    }
    const QStringList assets = cut ? assetPathsUnder(*node) : QStringList{};
    const std::string landed =
        cut ? _as->move(source.toStdString(), dir.toStdString())
            : _as->copy(source.toStdString(), dir.toStdString());
    if (landed.empty()) {
      failed << node->name;
      continue;
    }
    // Always straight under `dir`, spelled the way the tree spells it.
    const QString target = QDir(dir).filePath(
        QFileInfo(QString::fromStdString(landed)).fileName());
    pasted << target;
    if (target != source)
      for (const QString &asset : assets)
        moved.push_back({asset, target + asset.mid(source.size())});
  }
  if (!failed.isEmpty())
    emit importFailed(
        (cut ? tr("Failed to move: %1") : tr("Failed to paste: %1"))
            .arg(failed.join(", ")));
  // What was cut is where it was cut from no more; pasting it again would
  // find nothing.
  if (cut && !pasted.isEmpty())
    if (auto *clipboard = QGuiApplication::clipboard())
      clipboard->clear();
  if (pasted.isEmpty())
    return;

  showPasted(dir, pasted);
  for (const auto &[oldPath, newPath] : moved)
    emit assetRenamed(oldPath, newPath);
}

void PhAssetBrowserModel::duplicate(const QString &path) {
  if (!_as)
    return;
  QStringList made;
  QStringList failed;
  QString lastDir;
  for (const QString &target : targetsFor(path)) {
    const AssetNode *node = findNode(target);
    if (!node || node->isVirtual)
      continue;
    // Beside itself: in the folder it is in, which has to be one the browser
    // shows and may change -- a top-level root has neither.
    const QString dir = QFileInfo(target).absolutePath();
    const AssetNode *folder = findNode(dir);
    if (!folder || folder->readOnly) {
      failed << node->name;
      continue;
    }
    const std::string copied =
        _as->copy(target.toStdString(), dir.toStdString());
    if (copied.empty()) {
      failed << node->name;
      continue;
    }
    made << QDir(dir).filePath(
        QFileInfo(QString::fromStdString(copied)).fileName());
    lastDir = dir;
  }
  if (!failed.isEmpty())
    emit importFailed(tr("Failed to duplicate: %1").arg(failed.join(", ")));
  if (!made.isEmpty())
    showPasted(lastDir, made);
}

void PhAssetBrowserModel::showPasted(const QString &dir,
                                     const QStringList &made) {
  navigateToPath(dir);
  refresh();
  std::vector<std::string> ids;
  for (const QString &path : made)
    if (findNode(path))
      ids.push_back(path.toStdString());
  PhSelectionSet selection;
  selection.apply(PhSelectOp::Replace, ids);
  applySelection(std::move(selection));
  emit pastedItem(made.back(), rowForPath(made.back()));
}

void PhAssetBrowserModel::importFileInteractive() {
  // What there is a codec for, a plugin's included.
  const QString images =
      QString::fromStdString(PhCodecPatterns("ImageCodecInterface"));
  const QString models =
      QString::fromStdString(PhCodecPatterns("Ph3dCodecInterface"));
  const QStringList files = PhEditor::instance().openFiles(
      tr("Import Asset"),
      QStringList{tr("All supported (%1)").arg(images + " " + models),
                  tr("Images (%1)").arg(images),
                  tr("3D Models (%1)").arg(models)}
          .join(";;"));
  if (files.isEmpty())
    return;
  QStringList urls;
  for (const QString &f : files)
    urls << QUrl::fromLocalFile(f).toString();
  importWithDialog(urls);
}

void PhAssetBrowserModel::addCreateAssetActions(QMenu *parent,
                                                const QString &dir) {
  QMap<QString, QStringList> byCategory;
  for (const QString &type : availableAssetTypes())
    byCategory[assetCategory(type)] << type;

  // Preferred category order first; unknown categories alphabetically, then the
  // "Other" catch-all last.
  static const QStringList kOrder = {
      QStringLiteral("Scene"),    QStringLiteral("Geometry"),
      QStringLiteral("Material"), QStringLiteral("Texture"),
      QStringLiteral("Text"),     QStringLiteral("Animation"),
      QStringLiteral("Physics"),  QStringLiteral("Media"),
      QStringLiteral("AI"),       QStringLiteral("Script")};
  QStringList categories = kOrder;
  QStringList extras;
  for (const QString &c : byCategory.keys())
    if (!kOrder.contains(c) && c != QStringLiteral("Other"))
      extras << c;
  extras.sort();
  categories += extras;
  if (byCategory.contains(QStringLiteral("Other")))
    categories << QStringLiteral("Other");

  for (const QString &cat : categories) {
    const auto it = byCategory.constFind(cat);
    if (it == byCategory.constEnd())
      continue;
    QMenu *sub = parent->addMenu(cat);
    for (const QString &type : it.value()) {
      // A script type is one type but several languages, and which one a New
      // Script becomes is the user's choice, not the first plugin to register.
      const auto languages = languagesFor(type);
      if (!languages.empty()) {
        // And which engine class it extends is the other half of that choice.
        // Nothing here implies it -- the asset browser is not standing on a
        // node -- so it is asked rather than defaulted, which is what left
        // every script a Component3d whatever the author meant.
        const auto bases = phScriptBaseOptions();
        for (const auto &[label, extension] : languages) {
          if (bases.empty()) {
            sub->addAction(label, this, [this, type, dir, extension] {
              createAssetInteractive(type, dir, extension);
            });
            continue;
          }
          QMenu *languageMenu = sub->addMenu(label);
          for (const auto &[baseLabel, baseType] : bases)
            languageMenu->addAction(
                baseLabel, this, [this, type, dir, extension, baseType] {
                  createAssetInteractive(type, dir, extension, baseType);
                });
        }
        continue;
      }
      sub->addAction(displayTypeName(type), this,
                     [this, type, dir] { createAssetInteractive(type, dir); });
    }
  }
}

// The languages a type can be created as, labelled for a menu. Empty for every
// type that is not a script, which is the normal case.
std::vector<std::pair<QString, QString>>
PhAssetBrowserModel::languagesFor(const QString &typeName) const {
  if (PhAssetTypes::describe(typeName.toStdString()).kind != "script")
    return {};

  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();

  std::vector<std::pair<QString, QString>> languages;
  for (const PhScriptLanguageInfo &info : scripting.registeredLanguageInfos()) {
    const QString label = QString::fromStdString(
        info.displayName.empty() ? info.name : info.displayName);
    languages.emplace_back(tr("%1 Script").arg(label),
                           QString::fromStdString(info.extension));
  }
  return languages;
}

// The node a context menu is about: a tree path when the tree panel raised it,
// otherwise the grid row (with the ".." row standing for the current folder).
QString PhAssetBrowserModel::pathForMenu(int row,
                                         const QString &treePath) const {
  if (!treePath.isEmpty())
    return treePath;
  const int childRow = row - parentOffset();
  if (_currentNode && childRow >= 0 &&
      childRow < static_cast<int>(_currentNode->children.size()))
    return _currentNode->children[childRow]->absolutePath;
  return _currentNode ? _currentNode->absolutePath : QString{};
}

bool PhAssetBrowserModel::isReadOnlyTarget(int row,
                                           const QString &treePath) const {
  const AssetNode *node = const_cast<PhAssetBrowserModel *>(this)->findNode(
      pathForMenu(row, treePath));
  return node && node->readOnly;
}

void PhAssetBrowserModel::populateContextMenu(QMenu &menu, int row,
                                              const QString &treePath) {
  // A plugin's bundle is replaced wholesale by the next update, so nothing in
  // it is editable. PhAssetServer refuses these anyway; offering actions that
  // always fail is worse than offering none. Only what reads stays.
  // What the row stands for, for Copy: nothing on the empty area or "..", and
  // nothing a published subresource or class row could hand over as a file.
  const QString itemPath =
      row >= parentOffset() ? pathForMenu(row, treePath) : QString{};
  const AssetNode *menuItem = itemPath.isEmpty() ? nullptr : findNode(itemPath);
  const bool copyable = menuItem && !menuItem->isVirtual;

  if (isReadOnlyTarget(row, treePath)) {
    if (auto *reveal = menu.addAction(tr("Show in File Manager")))
      connect(reveal, &QAction::triggered, this, [this, row, treePath] {
        revealPath(pathForMenu(row, treePath));
      });
    // Copying only reads: a plugin's asset pasted into the project is one the
    // user can change.
    if (copyable)
      menu.addAction(tr("Copy\tCtrl+C"), this,
                     [this, itemPath] { copyToClipboard(itemPath); });
    return;
  }

  // Create into the targeted folder (or the folder containing the targeted
  // asset). Empty for the grid/empty-area menu -> the current folder.
  const QString createDir = createDirForPath(treePath);

  // "New Folder" only makes sense when the right-clicked target is itself a
  // folder (subfolder) or the empty area / current folder — not when it's an
  // asset, where it would just drop a sibling folder.
  bool targetIsFolder;
  if (!treePath.isEmpty()) {
    AssetNode *n = findNode(treePath);
    targetIsFolder = n && n->isDirectory && n->assetType == "directory";
  } else if (row < parentOffset()) {
    targetIsFolder = true; // empty area / ".." -> current folder context
  } else {
    const int childRow = row - parentOffset();
    targetIsFolder =
        _currentNode && childRow >= 0 &&
        childRow < static_cast<int>(_currentNode->children.size()) &&
        _currentNode->children[childRow]->isDirectory &&
        _currentNode->children[childRow]->assetType == "directory";
  }

  menu.addAction(tr("Import File..."), this,
                 [this] { importFileInteractive(); });
  menu.addSeparator();
  QMenu *create = menu.addMenu(tr("New Asset"));
  addCreateAssetActions(create, createDir);
  if (targetIsFolder)
    menu.addAction(tr("New Folder"), this,
                   [this, createDir] { createFolderInteractive(createDir); });

  // A paste lands where a New from this menu would.
  const bool pasteable = canPaste(createDir);
  if (copyable || pasteable) {
    menu.addSeparator();
    if (copyable) {
      menu.addAction(tr("Duplicate\tCtrl+D"), this,
                     [this, itemPath] { duplicate(itemPath); });
      menu.addAction(tr("Copy\tCtrl+C"), this,
                     [this, itemPath] { copyToClipboard(itemPath); });
      menu.addAction(tr("Cut\tCtrl+X"), this,
                     [this, itemPath] { cutToClipboard(itemPath); });
    }
    if (pasteable)
      menu.addAction(tr("Paste\tCtrl+V"), this,
                     [this, createDir] { pasteFromClipboard(createDir); });
  }

  if (row >= parentOffset()) {
    menu.addSeparator();
    // A published subresource (or a script's class row) is named and owned by
    // the file it comes out of, so neither renaming nor deleting it is
    // something this row can do -- the name would be back on the next read.
    const AssetNode *item = findNode(pathForMenu(row, treePath));
    if (!item || !item->isVirtual) {
      menu.addAction(tr("Rename"), this, [this, row, treePath] {
        if (treePath.isEmpty())
          emit renameRequested(row);
        else
          emit renameRequestedPath(treePath);
      });
      const QString deletePath = pathForMenu(row, treePath);
      menu.addAction(tr("Delete"), this,
                     [this, deletePath] { deleteInteractive(deletePath); });
      if (!reimportablesFor(deletePath).isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Reimport"), this,
                       [this, deletePath] { reimportInteractive(deletePath); });
      }
    }
    addAssetActions(menu, treePath.isEmpty() ? pathForRow(row) : treePath);
  }
}

QString PhAssetBrowserModel::pathForRow(int row) const {
  const int childRow = row - parentOffset();
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return {};
  return _currentNode->children[childRow]->absolutePath;
}

// Verbs the asset's type declares through method_meta("assetAction"). Nothing
// is registered here: a type that wants an action says so on its reflected
// method, and every subclass inherits it.
void PhAssetBrowserModel::addAssetActions(QMenu &menu, const QString &path) {
  if (!_as || path.isEmpty())
    return;
  const PhAsset *asset = _as->findByPath(path.toStdString());
  if (!asset)
    return;

  const std::vector<PhAssetAction> actions = PhAssetActions::forAsset(*asset);
  if (actions.empty())
    return;

  menu.addSeparator();
  for (const PhAssetAction &action : actions) {
    // Parameterised verbs need an argument form; not offered until one exists.
    if (action.parameterCount != 0)
      continue;
    menu.addAction(QString::fromStdString(action.label), this,
                   [this, action, path] { runAssetAction(path, action); });
  }
}

void PhAssetBrowserModel::runAssetAction(const QString &path,
                                         const PhAssetAction &action) {
  if (!_as)
    return;
  // Opening hands back the resource, so the verb runs without a second lookup.
  auto resource = _as->openAsset(path.toStdString());
  if (!resource)
    return;
  if (PhAssetActions::invoke(action, *resource))
    refresh();
}

void PhAssetBrowserModel::showContextMenu(int row) {
  popUpContextMenu(row, {});
}

void PhAssetBrowserModel::popUpContextMenu(int row, const QString &treePath) {
  // Popped up rather than exec'd: Delete, Paste and the rest refresh the
  // model, and a nested event loop would destroy the row or cell whose click
  // opened the menu while its handler is still on the stack.
  auto *menu = new QMenu(qobject_cast<QWidget *>(this->parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  populateContextMenu(*menu, row, treePath);
  menu->popup(QCursor::pos());
}

void PhAssetBrowserModel::showSortMenu() {
  auto *widget = qobject_cast<QWidget *>(parent());
  QMenu menu(widget);

  auto addKey = [&](const QString &label, int key) {
    QAction *a = menu.addAction(label);
    a->setCheckable(true);
    a->setChecked(_sortKey == key);
    connect(a, &QAction::triggered, this, [this, key] { setSortKey(key); });
  };
  addKey(tr("Name"), SortName);
  addKey(tr("Type"), SortType);
  addKey(tr("Date Modified"), SortDate);

  menu.addSeparator();
  QAction *asc = menu.addAction(tr("Ascending"));
  asc->setCheckable(true);
  asc->setChecked(_sortAscending);
  connect(asc, &QAction::triggered, this, [this] { setSortAscending(true); });
  QAction *desc = menu.addAction(tr("Descending"));
  desc->setCheckable(true);
  desc->setChecked(!_sortAscending);
  connect(desc, &QAction::triggered, this, [this] { setSortAscending(false); });

  menu.exec(QCursor::pos());
}

void PhAssetBrowserModel::showCreateAssetMenu(const QString &destDir) {
  auto *widget = qobject_cast<QWidget *>(parent());
  QMenu menu(widget);
  const QString dir = createDirForPath(destDir);
  menu.addAction(tr("New Folder"), this,
                 [this, dir] { createFolderInteractive(dir); });
  menu.addSeparator();
  addCreateAssetActions(&menu, dir);
  menu.exec(QCursor::pos());
}

static void registerQmlTypes_PhAssetBrowserModel() {
  qmlRegisterUncreatableType<PhAssetBrowserModel>(
      "Phantom", 1, 0, "PhAssetBrowserModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetBrowserModel)
