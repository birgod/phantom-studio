#include "PhAgentModel.hpp"
#include <PhAgentSession.hpp>
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhMcpServer.hpp>
#include <PhToolCatalog.hpp>
#include <QMetaObject>

PhAgentModel::PhAgentModel(QObject *parent) : QObject(parent) {}

PhAgentModel::~PhAgentModel() {
  if (_worker.joinable())
    _worker.join();
}

bool PhAgentModel::ensureSession() {
  if (_session)
    return true;
  auto &engine = PhEngine::getInstance();
  auto *server = engine.getSubsystem<PhAiServer>();
  auto *mcp = engine.getSubsystem<PhMcpServer>();
  if (!server || !mcp)
    return false;
  _session = std::make_unique<PhAgentSession>(*server, mcp->catalog());
  _session->setSystemPrompt(
      "You are an assistant embedded in Phantom Studio, a 3D/2D/graph editor. "
      "Use the provided tools to inspect and edit the user's open scenes. "
      "Discover scenes with scene_list and objects with scene_objects before "
      "editing by id. Keep replies short.");
  return true;
}

void PhAgentModel::setBusy(bool busy) {
  if (_busy.exchange(busy) != busy)
    emit busyChanged();
}

void PhAgentModel::send(const QString &text) {
  if (_busy.load() || text.trimmed().isEmpty())
    return;
  if (!ensureSession()) {
    emit turnError("AI subsystem unavailable");
    return;
  }
  if (_worker.joinable())
    _worker.join();

  emit userMessage(text);
  setBusy(true);

  const std::string message = text.toStdString();
  _worker = std::thread([this, message] {
    _session->runTurn(message, [this](const PhAgentEvent &event) {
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
            this, [this, text] { emit turnError(text); }, Qt::QueuedConnection);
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

void PhAgentModel::reset() {
  if (_busy.load())
    return;
  if (_session)
    _session->clear();
}
