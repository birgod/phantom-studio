#pragma once

#include <PhAiProvider.hpp>
#include <QObject>
#include <QString>

class QProcess;

// Claude Code's sign-in, driven from the Agent panel: probe the login, run the
// browser flow, pass the pasted code back. GUI-specific, so it stays here while
// the conversation itself runs in the engine (PhAgentSession).
class PhClaudeCodeAuth : public QObject {
  Q_OBJECT

public:
  explicit PhClaudeCodeAuth(QObject *parent = nullptr);
  ~PhClaudeCodeAuth() override;

  void setConfig(const PhCliAgentConfig &config) { _config = config; }

  void checkAuth(); // probe `claude auth status`; emits authChanged
  void signIn();    // run `claude auth login`, open the browser, re-probe
  void submitLoginCode(const QString &code); // paste the browser auth code back

signals:
  void authChanged(bool loggedIn, const QString &detail);
  void loginCodeRequested(); // browser opened; waiting for the pasted code
  void loginFinished();

private:
  QProcess *_loginProc = nullptr;
  PhCliAgentConfig _config;
  bool _loginUrlOpened = false;
};
