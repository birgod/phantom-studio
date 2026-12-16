#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhWebhookReceiverResource;

// Fires for each call a Webhook Receiver takes, one a frame so none is lost.
// Out: "event", "data" (the body as JSON: itself, a form's fields, or null),
// "body", "query" and "headers" (JSON objects), "id", "waiting" (taken, not
// out yet), "error", and "received" (exec).
//
// When the asset replies FromGraph, the caller waits for "reply" (with
// "status" and "response"), and the next call comes out once it is answered
// or the caller gave up. In a workflow (PerEvent) each call starts a run
// instead, and the run's instance of the node answers its own caller.
class PH_API PhWebhookReceiveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebhookReceiveNode();
  ~PhWebhookReceiveNode() override;

  PhRef<PhWebhookReceiverResource> webhook() const;
  void setWebhook(PhRef<PhWebhookReceiverResource> webhook);
  // Only these events; all when empty.
  const std::vector<std::string> &events() const;
  void setEvents(const std::vector<std::string> &events);

  void process() override;
  bool needsGraphTick() const override;
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  // An event's values (eventOf) on the outputs, firing nothing.
  void give(const PhVariant &event);
};
