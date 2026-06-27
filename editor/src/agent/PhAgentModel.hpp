#pragma once

#include <QObject>
#include <QString>
#include <atomic>
#include <memory>
#include <thread>

class PhAgentSession;

// Editor-side bridge to the engine's PhAgentSession. send() runs one agent turn
// on a worker thread (network + tool calls block) and streams progress back to
// QML as queued signals. Exposed to the chat QML as `agentModel`.
class PhAgentModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
  explicit PhAgentModel(QObject *parent = nullptr);
  ~PhAgentModel() override;

  bool busy() const { return _busy.load(); }

  Q_INVOKABLE void send(const QString &text);
  Q_INVOKABLE void reset();

signals:
  void busyChanged();
  void userMessage(const QString &text);
  void assistantText(const QString &text);
  void toolCall(const QString &name, const QString &args);
  void toolResult(const QString &name, const QString &result, bool isError);
  void turnError(const QString &message);
  void turnDone();

private:
  bool ensureSession();
  void setBusy(bool busy);

  std::unique_ptr<PhAgentSession> _session;
  std::thread _worker;
  std::atomic<bool> _busy{false};
};
