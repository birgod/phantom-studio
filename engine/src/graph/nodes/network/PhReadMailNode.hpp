#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

// A mail as it travels (MIME, what a service such as SendGrid's Inbound
// Parse posts to a webhook) read into the JSON a Mail Receive gives.
// In: "raw". Out: "from", "subject", "text", "data".
class PH_API PhReadMailNode : public PhGraphNode {
public:
  PhReadMailNode();

  void process() override;
};
