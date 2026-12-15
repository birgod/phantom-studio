#include "scene/graph/nodes/audio/PhAudioPlayerNode.hpp"

#include "audio/PhAudioPlayer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "scene/graph/PhGraphTransportControl.hpp"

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
  return _impl->player.getClip();
}
void PhAudioPlayerNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->player.getClip().shared() == clip.shared())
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

bool PhAudioPlayerNode::playOnStart() const { return _impl->playOnStart; }
void PhAudioPlayerNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

PhTransport *PhAudioPlayerNode::transport() { return &_impl->player; }

void PhAudioPlayerNode::onLoad() { _impl->player.open(); }
void PhAudioPlayerNode::onUnload() { _impl->player.close(); }

void PhAudioPlayerNode::onStart() {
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
  PhType<PhAudioPlayerNode>("AudioPlayerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .property("clip", &PhAudioPlayerNode::clip, &PhAudioPlayerNode::setClip)
      .meta(PhMeta::NoClaim, true)
      .property(
          "bus", [](const PhAudioPlayerNode &n) { return n.bus(); },
          [](PhAudioPlayerNode &n, const std::string &v) { n.setBus(v); })
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property(
          "volume", [](const PhAudioPlayerNode &n) { return n.volume(); },
          [](PhAudioPlayerNode &n, float v) { n.setVolume(v); })
      .property(
          "loop", [](const PhAudioPlayerNode &n) { return n.loop(); },
          [](PhAudioPlayerNode &n, bool v) { n.setLoop(v); })
      .property(
          "playOnStart",
          [](const PhAudioPlayerNode &n) { return n.playOnStart(); },
          [](PhAudioPlayerNode &n, bool v) { n.setPlayOnStart(v); });
}
