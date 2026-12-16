#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>
#include <string>

class PhKnowledgeBaseResource;

// Adds a text, or a file read as a document, to a knowledge base as the
// pieces of `source`, in place of what that source had: a mail kept to be
// asked about, a page a workflow fetched. Cut and embedded as the asset cuts
// its own sources, off the graph thread. In: "trigger" (exec), "text",
// "file", "source". Out: "count" (pieces), "error", "done" and "failed".
class PH_API PhAddKnowledgeNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAddKnowledgeNode();
  ~PhAddKnowledgeNode() override;

  PhRef<PhKnowledgeBaseResource> knowledgeBase() const;
  void setKnowledgeBase(PhRef<PhKnowledgeBaseResource> knowledgeBase);

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
