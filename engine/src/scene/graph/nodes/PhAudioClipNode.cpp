#include "PhAudioClipNode.hpp"
#include "PhAudioBuffer.hpp"
#include "PhAudioClip.hpp"
#include "PhAudioClipResource.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <vector>

struct PhAudioClipNode::Impl {
  PhResourceRef<PhAudioClipResource> clip;
  std::shared_ptr<PhAudioBuffer> buffer; // cached whole-clip PCM block
  const void *builtFrom = nullptr;       // pcm the buffer was built from
};

PhAudioClipNode::PhAudioClipNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Clip");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("audio", "audio");
  addOutput("duration", "number");
}

PhAudioClipNode::~PhAudioClipNode() = default;

PhSharedRef<PhAudioClipResource> PhAudioClipNode::clip() const {
  return _impl->clip.shared();
}

void PhAudioClipNode::setClip(PhSharedRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip.set(clip.shared());
  _impl->buffer.reset();
  _impl->builtFrom = nullptr;
  notifyPropertyChanged("clip");
}

void PhAudioClipNode::onLoad() { _impl->clip.setActive(true); }
void PhAudioClipNode::onUnload() { _impl->clip.setActive(false); }

void PhAudioClipNode::process() {
  if (auto *res = _impl->clip.get()) {
    const auto &clip = res->getClip();
    if (clip->isValid() && clip->samples().get() != _impl->builtFrom) {
      _impl->buffer =
          std::make_shared<PhAudioBuffer>(std::vector<float>(*clip->samples()),
                                          clip->channels(), clip->sampleRate());
      _impl->builtFrom = clip->samples().get();
    }
  } else {
    _impl->buffer.reset();
    _impl->builtFrom = nullptr;
  }

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(_impl->buffer ? PhVariant(_impl->buffer) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(
        PhVariant(_impl->buffer ? _impl->buffer->duration() : 0.0));
}

PH_REGISTRATION {
  PhType<PhAudioClipNode>("PhAudioClipNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .property("clip", &PhAudioClipNode::clip, &PhAudioClipNode::setClip);
}
