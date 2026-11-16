#include "scene/graph/nodes/audio/PhAudioClipNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "audio/PhAudioClip.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <vector>

struct PhAudioClipNode::Impl {
  PhRef<PhAudioClipResource> clip;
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

PhRef<PhAudioClipResource> PhAudioClipNode::clip() const {
  return _impl->clip.shared();
}

void PhAudioClipNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  _impl->buffer.reset();
  _impl->builtFrom = nullptr;
  notifyPropertyChanged("clip");
}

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
  PhType<PhAudioClipNode>("AudioClipNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .property("clip", &PhAudioClipNode::clip, &PhAudioClipNode::setClip);
}
