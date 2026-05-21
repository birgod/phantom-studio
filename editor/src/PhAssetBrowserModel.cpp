#include "PhAssetBrowserModel.hpp"
#include <PhAssetServer.hpp>
#include <PhFile.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhTypeRegistry.hpp>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QQmlEngine>
#include <QUrl>

// ── Construction
// ──────────────────────────────────────────────────────────────

PhAssetBrowserModel::PhAssetBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhAssetBrowserModel::setResourceServer(PhResourceServer *rs) { m_rs = rs; }
void PhAssetBrowserModel::setAssetServer(PhAssetServer *as) { m_as = as; }

// ── QAbstractListModel
// ────────────────────────────────────────────────────────

int PhAssetBrowserModel::parentOffset() const {
  return (m_currentNode && m_currentNode->parent) ? 1 : 0;
}

int PhAssetBrowserModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid() || !m_currentNode)
    return 0;
  return static_cast<int>(m_currentNode->children.size()) + parentOffset();
}

QVariant PhAssetBrowserModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || !m_currentNode)
    return {};
  int row = index.row();
  const int offset = parentOffset();
  if (row == 0 && offset == 1) {
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
      return QString("..");
    case PathRole:
      return m_currentNode->parent->absolutePath;
    case IsDirectoryRole:
      return true;
    case IsLoadedRole:
      return false;
    case AssetTypeRole:
      return QString("parent");
    default:
      return {};
    }
  }
  const int childRow = row - offset;
  if (childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size()))
    return {};
  const AssetNode &n = *m_currentNode->children[childRow];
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
  default:
    return {};
  }
}

QHash<int, QByteArray> PhAssetBrowserModel::roleNames() const {
  return {
      {NameRole, "fileName"},           {PathRole, "filePath"},
      {IsDirectoryRole, "isDirectory"}, {IsLoadedRole, "isLoaded"},
      {AssetTypeRole, "assetType"},
  };
}

// ── Navigation
// ────────────────────────────────────────────────────────────────

QString PhAssetBrowserModel::rootPath() const { return m_rootPath; }

void PhAssetBrowserModel::setRootPath(const QString &path) {
  if (m_rootPath == path)
    return;
  m_rootPath = path;
  QDir().mkpath(path);
  emit rootPathChanged();
  refresh();
}

QString PhAssetBrowserModel::currentPath() const {
  return m_currentNode ? m_currentNode->absolutePath : QString{};
}

void PhAssetBrowserModel::navigateUp() {
  if (!m_currentNode || !m_currentNode->parent)
    return;
  beginResetModel();
  m_currentNode = m_currentNode->parent;
  endResetModel();
  emit currentPathChanged();
  m_selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

void PhAssetBrowserModel::navigateInto(int row) {
  if (!m_currentNode)
    return;
  const int offset = parentOffset();
  if (row == 0 && offset == 1) {
    navigateUp();
    return;
  }
  const int childRow = row - offset;
  if (childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size()))
    return;
  AssetNode *child = m_currentNode->children[childRow].get();
  if (!child->isDirectory)
    return;
  beginResetModel();
  m_currentNode = child;
  endResetModel();
  emit currentPathChanged();
  m_selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

void PhAssetBrowserModel::selectAsset(int row) {
  const int offset = parentOffset();
  const int childRow = row - offset;
  if (!m_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size())) {
    m_selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
    return;
  }
  const AssetNode &n = *m_currentNode->children[childRow];
  if (n.isDirectory) {
    m_selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
    return;
  }
  m_selectedRow = row;
  emit selectedRowChanged();
  emit assetSelected(n.absolutePath);
}

void PhAssetBrowserModel::refresh() {
  if (m_rootPath.isEmpty())
    return;

  const QString savedPath =
      m_currentNode ? m_currentNode->absolutePath : QString{};

  if (m_as)
    m_as->scanDirectory(m_rootPath.toStdString());

  beginResetModel();
  m_currentNode = nullptr;

  m_rootNode = std::make_unique<AssetNode>();
  m_rootNode->name = QFileInfo(m_rootPath).fileName();
  m_rootNode->absolutePath = QDir(m_rootPath).absolutePath();
  m_rootNode->isDirectory = true;
  m_rootNode->assetType = "directory";
  buildTree(m_rootNode.get());

  m_currentNode = savedPath.isEmpty() ? nullptr : findNode(savedPath);
  if (!m_currentNode)
    m_currentNode = m_rootNode.get();

  endResetModel();
  emit currentPathChanged();
  m_selectedRow = -1;
  emit selectedRowChanged();
  emit assetSelected({});
}

// ── Tree building
// ─────────────────────────────────────────────────────────────

void PhAssetBrowserModel::buildTree(AssetNode *node) {
  QDir dir(node->absolutePath);
  if (!dir.exists())
    return;

  // unused after ID migration — isLoaded now uses rs->isCreated(id)

  const auto entries =
      dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                        QDir::DirsFirst | QDir::Name);

  for (const QFileInfo &fi : entries) {
    if (!fi.isDir() && fi.suffix().toLower() != "asset")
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
          m_as ? m_as->getByPath(fi.absoluteFilePath().toStdString()) : nullptr;
      if (asset) {
        const QString rawName =
            asset->originalName.empty()
                ? fi.completeBaseName()
                : QString::fromStdString(asset->originalName);
        child->name = QFileInfo(rawName).completeBaseName();
        child->assetType = QString::fromStdString(asset->typeName);
        child->isLoaded = m_rs ? m_rs->isCreated(asset->id) : false;
        if (asset->typeName == "scene3d") {
          child->isDirectory = true;
          if (m_as && m_rs) {
            m_as->openAsset(fi.absoluteFilePath().toStdString(), m_rs);
            child->isLoaded = m_rs->isCreated(asset->id);
            buildSceneContainerChildren(child.get(), asset->id);
          }
        }
      } else {
        child->name = fi.completeBaseName();
        child->assetType = "file";
      }
    }

    node->children.push_back(std::move(child));
  }
}

void PhAssetBrowserModel::buildSceneContainerChildren(
    AssetNode *assetNode, const std::string &assetId) {
  if (!assetNode || !m_rs) {
    return;
  }

  auto sceneContainer =
      std::dynamic_pointer_cast<PhSceneContainer3d>(m_rs->getById(assetId));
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

PhAssetBrowserModel::AssetNode *
PhAssetBrowserModel::findNode(const QString &absolutePath) const {
  if (!m_rootNode)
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
  return search(m_rootNode.get());
}

// ── Import
// ────────────────────────────────────────────────────────────────────

static QString normalizeUrl(const QString &url) {
  return url.startsWith("file://") ? QUrl(url).toLocalFile() : url;
}

bool PhAssetBrowserModel::importAsReference(const QString &sourceUrl) {
  if (!m_as || !m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString src = normalizeUrl(sourceUrl);
  if (!QFileInfo::exists(src)) {
    emit importFailed(QString("File not found: %1").arg(src));
    return false;
  }
  if (!m_as->importAsReference(src.toStdString(),
                               m_currentNode->absolutePath.toStdString())) {
    emit importFailed("Failed to import as reference.");
    return false;
  }
  m_as->openAsset((m_currentNode->absolutePath + "/" +
                   QFileInfo(src).completeBaseName() + ".asset")
                      .toStdString(),
                  m_rs);
  refresh();
  return true;
}

bool PhAssetBrowserModel::importAsCopy(const QString &sourceUrl) {
  if (!m_as || !m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString src = normalizeUrl(sourceUrl);
  if (!QFileInfo::exists(src)) {
    emit importFailed(QString("File not found: %1").arg(src));
    return false;
  }
  if (!m_as->importAsCopy(src.toStdString(),
                          m_currentNode->absolutePath.toStdString())) {
    emit importFailed("Failed to import as copy.");
    return false;
  }
  m_as->openAsset((m_currentNode->absolutePath + "/" +
                   QFileInfo(src).completeBaseName() + ".asset")
                      .toStdString(),
                  m_rs);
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

// ── Open
// ──────────────────────────────────────────────────────────────────────

bool PhAssetBrowserModel::openAsset(const QString &assetPath) {
  if (!m_as)
    return false;
  return m_as->openAsset(assetPath.toStdString(), m_rs);
}

bool PhAssetBrowserModel::isSceneType(const QString &typeName) const {
  if (typeName == "scene")
    return true;
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName.toStdString());
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhScene");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base);
}

void PhAssetBrowserModel::activateScene(int row) {
  const int childRow = row - parentOffset();
  if (!m_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size()))
    return;
  const AssetNode &n = *m_currentNode->children[childRow];
  if (n.isDirectory)
    return;
  emit sceneAssetActivated(n.absolutePath);
}

// ── Asset types / creation
// ────────────────────────────────────────────────────

QStringList PhAssetBrowserModel::availableAssetTypes() const {
  if (!m_as)
    return {};
  QStringList result;
  for (const auto &t : m_as->availableAssetTypes())
    result << QString::fromStdString(t);
  return result;
}

bool PhAssetBrowserModel::createAsset(const QString &typeName,
                                      const QString &fileName) {
  if (!m_as || !m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString assetPath =
      QDir(m_currentNode->absolutePath).filePath(fileName);
  if (!m_as->createAsset(typeName.toStdString(), assetPath.toStdString())) {
    emit importFailed("Failed to create asset: " + fileName);
    return false;
  }
  refresh();
  if (isSceneType(typeName))
    emit sceneAssetActivated(assetPath);
  return true;
}

bool PhAssetBrowserModel::createFolder(const QString &folderName) {
  if (!m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  const QString path = QDir(m_currentNode->absolutePath).filePath(folderName);
  if (!QDir().mkpath(path)) {
    emit importFailed("Failed to create folder: " + folderName);
    return false;
  }
  refresh();
  return true;
}

bool PhAssetBrowserModel::deleteItem(int row) {
  const int childRow = row - parentOffset();
  if (!m_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size()))
    return false;

  const AssetNode &n = *m_currentNode->children[childRow];

  if (n.isDirectory) {
    if (!QDir(n.absolutePath).removeRecursively()) {
      emit importFailed("Failed to delete folder: " + n.name);
      return false;
    }
  } else {
    // Remove companion data file (.scene etc.) if asset references one
    if (m_as) {
      const PhAsset *asset = m_as->getByPath(n.absolutePath.toStdString());
      if (asset && !asset->source.empty()) {
        const QString src =
            QString::fromStdString(PhFile::resolvePath(asset->source));
        if (QFileInfo::exists(src))
          QFile::remove(src);
      }
      m_as->unloadAsset(n.absolutePath.toStdString());
    }
    if (!QFile::remove(n.absolutePath)) {
      emit importFailed(QString("Failed to delete: %1").arg(n.absolutePath));
      return false;
    }
  }

  if (m_selectedRow == row) {
    m_selectedRow = -1;
    emit selectedRowChanged();
    emit assetSelected({});
  }
  refresh();
  return true;
}

// ── Rename
// ────────────────────────────────────────────────────────────────────

bool PhAssetBrowserModel::renameItem(int row, const QString &newName) {
  const QString trimmed = newName.trimmed();
  if (trimmed.isEmpty())
    return false;

  const int childRow = row - parentOffset();
  if (!m_currentNode || childRow < 0 ||
      childRow >= static_cast<int>(m_currentNode->children.size()))
    return false;

  const AssetNode &n = *m_currentNode->children[childRow];
  const QFileInfo fi(n.absolutePath);
  const QString dir = fi.absolutePath();

  if (n.isDirectory) {
    const QString newPath = dir + "/" + trimmed;
    if (!QDir().rename(n.absolutePath, newPath)) {
      emit importFailed("Failed to rename folder: " + n.name);
      return false;
    }
  } else {
    // Rename companion data file first (source), then the .asset file
    if (m_as) {
      const PhAsset *asset = m_as->getByPath(n.absolutePath.toStdString());
      if (asset && !asset->source.empty()) {
        const QFileInfo srcFi(
            QString::fromStdString(PhFile::resolvePath(asset->source)));
        if (srcFi.exists()) {
          const QString newSrcPath =
              srcFi.absolutePath() + "/" + trimmed + "." + srcFi.suffix();
          QFile::rename(srcFi.absoluteFilePath(), newSrcPath);
          // Update .asset on disk with new source path and originalName
          PhAsset updated = *asset;
          updated.source =
              PhAssetServer::makeAssetSourcePath(newSrcPath.toStdString());
          updated.originalName = (trimmed + "." + srcFi.suffix()).toStdString();
          updated.save(n.absolutePath.toStdString());
        }
      }
      m_as->unloadAsset(n.absolutePath.toStdString());
    }

    const QString newAssetPath = dir + "/" + trimmed + ".asset";
    if (!QFile::rename(n.absolutePath, newAssetPath)) {
      emit importFailed("Failed to rename: " + n.name);
      refresh();
      return false;
    }

    if (m_as)
      m_as->loadAsset(newAssetPath.toStdString());
  }

  refresh();
  return true;
}

// ── QML registration
// ──────────────────────────────────────────────────────────

static void registerQmlTypes_PhAssetBrowserModel() {
  qmlRegisterUncreatableType<PhAssetBrowserModel>(
      "Phantom", 1, 0, "PhAssetBrowserModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetBrowserModel)
