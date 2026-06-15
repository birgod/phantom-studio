#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

/**
 * @brief Fully-decoded short audio clip (PCM in memory)
 *
 * Decodes the whole file to interleaved float at the audio server's format on
 * load (analogous to PhImageTexture for images). Suited to short sound effects;
 * long music should stream through PhMediaPlayer instead. Playback is
 * fire-and-forget through PhAudioServer.
 */
class PH_API PhAudioClip : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioClip();
  ~PhAudioClip() override;

  PhAudioClip(const PhAudioClip &) = delete;
  PhAudioClip &operator=(const PhAudioClip &) = delete;
  PhAudioClip(PhAudioClip &&) = delete;
  PhAudioClip &operator=(PhAudioClip &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;

  int frameCount() const;
  int channels() const;
  int sampleRate() const;
  double duration() const;

  // Fire-and-forget playback through PhAudioServer. Returns false when no
  // audio server / device is available or the clip is empty.
  bool play(float gain = 1.0f);

protected:
  void onLoad() override;
};
