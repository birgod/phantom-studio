#pragma once

#include <QMainWindow>
#include <QWidget>

class QQuickWidget;
class PhScene3d;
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
  ~MainWindow() = default;

  void setScene(PhScene3d *scene);

protected:
  void showEvent(QShowEvent *event) override;

private:
  ads::CDockWidget *createPanelDock(const QString &title, const QString &qmlFile,
                                    const QList<QPair<QString, QObject *>> &props);

private:
  ads::CDockManager *m_DockManager = nullptr;
  QQuickWidget *m_viewportWidget = nullptr;
  PhScene3d *m_pendingScene = nullptr;

  PhSceneHierarchyModel *m_hierarchyModel = nullptr;
  PhPropertyModel *m_propertyModel = nullptr;
  PhResourceBrowserModel *m_resourceModel = nullptr;
};
