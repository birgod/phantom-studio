#pragma once

#include "PhCanvasEncoder.hpp"
#include "PhCmafMuxer.hpp"
#include "PhMovieFileWriter.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A movie file as the place a PhCanvasEncoder's packets go: a fragmented MP4,
// written about a second at a time. Each fragment stands on its own, so a
// recording cut off by a crash plays up to its last whole one. Finishing it
// adds an index of the whole and makes it an ordinary MP4, which is what
// players take a length from and editors open.
//
// The movie begins at its first picture. A canvas that stands still sends no
// pictures: the last one is held for as long as that lasts, and the sound goes
// on being written meanwhile.
class PhMovieFile : public PhCanvasEncoder::Sink {
public:
  // Whoever records.
  class Host {
  public:
    virtual ~Host() = default;
    // The time now, on the timeline the encoder's times are on: how long the
    // last picture is held. In finish(), when the recording was stopped.
    virtual double now() const = 0;
    // Something was encoded, on the encoder's thread.
    virtual void progressed() {}
  };

  explicit PhMovieFile(Host &host, PhMovieFileWriter::Limits limits = {})
      : _host(host), _writer(limits) {}
  ~PhMovieFile() override;

  // Makes the file, empty until there is a picture.
  bool open(const std::filesystem::path &path, std::string &error);
  // Without a picture there is no movie, and the file goes again. False when
  // something was not written (error()).
  bool close();

  void configure(const PhCanvasEncoder::Config &config) override;
  void video(const PhMediaPacket &packet) override;
  void audio(const PhMediaPacket &packet) override;
  void finish() override;

  const std::filesystem::path &path() const { return _path; }
  // Seconds recorded. On the encoder's thread, or once it is done.
  double duration() const;
  bool hasPicture() const { return _pending.has_value(); }
  uint64_t written() const { return _writer.written(); }
  std::string error() const { return _writer.error(); }

private:
  void settlePending(int64_t end);
  void write(std::vector<uint8_t> bytes);
  // A reader sees all of it or none.
  void writeFragment(std::vector<uint8_t> bytes);
  void cut();

  Host &_host;
  PhMovieFileWriter _writer;
  std::filesystem::path _path;
  bool _isOpen = false;

  std::unique_ptr<PhCmafMuxer> _muxer;
  uint64_t _size = 0; // of the file, with what is still queued
  std::vector<PhMp4SampleTable> _tables;
  int _sampleRate = 48000;
  int64_t _audioLead = 0; // samples of priming kept before the movie's zero
  int64_t _frameTicks = 3000;

  // Of the first picture, in video ticks and in samples: the movie's zero.
  int64_t _videoStart = 0;
  int64_t _audioStart = 0;

  // The fragment being gathered. The newest picture waits outside it: how
  // long it is shown is known only when the next one comes.
  std::optional<PhCmafSample> _pending;
  std::vector<PhCmafSample> _video;
  std::vector<PhCmafSample> _audio;
  int64_t _videoGathered = 0; // ticks in _video
  int64_t _audioEnd = 0;      // samples since the start
  int64_t _audioCut = 0;      // where the last fragment's sound ended
};
