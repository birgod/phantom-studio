#include "ai/PhApiAgent.hpp"

#include "ai/PhChatModel.hpp"
#include "ai/PhKnowledgeBase.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhCallerStop.hpp"
#include "network/PhReflectionRpc.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <utility>

struct PhApiAgent::Impl {
  PhToolCatalog &catalog;
  std::shared_ptr<PhChatModel> model;
  std::string systemPrompt;
  int maxIterations = 8;
  int keptImages = 0;
  std::vector<PhAiMessage> history;
  ApprovalCallback approval;
  PhAgentTools tools;
  PhKnowledgeBase *knowledge = nullptr;
  size_t retrieveTopK = 4;
  std::atomic<bool> cancelled{false};
  // A new one each turn; cancel() asks it, which ends the model's request.
  std::mutex stopMutex;
  std::stop_source stop;

  explicit Impl(PhToolCatalog &c) : catalog(c) {}

  // Its own tools first: a name it shares with the catalog means its own.
  std::vector<PhAiToolSpec> toolSpecs() const {
    std::vector<PhAiToolSpec> specs;
    for (const auto &tool : tools.own)
      specs.push_back({tool.name, tool.description, tool.inputSchema});
    if (!tools.catalog)
      return specs;
    const PhArchive listed = catalog.listJson();
    for (const auto &tool : listed.elements()) {
      const std::string name = tool.value("name", std::string());
      if (ownTool(name))
        continue;
      PhAiToolSpec spec;
      spec.name = name;
      spec.description = tool.value("description", std::string());
      spec.inputSchema = tool["inputSchema"].isObject() ? tool["inputSchema"]
                                                        : PhArchive::object();
      specs.push_back(std::move(spec));
    }
    return specs;
  }

  const PhToolCatalog::Tool *ownTool(const std::string &name) const {
    for (const auto &tool : tools.own)
      if (tool.name == name)
        return &tool;
    return nullptr;
  }

  bool isReadOnly(const std::string &name, const PhArchive &args) const {
    if (const auto *tool = ownTool(name))
      return tool->readOnly || (tool->readOnlyWhen && tool->readOnlyWhen(args));
    return catalog.isReadOnly(name, args);
  }

  // Throws for a tool this conversation does not have.
  PhArchive call(const std::string &name, const PhArchive &args) const {
    if (const auto *tool = ownTool(name))
      return tool->handler(args);
    if (!tools.catalog)
      throw std::out_of_range("unknown tool: " + name);
    // The turn's own thread runs this, and a project closing ends the turn and
    // waits for that thread.
    if (name == "object_call" && PhReflectionRpc::isProjectCall(args))
      throw std::runtime_error("a conversation belongs to the project it is in "
                               "and cannot open, close or make one: ask the "
                               "person to");
    const PhCallerStop called(stop.get_token());
    return catalog.call(name, args);
  }

  // Pictures past the latest keptImages leave the history, newest kept, and
  // the message they were in says so. The latest message with pictures keeps
  // them all: they are what it is being shown now.
  void forgetOldImages() {
    if (keptImages <= 0)
      return;
    size_t kept = 0;
    const size_t limit = static_cast<size_t>(keptImages);
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
      std::vector<PhAiImage> &images = it->images;
      if (images.empty())
        continue;
      const size_t room = kept == 0      ? images.size()
                          : kept < limit ? limit - kept
                                         : 0;
      if (images.size() <= room) {
        kept += images.size();
        continue;
      }
      const size_t dropped = images.size() - room;
      images.erase(images.begin(),
                   images.begin() + static_cast<std::ptrdiff_t>(dropped));
      kept += room;
      it->content += (it->content.empty() ? "" : "\n") + std::string("[") +
                     std::to_string(dropped) +
                     (dropped == 1 ? " earlier picture" : " earlier pictures") +
                     " no longer kept]";
    }
  }

  // Every tool call needs an answer in the history, or the provider rejects
  // the next request.
  void answerRemaining(const PhArchive &calls, size_t from,
                       const std::string &reason) {
    for (size_t i = from; i < calls.size(); ++i) {
      PhAiMessage result;
      result.role = PhAiRole::Tool;
      result.toolCallId = calls[i].value("id", std::string());
      result.content = "error: " + reason;
      history.push_back(std::move(result));
    }
  }
};

namespace {
// A tool that answers in MCP content blocks (an image it rendered, say) hands
// the provider its text as text and its images as images; anything else is
// its JSON.
void setToolResultContent(PhAiMessage &message, const PhArchive &result) {
  if (!result.isObject() || !result["content"].isArray()) {
    message.content = result.toJson();
    return;
  }
  for (const auto &block : result["content"].elements()) {
    const std::string type = block.value("type", std::string());
    if (type == "image")
      message.images.push_back({block.value("mimeType", std::string()),
                                block.value("data", std::string())});
    else if (type == "text") {
      if (!message.content.empty())
        message.content += "\n";
      message.content += block.value("text", std::string());
    }
  }
}
} // namespace

PhApiAgent::PhApiAgent(PhToolCatalog &catalog)
    : _impl(std::make_unique<Impl>(catalog)) {}

PhApiAgent::~PhApiAgent() = default;

void PhApiAgent::setChatModel(std::shared_ptr<PhChatModel> model) {
  _impl->model = std::move(model);
}
void PhApiAgent::setSystemPrompt(const std::string &prompt) {
  _impl->systemPrompt = prompt;
}
void PhApiAgent::setMaxIterations(int iterations) {
  if (iterations > 0)
    _impl->maxIterations = iterations;
}
void PhApiAgent::setApprovalCallback(ApprovalCallback callback) {
  _impl->approval = std::move(callback);
}
void PhApiAgent::setTools(PhAgentTools tools) {
  _impl->tools = std::move(tools);
}
void PhApiAgent::setKeptImages(int count) {
  _impl->keptImages = std::max(0, count);
}
void PhApiAgent::setKnowledgeBase(PhKnowledgeBase *knowledge, size_t topK) {
  _impl->knowledge = knowledge;
  _impl->retrieveTopK = topK;
}

bool PhApiAgent::acceptsDocuments() const {
  return _impl->model && _impl->model->supportsDocuments();
}

void PhApiAgent::cancel() {
  std::lock_guard lock(_impl->stopMutex);
  _impl->cancelled.store(true);
  _impl->stop.request_stop();
}

void PhApiAgent::reset() { _impl->history.clear(); }

PhArchive PhApiAgent::saveState() const {
  PhArchive messages = PhArchive::array();
  for (const auto &message : _impl->history)
    messages.push(phAiMessageToJson(message));
  return PhArchive::object({{"history", std::move(messages)}});
}

void PhApiAgent::restoreState(const PhArchive &state) {
  _impl->history.clear();
  const PhArchive &messages = state["history"];
  if (!messages.isArray())
    return;
  for (const auto &message : messages.elements())
    _impl->history.push_back(phAiMessageFromJson(message));
}

const std::vector<PhAiMessage> &PhApiAgent::history() const {
  return _impl->history;
}

void PhApiAgent::runTurn(const PhAgentTurn &turn,
                         const EventCallback &callback) {
  const std::string userMessage =
      turn.message + phAgentAttachmentsAsText(turn.attachments);
  auto emit = [&](PhAgentEvent event) {
    if (callback)
      callback(event);
  };
  std::stop_token stop;
  {
    std::lock_guard lock(_impl->stopMutex);
    _impl->cancelled.store(false);
    _impl->stop = std::stop_source();
    stop = _impl->stop.get_token();
  }

  const std::shared_ptr<PhChatModel> model = _impl->model;
  if (!model) {
    PhAgentEvent e;
    e.type = PhAgentEvent::Type::Error;
    e.text = "no model to run";
    emit(e);
    return;
  }

  PhAiMessage user{PhAiRole::User, userMessage};
  for (const auto &attachment : turn.attachments) {
    if (attachment.kind == PhAgentAttachment::Kind::Image)
      user.images.push_back({attachment.mimeType, attachment.base64});
    else if (attachment.kind == PhAgentAttachment::Kind::Document)
      user.documents.push_back(
          {attachment.mimeType, attachment.base64, attachment.name});
  }
  _impl->history.push_back(std::move(user));

  // RAG: retrieve context for this user message once, up front, and inject it
  // into every iteration's system prompt. Retrieval failures are non-fatal.
  std::string retrievalContext;
  if (_impl->knowledge && _impl->retrieveTopK > 0) {
    const std::vector<PhVectorMatch> hits =
        _impl->knowledge->retrieve(turn.message, _impl->retrieveTopK);
    if (!hits.empty()) {
      retrievalContext =
          "Relevant context from the knowledge base. Use it when "
          "it helps answer the user; ignore it otherwise.\n";
      PhArchive hitsJson = PhArchive::array();
      for (const auto &h : hits) {
        retrievalContext += "- " + h.text + "\n";
        hitsJson.push(PhArchive::object(
            {{"id", h.id}, {"text", h.text}, {"score", h.score}}));
      }
      PhAgentEvent r;
      r.type = PhAgentEvent::Type::Retrieval;
      r.text = retrievalContext;
      r.toolResult = std::move(hitsJson);
      emit(r);
    }
  }

  const auto tools = _impl->toolSpecs();
  int outputTokens = 0;
  auto finish = [&](int contextTokens) {
    PhAgentEvent usage;
    usage.type = PhAgentEvent::Type::Usage;
    usage.contextTokens = contextTokens;
    usage.outputTokens = outputTokens;
    emit(usage);
    PhAgentEvent done;
    done.type = PhAgentEvent::Type::Done;
    emit(done);
  };

  for (int iter = 0; iter < _impl->maxIterations; ++iter) {
    if (_impl->cancelled.load())
      return;
    _impl->forgetOldImages();
    PhAiRequest request;
    request.messages = _impl->history;
    request.tools = tools;
    request.stop = stop;
    std::string system = _impl->systemPrompt;
    if (!retrievalContext.empty()) {
      if (!system.empty())
        system += "\n\n";
      system += retrievalContext;
    }
    if (!system.empty())
      request.messages.insert(request.messages.begin(),
                              {PhAiRole::System, system});

    bool streamed = false;
    PhAiResponse response;
    if (model->supportsStreaming()) {
      response = model->complete(request, [&](const std::string &delta) {
        if (delta.empty() || _impl->cancelled.load())
          return;
        streamed = true;
        PhAgentEvent d;
        d.type = PhAgentEvent::Type::AssistantDelta;
        d.text = delta;
        emit(d);
      });
    } else {
      response = model->complete(request);
    }

    if (!response.ok) {
      if (_impl->cancelled.load())
        return;
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::Error;
      e.text = response.errorMessage.empty() ? "request failed"
                                             : response.errorMessage;
      emit(e);
      return;
    }

    outputTokens += response.completionTokens;
    _impl->history.push_back(response.message);
    const PhArchive &calls = response.message.toolCalls;
    const bool hasCalls = calls.isArray() && !calls.empty();

    if (_impl->cancelled.load()) {
      if (hasCalls)
        _impl->answerRemaining(calls, 0, "cancelled by user");
      return;
    }

    // Deltas already carried the text while streaming; only emit a whole
    // AssistantText message when nothing was streamed.
    if (!streamed && !response.message.content.empty()) {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::AssistantText;
      e.text = response.message.content;
      emit(e);
    }

    if (!hasCalls) {
      finish(response.promptTokens);
      return;
    }

    for (size_t i = 0; i < calls.size(); ++i) {
      if (_impl->cancelled.load()) {
        _impl->answerRemaining(calls, i, "cancelled by user");
        return;
      }
      const PhArchive &call = std::as_const(calls)[i];
      const PhArchive &arguments = call["arguments"];
      const PhAgentToolUse use{
          call.value("id", std::string()), call.value("name", std::string()),
          arguments.isNull() ? PhArchive::object() : arguments};

      PhAgentEvent callEvent;
      callEvent.type = PhAgentEvent::Type::ToolCall;
      callEvent.toolId = use.id;
      callEvent.toolName = use.name;
      callEvent.toolArgs = use.args;
      emit(callEvent);

      PhAiMessage toolResult;
      toolResult.role = PhAiRole::Tool;
      toolResult.toolCallId = use.id;

      PhAgentEvent resultEvent;
      resultEvent.type = PhAgentEvent::Type::ToolResult;
      resultEvent.toolId = use.id;
      resultEvent.toolName = use.name;

      if (_impl->approval && !_impl->isReadOnly(use.name, use.args) &&
          !_impl->approval(use)) {
        toolResult.content = "error: rejected by user";
        resultEvent.toolResult = "rejected by user";
        resultEvent.toolError = true;
        emit(resultEvent);
        _impl->history.push_back(std::move(toolResult));
        continue;
      }

      try {
        const PhArchive result = _impl->call(use.name, use.args);
        setToolResultContent(toolResult, result);
        resultEvent.toolResult = result;
      } catch (const std::exception &e) {
        toolResult.content = std::string("error: ") + e.what();
        resultEvent.toolResult = e.what();
        resultEvent.toolError = true;
      }
      emit(resultEvent);
      _impl->history.push_back(std::move(toolResult));
    }
  }

  PhAgentEvent e;
  e.type = PhAgentEvent::Type::Error;
  e.text = "agent stopped: reached max iterations";
  emit(e);
}
