#include "scene/graph/nodes/cv/PhMattingNode.hpp"

#include "core/PhImage.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/cv/PhMattingResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhMattingNode::Impl {
  PhRef<PhModelResource> model;
  PhMattingSettings settings;

  // The job's: what it was given, and what it made. The matting (and its
  // session) is made and run on the job's side.
  std::shared_ptr<PhModelResource> jobModel;
  std::string loadedPath;
  // The model's version the matting was opened at: an edit (its device, its
  // backend) or a reload opens it again. Only then -- a model that does not
  // load is tried once, not for every picture. None yet: the first job opens
  // it, or says why it cannot.
  uint64_t loadedVersion = ~uint64_t(0);
  std::string loadError;
  std::unique_ptr<PhMatting> matting;
  PhMattingSettings jobSettings;
  std::shared_ptr<PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::shared_ptr<PhImage> cutout;
  std::shared_ptr<PhImage> matte;
  std::string error;
};

PhMattingNode::PhMattingNode() : _impl(std::make_unique<Impl>()) {
  setName("Matting");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addOutput("image", "image");
  addOutput("matte", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhMattingNode::~PhMattingNode() = default;

PhRef<PhModelResource> PhMattingNode::getModel() const { return _impl->model; }
void PhMattingNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}

#define PH_MATTING_NODE_SETTING(Type, Getter, Setter, member, name, ...)       \
  Type PhMattingNode::Getter() const { return _impl->settings.member; }        \
  void PhMattingNode::Setter(Type value) {                                     \
    __VA_ARGS__;                                                               \
    if (_impl->settings.member == value)                                       \
      return;                                                                  \
    _impl->settings.member = value;                                            \
    notifyPropertyChanged(name);                                               \
  }
PH_MATTING_NODE_SETTING(int, getResolution, setResolution, resolution,
                        "resolution", value = std::max(0, value))
PH_MATTING_NODE_SETTING(PhMattingValues, getValues, setValues, values,
                        "values", )
PH_MATTING_NODE_SETTING(float, getClipBlack, setClipBlack, clipBlack,
                        "clipBlack", value = std::clamp(value, 0.0f, 1.0f))
PH_MATTING_NODE_SETTING(float, getClipWhite, setClipWhite, clipWhite,
                        "clipWhite", value = std::clamp(value, 0.0f, 1.0f))
PH_MATTING_NODE_SETTING(bool, getDecontaminate, setDecontaminate, decontaminate,
                        "decontaminate", )
#undef PH_MATTING_NODE_SETTING

bool PhMattingNode::prepareJob() {
  auto *input = findInput("image");
  auto picture = input ? input->value().getAs<PhImage>() : nullptr;
  if (!picture)
    return false;
  // A new picture, or the same one with the settings changed.
  const uint64_t revision = getPropertyRevision();
  if (picture.get() == _impl->lastPicture && revision == _impl->lastRevision)
    return false;
  _impl->lastPicture = picture.get();
  _impl->lastRevision = revision;
  _impl->picture = std::move(picture);
  _impl->jobModel = _impl->model.shared();
  _impl->jobSettings = _impl->settings;
  return true;
}

void PhMattingNode::runJob() {
  _impl->cutout = nullptr;
  _impl->matte = nullptr;
  _impl->error.clear();
  const std::string path =
      _impl->jobModel ? _impl->jobModel->path() : std::string();
  const uint64_t version =
      _impl->jobModel ? _impl->jobModel->getVersion() : 0;
  if (path != _impl->loadedPath || version != _impl->loadedVersion) {
    _impl->loadedPath = path;
    _impl->loadedVersion = version;
    _impl->matting.reset();
    _impl->loadError.clear();
    if (auto session = PhMattingResource::openSession(_impl->jobModel.get(),
                                                      _impl->loadError))
      _impl->matting = std::make_unique<PhMatting>(std::move(session));
  }
  if (!_impl->matting) {
    _impl->error = _impl->loadError;
    return;
  }
  PhMatte result;
  if (!_impl->matting->run(*_impl->picture, _impl->jobSettings, result,
                           _impl->error))
    return;
  _impl->matte = result.alpha;
  _impl->cutout = phCutout(*_impl->picture, result);
}

void PhMattingNode::publishResult() {
  findOutput("image")->setValue(_impl->cutout ? PhVariant(_impl->cutout)
                                              : PhVariant());
  findOutput("matte")->setValue(_impl->matte ? PhVariant(_impl->matte)
                                             : PhVariant());
  findOutput("error")->setValue(_impl->error);
  trigger("done");
}

void PhMattingNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
  if (_impl->matting)
    _impl->matting->reset();
}

PH_REGISTRATION {
  PhType<PhMattingNode>("MattingNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Matting"))
      .property("model", &PhMattingNode::getModel, &PhMattingNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The matting model (.onnx): Robust Video Matting, MODNet, "
            "BiRefNet or MediaPipe's selfie segmenter.")
      .property("resolution", &PhMattingNode::getResolution,
                &PhMattingNode::setResolution)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The shorter side of the picture the model looks at, in pixels; "
            "0 is the model's own.")
      .property("values", &PhMattingNode::getValues, &PhMattingNode::setValues)
      .meta(PhMeta::Description,
            "How the model wants the picture's values; Auto reads it off the "
            "model.")
      .property("clipBlack", &PhMattingNode::getClipBlack,
                &PhMattingNode::setClipBlack)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("clipWhite", &PhMattingNode::getClipWhite,
                &PhMattingNode::setClipWhite)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("decontaminate", &PhMattingNode::getDecontaminate,
                &PhMattingNode::setDecontaminate)
      .meta(PhMeta::Description,
            "Take the background's colour out of the edges.");
}
