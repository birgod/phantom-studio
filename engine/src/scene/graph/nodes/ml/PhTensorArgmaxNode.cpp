#include "scene/graph/nodes/ml/PhTensorArgmaxNode.hpp"

#include "core/PhTensor.hpp"
#include "core/PhTensorOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhTensorArgmaxNode::Impl {
  bool softmax = false;
};

PhTensorArgmaxNode::PhTensorArgmaxNode() : _impl(std::make_unique<Impl>()) {
  setName("Tensor Argmax");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("tensor", "tensor");
  addOutput("index", "number");
  addOutput("score", "number");
}

PhTensorArgmaxNode::~PhTensorArgmaxNode() = default;

bool PhTensorArgmaxNode::softmax() const { return _impl->softmax; }
void PhTensorArgmaxNode::setSoftmax(bool enabled) {
  if (_impl->softmax == enabled)
    return;
  _impl->softmax = enabled;
  notifyPropertyChanged("softmax");
}

void PhTensorArgmaxNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhTensor> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhTensor>();

  int64_t index = -1;
  float score = 0.0f;
  if (src && src->floatData()) {
    std::shared_ptr<PhTensor> t =
        _impl->softmax ? PhTensorOps::softmax(*src) : nullptr;
    const PhTensor &use = t ? *t : *src;
    index = PhTensorOps::argmax(use);
    if (index >= 0 && index < use.elementCount())
      score = use.floatData()[index];
  }

  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(static_cast<int64_t>(index)));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(score));
}

PH_REGISTRATION {
  PhType<PhTensorArgmaxNode>("TensorArgmaxNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .property(
          "softmax", [](const PhTensorArgmaxNode &n) { return n.softmax(); },
          [](PhTensorArgmaxNode &n, bool v) { n.setSoftmax(v); });
}
