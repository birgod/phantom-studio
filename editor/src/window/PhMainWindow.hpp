#pragma once

#include "PhEditor.hpp"
#include "PhEditorConfig.hpp"
#include <QList>
#include <QMainWindow>
#include <QString>
#include <QWidget>
#include <map>
#include <memory>

class QMenu;
class PhScene;
class PhSceneView;
class PhOutlinerModel;
class PhPropertyModel;
class PhAssetBrowserModel;
class PhLogPanelModel;
class PhCommandHistoryModel;
class PhEditorState;
namespace ads {
class CDockManager;
class CDockWidget;
class CDockAreaWidget;
} // namespace ads

class PhMainWindow : public QMainWindow, public PhEditorHost {
  Q_OBJECT

public:
  explicit PhMainWindow(QWidget *parent = nullptr);
  ~PhMainWindow();

  bool loadEditorConfig(const QString &path);
  bool saveEditorConfig(const QString &path) const;

  const PhEditorConfig &editorConfig() const { return _editorConfig; }
  QString phantomTomlPath() const { return _phantomTomlPath; }

  // PhEditorHost: lets PhEditor realize plugin-contributed views.
  QWidget *hostWindow() override { return this; }
  void realizePanel(const PhPanelDescriptor &desc) override;

protected:
  void showEvent(QShowEvent *event) override;

private slots:
  void newProject();
  void openProject();
  void saveProject();
  void saveProjectAs();
  void openSceneAsset(const QString &assetPath);
  void onAssetRenamed(const QString &oldPath, const QString &newPath);
  void onSceneDockClosed(const QString &assetPath);
  void onViewportAreaCurrentChanged(int index);

private:
  void setupMenuBar();
  void setupWindowMenu();
  // Raise the viewport dock of the scene owning an outliner selection (which
  // also makes it the active scene via onViewportAreaCurrentChanged).
  void activateSceneFor(PhScene *scene);
  void rebuildWindowMenu();
  void loadProject(const QString &phantomTomlPath);
  void applyProjectToUi();
  void applyInitialPanelSizes();
  void clearAllScenes();

  // Session restore: open scenes are persisted to editor.toml as they are
  // opened/closed (independent of Save Project) and reopened on project load.
  void persistOpenScenes();
  void restoreOpenScenes();

  void saveLastProjectPath(const QString &tomlPath);
  void pushRecentProject(const QString &tomlPath);
  void refreshEditorState();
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

  QMenu *_windowMenu = nullptr;
  QList<ads::CDockWidget *> _panelDocks; // fixed side panels, toggled by menu

  PhOutlinerModel *_outlinerModel = nullptr;
  PhPropertyModel *_propertyModel = nullptr;
  PhAssetBrowserModel *_assetModel = nullptr;
  PhLogPanelModel *_logModel = nullptr;
  PhCommandHistoryModel *_historyModel = nullptr;
  PhEditorState *_editorState = nullptr;

  PhEditorConfig _editorConfig;
  QString _phantomTomlPath;
  bool _suspendScenePersist = false;

  PhSceneView *_activeView = nullptr;

  struct SceneEntry {
    std::shared_ptr<PhScene> scene;
    ads::CDockWidget *dock = nullptr;
    PhSceneView *view = nullptr;
  };
  std::map<QString, SceneEntry> _sceneEntries;
};
