#pragma once

#include "core/PhRef.hpp"
#include "core/PhTimecode.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// The timecode a video input carries, as a device: a Timecode sensor
// ("Timecode") the same as an LTC Reader's, read off the frames of an SDI card
// (RP 188, VITC) or an NDI stream. What the timecode nodes, a chasing timeline
// and a Timecode Generator regenerating it all read.
//
// A frame's time is when it arrived (the capture's, evened out); the speed is
// how far the labels move against it. A label standing still, or no frames for
// `freewheel` seconds, is the code stopped.
//
// A 50 or 60 frame signal may count a label a pair of frames (SMPTE ST 12-1's
// way, and most cards'): labels that never pass half the rate in a second are
// read at half the rate.
class PH_API PhVideoTimecodeResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhVideoTimecodeResource();
  ~PhVideoTimecodeResource() override;

  // The input: a capture card's or an NDI stream's (any media input; one whose
  // frames carry no timecode says so).
  PhRef<PhResource> getSource() const;
  void setSource(PhRef<PhResource> source);
  std::string sourceChoices() const;

  bool getDetectRate() const;
  void setDetectRate(bool detect);
  PhTimecodeRate getRate() const;
  void setRate(PhTimecodeRate rate);
  double getFreewheel() const;
  void setFreewheel(double seconds);

  std::string getTimecode() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
