#include "agent/PhAgentModel.hpp"

#include "PhEditor.hpp"
#include "agent/PhAgentSettings.hpp"
#include "agent/PhAgentSignIn.hpp"
#include "agent/PhAgentTranscriptModel.hpp"
#include "ai/PhAiOptions.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhSelectionModel.hpp"
#include <PhEngine.hpp>
#include <ai/PhAgentAttachment.hpp>
#include <ai/PhAgentSession.hpp>
#include <ai/PhAgentSessionStore.hpp>
#include <ai/PhAiProvider.hpp>
#include <ai/PhAiServer.hpp>
#include <ai/PhMcpServer.hpp>
#include <ai/PhToolCatalog.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhBase64.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QBuffer>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMetaObject>
#include <QUrl>
#include <chrono>

namespace {
constexpr QLatin1StringView kObjectScheme("phobject:");

PhAiServer *aiServer() {
  return PhEditor::engine().findSubsystem<PhAiServer>();
}

std::shared_ptr<PhAiProvider> providerNamed(const QString &name) {
  auto *server = aiServer();
  return server ? server->findProvider(name.toStdString()) : nullptr;
}

QString providerDefaultModel(const QString &name) {
  auto provider = providerNamed(name);
  return provider ? QString::fromStdString(provider->defaultModel())
                  : QString();
}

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

PhCommandServer *commandServer() {
  return PhEditor::engine().findSubsystem<PhCommandServer>();
}

PhAgentSessionStore store() {
  return PhAgentSessionStore(PhAgentSessionStore::projectDirectory());
}

// The directory entry an object id names, with the scene it lives in.
struct ResolvedObject {
  std::shared_ptr<const PhSceneObjectDirectory> directory;
  const PhSceneObjectDirectoryEntry *entry = nullptr;
  std::string sceneId;
};

ResolvedObject resolveObject(const std::string &id) {
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  if (id.empty())
    return {};
  auto runtime = scenes.findRuntimeForObject(id);
  if (!runtime)
    return {};
  ResolvedObject resolved;
  resolved.directory = runtime->latestObjectDirectory();
  if (!resolved.directory)
    return {};
  resolved.entry = resolved.directory->findObject(id);
  resolved.sceneId = runtime->lifecycleSnapshot().sceneId;
  return resolved;
}

// What the user dismissed the chip for: the chip comes back once this changes.
std::string selectionKey(const PhSelectionModel::Selection &selection) {
  std::string key = selection.sceneId;
  for (const auto &id : selection.objectIds())
    key += "," + id;
  return key;
}

std::optional<PhSelectionModel::Kind> selectionKind(std::string_view kind) {
  if (kind == PhSceneObjectKind::Node)
    return PhSelectionModel::Kind::Node;
  if (kind == PhSceneObjectKind::GraphNode)
    return PhSelectionModel::Kind::GraphNode;
  return std::nullopt;
}
} // namespace

PhAgentModel::PhAgentModel(PhSelectionModel *selection, QObject *parent)
    : QObject(parent), _selection(selection),
      _transcript(new PhAgentTranscriptModel(this)) {
  _transcript->setObjectNamer(
      [this](const QString &id) { return nameOfObject(id); });

  loadSettings();
  _settingsCallback =
      PhEditor::engine().getSubsystem<PhSettingsServer>().changed().connect(
          [this](const PhSettingsChangedEvent &event) {
            if (event.type == PhTypeRegistry::getType<PhAgentSettings>())
              loadSettings();
          });

  // The session's agent is its provider's code, and the project is told of
  // only after the plugins it does not use are unloaded (projectChanged).
  if (auto *providers = PhEditor::engine().findSubsystem<PhProviderServer>())
    _providerCallback = providers->removed().connect(
        [this](const PhProviderRemovedEvent &event) {
          const std::string used = _session->provider();
          if (event.kind != PhAiProvider::kKind ||
              (!used.empty() && used != event.name))
            return;
          endTurn();
          _session->releaseAgent();
        });

  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            [this] { refreshSelectionChip(); });

  if (auto *commands = commandServer())
    _historyCallback = commands->historyChanged().connect(
        [this](const PhHistoryChangedEvent &) {
          QMetaObject::invokeMethod(
              this, [this] { emit canUndoTurnChanged(); },
              Qt::QueuedConnection);
        });

  newSession();
  refreshSessions();
  refreshModels();
}

PhAgentModel::~PhAgentModel() {
  if (auto *commands = commandServer())
    commands->historyChanged().disconnect(_historyCallback);
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->changed().disconnect(_settingsCallback);
  if (auto *providers = PhEditor::engine().findSubsystem<PhProviderServer>())
    providers->removed().disconnect(_providerCallback);
  endTurn();
  _modelStop.request_stop();
  if (_modelWorker.joinable())
    _modelWorker.join();
}

// --- Session -----------------------------------------------------------------

QString PhAgentModel::sessionId() const {
  return QString::fromStdString(_session->id());
}

QString PhAgentModel::sessionTitle() const {
  return QString::fromStdString(_session->title());
}

void PhAgentModel::setSessionTitle(const QString &title) {
  const QString trimmed = title.trimmed();
  if (trimmed.isEmpty() || trimmed == sessionTitle())
    return;
  _session->setTitle(trimmed.toStdString());
  // An untouched session is not in the history yet; naming it does not put
  // it there.
  if (_transcript->rowCount() > 0 && !_busy) {
    store().save(*_session);
    refreshSessions();
  }
  emit sessionChanged();
}

bool PhAgentModel::remembersHistory() const {
  const QString provider = QString::fromStdString(_session->provider());
  return _session->remembersHistory() &&
         (provider.isEmpty() || provider == _backend);
}

int PhAgentModel::contextTokens() const {
  return _session->transcript().contextTokens();
}

void PhAgentModel::newSession() {
  if (_busy)
    return;
  adoptSession(std::make_unique<PhAgentSession>());
}

void PhAgentModel::openSession(const QString &id) {
  if (_busy || id == sessionId())
    return;
  auto session = store().load(id.toStdString());
  if (!session) {
    refreshSessions(); // it is gone; stop offering it
    return;
  }
  adoptSession(std::move(session));
}

void PhAgentModel::deleteSession(const QString &id) {
  const bool current = id == sessionId();
  if (current && _busy)
    return;
  store().remove(id.toStdString());
  if (current)
    adoptSession(std::make_unique<PhAgentSession>());
  refreshSessions();
}

void PhAgentModel::adoptSession(std::unique_ptr<PhAgentSession> session) {
  joinWorker();
  {
    std::lock_guard lock(_approvalMutex);
    _alwaysAllowed.clear();
  }
  _session = std::move(session);
  _session->setWorkingDirectory(PhFilePath::projectRoot().string());
  _session->setApprovalCallback(
      [this](const PhAgentToolUse &use) { return requestApproval(use); });
  _transcript->resetEntries(_session->transcript().entries());
  emit sessionChanged();
}

void PhAgentModel::refreshSessions() {
  QVariantList sessions;
  for (const auto &info : store().list())
    sessions << QVariantMap{{"id", QString::fromStdString(info.id)},
                            {"title", QString::fromStdString(info.title)},
                            {"updated", static_cast<double>(info.updatedAt)}};
  _sessions = std::move(sessions);
  emit sessionsChanged();
}

void PhAgentModel::projectChanged() {
  endTurn();
  if (_busy) {
    _busy = false;
    emit busyChanged();
  }
  adoptSession(std::make_unique<PhAgentSession>());
  refreshSessions();
}

// --- Turns -------------------------------------------------------------------

void PhAgentModel::send(const QString &text) {
  const QString trimmed = text.trimmed();
  if (_busy || trimmed.isEmpty())
    return;
  joinWorker();

  std::string system = PhAgentSession::defaultSystemPrompt();
  if (const auto *settings = PhSettingsServer::section<PhAgentSettings>();
      settings && !settings->instructions.empty())
    system += "\n\n" + settings->instructions;
  _session->setProvider(_backend.toStdString());
  _session->setModel(_model.toStdString());
  _session->setSystemPrompt(system);

  PhArchive context;
  refreshSelectionChip();
  for (const QVariant &value : _selectionChip.value("objects").toList()) {
    const QVariantMap object = value.toMap();
    context.push(PhArchive::object(
        {{"id", object.value("id").toString().toStdString()},
         {"name", object.value("name").toString().toStdString()},
         {"type", object.value("type").toString().toStdString()},
         {"scene", object.value("scene").toString().toStdString()}}));
  }

  {
    std::lock_guard lock(_approvalMutex);
    _approvalsReleased = false;
  }
  _historyBeforeTurn = commandServer() ? commandServer()->cursorPosition() : 0;
  _historyAfterTurn = _historyBeforeTurn;
  emit canUndoTurnChanged();
  _busy = true;
  emit busyChanged();

  PhAgentSession *session = _session.get();
  const QString id = sessionId();
  // Handed over with the message: what is attached belongs to it, not to the
  // composer it was staged in.
  std::vector<PhAgentAttachment> attachments = std::move(_attachments);
  _attachments.clear();
  if (!_attachmentChips.isEmpty()) {
    _attachmentChips.clear();
    emit attachmentsChanged();
  }
  // Resolved now: a project can be opened before the turn ends, and the
  // session belongs to the project it was started in.
  _turnRunning = true;
  _worker =
      std::thread([this, session, id, message = trimmed.toStdString(), context,
                   attachments = std::move(attachments), store = store()] {
        session->send(message, context, attachments,
                      [this, id](size_t index, const PhAgentEntry &entry) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, id, index, entry] {
                              if (id != sessionId())
                                return;
                              _transcript->setEntry(index, entry);
                              if (entry.kind == PhAgentEntry::Kind::User)
                                emit sessionChanged(); // it has a title now
                            },
                            Qt::QueuedConnection);
                      });
        store.save(*session);
        QMetaObject::invokeMethod(
            this,
            [this] {
              _busy = false;
              _historyAfterTurn =
                  commandServer() ? commandServer()->cursorPosition() : 0;
              emit busyChanged();
              emit canUndoTurnChanged();
              emit sessionChanged();
              refreshSessions();
            },
            Qt::QueuedConnection);
        _turnRunning = false;
      });
}

bool PhAgentModel::canUndoTurn() const {
  auto *commands = commandServer();
  // Undoable while the turn's own step is still the one at the top: once the
  // person undoes it themselves, or does anything else, the offer is gone.
  return commands && !_busy && _historyAfterTurn > _historyBeforeTurn &&
         commands->cursorPosition() == _historyAfterTurn;
}

void PhAgentModel::undoTurn() {
  if (!canUndoTurn())
    return;
  commandServer()->undo();
  emit canUndoTurnChanged();
}

void PhAgentModel::cancel() {
  releaseApprovals();
  if (_session)
    _session->cancel();
}

void PhAgentModel::joinWorker() {
  if (_worker.joinable())
    _worker.join();
}

// Asked until it ends: a turn that is only starting has nothing to cancel yet,
// and clears what was asked before.
void PhAgentModel::endTurn() {
  while (_turnRunning) {
    cancel();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  joinWorker();
}

// --- Approvals ---------------------------------------------------------------

bool PhAgentModel::requestApproval(const PhAgentToolUse &use) {
  auto &mcp = PhEditor::engine().getSubsystem<PhMcpServer>();
  const bool phantomTool = mcp.catalog().has(use.name);
  if (_approval.load() ==
          static_cast<int>(PhAgentApproval::EditAutomatically) &&
      phantomTool)
    return true;

  {
    std::lock_guard lock(_approvalMutex);
    if (_approvalsReleased)
      return false;
    if (_alwaysAllowed.contains(use.name))
      return true;
    _pending[use.id] = {use.name, std::nullopt};
  }

  const QString toolId = QString::fromStdString(use.id);
  QMetaObject::invokeMethod(
      this, [this, toolId] { _transcript->setAwaitingApproval(toolId, true); },
      Qt::QueuedConnection);

  bool allowed = false;
  {
    std::unique_lock lock(_approvalMutex);
    _approvalCv.wait(lock, [&] {
      return _approvalsReleased || _pending[use.id].decision.has_value();
    });
    allowed = !_approvalsReleased && _pending[use.id].decision.value_or(false);
    _pending.erase(use.id);
  }

  QMetaObject::invokeMethod(
      this, [this, toolId] { _transcript->setAwaitingApproval(toolId, false); },
      Qt::QueuedConnection);
  return allowed;
}

void PhAgentModel::resolve(const QString &toolId, bool decision, bool always) {
  {
    std::lock_guard lock(_approvalMutex);
    auto it = _pending.find(toolId.toStdString());
    if (it == _pending.end() || it->second.decision)
      return;
    it->second.decision = decision;
    if (always)
      _alwaysAllowed.insert(it->second.toolName);
  }
  _approvalCv.notify_all();
}

void PhAgentModel::approve(const QString &toolId, bool always) {
  resolve(toolId, true, always);
}

void PhAgentModel::reject(const QString &toolId) {
  resolve(toolId, false, false);
}

void PhAgentModel::releaseApprovals() {
  {
    std::lock_guard lock(_approvalMutex);
    _approvalsReleased = true;
  }
  _approvalCv.notify_all();
}

// --- Composer settings -------------------------------------------------------

void PhAgentModel::loadSettings() {
  const auto *settings = PhSettingsServer::section<PhAgentSettings>();
  if (!settings)
    return;

  const QStringList names = backendNames();
  QString backend = QString::fromStdString(settings->provider);
  if (!names.contains(backend))
    backend = names.isEmpty() ? QString() : names.front();
  if (backend != _backend) {
    _backend = backend;
    emit backendChanged();
    emit sessionChanged(); // whether the agent remembers depends on it
    refreshModels();
    if (needsSignIn())
      checkSignIn();
  }

  QString model = QString::fromStdString(settings->model);
  if (model.isEmpty())
    model = providerDefaultModel(_backend);
  if (model != _model) {
    _model = model;
    emit modelChanged();
  }

  const int approval = static_cast<int>(settings->approval);
  if (_approval.exchange(approval) != approval)
    emit approvalChanged();

  refreshSelectionChip();
}

void PhAgentModel::writeSetting(const char *property) {
  auto &server = PhEditor::engine().getSubsystem<PhSettingsServer>();
  auto *settings = PhSettingsServer::section<PhAgentSettings>();
  if (!settings)
    return;
  settings->provider = _backend.toStdString();
  settings->model = _model.toStdString();
  settings->approval = static_cast<PhAgentApproval>(_approval.load());
  auto *type = PhTypeRegistry::getType<PhAgentSettings>();
  server.notifyChanged(type, property);
  server.saveScope(PhSettingsServer::scopeOf(type));
}

void PhAgentModel::setBackend(const QString &backend) {
  if (_backend == backend)
    return;
  _backend = backend;
  _model = providerDefaultModel(_backend);
  writeSetting("provider");
  emit backendChanged();
  emit modelChanged();
  emit sessionChanged();
  refreshModels();
  if (needsSignIn())
    checkSignIn();
}

QStringList PhAgentModel::backendNames() const {
  QStringList names;
  if (auto *server = aiServer())
    for (const auto &name : server->providerNames())
      if (auto provider = server->findProvider(name);
          provider && provider->can(PhAiNeed::Chat))
        names.push_back(QString::fromStdString(name));
  return names;
}

void PhAgentModel::setModel(const QString &model) {
  if (_model == model)
    return;
  _model = model;
  writeSetting("model");
  emit modelChanged();
}

void PhAgentModel::setApproval(int approval) {
  if (_approval.exchange(approval) == approval)
    return;
  writeSetting("approval");
  emit approvalChanged();
  // Switching to automatic answers what is already waiting on Phantom tools.
  if (approval == static_cast<int>(PhAgentApproval::EditAutomatically)) {
    auto &mcp = PhEditor::engine().getSubsystem<PhMcpServer>();
    {
      std::lock_guard lock(_approvalMutex);
      for (auto &[id, pending] : _pending)
        if (!pending.decision && mcp.catalog().has(pending.toolName))
          pending.decision = true;
    }
    _approvalCv.notify_all();
  }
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
  _modelWorker = std::thread([this, backend, selectedModel,
                              stop = _modelStop.get_token()] {
    QString defaultModel;
    QStringList names;
    // Leased, not found: opening a project unloads the plugins it does not
    // use, and this can still be waiting for the service's answer.
    if (auto *providers = PhEditor::engine().findSubsystem<PhProviderServer>())
      if (const auto provider =
              providers->lease<PhAiProvider>(backend.toStdString())) {
        const PhProviderCallStop halt(provider.going(), stop);
        defaultModel = QString::fromStdString(provider->defaultModel());
        names = toQStringList(provider->modelNames(halt.token()));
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
            _modelLabels.clear();
            for (const QString &name : names)
              _modelLabels.append(
                  QString::fromStdString(phAiModelLabel(name.toStdString())));
            emit modelNamesChanged();
            if (_model.isEmpty() && !defaultModel.isEmpty()) {
              _model = defaultModel;
              emit modelChanged();
            }
          }
          _modelLoading.store(false);
          emit modelLoadingChanged();
          if (_modelRefreshPending.exchange(false))
            refreshModels();
        },
        Qt::QueuedConnection);
  });
}

// --- Editor context ----------------------------------------------------------

QString PhAgentModel::nameOfObject(const QString &id) const {
  const auto resolved = resolveObject(id.toStdString());
  if (!resolved.entry)
    return {};
  return QString::fromStdString(resolved.entry->name.empty()
                                    ? resolved.entry->typeName
                                    : resolved.entry->name);
}

void PhAgentModel::refreshSelectionChip() {
  QVariantList objects;
  const auto *settings = PhSettingsServer::section<PhAgentSettings>();
  const bool attach = !settings || settings->attachSelection;
  if (_selection && attach) {
    const auto &selection = _selection->current();
    const std::string key = selectionKey(selection);
    if (key != _dismissedObject)
      _dismissedObject.clear();
    const QString sceneId = QString::fromStdString(selection.sceneId);

    if (_dismissedObject.empty() &&
        selection.kind == PhSelectionModel::Kind::Scene) {
      for (const auto &info :
           PhEditor::engine().getSubsystem<PhSceneServer>().sceneInfos())
        if (info.id == selection.sceneId)
          objects << QVariantMap{{"id", sceneId},
                                 {"name", QString::fromStdString(info.name)},
                                 {"type", "Scene"},
                                 {"scene", sceneId}};
    } else if (_dismissedObject.empty()) {
      for (const auto &objectId : selection.objectIds()) {
        const auto resolved = resolveObject(objectId);
        const QString id = QString::fromStdString(objectId);
        objects << QVariantMap{
            {"id", id},
            {"name", resolved.entry
                         ? QString::fromStdString(resolved.entry->name)
                         : id.left(8)},
            {"type", resolved.entry
                         ? QString::fromStdString(resolved.entry->typeName)
                         : QString()},
            {"scene", sceneId}};
      }
    }
  }

  // One chip for the whole selection: its name, or a count when it is a set.
  QVariantMap chip;
  if (objects.size() == 1) {
    chip = objects.front().toMap();
  } else if (!objects.isEmpty()) {
    chip = {{"id", objects.front().toMap().value("id")},
            {"name", tr("%1 objects").arg(objects.size())}};
  }
  if (!chip.isEmpty())
    chip["objects"] = objects;
  if (chip != _selectionChip) {
    _selectionChip = std::move(chip);
    emit selectionChipChanged();
  }
}

// --- Attachments -------------------------------------------------------------

namespace {
constexpr int kMaxAttachments = 10;
}

QString PhAgentModel::addAttachment(PhAgentAttachment attachment) {
  if (static_cast<int>(_attachments.size()) >= kMaxAttachments)
    return QStringLiteral("%1 attachments is as many as one message carries")
        .arg(kMaxAttachments);
  QVariantMap chip{
      {"name", QString::fromStdString(attachment.name)},
      {"kind", QString::fromLatin1(phAgentAttachmentKindName(attachment.kind))},
      {"bytes", static_cast<double>(attachment.bytes)},
      {"truncated", attachment.truncated}};
  // A picture is its own label; the bytes are already here, so the chip shows
  // them rather than a generic icon.
  if (attachment.kind == PhAgentAttachment::Kind::Image)
    chip["preview"] = QStringLiteral("data:%1;base64,%2")
                          .arg(QString::fromStdString(attachment.mimeType),
                               QString::fromStdString(attachment.base64));
  _attachmentChips << chip;
  _attachments.push_back(std::move(attachment));
  emit attachmentsChanged();
  return {};
}

QString PhAgentModel::attachFiles(const QStringList &paths) {
  QString firstError;
  for (const QString &path : paths) {
    // A URL is what a drop from the desktop carries.
    const QString local = path.startsWith(QStringLiteral("file://"))
                              ? QUrl(path).toLocalFile()
                              : path;
    std::string error;
    auto attachment = PhAgentAttachment::fromFile(local.toStdString(), error);
    const QString failure = attachment ? addAttachment(std::move(*attachment))
                                       : QString::fromStdString(error);
    if (!failure.isEmpty() && firstError.isEmpty())
      firstError = failure;
  }
  return firstError;
}

void PhAgentModel::attachFromDialog() {
  const QStringList paths =
      PhEditor::instance().openFiles(tr("Attach to the conversation"));
  if (paths.isEmpty())
    return;
  const QString error = attachFiles(paths);
  if (!error.isEmpty())
    PhEditor::instance().warn(tr("Attachment"), error);
}

QString PhAgentModel::attachDropped(const QString &descriptor) {
  const auto items = PhDragItem::parseAll(descriptor);
  if (items.empty())
    return QStringLiteral("nothing recognizable was dropped");
  // Each one attaches on its own; the first refusal is what is said.
  QString firstError;
  for (const PhDragItem &item : items) {
    const QString error = attachDroppedItem(item);
    if (firstError.isEmpty())
      firstError = error;
  }
  return firstError;
}

QString PhAgentModel::attachDroppedItem(const PhDragItem &item) {
  if (item.kind == PhDragItem::Kind::Object)
    return QStringLiteral("a scene object goes with the message by selecting "
                          "it, not by dropping it here");

  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  const PhAsset *asset = assets.findByPath(item.path.toStdString());
  if (!asset)
    return QStringLiteral("%1 is not an asset of this project").arg(item.path);
  const std::string id =
      PhSubAsset::makeId(asset->id, item.fragment.toStdString());
  const QString name =
      item.label.isEmpty() ? QFileInfo(item.path).fileName() : item.label;
  return addAttachment(PhAgentAttachment::fromAsset(id, name.toStdString()));
}

bool PhAgentModel::clipboardHasImage() const {
  auto *clipboard = QGuiApplication::clipboard();
  return clipboard && !clipboard->image().isNull();
}

QString PhAgentModel::attachClipboardImage() {
  auto *clipboard = QGuiApplication::clipboard();
  const QImage image = clipboard ? clipboard->image() : QImage();
  if (image.isNull())
    return QStringLiteral("the clipboard holds no image");

  // Scaled to what a model reads whole, as a file attachment would be.
  constexpr int kLongestSide = 1568;
  const QImage sized =
      std::max(image.width(), image.height()) > kLongestSide
          ? image.scaled(kLongestSide, kLongestSide, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation)
          : image;
  QByteArray png;
  QBuffer buffer(&png);
  buffer.open(QIODevice::WriteOnly);
  if (!sized.save(&buffer, "PNG"))
    return QStringLiteral("could not encode the pasted image");

  PhAgentAttachment attachment;
  attachment.kind = PhAgentAttachment::Kind::Image;
  attachment.name = "pasted image";
  attachment.mimeType = "image/png";
  attachment.base64 = phBase64Encode(
      reinterpret_cast<const uint8_t *>(png.constData()), png.size());
  attachment.bytes = static_cast<size_t>(png.size());
  attachment.truncated = sized.size() != image.size();
  return addAttachment(std::move(attachment));
}

void PhAgentModel::removeAttachment(int index) {
  if (index < 0 || index >= static_cast<int>(_attachments.size()))
    return;
  _attachments.erase(_attachments.begin() + index);
  _attachmentChips.removeAt(index);
  emit attachmentsChanged();
}

void PhAgentModel::dismissSelection() {
  if (!_selection)
    return;
  _dismissedObject = selectionKey(_selection->current());
  refreshSelectionChip();
}

void PhAgentModel::openLink(const QString &link) {
  if (!link.startsWith(kObjectScheme)) {
    QDesktopServices::openUrl(QUrl(link));
    return;
  }
  if (!_selection)
    return;
  const auto resolved =
      resolveObject(link.mid(kObjectScheme.size()).toStdString());
  if (!resolved.entry)
    return;
  // A component is selected through the node that holds it.
  const PhSceneObjectDirectoryEntry *entry = resolved.entry;
  auto kind = selectionKind(entry->objectKind);
  if (!kind) {
    entry = resolved.directory->findObject(entry->parentId);
    kind = entry ? selectionKind(entry->objectKind) : std::nullopt;
  }
  if (kind)
    _selection->requestFocus(*kind, entry->id, resolved.sceneId);
  else
    _selection->selectSceneId(resolved.sceneId);
}

void PhAgentModel::copyText(const QString &text) {
  if (auto *clipboard = QGuiApplication::clipboard())
    clipboard->setText(text);
}

// --- Sign-in ---------------------------------------------------------------

QString PhAgentModel::backendDisplayName() const {
  auto provider = providerNamed(_backend);
  return provider ? QString::fromStdString(provider->displayName()) : _backend;
}

bool PhAgentModel::needsSignIn() const {
  auto provider = providerNamed(_backend);
  return provider && provider->signIn();
}

PhAgentSignIn *PhAgentModel::signInFlow() {
  if (!_signIn) {
    _signIn = new PhAgentSignIn(this);
    connect(_signIn, &PhAgentSignIn::statusChanged, this,
            [this](bool signedIn, const QString &) {
              if (_signedIn != signedIn) {
                _signedIn = signedIn;
                emit signedInChanged();
              }
              if (signedIn && _awaitingSignInCode) {
                _awaitingSignInCode = false;
                emit awaitingSignInCodeChanged();
              }
            });
    connect(_signIn, &PhAgentSignIn::codeRequested, this, [this] {
      if (!_awaitingSignInCode) {
        _awaitingSignInCode = true;
        emit awaitingSignInCodeChanged();
      }
    });
    connect(_signIn, &PhAgentSignIn::finished, this, [this] {
      if (_awaitingSignInCode) {
        _awaitingSignInCode = false;
        emit awaitingSignInCodeChanged();
      }
    });
  }
  _signIn->setProvider(_backend);
  return _signIn;
}

void PhAgentModel::checkSignIn() { signInFlow()->checkStatus(); }

void PhAgentModel::signIn() { signInFlow()->signIn(); }

void PhAgentModel::submitSignInCode(const QString &code) {
  signInFlow()->submitCode(code);
}
