#include "scene/graph/nodes/image/PhVideoFrameNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhTransport.hpp"
#include "media/PhMediaPlayback.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphTransportControl.hpp"
#include "video/PhVideoFrame.hpp"

struct PhVideoFrameNode::Impl {
  PhMediaPlayback playback;
  PhGraphTransportControl control;
  bool playOnStart = true;
  uint64_t shownCount = 0;
  std::shared_ptr<const PhImage> lastFrame;
};

PhVideoFrameNode::PhVideoFrameNode() : _impl(std::make_unique<Impl>()) {
  setName("Video Frame");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  // A graph reads pixels: RGBA, not GPU blocks or YUV.
  _impl->playback.setAcceptCompressedVideo(false);
  PhGraphTransportControl::addPorts(*this);
  addOutput("image", "image");
  addOutput("playing", "bool");
  addOutput("position", "number");
}

PhVideoFrameNode::~PhVideoFrameNode() = default;

PhRef<PhResource> PhVideoFrameNode::source() const {
  return _impl->playback.getSource();
}

void PhVideoFrameNode::setSource(PhRef<PhResource> source) {
  if (!_impl->playback.setSource(std::move(source)))
    return;
  _impl->lastFrame.reset();
  notifyPropertyChanged("source");
}

const std::string &PhVideoFrameNode::sensor() const {
  return _impl->playback.sensor();
}

void PhVideoFrameNode::setSensor(const std::string &name) {
  if (!_impl->playback.setSensor(name))
    return;
  _impl->lastFrame.reset();
  notifyPropertyChanged("sensor");
}

std::string PhVideoFrameNode::getSourceChoices() const {
  return PhMediaPlayback::sourceChoices();
}

std::string PhVideoFrameNode::getSensorChoices() const {
  return _impl->playback.sensorChoices();
}

bool PhVideoFrameNode::hasDeviceSource() const {
  return _impl->playback.isDeviceSource();
}

bool PhVideoFrameNode::playOnStart() const { return _impl->playOnStart; }
void PhVideoFrameNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

void PhVideoFrameNode::onLoad() { _impl->playback.setActive(true); }
void PhVideoFrameNode::onUnload() { _impl->playback.setActive(false); }

void PhVideoFrameNode::onStart() {
  _impl->lastFrame.reset();
  if (_impl->playOnStart)
    _impl->playback.play();
}

void PhVideoFrameNode::onStop() {
  _impl->playback.stop();
  _impl->lastFrame.reset();
}

PhTransport *PhVideoFrameNode::transport() {
  return _impl->playback.transport();
}

void PhVideoFrameNode::process() {
  if (PhTransport *playhead = _impl->playback.transport())
    _impl->control.apply(*this, *playhead);
  auto outs = getOutputs();
  // Taking the frame is what advances a movie's playhead: acquire, then
  // compare (PhMediaPlayback::acquire).
  const PhVideoFrame frame = _impl->playback.acquire();
  const uint64_t count = _impl->playback.frameCount();
  if (frame.isValid() && frame.image && count != _impl->shownCount) {
    _impl->shownCount = count;
    // A live input may hand over a frame meant for the GPU (YUV, blocks).
    if (PhImageOps::needsExpansion(frame.image->format()))
      _impl->lastFrame =
          PhImageOps::convert(*frame.image, PhPixelFormat::RGBA8);
    else
      _impl->lastFrame = frame.image;
  }
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->playback.isPlaying()));
  if (outs.size() > 2) {
    const PhTransport *playhead = _impl->playback.transport();
    outs[2]->setValue(PhVariant(playhead ? playhead->position() : 0.0));
  }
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
      .method("getSourceChoices", &PhVideoFrameNode::getSourceChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("getSensorChoices", &PhVideoFrameNode::getSensorChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("source", &PhVideoFrameNode::source,
                &PhVideoFrameNode::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "getSourceChoices")
      .meta(PhMeta::Description,
            "A movie, a stream, a capture card, or a device with a picture (a "
            "webcam, a depth camera, a processor).")
      .readonly_property("hasDeviceSource", &PhVideoFrameNode::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "sensor", [](const PhVideoFrameNode &n) { return n.sensor(); },
          [](PhVideoFrameNode &n, const std::string &v) { n.setSensor(v); })
      .meta("options_method", "getSensorChoices")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property(
          "playOnStart",
          [](const PhVideoFrameNode &n) { return n.playOnStart(); },
          [](PhVideoFrameNode &n, bool v) { n.setPlayOnStart(v); });
}
