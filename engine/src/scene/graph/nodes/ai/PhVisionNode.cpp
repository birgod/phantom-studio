#include "PhVisionNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhBase64.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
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
  std::string provider; // empty = default
  std::string model;
  Format format = Format::Png;
  int maxTokens = 0;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobPrompt;
  std::string jobProvider;
  std::string jobModel;
  Format jobFormat = Format::Png;
  int jobMaxTokens = 0;
  std::shared_ptr<PhImage> jobImage;

  // Result written by runJob(), moved to published fields in publishResult().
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
  addOutput("response", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhVisionNode::~PhVisionNode() = default;

const std::string &PhVisionNode::provider() const { return _impl->provider; }
void PhVisionNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

const std::string &PhVisionNode::model() const { return _impl->model; }
void PhVisionNode::setModel(const std::string &model) {
  if (_impl->model == model)
    return;
  _impl->model = model;
  notifyPropertyChanged("model");
}

PhVisionNode::Format PhVisionNode::format() const { return _impl->format; }
void PhVisionNode::setFormat(Format format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  notifyPropertyChanged("format");
}

int PhVisionNode::maxTokens() const { return _impl->maxTokens; }
void PhVisionNode::setMaxTokens(int maxTokens) {
  if (_impl->maxTokens == maxTokens)
    return;
  _impl->maxTokens = maxTokens;
  notifyPropertyChanged("maxTokens");
}

void PhVisionNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
}

bool PhVisionNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  std::shared_ptr<PhImage> image =
      ins.size() > 2 ? ins[2]->value().getAs<PhImage>() : nullptr;
  if (!image)
    return false;

  _impl->jobPrompt = ins.size() > 1 ? ins[1]->value().toString() : "";
  _impl->jobProvider = _impl->provider;
  _impl->jobModel = _impl->model;
  _impl->jobFormat = _impl->format;
  _impl->jobMaxTokens = _impl->maxTokens;
  _impl->jobImage = std::move(image);
  return true;
}

void PhVisionNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server) {
    _impl->resultError = "AI server unavailable";
    return;
  }
  PhAiProvider *provider = _impl->jobProvider.empty()
                               ? server->getDefaultProvider()
                               : server->getProvider(_impl->jobProvider);
  if (!provider) {
    _impl->resultError = "AI provider not found: " +
                         (_impl->jobProvider.empty() ? std::string("<default>")
                                                     : _impl->jobProvider);
    return;
  }
  if (!provider->supportsVision()) {
    _impl->resultError =
        "provider does not support vision: " + provider->name();
    return;
  }

  PhByteArray encoded;
  if (!_impl->jobImage->encode(extFor(_impl->jobFormat), encoded) ||
      encoded.empty()) {
    _impl->resultError = "failed to encode image";
    return;
  }

  PhAiImage aiImage;
  aiImage.mimeType = mimeFor(_impl->jobFormat);
  aiImage.base64 = phBase64Encode(encoded.data(), encoded.size());

  PhAiMessage message;
  message.role = PhAiRole::User;
  message.content = _impl->jobPrompt;
  message.images.push_back(std::move(aiImage));

  PhAiRequest request;
  request.model = _impl->jobModel;
  request.maxTokens = _impl->jobMaxTokens;
  request.messages.push_back(std::move(message));

  const PhAiResponse response = provider->complete(request);
  if (response.ok)
    _impl->resultText = response.message.content;
  else
    _impl->resultError = response.errorMessage.empty() ? "request failed"
                                                       : response.errorMessage;
}

void PhVisionNode::publishResult() {
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
}

void PhVisionNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->response));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->error));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

std::string PhVisionNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Vision);
}

std::string PhVisionNode::modelChoices() const {
  return phGraphModelChoices(*this, _impl->provider, _impl->model);
}

PH_REGISTRATION {
  PhType<PhVisionNode>("VisionNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .method("providerChoices", &PhVisionNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhVisionNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .begin_enum<PhVisionNode::Format>("VisionFormat")
      .value("PNG", PhVisionNode::Format::Png)
      .value("JPEG", PhVisionNode::Format::Jpeg)
      .end_enum()
      .property(
          "provider", [](const PhVisionNode &n) { return n.provider(); },
          [](PhVisionNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices")
      .property(
          "model", [](const PhVisionNode &n) { return n.model(); },
          [](PhVisionNode &n, const std::string &v) { n.setModel(v); })
      .meta("options_method", "modelChoices")
      .property(
          "format",
          [](const PhVisionNode &n) { return static_cast<int>(n.format()); },
          [](PhVisionNode &n, int v) {
            n.setFormat(static_cast<PhVisionNode::Format>(v));
          })
      .meta(PhMeta::Enum, "VisionFormat")
      .property(
          "maxTokens", [](const PhVisionNode &n) { return n.maxTokens(); },
          [](PhVisionNode &n, int v) { n.setMaxTokens(v); });
}
