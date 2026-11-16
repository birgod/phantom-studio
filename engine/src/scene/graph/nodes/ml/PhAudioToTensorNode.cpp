#include "scene/graph/nodes/ml/PhAudioToTensorNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <vector>

struct PhAudioToTensorNode::Impl {
  bool planar = false;
};

PhAudioToTensorNode::PhAudioToTensorNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio To Tensor");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("audio", "audio");
  addOutput("tensor", "tensor");
}

PhAudioToTensorNode::~PhAudioToTensorNode() = default;

bool PhAudioToTensorNode::planar() const { return _impl->planar; }
void PhAudioToTensorNode::setPlanar(bool planar) {
  if (_impl->planar == planar)
    return;
  _impl->planar = planar;
  notifyPropertyChanged("planar");
}

void PhAudioToTensorNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  auto block = ins.empty() ? nullptr : ins[0]->value().getAs<PhAudioBuffer>();

  std::shared_ptr<PhTensor> out;
  if (block && block->isValid()) {
    const auto &s = block->samples();
    const int frames = block->frameCount();
    const int channels = block->channels();
    if (_impl->planar) {
      std::vector<float> planar(s.size());
      for (int f = 0; f < frames; ++f)
        for (int c = 0; c < channels; ++c)
          planar[static_cast<size_t>(c) * frames + f] =
              s[static_cast<size_t>(f) * channels + c];
      out = PhTensor::fromFloats({channels, frames}, planar.data());
    } else {
      out = PhTensor::fromFloats({frames, channels}, s.data());
    }
  }
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhAudioToTensorNode>("AudioToTensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .property(
          "planar", [](const PhAudioToTensorNode &n) { return n.planar(); },
          [](PhAudioToTensorNode &n, bool v) { n.setPlanar(v); });
}
