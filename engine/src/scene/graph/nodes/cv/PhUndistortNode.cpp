#include "scene/graph/nodes/cv/PhUndistortNode.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/calibration/PhLensResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhUndistortNode::Impl {
  PhRef<PhResource> lens;
  float zoom = 0.0f;
  float focus = 0.0f;
  PhUndistortFit fit = PhUndistortFit::SameLens;
  PhUndistorter undistorter;
};

PhUndistortNode::PhUndistortNode() : _impl(std::make_unique<Impl>()) {
  setName("Undistort");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
  addOutput("error", "string");
}

PhUndistortNode::~PhUndistortNode() = default;

PhRef<PhResource> PhUndistortNode::getLens() const { return _impl->lens; }

void PhUndistortNode::setLens(PhRef<PhResource> lens) {
  if (_impl->lens.shared() == lens.shared())
    return;
  _impl->lens = std::move(lens);
  notifyPropertyChanged("lens");
}

float PhUndistortNode::getZoom() const { return _impl->zoom; }

void PhUndistortNode::setZoom(float zoom) {
  zoom = std::clamp(zoom, 0.0f, 1.0f);
  if (_impl->zoom == zoom)
    return;
  _impl->zoom = zoom;
  notifyPropertyChanged("zoom");
}

float PhUndistortNode::getFocus() const { return _impl->focus; }

void PhUndistortNode::setFocus(float focus) {
  focus = std::clamp(focus, 0.0f, 1.0f);
  if (_impl->focus == focus)
    return;
  _impl->focus = focus;
  notifyPropertyChanged("focus");
}

PhUndistortFit PhUndistortNode::getFit() const { return _impl->fit; }

void PhUndistortNode::setFit(PhUndistortFit fit) {
  if (_impl->fit == fit)
    return;
  _impl->fit = fit;
  notifyPropertyChanged("fit");
}

std::string PhUndistortNode::lensChoices() const {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  std::string choices;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset || !asset->isValid() ||
        (asset->typeName != "LensCalibratorResource" &&
         asset->typeName != "LensResource"))
      continue;
    if (!choices.empty())
      choices += '\n';
    choices += asset->id + '\t' +
               (asset->originalName.empty() ? asset->id : asset->originalName);
  }
  return choices;
}

bool PhUndistortNode::readsRings() const {
  return dynamic_cast<PhLensResource *>(_impl->lens.get()) != nullptr;
}

void PhUndistortNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const std::shared_ptr<PhImage> picture =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::string error;
  PhCameraIntrinsics lens;
  PhResource *resource = _impl->lens.get();
  if (auto *calibrator = dynamic_cast<PhLensCalibratorResource *>(resource)) {
    lens = calibrator->getIntrinsics();
    if (!lens.isValid())
      error = "This Lens Calibrator has not solved yet.";
  } else if (auto *table = dynamic_cast<PhLensResource *>(resource)) {
    lens = table->intrinsicsAt(_impl->zoom, _impl->focus);
    if (!lens.isValid())
      error = "This Lens has nothing measured yet.";
  } else {
    error = "Choose a Lens Calibrator or a Lens.";
  }

  std::shared_ptr<PhImage> out;
  if (picture && error.empty()) {
    out = _impl->undistorter.apply(*picture, lens, _impl->fit);
    if (!out)
      error = "This picture cannot be read.";
  }
  if (outs.size() >= 2) {
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
    outs[1]->setValue(PhVariant(error));
  }
}

PH_REGISTRATION {
  PhType<PhUndistortNode>("UndistortNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .method("lensChoices", &PhUndistortNode::lensChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("lens", &PhUndistortNode::getLens, &PhUndistortNode::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "lensChoices")
      .meta(PhMeta::Description,
            "A Lens Calibrator's answer, or a Lens read at its rings.")
      .property("zoom", &PhUndistortNode::getZoom, &PhUndistortNode::setZoom)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .property("focus", &PhUndistortNode::getFocus, &PhUndistortNode::setFocus)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .readonly_property("readsRings", &PhUndistortNode::readsRings)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("fit", &PhUndistortNode::getFit, &PhUndistortNode::setFit)
      .meta(PhMeta::Description,
            "SameLens keeps the focal length, so pixels near the middle do not "
            "move. Inside enlarges until nothing is empty. Whole reduces until "
            "nothing is lost.");
}
