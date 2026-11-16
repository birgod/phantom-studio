#pragma once

#include "PhPcapCapture.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct PhPcapApi;

class PhNetworkServer;

// One recording at a time, to a file, on a thread of its own: opening an
// interface can take a moment and writing out what is queued another, and
// whoever asks is usually stepping a scene.
//
// What it records is one of three things. What crosses a network interface,
// which takes Npcap on Windows. What the engine itself receives on UDP ports,
// through its network server, which takes nothing and sees exactly what the
// scene sees: though not what an SDK receives on a socket of its own. Or
// messages handed to it, which takes nothing either. The last two have no
// frames to keep, so they are given some (PhPcapUdpFrame.hpp), and every take
// comes out as an ordinary capture.
//
// A take is never written over: when the file exists, the next free number goes
// after its name (take.pcap, take-001.pcap).
class PhPcapRecorder {
public:
  enum class Source {
    Interface,
    EngineUdp,
    Messages,
  };

  struct Settings : PhPcapCapture::Settings {
    std::string path; // project:// and the other roots work
    Source source = Source::Interface;
    std::string ports; // for EngineUdp: "9000, 6454"
  };

  enum class State {
    Idle,
    Starting, // opening the interface
    Recording,
    Finishing, // taking what is left and writing it out
  };

  PhPcapRecorder();
  ~PhPcapRecorder();

  PhPcapRecorder(const PhPcapRecorder &) = delete;
  PhPcapRecorder &operator=(const PhPcapRecorder &) = delete;

  // Return at once, except that a start waits for a take still finishing.
  void start(const Settings &settings);
  void stop();
  // Stops and waits until the file is written and the thread is gone.
  void close();

  // A message into the current take, as a datagram on UDP port `channel`,
  // stamped now. False when it did not go in: not recording, or more than a
  // datagram can hold, which is also counted. From any thread. A take started
  // with no interface to open is recording from the moment start() returns, so
  // a message straight after it is kept.
  bool writeMessage(uint16_t channel, const void *data, size_t size);

  State state() const;
  // Starting or recording.
  bool isActive() const;

  uint64_t packets() const; // written to the file
  uint64_t bytes() const;
  // Lost, whoever lost them: the queue to the disk, the kernel, the card.
  uint64_t dropped() const;
  // Received, and impossible to record as a datagram.
  uint64_t rejected() const;

  // The file of the current or last take. Empty before there is one.
  std::string file() const;
  // What it is doing, or why it stopped.
  std::string status() const;

  // Testing: a capturing half other than the real one, and a network server
  // other than the engine's.
  void setApi(const PhPcapApi *api);
  void setNetworkServer(PhNetworkServer *server);

  // Every recorder finishes its take: the plugin's code is about to go.
  static void stopAll();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
