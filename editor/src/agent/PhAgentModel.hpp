#pragma once

#include <QObject>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

class PhAgentSession;

// Editor-side bridge to the engine's PhAgentSession. send() runs one agent turn
// on a worker thread (network + tool calls block) and streams progress back to
// QML as queued signals. Exposed to the chat QML as `agentModel`.
class PhAgentModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
  Q_PROPERTY(bool autoApprove READ autoApprove WRITE setAutoApprove NOTIFY
                 autoApproveChanged)

public:
  explicit PhAgentModel(QObject *parent = nullptr);
  ~PhAgentModel() override;

  bool busy() const { return _busy.load(); }
  bool autoApprove() const { return _autoApprove.load(); }
  void setAutoApprove(bool value);

  Q_INVOKABLE void send(const QString &text);
  Q_INVOKABLE void reset();
  // Respond to the pending approvalRequested (from QML, on the GUI thread).
  Q_INVOKABLE void approve();
  Q_INVOKABLE void reject();

signals:
  void busyChanged();
  void autoApproveChanged();
  void userMessage(const QString &text);
  void assistantText(const QString &text);
  void toolCall(const QString &name, const QString &args);
  void approvalRequested(const QString &name, const QString &args);
  void toolResult(const QString &name, const QString &result, bool isError);
  void turnError(const QString &message);
  void turnDone();

private:
  bool ensureSession();
  void setBusy(bool busy);
  void resolveApproval(bool decision);

  std::unique_ptr<PhAgentSession> _session;
  std::thread _worker;
  std::atomic<bool> _busy{false};
  std::atomic<bool> _autoApprove{false};

  std::mutex _approvalMutex;
  std::condition_variable _approvalCv;
  std::optional<bool> _approvalDecision;
  std::atomic<bool> _aborting{false};
};
