#pragma once

#include "PhCmafMuxer.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// One live HLS rendition, low-latency (LL-HLS, RFC 8216bis): CMAF segments
// cut at keyframes into partial segments, a playlist that blocks until the
// part a client asks for exists, and a preload hint for the part after.
//
// Fed encoded packets from one thread; read from the HTTP server's threads.
// A plain HLS client reads the same playlist and ignores the parts.
class PhHlsStream {
public:
  struct Settings {
    double segmentDuration = 2.0; // the encoder puts a keyframe at each
    double partDuration = 0.334;
    int window = 6; // complete segments listed
  };

  struct Video {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> avcC;
    bool operator==(const Video &) const = default;
  };
  struct Audio {
    int sampleRate = 0;
    int channels = 0;
    std::vector<uint8_t> audioSpecificConfig;
    bool operator==(const Audio &) const = default;
  };

  explicit PhHlsStream(Settings settings);
  ~PhHlsStream();

  // The tracks, known once the encoders produced their configuration. Other
  // tracks than before start a new init segment behind a discontinuity
  // (a size change); the same ones change nothing.
  void configure(const Video &video, const std::optional<Audio> &audio);

  // H.264 access units, length-prefixed, ticks of 1/90000 s. Nothing is kept
  // before the first keyframe.
  void addVideo(const uint8_t *data, size_t size, int64_t pts, int64_t dts,
                bool keyframe);
  // Raw AAC frames, ticks of 1/sampleRate.
  void addAudio(const uint8_t *data, size_t size, int64_t pts,
                int64_t duration);
  // End of stream: the open part and segment are closed and the playlist
  // says it is complete.
  void finish();
  // Wake every waiting request; nothing new will come.
  void abort();

  // ── HTTP side ──────────────────────────────────────────────────────────
  // The media playlist. With msn >= 0 it blocks until that segment exists
  // (part < 0: complete; else that part of it), or the wait times out.
  std::string playlist(int64_t msn = -1, int part = -1);
  bool initSegment(int id, std::vector<uint8_t> &out);
  bool segment(int64_t msn, std::vector<uint8_t> &out);
  // Blocks for a part not yet made, as a preload hint asks. False once it is
  // clear it never will be (its segment ended first).
  bool part(int64_t msn, int index, std::vector<uint8_t> &out);

  int64_t latestSegment() const;
  bool started() const;

private:
  struct Part {
    std::vector<uint8_t> bytes;
    double duration = 0.0;
    bool independent = false;
  };
  struct Segment {
    int64_t msn = 0;
    int initId = 0;
    std::vector<Part> parts;
    double duration = 0.0;
    bool complete = false;
    bool discontinuity = false;
  };

  void openSegment();
  void closePart(bool closeSegment);
  void trim();
  Segment *find(int64_t msn);
  bool ready(int64_t msn, int part);
  std::chrono::milliseconds waitLimit() const;

  Settings _settings;
  mutable std::mutex _mutex;
  std::condition_variable _changed;

  std::unique_ptr<PhCmafMuxer> _muxer;
  std::optional<Video> _video;
  std::optional<Audio> _audio;
  std::map<int, std::vector<uint8_t>> _inits;
  int _initId = 0;
  bool _started = false;
  bool _ended = false;
  bool _aborted = false;
  bool _nextDiscontinuity = false;
  int64_t _discontinuitiesDropped = 0;

  // The sample whose duration is not known until the next one arrives.
  std::optional<PhCmafSample> _pendingVideo;
  std::vector<PhCmafSample> _partVideo;
  std::vector<PhCmafSample> _partAudio;
  double _partVideoDuration = 0.0;
  bool _partIndependent = false;
  int64_t _firstVideoDts = 0;

  std::deque<Segment> _segments; // the last one may be open
  int64_t _nextMsn = 0;
};
