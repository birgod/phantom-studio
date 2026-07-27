#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhSerial.hpp"
#include <memory>
#include <string>

class PhSerialServer;

// Source node: opens a serial device via PhSerialServer (shared across scenes)
// and outputs incoming data. "data" carries the latest raw chunk (bytes);
// "line" carries the latest complete newline-terminated line (CR/LF stripped).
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
