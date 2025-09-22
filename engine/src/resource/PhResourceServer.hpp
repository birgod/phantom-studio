#pragma once

#include "PhServerInterface.hpp"

class PH_API PhResourceServer : public PhServerInterface {
  PH_CLASS(PhResourceServer, PhServerInterface)

public:
  PhResourceServer() = default;
  virtual ~PhResourceServer() = default;

  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);
};
