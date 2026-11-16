#include "network/PhEndpoint.hpp"

std::string PhEndpoint::toString() const {
  if (_address.family() == PhIpAddress::Family::IPv6) {
    return "[" + _address.toString() + "]:" + std::to_string(_port);
  }
  return _address.toString() + ":" + std::to_string(_port);
}
