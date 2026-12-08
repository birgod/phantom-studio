#include "PhHlsStream.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr double kVideoTimescale = 90000.0;
// Segments listed with their parts: LL-HLS asks for those within the last
// three target durations of the live edge.
constexpr size_t kSegmentsWithParts = 4;
// Segments kept past the playlist window, for a client that read the
// playlist just before it moved on.
constexpr size_t kGrace = 2;

std::string fixed(double value, int digits) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.*f", digits, value);
  return buf;
}

} // namespace

PhHlsStream::PhHlsStream(Settings settings) : _settings(settings) {}

PhHlsStream::~PhHlsStream() { abort(); }

void PhHlsStream::configure(const Video &video,
                            const std::optional<Audio> &audio) {
  std::lock_guard lock(_mutex);
  if (_muxer && _video == video && _audio == audio)
    return;
  if (_started) {
    // The open segment ends with the old tracks; what follows is a new
    // stream as far as a decoder is concerned.
    if (_pendingVideo) {
      _pendingVideo->duration =
          _partVideo.empty() ? 3000 : _partVideo.back().duration;
      _partVideoDuration += _pendingVideo->duration / kVideoTimescale;
      _partVideo.push_back(std::move(*_pendingVideo));
      _pendingVideo.reset();
    }
    closePart(false);
    if (!_segments.empty() && !_segments.back().complete) {
      if (_segments.back().parts.empty())
        _segments.pop_back(); // nothing in it
      else
        _segments.back().complete = true;
    }
    _nextDiscontinuity = true;
  }
  _video = video;
  _audio = audio;
  std::vector<PhCmafTrack> tracks;
  PhCmafTrack v;
  v.video = true;
  v.timescale = static_cast<uint32_t>(kVideoTimescale);
  v.width = video.width;
  v.height = video.height;
  v.config = video.avcC;
  tracks.push_back(std::move(v));
  if (audio) {
    PhCmafTrack a;
    a.video = false;
    a.timescale = static_cast<uint32_t>(audio->sampleRate);
    a.sampleRate = audio->sampleRate;
    a.channels = audio->channels;
    a.config = audio->audioSpecificConfig;
    tracks.push_back(std::move(a));
  }
  _muxer = std::make_unique<PhCmafMuxer>(std::move(tracks));
  _inits[++_initId] = _muxer->initSegment();
  _started = false;
  _partVideo.clear();
  _partAudio.clear();
  _partVideoDuration = 0.0;
  _changed.notify_all();
}

void PhHlsStream::openSegment() {
  Segment segment;
  segment.msn = _nextMsn++;
  segment.initId = _initId;
  segment.discontinuity = _nextDiscontinuity;
  _nextDiscontinuity = false;
  _segments.push_back(std::move(segment));
}

void PhHlsStream::addVideo(const uint8_t *data, size_t size, int64_t pts,
                           int64_t dts, bool keyframe) {
  std::lock_guard lock(_mutex);
  if (!_muxer || _ended || !data || size == 0)
    return;
  PhCmafSample sample;
  sample.data.assign(data, data + size);
  sample.dts = dts;
  sample.ctsOffset = static_cast<int32_t>(pts - dts);
  sample.keyframe = keyframe;

  if (!_started) {
    if (!keyframe)
      return; // a segment starts at a keyframe, and so does the stream
    _started = true;
    _firstVideoDts = dts;
    openSegment();
    _partIndependent = true;
    _pendingVideo = std::move(sample);
    return;
  }

  // The new sample fixes the duration of the one before it.
  _pendingVideo->duration =
      static_cast<uint32_t>(std::max<int64_t>(1, dts - _pendingVideo->dts));
  _partVideoDuration += _pendingVideo->duration / kVideoTimescale;
  _partVideo.push_back(std::move(*_pendingVideo));
  _pendingVideo.reset();

  // Cut before the new sample: a keyframe near the target ends the segment,
  // otherwise a part long enough ends the part.
  const double segmentSoFar = _segments.back().duration + _partVideoDuration;
  if (keyframe &&
      segmentSoFar >= _settings.segmentDuration - _settings.partDuration / 2)
    closePart(true);
  else if (_partVideoDuration >= _settings.partDuration - 1e-3)
    closePart(false);
  if (_partVideo.empty())
    _partIndependent = keyframe;
  _pendingVideo = std::move(sample);
}

void PhHlsStream::addAudio(const uint8_t *data, size_t size, int64_t pts,
                           int64_t duration) {
  std::lock_guard lock(_mutex);
  if (!_muxer || !_audio || !_started || _ended || !data || size == 0)
    return;
  // Sound from before the first picture has no segment to go in.
  if (pts * kVideoTimescale <
      static_cast<double>(_firstVideoDts) * _audio->sampleRate)
    return;
  PhCmafSample sample;
  sample.data.assign(data, data + size);
  sample.dts = pts;
  sample.duration = static_cast<uint32_t>(duration > 0 ? duration : 1024);
  sample.keyframe = true;
  _partAudio.push_back(std::move(sample));
}

void PhHlsStream::closePart(bool closeSegment) {
  if (_segments.empty())
    return;
  Segment &current = _segments.back();
  if (!_partVideo.empty() || !_partAudio.empty()) {
    Part part;
    part.bytes =
        _muxer->fragment({_partVideo, _partAudio}, current.parts.empty());
    part.duration = _partVideoDuration;
    part.independent = _partIndependent;
    current.parts.push_back(std::move(part));
    current.duration += _partVideoDuration;
  }
  _partVideo.clear();
  _partAudio.clear();
  _partVideoDuration = 0.0;
  _partIndependent = false;
  if (closeSegment) {
    current.complete = true;
    trim();
    openSegment();
  }
  _changed.notify_all();
}

void PhHlsStream::trim() {
  size_t complete = 0;
  for (const auto &s : _segments)
    complete += s.complete ? 1 : 0;
  while (complete > static_cast<size_t>(_settings.window) + kGrace) {
    if (_segments.front().discontinuity)
      ++_discontinuitiesDropped;
    _segments.pop_front();
    --complete;
  }
  // Init segments nothing refers to any more.
  for (auto it = _inits.begin(); it != _inits.end();) {
    const bool used =
        it->first == _initId ||
        std::any_of(_segments.begin(), _segments.end(),
                    [&](const Segment &s) { return s.initId == it->first; });
    it = used ? std::next(it) : _inits.erase(it);
  }
}

void PhHlsStream::finish() {
  std::lock_guard lock(_mutex);
  if (!_started || _ended)
    return;
  if (_pendingVideo) {
    _pendingVideo->duration =
        _partVideo.empty() ? 3000 : _partVideo.back().duration;
    _partVideoDuration += _pendingVideo->duration / kVideoTimescale;
    _partVideo.push_back(std::move(*_pendingVideo));
    _pendingVideo.reset();
  }
  closePart(false);
  if (!_segments.empty()) {
    if (_segments.back().parts.empty())
      _segments.pop_back();
    else
      _segments.back().complete = true;
  }
  _ended = true;
  _changed.notify_all();
}

void PhHlsStream::abort() {
  std::lock_guard lock(_mutex);
  _aborted = true;
  _changed.notify_all();
}

PhHlsStream::Segment *PhHlsStream::find(int64_t msn) {
  for (auto &s : _segments)
    if (s.msn == msn)
      return &s;
  return nullptr;
}

bool PhHlsStream::ready(int64_t msn, int part) {
  if (_segments.empty())
    return false;
  if (msn < _segments.front().msn)
    return true; // gone already: answer with what there is
  const Segment *s = find(msn);
  if (!s)
    return false;
  if (part < 0)
    return s->complete;
  return static_cast<int>(s->parts.size()) > part || s->complete;
}

std::chrono::milliseconds PhHlsStream::waitLimit() const {
  return std::chrono::milliseconds(
      static_cast<int64_t>(_settings.segmentDuration * 3000.0));
}

std::string PhHlsStream::playlist(int64_t msn, int part) {
  std::unique_lock lock(_mutex);
  if (msn >= 0)
    _changed.wait_for(lock, waitLimit(),
                      [&] { return _aborted || _ended || ready(msn, part); });

  // The listed window: the last `window` complete segments and the open one.
  size_t first = 0;
  {
    size_t complete = 0;
    for (size_t i = _segments.size(); i-- > 0;) {
      if (_segments[i].complete &&
          ++complete > static_cast<size_t>(_settings.window)) {
        first = i + 1;
        break;
      }
    }
  }
  int64_t discontinuities = _discontinuitiesDropped;
  for (size_t i = 0; i < first; ++i)
    discontinuities += _segments[i].discontinuity ? 1 : 0;

  double longest = _settings.segmentDuration;
  for (const auto &s : _segments)
    if (s.complete)
      longest = std::max(longest, s.duration);
  const int target = static_cast<int>(std::ceil(longest - 1e-3));

  std::string out = "#EXTM3U\n#EXT-X-VERSION:9\n";
  out += "#EXT-X-TARGETDURATION:" + std::to_string(target) + "\n";
  out +=
      "#EXT-X-PART-INF:PART-TARGET=" + fixed(_settings.partDuration, 3) + "\n";
  out += "#EXT-X-SERVER-CONTROL:CAN-BLOCK-RELOAD=YES,PART-HOLD-BACK=" +
         fixed(_settings.partDuration * 3, 3) +
         ",HOLD-BACK=" + fixed(target * 3.0, 3) + "\n";
  const int64_t firstMsn =
      first < _segments.size() ? _segments[first].msn : _nextMsn;
  out += "#EXT-X-MEDIA-SEQUENCE:" + std::to_string(firstMsn) + "\n";
  out +=
      "#EXT-X-DISCONTINUITY-SEQUENCE:" + std::to_string(discontinuities) + "\n";

  const size_t withParts = _segments.size() > kSegmentsWithParts
                               ? _segments.size() - kSegmentsWithParts
                               : 0;
  for (size_t i = first; i < _segments.size(); ++i) {
    const Segment &s = _segments[i];
    if (s.discontinuity && i != first)
      out += "#EXT-X-DISCONTINUITY\n";
    if (i == first || s.discontinuity)
      out += "#EXT-X-MAP:URI=\"init" + std::to_string(s.initId) + ".mp4\"\n";
    if (i >= withParts) {
      for (size_t p = 0; p < s.parts.size(); ++p) {
        out += "#EXT-X-PART:DURATION=" + fixed(s.parts[p].duration, 5) +
               ",URI=\"part" + std::to_string(s.msn) + "." + std::to_string(p) +
               ".m4s\"";
        if (s.parts[p].independent)
          out += ",INDEPENDENT=YES";
        out += "\n";
      }
    }
    if (s.complete) {
      out += "#EXTINF:" + fixed(s.duration, 5) + ",\nseg" +
             std::to_string(s.msn) + ".m4s\n";
    } else if (!_ended) {
      out += "#EXT-X-PRELOAD-HINT:TYPE=PART,URI=\"part" +
             std::to_string(s.msn) + "." + std::to_string(s.parts.size()) +
             ".m4s\"\n";
    }
  }
  if (_ended)
    out += "#EXT-X-ENDLIST\n";
  return out;
}

bool PhHlsStream::initSegment(int id, std::vector<uint8_t> &out) {
  std::lock_guard lock(_mutex);
  auto it = _inits.find(id);
  if (it == _inits.end())
    return false;
  out = it->second;
  return true;
}

bool PhHlsStream::segment(int64_t msn, std::vector<uint8_t> &out) {
  std::unique_lock lock(_mutex);
  // A client may ask for the segment the playlist just announced as coming.
  _changed.wait_for(lock, waitLimit(),
                    [&] { return _aborted || _ended || ready(msn, -1); });
  const Segment *s = find(msn);
  if (!s || !s->complete)
    return false;
  out.clear();
  for (const auto &p : s->parts)
    out.insert(out.end(), p.bytes.begin(), p.bytes.end());
  return true;
}

bool PhHlsStream::part(int64_t msn, int index, std::vector<uint8_t> &out) {
  std::unique_lock lock(_mutex);
  _changed.wait_for(lock, waitLimit(),
                    [&] { return _aborted || _ended || ready(msn, index); });
  const Segment *s = find(msn);
  if (!s || index < 0 || index >= static_cast<int>(s->parts.size()))
    return false;
  out = s->parts[index].bytes;
  return true;
}

int64_t PhHlsStream::latestSegment() const {
  std::lock_guard lock(_mutex);
  for (auto it = _segments.rbegin(); it != _segments.rend(); ++it)
    if (it->complete)
      return it->msn;
  return -1;
}

bool PhHlsStream::started() const {
  std::lock_guard lock(_mutex);
  return _started;
}
