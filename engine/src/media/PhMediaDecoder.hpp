#pragma once

#include "PhApi.hpp"
#include <memory>
#include <string>

class PhImage;
struct PhVideoDecoderCodec;

/**
 * @brief Headless media decoder
 *
 * Pure CPU decode primitive: no GPU, no SDL audio. One decoder yields both
 * the video and audio streams of a file. The two streams must be read roughly
 * interleaved (draining one to EOF while ignoring the other can deadlock the
 * backend), which is the caller's responsibility (see PhMediaPlayer).
 *
 * Video frames are returned as RGBA8 PhImage (NV12/I420/BGRA are converted via
 * libyuv). Audio is interleaved float, optionally resampled to a target
 * rate/channel count so downstream mixing stays uniform.
 *
 * setAcceptCompressedVideo() opts out of the RGBA8 guarantee for GPU-ready
 * codecs (HAP): frames then arrive as the block-compressed PhImage formats,
 * which a texture uploads without decompressing.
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

  // Codecs live in separate modules. Route registration through
  // PhEngine so every plugin updates the registry used by open().
  static bool
  registerVideoDecoderCodec(const PhVideoDecoderCodec *codec);
  static void
  unregisterVideoDecoderCodec(const PhVideoDecoderCodec *codec);

  // Accept block-compressed video frames (BC1/BC3) straight from codecs that
  // store them, instead of having them decompressed to RGBA8. Set before
  // open(); the caller must then handle whatever readVideoFrame() returns
  // (phIsBlockCompressed / phDecompressBlockImage). Without a plugin for such
  // a codec this changes nothing.
  void setAcceptCompressedVideo(bool accept);
  bool acceptCompressedVideo() const;

  // Open a file for decoding. Video is requested as RGBA8 CPU frames; audio as
  // interleaved f32, resampled to audioSampleRate/audioChannels when non-zero
  // (0 keeps the source value). Returns false on failure (see lastError()).
  bool open(const std::string &path, bool enableVideo = true,
            bool enableAudio = true, int audioSampleRate = 0,
            int audioChannels = 0);
  void close();
  bool isOpen() const;
  const Info &info() const;

  // Next decoded video frame as RGBA8. Returns nullptr at EOF or when there is
  // no video track. *ptsSec receives the presentation time when non-null.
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
