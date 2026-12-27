#include "PhMovieFile.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <system_error>

namespace {
constexpr int64_t kVideoTimescale = 90000;
// A fragment, and so what a crash can cost.
constexpr int64_t kFragmentTicks = kVideoTimescale;
// How far a fragment's sound may end before its pictures, and how long the
// pictures wait for sound that is further behind. A file whose sound comes long
// after its pictures makes a player read far ahead, or stall.
constexpr int64_t kSoundSlackTicks = kVideoTimescale / 4;
constexpr int64_t kLongestFragmentTicks = 4 * kFragmentTicks;
// Sound gathered with no picture to cut at: the canvas stands still. Longer
// than a fragment, since an encoder hands its pictures on later than sound.
constexpr int64_t kStillSeconds = 2;
} // namespace

PhMovieFile::~PhMovieFile() { close(); }

bool PhMovieFile::open(const std::filesystem::path &path, std::string &error) {
  close();
  if (!_writer.open(path, error))
    return false;
  _path = path;
  _isOpen = true;
  _muxer.reset();
  _size = 0;
  _tables.assign(2, {});
  _pending.reset();
  _video.clear();
  _audio.clear();
  _videoGathered = _audioEnd = _audioCut = 0;
  return true;
}

bool PhMovieFile::close() {
  if (!_isOpen)
    return true;
  _isOpen = false;
  const bool whole = _writer.close();
  if (!hasPicture()) {
    std::error_code ec;
    std::filesystem::remove(_path, ec);
  }
  return whole;
}

void PhMovieFile::configure(const PhCanvasEncoder::Config &config) {
  PhCmafTrack video;
  video.timescale = static_cast<uint32_t>(kVideoTimescale);
  video.width = config.width;
  video.height = config.height;
  video.codec = config.codec;
  video.color = config.color;
  video.hdr = config.hdr;
  video.config = config.videoConfig;
  PhCmafTrack audio;
  audio.video = false;
  audio.timescale = static_cast<uint32_t>(config.sampleRate);
  audio.sampleRate = config.sampleRate;
  audio.channels = config.channels;
  audio.config = config.audioSpecificConfig;
  audio.lead = _audioLead = config.audioDelay;
  _sampleRate = config.sampleRate;
  if (config.frameRate > 0.0)
    _frameTicks = std::max<int64_t>(
        1, std::llround(double(kVideoTimescale) / config.frameRate));
  _muxer = std::make_unique<PhCmafMuxer>(
      std::vector<PhCmafTrack>{std::move(video), std::move(audio)});
  write(_muxer->recordingStart());
}

// The waiting picture is shown until `end`.
void PhMovieFile::settlePending(int64_t end) {
  _pending->duration = static_cast<uint32_t>(std::clamp<int64_t>(
      end - _pending->dts, 1, std::numeric_limits<uint32_t>::max()));
  _videoGathered += _pending->duration;
  _video.push_back(std::move(*_pending));
}

void PhMovieFile::write(std::vector<uint8_t> bytes) {
  _size += bytes.size();
  _writer.write(std::move(bytes));
}

// Free room to a reader until all of it is there. A box that says it goes on
// past the end of the file is not merely lost: AVFoundation, reading ahead,
// gives up at it and lets go of sound from long before.
void PhMovieFile::writeFragment(std::vector<uint8_t> bytes) {
  constexpr size_t kHeader = 8; // a box's size and type
  const uint64_t offset = _size;
  std::vector<uint8_t> header(bytes.begin(), bytes.begin() + kHeader);
  const auto size = static_cast<uint32_t>(bytes.size());
  for (int i = 0; i < 4; ++i)
    bytes[i] = static_cast<uint8_t>(size >> (24 - 8 * i));
  std::copy_n("free", 4, bytes.begin() + 4);
  write(std::move(bytes));
  _writer.overwrite(offset, std::move(header));
}

void PhMovieFile::cut() {
  if (!_video.empty() || !_audio.empty()) {
    std::vector<uint8_t> fragment = _muxer->fragment({_video, _audio}, false);
    // The samples are the last thing in it: the pictures, then the sound.
    const auto bytesOf = [](const std::vector<PhCmafSample> &list) {
      uint64_t sum = 0;
      for (const PhCmafSample &s : list)
        sum += s.data.size();
      return sum;
    };
    const uint64_t sound = _size + fragment.size() - bytesOf(_audio);
    _tables[0].add(_video, sound - bytesOf(_video));
    _tables[1].add(_audio, sound);
    writeFragment(std::move(fragment));
  }
  _video.clear();
  _audio.clear();
  _videoGathered = 0;
  _audioCut = _audioEnd;
}

void PhMovieFile::video(const PhMediaPacket &packet) {
  if (!_muxer || packet.data.empty())
    return;
  if (!_pending) {
    if (!packet.keyframe)
      return; // nothing before it to decode it from
    _videoStart = packet.dts;
    _audioStart = std::llround(double(packet.dts) * _sampleRate /
                               double(kVideoTimescale));
  } else {
    settlePending(packet.dts - _videoStart);
    const int64_t videoEnd = packet.dts - _videoStart;
    const int64_t soundEnd = _audioEnd * kVideoTimescale / _sampleRate;
    if (_videoGathered >= kLongestFragmentTicks ||
        (_videoGathered >= kFragmentTicks &&
         soundEnd >= videoEnd - kSoundSlackTicks))
      cut();
  }
  PhCmafSample sample;
  sample.data = packet.data;
  sample.dts = packet.dts - _videoStart;
  sample.ctsOffset = static_cast<int32_t>(packet.pts - packet.dts);
  sample.keyframe = packet.keyframe;
  _pending = std::move(sample);
  _host.progressed();
}

void PhMovieFile::audio(const PhMediaPacket &packet) {
  // Sound from before the first picture is left out, but for the priming the
  // first of it is decoded from.
  if (!_muxer || !_pending || packet.data.empty() ||
      packet.pts < _audioStart - _audioLead)
    return;
  PhCmafSample sample;
  sample.data = packet.data;
  sample.dts = packet.pts - _audioStart + _audioLead;
  sample.duration =
      static_cast<uint32_t>(packet.duration > 0 ? packet.duration : 1024);
  sample.keyframe = true;
  _audioEnd = sample.dts + sample.duration - _audioLead;
  _audio.push_back(std::move(sample));
  if (_audioEnd - _audioCut >= kStillSeconds * _sampleRate)
    cut();
  _host.progressed();
}

void PhMovieFile::finish() {
  if (!_muxer || !_pending)
    return;
  // Held until the recording stopped, or for one frame at least.
  const int64_t stopped =
      std::llround(_host.now() * double(kVideoTimescale)) - _videoStart;
  PhCmafSample last = *_pending;
  settlePending(std::max(stopped, last.dts + _frameTicks));
  // Kept for duration() and hasPicture().
  last.data.clear();
  last.dts += _video.back().duration;
  _pending = std::move(last);
  cut();
  // Nothing of this is written after a failure: the file stays in fragments,
  // up to where it got.
  const uint64_t index = _size;
  write(_muxer->recordingIndex(_tables));
  _writer.overwrite(PhCmafMuxer::kRecordingData,
                    PhCmafMuxer::recordingData(index));
}

double PhMovieFile::duration() const {
  if (!_pending)
    return 0.0;
  return std::max(double(_pending->dts) / double(kVideoTimescale),
                  double(_audioEnd) / _sampleRate);
}
