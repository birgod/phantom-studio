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
class PhResourceBrowserModel;
namespace ads {
class CDockManager;
class CDockWidget;
} // namespace ads

class MainWindow : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow();

  void setScene(PhScene3d *scene);

  bool loadEditorConfig(const QString &path);
  bool saveEditorConfig(const QString &path) const;

  const PhEditorConfig &editorConfig() const { return m_editorConfig; }

  // Current phantom.toml path (empty if no project is open)
  QString phantomTomlPath() const { return m_phantomTomlPath; }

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

  ads::CDockWidget *createPanelDock(const QString &title, const QString &qmlFile,
                                    const QList<QPair<QString, QObject *>> &props);

private:
  ads::CDockManager *m_DockManager = nullptr;
  QQuickWidget *m_viewportWidget = nullptr;
  PhScene3d *m_pendingScene = nullptr;

  PhSceneHierarchyModel *m_hierarchyModel = nullptr;
  PhPropertyModel *m_propertyModel = nullptr;
  PhResourceBrowserModel *m_resourceModel = nullptr;

  PhEditorConfig m_editorConfig;
  QString m_phantomTomlPath;

  // Scene owned by the editor (default empty scene, or loaded from project)
  std::unique_ptr<PhScene3d> m_scene;
  PhCamera3d *m_editorCamera = nullptr;
};
