#include "PhApiAgent.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhKnowledgeBase.hpp"
#include "PhToolCatalog.hpp"
#include <atomic>
#include <exception>
#include <stdexcept>
#include <utility>

struct PhApiAgent::Impl {
  PhAiServer &server;
  PhToolCatalog &catalog;
  std::string providerName; // empty = default
  std::string model;
  std::string systemPrompt;
  int maxIterations = 8;
  std::vector<PhAiMessage> history;
  ApprovalCallback approval;
  PhAgentTools tools;
  PhKnowledgeBase *knowledge = nullptr;
  size_t retrieveTopK = 4;
  std::atomic<bool> cancelled{false};

  Impl(PhAiServer &s, PhToolCatalog &c) : server(s), catalog(c) {}

  // Its own tools first: a name it shares with the catalog means its own.
  std::vector<PhAiToolSpec> toolSpecs() const {
    std::vector<PhAiToolSpec> specs;
    for (const auto &tool : tools.own)
      specs.push_back({tool.name, tool.description, tool.inputSchema});
    if (!tools.catalog)
      return specs;
    for (const auto &tool : catalog.listJson()) {
      const std::string name = tool.value("name", std::string());
      if (ownTool(name))
        continue;
      PhAiToolSpec spec;
      spec.name = name;
      spec.description = tool.value("description", std::string());
      spec.inputSchema = tool.value("inputSchema", nlohmann::json::object());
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

  bool isReadOnly(const std::string &name, const nlohmann::json &args) const {
    if (const auto *tool = ownTool(name))
      return tool->readOnly || (tool->readOnlyWhen && tool->readOnlyWhen(args));
    return catalog.isReadOnly(name, args);
  }

  // Throws for a tool this conversation does not have.
  nlohmann::json call(const std::string &name,
                      const nlohmann::json &args) const {
    if (const auto *tool = ownTool(name))
      return tool->handler(args);
    if (!tools.catalog)
      throw std::out_of_range("unknown tool: " + name);
    return catalog.call(name, args);
  }

  // Every tool call needs an answer in the history, or the provider rejects
  // the next request.
  void answerRemaining(const nlohmann::json &calls, size_t from,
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
void setToolResultContent(PhAiMessage &message, const nlohmann::json &result) {
  if (!result.is_object() || !result.contains("content") ||
      !result["content"].is_array()) {
    message.content = result.dump();
    return;
  }
  for (const auto &block : result["content"]) {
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

PhApiAgent::PhApiAgent(PhAiServer &server, PhToolCatalog &catalog)
    : _impl(std::make_unique<Impl>(server, catalog)) {}

PhApiAgent::~PhApiAgent() = default;

void PhApiAgent::setProvider(const std::string &name) {
  _impl->providerName = name;
}
void PhApiAgent::setModel(const std::string &model) { _impl->model = model; }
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
void PhApiAgent::setKnowledgeBase(PhKnowledgeBase *knowledge, size_t topK) {
  _impl->knowledge = knowledge;
  _impl->retrieveTopK = topK;
}

bool PhApiAgent::acceptsDocuments() const {
  PhAiProvider *provider = _impl->providerName.empty()
                               ? _impl->server.getDefaultProvider()
                               : _impl->server.getProvider(_impl->providerName);
  return provider && provider->supportsDocuments();
}

void PhApiAgent::cancel() { _impl->cancelled.store(true); }

void PhApiAgent::reset() { _impl->history.clear(); }

nlohmann::json PhApiAgent::saveState() const {
  nlohmann::json messages = nlohmann::json::array();
  for (const auto &message : _impl->history)
    messages.push_back(phAiMessageToJson(message));
  return {{"history", std::move(messages)}};
}

void PhApiAgent::restoreState(const nlohmann::json &state) {
  _impl->history.clear();
  for (const auto &message : state.value("history", nlohmann::json::array()))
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
  _impl->cancelled.store(false);

  PhAiProvider *provider = _impl->providerName.empty()
                               ? _impl->server.getDefaultProvider()
                               : _impl->server.getProvider(_impl->providerName);
  if (!provider) {
    PhAgentEvent e;
    e.type = PhAgentEvent::Type::Error;
    e.text = "no AI provider configured";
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
      nlohmann::json hitsJson = nlohmann::json::array();
      for (const auto &h : hits) {
        retrievalContext += "- " + h.text + "\n";
        hitsJson.push_back(
            {{"id", h.id}, {"text", h.text}, {"score", h.score}});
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
    PhAiRequest request;
    request.model = _impl->model;
    request.messages = _impl->history;
    request.tools = tools;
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
    if (provider->supportsStreaming()) {
      response = provider->complete(request, [&](const std::string &delta) {
        if (delta.empty() || _impl->cancelled.load())
          return;
        streamed = true;
        PhAgentEvent d;
        d.type = PhAgentEvent::Type::AssistantDelta;
        d.text = delta;
        emit(d);
      });
    } else {
      response = provider->complete(request);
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
    const nlohmann::json &calls = response.message.toolCalls;
    const bool hasCalls = calls.is_array() && !calls.empty();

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
      const auto &call = calls[i];
      const PhAgentToolUse use{
          call.value("id", std::string()), call.value("name", std::string()),
          call.value("arguments", nlohmann::json::object())};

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
        const nlohmann::json result = _impl->call(use.name, use.args);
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
