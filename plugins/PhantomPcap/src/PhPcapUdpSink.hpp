#pragma once

#include "PhPcapSink.hpp"

#include <cstdint>
#include <memory>
#include <string>

// Sends the UDP datagrams in a capture's frames from an ordinary socket, each
// to the port it was captured going to, at one address: this computer unless
// told otherwise. It takes no driver and no privileges, and whatever listens on
// the port cannot tell it from the sender -- except by the source address,
// which is this computer's, and by TCP and anything else that is not UDP, which
// is skipped and counted.
//
// The settings may change from any thread and apply from the next frame.
class PhPcapUdpSink : public PhPcapSink {
public:
  struct Stats {
    uint64_t sent = 0;
    uint64_t skipped = 0;   // TCP, ARP and the like
    uint64_t truncated = 0; // the capture did not keep the whole datagram
    uint64_t malformed = 0;
    uint64_t failed = 0; // the socket refused it, or the target is unknown
  };

  PhPcapUdpSink();
  ~PhPcapUdpSink() override;

  // A hostname or an address.
  std::string target() const;
  void setTarget(const std::string &host);

  // Ports to send to instead of the captured ones: "2368=12368, 2369=12369". An
  // entry that cannot be read is said so by describe() and left out.
  std::string portMap() const;
  void setPortMap(const std::string &map);

  Stats stats() const;

  void deliver(const PhPcapFrame &frame) override;
  void reset() override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
