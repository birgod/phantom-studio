#pragma once

#include <QAbstractListModel>
#include <QString>
#include <memory>
#include <vector>

class PhResourceServer;
class PhAssetServer;
class PhAsset;

class PhAssetBrowserModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(
      QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
  Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)
  Q_PROPERTY(int selectedRow READ selectedRow NOTIFY selectedRowChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    PathRole,
    IsDirectoryRole,
    IsLoadedRole,
    AssetTypeRole,
    TypeNameRole,
    ThumbnailUrlRole,
  };

  struct AssetNode {
    QString name;
    QString absolutePath;
    bool isDirectory = false;
    bool isVirtual = false;
    QString assetType;
    QString typeName; // raw reflected type name (empty for non-assets)
    QString thumbnailUrl;
    bool isLoaded = false;
    AssetNode *parent = nullptr;
    std::vector<std::unique_ptr<AssetNode>> children;
  };

  explicit PhAssetBrowserModel(QObject *parent = nullptr);

  void setResourceServer(PhResourceServer *rs);
  void setAssetServer(PhAssetServer *as);

  QString rootPath() const;
  void setRootPath(const QString &path);
  QString currentPath() const;
  int selectedRow() const { return _selectedRow; }

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void navigateUp();
  Q_INVOKABLE void navigateInto(int row);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void selectAsset(int row);

  Q_INVOKABLE bool importAsReference(const QString &sourceUrl);
  Q_INVOKABLE bool importAsCopy(const QString &sourceUrl);
  Q_INVOKABLE void importWithDialog(const QStringList &sourceUrls);

  // System (OS-installed) fonts: list families/styles and import the resolved
  // font file as a project asset (copy or reference).
  Q_INVOKABLE QStringList systemFontFamilies() const;
  Q_INVOKABLE QStringList systemFontStyles(const QString &family) const;
  Q_INVOKABLE bool importSystemFont(const QString &family, const QString &style,
                                    bool asCopy);
  Q_INVOKABLE bool openAsset(const QString &assetPath);
  Q_INVOKABLE void activateScene(int row);
  Q_INVOKABLE bool isSceneType(const QString &typeName) const;
  // Coarse scene kind for browser icons: "3D" | "2D" | "Graph" | "".
  Q_INVOKABLE QString sceneKind(const QString &typeName) const;
  Q_INVOKABLE bool isTextureType(const QString &typeName) const;
  Q_INVOKABLE bool isSceneContainerType(const QString &typeName) const;
  QString displayCategory(const QString &typeName) const;

  Q_INVOKABLE QStringList availableAssetTypes() const;
  Q_INVOKABLE bool createAsset(const QString &typeName,
                               const QString &fileName);
  Q_INVOKABLE bool createFolder(const QString &folderName);
  Q_INVOKABLE bool deleteItem(int row);
  Q_INVOKABLE bool renameItem(int row, const QString &newName);

  // Interactive variants: prompt with a native dialog centered on the main
  // window, then perform the action. Used by the asset browser context menu.
  Q_INVOKABLE void createAssetInteractive(const QString &typeName);
  Q_INVOKABLE void createFolderInteractive();
  Q_INVOKABLE void deleteItemInteractive(int row);
  Q_INVOKABLE void importSystemFontInteractive();
  Q_INVOKABLE void importFileInteractive();

  // Native context menus, shown at the global cursor position so they are not
  // clipped by the QQuickWidget panel. `row` is -1 for the empty area.
  Q_INVOKABLE void showContextMenu(int row);
  Q_INVOKABLE void showCreateAssetMenu();

signals:
  void rootPathChanged();
  void currentPathChanged();
  void selectedRowChanged();
  void assetSelected(const QString &path);
  void importFailed(const QString &message);
  void sceneAssetActivated(const QString &assetPath);
  void renameRequested(int row);
  void assetRenamed(const QString &oldPath, const QString &newPath);

private:
  int parentOffset() const;
  void buildTree(AssetNode *node);
  void buildSceneContainerChildren(AssetNode *assetNode,
                                   const std::string &assetId);
  QString ensureThumbnail(const PhAsset &asset) const;
  AssetNode *findNode(const QString &absolutePath) const;

  PhResourceServer *_rs = nullptr;
  PhAssetServer *_as = nullptr;
  QString _rootPath;
  std::unique_ptr<AssetNode> _rootNode;
  AssetNode *_currentNode = nullptr;
  int _selectedRow = -1;
};
