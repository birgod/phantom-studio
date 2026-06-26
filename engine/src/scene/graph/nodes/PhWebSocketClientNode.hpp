#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// Connects to a WebSocket server (ws:// or wss://) and exchanges text messages:
// sends the "data" input (on change) and outputs the latest received message on
// "data". Runs the connection on a background thread.
class PH_API PhWebSocketClientNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebSocketClientNode();
  ~PhWebSocketClientNode() override;

  const std::string &url() const;
  void setUrl(const std::string &url);
  bool sendOnChange() const;
  void setSendOnChange(bool enable);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
