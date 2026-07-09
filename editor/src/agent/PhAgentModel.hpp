#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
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
  Q_PROPERTY(
      QString backend READ backend WRITE setBackend NOTIFY backendChanged)
  Q_PROPERTY(
      QStringList backendNames READ backendNames NOTIFY backendNamesChanged)
  Q_PROPERTY(QString model READ model WRITE setModel NOTIFY modelChanged)
  Q_PROPERTY(QStringList modelNames READ modelNames NOTIFY modelNamesChanged)
  Q_PROPERTY(bool modelLoading READ modelLoading NOTIFY modelLoadingChanged)
  Q_PROPERTY(bool backendIsCli READ backendIsCli NOTIFY backendChanged)
  Q_PROPERTY(
      bool backendNeedsAuthUi READ backendNeedsAuthUi NOTIFY backendChanged)
  // CLI login state. Providers choose whether the editor owns an auth flow or
  // delegates auth failures to turnError.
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
  QStringList backendNames() const;
  QString model() const { return _model; }
  void setModel(const QString &model);
  QStringList modelNames() const { return _modelNames; }
  bool modelLoading() const { return _modelLoading.load(); }
  bool backendIsCli() const;
  bool backendNeedsAuthUi() const;
  bool authenticated() const { return _authenticated; }
  bool awaitingLoginCode() const { return _awaitingLoginCode; }

  Q_INVOKABLE void send(const QString &text);
  Q_INVOKABLE void reset();
  Q_INVOKABLE void refreshModels();
  // Respond to the pending approvalRequested (from QML, on the GUI thread).
  Q_INVOKABLE void approve();
  Q_INVOKABLE void reject();
  // Claude Code auth: probe status / start the browser sign-in flow.
  Q_INVOKABLE void checkAuth();
  Q_INVOKABLE void signIn();
  Q_INVOKABLE void submitLoginCode(const QString &code);
  Q_INVOKABLE void copyText(const QString &text);

signals:
  void busyChanged();
  void autoApproveChanged();
  void backendChanged();
  void backendNamesChanged();
  void modelChanged();
  void modelNamesChanged();
  void modelLoadingChanged();
  void authenticatedChanged();
  void awaitingLoginCodeChanged();
  void userMessage(const QString &text);
  void assistantText(const QString &text);
  void assistantDelta(const QString &delta);
  // RAG: knowledge-base documents retrieved for this turn (JSON array string of
  // {id,text,score}).
  void retrieval(const QString &hitsJson);
  void toolCall(const QString &name, const QString &args);
  void approvalRequested(const QString &name, const QString &args);
  void toolResult(const QString &name, const QString &result, bool isError);
  void turnError(const QString &message);
  void turnDone();

private:
  bool ensureSession();
  void ensureCli();
  void configureCli();
  void setBusy(bool busy);
  void resolveApproval(bool decision);

  std::unique_ptr<PhAgentSession> _session;
  std::thread _worker;
  std::thread _modelWorker;
  PhCliAgentDriver *_cli = nullptr;
  QString _backend;
  QString _model;
  QStringList _modelNames;
  bool _authenticated = true;
  bool _awaitingLoginCode = false;
  std::atomic<bool> _busy{false};
  std::atomic<bool> _autoApprove{false};
  std::atomic<bool> _modelLoading{false};
  std::atomic<bool> _modelRefreshPending{false};

  std::mutex _approvalMutex;
  std::condition_variable _approvalCv;
  std::optional<bool> _approvalDecision;
  std::atomic<bool> _aborting{false};
};
