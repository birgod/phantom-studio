#pragma once

#include <PhSettings.hpp>
#include <cstdint>
#include <string>
#include <vector>

// The MCP endpoint the editor hosts so external AI tools operate the live
// project over HTTP. Bound to loopback.
//
// User scope: the port is a fact about this machine (something else may already
// hold it), and the token is a credential that must never be committed. Editor
// domain: the engine's own stdio MCP needs none of it.
class PhMcpSettings : public PhSettings {
public:
  bool enabled = true;
  int port = 8765;
  std::string token;              // empty = no auth (loopback only)
  std::vector<std::string> tools; // empty = expose every tool
};
