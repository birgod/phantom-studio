#pragma once

#include "common/PhEditorSession.hpp"
#include "settings/PhEditorUiState.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <string>
#include <vector>

class PhWorkbenchStack;
namespace QFlexDock {
class DockManager;
class DockWorkspace;
} // namespace QFlexDock

inline const QString kEditWorkbench = QStringLiteral("edit");

// The workbenches of docked panels: Edit, and those someone made. They show
// the same panels in the same workspace, each arranged its own way, so
// choosing another rearranges what is there.
//
// Each has two arrangements. The one it is in is kept as it changes, for the
// project (PhLayoutConfig): left and come back to, it is as it was. The one it
// starts from is this person's, in every project (PhDockWorkbenchConfig), so
// it names no document; a reset returns to it.
class PhDockWorkbenches : public QObject {
  Q_OBJECT

public:
  // What the window knows of the panels.
  struct Panels {
    // Those there whatever is open.
    std::function<QStringList()> tools;
    // The open documents, and the one worked in.
    std::function<QStringList()> documents;
    std::function<QString()> currentDocument;
  };

  // Adds Edit to `stack`. `session` outlives this and is written to as the
  // arrangements change; when to save it is the window's to say.
  PhDockWorkbenches(QFlexDock::DockManager *manager,
                    QFlexDock::DockWorkspace *workspace,
                    PhWorkbenchStack *stack, PhLayoutConfig *session,
                    Panels panels, QObject *parent = nullptr);

  // Those someone made, and where Edit starts if they chose. Once, at start.
  void load(const std::vector<PhDockWorkbenchConfig> &workbenches);
  const std::vector<PhDockWorkbenchConfig> &saved() const { return _saved; }

  // The panels as they are now are the default: what a workbench that says
  // nothing else starts from.
  void setDefaultArrangement();
  void showDefaultArrangement();
  // The session was read, and its documents are open: the workspace becomes
  // `preferred`, or else the one last worked in. The layouts an older session
  // saved by name become workbenches.
  void openSession(const QString &preferred);
  // The workspace into the session, once the window has been on screen.
  void keep();

  // The one whose arrangement the workspace has: in front, or the last that
  // was, under Home or a plugin's.
  QString current() const { return _current; }
  bool contains(const QString &id) const;
  // Made by someone, who may rename and remove it.
  bool isOwn(const QString &id) const;
  QString title(const QString &id) const;
  // `title`, or with a number behind it when there is one of that name.
  QString freeTitle(const QString &title) const;

  // A new one, arranged as the workspace is; its id. Not brought in front.
  QString create(const QString &title);
  // A new one like `id`; its id.
  QString duplicate(const QString &id, const QString &title);
  void rename(const QString &id, const QString &title);
  void remove(const QString &id);
  // It starts from how it is arranged now.
  void keepAsStart(const QString &id);
  // Back to where it starts, or to the default whatever that is.
  void reset(const QString &id);
  void resetToDefault(const QString &id);

signals:
  // saved() is to be written.
  void savedChanged();

private:
  void workbenchShown(const QString &id);
  // The workspace arranged as `id` was left, or as it starts.
  void arrange(const QString &id);
  bool apply(const QByteArray &arrangement);
  QByteArray workspaceArrangement() const;
  // Empty: it has not been in front in this project.
  QByteArray sessionArrangement(const QString &id) const;
  void setSessionArrangement(const QString &id, const QByteArray &arrangement);
  void forgetSessionArrangement(const QString &id);
  const PhDockWorkbenchConfig *find(const QString &id) const;
  PhDockWorkbenchConfig *find(const QString &id);
  QString add(const QString &title, const QByteArray &start,
              const QByteArray &arrangement);
  void show(const PhDockWorkbenchConfig &workbench);

  QFlexDock::DockManager *_manager;
  QFlexDock::DockWorkspace *_workspace;
  PhWorkbenchStack *_stack;
  PhLayoutConfig *_session;
  Panels _panels;
  std::vector<PhDockWorkbenchConfig> _saved;
  QByteArray _default;
  QString _current = kEditWorkbench;
};
