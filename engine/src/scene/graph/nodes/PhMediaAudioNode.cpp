#include "PhMediaAudioNode.hpp"
#include "PhAudioBuffer.hpp"
#include "PhGraphPort.hpp"
#include "PhMediaPlayerResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhMediaAudioNode::Impl {
  PhResourceRef<PhMediaPlayerResource> player;
  bool playOnStart = true;
};

PhMediaAudioNode::PhMediaAudioNode() : _impl(std::make_unique<Impl>()) {
  setName("Media Audio");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("audio", "audio");
  addOutput("playing", "bool");
  addOutput("position", "number");
}

PhMediaAudioNode::~PhMediaAudioNode() = default;

PhSharedRef<PhMediaPlayerResource> PhMediaAudioNode::player() const {
  return _impl->player.shared();
}

void PhMediaAudioNode::setPlayer(PhSharedRef<PhMediaPlayerResource> player) {
  if (_impl->player.shared() == player.shared())
    return;
  _impl->player.set(player.shared());
  notifyPropertyChanged("player");
}

bool PhMediaAudioNode::playOnStart() const { return _impl->playOnStart; }
void PhMediaAudioNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

void PhMediaAudioNode::onLoad() { _impl->player.setActive(true); }
void PhMediaAudioNode::onUnload() { _impl->player.setActive(false); }

void PhMediaAudioNode::onStart() {
  if (_impl->playOnStart && _impl->player)
    _impl->player->play();
}

void PhMediaAudioNode::onStop() {
  if (_impl->player)
    _impl->player->stop();
}

void PhMediaAudioNode::process() {
  auto outs = getOutputs();
  if (auto *p = _impl->player.get()) {
    auto block = p->acquireAudioBuffer();
    if (!outs.empty())
      outs[0]->setValue(block ? PhVariant(block) : PhVariant());
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(p->isPlaying()));
    if (outs.size() > 2)
      outs[2]->setValue(PhVariant(p->position()));
  } else {
    if (!outs.empty())
      outs[0]->setValue(PhVariant());
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(false));
    if (outs.size() > 2)
      outs[2]->setValue(PhVariant(0.0));
  }
}

PH_REGISTRATION {
  PhType<PhMediaAudioNode>("PhMediaAudioNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Audio")
      .property("player", &PhMediaAudioNode::player, &PhMediaAudioNode::setPlayer)
      .property(
          "playOnStart",
          [](const PhMediaAudioNode &n) { return n.playOnStart(); },
          [](PhMediaAudioNode &n, bool v) { n.setPlayOnStart(v); });
}
