#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

class PhEditorState;
class QStackedWidget;

// One task's own screen: Home, the generic workbench of docked panels, or one
// made for a single job. They share the project, the selection, undo and the
// document worked in; only what is on screen changes.
struct PhWorkbench {
  QString id;
  QString title;
  QString icon; // an editor icon name (PhIconProvider)
  // Without a project it cannot be chosen, and is left when the project goes.
  bool needsProject = true;
  QWidget *content = nullptr; // owned by the stack once added
};

// The window's centre: the bar down the left that switches workbenches, and
// the one in front. The bar is QML and reads the list and the current one
// from `editorState`, so it asks through that too (workbenchRequested).
class PhWorkbenchStack : public QWidget {
  Q_OBJECT

public:
  PhWorkbenchStack(PhEditorState *state, QWidget *bar,
                   QWidget *parent = nullptr);

  // Below those added before it. False, and nothing added, when one of that
  // id is there already.
  bool add(const PhWorkbench &workbench);
  // Its content is destroyed with it. The one in front is left for the nearest
  // above it in the bar that can be chosen.
  void remove(const QString &id);
  // False when there is no such workbench, or it needs a project and none is
  // open; the one in front stays.
  bool setCurrent(const QString &id);
  QString current() const;
  // Without a project, a workbench that needs one is left for the first that
  // does not.
  void setProjectOpen(bool open);
  // The room between the workbench and the window's edges. The bar is the
  // room on the left.
  void setContentMargin(int margin);

signals:
  void currentChanged(const QString &id);

private:
  const PhWorkbench *find(const QString &id) const;
  void publish();

  PhEditorState *_state;
  QWidget *_area;
  QStackedWidget *_stack;
  QVector<PhWorkbench> _workbenches;
  QString _current;
  bool _projectOpen = false;
};
