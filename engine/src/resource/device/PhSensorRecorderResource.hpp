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
// The device runs while it records (the recorder claims it), whether or not
// anything else uses it. What is written is what its sensors publish, before
// anything downstream filters it, so a take can be tried again with other
// settings. Sensors of a kind with no codec are left out, and said so.
class PH_API PhSensorRecorderResource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSensorRecorderResource();
  ~PhSensorRecorderResource() override;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The file to write. Empty names one in the project's recordings folder after
  // the device and the time, so no take overwrites another.
  const std::string &getPath() const;
  void setPath(const std::string &path);

  bool isRecording() const;
  void setRecording(bool recording);
  void startRecording();
  void stopRecording();

  // The last take written, to point a Sensor Playback at.
  std::string getLastTake() const;
  PhDiagnostic getStatus() const;
};
