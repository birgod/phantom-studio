#pragma once

#include "core/PhRef.hpp"
#include "core/PhTimecode.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

class PhMicrophoneResource;

// Linear timecode heard on an audio input, as a device: a Timecode sensor
// ("Timecode") with a sample for each frame, stamped with when that frame
// began. What the timecode nodes, a chasing timeline and an LTC Generator
// regenerating it all read.
//
// It listens to the input itself (the input's channel of its device, on the
// device's thread), so it takes nothing from a Microphone node reading the
// same input, and a frame's time comes from the sample it began on rather
// than from when a thread got round to it.
//
// The rate is what the labels count to, and 1000/1001 slow is told by the
// speed -- the only thing that tells 29.97 from 30 non-drop. Choose the rate
// when the code is not run at real time (a scrub would read as some other).
//
// The code stopping is a sample too (running = false), published once
// nothing has been heard for `freewheel` seconds -- a dropout shorter than
// that is counted across.
class PH_API PhLtcReaderResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLtcReaderResource();
  ~PhLtcReaderResource() override;

  // The input carrying the code (its first channel). Listened to, not claimed.
  PhRef<PhMicrophoneResource> getInput() const;
  void setInput(PhRef<PhMicrophoneResource> input);

  bool getDetectRate() const;
  void setDetectRate(bool detect);
  PhTimecodeRate getRate() const;
  void setRate(PhTimecodeRate rate);

  double getFreewheel() const;
  void setFreewheel(double seconds);
  // How much later than the device reports the sound reached it: moves every
  // frame's time earlier by this much. Seconds.
  double getLatency() const;
  void setLatency(double seconds);

  // As heard now.
  std::string getTimecode() const;
  double getSpeed() const;

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
