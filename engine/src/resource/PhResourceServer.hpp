#pragma once

#include "PhObject.hpp"
#include "PhServerInterface.hpp"

class PH_API PhResourceServer : public PhServerInterface, public PhObject {
public:
  PhResourceServer() = default;
  virtual ~PhResourceServer() = default;

  bool initialize() override;
  void finalize() override;
};
