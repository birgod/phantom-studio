#include "scene/graph/nodes/audio/PhAudioOutNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/PhAudioQueueSource.hpp"
#include "audio/PhResample.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

namespace {
// What the mix holds ahead; more waits here, written as it makes room.
constexpr double kQueueSeconds = 2.0;
} // namespace

struct PhAudioOutNode::Impl {
  std::string bus;
  float volume = 1.0f;

  PhAudioServer *server = nullptr; // where `source` is added
  std::unique_ptr<PhAudioQueueSource> source;
  int fromRate = 0;
  int toRate = 0;
  std::vector<PhStreamResampler> resamplers; // one per channel
  std::vector<float> pending; // interleaved at the source's width and rate
  size_t pendingFrom = 0;     // frames of `pending` already written

  uint64_t seenAudio = 0;
  uint64_t seenStop = 0;
  bool playing = false;

  size_t pendingFrames() const {
    return source ? pending.size() / source->channels() - pendingFrom : 0;
  }

  void release() {
    if (server && source)
      server->removeSource(source.get());
    source.reset();
    server = nullptr;
    pending.clear();
    pendingFrom = 0;
    resamplers.clear();
  }

  void clear() {
    if (source)
      source->clear();
    pending.clear();
    pendingFrom = 0;
    for (auto &resampler : resamplers)
      resampler.reset();
  }

  // A source as wide as `channels` at the mix's rate. One already there of
  // another width stays until it has nothing left to play, and what arrives
  // meanwhile is fitted to it.
  bool ensureSource(int channels) {
    auto *mixer = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    if (!mixer || mixer->sampleRate() <= 0)
      return false;
    const bool idle =
        !source || (source->queuedFrames() == 0 && pendingFrames() == 0);
    if (source && (!idle || source->channels() == channels) && server == mixer)
      return true;
    release();
    server = mixer;
    source = std::make_unique<PhAudioQueueSource>(
        channels, static_cast<size_t>(kQueueSeconds * mixer->sampleRate()));
    source->setGain(volume);
    server->addSource(source.get(), bus);
    return true;
  }

  // The buffer at the mix's rate, fitted to the source's width, after what
  // came before it.
  void append(const PhAudioBuffer &buffer) {
    const int channels = buffer.channels();
    const int rate = server->sampleRate();
    if (buffer.sampleRate() != fromRate || rate != toRate ||
        static_cast<int>(resamplers.size()) != channels) {
      fromRate = buffer.sampleRate();
      toRate = rate;
      resamplers.clear();
      for (int c = 0; c < channels; ++c)
        resamplers.emplace_back(fromRate, toRate);
    }
    const size_t frames = static_cast<size_t>(buffer.frameCount());
    std::vector<std::vector<float>> resampled(channels);
    std::vector<float> plane(frames);
    for (int c = 0; c < channels; ++c) {
      for (size_t f = 0; f < frames; ++f)
        plane[f] = buffer.samples()[f * channels + c];
      resamplers[c].push(plane.data(), frames, resampled[c]);
    }
    size_t made = resampled.empty() ? 0 : resampled[0].size();
    for (const auto &channel : resampled)
      made = std::min(made, channel.size());
    const int width = source->channels();
    std::vector<float> frame(channels);
    const size_t at = pending.size();
    pending.resize(at + made * width);
    for (size_t f = 0; f < made; ++f) {
      for (int c = 0; c < channels; ++c)
        frame[c] = resampled[c][f];
      phMapAudioChannels(frame.data(), channels,
                         pending.data() + at + f * width, width, 1);
    }
  }

  void flush() {
    if (!source || pendingFrames() == 0)
      return;
    const int width = source->channels();
    pendingFrom +=
        source->write(pending.data() + pendingFrom * width, pendingFrames());
    if (pendingFrames() == 0) {
      pending.clear();
      pendingFrom = 0;
    }
  }
};

PhAudioOutNode::PhAudioOutNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Out");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addExecInput("stop");
  addOutput("playing", "bool");
  addExecOutput("started");
  addExecOutput("ended");
}

PhAudioOutNode::~PhAudioOutNode() { _impl->release(); }

const std::string &PhAudioOutNode::bus() const { return _impl->bus; }
void PhAudioOutNode::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  // Adding a source again is how it changes bus.
  if (_impl->server && _impl->source)
    _impl->server->addSource(_impl->source.get(), bus);
  notifyPropertyChanged("bus");
}

float PhAudioOutNode::volume() const { return _impl->volume; }
void PhAudioOutNode::setVolume(float volume) {
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  if (_impl->source)
    _impl->source->setGain(volume);
  notifyPropertyChanged("volume");
}

bool PhAudioOutNode::needsGraphTick() const {
  return _impl->playing || _impl->pendingFrames() > 0;
}

void PhAudioOutNode::onUnload() {
  _impl->release();
  PhGraphNode::onUnload();
}

void PhAudioOutNode::onStart() {
  PhGraphNode::onStart();
  // What the pins held before the start is not news.
  if (const PhGraphPort *audio = findInput("audio"))
    _impl->seenAudio = audio->revision();
  if (const PhGraphPort *stop = findInput("stop"))
    _impl->seenStop = stop->revision();
  _impl->playing = false;
}

void PhAudioOutNode::onStop() {
  _impl->clear();
  _impl->playing = false;
  PhGraphNode::onStop();
}

void PhAudioOutNode::process() {
  auto &impl = *_impl;
  if (const PhGraphPort *stop = findInput("stop");
      stop && stop->revision() != impl.seenStop) {
    impl.seenStop = stop->revision();
    if (stop->value().isValid())
      impl.clear();
  }
  if (const PhGraphPort *audio = findInput("audio");
      audio && audio->revision() != impl.seenAudio) {
    impl.seenAudio = audio->revision();
    if (auto buffer = audio->value().getAs<PhAudioBuffer>();
        buffer && buffer->isValid() && buffer->sampleRate() > 0 &&
        impl.ensureSource(buffer->channels()))
      impl.append(*buffer);
  }
  impl.flush();

  const bool playing = impl.source && (impl.source->queuedFrames() > 0 ||
                                       impl.pendingFrames() > 0);
  if (auto *port = findOutput("playing"))
    port->setValue(PhVariant(playing));
  if (playing && !impl.playing)
    trigger("started");
  else if (!playing && impl.playing)
    trigger("ended");
  impl.playing = playing;
}

PH_REGISTRATION {
  PhType<PhAudioOutNode>("AudioOutNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::Description,
                 "Plays each sound that arrives on `audio` after the one "
                 "before it: what a Text to Speech node says.")
      .property(
          "bus", [](const PhAudioOutNode &n) { return n.bus(); },
          [](PhAudioOutNode &n, const std::string &v) { n.setBus(v); })
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property(
          "volume", [](const PhAudioOutNode &n) { return n.volume(); },
          [](PhAudioOutNode &n, float v) { n.setVolume(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.05);
}
