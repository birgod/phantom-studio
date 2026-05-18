#pragma once

#include "PhEditorConfig.hpp"
#include <QMainWindow>
#include <QString>
#include <QWidget>
#include <memory>

class QQuickWidget;
class PhScene3d;
class PhCamera3d;
class PhSceneHierarchyModel;
class PhPropertyModel;
class PhAssetBrowserModel;
class PhAssetPropertyModel;
namespace ads {
class CDockManager;
class CDockWidget;
class CDockAreaWidget;
} // namespace ads

class PhMainWindow : public QMainWindow {
  Q_OBJECT

public:
  explicit PhMainWindow(QWidget *parent = nullptr);
  ~PhMainWindow();

  void setScene(PhScene3d *scene);

  bool loadEditorConfig(const QString &path);
  bool saveEditorConfig(const QString &path) const;

  const PhEditorConfig &editorConfig() const { return _editorConfig; }
  QString phantomTomlPath() const { return _phantomTomlPath; }

protected:
  void showEvent(QShowEvent *event) override;

private slots:
  void newProject();
  void openProject();
  void saveProject();
  void saveProjectAs();

private:
  void setupMenuBar();
  void createDefaultScene();
  void loadProject(const QString &phantomTomlPath);
  void applyProjectToUi();
  void applyInitialPanelSizes();

  void saveLastProjectPath(const QString &tomlPath);
  QString lastBrowseDir() const;

  ads::CDockWidget *createPanelDock(const QString &title, const QString &qmlFile,
                                    const QList<QPair<QString, QObject *>> &props);

private:
  ads::CDockManager *_dockManager = nullptr;
  ads::CDockAreaWidget *_hierarchyArea = nullptr;
  ads::CDockAreaWidget *_assetsArea = nullptr;
  QQuickWidget *_viewportWidget = nullptr;
  PhScene3d *_pendingScene = nullptr;

  PhSceneHierarchyModel *_hierarchyModel = nullptr;
  PhPropertyModel *_propertyModel = nullptr;
  PhAssetBrowserModel *_assetModel = nullptr;
  PhAssetPropertyModel *_assetPropertyModel = nullptr;

  PhEditorConfig _editorConfig;
  QString _phantomTomlPath;

  std::unique_ptr<PhScene3d> _scene;
  PhCamera3d *_editorCamera = nullptr;
};
