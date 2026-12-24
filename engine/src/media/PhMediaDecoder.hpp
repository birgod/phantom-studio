#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;
class PhVideoReading;

/**
 * @brief Headless media decoder
 *
 * Pure CPU decode primitive: no GPU, no SDL audio. One decoder yields both
 * the video and audio streams of a file. The two streams must be read roughly
 * interleaved (draining one to EOF while ignoring the other can deadlock the
 * backend), which is the caller's responsibility (see PhMediaPlayer).
 *
 * Video frames are returned as RGBA8 PhImage (converted via libyuv, with the
 * YUV matrix the stream declares). Audio is interleaved float, optionally
 * resampled to a target rate/channel count so downstream mixing stays uniform.
 *
 * setAcceptCompressedVideo() opts out of the RGBA8 guarantee for frames the
 * GPU reads better as decoded: block-compressed formats from GPU-ready codecs
 * (HAP), and NV12 with its PhYuvEncoding from everything else. A texture
 * uploads either without converting on the CPU; PhImageOps::convert expands
 * them for anyone who needs pixels.
 *
 * Formats the backend cannot decode itself come from PhVideoCodecs() -- the
 * decoder adapts whatever is registered there onto the backend's demuxer.
 *
 * A GIF is read here, on every platform alike and with what is see-through in
 * it, which the backends either cannot open or lose.
 */
class PH_API PhMediaDecoder {
public:
  struct Info {
    bool hasVideo = false;
    bool hasAudio = false;
    int width = 0;
    int height = 0;
    double frameRate = 0.0;
    int sampleRate = 0; // effective decoded rate (after resample request)
    int channels = 0;   // effective decoded channels
    double duration = 0.0;
    std::string backendName;
  };

  PhMediaDecoder();
  ~PhMediaDecoder();

  PhMediaDecoder(const PhMediaDecoder &) = delete;
  PhMediaDecoder &operator=(const PhMediaDecoder &) = delete;
  PhMediaDecoder(PhMediaDecoder &&) = delete;
  PhMediaDecoder &operator=(PhMediaDecoder &&) = delete;

  // Accept frames in the form the GPU takes them -- block-compressed (BC1/BC3)
  // from codecs that store them, NV12 from the rest -- instead of having them
  // converted to RGBA8. Set before open(); the caller must then handle
  // whatever readVideoFrame() returns (PhImageOps::needsExpansion / convert,
  // or a texture upload, which takes both).
  void setAcceptCompressedVideo(bool accept);
  bool acceptCompressedVideo() const;

  // How to read the pictures where that is not as the file says. Followed for
  // the RGBA8 this converts to; frames handed over as they are
  // (setAcceptCompressedVideo) are the caller's to read by it. Set before
  // open().
  void setReading(std::shared_ptr<const PhVideoReading> reading);

  // Open a file for decoding. Video is requested as NV12 CPU frames (RGBA8
  // from a backend that has no NV12), hardware-decoded where the platform
  // backend can; audio as
  // interleaved f32, resampled to audioSampleRate/audioChannels when non-zero
  // (0 keeps the source value). Returns false on failure (see lastError()).
  bool open(const std::string &path, bool enableVideo = true,
            bool enableAudio = true, int audioSampleRate = 0,
            int audioChannels = 0);
  void close();
  bool isOpen() const;
  const Info &info() const;

  // Next decoded video frame: RGBA8, or as described at
  // setAcceptCompressedVideo(). Returns nullptr at EOF or when there is no
  // video track. *ptsSec receives the presentation time when non-null.
  std::shared_ptr<PhImage> readVideoFrame(double *ptsSec = nullptr);

  // Read up to maxFrames interleaved float frames (info().channels per frame).
  // Returns the number of frames written; 0 at EOF or when there is no audio.
  // *firstPts receives the timestamp of the first sample when non-null.
  int readAudio(float *out, int maxFrames, double *firstPts = nullptr);

  // Seek both streams to ~seconds. *landedSec receives the clamped target.
  bool seek(double seconds, double *landedSec = nullptr);

  bool videoAtEof() const;
  bool audioAtEof() const;

  std::string lastError() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
