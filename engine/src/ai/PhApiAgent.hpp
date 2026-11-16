#pragma once

#include "ai/PhAgentBackend.hpp"
#include "ai/PhAiTypes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhChatModel;
class PhToolCatalog;
class PhKnowledgeBase;

// The in-engine agent: holds history and runs the model <-> tool ReAct loop
// against a PhChatModel and PhToolCatalog's tools. Headless-capable.
class PH_API PhApiAgent : public PhAgentBackend {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhApiAgent(PhToolCatalog &catalog);
  ~PhApiAgent() override;

  PhApiAgent(const PhApiAgent &) = delete;
  PhApiAgent &operator=(const PhApiAgent &) = delete;

  void setMaxIterations(int iterations);
  // Keeps only the latest `count` pictures in the history -- an agent shown a
  // camera every run would otherwise send every frame it was ever shown again
  // with each request. Older ones are replaced by a note. 0 (default) keeps
  // all.
  void setKeptImages(int count);

  // Attach a retrieval knowledge base (RAG). When set, each turn embeds the
  // user message, retrieves the top-k nearest documents, and injects them into
  // the request context. Pass nullptr to disable. The knowledge base is not
  // owned; it must outlive the agent.
  void setKnowledgeBase(PhKnowledgeBase *knowledge, size_t topK = 4);

  void setChatModel(std::shared_ptr<PhChatModel> model) override;
  void setSystemPrompt(const std::string &prompt) override;
  void setApprovalCallback(ApprovalCallback callback) override;
  void setTools(PhAgentTools tools) override;

  bool acceptsDocuments() const override;

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  // A request already on the wire finishes, but nothing it asks for runs.
  void cancel() override;
  void reset() override;

  nlohmann::json saveState() const override;
  void restoreState(const nlohmann::json &state) override;

  const std::vector<PhAiMessage> &history() const;
};
