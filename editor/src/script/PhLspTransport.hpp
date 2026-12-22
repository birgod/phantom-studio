#pragma once

#include <network/PhRpcTransport.hpp>
#include <os/PhProcess.hpp>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

// LSP framing over a language server's stdio.
//
// This is the *only* thing LSP adds to plain JSON-RPC: every message is
// preceded by "Content-Length: N\r\n\r\n". Everything above it -- requests,
// responses, notifications, the reader loop -- is PhJsonRpcPeer, the same one
// the MCP server runs on.
class PhLspTransport : public PhRpcTransport {
public:
  PhLspTransport();
  ~PhLspTransport() override;

  // Start the server process. False when it could not be spawned, which is the
  // normal case on a machine with no language server installed.
  bool start(const std::string &program, const std::vector<std::string> &args,
             const std::string &workingDirectory = {});

  bool isRunning() const;
  // The last line that was not an LSP header. The server's stderr shares the
  // pipe, so this is where a server that exits at once says why.
  std::string lastStrayOutput() const;

  bool send(const std::string &message) override;
  bool receive(std::string &message) override;
  void close() override;

private:
  std::unique_ptr<PhProcess> _process;
  // The editor asks and tells from its threads while the reader answers the
  // server: two messages written at once would mix.
  std::mutex _sendMutex;
  mutable std::mutex _strayMutex;
  std::string _strayOutput;
};
