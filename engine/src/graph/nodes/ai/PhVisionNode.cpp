#include "graph/nodes/ai/PhVisionNode.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/ai/PhChatModelNode.hpp"
#include "reflection/PhReflection.hpp"

#include <cstdint>

namespace {
const char *extFor(PhVisionNode::Format f) {
  return f == PhVisionNode::Format::Jpeg ? "jpg" : "png";
}
const char *mimeFor(PhVisionNode::Format f) {
  return f == PhVisionNode::Format::Jpeg ? "image/jpeg" : "image/png";
}
} // namespace

struct PhVisionNode::Impl {
  // Authoring properties (graph thread).
  Format format = Format::Png;

  // Snapshot taken in prepareJob(), read by runRequest() on the worker.
  std::string jobPrompt;
  std::shared_ptr<PhChatModel> jobModel;
  std::string jobError; // why there is no model
  Format jobFormat = Format::Png;
  std::shared_ptr<PhImage> jobImage;

  // Result written by runRequest(), moved to published fields in
  // publishResult().
  std::string resultText;
  std::string resultError;

  // Published outputs (graph thread), emitted every tick.
  std::string response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhVisionNode::PhVisionNode() : _impl(std::make_unique<Impl>()) {
  setName("Vision");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("prompt", "string");
  addInput("image", "image");
  addInput("model", "chatModel");
  addOutput("response", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhVisionNode::~PhVisionNode() { onStop(); }

PhVisionNode::Format PhVisionNode::format() const { return _impl->format; }
void PhVisionNode::setFormat(Format format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  notifyPropertyChanged("format");
}

void PhVisionNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
}

bool PhVisionNode::prepareJob() {
  auto ins = inputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  std::shared_ptr<PhImage> image =
      ins.size() > 2 ? ins[2]->value().getAs<PhImage>() : nullptr;
  if (!image)
    return false;

  _impl->jobPrompt = ins.size() > 1 ? phValueText(ins[1]->value()) : "";
  _impl->jobModel = phTakeChatModel(*this, _impl->jobError);
  if (_impl->jobModel && !_impl->jobModel->supportsVision()) {
    _impl->jobError = _impl->jobModel->displayName() + " does not see images";
    _impl->jobModel.reset();
  }
  _impl->jobFormat = _impl->format;
  _impl->jobImage = std::move(image);
  return true;
}

PhRequestOutcome PhVisionNode::runRequest() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  const std::shared_ptr<PhChatModel> model = _impl->jobModel;
  if (!model) {
    _impl->resultError = _impl->jobError;
    return PhRequestOutcome::Failed;
  }

  // What the format can hold: JPEG has no alpha (a camera's RGBA8 frame), and
  // neither takes a video's YUV or block-compressed frame as it is.
  const bool jpeg = _impl->jobFormat == Format::Jpeg;
  const PhPixelFormat format = _impl->jobImage->format();
  std::shared_ptr<PhImage> converted;
  if (PhImageOps::needsExpansion(format) ||
      (jpeg && phChannelCount(format) == 4))
    converted = PhImageOps::convert(
        *_impl->jobImage, jpeg ? PhPixelFormat::RGB8 : PhPixelFormat::RGBA8);
  const PhImage &source = converted ? *converted : *_impl->jobImage;
  PhByteArray encoded;
  if (!PhEncodeImage(source, extFor(_impl->jobFormat), encoded) ||
      encoded.empty()) {
    _impl->resultError = "failed to encode image";
    return PhRequestOutcome::Failed;
  }

  PhAiImage aiImage;
  aiImage.mimeType = mimeFor(_impl->jobFormat);
  aiImage.base64 = phBase64Encode(encoded.data(), encoded.size());

  PhAiMessage message;
  message.role = PhAiRole::User;
  message.content = _impl->jobPrompt;
  message.images.push_back(std::move(aiImage));

  PhAiRequest request;
  request.stop = stopToken();
  request.messages.push_back(std::move(message));

  const PhAiResponse response = model->complete(request);
  if (!response.ok) {
    _impl->resultError = response.errorMessage.empty() ? "request failed"
                                                       : response.errorMessage;
    return PhRequestOutcome::TryAgain;
  }
  _impl->resultText = response.message.content;
  return PhRequestOutcome::Done;
}

void PhVisionNode::publishResult() {
  _impl->jobModel.reset();
  _impl->jobImage.reset();
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
}

void PhVisionNode::onProcessTick() {
  auto outs = outputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->response));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->error));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhVisionNode> type("VisionNode");
  type.module("Graph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Asks the model wired into `model` about `image`.")
      .begin_enum<PhVisionNode::Format>("VisionFormat")
      .value("PNG", PhVisionNode::Format::Png)
      .value("JPEG", PhVisionNode::Format::Jpeg)
      .end_enum();
  type.property(
          "format",
          [](const PhVisionNode &n) { return static_cast<int>(n.format()); },
          [](PhVisionNode &n, int v) {
            n.setFormat(static_cast<PhVisionNode::Format>(v));
          })
      .meta(PhMeta::Enum, "VisionFormat");
}
