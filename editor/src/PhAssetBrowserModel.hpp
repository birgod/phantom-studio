#pragma once

#include <QAbstractListModel>
#include <QString>
#include <memory>
#include <vector>

class PhResourceServer;

class PhAssetBrowserModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
  Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,  // original_name (or dir name)
    PathRole,                      // absolute path to .asset file
    IsDirectoryRole,
    IsLoadedRole,
    AssetTypeRole,                 // "model", "texture", "scene", etc.
  };

  struct AssetNode {
    QString name;          // display name (original_name for assets, dir name for dirs)
    QString absolutePath;  // path to .asset file or directory
    bool isDirectory = false;
    QString assetType;
    bool isLoaded = false;
    AssetNode *parent = nullptr;
    std::vector<std::unique_ptr<AssetNode>> children;
  };

  explicit PhAssetBrowserModel(QObject *parent = nullptr);

  void setResourceServer(PhResourceServer *rs);
  void setDataPath(const QString &path);

  QString rootPath() const;
  void setRootPath(const QString &path);
  QString currentPath() const;

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void navigateUp();
  Q_INVOKABLE void navigateInto(int row);
  Q_INVOKABLE void refresh();

  // Import as reference — .asset file created in current dir, source = original path.
  Q_INVOKABLE bool importAsReference(const QString &sourceUrl);

  // Import as copy — file copied to data/{uuid}.{ext}, .asset created in current dir.
  Q_INVOKABLE bool importAsCopy(const QString &sourceUrl);

  // Load the asset at the given .asset path into ResourceServer.
  Q_INVOKABLE bool openAsset(const QString &assetPath);

  // List instantiable PhResource-derived types via reflection.
  Q_INVOKABLE QStringList availableAssetTypes() const;

  // Create a blank .asset file of the given type in the current directory.
  Q_INVOKABLE bool createAsset(const QString &typeName, const QString &fileName);

signals:
  void rootPathChanged();
  void currentPathChanged();
  void importFailed(const QString &message);

private:
  static QString assetTypeForExtension(const QString &ext);

  bool createAssetFile(const QString &assetPath, const QString &typeName,
                       const QString &mode, const QString &source,
                       const QString &originalName);

  void buildTree(AssetNode *node, const QStringList &loadedPaths);
  AssetNode *findNode(const QString &absolutePath) const;

  PhResourceServer *m_rs = nullptr;
  QString m_rootPath;
  QString m_dataPath;
  std::unique_ptr<AssetNode> m_rootNode;
  AssetNode *m_currentNode = nullptr;
};
