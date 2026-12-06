#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhWebhookSenderResource;

// Sends to a Webhook Sender when triggered: "body" as it is, or else "text" in
// the shape the asset's format says. It does not wait: what is sent goes in
// order on the asset's thread, sent again while the other end is away.
// Outputs: "status" and "response" (the last answer), "error", "waiting"
// (sent, not answered yet), "done" / "failed" (exec, one per outcome).
class PH_API PhWebhookSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebhookSendNode();
  ~PhWebhookSendNode() override;

  PhRef<PhWebhookSenderResource> webhook() const;
  void setWebhook(PhRef<PhWebhookSenderResource> webhook);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
