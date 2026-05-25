#pragma once

#include "PhEditorConfig.hpp"
#include <QMainWindow>
#include <QString>
#include <QWidget>
#include <map>
#include <memory>

class PhScene3d;
class PhScene3dView;
class PhScene2d;
class PhScene2dView;
class PhSceneHierarchyModel;
class PhPropertyModel;
class PhAssetBrowserModel;
class PhAssetPropertyModel;
class PhLogPanelModel;
class PhCommandHistoryModel;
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
  void openSceneAsset(const QString &assetPath);
  void onSceneDockClosed(const QString &assetPath);
  void onViewportAreaCurrentChanged(int index);

private:
  void setupMenuBar();
  void loadProject(const QString &phantomTomlPath);
  void applyProjectToUi();
  void applyInitialPanelSizes();
  void clearAllScenes();

  void saveLastProjectPath(const QString &tomlPath);
  QString lastBrowseDir() const;

  ads::CDockWidget *
  createPanelDock(const QString &title, const QString &qmlFile,
                  const QList<QPair<QString, QObject *>> &props);

private:
  ads::CDockManager *_dockManager = nullptr;
  ads::CDockAreaWidget *_hierarchyArea = nullptr;
  ads::CDockAreaWidget *_assetsArea = nullptr;
  ads::CDockAreaWidget *_viewportArea =
      nullptr; // center area holding scene docks
  ads::CDockWidget *_placeholderDock = nullptr;

  PhSceneHierarchyModel *_hierarchyModel = nullptr;
  PhPropertyModel *_propertyModel = nullptr;
  PhAssetBrowserModel *_assetModel = nullptr;
  PhAssetPropertyModel *_assetPropertyModel = nullptr;
  PhLogPanelModel *_logModel = nullptr;
  PhCommandHistoryModel *_historyModel = nullptr;

  PhEditorConfig _editorConfig;
  QString _phantomTomlPath;

  PhScene3dView *_activeSceneView = nullptr;

  struct SceneEntry {
    std::unique_ptr<PhScene3d> scene;
    ads::CDockWidget *dock = nullptr;
    PhScene3dView *view = nullptr;
  };
  std::map<QString, SceneEntry> _sceneEntries;

  struct SceneEntry2d {
    std::unique_ptr<PhScene2d> scene;
    ads::CDockWidget *dock = nullptr;
    PhScene2dView *view = nullptr;
  };
  std::map<QString, SceneEntry2d> _sceneEntries2d;
};
