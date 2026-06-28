#include "PhCliAgentDriver.hpp"
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QUrl>

PhCliAgentDriver::PhCliAgentDriver(QObject *parent) : QObject(parent) {}

PhCliAgentDriver::~PhCliAgentDriver() {
  if (_loginProc) {
    _loginProc->kill();
    _loginProc->waitForFinished(1000);
  }
  teardown();
}

void PhCliAgentDriver::setBusy(bool busy) {
  if (_busy == busy)
    return;
  _busy = busy;
  emit busyChanged();
}

bool PhCliAgentDriver::ensureProcess() {
  if (_proc && _proc->state() != QProcess::NotRunning)
    return true;

  teardown();

  // Point Claude Code at Phantom's MCP server so it operates the live editor.
  _mcpConfig = std::make_unique<QTemporaryFile>();
  _mcpConfig->setAutoRemove(true);
  if (!_mcpConfig->open())
    return false;
  const QString config =
      QString(R"({"mcpServers":{"phantom":{"type":"http","url":"%1"}}})")
          .arg(_mcpUrl);
  _mcpConfig->write(config.toUtf8());
  _mcpConfig->flush();

  _proc = new QProcess(this);
  _proc->setProcessChannelMode(QProcess::SeparateChannels);

  // Pick the auth source. By default use Claude Code's stored login, dropping
  // ANTHROPIC_API_KEY so a stale/invalid key can't shadow it (causes 401).
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (!_useApiKey)
    env.remove("ANTHROPIC_API_KEY");
  _proc->setProcessEnvironment(env);
  connect(_proc, &QProcess::readyReadStandardOutput, this,
          &PhCliAgentDriver::onStdout);
  connect(_proc, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
    if (_busy) {
      emit turnError("Claude Code process exited");
      setBusy(false);
      emit turnDone();
    }
  });
  connect(_proc, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError) {
            if (_proc)
              emit turnError("Claude Code error: " + _proc->errorString());
          });

  QStringList args{"-p",
                   "--input-format",
                   "stream-json",
                   "--output-format",
                   "stream-json",
                   "--verbose",
                   "--strict-mcp-config",
                   "--mcp-config",
                   _mcpConfig->fileName(),
                   "--allowedTools",
                   "mcp__phantom"};
  if (!_model.isEmpty())
    args << "--model" << _model;

  _proc->start("claude", args);
  if (!_proc->waitForStarted(5000)) {
    emit turnError("Claude Code not found or failed to start");
    teardown();
    return false;
  }
  return true;
}

void PhCliAgentDriver::teardown() {
  if (_proc) {
    _proc->disconnect(this);
    _proc->closeWriteChannel();
    _proc->terminate();
    if (!_proc->waitForFinished(2000))
      _proc->kill();
    _proc->deleteLater();
    _proc = nullptr;
  }
  _mcpConfig.reset();
  _buffer.clear();
  _toolNames.clear();
}

void PhCliAgentDriver::reset() {
  teardown();
  setBusy(false);
}

void PhCliAgentDriver::checkAuth() {
  auto *p = new QProcess(this);
  connect(p, &QProcess::finished, this, [this, p](int, QProcess::ExitStatus) {
    const QJsonObject o =
        QJsonDocument::fromJson(p->readAllStandardOutput()).object();
    emit authChanged(o.value("loggedIn").toBool(false),
                     o.value("email").toString());
    p->deleteLater();
  });
  connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
    emit authChanged(false, QStringLiteral("claude CLI not found"));
    p->deleteLater();
  });
  p->start("claude", {"auth", "status", "--json"});
}

void PhCliAgentDriver::signIn() {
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
  _loginProc->start("claude", {"auth", "login", "--claudeai"});
}

void PhCliAgentDriver::submitLoginCode(const QString &code) {
  if (_loginProc && _loginProc->state() != QProcess::NotRunning)
    _loginProc->write(code.trimmed().toUtf8() + "\n");
}

void PhCliAgentDriver::send(const QString &text) {
  if (_busy)
    return;
  if (!ensureProcess())
    return;

  QJsonObject message{
      {"role", "user"},
      {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}};
  QJsonObject envelope{{"type", "user"}, {"message", message}};
  _proc->write(QJsonDocument(envelope).toJson(QJsonDocument::Compact) + "\n");
  setBusy(true);
}

void PhCliAgentDriver::onStdout() {
  if (!_proc)
    return;
  _buffer += _proc->readAllStandardOutput();
  int newline;
  while ((newline = _buffer.indexOf('\n')) >= 0) {
    const QByteArray line = _buffer.left(newline);
    _buffer.remove(0, newline + 1);
    if (!line.trimmed().isEmpty())
      handleLine(line);
  }
}

namespace {
// tool_result content is a string or an array of text blocks.
QString resultText(const QJsonValue &content) {
  if (content.isString())
    return content.toString();
  QString out;
  for (const QJsonValue &block : content.toArray())
    out += block.toObject().value("text").toString();
  return out;
}
} // namespace

void PhCliAgentDriver::handleLine(const QByteArray &line) {
  const QJsonObject obj = QJsonDocument::fromJson(line).object();
  const QString type = obj.value("type").toString();

  if (type == "assistant") {
    const QJsonObject msg = obj.value("message").toObject();
    for (const QJsonValue &b : msg.value("content").toArray()) {
      const QJsonObject block = b.toObject();
      const QString bt = block.value("type").toString();
      if (bt == "text") {
        const QString t = block.value("text").toString();
        if (!t.trimmed().isEmpty())
          emit assistantText(t);
      } else if (bt == "tool_use") {
        const QString id = block.value("id").toString();
        const QString name = block.value("name").toString();
        _toolNames.insert(id, name);
        const QString args =
            QString::fromUtf8(QJsonDocument(block.value("input").toObject())
                                  .toJson(QJsonDocument::Compact));
        emit toolCall(name, args);
      }
    }
  } else if (type == "user") {
    const QJsonObject msg = obj.value("message").toObject();
    for (const QJsonValue &b : msg.value("content").toArray()) {
      const QJsonObject block = b.toObject();
      if (block.value("type").toString() != "tool_result")
        continue;
      const QString id = block.value("tool_use_id").toString();
      const QString name = _toolNames.value(id, QStringLiteral("tool"));
      emit toolResult(name, resultText(block.value("content")),
                      block.value("is_error").toBool(false));
    }
  } else if (type == "result") {
    const bool isError = obj.value("is_error").toBool(false) ||
                         obj.value("subtype").toString() != "success";
    if (isError) {
      QString msg = obj.value("result").toString("Claude Code error");
      if (msg.contains("401") ||
          msg.contains("authenticat", Qt::CaseInsensitive)) {
        msg += "  — sign in to Claude to continue.";
        emit authChanged(false, QStringLiteral("session rejected (401)"));
      }
      emit turnError(msg);
    }
    setBusy(false);
    emit turnDone();
  }
}
