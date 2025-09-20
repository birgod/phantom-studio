#pragma once

#include "PhServer.hpp"

class PhGraphicsServer : public PhServer {
  PH_CLASS(PhGraphicsServer, PhServer)
public:
  PH_METHOD_OVERRIDE(bool, initialize)
  PH_METHOD_OVERRIDE(void, finalize)

  PH_METHOD(void, render)
};
