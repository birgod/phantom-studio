#pragma once

#include "PhCanvasEncoder.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class PhRtmpConnection;

// Publishes a canvas's packets to an RTMP server (YouTube, Twitch, nginx-rtmp,
// another Phantom Studio): connect, createStream, publish, then FLV-tagged
// H.264 and AAC. Reconnects when the connection drops; while it is down, and
// when the network falls behind, packets are dropped up to the next keyframe
// rather than queued without end.
class PhRtmpPublisher : public PhCanvasEncoder::Sink {
public:
  struct Destination {
    std::string host;
    uint16_t port = 1935;
    std::string app;   // "live2"
    std::string tcUrl; // "rtmp://host:port/app"
    std::string key;   // stream name / key
  };

  // "rtmp://host[:port]/app[/...]" plus a separate key, or with the key as
  // the last path segment when `key` is empty. rtmps:// is refused.
  static bool parse(const std::string &url, const std::string &key,
                    Destination &out, std::string &error);

  // `onConnected` runs on the publisher's thread once publishing starts: the
  // encoder is asked for a keyframe there, so the stream starts on one.
  PhRtmpPublisher(Destination destination, std::function<void()> onConnected);
  ~PhRtmpPublisher() override;

  void start();
  void stop();
  bool connected() const { return _connected.load(); }
  std::string status() const;

  void configure(const PhCanvasEncoder::Config &config) override;
  void video(const PhMediaPacket &packet) override;
  void audio(const PhMediaPacket &packet) override;

private:
  struct Item {
    uint8_t type = 0; // 8 audio, 9 video
    uint32_t timestamp = 0;
    bool keyframe = false;
    std::vector<uint8_t> payload;
  };

  void run(std::stop_token stop);
  bool session(std::stop_token stop);
  void push(Item item);
  void setStatus(std::string status);

  Destination _destination;
  std::function<void()> _onConnected;
  std::jthread _thread;
  std::atomic<bool> _connected{false};
  std::shared_ptr<PhRtmpConnection> _connection;

  mutable std::mutex _mutex;
  std::condition_variable _wake;
  std::deque<Item> _queue;
  size_t _queuedBytes = 0;
  bool _waitingForKeyframe = true;
  std::optional<PhCanvasEncoder::Config> _config;
  std::string _status = "idle";
};
