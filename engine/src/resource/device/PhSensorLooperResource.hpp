#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// A device that can be recorded and at once played round and round in its own
// place: a Sensor Recorder and a Sensor Playback in one. Live it offers the
// device's own sensors, and playing those of the take, by the same names. What
// reads it need not know which.
//
// The loop is an MCAP file like any other take: it is there tomorrow, and
// other tools open it. There is one at a time, with nothing recorded over it.
class PH_API PhSensorLooperResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::unique_ptr<Impl> _impl;

public:
  PhSensorLooperResource();
  ~PhSensorLooperResource() override;

  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
  // The file recorded to, as a Sensor Recorder's: empty names a new one each
  // time.
  const std::string &path() const;
  void setPath(const std::string &path);
  // The file played: the last recorded, or one that was chosen.
  const std::string &take() const;
  void setTake(const std::string &take);
  float rate() const;
  void setRate(float rate);

  bool isRecording() const;
  void setRecording(bool recording); // off plays it
  bool isPlaying() const;
  void setPlaying(bool playing); // off is live

  // A looper's one pedal: records, then plays what was recorded, then records
  // anew.
  void press();
  // Live, and written down from now on.
  void record();
  // The take, from its start; one being recorded ends here.
  void play();
  // The device itself again. One being recorded ends, and can be played.
  void goLive();

  float duration() const; // of the take, in seconds
  float position() const; // seconds into it, while it plays

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void onEnable() override;
  void onDisable() override;
};
