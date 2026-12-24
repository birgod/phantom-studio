#pragma once

#include <media/PhMediaSource.hpp>
#include "PhWebRtcPeer.hpp"
#include "PhWebRtcServer.hpp"

#include <memory>
#include <string>

// A stream a browser or OBS publishes to this machine (WHIP), as a media
// source: the latest decoded picture and the sound since the last read.
//
// One publisher at a time -- a second one replaces the first, which is what
// reconnecting looks like. Decoding happens on libdatachannel's thread as
// packets arrive, so acquireFrame() never waits.
class PhWebRtcIngest : public PhMediaSource,
                       public PhWebRtcEndpoint,
                       public std::enable_shared_from_this<PhWebRtcIngest> {
public:
  PhWebRtcIngest(std::string streamName, uint16_t port,
                 PhWebRtcIceSettings ice);
  ~PhWebRtcIngest() override;

  PhWebRtcIngest(const PhWebRtcIngest &) = delete;
  PhWebRtcIngest &operator=(const PhWebRtcIngest &) = delete;

  // Listen for a publisher. The source is open while it waits; frames come
  // once someone publishes.
  bool open() override;
  void close() override;
  bool isOpen() const override;

  uint64_t frameCount() const override;
  // RGBA8, or once setAcceptCompressedVideo(true) the decoder's NV12.
  PhVideoFrame acquireFrame() override;
  void setAcceptCompressedVideo(bool accept) override;
  int readAudio(float *out, int frames, int channels) override;
  int audioSampleRate() const;

  bool answer(const std::string &offer, std::string &answerSdp,
              std::string &sessionId, std::string &error) override;
  void hangUp(const std::string &sessionId) override;

  // A publisher is connected.
  bool isReceiving() const;
  const std::string &streamName() const;
  uint16_t port() const;

private:
  struct Impl;
  struct Session;
  std::unique_ptr<Impl> _impl;
};
