#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "serial/PhSerial.hpp"

#include <memory>
#include <string>

class PhSerialServer;

// Source node: opens a serial device via PhSerialServer (shared across scenes)
// and outputs incoming data. "data" carries every byte that came since the last
// step, with "received" pulsing; "line" one complete newline-terminated line a
// step (CR/LF stripped), in order, with "lineReceived" pulsing. Lines that come
// faster than the graph steps wait their turn, up to a few hundred.
class PH_API PhSerialReadNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSerialReadNode();
  ~PhSerialReadNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  int baud() const;
  void setBaud(int baud);
  int dataBits() const;
  void setDataBits(int bits);
  PhSerialParity parity() const;
  void setParity(PhSerialParity parity);
  PhSerialStopBits stopBits() const;
  void setStopBits(PhSerialStopBits stopBits);
  PhSerialFlowControl flowControl() const;
  void setFlowControl(PhSerialFlowControl flow);

  // Dependency injection for testing; defaults to the engine's PhSerialServer.
  void setSerialServer(PhSerialServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
