#include "PhAssetBrowserModel.hpp"
#include "PhAsset.hpp"
#include <PhModel3d.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneAsset.hpp>
#include <PhTexture.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlEngine>
#include <QUrl>
#include <unordered_map>

static const std::unordered_map<std::string, std::string> kExtensionTypes = {
    {"glb", "model"},    {"gltf", "model"},   {"fbx", "model"},   {"obj", "model"},
    {"png", "texture"},  {"jpg", "texture"},  {"jpeg", "texture"},
    {"bmp", "texture"},  {"tga", "texture"},
    {"wav", "audio"},    {"mp3", "audio"},     {"ogg", "audio"},
    {"phscene", "scene"},{"json", "scene"},    {"scene", "scene"},
    {"spv", "shader"},
    {"phmat", "material"},
};

// ── Construction ──────────────────────────────────────────────────────────────

PhAssetBrowserModel::PhAssetBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhAssetBrowserModel::setResourceServer(PhResourceServer *rs) { m_rs = rs; }

void PhAssetBrowserModel::setDataPath(const QString &path) {
  m_dataPath = path;
  QDir().mkpath(path);
}

// ── QAbstractListModel ────────────────────────────────────────────────────────

int PhAssetBrowserModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid() || !m_currentNode) return 0;
  return static_cast<int>(m_currentNode->children.size());
}

QVariant PhAssetBrowserModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || !m_currentNode) return {};
  int row = index.row();
  if (row < 0 || row >= static_cast<int>(m_currentNode->children.size())) return {};
  const AssetNode &n = *m_currentNode->children[row];
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:        return n.name;
  case PathRole:        return n.absolutePath;
  case IsDirectoryRole: return n.isDirectory;
  case IsLoadedRole:    return n.isLoaded;
  case AssetTypeRole:   return n.assetType;
  default:              return {};
  }
}

QHash<int, QByteArray> PhAssetBrowserModel::roleNames() const {
  return {
      {NameRole,        "fileName"},
      {PathRole,        "filePath"},
      {IsDirectoryRole, "isDirectory"},
      {IsLoadedRole,    "isLoaded"},
      {AssetTypeRole,   "assetType"},
  };
}

// ── Navigation ────────────────────────────────────────────────────────────────

QString PhAssetBrowserModel::rootPath() const { return m_rootPath; }

void PhAssetBrowserModel::setRootPath(const QString &path) {
  if (m_rootPath == path) return;
  m_rootPath = path;
  QDir().mkpath(path);
  emit rootPathChanged();
  refresh();
}

QString PhAssetBrowserModel::currentPath() const {
  return m_currentNode ? m_currentNode->absolutePath : QString{};
}

void PhAssetBrowserModel::navigateUp() {
  if (!m_currentNode || !m_currentNode->parent) return;
  beginResetModel();
  m_currentNode = m_currentNode->parent;
  endResetModel();
  emit currentPathChanged();
}

void PhAssetBrowserModel::navigateInto(int row) {
  if (!m_currentNode) return;
  if (row < 0 || row >= static_cast<int>(m_currentNode->children.size())) return;
  AssetNode *child = m_currentNode->children[row].get();
  if (!child->isDirectory) return;
  beginResetModel();
  m_currentNode = child;
  endResetModel();
  emit currentPathChanged();
}

void PhAssetBrowserModel::refresh() {
  const QString savedPath = m_currentNode ? m_currentNode->absolutePath : QString{};

  QStringList loadedPaths;
  if (m_rs) {
    for (const auto &p : m_rs->getCreatedPaths())
      loadedPaths << QString::fromStdString(p);
  }

  beginResetModel();
  m_currentNode = nullptr;

  m_rootNode = std::make_unique<AssetNode>();
  m_rootNode->name = QFileInfo(m_rootPath).fileName();
  m_rootNode->absolutePath = QDir(m_rootPath).absolutePath();
  m_rootNode->isDirectory = true;
  m_rootNode->assetType = "directory";
  buildTree(m_rootNode.get(), loadedPaths);

  m_currentNode = savedPath.isEmpty() ? nullptr : findNode(savedPath);
  if (!m_currentNode) m_currentNode = m_rootNode.get();

  endResetModel();
  emit currentPathChanged();
}

// ── Tree building (.asset files only) ────────────────────────────────────────

void PhAssetBrowserModel::buildTree(AssetNode *node,
                                    const QStringList &loadedPaths) {
  QDir dir(node->absolutePath);
  if (!dir.exists()) return;

  const auto entries = dir.entryInfoList(
      QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
      QDir::DirsFirst | QDir::Name);

  for (const QFileInfo &fi : entries) {
    // Skip non-.asset files (raw data files are managed internally)
    if (!fi.isDir() && fi.suffix().toLower() != "asset") continue;

    auto child = std::make_unique<AssetNode>();
    child->absolutePath = fi.absoluteFilePath();
    child->isDirectory = fi.isDir();
    child->parent = node;

    if (fi.isDir()) {
      child->name = fi.fileName();
      child->assetType = "directory";
    } else {
      // Read .asset metadata for display
      PhAsset asset = PhAsset::load(fi.absoluteFilePath());
      child->name = asset.originalName.isEmpty() ? fi.completeBaseName()
                                                  : asset.originalName;
      child->assetType = asset.typeName;
      child->isLoaded = loadedPaths.contains(asset.source);

      if (fi.isDir()) buildTree(child.get(), loadedPaths);
    }

    if (fi.isDir()) buildTree(child.get(), loadedPaths);
    node->children.push_back(std::move(child));
  }
}

PhAssetBrowserModel::AssetNode *
PhAssetBrowserModel::findNode(const QString &absolutePath) const {
  if (!m_rootNode) return nullptr;
  std::function<AssetNode *(AssetNode *)> search =
      [&](AssetNode *node) -> AssetNode * {
    if (node->absolutePath == absolutePath) return node;
    for (auto &child : node->children)
      if (auto *found = search(child.get())) return found;
    return nullptr;
  };
  return search(m_rootNode.get());
}

// ── Import ────────────────────────────────────────────────────────────────────

bool PhAssetBrowserModel::importAsReference(const QString &sourceUrl) {
  if (!m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }

  const QString sourcePath = sourceUrl.startsWith("file://")
                                 ? QUrl(sourceUrl).toLocalFile() : sourceUrl;
  QFileInfo fi(sourcePath);
  if (!fi.exists() || fi.isDir()) {
    emit importFailed(QString("File not found: %1").arg(sourcePath));
    return false;
  }

  const QString uuid = PhAsset::generateUuid();
  const QString assetName = fi.completeBaseName() + ".asset";
  const QString assetPath =
      QDir(m_currentNode->absolutePath).filePath(assetName);
  const QString typeName =
      assetTypeForExtension(fi.suffix().toLower());

  if (!createAssetFile(assetPath, typeName, "reference",
                       fi.absoluteFilePath(), fi.fileName())) {
    emit importFailed("Failed to create asset file.");
    return false;
  }

  openAsset(assetPath);
  refresh();
  return true;
}

bool PhAssetBrowserModel::importAsCopy(const QString &sourceUrl) {
  if (!m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    emit importFailed("No project open.");
    return false;
  }
  if (m_dataPath.isEmpty()) {
    emit importFailed("Data path not configured.");
    return false;
  }

  const QString sourcePath = sourceUrl.startsWith("file://")
                                 ? QUrl(sourceUrl).toLocalFile() : sourceUrl;
  QFileInfo fi(sourcePath);
  if (!fi.exists() || fi.isDir()) {
    emit importFailed(QString("File not found: %1").arg(sourcePath));
    return false;
  }

  const QString uuid = PhAsset::generateUuid();
  const QString ext = fi.suffix().toLower();
  const QString dataFileName = uuid + (ext.isEmpty() ? "" : "." + ext);
  const QString dataFilePath = QDir(m_dataPath).filePath(dataFileName);

  if (!QFile::copy(fi.absoluteFilePath(), dataFilePath)) {
    emit importFailed(QString("Failed to copy to data dir: %1").arg(dataFilePath));
    return false;
  }

  const QString assetName = fi.completeBaseName() + ".asset";
  const QString assetPath =
      QDir(m_currentNode->absolutePath).filePath(assetName);
  const QString typeName = assetTypeForExtension(ext);

  if (!createAssetFile(assetPath, typeName, "copy", dataFilePath,
                       fi.fileName())) {
    emit importFailed("Failed to create asset file.");
    return false;
  }

  openAsset(assetPath);
  refresh();
  return true;
}

bool PhAssetBrowserModel::createAssetFile(const QString &assetPath,
                                          const QString &typeName,
                                          const QString &mode,
                                          const QString &source,
                                          const QString &originalName) {
  PhAsset asset;
  asset.uuid = PhAsset::generateUuid();
  asset.typeName = typeName;
  asset.mode = mode;
  asset.source = source;
  asset.originalName = originalName;
  return asset.save(assetPath);
}

// ── Open / Load ───────────────────────────────────────────────────────────────

bool PhAssetBrowserModel::openAsset(const QString &assetPath) {
  if (!m_rs) return false;

  PhAsset asset = PhAsset::load(assetPath);
  if (!asset.isValid()) return false;

  const std::string source = asset.source.toStdString();

  if (asset.typeName == "model") {
    auto model = m_rs->create<PhModel3d>(source);
    if (model && !model->isLoaded())
      model->loadFromFile(source);
  } else if (asset.typeName == "texture") {
    m_rs->create<PhTexture>(source);
  } else if (asset.typeName == "scene") {
    auto scene = m_rs->create<PhSceneAsset>(source);
    if (scene) scene->loadFromFile(asset.source.toStdString());
  }

  return true;
}

// ── Reflection-based asset creation ──────────────────────────────────────────

QStringList PhAssetBrowserModel::availableAssetTypes() const {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
  if (!base) return {};
  QStringList result;
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      result << QString::fromStdString(ti->getName());
  }
  result.sort();
  return result;
}

bool PhAssetBrowserModel::createAsset(const QString &typeName,
                                      const QString &fileName) {
  if (!m_currentNode || m_currentNode->absolutePath.isEmpty() || !m_rs) {
    emit importFailed("No project open.");
    return false;
  }

  const QString assetPath =
      QDir(m_currentNode->absolutePath).filePath(fileName);

  PhAsset asset;
  asset.uuid = PhAsset::generateUuid();
  asset.typeName = typeName;
  asset.mode = "internal";
  asset.source = assetPath;
  asset.originalName = fileName;
  if (!asset.save(assetPath)) {
    emit importFailed("Failed to create asset: " + fileName);
    return false;
  }

  refresh();
  return true;
}

// ── Helpers ───────────────────────────────────────────────────────────────────

QString PhAssetBrowserModel::assetTypeForExtension(const QString &ext) {
  auto it = kExtensionTypes.find(ext.toStdString());
  return it != kExtensionTypes.end() ? QString::fromStdString(it->second)
                                     : QStringLiteral("file");
}

static void registerQmlTypes_PhAssetBrowserModel() {
  qmlRegisterUncreatableType<PhAssetBrowserModel>(
      "Phantom", 1, 0, "PhAssetBrowserModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetBrowserModel)
