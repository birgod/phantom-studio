#include "PhAgentSession.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhKnowledgeBase.hpp"
#include "PhToolCatalog.hpp"
#include <exception>
#include <utility>

struct PhAgentSession::Impl {
  PhAiServer &server;
  PhToolCatalog &catalog;
  std::string providerName; // empty = default
  std::string model;
  std::string systemPrompt;
  int maxIterations = 8;
  std::vector<PhAiMessage> history;
  ApprovalCallback approval;
  PhKnowledgeBase *knowledge = nullptr;
  size_t retrieveTopK = 4;

  Impl(PhAiServer &s, PhToolCatalog &c) : server(s), catalog(c) {}

  std::vector<PhAiToolSpec> toolSpecs() const {
    std::vector<PhAiToolSpec> specs;
    for (const auto &tool : catalog.listJson()) {
      PhAiToolSpec spec;
      spec.name = tool.value("name", std::string());
      spec.description = tool.value("description", std::string());
      spec.inputSchema = tool.value("inputSchema", nlohmann::json::object());
      specs.push_back(std::move(spec));
    }
    return specs;
  }
};

bool PhAgentSession::isReadOnlyTool(const std::string &toolName) {
  return toolName == "scene_list" || toolName == "scene_objects" ||
         toolName == "object_get" || toolName == "object_get_many" ||
         toolName == "object_describe" || toolName == "engine_list_types" ||
         toolName == "engine_describe_type";
}

PhAgentSession::PhAgentSession(PhAiServer &server, PhToolCatalog &catalog)
    : _impl(std::make_unique<Impl>(server, catalog)) {}

PhAgentSession::~PhAgentSession() = default;

void PhAgentSession::setProvider(const std::string &name) {
  _impl->providerName = name;
}
void PhAgentSession::setModel(const std::string &model) {
  _impl->model = model;
}
void PhAgentSession::setSystemPrompt(const std::string &prompt) {
  _impl->systemPrompt = prompt;
}
void PhAgentSession::setMaxIterations(int iterations) {
  if (iterations > 0)
    _impl->maxIterations = iterations;
}
void PhAgentSession::setApprovalCallback(ApprovalCallback callback) {
  _impl->approval = std::move(callback);
}
void PhAgentSession::setKnowledgeBase(PhKnowledgeBase *knowledge, size_t topK) {
  _impl->knowledge = knowledge;
  _impl->retrieveTopK = topK;
}

void PhAgentSession::clear() { _impl->history.clear(); }

const std::vector<PhAiMessage> &PhAgentSession::history() const {
  return _impl->history;
}

void PhAgentSession::runTurn(const std::string &userMessage,
                             const EventCallback &callback) {
  auto emit = [&](PhAgentEvent event) {
    if (callback)
      callback(event);
  };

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

  _impl->history.push_back({PhAiRole::User, userMessage});

  // RAG: retrieve context for this user message once, up front, and inject it
  // into every iteration's system prompt. Retrieval failures are non-fatal.
  std::string retrievalContext;
  if (_impl->knowledge && _impl->retrieveTopK > 0) {
    const std::vector<PhVectorMatch> hits =
        _impl->knowledge->retrieve(userMessage, _impl->retrieveTopK);
    if (!hits.empty()) {
      retrievalContext = "Relevant context from the knowledge base. Use it when "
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

  for (int iter = 0; iter < _impl->maxIterations; ++iter) {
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
        if (delta.empty())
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
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::Error;
      e.text = response.errorMessage.empty() ? "request failed"
                                             : response.errorMessage;
      emit(e);
      return;
    }

    _impl->history.push_back(response.message);

    // Deltas already carried the text while streaming; only emit a whole
    // AssistantText message when nothing was streamed.
    if (!streamed && !response.message.content.empty()) {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::AssistantText;
      e.text = response.message.content;
      emit(e);
    }

    const nlohmann::json &calls = response.message.toolCalls;
    if (!calls.is_array() || calls.empty()) {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::Done;
      emit(e);
      return;
    }

    for (const auto &call : calls) {
      const std::string name = call.value("name", std::string());
      const nlohmann::json args =
          call.value("arguments", nlohmann::json::object());
      const std::string id = call.value("id", std::string());

      PhAgentEvent callEvent;
      callEvent.type = PhAgentEvent::Type::ToolCall;
      callEvent.toolName = name;
      callEvent.toolArgs = args;
      emit(callEvent);

      PhAiMessage toolResult;
      toolResult.role = PhAiRole::Tool;
      toolResult.toolCallId = id;

      PhAgentEvent resultEvent;
      resultEvent.type = PhAgentEvent::Type::ToolResult;
      resultEvent.toolName = name;

      // Gate mutating tools behind user approval.
      if (_impl->approval && !isReadOnlyTool(name) &&
          !_impl->approval(name, args)) {
        toolResult.content = "error: rejected by user";
        resultEvent.toolResult = "rejected by user";
        resultEvent.toolError = true;
        emit(resultEvent);
        _impl->history.push_back(std::move(toolResult));
        continue;
      }

      try {
        const nlohmann::json result = _impl->catalog.call(name, args);
        toolResult.content = result.dump();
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
