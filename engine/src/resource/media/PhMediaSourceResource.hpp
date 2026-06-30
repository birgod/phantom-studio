#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

/**
 * @brief Shared media source asset (the file, not a playhead)
 *
 * Represents a decodable media file. Probes container/stream metadata on load
 * (no decoding, cheap) and is shared/cached by path. Playback state lives in
 * PhMediaPlayerResource instances, which reference a source — so one source can
 * back many independent players (different positions) and, later, many timeline
 * clips. This is the Asset side of the Asset/Instance split for media.
 */
class PH_API PhMediaSourceResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaSourceResource();
  ~PhMediaSourceResource() override;

  PhMediaSourceResource(const PhMediaSourceResource &) = delete;
  PhMediaSourceResource &operator=(const PhMediaSourceResource &) = delete;
  PhMediaSourceResource(PhMediaSourceResource &&) = delete;
  PhMediaSourceResource &operator=(PhMediaSourceResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;

  // Probed metadata (valid after load)
  bool hasVideo() const;
  bool hasAudio() const;
  int width() const;
  int height() const;
  double frameRate() const;
  double duration() const;

protected:
  void onLoad() override;
};
