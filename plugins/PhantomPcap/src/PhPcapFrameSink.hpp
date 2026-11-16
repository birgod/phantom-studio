#pragma once

#include "PhPcapSink.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct PhPcapApi;

// Puts a capture's UDP frames onto a network interface as frames, for equipment
// that the socket's way of sending will not do for: one that looks at who sent
// it, or at a MAC address.
//
// This reaches a real network, so nothing goes unless it is armed, and arming
// is for the moment rather than a setting: until then every frame is worked out
// and counted and not sent, which also shows what would have happened. Rules
// that cannot be read stop it altogether, since a frame sent without them is
// exactly the one they were written to prevent. Only UDP goes, and not DHCP:
// replaying ARP or DHCP answers other computers' questions wrongly, and a
// replayed TCP segment can reset a connection that is really in use.
//
// The settings may change from any thread and apply from the next frame.
class PhPcapFrameSink : public PhPcapSink {
public:
  struct Stats {
    uint64_t sent = 0;
    uint64_t rehearsed = 0;    // would have been sent, if armed
    uint64_t skipped = 0;      // not UDP, or DHCP
    uint64_t wrongVersion = 0; // an address was given of the other IP version
    uint64_t truncated = 0;    // the capture did not keep all of it
    uint64_t malformed = 0;
    uint64_t wrongLink = 0; // the file is of another link type than the card
    uint64_t blocked = 0;   // the rules could not be read
    uint64_t failed = 0;    // the driver would not, or it is not open
  };

  PhPcapFrameSink();
  ~PhPcapFrameSink() override;

  std::string device() const;
  void setDevice(const std::string &device);

  // Whether frames really go. Taking effect at once, from any thread.
  bool armed() const;
  void setArmed(bool armed);

  // What to change on the way: see PhPcapRewriter.hpp. Empty leaves it as
  // recorded.
  std::string destinationMac() const;
  void setDestinationMac(const std::string &mac);
  std::string sourceMac() const;
  void setSourceMac(const std::string &mac);
  std::string destinationIp() const;
  void setDestinationIp(const std::string &address);
  std::string sourceIp() const;
  void setSourceIp(const std::string &address);
  std::string portMap() const;
  void setPortMap(const std::string &map);

  Stats stats() const;

  // Lets go of the interface. With nothing delivering any more.
  void close();

  // Testing: a capturing half other than the real one.
  void setApi(const PhPcapApi *api);

  void deliver(const PhPcapFrame &frame) override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
