#pragma once

#include <network/PhEndpoint.hpp>
#include "PhCanvasEncoder.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class PhTcpSocket;
class PhUdpSocket;

// One RTSP stream: a canvas's packets as RTP to every client playing it --
// H.264 (RFC 6184, FU-A) and AAC (RFC 3640, AAC-hbr), with RTCP sender
// reports -- over TCP (interleaved on the RTSP connection) or UDP.
//
// The packets come from the encoder's thread; sessions come and go on the
// server's connection threads.
class PhRtspStream : public PhCanvasEncoder::Sink {
public:
  class Session;

  // `wantKeyframe` asks the encoder for one: a client that starts playing
  // can begin at nothing else.
  explicit PhRtspStream(std::function<void()> wantKeyframe);
  ~PhRtspStream() override;

  // The session description, once the encoder has produced its tracks
  // (waits up to `wait`). Empty when it has not.
  std::string sdp(const std::string &address, std::chrono::milliseconds wait);

  std::shared_ptr<Session> createSession(std::shared_ptr<PhTcpSocket> control,
                                         std::mutex &controlWrite);
  void removeSession(const std::shared_ptr<Session> &session);
  // The session starts receiving at the next keyframe, which is asked for.
  void play(const std::shared_ptr<Session> &session);
  int playing() const;

  void configure(const PhCanvasEncoder::Config &config) override;
  void video(const PhMediaPacket &packet) override;
  void audio(const PhMediaPacket &packet) override;
  void finish() override;

  class Session {
  public:
    ~Session();
    // Transport for a track (0 video, 1 audio). TCP: the channel pair the
    // client chose. UDP: the client's ports; the server's come back.
    void setTcp(int track, int rtpChannel);
    bool setUdp(int track, const PhEndpoint &client, uint16_t &serverRtp,
                uint16_t &serverRtcp);
    void play();
    // RTP-Info for PLAY: next sequence number and RTP time per track.
    std::string rtpInfo(const std::string &base) const;
    const std::string &id() const { return _id; }

  private:
    friend class PhRtspStream;
    struct Track {
      bool setUp = false;
      bool tcp = true;
      int channel = 0;
      std::unique_ptr<PhUdpSocket> rtp;
      std::unique_ptr<PhUdpSocket> rtcp;
      PhEndpoint rtpTo;
      PhEndpoint rtcpTo;
      uint32_t ssrc = 0;
      uint16_t seq = 0;
      uint32_t base = 0;
      uint32_t lastTimestamp = 0;
      uint32_t packets = 0;
      uint32_t octets = 0;
      std::chrono::steady_clock::time_point lastReport{};
    };
    Session(std::string id, std::shared_ptr<PhTcpSocket> control,
            std::mutex &write);
    void sendRtp(int track, uint32_t timestamp, bool marker, uint8_t pt,
                 const uint8_t *payload, size_t size,
                 const uint8_t *prefix = nullptr, size_t prefixSize = 0);
    void report(int track, uint32_t clockRate);
    // `resumable`: a keyframe starts here, where a session that fell behind
    // and dropped its queue may pick up again.
    void enqueue(std::vector<uint8_t> bytes, bool resumable);
    void writer();

    std::string _id;
    std::shared_ptr<PhTcpSocket> _control;
    std::mutex &_write;
    Track _tracks[2];
    std::atomic<bool> _playing{false};
    bool _waitingForKeyframe = true;
    bool _resumable = false; // the next packet starts a keyframe

    std::mutex _queueMutex;
    std::condition_variable _queueWake;
    std::deque<std::vector<uint8_t>> _queue;
    size_t _queuedBytes = 0;
    bool _dropping = false;
    bool _stop = false;
    std::thread _thread;
  };

private:
  std::function<void()> _wantKeyframe;
  mutable std::mutex _mutex;
  std::condition_variable _configured;
  std::optional<PhCanvasEncoder::Config> _config;
  std::vector<uint8_t> _sps, _pps;
  std::vector<std::shared_ptr<Session>> _sessions;
};
