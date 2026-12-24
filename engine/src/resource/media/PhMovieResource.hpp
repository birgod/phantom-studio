#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/media/PhMediaResource.hpp"

#include <cstdint>
#include <memory>
#include <string>

enum class PhVideoLevels : uint8_t;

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
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // What the numbers in the pictures are in, whatever the file says of itself:
  // a camera's log, by a name the colour configuration knows. Empty, as the
  // file says. Followed by whoever is playing the movie, from the next edited()
  // or openSource() on.
  void setColorSpace(const std::string &name);
  std::string colorSpace() const;
  bool hasColorSpace() const;
  std::string colorSpaceOptions() const;
  // Which codes the pictures use. Followed at once.
  void setLevels(PhVideoLevels levels);
  PhVideoLevels levels() const;
  // What came of the colour space.
  PhDiagnostic status() const;
  bool usesColorManagement() const override { return hasColorSpace(); }

  // Whether the file at `path`, of a kind that may also be a still picture, is
  // one that moves (PhMeta::ClaimsFile): a GIF of several pictures.
  static bool claimsFile(const std::string &path);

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

protected:
  void onLoad() override;
  void onEdited() override;

private:
  void readColorSpace();
};
