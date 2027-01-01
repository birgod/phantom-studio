#pragma once

#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// The MCP endpoint the engine hosts over HTTP, so AI tools and remote
// management operate the live project: from the editor at the desk, or a
// show's runtime from another machine.
//
// User scope: the port and the address are facts about this machine, and the
// token is a credential that must never be committed. Runtime domain: the
// runtime serves it with no editor (PhMcpServer::serveFor).
class PH_API PhMcpSettings : public PhSettings {
public:
  bool inEditor = true;   // served while the editor runs
  bool inRuntime = false; // served while the runtime runs a show
  std::string address = "127.0.0.1";
  int port = 8106;
  std::string token;              // empty = none (refused off loopback)
  std::vector<std::string> tools; // empty = every tool
  // What the runtime's endpoint lets a caller do besides look: call methods
  // (play, stop, capture) and edit (properties, commands).
  bool runtimeActions = true;
  bool runtimeEdits = false;

  // For dropdowns: where it can listen, and the tools there are.
  std::string addressOptions() const;
  std::string toolOptions() const;

  void applied() override;
};
