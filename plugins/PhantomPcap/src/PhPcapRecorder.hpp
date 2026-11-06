#pragma once

#include "PhPcapCapture.hpp"
#include <cstdint>
#include <memory>
#include <string>

struct PhPcapApi;

// One recording at a time, from a network interface to a file, on a thread of
// its own: opening an interface can take a moment and writing out what is
// queued another, and whoever asks is usually stepping a scene.
//
// A take is never written over: when the file exists, the next free number goes
// after its name (take.pcap, take-001.pcap).
class PhPcapRecorder {
public:
  struct Settings : PhPcapCapture::Settings {
    std::string path; // project:// and the other roots work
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

  State state() const;
  // Starting or recording.
  bool isActive() const;

  uint64_t packets() const; // written to the file
  uint64_t bytes() const;
  // Lost, whoever lost them: the queue to the disk, the kernel, the card.
  uint64_t dropped() const;

  // The file of the current or last take. Empty before there is one.
  std::string file() const;
  // What it is doing, or why it stopped.
  std::string status() const;

  // The interfaces to choose from as "name\tlabel" per line, `current` among
  // them whether or not it is here now. Answers at once from what was last
  // found out, and has that looked up again when it is old: a property's
  // choices are asked for on the scene's thread, again and again, and how long
  // looking takes is up to the drivers.
  std::string deviceChoices(const std::string &current) const;
  // Bumped when the choices change, so a panel can be told.
  uint64_t deviceChoicesRevision() const;
  // Has them looked up now, ready for whoever asks next.
  void refreshDevices() const;

  // Testing: a capturing half other than the real one.
  void setApi(const PhPcapApi *api);

  // Every recorder finishes its take: the plugin's code is about to go.
  static void stopAll();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
