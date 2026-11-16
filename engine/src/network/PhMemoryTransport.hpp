#pragma once

#include "network/PhRpcTransport.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <utility>

// In-process transport. createPair() returns two ends wired together, for
// in-process JSON-RPC and deterministic testing.
class PH_API PhMemoryTransport : public PhRpcTransport {
public:
  using Pair = std::pair<std::unique_ptr<PhMemoryTransport>,
                         std::unique_ptr<PhMemoryTransport>>;
  static Pair createPair();

  ~PhMemoryTransport() override;

  bool send(const std::string &message) override;
  bool receive(std::string &message) override;
  void close() override;

private:
  struct Channel;
  PhMemoryTransport(std::shared_ptr<Channel> in, std::shared_ptr<Channel> out);

  std::shared_ptr<Channel> _in;  // this end reads here
  std::shared_ptr<Channel> _out; // this end writes here
};
