#include "PhVideoFrameNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayerResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhVideoFrameNode::Impl {
  PhResourceRef<PhMediaPlayerResource> player;
  bool playOnStart = true;
  std::shared_ptr<PhImage> lastFrame;
};

PhVideoFrameNode::PhVideoFrameNode() : _impl(std::make_unique<Impl>()) {
  setName("Video Frame");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("image", "image");
  addOutput("playing", "bool");
  addOutput("position", "number");
}

PhVideoFrameNode::~PhVideoFrameNode() = default;

PhSharedRef<PhMediaPlayerResource> PhVideoFrameNode::player() const {
  return _impl->player.shared();
}

void PhVideoFrameNode::setPlayer(PhSharedRef<PhMediaPlayerResource> player) {
  if (_impl->player.shared() == player.shared())
    return;
  _impl->player.set(player.shared());
  _impl->lastFrame.reset();
  notifyPropertyChanged("player");
}

bool PhVideoFrameNode::playOnStart() const { return _impl->playOnStart; }
void PhVideoFrameNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

void PhVideoFrameNode::onLoad() { _impl->player.setActive(true); }
void PhVideoFrameNode::onUnload() { _impl->player.setActive(false); }

void PhVideoFrameNode::onStart() {
  _impl->lastFrame.reset();
  if (_impl->playOnStart && _impl->player)
    _impl->player->play();
}

void PhVideoFrameNode::onStop() {
  if (_impl->player)
    _impl->player->stop();
  _impl->lastFrame.reset();
}

void PhVideoFrameNode::process() {
  auto outs = getOutputs();
  if (auto *p = _impl->player.get()) {
    if (auto frame = p->acquireFrame())
      _impl->lastFrame = std::move(frame);
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(p->isPlaying()));
    if (outs.size() > 2)
      outs[2]->setValue(PhVariant(p->position()));
  } else {
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(false));
    if (outs.size() > 2)
      outs[2]->setValue(PhVariant(0.0));
  }

  if (!outs.empty())
    outs[0]->setValue(_impl->lastFrame ? PhVariant(_impl->lastFrame)
                                       : PhVariant());
}

PH_REGISTRATION {
  PhType<PhVideoFrameNode>("PhVideoFrameNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Image")
      .property("player", &PhVideoFrameNode::player,
                &PhVideoFrameNode::setPlayer)
      .property(
          "playOnStart",
          [](const PhVideoFrameNode &n) { return n.playOnStart(); },
          [](PhVideoFrameNode &n, bool v) { n.setPlayOnStart(v); });
}
