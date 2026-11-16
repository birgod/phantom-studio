#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhConsoleSession;

class PH_API PhConsoleServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhConsoleServer();
  ~PhConsoleServer() override;

  PhConsoleServer(const PhConsoleServer &) = delete;
  PhConsoleServer &operator=(const PhConsoleServer &) = delete;
  PhConsoleServer(PhConsoleServer &&) = delete;
  PhConsoleServer &operator=(PhConsoleServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  std::shared_ptr<PhConsoleSession> createSession(const std::string &id);
  std::shared_ptr<PhConsoleSession> getSession(const std::string &id) const;
  void closeSession(const std::string &id);
  void closeAllSessions();
  std::vector<std::string> sessionIds() const;
};
