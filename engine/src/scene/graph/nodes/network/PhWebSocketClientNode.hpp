#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Connects to a WebSocket server (ws:// or wss://) and exchanges text messages:
// sends the "data" input when executed and outputs the latest received message
// on "data". Runs the connection on a background thread.
class PH_API PhWebSocketClientNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebSocketClientNode();
  ~PhWebSocketClientNode() override;

  const std::string &url() const;
  void setUrl(const std::string &url);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void publishSendResult();
};
