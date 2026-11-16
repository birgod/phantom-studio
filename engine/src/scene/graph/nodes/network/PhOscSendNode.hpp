#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Sends an OSC message over UDP: to `host`:`port`, at `address`. The arguments
// are `arguments` (words, as Max and TouchOSC take them: 1 0.5 true "a b") when
// it is set, else `value` alone. Sent on a `send` pulse, and -- with
// `sendOnChange`, the default -- whenever the value or the arguments change.
class PH_API PhOscSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void send();

public:
  PhOscSendNode();
  ~PhOscSendNode() override;

  const std::string &host() const;
  void setHost(const std::string &host);
  int port() const;
  void setPort(int port);
  const std::string &address() const;
  void setAddress(const std::string &address);
  bool sendOnChange() const;
  void setSendOnChange(bool send);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
