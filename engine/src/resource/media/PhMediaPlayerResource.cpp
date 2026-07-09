#include "PhMediaPlayerResource.hpp"
#include "PhAssetServer.hpp"
#include "PhAudioBuffer.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhMediaDecoder.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTypeRegistry.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace {
constexpr int kSampleRate = PhAudioServer::kSampleRate;
constexpr int kChannels = PhAudioServer::kChannels;
constexpr int kChunkFrames = 2048;
constexpr int kMaxVideoFrames = 16;
using Clock = std::chrono::steady_clock;
} // namespace

// Ring buffer bridging the decode thread (producer) and the audio device
// callback (consumer). Tracks consumed frames as the audio playback clock.
class PhMediaAudioSource : public PhAudioSource {
public:
  PhMediaAudioSource(int capacitySamples, int channels)
      : _ring(static_cast<size_t>(capacitySamples)), _channels(channels) {}

  int spaceFrames() {
    std::lock_guard lock(_mtx);
    return static_cast<int>((_ring.size() - _count) / _channels);
  }

  void push(const float *data, int frames) {
    std::lock_guard lock(_mtx);
    const size_t n = static_cast<size_t>(frames) * _channels;
    for (size_t i = 0; i < n && _count < _ring.size(); ++i) {
      _ring[(_head + _count) % _ring.size()] = data[i];
      ++_count;
    }
  }

  int read(float *out, int frames, int channels) override {
    if (!_playing.load() || channels != _channels)
      return 0;
    std::lock_guard lock(_mtx);
    const size_t want = static_cast<size_t>(frames) * channels;
    size_t i = 0;
    for (; i < want && _count > 0; ++i) {
      out[i] = _ring[_head];
      _head = (_head + 1) % _ring.size();
      --_count;
    }
    const int producedFrames = static_cast<int>(i / channels);
    _consumed.fetch_add(static_cast<uint64_t>(producedFrames));
    pushTap(out, i);
    return producedFrames;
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
    _consumed.store(0);
    _baseSec.store(sec);
  }

  double clockSec() const {
    return _baseSec.load() +
           static_cast<double>(_consumed.load()) / kSampleRate;
  }

  void setPlaying(bool playing) { _playing.store(playing); }

private:
  // Copy just-played samples into the graph tap, capped at ~0.5s so a stalled
  // graph consumer drops the oldest audio instead of growing unbounded.
  void pushTap(const float *data, size_t samples) {
    if (samples == 0)
      return;
    std::lock_guard lock(_tapMtx);
    const size_t cap = static_cast<size_t>(kSampleRate / 2) * _channels;
    _tap.insert(_tap.end(), data, data + samples);
    if (_tap.size() > cap)
      _tap.erase(_tap.begin(), _tap.begin() + (_tap.size() - cap));
  }

  std::mutex _mtx;
  std::vector<float> _ring;
  size_t _head = 0;
  size_t _count = 0; // samples currently buffered
  int _channels;
  std::atomic<uint64_t> _consumed{0};
  std::atomic<double> _baseSec{0.0};
  std::atomic<bool> _playing{false};

  std::mutex _tapMtx;
  std::vector<float> _tap; // interleaved, drained by the graph thread
};

struct PhMediaPlayerResource::Impl {
  PhResourceRef<PhMediaSourceResource> source;
  std::string sourcePath; // fallback when no source ref
  bool loop = false;
  bool autoPlay = false;
  float volume = 1.0f;
  float rate = 1.0f;

  PhMediaDecoder decoder;
  PhMediaDecoder::Info info;
  bool audioEnabled = false; // audio decoded AND a device exists
  std::unique_ptr<PhMediaAudioSource> audioSource;

  std::atomic<State> state{State::Stopped};
  std::atomic<ClockMode> clockMode{ClockMode::Internal};
  std::atomic<double> externalTime{0.0};

  std::string resolvePath() const {
    if (source && !source->getSourcePath().empty())
      return source->getSourcePath();
    return sourcePath;
  }

  // Video frame queue (decode thread -> render thread).
  struct VideoFrame {
    double pts;
    std::shared_ptr<PhImage> image;
  };
  std::mutex videoMutex;
  std::deque<VideoFrame> videoQueue;
  std::shared_ptr<PhImage> currentFrame;

  // Decode thread.
  std::jthread thread;
  std::atomic<double> seekRequest{std::nan("")};

  // Wall clock (used when there is no audio master).
  std::mutex wallMutex;
  double wallBase = 0.0;
  Clock::time_point wallStart;
  bool wallRunning = false;

  std::vector<float> audioScratch;

  bool useAudioClock() const { return audioEnabled && audioSource; }

  double wallNow() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning)
      return wallBase;
    double elapsed =
        std::chrono::duration<double>(Clock::now() - wallStart).count();
    return wallBase + elapsed * rate;
  }

  void wallSet(double sec, bool running) {
    std::lock_guard lock(wallMutex);
    wallBase = sec;
    wallStart = Clock::now();
    wallRunning = running;
  }

  void wallResume() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning) {
      wallStart = Clock::now();
      wallRunning = true;
    }
  }

  void wallPause() {
    std::lock_guard lock(wallMutex);
    if (wallRunning) {
      double elapsed =
          std::chrono::duration<double>(Clock::now() - wallStart).count();
      wallBase += elapsed * rate;
      wallRunning = false;
    }
  }

  double masterClock() {
    if (clockMode.load() == ClockMode::External)
      return externalTime.load();
    return useAudioClock() ? audioSource->clockSec() : wallNow();
  }

  void clearVideo() {
    std::lock_guard lock(videoMutex);
    videoQueue.clear();
  }

  void dropStaleVideo(double clk) {
    std::lock_guard lock(videoMutex);
    while (videoQueue.size() > 1 && videoQueue.front().pts < clk) {
      currentFrame = videoQueue.front().image;
      videoQueue.pop_front();
    }
  }

  int videoCount() {
    std::lock_guard lock(videoMutex);
    return static_cast<int>(videoQueue.size());
  }

  void doSeek(double sec) {
    double landed = sec;
    decoder.seek(sec, &landed);
    clearVideo();
    if (audioSource)
      audioSource->reset(landed);
    wallSet(landed, state.load() == State::Playing);
  }

  void decodeLoop(std::stop_token stopToken);
};

void PhMediaPlayerResource::Impl::decodeLoop(std::stop_token stopToken) {
  double decVideoPts = 0.0;
  double decAudioPts = 0.0;
  bool decVideoEof = false;
  bool decAudioEof = false;
  audioScratch.resize(static_cast<size_t>(kChunkFrames) * kChannels);

  const bool hasVideo = info.hasVideo;
  const bool hasAudio = audioEnabled;

  while (!stopToken.stop_requested()) {
    double sr = seekRequest.exchange(std::nan(""));
    if (!std::isnan(sr)) {
      doSeek(sr);
      decVideoEof = decAudioEof = false;
      decVideoPts = decAudioPts = sr;
    }

    State st = state.load();
    if (st == State::Ended) {
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
      continue;
    }

    // Free video room as the clock advances even without a display consumer.
    dropStaleVideo(masterClock());

    bool wantVideo = hasVideo && !decVideoEof;
    bool wantAudio = hasAudio && !decAudioEof;

    if (!wantVideo && !wantAudio) {
      if (loop) {
        doSeek(0.0);
        decVideoEof = decAudioEof = false;
        decVideoPts = decAudioPts = 0.0;
      } else if (st == State::Playing) {
        state.store(State::Ended);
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
      if (videoCount() >= kMaxVideoFrames) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double pts = 0.0;
      auto image = decoder.readVideoFrame(&pts);
      if (!image) {
        decVideoEof = true;
        continue;
      }
      decVideoPts = pts;
      std::lock_guard lock(videoMutex);
      videoQueue.push_back({pts, std::move(image)});
    } else {
      if (audioSource->spaceFrames() < kChunkFrames) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double firstPts = -1.0;
      int n = decoder.readAudio(audioScratch.data(), kChunkFrames, &firstPts);
      if (n <= 0) {
        decAudioEof = true;
        continue;
      }
      audioSource->push(audioScratch.data(), n);
      decAudioPts = (firstPts >= 0.0 ? firstPts : decAudioPts) +
                    static_cast<double>(n) / kSampleRate;
    }
  }
}

PhMediaPlayerResource::PhMediaPlayerResource()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerResource::~PhMediaPlayerResource() { disable(); }

void PhMediaPlayerResource::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  const bool active = isEnabled();
  if (active)
    closeMedia();
  _impl->source.set(source.shared());
  if (active)
    openMedia();
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhMediaPlayerResource::getSource() const {
  return _impl->source.shared();
}

void PhMediaPlayerResource::setSourcePath(const std::string &path) {
  if (_impl->sourcePath == path)
    return;
  const bool active = isEnabled();
  if (active)
    closeMedia();
  _impl->sourcePath = path;
  if (active)
    openMedia();
  notifyPropertyChanged("sourcePath");
}

const std::string &PhMediaPlayerResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhMediaPlayerResource::loadSource(const std::string &path) {
  // Instance-backed resource: `path` is this player's .res data file, not a
  // media file. Restore our serialized state (source ref, loop, volume, ...).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhMediaPlayerResource>(), path);
}

void PhMediaPlayerResource::openMedia() {
  const std::string path = _impl->resolvePath();
  if (_impl->decoder.isOpen() || path.empty())
    return;

  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  const bool wantAudio = server && server->isDeviceOpen();

  if (!_impl->decoder.open(path, /*video*/ true, wantAudio, kSampleRate,
                           kChannels))
    return;

  _impl->info = _impl->decoder.info();
  _impl->audioEnabled = wantAudio && _impl->info.hasAudio;
  if (_impl->audioEnabled) {
    _impl->audioSource = std::make_unique<PhMediaAudioSource>(
        kSampleRate * kChannels, kChannels);
    _impl->audioSource->setGain(_impl->volume);
    server->addSource(_impl->audioSource.get());
  }

  _impl->thread =
      std::jthread([this](std::stop_token st) { _impl->decodeLoop(st); });

  if (_impl->autoPlay)
    play();
}

void PhMediaPlayerResource::closeMedia() {
  _impl->thread.request_stop();
  if (_impl->thread.joinable())
    _impl->thread.join();

  if (_impl->audioSource) {
    if (auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>())
      server->removeSource(_impl->audioSource.get());
    _impl->audioSource.reset();
  }
  _impl->decoder.close();
  _impl->info = PhMediaDecoder::Info{};
  _impl->audioEnabled = false;
  _impl->state.store(State::Stopped);
  _impl->wallSet(0.0, false);
  _impl->clearVideo();
}

void PhMediaPlayerResource::onEnable() {
  _impl->source.setActive(true);
  openMedia();
}

void PhMediaPlayerResource::onDisable() {
  closeMedia();
  _impl->source.setActive(false);
}

bool PhMediaPlayerResource::hasVideo() const { return _impl->info.hasVideo; }
bool PhMediaPlayerResource::hasAudio() const { return _impl->audioEnabled; }
int PhMediaPlayerResource::videoWidth() const { return _impl->info.width; }
int PhMediaPlayerResource::videoHeight() const { return _impl->info.height; }
double PhMediaPlayerResource::duration() const { return _impl->info.duration; }

void PhMediaPlayerResource::play() {
  if (_impl->state.load() == State::Ended)
    seek(0.0);
  const State previous = _impl->state.load();
  _impl->state.store(State::Playing);
  _impl->wallResume();
  if (_impl->audioSource)
    _impl->audioSource->setPlaying(true);
  if (previous != State::Playing)
    notifyPropertyChanged("playing");
}

void PhMediaPlayerResource::pause() {
  const State previous = _impl->state.load();
  _impl->state.store(State::Paused);
  _impl->wallPause();
  if (_impl->audioSource)
    _impl->audioSource->setPlaying(false);
  if (previous == State::Playing)
    notifyPropertyChanged("playing");
}

void PhMediaPlayerResource::stop() {
  const State previous = _impl->state.load();
  _impl->state.store(State::Stopped);
  if (_impl->audioSource)
    _impl->audioSource->setPlaying(false);
  _impl->seekRequest.store(0.0);
  _impl->wallSet(0.0, false);
  if (previous == State::Playing)
    notifyPropertyChanged("playing");
}

void PhMediaPlayerResource::seek(double seconds) {
  _impl->seekRequest.store(seconds);
}

PhMediaPlayerResource::State PhMediaPlayerResource::getState() const {
  return _impl->state.load();
}

bool PhMediaPlayerResource::isPlaying() const {
  return _impl->state.load() == State::Playing;
}

void PhMediaPlayerResource::setPlaying(bool playing) {
  if (playing)
    play();
  else
    pause();
}

double PhMediaPlayerResource::position() const { return _impl->masterClock(); }

void PhMediaPlayerResource::setClockMode(ClockMode mode) {
  if (_impl->clockMode.load() == mode)
    return;
  _impl->clockMode.store(mode);
  notifyPropertyChanged("clockMode");
}
PhMediaPlayerResource::ClockMode PhMediaPlayerResource::getClockMode() const {
  return _impl->clockMode.load();
}
void PhMediaPlayerResource::setExternalTime(double seconds) {
  // Frame selection (acquireFrame) honors this immediately. Driving decode/
  // seek to follow large jumps (timeline scrubbing) is a timeline-time TODO.
  _impl->externalTime.store(seconds);
  notifyPropertyChanged("externalTime");
}

void PhMediaPlayerResource::setLoop(bool loop) {
  if (_impl->loop == loop)
    return;
  _impl->loop = loop;
  notifyPropertyChanged("loop");
}
bool PhMediaPlayerResource::getLoop() const { return _impl->loop; }
void PhMediaPlayerResource::setAutoPlay(bool autoPlay) {
  if (_impl->autoPlay == autoPlay)
    return;
  _impl->autoPlay = autoPlay;
  notifyPropertyChanged("autoPlay");
}
bool PhMediaPlayerResource::getAutoPlay() const { return _impl->autoPlay; }

void PhMediaPlayerResource::setVolume(float volume) {
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  if (_impl->audioSource)
    _impl->audioSource->setGain(volume);
  notifyPropertyChanged("volume");
}
float PhMediaPlayerResource::getVolume() const { return _impl->volume; }

void PhMediaPlayerResource::setRate(float rate) {
  if (_impl->rate == rate)
    return;
  _impl->rate = rate;
  notifyPropertyChanged("rate");
}
float PhMediaPlayerResource::getRate() const { return _impl->rate; }

std::shared_ptr<PhImage> PhMediaPlayerResource::acquireFrame() {
  const double clk = _impl->masterClock();
  std::lock_guard lock(_impl->videoMutex);
  while (!_impl->videoQueue.empty() && _impl->videoQueue.front().pts <= clk) {
    _impl->currentFrame = _impl->videoQueue.front().image;
    _impl->videoQueue.pop_front();
  }
  return _impl->currentFrame;
}

std::shared_ptr<PhAudioBuffer> PhMediaPlayerResource::acquireAudioBuffer() {
  if (!_impl->audioSource)
    return nullptr;
  std::vector<float> samples = _impl->audioSource->drainTap();
  if (samples.empty())
    return nullptr;
  const int64_t ptsNs =
      static_cast<int64_t>(_impl->masterClock() * 1'000'000'000.0);
  return std::make_shared<PhAudioBuffer>(std::move(samples),
                                         PhAudioServer::kChannels,
                                         PhAudioServer::kSampleRate, ptsNs);
}

PH_REGISTRATION {
  PhType<PhMediaPlayerResource>("PhMediaPlayerResource")
      .constructor<>()
      .base_class<PhResource>()
      .property("source", &PhMediaPlayerResource::getSource,
                &PhMediaPlayerResource::setSource)
      .property("loop", &PhMediaPlayerResource::getLoop,
                &PhMediaPlayerResource::setLoop)
      .property("autoPlay", &PhMediaPlayerResource::getAutoPlay,
                &PhMediaPlayerResource::setAutoPlay)
      .property("volume", &PhMediaPlayerResource::getVolume,
                &PhMediaPlayerResource::setVolume)
      .property("rate", &PhMediaPlayerResource::getRate,
                &PhMediaPlayerResource::setRate)
      .property("playing", &PhMediaPlayerResource::isPlaying,
                &PhMediaPlayerResource::setPlaying)
      .property_meta("transient", true) // runtime state, not persisted
      .readonly_property("duration", &PhMediaPlayerResource::duration)
      .readonly_property("hasVideo", &PhMediaPlayerResource::hasVideo)
      .readonly_property("hasAudio", &PhMediaPlayerResource::hasAudio)
      .method("play", &PhMediaPlayerResource::play)
      .method("pause", &PhMediaPlayerResource::pause)
      .method("stop", &PhMediaPlayerResource::stop)
      .method("seek", &PhMediaPlayerResource::seek);
}
