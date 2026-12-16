#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhWebPageResource;

// Fires for each message of a chat: someone at the Web Page `page` serves as
// a chat, the editor's Chat panel, or a program (ask). Out: "message",
// "session" (the conversation's id, for Conversation Memory's key), "error",
// and "received" (exec). The sender waits for "reply" with "answer".
//
// In a workflow (PerEvent) each message is a run of its own, all at once, and
// the run's instance answers its own sender; a run that ends without a reply
// answers with why.
class PH_API PhChatTriggerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhChatTriggerNode();
  ~PhChatTriggerNode() override;

  PhRef<PhWebPageResource> page() const;
  void setPage(PhRef<PhWebPageResource> page);
  const std::string &title() const;
  void setTitle(const std::string &title);
  const std::string &greeting() const;
  void setGreeting(const std::string &greeting);

  // Says `message` in `session` as someone at the page would: the editor's
  // Chat panel and the MCP tools. An id to read the answer by. Graph thread.
  std::string ask(const std::string &message, const std::string &session);
  // {state: waiting / answered / failed, answer, error}; the last hundred
  // asked are kept. Graph thread.
  PhVariant answerOf(const std::string &id) const;

  void process() override;
  bool needsGraphTick() const override;
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void give(const PhVariant &event);
};
