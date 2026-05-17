#include "PhResourceBrowserModel.hpp"
#include <PhModel3d.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhTexture.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlEngine>
#include <QUrl>

// ── Construction ──────────────────────────────────────────────────────────────

PhResourceBrowserModel::PhResourceBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhResourceBrowserModel::setResourceServer(PhResourceServer *rs) {
  m_rs = rs;
}

// ── QAbstractListModel ────────────────────────────────────────────────────────

int PhResourceBrowserModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid() || !m_currentNode)
    return 0;
  return static_cast<int>(m_currentNode->children.size());
}

QVariant PhResourceBrowserModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || !m_currentNode)
    return {};
  int row = index.row();
  if (row < 0 || row >= static_cast<int>(m_currentNode->children.size()))
    return {};
  const ResourceNode &n = *m_currentNode->children[row];
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:       return n.name;
  case PathRole:       return n.absolutePath;
  case IsDirectoryRole: return n.isDirectory;
  case IsLoadedRole:   return n.isLoaded;
  case TypeRole:       return n.type;
  default:             return {};
  }
}

QHash<int, QByteArray> PhResourceBrowserModel::roleNames() const {
  return {
      {NameRole,        "fileName"},
      {PathRole,        "filePath"},
      {IsDirectoryRole, "isDirectory"},
      {IsLoadedRole,    "isLoaded"},
      {TypeRole,        "fileType"},
  };
}

// ── Navigation ────────────────────────────────────────────────────────────────

QString PhResourceBrowserModel::rootPath() const { return m_rootPath; }

void PhResourceBrowserModel::setRootPath(const QString &path) {
  if (m_rootPath == path)
    return;
  m_rootPath = path;
  emit rootPathChanged();
  refresh();
}

QString PhResourceBrowserModel::currentPath() const {
  return m_currentNode ? m_currentNode->absolutePath : QString{};
}

void PhResourceBrowserModel::navigateUp() {
  if (!m_currentNode || !m_currentNode->parent)
    return;
  beginResetModel();
  m_currentNode = m_currentNode->parent;
  endResetModel();
  emit currentPathChanged();
}

void PhResourceBrowserModel::navigateInto(int row) {
  if (!m_currentNode)
    return;
  if (row < 0 || row >= static_cast<int>(m_currentNode->children.size()))
    return;
  ResourceNode *child = m_currentNode->children[row].get();
  if (!child->isDirectory)
    return;
  beginResetModel();
  m_currentNode = child;
  endResetModel();
  emit currentPathChanged();
}

void PhResourceBrowserModel::refresh() {
  // Save current path BEFORE the old tree is destroyed — m_currentNode is a
  // raw pointer into m_rootNode's subtree and becomes dangling as soon as
  // m_rootNode is reset below.
  const QString savedPath =
      m_currentNode ? m_currentNode->absolutePath : QString{};

  QStringList loadedPaths;
  if (m_rs) {
    for (const auto &p : m_rs->getCreatedPaths())
      loadedPaths << QString::fromStdString(p);
  }

  beginResetModel();

  m_currentNode = nullptr; // prevent any access to the about-to-be-freed tree

  // Rebuild tree from root
  m_rootNode = std::make_unique<ResourceNode>();
  m_rootNode->name = QFileInfo(m_rootPath).fileName();
  m_rootNode->absolutePath = QDir(m_rootPath).absolutePath();
  m_rootNode->isDirectory = true;
  m_rootNode->type = "directory";
  buildTree(m_rootNode.get(), loadedPaths);

  // Restore position in the new tree, fall back to root if not found
  if (!savedPath.isEmpty())
    m_currentNode = findNode(savedPath);
  if (!m_currentNode)
    m_currentNode = m_rootNode.get();

  endResetModel();
  emit currentPathChanged();
}

// ── Tree building ─────────────────────────────────────────────────────────────

void PhResourceBrowserModel::buildTree(ResourceNode *node,
                                        const QStringList &loadedPaths) {
  QDir dir(node->absolutePath);
  if (!dir.exists())
    return;

  const auto entries = dir.entryInfoList(
      QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
      QDir::DirsFirst | QDir::Name);

  for (const QFileInfo &fi : entries) {
    auto child = std::make_unique<ResourceNode>();
    child->name = fi.fileName();
    child->absolutePath = fi.absoluteFilePath();
    child->isDirectory = fi.isDir();
    child->type = fi.isDir() ? "directory"
                              : resourceType(fi.suffix().toLower());
    child->isLoaded = !fi.isDir() &&
                      loadedPaths.contains(fi.absoluteFilePath());
    child->parent = node;

    if (fi.isDir())
      buildTree(child.get(), loadedPaths);

    node->children.push_back(std::move(child));
  }
}

PhResourceBrowserModel::ResourceNode *
PhResourceBrowserModel::findNode(const QString &absolutePath) const {
  if (!m_rootNode)
    return nullptr;

  std::function<ResourceNode *(ResourceNode *)> search =
      [&](ResourceNode *node) -> ResourceNode * {
    if (node->absolutePath == absolutePath)
      return node;
    for (auto &child : node->children) {
      if (auto *found = search(child.get()))
        return found;
    }
    return nullptr;
  };
  return search(m_rootNode.get());
}

// ── Import (D&D) ──────────────────────────────────────────────────────────────

bool PhResourceBrowserModel::importFile(const QString &sourceUrl) {
  qDebug() << "[ResourceBrowser] importFile:" << sourceUrl;

  if (!m_currentNode || m_currentNode->absolutePath.isEmpty()) {
    const QString msg = "No project is open. Open or create a project before importing files.";
    qWarning() << "[ResourceBrowser]" << msg;
    emit importFailed(msg);
    return false;
  }

  // Accept both file:// URLs and plain absolute paths
  const QString sourcePath = sourceUrl.startsWith("file://")
                                 ? QUrl(sourceUrl).toLocalFile()
                                 : sourceUrl;
  qDebug() << "[ResourceBrowser] resolved source:" << sourcePath;

  QFileInfo fi(sourcePath);
  if (!fi.exists() || fi.isDir()) {
    qWarning() << "[ResourceBrowser] source not found or is directory:" << sourcePath;
    emit importFailed(QString("File not found: %1").arg(sourcePath));
    return false;
  }

  const QString destPath =
      QDir(m_currentNode->absolutePath).filePath(fi.fileName());
  qDebug() << "[ResourceBrowser] destination:" << destPath;

  // Copy only if the file is not already inside the project tree
  if (fi.absoluteFilePath() != QFileInfo(destPath).absoluteFilePath()) {
    if (!QFile::exists(destPath)) {
      if (!QFile::copy(sourcePath, destPath)) {
        const QString msg = QString("Failed to copy file to: %1").arg(destPath);
        qWarning() << "[ResourceBrowser]" << msg;
        emit importFailed(msg);
        return false;
      }
      qDebug() << "[ResourceBrowser] copied to:" << destPath;
    } else {
      qDebug() << "[ResourceBrowser] already exists at destination, skipping copy";
    }
  }

  loadResourceFile(destPath);
  refresh();
  return true;
}

void PhResourceBrowserModel::loadResourceFile(const QString &absolutePath) {
  if (!m_rs) {
    qWarning() << "[ResourceBrowser] loadResourceFile: no resource server";
    return;
  }

  const QString type = resourceType(QFileInfo(absolutePath).suffix().toLower());
  const std::string path = absolutePath.toStdString();
  qDebug() << "[ResourceBrowser] loading" << absolutePath << "as" << type;

  if (type == "model") {
    auto model = m_rs->create<PhModel3d>(path);
    if (model && !model->isLoaded()) {
      const bool ok = model->loadFromFile(path);
      qDebug() << "[ResourceBrowser] loadFromFile result:" << ok;
    }
  } else if (type == "texture") {
    auto tex = m_rs->create<PhTexture>(path);
    (void)tex;
  }
}

// ── Reflection-based resource creation ───────────────────────────────────────

QStringList PhResourceBrowserModel::availableResourceTypes() const {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
  if (!base)
    return {};
  QStringList result;
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      result << QString::fromStdString(ti->getName());
  }
  result.sort();
  return result;
}

bool PhResourceBrowserModel::createResource(const QString &typeName,
                                            const QString &fileName) {
  if (!m_currentNode || m_currentNode->absolutePath.isEmpty() || !m_rs) {
    emit importFailed("No project open.");
    return false;
  }

  PhTypeInfo *typeInfo = PhTypeRegistry::getTypeByName(typeName.toStdString());
  PhTypeInfo *baseInfo = PhTypeRegistry::getTypeByName("PhResource");
  if (!typeInfo || !baseInfo ||
      !PhTypeRegistry::isDerivedFrom(typeInfo, baseInfo)) {
    emit importFailed("Unknown resource type: " + typeName);
    return false;
  }

  const QString filePath =
      QDir(m_currentNode->absolutePath).filePath(fileName);

  auto resource = m_rs->createInternal(
      filePath.toStdString(),
      [typeInfo, baseInfo]() -> std::shared_ptr<PhResource> {
        PhVariant v = typeInfo->create();
        if (!v.isObjectRef())
          return nullptr;
        auto sharedVoid = v.getObjectRef();
        void *resPtr = typeInfo->castTo(sharedVoid.get(), baseInfo);
        if (!resPtr)
          return nullptr;
        return std::shared_ptr<PhResource>(sharedVoid,
                                           static_cast<PhResource *>(resPtr));
      });

  if (!resource) {
    emit importFailed("Failed to instantiate: " + typeName);
    return false;
  }

  QFile file(filePath);
  if (file.open(QIODevice::WriteOnly | QIODevice::Text))
    file.write(
        QString("[resource]\ntype = \"%1\"\n").arg(typeName).toUtf8());

  refresh();
  return true;
}

// ── Helpers ───────────────────────────────────────────────────────────────────

QString PhResourceBrowserModel::resourceType(const QString &ext) {
  if (ext == "glb" || ext == "gltf" || ext == "fbx" || ext == "obj")
    return "model";
  if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" ||
      ext == "tga")
    return "texture";
  if (ext == "wav" || ext == "mp3" || ext == "ogg")
    return "audio";
  if (ext == "json" || ext == "scene")
    return "scene";
  if (ext == "spv")
    return "shader";
  return "file";
}

static void registerQmlTypes_PhResourceBrowserModel() {
  qmlRegisterUncreatableType<PhResourceBrowserModel>(
      "Phantom", 1, 0, "PhResourceBrowserModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhResourceBrowserModel)
