#include "PhAudioClip.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhEngine.hpp"
#include "PhMediaDecoder.hpp"
#include "PhReflection.hpp"
#include <cstring>
#include <vector>

// Plays a clip's shared PCM once through the mixer.
class PhAudioClipVoice : public PhAudioSource {
public:
  PhAudioClipVoice(std::shared_ptr<const std::vector<float>> pcm, int channels)
      : _pcm(std::move(pcm)), _channels(channels) {}

  int read(float *out, int frames, int channels) override {
    if (channels != _channels)
      return 0;
    const size_t total = _pcm->size();
    const size_t want = static_cast<size_t>(frames) * channels;
    const size_t avail = total - _cursor;
    const size_t n = want < avail ? want : avail;
    std::memcpy(out, _pcm->data() + _cursor, n * sizeof(float));
    _cursor += n;
    return static_cast<int>(n / channels);
  }

  bool isFinished() const override { return _cursor >= _pcm->size(); }

private:
  std::shared_ptr<const std::vector<float>> _pcm;
  int _channels;
  size_t _cursor = 0;
};

struct PhAudioClip::Impl {
  std::string sourcePath;
  std::shared_ptr<std::vector<float>> pcm; // interleaved, kChannels
  int channels = PhAudioServer::kChannels;
  int sampleRate = PhAudioServer::kSampleRate;
};

PhAudioClip::PhAudioClip() : _impl(std::make_unique<Impl>()) {}

PhAudioClip::~PhAudioClip() = default;

void PhAudioClip::setSourcePath(const std::string &path) {
  _impl->sourcePath = path;
  _impl->pcm.reset();
}

const std::string &PhAudioClip::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhAudioClip::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhAudioClip::onLoad() {
  if (_impl->pcm || _impl->sourcePath.empty())
    return;

  PhMediaDecoder decoder;
  if (!decoder.open(_impl->sourcePath, /*video*/ false, /*audio*/ true,
                    PhAudioServer::kSampleRate, PhAudioServer::kChannels))
    return;
  if (!decoder.info().hasAudio)
    return;

  auto pcm = std::make_shared<std::vector<float>>();
  const int channels = PhAudioServer::kChannels;
  const int chunkFrames = 4096;
  std::vector<float> chunk(static_cast<size_t>(chunkFrames) * channels);
  for (;;) {
    int frames = decoder.readAudio(chunk.data(), chunkFrames);
    if (frames <= 0)
      break;
    pcm->insert(pcm->end(), chunk.begin(),
                chunk.begin() + static_cast<size_t>(frames) * channels);
  }

  _impl->pcm = std::move(pcm);
  _impl->channels = channels;
  _impl->sampleRate = PhAudioServer::kSampleRate;
  setSize(_impl->pcm->size() * sizeof(float));
}

int PhAudioClip::frameCount() const {
  return _impl->pcm ? static_cast<int>(_impl->pcm->size() / _impl->channels) : 0;
}

int PhAudioClip::channels() const { return _impl->channels; }

int PhAudioClip::sampleRate() const { return _impl->sampleRate; }

double PhAudioClip::duration() const {
  return _impl->sampleRate > 0
             ? static_cast<double>(frameCount()) / _impl->sampleRate
             : 0.0;
}

bool PhAudioClip::play(float gain) {
  if (!_impl->pcm)
    load();
  if (!_impl->pcm || _impl->pcm->empty())
    return false;

  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server || !server->isDeviceOpen())
    return false;

  auto voice = std::make_shared<PhAudioClipVoice>(_impl->pcm, _impl->channels);
  voice->setGain(gain);
  server->playOneShot(std::move(voice));
  return true;
}

PH_REGISTRATION {
  PhType<PhAudioClip>("PhAudioClip")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "wav mp3 ogg flac aac m4a")
      .property("sourcePath", &PhAudioClip::getSourcePath,
                &PhAudioClip::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Audio (*.wav *.mp3 *.ogg *.flac *.aac *.m4a)")
      .readonly_property("duration", &PhAudioClip::duration)
      .method("play", &PhAudioClip::play);
}
