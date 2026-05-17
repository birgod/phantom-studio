#include "PhResourceBrowserModel.hpp"
#include <PhResourceServer.hpp>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QQmlEngine>

PhResourceBrowserModel::PhResourceBrowserModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhResourceBrowserModel::setResourceServer(PhResourceServer *rs) {
  m_rs = rs;
}

QString PhResourceBrowserModel::rootPath() const { return m_rootPath; }

void PhResourceBrowserModel::setRootPath(const QString &path) {
  if (m_rootPath == path)
    return;
  m_rootPath = path;
  m_currentPath = path;
  emit rootPathChanged();
  emit currentPathChanged();
  rebuildEntries();
}

QString PhResourceBrowserModel::currentPath() const { return m_currentPath; }

void PhResourceBrowserModel::setCurrentPath(const QString &path) {
  if (m_currentPath == path)
    return;
  m_currentPath = path;
  emit currentPathChanged();
  rebuildEntries();
}

int PhResourceBrowserModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid())
    return 0;
  return m_entries.size();
}

QVariant PhResourceBrowserModel::data(const QModelIndex &index,
                                      int role) const {
  if (!index.isValid() || index.row() >= m_entries.size())
    return {};
  const auto &e = m_entries[index.row()];
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:
    return e.name;
  case PathRole:
    return e.path;
  case IsDirectoryRole:
    return e.isDirectory;
  case IsLoadedRole:
    return e.isLoaded;
  case TypeRole:
    return e.type;
  default:
    return {};
  }
}

QHash<int, QByteArray> PhResourceBrowserModel::roleNames() const {
  return {
      {NameRole, "fileName"},
      {PathRole, "filePath"},
      {IsDirectoryRole, "isDirectory"},
      {IsLoadedRole, "isLoaded"},
      {TypeRole, "fileType"},
  };
}

void PhResourceBrowserModel::navigateUp() {
  QDir dir(m_currentPath);
  if (dir == QDir(m_rootPath))
    return;
  dir.cdUp();
  setCurrentPath(dir.absolutePath());
}

void PhResourceBrowserModel::navigateInto(int row) {
  if (row < 0 || row >= m_entries.size())
    return;
  if (!m_entries[row].isDirectory)
    return;
  setCurrentPath(m_entries[row].path);
}

void PhResourceBrowserModel::refresh() { rebuildEntries(); }

void PhResourceBrowserModel::rebuildEntries() {
  beginResetModel();
  m_entries.clear();

  QDir dir(m_currentPath);
  if (!dir.exists()) {
    endResetModel();
    return;
  }

  QStringList loadedPaths;
  if (m_rs) {
    for (const auto &p : m_rs->getCreatedPaths())
      loadedPaths << QString::fromStdString(p);
  }

  for (const QFileInfo &fi :
       dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                         QDir::DirsFirst | QDir::Name)) {
    Entry e;
    e.name = fi.fileName();
    e.path = fi.absoluteFilePath();
    e.isDirectory = fi.isDir();
    e.type = fi.isDir() ? "directory" : resourceType(fi.suffix().toLower());
    e.isLoaded = !fi.isDir() && loadedPaths.contains(fi.absoluteFilePath());
    m_entries.append(e);
  }

  endResetModel();
}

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
