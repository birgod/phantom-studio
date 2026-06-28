#include "PhCliAgentDriver.hpp"
#include <PhAgentSession.hpp> // PhAgentEvent
#include <PhCliAgent.hpp>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QProcess>
#include <QRegularExpression>
#include <QUrl>

PhCliAgentDriver::PhCliAgentDriver(QObject *parent) : QObject(parent) {}

PhCliAgentDriver::~PhCliAgentDriver() {
  if (_loginProc) {
    _loginProc->kill();
    _loginProc->waitForFinished(1000);
  }
  if (_worker.joinable())
    _worker.join();
}

void PhCliAgentDriver::setBusy(bool busy) {
  if (_busy == busy)
    return;
  _busy = busy;
  emit busyChanged();
}

void PhCliAgentDriver::send(const QString &text) {
  if (_busy)
    return;
  if (_worker.joinable())
    _worker.join();

  if (!_agent)
    _agent = std::make_unique<PhCliAgent>();
  _agent->setConfig(_config);
  _agent->setMcpUrl(_mcpUrl.toStdString());
  _agent->setModel(_model.toStdString());
  _agent->setUseApiKey(_useApiKey);

  setBusy(true);
  const std::string message = text.toStdString();
  _worker = std::thread([this, message] {
    _agent->runTurn(message, [this](const PhAgentEvent &event) {
      const QString text = QString::fromStdString(event.text);
      const QString tool = QString::fromStdString(event.toolName);
      switch (event.type) {
      case PhAgentEvent::Type::AssistantText:
        QMetaObject::invokeMethod(
            this, [this, text] { emit assistantText(text); },
            Qt::QueuedConnection);
        break;
      case PhAgentEvent::Type::ToolCall: {
        const QString args = QString::fromStdString(event.toolArgs.dump());
        QMetaObject::invokeMethod(
            this, [this, tool, args] { emit toolCall(tool, args); },
            Qt::QueuedConnection);
        break;
      }
      case PhAgentEvent::Type::ToolResult: {
        const QString result = QString::fromStdString(
            event.toolResult.is_string() ? event.toolResult.get<std::string>()
                                         : event.toolResult.dump());
        const bool isError = event.toolError;
        QMetaObject::invokeMethod(
            this,
            [this, tool, result, isError] {
              emit toolResult(tool, result, isError);
            },
            Qt::QueuedConnection);
        break;
      }
      case PhAgentEvent::Type::Error:
        QMetaObject::invokeMethod(
            this,
            [this, text] {
              emit turnError(text);
              if (text.contains("401") ||
                  text.contains("authenticat", Qt::CaseInsensitive))
                emit authChanged(false, QStringLiteral("session rejected"));
            },
            Qt::QueuedConnection);
        break;
      case PhAgentEvent::Type::Done:
        break;
      }
    });
    QMetaObject::invokeMethod(
        this,
        [this] {
          setBusy(false);
          emit turnDone();
        },
        Qt::QueuedConnection);
  });
}

void PhCliAgentDriver::reset() {
  if (_busy)
    return;
  if (_worker.joinable())
    _worker.join();
  if (_agent)
    _agent->reset();
}

void PhCliAgentDriver::checkAuth() {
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

void PhCliAgentDriver::signIn() {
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
  emit loginStarted();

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

void PhCliAgentDriver::submitLoginCode(const QString &code) {
  if (_loginProc && _loginProc->state() != QProcess::NotRunning)
    _loginProc->write(code.trimmed().toUtf8() + "\n");
}
