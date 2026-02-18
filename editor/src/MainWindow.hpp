#ifndef MAINWINDOW_HPP
#define MAINWINDOW_HPP

#include <QMainWindow>
#include <QWidget>

// Forward declarations
class QVBoxLayout;
class QQuickWidget;
class QTimer;
class PhScene3d;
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

private:
  ads::CDockWidget *createQmlDockWidget();

private:
  ads::CDockManager *m_DockManager;
  QQuickWidget *m_quickWidget = nullptr;
};

#endif // MAINWINDOW_HPP
