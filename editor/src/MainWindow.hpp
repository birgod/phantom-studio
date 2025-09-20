#ifndef MAINWINDOW_HPP
#define MAINWINDOW_HPP

#include <QMainWindow>
#include <QWidget>

// Forward declarations
class QVBoxLayout;
class QQuickWidget;
class QTimer;
namespace ads {
class CDockManager;
class CDockWidget;
} // namespace ads

class MainWindow : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow() = default;

private:
  ads::CDockWidget *createQmlDockWidget();

private:
  ads::CDockManager *m_DockManager;
};

#endif // MAINWINDOW_HPP
