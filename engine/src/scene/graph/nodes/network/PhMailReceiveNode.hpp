#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhMailboxResource;

// Fires for each message a Mailbox takes, one a frame so none is lost.
// Out: "from" (its address), "subject", "text", "data" (the whole as JSON),
// "attachments" (JSON: name, contentType, size, path when saved), "image"
// (the first image attached), "authenticated", "waiting", "error" and
// "received" (exec). In a workflow (PerEvent) each message starts a run.
class PH_API PhMailReceiveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMailReceiveNode();
  ~PhMailReceiveNode() override;

  PhRef<PhMailboxResource> mailbox() const;
  void setMailbox(PhRef<PhMailboxResource> mailbox);
  // Only from these senders ("*@example.com"); all when empty.
  const std::vector<std::string> &from() const;
  void setFrom(const std::vector<std::string> &from);
  // Only subjects with this in them, any case; all when empty.
  const std::string &subjectContains() const;
  void setSubjectContains(const std::string &text);

  void process() override;
  bool needsGraphTick() const override;
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void give(const PhVariant &event, std::shared_ptr<PhImage> image);
};
