#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

class PhAudioClip;
class PhAudioClipPlayback;

/**
 * @brief Asset wrapper for a fully-decoded short audio clip
 *
 * Holds a PhAudioClip (the CPU PCM data) and gives it asset identity plus
 * device playback. Decodes the whole file to interleaved float at the audio
 * server's format on load (analogous to PhImageTextureResource for images).
 * Suited to short sound effects; long music should stream through
 * PhMediaPlayerResource instead. Playback is fire-and-forget through
 * PhAudioServer.
 */
class PH_API PhAudioClipResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioClipResource();
  ~PhAudioClipResource() override;

  PhAudioClipResource(const PhAudioClipResource &) = delete;
  PhAudioClipResource &operator=(const PhAudioClipResource &) = delete;
  PhAudioClipResource(PhAudioClipResource &&) = delete;
  PhAudioClipResource &operator=(PhAudioClipResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;

  // The decoded CPU clip (never null; empty until loaded).
  void setClip(std::shared_ptr<PhAudioClip> clip);
  const std::shared_ptr<PhAudioClip> &getClip() const;

  int frameCount() const;
  int channels() const;
  int sampleRate() const;
  double duration() const;

  // Fire-and-forget playback through PhAudioServer. Returns false when no
  // audio server / device is available or the clip is empty.
  bool play(float gain = 1.0f);

  // Controllable playback (pause/stop/seek/position) via a persistent voice.
  // Null when the clip is empty. The handle owns the voice for its lifetime.
  std::shared_ptr<PhAudioClipPlayback> createPlayback();

protected:
  void onLoad() override;
};
