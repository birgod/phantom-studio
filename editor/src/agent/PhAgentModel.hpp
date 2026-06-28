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
class PhCliAgentDriver;

// Editor-side bridge to the engine's PhAgentSession. send() runs one agent turn
// on a worker thread (network + tool calls block) and streams progress back to
// QML as queued signals. Exposed to the chat QML as `agentModel`.
class PhAgentModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
  Q_PROPERTY(bool autoApprove READ autoApprove WRITE setAutoApprove NOTIFY
                 autoApproveChanged)
  // "claude-code" (persistent CLI agent) or "claude-api" (in-engine loop).
  Q_PROPERTY(
      QString backend READ backend WRITE setBackend NOTIFY backendChanged)
  // Claude Code login state (claude-code backend only).
  Q_PROPERTY(bool authenticated READ authenticated NOTIFY authenticatedChanged)
  Q_PROPERTY(bool awaitingLoginCode READ awaitingLoginCode NOTIFY
                 awaitingLoginCodeChanged)

public:
  explicit PhAgentModel(QObject *parent = nullptr);
  ~PhAgentModel() override;

  bool busy() const;
  bool autoApprove() const { return _autoApprove.load(); }
  void setAutoApprove(bool value);
  QString backend() const { return _backend; }
  void setBackend(const QString &backend);
  bool authenticated() const { return _authenticated; }
  bool awaitingLoginCode() const { return _awaitingLoginCode; }

  Q_INVOKABLE void send(const QString &text);
  Q_INVOKABLE void reset();
  // Respond to the pending approvalRequested (from QML, on the GUI thread).
  Q_INVOKABLE void approve();
  Q_INVOKABLE void reject();
  // Claude Code auth: probe status / start the browser sign-in flow.
  Q_INVOKABLE void checkAuth();
  Q_INVOKABLE void signIn();
  Q_INVOKABLE void submitLoginCode(const QString &code);

signals:
  void busyChanged();
  void autoApproveChanged();
  void backendChanged();
  void authenticatedChanged();
  void awaitingLoginCodeChanged();
  void userMessage(const QString &text);
  void assistantText(const QString &text);
  void toolCall(const QString &name, const QString &args);
  void approvalRequested(const QString &name, const QString &args);
  void toolResult(const QString &name, const QString &result, bool isError);
  void turnError(const QString &message);
  void turnDone();

private:
  bool ensureSession();
  void ensureCli();
  void setBusy(bool busy);
  void resolveApproval(bool decision);

  std::unique_ptr<PhAgentSession> _session;
  std::thread _worker;
  PhCliAgentDriver *_cli = nullptr;
  QString _backend = "claude-code";
  bool _authenticated = true;
  bool _awaitingLoginCode = false;
  std::atomic<bool> _busy{false};
  std::atomic<bool> _autoApprove{false};

  std::mutex _approvalMutex;
  std::condition_variable _approvalCv;
  std::optional<bool> _approvalDecision;
  std::atomic<bool> _aborting{false};
};
