#pragma once

#include <media/PhMediaSource.hpp>

#include <memory>
#include <string>
#include <vector>

// A stream published to this machine over RTMP (OBS, ffmpeg, a hardware
// encoder) as a media source: the latest decoded picture and the sound since
// the last read. Listens on rtmp://<machine>:<port>/<app>/<name>; the app is
// not checked, the stream key is the name.
//
// One publisher at a time: a second replaces the first, as reconnecting does.
// Decoding happens on the connection's thread, so acquireFrame never waits.
class PhRtmpIngest : public PhMediaSource,
                     public std::enable_shared_from_this<PhRtmpIngest> {
public:
  PhRtmpIngest(std::string name, uint16_t port);
  ~PhRtmpIngest() override;

  bool open() override;
  void close() override;
  bool isOpen() const override;
  uint64_t frameCount() const override;
  // RGBA8, or once setAcceptCompressedVideo(true) the decoder's NV12.
  PhVideoFrame acquireFrame() override;
  void setAcceptCompressedVideo(bool accept) override;
  int readAudio(float *out, int frames, int channels) override;
  int audioSampleRate() const;

  bool isReceiving() const;
  const std::string &name() const;
  uint16_t port() const;

  // ── The server's connection thread ───────────────────────────────────
  // A publisher took the stream; `session` identifies it in what follows.
  void begin(const void *session);
  void end(const void *session);
  void videoConfig(const void *session, const uint8_t *avcC, size_t size);
  void video(const void *session, const uint8_t *data, size_t size,
             int64_t dtsMs, int32_t ctsMs, bool keyframe);
  void audioConfig(const void *session, const uint8_t *asc, size_t size);
  void audio(const void *session, const uint8_t *data, size_t size);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
