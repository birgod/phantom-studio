#pragma once

#include <QObject>

class QWindow;

// The editor worked on top of the outputs: every editor window kept above
// them, whichever window has focus.
//
// For a machine with no screen of its own for the editor, every one of them
// showing an output fullscreen. Outputs normally stay above everything, the
// editor included (PhCompositeWindow); here they give way. The editor's
// windows are made to stay on top, and the outputs become ordinary windows
// below them. Not both on top: then whichever was raised last wins, and an
// output clicked or reopened covers the editor with no screen left to reach
// it from. The pointer shows over the outputs too, or it would vanish on its
// way between the editor's windows.
//
// While the editor is hidden to the tray the outputs keep above everything as
// usual: there is nothing of the editor to give way to.
class PhEditorOnTop : public QObject {
  Q_OBJECT

public:
  explicit PhEditorOnTop(QObject *parent = nullptr);

  bool isEnabled() const { return _enabled; }
  void setEnabled(bool enabled);

  // Whether the editor is on screen at all, as opposed to hidden to the tray.
  void setEditorShown(bool shown);

signals:
  void enabledChanged(bool enabled);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void apply();
  // Every editor window there is, shown or not: a window hidden now keeps how
  // it was left when it is shown again.
  void applyToWindows();
  void applyTo(QWindow *window) const;

  bool _enabled = false;
  bool _editorShown = true;
};
