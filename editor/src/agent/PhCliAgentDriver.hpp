#pragma once

#include <PhAiProvider.hpp>
#include <QObject>
#include <QString>
#include <memory>
#include <thread>

class QProcess;
class PhCliAgent;

// Editor-side Claude Code chat backend. Turns are driven by the engine's
// Qt-free PhCliAgent (single stream-json implementation, shared with graph
// nodes) run on a worker thread, with events marshaled to signals matching
// PhAgentModel's so the chat UI is unchanged. The interactive auth flow
// (browser sign-in, paste-code) stays here since it is GUI-specific.
class PhCliAgentDriver : public QObject {
  Q_OBJECT

public:
  explicit PhCliAgentDriver(QObject *parent = nullptr);
  ~PhCliAgentDriver() override;

  bool busy() const { return _busy; }
  void setMcpUrl(const QString &url) { _mcpUrl = url; }
  void setModel(const QString &model) { _model = model; }
  void setConfig(const PhCliAgentConfig &config) { _config = config; }
  void setUseApiKey(bool useApiKey) { _useApiKey = useApiKey; }

  void send(const QString &text);
  void reset(); // end the conversation; next send starts a fresh process

  void checkAuth(); // probe `claude auth status`; emits authChanged
  void signIn();    // run `claude auth login`, open the browser, re-probe
  void submitLoginCode(const QString &code); // paste the browser auth code back

signals:
  void busyChanged();
  void assistantText(const QString &text);
  void toolCall(const QString &name, const QString &args);
  void toolResult(const QString &name, const QString &result, bool isError);
  void turnError(const QString &message);
  void turnDone();
  void authChanged(bool loggedIn, const QString &detail);
  void loginStarted();
  void loginCodeRequested(); // browser opened; waiting for the pasted code
  void loginFinished();

private:
  void setBusy(bool busy);

  std::unique_ptr<PhCliAgent> _agent; // engine-side turn driver
  std::thread _worker;
  QProcess *_loginProc = nullptr;
  QString _mcpUrl = "http://127.0.0.1:8765/mcp";
  QString _model;
  PhCliAgentConfig _config;
  bool _busy = false;
  bool _useApiKey = false;
  bool _loginUrlOpened = false;
};
