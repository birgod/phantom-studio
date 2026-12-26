#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <memory>
#include <string>

// Records a device's sensors to an MCAP file (PhSensorRecording): a take to
// play back later through a Sensor Playback, in place of the device.
//
// The device runs while it records (the recorder leases it), whether or not
// anything else uses it. What is written is what its sensors publish, before
// anything downstream filters it, so a take can be tried again with other
// settings. Sensors of a kind with no codec are left out, and said so.
//
// It may also remember the last of what came (`keeps`), whether or not it
// records: `capture` then writes a take of that. The device runs all the while.
class PH_API PhSensorRecorderResource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSensorRecorderResource();
  ~PhSensorRecorderResource() override;

  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The file to write. Empty names one in the project's recordings folder after
  // the device and the time, so no take overwrites another.
  const std::string &path() const;
  void setPath(const std::string &path);

  // The names of the sensors to record, separated by commas: of a camera with
  // three pictures, the one that is wanted. Empty is all of them.
  const std::string &only() const;
  void setOnly(const std::string &names);

  bool isRecording() const;
  void setRecording(bool recording);
  void startRecording();
  void stopRecording();

  // Seconds that are remembered; 0 is nothing.
  double keeps() const;
  void setKeeps(double seconds);
  // And how much memory that may take, in MB.
  double keepsAtMost() const;
  void setKeepsAtMost(double megabytes);
  // Writes a take of what is remembered, on a thread of its own: `lastTake`
  // says when it is there.
  void capture();

  // The last take written, to point a Sensor Playback at.
  std::string lastTake() const;
  PhDiagnostic status() const;
};
