#include "cv/PhFlowModel.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhMatting.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhMlServer.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace {

constexpr int kMultiple = 8;

bool isPicture(const PhTensorSpec &spec, bool &nhwc) {
  const auto &s = spec.shape;
  if (s.size() != 4)
    return false;
  if (s[1] == 3) {
    nhwc = false;
    return true;
  }
  if (s[3] == 3) {
    nhwc = true;
    return true;
  }
  return false;
}

// [1, 2, h, w] or [1, h, w, 2]; a dynamic dim may be either.
bool isFlow(const PhTensorSpec &spec, bool &nhwc) {
  const auto &s = spec.shape;
  if (s.size() != 4)
    return false;
  if (s[1] == 2) {
    nhwc = false;
    return true;
  }
  if (s[3] == 2) {
    nhwc = true;
    return true;
  }
  return false;
}

class PhModelFlowStep final : public PhDenseFlowStep {
  std::unique_ptr<PhMlSession> _session;
  PhFlowModel _model;
  PhFlowModelValues _values;

  std::shared_ptr<PhTensor> input(const PhImage &picture, int w, int h) const {
    auto tensor =
        phMattingInput(picture, w, h, _model.nhwc, PhMattingValues::Unit);
    if (!tensor)
      return nullptr;
    float *v = tensor->floatData();
    const int64_t n = tensor->elementCount();
    if (_values == PhFlowModelValues::Byte)
      for (int64_t i = 0; i < n; ++i)
        v[i] *= 255.0f;
    else if (_values == PhFlowModelValues::Centered)
      for (int64_t i = 0; i < n; ++i)
        v[i] = v[i] * 2.0f - 1.0f;
    return tensor;
  }

public:
  PhModelFlowStep(std::unique_ptr<PhMlSession> session, PhFlowModel model,
                  PhFlowModelValues values)
      : _session(std::move(session)), _model(std::move(model)),
        _values(values == PhFlowModelValues::Auto ? PhFlowModelValues::Byte
                                                  : values) {}

  bool run(const PhImage &previous, const PhImage &next, bool, PhImage &flow,
           std::string &error) override {
    const int pw = next.width(), ph = next.height();
    int w = _model.width, h = _model.height;
    if (w <= 0 || h <= 0) {
      w = std::max(kMultiple,
                   static_cast<int>(std::lround(pw / double(kMultiple))) *
                       kMultiple);
      h = std::max(kMultiple,
                   static_cast<int>(std::lround(ph / double(kMultiple))) *
                       kMultiple);
    }
    auto a = input(previous, w, h);
    auto b = input(next, w, h);
    if (!a || !b) {
      error = "The pictures cannot be read.";
      return false;
    }
    PhTensorMap outputs =
        _session->run({{_model.first, a}, {_model.second, b}});
    const auto found = outputs.find(_model.flow);
    const PhTensor *out =
        found != outputs.end() ? found->second.get() : nullptr;
    if (!out || !out->floatData() || out->rank() != 4) {
      error = "The model did not run.";
      return false;
    }
    const int gh =
        static_cast<int>(_model.flowNhwc ? out->dim(1) : out->dim(2));
    const int gw =
        static_cast<int>(_model.flowNhwc ? out->dim(2) : out->dim(3));
    if (gw <= 0 || gh <= 0 ||
        out->elementCount() != static_cast<int64_t>(gw) * gh * 2) {
      error = "The model's flow is not a picture's.";
      return false;
    }
    // The model's flow, in its input's pixels, brought to the pictures' size.
    PhImage grid(gw, gh, PhPixelFormat::RG32F);
    float *g = reinterpret_cast<float *>(grid.data());
    const float *src = out->floatData();
    const size_t plane = static_cast<size_t>(gw) * gh;
    const float toGridX = static_cast<float>(gw) / w;
    const float toGridY = static_cast<float>(gh) / h;
    for (size_t i = 0; i < plane; ++i) {
      const float dx = _model.flowNhwc ? src[i * 2] : src[i];
      const float dy = _model.flowNhwc ? src[i * 2 + 1] : src[plane + i];
      g[i * 2] = dx * toGridX;
      g[i * 2 + 1] = dy * toGridY;
    }
    auto resized = gw == pw && gh == ph ? nullptr : phResizeFlow(grid, pw, ph);
    if (resized)
      flow = std::move(*resized);
    else
      flow = std::move(grid);
    return true;
  }
};

class PhModelFlowProvider final : public PhOpticalFlowProvider {
public:
  std::string name() const override { return kPhModelFlowProvider; }

  std::vector<PhFlowMethod> methods() const override {
    PhFlowMethod method;
    method.name = kPhModelFlowMethod;
    method.kind = PhFlowKind::Dense;
    method.modelType = "ModelResource";
    method.needsModel = true;
    method.description =
        "A network's flow (RAFT, RAFT-small, NeuFlow ... as .onnx): the "
        "finest, a GPU's work for live video.";
    return {method};
  }

  std::unique_ptr<PhDenseFlowStep> createDense(const std::string &method,
                                               const std::string &modelFile,
                                               const PhFlowStepOptions &options,
                                               std::string &error) override {
    if (method != kPhModelFlowMethod) {
      error = "'" + method + "' is not the engine's.";
      return nullptr;
    }
    auto *ml = PhEngine::getInstance().findSubsystem<PhMlServer>();
    if (!ml) {
      error = "There is no ML server.";
      return nullptr;
    }
    PhModelDesc desc;
    desc.path = modelFile;
    desc.options["intraOpThreads"] =
        std::to_string(PhThread::backgroundComputeThreads());
    desc.options["allowSpinning"] = "0";
    auto session = ml->createSession(desc);
    if (!session) {
      error = "The model does not load (an ML backend such as ONNX Runtime "
              "may be off).";
      return nullptr;
    }
    return phCreateModelFlowStep(std::move(session), options.modelValues,
                                 error);
  }
};

} // namespace

std::string PhFlowModel::describe() const {
  if (!valid())
    return error;
  if (width > 0 && height > 0)
    return std::format("a {}x{} flow model", width, height);
  return "a flow model of any size";
}

PhFlowModel phFlowModelOf(const std::vector<PhTensorSpec> &inputs,
                          const std::vector<PhTensorSpec> &outputs) {
  PhFlowModel model;
  std::vector<const PhTensorSpec *> pictures;
  bool nhwc = false;
  for (const PhTensorSpec &spec : inputs) {
    bool layout = false;
    if (isPicture(spec, layout)) {
      if (pictures.empty())
        nhwc = layout;
      pictures.push_back(&spec);
    }
  }
  if (pictures.size() != 2 || inputs.size() != 2) {
    model.error = std::format(
        "The model takes {} inputs, {} of them pictures: a flow model takes "
        "two pictures ([1, 3, H, W]).",
        inputs.size(), pictures.size());
    return model;
  }
  for (const PhTensorSpec *spec : pictures)
    if (spec->dtype != PhTensorDType::Float32) {
      model.error =
          std::format("The model takes {} pictures: use its fp32 file.",
                      phDTypeName(spec->dtype));
      return model;
    }
  model.first = pictures[0]->name;
  model.second = pictures[1]->name;
  model.nhwc = nhwc;
  const auto &shape = pictures[0]->shape;
  const int64_t h = nhwc ? shape[1] : shape[2];
  const int64_t w = nhwc ? shape[2] : shape[3];
  if (h > 0 && w > 0) {
    model.width = static_cast<int>(w);
    model.height = static_cast<int>(h);
  }
  // Of the outputs shaped as a flow, the last: a RAFT export that gives every
  // refinement gives the finest last.
  for (const PhTensorSpec &spec : outputs) {
    bool layout = false;
    if (isFlow(spec, layout)) {
      model.flow = spec.name;
      model.flowNhwc = layout;
    }
  }
  if (model.flow.empty())
    model.error = "The model gives no flow ([1, 2, H, W]).";
  return model;
}

std::unique_ptr<PhDenseFlowStep>
phCreateModelFlowStep(std::unique_ptr<PhMlSession> session,
                      PhFlowModelValues values, std::string &error) {
  if (!session || !session->isValid()) {
    error = "The model does not load.";
    return nullptr;
  }
  PhFlowModel model =
      phFlowModelOf(session->inputSpecs(), session->outputSpecs());
  if (!model.valid()) {
    error = model.error;
    return nullptr;
  }
  return std::make_unique<PhModelFlowStep>(std::move(session), std::move(model),
                                           values);
}

std::shared_ptr<PhOpticalFlowProvider> phCreateModelFlowProvider() {
  return std::make_shared<PhModelFlowProvider>();
}
