#include "scene/graph/nodes/ml/PhTensorReshapeNode.hpp"

#include "core/PhTensor.hpp"
#include "core/PhTensorOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <charconv>

struct PhTensorReshapeNode::Impl {
  std::string shapeText = "1,-1";
};

namespace {
std::vector<int64_t> parseShape(const std::string &text) {
  std::vector<int64_t> dims;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ',' || text[i] == ' '))
      ++i;
    size_t start = i;
    while (i < text.size() && text[i] != ',' && text[i] != ' ')
      ++i;
    if (i > start) {
      int64_t v = 0;
      if (std::from_chars(text.data() + start, text.data() + i, v).ec ==
          std::errc())
        dims.push_back(v);
    }
  }
  return dims;
}

// Resolve a single -1 (infer) dim against the known element count.
bool resolveInfer(std::vector<int64_t> &dims, int64_t total) {
  int inferIndex = -1;
  int64_t known = 1;
  for (size_t i = 0; i < dims.size(); ++i) {
    if (dims[i] == -1) {
      if (inferIndex >= 0)
        return false; // more than one -1
      inferIndex = static_cast<int>(i);
    } else {
      known *= dims[i];
    }
  }
  if (inferIndex < 0)
    return true;
  if (known <= 0 || total % known != 0)
    return false;
  dims[inferIndex] = total / known;
  return true;
}
} // namespace

PhTensorReshapeNode::PhTensorReshapeNode() : _impl(std::make_unique<Impl>()) {
  setName("Tensor Reshape");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("tensor", "tensor");
  addOutput("tensor", "tensor");
}

PhTensorReshapeNode::~PhTensorReshapeNode() = default;

const std::string &PhTensorReshapeNode::shapeText() const {
  return _impl->shapeText;
}
void PhTensorReshapeNode::setShapeText(const std::string &text) {
  if (_impl->shapeText == text)
    return;
  _impl->shapeText = text;
  notifyPropertyChanged("shape");
}

void PhTensorReshapeNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhTensor> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhTensor>();
  std::shared_ptr<PhTensor> out;
  if (src) {
    std::vector<int64_t> dims = parseShape(_impl->shapeText);
    if (!dims.empty() && resolveInfer(dims, src->elementCount()))
      out = PhTensorOps::reshape(*src, std::move(dims));
  }
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhTensorReshapeNode>("TensorReshapeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .property(
          "shape", [](const PhTensorReshapeNode &n) { return n.shapeText(); },
          [](PhTensorReshapeNode &n, const std::string &v) {
            n.setShapeText(v);
          });
}
