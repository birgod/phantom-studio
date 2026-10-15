#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <functional>

class PhOutputBindingModel;
class QAction;
class QMenu;
class QSystemTrayIcon;
class QWidget;

// The editor out of the way while a show runs: every editor window hidden, the
// engine and its outputs going on as before, one icon in the system tray to
// bring the editor back.
//
// ⚠️ Hidden, not minimised, and that is the point of it. A view the editor
// does not draw stops asking its scene for pictures (PhSceneView pauses a view
// Qt has not drawn for a quarter second), so the previews' renders and
// read-backs -- the GPU time the projectors were losing frames to -- stop with
// the windows. Measured: frames shown twice by the display, a few every ten
// seconds with the editor up, none with it away.
//
// The same process as the editor, so everything it holds stays open: the
// project, the scenes, the MCP server. An engine with no editor at all is a
// separate thing; this is the part of it a show needs today.
class PhTrayMode : public QObject {
  Q_OBJECT

public:
  // `mainWindow` is the editor's main window; the other windows hidden with it
  // are whatever top-level editor windows are showing at the time.
  // `showMainWindow` brings it back -- its own way, since one that started in
  // the tray has never been shown and comes up as the editor first does.
  PhTrayMode(QWidget *mainWindow, std::function<void()> showMainWindow);
  ~PhTrayMode() override;

  // False where the desktop has no tray to put the icon in: then the editor is
  // never hidden, since nothing would bring it back.
  bool isAvailable() const;
  bool isActive() const { return _active; }

  // Hide every editor window, remembering which, and say so from the tray --
  // unless not `announce`: a show machine starting straight into the tray has
  // nobody at the desk wondering where the editor went.
  void enter(bool announce = true);
  // Show them again, the main window in front.
  void leave();
  // Close the main window as it stands, hidden or showing: quitting as the
  // File menu does, without bringing the editor back to do it.
  void quit();

signals:
  // The windows are about to be hidden and are still as the person left them:
  // the last chance to save what can only be read off a window on screen.
  void aboutToEnter();
  void activeChanged(bool active);

private:
  void updateMenu();

  QWidget *_mainWindow = nullptr;
  std::function<void()> _showMainWindow;
  QSystemTrayIcon *_icon = nullptr;
  QMenu *_menu = nullptr;
  QAction *_toggle = nullptr;
  QAction *_outputs = nullptr;
  PhOutputBindingModel *_outputSwitch = nullptr;
  QList<QPointer<QWidget>> _hidden;
  bool _active = false;
  // The tray says what happened the first time only: after that the person
  // knows where the editor went.
  bool _toldOnce = false;
};
