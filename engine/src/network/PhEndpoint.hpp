#pragma once

#include "network/PhIpAddress.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <utility>

// An IP address paired with a port number.
class PH_API PhEndpoint {
public:
  PhEndpoint() = default;
  PhEndpoint(PhIpAddress address, uint16_t port)
      : _address(std::move(address)), _port(port) {}

  const PhIpAddress &address() const { return _address; }
  uint16_t port() const { return _port; }
  void setAddress(PhIpAddress address) { _address = std::move(address); }
  void setPort(uint16_t port) { _port = port; }

  bool isValid() const { return _address.isValid(); }
  std::string toString() const;

private:
  PhIpAddress _address;
  uint16_t _port = 0;
};
