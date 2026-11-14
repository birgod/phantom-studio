#pragma once

#include <QObject>
#include <QVariant>
#include <atomic>
#include <memory>

class PhToolCatalog;

// The engine as QML sees it: `editor.engine`.
//
// The same surface an agent drives over MCP -- the reflection and command tools
// of PhToolCatalog -- so a plugin's panel, an agent and a script read and write
// the engine one way, and one document describes it. A target is an object id,
// or { object: <id> }, { subsystem: <name> } or { settings: <section> }.
// Writes to scene objects are undoable edits; Internal methods cannot be
// called, and secrets read as <set> / <unset>.
//
// Every call runs on the GUI thread and waits for the owning scene's thread,
// as the MCP dispatcher does. A failure returns undefined (false for a write)
// and says why in `error`.
class PhEngineBridge : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString error READ error NOTIFY errorChanged)
  // Moves whenever the project changes: an edit or its undo, a scene opened
  // or started, an asset added, removed or moved. Read it in a binding to read
  // again then ({ editor.engine.revision; return editor.engine.call(...) }).
  // Values a running scene changes without an edit need a Timer.
  Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
  explicit PhEngineBridge(QObject *parent = nullptr);
  ~PhEngineBridge() override;

  QString error() const { return _error; }
  int revision() const { return _revision; }

  Q_INVOKABLE QVariant get(const QVariant &target, const QString &property);
  // Every reflected property when `properties` is empty.
  Q_INVOKABLE QVariantMap getMany(const QVariant &target,
                                  const QStringList &properties = {});
  Q_INVOKABLE bool set(const QVariant &target, const QString &property,
                       const QVariant &value);
  // One undo step for a scene object.
  Q_INVOKABLE bool setMany(const QVariant &target, const QVariantMap &values);
  // An image in the result reads as { $image: { url, width, height } }, the
  // url a data: URL an Image can show.
  Q_INVOKABLE QVariant call(const QVariant &target, const QString &method,
                            const QVariantList &args = {},
                            const QVariantMap &kwargs = {});
  Q_INVOKABLE QVariantMap describe(const QVariant &target);
  // An editing command by its reflected name (engine_list_types { base:
  // "Command" }), undoable like any other edit.
  Q_INVOKABLE bool execute(const QString &command,
                           const QVariantMap &kwargs = {});

signals:
  void errorChanged();
  void revisionChanged();

private:
  QVariant run(const char *tool, QVariantMap args);
  void setError(const QString &error);
  // From whichever thread changed something; one bump per GUI turn.
  void noteChange();

  std::unique_ptr<PhToolCatalog> _catalog;
  QString _error;
  int _revision = 0;
  std::atomic<bool> _bumpQueued = false;
  struct Listening;
  std::unique_ptr<Listening> _listening;
};
