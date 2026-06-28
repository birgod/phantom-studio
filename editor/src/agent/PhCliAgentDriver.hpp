#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <memory>

class QProcess;
class QTemporaryFile;

// Drives a long-lived Claude Code CLI process as the chat backend. The process
// is started once (stream-json over stdio) and reused across turns, so only the
// first turn pays the startup + MCP handshake cost. Claude Code runs its own
// agent loop and executes tools through Phantom's MCP server; this driver just
// feeds user turns to stdin and maps the stream-json events to signals matching
// PhAgentModel's, so the chat UI is unchanged.
class PhCliAgentDriver : public QObject {
  Q_OBJECT

public:
  explicit PhCliAgentDriver(QObject *parent = nullptr);
  ~PhCliAgentDriver() override;

  bool busy() const { return _busy; }
  void setMcpUrl(const QString &url) { _mcpUrl = url; }
  void setModel(const QString &model) { _model = model; }
  // false (default): use Claude Code's own login (subscription);
  // ANTHROPIC_API_KEY is removed from the child env so a stale key can't shadow
  // the login. true: pass the inherited ANTHROPIC_API_KEY through for API-key
  // auth.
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
  bool ensureProcess();
  void teardown();
  void setBusy(bool busy);
  void onStdout();
  void handleLine(const QByteArray &line);

  QProcess *_proc = nullptr;
  QProcess *_loginProc = nullptr;
  std::unique_ptr<QTemporaryFile> _mcpConfig;
  QByteArray _buffer;
  QHash<QString, QString> _toolNames; // tool_use_id -> tool name
  QString _mcpUrl = "http://127.0.0.1:8765/mcp";
  QString _model;
  bool _busy = false;
  bool _useApiKey = false;
  bool _loginUrlOpened = false;
};
