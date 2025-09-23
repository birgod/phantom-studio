#pragma once

#include "PhServerInterface.hpp"

class PH_API PhResourceServer : public PhServerInterface {
public:
  PhResourceServer() = default;
  virtual ~PhResourceServer() = default;

  bool initialize() override;
  void finalize() override;
};
