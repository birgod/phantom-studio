#include "PhAssetBrowserModel.hpp"
#include "PhEditor.hpp"
#include <PhAssetInstancer.hpp>
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhFontResource.hpp>
#include <PhResourceServer.hpp>
#include <PhBaseClassInfo.hpp>
#include <PhSceneContainer3dResource.hpp>
#include <PhScriptResource.hpp>
#include <PhTextureResource.hpp>
#include <PhThumbnailServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <QAction>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QQmlEngine>
#include <QSettings>
#include <QUrl>
#include <QWidget>
#include <algorithm>
#include <unordered_set>

namespace {

QString displayTypeName(QString typeName) {
  if (typeName.startsWith("Ph"))
    typeName.remove(0, 2);

  for (const QString &suffix :
       {QStringLiteral("Resource"), QStringLiteral("Component2d"),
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
  return out.isEmpty() ? typeName : out;
}

// Resolve a type's asset category from reflection "category" metadata, walking
// up the base-class chain so a family's leaf types inherit the base's category
// (e.g. every PhTextureResource subtype is "Texture"). Uncategorized -> "Other".
QString categoryOfType(PhTypeInfo *ti) {
  if (!ti)
    return {};
  const PhVariant c = ti->getMetadata("category");
  if (c.isValid()) {
    const std::string s = c.toString();
    if (!s.empty())
      return QString::fromStdString(s);
  }
  for (size_t i = 0; i < ti->getBaseClassCount(); ++i)
    if (QString r = categoryOfType(ti->getBaseClassAt(i)->getType()); !r.isEmpty())
      return r;
  return {};
}

QString assetCategory(const QString &typeName) {
  QString c = categoryOfType(PhTypeRegistry::getTypeByName(typeName.toStdString()));
  return c.isEmpty() ? QStringLiteral("Other") : c;
}

} // namespace

PhAssetBrowserModel::PhAssetBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {
  QSettings s("PhantomStudio", "PhantomStudio");
  _viewZoom = s.value("assetViewZoom", 1.0).toDouble();
  _sortKey = std::clamp(s.value("assetSortKey", int{SortName}).toInt(),
                        int{SortName}, int{SortDate});
  _sortAscending = s.value("assetSortAscending", true).toBool();
}

void PhAssetBrowserModel::setViewZoom(double zoom) {
  zoom = std::clamp(zoom, 0.0, 1.0);
  if (qFuzzyCompare(_viewZoom, zoom))
    return;
  _viewZoom = zoom;
  QSettings("PhantomStudio", "PhantomStudio").setValue("assetViewZoom", zoom);
  emit viewZoomChanged();
}

void PhAssetBrowserModel::setSortKey(int key) {
  key = std::clamp(key, int{SortName}, int{SortDate});
  if (_sortKey == key)
    return;
  _sortKey = key;
  QSettings("PhantomStudio", "PhantomStudio").setValue("assetSortKey", key);
  emit sortChanged();
  resort();
}

void PhAssetBrowserModel::setSortAscending(bool ascending) {
  if (_sortAscending == ascending)
    return;
  _sortAscending = ascending;
  QSettings("PhantomStudio", "PhantomStudio")
      .setValue("assetSortAscending", ascending);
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
  endResetModel();
  emit treeRebuilt();
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

void PhAssetBrowserModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }
void PhAssetBrowserModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhAssetBrowserModel::setThumbnailServer(PhThumbnailServer *ts) {
  _ts = ts;
}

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
  };
}

QString PhAssetBrowserModel::rootPath() const { return _rootPath; }

void PhAssetBrowserModel::setRootPath(const QString &path) {
  if (_rootPath == path)
    return;
  _rootPath = path;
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
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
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
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

void PhAssetBrowserModel::selectAsset(int row) {
  const int offset = parentOffset();
  const int childRow = row - offset;
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size())) {
    _selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
    return;
  }
  const AssetNode &n = *_currentNode->children[childRow];
  const bool hasAsset = _as && _as->getByPath(n.absolutePath.toStdString());
  if (n.isDirectory && !hasAsset) {
    _selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
    return;
  }
  _selectedRow = row;
  emit selectedRowChanged();
  emit assetSelected(n.absolutePath);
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
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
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
}

void PhAssetBrowserModel::previewSelectPath(const QString &path) {
  AssetNode *node = path.isEmpty() ? nullptr : findNode(path);
  // Plain folders clear the asset inspector; assets show in it. A container
  // that expands like a folder (e.g. a 3D scene container) still backs a real
  // asset, so it selects like one — matching the grid's selectAsset(). No
  // model reset here — that is what made arrow-navigation over folders
  // unstable.
  const bool hasAsset =
      node && _as && _as->getByPath(node->absolutePath.toStdString());
  const bool selectable = node && (!node->isDirectory || hasAsset);
  emit assetSelected(selectable ? node->absolutePath : QString{});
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

void PhAssetBrowserModel::renameByPath(const QString &assetPath,
                                       const QString &name) {
  AssetNode *node = findNode(assetPath);
  if (!node)
    return;
  if (node->parent)
    navigateToPath(node->parent->absolutePath);
  const int row = rowForPath(assetPath);
  if (row >= 0)
    renameItem(row, name);
}

void PhAssetBrowserModel::showContextMenuForPath(const QString &path) {
  AssetNode *node = path.isEmpty() ? nullptr : findNode(path);
  if (!node) {
    showContextMenu(-1);
    return;
  }
  if (node->parent)
    navigateToPath(node->parent->absolutePath);
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);
  populateContextMenu(menu, rowForPath(path), path);
  menu.exec(QCursor::pos());
}

void PhAssetBrowserModel::refresh() {
  if (_rootPath.isEmpty())
    return;

  const QString savedPath =
      _currentNode ? _currentNode->absolutePath : QString{};

  if (_as)
    _as->scanDirectory(_rootPath.toStdString());

  beginResetModel();
  _currentNode = nullptr;

  _rootNode = std::make_unique<AssetNode>();
  _rootNode->name = QFileInfo(_rootPath).fileName();
  _rootNode->absolutePath = QDir(_rootPath).absolutePath();
  _rootNode->isDirectory = true;
  _rootNode->assetType = "directory";
  buildTree(_rootNode.get());
  if (!_searchText.isEmpty())
    pruneForSearch(_rootNode.get());

  _currentNode = savedPath.isEmpty() ? nullptr : findNode(savedPath);
  if (!_currentNode)
    _currentNode = _rootNode.get();

  endResetModel();
  emit treeRebuilt();
  emit currentPathChanged();
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});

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

  // unused after ID migration — isLoaded now uses rs->isCreated(id)

  const auto entries =
      dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                        QDir::DirsFirst | QDir::Name);

  auto *instancer = PhEngine::getInstance().getSubsystem<PhAssetInstancer>();
  for (const QFileInfo &fi : entries) {
    const QString suffix = fi.suffix().toLower();
    // Show engine asset/prefab files, plus any file a plugin can import into the
    // scene (e.g. a MuJoCo MJCF), so those can be dragged in.
    const bool importable =
        instancer && instancer->hasFileImporter3d(suffix.toStdString());
    // importAsCopy copies the source next to a <name>.asset; hide the raw copy
    // so the .asset entry (which routes to the same importer) is the only one.
    const bool backedByAsset =
        importable && QFileInfo::exists(fi.absolutePath() + "/" +
                                        fi.completeBaseName() + ".asset");
    if (!fi.isDir() && suffix != "asset" && suffix != "prefab" &&
        (!importable || backedByAsset))
      continue;

    auto child = std::make_unique<AssetNode>();
    child->absolutePath = fi.absoluteFilePath();
    child->isDirectory = fi.isDir();
    child->modifiedMs = fi.lastModified().toMSecsSinceEpoch();
    child->parent = node;

    if (fi.isDir()) {
      child->name = fi.fileName();
      child->assetType = "directory";
      buildTree(child.get());
    } else {
      const PhAsset *asset =
          _as ? _as->getByPath(fi.absoluteFilePath().toStdString()) : nullptr;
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
        child->thumbnailUrl = ensureThumbnail(*asset, child->absolutePath);
        if (child->assetType == "scene3d") {
          child->isDirectory = true;
          if (_as && _rs) {
            _as->openAsset(fi.absoluteFilePath().toStdString(), _rs);
            child->isLoaded = _rs->isCreated(asset->id);
            buildSceneContainerChildren(child.get(), asset->id);
          }
        }
      } else {
        child->name = fi.completeBaseName();
        child->assetType = suffix == "prefab" ? "prefab" : "file";
      }
    }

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

void PhAssetBrowserModel::buildSceneContainerChildren(
    AssetNode *assetNode, const std::string &assetId) {
  if (!assetNode || !_rs) {
    return;
  }

  auto sceneContainer = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      _rs->getById(assetId));
  if (!sceneContainer || !sceneContainer->isLoaded()) {
    return;
  }

  // Subresources are listed flat under the container (no Mesh/Material/Texture
  // folders); the per-item asset type still drives the icon. Thumbnails go
  // through a synthetic sub-asset keyed by the published global id
  // ("<containerId>#<localId>"), backed by the owner's source file.
  const PhAsset *owner = _as ? _as->getById(assetId) : nullptr;
  auto addItem = [&](const QString &name, const QString &fragment,
                     const QString &type, const char *typeName) {
    auto item = std::make_unique<AssetNode>();
    item->name = name;
    item->absolutePath = assetNode->absolutePath + "#" + fragment;
    item->isDirectory = false;
    item->isVirtual = true;
    item->assetType = type;
    item->isLoaded = true;
    item->parent = assetNode;
    if (owner) {
      PhAsset subAsset;
      subAsset.id = assetId + "#" + fragment.toStdString();
      subAsset.typeName = typeName;
      subAsset.mode = owner->mode;
      subAsset.source = owner->source;
      item->thumbnailUrl = ensureThumbnail(subAsset, item->absolutePath);
    }
    assetNode->children.push_back(std::move(item));
  };

  for (const auto &mesh : sceneContainer->getMeshes())
    addItem(QString::fromStdString(mesh.name.empty() ? mesh.id : mesh.name),
            "mesh:" + QString::fromStdString(mesh.id), "mesh3d",
            "PhMesh3dResource");
  for (const auto &material : sceneContainer->getMaterials())
    addItem(QString::fromStdString(material.name.empty() ? material.id
                                                         : material.name),
            "mat:" + QString::fromStdString(material.id), "material",
            "PhPbrMaterial3dResource");
  for (const auto &texture : sceneContainer->getTextures())
    addItem(QString::fromStdString(texture.name.empty() ? texture.id
                                                        : texture.name),
            "tex:" + QString::fromStdString(texture.id), "texture",
            "PhTextureResource");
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

bool PhAssetBrowserModel::importAsReference(const QString &sourceUrl) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString src = normalizeUrl(sourceUrl);
  if (!QFileInfo::exists(src)) {
    emit importFailed(QString("File not found: %1").arg(src));
    return false;
  }
  if (!_as->importAsReference(src.toStdString(),
                              _currentNode->absolutePath.toStdString())) {
    emit importFailed("Failed to import as reference.");
    return false;
  }
  _as->openAsset((_currentNode->absolutePath + "/" +
                  QFileInfo(src).completeBaseName() + ".asset")
                     .toStdString(),
                 _rs);
  refresh();
  selectAsset(rowForChildName(QFileInfo(src).completeBaseName()));
  return true;
}

bool PhAssetBrowserModel::importAsCopy(const QString &sourceUrl) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString src = normalizeUrl(sourceUrl);
  const QFileInfo info(src);
  if (!info.exists()) {
    emit importFailed(QString("File not found: %1").arg(src));
    return false;
  }

  // A folder (e.g. a MuJoCo model with a sibling assets/ dir) is copied whole so
  // the scene's referenced meshes/textures come along and resolve.
  if (info.isDir()) {
    if (!_as->importFolderAsCopy(src.toStdString(),
                                 _currentNode->absolutePath.toStdString())) {
      emit importFailed("Failed to import folder as copy.");
      return false;
    }
    refresh();
    selectAsset(rowForChildName(info.fileName()));
    return true;
  }

  if (!_as->importAsCopy(src.toStdString(),
                         _currentNode->absolutePath.toStdString())) {
    emit importFailed("Failed to import as copy.");
    return false;
  }
  _as->openAsset((_currentNode->absolutePath + "/" +
                  QFileInfo(src).completeBaseName() + ".asset")
                     .toStdString(),
                 _rs);
  refresh();
  selectAsset(rowForChildName(QFileInfo(src).completeBaseName()));
  return true;
}

void PhAssetBrowserModel::importWithDialog(const QStringList &sourceUrls) {
  for (const QString &url : sourceUrls) {
    const QString src = normalizeUrl(url);
    const QString filename = QFileInfo(src).fileName();

    // A folder is always copied whole (referencing a folder is ill-defined --
    // there is no single file to link), so skip the Reference/Copy prompt.
    if (QFileInfo(src).isDir()) {
      importAsCopy(url);
      continue;
    }

    QMessageBox msgBox;
    msgBox.setWindowTitle("Import Asset");
    msgBox.setText(QString("Import \"%1\"").arg(filename));
    msgBox.setInformativeText(
        "Reference — links to the original file.\n"
        "Copy — copies the file into the project's data directory.");

    QPushButton *refBtn =
        msgBox.addButton("Reference", QMessageBox::AcceptRole);
    QPushButton *copyBtn = msgBox.addButton("Copy", QMessageBox::ActionRole);
    msgBox.addButton("Cancel", QMessageBox::RejectRole);
    msgBox.setDefaultButton(refBtn);

    msgBox.exec();

    if (msgBox.clickedButton() == refBtn)
      importAsReference(url);
    else if (msgBox.clickedButton() == copyBtn)
      importAsCopy(url);
  }
}

bool PhAssetBrowserModel::openAsset(const QString &assetPath) {
  if (!_as)
    return false;
  return _as->openAsset(assetPath.toStdString(), _rs);
}

bool PhAssetBrowserModel::isSceneType(const QString &typeName) const {
  if (typeName == "scene")
    return true;
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhScene");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base);
}

QString PhAssetBrowserModel::sceneKind(const QString &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  if (!ti)
    return {};
  auto derives = [ti](const char *baseName) {
    PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseName);
    return base && (ti == base || PhTypeRegistry::isDerivedFrom(ti, base));
  };
  if (derives("PhScene3d"))
    return "3D";
  if (derives("PhScene2d"))
    return "2D";
  if (derives("PhGraphScene"))
    return "Graph";
  return {};
}

bool PhAssetBrowserModel::isTextureType(const QString &typeName) const {
  if (typeName == "texture")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getType<PhTextureResource>();
  return ti && base && ti->isDerivedFrom(base);
}

bool PhAssetBrowserModel::isSceneContainerType(const QString &typeName) const {
  if (typeName == "scene3d")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getType<PhSceneContainer3dResource>();
  return ti && base && ti->isDerivedFrom(base);
}

bool PhAssetBrowserModel::isFontType(const QString &typeName) const {
  if (typeName == "font")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getType<PhFontResource>();
  return ti && base && ti->isDerivedFrom(base);
}

bool PhAssetBrowserModel::isMaterialType(const QString &typeName) const {
  if (typeName == "material")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getTypeByName("PhMaterial3dResource");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base);
}

bool PhAssetBrowserModel::isScriptType(const QString &typeName) const {
  if (typeName == "script")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getType<PhScriptResource>();
  return ti && base && (ti == base || ti->isDerivedFrom(base));
}

static bool isMediaTypeName(const QString &typeName) {
  if (typeName == "media")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *mediaSource = PhTypeRegistry::getTypeByName("PhMediaSourceResource");
  if (ti && mediaSource &&
      (ti == mediaSource || ti->isDerivedFrom(mediaSource)))
    return true;
  return ti && ti->getName() == "PhWebCamResource";
}

QString PhAssetBrowserModel::displayTypeName(const QString &typeName) const {
  return ::displayTypeName(typeName);
}

// Coarse UI category from a reflected (or legacy friendly) asset type name.
QString PhAssetBrowserModel::displayCategory(const QString &typeName) const {
  if (isSceneContainerType(typeName))
    return "scene3d";
  if (isTextureType(typeName))
    return "texture";
  if (isFontType(typeName))
    return "font";
  if (isMaterialType(typeName))
    return "material";
  if (isMediaTypeName(typeName))
    return "media";
  if (isScriptType(typeName))
    return "script";
  if (isSceneType(typeName))
    return "scene";
  return typeName;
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
                                      const QString &fileName) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString assetPath = QDir(_currentNode->absolutePath).filePath(fileName);
  if (!_as->createAsset(typeName.toStdString(), assetPath.toStdString())) {
    emit importFailed("Failed to create asset: " + fileName);
    return false;
  }
  refresh();
  return true;
}

QString PhAssetBrowserModel::defaultAssetName(const QString &typeName) const {
  if (isSceneType(typeName)) {
    const QString kind = sceneKind(typeName); // "3D" | "2D" | "Graph" | ""
    if (kind == "Graph")
      return QStringLiteral("New Graph");
    return kind.isEmpty() ? QStringLiteral("New Scene")
                          : QStringLiteral("New %1 Scene").arg(kind);
  }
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

  const AssetNode &n = *_currentNode->children[childRow];

  if (!_as) {
    emit importFailed("No project open.");
    return false;
  }

  // A container asset (e.g. a MuJoCo/scene container) is marked isDirectory so
  // it expands in the tree, but it is backed by a single .asset file -- not a
  // real folder. Route by the real filesystem type so deleteAsset trashes its
  // source file too, instead of deleteFolder orphaning it.
  const bool realFolder = n.isDirectory && n.assetType == "directory";
  const bool ok = realFolder
                      ? _as->deleteFolder(n.absolutePath.toStdString())
                      : _as->deleteAsset(n.absolutePath.toStdString());
  if (!ok) {
    emit importFailed(QString("Failed to delete: %1").arg(n.name));
    return false;
  }

  if (_selectedRow == row) {
    _selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
  }
  refresh();
  return true;
}

bool PhAssetBrowserModel::renameItem(int row, const QString &newName) {
  const QString trimmed = newName.trimmed();
  if (trimmed.isEmpty())
    return false;

  const int childRow = row - parentOffset();
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return false;

  const AssetNode &n = *_currentNode->children[childRow];

  if (!_as) {
    emit importFailed("No project open.");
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

  const bool ok =
      isDirectory ? _as->renameFolder(oldPath.toStdString(), base.toStdString())
                  : _as->renameAsset(oldPath.toStdString(), base.toStdString());
  if (!ok) {
    emit importFailed("Failed to rename: " + n.name);
    refresh();
    return false;
  }

  refresh();
  if (!isDirectory)
    emit assetRenamed(oldPath, newPath);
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
                                                 const QString &destDir) {
  if (!destDir.isEmpty())
    navigateToPath(destDir);
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return;
  }
  // No dialog: create immediately with an auto-numbered friendly default name,
  // then drop straight into inline rename (Unity-style).
  const QString base = QString::fromStdString(
      _as->uniqueAssetBaseName(_currentNode->absolutePath.toStdString(),
                               defaultAssetName(typeName).toStdString()));
  const QString newPath =
      QDir(_currentNode->absolutePath).filePath(base + ".asset");
  if (!createAsset(typeName, base + ".asset"))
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

void PhAssetBrowserModel::deleteItemInteractive(int row) {
  const int childRow = row - parentOffset();
  if (!_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(_currentNode->children.size()))
    return;
  const QString name = _currentNode->children[childRow]->name;

  if (PhEditor::getInstance().confirm(tr("Delete"),
                                      tr("Delete \"%1\"?").arg(name)))
    deleteItem(row);
}

void PhAssetBrowserModel::importFileInteractive() {
  const QStringList files = PhEditor::getInstance().openFiles(
      tr("Import Asset"),
      tr("All supported (*.png *.jpg *.jpeg *.bmp *.tga *.glb *.gltf *.fbx "
         "*.obj);;Images (*.png *.jpg *.jpeg *.bmp *.tga);;3D Models (*.glb "
         "*.gltf *.fbx *.obj)"));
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
      QStringLiteral("Geometry"), QStringLiteral("Material"),
      QStringLiteral("Texture"),  QStringLiteral("Text"),
      QStringLiteral("Animation"), QStringLiteral("Physics"),
      QStringLiteral("Media"),    QStringLiteral("AI"),
      QStringLiteral("Script")};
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
    for (const QString &type : it.value())
      sub->addAction(displayTypeName(type), this,
                     [this, type, dir] { createAssetInteractive(type, dir); });
  }
}

void PhAssetBrowserModel::populateContextMenu(QMenu &menu, int row,
                                              const QString &treePath) {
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

  if (row >= parentOffset()) {
    menu.addSeparator();
    menu.addAction(tr("Rename"), this, [this, row, treePath] {
      if (treePath.isEmpty())
        emit renameRequested(row);
      else
        emit renameRequestedPath(treePath);
    });
    menu.addAction(tr("Delete"), this,
                   [this, row] { deleteItemInteractive(row); });
  }
}

void PhAssetBrowserModel::showContextMenu(int row) {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);
  populateContextMenu(menu, row, {});
  menu.exec(QCursor::pos());
}

void PhAssetBrowserModel::showSortMenu() {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);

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
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);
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
