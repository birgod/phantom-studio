#pragma once

#include <QAbstractListModel>
#include <QString>
#include <memory>
#include <vector>

class PhResourceServer;

class PhResourceBrowserModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
  Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    PathRole,
    IsDirectoryRole,
    IsLoadedRole,
    TypeRole,
  };

  // Internal node tree — one node per filesystem entry under rootPath
  struct ResourceNode {
    QString name;
    QString absolutePath;
    bool isDirectory = false;
    QString type;
    bool isLoaded = false;
    ResourceNode *parent = nullptr;
    std::vector<std::unique_ptr<ResourceNode>> children;
  };

  explicit PhResourceBrowserModel(QObject *parent = nullptr);

  void setResourceServer(PhResourceServer *rs);

  QString rootPath() const;
  void setRootPath(const QString &path);

  QString currentPath() const;

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void navigateUp();
  Q_INVOKABLE void navigateInto(int row);
  Q_INVOKABLE void refresh();

  // Import a file (file:// URL or absolute path) into the current directory.
  // Copies the file to the project resource folder, then loads it.
  Q_INVOKABLE bool importFile(const QString &sourceUrl);

  // Returns names of all non-abstract PhResource-derived types in the registry.
  Q_INVOKABLE QStringList availableResourceTypes() const;

  // Instantiate a registered resource type and write a placeholder file.
  Q_INVOKABLE bool createResource(const QString &typeName, const QString &fileName);

signals:
  void rootPathChanged();
  void currentPathChanged();
  // Emitted when an import operation fails — message is human-readable
  void importFailed(const QString &message);

private:
  void buildTree(ResourceNode *node, const QStringList &loadedPaths);
  ResourceNode *findNode(const QString &absolutePath) const;
  void updateLoadedState(ResourceNode *node, const QStringList &loadedPaths);
  void loadResourceFile(const QString &absolutePath);

  static QString resourceType(const QString &ext);

  PhResourceServer *m_rs = nullptr;
  QString m_rootPath;

  // Owned tree rooted at m_rootPath
  std::unique_ptr<ResourceNode> m_rootNode;
  // Pointer into the tree — never null once root is built
  ResourceNode *m_currentNode = nullptr;
};
