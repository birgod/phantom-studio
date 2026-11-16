#pragma once

#include "PhPcapPacket.hpp"
#include "PhPcapSink.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

// Keeps the UDP payloads a player plays for a graph to take, and passes the
// frames on to whichever sink sends them, if any. So a take can come back into
// a graph -- to a Serial Write or a TCP Client -- with or without going out on
// the network as well.
//
// The payloads of one step are joined: what goes back to a serial port or a
// TCP connection is a stream, which has no message boundaries to keep.
class PhPcapGraphSink : public PhPcapSink {
public:
  // Kept for the graph at most: a graph that has stopped taking does not grow
  // it without end.
  static constexpr size_t kMostKept = 16 * 1024 * 1024;

  // Where the frames go besides the graph. Null sends nothing.
  void setNext(std::shared_ptr<PhPcapSink> next);
  std::shared_ptr<PhPcapSink> next() const;

  // Everything played since the last take, in order. Empty when nothing was.
  std::string take();
  // Bytes left out because the graph had not taken for too long.
  uint64_t dropped() const;

  void deliver(const PhPcapFrame &frame) override;
  void reset() override;
  std::string describe() const override;

private:
  mutable std::mutex _mutex;
  std::shared_ptr<PhPcapSink> _next;
  PhPcapDatagramParser _parser;
  std::string _kept;
  uint64_t _dropped = 0;
};
