#include "PhAssetBrowserModel.hpp"
#include "PhEditor.hpp"
#include <PhAssetServer.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhFontSystem.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhTexture.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QQmlEngine>
#include <QUrl>
#include <QWidget>

PhAssetBrowserModel::PhAssetBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhAssetBrowserModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }
void PhAssetBrowserModel::setAssetServer(PhAssetServer *as) { _as = as; }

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
      {NameRole, "fileName"},           {PathRole, "filePath"},
      {IsDirectoryRole, "isDirectory"}, {IsLoadedRole, "isLoaded"},
      {AssetTypeRole, "assetType"},     {TypeNameRole, "typeName"},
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

  _currentNode = savedPath.isEmpty() ? nullptr : findNode(savedPath);
  if (!_currentNode)
    _currentNode = _rootNode.get();

  endResetModel();
  emit currentPathChanged();
  _selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

void PhAssetBrowserModel::buildTree(AssetNode *node) {
  QDir dir(node->absolutePath);
  if (!dir.exists())
    return;

  // unused after ID migration — isLoaded now uses rs->isCreated(id)

  const auto entries =
      dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                        QDir::DirsFirst | QDir::Name);

  for (const QFileInfo &fi : entries) {
    const QString suffix = fi.suffix().toLower();
    if (!fi.isDir() && suffix != "asset" && suffix != "prefab")
      continue;

    auto child = std::make_unique<AssetNode>();
    child->absolutePath = fi.absoluteFilePath();
    child->isDirectory = fi.isDir();
    child->parent = node;

    if (fi.isDir()) {
      child->name = fi.fileName();
      child->assetType = "directory";
      buildTree(child.get());
    } else {
      const PhAsset *asset =
          _as ? _as->getByPath(fi.absoluteFilePath().toStdString()) : nullptr;
      if (asset) {
        const QString rawName =
            asset->originalName.empty()
                ? fi.completeBaseName()
                : QString::fromStdString(asset->originalName);
        child->name = QFileInfo(rawName).completeBaseName();
        // Map the reflected type name to a coarse display category for the UI.
        child->typeName = QString::fromStdString(asset->typeName);
        child->assetType = displayCategory(child->typeName);
        child->isLoaded = _rs ? _rs->isCreated(asset->id) : false;
        if (isTextureType(child->assetType))
          child->thumbnailUrl = ensureThumbnail(*asset);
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
}

void PhAssetBrowserModel::buildSceneContainerChildren(
    AssetNode *assetNode, const std::string &assetId) {
  if (!assetNode || !_rs) {
    return;
  }

  auto sceneContainer =
      std::dynamic_pointer_cast<PhSceneContainer3d>(_rs->getById(assetId));
  if (!sceneContainer || !sceneContainer->isLoaded()) {
    return;
  }

  auto addCategory = [&](const QString &name, const QString &type) {
    auto category = std::make_unique<AssetNode>();
    category->name = name;
    category->absolutePath = assetNode->absolutePath + "#" + type;
    category->isDirectory = true;
    category->isVirtual = true;
    category->assetType = type;
    category->isLoaded = true;
    category->parent = assetNode;
    assetNode->children.push_back(std::move(category));
    return assetNode->children.back().get();
  };

  AssetNode *meshes = addCategory("Meshes", "scene3d_meshes");
  for (const auto &mesh : sceneContainer->getMeshes()) {
    QString primitiveId;
    for (const auto &primitive : sceneContainer->getPrimitives()) {
      if (primitive.meshId == mesh.id) {
        primitiveId = QString::fromStdString(primitive.id);
        break;
      }
    }
    if (primitiveId.isEmpty()) {
      continue;
    }

    auto item = std::make_unique<AssetNode>();
    item->name =
        QString::fromStdString(mesh.name.empty() ? mesh.id : mesh.name);
    item->absolutePath = assetNode->absolutePath + "#primitive:" + primitiveId;
    item->isDirectory = false;
    item->isVirtual = true;
    item->assetType = "mesh3d";
    item->isLoaded = true;
    item->parent = meshes;
    meshes->children.push_back(std::move(item));
  }

  AssetNode *materials = addCategory("Materials", "scene3d_materials");
  for (const auto &material : sceneContainer->getMaterials()) {
    auto item = std::make_unique<AssetNode>();
    item->name = QString::fromStdString(material.name.empty() ? material.id
                                                              : material.name);
    item->absolutePath = assetNode->absolutePath +
                         "#material:" + QString::fromStdString(material.id);
    item->isDirectory = false;
    item->isVirtual = true;
    item->assetType = "material";
    item->isLoaded = true;
    item->parent = materials;
    materials->children.push_back(std::move(item));
  }

  AssetNode *textures = addCategory("Textures", "scene3d_textures");
  for (const auto &texture : sceneContainer->getTextures()) {
    auto item = std::make_unique<AssetNode>();
    item->name = QString::fromStdString(texture.name.empty() ? texture.id
                                                             : texture.name);
    item->absolutePath = assetNode->absolutePath +
                         "#texture:" + QString::fromStdString(texture.id);
    item->isDirectory = false;
    item->isVirtual = true;
    item->assetType = "texture";
    item->isLoaded = true;
    item->parent = textures;
    textures->children.push_back(std::move(item));
  }
}

QString PhAssetBrowserModel::ensureThumbnail(const PhAsset &asset) const {
  const QString source =
      QString::fromStdString(PhAssetServer::resolveSource(asset));
  const QFileInfo sourceInfo(source);
  if (!sourceInfo.isFile())
    return {};

  const QByteArray cacheKey = QCryptographicHash::hash(
      QByteArray::fromStdString(asset.id), QCryptographicHash::Sha256);
  const QString cacheDirectory =
      QString::fromStdString(PhFilePath::resolveString("cache://thumbnails"));
  const QString cachePath =
      QDir(cacheDirectory)
          .filePath(QString::fromLatin1(cacheKey.toHex()) +
                    QStringLiteral(".png"));
  const QFileInfo cacheInfo(cachePath);
  if (cacheInfo.isFile() &&
      cacheInfo.lastModified() >= sourceInfo.lastModified())
    return QUrl::fromLocalFile(cachePath).toString();

  QImageReader reader(source);
  reader.setAutoTransform(true);
  const QSize sourceSize = reader.size();
  if (sourceSize.isValid())
    reader.setScaledSize(sourceSize.scaled(128, 128, Qt::KeepAspectRatio));

  QImage image = reader.read();
  if (image.isNull())
    return {};
  if (image.width() > 128 || image.height() > 128)
    image =
        image.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);

  if (!QDir().mkpath(cacheDirectory) || !image.save(cachePath, "PNG"))
    return {};
  return QUrl::fromLocalFile(cachePath).toString();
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
  return true;
}

QStringList PhAssetBrowserModel::systemFontFamilies() const {
  QStringList out;
  for (const std::string &f : PhFontSystem::listFamilies())
    out << QString::fromStdString(f);
  return out;
}

QStringList PhAssetBrowserModel::systemFontStyles(const QString &family) const {
  QStringList out;
  const std::string fam = family.toStdString();
  for (const PhSystemFont &f : PhFontSystem::listFonts())
    if (f.family == fam)
      out << QString::fromStdString(f.style);
  return out;
}

bool PhAssetBrowserModel::importSystemFont(const QString &family,
                                           const QString &style, bool asCopy) {
  const std::string file =
      PhFontSystem::resolve(family.toStdString(), style.toStdString());
  if (file.empty()) {
    emit importFailed(QString("Font not found: %1").arg(family));
    return false;
  }
  const QString path = QString::fromStdString(file);
  return asCopy ? importAsCopy(path) : importAsReference(path);
}

bool PhAssetBrowserModel::importAsCopy(const QString &sourceUrl) {
  if (!_as || !_currentNode || _currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString src = normalizeUrl(sourceUrl);
  if (!QFileInfo::exists(src)) {
    emit importFailed(QString("File not found: %1").arg(src));
    return false;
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
  return true;
}

void PhAssetBrowserModel::importWithDialog(const QStringList &sourceUrls) {
  for (const QString &url : sourceUrls) {
    const QString src = normalizeUrl(url);
    const QString filename = QFileInfo(src).fileName();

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
  auto *base = PhTypeRegistry::getType<PhTexture>();
  return ti && base && ti->isDerivedFrom(base);
}

bool PhAssetBrowserModel::isSceneContainerType(const QString &typeName) const {
  if (typeName == "scene3d")
    return true;
  auto *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  auto *base = PhTypeRegistry::getType<PhSceneContainer3d>();
  return ti && base && ti->isDerivedFrom(base);
}

// Coarse UI category from a reflected (or legacy friendly) asset type name.
QString PhAssetBrowserModel::displayCategory(const QString &typeName) const {
  if (isSceneContainerType(typeName))
    return "scene3d";
  if (isTextureType(typeName))
    return "texture";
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
  if (isSceneType(typeName))
    emit sceneAssetActivated(assetPath);
  return true;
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

  const bool ok = n.isDirectory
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

  const bool isDirectory = n.isDirectory;
  const QString oldPath = n.absolutePath;
  const QString newPath =
      QFileInfo(oldPath).dir().filePath(trimmed + ".asset");

  const bool ok =
      isDirectory
          ? _as->renameFolder(oldPath.toStdString(), trimmed.toStdString())
          : _as->renameAsset(oldPath.toStdString(), trimmed.toStdString());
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

void PhAssetBrowserModel::createAssetInteractive(const QString &typeName) {
  const QString base = (typeName == "scene" || typeName == "PhScene3d")
                           ? QStringLiteral("NewScene")
                           : typeName.toLower();
  const QString name = PhEditor::getInstance().promptText(
      tr("Create Asset"), tr("Name (type: %1)").arg(typeName),
      base + ".asset");
  if (!name.isEmpty())
    createAsset(typeName, name);
}

void PhAssetBrowserModel::createFolderInteractive() {
  const QString name = PhEditor::getInstance().promptText(
      tr("New Folder"), tr("Folder name"), tr("NewFolder"));
  if (!name.isEmpty())
    createFolder(name);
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

void PhAssetBrowserModel::importSystemFontInteractive() {
  const QVariantMap r = PhEditor::getInstance().openDialog(
      "qrc:/src/common/dialogs/FontImportForm.qml", tr("Import System Font"),
      {}, {{"assetModel", this}});
  const QString family = r.value("family").toString();
  if (!family.isEmpty())
    importSystemFont(family, r.value("style").toString(),
                     r.value("copy").toBool());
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

void PhAssetBrowserModel::showContextMenu(int row) {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);

  menu.addAction(tr("Import File..."), this,
                 [this] { importFileInteractive(); });
  menu.addAction(tr("System Font..."), this,
                 [this] { importSystemFontInteractive(); });
  menu.addSeparator();
  QMenu *create = menu.addMenu(tr("New Asset"));
  for (const QString &type : availableAssetTypes())
    create->addAction(type, this,
                      [this, type] { createAssetInteractive(type); });
  menu.addAction(tr("New Folder..."), this,
                 [this] { createFolderInteractive(); });

  if (row >= parentOffset()) {
    menu.addSeparator();
    menu.addAction(tr("Rename"), this,
                   [this, row] { emit renameRequested(row); });
    menu.addAction(tr("Delete"), this,
                   [this, row] { deleteItemInteractive(row); });
  }
  menu.exec(QCursor::pos());
}

void PhAssetBrowserModel::showCreateAssetMenu() {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);
  for (const QString &type : availableAssetTypes())
    menu.addAction(type, this,
                   [this, type] { createAssetInteractive(type); });
  menu.exec(QCursor::pos());
}

static void registerQmlTypes_PhAssetBrowserModel() {
  qmlRegisterUncreatableType<PhAssetBrowserModel>(
      "Phantom", 1, 0, "PhAssetBrowserModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetBrowserModel)
