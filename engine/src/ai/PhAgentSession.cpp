#include "ai/PhAgentSession.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhChatModel.hpp"
#include "ai/PhMcpServer.hpp"
#include "command/PhCommandServer.hpp"
#include "math/PhRandom.hpp"

#include <atomic>
#include <chrono>
#include <mutex>

namespace {
using Json = PhArchive;

constexpr size_t kTitleLength = 60;

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string titleFrom(const std::string &text) {
  std::string line = text.substr(0, text.find('\n'));
  if (line.size() <= kTitleLength)
    return line;
  // Cut before the character that would not fit whole.
  size_t cut = kTitleLength;
  while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80)
    --cut;
  return line.substr(0, cut) + "…";
}

std::string withContext(const std::string &text, const Json &context) {
  if (!context.isArray() || context.empty())
    return text;
  std::string out = text + "\n\n<editor-context>\nSelected in the editor:\n";
  for (const auto &item : context.elements()) {
    out += "- " + item.value("name", std::string()) + " (" +
           item.value("type", std::string()) +
           ") id=" + item.value("id", std::string());
    const std::string scene = item.value("scene", std::string());
    if (!scene.empty())
      out += " scene=" + scene;
    out += "\n";
  }
  return out + "</editor-context>";
}
} // namespace

struct PhAgentSession::Impl {
  mutable std::mutex mutex; // everything below except the backend's own work
  std::string id;
  std::string title;
  std::string provider;
  std::string model;
  std::shared_ptr<PhChatModel> chatModel; // set: runs on it, not on the names
  int64_t createdAt = 0;
  int64_t updatedAt = 0;
  PhAgentTranscript transcript;

  std::string systemPrompt = defaultSystemPrompt();
  bool replacesBuiltInAgent = false;
  int maxIterations = 8;
  int keptImages = 0;
  PhAgentBackend::ApprovalCallback approval;
  PhAgentTools tools;
  PhAiServer *ai = nullptr;
  PhMcpServer *mcp = nullptr;
  std::string workingDirectory;

  // The backend and whose it is. The saved state outlives the backend so a
  // loaded session resumes, and is only ever restored into the same provider.
  std::unique_ptr<PhAgentBackend> backend;
  std::string backendProvider;
  Json savedState;
  std::string savedProvider;

  std::atomic<bool> busy{false};
  std::atomic<bool> cancelled{false};

  PhAiServer *aiServer() const {
    return ai ? ai : PhEngine::instance().findSubsystem<PhAiServer>();
  }
  PhMcpServer *mcpServer() const {
    return mcp ? mcp : PhEngine::instance().findSubsystem<PhMcpServer>();
  }

  bool hasUserEntries() const {
    for (const auto &entry : transcript.entries())
      if (entry.kind == PhAgentEntry::Kind::User)
        return true;
    return false;
  }

  // What the next turn runs on: the model it was given, or the provider and
  // model it names. Null with `error` saying why.
  std::shared_ptr<PhChatModel> resolveModel(std::string &error) const {
    if (chatModel)
      return chatModel;
    PhAiServer *server = aiServer();
    if (!server) {
      error = "AI subsystem unavailable";
      return nullptr;
    }
    auto resolved = server->resolveProvider(provider);
    if (!resolved) {
      error = provider.empty() ? "no AI provider configured"
                               : "AI provider not found: " + provider;
      return nullptr;
    }
    return phChatModel(std::move(resolved), {model});
  }

  // Returns an error to show instead of running, or empty.
  std::string prepareBackend(PhAgentSession::EntryCallback const &notify) {
    std::string error;
    const std::shared_ptr<PhChatModel> chat = resolveModel(error);
    if (!chat)
      return error;
    const std::string name = chat->name();

    if (!backend || backendProvider != name) {
      PhAgentEnvironment environment;
      environment.mcp = mcpServer();
      environment.workingDirectory = workingDirectory;
      environment.maxIterations = maxIterations;
      environment.keptImages = keptImages;
      auto created = chat->createAgent(environment);
      if (!created)
        return chat->displayName() + " cannot run as an agent here";
      backend = std::move(created);
      const bool switched = !backendProvider.empty() ||
                            (!savedProvider.empty() && savedProvider != name);
      backendProvider = name;
      if (savedProvider == name && !savedState.isNull())
        backend->restoreState(savedState);
      else if (switched && hasUserEntries()) {
        const size_t index =
            transcript.addNotice("Now talking to " + chat->displayName() +
                                 ", which has not seen the messages above.");
        notify(index, transcript.entries()[index]);
      }
    }
    backend->setChatModel(chat);
    backend->setSystemPrompt(systemPrompt);
    backend->setReplacesBuiltInAgent(replacesBuiltInAgent);
    backend->setApprovalCallback(approval);
    backend->setTools(tools);
    return {};
  }
};

std::string PhAgentSession::engineToolsGuide(bool edits) {
  std::string guide =
      "The engine's tools reach the open scenes. Find them with object_call "
      "{ subsystem: \"SceneServer\", method: \"sceneInfos\" } and their "
      "objects with getObjectDirectory before working on one by id; see a "
      "scene with SceneServer.capture. Engine services (assets, plugins, "
      "physics backends, undo) are subsystems: object_describe { subsystem } "
      "shows what one offers.";
  if (edits)
    guide += " Change things with object_set, or with command_execute "
             "{ type, kwargs } (engine_list_types { base: \"Command\" } lists "
             "the commands; each can be undone). When the tools do not cover "
             "something, write Python and run it with "
             "ScriptingServer.runString.";
  return guide;
}

std::string PhAgentSession::defaultSystemPrompt() {
  return "You are an assistant embedded in Phantom Studio, a 3D/2D/node-graph "
         "editor. Use the provided tools to inspect and edit the user's open "
         "scenes. " +
         engineToolsGuide(true) +
         " When you mention an object, include its id so the user can jump "
         "to it. Keep replies short.";
}

PhAgentSession::PhAgentSession(std::string id)
    : _impl(std::make_unique<Impl>()) {
  _impl->id = id.empty() ? PhRandom::randId() : std::move(id);
  _impl->createdAt = _impl->updatedAt = nowMs();
}

PhAgentSession::~PhAgentSession() { cancel(); }

const std::string &PhAgentSession::id() const { return _impl->id; }

std::string PhAgentSession::title() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->title;
}
void PhAgentSession::setTitle(const std::string &title) {
  std::lock_guard lock(_impl->mutex);
  _impl->title = title;
}
std::string PhAgentSession::provider() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->provider;
}
void PhAgentSession::setProvider(const std::string &provider) {
  std::lock_guard lock(_impl->mutex);
  _impl->provider = provider;
}
std::string PhAgentSession::model() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}
void PhAgentSession::setModel(const std::string &model) {
  std::lock_guard lock(_impl->mutex);
  _impl->model = model;
}
void PhAgentSession::setChatModel(std::shared_ptr<PhChatModel> model) {
  std::lock_guard lock(_impl->mutex);
  _impl->chatModel = std::move(model);
}
int64_t PhAgentSession::createdAt() const { return _impl->createdAt; }
int64_t PhAgentSession::updatedAt() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->updatedAt;
}

void PhAgentSession::setSystemPrompt(const std::string &prompt) {
  std::lock_guard lock(_impl->mutex);
  _impl->systemPrompt = prompt;
}
void PhAgentSession::setReplacesBuiltInAgent(bool replaces) {
  std::lock_guard lock(_impl->mutex);
  _impl->replacesBuiltInAgent = replaces;
}
void PhAgentSession::setMaxIterations(int iterations) {
  std::lock_guard lock(_impl->mutex);
  _impl->maxIterations = iterations;
}
void PhAgentSession::setKeptImages(int count) {
  std::lock_guard lock(_impl->mutex);
  _impl->keptImages = count;
}
void PhAgentSession::setApprovalCallback(
    PhAgentBackend::ApprovalCallback callback) {
  std::lock_guard lock(_impl->mutex);
  _impl->approval = std::move(callback);
}
void PhAgentSession::setTools(PhAgentTools tools) {
  std::lock_guard lock(_impl->mutex);
  _impl->tools = std::move(tools);
}
void PhAgentSession::setServers(PhAiServer *ai, PhMcpServer *mcp) {
  std::lock_guard lock(_impl->mutex);
  _impl->ai = ai;
  _impl->mcp = mcp;
}
void PhAgentSession::setWorkingDirectory(const std::string &directory) {
  std::lock_guard lock(_impl->mutex);
  _impl->workingDirectory = directory;
}

PhAgentTranscript PhAgentSession::transcript() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->transcript;
}

bool PhAgentSession::busy() const { return _impl->busy.load(); }

bool PhAgentSession::remembersHistory() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->hasUserEntries())
    return true;
  const std::string named =
      _impl->chatModel ? _impl->chatModel->name() : _impl->provider;
  return !_impl->savedState.isNull() &&
         (named.empty() || named == _impl->savedProvider);
}

void PhAgentSession::send(const std::string &text, const Json &context,
                          const std::vector<PhAgentAttachment> &attachments,
                          const EntryCallback &callback) {
  auto notify = [&](size_t index, const PhAgentEntry &entry) {
    if (callback)
      callback(index, entry);
  };
  if (_impl->busy.exchange(true))
    return;
  _impl->cancelled.store(false);

  PhAgentBackend *backend = nullptr;
  std::vector<std::pair<size_t, PhAgentEntry>> pending;
  {
    std::lock_guard lock(_impl->mutex);
    Json described = Json::array();
    for (const auto &attachment : attachments)
      described.push(attachment.describe());
    const size_t user = _impl->transcript.addUser(
        text, context, described.empty() ? Json() : described);
    pending.emplace_back(user, _impl->transcript.entries()[user]);
    if (_impl->title.empty())
      _impl->title = titleFrom(text);
    _impl->updatedAt = nowMs();

    const std::string error =
        _impl->prepareBackend([&](size_t index, const PhAgentEntry &entry) {
          pending.emplace_back(index, entry);
        });
    if (!error.empty()) {
      PhAgentEvent event;
      event.type = PhAgentEvent::Type::Error;
      event.text = error;
      const int index = _impl->transcript.apply(event);
      pending.emplace_back(index, _impl->transcript.entries()[index]);
    } else {
      backend = _impl->backend.get();
    }
  }
  for (const auto &[index, entry] : pending)
    notify(index, entry);

  if (backend && !_impl->cancelled.load()) {
    std::vector<PhAgentAttachment> carried = attachments;
    if (!backend->acceptsDocuments()) {
      const size_t before = carried.size();
      std::erase_if(carried, [](const PhAgentAttachment &attachment) {
        return attachment.kind == PhAgentAttachment::Kind::Document;
      });
      if (carried.size() != before) {
        std::lock_guard lock(_impl->mutex);
        const size_t index = _impl->transcript.addNotice(
            "This provider cannot read attached files, so they were left out.");
        notify(index, _impl->transcript.entries()[index]);
      }
    }
    const PhAgentTurn turn{withContext(text, context), std::move(carried)};

    // One turn is one thing the person asked for, so it is one step to undo --
    // however many edits the agent made getting there. An empty group leaves
    // no trace, so a turn that only looked at the scene adds nothing.
    //
    // The history is shared: an edit the person makes in the editor while the
    // agent is working lands in this group too.
    auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
    struct GroupGuard {
      PhCommandServer *commands;
      ~GroupGuard() {
        if (commands)
          commands->endGroup();
      }
    } guard{commands};
    if (commands)
      commands->beginGroup("Agent: " + titleFrom(text));

    backend->runTurn(turn, [&](const PhAgentEvent &e) {
      PhAgentEntry entry;
      int index;
      {
        std::lock_guard lock(_impl->mutex);
        index = _impl->transcript.apply(e);
        if (index >= 0)
          entry = _impl->transcript.entries()[index];
      }
      if (index >= 0)
        notify(index, entry);
    });
  }

  pending.clear();
  {
    std::lock_guard lock(_impl->mutex);
    for (size_t index : _impl->transcript.endTurn())
      pending.emplace_back(index, _impl->transcript.entries()[index]);
    if (_impl->cancelled.load()) {
      const size_t index = _impl->transcript.addNotice("Interrupted");
      pending.emplace_back(index, _impl->transcript.entries()[index]);
    }
    if (backend) {
      _impl->savedState = backend->saveState();
      _impl->savedProvider = _impl->backendProvider;
    }
    _impl->updatedAt = nowMs();
  }
  for (const auto &[index, entry] : pending)
    notify(index, entry);
  _impl->busy.store(false);
}

void PhAgentSession::cancel() {
  if (!_impl->busy.load())
    return;
  _impl->cancelled.store(true);
  std::lock_guard lock(_impl->mutex);
  if (_impl->backend)
    _impl->backend->cancel();
}

void PhAgentSession::releaseAgent() {
  std::lock_guard lock(_impl->mutex);
  _impl->backend.reset();
  _impl->backendProvider.clear();
}

Json PhAgentSession::toJson() const {
  std::lock_guard lock(_impl->mutex);
  return Json::object(
      {{"id", _impl->id},
       {"title", _impl->title},
       {"provider", _impl->provider},
       {"model", _impl->model},
       {"createdAt", _impl->createdAt},
       {"updatedAt", _impl->updatedAt},
       {"backend", Json::object({{"provider", _impl->savedProvider},
                                 {"state", _impl->savedState}})},
       {"transcript", _impl->transcript.toJson()}});
}

std::unique_ptr<PhAgentSession> PhAgentSession::fromJson(const Json &json) {
  auto session =
      std::make_unique<PhAgentSession>(json.value("id", std::string()));
  auto &impl = *session->_impl;
  impl.title = json.value("title", std::string());
  impl.provider = json.value("provider", std::string());
  impl.model = json.value("model", std::string());
  impl.createdAt = json.value("createdAt", impl.createdAt);
  impl.updatedAt = json.value("updatedAt", impl.updatedAt);
  const Json &backend = json["backend"];
  impl.savedProvider = backend.value("provider", std::string());
  impl.savedState = backend["state"];
  impl.transcript = PhAgentTranscript::fromJson(json["transcript"]);
  return session;
}
