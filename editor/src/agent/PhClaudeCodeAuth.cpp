#include "PhClaudeCodeAuth.hpp"
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QUrl>

PhClaudeCodeAuth::PhClaudeCodeAuth(QObject *parent) : QObject(parent) {}

PhClaudeCodeAuth::~PhClaudeCodeAuth() {
  if (_loginProc) {
    _loginProc->kill();
    _loginProc->waitForFinished(1000);
  }
}

void PhClaudeCodeAuth::checkAuth() {
  if (_config.authMode != PhCliAgentConfig::AuthMode::ClaudeCode) {
    emit authChanged(true, QString());
    return;
  }
  auto *p = new QProcess(this);
  connect(p, &QProcess::finished, this, [this, p](int, QProcess::ExitStatus) {
    const QJsonObject o =
        QJsonDocument::fromJson(p->readAllStandardOutput()).object();
    emit authChanged(o.value("loggedIn").toBool(false),
                     o.value("email").toString());
    p->deleteLater();
  });
  connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
    emit authChanged(false, QStringLiteral("CLI not found"));
    p->deleteLater();
  });
  p->start(QString::fromStdString(_config.program),
           {"auth", "status", "--json"});
}

void PhClaudeCodeAuth::signIn() {
  if (_config.authMode != PhCliAgentConfig::AuthMode::ClaudeCode) {
    emit authChanged(true, QString());
    return;
  }
  _loginUrlOpened = false;
  if (_loginProc) {
    _loginProc->kill();
    _loginProc->deleteLater();
    _loginProc = nullptr;
  }

  _loginProc = new QProcess(this);
  auto scan = [this] {
    if (!_loginProc)
      return;
    const QString out = QString::fromUtf8(_loginProc->readAllStandardOutput()) +
                        QString::fromUtf8(_loginProc->readAllStandardError());
    if (_loginUrlOpened)
      return;
    static const QRegularExpression re(QStringLiteral("https?://\\S+"));
    const auto m = re.match(out);
    if (m.hasMatch()) {
      _loginUrlOpened = true;
      QDesktopServices::openUrl(QUrl(m.captured(0)));
      // This flow returns a code in the browser to paste back via stdin.
      emit loginCodeRequested();
    }
  };
  connect(_loginProc, &QProcess::readyReadStandardOutput, this, scan);
  connect(_loginProc, &QProcess::readyReadStandardError, this, scan);
  connect(_loginProc, &QProcess::finished, this,
          [this](int, QProcess::ExitStatus) {
            emit loginFinished();
            checkAuth();
            if (_loginProc) {
              _loginProc->deleteLater();
              _loginProc = nullptr;
            }
          });
  // Use the subscription login (claude.ai); inherit the user's environment.
  _loginProc->start(QString::fromStdString(_config.program),
                    {"auth", "login", "--claudeai"});
}

void PhClaudeCodeAuth::submitLoginCode(const QString &code) {
  if (_loginProc && _loginProc->state() != QProcess::NotRunning)
    _loginProc->write(code.trimmed().toUtf8() + "\n");
}
