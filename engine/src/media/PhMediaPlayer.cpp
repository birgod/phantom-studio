#include "media/PhMediaPlayer.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "core/PhImage.hpp"
#include "core/PhLease.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransport.hpp"
#include "media/PhMediaDecoder.hpp"
#include "media/PhVideoReading.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/media/PhMovieResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr int kChunkFrames = 2048;
constexpr int kMaxVideoFrames = 16;
// How near the target a cue has to have decoded: about a frame of picture,
// and as much sound ahead of it.
constexpr double kCueTolerance = 0.05;
// How far past the clock a driven show has the pictures decoded.
constexpr double kDrivenAhead = 0.25;
// No moment to be paused at.
constexpr double kNever = std::numeric_limits<double>::infinity();
} // namespace

// Ring buffer bridging the decode thread (producer) and the audio device
// callback (consumer). Tracks consumed frames as the audio playback clock.
//
// Anchored to the mix clock (startAt), it plays what the anchor says belongs
// in each block rather than whatever is next in the ring: silence up to a start
// that falls inside the block, and a skip over whatever is behind -- the audio
// before the seek target that a keyframe seek lands on, a start told too late,
// samples that came late after the decoder fell behind. All three are the same
// correction, so a movie stays on the sample the clock gave it.
class PhMediaSoundSource : public PhAudioSource {
public:
  // `ready(holds)`: whether a block can be played, told whether the ring has
  // the whole of it: it can when what it lacks is not on its way.
  PhMediaSoundSource(int capacitySamples, int channels, int sampleRate,
                     const PhAudioServer *clock, std::string name,
                     std::function<bool(bool)> ready)
      : _ring(static_cast<size_t>(capacitySamples)),
        _scratch(static_cast<size_t>(capacitySamples)), _channels(channels),
        _sampleRate(sampleRate), _clock(clock), _name(std::move(name)),
        _ready(std::move(ready)) {}

  int channels() const { return _channels; }
  int sampleRate() const { return _sampleRate; }

  int spaceFrames() {
    std::lock_guard lock(_mtx);
    return static_cast<int>((_ring.size() - _count) / _channels);
  }

  // The media time the ring holds audio up to.
  double bufferedUntil() {
    std::lock_guard lock(_mtx);
    std::lock_guard clockLock(_clockMtx);
    return _baseSec + static_cast<double>(_blockStart + _blockFrames +
                                          _count / _channels) /
                          _sampleRate;
  }

  // `pts` is the media time of the first frame, when known. The first push
  // after a reset says where the ring starts: a seek lands where the picture
  // can start, and the sound around it need not start there too. The first
  // push after lap() is put where its time says, after what the last lap left
  // in the ring: a track a little shorter or longer than the movie would
  // otherwise move the sound off the picture by that much every lap.
  void push(const float *data, int frames, double pts) {
    std::lock_guard lock(_mtx);
    const bool fresh = std::exchange(_fresh, false);
    const bool aligning = std::exchange(_aligning, false);
    if (fresh && pts >= 0.0) {
      std::lock_guard clockLock(_clockMtx);
      _baseSec = pts;
    } else if (aligning && pts >= 0.0) {
      double end = 0.0;
      {
        std::lock_guard clockLock(_clockMtx);
        end = _baseSec + static_cast<double>(_blockStart + _blockFrames +
                                             _count / _channels) /
                             _sampleRate;
      }
      const int64_t gap = std::llround((pts - end) * _sampleRate);
      if (gap > 0) {
        for (int64_t i = 0; i < gap * _channels && _count < _ring.size(); ++i) {
          _ring[(_head + _count) % _ring.size()] = 0.0f;
          ++_count;
        }
      } else if (gap < 0) {
        const int64_t skip = std::min<int64_t>(-gap, frames);
        data += skip * _channels;
        frames -= static_cast<int>(skip);
      }
    }
    const size_t n = static_cast<size_t>(frames) * _channels;
    for (size_t i = 0; i < n && _count < _ring.size(); ++i) {
      _ring[(_head + _count) % _ring.size()] = data[i];
      ++_count;
    }
  }

  // The decoder went back to the start of a looping movie: what it pushes next
  // continues the ring rather than starting it again.
  void lap() {
    std::lock_guard lock(_mtx);
    _aligning = true;
  }

  int read(float *out, int frames, int channels) override {
    if (!_playing.load())
      return 0;
    // To be paused in this block, it gives no more than up to there: the rest
    // stays in the ring for when it goes on.
    const int64_t pause = _pauseFrame.load();
    const int64_t left =
        pause == kNoFrame ? INT64_MAX : pause - _clock->mixFrame();
    if (left <= 0)
      return 0;
    frames = static_cast<int>(std::min<int64_t>(frames, left));
    // Real time never waits here: this is the audio thread.
    if (PhShowClock::isDriven())
      PhShowClock::waitUntil(_name, [&] { return _ready(holds(frames)); });
    std::lock_guard lock(_mtx);

    // The stream was decoded at the device's layout, so the usual path writes
    // straight out of the ring. A device reopened at a different channel count
    // goes through the scratch, which is sized once at construction so the
    // mapping never allocates on the audio thread.
    float *dst = out;
    if (channels != _channels) {
      frames =
          std::min<int>(frames, static_cast<int>(_scratch.size() / _channels));
      dst = _scratch.data();
    }

    // Where the anchor puts this block, against where the ring is.
    int lead = 0;
    size_t dropped = 0;
    if (const int64_t ahead = anchorOffset(); ahead < 0) {
      lead = static_cast<int>(std::min<int64_t>(-ahead, frames));
    } else if (ahead > 0) {
      dropped = std::min(static_cast<size_t>(ahead) * _channels, _count);
      _head = (_head + dropped) % _ring.size();
      _count -= dropped;
    }
    std::fill_n(dst, static_cast<size_t>(lead) * _channels, 0.0f);

    const size_t want = static_cast<size_t>(frames - lead) * _channels;
    float *played = dst + static_cast<size_t>(lead) * _channels;
    size_t i = 0;
    for (; i < want && _count > 0; ++i) {
      played[i] = _ring[_head];
      _head = (_head + 1) % _ring.size();
      --_count;
    }
    const int producedFrames = static_cast<int>(i / _channels);
    const int written = producedFrames > 0 ? lead + producedFrames : 0;
    // It goes away within the last few milliseconds, which is no click.
    const auto fade = static_cast<int64_t>(0.005 * _sampleRate);
    for (int f = 0; left - written < fade && f < written; ++f)
      if (left - f < fade)
        for (int c = 0; c < _channels; ++c)
          dst[static_cast<size_t>(f) * _channels + c] *=
              static_cast<float>(left - f) / static_cast<float>(fade);
    if (dst != out)
      phMapAudioChannels(dst, _channels, out, channels, written);

    {
      std::lock_guard clockLock(_clockMtx);
      _blockStart += _blockFrames + dropped / _channels;
      _blockFrames = static_cast<uint64_t>(producedFrames);
      // The ring's first sample in this block plays `lead` frames into it.
      _blockTime = PhShowClock::now() +
                   std::llround(static_cast<double>(lead) / _sampleRate * 1e9);
    }
    pushTap(played, i);
    return written;
  }

  // Graph-side tap: drain everything played since the last call. Returns
  // interleaved samples (empty when nothing was played).
  std::vector<float> drainTap() {
    std::lock_guard lock(_tapMtx);
    std::vector<float> out(std::move(_tap));
    _tap.clear();
    return out;
  }

  // Flush and rebase the clock to `sec` (after a seek).
  void reset(double sec) {
    std::lock_guard lock(_mtx);
    _head = 0;
    _count = 0;
    _fresh = true;
    std::lock_guard clockLock(_clockMtx);
    _blockStart = 0;
    _blockFrames = 0;
    _baseSec = sec;
  }

  // Where playback is, in seconds. The device takes samples a block at a time
  // (10ms on WASAPI), so a count of what it has taken moves in steps, and a
  // 60fps reader sees it jump by up to a block -- which picks video frames
  // unevenly: two at once, then none. So the block last handed over is taken
  // to play out over its own duration, and the clock moves through it with
  // wall time. It stops at the block's end if the next one is late, so it never
  // runs ahead of the samples actually delivered, nor backwards.
  double clockSec() const {
    std::lock_guard clockLock(_clockMtx);
    double played = static_cast<double>(_blockStart);
    if (_blockFrames > 0) {
      const double elapsed =
          static_cast<double>(PhShowClock::now() - _blockTime) * 1e-9;
      played += std::clamp(elapsed * _sampleRate, 0.0,
                           static_cast<double>(_blockFrames));
    }
    return _baseSec + played / _sampleRate;
  }

  void setPlaying(bool playing) {
    _pauseFrame.store(kNoFrame);
    _anchored.store(false);
    _playing.store(playing);
  }

  // Play media time `position` on mix frame `mixFrame`, and keep to it. The
  // ring runs on through a loop's laps (lap()), so the anchor does not wrap.
  void startAt(int64_t mixFrame, double position) {
    _pauseFrame.store(kNoFrame);
    _anchorFrame.store(mixFrame);
    _anchorPosition.store(position);
    _anchored.store(true);
    _playing.store(true);
  }
  // Nothing from mix frame `mixFrame` on; kNoFrame lets it go on.
  void pauseAt(int64_t mixFrame) { _pauseFrame.store(mixFrame); }
  static constexpr int64_t kNoFrame = INT64_MIN;
  // The next block is taken from where the anchor then says.
  void nudge(double seconds) {
    _anchorPosition.store(_anchorPosition.load() + seconds);
  }

private:
  // Whether the ring has the whole of the next block of `frames`, with what
  // the anchor has it skip first.
  bool holds(int frames) {
    std::lock_guard lock(_mtx);
    const auto held = static_cast<int64_t>(_count / _channels);
    // Never all of it: the decoder pushes a chunk at a time.
    const auto most = static_cast<int64_t>(_ring.size() / _channels / 2);
    return held >= std::min(frames + anchorOffset(), most);
  }

  // Frames the ring is ahead of the anchor at this block's first frame:
  // positive is late (skip that much), negative is early (that much silence).
  // Requires _mtx.
  int64_t anchorOffset() const {
    if (!_anchored.load() || !_clock)
      return 0;
    const double expected =
        _anchorPosition.load() +
        static_cast<double>(_clock->mixFrame() - _anchorFrame.load()) /
            _sampleRate;
    double actual = 0.0;
    {
      std::lock_guard clockLock(_clockMtx);
      actual = _baseSec +
               static_cast<double>(_blockStart + _blockFrames) / _sampleRate;
    }
    return std::llround((expected - actual) * _sampleRate);
  }

  // Copy just-played samples into the graph tap, capped at ~0.5s so a stalled
  // graph consumer drops the oldest audio instead of growing unbounded.
  void pushTap(const float *data, size_t samples) {
    if (samples == 0)
      return;
    std::lock_guard lock(_tapMtx);
    const size_t cap = static_cast<size_t>(_sampleRate / 2) * _channels;
    _tap.insert(_tap.end(), data, data + samples);
    if (_tap.size() > cap)
      _tap.erase(_tap.begin(), _tap.begin() + (_tap.size() - cap));
  }

  std::mutex _mtx;
  std::vector<float> _ring;
  std::vector<float> _scratch; // channel mapping staging, sized once
  size_t _head = 0;
  size_t _count = 0;      // samples currently buffered
  bool _fresh = true;     // nothing pushed since the last reset
  bool _aligning = false; // nothing pushed since the last lap
  int _channels;
  int _sampleRate;
  const PhAudioServer *_clock;
  std::string _name;
  std::function<bool(bool)> _ready;
  // The playback clock: frames handed over before the latest block, that block,
  // and when it was handed over. Guarded separately from the ring so a reader
  // of the clock never waits on a decode-side push.
  mutable std::mutex _clockMtx;
  uint64_t _blockStart = 0;
  uint64_t _blockFrames = 0;
  int64_t _blockTime = 0; // PhShowClock
  double _baseSec = 0.0;
  std::atomic<bool> _playing{false};
  std::atomic<bool> _anchored{false};
  std::atomic<int64_t> _anchorFrame{0};
  std::atomic<double> _anchorPosition{0.0};
  std::atomic<int64_t> _pauseFrame{kNoFrame};

  std::mutex _tapMtx;
  std::vector<float> _tap; // interleaved, drained by the graph thread
};

struct PhMediaPlayer::Impl {
  PhRef<PhMovieResource> source;
  PhLease<PhMovieResource> use; // while active
  std::string sourcePath;       // fallback when no source ref
  bool active = false;
  bool loop = false;
  bool autoPlay = false;
  // Whether the owner takes GPU-ready compressed frames (see the decoder).
  bool acceptCompressedVideo = false;
  std::string audioBus; // empty = the master mix
  bool mute = false;
  float volume = 1.0f;
  double rate = 1.0;

  PhMediaDecoder decoder;
  PhMediaDecoder::Info info;
  bool audioEnabled = false; // audio decoded AND a device exists
  std::unique_ptr<PhMediaSoundSource> soundSource;

  std::atomic<PhPlaybackState> state{PhPlaybackState::Stopped};
  const PhAudioServer *server = nullptr;

  // Anchored to the mix clock by playAt(): the media time `anchorPosition`
  // plays at mix time `anchorTime`, and the picture follows that rather than
  // the movie's own sound or the wall.
  std::atomic<bool> anchored{false};
  std::atomic<double> anchorTime{0.0};
  std::atomic<double> anchorPosition{0.0};

  // To be paused at that moment of the mix clock, where it will have got to
  // `pausePosition`: the decode thread does it, while commands come on others.
  std::mutex commandMutex;
  std::atomic<double> pauseMoment{kNever};
  std::atomic<double> pausePosition{kNever};

  // A looping movie's laps are not wound back: every clock, every queued
  // picture and the sound ring run on past the end, each lap the movie's
  // length further on, and only position() is brought round into the movie.
  // Wound back, the decoder -- which reaches the end first, by as much as it
  // reads ahead -- would be decoding the next lap while the clock still read
  // the last one, and every picture it made would be thrown away as stale.
  // lapOffset is the decode thread's; lapped says one has happened since the
  // last seek.
  double lapOffset = 0.0;
  std::atomic<bool> lapped{false};

  // Where in the movie a clock reading is.
  double mediaTime(double t) const {
    if ((loop || lapped.load()) && info.duration > 0.0 && t >= info.duration)
      return std::fmod(t, info.duration);
    return t;
  }

  float effectiveGain() const { return mute ? 0.0f : volume; }

  std::string resolvePath() const {
    if (source && !source->sourcePath().empty())
      return source->sourcePath();
    return sourcePath;
  }

  // Video frame queue (decode thread -> render thread). `pts` is on the clocks'
  // time, laps included; `mediaPts` is where in the movie the picture is.
  struct VideoFrame {
    double pts;
    double mediaPts;
    std::shared_ptr<PhImage> image;
  };
  mutable std::mutex videoMutex;
  std::deque<VideoFrame> videoQueue;
  std::shared_ptr<PhImage> currentFrame;
  // The presentation time of currentFrame, and how many times it has changed.
  double currentPts = 0.0;
  uint64_t frameCount = 0;
  // How to read the pictures, and currentFrame read so: the one of
  // `shownCount`, by the reading of `shownRevision`.
  std::shared_ptr<const PhVideoReading> reading;
  std::shared_ptr<const PhImage> shown;
  uint64_t shownCount = 0;
  uint64_t shownRevision = 0;
  // Nothing taken since the queue was emptied (opened, or a seek). The first
  // picture then shows whatever the clock says: a decoder's first frame can be
  // stamped a little after the place it was sent to (an MP4 edit list a
  // hardware decoder does not apply), and a held clock never reaches it -- a
  // cued movie would show nothing, or what it showed before the seek.
  bool fresh = true;

  // Decode thread.
  std::jthread thread;
  std::atomic<double> seekRequest{std::nan("")};
  // Where the last seek was asked to go, and whether the decode thread has
  // got there. Its two streams' ends, mirrored for cue readiness.
  double seekTarget = 0.0;
  std::atomic<bool> seeking{false};
  std::atomic<bool> videoEnded{false};
  std::atomic<bool> audioEnded{false};

  // The show's clock (used when there is no audio master).
  std::mutex wallMutex;
  double wallBase = 0.0;
  int64_t wallStart = 0;
  bool wallRunning = false;

  std::vector<float> audioScratch;

  bool useAudioClock() const { return audioEnabled && soundSource; }

  double wallNow() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning)
      return wallBase;
    const double elapsed =
        static_cast<double>(PhShowClock::now() - wallStart) * 1e-9;
    return wallBase + elapsed * rate;
  }

  void wallSet(double sec, bool running) {
    std::lock_guard lock(wallMutex);
    wallBase = sec;
    wallStart = PhShowClock::now();
    wallRunning = running;
  }

  void wallResume() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning) {
      wallStart = PhShowClock::now();
      wallRunning = true;
    }
  }

  double masterClock() {
    return std::min(runningClock(), pausePosition.load());
  }

  double runningClock() {
    if (anchored.load())
      return anchoredClock();
    // Held: the wall clock is set where it stopped, or where a seek went.
    const PhPlaybackState st = state.load();
    if (st == PhPlaybackState::Paused || st == PhPlaybackState::Stopped)
      return wallNow();
    return useAudioClock() ? soundSource->clockSec() : wallNow();
  }

  double anchoredClock() const {
    return anchorPosition.load() +
           std::max(0.0, server->mixTime() - anchorTime.load());
  }

  // Back on the movie's own clock, from where the anchor had got to. The ring
  // is left alone: what is in it is still the next audio.
  void releaseAnchor() {
    if (!anchored.load())
      return;
    wallSet(anchoredClock(), true);
    anchored.store(false);
  }

  // The commands; each with commandMutex held.
  void goTo(double seconds) {
    seekTarget = seconds;
    seeking.store(true);
    seekRequest.store(seconds);
  }
  // It is not to be paused after all.
  void keepOn() {
    pauseMoment.store(kNever);
    pausePosition.store(kNever);
    if (soundSource)
      soundSource->pauseAt(PhMediaSoundSource::kNoFrame);
  }
  void pause() {
    const double at = masterClock();
    anchored.store(false);
    state.store(PhPlaybackState::Paused);
    wallSet(at, false);
    if (soundSource)
      soundSource->setPlaying(false);
    keepOn();
  }
  void pauseIfDue() {
    if (pauseMoment.load() == kNever || server->mixTime() < pauseMoment.load())
      return;
    const std::lock_guard lock(commandMutex);
    if (server->mixTime() < pauseMoment.load())
      return;
    if (state.load() == PhPlaybackState::Playing)
      pause();
    else
      keepOn();
  }

  void clearVideo() {
    std::lock_guard lock(videoMutex);
    videoQueue.clear();
    fresh = true;
  }

  // Move the queue's front into currentFrame. **Counting belongs with the
  // assignment**, never beside a call to this: two threads take frames -- the
  // consumer to show one, the decode thread to make room -- and a consumer
  // watching the count has to see the change whichever one caused it. Counting
  // at only one of the two call sites means the frames the other took are
  // assigned but never announced, so they are silently never displayed.
  // Requires videoMutex.
  void takeFrontLocked() {
    currentFrame = videoQueue.front().image;
    currentPts = videoQueue.front().mediaPts;
    videoQueue.pop_front();
    ++frameCount;
    fresh = false;
  }

  // currentFrame as it is to be read. Requires videoMutex.
  std::shared_ptr<const PhImage> pictureLocked() {
    // The decoder has seen to it when it converts.
    if (!reading || !currentFrame || !acceptCompressedVideo)
      return currentFrame;
    uint64_t revision = 0;
    const PhVideoReading::Choice choice = reading->get(&revision);
    if (revision != shownRevision) {
      shownRevision = revision;
      ++frameCount;
    }
    if (choice == PhVideoReading::Choice{}) {
      shown.reset();
      return currentFrame;
    }
    if (!shown || shownCount != frameCount) {
      shown = choice.read(currentFrame);
      shownCount = frameCount;
    }
    return shown;
  }

  void dropStaleVideo(double clk) {
    std::lock_guard lock(videoMutex);
    while (videoQueue.size() > 1 && videoQueue.front().pts < clk)
      takeFrontLocked();
  }

  int videoCount() {
    std::lock_guard lock(videoMutex);
    return static_cast<int>(videoQueue.size());
  }

  std::string name() const {
    return source ? source->name() : PhFilePath::shorten(resolvePath());
  }

  // Whether the picture the clock names is known: one after it has been
  // decoded, or there are no more to come.
  bool pictureSettled() {
    if (seeking.load() || !std::isnan(seekRequest.load()))
      return false;
    // Looping, the end is where the next lap's first picture comes.
    if (videoEnded.load() && !(loop && info.duration > 0.0))
      return true;
    return videoQueuedUntil() > masterClock();
  }

  // Whether a block of sound can be played: the ring holds it, or has all of
  // it that is coming.
  bool soundReady(bool holds) {
    // What it holds until a seek is done is from before it.
    if (seeking.load() || !std::isnan(seekRequest.load()))
      return false;
    if (holds)
      return true;
    if (!audioEnded.load())
      return false;
    if (!loop)
      return true;
    // The next lap's sound comes once the pictures have ended too, and until
    // they are this far on, that may be about to happen.
    return info.hasVideo && !videoEnded.load() &&
           videoQueuedUntil() > masterClock() + kDrivenAhead / 2;
  }

  // The media time the queue holds pictures up to.
  double videoQueuedUntil() {
    std::lock_guard lock(videoMutex);
    return videoQueue.empty() ? -1.0 : videoQueue.back().pts;
  }

  void doSeek(double sec) {
    videoEnded.store(false);
    audioEnded.store(false);
    lapOffset = 0.0;
    lapped.store(false);
    double landed = sec;
    decoder.seek(sec, &landed);
    clearVideo();
    if (soundSource)
      soundSource->reset(landed);
    // The picture is held at the target, not at the keyframe the seek landed
    // on, so the frames decoded on the way are let go as they arrive.
    wallSet(sec, state.load() == PhPlaybackState::Playing);
  }

  // Back to the start for the next lap, leaving what is queued and the clocks
  // where they are (see lapOffset).
  void doLap() {
    videoEnded.store(false);
    audioEnded.store(false);
    decoder.seek(0.0, nullptr);
    lapOffset += info.duration;
    lapped.store(true);
    if (soundSource)
      soundSource->lap();
  }

  void decodeLoop(std::stop_token stopToken);
};

void PhMediaPlayer::Impl::decodeLoop(std::stop_token stopToken) {
  double decVideoPts = 0.0;
  double decAudioPts = 0.0;
  bool decVideoEof = false;
  bool decAudioEof = false;
  const int audioChannels = soundSource ? soundSource->channels() : 0;
  const int audioSampleRate = soundSource ? soundSource->sampleRate() : 1;
  audioScratch.resize(static_cast<size_t>(kChunkFrames) * audioChannels);

  const bool hasVideo = info.hasVideo;
  const bool hasAudio = audioEnabled;

  while (!stopToken.stop_requested()) {
    pauseIfDue();
    double sr = seekRequest.exchange(std::nan(""));
    if (!std::isnan(sr)) {
      doSeek(sr);
      decVideoEof = decAudioEof = false;
      decVideoPts = decAudioPts = sr;
      seeking.store(false);
    }

    PhPlaybackState st = state.load();
    if (st == PhPlaybackState::Ended) {
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
      continue;
    }

    // Free video room as the clock advances even without a display consumer.
    dropStaleVideo(masterClock());

    bool wantVideo = hasVideo && !decVideoEof;
    bool wantAudio = hasAudio && !decAudioEof;

    if (!wantVideo && !wantAudio) {
      if (loop && info.duration > 0.0) {
        doLap();
        decVideoEof = decAudioEof = false;
        decVideoPts = decAudioPts = lapOffset;
      } else if (st == PhPlaybackState::Playing) {
        state.store(PhPlaybackState::Ended);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      }
      continue;
    }

    // Read whichever stream is behind in presentation time.
    bool readVideo = wantVideo;
    if (wantVideo && wantAudio)
      readVideo = decVideoPts <= decAudioPts;

    if (readVideo) {
      // Driven, the sound of a whole frame may be waited for, and it lies
      // behind the pictures of that long in the file.
      if (videoCount() >= kMaxVideoFrames &&
          (!PhShowClock::isDriven() ||
           videoQueuedUntil() > masterClock() + kDrivenAhead)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double pts = 0.0;
      auto image = decoder.readVideoFrame(&pts);
      if (!image) {
        decVideoEof = true;
        videoEnded.store(true);
        continue;
      }
      decVideoPts = pts + lapOffset;
      std::lock_guard lock(videoMutex);
      videoQueue.push_back({decVideoPts, pts, std::move(image)});
    } else {
      if (soundSource->spaceFrames() < kChunkFrames) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double firstPts = -1.0;
      int n = decoder.readAudio(audioScratch.data(), kChunkFrames, &firstPts);
      if (n <= 0) {
        decAudioEof = true;
        audioEnded.store(true);
        continue;
      }
      const double lapPts = firstPts >= 0.0 ? firstPts + lapOffset : -1.0;
      soundSource->push(audioScratch.data(), n, lapPts);
      decAudioPts = (lapPts >= 0.0 ? lapPts : decAudioPts) +
                    static_cast<double>(n) / audioSampleRate;
    }
  }
}

PhMediaPlayer::PhMediaPlayer() : _impl(std::make_unique<Impl>()) {}

PhMediaPlayer::~PhMediaPlayer() { close(); }

void PhMediaPlayer::setSource(PhRef<PhMovieResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  const bool active = _impl->active;
  if (active)
    closeMedia();
  _impl->source = source;
  if (active) {
    _impl->use = PhLease(source.shared());
    openMedia();
  }
}

PhRef<PhMovieResource> PhMediaPlayer::source() const { return _impl->source; }

void PhMediaPlayer::setSourcePath(const std::string &path) {
  if (_impl->sourcePath == path)
    return;
  const bool active = _impl->active;
  if (active)
    closeMedia();
  _impl->sourcePath = path;
  if (active)
    openMedia();
}

const std::string &PhMediaPlayer::sourcePath() const {
  return _impl->sourcePath;
}

void PhMediaPlayer::setReading(std::shared_ptr<const PhVideoReading> reading) {
  const std::lock_guard lock(_impl->videoMutex);
  _impl->reading = std::move(reading);
}

bool PhMediaPlayer::open() {
  if (_impl->active)
    return isOpen();
  _impl->use = PhLease(_impl->source.shared());
  _impl->active = true;
  openMedia();
  return isOpen();
}

void PhMediaPlayer::close() {
  if (!_impl->active)
    return;
  closeMedia();
  _impl->use.reset();
  _impl->active = false;
}

bool PhMediaPlayer::isOpen() const { return _impl->decoder.isOpen(); }

void PhMediaPlayer::openMedia() {
  const std::string path = _impl->resolvePath();
  if (_impl->decoder.isOpen() || path.empty())
    return;

  // Whether a sound card is open is not asked. The mix is rendered either
  // way -- by the device, or by the server's own clock when there is none --
  // so the audio is read, its clock runs, and an output that carries sound
  // gets it on a machine that has no speakers at all.
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  const bool wantAudio = server != nullptr;
  _impl->server = server;

  _impl->decoder.setAcceptCompressedVideo(_impl->acceptCompressedVideo);
  _impl->decoder.setReading(_impl->reading);
  // The device decides the mixing format; the decoder resamples to it.
  const PhAudioFormat format = server ? server->format() : PhAudioFormat{};
  if (!_impl->decoder.open(path, /*video*/ true, wantAudio, format.sampleRate,
                           format.channels))
    return;

  _impl->info = _impl->decoder.info();
  _impl->audioEnabled = wantAudio && _impl->info.hasAudio;
  if (_impl->audioEnabled) {
    _impl->soundSource = std::make_unique<PhMediaSoundSource>(
        format.sampleRate * format.channels, format.channels, format.sampleRate,
        server, _impl->name(),
        [impl = _impl.get()](bool holds) { return impl->soundReady(holds); });
    _impl->soundSource->setGain(_impl->effectiveGain());
    server->addSource(_impl->soundSource.get(), _impl->audioBus);
  }

  _impl->thread =
      std::jthread([this](std::stop_token st) { _impl->decodeLoop(st); });

  if (_impl->autoPlay)
    play();
}

void PhMediaPlayer::closeMedia() {
  _impl->thread.request_stop();
  if (_impl->thread.joinable())
    _impl->thread.join();

  if (_impl->soundSource) {
    if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>())
      server->removeSource(_impl->soundSource.get());
    _impl->soundSource.reset();
  }
  _impl->decoder.close();
  _impl->info = PhMediaDecoder::Info{};
  _impl->audioEnabled = false;
  _impl->keepOn();
  _impl->anchored.store(false);
  _impl->state.store(PhPlaybackState::Stopped);
  _impl->wallSet(0.0, false);
  _impl->clearVideo();
}

bool PhMediaPlayer::hasVideo() const { return _impl->info.hasVideo; }
bool PhMediaPlayer::hasAudio() const { return _impl->audioEnabled; }
int PhMediaPlayer::videoWidth() const { return _impl->info.width; }
int PhMediaPlayer::videoHeight() const { return _impl->info.height; }
double PhMediaPlayer::duration() const { return _impl->info.duration; }

void PhMediaPlayer::play() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  if (_impl->state.load() == PhPlaybackState::Ended)
    _impl->goTo(0.0);
  _impl->releaseAnchor();
  _impl->state.store(PhPlaybackState::Playing);
  _impl->wallResume();
  if (_impl->soundSource)
    _impl->soundSource->setPlaying(true);
}

void PhMediaPlayer::pause() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->pause();
}

void PhMediaPlayer::stop() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  _impl->anchored.store(false);
  _impl->state.store(PhPlaybackState::Stopped);
  if (_impl->soundSource)
    _impl->soundSource->setPlaying(false);
  _impl->goTo(0.0);
  _impl->wallSet(0.0, false);
}

void PhMediaPlayer::seek(double seconds) {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  _impl->goTo(seconds);
}

bool PhMediaPlayer::isCued() const {
  if (!isOpen())
    return true;
  if (_impl->seeking.load() || !std::isnan(_impl->seekRequest.load()))
    return false;
  // A keyframe seek lands before the target, so what has been decoded since
  // has to reach it -- a queue of frames before it is not ready.
  const double target = _impl->seekTarget;
  const bool video = !_impl->info.hasVideo || _impl->videoEnded.load() ||
                     _impl->videoQueuedUntil() >= target - kCueTolerance;
  const bool audio =
      !_impl->soundSource || _impl->audioEnded.load() ||
      _impl->soundSource->bufferedUntil() >= target + kCueTolerance;
  return video && audio;
}

void PhMediaPlayer::playAt(double mixTime, double position) {
  if (!_impl->server || !isOpen()) {
    seek(position);
    play();
    return;
  }
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  // Already cued there, the first samples are waiting in the ring; otherwise
  // the anchor skips whatever arrives late. A movie that has lapped since is
  // on a later lap's time, not the cue's.
  if (!(isCued() && _impl->seekTarget == position) || _impl->lapped.load() ||
      _impl->state.load() == PhPlaybackState::Ended)
    _impl->goTo(position);
  _impl->anchorTime.store(mixTime);
  _impl->anchorPosition.store(position);
  _impl->anchored.store(true);
  _impl->state.store(PhPlaybackState::Playing);
  if (_impl->soundSource)
    _impl->soundSource->startAt(
        std::llround(mixTime * _impl->server->sampleRate()), position);
}

bool PhMediaPlayer::pauseAt(double mixTime) {
  if (!_impl->server || !isOpen())
    return false;
  const std::lock_guard lock(_impl->commandMutex);
  if (_impl->state.load() != PhPlaybackState::Playing)
    return false;
  _impl->keepOn();
  // Anchored, it stands at the anchor's position until its start.
  const double from =
      _impl->anchored.load()
          ? std::max(_impl->server->mixTime(), _impl->anchorTime.load())
          : _impl->server->mixTime();
  // Only without a sound of its own does it go at its rate.
  const bool atRate = !_impl->anchored.load() && !_impl->useAudioClock();
  _impl->pausePosition.store(_impl->runningClock() +
                             std::max(0.0, mixTime - from) *
                                 (atRate ? _impl->rate : 1.0));
  _impl->pauseMoment.store(mixTime);
  if (_impl->soundSource)
    _impl->soundSource->pauseAt(
        std::llround(mixTime * _impl->server->sampleRate()));
  return true;
}

void PhMediaPlayer::nudge(double seconds) {
  if (!_impl->anchored.load())
    return;
  // Only commands write it, and they come from one thread at a time.
  _impl->anchorPosition.store(_impl->anchorPosition.load() + seconds);
  if (_impl->soundSource)
    _impl->soundSource->nudge(seconds);
}

PhPlaybackState PhMediaPlayer::playbackState() const {
  return _impl->state.load();
}

void PhMediaPlayer::setPlaying(bool playing) {
  if (playing)
    play();
  else
    pause();
}

double PhMediaPlayer::position() const {
  return _impl->mediaTime(_impl->masterClock());
}

void PhMediaPlayer::setLoop(bool loop) { _impl->loop = loop; }
bool PhMediaPlayer::loop() const { return _impl->loop; }

void PhMediaPlayer::setAutoPlay(bool autoPlay) { _impl->autoPlay = autoPlay; }
bool PhMediaPlayer::autoPlay() const { return _impl->autoPlay; }

void PhMediaPlayer::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  // Adding a source again is how it changes bus.
  if (_impl->soundSource)
    if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>())
      server->addSource(_impl->soundSource.get(), _impl->audioBus);
}

void PhMediaPlayer::setAcceptCompressedVideo(bool accept) {
  _impl->acceptCompressedVideo = accept;
}
bool PhMediaPlayer::acceptCompressedVideo() const {
  return _impl->acceptCompressedVideo;
}

void PhMediaPlayer::setVolume(float volume) {
  _impl->volume = volume;
  if (_impl->soundSource)
    _impl->soundSource->setGain(_impl->effectiveGain());
}
float PhMediaPlayer::volume() const { return _impl->volume; }

void PhMediaPlayer::setMute(bool mute) {
  _impl->mute = mute;
  if (_impl->soundSource)
    _impl->soundSource->setGain(_impl->effectiveGain());
}
bool PhMediaPlayer::mute() const { return _impl->mute; }

void PhMediaPlayer::setRate(double rate) { _impl->rate = rate; }
double PhMediaPlayer::rate() const { return _impl->rate; }

uint64_t PhMediaPlayer::frameCount() const {
  std::lock_guard lock(_impl->videoMutex);
  return _impl->frameCount;
}

PhVideoFrame PhMediaPlayer::acquireFrame() {
  if (PhShowClock::isDriven() && _impl->info.hasVideo)
    PhShowClock::waitUntil(_impl->name(),
                           [this] { return _impl->pictureSettled(); });
  const double clk = _impl->masterClock();
  std::lock_guard lock(_impl->videoMutex);
  while (!_impl->videoQueue.empty() && _impl->videoQueue.front().pts <= clk)
    _impl->takeFrontLocked();
  if (_impl->fresh && !_impl->videoQueue.empty())
    _impl->takeFrontLocked();
  // The decoder allocates these; wrapping rather than copying is what keeps
  // that an implementation detail of the decode path. Pooling there is the
  // remaining half of this change.
  return phVideoFrameFromImage(_impl->pictureLocked(), _impl->currentPts);
}

std::shared_ptr<PhAudioBuffer> PhMediaPlayer::acquireAudioBuffer() {
  if (!_impl->soundSource)
    return nullptr;
  std::vector<float> samples = _impl->soundSource->drainTap();
  if (samples.empty())
    return nullptr;
  const int64_t ptsNs = static_cast<int64_t>(position() * 1'000'000'000.0);
  return std::make_shared<PhAudioBuffer>(
      std::move(samples), _impl->soundSource->channels(),
      _impl->soundSource->sampleRate(), ptsNs);
}

PH_REGISTRATION {
  PhEnum<PhPlaybackState>("PlaybackState")
      .module("Media")
      .value("Stopped", PhPlaybackState::Stopped)
      .value("Playing", PhPlaybackState::Playing)
      .value("Paused", PhPlaybackState::Paused)
      .value("Ended", PhPlaybackState::Ended);
}
