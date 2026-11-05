#include "PhVideoFrameNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphTransportControl.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMovieResource.hpp"
#include "PhReflection.hpp"

struct PhVideoFrameNode::Impl {
  PhMediaPlayer player; // owned playback core
  PhGraphTransportControl control;
  bool playOnStart = true;
  std::shared_ptr<const PhImage> lastFrame;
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

PhSharedRef<PhMovieResource> PhVideoFrameNode::source() const {
  return _impl->player.getSource();
}

void PhVideoFrameNode::setSource(PhSharedRef<PhMovieResource> source) {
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

PhTransport *PhVideoFrameNode::transport() { return &_impl->player; }

void PhVideoFrameNode::process() {
  _impl->control.apply(*this, _impl->player);
  auto outs = getOutputs();
  const PhVideoFrame frame = _impl->player.acquireFrame();
  if (frame.isValid() && frame.image)
    _impl->lastFrame = frame.image;
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->player.isPlaying()));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->player.position()));
  if (!outs.empty())
    // PhVariant cannot hold a const shared_ptr, so the const stops here --
    // see PhTextureSourceNode.
    outs[0]->setValue(
        _impl->lastFrame
            ? PhVariant(std::const_pointer_cast<PhImage>(_impl->lastFrame))
            : PhVariant());
}

PH_REGISTRATION {
  PhType<PhVideoFrameNode>("VideoFrameNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("source", &PhVideoFrameNode::source,
                &PhVideoFrameNode::setSource)
      .meta(PhMeta::NoClaim, true)
      .property(
          "playOnStart",
          [](const PhVideoFrameNode &n) { return n.playOnStart(); },
          [](PhVideoFrameNode &n, bool v) { n.setPlayOnStart(v); });
}
