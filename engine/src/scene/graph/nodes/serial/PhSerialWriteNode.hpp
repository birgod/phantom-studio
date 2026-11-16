#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "serial/PhSerial.hpp"

#include <memory>
#include <string>

class PhSerialServer;

// Sink node: on "trigger", writes the "data" input to a serial device via
// PhSerialServer. The port must be open (opened by a PhSerialReadNode on the
// same path, or by this node's own config if no reader is present).
// "appendNewline" terminates each write with '\n' for line-oriented devices.
class PH_API PhSerialWriteNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSerialWriteNode();
  ~PhSerialWriteNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  int baud() const;
  void setBaud(int baud);
  bool appendNewline() const;
  void setAppendNewline(bool append);

  void setSerialServer(PhSerialServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void publishResult();
};
