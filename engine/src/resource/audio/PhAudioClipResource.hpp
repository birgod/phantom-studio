#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhAudioClip;

/**
 * @brief Asset wrapper for a fully-decoded short audio clip (data only)
 *
 * Holds a PhAudioClip (the CPU PCM data) and gives it asset identity. Decodes
 * the whole file to interleaved float at the audio server's format on load
 * (analogous to PhImageTextureResource for images). Suited to short sound
 * effects; long music should stream through PhMediaPlayer instead. Playback
 * lives in PhAudioPlayer (scene side), which references this clip.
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

protected:
  void onLoad() override;
};
