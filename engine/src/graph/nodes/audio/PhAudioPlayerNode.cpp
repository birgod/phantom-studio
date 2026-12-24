#include "graph/nodes/audio/PhAudioPlayerNode.hpp"

#include "audio/PhAudioPlayer.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphTransportControl.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

struct PhAudioPlayerNode::Impl {
  PhAudioPlayer player; // owned playback core
  PhGraphTransportControl control;
  bool playOnStart = false;
};

PhAudioPlayerNode::PhAudioPlayerNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Player");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  PhGraphTransportControl::addStatusPorts(*this);
}

PhAudioPlayerNode::~PhAudioPlayerNode() = default;

PhRef<PhAudioClipResource> PhAudioPlayerNode::clip() const {
  return _impl->player.clip();
}
void PhAudioPlayerNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->player.clip().shared() == clip.shared())
    return;
  _impl->player.setClip(clip);
  notifyPropertyChanged("clip");
}

const std::string &PhAudioPlayerNode::bus() const {
  return _impl->player.bus();
}
void PhAudioPlayerNode::setBus(const std::string &bus) {
  if (_impl->player.bus() == bus)
    return;
  _impl->player.setBus(bus);
  notifyPropertyChanged("bus");
}

float PhAudioPlayerNode::volume() const { return _impl->player.volume(); }
void PhAudioPlayerNode::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}

bool PhAudioPlayerNode::loop() const { return _impl->player.loop(); }
void PhAudioPlayerNode::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}

void PhAudioPlayerNode::onPaceChanged(const PhPlayPace &pace,
                                      const char *property) {
  pace.applyTo(_impl->player);
  notifyPropertyChanged(property);
}

const PhTransport *PhAudioPlayerNode::pacedPlayer() const {
  return &_impl->player;
}

bool PhAudioPlayerNode::playOnStart() const { return _impl->playOnStart; }
void PhAudioPlayerNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

const std::string &PhAudioPlayerNode::quantize() const {
  return _impl->control.quantize();
}
void PhAudioPlayerNode::setQuantize(const std::string &quantize) {
  if (_impl->control.setQuantize(quantize))
    notifyPropertyChanged("quantize");
}
std::string PhAudioPlayerNode::quantizeOptions() const {
  return PhGraphTransportControl::quantizeOptions();
}

PhTransport *PhAudioPlayerNode::transport() { return &_impl->player; }

void PhAudioPlayerNode::onLoad() { _impl->player.open(); }
void PhAudioPlayerNode::onUnload() { _impl->player.close(); }

void PhAudioPlayerNode::onStart() {
  _impl->control.reset();
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhAudioPlayerNode::onStop() { _impl->player.stop(); }

void PhAudioPlayerNode::process() {
  _impl->control.apply(*this, _impl->player);
  _impl->control.report(*this, _impl->player.playbackState(),
                        _impl->player.position());
}

PH_REGISTRATION {
  PhType<PhAudioPlayerNode> type("AudioPlayerNode");
  type.module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::LiveOnly)
      .property("clip", &PhAudioPlayerNode::clip, &PhAudioPlayerNode::setClip)
      .meta(PhMeta::NoLease)
      .property("bus", &PhAudioPlayerNode::bus, &PhAudioPlayerNode::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("volume", &PhAudioPlayerNode::volume,
                &PhAudioPlayerNode::setVolume)
      .property("loop", &PhAudioPlayerNode::loop, &PhAudioPlayerNode::setLoop);
  phRegisterPace(type);
  type.property("playOnStart", &PhAudioPlayerNode::playOnStart,
                &PhAudioPlayerNode::setPlayOnStart)
      .method("quantizeOptions", &PhAudioPlayerNode::quantizeOptions)
      .property("quantize", &PhAudioPlayerNode::quantize,
                &PhAudioPlayerNode::setQuantize)
      .meta(PhMeta::OptionsMethod, "quantizeOptions")
      .meta(PhMeta::Description,
            "Plays, restarts, stops and pauses on the next such line of the "
            "music, and goes on until then. Empty is at once.");
}
