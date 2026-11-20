#pragma once

#include "PhWebRtcPeer.hpp"
#include "PhWebRtcServer.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// One canvas going out to every browser watching it (WHEP).
//
// Encoded once, sent many times: H.264 Constrained Baseline without B-frames
// (WebRTC's common ground) and Opus, packetized per viewer. A viewer that joins
// waits for the next IDR, and asks for one; a PLI from any viewer asks too.
// REMB estimates lower the bitrate to what the slowest viewer can take.
//
// sendVideo/sendAudio run on the output's sender thread; answer/hangUp on the
// HTTP server's.
class PhWebRtcBroadcast : public PhWebRtcEndpoint,
                          public std::enable_shared_from_this<PhWebRtcBroadcast> {
public:
  struct Settings {
    int width = 1280;
    int height = 720;
    double frameRate = 30.0;
    int bitrate = 4000000;    // what the encoder starts at and never exceeds
    int minBitrate = 300000;  // floor for REMB-driven reductions
    int audioBitrate = 128000;
    int keyframeInterval = 0; // frames; 0 = two seconds
    PhWebRtcIceSettings ice;
  };

  explicit PhWebRtcBroadcast(Settings settings);
  ~PhWebRtcBroadcast() override;

  bool answer(const std::string &offer, std::string &answerSdp,
              std::string &sessionId, std::string &error) override;
  void hangUp(const std::string &sessionId) override;

  // Packed RGBA8 of the configured size. Encoded only while someone watches.
  void sendVideo(const uint8_t *rgba, int stride);
  // Interleaved float at any rate and channel count.
  void sendAudio(const float *interleaved, int frames, int channels,
                 int sampleRate);

  // The scene's rate; taken when the encoder opens, at the first viewer.
  void setFrameRate(double fps) { _frameRate = fps; }

  int viewerCount() const;
  bool hardwareEncoder() const { return _hardware.load(); }
  void close();

private:
  struct Viewer;
  struct Media;

  double clock() const;
  // Viewers whose connection is gone, taken out of the list.
  void reap();
  std::vector<std::shared_ptr<Viewer>> snapshot() const;
  bool ensureVideoEncoder();
  void updateBitrate(const std::vector<std::shared_ptr<Viewer>> &viewers);

  Settings _settings;
  const std::chrono::steady_clock::time_point _start;
  mutable std::mutex _mutex;
  std::vector<std::shared_ptr<Viewer>> _viewers;
  std::atomic<double> _frameRate;
  std::atomic<bool> _keyframeWanted{false};
  std::atomic<bool> _hardware{false};
  std::unique_ptr<Media> _media; // sender thread only
};
