#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// A take (an MCAP file, PhSensorRecording) as a device: the sensors that were
// recorded, by the same names and in the same places on the device, publishing
// what was recorded at the pace it was recorded. Pointed at in place of the
// device, everything downstream (an Object Tracker, a Sensor component) works
// the same against the take as against the hardware.
//
// The sensors are the file's: they are read when the path is set, so they can
// be chosen before anything plays. A take something else wrote (Foxglove,
// rosbag2) plays too, its messages of a kind there is a codec for.
class PH_API PhSensorPlaybackResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSensorPlaybackResource();
  ~PhSensorPlaybackResource() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  // Plays again from the start when it ends.
  bool repeat() const;
  void setRepeat(bool repeat);
  // 1 is as recorded.
  float rate() const;
  void setRate(float rate);
  // 1 gives even the first round other ids than were recorded, for one played
  // in the place of the very device it was recorded from (PhSensorLooper-
  // Resource). For the next time it starts.
  void setFirstRound(uint32_t round);

  // Reads the file again: after it was recorded over.
  void reload();

  float duration() const; // seconds
  float position() const; // seconds into the take, while playing
  std::string recordedDevice() const;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  // From the start, on the source's worker.
  void play();
};
