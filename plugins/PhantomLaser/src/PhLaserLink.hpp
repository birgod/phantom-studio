#pragma once

#include <core/PhDiagnostic.hpp>
#include <network/PhEndpoint.hpp>
#include "PhLaserStream.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

// What a projector is to do now.
struct PhLaserOrder {
  bool armed = false; // no light leaves it otherwise
  int rate = 20000;   // points a second
  // How often it was armed, and stopped at once: another number than before is
  // a new one of those.
  uint64_t armings = 0;
  uint64_t stops = 0;
};

// The way to a projector, on the device's thread. It is dark from the moment
// one is gone, whatever it was doing.
class PhLaserLink {
public:
  using Clock = std::chrono::steady_clock;
  using Orders = std::function<PhLaserOrder()>;

  virtual ~PhLaserLink();

  // Works until `end`, asking for its orders all the while, so that one to stop
  // is followed within milliseconds. False when there is no going on: status()
  // says why.
  virtual bool work(Clock::time_point end, const Orders &orders,
                    PhLaserStream &stream) = 0;
  // Whether the projector is there.
  virtual bool isConnected() const = 0;
  // Whether it is drawing.
  virtual bool isPlaying() const = 0;
  // What is wrong, or empty.
  const std::string &trouble() const { return _trouble; }
  virtual std::string describe() const = 0;

protected:
  std::string _trouble;
};

// No projector: it takes the points as fast as one would, and nothing comes of
// them.
std::unique_ptr<PhLaserLink> phLaserSimulatedLink();

// Listens for the projectors of a network, on the device's thread.
class PhLaserSearch {
public:
  virtual ~PhLaserSearch();
  // Until `end`.
  virtual void work(PhLaserLink::Clock::time_point end) = 0;
  // Their names, by their addresses.
  const std::map<std::string, std::string> &found() const { return _found; }

protected:
  std::map<std::string, std::string> _found;
};
