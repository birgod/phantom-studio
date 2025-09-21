#pragma once

#include "PhServer.hpp"

class PhResourceServer : public PhServer {
  PH_CLASS(PhResourceServer, PhServer)

public:
  PhResourceServer();
  ~PhResourceServer();

  // PhServer interface
  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);
};
