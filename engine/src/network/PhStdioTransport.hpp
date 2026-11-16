#pragma once

#include "network/PhRpcTransport.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Newline-delimited JSON over file descriptors (default stdin/stdout). Matches
// the MCP stdio transport: one JSON message per line, no embedded newlines.
class PH_API PhStdioTransport : public PhRpcTransport {
public:
  PhStdioTransport(); // stdin / stdout
  PhStdioTransport(int readFd, int writeFd);
  ~PhStdioTransport() override;

  bool send(const std::string &message) override;
  bool receive(std::string &message) override;
  void close() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
