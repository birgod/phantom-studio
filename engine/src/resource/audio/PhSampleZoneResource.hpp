#pragma once

#include "audio/dsp/PhAudioSampler.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhAudioClipResource;

// A recording and the keys it is for, as an asset: one pad of a drum kit, or a
// part of an instrument. A Sampler lists those it plays; one can serve several.
class PH_API PhSampleZoneResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSampleZoneResource();
  ~PhSampleZoneResource() override;

  // All of it at once, its places in frames of the clip as it is now.
  PhSampleZone zone() const;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);

  int lowKey() const;
  void setLowKey(int key);
  int highKey() const;
  void setHighKey(int key);
  int rootKey() const;
  void setRootKey(int key);
  bool pitched() const;
  void setPitched(bool pitched);
  float tune() const;
  void setTune(float semitones);
  // Of how hard a note is, 0 to 1.
  float lowVelocity() const;
  void setLowVelocity(float velocity);
  float highVelocity() const;
  void setHighVelocity(float velocity);
  float volume() const;
  void setVolume(float decibels);
  float pan() const;
  void setPan(float pan);

  PhSamplePlay play() const;
  void setPlay(PhSamplePlay play);
  bool loops() const;
  // Seconds into the clip; an end of 0 is the clip's own.
  float start() const;
  void setStart(float seconds);
  float end() const;
  void setEnd(float seconds);
  float loopStart() const;
  void setLoopStart(float seconds);
  float loopEnd() const;
  void setLoopEnd(float seconds);

  int group() const;
  void setGroup(int group);
  int offBy() const;
  void setOffBy(int group);
  int turns() const;
  void setTurns(int turns);
  int turn() const;
  void setTurn(int turn);
};
