#pragma once

#include "core/PhObject.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhGraphPort;

// A directed link from an output port to an input port. Endpoints are tracked
// by weak reference and serialized as stable port ids.
class PH_API PhGraphConnection : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphConnection();
  PhGraphConnection(PhGraphPort *from, PhGraphPort *to);
  ~PhGraphConnection() override;

  PhGraphConnection(const PhGraphConnection &) = delete;
  PhGraphConnection &operator=(const PhGraphConnection &) = delete;
  PhGraphConnection(PhGraphConnection &&) = delete;
  PhGraphConnection &operator=(PhGraphConnection &&) = delete;

  PhGraphPort *fromPort() const;
  PhGraphPort *toPort() const;
  void setFromPort(PhGraphPort *port);
  void setToPort(PhGraphPort *port);

  // Serialized endpoints (port ids). Valid even if the port is gone.
  std::string fromPortId() const;
  std::string toPortId() const;
  void setFromPortId(const std::string &id);
  void setToPortId(const std::string &id);

  bool isValid() const;
};
