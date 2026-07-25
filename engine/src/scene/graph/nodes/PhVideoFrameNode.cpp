#include "PhVideoFrameNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphTransportControl.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"

struct PhVideoFrameNode::Impl {
  PhMediaPlayer player; // owned playback core
  PhGraphTransportControl control;
  bool playOnStart = true;
  std::shared_ptr<PhImage> lastFrame;
};

PhVideoFrameNode::PhVideoFrameNode() : _impl(std::make_unique<Impl>()) {
  setName("Video Frame");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  addOutput("image", "image");
  addOutput("playing", "bool");
  addOutput("position", "number");
}

PhVideoFrameNode::~PhVideoFrameNode() = default;

PhSharedRef<PhMediaSourceResource> PhVideoFrameNode::source() const {
  return _impl->player.getSource();
}

void PhVideoFrameNode::setSource(PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  _impl->lastFrame.reset();
  notifyPropertyChanged("source");
}

bool PhVideoFrameNode::playOnStart() const { return _impl->playOnStart; }
void PhVideoFrameNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

void PhVideoFrameNode::onLoad() { _impl->player.open(); }
void PhVideoFrameNode::onUnload() { _impl->player.close(); }

void PhVideoFrameNode::onStart() {
  _impl->lastFrame.reset();
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhVideoFrameNode::onStop() {
  _impl->player.stop();
  _impl->lastFrame.reset();
}

void PhVideoFrameNode::process() {
  _impl->control.apply(*this, _impl->player);
  auto outs = getOutputs();
  if (auto frame = _impl->player.acquireFrame())
    _impl->lastFrame = std::move(frame);
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->player.isPlaying()));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->player.position()));
  if (!outs.empty())
    outs[0]->setValue(_impl->lastFrame ? PhVariant(_impl->lastFrame)
                                       : PhVariant());
}

PH_REGISTRATION {
  PhType<PhVideoFrameNode>("PhVideoFrameNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("source", &PhVideoFrameNode::source,
                &PhVideoFrameNode::setSource)
      .property(
          "playOnStart",
          [](const PhVideoFrameNode &n) { return n.playOnStart(); },
          [](PhVideoFrameNode &n, bool v) { n.setPlayOnStart(v); });
}
