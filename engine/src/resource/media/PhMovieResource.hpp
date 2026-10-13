#pragma once

#include "PhApi.hpp"
#include "PhMediaResource.hpp"
#include <memory>
#include <string>

/**
 * @brief A recorded media file (the file, not a playhead)
 *
 * The positioned media input: a decodable file. Probes container/stream
 * metadata on load (no decoding, cheap) and is shared/cached by path. Playback
 * state lives in PhMediaPlayer instances, which reference the movie — so one
 * file can back many independent players (different positions) and, later, many
 * timeline clips. This is the Asset side of the Asset/Instance split for media.
 *
 * Named for what it holds rather than for its role: "source" is what every
 * media resource is (PhMediaResource), so it cannot also be what tells this one
 * apart. The live inputs are named the same way — a camera, a stream, a card.
 */
class PH_API PhMovieResource : public PhMediaResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMovieResource();
  ~PhMovieResource() override;

  PhMovieResource(const PhMovieResource &) = delete;
  PhMovieResource &operator=(const PhMovieResource &) = delete;
  PhMovieResource(PhMovieResource &&) = delete;
  PhMovieResource &operator=(PhMovieResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // Probed metadata (valid after load)
  bool hasVideo() const;
  bool hasAudio() const;
  int width() const;
  int height() const;
  double frameRate() const;
  double duration() const;

  // A playhead of its own for each caller. Two textures on one file may sit at
  // different times, so what is shared here is the file, not the position --
  // which is exactly what makes this asset the positioned one.
  std::shared_ptr<PhMediaSource> openSource() override;

  bool isPositioned() const override { return true; }

protected:
  void onLoad() override;
};
