#include "PhAgentModel.hpp"
#include "PhCliAgentDriver.hpp"
#include <PhAgentSession.hpp>
#include <PhAiProvider.hpp>
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhMcpServer.hpp>
#include <PhToolCatalog.hpp>
#include <QClipboard>
#include <QGuiApplication>
#include <QMetaObject>
#include <algorithm>

namespace {
QStringList toQStringList(const std::vector<std::string> &models) {
  QStringList out;
  for (const auto &model : models) {
    const QString q = QString::fromStdString(model);
    if (!q.isEmpty() && !out.contains(q))
      out.push_back(q);
  }
  out.sort(Qt::CaseInsensitive);
  return out;
}

QString providerDefaultModel(const QString &backend) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return {};
  auto *provider = server->getProvider(backend.toStdString());
  return provider ? QString::fromStdString(provider->defaultModel())
                  : QString();
}
} // namespace

PhAgentModel::PhAgentModel(QObject *parent) : QObject(parent) {
  const QStringList names = backendNames();
  if (!names.empty()) {
    _backend = names.front();
    _model = providerDefaultModel(_backend);
    refreshModels();
  }
}

PhAgentModel::~PhAgentModel() {
  // Unblock a worker that may be waiting on an approval decision before
  // joining.
  _aborting.store(true);
  _approvalCv.notify_all();
  if (_worker.joinable())
    _worker.join();
  if (_modelWorker.joinable())
    _modelWorker.join();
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

  // Block a mutating tool until the user approves it (or auto-approve is on).
  _session->setApprovalCallback([this](const std::string &name,
                                       const nlohmann::json &args) -> bool {
    if (_autoApprove.load())
      return true;
    {
      std::lock_guard<std::mutex> lock(_approvalMutex);
      _approvalDecision.reset();
    }
    const QString qname = QString::fromStdString(name);
    const QString qargs = QString::fromStdString(args.dump());
    QMetaObject::invokeMethod(
        this, [this, qname, qargs] { emit approvalRequested(qname, qargs); },
        Qt::QueuedConnection);

    std::unique_lock<std::mutex> lock(_approvalMutex);
    _approvalCv.wait(lock, [this] {
      return _approvalDecision.has_value() || _aborting.load();
    });
    if (_aborting.load())
      return false;
    return _approvalDecision.value_or(false);
  });
  return true;
}

bool PhAgentModel::busy() const {
  return _busy.load() || (_cli && _cli->busy());
}

void PhAgentModel::setBackend(const QString &backend) {
  if (_backend == backend)
    return;
  _backend = backend;
  setModel(providerDefaultModel(_backend));
  if (_cli)
    configureCli();
  emit backendChanged();
  refreshModels();
}

QStringList PhAgentModel::backendNames() const {
  QStringList names;
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return names;
  for (const auto &name : server->getProviderNames())
    names.push_back(QString::fromStdString(name));
  return names;
}

void PhAgentModel::setModel(const QString &model) {
  if (_model == model)
    return;
  _model = model;
  if (_cli)
    _cli->setModel(_model);
  if (_session)
    _session->setModel(_model.toStdString());
  emit modelChanged();
}

bool PhAgentModel::backendIsCli() const {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return false;
  auto *provider = server->getProvider(_backend.toStdString());
  return provider && provider->kind() == PhAiProvider::Kind::CliAgent;
}

bool PhAgentModel::backendNeedsAuthUi() const {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return false;
  auto *provider = server->getProvider(_backend.toStdString());
  return provider && provider->kind() == PhAiProvider::Kind::CliAgent &&
         provider->cliConfig().authMode ==
             PhCliAgentConfig::AuthMode::ClaudeCode;
}

void PhAgentModel::ensureCli() {
  if (_cli)
    return;
  _cli = new PhCliAgentDriver(this);
  // The CLI driver speaks the same events as this model; forward them through.
  connect(_cli, &PhCliAgentDriver::assistantText, this,
          &PhAgentModel::assistantText);
  connect(_cli, &PhCliAgentDriver::toolCall, this, &PhAgentModel::toolCall);
  connect(_cli, &PhCliAgentDriver::toolResult, this, &PhAgentModel::toolResult);
  connect(_cli, &PhCliAgentDriver::turnError, this, &PhAgentModel::turnError);
  connect(_cli, &PhCliAgentDriver::turnDone, this, &PhAgentModel::turnDone);
  connect(_cli, &PhCliAgentDriver::busyChanged, this,
          &PhAgentModel::busyChanged);
  connect(_cli, &PhCliAgentDriver::authChanged, this,
          [this](bool loggedIn, const QString &) {
            if (_authenticated != loggedIn) {
              _authenticated = loggedIn;
              emit authenticatedChanged();
            }
            if (loggedIn && _awaitingLoginCode) {
              _awaitingLoginCode = false;
              emit awaitingLoginCodeChanged();
            }
          });
  connect(_cli, &PhCliAgentDriver::loginCodeRequested, this, [this] {
    if (!_awaitingLoginCode) {
      _awaitingLoginCode = true;
      emit awaitingLoginCodeChanged();
    }
  });
  connect(_cli, &PhCliAgentDriver::loginFinished, this, [this] {
    if (_awaitingLoginCode) {
      _awaitingLoginCode = false;
      emit awaitingLoginCodeChanged();
    }
  });
}

void PhAgentModel::configureCli() {
  ensureCli();
  if (auto *mcp = PhEngine::getInstance().getSubsystem<PhMcpServer>())
    _cli->setMcpUrl(QString("http://127.0.0.1:%1/mcp").arg(mcp->httpPort()));
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return;
  auto *provider = server->getProvider(_backend.toStdString());
  if (!provider || provider->kind() != PhAiProvider::Kind::CliAgent)
    return;
  _cli->setConfig(provider->cliConfig());
  _cli->setModel(_model);
}

void PhAgentModel::checkAuth() {
  configureCli();
  _cli->checkAuth();
}

void PhAgentModel::signIn() {
  configureCli();
  _cli->signIn();
}

void PhAgentModel::submitLoginCode(const QString &code) {
  if (_cli)
    _cli->submitLoginCode(code);
}

void PhAgentModel::copyText(const QString &text) {
  if (auto *clipboard = QGuiApplication::clipboard())
    clipboard->setText(text);
}

void PhAgentModel::resolveApproval(bool decision) {
  {
    std::lock_guard<std::mutex> lock(_approvalMutex);
    _approvalDecision = decision;
  }
  _approvalCv.notify_all();
}

void PhAgentModel::approve() { resolveApproval(true); }
void PhAgentModel::reject() { resolveApproval(false); }

void PhAgentModel::setAutoApprove(bool value) {
  if (_autoApprove.exchange(value) == value)
    return;
  emit autoApproveChanged();
  // Turning it on releases any pending approval.
  if (value)
    resolveApproval(true);
}

void PhAgentModel::setBusy(bool busy) {
  if (_busy.exchange(busy) != busy)
    emit busyChanged();
}

void PhAgentModel::refreshModels() {
  if (_backend.isEmpty())
    return;
  if (_modelLoading.exchange(true)) {
    _modelRefreshPending.store(true);
    return;
  }
  if (_modelWorker.joinable())
    _modelWorker.join();

  _modelRefreshPending.store(false);
  emit modelLoadingChanged();

  const QString backend = _backend;
  const QString selectedModel = _model;
  _modelWorker = std::thread([this, backend, selectedModel] {
    QString defaultModel;
    QStringList names;
    if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>()) {
      if (auto *provider = server->getProvider(backend.toStdString())) {
        defaultModel = QString::fromStdString(provider->defaultModel());
        names = toQStringList(provider->modelNames());
      }
    }
    if (!selectedModel.isEmpty() && !names.contains(selectedModel))
      names.push_front(selectedModel);
    if (!defaultModel.isEmpty() && !names.contains(defaultModel))
      names.push_front(defaultModel);

    QMetaObject::invokeMethod(
        this,
        [this, backend, defaultModel, names = std::move(names)] {
          if (backend == _backend) {
            _modelNames = names;
            emit modelNamesChanged();
            if (_model.isEmpty() && !defaultModel.isEmpty())
              setModel(defaultModel);
          }
          _modelLoading.store(false);
          emit modelLoadingChanged();
          if (_modelRefreshPending.exchange(false))
            refreshModels();
        },
        Qt::QueuedConnection);
  });
}

void PhAgentModel::send(const QString &text) {
  if (busy() || text.trimmed().isEmpty())
    return;

  if (_backend.isEmpty()) {
    const QStringList names = backendNames();
    if (!names.empty()) {
      _backend = names.front();
      emit backendChanged();
    }
  }

  emit userMessage(text);

  if (backendIsCli()) {
    configureCli();
    _cli->send(text);
    return;
  }

  // In-engine API loop backend.
  if (!ensureSession()) {
    emit turnError("AI subsystem unavailable");
    return;
  }
  if (_worker.joinable())
    _worker.join();

  setBusy(true);
  _session->setProvider(_backend.toStdString());
  _session->setModel(_model.toStdString());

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
      case PhAgentEvent::Type::AssistantDelta:
        QMetaObject::invokeMethod(
            this, [this, text] { emit assistantDelta(text); },
            Qt::QueuedConnection);
        break;
      case PhAgentEvent::Type::Retrieval: {
        const QString hits = QString::fromStdString(event.toolResult.dump());
        QMetaObject::invokeMethod(
            this, [this, hits] { emit retrieval(hits); }, Qt::QueuedConnection);
        break;
      }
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
  if (busy())
    return;
  if (_cli)
    _cli->reset();
  if (_session)
    _session->clear();
}
