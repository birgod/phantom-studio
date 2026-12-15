#include "scene/graph/nodes/audio/PhMediaAudioNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "media/PhMediaPlayer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphTransportControl.hpp"

struct PhMediaAudioNode::Impl {
  PhMediaPlayer player; // owned playback core
  PhGraphTransportControl control;
  bool playOnStart = true;
};

PhMediaAudioNode::PhMediaAudioNode() : _impl(std::make_unique<Impl>()) {
  setName("Media Audio");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  addOutput("audio", "audio");
  addOutput("playing", "bool");
  addOutput("position", "number");
}

PhMediaAudioNode::~PhMediaAudioNode() = default;

PhRef<PhMovieResource> PhMediaAudioNode::source() const {
  return _impl->player.getSource();
}

void PhMediaAudioNode::setSource(PhRef<PhMovieResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

bool PhMediaAudioNode::playOnStart() const { return _impl->playOnStart; }
void PhMediaAudioNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

void PhMediaAudioNode::onLoad() { _impl->player.open(); }
void PhMediaAudioNode::onUnload() { _impl->player.close(); }

void PhMediaAudioNode::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhMediaAudioNode::onStop() { _impl->player.stop(); }

PhTransport *PhMediaAudioNode::transport() { return &_impl->player; }

void PhMediaAudioNode::process() {
  _impl->control.apply(*this, _impl->player);
  auto outs = getOutputs();
  auto block = _impl->player.acquireAudioBuffer();
  if (!outs.empty())
    outs[0]->setValue(block ? PhVariant(block) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->player.isPlaying()));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->player.position()));
}

PH_REGISTRATION {
  PhType<PhMediaAudioNode>("MediaAudioNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .property("source", &PhMediaAudioNode::source,
                &PhMediaAudioNode::setSource)
      .meta(PhMeta::NoClaim, true)
      .property(
          "playOnStart",
          [](const PhMediaAudioNode &n) { return n.playOnStart(); },
          [](PhMediaAudioNode &n, bool v) { n.setPlayOnStart(v); });
}
