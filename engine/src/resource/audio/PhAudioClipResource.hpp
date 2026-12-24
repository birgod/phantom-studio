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
 * (analogous to PhImageTextureResource for images), on a loading thread. Suited
 * to short sound effects; long music should stream through PhMediaPlayer
 * instead. Playback lives in PhAudioPlayer (scene side), which references this
 * clip.
 */
class PH_API PhAudioClipResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void publishClip(std::shared_ptr<const PhAudioClip> clip, bool fromSource);

public:
  PhAudioClipResource();
  ~PhAudioClipResource() override;

  PhAudioClipResource(const PhAudioClipResource &) = delete;
  PhAudioClipResource &operator=(const PhAudioClipResource &) = delete;
  PhAudioClipResource(PhAudioClipResource &&) = delete;
  PhAudioClipResource &operator=(PhAudioClipResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;

  // The decoded clip, never null (empty until loaded). A reload or a new file
  // replaces it whole; one taken here stays as it was for as long as it is
  // held. Players follow the replacement through changed().
  void setClip(std::shared_ptr<const PhAudioClip> clip);
  std::shared_ptr<const PhAudioClip> clip() const;

  // The sound of a file, read here and now; from any thread. A rate or a number
  // of channels of 0 is the file's own. Null when it cannot be read.
  static std::shared_ptr<const PhAudioClip> read(const std::string &path,
                                                 int sampleRate, int channels);

  int frameCount() const;
  int channels() const;
  int sampleRate() const;
  double duration() const;

  // Decoding a file is not done on the thread that asks.
  bool loadsInBackground() const override;
  // A clip decoded from its file is let go while nothing plays it, and decoded
  // again when something does; one set in code is not.
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
};
