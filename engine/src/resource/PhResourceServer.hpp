#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhResourceServer : public PhServerInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResourceServer();
  ~PhResourceServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhResourceServer(const PhResourceServer &) = delete;
  PhResourceServer &operator=(const PhResourceServer &) = delete;
  PhResourceServer(PhResourceServer &&) = delete;
  PhResourceServer &operator=(PhResourceServer &&) = delete;

  bool initialize() override;
  void finalize() override;
};
